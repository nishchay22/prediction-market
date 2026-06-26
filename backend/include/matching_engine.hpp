/**
 * ============================================================================
 *  matching_engine.hpp — Order Matching Engine with Critical Section Control
 * ============================================================================
 *
 *  OS CONCEPT: CRITICAL SECTION MANAGEMENT & MUTEX HIERARCHIES
 *  ============================================================
 *
 *  The matching engine is the CORE WRITER of the order book. It is the only
 *  component that modifies order state (fills, partial fills, removals).
 *  Every other component (WebSocket broadcaster, REST API, analytics) is
 *  a READER.
 *
 *  CRITICAL SECTION DEFINITION (Silberschatz Ch. 6.2):
 *  ───────────────────────────────────────────────────
 *  A critical section is a code segment where shared data is accessed.
 *  The critical section problem requires three properties:
 *    1. MUTUAL EXCLUSION: At most one thread executes in the CS at a time.
 *    2. PROGRESS:         If no thread is in the CS, waiting threads must
 *                         be able to enter (no indefinite postponement).
 *    3. BOUNDED WAITING:  A bound exists on the number of times other threads
 *                         can enter the CS before a waiting thread gets in.
 *
 *  CRITICAL SECTION MINIMIZATION:
 *  ──────────────────────────────
 *  The matching engine demonstrates a key optimization: MINIMIZE the time
 *  spent holding locks. Our process_order() method:
 *    1. Acquires the write lock
 *    2. Performs matching (CPU-only: comparisons, pointer updates)
 *    3. Releases the write lock
 *    4. THEN performs I/O (database writes, WebSocket broadcasts)
 *
 *  Why? Database I/O can take milliseconds (disk seeks, network round-trips).
 *  If we held the order book lock during I/O, ALL other matching operations
 *  and ALL snapshot reads would block for the duration of the I/O.
 *  By doing I/O outside the lock, the critical section is ~microseconds
 *  (matching only), not milliseconds (matching + I/O).
 *
 *  MUTEX HIERARCHY (Deadlock Prevention):
 *  ──────────────────────────────────────
 *  We establish a total ordering on lock acquisition:
 *
 *    Level 1: OrderBook::book_mutex_     (always acquired first)
 *    Level 2: Database::*_mutex_         (always acquired second)
 *
 *  Rule: NEVER acquire a Level 1 lock while holding a Level 2 lock.
 *  This prevents deadlocks by breaking the circular-wait condition.
 *
 *  VIOLATION EXAMPLE (what we AVOID):
 *    Thread A: lock(order_book) → lock(db)      ✓ correct order
 *    Thread B: lock(db) → lock(order_book)      ✗ REVERSE ORDER → potential deadlock!
 *
 *  Our design makes this impossible by doing all DB operations AFTER releasing
 *  the order book lock. The hierarchy is never violated.
 *
 * ============================================================================
 */

#pragma once

#include "types.hpp"

#include <atomic>
#include <vector>

namespace pm {

// Forward declarations — we use references, so no need for full definitions
class Database;
class OrderBook;
class WebSocketServer;

/**
 * MatchingEngine — The heart of the exchange.
 *
 * RESPONSIBILITY: Convert incoming orders into trades by matching
 * against the order book using price-time priority.
 *
 * THREAD SAFETY: This class is thread-safe. Multiple threads can call
 * process_order() concurrently — the internal locking ensures correctness.
 * However, note that the ORDER BOOK write lock serializes matching operations.
 * This is by design: matching must be sequential to maintain price-time priority.
 * (Two simultaneous matches could both claim the same resting order.)
 *
 * ANALOGY TO REAL EXCHANGES:
 * ──────────────────────────
 * NASDAQ's matching engine (INET) processes ~1 million orders/second using
 * a single-threaded matching core per instrument. The matching itself is
 * sequential; concurrency is achieved by having thousands of instruments
 * each with their own matcher on different CPU cores.
 *
 * Our design is similar: the write lock effectively serializes matching
 * per the entire engine (since we have one shared order book). A production
 * system would shard by market_id for true parallelism.
 */
class MatchingEngine {
public:
    /**
     * Constructor — dependency injection via references.
     *
     * DESIGN PATTERN: Dependency Injection (DI)
     * We take references to collaborators rather than creating them internally.
     * Benefits:
     *   - Testability: In unit tests, we can pass mock objects.
     *   - Decoupling: MatchingEngine doesn't know how to construct a Database.
     *   - Lifetime: The caller manages object lifetimes.
     */
    MatchingEngine(OrderBook& order_book, Database& db, WebSocketServer& ws_server);

    /**
     * Process an incoming order — THE CORE MATCHING ALGORITHM.
     *
     * Returns a vector of trades that resulted from matching.
     * An empty vector means the order rested entirely on the book
     * (no matching counterparties at a compatible price).
     *
     * ALGORITHM:
     *   1. Validate order parameters
     *   2. Reserve funds via database
     *   3. Acquire WRITE LOCK on order book (critical section begins)
     *   4. Match against opposing side using price-time priority
     *   5. Add remaining quantity to the book
     *   6. Release WRITE LOCK (critical section ends)
     *   7. Persist trades to database    (OUTSIDE the lock!)
     *   8. Broadcast updates via WebSocket (OUTSIDE the lock!)
     *
     * COMPLEXITY: O(K) where K = number of price levels matched.
     * In practice, most orders match at 1-2 price levels.
     */
    std::vector<Trade> process_order(Order order);

    /**
     * Create a new market (IPO flow).
     * Stores the market in the database.
     */
    uint64_t create_market(Market market);

    /**
     * Transition a market from IPO to OPEN state.
     * After this call, public trading is enabled.
     */
    void transition_ipo_to_open(uint64_t market_id);

    /**
     * Cancel an existing order.
     * Removes from the book and refunds reserved funds.
     */
    void cancel_order(uint64_t order_id);

private:
    OrderBook&       order_book_;
    Database&        db_;
    WebSocketServer& ws_server_;

    /**
     * Atomic trade ID counter.
     * Each trade gets a globally unique, monotonically increasing ID.
     * Atomicity ensures no two concurrent matches produce the same trade ID.
     */
    std::atomic<uint64_t> trade_id_counter_{0};
};

} // namespace pm
