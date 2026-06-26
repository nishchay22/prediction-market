#include "database.hpp"
#include <algorithm>

namespace pm {

// ============================================================================
// ConnectionGuard Implementation
// ============================================================================

ConnectionGuard::ConnectionGuard(Database& db, int conn_id)
    : db_(&db), conn_id_(conn_id), active_(true) {}

ConnectionGuard::~ConnectionGuard() {
    if (active_ && db_) {
        db_->release_connection(conn_id_);
    }
}

ConnectionGuard::ConnectionGuard(ConnectionGuard&& other) noexcept
    : db_(other.db_), conn_id_(other.conn_id_), active_(other.active_) {
    other.active_ = false;
}

ConnectionGuard& ConnectionGuard::operator=(ConnectionGuard&& other) noexcept {
    if (this != &other) {
        if (active_ && db_) db_->release_connection(conn_id_);
        db_ = other.db_;
        conn_id_ = other.conn_id_;
        active_ = other.active_;
        other.active_ = false;
    }
    return *this;
}

// ============================================================================
// Database Implementation
// ============================================================================

Database::Database() {
    // Initialize connection pool
    for (int i = 0; i < config::DB_POOL_SIZE; ++i) {
        available_connections_.push(i);
    }
}

// ── Connection Pool ──────────────────────────────────────────────

ConnectionGuard Database::acquire_connection() {
    std::unique_lock<std::mutex> lock(pool_mutex_);
    pool_cv_.wait(lock, [this]() { return !available_connections_.empty(); });
    int conn_id = available_connections_.front();
    available_connections_.pop();
    return ConnectionGuard(*this, conn_id);
}

void Database::release_connection(int conn_id) {
    std::lock_guard<std::mutex> lock(pool_mutex_);
    available_connections_.push(conn_id);
    pool_cv_.notify_one();
}

// ── Lock Manager ────────────────────────────────────────────────

std::mutex& Database::get_user_row_lock(uint64_t user_id) {
    std::lock_guard<std::mutex> lock(user_row_locks_map_mutex_);
    if (user_row_locks_.find(user_id) == user_row_locks_.end()) {
        user_row_locks_[user_id] = std::make_unique<std::mutex>();
    }
    return *user_row_locks_[user_id];
}

// ── User Operations ──────────────────────────────────────────────

uint64_t Database::create_user(const std::string& username, int64_t initial_balance) {
    auto conn = acquire_connection();
    uint64_t user_id = next_user_id_++;
    
    User user;
    user.id = user_id;
    user.username = username;
    user.balance_cents = initial_balance;

    {
        std::lock_guard<std::mutex> lock(users_mutex_);
        users_[user_id] = std::move(user);
    }

    if (initial_balance > 0) {
        LedgerEntry entry;
        entry.id = next_ledger_id_++;
        entry.user_id = user_id;
        entry.market_id = 0; // system deposit
        entry.type = LedgerEntryType::DEPOSIT;
        entry.amount_cents = initial_balance;
        entry.created_at = std::chrono::system_clock::now();
        
        std::lock_guard<std::mutex> lock(ledger_mutex_);
        ledger_entries_.push_back(entry);
    }

    return user_id;
}

User* Database::get_user(uint64_t user_id) {
    auto conn = acquire_connection();
    std::lock_guard<std::mutex> lock(users_mutex_);
    auto it = users_.find(user_id);
    return it != users_.end() ? &it->second : nullptr;
}

// ── Market Operations ────────────────────────────────────────────

uint64_t Database::create_market(Market market) {
    auto conn = acquire_connection();
    uint64_t market_id = next_market_id_++;
    market.id = market_id;

    std::lock_guard<std::mutex> lock(markets_mutex_);
    markets_[market_id] = std::move(market);
    return market_id;
}

Market* Database::get_market(uint64_t market_id) {
    auto conn = acquire_connection();
    std::lock_guard<std::mutex> lock(markets_mutex_);
    auto it = markets_.find(market_id);
    return it != markets_.end() ? &it->second : nullptr;
}

void Database::transition_market_state(uint64_t market_id, MarketState from, MarketState to) {
    auto conn = acquire_connection();
    std::lock_guard<std::mutex> lock(markets_mutex_);
    auto it = markets_.find(market_id);
    if (it != markets_.end() && it->second.state == from) {
        it->second.state = to;
    }
}

std::vector<MarketSummary> Database::get_all_markets_sorted_by_volume() {
    auto conn = acquire_connection();
    std::vector<MarketSummary> result;

    {
        std::lock_guard<std::mutex> lock(markets_mutex_);
        for (const auto& [id, market] : markets_) {
            MarketSummary sum;
            sum.id = market.id;
            sum.title = market.title;
            sum.state = market.state;
            sum.yes_price = market.initial_yes_price; // Mocked - realistically needs last trade price
            sum.no_price = 100 - sum.yes_price;
            sum.volume = market.total_volume.load();
            sum.creator_id = market.creator_id;
            sum.created_at = market.created_at;
            sum.ipo_end_time = market.ipo_end_time;
            result.push_back(sum);
        }
    }

    std::sort(result.begin(), result.end(), [](const MarketSummary& a, const MarketSummary& b) {
        return a.volume > b.volume;
    });

    return result;
}

// ── Order Operations ─────────────────────────────────────────────

uint64_t Database::place_order_reserve_funds(Order& order) {
    auto conn = acquire_connection();
    
    order.id = next_order_id_++;
    int64_t cost_cents = static_cast<int64_t>(order.price_cents) * order.quantity;

    // ROW-LEVEL LOCK
    std::lock_guard<std::mutex> row_lock(get_user_row_lock(order.user_id));

    User* u = nullptr;
    {
        std::lock_guard<std::mutex> lock(users_mutex_);
        auto it = users_.find(order.user_id);
        if (it != users_.end()) u = &it->second;
    }

    if (!u) return 0; // User not found
    
    // Check balance
    if (u->balance_cents < cost_cents) {
        return 0; // Insufficient funds
    }

    // Reserve funds
    u->balance_cents -= cost_cents;

    // Save order
    {
        std::lock_guard<std::mutex> lock(orders_mutex_);
        orders_[order.id] = order;
    }

    return order.id;
}

// ── Trade Execution (ACID) ──────────────────────────────────────────

void Database::execute_trade(const Trade& trade, int32_t total_cost_cents) {
    auto conn = acquire_connection();

    // DEADLOCK AVOIDANCE: Lock lower user ID first
    uint64_t first_id = std::min(trade.buyer_id, trade.seller_id);
    uint64_t second_id = std::max(trade.buyer_id, trade.seller_id);

    std::lock_guard<std::mutex> lock1(get_user_row_lock(first_id));
    std::unique_lock<std::mutex> lock2;
    if (first_id != second_id) {
        lock2 = std::unique_lock<std::mutex>(get_user_row_lock(second_id));
    }

    // Atomicity block (pseudo-transaction)
    try {
        User* buyer = nullptr;
        User* seller = nullptr;

        {
            std::lock_guard<std::mutex> users_lock(users_mutex_);
            buyer = &users_[trade.buyer_id];
            seller = &users_[trade.seller_id];
        }

        // We already reserved buyer's funds at order placement, so no debit here for buyer.
        // But the seller receives money:
        seller->balance_cents += total_cost_cents;

        // Portfolio updates
        Portfolio& buyer_p = get_or_create_portfolio(buyer->id, trade.market_id);
        Portfolio& seller_p = get_or_create_portfolio(seller->id, trade.market_id);

        {
            std::lock_guard<std::mutex> p_lock(portfolios_mutex_);
            if (trade.side == Side::YES) {
                buyer_p.yes_shares += trade.quantity;
                seller_p.yes_shares -= trade.quantity;
            } else {
                buyer_p.no_shares += trade.quantity;
                seller_p.no_shares -= trade.quantity;
            }
        }

        // Write trade record
        {
            std::lock_guard<std::mutex> trades_lock(trades_mutex_);
            trades_.push_back(trade);
        }

        // Update total market volume (atomic)
        Market* market = get_market(trade.market_id);
        if (market) market->total_volume.fetch_add(trade.quantity);

        // Write ledger entries
        LedgerEntry entry1, entry2;
        entry1.id = next_ledger_id_++;
        entry1.user_id = buyer->id;
        entry1.market_id = trade.market_id;
        entry1.type = LedgerEntryType::TRADE_DEBIT;
        entry1.amount_cents = -total_cost_cents;
        entry1.created_at = std::chrono::system_clock::now();

        entry2.id = next_ledger_id_++;
        entry2.user_id = seller->id;
        entry2.market_id = trade.market_id;
        entry2.type = LedgerEntryType::TRADE_CREDIT;
        entry2.amount_cents = total_cost_cents;
        entry2.created_at = std::chrono::system_clock::now();

        {
            std::lock_guard<std::mutex> ledger_lock(ledger_mutex_);
            ledger_entries_.push_back(entry1);
            ledger_entries_.push_back(entry2);
        }

        // Commit (locks release via RAII)
    } catch (...) {
        // Rollback would happen here in a real DB
        std::cerr << "Transaction failed during trade execution!" << std::endl;
        throw;
    }
}

// ── Portfolio Operations ─────────────────────────────────────────

Portfolio& Database::get_or_create_portfolio(uint64_t user_id, uint64_t market_id) {
    std::lock_guard<std::mutex> lock(portfolios_mutex_);
    auto pair = std::make_pair(user_id, market_id);
    if (portfolios_.find(pair) == portfolios_.end()) {
        portfolios_[pair] = Portfolio{user_id, market_id, 0, 0};
    }
    return portfolios_[pair];
}

std::vector<Portfolio> Database::get_portfolios_for_market(uint64_t market_id) {
    auto conn = acquire_connection();
    std::lock_guard<std::mutex> lock(portfolios_mutex_);
    std::vector<Portfolio> res;
    for (const auto& [pair, port] : portfolios_) {
        if (pair.second == market_id) res.push_back(port);
    }
    return res;
}

// ── Resolution Payouts ───────────────────────────────────────────

void Database::credit_user(uint64_t user_id, int64_t amount) {
    auto conn = acquire_connection();
    std::lock_guard<std::mutex> lock(get_user_row_lock(user_id));
    std::lock_guard<std::mutex> users_lock(users_mutex_);
    users_[user_id].balance_cents += amount;
}

// ── Extra Stubs ──────────────────────────────────────────────────

void Database::execute_trade(const Trade& trade) {
    int32_t cost = trade.price_cents * trade.quantity;
    execute_trade(trade, cost);
}

} // namespace pm
