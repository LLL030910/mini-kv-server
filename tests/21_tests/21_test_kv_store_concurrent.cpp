#include <cassert>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "kv_store.h"

void test_concurrent_set_get_del() {
    constexpr int THREAD_NUM = 8;
    constexpr int LOOP_NUM = 10000;

    KVStore store;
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

int main() {
    test_concurrent_set_get_del();

    return 0;
}