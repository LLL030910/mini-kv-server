#include "buffer.h"

#include <iostream>
#include <stdexcept>

/**
  触发压缩需要同时满足：
- 已消费的数据至少达到 4 KB。
- 已消费的数据量不小于当前剩余的可读数据量。
 */
void Buffer::append(const char* data, std::size_t len) {
    if (reader_index_ >= 4096 && reader_index_ >= readable_bytes()) {
        buffer_.erase(0, reader_index_);

        reader_index_ = 0;
    }
    buffer_.append(data, len);
}

std::size_t Buffer::readable_bytes() const {
    return buffer_.size() - reader_index_;
}

bool Buffer::empty() const { return readable_bytes() == 0; }

const char* Buffer::peek() const { return buffer_.data() + reader_index_; }

void Buffer::retrieve(std::size_t len) {
    // 1. 判断 len 是否超过可读字节数
    if (len > readable_bytes()) {
        throw std::out_of_range("retrieve len > readable bytes");
    }
    // 2. 移动 reader_index_
    reader_index_ += len;

    // 3. 如果所有数据都已经消费 调用 retrieve_all()
    if (readable_bytes() == 0) retrieve_all();
}

void Buffer::retrieve_all() {
    buffer_.clear();
    reader_index_ = 0;
}

bool Buffer::has_line() const {
    return buffer_.find('\n', reader_index_) != std::string::npos;
}

std::optional<std::string> Buffer::retrieve_line() {
    // 1. 从 reader_index_ 开始寻找 '\n'
    std::size_t pos = buffer_.find('\n', reader_index_);

    // 2. 如果没有找到，返回 nullopt
    if (pos == std::string::npos) {
        return std::nullopt;
    }

    // 3. 计算当前完整命令的长度  (pos 是从 0 开始)
    size_t len = pos - reader_index_;

    // 4. 使用 substr 创建命令字符串
    std::string message = buffer_.substr(reader_index_, len);

    // 5. 调用 retrieve 消费命令及换行符
    retrieve(len + 1);

    // 6. 返回命令
    return message;
}

std::optional<std::string_view> Buffer::peek_line() const {
    // 1. 从 reader_index_ 开始寻找 '\n'
    std::size_t pos = buffer_.find('\n', reader_index_);

    // 2. 如果没有找到，返回 std::nullopt
    if (pos == std::string::npos) {
        return std::nullopt;
    }

    // 3. 计算完整命令的长度
    size_t len = pos - reader_index_;

    // 4. 使用 peek() 和命令长度
    //    构造 std::string_view
    std::string_view view(peek(), len);

    // 5. 返回视图，不消费数据
    return view;
}