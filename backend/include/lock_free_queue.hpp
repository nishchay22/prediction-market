/**
 * ============================================================================
 *  lock_free_queue.hpp — Lock-Free MPSC Bounded Ring Buffer Queue
 * ============================================================================
 *
 *  EDUCATIONAL OVERVIEW (OS — Lock-Free Synchronization):
 *
 *  Traditional synchronization uses BLOCKING primitives: mutexes, semaphores,
 *  and condition variables. When a thread cannot proceed, it SLEEPS until
 *  another thread signals it. This is the approach taught in Silberschatz
 *  Ch. 6-7 and Tanenbaum Ch. 2.3.
 *
 *  Lock-free programming takes a fundamentally different approach:
 *  threads NEVER block. Instead, they use ATOMIC hardware instructions
 *  (Compare-And-Swap / CAS) to make progress without mutual exclusion.
 *
 *  THE CAS INSTRUCTION (x86: CMPXCHG):
 *  ┌─────────────────────────────────────────────────────────────────┐
 *  │  bool CAS(addr, expected, desired):                            │
 *  │      ATOMICALLY:                                               │
 *  │          if (*addr == expected) {                               │
 *  │              *addr = desired;                                  │
 *  │              return true;   // Success — we won the race       │
 *  │          } else {                                              │
 *  │              expected = *addr;  // Update expected with actual  │
 *  │              return false;  // Failure — someone else wrote     │
 *  │          }                                                     │
 *  └─────────────────────────────────────────────────────────────────┘
 *
 *  KEY INSIGHT: CAS is the UNIVERSAL atomic primitive. Any lock-free
 *  algorithm can be built from CAS (Herlihy, 1991 — "Wait-Free
 *  Synchronization"). Mutexes themselves are implemented using CAS
 *  internally in the kernel.
 *
 *  THIS QUEUE:
 *  - Multi-Producer, Single-Consumer (MPSC)
 *  - Bounded ring buffer (array-based, power-of-2 capacity)
 *  - Producers use CAS loop on the write index (head_)
 *  - Consumer uses relaxed loads on the read index (tail_)
 *  - Based on Dmitry Vyukov's bounded MPMC queue, simplified for MPSC
 *
 *  WAIT-FREEDOM vs LOCK-FREEDOM vs OBSTRUCTION-FREEDOM:
 *  (Silberschatz 6.9.2, Tanenbaum 2.3.8)
 *  ┌──────────────────┬──────────────────────────────────────────────┐
 *  │ Wait-free        │ Every thread completes in bounded steps     │
 *  │ Lock-free        │ SOME thread always makes progress           │
 *  │ Obstruction-free │ A thread makes progress if run in isolation │
 *  └──────────────────┴──────────────────────────────────────────────┘
 *  This queue is LOCK-FREE: if multiple producers CAS simultaneously,
 *  at least one succeeds. Starvation of individual producers is
 *  theoretically possible but practically negligible.
 *
 * ============================================================================
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <type_traits>

#include "config.hpp"

namespace pm {

/**
 * ============================================================================
 *  CACHE LINE SIZE & FALSE SHARING
 * ============================================================================
 *
 *  FALSE SHARING (Tanenbaum 8.1.4, Silberschatz "Multiprocessor Issues"):
 *
 *  Modern CPUs cache memory in CACHE LINES of 64 bytes. When two threads
 *  write to different variables that happen to share the same cache line,
 *  the hardware cache coherence protocol (MESI/MOESI) forces BOTH cores
 *  to invalidate and reload the entire line. This is called "false sharing"
 *  because the variables are logically independent but physically coupled.
 *
 *  ┌─── Cache Line (64 bytes) ──────────────────────────────────────┐
 *  │  [head_ (8 bytes)] [tail_ (8 bytes)] [padding...]              │
 *  └────────────────────────────────────────────────────────────────-┘
 *       ↑ Written by producers       ↑ Written by consumer
 *       → BOTH get invalidated on EVERY write!
 *
 *  SOLUTION: Pad each atomic variable to occupy its own full cache line:
 *  ┌─── Cache Line 0 ──────────┐  ┌─── Cache Line 1 ──────────┐
 *  │  [head_ (8 bytes)] [pad]   │  │  [tail_ (8 bytes)] [pad]   │
 *  └────────────────────────────┘  └────────────────────────────┘
 *       ↑ Only producers touch         ↑ Only consumer touches
 *       → Independent invalidation!
 *
 *  C++17 introduced std::hardware_destructive_interference_size for this,
 *  but it's not constexpr on all compilers, so we use 64 directly.
 */
inline constexpr std::size_t CACHE_LINE_SIZE = 64;

/**
 * ============================================================================
 *  Slot<T> — A single element slot in the ring buffer
 * ============================================================================
 *
 *  Each slot has a SEQUENCE NUMBER that tracks its lifecycle state.
 *  This is the Vyukov technique for bounded MPMC queues.
 *
 *  SEQUENCE PROTOCOL:
 *  ┌───────────────────────────────────────────────────────────────┐
 *  │  sequence == pos          → Slot is EMPTY, ready for write   │
 *  │  sequence == pos + 1      → Slot is FULL, ready for read     │
 *  │  sequence < pos           → Slot is being written (wait)     │
 *  │  sequence > pos + 1       → Slot was already consumed (wait) │
 *  └───────────────────────────────────────────────────────────────┘
 *
 *  The sequence number eliminates the need for per-slot mutexes and
 *  acts as a fine-grained state machine for each buffer position.
 */
template <typename T>
struct Slot {
    std::atomic<std::size_t> sequence;
    T data;

    Slot() : sequence(0), data{} {}
};

/**
 * ============================================================================
 *  LockFreeQueue<T> — Bounded MPSC Ring Buffer
 * ============================================================================
 *
 *  RING BUFFER STRUCTURE (OS — Circular Buffer / Bounded Buffer):
 *
 *  The ring buffer is a FIXED-SIZE array indexed modulo the capacity.
 *  It wraps around using bitwise AND (index & mask_), which is why
 *  the capacity MUST be a power of two.
 *
 *  ┌───┬───┬───┬───┬───┬───┬───┬───┐
 *  │ 0 │ 1 │ 2 │ 3 │ 4 │ 5 │ 6 │ 7 │   capacity = 8 (2^3)
 *  └───┴───┴───┴───┴───┴───┴───┴───┘
 *    ↑               ↑
 *    tail_           head_
 *    (consumer)      (producers)
 *
 *  WHY POWER-OF-TWO SIZE?
 *  - index % capacity becomes index & (capacity - 1)
 *  - Bitwise AND is a single CPU instruction vs. integer division
 *  - This is a classic systems optimization (see Linux kernel ring buffers)
 *
 *  THE ABA PROBLEM AND WHY RING BUFFERS AVOID IT:
 *  ┌─────────────────────────────────────────────────────────────────┐
 *  │  THE ABA PROBLEM (Silberschatz 6.9.2):                         │
 *  │                                                                │
 *  │  In lock-free LINKED-LIST structures (e.g., Treiber stack):    │
 *  │  1. Thread A reads head → node X                               │
 *  │  2. Thread A is preempted                                      │
 *  │  3. Thread B pops X, pops Y, pushes X back (recycled!)         │
 *  │  4. Thread A wakes up, CAS sees head == X (same address!)      │
 *  │  5. CAS SUCCEEDS but the list structure is CORRUPTED           │
 *  │                                                                │
 *  │  The problem: the pointer VALUE is the same, but the MEANING   │
 *  │  has changed. The 'A' was replaced by a different 'A'.         │
 *  │                                                                │
 *  │  WHY RING BUFFERS ARE IMMUNE:                                  │
 *  │  - We CAS on INTEGER INDICES, not pointers                     │
 *  │  - Indices are MONOTONICALLY INCREASING (never recycled)       │
 *  │  - Even when the index wraps around to the same buffer slot,   │
 *  │    the raw index value is different (e.g., 8 vs 0 in a         │
 *  │    capacity-8 buffer). The slot's sequence number also changes. │
 *  │  - Combined, (index, sequence) uniquely identifies each use    │
 *  │    of a slot, breaking the ABA cycle.                          │
 *  │                                                                │
 *  │  ALTERNATIVE ABA SOLUTIONS (not needed here):                  │
 *  │  - Tagged pointers (pack version counter into pointer bits)    │
 *  │  - Hazard pointers (Maged Michael, 2004)                      │
 *  │  - Epoch-based reclamation (RCU in Linux kernel)               │
 *  └─────────────────────────────────────────────────────────────────┘
 *
 *  TEMPLATE PARAMETER T:
 *  T must be trivially copyable or at least move-constructible.
 *  For our prediction market, T will typically be std::function<void()>
 *  (task callbacks) or Order structs.
 */
template <typename T>
class LockFreeQueue {
public:
    /**
     * Constructor — Initialize ring buffer and sequence numbers.
     *
     * Each slot's sequence number is initialized to its index position,
     * indicating that all slots start in the EMPTY-AND-READY state.
     * Both head_ and tail_ start at 0 (the first write position).
     */
    LockFreeQueue()
        : mask_(CAPACITY - 1)
    {
        // STATIC ASSERTION: Capacity must be a power of 2.
        // This ensures (index & mask_) == (index % CAPACITY),
        // enabling branchless modular arithmetic.
        static_assert(
            (CAPACITY & (CAPACITY - 1)) == 0,
            "LockFreeQueue capacity must be a power of 2"
        );
        static_assert(
            CAPACITY >= 2,
            "LockFreeQueue capacity must be at least 2"
        );

        // Initialize each slot's sequence number to its index.
        // Slot i is "ready for write at position i".
        for (std::size_t i = 0; i < CAPACITY; ++i) {
            buffer_[i].sequence.store(i, std::memory_order_relaxed);
            // ^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^
            // MEMORY ORDER: relaxed
            // JUSTIFICATION: This is initialization code running in a single
            // thread before any concurrent access. No inter-thread ordering
            // constraints exist yet. Using relaxed avoids unnecessary memory
            // fence instructions during startup.
        }

        head_.store(0, std::memory_order_relaxed);
        tail_.store(0, std::memory_order_relaxed);
        // MEMORY ORDER: relaxed — same justification as above.
        // The constructor completes before any thread can call enqueue/dequeue,
        // so the subsequent thread creation provides the necessary
        // happens-before relationship (C++ [intro.multithread]).
    }

    /**
     * ========================================================================
     *  enqueue() — Producer operation (MULTIPLE producers may call this)
     * ========================================================================
     *
     *  ALGORITHM (CAS Retry Loop):
     *  1. Load current head position
     *  2. Compute which buffer slot that maps to
     *  3. Check if the slot is READY for writing (sequence == pos)
     *  4. CAS head from pos to pos+1 to CLAIM the slot
     *  5. If CAS fails, another producer won — retry from step 1
     *  6. Write data into the claimed slot
     *  7. Set slot sequence to pos+1 to mark it as FULL
     *
     *  LINEARIZABILITY: The CAS on head_ is the LINEARIZATION POINT.
     *  The operation "takes effect" at the moment the CAS succeeds.
     *  All observers will agree on the total order of enqueues.
     *
     *  @param item  The element to enqueue (moved into the buffer).
     *  @return true if enqueued successfully, false if the queue is FULL.
     *          A full queue means backpressure — the producer should either
     *          retry, drop the item, or block (at a higher abstraction level).
     */
    bool enqueue(T item) {
        std::size_t pos = head_.load(std::memory_order_relaxed);
        // ^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^
        // MEMORY ORDER: relaxed
        // JUSTIFICATION: This is just a HINT for where to start the CAS loop.
        // If another producer has already advanced head_, our CAS will simply
        // fail and we'll reload. There's no correctness requirement for this
        // initial load — it's a performance optimization to avoid starting
        // from a stale position.

        for (;;) {
            Slot<T>& slot = buffer_[pos & mask_];
            // Bitwise AND replaces modulo — requires power-of-2 capacity.

            std::size_t seq = slot.sequence.load(std::memory_order_acquire);
            // ^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^
            // MEMORY ORDER: acquire
            // JUSTIFICATION: We need to SEE the consumer's prior write that
            // reset this slot's sequence (after reading it). The acquire
            // fence ensures that if we see sequence == pos (meaning the
            // consumer has finished reading and the slot is reusable),
            // we also see the completed state of the slot's data field.
            // This establishes a happens-before edge:
            //   consumer's release-store → this acquire-load.

            std::ptrdiff_t diff = static_cast<std::ptrdiff_t>(seq) -
                                  static_cast<std::ptrdiff_t>(pos);

            if (diff == 0) {
                // Slot is EMPTY and ready for writing at this position.
                // Attempt to CLAIM it by advancing head_ atomically.

                if (head_.compare_exchange_weak(
                        pos, pos + 1,
                        std::memory_order_relaxed,
                        std::memory_order_relaxed))
                // ^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^
                // MEMORY ORDER: relaxed (both success and failure)
                // JUSTIFICATION: The CAS on head_ is purely for COORDINATION
                // between producers — "who gets to write to this slot?"
                // The actual memory visibility is handled by the sequence
                // number's acquire/release semantics. We don't need the CAS
                // itself to provide ordering guarantees.
                //
                // compare_exchange_WEAK vs STRONG:
                // We use WEAK because we're already in a retry loop.
                // Weak CAS may fail SPURIOUSLY (return false even when
                // *head_ == pos), but this is harmless — we just retry.
                // On x86, weak and strong CAS compile to the same instruction
                // (LOCK CMPXCHG), but on ARM/RISC-V, weak avoids an extra
                // branch in the LL/SC (Load-Linked/Store-Conditional) loop,
                // saving ~1-2 cycles per spurious retry.
                {
                    // CAS SUCCEEDED — we own this slot exclusively.
                    // No other producer can write here because they'll
                    // see head_ has advanced past this position.

                    slot.data = std::move(item);
                    // Move the data into the slot. Since we have exclusive
                    // ownership, no synchronization is needed for the write.

                    slot.sequence.store(pos + 1, std::memory_order_release);
                    // ^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^
                    // MEMORY ORDER: release
                    // JUSTIFICATION: This is the PUBLICATION step. We need
                    // to ensure that the consumer, when it loads this sequence
                    // number with acquire semantics, can see the fully
                    // constructed data in slot.data. The release fence
                    // guarantees:
                    //   "All writes BEFORE this store are visible to any
                    //    thread that does an acquire-load of this variable."
                    //
                    // This creates the happens-before chain:
                    //   move(item) → release-store(sequence)
                    //              → acquire-load(sequence) [consumer]
                    //              → read(slot.data) [consumer sees data]

                    return true;
                }

                // CAS FAILED — another producer claimed this slot first.
                // 'pos' has been updated to the current value of head_
                // by compare_exchange_weak, so we automatically retry
                // at the right position. No explicit reload needed.
            }
            else if (diff < 0) {
                // The sequence number is BEHIND our position. This means
                // the slot is STILL FULL (consumer hasn't read it yet),
                // or we've lapped the buffer entirely.
                //
                // QUEUE IS FULL — return false for backpressure.
                // The producer can decide to: retry, drop, or block.
                return false;
            }
            else {
                // diff > 0: The sequence is AHEAD of our position.
                // This means another producer already claimed this slot
                // and wrote to it. We need to advance our position and
                // try the next slot.
                //
                // This is a rare race condition path — it means our
                // cached 'pos' was stale and head_ has advanced.
                pos = head_.load(std::memory_order_relaxed);
                // Reload head_ and try again from the current position.
            }
        }
    }

    /**
     * ========================================================================
     *  dequeue() — Consumer operation (SINGLE consumer only!)
     * ========================================================================
     *
     *  MPSC SIMPLIFICATION:
     *  Because only ONE thread ever calls dequeue(), we don't need CAS
     *  on tail_. The consumer is the sole owner of the read index.
     *  This eliminates contention on tail_ entirely.
     *
     *  CONTRAST WITH MPMC:
     *  In an MPMC queue, consumers would also need CAS on tail_,
     *  doubling the contention. MPSC is ideal when there's a single
     *  "dispatcher" or "matching engine" consuming work items.
     *
     *  ALGORITHM:
     *  1. Load current tail position (we own it — relaxed is fine)
     *  2. Check if the slot at that position is FULL (sequence == pos + 1)
     *  3. If full, read data, advance tail, mark slot as reusable
     *  4. If empty, queue is empty — return nullopt
     *
     *  @return std::optional<T> — the dequeued element, or std::nullopt
     *          if the queue is empty.
     */
    std::optional<T> dequeue() {
        std::size_t pos = tail_.load(std::memory_order_relaxed);
        // ^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^
        // MEMORY ORDER: relaxed
        // JUSTIFICATION: We are the ONLY consumer. No other thread reads
        // or writes tail_. Therefore, there's no concurrent modification
        // to synchronize against. Relaxed is sufficient because we'll
        // use acquire on the slot's sequence to get visibility of data.

        Slot<T>& slot = buffer_[pos & mask_];

        std::size_t seq = slot.sequence.load(std::memory_order_acquire);
        // ^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^
        // MEMORY ORDER: acquire
        // JUSTIFICATION: We need to see the data that the producer
        // wrote BEFORE setting sequence to pos+1. The acquire load
        // here pairs with the producer's release store on sequence,
        // forming the synchronization edge:
        //   producer: write(data) → release-store(sequence = pos+1)
        //   consumer: acquire-load(sequence) → read(data)
        // Without acquire here, we might see seq == pos+1 but read
        // STALE/UNINITIALIZED data — a classic data race.

        std::ptrdiff_t diff = static_cast<std::ptrdiff_t>(seq) -
                              static_cast<std::ptrdiff_t>(pos + 1);

        if (diff == 0) {
            // Slot is FULL — sequence matches pos+1, meaning a producer
            // has written data here and published it.

            T result = std::move(slot.data);
            // Move the data out. We have exclusive read access.

            slot.sequence.store(pos + mask_ + 1, std::memory_order_release);
            // ^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^
            // MEMORY ORDER: release
            // JUSTIFICATION: We're marking this slot as "reusable" for
            // future producers. The release ensures that our move of
            // slot.data is visible to the next producer who acquire-loads
            // this sequence number. We set it to (pos + CAPACITY) which
            // is the next position at which a producer will find this
            // slot's sequence matching its write position.
            //
            // MATH: After consuming slot at position `pos`, the next
            // producer to use this slot will be at position (pos + CAPACITY).
            // Setting sequence to (pos + mask_ + 1) == (pos + CAPACITY)
            // ensures the slot appears "empty" only when head_ reaches
            // that far, preventing early reuse.

            tail_.store(pos + 1, std::memory_order_relaxed);
            // ^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^
            // MEMORY ORDER: relaxed
            // JUSTIFICATION: We are the only consumer. No other thread
            // reads tail_. Producers only interact with head_ and slot
            // sequences — they never look at tail_ directly. Therefore,
            // no ordering constraint is needed for this store.

            return result;
        }

        // diff != 0 → Queue is EMPTY (or producer is mid-write).
        // In either case, there's no complete data to consume.
        return std::nullopt;
    }

    /**
     * size_approx() — Approximate queue size.
     *
     * NOTE: This is inherently racy in a concurrent queue. Between
     * reading head_ and tail_, other threads may have modified them.
     * The result is an APPROXIMATION useful for monitoring, not for
     * correctness decisions. Use with caution.
     */
    std::size_t size_approx() const {
        std::size_t h = head_.load(std::memory_order_relaxed);
        std::size_t t = tail_.load(std::memory_order_relaxed);
        return h - t;  // Works due to unsigned arithmetic wrap-around.
    }

    /**
     * capacity() — Return the fixed capacity of the ring buffer.
     */
    static constexpr std::size_t capacity() { return CAPACITY; }

    /**
     * empty() — Approximate emptiness check.
     * Same caveats as size_approx().
     */
    bool empty() const {
        return size_approx() == 0;
    }

private:
    // ========================================================================
    //  CONSTANTS
    // ========================================================================
    static constexpr std::size_t CAPACITY = config::LOCK_FREE_QUEUE_CAPACITY;
    const std::size_t mask_;  // CAPACITY - 1, for bitwise modulo

    // ========================================================================
    //  BUFFER STORAGE
    // ========================================================================
    //
    // The ring buffer is allocated inline (stack or wherever the queue lives).
    // No heap allocation on the hot path — this is critical for lock-free
    // performance. Heap allocators (malloc/new) typically use internal mutexes
    // which would defeat the purpose of a lock-free queue.
    //
    // SLAB ALLOCATION (OS Concept, Tanenbaum 3.5):
    // Pre-allocating a fixed-size buffer is analogous to slab allocation
    // in the Linux kernel, where objects of a known size are pre-allocated
    // in contiguous memory to avoid per-object allocation overhead.
    //
    std::array<Slot<T>, CAPACITY> buffer_;

    // ========================================================================
    //  ATOMIC INDICES — PADDED TO SEPARATE CACHE LINES
    // ========================================================================
    //
    //  FALSE SHARING PREVENTION:
    //  head_ is written by MULTIPLE producers (high contention).
    //  tail_ is written by a SINGLE consumer.
    //  If they share a cache line, every producer CAS on head_ would
    //  invalidate the consumer's cache line containing tail_, and vice versa.
    //
    //  By aligning each to its own cache line, we ensure that:
    //  - Producer CAS on head_ does NOT cause cache invalidation for consumer
    //  - Consumer writes to tail_ do NOT cause cache invalidation for producers
    //
    //  HARDWARE MECHANISM (MESI Protocol):
    //  - Core A writes head_: line enters MODIFIED state on Core A
    //  - Core B reads tail_: if on the SAME line, must snoop Core A's cache,
    //    forcing a cache-to-cache transfer (~40-80 cycles on modern Intel)
    //  - With separate lines: Core B reads tail_ from its OWN cache (L1 hit,
    //    ~4 cycles). A 10-20x improvement per access!
    //

    /**
     * head_ — Write index (producers).
     * Aligned to its own cache line to prevent false sharing with tail_.
     */
    alignas(CACHE_LINE_SIZE) std::atomic<std::size_t> head_;

    /**
     * tail_ — Read index (single consumer).
     * Aligned to its own cache line to prevent false sharing with head_.
     *
     * PERFORMANCE NOTE: Since only one thread writes tail_, there is
     * ZERO contention on this variable. It will almost always be in
     * the consumer thread's L1 cache in EXCLUSIVE state.
     */
    alignas(CACHE_LINE_SIZE) std::atomic<std::size_t> tail_;
};

/**
 * ============================================================================
 *  MEMORY ORDERING SUMMARY TABLE
 * ============================================================================
 *
 *  ┌────────────────────┬──────────────────┬─────────────────────────────────┐
 *  │ Operation          │ Memory Order     │ Rationale                       │
 *  ├────────────────────┼──────────────────┼─────────────────────────────────┤
 *  │ Init: seq store    │ relaxed          │ Single-thread init, no races    │
 *  │ Init: head/tail    │ relaxed          │ Single-thread init              │
 *  │ enqueue: head load │ relaxed          │ Hint only; CAS will validate   │
 *  │ enqueue: seq load  │ acquire          │ See consumer's release on seq  │
 *  │ enqueue: CAS head  │ relaxed/relaxed  │ Coordination via seq, not head │
 *  │ enqueue: seq store │ release          │ Publish data to consumer       │
 *  │ dequeue: tail load │ relaxed          │ Single consumer, no contention │
 *  │ dequeue: seq load  │ acquire          │ See producer's release on seq  │
 *  │ dequeue: seq store │ release          │ Publish slot reuse to producer │
 *  │ dequeue: tail store│ relaxed          │ Single consumer, no contention │
 *  │ size_approx: loads │ relaxed          │ Approximate, no ordering need  │
 *  └────────────────────┴──────────────────┴─────────────────────────────────┘
 *
 *  TOTAL MEMORY FENCES: 0 (on x86, which has TSO — Total Store Order).
 *  On ARM/RISC-V (weak memory model), acquire/release compile to DMB/FENCE
 *  instructions, costing ~10-40 cycles each. This is still far cheaper than
 *  a mutex lock/unlock (~200-300 cycles in the uncontended case on Linux).
 *
 *  FURTHER READING:
 *  - Tanenbaum, "Modern Operating Systems", Ch. 2.3 (Interprocess Communication)
 *  - Silberschatz, "Operating System Concepts", Ch. 6.9 (Lock-Free Algorithms)
 *  - Herlihy & Shavit, "The Art of Multiprocessor Programming", Ch. 3 & 10
 *  - Preshing, "An Introduction to Lock-Free Programming" (preshing.com)
 *  - Vyukov, "Bounded MPMC Queue" (1024cores.net)
 *
 * ============================================================================
 */

} // namespace pm
