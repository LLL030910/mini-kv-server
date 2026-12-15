#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <optional>
#include <random>
#include <shared_mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "sharded_kv_store.h"

constexpr int KEY_NUM = 10000;
constexpr int OPS_PER_THREAD = 200000;

using Clock = std::chrono::steady_clock;

class MutexKVStore {
public:
    void set(const std::string& key, const std::string& value) {
        // 1：获取普通互斥锁
        std::lock_guard<std::mutex> lock(mutex_);

        data_.insert_or_assign(key, value);
    }

    std::optional<std::string> get(const std::string& key) const {
        // 2：获取普通互斥锁
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = data_.find(key);

        if (it == data_.end()) {
            return std::nullopt;
        }

        return it->second;
    }

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::string, std::string> data_;
};

class SharedMutexKVStore {
public:
    void set(const std::string& key, const std::string& value) {
        // 3：获取独占锁
        std::unique_lock<std::shared_mutex> lock(mutex_);

        data_.insert_or_assign(key, value);
    }

    std::optional<std::string> get(const std::string& key) const {
        // 4：获取共享锁
        std::shared_lock<std::shared_mutex> lock(mutex_);

        auto it = data_.find(key);

        if (it == data_.end()) {
            return std::nullopt;
        }

        return it->second;
    }

private:
    mutable std::shared_mutex mutex_;
    std::unordered_map<std::string, std::string> data_;
};

struct Operation {
    int key_index;
    bool is_read;
};

using Workload = std::vector<std::vector<Operation>>;

Workload generate_workload(int thread_num, int read_ratio, int hot_ratio = 0) {
    Workload workload(thread_num);

    for (int t = 0; t < thread_num; ++t) {
        std::mt19937 rng(42 + t);

        std::uniform_int_distribution<int> key_dist(0, KEY_NUM - 1);

        std::uniform_int_distribution<int> cold_key_dist(1, KEY_NUM - 1);

        std::uniform_int_distribution<int> op_dist(0, 99);

        workload[t].reserve(OPS_PER_THREAD);

        for (int i = 0; i < OPS_PER_THREAD; ++i) {
            Operation op;

            // 1：hot_ratio == 0：
            // 所有 key 均匀随机访问
            if (hot_ratio == 0) {
                op.key_index = key_dist(rng);
            } else if (hot_ratio > 0) {
                // 2：hot_ratio > 0：
                // 以 hot_ratio%的概率访问 key_0
                // 否则从其他 key 中均匀随机选择
                if (op_dist(rng) < hot_ratio) {
                    op.key_index = 0;
                } else {
                    op.key_index = cold_key_dist(rng);
                }
            }

            // 3：根据 read_ratio 决定 GET 或 SET
            op.is_read = op_dist(rng) < read_ratio;

            workload[t].push_back(op);
        }
    }

    return workload;
}

template <typename Store>
double benchmark(Store& store, const Workload& workload,
                 const std::vector<std::string>& keys) {
    const std::string initial_value(64, 'a');
    const std::string updated_value(64, 'b');

    // 提前初始化所有 key
    for (const auto& key : keys) {
        store.set(key, initial_value);
    }

    int thread_num = static_cast<int>(workload.size());

    std::atomic<int> ready{0};
    std::atomic<int> finished{0};
    std::atomic<bool> start{false};

    std::vector<std::thread> threads;
    threads.reserve(thread_num);

    auto worker = [&](int thread_id) {
        ready.fetch_add(1);

        // 等待主线程统一开始
        while (!start.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }

        for (const auto& op : workload[thread_id]) {
            const auto& key = keys[op.key_index];

            if (op.is_read) {
                // 6：执行 GET
                auto res = store.get(key);

                // 验证返回值存在
                assert(res.has_value());
            } else {
                // 7：执行 SET
                // 使用 updated_value
                store.set(key, updated_value);
            }
        }

        finished.fetch_add(1);
    };

    for (int i = 0; i < thread_num; ++i) {
        threads.emplace_back(worker, i);
    }

    // 等待所有线程创建完成
    while (ready.load() != thread_num) {
        std::this_thread::yield();
    }

    auto begin = Clock::now();

    start.store(true, std::memory_order_release);

    // 等待所有线程完成任务
    while (finished.load() != thread_num) {
        std::this_thread::yield();
    }

    auto end = Clock::now();

    for (auto& thread : threads) {
        thread.join();
    }

    return std::chrono::duration<double>(end - begin).count();
}

int main() {
    std::vector<std::string> keys;

    keys.reserve(KEY_NUM);

    for (int i = 0; i < KEY_NUM; ++i) {
        keys.push_back("key_" + std::to_string(i));
    }

    std::cout << std::fixed << std::setprecision(2);

    for (int hot_ratio : {0, 80, 100}) {
        for (int read_ratio : {95, 50}) {
            std::cout << "\n=== Hot: " << hot_ratio << "%, Read: " << read_ratio
                      << "%, Write: " << 100 - read_ratio << "% ===\n";

            for (int n : {1, 4, 8, 16}) {
                auto workload = generate_workload(n, read_ratio, hot_ratio);
                double total_ops = static_cast<double>(n) * OPS_PER_THREAD;

                std::cout << "\nThreads: " << n << "\n";

                // 4：测试全局 Mutex
                MutexKVStore mutex_store;
                double mutex_sec =
                    benchmark<MutexKVStore>(mutex_store, workload, keys);
                double mutex_throughput = total_ops / mutex_sec;

                // 5：测试全局 SharedMutex
                SharedMutexKVStore shared_store;
                double shared_sec =
                    benchmark<SharedMutexKVStore>(shared_store, workload, keys);
                double shared_throughput = total_ops / shared_sec;

                std::cout << "Threads: " << n
                          << ", Mutex: " << mutex_throughput / 1e6 << " Mops/s"
                          << ", SharedMutex: " << shared_throughput / 1e6
                          << " Mops/s" << std::endl;

                for (int shard_count : {16, 64}) {
                    // 6：测试指定分片数量的 ShardedKVStore
                    ShardedKVStore sharded_store(shard_count);

                    double sharded_sec = benchmark<ShardedKVStore>(
                        sharded_store, workload, keys);
                    double sharded_throughput = total_ops / sharded_sec;

                    double speedup = sharded_throughput / mutex_throughput;

                    // 输出吞吐量和加速比
                    std::cout << "shard count: " << shard_count
                              << ", Sharded: " << sharded_throughput / 1e6
                              << " Mops/s"
                              << ", Speedup: " << speedup << "x\n";
                }
            }
        }
    }

    return 0;
}
