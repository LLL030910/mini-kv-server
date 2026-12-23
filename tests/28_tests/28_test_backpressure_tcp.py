import socket
import time

HOST = "127.0.0.1"
PORT = 8080

VALUE_SIZE = 256 * 1024
GET_COUNT = 100

value = b"A" * VALUE_SIZE

with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
    s.settimeout(15)

    # 缩小客户端接收缓冲区
    s.setsockopt(
        socket.SOL_SOCKET,
        socket.SO_RCVBUF,
        64 * 1024
    )

    s.connect((HOST, PORT))

    with s.makefile("rb") as reader:
        # 1. 写入大 Value
        s.sendall(b"SET large_key " + value + b"\n")

        assert reader.readline() == b"OK\n"

        # 2. 批量发送 GET 请求
        request = b"GET large_key\n" * GET_COUNT

        s.sendall(request)

        # 3. 关闭客户端发送方向
        s.shutdown(socket.SHUT_WR)

        # 4. 模拟慢客户端
        print("Client stops reading for 2 seconds")
        time.sleep(2)

        # 5. 恢复读取
        print("Client resumes reading")

        expected = value + b"\n"
        received_bytes = 0

        for i in range(GET_COUNT):
            response = reader.readline()

            assert response == expected, (
                f"Response {i} mismatch, "
                f"received={len(response)}"
            )

            received_bytes += len(response)

        # 6. 验证最终收到 EOF
        assert reader.read(1) == b""

        print(f"GET count: {GET_COUNT}")
        print(f"Received bytes: {received_bytes}")

print("TCP backpressure test PASS")