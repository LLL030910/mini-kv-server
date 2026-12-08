#include "event_loop.h"
#include <cassert>
#include <iostream>
#include <thread>

// 同线程唤醒
void test_wakeup_basic() {
    EventLoop loop;
    assert(loop.channel_count() == 0);
    int n = loop.loop_once(0);
    assert(n == 0);

    loop.wakeup();
    n = loop.loop_once(0);
    assert(n == 1);

    n = loop.loop_once(0);
    assert(n == 0);

    std::cout << "Pass wakeup basic\n";
}

// 多次唤醒合并
void test_wakeup_accumulate() {
    EventLoop loop;
    assert(loop.channel_count() == 0);
    assert(loop.loop_once(0) == 0);

    for (int i = 0; i < 100; ++i) {
        loop.wakeup();
    }

    assert(loop.loop_once(1000) == 1);
    assert(loop.loop_once(0) == 0);

    std::cout << "Pass wakeup accumulate\n";
}

// 跨线程唤醒
void test_cross_thread_wakeup() {
    EventLoop loop;
    assert(loop.channel_count() == 0);
    assert(loop.loop_once(0) == 0);

    std::thread worker([&loop]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        loop.wakeup();
    });

    assert(loop.loop_once(-1) == 1);

    worker.join();
    assert(loop.loop_once(0) == 0);

    std::cout << "Pass cross thread wakeup\n";
}

// 线程归属判断
void test_loop_thread_identity() {
    EventLoop loop;
    assert(loop.is_in_loop_thread());
    std::thread worker([&loop]() { assert(!loop.is_in_loop_thread()); });

    worker.join();

    std::cout << "Pass loop thread identity\n";
}

// 跨线程退出
void test_cross_thread_quit() {
    EventLoop loop;

    std::thread worker([&loop]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        loop.quit();
        std::cout << "[worker] quit" << std::endl;
    });

    loop.loop();

    worker.join();

    std::cout << "Pass cross thread quit\n";
}

// 提前退出请求
void test_quit_before_loop() {
    EventLoop loop;

    std::thread worker([&loop]() { loop.quit(); });
    worker.join();

    loop.loop();

    std::cout << "Pass quit before loop\n";
}

// 跨线程退出后重新启动
void test_loop_restart() {
    EventLoop loop;
    std::cout << "[main] round 1 start\n";
    std::thread worker1([&loop]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        loop.quit();
    });

    loop.loop();
    std::cout << "[main] round 1 exited\n";

    worker1.join();

    std::cout << "[main] round 2 start\n";
    std::thread worker2([&loop]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        loop.quit();
    });

    loop.loop();
    std::cout << "[main] round 2 exited\n";

    worker2.join();

    std::cout << "Pass loop restart\n";
}
int main() {
    test_wakeup_basic();
    test_wakeup_accumulate();
    test_cross_thread_wakeup();
    test_loop_thread_identity();
    test_cross_thread_quit();
    test_quit_before_loop();
    test_loop_restart();
}