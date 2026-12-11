import socket
import threading
import time
from concurrent.futures import ThreadPoolExecutor

HOST = "127.0.0.1"
PORT = 8080

CLIENT_COUNT = 12
KEY_COUNT = 100

barrier = threading.Barrier(CLIENT_COUNT, timeout=15)


def request(sock, reader, command):
    sock.sendall((command + "\n").encode())

    response = reader.readline()

    if not response:
        raise RuntimeError("Unexpected EOF")

    return response.decode().rstrip("\r\n")


def worker(client_id):
    with socket.create_connection(
        (HOST, PORT), timeout=5
    ) as sock:

        sock.settimeout(5)

        with sock.makefile("rb") as reader:

            # 等待所有客户端建立连接
            barrier.wait()

            # 阶段一：并发写入和读取
            for i in range(KEY_COUNT):
                key = f"client_{client_id}_{i}"
                value = f"value_{client_id}_{i}"

                result = request(
                    sock, reader, f"SET {key} {value}"
                )
                assert result == "OK", result

                result = request(
                    sock, reader, f"GET {key}"
                )
                assert result == value, result

            # 等待所有客户端完成写入
            barrier.wait()

            # 阶段二：读取其他客户端写入的数据
            other_id = (client_id + 1) % CLIENT_COUNT

            for i in range(KEY_COUNT):
                key = f"client_{other_id}_{i}"
                expected = f"value_{other_id}_{i}"

                result = request(
                    sock, reader, f"GET {key}"
                )

                assert result == expected, (
                    f"expected={expected}, actual={result}"
                )

    print(f"Client {client_id}: PASS")


def main():
    start = time.perf_counter()

    with ThreadPoolExecutor(
        max_workers=CLIENT_COUNT
    ) as executor:

        futures = [
            executor.submit(worker, i)
            for i in range(CLIENT_COUNT)
        ]

        for future in futures:
            future.result()

    elapsed = time.perf_counter() - start
    requests = CLIENT_COUNT * KEY_COUNT * 3

    print(f"Total requests: {requests}")
    print(f"Elapsed: {elapsed:.3f} s")
    print(f"Throughput: {requests / elapsed:.2f} requests/s")
    print("PASS: concurrent KV")


if __name__ == "__main__":
    main()