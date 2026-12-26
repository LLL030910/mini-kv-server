#include <sys/socket.h>

#include <cassert>
#include <cerrno>
#include <iostream>
#include <string>
#include <system_error>

#include "buffer.h"
#include "io_utils.h"
#include "tcp_connection.h"

void test_input_buffer_growth() {
    // 1. 创建一个 Buffer 对象
    Buffer buffer;

    // 2. 创建一个大小为 64 KiB 的字符串 payload
    std::string payload(64 * 1024, 'A');

    // 3. 循环 128 次
    //    每次向 buffer 中追加 payload
    //    每次调用 peek_line()
    //    验证没有获得完整命令
    //    每隔 16 次打印当前可读字节数
    for (int i = 1; i <= 128; i++) {
        buffer.append(payload.data(), payload.length());
        auto res = buffer.peek_line();
        assert(!res.has_value());
        if (i % 16 == 0) {
            std::cout << "[" << i
                      << "]  readable_bytes: " << buffer.readable_bytes()
                      << std::endl;
        }
    }

    // 4. 验证最终可读字节数为 8 MiB
    assert(buffer.readable_bytes() == 8 * 1024 * 1024);

    // 5. 向 buffer 中追加一个换行符
    buffer.append("\n", 1);

    // 6. 再次调用 peek_line()
    auto command = buffer.peek_line();

    // 7. 验证能够获得完整命令
    assert(command.has_value());

    // 8. 验证命令长度为 8 MiB
    assert(command.value().length() == 8 * 1024 * 1024);

    // 9. 验证 buffer 中可读字节数为 8 MiB + 1
    assert(buffer.readable_bytes() == 8 * 1024 * 1024 + 1);

    // 10. 消费完整命令及换行符
    buffer.retrieve(command->size() + 1);

    // 11. 验证 buffer 为空
    assert(buffer.empty());

    // 12. 打印测试成功信息
    std::cout << "test input buffer growth PASS\n";
}

void test_connection_input_growth() {
    // 1. 创建 EventLoop
    EventLoop loop;

    // 2. 创建 socketpair
    int fds[2];
    if ((socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");

    // 3. 使用 UniqueFd 管理两个 fd
    //    分别命名为 server、client
    UniqueFd server(fds[0]);
    UniqueFd client(fds[1]);

    // 4. 创建 TcpConnection
    TcpConnection conn(loop, std::move(server));

    // 5. 定义统计变量
    std::size_t callback_count = 0;
    std::size_t command_count = 0;
    std::size_t command_length = 0;

    // 6. 设置 message_callback
    conn.set_message_callback([&](TcpConnection& conn, Buffer& buffer) {
        // 6.1 callback_count 自增
        callback_count++;

        // 6.2 调用 peek_line()
        auto command = buffer.peek_line();

        // 6.3 如果不存在完整命令，直接返回
        if (!command.has_value()) return;

        // 6.4 command_count 自增
        command_count++;

        // 6.5 记录命令长度 command_length
        command_length = command.value().length();

        // 6.6 使用 retrieve 消费命令及换行符
        buffer.retrieve(command_length + 1);
    });

    // 7. 启动 conn
    conn.start();

    // 8. 创建一个 4 KiB 的字符串 payload
    std::string payload(4 * 1024, 'A');

    // 9. 循环 256 次
    for (int i = 1; i <= 256; ++i) {
        // 9.1 客户端发送完整的 payload
        //     使用 send，检查返回值并处理部分发送
        send_all(client.get(), payload.data(), payload.size());

        // 9.2 调用 loop.loop_once(1000)
        loop.loop_once(1000);

        // 9.3 验证连接没有关闭
        assert(!conn.closed());

        // 9.4 验证 pending_input_bytes()
        //     等于 i * payload.size()
        assert(conn.pending_input_bytes() == i * payload.size());

        // 9.5 验证 command_count == 0
        assert(command_count == 0);

        // 9.6 每 32 次打印一次
        //     当前发送次数
        //     输入缓冲区积压量
        //     输出缓冲区积压量
        //     reading_paused()
        if (i % 32 == 0) {
            std::cout << "[ " << i << " ] pending input bytes: "
                      << conn.pending_input_bytes()
                      << " output bytes: " << conn.pending_output_bytes()
                      << " reading_paused: " << conn.reading_paused()
                      << std::endl;
        }
    }

    // 10. 验证输入缓冲区积压 1 MiB
    assert(conn.pending_input_bytes() == 1 * 1024 * 1024);

    // 11. 验证输出缓冲区积压为 0
    assert(conn.pending_output_bytes() == 0);

    // 12. 验证没有触发背压
    assert(!conn.reading_paused());

    // 13. 客户端发送一个换行符
    ssize_t n = send(client.get(), "\n", 1, MSG_NOSIGNAL);
    assert(n == 1);

    // 14. 调用 loop.loop_once(1000)
    loop.loop_once(1000);

    // 15. 验证 command_count == 1
    assert(command_count == 1);

    // 16. 验证 command_length == 1 MiB
    assert(command_length == 1 * 1024 * 1024);

    // 17. 验证 pending_input_bytes() == 0
    assert(conn.pending_input_bytes() == 0);

    // 18. 验证连接仍然正常
    assert(!conn.closed());

    // 19. 打印 callback_count 和 command_count  (257, 1)
    std::cout << "callback count: " << callback_count
              << " command count: " << command_count << std::endl;

    // 20. 打印测试成功信息
    std::cout << "test connnection input growth PASS\n";
}

void test_input_buffer_hard_limit() {
    // 1. 创建 EventLoop
    EventLoop loop;

    // 2. 创建 socketpair
    int fds[2];
    if ((socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) == -1)
        throw std::system_error(errno, std::generic_category(), "socketpair");

    // 3. 使用 UniqueFd 管理两个 fd
    //    分别命名为 server、client
    UniqueFd server(fds[0]);
    UniqueFd client(fds[1]);

    // 4. 创建 TcpConnection
    TcpConnection conn(loop, std::move(server));

    // 5. 定义关闭回调执行次数
    int close_count = 0;

    // 6. 设置 close_callback
    //    每次执行时 close_count++
    conn.set_close_callback([&close_count](TcpConnection&) { close_count++; });

    // 7. 设置 message_callback
    //    调用 peek_line()
    //    验证始终没有完整命令
    //    不消费数据
    conn.set_message_callback([](TcpConnection& conn, Buffer& buf) {
        auto command = buf.peek_line();
        assert(!command.has_value());
    });

    // 8. 启动连接
    conn.start();

    // 9. 创建 4 KiB 的 payload
    std::string payload(4 * 1024, 'A');

    // 10. 循环发送 1024 次
    //     总计 4 MiB
    for (int i = 1; i <= 1024; ++i) {
        // 10.1 发送 payload
        send_all(client.get(), payload.data(), payload.size());

        // 10.2 执行 loop.loop_once(1000)
        loop.loop_once(1000);

        // 10.3 验证连接没有关闭
        assert(!conn.closed());

        // 10.4 验证当前输入缓冲区大小
        assert(conn.pending_input_bytes() == i * payload.size());

        // 10.5 每 128 次打印一次积压量
        if (i % 128 == 0) {
            std::cout << "[" << i << "] input pending readable bytes: "
                      << conn.pending_input_bytes() << std::endl;
        }
    }

    // 11. 验证当前输入积压恰好等于 4 MiB
    assert(conn.pending_input_bytes() == 4 * 1024 * 1024);

    // 12. 验证连接仍然正常
    assert(!conn.closed());

    // 13. 验证 close_count == 0
    assert(close_count == 0);

    // 14. 客户端再发送一个字节 'B'
    send_all(client.get(), "B", 1);

    // 15. 执行 loop.loop_once(1000)
    loop.loop_once(1000);

    // 16. 验证 conn.closed() == true
    assert(conn.closed());

    // 17. 验证 conn.started() == false
    assert(!conn.started());

    // 18. 验证 conn.fd() == -1
    assert(conn.fd() == -1);

    // 19. 验证 close_count == 1
    assert(close_count == 1);

    // 20. 验证输入缓冲区未超过 4 MiB
    assert(conn.pending_input_bytes() <= 4 * 1024 * 1024);

    // 21. 打印测试成功信息
    std::cout << "test input buffer hard limit PASS\n";
}

int main() {
    test_input_buffer_growth();
    test_connection_input_growth();
    test_input_buffer_hard_limit();

    return 0;
}