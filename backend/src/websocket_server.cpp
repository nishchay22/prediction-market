#include "websocket_server.hpp"
#include <iostream>
#include <algorithm>

namespace pm {

void WebSocketServer::start() {
    running_ = true;
    std::cout << "[WebSocketServer] Started simulated broadcast server." << std::endl;
}

void WebSocketServer::stop() {
    running_ = false;
    std::cout << "[WebSocketServer] Stopped simulated broadcast server." << std::endl;
}

uint64_t WebSocketServer::add_subscriber(std::function<void(const std::string&)> callback) {
    std::unique_lock<std::shared_mutex> lock(subscribers_mutex_);
    uint64_t id = next_subscriber_id_++;
    subscribers_.push_back({id, std::move(callback)});
    return id;
}

void WebSocketServer::remove_subscriber(uint64_t subscriber_id) {
    std::unique_lock<std::shared_mutex> lock(subscribers_mutex_);
    auto it = std::remove_if(subscribers_.begin(), subscribers_.end(),
                             [subscriber_id](const auto& pair) { return pair.first == subscriber_id; });
    if (it != subscribers_.end()) {
        subscribers_.erase(it, subscribers_.end());
    }
}

void WebSocketServer::broadcast(const std::string& json_message) {
    if (!running_) return;

    // READERS-WRITERS LOCK: shared_lock allows concurrent broadcasts.
    // Blocks if add_subscriber or remove_subscriber holds unique_lock.
    std::shared_lock<std::shared_mutex> lock(subscribers_mutex_);

    for (const auto& [id, callback] : subscribers_) {
        try {
            callback(json_message);
        } catch (...) {
            // In a real system, we might queue the ID for removal if the callback fails repeatedly.
            std::cerr << "[WebSocketServer] Broadcast to subscriber " << id << " failed." << std::endl;
        }
    }

    // Save to bounded recent broadcasts buffer
    std::lock_guard<std::mutex> recent_lock(recent_mutex_);
    recent_broadcasts_.push_front(json_message);
    if (recent_broadcasts_.size() > MAX_RECENT) {
        recent_broadcasts_.pop_back();
    }
}

std::vector<std::string> WebSocketServer::get_recent_broadcasts(size_t count) {
    std::lock_guard<std::mutex> lock(recent_mutex_);
    size_t n = std::min(count, recent_broadcasts_.size());
    return std::vector<std::string>(recent_broadcasts_.begin(), recent_broadcasts_.begin() + n);
}

size_t WebSocketServer::subscriber_count() const {
    std::shared_lock<std::shared_mutex> lock(subscribers_mutex_);
    return subscribers_.size();
}

} // namespace pm
