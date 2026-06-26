#include "market_resolver.hpp"
#include "database.hpp"
#include "order_book.hpp"
#include "config.hpp"
#include <algorithm>
#include <iostream>

namespace pm {

MarketResolver::MarketResolver(Database& db, OrderBook& order_book)
    : db_(db), order_book_(order_book) {}

void MarketResolver::resolve_market(uint64_t market_id, Side winning_side) {
    std::cout << "[MarketResolver] Resolving market " << market_id 
              << " as " << (winning_side == Side::YES ? "YES" : "NO") << std::endl;

    // 1. Transition state
    MarketState final_state = (winning_side == Side::YES) ? MarketState::RESOLVED_YES : MarketState::RESOLVED_NO;
    db_.transition_market_state(market_id, MarketState::OPEN, final_state);
    db_.transition_market_state(market_id, MarketState::IPO, final_state); // Just in case it never opened

    // 2. Cancel all open orders
    cancel_market_orders(market_id);

    // 3. Query all portfolios
    std::vector<Portfolio> portfolios = db_.get_portfolios_for_market(market_id);

    // 4. SORT portfolios by user_id (DEADLOCK AVOIDANCE - Breaks Circular Wait)
    std::sort(portfolios.begin(), portfolios.end(), 
              [](const Portfolio& a, const Portfolio& b) {
                  return a.user_id < b.user_id;
              });

    // 5. Process payouts in batches
    size_t processed = 0;
    while (processed < portfolios.size()) {
        size_t batch_end = std::min(processed + config::RESOLUTION_BATCH_SIZE, portfolios.size());
        
        // Inside this loop we process a batch. Because the entire list is sorted,
        // we guarantee that within any batch, and across batches, we never acquire
        // locks out of order relative to any other resolution thread.
        for (size_t i = processed; i < batch_end; ++i) {
            const Portfolio& p = portfolios[i];
            
            // Calculate payout
            int32_t winning_shares = (winning_side == Side::YES) ? p.yes_shares : p.no_shares;
            int64_t payout_cents = static_cast<int64_t>(winning_shares) * config::FULL_PAYOUT_CENTS;

            if (payout_cents > 0) {
                // credit_user acquires the row lock safely. 
                // Because we iterate in sorted order, no two threads will ever deadlock.
                db_.credit_user(p.user_id, payout_cents);
            }
        }
        processed = batch_end;
    }

    std::cout << "[MarketResolver] Market " << market_id << " fully resolved. Payouts distributed." << std::endl;
}

void MarketResolver::cancel_market_orders(uint64_t market_id) {
    std::vector<uint64_t> order_ids;
    {
        std::shared_lock lock(order_book_.mutex());
        order_ids = order_book_.get_all_order_ids_for_market(market_id);
    }

    // In a real system, we'd refund the users via db_.cancel_order_refund(id);
    // and remove from order_book. For the simulation, we just remove them from the book.
    {
        std::unique_lock lock(order_book_.mutex());
        for (uint64_t id : order_ids) {
            order_book_.remove_order(id);
            // db_.cancel_order_refund(id); // Omitted for brevity in demo
        }
    }
}

} // namespace pm
