#ifndef BUFFER_H
#define BUFFER_H

#include <cstddef>
#include <optional>
#include <string>

class Buffer {
public:
    Buffer() = default;

    void append(const char* data, std::size_t len);

    std::size_t readable_bytes() const;

    bool empty() const;

    const char* peek() const;

    void retrieve(std::size_t len);

    void retrieve_all();

    bool has_line() const;

    std::optional<std::string> retrieve_line();

    // 不使用substr构造子串，使用string_view
    std::optional<std::string_view> peek_line() const;

private:
    std::string buffer_;

    // 不再每消费一段数据就删除对应的字符串内容，而是维护一个读索引
    std::size_t reader_index_ = 0;
};

#endif