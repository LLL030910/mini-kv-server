import socket
import time

# 单条命令测试
def test_single_command():
    with socket.create_connection(
        ("127.0.0.1", 8080), timeout=3
    ) as s:
        with s.makefile("rb") as reader:
            s.sendall(b"PING\n")

            assert reader.readline() == b"PONG\n"

    print("[single command] PASS")

# 混合命令测试
def test_mix_command():
    requests = (
        b"SET name Alice\n"
        b"GET name\n"
        b"PING\n"
        b"DEL name\n"
        b"GET name\n"
    )
    expected = (
        b"OK\n"
        b"Alice\n"
        b"PONG\n"
        b"1\n"
        b"NOT_FOUND\n"
    )
    with socket.create_connection(
        ("127.0.0.1", 8080), timeout=3
    ) as s:
        with s.makefile("rb") as reader:
            
            s.sendall(requests)

            assert reader.read(len(expected)) == expected

    print("[mix command] PASS")

# 不完整命令测试
def test_incomplete_command():
    with socket.create_connection(
        ("127.0.0.1", 8080), timeout=3
    ) as s:
        with s.makefile("rb") as reader:
            
            s.sendall(b"PING\nSET name Al")

            assert reader.readline() == b"PONG\n"

            s.sendall(b"ice\nGET name\n")

            expected = (
                b"OK\n"
                b"Alice\n"
            )

            assert reader.read(len(expected)) == expected

    print("[mix command] PASS")

# 大批量响应测试
def test_large_pipeline():
    count = 20000

    with socket.create_connection(
        ("127.0.0.1", 8080), timeout=10
    ) as s:
        s.sendall(b"PING\n" * count)

        with s.makefile("rb") as reader:
            for _ in range(count):
                assert reader.readline() == b"PONG\n"

    print("[large pipeline] PASS")

def test_large_value():
    value = b"A" * (70 * 1024)

    with socket.create_connection(
        ("127.0.0.1", 8080), timeout=10
    ) as s:
        with s.makefile("rb") as reader:
            s.sendall(b"SET large_key " + value + b"\n")
            assert reader.readline() == b"OK\n"

            s.sendall(b"GET large_key\nPING\n")

            assert reader.readline() == value + b"\n"
            assert reader.readline() == b"PONG\n"

    print("[large value] PASS")

# 半关闭测试
def test_pipeline_half_close():
    count = 1000

    with socket.create_connection(
        ("127.0.0.1", 8080), timeout=5
    ) as s:
        with s.makefile("rb") as reader:

            s.sendall(b"PING\n" * count)

            # 客户端关闭写方向
            s.shutdown(socket.SHUT_WR)

            # 一直读取到服务端关闭连接
            assert reader.read() == b"PONG\n" * count

    print("[pipeline half close] PASS")
if __name__ == "__main__":
    test_single_command()
    test_mix_command()
    test_incomplete_command()
    test_large_pipeline()
    test_large_value()
    test_pipeline_half_close()