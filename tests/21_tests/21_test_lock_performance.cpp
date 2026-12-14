#include <atomic>
#include <cassert>
#include <chrono>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

constexpr int LOOP_NUM = 1000000;

using Clock = std::chrono::steady_clock;

template <typename Worker>
double benchmark(int thread_num, Worker worker) {
    std::vector<std::thread> threads;
    threads.reserve(thread_num);

    auto start = Clock::now();
    int* point;

    for (int i = 0; i < thread_num; ++i) {
        threads.emplace_back(worker);
    }

    for (auto& thread : threads) {
        thread.join();
    }

    auto end = Clock::now();

    return std::chrono::duration<double, std::milli>(end - start).count();
}

double test_mutex(int thread_num) {
    int count = 0;
    std::mutex mutex;

    auto worker = [&]() {
        for (int i = 0; i < LOOP_NUM; ++i) {
            // 1：加锁并自增
            std::lock_guard<std::mutex> lock(mutex);
            count++;
        }
    };

    double ms = benchmark(thread_num, worker);

    assert(count == thread_num * LOOP_NUM);

    return ms;
}

double test_atomic(int thread_num) {
    std::atomic<int> count{0};

    auto worker = [&]() {
        for (int i = 0; i < LOOP_NUM; ++i) {
            // 2：使用 fetch_add 默认使用 std::memory_order_seq_cst
            count.fetch_add(1);
        }
    };

    double ms = benchmark(thread_num, worker);

    assert(count.load() == thread_num * LOOP_NUM);

    return ms;
}

double test_atomic_relaxed(int thread_num) {
    std::atomic<int> count{0};

    auto worker = [&]() {
        for (int i = 0; i < LOOP_NUM; ++i) {
            // 3：使用 relaxed 内存序
            count.fetch_add(1, std::memory_order_relaxed);
        }
    };

    double ms = benchmark(thread_num, worker);

    assert(count.load() == thread_num * LOOP_NUM);

    return ms;
}

double test_local_batch(int thread_num) {
    int count = 0;
    std::mutex mutex;

    auto worker = [&]() {
        int local_count = 0;

        for (int i = 0; i < LOOP_NUM; ++i) {
            // 4：局部变量自增
            local_count++;
        }
        // 5：加锁并合并局部结果
        std::lock_guard<std::mutex> lock(mutex);
        count += local_count;
    };

    double ms = benchmark(thread_num, worker);

    assert(count == thread_num * LOOP_NUM);

    return ms;
}

void print_result(const std::string& name, int thread_num, double ms) {
    double total_ops = static_cast<double>(thread_num) * LOOP_NUM;

    double throughput = total_ops / (ms / 1000.0);

    // Mops/s = Million Operations Per Second
    std::cout << name << ": " << ms << " ms"
              << ", " << throughput / 1000000.0 << " Mops/s\n";
}

int main() {
    for (int n : {1, 2, 4, 8}) {
        std::cout << "\n=== Threads: " << n << " ===\n";

        print_result("Mutex", n, test_mutex(n));

        print_result("Atomic", n, test_atomic(n));

        print_result("Atomic Relaxed", n, test_atomic_relaxed(n));

        print_result("Local Batch", n, test_local_batch(n));
    }

    return 0;
}