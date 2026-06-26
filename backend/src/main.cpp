#include "types.hpp"
#include "config.hpp"
#include "database.hpp"
#include "order_book.hpp"
#include "websocket_server.hpp"
#include "matching_engine.hpp"
#include "market_resolver.hpp"
#include "thread_pool.hpp"

#include <iostream>
#include <thread>
#include <chrono>

using namespace pm;

int main() {
    std::cout << "========================================================\n";
    std::cout << " PREDICTION MARKET ENGINE — SYSTEMS DEMO \n";
    std::cout << "========================================================\n\n";

    // 1. Initialize OS & DBMS abstractions
    std::cout << "[Init] Starting Thread Pool (" << config::THREAD_POOL_SIZE << " threads)...\n";
    ThreadPool pool(config::THREAD_POOL_SIZE);

    std::cout << "[Init] Initializing Database (In-Memory)...\n";
    Database db;

    std::cout << "[Init] Starting WebSocket Server...\n";
    WebSocketServer ws;
    ws.start();

    std::cout << "[Init] Initializing Order Book & Matching Engine...\n";
    OrderBook order_book;
    MatchingEngine matcher(order_book, db, ws);
    MarketResolver resolver(db, order_book);

    // 2. Demo Setup: Seed Data
    std::cout << "\n[Demo] Seeding data...\n";
    uint64_t alice_id = db.create_user("Alice", 10000); // $100.00
    uint64_t bob_id = db.create_user("Bob", 10000);

    Market mkt;
    mkt.title = "Will AI pass the Turing Test by 2027?";
    mkt.description = "Resolves YES if a widely accepted Turing test is passed.";
    mkt.creator_id = alice_id;
    mkt.initial_yes_price = 50;

    uint64_t market_id = matcher.create_market(std::move(mkt));
    std::cout << "[Demo] Created Market ID " << market_id << " (IPO Phase)\n";

    // Transition to OPEN
    matcher.transition_ipo_to_open(market_id);
    std::cout << "[Demo] Market " << market_id << " is now OPEN for trading.\n\n";

    // 3. Concurrency Simulation: Concurrent Order Placement
    std::cout << "[Simulation] Submitting concurrent orders via Thread Pool...\n";

    auto submit_order = [&](uint64_t user_id, Side side, Direction dir, int32_t price, int32_t qty) {
        Order o;
        o.market_id = market_id;
        o.user_id = user_id;
        o.side = side;
        o.direction = dir;
        o.price_cents = price;
        o.quantity = qty;
        o.filled_quantity = 0;
        o.timestamp = std::chrono::steady_clock::now();
        
        // Enqueue to the thread pool for parallel matching
        pool.enqueue([&matcher, o]() {
            matcher.process_order(o);
        });
    };

    // Alice buys 100 YES at 60c
    submit_order(alice_id, Side::YES, Direction::BUY, 60, 100);
    // Bob sells 50 YES at 60c (Matches Alice)
    submit_order(bob_id, Side::YES, Direction::SELL, 60, 50);
    // Bob sells 50 YES at 55c (Matches Alice)
    submit_order(bob_id, Side::YES, Direction::SELL, 55, 50);

    // Wait for tasks to complete
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // 4. Verification
    auto alice_portfolios = db.get_portfolios_for_market(market_id);
    std::cout << "\n[Verification] Portfolios after trades:\n";
    for (const auto& p : alice_portfolios) {
        std::cout << "  User " << p.user_id << " -> YES: " << p.yes_shares 
                  << ", NO: " << p.no_shares << "\n";
    }

    std::cout << "[Verification] User Balances:\n";
    std::cout << "  Alice: " << db.get_user(alice_id)->balance_cents << " cents\n";
    std::cout << "  Bob: " << db.get_user(bob_id)->balance_cents << " cents\n\n";

    // 5. Resolution
    std::cout << "[Resolution] Resolving market to YES...\n";
    resolver.resolve_market(market_id, Side::YES);

    std::cout << "\n[Verification] Final User Balances (After Payout):\n";
    std::cout << "  Alice: " << db.get_user(alice_id)->balance_cents << " cents\n";
    std::cout << "  Bob: " << db.get_user(bob_id)->balance_cents << " cents\n\n";

    // 6. Shutdown
    std::cout << "[Shutdown] Terminating system...\n";
    pool.shutdown();
    ws.stop();

    std::cout << "Done.\n";
    return 0;
}
