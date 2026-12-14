#include <atomic>
#include <cassert>
#include <iostream>
#include <mutex>
#include <thread>
#include <vector>

void test_atomic_load_store() {
    std::atomic<int> count{0};
    std::atomic<int> ready{0};

    auto worker = [&]() {
        int temp = count.load();

        // 通知另一个线程：自己已经完成读取
        ready.fetch_add(1);

        // 等待两个线程都完成读取
        while (ready.load() != 2) {
            // 向调度器提示当前线程愿意让出执行机会，但不保证一定发生线程切换
            std::this_thread::yield();
        }

        // 1：对 temp 自增，并写回 count
        temp++;
        count.store(temp);
    };

    std::thread t1(worker);
    std::thread t2(worker);

    t1.join();
    t2.join();

    std::cout << "[atomic load/store] count = " << count.load() << std::endl;

    assert(count.load() == 1);
}

void test_mutex_increment() {
    constexpr int THREAD_NUM = 4;
    constexpr int LOOP_NUM = 100000;

    int count = 0;
    std::mutex mutex;

    std::vector<std::thread> threads;

    auto worker = [&]() {
        for (int i = 0; i < LOOP_NUM; ++i) {
            // 2：使用 lock_guard 保护 count++
            std::lock_guard<std::mutex> lock(mutex);
            count++;
        }
    };

    // 3：创建 THREAD_NUM 个线程
    for (int i = 0; i < THREAD_NUM; i++) {
        threads.emplace_back(worker);
    }

    // 4：等待所有线程执行完成
    for (auto &thread : threads) {
        thread.join();
    }

    std::cout << "[mutex] count = " << count << std::endl;

    assert(count == THREAD_NUM * LOOP_NUM);
}

void test_atomic_increment() {
    constexpr int THREAD_NUM = 4;
    constexpr int LOOP_NUM = 100000;

    std::atomic<int> count{0};
    std::vector<std::thread> threads;

    auto worker = [&]() {
        for (int i = 0; i < LOOP_NUM; ++i) {
            // 5：使用 fetch_add 完成原子自增
            count.fetch_add(1);
        }
    };

    // 6：创建线程
    for (int i = 0; i < THREAD_NUM; i++) {
        threads.emplace_back(worker);
    }

    // 7：等待线程执行完成
    for (auto &thread : threads) {
        thread.join();
    }

    std::cout << "[atomic fetch_add] count = " << count.load() << std::endl;

    assert(count.load() == THREAD_NUM * LOOP_NUM);
}

int main() {
    test_atomic_load_store();
    test_mutex_increment();
    test_atomic_increment();

    std::cout << "All atomic tests PASS\n";

    return 0;
}
