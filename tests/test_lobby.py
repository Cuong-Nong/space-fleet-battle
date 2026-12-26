"""Drive the real server with six raw clients: team operations and challenge."""
import os
import socket
import struct
import subprocess
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

(REGISTER, LOGIN, LOGOUT, CREATE_TEAM, DELETE_TEAM, LIST_TEAMS, LIST_MEMBERS,
 JOIN_REQUEST, JOIN_APPROVE, INVITE, INVITE_ACCEPT, LEAVE_TEAM, KICK_MEMBER,
 CHALLENGE, CHALLENGE_ACCEPT) = range(1, 16)
BROADCAST_CHEST, STATE_UPDATE, NOTIFY, OK, ERROR = 17, 22, 24, 25, 26
ASYNC_PUSH = (NOTIFY, STATE_UPDATE, BROADCAST_CHEST)


class Player:
    def __init__(self, port, name):
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=4)
        self.ok(REGISTER, f"{name}|Demo1234", None)
        self.ok(LOGIN, f"{name}|Demo1234", None)

    def receive(self):
        size, cmd = struct.unpack("!ii", self.sock.recv(8, socket.MSG_WAITALL))
        text = self.sock.recv(size, socket.MSG_WAITALL).decode() if size else ""
        return cmd, text

    def ask(self, cmd, payload=""):
        data = payload.encode()
        self.sock.sendall(struct.pack("!ii", len(data), cmd) + data)
        while True:
            reply = self.receive()
            if reply[0] not in ASYNC_PUSH:
                return reply

    def ok(self, cmd, payload="", text="100 OK"):
        reply = self.ask(cmd, payload)
        assert reply[0] == OK and text in (None, reply[1]), (cmd, payload, reply)

    def error(self, code, cmd, payload=""):
        reply = self.ask(cmd, payload)
        assert reply[0] == ERROR and reply[1].startswith(code), (cmd, payload, reply)

    def notified(self, text):
        reply = self.receive()
        assert reply == (NOTIFY, text), (text, reply)


def scenario(port):
    a, b, c, d, e, f = [Player(port, name) for name in
                        ("alpha", "bravo", "charlie", "delta", "echo", "foxtrot")]
    a.ok(CREATE_TEAM, "Blue", "100 OK|1")
    d.ok(CREATE_TEAM, "Red", "100 OK|2")

    b.ok(JOIN_REQUEST, "1")
    a.notified("JOIN_REQUEST|1|bravo")
    a.ok(JOIN_APPROVE, "bravo|1")
    b.notified("JOIN_APPROVED|1")
    a.ok(INVITE, "charlie")
    c.notified("INVITE|1|Blue")
    c.ok(INVITE_ACCEPT, "1|1")
    a.notified("INVITE_ACCEPTED|1|charlie")
    a.error("203", INVITE, "echo")
    f.ok(LIST_TEAMS, "", "100 OK|1:Blue:3/3|2:Red:1/3")
    print("PASS: create, join, invite, three-member limit, list teams")

    a.ok(KICK_MEMBER, "charlie")
    c.notified("KICKED")
    b.notified("MEMBER_KICKED|1|charlie")
    a.ok(LEAVE_TEAM)
    b.notified("MEMBER_LEFT|1|alpha")
    b.notified("LEADER_CHANGED|1|bravo")
    b.ok(LIST_MEMBERS, "1", "100 OK|bravo:leader")
    c.ok(CREATE_TEAM, "Temp", "100 OK|3")
    c.ok(DELETE_TEAM, "3")
    print("PASS: kick, leave with leader transfer, list members, delete")

    b.ok(INVITE, "alpha")
    a.notified("INVITE|1|Blue")
    a.ok(INVITE_ACCEPT, "1|1")
    b.notified("INVITE_ACCEPTED|1|alpha")
    d.ok(INVITE, "echo")
    e.notified("INVITE|2|Red")
    e.ok(INVITE_ACCEPT, "2|1")
    d.notified("INVITE_ACCEPTED|2|echo")

    b.ok(CHALLENGE, "2")
    d.notified("CHALLENGE|1|Blue")
    d.ok(CHALLENGE_ACCEPT, "1|0")
    b.notified("CHALLENGE_REJECTED|2|Red")
    b.ok(CHALLENGE, "2")
    d.notified("CHALLENGE|1|Blue")
    d.sock.sendall(struct.pack("!ii", 3, CHALLENGE_ACCEPT) + b"1|1")
    for player in (a, b, d, e):
        player.notified("MATCH_START|1|1|2")
    assert d.receive() == (OK, "100 OK")
    for player in (a, b, d, e):
        for cmd in (LOGOUT, LEAVE_TEAM, CHALLENGE):
            player.error("207", cmd)
    c.ok(CREATE_TEAM, "Green", "100 OK|3")
    c.error("207", CHALLENGE, "1")
    print("PASS: challenge rejected, accepted, both teams locked in match")


def main():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    with tempfile.TemporaryDirectory() as folder:
        os.mkdir(Path(folder, "logs"))
        server = subprocess.Popen([ROOT / "server", str(port)], cwd=folder,
                                  stdout=subprocess.DEVNULL)
        try:
            for _ in range(200):
                assert server.poll() is None, "server failed to start"
                try:
                    socket.create_connection(("127.0.0.1", port), timeout=0.1).close()
                    break
                except OSError:
                    time.sleep(0.02)
            scenario(port)
            assert server.poll() is None, "server crashed"
        finally:
            server.terminate()
            server.wait(timeout=4)


if __name__ == "__main__":
    main()
