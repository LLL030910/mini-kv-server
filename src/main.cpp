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

        while (!conn.closed()) {
            auto line = buffer.retrieve_line();

            // 当前输入缓冲区没有完整命令 退出循环
            if (!line.has_value()) {
                break;
            }

            // 1：执行命令 调用 handle_command()
            std::string response = handle_command(store, line.value());

            // 2：追加到response
            responses.append(response);

            if (responses.size() >= kFlushThreshold) {
                // 3：提交本批次响应
                conn.send(responses);

                // 4：清空 responses
                responses.clear();
            }
        }
        // 5. 将剩余响应统一发送
        if (!conn.closed() && !responses.empty()) {
            conn.send(responses);
        }
    });

    server.start();

    std::cout << "Reactor KV Server started\n";

    server.run();

    return 0;
}