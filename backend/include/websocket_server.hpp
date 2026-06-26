/**
 * ============================================================================
 *  websocket_server.hpp — Simulated WebSocket Broadcast Server
 * ============================================================================
 *
 *  OS CONCEPT: READERS-WRITERS PROBLEM (Applied to Pub/Sub)
 *  =========================================================
 *
 *  The WebSocket server maintains a subscriber list and broadcasts messages
 *  to all subscribers when market events occur (trades, book updates).
 *
 *  THE READERS-WRITERS PROBLEM:
 *  ───────────────────────────
 *  - READERS: broadcast() iterates the subscriber list and calls each callback.
 *    Multiple broadcasts can safely run concurrently (no modification to the list).
 *  - WRITERS: add_subscriber() and remove_subscriber() modify the subscriber list.
 *    These must be exclusive to prevent iterator invalidation.
 *
 *  SOLUTION: std::shared_mutex with:
 *    - shared_lock  (read lock) for broadcast()        → concurrent broadcasts OK
 *    - unique_lock  (write lock) for add/remove_subscriber() → exclusive modification
 *
 *  REAL WebSocket PROTOCOL (RFC 6455):
 *  ───────────────────────────────────
 *  A real WebSocket connection is established via HTTP Upgrade:
 *
 *    Client → Server:
 *      GET /ws HTTP/1.1
 *      Upgrade: websocket
 *      Connection: Upgrade
 *      Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==
 *      Sec-WebSocket-Version: 13
 *
 *    Server → Client:
 *      HTTP/1.1 101 Switching Protocols
 *      Upgrade: websocket
 *      Connection: Upgrade
 *      Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=
 *
 *  After the handshake, data flows in frames:
 *    [FIN:1] [RSV:000] [opcode:0001] [MASK:1] [payload_len:7] [masking_key:4B] [data]
 *
 *  In our simulation, we skip the network layer entirely. Instead:
 *    - "Subscribers" are in-process callbacks (std::function)
 *    - "Broadcasting" is calling each callback with the JSON message
 *    - Recent messages are stored in a bounded deque for REST polling fallback
 *
 *  WHY SIMULATE?
 *  Our educational focus is on CONCURRENCY CONTROL, not network I/O.
 *  The readers-writers pattern on the subscriber list is the same whether
 *  subscribers are in-process callbacks or TCP socket file descriptors.
 *
 * ============================================================================
 */

#pragma once

#include <atomic>
#include <deque>
#include <functional>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <vector>

namespace pm {

/**
 * WebSocketServer — Simulated broadcast server for real-time market updates.
 *
 * CONCURRENCY MODEL:
 *   ┌─────────────────────────────────────────────────────────────────┐
 *   │  Matching Engine Thread     │     broadcast("trade: ...")       │
 *   │  Matching Engine Thread     │     broadcast("book: ...")        │
 *   │  ─── shared_lock ──────────│──── concurrent reads OK ──────── │
 *   │  REST Handler Thread        │     broadcast("market: ...")      │
 *   ├─────────────────────────────────────────────────────────────────┤
 *   │  HTTP Accept Thread         │     add_subscriber(callback)     │
 *   │  ─── unique_lock ──────────│──── exclusive write ──────────── │
 *   │  Cleanup Thread             │     remove_subscriber(id)        │
 *   └─────────────────────────────────────────────────────────────────┘
 */
class WebSocketServer {
public:
    WebSocketServer() = default;

    /**
     * Start the WebSocket server.
     * In a real implementation, this would bind a TCP socket and start
     * an event loop (epoll on Linux, IOCP on Windows, kqueue on macOS).
     */
    void start();

    /**
     * Stop the server and disconnect all clients.
     */
    void stop();

    /**
     * Add a subscriber callback.
     * Returns a unique subscriber ID for later removal.
     *
     * REQUIRES: unique_lock (write lock) — modifies the subscriber vector.
     * std::vector::push_back can invalidate ALL iterators if reallocation occurs.
     * If a broadcast() is iterating the vector while we push_back and a realloc
     * happens, the iterator in broadcast() becomes a dangling pointer → SEGFAULT.
     * The write lock prevents this by blocking all broadcasts during modification.
     */
    uint64_t add_subscriber(std::function<void(const std::string&)> callback);

    /**
     * Remove a subscriber by ID.
     *
     * ITERATOR INVALIDATION (C++ Gotcha):
     * std::vector::erase() invalidates all iterators at or after the erasure point.
     * We must hold a write lock to prevent broadcast() from using invalidated iterators.
     */
    void remove_subscriber(uint64_t subscriber_id);

    /**
     * Broadcast a message to all subscribers.
     *
     * REQUIRES: shared_lock (read lock) — only reads the subscriber list.
     * Multiple broadcast() calls can run concurrently because:
     *   - They only READ the vector (call each callback)
     *   - Callbacks themselves are thread-safe (by contract)
     *   - No structural modification to the vector occurs
     *
     * PERFORMANCE: Under high broadcast frequency (100/sec), shared_mutex
     * allows parallel fan-out to thousands of subscribers. A plain mutex
     * would serialize ALL broadcasts, adding latency proportional to
     * subscriber_count * per_callback_latency.
     */
    void broadcast(const std::string& json_message);

    /**
     * Get recent broadcast messages for REST polling fallback.
     *
     * Clients that cannot maintain a WebSocket connection (firewalls,
     * corporate proxies) can poll GET /api/ws-feed instead.
     * We store the last MAX_RECENT messages in a bounded deque.
     */
    std::vector<std::string> get_recent_broadcasts(size_t count = 20);

    /**
     * Get current subscriber count.
     * Uses shared_lock since it only reads the subscriber list.
     */
    size_t subscriber_count() const;

private:
    /// Subscriber list: pairs of (subscriber_id, callback)
    std::vector<std::pair<uint64_t, std::function<void(const std::string&)>>> subscribers_;

    /**
     * READERS-WRITERS LOCK for the subscriber list.
     *
     * WHY mutable? subscriber_count() is const, but shared_lock::lock()
     * is a non-const operation on the mutex (it modifies internal state).
     * The `mutable` keyword allows const methods to lock the mutex.
     * This is a well-established C++ pattern: the mutex is an implementation
     * detail of thread-safety, not part of the logical const-ness.
     */
    mutable std::shared_mutex subscribers_mutex_;

    /// Bounded buffer of recent broadcasts for REST fallback
    std::deque<std::string> recent_broadcasts_;
    std::mutex recent_mutex_;

    /// Subscriber ID generator
    std::atomic<uint64_t> next_subscriber_id_{0};

    /// Server running state
    std::atomic<bool> running_{false};

    /// Maximum number of recent broadcasts to retain
    static constexpr size_t MAX_RECENT = 100;
};

} // namespace pm
