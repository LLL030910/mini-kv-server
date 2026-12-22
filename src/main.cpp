#include <cassert>
#include <iostream>

#include "command_handler.h"
#include "kv_store.h"
#include "reactor_server.h"
#include "unique_fd.h"

int main() {
    KVStore store;

    ReactorServer server(8080, 3);

    constexpr std::size_t kFlushThreshold = 64 * 1024;  // 批量响应提交阈值

    server.set_message_callback([&store](TcpConnection& conn, Buffer& buffer) {
        std::string responses;

        // 没有关闭 && 没有暂停读取（暂停读取时不应该处理命令）
        while (!conn.closed() && !conn.reading_paused()) {
            // 1. 获取完整命令的视图 PING
            auto line = buffer.peek_line();

            // 2. 当前输入缓冲区没有完整命令 退出循环
            if (!line.has_value()) {
                break;
            }

            // 3. 记录需要消费的字节数
            std::size_t consumed = line->size() + 1;

            // 4：执行命令 （需要先解析再消费）
            std::string response = handle_command(store, line.value());

            // 5. 消费输入缓冲区中的数据
            buffer.retrieve(consumed);

            // 6：追加到response
            responses.append(response);

            if (responses.size() >= kFlushThreshold) {
                // 7：提交本批次响应
                conn.send(responses);

                // 8：清空 responses
                responses.clear();
            }
        }
        // 9. 将剩余响应统一发送
        if (!conn.closed() && !responses.empty()) {
            conn.send(responses);
        }
    });

    server.start();

    std::cout << "Reactor KV Server started\n";

    server.run();

    return 0;
}