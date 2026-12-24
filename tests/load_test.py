#!/usr/bin/env python3
"""Load test for the Space Fleet Battle server (issue #21).

Opens many TCP connections at once and drives every one of them through the
real game flow:

    REGISTER -> LOGIN -> CREATE_TEAM / JOIN_REQUEST / JOIN_APPROVE
             -> CHALLENGE / CHALLENGE_ACCEPT -> ATTACK, REPAIR, CHEST_ANSWER
             (and BUY_ITEM for 30mm ammo once the ammo runs out and chests paid)

Each client sends one request at a time and waits for its 100/2xx reply
(sequential per client), while all matches and all players run in parallel.
At the end it prints the reply codes, latency (avg / p95 / max) and timeouts
of every command, then checks that the server is still running and still
answers a fresh connection, which catches deadlocks and hangs.

The exit code is 0 only when there was no timeout, no lost connection and no
unexpected reply code. Game outcomes such as "out of ammo" or "chest already
opened" are normal under load and are listed in EXPECTED below.

Usage, from the repository root after `make all`:
    python3 -B tests/load_test.py
    python3 -B tests/load_test.py --fast-chest --matches 8 --duration 10
    python3 -B tests/load_test.py --host 127.0.0.1 --port 8080
Only the Python 3 standard library is used.
"""
import argparse
import os
import queue
import random
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# Command codes, same order as CommandType in src/protocol.h.
REGISTER, LOGIN = 1, 2
CREATE_TEAM, JOIN_REQUEST, JOIN_APPROVE = 4, 8, 9
CHALLENGE, CHALLENGE_ACCEPT = 14, 15
BROADCAST_CHEST, CHEST_ANSWER, BUY_ITEM, ATTACK, REPAIR = 17, 18, 19, 20, 21
STATE_UPDATE, GAME_OVER, NOTIFY, OK, ERROR = 22, 23, 24, 25, 26
NAMES = {
    REGISTER: "REGISTER", LOGIN: "LOGIN", CREATE_TEAM: "CREATE_TEAM",
    JOIN_REQUEST: "JOIN_REQUEST", JOIN_APPROVE: "JOIN_APPROVE",
    CHALLENGE: "CHALLENGE", CHALLENGE_ACCEPT: "CHALLENGE_ACCEPT",
    CHEST_ANSWER: "CHEST_ANSWER", BUY_ITEM: "BUY_ITEM", ATTACK: "ATTACK", REPAIR: "REPAIR",
}
ITEM_AMMO_30MM = 1  # 100 coin for 50 rounds of the 30mm cannon
MAX_PAYLOAD = 1024  # MAX_LEN in src/protocol.h
MAX_MATCHES = 16    # MAX_MATCHES in src/game_logic.h
MAX_TEAMS = 20      # MAX_TEAMS in src/team.h
TEAM_SIZE = 3       # TEAM_SIZE in src/game_logic.h
# Every match needs two teams, so the team table is the real limit (10 matches).
MAX_LOAD_MATCHES = min(MAX_MATCHES, MAX_TEAMS // 2)
PASSWORD = "Load1234"

# Reply codes that are normal game outcomes. Every other command must get 100.
EXPECTED = {
    ATTACK: {"100", "207"},               # 207: out of ammo, ship destroyed, match over
    REPAIR: {"100", "206", "207"},        # 206: no coin yet, 207: HP full or ship destroyed
    BUY_ITEM: {"100", "206", "207"},      # 206: coin spent meanwhile, 207: ship destroyed
    CHEST_ANSWER: {"100", "203", "207"},  # 207: someone else opened the chest first
}


class Stats:
    """Thread-safe counters shared by every client."""

    def __init__(self):
        self.lock = threading.Lock()
        self.latency = {}
        self.codes = {}
        self.timeouts = {}
        self.problems = []
        self.chests_seen = 0

    def record(self, cmd, code, seconds):
        with self.lock:
            self.latency.setdefault(cmd, []).append(seconds)
            per_cmd = self.codes.setdefault(cmd, {})
            per_cmd[code] = per_cmd.get(code, 0) + 1

    def timeout(self, cmd):
        with self.lock:
            self.timeouts[cmd] = self.timeouts.get(cmd, 0) + 1

    def problem(self, text):
        with self.lock:
            self.problems.append(text)

    def chest(self):
        with self.lock:
            self.chests_seen += 1


class SetupError(Exception):
    pass


class Client:
    """One TCP connection: a reader thread splits replies from pushed events."""

    def __init__(self, host, port, name, stats, timeout):
        self.name = name
        self.stats = stats
        self.timeout = timeout
        self.broken = False
        self.coin = 0  # own coin, taken from STATE_UPDATE
        self.replies = queue.Queue()
        self.events = queue.Queue()
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.settimeout(None)
        threading.Thread(target=self._read_loop, daemon=True).start()

    def _recv_exact(self, size):
        data = b""
        while len(data) < size:
            chunk = self.sock.recv(size - len(data))
            if not chunk:
                raise ConnectionError("server closed the connection")
            data += chunk
        return data

    def _read_loop(self):
        try:
            while True:
                size, cmd = struct.unpack("!ii", self._recv_exact(8))
                if size < 0 or size > MAX_PAYLOAD:
                    self.stats.problem(f"{self.name}: payload_len khong hop le {size}")
                    return
                text = self._recv_exact(size).decode(errors="replace") if size else ""
                target = self.replies if cmd in (OK, ERROR) else self.events
                target.put((cmd, text))
        except (OSError, ConnectionError):
            pass
        finally:
            self.replies.put(None)
            self.events.put(None)

    def request(self, cmd, payload=""):
        """Send one request and wait for its reply; returns (cmd, text) or None."""
        if self.broken:
            return None
        data = payload.encode()
        start = time.monotonic()
        try:
            self.sock.sendall(struct.pack("!ii", len(data), cmd) + data)
        except OSError as exc:
            self.broken = True
            self.stats.problem(f"{self.name}: gui {NAMES[cmd]} that bai ({exc})")
            return None
        try:
            reply = self.replies.get(timeout=self.timeout)
        except queue.Empty:
            # A late reply would be matched with the next request, so stop using this client.
            self.broken = True
            self.stats.timeout(cmd)
            self.stats.problem(f"{self.name}: {NAMES[cmd]} {payload!r} timeout sau {self.timeout}s")
            return None
        if reply is None:
            self.broken = True
            self.stats.problem(f"{self.name}: mat ket noi khi cho tra loi {NAMES[cmd]}")
            return None
        code = reply[1][:3]
        self.stats.record(cmd, code, time.monotonic() - start)
        if code not in EXPECTED.get(cmd, {"100"}):
            self.stats.problem(f"{self.name}: {NAMES[cmd]} {payload!r} -> {reply[1]!r}")
        return reply

    def must_ok(self, cmd, payload=""):
        reply = self.request(cmd, payload)
        if reply is None or not reply[1].startswith("100"):
            raise SetupError(f"{self.name}: {NAMES[cmd]} {payload!r} that bai")
        return reply[1]

    def wait_notify(self, prefix):
        """Wait for a NOTIFY that starts with prefix, skipping other pushed packets."""
        deadline = time.monotonic() + self.timeout
        while True:
            left = deadline - time.monotonic()
            try:
                event = self.events.get(timeout=max(left, 0))
            except queue.Empty:
                self.stats.problem(f"{self.name}: khong nhan duoc NOTIFY {prefix!r}")
                raise SetupError(prefix) from None
            if event is None:
                self.broken = True
                self.stats.problem(f"{self.name}: mat ket noi khi cho NOTIFY {prefix!r}")
                raise SetupError(prefix)
            if event[0] == NOTIFY and event[1].startswith(prefix):
                return event[1]

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


def setup_group(index, host, port, args, stats, tag):
    """Log in two teams, fill them and start their match. Returns the clients or None."""
    sides = [[f"lt{tag}_{index}_{side}{i}" for i in range(args.team_size)] for side in "ab"]
    teams = []
    try:
        for names in sides:
            teams.append([])
            for name in names:  # one by one, so a failed connect still closes the others
                teams[-1].append(Client(host, port, name, stats, args.timeout))
        everyone = teams[0] + teams[1]
        for client in everyone:
            client.must_ok(REGISTER, f"{client.name}|{PASSWORD}")
            client.must_ok(LOGIN, f"{client.name}|{PASSWORD}")

        team_ids = []
        for side, members in zip("ab", teams):
            leader = members[0]
            team_id = int(leader.must_ok(CREATE_TEAM, f"Load{tag}{index}{side}").split("|")[1])
            for member in members[1:]:
                member.must_ok(JOIN_REQUEST, str(team_id))
                leader.wait_notify(f"JOIN_REQUEST|{team_id}|{member.name}")
                leader.must_ok(JOIN_APPROVE, f"{member.name}|1")
                member.wait_notify(f"JOIN_APPROVED|{team_id}")
            team_ids.append(team_id)

        teams[0][0].must_ok(CHALLENGE, str(team_ids[1]))
        teams[1][0].wait_notify(f"CHALLENGE|{team_ids[0]}|")
        teams[1][0].must_ok(CHALLENGE_ACCEPT, f"{team_ids[0]}|1")
        for client in everyone:
            client.wait_notify("MATCH_START|")
        return teams
    except (OSError, SetupError, IndexError, ValueError) as exc:
        stats.problem(f"tran {index}: chuan bi that bai ({exc})")
        for client in (c for members in teams for c in members):
            client.close()
        return None


def handle_events(client, questions, stats):
    """Track own coin, answer pushed chests. Returns True when the match is over."""
    while True:
        try:
            event = client.events.get_nowait()
        except queue.Empty:
            return False
        if event is None:
            client.broken = True
            stats.problem(f"{client.name}: server dong ket noi giua tran")
            return True
        cmd, text = event
        if cmd == GAME_OVER:
            return True
        if cmd == STATE_UPDATE:
            # "username|hp|armor|coin|..." (one packet per ship)
            fields = text.split("|")
            if len(fields) >= 4 and fields[0] == client.name and fields[3].isdigit():
                client.coin = int(fields[3])
        elif cmd == BROADCAST_CHEST:
            stats.chest()
            chest_id = text.split("|", 1)[0]
            client.request(CHEST_ANSWER, f"{chest_id}|{questions.get(chest_id, 'khong biet')}")


def play(client, enemies, questions, deadline, args, stats, seed):
    """In-match loop of one player: fire 30mm, buy ammo with chest coin, repair, answer chests."""
    rng = random.Random(seed)
    out_of_ammo = False
    turn = 0
    while time.monotonic() < deadline and not client.broken:
        if handle_events(client, questions, stats):
            return
        if out_of_ammo and client.coin >= 100:
            reply = client.request(BUY_ITEM, str(ITEM_AMMO_30MM))
            out_of_ammo = not (reply is not None and reply[1].startswith("100"))
        if not out_of_ammo:
            reply = client.request(ATTACK, f"{rng.choice(enemies)}|1")
            out_of_ammo = reply is not None and "OUT OF AMMO" in reply[1]
        if turn % 4 == 3:
            client.request(REPAIR, "50")
        turn += 1
        # Without ammo there is little to do: slow down instead of flooding REPAIR.
        time.sleep(args.think * (10 if out_of_ammo else 1))


def load_questions(path):
    answers = {}
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        fields = line.split("|")
        if len(fields) >= 4:
            answers[fields[0]] = fields[3]
    return answers


def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def start_server(args, folder):
    binary = Path(args.server) if args.server else ROOT / "server"
    if args.fast_chest:
        # Same sources as `make server`, with chests every 1-2 s instead of 15-25 s.
        binary = Path(folder, "server_fast_chest")
        sources = [str(p) for p in sorted((ROOT / "src").glob("*.c"))
                   if p.name != "client.c" and not p.name.startswith("test_")]
        subprocess.run(["gcc", "-std=gnu11", "-Wall", "-Wextra", "-g", "-pthread",
                        "-DCHEST_MIN_SEC=1", "-DCHEST_MAX_SEC=2", "-I", str(ROOT / "src"),
                        *sources, "-o", str(binary)], check=True)
    if not binary.exists():
        sys.exit(f"Khong tim thay {binary}; hay chay `make all` truoc")
    os.mkdir(Path(folder, "logs"))
    os.mkdir(Path(folder, "data"))
    shutil.copy(ROOT / "data" / "questions.txt", Path(folder, "data"))
    port = free_port()
    server = subprocess.Popen([str(binary), str(port)], cwd=folder,
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for _ in range(200):
        if server.poll() is not None:
            sys.exit("Server khong khoi dong duoc")
        try:
            socket.create_connection(("127.0.0.1", port), timeout=0.1).close()
            return server, port
        except OSError:
            time.sleep(0.02)
    server.kill()
    sys.exit("Server khong mo cong kip thoi")


def percentile(values, fraction):
    ordered = sorted(values)
    return ordered[min(len(ordered) - 1, int(fraction * (len(ordered) - 1) + 0.5))]


def print_report(stats, args, elapsed, health):
    print("\n== KET QUA LOAD TEST ==")
    print(f"Client: {args.matches * 2 * args.team_size} ({args.matches} tran x 2 doi x "
          f"{args.team_size}), thoi gian trong tran: {args.duration:.1f}s, timeout: {args.timeout:.1f}s")
    print(f"{'Lenh':<17}{'Gui':>6}{'100':>6}  {'Ma khac':<22}{'Timeout':>8}"
          f"{'TB ms':>8}{'p95 ms':>8}{'Max ms':>8}")
    total = 0
    for cmd, name in NAMES.items():
        codes = stats.codes.get(cmd, {})
        sent = sum(codes.values()) + stats.timeouts.get(cmd, 0)
        if sent == 0:
            continue
        total += sent
        times = [t * 1000 for t in stats.latency.get(cmd, [])] or [0.0]
        other = ", ".join(f"{code}x{count}" for code, count in sorted(codes.items()) if code != "100")
        print(f"{name:<17}{sent:>6}{codes.get('100', 0):>6}  {other or '-':<22}"
              f"{stats.timeouts.get(cmd, 0):>8}{sum(times) / len(times):>8.1f}"
              f"{percentile(times, 0.95):>8.1f}{max(times):>8.1f}")
    unexpected = len(stats.problems)
    rate = 100.0 * unexpected / total if total else 0.0
    print(f"Tong: {total} yeu cau trong {elapsed:.1f}s ({total / elapsed:.0f} yeu cau/giay)")
    print(f"Ruong: thay {stats.chests_seen} lan, mo duoc {stats.codes.get(CHEST_ANSWER, {}).get('100', 0)} lan")
    print(f"Loi ngoai du kien (ke ca timeout, mat ket noi): {unexpected} ({rate:.2f}%)")
    print(f"Server sau tai: {health}")
    for text in stats.problems[:15]:
        print(f"  - {text}")
    if unexpected > 15:
        print(f"  ... va {unexpected - 15} loi khac")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, help="dung server dang chay thay vi tu khoi dong")
    parser.add_argument("--server", help="duong dan file server (mac dinh ./server)")
    parser.add_argument("--fast-chest", action="store_true",
                        help="tu bien dich server tha ruong moi 1-2 giay")
    parser.add_argument("--matches", type=int, default=4,
                        help=f"so tran dong thoi (1-{MAX_LOAD_MATCHES})")
    parser.add_argument("--team-size", type=int, default=TEAM_SIZE, help=f"so nguoi moi doi (1-{TEAM_SIZE})")
    parser.add_argument("--duration", type=float, default=30.0, help="so giay danh nhau trong tran")
    parser.add_argument("--timeout", type=float, default=5.0, help="so giay cho moi phan hoi")
    parser.add_argument("--think", type=float, default=0.02, help="so giay nghi giua hai lenh")
    parser.add_argument("--seed", type=int, default=None)
    args = parser.parse_args()
    if not 1 <= args.matches <= MAX_LOAD_MATCHES or not 1 <= args.team_size <= TEAM_SIZE:
        parser.error(f"--matches phai trong 1-{MAX_LOAD_MATCHES}, --team-size trong 1-{TEAM_SIZE}")

    rng = random.Random(args.seed)
    tag = f"{rng.randrange(16 ** 4):04x}"  # keeps usernames unique on a long-running server
    questions = load_questions(ROOT / "data" / "questions.txt")
    stats = Stats()
    folder = tempfile.mkdtemp(prefix="sfb_load_")
    server = None
    try:
        if args.port is None:
            server, port = start_server(args, folder)
            host = "127.0.0.1"
        else:
            host, port = args.host, args.port

        started = time.monotonic()
        groups = [None] * args.matches

        def run_setup(i):
            groups[i] = setup_group(i, host, port, args, stats, tag)

        threads = [threading.Thread(target=run_setup, args=(i,)) for i in range(args.matches)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()
        ready = [teams for teams in groups if teams is not None]
        print(f"{len(ready)}/{args.matches} tran da bat dau sau {time.monotonic() - started:.2f}s")

        deadline = time.monotonic() + args.duration
        players = []
        for teams in ready:
            for side, members in enumerate(teams):
                enemies = [c.name for c in teams[1 - side]]
                for client in members:
                    players.append(threading.Thread(
                        target=play,
                        args=(client, enemies, questions, deadline, args, stats, rng.random())))
        for thread in players:
            thread.start()
        for thread in players:
            thread.join(args.duration + 10 * args.timeout)
        if any(thread.is_alive() for thread in players):
            stats.problem("co client bi treo qua thoi gian cho phep (nghi deadlock)")

        # Deadlock check: a brand-new connection must still be served quickly.
        health = "khong tra loi"
        try:
            probe = Client(host, port, f"lt{tag}_probe", Stats(), args.timeout)
            probe_start = time.monotonic()
            if probe.request(REGISTER, f"{probe.name}|{PASSWORD}") is not None:
                health = f"van phuc vu ket noi moi ({(time.monotonic() - probe_start) * 1000:.1f} ms)"
            probe.close()
        except OSError as exc:
            health = f"khong ket noi duoc ({exc})"
        if server is not None and server.poll() is not None:
            health = f"da dung voi ma {server.returncode}"
        if not health.startswith("van phuc vu"):
            stats.problem(f"server sau tai: {health}")

        for teams in ready:
            for client in teams[0] + teams[1]:
                client.close()
        print_report(stats, args, time.monotonic() - started, health)
        ok = not stats.problems and len(ready) == args.matches
        print("KET QUA:", "PASS" if ok else "FAIL")
        return 0 if ok else 1
    finally:
        if server is not None and server.poll() is None:
            server.terminate()
            try:
                server.wait(timeout=4)
            except subprocess.TimeoutExpired:
                server.kill()
        shutil.rmtree(folder, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
