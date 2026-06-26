# Prediction Market Engine

This project is a high-performance, real-time Prediction Market platform (similar to Polymarket). Its primary purpose is to serve as a rigorous systems engineering demonstration of Operating System (OS) concurrency primitives and Database Management System (DBMS) transaction control.

## Architecture

The project is split into a low-latency C++ backend and a dynamic React frontend.

### Backend (C++)
The backend matching engine is built in C++ and explicitly highlights race condition resolution, memory management, and data integrity under heavy load.

Key OS/DBMS Concepts Demonstrated:
- **Lock-Free Programming**: A custom Multi-Producer Single-Consumer (MPSC) bounded queue utilizing `std::atomic` and Compare-And-Swap (CAS) loops.
- **Thread Pools & Concurrency**: A Producer-Consumer thread pool using `std::mutex` and `std::condition_variable` to manage background tasks.
- **Readers-Writers Lock**: The Order Book utilizes `std::shared_mutex` to allow concurrent read access while preventing writer starvation.
- **Deadlock Avoidance**: The `MarketResolver` breaks circular waits (one of the Coffman conditions) via strict total ordering by `user_id` during payout processing.
- **ACID Transactions & Row-Level Locking**: An in-memory database simulation using a dynamic map of mutexes to lock independent user rows (Two-Phase Locking simulation) preventing Lost Updates and ensuring strict isolation.

### Frontend (React/Vite)
A modern, dark glassmorphism user interface designed to visualize the backend's real-time capabilities.

Features:
- **Market Dashboard**: Displays trending markets sorted by dollar volume.
- **IPO Bidding System**: Initial market pricing is determined via a competitive limit order book (highest bid sets the price).
- **Pari-Mutuel AMM**: Once a market transitions from IPO to OPEN, the pricing algorithm seamlessly switches to a demand-driven liquidity pool (similar to Stake.com multipliers).
- **Live Concurrency Monitor**: Real-time visualization of thread utilization and lock contention.

## Getting Started

### Prerequisites
- Node.js (v18+)
- C++ Compiler with C++17 support (MSVC, GCC, or Clang)
- CMake (v3.10+)

### Running the Frontend
```bash
cd frontend
npm install
npm run dev
```

### Running the Backend
```bash
cd backend
mkdir build
cd build
cmake ..
cmake --build . --config Release
./Release/prediction_market_engine.exe
```

## Features Roadmap
- [x] Lock-Free MPSC Queues
- [x] Readers-Writers Order Book
- [x] Two-Phase Locking ACID Transactions
- [x] IPO Highest-Bid Discovery
- [x] Pari-Mutuel Liquidity Pools
- [ ] Direct WebSocket Integration (Currently simulated on frontend)
- [ ] Persistence via SQLite/PostgreSQL
