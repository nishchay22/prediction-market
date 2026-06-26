-- ============================================================================
-- FILE: 002_seed.sql
-- PURPOSE: Seed data for Prediction Market demo environment
-- ============================================================================
--
-- DBMS CONCEPT: DML (Data Manipulation Language)
-- INSERT, UPDATE, DELETE are DML statements. Unlike DDL (which modifies schema),
-- DML modifies DATA and is fully transactional — you can ROLLBACK DML changes.
--
-- We wrap all seed data in a single transaction to ensure ATOMICITY:
-- either ALL seed data is inserted, or NONE of it is (if any INSERT fails).
-- This prevents a half-seeded database state.
--
-- DBMS CONCEPT: TRANSACTION (ACID Properties)
--   A = Atomicity:    All-or-nothing execution (BEGIN...COMMIT/ROLLBACK)
--   C = Consistency:  Transaction moves DB from one valid state to another
--                     (all CHECK, FK, UNIQUE constraints are satisfied)
--   I = Isolation:    Concurrent transactions don't see each other's uncommitted work
--   D = Durability:   Once committed, data survives crashes (WAL guarantees this)

BEGIN;

-- ============================================================================
-- SEED USERS
-- ============================================================================
--
-- DBMS CONCEPT: INSERT with explicit column list
-- Always specify column names explicitly (not INSERT INTO users VALUES (...))
-- because:
--   1. Schema changes (adding columns) won't break your INSERT statements
--   2. Column order is explicit and self-documenting
--   3. DEFAULT values are applied for omitted columns (id, created_at)
--
-- Each user starts with $100.00 (10000 cents).
-- The BIGSERIAL 'id' column auto-assigns sequential IDs (1, 2, 3, 4, 5).
--
-- DBMS CONCEPT: SEQUENCE behavior under concurrent inserts
-- Even if two transactions insert simultaneously, nextval('users_id_seq')
-- guarantees unique IDs because sequences use their own lightweight locking
-- (NOT the transaction's lock). Importantly, sequence increments are NOT
-- rolled back — if a transaction inserts a user (getting id=3) then rolls
-- back, the next insert gets id=4, not id=3. This prevents ID reuse bugs
-- but means IDs may have gaps.

INSERT INTO users (username, balance_cents) VALUES
    ('user1', 1000000),    -- $10,000.00 = 1,000,000 cents
    ('user2', 1000000),
    ('user3', 1000000),
    ('user4', 1000000),
    ('user5', 1000000);

-- Verify: SELECT id, username, balance_cents FROM users;
-- Expected:
--   id | username | balance_cents
--   ---+----------+--------------
--    1 | user1    |      1000000
--    2 | user2    |      1000000
--    3 | user3    |      1000000
--    4 | user4    |      1000000
--    5 | user5    |      1000000


-- ============================================================================
-- SEED MARKETS
-- ============================================================================
--
-- DBMS CONCEPT: REFERENTIAL INTEGRITY in action
-- creator_id must reference a valid users.id. If we tried to insert
-- creator_id = 99 (which doesn't exist), PostgreSQL would reject it with:
--   ERROR: insert or update on table "markets" violates foreign key constraint
--   DETAIL: Key (creator_id)=(99) is not present in table "users".
--
-- DBMS CONCEPT: CHECK constraint validation
-- initial_yes_price must be BETWEEN 1 AND 99. If we tried to insert 0 or 100:
--   ERROR: new row for relation "markets" violates check constraint
--          "chk_markets_initial_price_range"
--
-- Market 1: Bitcoin > $150k — OPEN state, high volume expected
-- initial_yes_price = 65 means the market starts at 65¢ YES / 35¢ NO,
-- implying a 65% probability that Bitcoin exceeds $150k by Dec 2026.
INSERT INTO markets (title, description, creator_id, state, initial_yes_price, total_volume, ipo_end_time)
VALUES (
    'Bitcoin exceeds $150k by Dec 2026',
    'This market resolves YES if the price of 1 BTC exceeds $150,000 USD on any '
    'major exchange (Coinbase, Binance, Kraken) at any point before December 31, '
    '2026 23:59:59 UTC. The oracle will use the highest daily close price.',
    1,                              -- creator: user1
    'OPEN',                         -- Already past IPO
    65,                             -- 65¢ YES / 35¢ NO → 65% implied probability
    250,                            -- Some initial trading volume
    NOW() - INTERVAL '1 day'        -- IPO ended yesterday (already OPEN)
);

-- Market 2: AI Turing Test — IPO state, ipo_end_time in 5 minutes
-- This market is still in IPO phase, meaning only initial price-takers
-- can participate. After ipo_end_time, a cron job or application code
-- transitions it to OPEN state (see 003_transactions.sql, Transaction 4).
INSERT INTO markets (title, description, creator_id, state, initial_yes_price, total_volume, ipo_end_time)
VALUES (
    'AI passes Turing Test by 2027',
    'Resolves YES if a generally-accepted AI system passes a standard Turing Test '
    'administered by a panel of at least 5 human judges, with > 50% of judges '
    'unable to distinguish AI from human, before January 1, 2027. The test must '
    'be published in a peer-reviewed venue or conducted by a recognized institution.',
    2,                              -- creator: user2
    'IPO',                          -- Still in IPO phase
    45,                             -- 45¢ YES / 55¢ NO → 45% implied probability
    0,                              -- No volume yet (IPO hasn't ended)
    NOW() + INTERVAL '5 minutes'    -- IPO ends in 5 minutes
);

-- Market 3: Mars Mission — OPEN state, lower probability
INSERT INTO markets (title, description, creator_id, state, initial_yes_price, total_volume, ipo_end_time)
VALUES (
    'Mars mission launches by 2028',
    'Resolves YES if any crewed Mars mission (NASA, SpaceX, or other entity) '
    'launches from Earth before January 1, 2028. "Launch" means the spacecraft '
    'leaves Earth orbit on a trajectory toward Mars. Unmanned missions do not count.',
    3,                              -- creator: user3
    'OPEN',                         -- Already past IPO
    30,                             -- 30¢ YES / 70¢ NO → 30% implied probability
    75,                             -- Some initial volume
    NOW() - INTERVAL '2 days'       -- IPO ended 2 days ago
);

-- Verify: SELECT id, title, state, initial_yes_price FROM markets;
-- Expected:
--   id | title                              | state | initial_yes_price
--   ---+------------------------------------+-------+------------------
--    1 | Bitcoin exceeds $150k by Dec 2026  | OPEN  | 65
--    2 | AI passes Turing Test by 2027      | IPO   | 45
--    3 | Mars mission launches by 2028      | OPEN  | 30


-- ============================================================================
-- SEED PORTFOLIOS
-- ============================================================================
--
-- DBMS CONCEPT: COMPOSITE PRIMARY KEY behavior on INSERT
-- The PK is (user_id, market_id). If we tried to insert a duplicate pair
-- (e.g., user1 in market1 twice), PostgreSQL would reject it:
--   ERROR: duplicate key value violates unique constraint "portfolios_pkey"
--   DETAIL: Key (user_id, market_id)=(1, 1) already exists.
--
-- These initial positions represent shares acquired during the IPO phase
-- or from initial market-making activity.

-- user1 holds 50 YES shares in Bitcoin market (bought at 65¢ each = $32.50 total)
INSERT INTO portfolios (user_id, market_id, yes_shares, no_shares)
VALUES (1, 1, 50, 0);

-- user2 holds 30 NO shares in Bitcoin market (bought at 35¢ each = $10.50)
INSERT INTO portfolios (user_id, market_id, yes_shares, no_shares)
VALUES (2, 1, 0, 30);

-- user3 holds both YES and NO in Mars mission market
-- This is a common hedging strategy: if the market resolves YES, user3 gets
-- paid on YES shares; if NO, on NO shares. Net exposure is reduced.
INSERT INTO portfolios (user_id, market_id, yes_shares, no_shares)
VALUES (3, 3, 20, 15);

-- user4 holds YES shares in Mars mission market
INSERT INTO portfolios (user_id, market_id, yes_shares, no_shares)
VALUES (4, 3, 40, 0);

-- user5 holds NO shares in Bitcoin market — betting against Bitcoin
INSERT INTO portfolios (user_id, market_id, yes_shares, no_shares)
VALUES (5, 1, 0, 25);

-- Adjust user balances to reflect the shares they already hold.
-- These updates simulate the funds already spent during IPO:
--
-- DBMS CONCEPT: UPDATE with arithmetic expressions
-- PostgreSQL evaluates the expression on the server side, not the client.
-- The subtraction is atomic within this transaction.

-- user1 spent 50 * 65¢ = 3250¢ ($32.50) on YES shares
UPDATE users SET balance_cents = balance_cents - 3250 WHERE id = 1;

-- user2 spent 30 * 35¢ = 1050¢ ($10.50) on NO shares (100 - 65 = 35¢)
UPDATE users SET balance_cents = balance_cents - 1050 WHERE id = 2;

-- user3 spent 20 * 30¢ + 15 * 70¢ = 600 + 1050 = 1650¢ ($16.50)
UPDATE users SET balance_cents = balance_cents - 1650 WHERE id = 3;

-- user4 spent 40 * 30¢ = 1200¢ ($12.00) on YES shares in Mars market
UPDATE users SET balance_cents = balance_cents - 1200 WHERE id = 4;

-- user5 spent 25 * 35¢ = 875¢ ($8.75) on NO shares in Bitcoin market
UPDATE users SET balance_cents = balance_cents - 875 WHERE id = 5;

-- LEDGER ENTRIES for the above portfolio positions
-- These record the IPO purchases in the audit trail.
-- In a production system, these would be created atomically with the
-- portfolio updates inside the IPO transaction (see Transaction 4).

INSERT INTO ledger_entries (user_id, market_id, entry_type, amount_cents)
VALUES
    (1, 1, 'TRADE_DEBIT',  -3250),     -- user1 bought 50 YES @ 65¢
    (2, 1, 'TRADE_DEBIT',  -1050),     -- user2 bought 30 NO @ 35¢
    (3, 3, 'TRADE_DEBIT',   -600),     -- user3 bought 20 YES @ 30¢
    (3, 3, 'TRADE_DEBIT',  -1050),     -- user3 bought 15 NO @ 70¢
    (4, 3, 'TRADE_DEBIT',  -1200),     -- user4 bought 40 YES @ 30¢
    (5, 1, 'TRADE_DEBIT',   -875);     -- user5 bought 25 NO @ 35¢


-- ============================================================================
-- SEED ORDERS (Open Order Book)
-- ============================================================================
--
-- DBMS CONCEPT: ORDER BOOK DATA MODEL
-- An order book is a collection of buy and sell orders at various prices.
-- For a prediction market:
--   - BUY YES at 60¢ = "I'm willing to pay 60¢ for a share that pays $1 if YES"
--   - SELL YES at 70¢ = "I'll sell my YES share for 70¢"
--   - BUY NO at 45¢ = "I'm willing to pay 45¢ for a share that pays $1 if NO"
--
-- A trade occurs when a buy price >= a sell price (or vice versa).
-- Example: BUY YES @ 65¢ matches with SELL YES @ 63¢ → trade at 63¢ (or 65¢,
-- depending on price-time priority rules).
--
-- PRICE-TIME PRIORITY: Orders are matched by:
--   1. Best price first (highest buy, lowest sell)
--   2. If prices are equal, earliest order first (FIFO within price level)
-- This is the standard matching algorithm used by NYSE, NASDAQ, etc.

-- ── Bitcoin Market (market_id = 1) ──

-- user3 wants to BUY 10 YES shares at 62¢ (thinks Bitcoin will hit $150k)
INSERT INTO orders (user_id, market_id, side, direction, price_cents, quantity, status)
VALUES (3, 1, 'YES', 'BUY', 62, 10, 'PENDING');

-- user4 wants to BUY 5 YES shares at 60¢ (slightly less bullish)
INSERT INTO orders (user_id, market_id, side, direction, price_cents, quantity, status)
VALUES (4, 1, 'YES', 'BUY', 60, 5, 'PENDING');

-- user2 wants to SELL 8 YES shares at 68¢ (thinks 65¢ is too cheap, wants more)
-- Wait — user2 has 0 YES shares in Bitcoin market! They have 30 NO shares.
-- This order is a SHORT SELL — user2 doesn't have YES shares but wants to sell them.
-- In our system, SELL orders require existing shares (checked in Transaction 2).
-- So let's make user2 sell NO shares instead:
-- Actually, let's give user1 a sell order — they have 50 YES shares.
INSERT INTO orders (user_id, market_id, side, direction, price_cents, quantity, status)
VALUES (1, 1, 'YES', 'SELL', 68, 15, 'PENDING');

-- user5 wants to BUY 20 NO shares at 38¢ (bearish on Bitcoin)
-- NO at 38¢ = YES at 62¢ (complement). This WON'T match user3's BUY YES at 62¢
-- because they're on the same side effectively (both think YES is 62¢).
INSERT INTO orders (user_id, market_id, side, direction, price_cents, quantity, status)
VALUES (5, 1, 'NO', 'BUY', 38, 20, 'PENDING');

-- user1 wants to SELL 10 NO shares... but user1 has 0 NO shares.
-- Let's give user5 a SELL order for some of their 25 NO shares:
INSERT INTO orders (user_id, market_id, side, direction, price_cents, quantity, status)
VALUES (5, 1, 'NO', 'SELL', 40, 10, 'PENDING');

-- ── Mars Mission Market (market_id = 3) ──

-- user1 wants to BUY 25 YES shares at 28¢ (thinks launch is unlikely but worth a bet)
INSERT INTO orders (user_id, market_id, side, direction, price_cents, quantity, status)
VALUES (1, 3, 'YES', 'BUY', 28, 25, 'PENDING');

-- user3 wants to SELL 10 YES shares at 35¢ (has 20, willing to sell half at profit)
INSERT INTO orders (user_id, market_id, side, direction, price_cents, quantity, status)
VALUES (3, 3, 'YES', 'SELL', 35, 10, 'PENDING');

-- user2 wants to BUY 15 NO shares at 72¢ (bearish on Mars mission)
INSERT INTO orders (user_id, market_id, side, direction, price_cents, quantity, status)
VALUES (2, 3, 'NO', 'BUY', 72, 15, 'PENDING');

-- A PARTIALLY FILLED order to demonstrate the PARTIAL status:
-- user4 placed a BUY YES order for 30 shares at 29¢, 10 already filled.
INSERT INTO orders (user_id, market_id, side, direction, price_cents, quantity, filled_quantity, status)
VALUES (4, 3, 'YES', 'BUY', 29, 30, 10, 'PARTIAL');

-- ============================================================================
-- SEED TRADES (Historical Trades)
-- ============================================================================
--
-- DBMS CONCEPT: REFERENTIAL INTEGRITY CHAIN
-- A trade references: market, buy_order, sell_order, buyer (user), seller (user).
-- All these entities must exist before the trade can be inserted.
-- This is a chain of referential integrity constraints:
--   trades → orders → users
--   trades → markets → users (via creator_id)
--
-- We need to insert some "completed" orders first to reference in trades.

-- Insert completed orders for historical trades
-- These orders are FILLED — they were matched by the engine in the past.
INSERT INTO orders (user_id, market_id, side, direction, price_cents, quantity, filled_quantity, status)
VALUES
    -- Order 10: user1 BUY YES @ 63¢ in Bitcoin market, fully filled (5 shares)
    (1, 1, 'YES', 'BUY', 63, 5, 5, 'FILLED'),
    -- Order 11: user2 SELL YES @ 63¢ in Bitcoin market, fully filled (5 shares)
    -- Actually user2 has no YES shares, so this doesn't make sense...
    -- Let's say user5 sold NO shares — but trades match BUY with SELL on same side.
    -- Correction: Let's have user1 buy additional shares from user5 who sells NO:
    -- Actually, for simplicity, let's just create consistent completed orders.
    -- user5 had NO shares and sold some.
    (5, 1, 'NO', 'SELL', 37, 5, 5, 'FILLED');

-- DBMS CONCEPT: currval() vs lastval()
-- currval('orders_id_seq') returns the most recent value generated by nextval()
-- for that sequence IN THIS SESSION. It's safe in concurrent environments because
-- each session has its own "current value" for each sequence.
--
-- In seed scripts, we can calculate the order IDs based on our insert order,
-- but using explicit IDs is safer and more readable.

-- Historical trade: user1 bought 5 NO shares from user5 at 37¢ in Bitcoin market
-- We need the order IDs from the last two inserts.
-- Given our insert order, these should be orders 10 and 11 (0-indexed from 1st order).
-- Let's use a safer approach with subqueries:
INSERT INTO trades (market_id, buy_order_id, sell_order_id, buyer_id, seller_id, side, price_cents, quantity, executed_at)
VALUES (
    1,                              -- Bitcoin market
    (SELECT id FROM orders WHERE user_id = 1 AND market_id = 1 AND side = 'YES'
        AND direction = 'BUY' AND price_cents = 63 AND status = 'FILLED' LIMIT 1),
    (SELECT id FROM orders WHERE user_id = 5 AND market_id = 1 AND side = 'NO'
        AND direction = 'SELL' AND price_cents = 37 AND status = 'FILLED' LIMIT 1),
    1,                              -- buyer: user1
    5,                              -- seller: user5
    'NO',                           -- NO shares were traded
    37,                             -- Trade price: 37¢
    5,                              -- 5 shares
    NOW() - INTERVAL '6 hours'      -- Happened 6 hours ago
);

-- Ledger entries for the historical trade
INSERT INTO ledger_entries (user_id, market_id, entry_type, amount_cents, trade_id)
VALUES
    (1, 1, 'TRADE_DEBIT',  -185,
        (SELECT id FROM trades WHERE buyer_id = 1 AND seller_id = 5 AND market_id = 1 LIMIT 1)),
    (5, 1, 'TRADE_CREDIT',  185,
        (SELECT id FROM trades WHERE buyer_id = 1 AND seller_id = 5 AND market_id = 1 LIMIT 1));


-- ============================================================================
-- VERIFY SEED DATA INTEGRITY
-- ============================================================================
--
-- DBMS CONCEPT: ASSERTION / INVARIANT CHECKING
-- PostgreSQL doesn't support SQL:2003 CREATE ASSERTION, but we can use
-- DO blocks with RAISE EXCEPTION to verify invariants post-seed.
--
-- Invariant 1: All user balances are non-negative
-- (Already enforced by CHECK constraint, but let's verify explicitly)
DO $$
BEGIN
    IF EXISTS (SELECT 1 FROM users WHERE balance_cents < 0) THEN
        RAISE EXCEPTION 'SEED INVARIANT VIOLATION: negative user balance detected';
    END IF;
END $$;

-- Invariant 2: All portfolio share counts are non-negative
DO $$
BEGIN
    IF EXISTS (SELECT 1 FROM portfolios WHERE yes_shares < 0 OR no_shares < 0) THEN
        RAISE EXCEPTION 'SEED INVARIANT VIOLATION: negative share count detected';
    END IF;
END $$;

-- Invariant 3: Filled quantity never exceeds total quantity in orders
DO $$
BEGIN
    IF EXISTS (SELECT 1 FROM orders WHERE filled_quantity > quantity) THEN
        RAISE EXCEPTION 'SEED INVARIANT VIOLATION: overfilled order detected';
    END IF;
END $$;

COMMIT;

-- ============================================================================
-- POST-SEED VERIFICATION QUERIES
-- ============================================================================
-- Run these after the transaction commits to verify the seed data:
--
-- SELECT * FROM users ORDER BY id;
-- SELECT * FROM markets ORDER BY id;
-- SELECT * FROM portfolios ORDER BY user_id, market_id;
-- SELECT * FROM orders WHERE status IN ('PENDING', 'PARTIAL') ORDER BY market_id, side, price_cents;
-- SELECT * FROM trending_markets;
-- SELECT * FROM market_odds;
-- SELECT * FROM ledger_entries ORDER BY id;
--
-- Expected: 5 users, 3 markets, 5 portfolio entries, 10+ orders, 1 trade,
--           8 ledger entries. All CHECK constraints satisfied.
-- ============================================================================
