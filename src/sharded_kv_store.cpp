#include "sharded_kv_store.h"

#include <functional>
#include <stdexcept>

ShardedKVStore::ShardedKVStore(std::size_t shard_count) {
    if (shard_count == 0) {
        throw std::invalid_argument("shard_count must be greater than zero");
    }

    // 1：提前 reserve 空间
    shards_.reserve(shard_count);
    // 创建 shard_count 个 Shard
    for (std::size_t i = 0; i < shard_count; i++) {
        shards_.push_back(std::make_unique<Shard>());
    }
}

std::size_t ShardedKVStore::shard_index(const std::string& key) const {
    // 2：计算 hash(key) % shards_.size()
    return std::hash<std::string>{}(key) % shards_.size();
}

ShardedKVStore::Shard& ShardedKVStore::get_shard(const std::string& key) {
    // 3：根据 shard_index 获取对应 Shard
    return *shards_[shard_index(key)];
}

const ShardedKVStore::Shard& ShardedKVStore::get_shard(
    const std::string& key) const {
    // 4：const 版本
    return *shards_[shard_index(key)];
}

void ShardedKVStore::set(const std::string& key, const std::string& value) {
    // 5：获取对应 Shard
    Shard& shard = get_shard(key);
    // 获取该 Shard 的 mutex
    std::lock_guard<std::mutex> lock(shard.mutex);
    // 插入或者更新数据
    shard.data.insert_or_assign(key, value);
}

std::optional<std::string> ShardedKVStore::get(const std::string& key) const {
    // 6：获取对应 Shard
    const Shard& shard = get_shard(key);

    // 获取该 Shard 的 mutex
    std::lock_guard<std::mutex> lock(shard.mutex);

    // 查找并返回数据
    auto it = shard.data.find(key);
    if (it == shard.data.end()) {
        return std::nullopt;
    }
    return it->second;
}

bool ShardedKVStore::del(const std::string& key) {
    // 7：获取对应 Shard
    Shard& shard = get_shard(key);

    // 加锁并删除
    std::lock_guard<std::mutex> lock(shard.mutex);

    return shard.data.erase(key) != 0;
}

std::size_t ShardedKVStore::size() const {
    std::size_t total_size = 0;

    std::vector<std::unique_lock<std::mutex>> locks;

    locks.reserve(shards_.size());

    // 8：按照固定顺序获取所有 Shard 的锁
    for (auto& shard : shards_) {
        locks.emplace_back(shard->mutex);
    }
    // 保持所有锁，统计总元素数量
    for (auto& shard : shards_) {
        total_size += shard->data.size();
    }
    return total_size;
}

std::size_t ShardedKVStore::shard_count() const noexcept {
    return shards_.size();
}