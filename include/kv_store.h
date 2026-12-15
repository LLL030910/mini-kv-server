#ifndef KV_STORE_H
#define KV_STORE_H

#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <unordered_map>

#include "sharded_kv_store.h"

class KVStore {
public:
    explicit KVStore(std::size_t shard_count = 64);

    // 插入或更新键值对
    void set(const std::string& key, const std::string& value);

    // 根据 key 获取 value
    std::optional<std::string> get(const std::string& key) const;

    // 删除键值对
    bool del(const std::string& key);

    // 获取当前键值对数量
    std::size_t size() const;

private:
    // mutable std::mutex mutex_;  // 这个成员在 const 成员函数中也可以被修改
    // mutable std::shared_mutex mutex_;

    // key、value
    // std::unordered_map<std::string, std::string> data_;

    // 使用分片锁
    ShardedKVStore store_;
};

#endif