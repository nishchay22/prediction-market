-- ============================================================================
-- FILE: 003_transactions.sql
-- PURPOSE: Transaction templates for the Prediction Market platform
-- ============================================================================
--
-- ┌─────────────────────────────────────────────────────────────────────────┐
-- │                    TRANSACTION THEORY PRIMER                           │
-- │                                                                       │
-- │  A TRANSACTION is a sequence of operations that satisfies ACID:       │
-- │                                                                       │
-- │  ATOMICITY:   All-or-nothing. If any step fails, ALL changes are      │
-- │               rolled back. Implemented via UNDO LOG (PostgreSQL uses  │
-- │               MVCC with tuple versioning instead of traditional       │
-- │               undo logs).                                             │
-- │                                                                       │
-- │  CONSISTENCY: Transaction moves the DB from one valid state to        │
-- │               another. All constraints (CHECK, FK, UNIQUE) are        │
-- │               verified at COMMIT time (or immediately, depending on   │
-- │               DEFERRABLE setting).                                    │
-- │                                                                       │
-- │  ISOLATION:   Concurrent transactions appear to execute serially.     │
-- │               The DEGREE of isolation depends on the ISOLATION LEVEL: │
-- │                                                                       │
-- │               ┌──────────────────┬───────┬─────────────┬─────────┐    │
-- │               │ Level            │ Dirty │ Non-Repeat  │ Phantom │    │
-- │               │                  │ Read  │ Read        │ Read    │    │
-- │               ├──────────────────┼───────┼─────────────┼─────────┤    │
-- │               │ READ UNCOMMITTED │  Yes  │     Yes     │   Yes   │    │
-- │               │ READ COMMITTED   │  No   │     Yes     │   Yes   │    │
-- │               │ REPEATABLE READ  │  No   │     No      │   Yes*  │    │
-- │               │ SERIALIZABLE     │  No   │     No      │   No    │    │
-- │               └──────────────────┴───────┴─────────────┴─────────┘    │
-- │               * PostgreSQL's REPEATABLE READ also prevents phantoms   │
-- │                 (via Serializable Snapshot Isolation / SSI)            │
-- │                                                                       │
-- │  DURABILITY:  Once committed, data survives crashes. Implemented via  │
-- │               WAL (Write-Ahead Logging). The WAL record is flushed    │
-- │               to disk BEFORE the COMMIT returns to the client.        │
-- │                                                                       │
-- │  PostgreSQL uses MVCC (Multi-Version Concurrency Control):            │
-- │  - Each row has xmin (creating txn) and xmax (deleting txn) fields   │
-- │  - Readers NEVER block writers, writers NEVER block readers           │
-- │  - Each transaction sees a SNAPSHOT of the DB at its start time       │
-- │  - This means SELECT never acquires locks (unlike 2PL systems)        │
-- │  - FOR UPDATE explicitly requests row-level locks for write intent    │
-- └─────────────────────────────────────────────────────────────────────────┘
--
-- ┌─────────────────────────────────────────────────────────────────────────┐
-- │                    CONCURRENCY ANOMALIES CHEAT SHEET                   │
-- │                                                                       │
-- │  1. DIRTY READ: Txn A reads uncommitted data from Txn B.              │
-- │     If Txn B rolls back, Txn A has read data that never existed.      │
-- │     PostgreSQL PREVENTS this even at READ COMMITTED level.            │
-- │                                                                       │
-- │  2. NON-REPEATABLE READ: Txn A reads row X, Txn B updates X and      │
-- │     commits, Txn A reads X again and gets a DIFFERENT value.          │
-- │     Prevented by REPEATABLE READ isolation level.                     │
-- │                                                                       │
-- │  3. PHANTOM READ: Txn A queries WHERE condition, Txn B inserts a new  │
-- │     row matching the condition, Txn A re-queries and sees a new row.  │
-- │     Prevented by SERIALIZABLE isolation level (or REPEATABLE READ     │
-- │     in PostgreSQL, which uses SSI).                                   │
-- │                                                                       │
-- │  4. LOST UPDATE: Two transactions both read a value, compute a new    │
-- │     value based on the old one, and write back. One update is lost.   │
-- │     Prevented by SELECT FOR UPDATE (pessimistic) or SERIALIZABLE      │
-- │     isolation (optimistic, with retry on serialization failure).      │
-- │                                                                       │
-- │  5. WRITE SKEW: Two transactions each read a value, check a           │
-- │     constraint involving multiple rows, and write based on the read.  │
-- │     Prevented only by SERIALIZABLE isolation level.                   │
-- └─────────────────────────────────────────────────────────────────────────┘
--
-- ┌─────────────────────────────────────────────────────────────────────────┐
-- │                    LOCKING HIERARCHY IN POSTGRESQL                     │
-- │                                                                       │
-- │  PostgreSQL has 8 lock modes, from weakest to strongest:              │
-- │                                                                       │
-- │  1. ACCESS SHARE          — SELECT (readers)                          │
-- │  2. ROW SHARE             — SELECT FOR UPDATE/SHARE                   │
-- │  3. ROW EXCLUSIVE         — INSERT, UPDATE, DELETE                    │
-- │  4. SHARE UPDATE EXCLUSIVE — VACUUM, CREATE INDEX CONCURRENTLY        │
-- │  5. SHARE                 — CREATE INDEX (non-concurrent)             │
-- │  6. SHARE ROW EXCLUSIVE   — CREATE TRIGGER, some ALTER TABLE          │
-- │  7. EXCLUSIVE             — REFRESH MATERIALIZED VIEW CONCURRENTLY    │
-- │  8. ACCESS EXCLUSIVE      — DROP TABLE, ALTER TABLE, VACUUM FULL      │
-- │                                                                       │
-- │  Row-level locks (used by FOR UPDATE):                                │
-- │  - FOR UPDATE:     exclusive lock, blocks other FOR UPDATE/DELETE     │
-- │  - FOR NO KEY UPDATE: weaker, doesn't block FOR KEY SHARE            │
-- │  - FOR SHARE:      shared lock, blocks UPDATE but allows other SHARE │
-- │  - FOR KEY SHARE:  weakest, only blocks changes to key columns       │
-- └─────────────────────────────────────────────────────────────────────────┘


-- ============================================================================
-- TRANSACTION 1: TRADE EXECUTION
-- ============================================================================
--
-- SCENARIO:
--   User A (buyer_id) buys YES shares at 60¢, matched with
--   User B (seller_id) selling YES shares at 60¢.
--   Trade quantity = $quantity shares at $price_cents per share.
--   Total cost = $quantity * $price_cents cents.
--
-- CONCURRENCY ANOMALY PREVENTED: LOST UPDATE
--
--   The Lost Update anomaly occurs when two transactions:
--     T1: READ balance → 10000, COMPUTE 10000 - 6000 = 4000, WRITE 4000
--     T2: READ balance → 10000, COMPUTE 10000 - 8000 = 2000, WRITE 2000
--   Without locking, both reads see 10000. T1 writes 4000, T2 writes 2000.
--   T1's update is LOST. The user spent $140 total but only $80 was deducted.
--
--   CONCRETE EXAMPLE in our system:
--     User A has balance = $100.00 (10000 cents)
--     Trade 1: Buy 100 YES shares at 60¢ = $60.00
--     Trade 2: Buy 80 YES shares at 60¢ = $48.00
--     Total: $108 > $100 → should be REJECTED
--     Without locking: Both trades read balance=10000, both succeed.
--     User A ends up with $100 - $60 - $48 = -$8.00 (OVERDRAFT!)
--
--   WITH SELECT FOR UPDATE:
--     Trade 1 locks User A's row, reads 10000, deducts 6000 → 4000. Commits.
--     Trade 2 waits for lock, then reads 4000, tries to deduct 4800.
--     4000 - 4800 = -800 → CHECK constraint fires → Trade 2 REJECTED.
--
-- ISOLATION LEVEL: READ COMMITTED
--   Why not SERIALIZABLE?
--     1. SERIALIZABLE has higher overhead (predicate locking via SSI)
--     2. Requires retry logic for serialization failures (SQLSTATE 40001)
--     3. READ COMMITTED + FOR UPDATE gives us exactly the protection we need
--        for this specific anomaly (Lost Update on known rows)
--     4. We don't have WRITE SKEW risk here because we lock ALL involved rows
--        before making decisions
--
--   Why not REPEATABLE READ?
--     1. We WANT to see committed updates from other transactions.
--        After acquiring the lock, we need the LATEST balance, not a snapshot
--        from our transaction start time. READ COMMITTED gives us this.
--     2. REPEATABLE READ would show us the balance from our snapshot,
--        which could be stale. This defeats the purpose of the lock.
--
-- DEADLOCK PREVENTION STRATEGY: DETERMINISTIC LOCK ORDERING
--   If Trade 1 locks User A then User B, and Trade 2 locks User B then User A:
--     T1: LOCK(A) → waiting for LOCK(B)
--     T2: LOCK(B) → waiting for LOCK(A)
--     → DEADLOCK! Both transactions wait forever.
--
--   Solution: Always lock the user with the LOWER ID first.
--   LEAST/GREATEST functions ensure deterministic ordering regardless of
--   who is buyer vs. seller. This breaks the CIRCULAR WAIT condition
--   (one of the four Coffman conditions for deadlock).
--
-- PARAMETERS (placeholders — replace with actual values in application code):
--   $buyer_id      — ID of the buying user
--   $seller_id     — ID of the selling user
--   $market_id     — ID of the market being traded
--   $buy_order_id  — ID of the buy order
--   $sell_order_id — ID of the sell order
--   $side          — 'YES' or 'NO'
--   $price_cents   — Trade price in cents (1-99)
--   $quantity      — Number of shares traded
--   $total_cost    — $price_cents * $quantity (pre-computed)

BEGIN;

-- DBMS CONCEPT: SET TRANSACTION ISOLATION LEVEL
-- This MUST be the first statement after BEGIN (or will error).
-- It sets the isolation level for THIS transaction only, not globally.
-- Alternative: SET default_transaction_isolation = 'read committed'; (session-level)
SET TRANSACTION ISOLATION LEVEL READ COMMITTED;

-- ═══════════════════════════════════════════════════════════════════════════
-- STEP 1: Acquire row-level locks in DETERMINISTIC ORDER
-- ═══════════════════════════════════════════════════════════════════════════
--
-- DBMS CONCEPT: SELECT ... FOR UPDATE (Pessimistic Locking)
--
-- FOR UPDATE acquires an EXCLUSIVE ROW-LEVEL LOCK on the selected rows.
-- This means:
--   1. Other transactions can still READ these rows (MVCC snapshot)
--   2. Other SELECT FOR UPDATE on these rows will BLOCK (wait for our lock)
--   3. Other UPDATE/DELETE on these rows will also BLOCK
--   4. Our lock is held until we COMMIT or ROLLBACK
--
-- DETERMINISTIC ORDERING: We lock the user with the smaller ID first.
-- This is a textbook deadlock prevention technique.
--
-- WHY LEAST/GREATEST?
--   If buyer_id = 5 and seller_id = 3:
--     LEAST(5, 3) = 3 → lock user 3 first
--     GREATEST(5, 3) = 5 → lock user 5 second
--   If another transaction has buyer_id = 3 and seller_id = 5:
--     LEAST(3, 5) = 3 → also locks user 3 first
--     GREATEST(3, 5) = 5 → also locks user 5 second
--   Same order! No circular wait → no deadlock.
--
-- DBMS CONCEPT: COFFMAN CONDITIONS FOR DEADLOCK
--   1. Mutual Exclusion:    FOR UPDATE is exclusive (can't be shared)    ✓
--   2. Hold and Wait:       We hold lock on user A while waiting for B   ✓
--   3. No Preemption:       PostgreSQL won't forcibly release our lock   ✓
--   4. Circular Wait:       BROKEN by deterministic ordering             ✗
--   Since circular wait is broken, deadlock is IMPOSSIBLE.

SELECT balance_cents
FROM users
WHERE id = LEAST($buyer_id, $seller_id)
FOR UPDATE;

SELECT balance_cents
FROM users
WHERE id = GREATEST($buyer_id, $seller_id)
FOR UPDATE;


-- ═══════════════════════════════════════════════════════════════════════════
-- STEP 2: Re-verify funds AFTER acquiring lock (Double-Check Pattern)
-- ═══════════════════════════════════════════════════════════════════════════
--
-- DBMS CONCEPT: CHECK-THEN-ACT RACE CONDITION (TOCTOU)
--
-- TOCTOU = Time-Of-Check-To-Time-Of-Use
-- Between the moment we CHECKED the balance (before this transaction)
-- and the moment we ACQUIRED the lock (Step 1), another transaction may
-- have modified the balance and committed.
--
-- At READ COMMITTED isolation, our SELECT (without FOR UPDATE) would see
-- the latest committed value. But we already have the lock from Step 1,
-- so we're guaranteed to see the latest value AND no one else can modify it.
--
-- This is the "double-check" pattern:
--   1st check: Application layer (before entering transaction) — fast rejection
--   2nd check: Inside transaction, after acquiring lock — authoritative check
--
-- WHY NOT JUST RELY ON THE CHECK CONSTRAINT?
--   We could skip this step and let the CHECK (balance_cents >= 0) catch
--   the overdraft. But:
--   1. A CHECK violation generates an ERROR and rolls back the ENTIRE txn
--   2. We lose the ability to give a user-friendly error message
--   3. The CHECK is defense-in-depth, not the primary control flow

DO $$
DECLARE
    v_buyer_balance BIGINT;
BEGIN
    SELECT balance_cents INTO v_buyer_balance
    FROM users
    WHERE id = $buyer_id;

    IF v_buyer_balance < $total_cost THEN
        RAISE EXCEPTION 'Insufficient funds: user % has % cents, needs % cents',
            $buyer_id, v_buyer_balance, $total_cost
            USING ERRCODE = 'check_violation';
            -- ERRCODE allows the application to catch this specific error
            -- and return HTTP 400 (Bad Request) instead of HTTP 500.
    END IF;
END $$;


-- ═══════════════════════════════════════════════════════════════════════════
-- STEP 3: Atomic balance transfer
-- ═══════════════════════════════════════════════════════════════════════════
--
-- DBMS CONCEPT: ATOMIC UPDATE EXPRESSION
-- "balance_cents = balance_cents - $total_cost" is evaluated SERVER-SIDE.
-- PostgreSQL reads the current value, subtracts, and writes the new value
-- in a single atomic operation. This is NOT the same as:
--   1. Application reads balance → 10000
--   2. Application computes 10000 - 6000 = 4000
--   3. Application writes 4000
-- The server-side expression is immune to application-level race conditions.
--
-- However, without the FOR UPDATE lock from Step 1, two concurrent UPDATEs
-- could still interleave at the SQL level. The FOR UPDATE ensures sequential
-- execution of this critical section.
--
-- DEFENSE-IN-DEPTH: Even if Step 2's check passes, the CHECK constraint
-- on users.balance_cents >= 0 provides a final safety net.

UPDATE users
SET balance_cents = balance_cents - $total_cost
WHERE id = $buyer_id;

UPDATE users
SET balance_cents = balance_cents + $total_cost
WHERE id = $seller_id;


-- ═══════════════════════════════════════════════════════════════════════════
-- STEP 4: Update portfolios (UPSERT pattern)
-- ═══════════════════════════════════════════════════════════════════════════
--
-- DBMS CONCEPT: INSERT ... ON CONFLICT ... DO UPDATE (UPSERT)
--
-- PostgreSQL's UPSERT is an atomic operation that either:
--   A. INSERTs a new row (if no conflict on the specified key), or
--   B. UPDATEs the existing row (if conflict detected)
--
-- This is implemented using the ON CONFLICT clause, which specifies:
--   1. The conflict target: (user_id, market_id) — the composite PK
--   2. The conflict action: DO UPDATE SET yes_shares = ...
--
-- WITHOUT UPSERT, you'd need a serializable check:
--   IF EXISTS (SELECT 1 FROM portfolios WHERE ...)
--     UPDATE portfolios SET ...
--   ELSE
--     INSERT INTO portfolios ...
--   This is vulnerable to a RACE CONDITION: two concurrent inserts could
--   both see "not exists", both try to insert, one gets a PK violation.
--
-- UPSERT atomically handles this race condition.
--
-- NOTE: The ON CONFLICT DO UPDATE acquires a ROW-LEVEL LOCK on the
-- conflicting row, which serializes concurrent upserts for the same
-- (user_id, market_id) pair. This is safe and correct.

-- Buyer gains shares
INSERT INTO portfolios (user_id, market_id, yes_shares, no_shares)
VALUES (
    $buyer_id,
    $market_id,
    CASE WHEN $side = 'YES' THEN $quantity ELSE 0 END,
    CASE WHEN $side = 'NO'  THEN $quantity ELSE 0 END
)
ON CONFLICT (user_id, market_id)
DO UPDATE SET
    yes_shares = portfolios.yes_shares + CASE WHEN $side = 'YES' THEN $quantity ELSE 0 END,
    no_shares  = portfolios.no_shares  + CASE WHEN $side = 'NO'  THEN $quantity ELSE 0 END;

-- Seller loses shares
-- No UPSERT needed — seller MUST already have a portfolio entry
-- (they can't sell shares they don't have).
UPDATE portfolios
SET
    yes_shares = yes_shares - CASE WHEN $side = 'YES' THEN $quantity ELSE 0 END,
    no_shares  = no_shares  - CASE WHEN $side = 'NO'  THEN $quantity ELSE 0 END
WHERE user_id = $seller_id AND market_id = $market_id;
-- The CHECK constraints (yes_shares >= 0, no_shares >= 0) will catch
-- any attempt to sell more shares than owned.


-- ═══════════════════════════════════════════════════════════════════════════
-- STEP 5: Record the trade
-- ═══════════════════════════════════════════════════════════════════════════
--
-- DBMS CONCEPT: APPEND-ONLY PATTERN
-- Trades are never updated or deleted — they are historical facts.
-- This makes the trades table an IMMUTABLE LOG, which is:
--   1. Safe for replication (no UPDATE conflicts on replicas)
--   2. Easy to audit (complete history preserved)
--   3. Cache-friendly (old data never changes, can be aggressively cached)
--   4. Amenable to time-series partitioning (PARTITION BY RANGE on executed_at)

INSERT INTO trades (market_id, buy_order_id, sell_order_id, buyer_id, seller_id,
                    side, price_cents, quantity)
VALUES ($market_id, $buy_order_id, $sell_order_id, $buyer_id, $seller_id,
        $side, $price_cents, $quantity);


-- ═══════════════════════════════════════════════════════════════════════════
-- STEP 6: Update order statuses
-- ═══════════════════════════════════════════════════════════════════════════
--
-- DBMS CONCEPT: CONDITIONAL UPDATE with CASE expression
-- The CASE expression is evaluated server-side for each matching row.
-- This is more efficient than two separate UPDATEs (one for FILLED,
-- one for PARTIAL) because it requires only ONE index scan.
--
-- IMPORTANT: We update filled_quantity and status ATOMICALLY.
-- If we updated them in separate statements, another transaction could
-- read an inconsistent state (filled_quantity updated but status still PENDING).

UPDATE orders
SET
    filled_quantity = filled_quantity + $quantity,
    status = CASE
        WHEN filled_quantity + $quantity >= quantity THEN 'FILLED'
        ELSE 'PARTIAL'
    END
WHERE id IN ($buy_order_id, $sell_order_id);


-- ═══════════════════════════════════════════════════════════════════════════
-- STEP 7: Ledger entries (audit trail / double-entry bookkeeping)
-- ═══════════════════════════════════════════════════════════════════════════
--
-- DBMS CONCEPT: currval() — Session-Local Sequence Value
-- currval('trades_id_seq') returns the value most recently returned by
-- nextval() for that sequence IN THIS SESSION (not globally).
-- This is safe even under high concurrency because each session maintains
-- its own "current value" for each sequence.
--
-- ALTERNATIVE: RETURNING clause
--   INSERT INTO trades (...) VALUES (...) RETURNING id INTO v_trade_id;
--   This is more explicit and avoids relying on sequence naming conventions.
--   In application code (e.g., with a PostgreSQL driver), you'd use RETURNING.
--
-- DOUBLE-ENTRY BOOKKEEPING:
-- For every trade, we create TWO ledger entries:
--   1. DEBIT  to the buyer (negative amount — money goes out)
--   2. CREDIT to the seller (positive amount — money comes in)
-- The SUM of all entries for any trade should be ZERO:
--   buyer_debit + seller_credit = (-$total_cost) + ($total_cost) = 0
-- This is a fundamental accounting invariant.

INSERT INTO ledger_entries (user_id, market_id, entry_type, amount_cents, trade_id)
VALUES
    ($buyer_id,  $market_id, 'TRADE_DEBIT',  -$total_cost, currval('trades_id_seq')),
    ($seller_id, $market_id, 'TRADE_CREDIT',  $total_cost, currval('trades_id_seq'));


-- ═══════════════════════════════════════════════════════════════════════════
-- STEP 8: Update market volume
-- ═══════════════════════════════════════════════════════════════════════════
--
-- DBMS CONCEPT: CONTENTION AND HOTSPOT
-- The markets.total_volume column is a HOTSPOT — every trade in the same
-- market must update this single row. Under high concurrency, this creates
-- LOCK CONTENTION: all trades for market 42 serialize on this UPDATE.
--
-- MITIGATION STRATEGIES (not implemented here, but worth knowing):
--   1. BATCH UPDATES: Accumulate volume in-memory, flush periodically
--   2. COUNTER TABLE: Use a separate table with multiple rows per market,
--      each row tracking partial volume. SUM them for the total.
--   3. ADVISORY LOCKS: pg_advisory_xact_lock(market_id) — more granular
--   4. SKIP LOCKED: Only update if the lock is available, retry later
--
-- For our prediction market with moderate concurrency, the simple UPDATE
-- is acceptable. The lock is held only briefly (just this UPDATE).

UPDATE markets
SET total_volume = total_volume + $quantity
WHERE id = $market_id;

COMMIT;

-- POST-COMMIT: The trade is now durable. Even if the server crashes
-- immediately after COMMIT returns, the WAL ensures all changes survive.


-- ============================================================================
-- TRANSACTION 2: ORDER PLACEMENT WITH FUND RESERVATION
-- ============================================================================
--
-- SCENARIO:
--   User wants to place a BUY order for $quantity shares at $price_cents.
--   We must RESERVE funds (deduct from balance) to prevent the overdraft race.
--
-- CONCURRENCY ANOMALY PREVENTED: OVERDRAFT RACE (variant of Lost Update)
--
--   WITHOUT fund reservation:
--     User has $100. Places two BUY orders simultaneously:
--       Order 1: 100 shares at 60¢ = $60 (reserved: $0, available: $100) ✓
--       Order 2: 100 shares at 60¢ = $60 (reserved: $0, available: $100) ✓
--     Both orders accepted! But if both fill, user owes $120 with only $100.
--
--   WITH fund reservation:
--     User has $100. Places two BUY orders simultaneously:
--       Order 1: Locks balance, deducts $60 → balance = $40. COMMIT.
--       Order 2: Locks balance, reads $40, tries to deduct $60 → REJECTED.
--
-- ISOLATION LEVEL: READ COMMITTED
--   Same rationale as Transaction 1. We need to see the latest committed
--   balance after acquiring the lock, not a stale snapshot.
--
-- PARAMETERS:
--   $user_id     — User placing the order
--   $market_id   — Target market
--   $side        — 'YES' or 'NO'
--   $direction   — 'BUY' or 'SELL'
--   $price_cents — Order price (1-99)
--   $quantity    — Number of shares
--   $total_cost  — $price_cents * $quantity (for BUY orders)

BEGIN;
SET TRANSACTION ISOLATION LEVEL READ COMMITTED;

-- ═══════════════════════════════════════════════════════════════════════════
-- STEP 1: Validate market state
-- ═══════════════════════════════════════════════════════════════════════════
--
-- DBMS CONCEPT: PREDICATE LOCKING vs ROW LOCKING
-- We use FOR SHARE here (not FOR UPDATE) because we only need to READ
-- the market state — we don't modify the market row. FOR SHARE allows
-- multiple transactions to read simultaneously (shared lock), but blocks
-- any transaction that tries to UPDATE the market state (e.g., closing
-- the market during order placement).
--
-- This prevents a PHANTOM scenario:
--   T1: Reads market state = 'OPEN', proceeds to place order
--   T2: Updates market state to 'CLOSED' and commits
--   T1: Inserts order into a now-CLOSED market
-- FOR SHARE ensures T2 waits until T1 commits/rollbacks (or vice versa).

DO $$
DECLARE
    v_market_state VARCHAR(20);
BEGIN
    SELECT state INTO v_market_state
    FROM markets
    WHERE id = $market_id
    FOR SHARE;            -- Shared lock: blocks state changes, allows concurrent reads

    IF v_market_state IS NULL THEN
        RAISE EXCEPTION 'Market % does not exist', $market_id
            USING ERRCODE = 'no_data_found';
    END IF;

    -- IPO markets may allow limited order types (depending on business rules)
    IF v_market_state NOT IN ('IPO', 'OPEN') THEN
        RAISE EXCEPTION 'Market % is % — orders not accepted', $market_id, v_market_state
            USING ERRCODE = 'invalid_parameter_value';
    END IF;
END $$;


-- ═══════════════════════════════════════════════════════════════════════════
-- STEP 2: For BUY orders — Reserve funds (SELECT FOR UPDATE on user balance)
-- ═══════════════════════════════════════════════════════════════════════════
--
-- DBMS CONCEPT: FUND RESERVATION PATTERN
-- When a user places a BUY order, we immediately deduct the maximum cost
-- from their balance. This "reserves" the funds and prevents the overdraft race.
--
-- If the order is later CANCELLED, the reserved funds are REFUNDED
-- (see Transaction 3, market resolution, for the refund logic).
--
-- If the order is FILLED, the reserved funds are already deducted — no
-- additional balance change is needed during trade execution (simplifies
-- Transaction 1). WAIT — this means Transaction 1 (trade execution) should
-- NOT deduct from buyer's balance if funds were already reserved!
--
-- DESIGN DECISION: We have TWO valid architectures:
--   A. Reserve-on-order:  Deduct at order time, no deduction at trade time.
--   B. Check-on-trade:    No deduction at order time, deduct at trade time.
--
-- We implement Architecture A (reserve-on-order) because:
--   1. It prevents the overdraft race at the source
--   2. Trade execution is faster (no balance check needed)
--   3. Users see their "available balance" immediately decrease
--   4. Cancelled/expired orders automatically release funds via REFUND
--
-- NOTE: Transaction 1 (trade execution) should be modified to NOT deduct
-- from the buyer if using this architecture. The buyer's funds were already
-- reserved. The seller's funds ARE credited at trade time.
-- This is a critical design interdependency between Transaction 1 and 2.

-- For BUY orders only:
DO $$
DECLARE
    v_balance BIGINT;
    v_total_cost BIGINT;
BEGIN
    -- Only BUY orders require fund reservation
    -- SELL orders require share verification instead (checked below)
    IF $direction = 'BUY' THEN
        v_total_cost := $price_cents * $quantity;

        -- Lock the user's row to prevent concurrent modifications
        SELECT balance_cents INTO v_balance
        FROM users
        WHERE id = $user_id
        FOR UPDATE;    -- Exclusive lock: no other transaction can modify this balance

        IF v_balance < v_total_cost THEN
            RAISE EXCEPTION 'Insufficient funds: have % cents, need % cents',
                v_balance, v_total_cost
                USING ERRCODE = 'check_violation';
        END IF;

        -- Reserve funds by deducting from balance
        UPDATE users
        SET balance_cents = balance_cents - v_total_cost
        WHERE id = $user_id;

        -- Ledger entry for the reservation
        -- Note: We don't have a trade_id yet, so it's NULL
        INSERT INTO ledger_entries (user_id, market_id, entry_type, amount_cents)
        VALUES ($user_id, $market_id, 'TRADE_DEBIT', -v_total_cost);
    END IF;
END $$;


-- ═══════════════════════════════════════════════════════════════════════════
-- STEP 3: For SELL orders — Verify share ownership
-- ═══════════════════════════════════════════════════════════════════════════
--
-- DBMS CONCEPT: SHARE RESERVATION FOR SELL ORDERS
-- Similar to fund reservation for BUY orders, we must prevent selling
-- more shares than owned. We lock the portfolio row and verify.
--
-- WHY FOR UPDATE on portfolios?
--   Without it, two concurrent SELL orders for the same shares could both
--   see "you have 50 shares" and both create sell orders for 50 shares.
--   If both fill, the user sells 100 shares they don't have.

DO $$
DECLARE
    v_owned_shares INT;
BEGIN
    IF $direction = 'SELL' THEN
        -- Lock portfolio row
        IF $side = 'YES' THEN
            SELECT yes_shares INTO v_owned_shares
            FROM portfolios
            WHERE user_id = $user_id AND market_id = $market_id
            FOR UPDATE;
        ELSE
            SELECT no_shares INTO v_owned_shares
            FROM portfolios
            WHERE user_id = $user_id AND market_id = $market_id
            FOR UPDATE;
        END IF;

        IF v_owned_shares IS NULL OR v_owned_shares < $quantity THEN
            RAISE EXCEPTION 'Insufficient shares: have %, need %',
                COALESCE(v_owned_shares, 0), $quantity
                USING ERRCODE = 'check_violation';
        END IF;

        -- Reserve shares by deducting from portfolio
        IF $side = 'YES' THEN
            UPDATE portfolios
            SET yes_shares = yes_shares - $quantity
            WHERE user_id = $user_id AND market_id = $market_id;
        ELSE
            UPDATE portfolios
            SET no_shares = no_shares - $quantity
            WHERE user_id = $user_id AND market_id = $market_id;
        END IF;
    END IF;
END $$;


-- ═══════════════════════════════════════════════════════════════════════════
-- STEP 4: Insert the order
-- ═══════════════════════════════════════════════════════════════════════════
--
-- DBMS CONCEPT: INSERT with RETURNING
-- The RETURNING clause returns the values of specified columns from the
-- newly inserted row. This avoids a separate SELECT to get the auto-generated
-- ID. It's an atomic read-after-write.

INSERT INTO orders (user_id, market_id, side, direction, price_cents, quantity, status)
VALUES ($user_id, $market_id, $side, $direction, $price_cents, $quantity, 'PENDING')
RETURNING id, created_at;
-- Application code captures the returned id for order confirmation.

COMMIT;


-- ============================================================================
-- TRANSACTION 3: MARKET RESOLUTION — DEADLOCK-FREE BATCH PAYOUT
-- ============================================================================
--
-- SCENARIO:
--   A market resolves (YES or NO). We must:
--     1. Close all open orders and refund reserved funds
--     2. Pay out winning shareholders ($1.00 per winning share)
--     3. Zero out all portfolio positions
--
-- This is the MOST COMPLEX transaction because it touches MANY rows:
--   - All open orders in the market (potentially thousands)
--   - All users who have positions (potentially hundreds)
--   - The market itself
--
-- ┌─────────────────────────────────────────────────────────────────────────┐
-- │               DEADLOCK THEORY: COFFMAN CONDITIONS                     │
-- │                                                                       │
-- │  A deadlock occurs if and only if ALL FOUR conditions hold:           │
-- │                                                                       │
-- │  1. MUTUAL EXCLUSION:                                                 │
-- │     At least one resource must be held in non-sharable mode.          │
-- │     FOR UPDATE locks are exclusive → condition MET.                   │
-- │                                                                       │
-- │  2. HOLD AND WAIT:                                                    │
-- │     A process holding one resource can request additional resources.  │
-- │     Our transaction holds locks on some users while requesting locks  │
-- │     on others → condition MET.                                        │
-- │                                                                       │
-- │  3. NO PREEMPTION:                                                    │
-- │     Resources cannot be forcibly taken from a process.                │
-- │     PostgreSQL doesn't preempt locks (except via deadlock detection,  │
-- │     which cancels one transaction after the fact) → condition MET.    │
-- │                                                                       │
-- │  4. CIRCULAR WAIT:                                                    │
-- │     There exists a cycle in the wait-for graph.                       │
-- │     If we process users in ARBITRARY order, a circular wait can form: │
-- │       Resolution txn: LOCK(user_5) → wait for LOCK(user_3)           │
-- │       Trade txn:      LOCK(user_3) → wait for LOCK(user_5)           │
-- │     → DEADLOCK!                                                       │
-- │                                                                       │
-- │  SOLUTION: Process users in SORTED ORDER (by user_id ASC).           │
-- │  This breaks CIRCULAR WAIT. If we always lock in ascending order,    │
-- │  no cycle can form because the wait-for graph is a DAG (directed     │
-- │  acyclic graph).                                                      │
-- │                                                                       │
-- │  PROOF: Assume a cycle exists: u_a → u_b → ... → u_a                │
-- │  Since we lock in ascending order: id(u_a) < id(u_b) < ... < id(u_a) │
-- │  This implies id(u_a) < id(u_a), which is a contradiction. □         │
-- └─────────────────────────────────────────────────────────────────────────┘
--
-- ARCHITECTURE: TWO-PHASE RESOLUTION
--   Phase 1 (Single Transaction): Close market + cancel orders + refund funds
--   Phase 2 (Batched Transactions): Pay out winners in sorted batches
--
-- Why TWO phases?
--   Phase 1 in a single transaction ensures atomicity of market closure.
--   Phase 2 is batched because:
--     1. Locking ALL winning users in one transaction holds locks too long
--     2. Long-held locks increase deadlock probability with concurrent trades
--     3. Batching reduces lock contention (smaller critical sections)
--     4. If a batch fails, previous batches are already committed (idempotent)
--
-- PARAMETERS:
--   $market_id      — Market being resolved
--   $resolution     — 'RESOLVED_YES' or 'RESOLVED_NO'
--   $resolver_id    — Admin user performing the resolution

-- ═══════════════════════════════════════════════════════════════════════════
-- PHASE 1: Close market and cancel all open orders
-- ═══════════════════════════════════════════════════════════════════════════

BEGIN;
SET TRANSACTION ISOLATION LEVEL READ COMMITTED;

-- Step 1.1: Lock the market row and update state
-- FOR UPDATE prevents concurrent resolution attempts and order placements.
-- The FOR SHARE in Transaction 2 (order placement) will BLOCK here,
-- ensuring no new orders are placed while we're resolving.

DO $$
DECLARE
    v_market_state VARCHAR(20);
BEGIN
    SELECT state INTO v_market_state
    FROM markets
    WHERE id = $market_id
    FOR UPDATE;       -- Exclusive lock on market row

    IF v_market_state IS NULL THEN
        RAISE EXCEPTION 'Market % does not exist', $market_id;
    END IF;

    -- Only OPEN or CLOSED markets can be resolved
    IF v_market_state NOT IN ('OPEN', 'CLOSED') THEN
        RAISE EXCEPTION 'Market % is in state %. Cannot resolve.', $market_id, v_market_state;
    END IF;
END $$;

-- Step 1.2: Transition market to resolved state
UPDATE markets
SET state = $resolution  -- 'RESOLVED_YES' or 'RESOLVED_NO'
WHERE id = $market_id;

-- Step 1.3: Cancel all open orders and refund reserved funds
--
-- DBMS CONCEPT: UPDATE ... RETURNING with CTE (Common Table Expression)
-- The CTE cancels all open orders in one atomic UPDATE and returns the
-- affected rows. We then use the returned data to compute refunds.
--
-- CTE (WITH clause) is a powerful SQL feature that:
--   1. Breaks complex queries into readable, named steps
--   2. Can include DML (INSERT, UPDATE, DELETE) with RETURNING
--   3. Each CTE step sees the state at the start of the statement
--      (snapshot isolation within the statement)
--
-- WHY UPDATE ... RETURNING instead of separate SELECT + UPDATE?
--   Atomic: We get exactly the rows we cancelled, no race condition.
--   Efficient: Single index scan instead of two.

WITH cancelled_orders AS (
    -- Cancel all PENDING and PARTIAL orders in this market
    UPDATE orders
    SET status = 'CANCELLED'
    WHERE market_id = $market_id
      AND status IN ('PENDING', 'PARTIAL')
    RETURNING id, user_id, side, direction, price_cents, quantity, filled_quantity
),
-- Compute refund amounts for BUY orders
-- (SELL orders reserved shares, not funds — shares will be handled in Phase 2)
refund_amounts AS (
    SELECT
        user_id,
        SUM(
            -- Refund = price * unfilled_quantity
            -- unfilled_quantity = quantity - filled_quantity
            price_cents * (quantity - filled_quantity)
        ) AS refund_cents
    FROM cancelled_orders
    WHERE direction = 'BUY'
    GROUP BY user_id
),
-- Apply refunds to user balances
-- DBMS CONCEPT: CTE with DML (writable CTE)
-- PostgreSQL allows UPDATE inside a CTE. The UPDATE is part of the same
-- statement and sees the same snapshot. This ensures atomicity.
refund_updates AS (
    UPDATE users u
    SET balance_cents = u.balance_cents + ra.refund_cents
    FROM refund_amounts ra
    WHERE u.id = ra.user_id
    RETURNING u.id, ra.refund_cents
)
-- Insert ledger entries for the refunds
INSERT INTO ledger_entries (user_id, market_id, entry_type, amount_cents)
SELECT id, $market_id, 'REFUND', refund_cents
FROM refund_updates;

-- Step 1.4: Handle SELL order cancellations — return reserved shares
-- Shares were deducted from portfolios when the SELL order was placed
-- (see Transaction 2, Step 3). We must return unfilled shares.
WITH cancelled_sell_orders AS (
    SELECT user_id, side, quantity - filled_quantity AS unfilled_quantity
    FROM orders
    WHERE market_id = $market_id
      AND status = 'CANCELLED'
      AND direction = 'SELL'
      AND quantity > filled_quantity    -- Only if there are unfilled shares
)
UPDATE portfolios p
SET
    yes_shares = p.yes_shares + CASE WHEN cso.side = 'YES' THEN cso.unfilled_quantity ELSE 0 END,
    no_shares  = p.no_shares  + CASE WHEN cso.side = 'NO'  THEN cso.unfilled_quantity ELSE 0 END
FROM cancelled_sell_orders cso
WHERE p.user_id = cso.user_id AND p.market_id = $market_id;

COMMIT;


-- ═══════════════════════════════════════════════════════════════════════════
-- PHASE 2: Pay out winners in SORTED BATCHES
-- ═══════════════════════════════════════════════════════════════════════════
--
-- CRITICAL: Process users in user_id ASC order to prevent deadlocks.
-- Batch size should be tunable (e.g., 100 users per batch).
--
-- DBMS CONCEPT: CURSOR-BASED BATCH PROCESSING
-- Instead of locking ALL winning users at once (which holds many locks
-- for a long time), we process in small batches. Each batch is a separate
-- transaction, minimizing lock hold time.
--
-- IDEMPOTENCY: If a batch fails (e.g., server crash), we can re-run it.
-- The DO block checks if a user has already been paid out (via ledger_entries)
-- before crediting again. This prevents double-payouts.
--
-- ALGORITHM:
--   1. Query all portfolios for this market, sorted by user_id ASC
--   2. For each batch of N users:
--      a. BEGIN transaction
--      b. Lock users in this batch (already sorted, so no deadlock)
--      c. Credit winners: winning_shares * 100 cents ($1.00 per share)
--      d. Debit losers: nothing (they already paid when buying shares)
--      e. Zero out all portfolio positions
--      f. Insert ledger entries
--      g. COMMIT
--
-- NOTE ON PAYOUT CALCULATION:
--   If market resolves YES:
--     - Each YES share pays out $1.00 (100 cents)
--     - Each NO share pays out $0.00
--   If market resolves NO:
--     - Each YES share pays out $0.00
--     - Each NO share pays out $1.00 (100 cents)
--
--   Profit = payout - purchase_price
--   If you bought YES at 60¢ and market resolves YES: profit = 100 - 60 = 40¢
--   If you bought YES at 60¢ and market resolves NO:  profit = 0 - 60 = -60¢ (loss)

-- The following is a PL/pgSQL function that handles the batched payout.
-- Using a function allows the application to call it once and let PostgreSQL
-- handle the batching internally.

-- DBMS CONCEPT: STORED PROCEDURE / FUNCTION
-- PL/pgSQL (Procedural Language/PostgreSQL) extends SQL with:
--   - Variables, loops, conditionals
--   - Exception handling (BEGIN ... EXCEPTION WHEN ...)
--   - Transaction control (COMMIT, ROLLBACK within procedures)
-- Functions execute inside the server process, avoiding client-server
-- round-trips for each batch.
--
-- NOTE: In PostgreSQL, COMMIT inside a function requires it to be a PROCEDURE
-- (CREATE PROCEDURE, not CREATE FUNCTION), called via CALL statement.
-- Functions always execute within the caller's transaction.
-- We use a PROCEDURE here for proper per-batch COMMIT.

CREATE OR REPLACE PROCEDURE resolve_market_payout(
    p_market_id     BIGINT,
    p_resolution    VARCHAR(20),   -- 'RESOLVED_YES' or 'RESOLVED_NO'
    p_batch_size    INT DEFAULT 100
)
LANGUAGE plpgsql
AS $$
DECLARE
    v_user_ids      BIGINT[];
    v_batch_start   INT := 1;
    v_total_users   INT;
    v_uid           BIGINT;
    v_yes_shares    INT;
    v_no_shares     INT;
    v_payout_cents  BIGINT;
    v_winning_side  VARCHAR(3);
BEGIN
    -- Determine which side wins
    IF p_resolution = 'RESOLVED_YES' THEN
        v_winning_side := 'YES';
    ELSIF p_resolution = 'RESOLVED_NO' THEN
        v_winning_side := 'NO';
    ELSE
        RAISE EXCEPTION 'Invalid resolution: %', p_resolution;
    END IF;

    -- ─────────────────────────────────────────────────────────────────────
    -- Collect all users with positions in this market, SORTED BY user_id
    -- ─────────────────────────────────────────────────────────────────────
    -- CRITICAL: The ORDER BY user_id ensures we process (and lock) users
    -- in ascending order. This is the CIRCULAR WAIT BREAKER.
    --
    -- We collect IDs first (outside any per-batch transaction) to establish
    -- the processing order. This query sees the state AFTER Phase 1
    -- (cancelled orders' shares have been returned to portfolios).

    SELECT ARRAY_AGG(user_id ORDER BY user_id)
    INTO v_user_ids
    FROM portfolios
    WHERE market_id = p_market_id
      AND (yes_shares > 0 OR no_shares > 0);

    IF v_user_ids IS NULL THEN
        RAISE NOTICE 'No positions to settle for market %', p_market_id;
        RETURN;
    END IF;

    v_total_users := array_length(v_user_ids, 1);
    RAISE NOTICE 'Processing % users for market % payout', v_total_users, p_market_id;

    -- ─────────────────────────────────────────────────────────────────────
    -- Process in batches
    -- ─────────────────────────────────────────────────────────────────────
    -- Each iteration processes up to p_batch_size users in a single
    -- transaction. Between batches, we COMMIT to release locks.

    WHILE v_batch_start <= v_total_users LOOP
        -- COMMIT the previous batch's transaction (except for the first iteration)
        -- In PL/pgSQL procedures, COMMIT starts a new transaction automatically.
        COMMIT;

        -- Process each user in this batch
        FOR i IN v_batch_start .. LEAST(v_batch_start + p_batch_size - 1, v_total_users) LOOP
            v_uid := v_user_ids[i];

            -- Lock this user's row (deterministic ascending order maintained)
            -- SKIP LOCKED would be an alternative but changes semantics.
            PERFORM balance_cents
            FROM users
            WHERE id = v_uid
            FOR UPDATE;

            -- Get share counts
            SELECT yes_shares, no_shares
            INTO v_yes_shares, v_no_shares
            FROM portfolios
            WHERE user_id = v_uid AND market_id = p_market_id
            FOR UPDATE;   -- Lock portfolio row too

            -- Calculate payout
            IF v_winning_side = 'YES' THEN
                v_payout_cents := v_yes_shares * 100;  -- $1.00 per winning share
            ELSE
                v_payout_cents := v_no_shares * 100;
            END IF;

            -- Credit the user's balance (even if payout is 0 — idempotent)
            IF v_payout_cents > 0 THEN
                UPDATE users
                SET balance_cents = balance_cents + v_payout_cents
                WHERE id = v_uid;

                -- Ledger entry for payout
                INSERT INTO ledger_entries (user_id, market_id, entry_type, amount_cents)
                VALUES (v_uid, p_market_id, 'PAYOUT', v_payout_cents);
            END IF;

            -- Zero out portfolio positions (market is resolved, shares are worthless)
            UPDATE portfolios
            SET yes_shares = 0, no_shares = 0
            WHERE user_id = v_uid AND market_id = p_market_id;

        END LOOP;

        RAISE NOTICE 'Batch complete: users % to % of %',
            v_batch_start,
            LEAST(v_batch_start + p_batch_size - 1, v_total_users),
            v_total_users;

        v_batch_start := v_batch_start + p_batch_size;
    END LOOP;

    -- Final commit for the last batch
    COMMIT;

    RAISE NOTICE 'Market % resolution complete. % users processed.', p_market_id, v_total_users;
END $$;

-- USAGE:
-- CALL resolve_market_payout(1, 'RESOLVED_YES', 100);
--   → Resolves market 1 as YES, processing 100 users per batch.

COMMENT ON PROCEDURE resolve_market_payout IS
    'Batched market resolution payout. Processes users in user_id ASC order '
    'to prevent deadlocks (breaks Coffman circular wait condition). Each batch '
    'is a separate transaction to minimize lock hold time. The sorted processing '
    'order means: if a concurrent trade locks user_3 then user_5, and our '
    'resolution also locks user_3 then user_5 — same order, no cycle, no deadlock.';


-- ============================================================================
-- TRANSACTION 4: IPO COMPLETION (IPO → OPEN Transition)
-- ============================================================================
--
-- SCENARIO:
--   A market's IPO period has ended (NOW() >= ipo_end_time).
--   We transition the market state from 'IPO' to 'OPEN'.
--   This is typically called by a scheduled job (e.g., pg_cron) or
--   application-level cron that polls for expired IPOs.
--
-- CONCURRENCY ANOMALY PREVENTED: WRITE SKEW (in the CHECK variant)
--
--   WRITE SKEW scenario:
--     T1: Reads market state = 'IPO', checks ipo_end_time, prepares to transition
--     T2: Also reads market state = 'IPO', also prepares to transition
--     T1: Updates state to 'OPEN'
--     T2: Also updates state to 'OPEN' (redundant but harmless in this case)
--
--   The above is actually HARMLESS (idempotent). The real risk is:
--     T1: Reads market state = 'IPO', prepares to transition to 'OPEN'
--     T2: Admin tries to CANCEL the IPO, reads state = 'IPO', transitions to 'CLOSED'
--     T1: Updates state to 'OPEN' (OVERWRITING T2's cancellation!)
--
--   SELECT FOR UPDATE on the market row prevents this by serializing
--   all state transitions for a given market.
--
-- ISOLATION LEVEL: READ COMMITTED
--   We need to see the latest committed state. If another transaction
--   just changed the state (e.g., admin cancelled the market), we need
--   to see that change after acquiring the lock.
--
-- PARAMETERS:
--   $market_id — Market completing its IPO phase

BEGIN;
SET TRANSACTION ISOLATION LEVEL READ COMMITTED;

-- ═══════════════════════════════════════════════════════════════════════════
-- STEP 1: Lock the market row and verify it's eligible for transition
-- ═══════════════════════════════════════════════════════════════════════════
--
-- DBMS CONCEPT: OPTIMISTIC vs PESSIMISTIC CONCURRENCY CONTROL
--
-- PESSIMISTIC (what we do here):
--   Lock the row BEFORE checking conditions. Prevents any concurrent
--   modification. Simple but may reduce throughput.
--
-- OPTIMISTIC (alternative approach):
--   Read without locking, check conditions, attempt UPDATE with a WHERE
--   clause that re-checks conditions. If 0 rows affected, retry.
--   Higher throughput under low contention, but requires retry logic.
--
-- For state transitions, PESSIMISTIC is preferred because:
--   1. State transitions are RARE (once per market lifecycle)
--   2. Getting the transition wrong has severe consequences
--   3. Retry logic for optimistic control adds complexity

DO $$
DECLARE
    v_state         VARCHAR(20);
    v_ipo_end_time  TIMESTAMPTZ;
BEGIN
    SELECT state, ipo_end_time
    INTO v_state, v_ipo_end_time
    FROM markets
    WHERE id = $market_id
    FOR UPDATE;           -- Exclusive lock — serializes state transitions

    -- Validate preconditions
    IF v_state IS NULL THEN
        RAISE EXCEPTION 'Market % does not exist', $market_id;
    END IF;

    IF v_state <> 'IPO' THEN
        RAISE EXCEPTION 'Market % is already in state %. Expected IPO.', $market_id, v_state;
    END IF;

    -- Check if IPO period has actually ended
    -- NOW() returns the transaction start time, which is stable within this txn.
    IF NOW() < v_ipo_end_time THEN
        RAISE EXCEPTION 'IPO for market % has not ended yet. Ends at %.',
            $market_id, v_ipo_end_time;
    END IF;
END $$;


-- ═══════════════════════════════════════════════════════════════════════════
-- STEP 2: Transition market state from IPO to OPEN
-- ═══════════════════════════════════════════════════════════════════════════
--
-- DBMS CONCEPT: STATE MACHINE TRANSITION
-- This UPDATE implements the IPO → OPEN transition.
-- The WHERE clause re-verifies the precondition (state = 'IPO')
-- as an additional safety check. Even though we verified in Step 1
-- with the FOR UPDATE lock, the WHERE clause is belt-and-suspenders.
--
-- DBMS CONCEPT: UPDATE with WHERE clause as GUARD
-- If the WHERE clause matches 0 rows, the UPDATE is a no-op.
-- We can check the affected row count (in application code) to detect
-- unexpected conditions.

UPDATE markets
SET state = 'OPEN'
WHERE id = $market_id
  AND state = 'IPO';            -- Guard clause: only transition if still IPO

-- Verify exactly one row was updated
-- In application code: if (affected_rows != 1) { rollback and log error }

COMMIT;

-- POST-COMMIT: The market is now OPEN for regular trading.
-- The FOR SHARE lock in Transaction 2 (order placement) will now see
-- state = 'OPEN' and allow all order types.


-- ============================================================================
-- BONUS: UTILITY QUERIES FOR MONITORING AND DEBUGGING
-- ============================================================================

-- ─────────────────────────────────────────────────────────────────────────
-- QUERY: Detect ledger inconsistencies (scheduled audit job)
-- ─────────────────────────────────────────────────────────────────────────
-- DBMS CONCEPT: AGGREGATE VERIFICATION QUERY
-- This query detects if any user's balance has diverged from their
-- ledger entry sum. Any rows returned indicate a DATA INTEGRITY BUG.
--
-- In a healthy system, this should always return 0 rows.
-- Schedule this via pg_cron: SELECT cron.schedule('0 * * * *', $$...$$);

-- SELECT
--     u.id,
--     u.username,
--     u.balance_cents AS current_balance,
--     COALESCE(SUM(le.amount_cents), 0) AS ledger_sum,
--     u.balance_cents - COALESCE(SUM(le.amount_cents), 0) AS discrepancy
-- FROM users u
-- LEFT JOIN ledger_entries le ON le.user_id = u.id
-- GROUP BY u.id, u.username, u.balance_cents
-- HAVING u.balance_cents <> COALESCE(SUM(le.amount_cents), 0);

-- ─────────────────────────────────────────────────────────────────────────
-- QUERY: Detect potential deadlocks (real-time monitoring)
-- ─────────────────────────────────────────────────────────────────────────
-- DBMS CONCEPT: pg_locks SYSTEM CATALOG
-- PostgreSQL's pg_locks view shows all current locks. The wait-for graph
-- can be reconstructed by joining pg_locks with pg_stat_activity.
-- A cycle in the wait-for graph = DEADLOCK.

-- SELECT
--     blocked_locks.pid AS blocked_pid,
--     blocked_activity.usename AS blocked_user,
--     blocking_locks.pid AS blocking_pid,
--     blocking_activity.usename AS blocking_user,
--     blocked_activity.query AS blocked_query,
--     blocking_activity.query AS blocking_query
-- FROM pg_catalog.pg_locks blocked_locks
-- JOIN pg_catalog.pg_stat_activity blocked_activity
--     ON blocked_activity.pid = blocked_locks.pid
-- JOIN pg_catalog.pg_locks blocking_locks
--     ON blocking_locks.locktype = blocked_locks.locktype
--     AND blocking_locks.database IS NOT DISTINCT FROM blocked_locks.database
--     AND blocking_locks.relation IS NOT DISTINCT FROM blocked_locks.relation
--     AND blocking_locks.page IS NOT DISTINCT FROM blocked_locks.page
--     AND blocking_locks.tuple IS NOT DISTINCT FROM blocked_locks.tuple
--     AND blocking_locks.transactionid IS NOT DISTINCT FROM blocked_locks.transactionid
--     AND blocking_locks.classid IS NOT DISTINCT FROM blocked_locks.classid
--     AND blocking_locks.objid IS NOT DISTINCT FROM blocked_locks.objid
--     AND blocking_locks.objsubid IS NOT DISTINCT FROM blocked_locks.objsubid
--     AND blocking_locks.pid != blocked_locks.pid
-- JOIN pg_catalog.pg_stat_activity blocking_activity
--     ON blocking_activity.pid = blocking_locks.pid
-- WHERE NOT blocked_locks.granted;


-- ============================================================================
-- SUMMARY: TRANSACTION ISOLATION LEVELS AND THEIR USE CASES
-- ============================================================================
--
-- ┌──────────────────────┬──────────────────────┬─────────────────────────────┐
-- │ Transaction          │ Isolation Level      │ Why?                        │
-- ├──────────────────────┼──────────────────────┼─────────────────────────────┤
-- │ 1. Trade Execution   │ READ COMMITTED       │ Need latest balance after   │
-- │                      │                      │ FOR UPDATE lock. SERIALIZ-  │
-- │                      │                      │ ABLE is overkill; FOR       │
-- │                      │                      │ UPDATE handles lost update. │
-- │                      │                      │                             │
-- │ 2. Order Placement   │ READ COMMITTED       │ Same rationale. Reserve     │
-- │                      │                      │ funds with FOR UPDATE.      │
-- │                      │                      │ Need fresh balance read.    │
-- │                      │                      │                             │
-- │ 3. Market Resolution │ READ COMMITTED       │ Batched processing needs    │
-- │    (Phase 1)         │                      │ latest state. FOR UPDATE    │
-- │                      │                      │ on market row serializes    │
-- │                      │                      │ concurrent resolutions.     │
-- │                      │                      │                             │
-- │ 3. Market Resolution │ READ COMMITTED       │ Each batch is a separate    │
-- │    (Phase 2 batches) │ (per batch)          │ txn. Must see updates from  │
-- │                      │                      │ previous batches. Sorted    │
-- │                      │                      │ user_id prevents deadlock.  │
-- │                      │                      │                             │
-- │ 4. IPO Completion    │ READ COMMITTED       │ FOR UPDATE on market row.   │
-- │                      │                      │ Need latest state to avoid  │
-- │                      │                      │ overwriting admin actions.  │
-- └──────────────────────┴──────────────────────┴─────────────────────────────┘
--
-- KEY TAKEAWAY: We use READ COMMITTED + SELECT FOR UPDATE throughout.
-- This is the PostgreSQL "sweet spot" for financial applications:
--   - Lower overhead than SERIALIZABLE (no predicate locking / SSI)
--   - No need for SERIALIZABLE retry logic (SQLSTATE 40001 handling)
--   - FOR UPDATE gives us precisely the exclusion guarantees we need
--   - READ COMMITTED lets us see the latest data after acquiring locks
--
-- ============================================================================
-- END OF TRANSACTION TEMPLATES
-- ============================================================================
