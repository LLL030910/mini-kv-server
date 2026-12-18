#include <cassert>
#include <iostream>
#include <string>

#include "buffer.h"

void test_append() {
    Buffer buffer;

    assert(buffer.empty());

    buffer.append("Hello", 5);
    buffer.append("World", 5);

    assert(buffer.readable_bytes() == 10);

    std::string result(buffer.peek(), buffer.readable_bytes());

    assert(result == "HelloWorld");

    std::cout << "test_append passed\n";
}

void test_retrieve() {
    Buffer buffer;

    assert(buffer.empty());

    buffer.append("Hello", 5);
    buffer.append("World", 5);

    assert(buffer.readable_bytes() == 10);

    buffer.retrieve(5);

    std::string result(buffer.peek(), buffer.readable_bytes());
    assert(result == "World");

    std::cout << "test_retrieve passed\n";
}

void test_retrieve_all() {
    Buffer buffer;

    assert(buffer.empty());

    buffer.append("Hello", 5);
    buffer.append("World", 5);

    assert(buffer.readable_bytes() == 10);

    buffer.retrieve_all();

    assert(buffer.readable_bytes() == 0);
    assert(buffer.empty());

    std::cout << "test_retrieve_all passed\n";
}

void test_binary_data() {
    Buffer buffer;

    assert(buffer.empty());

    buffer.append("AB\0CD", 5);

    assert(buffer.readable_bytes() == 5);

    std::string result(buffer.peek(), buffer.readable_bytes());
    assert(result == std::string("AB\0CD", 5));

    std::cout << "test_binary_data passed\n";
}

void test_invalid_retrieve() {
    Buffer buffer;

    assert(buffer.empty());

    buffer.append("Hello", 5);

    assert(buffer.readable_bytes() == 5);

    bool caught = false;
    try {
        buffer.retrieve(6);
    } catch (const std::out_of_range& e) {
        caught = true;
    }
    assert(caught);
    assert(buffer.readable_bytes() == 5);
    assert(std::string(buffer.peek(), 5) == "Hello");

    std::cout << "test_invalid_retrieve passed\n";
}

void test_retrieve_boundary() {
    Buffer buffer;
    buffer.append("Hello", 5);

    buffer.retrieve(0);
    assert(buffer.readable_bytes() == 5);

    buffer.retrieve(5);
    assert(buffer.empty());

    buffer.retrieve(0);
    assert(buffer.empty());

    std::cout << "test_retrieve_boundary passed\n";
}

void test_retrieve_line() {
    Buffer buffer;

    buffer.append("Hello\n", 6);

    assert(buffer.has_line());

    auto result = buffer.retrieve_line();

    assert(result.has_value());
    assert(result.value() == "Hello");

    assert(buffer.empty());
    assert(!buffer.has_line());

    std::cout << "test_retrieve_line passed\n";
}

void test_partial_line() {
    Buffer buffer;

    buffer.append("Hel", 3);

    assert(!buffer.has_line());

    auto result = buffer.retrieve_line();
    assert(!result.has_value());
    assert(buffer.readable_bytes() == 3);

    buffer.append("lo\n", 3);

    assert(buffer.has_line());
    result = buffer.retrieve_line();
    assert(result == "Hello");

    assert(buffer.empty());
    assert(!buffer.has_line());

    std::cout << "test_partial_line passed\n";
}

void test_multiple_lines() {
    Buffer buffer;

    buffer.append("Hello\nWorld\n", 12);

    assert(buffer.has_line());
    auto result = buffer.retrieve_line();
    assert(result.has_value());
    assert(result.value() == "Hello");

    assert(buffer.has_line());
    result = buffer.retrieve_line();
    assert(result.has_value());
    assert(result.value() == "World");

    assert(buffer.empty());
    assert(!buffer.has_line());

    std::cout << "test_multiple_lines passed\n";
}

void test_remaining_data() {
    Buffer buffer;

    buffer.append("Hello\nWor", 9);

    assert(buffer.has_line());
    auto result = buffer.retrieve_line();
    assert(result.has_value());
    assert(result.value() == "Hello");

    assert(!buffer.has_line());
    result = buffer.retrieve_line();
    assert(!result.has_value());

    assert(!buffer.empty());
    assert(!buffer.has_line());

    std::cout << "test_remaining_data passed\n";
}

void test_empty_line() {
    Buffer buffer;

    buffer.append("\n", 1);

    assert(buffer.has_line());
    auto result = buffer.retrieve_line();
    assert(result.has_value());
    assert(result.value() == "");

    assert(buffer.empty());
    assert(!buffer.has_line());

    std::cout << "test_empty_line passed\n";
}

void test_no_data() {
    Buffer buffer;

    assert(!buffer.has_line());
    auto result = buffer.retrieve_line();
    assert(!result.has_value());

    assert(buffer.empty());
    assert(!buffer.has_line());

    std::cout << "test_no_data passed\n";
}

// 全部消费后复用
void test_retrieve_all_reset() {
    Buffer buffer;

    buffer.append("PING\n", 5);

    auto line = buffer.retrieve_line();

    assert(line == "PING");
    assert(buffer.empty());
    assert(buffer.readable_bytes() == 0);

    buffer.append("Hello\n", 6);

    line = buffer.retrieve_line();

    assert(line == "Hello");
    assert(buffer.empty());

    std::cout << "test_retrieve_all_reset passed\n";
}

// 已消费的换行符
void test_consumed_newline() {
    Buffer buffer;

    buffer.append("PING\nSET name", 13);

    auto line = buffer.retrieve_line();

    assert(line == "PING");
    assert(!buffer.has_line());
    assert(buffer.readable_bytes() == 8);

    line = buffer.retrieve_line();

    assert(!line.has_value());

    buffer.append(" Alice\n", 7);

    line = buffer.retrieve_line();

    assert(line == "SET name Alice");
    assert(buffer.empty());

    std::cout << "test_consumed_newline passed\n";
}

// 触发Buffer压缩
void test_compaction() {
    Buffer buffer;

    std::string data(8192, 'A');

    buffer.append(data.data(), data.size());
    buffer.append("Hello", 5);

    buffer.retrieve(8192);

    assert(buffer.readable_bytes() == 5);
    assert(std::string(buffer.peek(), 5) == "Hello");

    // 触发压缩
    buffer.append("World\n", 6);

    assert(buffer.readable_bytes() == 11);

    auto line = buffer.retrieve_line();

    assert(line == "HelloWorld");
    assert(buffer.empty());

    std::cout << "test_compaction passed\n";
}

// 大量pipeline命令
void test_large_pipeline() {
    Buffer buffer;

    constexpr int count = 100000;

    std::string requests;

    requests.reserve(count * 5);

    for (int i = 0; i < count; ++i) {
        requests.append("PING\n");
    }

    buffer.append(requests.data(), requests.size());

    for (int i = 0; i < count; ++i) {
        auto line = buffer.retrieve_line();

        assert(line == "PING");
    }

    assert(buffer.empty());
    assert(buffer.readable_bytes() == 0);

    std::cout << "test_large_pipeline passed\n";
}

// 部分消费后直接清空
void test_partial_retrieve_all() {
    Buffer buffer;

    buffer.append("HelloWorld", 10);

    buffer.retrieve(5);

    assert(buffer.readable_bytes() == 5);

    buffer.retrieve_all();

    assert(buffer.empty());
    assert(buffer.readable_bytes() == 0);

    buffer.append("ABC", 3);

    assert(buffer.readable_bytes() == 3);
    assert(std::string(buffer.peek(), 3) == "ABC");

    std::cout << "test_partial_retrieve_all passed\n";
}

// 验证不完整命令
void test_peek_partial_line() {
    Buffer buffer;

    buffer.append("PIN", 3);

    assert(!buffer.peek_line().has_value());

    buffer.append("G\n", 2);

    auto line = buffer.peek_line();

    assert(line.has_value());
    assert(line.value() == "PING");

    buffer.retrieve(line->size() + 1);

    assert(buffer.empty());

    std::cout << "test_peek_partial_line passed\n";
}

// 验证空命令
void test_peek_empty_line() {
    Buffer buffer;

    buffer.append("\n", 1);

    auto line = buffer.peek_line();

    assert(line.has_value());
    assert(line->empty());

    buffer.retrieve(1);

    assert(buffer.empty());
    assert(!buffer.peek_line().has_value());

    std::cout << "test_peek_empty_line passed\n";
}

// 验证大量pipeline请求
void test_peek_large_pipeline() {
    Buffer buffer;

    constexpr int count = 100000;

    std::string requests;
    requests.reserve(count * 5);

    for (int i = 0; i < count; ++i) {
        requests += "PING\n";
    }

    buffer.append(requests.data(), requests.size());

    for (int i = 0; i < count; ++i) {
        auto line = buffer.peek_line();

        assert(line.has_value());
        assert(line.value() == "PING");

        buffer.retrieve(line->size() + 1);
    }

    assert(buffer.empty());

    std::cout << "test_peek_large_pipeline passed\n";
}

// 不同长度的命令
void test_peek_line() {
    Buffer buffer;

    std::string requests = "PING\nGET name\n";

    buffer.append(requests.data(), requests.size());

    auto line = buffer.peek_line();

    assert(line.has_value());
    assert(*line == "PING");

    // peek 不消费数据
    assert(buffer.readable_bytes() == requests.size());

    buffer.retrieve(line->size() + 1);

    line = buffer.peek_line();

    assert(line.has_value());
    assert(*line == "GET name");

    buffer.retrieve(line->size() + 1);

    assert(buffer.empty());

    std::cout << "test_peek_line passed\n";
}

// 长度相同但内容不同的命令
void test_peek_different_lines() {
    Buffer buffer;

    std::string requests = "AAAA\nBBBB\nCCCC\n";

    buffer.append(requests.data(), requests.size());

    for (std::string_view expected : {"AAAA", "BBBB", "CCCC"}) {
        auto line = buffer.peek_line();

        assert(line.has_value());
        assert(*line == expected);

        buffer.retrieve(line->size() + 1);
    }

    assert(buffer.empty());

    std::cout << "test_peek_different_lines passed\n";
}
int main() {
    test_append();
    test_retrieve();
    test_retrieve_all();
    test_binary_data();
    test_invalid_retrieve();
    test_retrieve_boundary();
    test_retrieve_line();
    test_partial_line();
    test_multiple_lines();
    test_remaining_data();
    test_empty_line();
    test_no_data();
    test_retrieve_all_reset();
    test_consumed_newline();
    test_compaction();
    test_large_pipeline();
    test_partial_retrieve_all();
    test_peek_line();
    test_peek_partial_line();
    test_peek_empty_line();
    test_peek_large_pipeline();
    test_peek_different_lines();
}