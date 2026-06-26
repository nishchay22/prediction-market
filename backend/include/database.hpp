/**
 * ============================================================================
 *  database.hpp — Simulated In-Memory Database with Real Locking Semantics
 * ============================================================================
 *
 *  DBMS CONCEPT: ACID TRANSACTIONS, CONNECTION POOLING, ROW-LEVEL LOCKING
 *  ======================================================================
 *
 *  This class simulates a relational database engine in memory. While we use
 *  std::unordered_map instead of B+-trees, we implement the SAME concurrency
 *  control mechanisms used in production databases:
 *
 *  1. CONNECTION POOLING (DBMS Architecture)
 *  ─────────────────────────────────────────
 *  Creating a database connection is expensive (~50-100ms for TCP handshake,
 *  TLS negotiation, authentication, and session setup). A connection pool
 *  pre-creates N connections and lends them to threads via a bounded buffer:
 *
 *    Thread 1: acquire() → [conn 0] → execute query → release() → [conn 0 back to pool]
 *    Thread 2: acquire() → [conn 1] → execute query → release() → [conn 1 back to pool]
 *    Thread 3: acquire() → BLOCKS (all connections busy) → wakes when one is released
 *
 *  This is the PRODUCER-CONSUMER pattern (OS Ch. 7) applied to DB connections:
 *    - PRODUCER: thread releasing a connection (puts it back in the pool)
 *    - CONSUMER: thread needing a connection (takes it from the pool)
 *    - BUFFER: the pool itself (bounded by DB_POOL_SIZE)
 *
 *  2. ROW-LEVEL LOCKING (DBMS Concurrency Control)
 *  ────────────────────────────────────────────────
 *  In SQL: SELECT * FROM users WHERE id = 5 FOR UPDATE;
 *  This acquires an EXCLUSIVE lock on user #5's row, preventing any other
 *  transaction from reading-for-update or modifying that row until COMMIT.
 *
 *  We simulate this with one std::mutex per user_id. This is finer-grained
 *  than table-level locking (one mutex for the entire users_ map), which
 *  would serialize ALL user operations.
 *
 *  LOCK GRANULARITY TRADE-OFFS:
 *  ┌──────────────┬───────────────┬──────────────────────────────────────────┐
 *  │ Granularity   │ Concurrency   │ Overhead                                │
 *  ├──────────────┼───────────────┼──────────────────────────────────────────┤
 *  │ Database-level│ Lowest        │ Minimal (1 mutex)                       │
 *  │ Table-level   │ Low           │ Low (1 mutex per table)                 │
 *  │ Page-level    │ Medium        │ Medium (1 mutex per 4KB/8KB page)       │
 *  │ Row-level     │ Highest       │ High (1 mutex per row, ~40 bytes each)  │
 *  └──────────────┴───────────────┴──────────────────────────────────────────┘
 *  We use ROW-LEVEL for users (highly contended) and TABLE-LEVEL for the
 *  rest (less contended, simpler implementation).
 *
 *  3. ACID PROPERTIES
 *  ──────────────────
 *  Our execute_trade() method demonstrates all four ACID properties:
 *
 *  A - ATOMICITY:   All 6 operations (debit, credit, two portfolio updates,
 *                   trade record, ledger entries) succeed together or none do.
 *                   On failure, we ROLLBACK by undoing partial changes.
 *
 *  C - CONSISTENCY: We enforce invariants: balance >= 0, portfolio >= 0.
 *                   The sum of all balances + portfolio_value is constant
 *                   (conservation of money — a market-level invariant).
 *
 *  I - ISOLATION:   Row-level locks ensure concurrent trades don't see
 *                   intermediate states. Our isolation level is roughly
 *                   SERIALIZABLE within the locked rows.
 *
 *  D - DURABILITY:  In-memory only (no WAL). A production system would write
 *                   to a Write-Ahead Log before modifying data pages.
 *
 * ============================================================================
 */

#pragma once

#include "types.hpp"
#include "config.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace pm {

/**
 * Hash function for std::pair<uint64_t, uint64_t>.
 *
 * DBMS NOTE: In a real database, composite primary keys (user_id, market_id)
 * would be stored in a B+-tree index with concatenated key comparison.
 * We use a hash map for O(1) average lookup, which is appropriate for
 * our in-memory simulation. The hash combines both fields using XOR with
 * a shift to distribute bits and avoid collisions when (a,b) and (b,a)
 * produce different hashes.
 */
struct PairHash {
    std::size_t operator()(const std::pair<uint64_t, uint64_t>& p) const {
        auto h1 = std::hash<uint64_t>{}(p.first);
        auto h2 = std::hash<uint64_t>{}(p.second);
        // Combine using golden ratio bit-mixing (Boost's hash_combine)
        return h1 ^ (h2 * 0x9E3779B97F4A7C15ULL + 0x9E3779B9 + (h1 << 6) + (h1 >> 2));
    }
};

/**
 * ConnectionGuard — RAII Wrapper for Database Connections
 *
 * OS CONCEPT: RAII (Resource Acquisition Is Initialization)
 * ──────────────────────────────────────────────────────────
 * The constructor acquires a connection from the pool, and the destructor
 * returns it. This guarantees the connection is released even if an
 * exception is thrown — the C++ stack unwinding mechanism calls destructors
 * for all local objects, including this guard.
 *
 * WITHOUT RAII (manual resource management):
 *   conn = pool.acquire();
 *   try {
 *       do_work(conn);      // If this throws...
 *       pool.release(conn); // ...this line is SKIPPED → connection LEAKED!
 *   } catch (...) {
 *       pool.release(conn); // Must duplicate release code
 *       throw;
 *   }
 *
 * WITH RAII (automatic):
 *   ConnectionGuard guard(pool);  // Acquires connection
 *   do_work(guard.id());          // If this throws, guard's destructor still runs
 *   // Connection automatically returned when guard goes out of scope
 *
 * ANALOGY: This is exactly how std::lock_guard works for mutexes,
 * std::unique_ptr for heap memory, and std::fstream for file handles.
 */
class Database;  // Forward declaration

class ConnectionGuard {
public:
    ConnectionGuard(Database& db, int conn_id);
    ~ConnectionGuard();

    // Non-copyable (connections are exclusive resources)
    ConnectionGuard(const ConnectionGuard&) = delete;
    ConnectionGuard& operator=(const ConnectionGuard&) = delete;

    // Movable (for returning from functions)
    ConnectionGuard(ConnectionGuard&& other) noexcept;
    ConnectionGuard& operator=(ConnectionGuard&& other) noexcept;

    int id() const { return conn_id_; }

private:
    Database* db_;
    int conn_id_;
    bool active_;
};

/**
 * Database — Simulated In-Memory Relational Database
 *
 * ARCHITECTURE:
 *   ┌─────────────────────────────────────────────────────────────────┐
 *   │                     Connection Pool                             │
 *   │  ┌────┐ ┌────┐ ┌────┐ ... ┌────┐                              │
 *   │  │ C0 │ │ C1 │ │ C2 │     │ CN │   (N = DB_POOL_SIZE)         │
 *   │  └────┘ └────┘ └────┘     └────┘                              │
 *   ├─────────────────────────────────────────────────────────────────┤
 *   │                     Table Storage                               │
 *   │  users_  │  markets_  │  portfolios_  │  trades_  │  orders_   │
 *   │  (map)   │  (map)     │  (map)        │  (vector) │  (map)     │
 *   ├─────────────────────────────────────────────────────────────────┤
 *   │                     Lock Manager                                │
 *   │  users_mutex_ │ markets_mutex_ │ ... │ user_row_locks_         │
 *   │  (table-level) │ (table-level) │     │ (row-level per user)    │
 *   └─────────────────────────────────────────────────────────────────┘
 */
class Database {
public:
    Database();

    // ── Connection Pool ──────────────────────────────────────────────

    /**
     * Acquire a database connection from the pool.
     *
     * BLOCKING SEMANTICS:
     * If all connections are in use, the calling thread BLOCKS on the
     * condition variable until another thread releases a connection.
     * This is the classic BOUNDED BUFFER / PRODUCER-CONSUMER pattern.
     *
     * STARVATION: In theory, a thread could be indefinitely starved if
     * other threads keep acquiring connections before it wakes up.
     * Production pools use FIFO queuing (e.g., a semaphore) to ensure
     * fairness. Our condition_variable::notify_one() uses the OS
     * scheduler's thread selection, which is approximately fair.
     */
    ConnectionGuard acquire_connection();

    /**
     * Return a connection to the pool. Called by ConnectionGuard's destructor.
     */
    void release_connection(int conn_id);

    // ── User Operations ──────────────────────────────────────────────

    uint64_t create_user(const std::string& username, int64_t initial_balance);
    User*    get_user(uint64_t user_id);

    // ── Market Operations ────────────────────────────────────────────

    uint64_t                    create_market(Market market);
    Market*                     get_market(uint64_t market_id);
    void                        transition_market_state(uint64_t market_id, MarketState from, MarketState to);
    std::vector<MarketSummary>  get_all_markets_sorted_by_volume();

    // ── Order Operations ─────────────────────────────────────────────

    /**
     * Place an order and atomically reserve the buyer's funds.
     *
     * LOST UPDATE PREVENTION:
     * ───────────────────────
     * Without proper locking, two concurrent BUY orders could both
     * read the same balance (say $100), both conclude they can afford
     * a $60 purchase, and both debit — leaving balance at -$20.
     *
     * The Lost Update anomaly:
     *   Thread A: READ balance = 100
     *   Thread B: READ balance = 100      ← stale read!
     *   Thread A: WRITE balance = 100 - 60 = 40
     *   Thread B: WRITE balance = 100 - 60 = 40  ← WRONG! Should be -20 (rejected)
     *
     * SOLUTION: We acquire the user's ROW LOCK before reading the balance.
     * This ensures the read-check-write sequence is atomic (no interleaving).
     * In SQL: SELECT balance FROM users WHERE id=? FOR UPDATE;
     */
    uint64_t place_order_reserve_funds(Order& order);

    Order*   get_order(uint64_t order_id);

    /**
     * Cancel an order and refund reserved funds.
     */
    void cancel_order_refund(uint64_t order_id);

    // ── Trade Execution (ACID Transaction) ───────────────────────────

    /**
     * Execute a trade — the CRITICAL ACID TRANSACTION.
     *
     * This is the most important method in the entire system.
     * See the .cpp file for extensive documentation.
     */
    void execute_trade(const Trade& trade, int32_t total_cost_cents);
    void execute_trade(const Trade& trade);

    // ── Portfolio Operations ─────────────────────────────────────────

    Portfolio& get_or_create_portfolio(uint64_t user_id, uint64_t market_id);
    std::vector<Portfolio> get_portfolios_for_market(uint64_t market_id);

    // ── Resolution Payouts ───────────────────────────────────────────

    /**
     * Credit a user's balance during market resolution.
     * Uses row-level locking for thread safety.
     */
    void credit_user(uint64_t user_id, int64_t amount);

    // ── Query Operations ─────────────────────────────────────────────

    std::vector<Trade> get_recent_trades(size_t count = 20);

private:
    // ── Table Storage ────────────────────────────────────────────────
    std::unordered_map<uint64_t, User>      users_;
    std::unordered_map<uint64_t, Market>     markets_;
    std::unordered_map<std::pair<uint64_t, uint64_t>, Portfolio, PairHash> portfolios_;
    std::vector<Trade>                       trades_;
    std::unordered_map<uint64_t, Order>      orders_;
    std::vector<LedgerEntry>                 ledger_entries_;

    // ── Table-Level Locks ────────────────────────────────────────────
    std::mutex users_mutex_;
    std::mutex markets_mutex_;
    std::mutex portfolios_mutex_;
    std::mutex trades_mutex_;
    std::mutex orders_mutex_;
    std::mutex ledger_mutex_;

    // ── Row-Level Locks (per user_id) ────────────────────────────────
    /**
     * ROW-LEVEL LOCKING: One mutex per user row.
     *
     * WHY unique_ptr<mutex>?
     * std::mutex is non-movable and non-copyable (it wraps a kernel object
     * — a futex on Linux, a CRITICAL_SECTION on Windows). Storing it in
     * a container requires indirection via unique_ptr, which is heap-allocated
     * but avoids the copy/move restriction.
     *
     * ALTERNATIVE: A striped lock array (e.g., 64 mutexes, hash user_id % 64).
     * This reduces memory overhead but increases false contention (two unrelated
     * users hashing to the same stripe block each other). For our scale,
     * per-row locks are acceptable.
     */
    std::unordered_map<uint64_t, std::unique_ptr<std::mutex>> user_row_locks_;
    std::mutex user_row_locks_map_mutex_;

    /**
     * Get or create a row-level mutex for a specific user.
     * The map itself is protected by user_row_locks_map_mutex_.
     */
    std::mutex& get_user_row_lock(uint64_t user_id);

    // ── Connection Pool ──────────────────────────────────────────────
    std::queue<int>             available_connections_;
    std::mutex                  pool_mutex_;
    std::condition_variable     pool_cv_;

    // ── ID Generators ────────────────────────────────────────────────
    /**
     * Atomic counters for generating unique IDs.
     *
     * WHY ATOMIC? Multiple threads call create_user(), create_market(), etc.
     * concurrently. std::atomic<uint64_t>::fetch_add(1) is a single
     * hardware instruction (LOCK XADD on x86), much cheaper than acquiring
     * a mutex just to increment a counter. This is a textbook case for
     * lock-free programming: the operation is a single atomic RMW.
     */
    std::atomic<uint64_t> next_user_id_{1};
    std::atomic<uint64_t> next_market_id_{1};
    std::atomic<uint64_t> next_order_id_{1};
    std::atomic<uint64_t> next_trade_id_{1};
    std::atomic<uint64_t> next_ledger_id_{1};
};

} // namespace pm
