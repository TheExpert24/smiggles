import socket

HOST = "0.0.0.0"
PORT = 8080
DATA = bytes((i % 256 for i in range(4096)))

with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as server:
    server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    server.bind((HOST, PORT))
    server.listen(1)

    print(f"Listening on {HOST}:{PORT}", flush=True)

    conn, addr = server.accept()
    with conn:
        print("Connected:", addr, flush=True)
        conn.sendall(DATA)
        print("Sent 1024 bytes. Connection remains open.", flush=True)
        input("Press Enter to close the connection...")