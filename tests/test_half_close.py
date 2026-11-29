import socket

with socket.create_connection(("127.0.0.1", 8080)) as s:
    s.settimeout(3)

    s.sendall(b"PING\nSET unfinished")
    s.shutdown(socket.SHUT_WR)

    with s.makefile("rb") as f:
        assert f.readline() == b"PONG\n"
        assert f.read() == b""

    print("PASS: half-close incomplete command")