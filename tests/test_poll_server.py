
import socket
import struct
import time

HOST = "127.0.0.1"
PORT = 8080


def create_client(host=HOST, port=PORT):
    return socket.create_connection(
        (host, port), timeout=3
    )


def test_multi_client():
    with create_client() as client_a, \
         create_client() as client_b:

        with client_a.makefile("rb") as fa, \
             client_b.makefile("rb") as fb:

            # A 执行 SET，并确认执行成功
            client_a.sendall(b"SET session Alice\n")
            assert fa.readline() == b"OK\n"

            # A 保持连接，B 查询 A 写入的数据
            client_b.sendall(b"GET session\n")
            assert fb.readline() == b"Alice\n"

            # B 执行 SET，并确认执行成功
            client_b.sendall(b"SET age 25\n")
            assert fb.readline() == b"OK\n"

            # A 查询 B 写入的数据
            client_a.sendall(b"GET age\n")
            assert fa.readline() == b"25\n"

    print("PASS: multi-client")


def test_sticky_packet():
    with create_client() as s:
        with s.makefile("rb") as f:

            # 一次发送多条命令
            s.sendall(
                b"SET city Nanjing\nGET city\nPING\n"
            )

            # 依次验证响应
            assert f.readline() == b"OK\n"
            assert f.readline() == b"Nanjing\n"
            assert f.readline() == b"PONG\n"

    print("PASS: sticky packet")


def test_split_packet():
    with create_client() as client_a, \
         create_client() as client_b:

        with client_a.makefile("rb") as fa, \
             client_b.makefile("rb") as fb:

            # A 发送半条命令
            client_a.sendall(b"SET spl")

            # A 的命令尚未完整，B 仍然可以正常通信
            client_b.sendall(b"PING\n")
            assert fb.readline() == b"PONG\n"

            # A 补齐剩余命令
            client_a.sendall(b"it Alice\n")
            assert fa.readline() == b"OK\n"

            # B 查询 A 写入的数据
            client_b.sendall(b"GET split\n")
            assert fb.readline() == b"Alice\n"

    print("PASS: split packet")

def test_disconnect():
    with create_client() as client_a, \
         create_client() as client_b:

        with client_a.makefile("rb") as fa:

            # 1：A 发送 PING，验证响应
            client_a.sendall(b"PING\n")
            assert fa.readline() == b"PONG\n"

            # 2：B 发送 PING，验证响应
            # 读取后关闭 B 的 makefile 对象
            client_b.sendall(b"PING\n")
            with client_b.makefile("rb") as fb:
                assert fb.readline() == b"PONG\n"

            # 3：关闭 client_b
            client_b.close()

            # 4：A 再次发送 PING
            # 验证服务器仍然正常工作
            client_a.sendall(b"PING\n")
            assert fa.readline() == b"PONG\n"

            # 5：创建新客户端 C
            # 验证 C 可以正常连接并执行 PING
            with create_client() as client_c:
                with client_c.makefile("rb") as fc:
                    client_c.sendall(b"PING\n")
                    assert fc.readline() == b"PONG\n"

    print("PASS: disconnect isolation")

def test_connection_reset():
    with create_client() as client_a, \
         create_client() as client_b:

        with client_a.makefile("rb") as fa:

            # 1：A 发送 PING，验证 PONG
            client_a.sendall(b"PING\n")
            assert fa.readline() == b"PONG\n"

            # 2：B 发送 PING，验证 PONG
            # 确认 B 已经建立并正常通信
            # 读取后关闭 B 的 makefile 对象
            client_b.sendall(b"PING\n")
            with client_b.makefile("rb") as fb:
                assert fb.readline() == b"PONG\n"

            # 3：为 B 设置 SO_LINGER
            client_b.setsockopt(
                socket.SOL_SOCKET,
                socket.SO_LINGER,
                struct.pack("ii", 1, 0)
            )

            # 4：关闭 B，制造 RST
            client_b.close()

            # 5：A 继续执行 PING
            client_a.sendall(b"PING\n")
            assert fa.readline() == b"PONG\n"

            # 6：建立新的客户端 C
            # 验证 C 可以正常通信
            with create_client() as client_c:
                with client_c.makefile("rb") as fc:
                    client_c.sendall(b"PING\n")
                    assert fc.readline() == b"PONG\n"

    print("PASS: connection reset isolation")


def test_backpressure():
    value = b"A" * (64 * 1024)
    count = 64

    with socket.socket(socket.AF_INET,
                       socket.SOCK_STREAM) as client_a, \
         create_client() as client_b:

        # 临时减小 A 的接收缓冲区
        # 注意：在 connect 之前设置
        client_a.setsockopt(
            socket.SOL_SOCKET,
            socket.SO_RCVBUF,
            16 * 1024
        )

        client_a.settimeout(10)
        client_a.connect(("127.0.0.1", 8080))

        with client_a.makefile("rb") as fa, \
             client_b.makefile("rb") as fb:

            # 1：B 执行 SET big_value
            # value 使用前面准备的 64 KiB 数据
            # 验证返回 OK
            client_b.sendall(b"SET big_value " + value + b"\n")
            assert(fb.readline() == b"OK\n")

            # 2：A 一次发送 64 条 GET big_value
            # 暂时不要读取任何响应
            for i in range(count):
                client_a.sendall(b"GET big_value\n")

            # 等待服务器处理请求
            time.sleep(1)

            # 3：B 发送 PING
            # 验证 B 正常收到 PONG
            # 此时 A 仍然没有读取响应
            client_b.sendall(b"PING\n")
            assert(fb.readline() == b"PONG\n")

            print("PASS: slow client isolation")

            # 4：A 开始读取响应
            # 循环读取 64 条响应
            # 每条都应该等于 value + b"\n"
            for i in range(count):
                assert(fa.readline() == value + b"\n")

            # 5：A 再次发送 PING
            # 验证 A 的连接仍然正常
            client_a.sendall(b"PING\n")
            assert(fa.readline() == b"PONG\n")

    print("PASS: backpressure recovery")

if __name__ == "__main__":
    # test_multi_client()
    # test_sticky_packet()
    # test_split_packet()

    # test_disconnect()
    # test_connection_reset()

    test_backpressure()

    print("ALL TESTS PASSED")
