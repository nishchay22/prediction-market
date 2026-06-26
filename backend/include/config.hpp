/**
 * ============================================================================
 *  config.hpp — System Configuration Constants
 * ============================================================================
 *
 *  EDUCATIONAL NOTE (OS — Resource Limits & Tuning):
 *  These constants control the concurrency characteristics of the system.
 *  In production systems, these would be tuned based on hardware profiling:
 *    - THREAD_POOL_SIZE: Typically set to N_CPU_CORES for CPU-bound work,
 *      or 2*N_CORES for I/O-bound work (Amdahl's Law consideration).
 *    - TASK_QUEUE_CAPACITY: Bounded to prevent OOM under load spikes.
 *      This is the "bounded buffer" in the Producer-Consumer model.
 *    - DB_POOL_SIZE: Should match or slightly exceed thread pool size
 *      to avoid threads starving for DB connections.
 *
 * ============================================================================
 */

#pragma once

#include <cstdint>
#include <cstddef>

namespace pm::config {

// ============================================================================
//  THREAD POOL CONFIGURATION (OS: Producer-Consumer)
// ============================================================================

/**
 * Number of worker threads in the thread pool.
 *
 * TUNING RATIONALE: We use hardware_concurrency() at runtime, but default
 * to 8 threads. The matching engine is CPU-bound (priority queue operations,
 * comparisons), so we target 1 thread per physical core.
 *
 * AMDAHL'S LAW: If the serial fraction of our matching algorithm is ~5%,
 * then maximum speedup with 8 cores ≈ 1 / (0.05 + 0.95/8) ≈ 5.9x
 */
constexpr size_t THREAD_POOL_SIZE = 8;

/**
 * Maximum number of pending tasks in the bounded task queue.
 *
 * BOUNDED BUFFER (OS Concept):
 * This is the "N" in the bounded-buffer Producer-Consumer problem.
 * - If the queue is FULL, producers (HTTP handlers) BLOCK on the
 *   "not_full" condition variable until a consumer frees a slot.
 * - If the queue is EMPTY, consumers (worker threads) BLOCK on the
 *   "not_empty" condition variable until a producer adds a task.
 *
 * This prevents unbounded memory growth under traffic spikes (backpressure).
 * In production, you'd also track queue depth as a metric for auto-scaling.
 */
constexpr size_t TASK_QUEUE_CAPACITY = 10000;

// ============================================================================
//  DATABASE CONFIGURATION (DBMS: Connection Pooling)
// ============================================================================

/**
 * Number of database connections in the connection pool.
 *
 * CONNECTION POOLING (DBMS Concept):
 * Creating a new DB connection is expensive (~50-100ms for TCP + auth).
 * A connection pool pre-creates N connections and lends them to threads
 * on demand, using a mutex + condition_variable to manage the pool.
 *
 * SIZING: Should be ≥ THREAD_POOL_SIZE to avoid thread starvation.
 * PostgreSQL default max_connections = 100, so we stay well under.
 */
constexpr size_t DB_POOL_SIZE = 16;

// ============================================================================
//  MARKET CONFIGURATION
// ============================================================================

/**
 * AMM Invariant: YES_price + NO_price = 100 cents = $1.00
 * Price range for any share: [MIN_PRICE, MAX_PRICE]
 *
 * FINANCIAL MATH:
 *   - If YES trades at 73¢, the implied probability of YES = 73%
 *   - NO must then trade at 27¢ (100 - 73)
 *   - At resolution: winners get 100¢ per share, losers get 0¢
 *   - Example P&L: Buy YES at 73¢, outcome is YES → profit = 27¢/share
 */
constexpr int32_t MIN_PRICE_CENTS = 1;
constexpr int32_t MAX_PRICE_CENTS = 99;
constexpr int32_t FULL_PAYOUT_CENTS = 100;  // $1.00

/** Default IPO duration in seconds (5 minutes) */
constexpr int64_t DEFAULT_IPO_DURATION_SECS = 300;

/** Default initial YES price for new markets (50/50 odds) */
constexpr int32_t DEFAULT_INITIAL_YES_PRICE = 50;

// ============================================================================
//  MARKET RESOLUTION (DBMS: Deadlock Avoidance)
// ============================================================================

/**
 * Batch size for market resolution payouts.
 *
 * DEADLOCK AVOIDANCE (DBMS Concept):
 * When resolving a market, we must credit thousands of users atomically.
 * Processing ALL users in one giant transaction would:
 *   1. Hold row locks for too long (blocking other trades)
 *   2. Risk deadlocks with concurrent trade transactions
 *
 * SOLUTION: Process in sorted batches of RESOLUTION_BATCH_SIZE users.
 * Each batch is its own transaction, committed before starting the next.
 * Within each batch, users are processed in ascending user_id order
 * (deterministic total ordering → breaks circular-wait condition).
 */
constexpr size_t RESOLUTION_BATCH_SIZE = 100;

// ============================================================================
//  NETWORKING
// ============================================================================

constexpr uint16_t HTTP_PORT      = 8080;
constexpr uint16_t WEBSOCKET_PORT = 8081;

/** Maximum WebSocket message size (64 KB) */
constexpr size_t MAX_WS_MESSAGE_SIZE = 65536;

/** Order book snapshot broadcast interval (milliseconds) */
constexpr int64_t BROADCAST_INTERVAL_MS = 100;

// ============================================================================
//  LOCK-FREE QUEUE
// ============================================================================

/**
 * Lock-free queue node pool size.
 *
 * MEMORY MANAGEMENT (OS Concept):
 * Lock-free data structures cannot use standard new/delete (which use
 * global mutexes internally). We pre-allocate a pool of nodes to avoid
 * heap allocation on the hot path. This is a form of SLAB ALLOCATION.
 */
constexpr size_t LOCK_FREE_QUEUE_CAPACITY = 16384;  // Must be power of 2

} // namespace pm::config
