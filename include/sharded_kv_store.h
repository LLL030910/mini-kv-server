#ifndef SHARDED_KV_STORE_H
#define SHARDED_KV_STORE_H

#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class ShardedKVStore {
public:
    explicit ShardedKVStore(std::size_t shard_count = 16);

    void set(const std::string& key, const std::string& value);

    std::optional<std::string> get(const std::string& key) const;

    bool del(const std::string& key);

    std::size_t size() const;

    std::size_t shard_count() const noexcept;

private:
    struct Shard {
        mutable std::mutex mutex;

        std::unordered_map<std::string, std::string> data;
    };

    std::size_t shard_index(const std::string& key) const;

    Shard& get_shard(const std::string& key);

    const Shard& get_shard(const std::string& key) const;

private:
    // Shard 中包含 mutex，而 mutex 不支持拷贝与移动。
    // 直接使用 vector<Shard> 时，某些需要移动元素的操作，例如扩容，会受到限制
    // 使用 unique_ptr 后，vector 扩容时移动的是智能指针，而不是 Shard 本身
    std::vector<std::unique_ptr<Shard>> shards_;
};

#endif