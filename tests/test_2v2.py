"""Start the real server and four CLI sessions in a disposable directory."""
import os
import pty
import socket
import subprocess
import tempfile
import time
from pathlib import Path

from test_client import expect

ROOT = Path(__file__).resolve().parents[1]


def send(fd, command, reply=b"[SERVER] OK 100 OK"):
    os.write(fd, command.encode() + b"\n")
    return expect(fd, reply)


def run(folder):
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = str(sock.getsockname()[1])
    Path(folder, "logs").mkdir()
    Path(folder, "data").symlink_to(ROOT / "data")
    server = subprocess.Popen([ROOT / "server", port], cwd=folder)
    clients = []
    try:
        for _ in range(100):
            if server.poll() is not None:
                raise RuntimeError("Server failed to start")
            try:
                with socket.create_connection(("127.0.0.1", int(port)), timeout=0.1):
                    break
            except OSError:
                time.sleep(0.02)
        else:
            raise TimeoutError("server")
        for name in ("alpha", "bravo", "charlie", "delta"):
            master, slave = pty.openpty()
            process = subprocess.Popen([ROOT / "client", "127.0.0.1", port],
                                       stdin=slave, stdout=slave, cwd=folder)
            clients.append((process, master, slave))
            expect(master, b"=== TAI KHOAN ===")
            send(master, "LOGIN bad", b"Cu phap: LOGIN")
            send(master, f"REGISTER {name}|Demo1234")
            assert b"=== SANH ===" in send(master, f"LOGIN {name}|Demo1234")
        a, b, c, d = [master for _, master, _ in clients]
        assert b"=== DOI ===" in send(a, "CREATE_TEAM Blue")
        assert b"=== DOI ===" in send(c, "CREATE_TEAM Red")
        send(b, "JOIN_REQUEST 1")
        expect(a, b"JOIN_REQUEST|1|bravo")
        send(a, "JOIN_APPROVE bravo|1")
        expect(b, b"JOIN_APPROVED|1")
        send(c, "INVITE delta")
        expect(d, b"INVITE|2|")
        assert b"=== DOI ===" in send(d, "INVITE_ACCEPT 2|1")
        send(a, "LIST_MEMBERS 1", b"alpha:leader|bravo")
        send(c, "LIST_MEMBERS 2", b"charlie:leader|delta")
        print("PASS: four CLI sessions, two teams of two")
        os.write(a, b"CHALLENGE 2\n")
        reply = expect(a, b"[SERVER] ")
        if b"\n" not in reply.split(b"[SERVER] ")[-1]:
            reply += expect(a, b"\n")
        if b"207 INVALID STATE" in reply:
            print("BLOCKED: server rejected CHALLENGE 2 (207 INVALID STATE)")
            return 2
        assert b"[SERVER] OK" in reply, reply
        print("PASS: server accepted challenge request (match not tested)")
        return 0
    finally:
        for process, master, slave in clients:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
            os.close(master)
            os.close(slave)
        server.terminate()
        server.wait(timeout=4)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        raise SystemExit(run(folder))
