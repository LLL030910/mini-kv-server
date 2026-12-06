import socket
import time
from concurrent.futures import ThreadPoolExecutor

def test_tcp_stream():
    with socket.create_connection(
        ("127.0.0.1", 8080), timeout=3
    ) as s:
        with s.makefile("rb") as reader:

            # 1. 拆包测试
            s.sendall(b"SET name Al")
            time.sleep(0.1)
            s.sendall(b"ice\n")

            assert reader.readline() == b"OK\n"

            print("PASS: fragmented command")

            # 2. 粘包测试
            s.sendall(b"PING\nGET name\nDEL name\n")

            assert reader.readline() == b"PONG\n"
            assert reader.readline() == b"Alice\n"
            assert reader.readline() == b"1\n"

            print("PASS: multiple commands")

            # 3. 半关闭测试
            s.sendall(b"PING\nPING\n")

            s.shutdown(socket.SHUT_WR)

            assert reader.readline() == b"PONG\n"
            assert reader.readline() == b"PONG\n"

            # 验证服务端关闭连接
            assert reader.read(1) == b""

            print("PASS: half close")

def test_client(i):
    with socket.create_connection(
        ("127.0.0.1", 8080), timeout=5
    ) as s:
        with s.makefile("rb") as reader:
            key = f"concurrent_key{i}"
            value = f"value{i}"

            # 1. 写入数据
            s.sendall(f"SET {key} {value}\n".encode())
            assert reader.readline() == b"OK\n"

            # 2. 读取数据
            s.sendall(f"GET {key}\n".encode())
            assert reader.readline() == f"{value}\n".encode()

            # 3. 删除数据
            s.sendall(f"DEL {key}\n".encode())
            assert reader.readline() == b"1\n"

            # 4. 验证删除结果
            s.sendall(f"GET {key}\n".encode())
            assert reader.readline() == b"NOT_FOUND\n"


def test_concurrent_clients():
    with ThreadPoolExecutor(max_workers=50) as pool:
        list(pool.map(test_client, range(100)))

    print("PASS: concurrent KV operations")

if __name__ == "__main__":
    test_tcp_stream()
    test_concurrent_clients()

    print("PASS: KV server integration")