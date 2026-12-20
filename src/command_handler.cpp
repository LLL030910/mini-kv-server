#include "command_handler.h"

namespace {

constexpr std::string_view kWhitespace = " \t\r\n\v\f";

constexpr bool is_whitespace(char c) noexcept {
    return c == ' ' || (c >= '\t' && c <= '\r');
}

std::string_view next_token(std::string_view& input) {
    // 1:
    // 使用 find_first_not_of()
    // 找到第一个非空白字符
    std::size_t start = input.find_first_not_of(kWhitespace);

    // 2:
    // 如果所有字符都是空白字符
    // 清空 input，返回空视图
    if (start == std::string_view::npos) {
        input = {};
        return {};
    }

    // 3: 跳过前导空白字符
    input.remove_prefix(start);

    // 4: 使用 find_first_of()
    // 寻找当前 token 的结束位置
    std::size_t end = 0;

    while (end < input.size()) {
        // 1. 获取当前位置字符
        char c = input[end];

        // 2. 调用 is_whitespace()
        //    如果遇到空白字符，退出循环
        if (is_whitespace(c)) {
            break;
        }

        // 3. 移动 end
        end++;
    }

    // 6: 提取 token，并移动 input
    std::string_view token = input.substr(0, end);
    input.remove_prefix(end);

    // 7: 返回 token
    return token;
}

}  // namespace

std::string handle_command(KVStore& store, std::string_view command) {
    auto cmd = next_token(command);

    if (cmd.empty()) {
        return "ERR\n";
    }

    if (cmd == "PING") {
        if (!next_token(command).empty()) {
            return "ERR\n";
        }

        return "PONG\n";
    }

    if (cmd == "SET") {
        // 1. 提取 key
        auto key = next_token(command);
        // 2. 提取 value
        auto value = next_token(command);

        // 3. 检查 key 和 value 是否为空
        if (key.empty() || value.empty()) return "ERR\n";
        // 4. 检查是否存在额外参数
        if (!next_token(command).empty()) {
            return "ERR\n";
        }
        // 5. 调用 store.set()
        store.set(std::string(key), std::string(value));

        // 6. 返回响应
        return "OK\n";
    }

    if (cmd == "GET") {
        // 1. 提取 key
        auto key = next_token(command);

        // 2. 检查 key 是否为空，是否存在额外参数
        if (key.empty() || !next_token(command).empty()) return "ERR\n";

        auto res = store.get(std::string(key));
        // 3. 根据查询结果返回响应
        if (res.has_value()) {
            return *res + "\n";
        } else {
            return "NOT_FOUND\n";
        }
    }

    if (cmd == "DEL") {
        auto key = next_token(command);

        if (key.empty() || !next_token(command).empty()) return "ERR\n";

        bool res = store.del(std::string(key));
        // 返回 1\n 或 0\n
        return res ? "1\n" : "0\n";
    }

    return "ERR\n";
}