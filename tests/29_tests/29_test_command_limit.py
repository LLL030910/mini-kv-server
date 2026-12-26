import socket
import time

HOST = "127.0.0.1"
PORT = 8080

MAX_COMMAND_SIZE = 1024 * 1024


def connect_server():
    sock = socket.create_connection((HOST, PORT), timeout=3)
    sock.settimeout(3)
    return sock


def make_set_command(command_size):
    # 1. 定义命令前缀 b"SET key "
    prefix = b"SET key "

    # 2. 根据 command_size 计算 value_size
    value_size = command_size - len(prefix)


    # 3. 使用字符 A 构造 value
    value = b"A" * value_size

    # 4. 拼接 prefix、value、换行符
    command = prefix + value + b"\n"

    # 5. 验证 len(command) == command_size + 1
    assert(len(command) == command_size + 1)

    # 6. 返回 command 和 value
    return command, value

def recv_line(sock):
    data = bytearray()

    while True:
        chunk = sock.recv(1)

        if not chunk:
            raise RuntimeError("Connection closed before newline")

        data.extend(chunk)

        if chunk == b"\n":
            return bytes(data)

def expect_closed(sock):
    try:
        data = sock.recv(1024)

        assert data == b"", f"Unexpected response: {data!r}"

    except ConnectionResetError:
        pass

def test_normal_command():
    with connect_server() as sock:
        # 1. 发送 SET key Alice
        sock.sendall(b"SET key Alice\n")

        # 2. 接收响应，验证为 OK\n
        resp = recv_line(sock)
        assert resp == b"OK\n"

        # 3. 发送 GET key
        sock.sendall(b"GET key\n")

        # 4. 接收响应，验证为 Alice\n
        resp = recv_line(sock)
        assert resp == b"Alice\n"

        # 5. 打印 PASS
        print("PASS")


def test_exact_command_limit():
    with connect_server() as sock:
        # 1. 构造长度恰好为 1 MiB 的命令
        command, value = make_set_command(MAX_COMMAND_SIZE)

        assert len(command) == MAX_COMMAND_SIZE + 1

        # 2. 使用 sendall 发送命令
        sock.sendall(command)

        # 3. 接收并验证 OK\n
        resp = recv_line(sock)
        assert resp == b"OK\n"

        # 4. 继续发送 PING\n
        sock.sendall(b"PING\n")

        # 5. 接收并验证 PONG\n
        resp = recv_line(sock)
        assert resp == b"PONG\n"

        # 6. 打印 PASS
        print("test_exact_command_limit PASS")


def test_command_too_long():
    with connect_server() as sock:
        # 1. 构造长度为 1 MiB + 1 B 的命令
        command, value = make_set_command(MAX_COMMAND_SIZE + 1)

        assert len(command) == MAX_COMMAND_SIZE + 2

        # 2. 使用 sendall 发送命令
        try:
            # 3. 验证服务器关闭了连接
            sock.sendall(command)
            expect_closed(sock)

        except (ConnectionResetError, BrokenPipeError):
            pass

        # 4. 打印 PASS
        print("test_command_too_long PASS")

def test_too_long_without_newline():
    with connect_server() as sock:
        # 1. 构造 MAX_COMMAND_SIZE + 1 个字符 A
        command = b"A" * (MAX_COMMAND_SIZE + 1)


        # 2. 发送数据
        sock.sendall(command)


        # 3. 验证连接关闭
        #    允许 EOF、ConnectionResetError、
        #    BrokenPipeError
        try:
            sock.sendall(command)
            expect_closed(sock)
        except (ConnectionResetError, BrokenPipeError):
            pass
        # 4. 打印 PASS
        print("test_too_long_without_newline PASS")

# 合法命令分段到达
def test_split_exact_command():
    with connect_server() as sock:
        # 1. 构造长度恰好为 MAX_COMMAND_SIZE 的合法命令
        command, value = make_set_command(MAX_COMMAND_SIZE)

        # 2. 使用 command[:-1] 取出不包含换行符的数据
        command = command[:-1]

        # 3. 验证正文长度恰好为 MAX_COMMAND_SIZE
        assert(len(command) == MAX_COMMAND_SIZE)

        # 4. 发送命令正文
        sock.sendall(command)

        # 5. 等待 0.1 秒
        time.sleep(0.1)

        # 6. 单独发送换行符
        sock.sendall(b"\n")

        # 7. 验证收到 OK\n
        resp = recv_line(sock)
        assert resp == b"OK\n"

        # 8. 发送 PING 验证连接仍然正常
        sock.sendall(b"PING\n")
        resp = recv_line(sock)
        assert resp == b"PONG\n"

        # 9. 打印 PASS
        print("test_split_exact_command PASS")

# 多条合法命令组成 Pipeline
def test_multiple_valid_commands():
    with connect_server() as sock:
        # 1. 构造正文长度为 512 KiB 的 SET 命令
        command, value = make_set_command(512 * 1024)

        # 2. 将这条命令重复 6 次
        #    拼接成一个 requests
        requests = command * 6

        # 3. 打印 requests 的总长度
        print(f"len(requests): {len(requests)}")

        # 4. 验证总长度超过 MAX_COMMAND_SIZE
        assert(len(requests) > MAX_COMMAND_SIZE)

        # 5. 一次 sendall 发送全部请求
        sock.sendall(requests)

        # 6. 循环接收 6 次 OK\n
        for _ in range(6):
            resp = recv_line(sock)
            assert(resp == b"OK\n")

        # 7. 发送 PING 验证连接正常
        sock.sendall(b"PING\n")
        resp = recv_line(sock)
        assert resp == b"PONG\n"

        # 8. 打印 PASS
        print("test_multiple_valid_commands PASS")

def test_large_pipeline(count):
    with connect_server() as sock:
        sock.settimeout(10)

        # 1. 构造一条正文长度为 512 KiB 的 SET 命令
        command, value = make_set_command(512 * 1024)

        # 2. 将 command 重复 count 次
        requests = command * count

        # 3. 打印命令数量和总请求大小（MiB）
        print(f"command count: {count}, requests size: {len(requests)}")

        received_count = 0

        try:
            # 4. 使用 sendall 发送全部请求
            sock.sendall(requests)

            # 5. 循环接收 count 个 OK\n
            #    每成功接收一次 received_count++
            for _ in range(count):
                resp = recv_line(sock)
                assert(resp == b"OK\n")
                received_count += 1

            # 6. 发送 PING 验证连接是否正常
            sock.sendall(b"PING\n")
            resp = recv_line(sock)
            assert resp == b"PONG\n"

            # 7. 打印成功信息
            #    包含 received_count
            print(f"send success, received_count: {received_count}")

        except (ConnectionResetError,
                BrokenPipeError,
                RuntimeError) as e:

            # 8. 打印异常类型和异常信息
            print(f"{type(e).__name__}: {e}")

            # 9. 打印 received_count
            print(f"received_count: {received_count}")

        except socket.timeout:
            # 10. 打印超时信息
            print("timeout")

def test_client_isolation():
    with connect_server() as client_a, \
         connect_server() as client_b:

        # 1. 客户端 B 发送 PING，验证 PONG
        client_b.sendall(b"PING\n")
        resp = recv_line(client_b)
        assert(resp == b"PONG\n")

        # 2. 客户端 A 发送超过 1 MiB 的命令
        command, value = make_set_command(1 * 1024 * 1024 + 1)
        client_a.sendall(command)

        # 3. 验证客户端 A 被关闭
        expect_closed(client_a)

        # 4. 客户端 B 再次发送 PING，验证 PONG
        client_b.sendall(b"PING\n")
        resp = recv_line(client_b)
        assert(resp == b"PONG\n")

        # 5. 客户端 B 执行 SET 和 GET
        #    验证服务器仍然能够正常处理业务
        client_b.sendall(b"SET name Alice\n")
        resp = recv_line(client_b)
        assert(resp == b"OK\n")

        client_b.sendall(b"GET name\n")
        resp = recv_line(client_b)
        assert(resp == b"Alice\n")

        # 6. 打印 PASS
        print("test_client_isolation PASS")

if __name__ == "__main__":
    test_normal_command()
    test_exact_command_limit()
    test_command_too_long()
    test_too_long_without_newline()
    test_split_exact_command()
    test_multiple_valid_commands()
    test_client_isolation()

    for count in [6, 8, 10, 20, 40]:
        test_large_pipeline(count)

    print("All command limit tests PASS")