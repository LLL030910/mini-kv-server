import socket

HOST = "127.0.0.1"
PORT = 8080
COUNT = 10000


def test_large_pipeline():
    request = b"PING\n" * COUNT
    expected = b"PONG\n" * COUNT

    with socket.create_connection((HOST, PORT), timeout=5) as sock:
        sock.settimeout(5)

        # 一次提交大量请求
        sock.sendall(request)
        print(f"Sent: {len(request)} bytes")

        # 循环接收响应
        received = bytearray()

        while len(received) < len(expected):
            data = sock.recv(4096)

            if not data:
                break

            received.extend(data)

        print(f"Received: {len(received)} bytes")

        assert len(received) == len(expected)
        assert received == expected

        print("PASS: large pipeline")


if __name__ == "__main__":
    test_large_pipeline()