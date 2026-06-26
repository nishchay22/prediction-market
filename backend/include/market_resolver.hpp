/**
 * ============================================================================
 *  market_resolver.hpp — Market Resolution with Deadlock Avoidance
 * ============================================================================
 *
 *  DBMS CONCEPT: DEADLOCK AVOIDANCE VIA TOTAL ORDERING
 *  ====================================================
 *
 *  When a prediction market's outcome is determined, we must:
 *    1. Cancel all open orders (refund reserved funds)
 *    2. Pay out winning shareholders ($1.00 per winning share)
 *    3. Zero out all portfolios for this market
 *
 *  THE DEADLOCK RISK:
 *  ──────────────────
 *  If two markets are resolved simultaneously, their resolution threads
 *  may lock user rows in different orders:
 *
 *    Thread 1 (resolving Market A):
 *      lock(User 5) → lock(User 3) → ... WAITS for User 3
 *                                           ↑
 *    Thread 2 (resolving Market B):          │
 *      lock(User 3) → lock(User 5) → ... WAITS for User 5
 *                                           ↑
 *                                     CIRCULAR WAIT = DEADLOCK!
 *
 *  THE FOUR COFFMAN CONDITIONS (Necessary for deadlock):
 *  ─────────────────────────────────────────────────────
 *  All four must hold simultaneously for deadlock to occur:
 *
 *    1. MUTUAL EXCLUSION:
 *       User row locks are exclusive — only one thread can hold a user's
 *       lock at a time. This is inherent to our row-level locking design.
 *       (We can't make balance updates non-exclusive — that would allow
 *       Lost Updates.)
 *
 *    2. HOLD AND WAIT:
 *       A thread that holds User A's lock may request User B's lock while
 *       still holding A's. This is how our batch processing works — we
 *       process multiple users in sequence, holding each lock briefly.
 *
 *    3. NO PREEMPTION:
 *       We cannot forcibly take a lock away from a thread. The thread must
 *       voluntarily release it. (Unlike CPU preemption, mutex preemption
 *       would corrupt data — the thread might be mid-update.)
 *
 *    4. CIRCULAR WAIT:
 *       Thread 1 holds User A, wants User B. Thread 2 holds User B, wants
 *       User A. A cycle forms in the resource allocation graph.
 *
 *  OUR SOLUTION: BREAK CONDITION #4 (Circular Wait Prevention)
 *  ───────────────────────────────────────────────────────────
 *  We impose a TOTAL ORDER on lock acquisition: always lock users in
 *  ascending user_id order. This makes cycles in the wait-for graph
 *  IMPOSSIBLE by construction.
 *
 *  PROOF (by contradiction):
 *    Assume a cycle exists: T1 waits for T2 which waits for T3 ... waits for T1.
 *    T1 holds lock on user U_a, waits for U_b → U_a < U_b (total ordering).
 *    T2 holds lock on U_b, waits for U_c → U_b < U_c.
 *    ...
 *    Tn holds lock on U_x, waits for U_a → U_x < U_a.
 *    But: U_a < U_b < U_c < ... < U_x < U_a → U_a < U_a. CONTRADICTION.
 *    Therefore, no cycle can exist. QED.
 *
 *  COMPARISON WITH OTHER DEADLOCK STRATEGIES:
 *  ──────────────────────────────────────────
 *
 *  ┌───────────────────┬──────────────────────────────────────────────────────┐
 *  │ Strategy           │ Description                                         │
 *  ├───────────────────┼──────────────────────────────────────────────────────┤
 *  │ Total Ordering     │ Always acquire locks in a predefined order.         │
 *  │ (our approach)     │ Simple, no overhead, prevents circular wait.        │
 *  ├───────────────────┼──────────────────────────────────────────────────────┤
 *  │ Wait-Die           │ Older txn waits; younger txn aborts (dies) & retries│
 *  │ (timestamp-based)  │ Prevents deadlock but may cause starvation of young.│
 *  ├───────────────────┼──────────────────────────────────────────────────────┤
 *  │ Wound-Wait         │ Older txn preempts (wounds) younger; younger waits. │
 *  │ (timestamp-based)  │ Fewer restarts than wait-die for long transactions. │
 *  ├───────────────────┼──────────────────────────────────────────────────────┤
 *  │ 2PL (Two-Phase     │ Acquire all locks in growing phase; release all in  │
 *  │ Locking)           │ shrinking phase. Ensures serializability but can    │
 *  │                    │ still deadlock without ordering.                    │
 *  ├───────────────────┼──────────────────────────────────────────────────────┤
 *  │ Timeout-based      │ Abort transaction if lock not acquired within N ms. │
 *  │                    │ Simple but may cause unnecessary aborts.            │
 *  ├───────────────────┼──────────────────────────────────────────────────────┤
 *  │ Deadlock Detection │ Periodically check wait-for graph for cycles; abort │
 *  │ (victim selection) │ one transaction in the cycle. Used by InnoDB.       │
 *  └───────────────────┴──────────────────────────────────────────────────────┘
 *
 *  WHY TOTAL ORDERING IS BEST HERE:
 *  - We know all user IDs upfront (from the portfolio query).
 *  - Sorting is cheap: O(N log N) where N = users in this market.
 *  - No transaction restarts needed (unlike wait-die/wound-wait).
 *  - No timeout tuning needed (unlike timeout-based).
 *  - No runtime cycle detection overhead (unlike deadlock detection).
 *
 * ============================================================================
 */

#pragma once

#include "types.hpp"

#include <cstdint>
#include <vector>

namespace pm {

// Forward declarations
class Database;
class OrderBook;

/**
 * MarketResolver — Resolves prediction markets and distributes payouts.
 *
 * LIFECYCLE: Called once per market, when an authorized oracle determines
 * the outcome. After resolution, the market is in a terminal state
 * (RESOLVED_YES or RESOLVED_NO) and no further trading can occur.
 */
class MarketResolver {
public:
    MarketResolver(Database& db, OrderBook& order_book);

    /**
     * Resolve a market — determine the outcome and pay winners.
     *
     * @param market_id     The market to resolve.
     * @param winning_side  Which side won (YES or NO).
     *
     * ALGORITHM:
     *   1. Transition market state to RESOLVED_YES or RESOLVED_NO
     *   2. Cancel all open orders (refund reserved funds)
     *   3. Query all portfolios for this market
     *   4. SORT portfolios by user_id (DEADLOCK AVOIDANCE)
     *   5. Process payouts in batches of RESOLUTION_BATCH_SIZE
     *   6. Mark resolution complete
     *
     * See the .cpp file for the extensive deadlock avoidance commentary.
     */
    void resolve_market(uint64_t market_id, Side winning_side);

private:
    /**
     * Cancel all open orders for a market and refund reserved funds.
     *
     * This must be done BEFORE payouts to ensure:
     *   - No new trades execute after resolution begins
     *   - Users get their reserved funds back before payout calculation
     */
    void cancel_market_orders(uint64_t market_id);

    Database&  db_;
    OrderBook& order_book_;
};

} // namespace pm
