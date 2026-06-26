/**
 * ============================================================================
 *  thread_pool.cpp — Producer-Consumer Thread Pool (Implementation)
 * ============================================================================
 *
 *  IMPLEMENTATION NOTES:
 *
 *  This file implements the classical bounded-buffer producer-consumer
 *  pattern using C++ mutexes and condition variables. Every function
 *  is annotated with the OS-level concept it demonstrates.
 *
 *  KEY DESIGN DECISIONS:
 *  1. Workers execute tasks OUTSIDE the critical section (after unlock)
 *  2. Graceful shutdown drains remaining tasks before exiting
 *  3. Spurious wakeups are handled by predicate lambdas in wait()
 *
 *  CRITICAL SECTION MINIMIZATION (Silberschatz Ch. 6.2):
 *  The critical section (code under the mutex) should be as SHORT as
 *  possible to maximize concurrency. We hold the mutex ONLY while
 *  modifying the queue, NOT while executing tasks. This is why:
 *    ┌───────────────────────────────────────────────────────┐
 *    │  WRONG (coarse-grained):   │  RIGHT (fine-grained):  │
 *    │  lock()                    │  lock()                  │
 *    │  task = dequeue()          │  task = dequeue()         │
 *    │  execute(task) // SLOW!    │  unlock()                │
 *    │  unlock()                  │  execute(task) // outside │
 *    └───────────────────────────────────────────────────────┘
 *  The wrong approach holds the mutex for the entire task duration,
 *  serializing ALL work. The right approach holds it only for the
 *  O(1) dequeue operation.
 *
 * ============================================================================
 */

#include "thread_pool.hpp"

#include <utility>  // std::move

namespace pm {

// ============================================================================
//  CONSTRUCTOR — Spawn Worker Threads
// ============================================================================

/**
 * ThreadPool::ThreadPool — Initialize the pool and start worker threads.
 *
 * THREAD CREATION PATTERN (OS — Tanenbaum 2.2.3):
 * We create N threads, each running the SAME function (the worker loop).
 * This is analogous to fork() in Unix creating identical processes, but
 * threads share the same address space (and thus our mutex, CV, and queue).
 *
 * LAMBDA CAPTURE:
 * Each thread receives a lambda that captures 'this' by pointer. This is
 * safe because:
 *   1. The destructor joins all threads before destroying the pool
 *   2. Therefore, the pool object outlives all worker threads
 *   3. 'this' remains valid for the entire lifetime of each worker
 *
 * THREAD SAFETY OF CONSTRUCTION:
 * We push_back to workers_ in a single thread (the constructor).
 * No other thread accesses workers_ until shutdown(), which is called
 * after construction completes. So no synchronization is needed here.
 */
ThreadPool::ThreadPool(size_t num_threads) {
    // Reserve vector capacity upfront to avoid reallocation.
    // Reallocation during push_back would be safe (single thread),
    // but reserving is a good habit and avoids unnecessary copies.
    workers_.reserve(num_threads);

    for (size_t i = 0; i < num_threads; ++i) {
        workers_.emplace_back([this] {
            // =============================================================
            //  WORKER LOOP — The Consumer Side of Producer-Consumer
            // =============================================================
            //
            //  Each worker runs this infinite loop until shutdown:
            //    1. LOCK the mutex (enter critical section)
            //    2. WAIT on not_empty_ until there's work OR stop_ is set
            //    3. DEQUEUE a task (still under the lock)
            //    4. NOTIFY producers that a slot freed up
            //    5. UNLOCK the mutex (exit critical section)
            //    6. EXECUTE the task (outside the critical section!)
            //
            //  MAPPING TO DIJKSTRA'S SOLUTION:
            //    Step 2 → wait(full)    "wait until buffer has items"
            //    Step 1 → wait(mutex)   "enter critical section"
            //    Step 3 → remove item
            //    Step 5 → signal(mutex) "leave critical section"
            //    Step 4 → signal(empty) "one more free slot"
            //

            for (;;) {
                std::function<void()> task;

                {
                    // ─── CRITICAL SECTION BEGIN ───────────────────────
                    // RAII LOCK (Silberschatz Ch. 6.5, Tanenbaum 2.3.6):
                    //
                    // std::unique_lock is an RAII wrapper around mutex.
                    // It locks in the constructor and unlocks in the destructor.
                    // This guarantees the mutex is ALWAYS released, even if
                    // an exception is thrown — preventing deadlocks from
                    // exception-induced lock leaks.
                    //
                    // WHY unique_lock OVER lock_guard?
                    // std::condition_variable::wait() requires unique_lock
                    // because it must RELEASE the mutex while sleeping and
                    // RE-ACQUIRE it upon wakeup. lock_guard doesn't support
                    // this unlock/relock cycle.
                    //
                    std::unique_lock<std::mutex> lock(queue_mutex_);

                    // ─── CONDITION VARIABLE WAIT ──────────────────────
                    //
                    // SPURIOUS WAKEUPS (Silberschatz Ch. 7.3, Tanenbaum 2.3.7):
                    //
                    // A condition variable may wake a thread even when no
                    // signal/notify was called. This is a DOCUMENTED BEHAVIOR,
                    // not a bug. It occurs because:
                    //   1. POSIX allows it for performance (avoids expensive
                    //      kernel bookkeeping to guarantee exact wakeups)
                    //   2. Signal delivery can interact with CV waits on
                    //      some platforms
                    //   3. The OS scheduler may wake threads speculatively
                    //
                    // SOLUTION: Always use a PREDICATE (while-loop or lambda):
                    //   WRONG:  cv.wait(lock);              // no predicate
                    //   RIGHT:  cv.wait(lock, predicate);   // checks condition
                    //
                    // The predicate version is equivalent to:
                    //   while (!predicate()) {
                    //       cv.wait(lock);
                    //   }
                    //
                    // This ensures that even after a spurious wakeup, the
                    // thread re-checks the condition and goes back to sleep
                    // if the condition isn't actually satisfied.
                    //
                    // OUR PREDICATE: "wake up if there's a task OR we're stopping"
                    //
                    not_empty_.wait(lock, [this] {
                        return !task_queue_.empty() || stop_.load(std::memory_order_acquire);
                        // MEMORY ORDER: acquire
                        // Ensures we see all memory writes made before
                        // shutdown() set stop_ to true (release).
                    });

                    // ─── POST-WAIT CHECK ─────────────────────────────
                    //
                    // GRACEFUL SHUTDOWN DECISION:
                    // We check (stop_ AND empty) to allow DRAINING remaining tasks.
                    //
                    // ALTERNATIVE POLICIES:
                    //   1. DRAIN (our choice): stop_ && empty → exit
                    //      Processes all enqueued tasks before stopping.
                    //      Correct for financial systems where dropping orders
                    //      violates ACID guarantees.
                    //
                    //   2. IMMEDIATE: stop_ → exit (ignore remaining tasks)
                    //      Faster shutdown, but tasks are silently dropped.
                    //      Acceptable for non-critical workloads.
                    //
                    //   3. CANCEL: stop_ → exit + clear queue
                    //      Explicitly discards remaining tasks.
                    //      Used when tasks have built-in cancellation tokens.
                    //
                    if (stop_.load(std::memory_order_acquire) && task_queue_.empty()) {
                        return;  // Exit the worker thread's infinite loop.
                        // The unique_lock destructor releases the mutex (RAII).
                    }

                    // DEQUEUE: Move the front task out of the queue.
                    // std::move avoids copying the std::function, which may
                    // hold a heap-allocated closure.
                    task = std::move(task_queue_.front());
                    task_queue_.pop_front();

                    // ─── NOTIFY PRODUCERS ─────────────────────────────
                    //
                    // Signal ONE producer that may be waiting on not_full_.
                    // We notify INSIDE the lock to prevent a subtle race:
                    //   1. Worker pops task, queue is now below capacity
                    //   2. Worker unlocks mutex
                    //   3. A burst of producers fill the queue back to capacity
                    //   4. Worker calls notify_one → wakes a producer that
                    //      re-checks and finds queue full → goes back to sleep
                    //
                    // Notifying inside the lock is safe and correct. The woken
                    // producer will block on the mutex until we release it,
                    // then immediately see the freed slot.
                    //
                    // notify_one vs notify_all:
                    // We freed exactly ONE slot, so only ONE producer can
                    // benefit. notify_all would cause a "thundering herd" —
                    // N producers wake up, N-1 find the queue still full,
                    // and go right back to sleep (wasting CPU cycles).
                    //
                    not_full_.notify_one();

                    // ─── CRITICAL SECTION END ─────────────────────────
                    // unique_lock destructor releases the mutex here.
                }

                // ==========================================================
                //  TASK EXECUTION — Outside the Critical Section!
                // ==========================================================
                //
                // CRITICAL SECTION MINIMIZATION (Silberschatz Ch. 6.2):
                //
                // The task is executed AFTER releasing the mutex. This is
                // absolutely critical for throughput:
                //
                //  - If we held the mutex during execution, only ONE worker
                //    could run at a time, reducing our N-thread pool to
                //    effectively single-threaded execution. This violates
                //    the entire purpose of a thread pool.
                //
                //  - By releasing first, all N workers can execute their
                //    tasks in parallel while new tasks are being
                //    enqueued/dequeued by other threads.
                //
                //  TIME ANALYSIS:
                //    Critical section: O(1) — deque push/pop is amortized O(1)
                //    Task execution: O(task) — may be milliseconds to seconds
                //    Holding the lock during execution would make
                //    throughput = 1/O(task) instead of N/O(task).
                //
                if (task) {
                    task();
                }
            }
        });
    }
}

// ============================================================================
//  DESTRUCTOR — Ensure All Threads Are Joined
// ============================================================================

/**
 * ThreadPool::~ThreadPool — RAII cleanup.
 *
 * RESOURCE CLEANUP (Tanenbaum 2.2.6, Silberschatz 4.5):
 * Threads are OS resources. Like file descriptors, they MUST be
 * properly released. In C++, a std::thread that is still joinable
 * when destroyed calls std::terminate() — crashing the program.
 *
 * Our destructor calls shutdown() which joins all threads, ensuring
 * clean teardown even if the user forgets to call shutdown() explicitly.
 * This is RAII at the thread level.
 */
ThreadPool::~ThreadPool() {
    shutdown();
}

// ============================================================================
//  ENQUEUE — Producer Side
// ============================================================================

/**
 * ThreadPool::enqueue — Submit a task to the bounded buffer.
 *
 * PRODUCER WORKFLOW:
 *   1. Fast-path check: if stop_, reject immediately (no lock needed)
 *   2. Lock the mutex (enter critical section)
 *   3. Wait on not_full_ if the queue is at capacity (BACKPRESSURE)
 *   4. Push the task into the queue
 *   5. Unlock the mutex (exit critical section)
 *   6. Notify one consumer (worker thread) via not_empty_
 *
 * BACKPRESSURE MECHANISM:
 * When the queue reaches TASK_QUEUE_CAPACITY, producers BLOCK instead
 * of allocating more memory. This bounds the system's memory usage and
 * provides flow control:
 *   - If producers generate work faster than consumers process it,
 *     producers are automatically throttled.
 *   - This prevents the system from running out of memory under
 *     traffic spikes (e.g., a flash crash with 100,000 simultaneous orders).
 *
 * MAPPING TO DIJKSTRA:
 *   Step 3 → wait(empty)    "wait until buffer has free slots"
 *   Step 2 → wait(mutex)    "enter critical section"
 *   Step 4 → insert item
 *   Step 5 → signal(mutex)  "leave critical section"
 *   Step 6 → signal(full)   "one more item in the buffer"
 */
bool ThreadPool::enqueue(std::function<void()> task) {
    // ── FAST-PATH REJECTION ──────────────────────────────────────────
    // Check stop_ WITHOUT locking the mutex. This avoids contention
    // on the mutex when the pool is shutting down and many producers
    // are trying to enqueue simultaneously.
    //
    // MEMORY ORDER: acquire ensures we see the release-store in shutdown().
    // This is safe because stop_ is atomic — reading it without the mutex
    // is not a data race.
    if (stop_.load(std::memory_order_acquire)) {
        return false;
    }

    {
        std::unique_lock<std::mutex> lock(queue_mutex_);

        // ── BOUNDED BUFFER WAIT ──────────────────────────────────────
        //
        // PREDICATE: "wait until there's room OR we're stopping"
        //
        // WHY CHECK stop_ IN THE PREDICATE?
        // If shutdown() is called while a producer is waiting on not_full_,
        // the producer must wake up and exit. Without checking stop_,
        // the producer would sleep forever (deadlock) if the queue
        // never drains below capacity.
        //
        // This is a common shutdown bug:
        //   BUG:  not_full_.wait(lock, [&]{ return queue.size() < N; });
        //   FIX:  not_full_.wait(lock, [&]{ return queue.size() < N || stop_; });
        //
        not_full_.wait(lock, [this] {
            return task_queue_.size() < config::TASK_QUEUE_CAPACITY
                || stop_.load(std::memory_order_acquire);
        });

        // Re-check stop_ after waking up. We might have been woken
        // by shutdown()'s notify_all rather than by a consumer freeing space.
        if (stop_.load(std::memory_order_acquire)) {
            return false;
        }

        // ── INSERT INTO BUFFER ───────────────────────────────────────
        // Move the task to avoid copying the std::function object.
        // std::function may internally heap-allocate for large closures
        // (small buffer optimization notwithstanding), so moving is O(1)
        // while copying is O(closure_size).
        task_queue_.push_back(std::move(task));
    }
    // unique_lock destructor releases the mutex here.

    // ── SIGNAL CONSUMER ──────────────────────────────────────────────
    //
    // Notify outside the lock for better performance:
    // If we notify INSIDE the lock, the woken worker would immediately
    // try to lock the mutex and block (because we still hold it).
    // Notifying OUTSIDE lets the worker potentially acquire the mutex
    // without contention.
    //
    // CORRECTNESS: Notifying outside the lock is safe here because:
    //   1. The task is already in the queue (push_back completed)
    //   2. The mutex was released (changes are visible)
    //   3. Even if the worker wakes up and sees an empty queue
    //      (extremely unlikely race), it simply goes back to sleep
    //      due to the predicate in its wait().
    //
    not_empty_.notify_one();

    return true;
}

// ============================================================================
//  SHUTDOWN — Graceful Termination
// ============================================================================

/**
 * ThreadPool::shutdown — Stop the pool and join all worker threads.
 *
 * GRACEFUL SHUTDOWN PATTERN (OS — Process Termination):
 *
 * Shutting down a thread pool correctly is one of the trickiest parts
 * of concurrent programming. Common bugs:
 *
 *   1. DEADLOCK: Forgetting to notify_all on BOTH CVs.
 *      Workers and producers sleep forever.
 *
 *   2. USE-AFTER-FREE: Destroying the pool while workers still run.
 *      Workers access destroyed mutex/CV → undefined behavior.
 *
 *   3. DOUBLE-JOIN: Calling shutdown() twice → std::thread::join()
 *      on an already-joined thread → undefined behavior.
 *      We guard against this by checking stop_ at the beginning.
 *
 *   4. LOST TASKS: Setting stop_ before draining the queue.
 *      Workers exit immediately, dropping pending tasks.
 *      Our design drains first, then exits.
 *
 * ORDERING OF OPERATIONS:
 *   1. Set stop_ (atomic release) — tells all threads to exit
 *   2. Notify both CVs — wakes all sleeping threads
 *   3. Join all threads — waits for them to actually exit
 *
 * The join() call BLOCKS until each thread has returned from its
 * worker function. After join(), the thread's resources are reclaimed
 * by the OS (stack deallocated, TCB freed).
 */
void ThreadPool::shutdown() {
    // ── GUARD AGAINST DOUBLE SHUTDOWN ────────────────────────────────
    // exchange() atomically sets stop_ to true and returns the OLD value.
    // If it was already true, someone already called shutdown().
    //
    // MEMORY ORDER: acq_rel (acquire + release combined)
    //   - release: our store of 'true' is visible to workers' acquire loads
    //   - acquire: if another thread already set stop_, we see their writes
    //
    bool was_stopped = stop_.exchange(true, std::memory_order_acq_rel);
    if (was_stopped) {
        return;  // Already shut down. Prevent double-join.
    }

    // ── WAKE ALL SLEEPING THREADS ────────────────────────────────────
    //
    // NOTIFY_ALL vs NOTIFY_ONE:
    // We must wake ALL threads because:
    //   - Workers waiting on not_empty_: they need to check stop_ and exit
    //   - Producers waiting on not_full_: they need to check stop_ and return false
    //
    // If we used notify_one, only one thread would wake. The others
    // would remain asleep indefinitely, and join() below would DEADLOCK.
    //
    // THUNDERING HERD: Yes, all threads wake up simultaneously.
    // But this is shutdown — it happens once. The thundering herd
    // problem only matters for steady-state performance.
    //
    not_empty_.notify_all();
    not_full_.notify_all();

    // ── JOIN ALL WORKER THREADS ──────────────────────────────────────
    //
    // THREAD JOIN (Silberschatz 4.3, Tanenbaum 2.2.4):
    // join() is the SYNCHRONIZATION POINT between the calling thread
    // and each worker. It blocks until the worker's function returns.
    //
    // After join() returns:
    //   - The worker thread has fully exited
    //   - Its stack has been deallocated by the OS
    //   - Its TCB has been freed
    //   - The std::thread object is no longer "joinable"
    //
    // We check joinable() as a safety measure — if the thread was
    // never started (e.g., thread constructor threw), joining it
    // would be undefined behavior.
    //
    for (auto& worker : workers_) {
        if (worker.joinable()) {
            worker.join();
        }
    }
}

} // namespace pm
