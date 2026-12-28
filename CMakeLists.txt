cmake_minimum_required(VERSION 3.16)

project(MiniKVServer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 公共基础库
add_library(mini_kv_core
    src/unique_fd.cpp
    src/io_utils.cpp
    src/connection_manager.cpp
    src/append_log.cpp
    src/tcp_server.cpp
    src/buffer.cpp
    src/kv_store.cpp
    src/command_handler.cpp
    src/epoll_poller.cpp
    src/channel.cpp
    src/event_loop.cpp
    src/acceptor.cpp
    src/tcp_connection.cpp
    src/reactor_server.cpp
    src/event_loop_thread.cpp
    src/event_loop_thread_pool.cpp
    src/sharded_kv_store.cpp
)

add_library(
    benchmark_common STATIC
    benchmarks/24_benchmark_common.cpp
)

target_include_directories(mini_kv_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)


# 主程序
add_executable(mini_kv_server src/main.cpp)

target_link_libraries(mini_kv_server PRIVATE mini_kv_core)

# 启用测试
enable_testing()

# I/O 单元测试
add_executable(test_io_utils tests/test_io_utils.cpp)
add_executable(test_append_log tests/test_append_log.cpp)
add_executable(test_dup tests/test_dup.cpp)
add_executable(test_nonblocking tests/test_nonblocking.cpp)
add_executable(test_tcp_server tests/test_tcp_server.cpp)
add_executable(test_buffer tests/test_buffer.cpp)
add_executable(test_kv_store tests/test_kv_store.cpp)
add_executable(test_command_handler tests/test_command_handler.cpp)
# day 7
add_executable(test_nonblocking_socket tests/test_nonblocking_socket.cpp)
add_executable(test_poll tests/test_poll.cpp)
# day 8
add_executable(test_poll_server tests/test_poll_server.cpp)
add_executable(test_nonblocking_send tests/test_nonblocking_send.cpp)
# day 9
add_executable(test_epoll tests/test_epoll.cpp)
add_executable(test_epoll_server tests/test_epoll_server.cpp)
# day 10
add_executable(test_epoll_et tests/test_epoll_et.cpp)
add_executable(test_epoll_et_server tests/test_epoll_et_server.cpp)
#day 11
add_executable(test_epoll_poller tests/test_epoll_poller.cpp)
add_executable(test_channel tests/test_channel.cpp)
add_executable(test_reactor_basic tests/test_reactor_basic.cpp)
# day 12
add_executable(test_event_loop tests/test_event_loop.cpp)
# day 13
add_executable(test_acceptor tests/test_acceptor.cpp)
# day 14
add_executable(14_test_tcp_connection tests/14_test_tcp_connection.cpp)
# day 15
add_executable(15_test_reactor_server tests/15_test_reactor_server.cpp)
# day 16
add_executable(16_test_event_identity tests/16_test_event_identity.cpp)
# day 17
add_executable(17_test_eventfd tests/17_test_eventfd.cpp)
add_executable(17_test_event_loop_wakeup tests/17_test_event_loop_wakeup.cpp)
add_executable(17_test_event_loop_tasks tests/17_test_event_loop_tasks.cpp)
# day 18
add_executable(18_test_event_loop_thread tests/18_test_event_loop_thread.cpp)
# day 19
add_executable(19_test_event_loop_thread_pool tests/19_test_event_loop_thread_pool.cpp)
# day 20
add_executable(20_test_reactor_server tests/20_test_reactor_server.cpp)
# day 21
add_executable(21_test_atomic tests/21_tests/21_test_atomic.cpp)
add_executable(21_test_lock_performance tests/21_tests/21_test_lock_performance.cpp)
add_executable(21_test_shared_mutex tests/21_tests/21_test_shared_mutex.cpp)
add_executable(21_test_kv_store_concurrent tests/21_tests/21_test_kv_store_concurrent.cpp)
# day 22
add_executable(22_test_sharded_kv_store tests/22_tests/22_test_sharded_kv_store.cpp)
add_executable(22_test_sharded_performance tests/22_tests/22_test_sharded_performance.cpp)
add_executable(22_test_hot_key tests/22_tests/22_test_hot_key.cpp)
# day 24
add_executable(24_benchmark_client benchmarks/24_benchmark_client.cpp)
add_executable(24_benchmark_concurrent_pipeline benchmarks/24_benchmark_concurrent_pipeline.cpp)
#day 27
add_executable(27_benchmark_kv benchmarks/27_benchmark_kv.cpp)
#day 28
add_executable(28_test_backpressure tests/28_tests/28_test_backpressure.cpp)
#day 29
add_executable(29_test_input_limit tests/29_tests/29_test_input_limit.cpp)
#day 30
add_executable(30_test_timerfd tests/30_tests/30_test_timerfd.cpp)


target_link_libraries(test_io_utils PRIVATE mini_kv_core)
target_link_libraries(test_append_log PRIVATE mini_kv_core)
target_link_libraries(test_dup PRIVATE mini_kv_core)
target_link_libraries(test_nonblocking PRIVATE mini_kv_core)
target_link_libraries(test_tcp_server PRIVATE mini_kv_core)
target_link_libraries(test_buffer PRIVATE mini_kv_core)
target_link_libraries(test_kv_store PRIVATE mini_kv_core)
target_link_libraries(test_command_handler PRIVATE mini_kv_core)
#day 7
target_link_libraries(test_nonblocking_socket PRIVATE mini_kv_core)
target_link_libraries(test_poll PRIVATE mini_kv_core)
#day 8
target_link_libraries(test_poll_server PRIVATE mini_kv_core)
target_link_libraries(test_nonblocking_send PRIVATE mini_kv_core)
#day 9
target_link_libraries(test_epoll PRIVATE mini_kv_core)
target_link_libraries(test_epoll_server PRIVATE mini_kv_core)
#day 10
target_link_libraries(test_epoll_et PRIVATE mini_kv_core)
target_link_libraries(test_epoll_et_server PRIVATE mini_kv_core)
#day 11
target_link_libraries(test_epoll_poller PRIVATE mini_kv_core)
target_link_libraries(test_channel PRIVATE mini_kv_core)
target_link_libraries(test_reactor_basic PRIVATE mini_kv_core)
#day 12
target_link_libraries(test_event_loop PRIVATE mini_kv_core)
#day 13
target_link_libraries(test_acceptor PRIVATE mini_kv_core)
#day 14
target_link_libraries(14_test_tcp_connection PRIVATE mini_kv_core)
#day 15
target_link_libraries(15_test_reactor_server PRIVATE mini_kv_core)
#day 16
target_link_libraries(16_test_event_identity PRIVATE mini_kv_core)
#day 17
target_link_libraries(17_test_eventfd PRIVATE mini_kv_core)
target_link_libraries(17_test_event_loop_wakeup PRIVATE mini_kv_core)
target_link_libraries(17_test_event_loop_tasks PRIVATE mini_kv_core)
#day 18
target_link_libraries(18_test_event_loop_thread PRIVATE mini_kv_core)
#day 19
target_link_libraries(19_test_event_loop_thread_pool PRIVATE mini_kv_core)
#day 20
target_link_libraries(20_test_reactor_server PRIVATE mini_kv_core)
#day 21
target_link_libraries(21_test_atomic PRIVATE mini_kv_core)
target_link_libraries(21_test_lock_performance PRIVATE mini_kv_core)
target_link_libraries(21_test_shared_mutex PRIVATE mini_kv_core)
target_link_libraries(21_test_kv_store_concurrent PRIVATE mini_kv_core)
#day 22
target_link_libraries(22_test_sharded_kv_store PRIVATE mini_kv_core)
target_link_libraries(22_test_sharded_performance PRIVATE mini_kv_core)
target_link_libraries(22_test_hot_key PRIVATE mini_kv_core)
#day 24
target_link_libraries(24_benchmark_client PRIVATE benchmark_common)
target_link_libraries(24_benchmark_concurrent_pipeline PRIVATE benchmark_common)
#day 27
target_link_libraries(27_benchmark_kv PRIVATE benchmark_common mini_kv_core)
#day 28
target_link_libraries(28_test_backpressure PRIVATE mini_kv_core)
#day 29
target_link_libraries(29_test_input_limit PRIVATE mini_kv_core)
#day 30
target_link_libraries(30_test_timerfd PRIVATE mini_kv_core)



add_test(
    NAME reactor_server
    COMMAND 15_test_reactor_server
)
add_test(
    NAME tcp_connection
    COMMAND 14_test_tcp_connection
)
add_test(
    NAME acceptor
    COMMAND test_acceptor
)
add_test(
    NAME event_loop
    COMMAND test_event_loop
)
add_test(
    NAME reactor_basic
    COMMAND test_reactor_basic
)
add_test(
    NAME channel
    COMMAND test_channel
)
add_test(
    NAME epoll_poller
    COMMAND test_epoll_poller
)
add_test(
    NAME buffer
    COMMAND test_buffer
)
add_test(
    NAME event_identity
    COMMAND 16_test_event_identity
)
add_test(
    NAME eventfd
    COMMAND 17_test_eventfd
)
add_test(
    NAME event_loop_wakeup
    COMMAND 17_test_event_loop_wakeup
)
add_test(
    NAME test_event_loop_tasks
    COMMAND 17_test_event_loop_tasks
)
add_test(
    NAME test_event_loop_thread
    COMMAND 18_test_event_loop_thread
)
add_test(
    NAME test_event_loop_thread_pool
    COMMAND 19_test_event_loop_thread_pool
)
add_test(
    NAME multithread_reactor_server
    COMMAND 20_test_reactor_server
)
add_test(
    NAME kv_store_concurrent
    COMMAND 21_test_kv_store_concurrent
)
add_test(
    NAME shared_mutex
    COMMAND 21_test_shared_mutex
)
add_test(
    NAME sharded_kv_store
    COMMAND 22_test_sharded_kv_store
)
add_test(
    NAME backpressure
    COMMAND 28_test_backpressure
)
add_test(
    NAME input_limit
    COMMAND 29_test_input_limit
)
add_test(
    NAME timerfd
    COMMAND 30_test_timerfd
)
