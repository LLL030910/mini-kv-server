#include "event_loop_thread.h"

#include <cassert>
#include <future>
#include <iostream>

void test_start_loop() {
    EventLoopThread loop_thread;

    EventLoop *loop = loop_thread.start_loop();

    assert(loop != nullptr);

    assert(!loop->is_in_loop_thread());

    loop_thread.stop();

    std::cout << "PASS start loop\n";
}

// 重复启动
void test_repeated_start() {
    EventLoopThread loop_thread;
    loop_thread.start_loop();

    bool caught = false;

    try {
        loop_thread.start_loop();
    } catch (const std::logic_error &) {
        caught = true;
    }

    assert(caught);

    loop_thread.stop();

    std::cout << "PASS repeated start\n";
}

// 重复停止
void test_repeated_stop() {
    EventLoopThread loop_thread;

    loop_thread.start_loop();

    loop_thread.stop();
    loop_thread.stop();
    loop_thread.stop();

    std::cout << "PASS repeated stop\n";
}

// 自动析构
void test_auto_stop() {
    {
        EventLoopThread loop_thread;
        loop_thread.start_loop();
    }

    std::cout << "PASS auto stop\n";
}

// 未启动直接析构
void test_not_started() {
    {
        EventLoopThread loop_thread;
    }

    std::cout << "PASS not started\n";
}

void test_cross_thread_task() {
    EventLoopThread loop_thread;

    EventLoop *loop = loop_thread.start_loop();

    std::promise<std::thread::id> promise;

    auto future = promise.get_future();

    // 1：使用 queue_in_loop() 提交任务
    loop->queue_in_loop([&]() {
        assert(loop->is_in_loop_thread());
        promise.set_value(std::this_thread::get_id());
    });

    // 2：在任务中断言
    // loop->is_in_loop_thread() == true

    // 3：使用 promise.set_value()
    // 返回执行任务的线程 ID

    // 4：通过 future.get()
    auto id = future.get();

    // 5：断言子线程 ID 不等于主线程 ID
    assert(id != std::this_thread::get_id());

    // 6：停止线程
    loop_thread.stop();

    std::cout << "PASS cross thread task\n";
}

void test_multiple_loops() {
    EventLoopThread thread1;
    EventLoopThread thread2;

    EventLoop *loop1 = thread1.start_loop();
    EventLoop *loop2 = thread2.start_loop();

    // 1：断言两个 EventLoop 指针不相等
    assert(loop1 != loop2);

    // 2：创建两组 promise 和 future
    std::promise<std::thread::id> promise1;
    std::promise<std::thread::id> promise2;

    auto future1 = promise1.get_future();
    auto future2 = promise2.get_future();

    // 3：分别向两个 EventLoop 投递任务
    loop1->queue_in_loop([&]() {
        assert(loop1->is_in_loop_thread());
        // 4：获取两个任务执行时的线程 ID
        promise1.set_value(std::this_thread::get_id());
    });
    loop2->queue_in_loop([&]() {
        assert(loop2->is_in_loop_thread());
        // 4：获取两个任务执行时的线程 ID
        promise2.set_value(std::this_thread::get_id());
    });

    // 5：断言两个线程 ID 不相等
    auto id1 = future1.get();
    auto id2 = future2.get();
    assert(id1 != id2);

    // 6：断言两个线程 ID 都不等于主线程 ID
    assert(id1 != std::this_thread::get_id());
    assert(id2 != std::this_thread::get_id());

    // 7：停止两个线程
    thread1.stop();
    thread2.stop();

    std::cout << "PASS multiple loops\n";
}

// 错误线程访问检查
void test_wrong_thread_access() {
    EventLoopThread loop_thread;
    EventLoop *loop = loop_thread.start_loop();

    // 1：尝试在主线程调用 loop->channel_count()
    bool caught = false;

    try {
        loop->channel_count();
    } catch (const std::logic_error &) {
        caught = true;
    }

    assert(caught);

    std::promise<size_t> promise;
    auto future = promise.get_future();

    // 4：通过 queue_in_loop() 提交任务
    loop->queue_in_loop(
        [&loop, &promise]() { promise.set_value(loop->channel_count()); });
    // 在所属线程中调用 channel_count()
    // 使用 promise/future 返回结果

    // 5：断言 channel_count() == 0
    auto result = future.get();
    assert(result == 0);

    // 6：停止线程
    loop_thread.stop();

    std::cout << "PASS wrong thread access\n";
}

void test_multiple_producers() {
    EventLoopThread loop_thread;
    EventLoop *loop = loop_thread.start_loop();

    constexpr int producer_count = 4;
    constexpr int tasks_per_producer = 1000;
    constexpr int total_tasks = producer_count * tasks_per_producer;

    int counter = 0;

    std::promise<int> promise;
    auto future = promise.get_future();

    std::vector<std::thread> producers;

    // 1：创建 4 个生产者线程
    producers.reserve(producer_count);
    for (int i = 0; i < producer_count; ++i) {
        producers.emplace_back([&]() {
            for (int j = 0; j < tasks_per_producer; ++j) {
                loop->queue_in_loop([&]() {
                    ++counter;

                    if (counter == total_tasks) {
                        promise.set_value(counter);
                    }
                });
            }
        });
    }

    // 2：每个线程提交 1000 个任务
    // 每个任务执行 counter++
    // 当 counter == total_tasks 时
    // 调用 promise.set_value(counter)

    // 3：join 所有生产者线程
    for (auto &producer : producers) {
        producer.join();
    }

    // 4：使用 future.get() 获取最终结果
    auto result = future.get();

    // 5：断言结果为 4000
    assert(result == 4000);

    // 6：停止 I/O 线程
    loop_thread.stop();

    std::cout << "PASS multiple producers\n";
}

// 禁止子线程停止自己
void test_self_stop() {
    EventLoopThread loop_thread;
    EventLoop *loop = loop_thread.start_loop();

    std::promise<bool> promise;
    auto future = promise.get_future();

    // 1：向 EventLoop 投递任务
    loop->queue_in_loop([&]() {
        bool caught = false;
        try {
            loop_thread.stop();
        } catch (const std::logic_error &) {
            caught = true;
        }
        promise.set_value(caught);
    });

    // 2：在任务内部调用 loop_thread.stop()

    // 3：在任务内部捕获 std::logic_error

    // 4：通过 promise 返回是否捕获异常

    // 5：主线程获取结果并断言为 true
    auto result = future.get();
    assert(result);

    // 6：主线程正常调用 stop()
    loop_thread.stop();

    std::cout << "PASS self stop\n";
}
int main() {
    test_start_loop();
    test_repeated_start();
    test_repeated_stop();
    test_auto_stop();
    test_not_started();
    test_cross_thread_task();
    test_multiple_loops();
    test_wrong_thread_access();
    test_multiple_producers();
    test_self_stop();
}