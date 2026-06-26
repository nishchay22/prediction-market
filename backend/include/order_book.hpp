/**
 * ============================================================================
 *  order_book.hpp — Concurrent Order Book with Readers-Writers Lock
 * ============================================================================
 *
 *  OS CONCEPT: READERS-WRITERS PROBLEM (Silberschatz Ch. 7.5)
 *  ============================================================
 *
 *  The order book is the single most contended data structure in any exchange.
 *  It must support two fundamentally asymmetric access patterns:
 *
 *    READERS (high frequency, concurrent):
 *      - WebSocket broadcast threads snapshotting the book for UI updates
 *      - REST API threads serving GET /orderbook requests
 *      - Analytics threads computing market metrics
 *      → These operations are READ-ONLY and do NOT modify the book.
 *      → They can safely run in PARALLEL with each other.
 *
 *    WRITERS (lower frequency, exclusive):
 *      - The matching engine placing/removing/modifying orders
 *      → These operations MODIFY the book's data structures.
 *      → They require EXCLUSIVE access to prevent data races.
 *
 *  SOLUTION: std::shared_mutex (C++17)
 *  ────────────────────────────────────
 *  - shared_lock  (read lock):  Multiple threads hold it simultaneously.
 *  - unique_lock  (write lock): Only one thread holds it; blocks all others.
 *
 *  WHY NOT A PLAIN MUTEX?
 *  A plain std::mutex would serialize ALL access — including concurrent reads.
 *  If we broadcast 10 snapshots/second to 1000 WebSocket clients, a plain mutex
 *  would force each broadcast to wait for every other, adding latency proportional
 *  to the number of clients. With shared_mutex, all broadcasts proceed in parallel.
 *
 *  READER vs WRITER PREFERENCE:
 *  std::shared_mutex typically uses "writer preference" (implementation-defined):
 *  - If a writer is waiting, new readers are blocked (prevents writer starvation).
 *  - On Linux/glibc, this uses pthread_rwlock_t with PTHREAD_RWLOCK_PREFER_WRITER.
 *  - Trade-off: Reader starvation is possible if writers are very frequent.
 *  - For our use case: writers (matching) are less frequent than readers (snapshots),
 *    so writer preference is correct — we don't want the matching engine starved.
 *
 *  CACHE PERFORMANCE:
 *  The order book stores pointers to Order structs. Iterating these pointers
 *  during matching causes pointer-chasing (cache misses). A production exchange
 *  would use a cache-friendly layout (e.g., array-of-structs with contiguous
 *  price levels). We use vectors for clarity here.
 *
 * ============================================================================
 */

#pragma once

#include "types.hpp"

#include <algorithm>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

namespace pm {

/**
 * MarketBook — Per-market order storage.
 *
 * PRICE-TIME PRIORITY (Exchange Matching Rule):
 * ─────────────────────────────────────────────
 * The most common matching priority in financial exchanges is:
 *   1. PRICE PRIORITY: Better-priced orders match first.
 *      - For bids (buy orders): higher price = better (buyer pays more, gets priority)
 *      - For asks (sell orders): lower price = better (seller accepts less, gets priority)
 *   2. TIME PRIORITY: Among orders at the same price, earlier orders match first (FIFO).
 *
 * This is equivalent to a multi-key sort:
 *   Bids: ORDER BY price DESC, timestamp ASC
 *   Asks: ORDER BY price ASC,  timestamp ASC
 *
 * ALTERNATIVE PRIORITY SCHEMES (not used here):
 *   - Pro-rata: Orders at the same price share the fill proportionally to their size.
 *   - Size priority: Larger orders fill first (used in some options markets).
 *   - LIFO: Last-in-first-out (never used in practice, breaks fairness).
 */
struct MarketBook {
    /// Bids (buy orders): sorted DESCENDING by price, then ASCENDING by timestamp.
    /// The "best bid" (highest price) is at the front.
    std::vector<Order*> bids;

    /// Asks (sell orders): sorted ASCENDING by price, then ASCENDING by timestamp.
    /// The "best ask" (lowest price) is at the front.
    std::vector<Order*> asks;
};

/**
 * OrderBook — Thread-safe order book with readers-writers concurrency.
 *
 * CONCURRENCY CONTRACT:
 * ─────────────────────
 * - The matching engine acquires the WRITE lock (unique_lock on mutex())
 *   before adding, removing, or modifying any orders.
 * - Snapshot generators acquire the READ lock (shared_lock on mutex())
 *   and can run concurrently with other readers.
 * - The mutex() method exposes the shared_mutex for external locking,
 *   which is necessary because the matching engine needs to hold the lock
 *   across multiple operations (match + add remainder) atomically.
 *
 * DESIGN DECISION: Exposing the mutex for external locking.
 * ─────────────────────────────────────────────────────────
 * Normally, encapsulating the mutex inside the class is preferred (each method
 * locks internally). However, the matching engine needs to perform a
 * SEQUENCE of operations atomically:
 *   1. Read best opposing orders
 *   2. Match and modify them
 *   3. Remove filled orders
 *   4. Add remainder of incoming order
 * If each step locked/unlocked independently, another thread could interleave
 * between steps 2 and 3, seeing an inconsistent state. Therefore, we expose
 * the mutex so the matching engine can hold it for the entire sequence.
 *
 * This is analogous to the "external synchronization" pattern in Java's
 * Collections.synchronizedList() — the caller must synchronize composite ops.
 */
class OrderBook {
public:
    OrderBook() = default;

    /**
     * Expose the shared_mutex for external locking by the matching engine.
     *
     * USAGE:
     *   std::unique_lock lock(order_book.mutex());  // WRITE lock
     *   // ... perform matching operations ...
     *   // lock released automatically via RAII
     *
     *   std::shared_lock lock(order_book.mutex());   // READ lock
     *   // ... snapshot the book ...
     */
    std::shared_mutex& mutex() { return book_mutex_; }

    /**
     * Add an order to the appropriate side of its market's book.
     *
     * PRECONDITION: Caller MUST hold a WRITE lock (unique_lock) on mutex().
     *
     * INSERTION SORT: We use std::lower_bound to find the correct position,
     * then insert. This is O(log N) for the search + O(N) for the shift.
     * A production system would use a skip list or a red-black tree for O(log N)
     * insert + delete, but vectors give better cache locality for iteration
     * during matching (which is the hot path).
     */
    void add_order(Order* order) {
        auto& book = books_[order->market_id];

        if (order->direction == Direction::BUY) {
            // Bids: descending by price, ascending by timestamp at same price
            auto pos = std::lower_bound(
                book.bids.begin(), book.bids.end(), order,
                [](const Order* a, const Order* b) {
                    if (a->price_cents != b->price_cents)
                        return a->price_cents > b->price_cents;  // Higher price first
                    return a->timestamp < b->timestamp;           // Earlier time first
                });
            book.bids.insert(pos, order);
        } else {
            // Asks: ascending by price, ascending by timestamp at same price
            auto pos = std::lower_bound(
                book.asks.begin(), book.asks.end(), order,
                [](const Order* a, const Order* b) {
                    if (a->price_cents != b->price_cents)
                        return a->price_cents < b->price_cents;  // Lower price first
                    return a->timestamp < b->timestamp;           // Earlier time first
                });
            book.asks.insert(pos, order);
        }
    }

    /**
     * Remove an order from the book by order ID.
     *
     * PRECONDITION: Caller MUST hold a WRITE lock on mutex().
     *
     * We perform a linear scan — acceptable because cancellations are
     * infrequent relative to matches in a prediction market.
     * A production exchange would maintain an order-ID → location index
     * for O(1) removal.
     */
    void remove_order(uint64_t order_id) {
        for (auto& [market_id, book] : books_) {
            // Check bids
            auto bid_it = std::find_if(book.bids.begin(), book.bids.end(),
                [order_id](const Order* o) { return o->id == order_id; });
            if (bid_it != book.bids.end()) {
                book.bids.erase(bid_it);
                return;
            }
            // Check asks
            auto ask_it = std::find_if(book.asks.begin(), book.asks.end(),
                [order_id](const Order* o) { return o->id == order_id; });
            if (ask_it != book.asks.end()) {
                book.asks.erase(ask_it);
                return;
            }
        }
    }

    /**
     * Get direct access to bids for a market.
     * PRECONDITION: Caller holds the appropriate lock.
     */
    std::vector<Order*>& get_bids(uint64_t market_id) {
        return books_[market_id].bids;
    }

    /**
     * Get direct access to asks for a market.
     * PRECONDITION: Caller holds the appropriate lock.
     */
    std::vector<Order*>& get_asks(uint64_t market_id) {
        return books_[market_id].asks;
    }

    /**
     * Get all order IDs for a specific market (both sides).
     * PRECONDITION: Caller holds the appropriate lock.
     */
    std::vector<uint64_t> get_all_order_ids_for_market(uint64_t market_id) {
        std::vector<uint64_t> ids;
        auto it = books_.find(market_id);
        if (it == books_.end()) return ids;

        for (const auto* o : it->second.bids)
            ids.push_back(o->id);
        for (const auto* o : it->second.asks)
            ids.push_back(o->id);
        return ids;
    }

    /**
     * Generate a point-in-time snapshot of the order book.
     *
     * This method acquires its OWN shared_lock (read lock) internally,
     * so callers do NOT need to hold any lock.
     *
     * CONCURRENCY INSIGHT: Multiple snapshot requests can proceed
     * simultaneously because they all use shared_lock. Only the matching
     * engine (which uses unique_lock) will block snapshots, and vice versa.
     *
     * LINEARIZABILITY: The snapshot is consistent — it reflects a single
     * point in time. No order can be half-added or half-removed in the
     * snapshot, because we hold the read lock for the entire construction.
     */
    OrderBookSnapshot get_snapshot(uint64_t market_id) {
        std::shared_lock lock(book_mutex_);

        OrderBookSnapshot snap;
        snap.market_id = market_id;
        snap.last_trade_price = 0.0;
        snap.volume = 0;

        auto it = books_.find(market_id);
        if (it == books_.end()) return snap;

        // Aggregate bids by price level
        for (const auto* order : it->second.bids) {
            if (!order->is_active()) continue;
            if (!snap.bids.empty() && snap.bids.back().price_cents == order->price_cents) {
                snap.bids.back().total_quantity += order->remaining();
                snap.bids.back().order_count++;
            } else {
                snap.bids.push_back({order->price_cents, order->remaining(), 1});
            }
        }

        // Aggregate asks by price level
        for (const auto* order : it->second.asks) {
            if (!order->is_active()) continue;
            if (!snap.asks.empty() && snap.asks.back().price_cents == order->price_cents) {
                snap.asks.back().total_quantity += order->remaining();
                snap.asks.back().order_count++;
            } else {
                snap.asks.push_back({order->price_cents, order->remaining(), 1});
            }
        }

        return snap;
    }

private:
    /**
     * READERS-WRITERS LOCK
     *
     * std::shared_mutex (C++17) provides two lock modes:
     *   - shared_lock:  acquired by readers; multiple threads can hold simultaneously
     *   - unique_lock:  acquired by writers; exclusive, blocks all other lock attempts
     *
     * Internal implementation (on Linux):
     *   Uses futex-based rwlock with atomic counter:
     *   - Bits 0-29: reader count (up to ~1 billion concurrent readers)
     *   - Bit 30: writer waiting flag
     *   - Bit 31: writer active flag
     *
     * PERFORMANCE CHARACTERISTICS:
     *   - Shared lock acquisition: ~20ns (atomic increment, no syscall)
     *   - Unique lock acquisition: ~30ns uncontended, may block if readers active
     *   - Under high read contention: shared_mutex is 5-10x faster than plain mutex
     *   - Under high write contention: shared_mutex is slightly slower than plain mutex
     *     (due to the atomic read-count overhead even for writers)
     */
    std::shared_mutex book_mutex_;

    /// Per-market order books, keyed by market_id.
    std::unordered_map<uint64_t, MarketBook> books_;
};

} // namespace pm
