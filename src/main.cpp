#include <cassert>
#include <iostream>

#include "command_handler.h"
#include "kv_store.h"
#include "reactor_server.h"
#include "unique_fd.h"

int main() {
    KVStore store;

    // 单条命令允许的最大长度 1MB
    static constexpr std::size_t kMaxCommandSize = 1 * 1024 * 1024;

    ReactorServer server(8080, 3);

    constexpr std::size_t kFlushThreshold = 64 * 1024;  // 批量响应提交阈值

    server.set_message_callback([&store](TcpConnection& conn, Buffer& buffer) {
        std::string responses;

        // 没有关闭 && 没有暂停读取（暂停读取时不应该处理命令）
        while (!conn.closed() && !conn.reading_paused()) {
            // 1. 获取完整命令的视图 PING
            auto line = buffer.peek_line();

            // 2. 当前输入缓冲区没有完整命令
            if (!line.has_value()) {
                // 2.1 判断当前未消费的数据量是否超过单条命令长度限制
                if (buffer.readable_bytes() > kMaxCommandSize) {
                    // 2.2 如果超过限制
                    //    打印 Debug 日志
                    //    调用 conn.close(), return
#ifndef NDEBUG
                    std::cout << "[main] incomplete command too long: "
                              << buffer.readable_bytes() << std::endl;
#endif
                    conn.close();
                    return;
                }

                // 2.3 没有超过限制, break，等待后续数据
                break;
            }

            // 3. 记录命令的长度
            std::size_t command_length = line->size();

            // 4. 判断完整命令长度是否超过限制
            if (command_length > kMaxCommandSize) {
#ifndef NDEBUG
                std::cout << "[main] command length: " << command_length
                          << std::endl;
#endif
                conn.close();
                return;
            }

            // 5：执行命令 （需要先解析再消费）
            std::string response = handle_command(store, line.value());

            // 6. 消费输入缓冲区中的数据
            buffer.retrieve(command_length + 1);

            // 7：追加到response
            responses.append(response);

            if (responses.size() >= kFlushThreshold) {
                // 8：提交本批次响应
                conn.send(responses);

                // 9：清空 responses
                responses.clear();
            }
        }
        // 10. 将剩余响应统一发送
        if (!conn.closed() && !responses.empty()) {
            conn.send(responses);
        }
    });

    server.start();

    std::cout << "Reactor KV Server started\n";

    server.run();

    return 0;
}