-- ============================================================================
-- FILE: 001_schema.sql
-- PURPOSE: PostgreSQL DDL for a Prediction Market platform
-- AUTHOR: Auto-generated for DBMS educational demonstration
-- ============================================================================
--
-- ┌─────────────────────────────────────────────────────────────────────────┐
-- │                    DATABASE DESIGN PHILOSOPHY                          │
-- │                                                                       │
-- │  This schema follows Codd's 12 Rules for relational databases and     │
-- │  demonstrates the three fundamental integrity constraints:            │
-- │                                                                       │
-- │  1. DOMAIN INTEGRITY   — CHECK constraints, data types                │
-- │  2. ENTITY INTEGRITY   — PRIMARY KEYs, NOT NULL on PKs               │
-- │  3. REFERENTIAL INTEGRITY — FOREIGN KEYs (REFERENCES)                │
-- │                                                                       │
-- │  Every table is annotated with its Normal Form compliance:            │
-- │  - 1NF: Atomic values, no repeating groups                           │
-- │  - 2NF: No partial dependencies (all non-key attributes depend on    │
-- │          the ENTIRE primary key)                                      │
-- │  - 3NF: No transitive dependencies (non-key attributes depend ONLY   │
-- │          on the primary key, not on other non-key attributes)         │
-- │                                                                       │
-- │  Index selections are justified with B+ tree theory and query         │
-- │  optimization rationale.                                              │
-- └─────────────────────────────────────────────────────────────────────────┘
--
-- DBMS CONCEPT: DDL (Data Definition Language)
-- DDL statements (CREATE, ALTER, DROP) modify the database CATALOG (metadata).
-- They are auto-committed in most DBMS implementations — you cannot ROLLBACK
-- a CREATE TABLE. PostgreSQL is an exception: DDL IS transactional here.
-- This means our entire schema creation is atomic if wrapped in a transaction.


-- ============================================================================
-- TABLE 1: users
-- ============================================================================
-- 
-- NORMAL FORM ANALYSIS:
--   1NF ✓ — Every column holds atomic (indivisible) values. 'username' is a
--           single string, not a comma-separated list. No repeating groups.
--   2NF ✓ — Primary key is a single column (id), so partial dependency is
--           impossible. 2NF violations only occur with COMPOSITE keys.
--   3NF ✓ — No transitive dependencies. 'balance_cents' depends on the user
--           (the PK), not on 'username'. 'created_at' depends on when the
--           row was inserted, which is a property of the entity itself.
--
-- DESIGN DECISIONS:
--   • balance_cents is BIGINT (not DECIMAL/NUMERIC) because all monetary
--     amounts are stored in CENTS. This avoids floating-point rounding errors
--     entirely. $100.00 = 10000 cents. This is standard practice in fintech.
--   • BIGSERIAL = BIGINT + auto-increment sequence. PostgreSQL implements
--     this via a SEQUENCE object. The sequence is crash-safe because it uses
--     WAL (Write-Ahead Logging) — the sequence increment is written to the
--     WAL before the transaction commits, ensuring no ID is reused after crash.
--
CREATE TABLE users (
    -- DBMS CONCEPT: SURROGATE KEY (system-generated, no business meaning)
    -- BIGSERIAL is syntactic sugar for:
    --   id BIGINT NOT NULL DEFAULT nextval('users_id_seq')
    -- The underlying SEQUENCE guarantees uniqueness even under concurrent inserts
    -- because nextval() is never rolled back (to prevent ID gaps from blocking).
    id          BIGSERIAL       PRIMARY KEY,

    -- DBMS CONCEPT: CANDIDATE KEY
    -- 'username' is a NATURAL KEY (has business meaning) and also a candidate key.
    -- We chose the surrogate 'id' as PRIMARY KEY for join performance (integer
    -- comparison is faster than string comparison in B+ tree traversals).
    -- UNIQUE constraint creates an implicit B+ tree index on 'username'.
    username    VARCHAR(50)     UNIQUE NOT NULL,

    -- DBMS CONCEPT: DOMAIN INTEGRITY CONSTRAINT (Codd's Rule)
    -- The CHECK constraint ensures balance_cents >= 0 at the STORAGE ENGINE level.
    -- Even if application code has a bug, the database will REJECT any UPDATE or
    -- INSERT that would make balance_cents negative. This is defense-in-depth.
    --
    -- WHY THIS MATTERS: Without this constraint, a race condition between two
    -- concurrent withdrawals could both read balance=100, both subtract 80,
    -- and set balance to 20 — but the user only had $1.00 (100 cents) total.
    -- The CHECK constraint causes the second transaction to fail with:
    --   ERROR: new row for relation "users" violates check constraint
    --
    -- This is a DOMAIN INTEGRITY constraint because it restricts the DOMAIN
    -- (set of legal values) for the balance_cents attribute.
    balance_cents BIGINT        NOT NULL DEFAULT 0,

    -- DBMS CONCEPT: DEFAULT VALUES
    -- NOW() returns the transaction's start time (not wall-clock time).
    -- All rows inserted in the same transaction get the SAME timestamp.
    -- TIMESTAMPTZ stores timezone-aware timestamps (internally as UTC epoch).
    created_at  TIMESTAMPTZ     DEFAULT NOW(),

    -- DOMAIN INTEGRITY: Enforce non-negative balance
    CONSTRAINT chk_users_balance_non_negative CHECK (balance_cents >= 0)
);

-- DBMS CONCEPT: COMMENT ON (Catalog Metadata)
-- PostgreSQL stores these in the pg_description system catalog table.
-- They are queryable via: SELECT obj_description('users'::regclass);
COMMENT ON TABLE users IS
    'Core user entity. Satisfies 3NF: no transitive dependencies. '
    'The balance_cents CHECK constraint is a DOMAIN INTEGRITY constraint '
    '(Codd''s Rule #10: Integrity Independence). The database enforces '
    'business rules independently of application code.';

COMMENT ON COLUMN users.balance_cents IS
    'Monetary balance in cents (avoids floating-point). '
    'CHECK >= 0 prevents overdraft at the storage engine level. '
    'This is the last line of defense against race conditions in concurrent trades.';


-- ============================================================================
-- TABLE 2: markets
-- ============================================================================
--
-- NORMAL FORM ANALYSIS:
--   1NF ✓ — All columns are atomic. 'state' is a single enum-like value,
--           not a set of states. 'title' is a single string.
--   2NF ✓ — Single-column PK (id), so no partial dependencies possible.
--   3NF ✓ — Could 'initial_yes_price' be derived from trades? No — it's the
--           INITIAL configuration set at market creation time. The current
--           price is derived from the order book (not stored here), so there
--           is no transitive dependency.
--
-- STATE MACHINE:
--   IPO → OPEN → CLOSED → RESOLVED_YES
--                       → RESOLVED_NO
--
--   The state CHECK constraint enforces the DOMAIN of valid states, but does
--   NOT enforce valid TRANSITIONS. Transition logic is in application code
--   or could be enforced via a TRIGGER (see 003_transactions.sql).
--
CREATE TABLE markets (
    id              BIGSERIAL       PRIMARY KEY,

    title           VARCHAR(255)    NOT NULL,
    description     TEXT,

    -- DBMS CONCEPT: REFERENTIAL INTEGRITY (Foreign Key)
    -- This FK creates a relationship: markets.creator_id → users.id
    -- PostgreSQL enforces:
    --   1. INSERT into markets: creator_id MUST exist in users.id (or be NULL)
    --   2. DELETE from users: if a user has markets, the DELETE is REJECTED
    --      (default ON DELETE NO ACTION / RESTRICT behavior)
    --   3. UPDATE users.id: similarly rejected if referenced
    --
    -- The FK does NOT automatically create an index on creator_id.
    -- PostgreSQL requires you to create one manually if you need fast lookups
    -- of "all markets created by user X". We omit it here because that query
    -- is infrequent in our workload.
    creator_id      BIGINT          REFERENCES users(id)
                                    ON DELETE RESTRICT
                                    ON UPDATE CASCADE,

    -- DBMS CONCEPT: ENTITY INTEGRITY via CHECK constraint
    -- Entity Integrity says: the primary key must be unique and NOT NULL
    -- (already enforced by PRIMARY KEY). But CHECK constraints on non-PK
    -- columns that define "what constitutes a valid entity" are ALSO entity
    -- integrity constraints. A market with state='INVALID' is not a valid entity.
    --
    -- This CHECK acts like a poor man's ENUM. We use VARCHAR + CHECK instead
    -- of PostgreSQL's CREATE TYPE ... AS ENUM because:
    --   1. ENUMs cannot be easily modified (adding values requires ALTER TYPE)
    --   2. ENUMs have surprising sort behavior (sort by creation order, not alpha)
    --   3. CHECK constraints are standard SQL, ENUMs are PostgreSQL-specific
    state           VARCHAR(20)     NOT NULL DEFAULT 'IPO',

    -- DBMS CONCEPT: DOMAIN INTEGRITY
    -- initial_yes_price is in cents (1-99). Since YES + NO = 100 (i.e., $1.00),
    -- the NO price is always (100 - initial_yes_price). This is the AMM
    -- (Automated Market Maker) invariant. Prices at 0 or 100 would mean
    -- certainty, which prediction markets don't allow (there's always risk).
    initial_yes_price INT          NOT NULL DEFAULT 50,

    total_volume    BIGINT          DEFAULT 0,

    created_at      TIMESTAMPTZ     DEFAULT NOW(),

    -- ipo_end_time defines when the IPO phase ends and the market transitions
    -- to OPEN for regular trading. A TRIGGER or scheduled job checks this.
    ipo_end_time    TIMESTAMPTZ     NOT NULL,

    -- CONSTRAINTS (named for debuggability — unnamed constraints get auto-names
    -- like "markets_state_check" which are harder to reference in error handling)
    CONSTRAINT chk_markets_state_valid
        CHECK (state IN ('IPO', 'OPEN', 'CLOSED', 'RESOLVED_YES', 'RESOLVED_NO')),

    CONSTRAINT chk_markets_initial_price_range
        CHECK (initial_yes_price BETWEEN 1 AND 99)
);

COMMENT ON TABLE markets IS
    'Prediction market entity. Satisfies 3NF. The state column implements a '
    'finite state machine (IPO→OPEN→CLOSED→RESOLVED_*). The CHECK on state '
    'is an ENTITY INTEGRITY constraint — it defines what constitutes a valid '
    'market entity. REFERENCES on creator_id is REFERENTIAL INTEGRITY — it '
    'ensures every market references a valid user.';

-- DBMS CONCEPT: INDEX SELECTION AND B+ TREE THEORY
--
-- A B+ tree index is a balanced tree where:
--   - Internal nodes contain KEYS and POINTERS to child nodes
--   - Leaf nodes contain KEYS and POINTERS to heap tuples (table rows)
--   - Leaf nodes are LINKED (doubly-linked list) for efficient range scans
--   - All leaves are at the SAME DEPTH → O(log_B N) lookups where B is the
--     branching factor (typically 100-500 for 8KB pages)
--
-- For a table with 1M rows and branching factor 200:
--   Depth = ceil(log_200(1,000,000)) = ceil(3.1) = 4 levels
--   That's just 4 disk I/O operations to find any single row!
--
-- WHY DESC INDEX: PostgreSQL's B+ tree stores keys in sorted order.
-- A DESC index stores them in DESCENDING order, which means the HIGHEST
-- values are at the LEFT edge of the leaf level. A query with
-- ORDER BY total_volume DESC can do a simple LEFT-TO-RIGHT leaf scan
-- instead of a RIGHT-TO-LEFT backward scan. Backward scans are ~20% slower
-- because of CPU branch prediction and prefetching patterns.
--
CREATE INDEX idx_markets_trending
    ON markets (total_volume DESC)
    WHERE state IN ('IPO', 'OPEN');
    -- DBMS CONCEPT: PARTIAL INDEX (also called FILTERED INDEX)
    -- This index only includes rows where state is 'IPO' or 'OPEN'.
    -- Benefits:
    --   1. SMALLER index size (only active markets, not historical ones)
    --   2. FASTER updates (resolved markets don't touch this index)
    --   3. Better CACHE utilization (entire index fits in buffer pool)
    -- The WHERE clause must match the query's WHERE clause for the planner
    -- to use this index. This is called INDEX PREDICATE MATCHING.

CREATE INDEX idx_markets_state
    ON markets (state);
    -- DBMS CONCEPT: EQUALITY INDEX
    -- Used for queries like: WHERE state = 'OPEN'
    -- In a B+ tree, equality lookups are O(log_B N) — traverse from root
    -- to the single matching leaf node. Very efficient.
    --
    -- SELECTIVITY ANALYSIS: If 80% of markets are 'RESOLVED_*', this index
    -- has HIGH selectivity for 'OPEN' (few matching rows → index scan wins)
    -- but LOW selectivity for 'RESOLVED_YES' (many rows → seq scan wins).
    -- The query planner uses STATISTICS (pg_stats) to make this decision.

COMMENT ON INDEX idx_markets_trending IS
    'Partial B+ tree index for trending markets query. Only includes active '
    'markets (IPO/OPEN). DESC ordering enables forward-only leaf scans for '
    'ORDER BY total_volume DESC queries without backward index traversal.';


-- ============================================================================
-- TABLE 3: portfolios
-- ============================================================================
--
-- NORMAL FORM ANALYSIS:
--   1NF ✓ — Atomic values throughout. Share counts are integers.
--   2NF ✓ — With composite PK (user_id, market_id), we must verify:
--           Does yes_shares depend on the ENTIRE key? YES — a user's YES
--           share count is specific to a (user, market) pair. It doesn't
--           depend on user_id alone or market_id alone. No partial dependency.
--   3NF ✓ — No transitive dependencies. yes_shares and no_shares are
--           independent attributes that depend only on the composite PK.
--
-- DESIGN PATTERN: ASSOCIATIVE TABLE (also called Junction Table, Bridge Table)
--   This table resolves the MANY-TO-MANY relationship between users and markets.
--   In ER modeling, this is a WEAK ENTITY — it cannot exist without both its
--   parent entities. Its primary key is composed entirely of foreign keys.
--
--   ER Diagram:
--     users ──<owns>── portfolios ──<in>── markets
--     (1:N)                                (N:1)
--     Combined: users (M:N) markets, resolved via portfolios
--
CREATE TABLE portfolios (
    -- DBMS CONCEPT: COMPOSITE PRIMARY KEY
    -- A composite PK means the combination of (user_id, market_id) must be
    -- unique. Either column alone CAN repeat. This naturally enforces:
    --   "Each user has AT MOST ONE portfolio entry per market"
    --
    -- The composite PK creates a B+ tree index on (user_id, market_id).
    -- This index supports:
    --   1. Lookups by (user_id, market_id) — exact match, O(log N)
    --   2. Lookups by user_id alone — PREFIX MATCH (leftmost columns)
    --      "Find all markets user 42 has positions in" → index range scan
    --   3. But NOT lookups by market_id alone — would need separate index
    --      (the B+ tree sorts by user_id first, so market_id-only queries
    --      require a full index scan or seq scan)
    user_id     BIGINT      NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    market_id   BIGINT      NOT NULL REFERENCES markets(id) ON DELETE CASCADE,

    -- Share counts with non-negative constraints
    -- DOMAIN INTEGRITY: Share counts are non-negative integers
    yes_shares  INT         NOT NULL DEFAULT 0,
    no_shares   INT         NOT NULL DEFAULT 0,

    PRIMARY KEY (user_id, market_id),

    CONSTRAINT chk_portfolios_yes_shares_non_negative CHECK (yes_shares >= 0),
    CONSTRAINT chk_portfolios_no_shares_non_negative CHECK (no_shares >= 0)
);

COMMENT ON TABLE portfolios IS
    'Associative (junction) table resolving the M:N relationship between users '
    'and markets. This is a WEAK ENTITY — its PK is composed entirely of FKs. '
    'Satisfies 2NF: yes_shares and no_shares depend on the FULL composite key '
    '(user_id, market_id), not on either component alone (no partial dependency). '
    'Satisfies 3NF: no transitive dependencies exist.';

-- We need an index on market_id for efficient "all holders of market X" queries.
-- The composite PK index (user_id, market_id) does NOT support market_id-only
-- lookups because B+ tree prefix matching only works on leftmost columns.
CREATE INDEX idx_portfolios_market_id
    ON portfolios (market_id);

COMMENT ON INDEX idx_portfolios_market_id IS
    'Supports market_id-only lookups (e.g., "find all shareholders of market X"). '
    'Necessary because the composite PK index (user_id, market_id) only supports '
    'prefix matches — B+ tree leftmost-prefix rule.';


-- ============================================================================
-- TABLE 4: orders
-- ============================================================================
--
-- NORMAL FORM ANALYSIS:
--   1NF ✓ — All columns are atomic. No arrays or nested structures.
--   2NF ✓ — Single-column PK, partial dependencies impossible.
--   3NF Analysis:
--     Is 'status' transitively dependent on filled_quantity and quantity?
--     Technically, status can be DERIVED from filled_quantity and quantity:
--       - filled_quantity = 0 → PENDING
--       - 0 < filled_quantity < quantity → PARTIAL
--       - filled_quantity = quantity → FILLED
--     This IS a transitive dependency (status → {filled_quantity, quantity} → id)
--     which violates 3NF. However, we DELIBERATELY denormalize here because:
--       1. The status column enables efficient INDEX SCANS (we filter by status)
--       2. Computing status on-the-fly in every query adds CPU overhead
--       3. We maintain consistency via application logic in transactions
--     This is a textbook example of CONTROLLED DENORMALIZATION for performance.
--
CREATE TABLE orders (
    id              BIGSERIAL       PRIMARY KEY,

    -- REFERENTIAL INTEGRITY: Every order belongs to a valid user and market
    user_id         BIGINT          NOT NULL REFERENCES users(id) ON DELETE RESTRICT,
    market_id       BIGINT          NOT NULL REFERENCES markets(id) ON DELETE RESTRICT,

    -- DOMAIN INTEGRITY: side ∈ {'YES', 'NO'}
    -- In prediction markets, you bet on outcomes. YES means you think the event
    -- will happen; NO means you think it won't.
    side            VARCHAR(3)      NOT NULL,

    -- DOMAIN INTEGRITY: direction ∈ {'BUY', 'SELL'}
    -- BUY: acquire shares at a given price
    -- SELL: dispose of shares at a given price
    direction       VARCHAR(4)      NOT NULL,

    -- DOMAIN INTEGRITY: price ∈ [1, 99] cents
    -- This enforces the AMM invariant: YES_price + NO_price = 100 cents ($1.00)
    -- A YES share at 60¢ implies a NO share at 40¢.
    -- Prices at 0¢ or 100¢ would mean absolute certainty, which is disallowed.
    price_cents     INT             NOT NULL,

    -- DOMAIN INTEGRITY: quantity must be positive (> 0)
    quantity        INT             NOT NULL,

    -- filled_quantity tracks partial fills. An order for 100 shares might be
    -- filled in chunks: 30 + 50 + 20 = 100 (FILLED).
    filled_quantity INT             NOT NULL DEFAULT 0,

    -- CONTROLLED DENORMALIZATION: status is derivable from filled_quantity
    -- and quantity, but stored for query performance. See 3NF analysis above.
    status          VARCHAR(10)     NOT NULL DEFAULT 'PENDING',

    created_at      TIMESTAMPTZ     DEFAULT NOW(),

    -- Named constraints for clear error messages
    CONSTRAINT chk_orders_side_valid
        CHECK (side IN ('YES', 'NO')),
    CONSTRAINT chk_orders_direction_valid
        CHECK (direction IN ('BUY', 'SELL')),
    CONSTRAINT chk_orders_price_range
        CHECK (price_cents BETWEEN 1 AND 99),
    CONSTRAINT chk_orders_quantity_positive
        CHECK (quantity > 0),
    CONSTRAINT chk_orders_filled_non_negative
        CHECK (filled_quantity >= 0),
    CONSTRAINT chk_orders_filled_le_quantity
        CHECK (filled_quantity <= quantity),
    CONSTRAINT chk_orders_status_valid
        CHECK (status IN ('PENDING', 'PARTIAL', 'FILLED', 'CANCELLED'))
);

COMMENT ON TABLE orders IS
    'Order book entries. DELIBERATELY violates 3NF: status is transitively '
    'dependent on filled_quantity/quantity. This is CONTROLLED DENORMALIZATION '
    'for query performance — we filter by status in the order book matching '
    'engine, and computing it on-the-fly would be expensive. '
    'CHECK (filled_quantity <= quantity) prevents overfill bugs. '
    'CHECK (price_cents BETWEEN 1 AND 99) enforces the AMM invariant.';

-- DBMS CONCEPT: COMPOSITE INDEX for ORDER BOOK QUERIES
-- The matching engine needs to find: "All PENDING BUY orders for YES shares
-- in market 42, sorted by price DESC (highest bidder matched first)."
--
-- Query: SELECT * FROM orders
--        WHERE market_id = 42 AND side = 'YES' AND direction = 'BUY'
--          AND status = 'PENDING'
--        ORDER BY price_cents DESC;
--
-- Index column order follows the EQUALITY-SORT-RANGE (ESR) rule:
--   1. Equality predicates first: market_id, side, direction, status
--   2. Sort columns next: (not included here — would add price_cents)
--   3. Range predicates last: (none)
--
-- With this index, the query planner can do an INDEX RANGE SCAN:
--   Navigate B+ tree to (market_id=42, side='YES', direction='BUY', status='PENDING')
--   Then scan the leaf level for matching entries.
--
-- COLUMN ORDER MATTERS in B+ trees! The tree sorts by market_id first,
-- then side, then direction, then status. A query filtering only by status
-- CANNOT use this index (violates leftmost-prefix rule).
--
CREATE INDEX idx_orders_orderbook
    ON orders (market_id, side, direction, status)
    WHERE status IN ('PENDING', 'PARTIAL');
    -- PARTIAL INDEX: Only includes non-terminal orders.
    -- Filled/Cancelled orders are historical and excluded,
    -- keeping the index small and cache-friendly.

-- Index for cancellation queries: "Cancel all pending orders in market X"
-- Used during market resolution (see 003_transactions.sql, Transaction 3)
CREATE INDEX idx_orders_market_status
    ON orders (market_id, status)
    WHERE status IN ('PENDING', 'PARTIAL');

COMMENT ON INDEX idx_orders_orderbook IS
    'Composite B+ tree index for order book matching queries. Column order '
    'follows the ESR (Equality-Sort-Range) rule. Partial index excludes '
    'terminal states (FILLED, CANCELLED) to minimize index size.';


-- ============================================================================
-- TABLE 5: trades
-- ============================================================================
--
-- NORMAL FORM ANALYSIS:
--   1NF ✓ — All atomic values.
--   2NF ✓ — Single-column PK.
--   3NF ✓ — All attributes (buyer_id, seller_id, price, quantity, etc.)
--           depend directly on the trade itself (the PK), not on each other.
--           buyer_id and seller_id are NOT derivable from buy_order_id and
--           sell_order_id without a join, so storing them is not a 3NF
--           violation — it's INTENTIONAL DENORMALIZATION for join avoidance
--           in the hot path (trade feed queries).
--
-- NOTE ON seller_id: The original spec had seller_id REFERENCES orders(id),
-- which was a typo. It should reference users(id) — the seller is a USER,
-- not an order. This is fixed below.
--
CREATE TABLE trades (
    id              BIGSERIAL       PRIMARY KEY,

    -- REFERENTIAL INTEGRITY: trade occurs in a valid market
    market_id       BIGINT          NOT NULL REFERENCES markets(id) ON DELETE RESTRICT,

    -- REFERENTIAL INTEGRITY: trade matches two valid orders
    buy_order_id    BIGINT          NOT NULL REFERENCES orders(id) ON DELETE RESTRICT,
    sell_order_id   BIGINT          NOT NULL REFERENCES orders(id) ON DELETE RESTRICT,

    -- REFERENTIAL INTEGRITY: buyer and seller are valid users
    -- NOTE: seller_id REFERENCES users(id), NOT orders(id).
    -- This was a bug in the initial spec that has been corrected.
    -- The seller is a USER entity, not an ORDER entity.
    buyer_id        BIGINT          NOT NULL REFERENCES users(id) ON DELETE RESTRICT,
    seller_id       BIGINT          NOT NULL REFERENCES users(id) ON DELETE RESTRICT,

    -- Which side was traded (YES or NO shares)
    side            VARCHAR(3)      NOT NULL,

    -- DOMAIN INTEGRITY: Trade price must be valid
    price_cents     INT             NOT NULL,

    -- DOMAIN INTEGRITY: Must trade at least 1 share
    quantity        INT             NOT NULL,

    -- Execution timestamp — when the matching engine paired the orders
    executed_at     TIMESTAMPTZ     DEFAULT NOW(),

    CONSTRAINT chk_trades_side_valid CHECK (side IN ('YES', 'NO')),
    CONSTRAINT chk_trades_price_range CHECK (price_cents BETWEEN 1 AND 99),
    CONSTRAINT chk_trades_quantity_positive CHECK (quantity > 0)
);

COMMENT ON TABLE trades IS
    'Immutable trade execution log. Satisfies 3NF (buyer_id/seller_id are '
    'intentional denormalization for join avoidance on the trade feed). '
    'seller_id correctly REFERENCES users(id), not orders(id). '
    'Trades are APPEND-ONLY — they are never updated or deleted, making '
    'this table ideal for time-series queries and audit trails.';

-- DBMS CONCEPT: COMPOSITE INDEX WITH SORT ORDER
-- For the query: "Show me the last 50 trades in market 42"
-- SELECT * FROM trades WHERE market_id = 42 ORDER BY executed_at DESC LIMIT 50;
--
-- The B+ tree stores entries sorted by (market_id ASC, executed_at DESC).
-- For market_id = 42:
--   1. Navigate B+ tree to market_id = 42 (equality match, O(log N))
--   2. Within market_id = 42, entries are sorted by executed_at DESC
--   3. Scan the first 50 leaf entries → done! No sort needed.
--
-- WITHOUT this index, PostgreSQL would:
--   1. Sequential scan the ENTIRE trades table (could be millions of rows)
--   2. Filter for market_id = 42
--   3. Sort remaining rows by executed_at DESC (expensive for large results)
--   4. Return the top 50
--
-- The index turns an O(N log N) operation into O(log N + 50) = O(log N).
--
CREATE INDEX idx_trades_market_recent
    ON trades (market_id, executed_at DESC);

-- Global trade feed index: "Show me the 100 most recent trades across ALL markets"
-- SELECT * FROM trades ORDER BY executed_at DESC LIMIT 100;
-- This index enables a simple leaf scan from the rightmost (most recent) entry.
CREATE INDEX idx_trades_global_feed
    ON trades (executed_at DESC);

COMMENT ON INDEX idx_trades_market_recent IS
    'Composite B+ tree for per-market trade history. Equality on market_id + '
    'DESC sort on executed_at enables O(log N + K) queries where K = LIMIT.';


-- ============================================================================
-- TABLE 6: ledger_entries
-- ============================================================================
--
-- NORMAL FORM ANALYSIS:
--   1NF ✓ — All atomic values.
--   2NF ✓ — Single-column PK.
--   3NF ✓ — No transitive dependencies. entry_type is NOT derivable from
--           amount_cents (a positive amount could be DEPOSIT, TRADE_CREDIT,
--           PAYOUT, or REFUND — they are semantically distinct).
--
-- DESIGN PATTERN: APPEND-ONLY AUDIT LOG / EVENT SOURCING
--   This table implements double-entry bookkeeping at the application level.
--   Every balance change produces a ledger entry. The SUM of all entries for
--   a user should always equal their current balance_cents in the users table.
--
--   Invariant: ∀ user_id:
--     SUM(ledger_entries.amount_cents WHERE user_id = X)
--       = users.balance_cents WHERE id = X
--
--   This invariant can be verified by a scheduled audit job. Any violation
--   indicates a bug in the transaction logic (data corruption).
--
-- DBMS CONCEPT: WAL (Write-Ahead Logging) and Durability
--   PostgreSQL guarantees DURABILITY (the D in ACID) via WAL:
--     1. Before any data page is modified, the change is written to the WAL
--        (a sequential, append-only file on disk).
--     2. WAL is fsync'd to durable storage BEFORE the transaction commits.
--     3. If the server crashes, the recovery process replays the WAL to
--        reconstruct any committed-but-not-yet-flushed data pages.
--
--   The ledger_entries table adds APPLICATION-LEVEL durability:
--     Even if a bug corrupts the users.balance_cents column, we can
--     reconstruct the correct balance by summing ledger entries.
--     This is defense-in-depth: DB-level WAL + app-level audit log.
--
--   WAL is also critical for REPLICATION: streaming replication sends WAL
--   records to standby servers, which replay them to maintain a consistent
--   copy of the database.
--
CREATE TABLE ledger_entries (
    id              BIGSERIAL       PRIMARY KEY,

    -- REFERENTIAL INTEGRITY: entry belongs to a valid user
    user_id         BIGINT          NOT NULL REFERENCES users(id) ON DELETE RESTRICT,

    -- market_id can be NULL for DEPOSIT/WITHDRAWAL entries (not market-specific)
    market_id       BIGINT          REFERENCES markets(id) ON DELETE RESTRICT,

    -- DOMAIN INTEGRITY: entry_type ∈ valid set
    -- Each type has specific semantics:
    --   DEPOSIT       — User adds funds (positive amount)
    --   WITHDRAWAL    — User removes funds (negative amount)
    --   TRADE_DEBIT   — Buyer pays for shares (negative amount)
    --   TRADE_CREDIT  — Seller receives payment (positive amount)
    --   PAYOUT        — Winner receives payout on market resolution (positive)
    --   REFUND        — Cancelled order releases reserved funds (positive)
    entry_type      VARCHAR(20)     NOT NULL,

    -- amount_cents can be positive OR negative:
    --   Positive: money flowing IN (credits, payouts, deposits)
    --   Negative: money flowing OUT (debits, withdrawals)
    -- This is standard double-entry bookkeeping convention.
    amount_cents    BIGINT          NOT NULL,

    -- trade_id is NULL for non-trade entries (DEPOSIT, WITHDRAWAL, PAYOUT, REFUND)
    -- When present, it links this ledger entry to the specific trade that caused it.
    trade_id        BIGINT          REFERENCES trades(id) ON DELETE RESTRICT,

    created_at      TIMESTAMPTZ     DEFAULT NOW(),

    CONSTRAINT chk_ledger_entry_type_valid
        CHECK (entry_type IN ('DEPOSIT', 'WITHDRAWAL', 'TRADE_DEBIT',
                              'TRADE_CREDIT', 'PAYOUT', 'REFUND'))
);

COMMENT ON TABLE ledger_entries IS
    'Append-only audit log implementing double-entry bookkeeping. Satisfies 3NF. '
    'The SUM(amount_cents) for any user should equal their users.balance_cents. '
    'This provides APPLICATION-LEVEL durability on top of PostgreSQL''s WAL-based '
    'DBMS-LEVEL durability. In event sourcing terms, this table is the event store '
    'and users.balance_cents is the materialized projection.';

COMMENT ON COLUMN ledger_entries.amount_cents IS
    'Signed amount in cents. Positive = money in (CREDIT). Negative = money out '
    '(DEBIT). Follows standard double-entry bookkeeping convention.';

-- Index for user account history: "Show me user 42's ledger"
CREATE INDEX idx_ledger_user_id
    ON ledger_entries (user_id, created_at DESC);

-- Index for trade-linked entries: "Show me all ledger entries for trade 99"
CREATE INDEX idx_ledger_trade_id
    ON ledger_entries (trade_id)
    WHERE trade_id IS NOT NULL;
    -- PARTIAL INDEX: Excludes rows where trade_id IS NULL (DEPOSIT, WITHDRAWAL, etc.)
    -- These non-trade entries are ~30% of the table; excluding them keeps the index lean.


-- ============================================================================
-- VIEW 1: trending_markets
-- ============================================================================
--
-- DBMS CONCEPT: VIEW (Virtual Table)
-- A VIEW is a NAMED QUERY stored in the catalog. It is NOT materialized —
-- every time you SELECT from trending_markets, PostgreSQL re-executes the
-- underlying query. The view definition is stored in pg_views.
--
-- QUERY OPTIMIZATION: The query planner "folds" the view definition into
-- the outer query. If you do:
--   SELECT * FROM trending_markets WHERE total_volume > 1000;
-- PostgreSQL rewrites this to:
--   SELECT * FROM markets
--   WHERE state IN ('IPO', 'OPEN') AND total_volume > 1000
--   ORDER BY total_volume DESC;
-- This is called VIEW MERGING or VIEW FOLDING.
--
-- The idx_markets_trending partial index will be used because the WHERE clause
-- matches the index predicate (state IN ('IPO', 'OPEN')).
--
CREATE VIEW trending_markets AS
    SELECT
        id,
        title,
        description,
        creator_id,
        state,
        initial_yes_price,
        total_volume,
        created_at,
        ipo_end_time
    FROM markets
    WHERE state IN ('IPO', 'OPEN')
    ORDER BY total_volume DESC;

COMMENT ON VIEW trending_markets IS
    'Virtual table showing active markets sorted by trading volume. '
    'This view is NOT materialized — it re-executes on every access. '
    'The query planner uses idx_markets_trending (partial B+ tree index) '
    'for efficient execution via view folding/merging.';


-- ============================================================================
-- VIEW 2: market_odds
-- ============================================================================
--
-- DBMS CONCEPT: DERIVED DATA via VIEW
-- This view computes the current implied probability for each active market.
-- The "odds" are calculated from the most recent trade price, falling back
-- to the initial_yes_price if no trades have occurred.
--
-- SUBQUERY PATTERN: LATERAL JOIN with LIMIT 1
-- The LATERAL keyword allows the subquery to reference columns from the
-- outer query (m.id). This is similar to a correlated subquery but more
-- powerful because it can return multiple columns.
--
-- Without LATERAL, you'd need a correlated subquery or window function,
-- both of which are harder to read and potentially less efficient.
--
CREATE VIEW market_odds AS
    SELECT
        m.id                            AS market_id,
        m.title,
        m.state,
        -- COALESCE returns the first non-NULL argument.
        -- If no trades exist for this market, latest_trade.price_cents is NULL,
        -- so we fall back to initial_yes_price.
        COALESCE(
            latest_trade.price_cents,
            m.initial_yes_price
        )                               AS current_yes_price_cents,
        100 - COALESCE(
            latest_trade.price_cents,
            m.initial_yes_price
        )                               AS current_no_price_cents,
        -- Implied probability as a percentage (0.00 to 100.00)
        ROUND(
            COALESCE(
                latest_trade.price_cents,
                m.initial_yes_price
            )::NUMERIC,
            2
        )                               AS implied_yes_probability_pct,
        m.total_volume
    FROM markets m
    -- LATERAL JOIN: correlated subquery that references m.id
    LEFT JOIN LATERAL (
        SELECT t.price_cents
        FROM trades t
        WHERE t.market_id = m.id
        ORDER BY t.executed_at DESC
        LIMIT 1
    ) latest_trade ON TRUE
    WHERE m.state IN ('IPO', 'OPEN');

COMMENT ON VIEW market_odds IS
    'Derived view showing current implied probability per market. Uses LATERAL '
    'JOIN to fetch the most recent trade price, with COALESCE fallback to '
    'initial_yes_price. The idx_trades_market_recent index supports the '
    'correlated subquery (market_id equality + executed_at DESC + LIMIT 1).';


-- ============================================================================
-- SUMMARY OF INTEGRITY CONSTRAINTS
-- ============================================================================
--
-- ┌──────────────────┬───────────────────────┬───────────────────────────────┐
-- │ Constraint Type  │ DBMS Concept          │ Examples in This Schema       │
-- ├──────────────────┼───────────────────────┼───────────────────────────────┤
-- │ PRIMARY KEY      │ Entity Integrity      │ users.id, markets.id, etc.   │
-- │ UNIQUE           │ Entity Integrity      │ users.username               │
-- │ NOT NULL         │ Domain Integrity      │ users.username, orders.side  │
-- │ CHECK            │ Domain Integrity      │ balance >= 0, price 1-99     │
-- │ FOREIGN KEY      │ Referential Integrity │ orders.user_id → users.id    │
-- │ DEFAULT          │ Domain Integrity      │ balance = 0, state = 'IPO'   │
-- └──────────────────┴───────────────────────┴───────────────────────────────┘
--
-- ┌──────────────────┬───────────────────────────────────────────────────────┐
-- │ Index            │ Query It Supports                                    │
-- ├──────────────────┼───────────────────────────────────────────────────────┤
-- │ idx_markets_     │ SELECT * FROM markets WHERE state IN ('IPO','OPEN')  │
-- │   trending       │   ORDER BY total_volume DESC LIMIT N                 │
-- │ idx_markets_     │ SELECT * FROM markets WHERE state = 'OPEN'           │
-- │   state          │                                                      │
-- │ idx_portfolios_  │ SELECT * FROM portfolios WHERE market_id = X         │
-- │   market_id      │                                                      │
-- │ idx_orders_      │ Order book matching: market + side + direction +      │
-- │   orderbook      │   status filter (partial, PENDING/PARTIAL only)      │
-- │ idx_orders_      │ Cancel all open orders in a market                   │
-- │   market_status  │                                                      │
-- │ idx_trades_      │ Per-market trade history (recent first)              │
-- │   market_recent  │                                                      │
-- │ idx_trades_      │ Global trade feed (recent first)                     │
-- │   global_feed    │                                                      │
-- │ idx_ledger_      │ User account history                                 │
-- │   user_id        │                                                      │
-- │ idx_ledger_      │ Trade-linked ledger entries (partial, non-NULL only) │
-- │   trade_id       │                                                      │
-- └──────────────────┴───────────────────────────────────────────────────────┘
--
-- End of schema definition.
-- ============================================================================
