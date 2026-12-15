#include <atomic>
#include <cassert>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "sharded_kv_store.h"

void test_basic_operations() {
    ShardedKVStore store(16);

    assert(store.size() == 0);
    assert(store.shard_count() == 16);

    store.set("name", "Alice");

    auto result = store.get("name");

    assert(result.has_value());
    assert(result.value() == "Alice");
    assert(store.size() == 1);

    store.set("name", "Bob");

    assert(store.get("name").value() == "Bob");
    assert(store.size() == 1);

    bool deleted = store.del("name");

    assert(deleted);
    assert(!store.get("name").has_value());
    assert(store.size() == 0);

    std::cout << "[basic operations] PASS\n";
}

void test_concurrent_insert() {
    constexpr int THREAD_NUM = 8;
    constexpr int KEY_NUM = 10000;

    ShardedKVStore store(16);

    std::vector<std::thread> threads;

    auto worker = [&](int id) {
        for (int i = 0; i < KEY_NUM; ++i) {
            std::string key =
                "key_" + std::to_string(id) + "_" + std::to_string(i);

            store.set(key, "value");
        }
    };

    for (int i = 0; i < THREAD_NUM; ++i) {
        threads.emplace_back(worker, i);
    }

    for (auto& thread : threads) {
        thread.join();
    }

    assert(store.size() == THREAD_NUM * KEY_NUM);

    for (int t = 0; t < THREAD_NUM; ++t) {
        for (int i = 0; i < KEY_NUM; ++i) {
            std::string key =
                "key_" + std::to_string(t) + "_" + std::to_string(i);

            assert(store.get(key).value() == "value");
        }
    }

    std::cout << "[concurrent insert] PASS\n";
}

// 同一个 key 的并发写入
void test_concurrent_same_key() {
    constexpr int THREAD_NUM = 8;
    constexpr int LOOP_NUM = 10000;

    ShardedKVStore store(16);

    std::vector<std::thread> threads;

    auto worker = [&](int id) {
        std::string value(128, 'a' + id);

        for (int i = 0; i < LOOP_NUM; ++i) {
            store.set("shared_key", value);

            auto res = store.get("shared_key");

            assert(res.has_value());
            assert(res->size() == 128);

            // 检查读取到的字符串是否完整
            char ch = res->front();

            assert(ch >= 'a' && ch < 'a' + THREAD_NUM);

            for (char c : *res) {
                assert(c == ch);
            }
        }
    };

    for (int i = 0; i < THREAD_NUM; ++i) {
        threads.emplace_back(worker, i);
    }

    for (auto& thread : threads) {
        thread.join();
    }

    assert(store.size() == 1);

    std::cout << "[concurrent same key] PASS\n";
}

// 并发 SET、GET、DEL
void test_concurrent_set_get_del() {
    constexpr int THREAD_NUM = 8;
    constexpr int LOOP_NUM = 10000;

    ShardedKVStore store;
    std::vector<std::thread> threads;

    auto worker = [&](int id) {
        std::string key = "key_" + std::to_string(id);
        std::string value(128, 'a' + id);

        for (int i = 0; i < LOOP_NUM; ++i) {
            // 1：SET
            store.set(key, value);

            // 2：GET，并验证 value 正确
            auto res = store.get(key);
            assert(res.has_value());
            assert(res.value() == value);

            // 3：DEL，并验证删除成功
            bool deleted = store.del(key);
            assert(deleted);

            // 4：GET，并验证 key 不存在
            res = store.get(key);
            assert(!res.has_value());
        }
    };

    for (int i = 0; i < THREAD_NUM; ++i) {
        threads.emplace_back(worker, i);
    }

    for (auto& thread : threads) {
        thread.join();
    }

    assert(store.size() == 0);

    std::cout << "[concurrent set/get/del] PASS\n";
}

// 并发 size()
void test_concurrent_size() {
    constexpr int THREAD_NUM = 8;
    constexpr int LOOP_NUM = 10000;

    ShardedKVStore store(16);

    std::atomic<bool> finished{false};

    std::vector<std::thread> threads;

    // 专门执行 size() 的线程
    std::thread reader([&]() {
        while (!finished.load()) {
            std::size_t count = store.size();

            assert(count <= THREAD_NUM);

            std::this_thread::yield();
        }
    });

    // 每个线程只操作自己独立的 key
    auto worker = [&](int id) {
        std::string key = "key_" + std::to_string(id);

        for (int i = 0; i < LOOP_NUM; ++i) {
            store.set(key, "value");

            assert(store.get(key).has_value());

            bool deleted = store.del(key);

            assert(deleted);
        }
    };

    for (int i = 0; i < THREAD_NUM; ++i) {
        threads.emplace_back(worker, i);
    }

    for (auto& thread : threads) {
        thread.join();
    }

    finished.store(true);

    reader.join();

    assert(store.size() == 0);

    std::cout << "[concurrent size] PASS\n";
}
int main() {
    test_basic_operations();
    test_concurrent_insert();
    test_concurrent_same_key();
    test_concurrent_set_get_del();
    test_concurrent_size();

    return 0;
}