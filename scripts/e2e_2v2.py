#!/usr/bin/env python3
"""
Công cụ kiểm thử E2E 2v2 cho game Phi đội không gian (công cụ kiểm thử, ngoài phạm vi bài giảng).

Hướng dẫn chạy:
  1) Biên dịch server bằng `make all` (hoặc biên dịch bản thả rương nhanh với -DCHEST_MIN_SEC=2 -DCHEST_MAX_SEC=4):
     gcc -std=gnu11 -Wall -Wextra -g -pthread -DCHEST_MIN_SEC=2 -DCHEST_MAX_SEC=4 -Isrc src/server.c src/server_net.c src/protocol.c src/auth.c src/session_manager.c src/team.c src/game_logic.c src/shop.c src/chest.c src/combat.c src/logger.c -o /tmp/server_fast_chest
  2) Chạy server: ./server 9000 (hoặc /tmp/server_fast_chest 9000)
  3) Chạy script: python3 scripts/e2e_2v2.py 127.0.0.1 9000
"""

from pathlib import Path
import random
import select
import socket
import struct
import sys
import time

# Mã lệnh khớp chính xác với enum CommandType trong src/protocol.h
CMD_REGISTER = 1
CMD_LOGIN = 2
CMD_LOGOUT = 3
CMD_CREATE_TEAM = 4
CMD_DELETE_TEAM = 5
CMD_LIST_TEAMS = 6
CMD_LIST_MEMBERS = 7
CMD_JOIN_REQUEST = 8
CMD_JOIN_APPROVE = 9
CMD_INVITE = 10
CMD_INVITE_ACCEPT = 11
CMD_LEAVE_TEAM = 12
CMD_KICK_MEMBER = 13
CMD_CHALLENGE = 14
CMD_CHALLENGE_ACCEPT = 15
CMD_START_GAME = 16
CMD_BROADCAST_CHEST = 17
CMD_CHEST_ANSWER = 18
CMD_BUY_ITEM = 19
CMD_ATTACK = 20
CMD_REPAIR = 21
CMD_STATE_UPDATE = 22
CMD_GAME_OVER = 23
CMD_NOTIFY = 24
CMD_OK = 25
CMD_ERROR = 26

CMD_NAMES = {
    CMD_REGISTER: "CMD_REGISTER",
    CMD_LOGIN: "CMD_LOGIN",
    CMD_LOGOUT: "CMD_LOGOUT",
    CMD_CREATE_TEAM: "CMD_CREATE_TEAM",
    CMD_DELETE_TEAM: "CMD_DELETE_TEAM",
    CMD_LIST_TEAMS: "CMD_LIST_TEAMS",
    CMD_LIST_MEMBERS: "CMD_LIST_MEMBERS",
    CMD_JOIN_REQUEST: "CMD_JOIN_REQUEST",
    CMD_JOIN_APPROVE: "CMD_JOIN_APPROVE",
    CMD_INVITE: "CMD_INVITE",
    CMD_INVITE_ACCEPT: "CMD_INVITE_ACCEPT",
    CMD_LEAVE_TEAM: "CMD_LEAVE_TEAM",
    CMD_KICK_MEMBER: "CMD_KICK_MEMBER",
    CMD_CHALLENGE: "CMD_CHALLENGE",
    CMD_CHALLENGE_ACCEPT: "CMD_CHALLENGE_ACCEPT",
    CMD_START_GAME: "CMD_START_GAME",
    CMD_BROADCAST_CHEST: "CMD_BROADCAST_CHEST",
    CMD_CHEST_ANSWER: "CMD_CHEST_ANSWER",
    CMD_BUY_ITEM: "CMD_BUY_ITEM",
    CMD_ATTACK: "CMD_ATTACK",
    CMD_REPAIR: "CMD_REPAIR",
    CMD_STATE_UPDATE: "CMD_STATE_UPDATE",
    CMD_GAME_OVER: "CMD_GAME_OVER",
    CMD_NOTIFY: "CMD_NOTIFY",
    CMD_OK: "CMD_OK",
    CMD_ERROR: "CMD_ERROR",
}

# Mã vật phẩm khớp src/shop.h
ITEM_AMMO_30MM = 1      # 100 coin -> +50 đạn pháo 30mm
ITEM_LASER_CANNON = 2   # 1000 coin -> trang bị pháo laze (100 DMG/phát)
ITEM_LASER_BATTERY = 3  # 100 coin -> +10 phát bắn laze
ITEM_MISSILE = 4        # 2000 coin -> +1 tên lửa (800 DMG)
ITEM_BASIC_ARMOR = 5    # 1000 coin -> +500 giáp
ITEM_HEAVY_ARMOR = 6    # 2000 coin -> +1500 giáp

HEADER_FMT = "!ii"
HEADER_SIZE = struct.calcsize(HEADER_FMT)


def cmd_name(cmd: int) -> str:
    return CMD_NAMES.get(cmd, f"CMD_UNKNOWN({cmd})")


def load_question_answers() -> dict[int, str]:
    """Đọc đáp án câu hỏi kho báu từ data/questions.txt theo chest_id."""
    candidates = [
        Path("data/questions.txt"),
        Path(__file__).resolve().parents[1] / "data" / "questions.txt",
    ]
    qpath = None
    for p in candidates:
        if p.is_file():
            qpath = p
            break
    if qpath is None:
        raise FileNotFoundError("Khong tim thay data/questions.txt")

    answers: dict[int, str] = {}
    for raw in qpath.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line:
            continue
        parts = line.split("|")
        if len(parts) >= 4:
            answers[int(parts[0])] = parts[3]
    return answers


def parse_state_update(payload: str) -> dict | None:
    """
    Phân tích CMD_STATE_UPDATE:
    - 11 trường mới: username|hp|armor|coin|team_id|is_dead|ammo30|laser_shots|missiles|armor1|armor2
    - 4 trường cũ:   username|hp|armor|coin
    """
    parts = payload.split("|")
    if len(parts) >= 11:
        try:
            return {
                "username": parts[0],
                "hp": int(parts[1]),
                "armor": int(parts[2]),
                "coin": int(parts[3]),
                "team_id": int(parts[4]),
                "is_dead": int(parts[5]),
                "ammo30": int(parts[6]),
                "laser_shots": int(parts[7]),
                "missiles": int(parts[8]),
                "armor1": int(parts[9]),
                "armor2": int(parts[10]),
            }
        except ValueError:
            return None
    if len(parts) == 4:
        try:
            return {
                "username": parts[0],
                "hp": int(parts[1]),
                "armor": int(parts[2]),
                "coin": int(parts[3]),
            }
        except ValueError:
            return None
    return None


class TestClient:
    def __init__(self, host: str, port: int, username: str, password: str):
        self.username = username
        self.password = password
        self.sock = socket.create_connection((host, port), timeout=10.0)
        self.states: dict[str, dict] = {}
        self.state_updates_received = 0
        self.chests_seen: list[tuple[int, str, str]] = []
        self.notifies: list[str] = []
        self.game_over_winner: str | None = None

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass

    def send(self, cmd: int, payload: str = "") -> None:
        data = payload.encode("utf-8")
        pkt = struct.pack(HEADER_FMT, len(data), cmd) + data
        self.sock.sendall(pkt)

    def _recv_exact(self, n: int, timeout: float) -> bytes:
        buf = bytearray()
        deadline = time.monotonic() + timeout
        while len(buf) < n:
            rem = deadline - time.monotonic()
            if rem <= 0:
                raise TimeoutError(f"{self.username}: het gio cho du lieu ({len(buf)}/{n} byte)")
            rlist, _, _ = select.select([self.sock], [], [], rem)
            if not rlist:
                raise TimeoutError(f"{self.username}: het gio cho socket")
            chunk = self.sock.recv(n - len(buf))
            if not chunk:
                raise ConnectionError(f"{self.username}: server da dong ket noi")
            buf.extend(chunk)
        return bytes(buf)

    def recv_packet(self, timeout: float = 5.0) -> tuple[int, str]:
        hdr = self._recv_exact(HEADER_SIZE, timeout)
        plen, cmd = struct.unpack(HEADER_FMT, hdr)
        payload = self._recv_exact(plen, timeout).decode("utf-8", errors="replace") if plen > 0 else ""
        print(f"  [{self.username} <- {cmd_name(cmd)}] {payload}")
        self._record_async(cmd, payload)
        return cmd, payload

    def _record_async(self, cmd: int, payload: str) -> None:
        if cmd == CMD_STATE_UPDATE:
            self.state_updates_received += 1
            parsed = parse_state_update(payload)
            if parsed is not None:
                self.states[parsed["username"]] = parsed
        elif cmd == CMD_BROADCAST_CHEST:
            parts = payload.split("|", 2)
            if len(parts) == 3 and parts[0].isdigit():
                self.chests_seen.append((int(parts[0]), parts[1], parts[2]))
        elif cmd == CMD_NOTIFY:
            self.notifies.append(payload)
        elif cmd == CMD_GAME_OVER:
            self.game_over_winner = payload.strip()

    def drain(self, wait_sec: float = 0.15) -> None:
        deadline = time.monotonic() + wait_sec
        while True:
            rem = deadline - time.monotonic()
            if rem <= 0:
                break
            rlist, _, _ = select.select([self.sock], [], [], rem)
            if not rlist:
                break
            self.recv_packet(timeout=1.0)

    def request(self, cmd: int, payload: str = "", timeout: float = 5.0) -> tuple[int, str]:
        self.send(cmd, payload)
        deadline = time.monotonic() + timeout
        while True:
            rem = deadline - time.monotonic()
            if rem <= 0:
                raise TimeoutError(f"{self.username}: khong nhan duoc OK/ERROR cho {cmd_name(cmd)}")
            rcmd, rpayload = self.recv_packet(timeout=rem)
            if rcmd in (CMD_OK, CMD_ERROR):
                return rcmd, rpayload

    def wait_notify_prefix(self, prefix: str, timeout: float = 5.0) -> str:
        for msg in self.notifies:
            if msg.startswith(prefix):
                self.notifies.remove(msg)
                return msg
        deadline = time.monotonic() + timeout
        while True:
            rem = deadline - time.monotonic()
            if rem <= 0:
                raise TimeoutError(f"{self.username}: khong nhan duoc NOTIFY '{prefix}'")
            rcmd, rpayload = self.recv_packet(timeout=rem)
            if rcmd == CMD_NOTIFY and rpayload.startswith(prefix):
                self.notifies.remove(rpayload)
                return rpayload


def wait_next_chest(clients: list[TestClient], timeout: float = 35.0) -> tuple[int, str, str]:
    """Chờ rương mới (CMD_BROADCAST_CHEST) xuất hiện và đồng bộ tới mọi client."""
    # Kiểm tra xem đã có rương nào được nhận trước đó trong hàng đợi của client[0] chưa
    if clients[0].chests_seen:
        chest = clients[0].chests_seen.pop(0)
        for c in clients[1:]:
            deadline = time.monotonic() + 3.0
            while not c.chests_seen and time.monotonic() < deadline:
                c.drain(0.1)
            if c.chests_seen:
                c.chests_seen.pop(0)
        return chest

    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        rem = min(0.25, max(0.01, deadline - time.monotonic()))
        rlist, _, _ = select.select([c.sock for c in clients], [], [], rem)
        for sock in rlist:
            client = next(c for c in clients if c.sock is sock)
            client.recv_packet(timeout=1.0)
        if all(len(c.chests_seen) > 0 for c in clients):
            chest = clients[0].chests_seen.pop(0)
            for c in clients[1:]:
                c.chests_seen.pop(0)
            return chest
    raise TimeoutError("Het gio cho CMD_BROADCAST_CHEST tu server")


def drain_all(clients: list[TestClient], wait_sec: float = 0.2) -> None:
    deadline = time.monotonic() + wait_sec
    while time.monotonic() < deadline:
        rem = max(0.01, deadline - time.monotonic())
        rlist, _, _ = select.select([c.sock for c in clients], [], [], rem)
        if not rlist:
            break
        for sock in rlist:
            client = next(c for c in clients if c.sock is sock)
            client.recv_packet(timeout=1.0)


class MilestoneTracker:
    def __init__(self) -> None:
        self.results: list[tuple[str, str, str]] = []

    def record(self, status: str, name: str, detail: str = "") -> None:
        self.results.append((status, name, detail))
        suffix = f" ({detail})" if detail else ""
        print(f"[{status}] {name}{suffix}")

    def summary(self) -> int:
        print("\n=== TONG KET MOC E2E 2v2 ===")
        fails = 0
        for status, name, detail in self.results:
            suffix = f" - {detail}" if detail else ""
            print(f"  [{status}] {name}{suffix}")
            if status == "FAIL":
                fails += 1
        return 1 if fails > 0 else 0


def main() -> int:
    if len(sys.argv) != 3:
        print(f"Cach dung: {sys.argv[0]} <host> <port>", file=sys.stderr)
        return 2

    host = sys.argv[1]
    port = int(sys.argv[2])
    answers = load_question_answers()
    suffix = f"{random.randint(1000, 9999)}"
    tracker = MilestoneTracker()
    clients: list[TestClient] = []

    try:
        print(f"=== Ket noi 4 client toi {host}:{port} (suffix={suffix}) ===")
        for idx in range(1, 5):
            c = TestClient(host, port, f"u{idx}_{suffix}", "Pass1234")
            clients.append(c)
            rcmd, rbody = c.request(CMD_REGISTER, f"{c.username}|{c.password}")
            if rcmd != CMD_OK:
                raise RuntimeError(f"Dang ky {c.username} that bai: {rbody}")
            rcmd, rbody = c.request(CMD_LOGIN, f"{c.username}|{c.password}")
            if rcmd != CMD_OK:
                raise RuntimeError(f"Dang nhap {c.username} that bai: {rbody}")

        u1, u2, u3, u4 = clients

        # Tạo đội A (u1 trưởng, u2 thành viên) và đội B (u3 trưởng, u4 thành viên)
        print("\n=== Tao 2 doi (Team A & Team B) ===")
        rcmd, rbody = u1.request(CMD_CREATE_TEAM, f"TeamA_{suffix}")
        if rcmd != CMD_OK or "|" not in rbody:
            raise RuntimeError(f"u1 tao doi A that bai: {rbody}")
        team_a = rbody.split("|", 1)[1].strip()

        rcmd, rbody = u2.request(CMD_JOIN_REQUEST, team_a)
        if rcmd != CMD_OK:
            raise RuntimeError(f"u2 xin vao doi A that bai: {rbody}")
        u1.wait_notify_prefix(f"JOIN_REQUEST|{team_a}|{u2.username}")
        rcmd, rbody = u1.request(CMD_JOIN_APPROVE, f"{u2.username}|1")
        if rcmd != CMD_OK:
            raise RuntimeError(f"u1 duyet u2 that bai: {rbody}")
        u2.wait_notify_prefix(f"JOIN_APPROVED|{team_a}")

        rcmd, rbody = u3.request(CMD_CREATE_TEAM, f"TeamB_{suffix}")
        if rcmd != CMD_OK or "|" not in rbody:
            raise RuntimeError(f"u3 tao doi B that bai: {rbody}")
        team_b = rbody.split("|", 1)[1].strip()

        rcmd, rbody = u4.request(CMD_JOIN_REQUEST, team_b)
        if rcmd != CMD_OK:
            raise RuntimeError(f"u4 xin vao doi B that bai: {rbody}")
        u3.wait_notify_prefix(f"JOIN_REQUEST|{team_b}|{u4.username}")
        rcmd, rbody = u3.request(CMD_JOIN_APPROVE, f"{u4.username}|1")
        if rcmd != CMD_OK:
            raise RuntimeError(f"u3 duyet u4 that bai: {rbody}")
        u4.wait_notify_prefix(f"JOIN_APPROVED|{team_b}")

        # 1. Tạo trận bằng luồng thách đấu thật: CMD_CHALLENGE <target_team_id> -> CMD_CHALLENGE_ACCEPT <challenger_team_id>|1
        print(f"\n=== Tao tran bang CMD_CHALLENGE {team_b} & CMD_CHALLENGE_ACCEPT {team_a}|1 ===")
        rcmd, rbody = u1.request(CMD_CHALLENGE, team_b)
        if rcmd != CMD_OK:
            tracker.record("FAIL", "Tao tran", f"CMD_CHALLENGE {team_b} -> {rbody}")
            return tracker.summary()
        u3.wait_notify_prefix(f"CHALLENGE|{team_a}|")
        rcmd, rbody = u3.request(CMD_CHALLENGE_ACCEPT, f"{team_a}|1")
        match_start_ok = True
        for client in clients:
            try:
                client.wait_notify_prefix("MATCH_START|")
            except TimeoutError:
                match_start_ok = False
        drain_all(clients, 0.4)
        if rcmd == CMD_OK and rbody == "100 OK" and match_start_ok:
            tracker.record("PASS", "Tao tran", f"team {team_a} vs team {team_b}")
        else:
            tracker.record("FAIL", "Tao tran", f"CMD_CHALLENGE_ACCEPT -> {rbody}, match_start={match_start_ok}")
            return tracker.summary()

        # 2. Kiểm tra nhận CMD_STATE_UPDATE đầu trận
        if all(c.state_updates_received >= 4 and len(c.states) == 4 for c in clients):
            tracker.record("PASS", "Nhan STATE_UPDATE", f"moi client nhan >= 4 goi, du 4 tau")
        else:
            counts = [c.state_updates_received for c in clients]
            tracker.record("FAIL", "Nhan STATE_UPDATE", f"so goi moi client={counts}")

        # 3. Chờ rương đầu tiên, gửi CMD_CHEST_ANSWER từ cả 2 phía để kiểm tra chỉ 1 người nhận coin
        print("\n=== Cho ruong kho bau dau tien & tranh mo ruong tu 2 phia ===")
        chest_id, ctype, _ = wait_next_chest(clients)
        ans = answers.get(chest_id)
        if ans is None:
            tracker.record("SKIP", "Ruong chi mo mot lan", f"khong co dap an cho chest_id={chest_id}")
        else:
            # Gửi gần đồng thời từ đội A (u1) và đội B (u3)
            u1.send(CMD_CHEST_ANSWER, f"{chest_id}|{ans}")
            u3.send(CMD_CHEST_ANSWER, f"{chest_id}|{ans}")

            def read_reply(client: TestClient) -> tuple[int, str]:
                deadline = time.monotonic() + 5.0
                while time.monotonic() < deadline:
                    rc, rp = client.recv_packet(timeout=max(0.1, deadline - time.monotonic()))
                    if rc in (CMD_OK, CMD_ERROR):
                        return rc, rp
                raise TimeoutError(f"{client.username}: khong nhan phan hoi CHEST_ANSWER")

            r1 = read_reply(u1)
            r3 = read_reply(u3)
            drain_all(clients, 0.3)

            ok_count = int(r1[0] == CMD_OK and "OK CHEST OPENED" in r1[1]) + int(
                r3[0] == CMD_OK and "OK CHEST OPENED" in r3[1]
            )
            err_count = int(r1[0] == CMD_ERROR) + int(r3[0] == CMD_ERROR)
            if ok_count == 1 and err_count == 1:
                tracker.record("PASS", "Ruong chi mo mot lan", f"chest #{chest_id} ({ctype}): u1={r1[1]}, u3={r3[1]}")
            else:
                tracker.record("FAIL", "Ruong chi mo mot lan", f"u1={r1}, u3={r3}")

        # Gom thêm coin từ rương để chắc chắn mua được cả giáp (1000c) + vũ khí laze (1000c) + nguồn laze (200c) cho u1
        # và mua giáp (1000c) cho mục tiêu u3 để kiểm chứng rõ mốc "trừ giáp rồi HP"
        print("\n=== Tich coin mua giap + vu khi cho u1 va giap cho muc tieu u3 ===")
        for _ in range(30):
            u1_coin = u1.states.get(u1.username, {}).get("coin", 0)
            u3_coin = u1.states.get(u3.username, {}).get("coin", 0)
            if u1_coin >= 2200 and u3_coin >= 1000:
                break
            cid, _, _ = wait_next_chest(clients)
            cans = answers.get(cid)
            if cans is None:
                continue
            opener = u1 if u1_coin < 2200 else u3
            rcmd, rbody = opener.request(CMD_CHEST_ANSWER, f"{cid}|{cans}")
            drain_all(clients, 0.25)

        # 4. Mua giáp và vũ khí cho người có coin
        print("\n=== Mua giap va vu khi ===")
        u1_coin = u1.states.get(u1.username, {}).get("coin", 0)
        u3_coin = u1.states.get(u3.username, {}).get("coin", 0)
        if u1_coin < 2200 or u3_coin < 1000:
            tracker.record("SKIP", "Mua do", f"khong du coin sau gioi han ruong (u1={u1_coin}, u3={u3_coin})")
        else:
            b_armor_u1 = u1.request(CMD_BUY_ITEM, str(ITEM_BASIC_ARMOR))
            b_laser_u1 = u1.request(CMD_BUY_ITEM, str(ITEM_LASER_CANNON))
            b_bat1_u1 = u1.request(CMD_BUY_ITEM, str(ITEM_LASER_BATTERY))
            b_bat2_u1 = u1.request(CMD_BUY_ITEM, str(ITEM_LASER_BATTERY))
            b_armor_u3 = u3.request(CMD_BUY_ITEM, str(ITEM_BASIC_ARMOR))
            drain_all(clients, 0.3)

            all_bought = all(
                r[0] == CMD_OK and "OK BOUGHT" in r[1]
                for r in (b_armor_u1, b_laser_u1, b_bat1_u1, b_bat2_u1, b_armor_u3)
            )
            u1_st = u1.states.get(u1.username, {})
            u3_st = u1.states.get(u3.username, {})
            if (
                all_bought
                and u1_st.get("armor", 0) >= 500
                and u1_st.get("laser_shots", 0) >= 20
                and u3_st.get("armor", 0) >= 500
            ):
                tracker.record(
                    "PASS",
                    "Mua do",
                    f"u1 armor={u1_st.get('armor')}, laser={u1_st.get('laser_shots')}; u3 armor={u3_st.get('armor')}",
                )
            else:
                tracker.record("FAIL", "Mua do", f"u1={u1_st}, u3={u3_st}")

        # 5. Tấn công liên tục chọn tàu đối phương còn sống tới khi tất cả nhận CMD_GAME_OVER
        print("\n=== Tan cong lien tuc toi khi GAME_OVER ===")
        armor_reduced_before_hp = False
        hp_reduced_after_armor_zero = False
        has_target_armor = u1.states.get(u3.username, {}).get("armor", 0) > 0

        for step in range(250):
            drain_all(clients, 0.02)
            if all(c.game_over_winner is not None for c in clients):
                break

            # Chọn mục tiêu đối phương còn sống (ưu tiên u3 trước để kiểm tra trừ giáp rồi HP)
            target_name = None
            for cand in (u3.username, u4.username):
                st = u1.states.get(cand, {})
                if st.get("is_dead", 0) == 0 and st.get("hp", 1) > 0:
                    target_name = cand
                    break
            if target_name is None:
                drain_all(clients, 0.3)
                break

            prev_target = dict(u1.states.get(target_name, {}))
            u1_st = u1.states.get(u1.username, {})
            u2_st = u1.states.get(u2.username, {})

            # Ưu tiên bắn bằng Pháo Laze của u1 (100 DMG), hết đạn chuyển Pháo 30mm của u1 hoặc u2
            if u1_st.get("laser_shots", 0) > 0:
                attacker, weapon = u1, 2
            elif u1_st.get("ammo30", 0) > 0:
                attacker, weapon = u1, 1
            elif u2_st.get("ammo30", 0) > 0:
                attacker, weapon = u2, 1
            else:
                # Nếu cạn đạn thì chờ thêm 1 rương để mua nguồn laze (100c)
                cid, _, _ = wait_next_chest(clients)
                cans = answers.get(cid)
                if cans:
                    u1.request(CMD_CHEST_ANSWER, f"{cid}|{cans}")
                    u1.request(CMD_BUY_ITEM, str(ITEM_LASER_BATTERY))
                    drain_all(clients, 0.2)
                continue

            rcmd, rbody = attacker.request(CMD_ATTACK, f"{target_name}|{weapon}")
            drain_all(clients, 0.05)

            if rcmd == CMD_OK and target_name == u3.username:
                cur_target = u1.states.get(u3.username, {})
                prev_armor = prev_target.get("armor", 0)
                prev_hp = prev_target.get("hp", 0)
                cur_armor = cur_target.get("armor", 0)
                cur_hp = cur_target.get("hp", 0)
                if prev_armor > 0 and cur_armor < prev_armor and cur_hp == prev_hp:
                    armor_reduced_before_hp = True
                if cur_armor == 0 and cur_hp < prev_hp:
                    hp_reduced_after_armor_zero = True

        # Đợi nốt gói CMD_GAME_OVER cho cả 4 client nếu còn trên đường truyền
        drain_all(clients, 0.5)

        if not has_target_armor:
            tracker.record("SKIP", "Tru giap roi HP", "muc tieu u3 chua co giap")
        elif armor_reduced_before_hp and hp_reduced_after_armor_zero:
            tracker.record("PASS", "Tru giap roi HP", "u3 giam giap truoc (HP giu nguyen), giap=0 moi tru HP")
        else:
            tracker.record(
                "FAIL",
                "Tru giap roi HP",
                f"armor_first={armor_reduced_before_hp}, hp_after_zero={hp_reduced_after_armor_zero}",
            )

        # 6. Kiểm tra mọi client nhận CMD_GAME_OVER đúng đội thắng (Team A)
        winners = [c.game_over_winner for c in clients]
        if all(w == team_a for w in winners):
            tracker.record("PASS", "Game over dung doi thang", f"ca 4 client nhan winner={team_a}")
        else:
            tracker.record("FAIL", "Game over dung doi thang", f"expected={team_a}, got={winners}")

        return tracker.summary()
    except Exception as exc:
        print(f"[ERROR] Kich ban dung dot ngot: {exc}", file=sys.stderr)
        tracker.record("FAIL", "Thuc thi kich ban", str(exc))
        return tracker.summary()
    finally:
        for c in clients:
            c.close()


if __name__ == "__main__":
    raise SystemExit(main())
