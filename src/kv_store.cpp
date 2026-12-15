#include "kv_store.h"

KVStore::KVStore(std::size_t shard_count) : store_(shard_count) {}

// 插入或更新键值对
void KVStore::set(const std::string& key, const std::string& value) {
    // std::lock_guard<std::mutex> lock(mutex_);

    // data_.insert_or_assign(key, value);
    store_.set(key, value);
}

// 根据 key 获取 value
std::optional<std::string> KVStore::get(const std::string& key) const {
    // std::lock_guard<std::mutex> lock(mutex_);

    // auto it = data_.find(key);
    // if (it == data_.end()) {
    //     return std::nullopt;
    // }
    // return it->second;
    return store_.get(key);
}

// 删除键值对
bool KVStore::del(const std::string& key) {
    // std::lock_guard<std::mutex> lock(mutex_);

    // return data_.erase(key) != 0;
    return store_.del(key);
}

// 获取当前键值对数量
std::size_t KVStore::size() const {
    // std::lock_guard<std::mutex> lock(mutex_);

    // return data_.size();
    return store_.size();
}