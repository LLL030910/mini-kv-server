#include <cassert>
#include <iostream>

#include "command_handler.h"
#include "kv_store.h"
#include "reactor_server.h"
#include "unique_fd.h"

int main() {
    KVStore store;

    ReactorServer server(8080, 3);

    server.set_message_callback([&store](TcpConnection& conn, Buffer& buffer) {
        while (!conn.closed()) {
            auto line = buffer.retrieve_line();

            if (!line.has_value()) {
                break;
            }

            // 1：执行命令 调用 handle_command()
            std::string response = handle_command(store, line.value());

            // 2：发送命令执行结果 调用 conn.send()
            conn.send(response);
        }
    });

    server.start();

    std::cout << "Reactor KV Server started\n";

    server.run();

    return 0;
}