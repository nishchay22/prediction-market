/**
 * ============================================================================
 *  thread_pool.hpp — Producer-Consumer Thread Pool (Header)
 * ============================================================================
 *
 *  EDUCATIONAL OVERVIEW (OS — The Bounded-Buffer Problem):
 *
 *  The thread pool is the quintessential example of the PRODUCER-CONSUMER
 *  problem, first formalized by Dijkstra in 1965. It appears in every
 *  major OS textbook:
 *    - Silberschatz Ch. 7.1: "The Bounded-Buffer Problem"
 *    - Tanenbaum Ch. 2.3.5: "The Producer-Consumer Problem"
 *
 *  PROBLEM STATEMENT:
 *  ┌─────────────────────────────────────────────────────────────────┐
 *  │  Given a FIXED-SIZE BUFFER shared between:                      │
 *  │    - PRODUCERS: threads that CREATE work items (HTTP handlers)  │
 *  │    - CONSUMERS: threads that PROCESS work items (workers)       │
 *  │                                                                │
 *  │  Constraints:                                                  │
 *  │    1. Producers must WAIT if the buffer is FULL                 │
 *  │    2. Consumers must WAIT if the buffer is EMPTY                │
 *  │    3. No two threads may access the buffer simultaneously       │
 *  │       (mutual exclusion)                                       │
 *  └─────────────────────────────────────────────────────────────────┘
 *
 *  DIJKSTRA'S SEMAPHORE SOLUTION (1965):
 *  ┌─────────────────────────────────────┐
 *  │  semaphore mutex = 1;   // mutual exclusion                    │
 *  │  semaphore empty = N;   // N empty slots                       │
 *  │  semaphore full  = 0;   // 0 full slots                        │
 *  │                                                                │
 *  │  Producer:                Consumer:                            │
 *  │    wait(empty);            wait(full);                          │
 *  │    wait(mutex);            wait(mutex);                         │
 *  │    // insert item          // remove item                      │
 *  │    signal(mutex);          signal(mutex);                       │
 *  │    signal(full);           signal(empty);                       │
 *  └─────────────────────────────────────┘
 *
 *  MODERN C++ APPROACH (what we use here):
 *  Instead of counting semaphores, C++ provides:
 *    - std::mutex           → replaces "semaphore mutex = 1"
 *    - std::condition_variable not_empty_ → replaces "semaphore full"
 *    - std::condition_variable not_full_  → replaces "semaphore empty"
 *
 *  WHY CVs OVER SEMAPHORES?
 *  1. CVs are higher-level: they bundle the wait-condition with the mutex.
 *  2. CVs support ARBITRARY predicates (not just integer counts).
 *  3. CVs handle SPURIOUS WAKEUPS with predicate lambdas.
 *  4. C++ standard library doesn't provide counting semaphores until C++20
 *     (std::counting_semaphore), and even then CVs are more idiomatic.
 *
 *  ARCHITECTURE OF THIS THREAD POOL:
 *
 *  ┌──────────┐    enqueue()     ┌─────────────────┐    dequeue()    ┌──────────┐
 *  │ Producer │ ──────────────►  │  Bounded Buffer  │ ◄──────────── │  Worker  │
 *  │ (HTTP)   │   wait(not_full) │  (task_queue_)   │  wait(not_empty)│ Thread  │
 *  └──────────┘                  │  capacity = N    │                └──────────┘
 *                                └─────────────────-┘
 *  Multiple producers              std::deque<task>              Multiple consumers
 *  (API handlers)                Protected by mutex_             (worker threads)
 *
 *  BACKPRESSURE: When the queue reaches TASK_QUEUE_CAPACITY, producers
 *  BLOCK instead of dropping tasks. This is a deliberate design choice:
 *  in a financial system, dropping orders is unacceptable. The producer
 *  will resume once a worker completes a task and frees a queue slot.
 *
 * ============================================================================
 */

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "config.hpp"

namespace pm {

/**
 * ThreadPool — A bounded-buffer producer-consumer thread pool.
 *
 * LIFECYCLE:
 *   1. Construction: spawns N worker threads that immediately begin
 *      waiting on the not_empty_ condition variable.
 *   2. Operation: producers call enqueue() to submit tasks; workers
 *      wake up, dequeue, and execute them.
 *   3. Shutdown: sets stop_ flag, wakes all threads, they drain remaining
 *      tasks and exit. Destructor joins all threads.
 *
 * THREAD SAFETY:
 *   - enqueue() is safe to call from multiple threads concurrently.
 *   - shutdown() should be called at most once (the destructor calls it).
 *   - The pool is non-copyable and non-movable to prevent resource
 *     ownership confusion (rule of thumb: if it manages threads, don't copy it).
 *
 * NON-COPYABLE RATIONALE (OS — Resource Ownership):
 * A thread pool owns OS-level resources (kernel thread handles).
 * Copying would either:
 *   (a) Share thread handles → double-join → undefined behavior
 *   (b) Spawn new threads → surprising side effect from a copy
 * Neither is acceptable. Move semantics are also disabled because
 * worker threads hold references to the pool's internal mutex/CV.
 */
class ThreadPool {
public:
    /**
     * Construct a thread pool with the specified number of worker threads.
     *
     * @param num_threads  Number of OS threads to spawn. Defaults to
     *                     config::THREAD_POOL_SIZE (typically = CPU cores).
     *
     * THREAD CREATION (OS — Tanenbaum 2.2, Silberschatz 4.1):
     * Each std::thread maps to a kernel-level thread (1:1 model on Linux/Windows).
     * The OS scheduler assigns these threads to CPU cores. Thread creation involves:
     *   1. Allocating a kernel thread control block (TCB)
     *   2. Allocating a user-space stack (typically 1-8 MB)
     *   3. Registering with the scheduler's run queue
     * This is expensive (~10-50 μs), which is why we create threads ONCE
     * at startup and reuse them — the entire point of a thread pool.
     */
    explicit ThreadPool(size_t num_threads = config::THREAD_POOL_SIZE);

    /**
     * Destructor — ensures graceful shutdown.
     *
     * RAII (Resource Acquisition Is Initialization):
     * The destructor guarantees that all threads are joined before the
     * pool object is destroyed. This prevents:
     *   1. Dangling references: workers reference the pool's mutex/CV
     *   2. Zombie threads: unjoin-ed std::thread triggers std::terminate()
     *   3. Resource leaks: kernel thread handles and stacks
     */
    ~ThreadPool();

    /**
     * Enqueue a task for asynchronous execution by a worker thread.
     *
     * @param task  A callable (std::function<void()>) to be executed.
     * @return true if the task was enqueued, false if the pool is shutting down.
     *
     * BLOCKING BEHAVIOR:
     * If the task queue is at TASK_QUEUE_CAPACITY, the calling thread
     * BLOCKS on not_full_ until a worker frees a slot. This implements
     * BACKPRESSURE — the producer is slowed to match consumer throughput.
     *
     * ANALOGY: This is like a restaurant kitchen with limited counter space.
     * If all counter slots are full of orders, the waiter (producer) must
     * wait until a cook (consumer) picks up an order and frees a slot.
     */
    bool enqueue(std::function<void()> task);

    /**
     * Initiate graceful shutdown of the thread pool.
     *
     * SHUTDOWN PROTOCOL:
     *   1. Set stop_ flag (atomic, memory_order_release)
     *   2. Notify ALL waiting threads (both not_empty_ and not_full_)
     *   3. Join all worker threads (blocking until they exit)
     *
     * WHY NOTIFY_ALL, NOT NOTIFY_ONE?
     * During shutdown, ALL threads need to wake up and check the stop_ flag.
     * notify_one would wake only one thread, leaving others sleeping forever
     * (deadlock). This is a classic shutdown bug.
     *
     * GRACEFUL vs IMMEDIATE SHUTDOWN:
     * Our workers check stop_ AFTER dequeuing. This means:
     *   - Tasks already in the queue MAY be executed (graceful drain)
     *   - Workers exit only when the queue is empty AND stop_ is true
     * Alternative: check stop_ BEFORE dequeuing for immediate abort.
     * We choose graceful because financial operations must not be dropped.
     */
    void shutdown();

    // ── Non-copyable, non-movable ──────────────────────────────────────
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;
    ThreadPool(ThreadPool&&) = delete;
    ThreadPool& operator=(ThreadPool&&) = delete;

private:
    // ========================================================================
    //  INTERNAL STATE
    // ========================================================================

    /**
     * workers_ — The thread handles for all worker threads.
     *
     * OS MAPPING: Each entry corresponds to a kernel thread.
     * On Linux: each is a clone(2) call with CLONE_THREAD.
     * On Windows: each is a CreateThread() call.
     * std::thread is a portable wrapper around these platform APIs.
     */
    std::vector<std::thread> workers_;

    /**
     * task_queue_ — The bounded buffer holding pending tasks.
     *
     * WHY std::deque OVER std::queue?
     * std::queue is just a wrapper around std::deque (by default).
     * Using deque directly gives us more flexibility (e.g., iteration
     * for debugging) without any overhead.
     *
     * BOUNDED AT: config::TASK_QUEUE_CAPACITY elements.
     * Beyond that, producers block on not_full_.
     */
    std::deque<std::function<void()>> task_queue_;

    /**
     * queue_mutex_ — Protects all access to task_queue_.
     *
     * MUTUAL EXCLUSION (Silberschatz Ch. 6.5):
     * This mutex ensures that at most ONE thread (producer or consumer)
     * modifies the task_queue_ at any time. Without it, concurrent
     * push_back / pop_front on std::deque would corrupt internal pointers.
     *
     * CRITICAL SECTION: The region between lock() and unlock() is the
     * critical section. We keep it as SHORT as possible — only the
     * queue manipulation, NOT the task execution.
     */
    std::mutex queue_mutex_;

    /**
     * not_empty_ — Condition variable for consumer waiting.
     *
     * CONSUMERS (workers) wait on this CV when the queue is empty.
     * PRODUCERS signal this CV after adding a task.
     *
     * MAPPING TO DIJKSTRA: This replaces "semaphore full" —
     * it counts (logically) the number of items in the buffer.
     */
    std::condition_variable not_empty_;

    /**
     * not_full_ — Condition variable for producer waiting.
     *
     * PRODUCERS wait on this CV when the queue is at capacity.
     * CONSUMERS signal this CV after removing a task.
     *
     * MAPPING TO DIJKSTRA: This replaces "semaphore empty" —
     * it counts (logically) the number of free slots in the buffer.
     *
     * WHY TWO CONDITION VARIABLES?
     * A single CV would cause "lost wakeup" problems:
     *   - Producer adds task, signals CV
     *   - Another PRODUCER wakes up instead of a consumer
     *   - Consumer stays asleep → task never processed
     * With separate CVs, we ensure the RIGHT type of thread wakes up.
     */
    std::condition_variable not_full_;

    /**
     * stop_ — Atomic shutdown flag.
     *
     * WHY ATOMIC (not protected by the mutex)?
     * We check stop_ in the CV wait predicate, which runs under the mutex.
     * But we ALSO check it at the very beginning of enqueue() WITHOUT
     * locking the mutex (fast-path optimization). Using std::atomic ensures
     * this unsynchronized read is not a data race.
     *
     * MEMORY ORDER: We use memory_order_release when setting (in shutdown())
     * and memory_order_acquire when reading (in enqueue()/workers), ensuring
     * the stop_ flag's visibility is properly ordered.
     */
    std::atomic<bool> stop_{false};
};

} // namespace pm
