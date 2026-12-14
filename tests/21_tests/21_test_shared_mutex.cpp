#include <atomic>
#include <cassert>
#include <chrono>
#include <future>
#include <iostream>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

void test_concurrent_read() {
    std::shared_mutex mutex;

    std::promise<void> reader_a_ready;
    auto reader_a_future = reader_a_ready.get_future();

    std::promise<void> reader_b_ready;
    auto reader_b_future = reader_b_ready.get_future();

    std::promise<void> release_readers;
    auto release_future = release_readers.get_future().share();

    auto reader = [&](std::promise<void>& ready) {
        // 1：获取共享锁
        std::shared_lock<std::shared_mutex> lock(mutex);

        ready.set_value();

        // 保持共享锁，直到主线程通知释放
        release_future.wait();
    };

    std::thread t1(reader, std::ref(reader_a_ready));
    std::thread t2(reader, std::ref(reader_b_ready));

    bool a_ready = reader_a_future.wait_for(2s) == std::future_status::ready;

    bool b_ready = reader_b_future.wait_for(2s) == std::future_status::ready;

    release_readers.set_value();

    t1.join();
    t2.join();

    assert(a_ready && b_ready);

    std::cout << "[concurrent read] PASS\n";
}

// 验证读锁与写锁互斥: 当主线程持有共享锁时，子线程不能获取独占锁。
void test_read_blocks_write() {
    std::shared_mutex mutex;

    std::atomic<bool> writer_acquired{false};
    std::promise<void> writer_attempted;
    auto attempted_future = writer_attempted.get_future();

    // 2：主线程获取共享锁
    // 要求使用可以手动 unlock 的 RAII 对象
    // 对象名称为 read_lock
    std::shared_lock<std::shared_mutex> read_lock(mutex);

    std::thread writer([&]() {
        // 3：调用 mutex.try_lock()
        // 如果成功，释放锁
        // 将尝试结果保存为 acquired
        bool acquired = mutex.try_lock();
        if (acquired) mutex.unlock();

        assert(!acquired);

        writer_attempted.set_value();

        // 4：阻塞获取独占锁
        std::unique_lock<std::shared_mutex> lock(mutex);

        writer_acquired.store(true);
    });

    attempted_future.wait();

    assert(!writer_acquired.load());

    // 5：主线程主动释放共享锁
    read_lock.unlock();

    writer.join();

    assert(writer_acquired.load());

    std::cout << "[read blocks write] PASS\n";
}

// 验证写锁会阻止读操作和其他写操作
void test_write_blocks_read_and_write() {
    std::shared_mutex mutex;

    // 6：主线程获取独占锁
    // 对象名称为 write_lock
    std::unique_lock<std::shared_mutex> write_lock(mutex);

    std::atomic<bool> reader_acquired{false};
    std::atomic<bool> writer_acquired{false};

    std::promise<void> reader_attempted;
    std::promise<void> writer_attempted;

    auto reader_future = reader_attempted.get_future();

    auto writer_future = writer_attempted.get_future();

    std::thread reader([&]() {
        // 7：尝试获取共享锁
        // 如果成功，释放共享锁
        // 将尝试结果保存为 acquired
        bool acquired = mutex.try_lock_shared();
        if (acquired) mutex.unlock_shared();

        assert(!acquired);

        reader_attempted.set_value();

        // 8：阻塞获取共享锁
        std::shared_lock<std::shared_mutex> lock(mutex);

        reader_acquired.store(true);
    });

    std::thread writer([&]() {
        // 9：尝试获取独占锁
        // 如果成功，释放独占锁
        // 将尝试结果保存为 acquired
        bool acquired = mutex.try_lock();
        if (acquired) mutex.unlock();

        assert(!acquired);

        writer_attempted.set_value();

        // 10：阻塞获取独占锁
        std::unique_lock<std::shared_mutex> lock(mutex);

        writer_acquired.store(true);
    });

    reader_future.wait();
    writer_future.wait();

    assert(!reader_acquired.load());
    assert(!writer_acquired.load());

    // 11：主线程释放独占锁
    write_lock.unlock();

    reader.join();
    writer.join();

    assert(reader_acquired.load());
    assert(writer_acquired.load());

    std::cout << "[write blocks read and write] PASS\n";
}

int main() {
    test_concurrent_read();
    test_read_blocks_write();
    test_write_blocks_read_and_write();
}