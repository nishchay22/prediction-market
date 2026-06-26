/**
 * ============================================================================
 *  types.hpp — Core Data Structures for the Prediction Market Engine
 * ============================================================================
 *
 *  EDUCATIONAL NOTE: These types form the shared vocabulary of our concurrent
 *  system. In OS terms, these are the data that will live in SHARED MEMORY
 *  regions accessible by multiple threads. The design of these structures
 *  directly impacts cache-line behavior and false sharing.
 *
 *  DESIGN PRINCIPLE: All monetary values are stored as integers (cents) to
 *  avoid floating-point precision errors — a fundamental rule in financial
 *  systems engineering.
 *
 * ============================================================================
 */

#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>
#include <atomic>

namespace pm {

// ============================================================================
//  ENUMERATIONS
// ============================================================================

/**
 * Side represents the prediction outcome a share is tied to.
 * In a binary prediction market: 1 YES share + 1 NO share = $1.00
 * This is the fundamental AMM (Automated Market Maker) invariant.
 */
enum class Side : uint8_t {
    YES = 0,
    NO  = 1
};

/**
 * Direction of the order — are we buying or selling shares?
 * BUY  = "I want to acquire shares at this price or better"
 * SELL = "I want to dispose of shares at this price or better"
 */
enum class Direction : uint8_t {
    BUY  = 0,
    SELL = 1
};

/**
 * Order lifecycle states.
 * 
 * STATE MACHINE:
 *   PENDING ──► PARTIAL ──► FILLED
 *      │                       
 *      └──────► CANCELLED     
 *
 * CONCURRENCY NOTE: Order status transitions must be atomic. We use
 * std::atomic<OrderStatus> in the order book to prevent torn reads
 * when one thread is matching and another is reading the book.
 */
enum class OrderStatus : uint8_t {
    PENDING   = 0,  // Newly placed, no fills yet
    PARTIAL   = 1,  // Some quantity filled, remainder on the book
    FILLED    = 2,  // Fully executed, removed from the book
    CANCELLED = 3   // User-cancelled or system-cancelled
};

/**
 * Market lifecycle states — including the IPO phase.
 *
 * STATE MACHINE:
 *   IPO ──► OPEN ──► CLOSED ──► RESOLVED_YES
 *                       │
 *                       └──────► RESOLVED_NO
 *
 * IPO PHASE: Creator sets up the market with initial parameters.
 *   - During IPO, only the creator can set initial odds and liquidity
 *   - Once IPO duration expires, market transitions to OPEN automatically
 *   - A background timer thread monitors IPO expirations
 *
 * OPEN PHASE: Public trading. The matching engine processes all orders.
 * CLOSED: No new orders accepted. Awaiting resolution.
 * RESOLVED_*: Outcome determined. Payout phase begins.
 */
enum class MarketState : uint8_t {
    IPO          = 0,   // Initial Public Offering — creator setup phase
    OPEN         = 1,   // Public trading active
    CLOSED       = 2,   // Trading halted, awaiting resolution
    RESOLVED_YES = 3,   // YES holders win, paid $1.00 per share
    RESOLVED_NO  = 4    // NO holders win, paid $1.00 per share
};

// ============================================================================
//  CORE STRUCTURES
// ============================================================================

/**
 * Order — A single buy or sell instruction from a user.
 *
 * MEMORY LAYOUT NOTE: Fields are ordered by descending alignment to
 * minimize struct padding. On x86-64, this struct fits in ~64 bytes
 * (one cache line), which is critical for the order book's cache
 * performance when iterating through price levels.
 *
 * CONCURRENCY NOTE: Once an Order is placed into the order book's
 * priority queue, its `filled_quantity` and `status` may be modified
 * by the matching engine thread while reader threads snapshot the book.
 * These fields must be accessed atomically or under appropriate locks.
 */
struct Order {
    uint64_t    id;                 // Globally unique order ID
    uint64_t    market_id;          // Which market this order belongs to
    uint64_t    user_id;            // Who placed this order
    int32_t     price_cents;        // Price in cents [1, 99] — the AMM range
    int32_t     quantity;           // Total shares requested
    int32_t     filled_quantity;    // Shares already matched
    Side        side;               // YES or NO
    Direction   direction;          // BUY or SELL
    OrderStatus status;             // Current lifecycle state

    // High-resolution timestamp for price-time priority ordering.
    // MATCHING RULE: At the same price, earlier orders get filled first.
    std::chrono::steady_clock::time_point timestamp;

    // Computed helpers
    int32_t remaining() const { return quantity - filled_quantity; }
    bool is_active() const {
        return status == OrderStatus::PENDING || status == OrderStatus::PARTIAL;
    }
};

/**
 * Trade — A completed match between a buy order and a sell order.
 *
 * INVARIANT: For every trade, the buyer pays `price_cents * quantity` cents,
 * and the seller receives that amount. The system takes no spread.
 *
 * DBMS NOTE: Every Trade generates exactly 4 ledger entries:
 *   1. Buyer:  -price_cents * quantity  (cash out)
 *   2. Buyer:  +quantity shares         (asset in)
 *   3. Seller: +price_cents * quantity  (cash in)
 *   4. Seller: -quantity shares         (asset out)
 * This double-entry bookkeeping is enforced in the ACID transaction.
 */
struct Trade {
    uint64_t    id;
    uint64_t    market_id;
    uint64_t    buyer_order_id;
    uint64_t    seller_order_id;
    uint64_t    buyer_id;
    uint64_t    seller_id;
    Side        side;               // Which side was traded
    int32_t     price_cents;        // Execution price
    int32_t     quantity;           // Number of shares traded

    std::chrono::system_clock::time_point executed_at;
};

/**
 * Market — A prediction question that users can trade on.
 *
 * EXAMPLE: "Will Bitcoin exceed $100k by Dec 2025?"
 *   - YES shares trade at current market-implied probability
 *   - NO shares trade at (100 - YES_price) cents
 *
 * VOLUME TRACKING: `total_volume` is incremented atomically on every trade.
 * The "Trending Markets" panel sorts by this field to surface high-activity bets.
 *
 * IPO FLOW:
 *   1. Creator calls POST /markets with title, description, ipo_duration_seconds
 *   2. Market enters IPO state with initial_yes_price (e.g., 50 = 50/50 odds)
 *   3. Timer thread transitions market to OPEN after ipo_duration expires
 *   4. Public trading begins
 */
struct Market {
    uint64_t    id;
    std::string title;
    std::string description;
    uint64_t    creator_id;
    MarketState state;
    int32_t     initial_yes_price;  // IPO starting price for YES shares [1, 99]

    // Atomic volume counter — updated by matching engine threads.
    // CONCURRENCY NOTE: We use std::atomic to avoid needing a mutex
    // for simple increment operations. This is a classic use case for
    // lock-free programming — when the operation is a single atomic RMW.
    std::atomic<int64_t> total_volume{0};

    std::chrono::system_clock::time_point created_at;
    std::chrono::system_clock::time_point ipo_end_time;

    // Non-copyable due to atomic — use move semantics
    Market() = default;
    Market(Market&& other) noexcept
        : id(other.id), title(std::move(other.title)),
          description(std::move(other.description)),
          creator_id(other.creator_id), state(other.state),
          initial_yes_price(other.initial_yes_price),
          total_volume(other.total_volume.load()),
          created_at(other.created_at), ipo_end_time(other.ipo_end_time) {}
    Market& operator=(Market&& other) noexcept {
        if (this != &other) {
            id = other.id;
            title = std::move(other.title);
            description = std::move(other.description);
            creator_id = other.creator_id;
            state = other.state;
            initial_yes_price = other.initial_yes_price;
            total_volume.store(other.total_volume.load());
            created_at = other.created_at;
            ipo_end_time = other.ipo_end_time;
        }
        return *this;
    }
};

/**
 * User — Account with a fiat balance.
 *
 * DBMS NOTE: The `balance_cents` field is the most contended row in the
 * entire database. Every trade requires locking the buyer's AND seller's
 * user rows. This is where SELECT ... FOR UPDATE is critical.
 */
struct User {
    uint64_t    id;
    std::string username;
    int64_t     balance_cents;      // Can go to zero but NEVER negative
};

/**
 * Portfolio — A user's share holdings in a specific market.
 *
 * INVARIANT: yes_shares >= 0 AND no_shares >= 0 at all times.
 * A user with both YES and NO shares has a hedged position.
 * At resolution: winning shares pay $1.00 each, losing shares become worthless.
 */
struct Portfolio {
    uint64_t    user_id;
    uint64_t    market_id;
    int32_t     yes_shares;
    int32_t     no_shares;
};

// ============================================================================
//  VIEW STRUCTURES (for API responses / WebSocket broadcasts)
// ============================================================================

/**
 * OrderBookLevel — Aggregated view of a single price level.
 * Used for displaying depth in the UI order book component.
 */
struct OrderBookLevel {
    int32_t price_cents;
    int32_t total_quantity;     // Sum of remaining() across all orders at this price
    int32_t order_count;        // Number of distinct orders at this price
};

/**
 * OrderBookSnapshot — Complete point-in-time view of a market's order book.
 *
 * READERS-WRITERS NOTE: This snapshot is generated while holding a
 * std::shared_lock (read lock). Multiple WebSocket broadcast threads
 * can generate snapshots concurrently without blocking each other.
 * Only the matching engine (writer) needs exclusive access.
 */
struct OrderBookSnapshot {
    uint64_t market_id;
    std::vector<OrderBookLevel> bids;   // Sorted descending by price
    std::vector<OrderBookLevel> asks;   // Sorted ascending by price
    double   last_trade_price;          // Most recent execution price
    int64_t  volume;                    // Total shares traded in this market
};

/**
 * MarketSummary — Compact market info for the dashboard and trending panel.
 */
struct MarketSummary {
    uint64_t    id;
    std::string title;
    MarketState state;
    int32_t     yes_price;      // Current best YES bid or last trade price
    int32_t     no_price;       // 100 - yes_price
    int64_t     volume;         // Total volume for ranking
    uint64_t    creator_id;
    std::chrono::system_clock::time_point created_at;
    std::chrono::system_clock::time_point ipo_end_time;
};

/**
 * LedgerEntry — Audit trail for all balance changes.
 *
 * DBMS NOTE: This implements double-entry bookkeeping. For every
 * monetary movement, there is a corresponding inverse entry.
 * The SUM of all ledger entries for a user must equal their balance.
 * This provides a fully auditable financial trail.
 */
enum class LedgerEntryType : uint8_t {
    DEPOSIT       = 0,
    WITHDRAWAL    = 1,
    TRADE_DEBIT   = 2,  // Buying shares (money out)
    TRADE_CREDIT  = 3,  // Selling shares (money in)
    PAYOUT        = 4,  // Market resolution winnings
    REFUND        = 5   // Order cancellation refund
};

struct LedgerEntry {
    uint64_t        id;
    uint64_t        user_id;
    uint64_t        market_id;
    LedgerEntryType type;
    int64_t         amount_cents;   // Positive = credit, Negative = debit
    std::chrono::system_clock::time_point created_at;
};

} // namespace pm
