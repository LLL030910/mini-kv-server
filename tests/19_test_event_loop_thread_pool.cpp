#include "event_loop_thread_pool.h"
#include <cassert>
#include <filesystem>
#include <future>
#include <iostream>
#include <set>

// 零子线程模式
void test_zero_threads() {
    EventLoop base_loop;
    EventLoopThreadPool pool(base_loop);

    assert(!pool.started());

    pool.set_thread_num(0);
    pool.start();

    assert(pool.started());
    assert(pool.get_next_loop() == &base_loop);
    assert(pool.get_next_loop() == &base_loop);

    auto loops = pool.get_all_loops();

    assert(loops.size() == 1);
    assert(loops[0] == &base_loop);

    pool.stop();

    assert(!pool.started());

    std::cout << "PASS: zero_threads\n";
}

// 多个独立 EventLoop
void test_multiple_threads() {
    EventLoop base_loop;
    EventLoopThreadPool pool(base_loop);

    pool.set_thread_num(3);
    pool.start();

    auto loops = pool.get_all_loops();

    assert(loops.size() == 3);

    for (auto *loop : loops) {
        assert(loop != nullptr);
        assert(loop != &base_loop);
        assert(!loop->is_in_loop_thread());
    }

    assert(loops[0] != loops[1]);
    assert(loops[0] != loops[2]);
    assert(loops[1] != loops[2]);

    pool.stop();

    std::cout << "PASS: multiple_threads\n";
}

void test_round_robin() {
    EventLoop base_loop;
    EventLoopThreadPool pool(base_loop);

    pool.set_thread_num(3);
    pool.start();

    auto loops = pool.get_all_loops();

    for (std::size_t i = 0; i < 100; ++i) {
        EventLoop *loop = pool.get_next_loop();

        assert(loop == loops[i % loops.size()]);
    }

    pool.stop();

    std::cout << "PASS: round_robin\n";
}

void test_pool_lifecycle() {
    EventLoop base_loop;

    // 1. 未启动直接析构
    {
        EventLoopThreadPool pool(base_loop);
    }

    // 2. 启动后自动析构
    {
        EventLoopThreadPool pool(base_loop);

        pool.set_thread_num(3);
        pool.start();
    }

    // 3. 手动停止、重复停止
    {
        EventLoopThreadPool pool(base_loop);

        pool.stop();

        pool.set_thread_num(3);
        pool.start();

        pool.stop();
        pool.stop();

        assert(!pool.started());
    }

    std::cout << "PASS: pool_lifecycle\n";
}

void test_illegal() {
    EventLoop base_loop;
    EventLoopThreadPool pool(base_loop);

    bool caught = false;

    // 未启动调用 get_next_loop
    try {
        pool.get_next_loop();
    } catch (const std::logic_error &) {
        caught = true;
    }
    assert(caught);

    caught = false;
    try {
        pool.get_all_loops();
    } catch (const std::logic_error &) {
        caught = true;
    }
    assert(caught);

    pool.start();

    // 运行时调用start、set_thread_num
    caught = false;
    try {
        pool.start();
    } catch (const std::logic_error &) {
        caught = true;
    }
    assert(caught);

    caught = false;
    try {
        pool.set_thread_num(3);
    } catch (const std::logic_error &) {
        caught = true;
    }
    assert(caught);

    pool.stop();

    // 停止后调用 start
    caught = false;
    try {
        pool.start();
    } catch (const std::logic_error &) {
        caught = true;
    }
    assert(caught);

    caught = false;
    try {
        pool.set_thread_num(3);
    } catch (const std::logic_error &) {
        caught = true;
    }
    assert(caught);

    caught = false;
    try {
        pool.get_next_loop();
    } catch (const std::logic_error &) {
        caught = true;
    }
    assert(caught);

    caught = false;
    try {
        pool.get_all_loops();
    } catch (const std::logic_error &) {
        caught = true;
    }
    assert(caught);

    std::cout << "Pass illegal\n";
}

// 线程归属
void test_thread_affinity() {
    EventLoop base_loop;
    EventLoopThreadPool pool(base_loop);

    pool.set_thread_num(3);
    pool.start();

    auto loops = pool.get_all_loops();

    auto main_id = std::this_thread::get_id();

    std::set<std::thread::id> worker_ids;

    for (auto *loop : loops) {
        std::promise<std::thread::id> p1;
        std::promise<std::thread::id> p2;

        auto f1 = p1.get_future();
        auto f2 = p2.get_future();

        loop->queue_in_loop([&p1, loop]() {
            assert(loop->is_in_loop_thread());

            p1.set_value(std::this_thread::get_id());
        });

        loop->queue_in_loop([&p2, loop]() {
            assert(loop->is_in_loop_thread());

            p2.set_value(std::this_thread::get_id());
        });

        assert(f1.wait_for(std::chrono::seconds(2)) ==
               std::future_status::ready);

        assert(f2.wait_for(std::chrono::seconds(2)) ==
               std::future_status::ready);

        auto id1 = f1.get();
        auto id2 = f2.get();

        // 同一个 EventLoop 的任务由同一个线程执行
        assert(id1 == id2);

        // 不是 Main Thread
        assert(id1 != main_id);

        worker_ids.insert(id1);

        std::cout << "Worker thread ID: " << id1 << '\n';
    }

    // 三个不同的工作线程
    assert(worker_ids.size() == 3);

    pool.stop();

    std::cout << "PASS: thread_affinity\n";
}

// 不同 EventLoop 的并发执行
void test_parallel_execution() {
    EventLoop base_loop;

    std::promise<void> a_started; // 通知主线程任务 A 已经开始
    std::promise<void> release_a; // 主线程通知任务 A 可以结束等待
    std::promise<void> b_done;    // 通知主线程任务 B 已经完成

    auto a_started_future = a_started.get_future();
    auto release_future = release_a.get_future();
    auto b_done_future = b_done.get_future();

    EventLoopThreadPool pool(base_loop);

    pool.set_thread_num(2);
    pool.start();

    auto loops = pool.get_all_loops();

    EventLoop *loop0 = loops[0];
    EventLoop *loop1 = loops[1];

    // 1. 向 Loop 0 提交任务 A
    loop0->queue_in_loop([&]() {
        std::cout << "Task A started\n";

        a_started.set_value();

        // 阻塞当前 I/O 线程，一直等到 关联的 promise 被 set_value()为止
        release_future.wait();

        std::cout << "Task A finished\n";
    });

    // 2. 等待任务 A 开始
    assert(a_started_future.wait_for(std::chrono::seconds(2)) ==
           std::future_status::ready);

    // 3. 向 Loop 1 提交任务 B
    loop1->queue_in_loop([&]() {
        std::cout << "Task B finished\n";

        b_done.set_value();
    });

    // 4. 检查任务 B 是否能够完成
    auto status = b_done_future.wait_for(std::chrono::seconds(2));

    // 5. 解除任务 A 的阻塞
    release_a.set_value();

    pool.stop();

    // 6. 验证任务 B 在任务 A 解除阻塞前已完成
    assert(status == std::future_status::ready);

    std::cout << "PASS: parallel_execution\n";
}

void test_wrong_thread() {
    // 1. 创建 base_loop 和 pool
    EventLoop base_loop;
    EventLoopThreadPool pool(base_loop);

    // 2. 配置并启动一个 I/O Thread
    pool.set_thread_num(1);
    pool.start();

    // 3. 创建 std::promise<bool> 和 future
    std::promise<bool> caught;

    auto fu = caught.get_future();

    // 4. 向子 EventLoop 提交任务
    auto loop = pool.get_all_loops()[0];

    loop->queue_in_loop([&pool, &caught]() {
        try {
            pool.get_next_loop();

            // 没有抛出异常，说明测试失败
            caught.set_value(false);

        } catch (const std::logic_error &) {
            caught.set_value(true);
        }
    });

    // 6. 捕获 assert_in_loop_thread() 抛出的异常
    //    通过 promise 通知主线程是否成功捕获

    // 7. 主线程通过 future 获取结果
    auto result = fu.get();

    // 8. 检查结果并停止线程池
    assert(result);

    pool.stop();

    std::cout << "Pass wrong thread\n";
}

std::size_t count_open_fds() {
    std::size_t count = 0;

    for (const auto &entry :
         std::filesystem::directory_iterator("/proc/self/fd")) {
        (void)entry;
        ++count;
    }

    return count;
}

// 线程池资源回收
void test_pool_cleanup() {
    EventLoop base_loop;

    auto fd_before = count_open_fds();

    for (int i = 0; i < 100; ++i) {
        EventLoopThreadPool pool(base_loop);

        pool.set_thread_num(4);
        pool.start();

        // 不主动调用 stop()
        // 验证析构函数能否自动释放资源
    }

    auto fd_after = count_open_fds();

    std::cout << "FD before: " << fd_before << '\n';
    std::cout << "FD after : " << fd_after << '\n';

    assert(fd_before == fd_after);

    std::cout << "PASS: pool_cleanup\n";
}

int main() {
    test_zero_threads();
    test_multiple_threads();
    test_round_robin();
    test_pool_lifecycle();
    test_illegal();
    test_thread_affinity();
    test_parallel_execution();
    test_wrong_thread();
    test_pool_cleanup();
}