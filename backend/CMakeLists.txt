cmake_minimum_required(VERSION 3.17)
project(prediction_market_engine CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# OS/Concurrency tuning flags
if(MSVC)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /W4 /O2")
else()
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wextra -pthread -O3 -march=native")
endif()

include_directories(include)

add_executable(prediction_market_engine
    src/main.cpp
    src/thread_pool.cpp
    src/matching_engine.cpp
    src/market_resolver.cpp
    src/database.cpp
    src/websocket_server.cpp
)

# For Linux/macOS, link pthread
find_package(Threads REQUIRED)
target_link_libraries(prediction_market_engine Threads::Threads)
