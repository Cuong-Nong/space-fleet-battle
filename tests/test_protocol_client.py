"""Acceptance checks for issue #19 against the real server and CLI clients.

1. Three clients join one team (the limit), a fourth is refused.
2. Wrong syntax / missing arguments: rejected by the client before sending,
   and rejected by the server with 200 INVALID FORMAT when sent raw.
3. The server dies abruptly: every client reports it and exits cleanly.
"""
import os
import pty
import signal
import socket
import struct
import subprocess
import tempfile
import time
from pathlib import Path

from test_client import expect

ROOT = Path(__file__).resolve().parents[1]
(REGISTER, LOGIN, CREATE_TEAM, LIST_TEAMS, LIST_MEMBERS, JOIN_REQUEST,
 INVITE_ACCEPT) = 1, 2, 4, 6, 7, 8, 11
REPAIR, OK, ERROR = 21, 25, 26


def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def wait_for_server(server, port):
    for _ in range(100):
        if server.poll() is not None:
            raise RuntimeError("Server failed to start")
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.1):
                return
        except OSError:
            time.sleep(0.02)
    raise TimeoutError("server")


class Cli:
    """One ./client process on its own pseudo-terminal."""

    def __init__(self, port):
        self.master, slave = pty.openpty()
        self.proc = subprocess.Popen([ROOT / "client", "127.0.0.1", str(port)],
                                     stdin=slave, stdout=slave, stderr=slave)
        os.close(slave)
        expect(self.master, b"> ")

    def send(self, line, reply=b"[SERVER] OK 100 OK"):
        os.write(self.master, line.encode() + b"\n")
        return expect(self.master, reply)

    def close(self):
        if self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait()
        os.close(self.master)


def raw_ask(sock, cmd, payload):
    data = payload.encode()
    sock.sendall(struct.pack("!ii", len(data), cmd) + data)
    size, reply_cmd = struct.unpack("!ii", sock.recv(8, socket.MSG_WAITALL))
    return reply_cmd, sock.recv(size, socket.MSG_WAITALL).decode() if size else ""


def case_team_of_three(clients):
    alpha, bravo, charlie, delta = clients
    for cli, name in zip(clients, ("alpha", "bravo", "charlie", "delta")):
        cli.send(f"REGISTER {name}|Demo1234")
        cli.send(f"LOGIN {name}|Demo1234")
    alpha.send("CREATE_TEAM Blue", b"[SERVER] OK 100 OK|1")
    bravo.send("JOIN_REQUEST 1")
    expect(alpha.master, b"JOIN_REQUEST|1|bravo")
    alpha.send("JOIN_APPROVE bravo|1")
    expect(bravo.master, b"JOIN_APPROVED|1")
    alpha.send("INVITE charlie")
    expect(charlie.master, b"INVITE|1|Blue")
    charlie.send("INVITE_ACCEPT 1|1")
    expect(alpha.master, b"INVITE_ACCEPTED|1|charlie")
    board = alpha.send("LIST_MEMBERS 1", b"[SERVER] OK 100 OK|alpha:leader")
    assert b"bravo" in board and b"charlie" in board, board
    alpha.send("INVITE delta", b"[SERVER] ERROR 203")
    print("PASS: 3 clients joined one team, the 4th was refused (team full)")


def case_bad_syntax(alpha, port):
    for line, message in (
        ("REPAIR -5", b"Sai cu phap. Cu phap: REPAIR"),
        ("REPAIR 0", b"Sai cu phap. Cu phap: REPAIR"),
        ("CHEST_ANSWER 0|A", b"Sai cu phap. Cu phap: CHEST_ANSWER"),
        ("LOGIN alpha", b"Sai cu phap. Cu phap: LOGIN"),
        ("ATTACK bravo", b"Sai cu phap. Cu phap: ATTACK"),
        ("JOIN_REQUEST", b"Sai cu phap. Cu phap: JOIN_REQUEST"),
        ("FLY_AWAY 1", b"Lenh khong ton tai: FLY_AWAY"),
    ):
        os.write(alpha.master, line.encode() + b"\n")
        expect(alpha.master, message)
    alpha.send("LIST_TEAMS", b"[SERVER] OK 100 OK|1:Blue:3/3")  # still connected

    # A client that skips local checks must still be stopped by the server.
    with socket.create_connection(("127.0.0.1", port), timeout=4) as sock:
        assert raw_ask(sock, LOGIN, "echo")[1].startswith("200"), "LOGIN no '|'"
        assert raw_ask(sock, LOGIN, "x" * 40 + "|pw")[1].startswith("200"), "long token"
        assert raw_ask(sock, LOGIN, "a|b|c")[1].startswith("200"), "too many fields"
        assert raw_ask(sock, REGISTER, "echo|Demo1234")[0] == OK
        assert raw_ask(sock, LOGIN, "echo|Demo1234")[0] == OK
        # Lobby commands: echo is logged in, so the state check passes and the
        # syntax check decides. (In-match commands outside a match get 207 first.)
        for cmd, payload in ((JOIN_REQUEST, "-1"), (JOIN_REQUEST, "0"),
                             (JOIN_REQUEST, "99999999999"), (LIST_MEMBERS, "abc"),
                             (CREATE_TEAM, ""), (CREATE_TEAM, "Re|d"),
                             (INVITE_ACCEPT, "1|5"), (INVITE_ACCEPT, "1"),
                             (LIST_TEAMS, "junk"), (JOIN_REQUEST, "1\x002")):
            reply = raw_ask(sock, cmd, payload)
            assert reply == (ERROR, "200 INVALID FORMAT"), (cmd, payload, reply)
        assert raw_ask(sock, REPAIR, "-5") == (ERROR, "207 INVALID STATE")
    print("PASS: bad syntax / missing args rejected by client and by server (200)")


def case_server_crash(server, clients):
    server.send_signal(signal.SIGKILL)
    server.wait(timeout=4)
    for cli in clients:
        expect(cli.master, b"Server da dong ket noi. Client thoat.")
        assert cli.proc.wait(timeout=4) == 0
    print("PASS: server killed, every client reported it and exited cleanly")


def main():
    port = free_port()
    with tempfile.TemporaryDirectory() as folder:
        Path(folder, "logs").mkdir()
        Path(folder, "data").symlink_to(ROOT / "data")
        server = subprocess.Popen([ROOT / "server", str(port)], cwd=folder,
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        clients = []
        try:
            wait_for_server(server, port)
            clients = [Cli(port) for _ in range(4)]
            case_team_of_three(clients)
            case_bad_syntax(clients[0], port)
            case_server_crash(server, clients)
        finally:
            if server.poll() is None:
                server.kill()
                server.wait()
            for cli in clients:
                cli.close()


if __name__ == "__main__":
    main()
