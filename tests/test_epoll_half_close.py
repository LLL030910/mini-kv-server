import socket

with socket.create_connection(("127.0.0.1", 8080),
                              timeout=3) as client:

    client.sendall(b"PING\nPING\nPING\n")

    # 关闭发送方向，但保留接收方向
    client.shutdown(socket.SHUT_WR)

    result = bytearray()

    while True:
        data = client.recv(4096)

        if not data:
            break

        result.extend(data)

    print("Received:", repr(bytes(result)))

    assert result == b"PONG\nPONG\nPONG\n"

    print("PASS: half close")