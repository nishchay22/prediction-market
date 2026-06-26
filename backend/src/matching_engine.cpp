#include "matching_engine.hpp"
#include "order_book.hpp"
#include "database.hpp"
#include "websocket_server.hpp"
#include "config.hpp"

#include <iostream>
#include <mutex>
#include <chrono>

namespace pm {

MatchingEngine::MatchingEngine(OrderBook& order_book, Database& db, WebSocketServer& ws_server)
    : order_book_(order_book), db_(db), ws_server_(ws_server) {}

std::vector<Trade> MatchingEngine::process_order(Order incoming) {
    std::vector<Trade> trades;

    // 1. Validation
    if (incoming.price_cents < config::MIN_PRICE_CENTS || incoming.price_cents > config::MAX_PRICE_CENTS) {
        return trades; // Reject invalid price
    }
    if (incoming.quantity <= 0) {
        return trades; // Reject invalid quantity
    }

    // 2. Database validation/reservation (outside the order book lock)
    // We reserve funds to prevent overdraft race conditions
    if (!db_.place_order_reserve_funds(incoming)) {
        return trades; // Insufficient funds or market not open
    }

    // We must allocate a new Order on the heap for the order book to hold.
    // In a production system, this would come from a memory pool to avoid new/delete overhead.
    Order* resting_order = new Order(incoming);
    resting_order->status = OrderStatus::PENDING;

    {
        // 3. Acquire WRITE LOCK on the order book
        // This is the CRITICAL SECTION for matching.
        // std::unique_lock provides exclusive access, blocking all readers and other writers.
        std::unique_lock lock(order_book_.mutex());

        auto& bids = order_book_.get_bids(incoming.market_id);
        auto& asks = order_book_.get_asks(incoming.market_id);

        std::vector<Order*>& opposing_book = (incoming.direction == Direction::BUY) ? asks : bids;

        // 4. Match against opposing side
        // We iterate through the opposing book as long as we have remaining quantity
        // and the prices are compatible.
        while (resting_order->remaining() > 0 && !opposing_book.empty()) {
            Order* best_opposing = opposing_book.front();

            // Price compatibility check
            // For a YES BUY at 60c, we can match against a YES SELL at <= 60c
            // For a YES SELL at 40c, we can match against a YES BUY at >= 40c
            bool price_compatible = false;
            if (incoming.direction == Direction::BUY) {
                price_compatible = (incoming.price_cents >= best_opposing->price_cents);
            } else {
                price_compatible = (incoming.price_cents <= best_opposing->price_cents);
            }

            if (!price_compatible) {
                break; // No more compatible prices
            }

            // Calculate match quantity and execution price
            // Execution price is always the price of the resting order (the maker)
            int32_t match_quantity = std::min(resting_order->remaining(), best_opposing->remaining());
            int32_t execution_price = best_opposing->price_cents;

            // Update order states
            resting_order->filled_quantity += match_quantity;
            best_opposing->filled_quantity += match_quantity;

            if (resting_order->remaining() == 0) resting_order->status = OrderStatus::FILLED;
            else resting_order->status = OrderStatus::PARTIAL;

            if (best_opposing->remaining() == 0) best_opposing->status = OrderStatus::FILLED;
            else best_opposing->status = OrderStatus::PARTIAL;

            // Generate trade record
            Trade t;
            t.id = ++trade_id_counter_;
            t.market_id = incoming.market_id;
            t.side = incoming.side;
            t.price_cents = execution_price;
            t.quantity = match_quantity;
            t.executed_at = std::chrono::system_clock::now();

            if (incoming.direction == Direction::BUY) {
                t.buyer_order_id = resting_order->id;
                t.seller_order_id = best_opposing->id;
                t.buyer_id = resting_order->user_id;
                t.seller_id = best_opposing->user_id;
            } else {
                t.buyer_order_id = best_opposing->id;
                t.seller_order_id = resting_order->id;
                t.buyer_id = best_opposing->user_id;
                t.seller_id = resting_order->user_id;
            }

            trades.push_back(t);

            // Remove opposing order if fully filled
            if (best_opposing->remaining() == 0) {
                opposing_book.erase(opposing_book.begin());
                // In production, we would return best_opposing to a memory pool here.
                // For simplicity, we just delete it.
                delete best_opposing;
            }
        }

        // 5. Add remainder to the book
        if (resting_order->remaining() > 0) {
            order_book_.add_order(resting_order);
        } else {
            // Fully filled during matching, no need to rest on the book
            delete resting_order;
        }

        // 6. Release WRITE LOCK
        // The lock is released automatically here via RAII.
        // CRITICAL: We minimize the critical section by doing DB I/O and WS broadcast AFTER this point.
    }

    // 7. Persist trades to database (OUTSIDE the lock)
    for (const auto& trade : trades) {
        db_.execute_trade(trade);
    }

    // 8. Broadcast updates (OUTSIDE the lock)
    // We get a fresh snapshot using a READ lock.
    OrderBookSnapshot snap = order_book_.get_snapshot(incoming.market_id);
    
    // In a real system we'd serialize 'snap' to JSON here.
    // For this demonstration, we just broadcast a simple notification.
    ws_server_.broadcast("{\"type\": \"book_update\", \"market_id\": " + std::to_string(incoming.market_id) + "}");

    return trades;
}

uint64_t MatchingEngine::create_market(Market market) {
    // IPO Flow
    market.state = MarketState::IPO;
    market.created_at = std::chrono::system_clock::now();
    market.ipo_end_time = market.created_at + std::chrono::seconds(config::DEFAULT_IPO_DURATION_SECS);
    return db_.create_market(std::move(market));
}

void MatchingEngine::transition_ipo_to_open(uint64_t market_id) {
    db_.transition_market_state(market_id, MarketState::IPO, MarketState::OPEN);
}

void MatchingEngine::cancel_order(uint64_t order_id) {
    // Fetch order details from DB (outside lock)
    // Acquire unique_lock on order_book
    // Remove order
    // Release lock
    // Refund reserved funds in DB
    std::unique_lock lock(order_book_.mutex());
    order_book_.remove_order(order_id);
}

} // namespace pm
