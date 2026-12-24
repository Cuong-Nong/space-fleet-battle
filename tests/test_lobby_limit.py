#!/usr/bin/env python3
"""Kịch bản kiểm thử nghiệm thu Issue #18 (Server Socket, Team Lobby & FD Leak).

Tự khởi chạy `./server` trong thư mục tạm, dùng lại hàm đóng gói gói tin trong `tests/`
(`notify` từ `test_client.py`, `free_port`/`wait_for_server` từ `test_protocol_client.py`):
  1) 3 client vào một đội; client thứ 4 bị từ chối cả khi xin vào (JOIN_REQUEST) lẫn khi được mời (INVITE),
     đồng thời kiểm tra từ chối tên đội trùng không phân biệt hoa thường.
  2) 3 client gửi lệnh đội dồn dập song song cùng đội trưởng: server không sập, đội không quá 3 người.
  3) 20 lần kết nối rồi QUIT (`./client`) hoặc đóng đột ngột (TCP RST bằng SO_LINGER):
     số mục trong `/proc/<pid>/fd` trở về đúng mức ban đầu (không rò rỉ file descriptor).
  4) Kiểm tra file `logs/server.log` có đủ từ khóa CONNECT, DISCONNECT, JOIN_TEAM, LEAVE_TEAM
     và không ghi mật khẩu người dùng.

Cách thử tay trường hợp rút cáp (TCP Keepalive — không giả lập được rút cáp vật lý trên loopback):
  1) Chạy `./server 8080` trên máy A (Linux/WSL), mở `./client <IP_A> 8080` trên máy B cùng mạng LAN,
     đăng nhập và vào một đội (hoặc dùng `sudo iptables -A INPUT -s <IP_B> -p tcp --dport 8080 -j DROP`
     và `sudo iptables -A OUTPUT -d <IP_B> -p tcp --sport 8080 -j DROP` để cắt gói hai chiều mà không gửi FIN/RST).
  2) Ngắt mạng máy B (rút cáp Ethernet hoặc tắt Wi-Fi) trong khi client không gửi lệnh nào.
  3) Quan sát `logs/server.log` trên máy A: sau khoảng ~60 giây (TCP_KEEPIDLE=30s + 3 x TCP_KEEPINTVL=10s),
     kernel báo lỗi `recv failed ... Connection timed out`, server gọi `cleanup_client()`, ghi `LEAVE_TEAM`
     và `DISCONNECT`, đồng thời số mục `/proc/<pid>/fd` giảm về ban đầu.
"""

import os
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

TESTS_DIR = Path(__file__).resolve().parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

from test_client import notify
from test_protocol_client import free_port, wait_for_server

ROOT = TESTS_DIR.parent

(REGISTER, LOGIN, LOGOUT, CREATE_TEAM, DELETE_TEAM, LIST_TEAMS, LIST_MEMBERS,
 JOIN_REQUEST, JOIN_APPROVE, INVITE, INVITE_ACCEPT, LEAVE_TEAM, KICK_MEMBER) = range(1, 14)
NOTIFY, OK, ERROR = 24, 25, 26

TEST_PASSWORD = "Demo1234"


def recv_packet(sock):
    """Nhận một gói tin hoàn chỉnh (header 8 byte + payload)."""
    header = sock.recv(8, socket.MSG_WAITALL)
    if not header:
        return None
    if len(header) < 8:
        raise EOFError(f"Header bi cat dut ({len(header)} byte)")
    size, cmd = struct.unpack("!ii", header)
    data = sock.recv(size, socket.MSG_WAITALL) if size else b""
    if len(data) < size:
        raise EOFError(f"Payload bi cat dut ({len(data)}/{size} byte)")
    return cmd, data.decode()


class RawClient:
    """Kết nối TCP thô tới server, tái sử dụng hàm đóng gói `notify` từ test_client.py."""

    def __init__(self, port, username=None, timeout=4.0):
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=timeout)
        self.sock.settimeout(timeout)
        self.username = username
        if username is not None:
            cmd, text = self.request(REGISTER, f"{username}|{TEST_PASSWORD}")
            assert cmd == OK and text.startswith("100 OK"), (username, cmd, text)
            cmd, text = self.request(LOGIN, f"{username}|{TEST_PASSWORD}")
            assert cmd == OK and text.startswith("100 OK"), (username, cmd, text)

    def send(self, cmd, payload=""):
        notify(self.sock, cmd, payload)

    def recv(self):
        pkt = recv_packet(self.sock)
        assert pkt is not None, f"Mat ket noi bat ngo ({self.username})"
        return pkt

    def request(self, cmd, payload="", skip_notify=False):
        self.send(cmd, payload)
        while True:
            reply_cmd, text = self.recv()
            if skip_notify and reply_cmd == NOTIFY:
                continue
            return reply_cmd, text

    def expect_notify(self, expected):
        reply_cmd, text = self.recv()
        assert (reply_cmd, text) == (NOTIFY, expected), (expected, (reply_cmd, text))

    def close(self, abrupt=False):
        if abrupt:
            # Bật SO_LINGER(1, 0) để gửi TCP RST khi close(), mô phỏng đóng đột ngột không gửi FIN
            self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER,
                                 struct.pack("ii", 1, 0))
        self.sock.close()


def count_proc_fds(pid):
    """Đếm số mô tả tệp đang mở của tiến trình server trong /proc/<pid>/fd."""
    return len(os.listdir(f"/proc/{pid}/fd"))


def wait_fd_count(pid, target=None, timeout=2.5):
    """Chờ số fd của server ổn định (hoặc đạt đúng target) sau khi client ngắt kết nối."""
    deadline = time.monotonic() + timeout
    last = count_proc_fds(pid)
    stable_ticks = 0
    while time.monotonic() < deadline:
        current = count_proc_fds(pid)
        if target is not None:
            if current == target:
                return current
        else:
            if current == last:
                stable_ticks += 1
                if stable_ticks >= 5:
                    return current
            else:
                stable_ticks = 0
                last = current
        time.sleep(0.04)
    return count_proc_fds(pid)


def case_team_limit_and_duplicate(port):
    """Ca 1: 3 client vào 1 đội; client thứ 4 bị từ chối cả JOIN_REQUEST lẫn INVITE."""
    alpha = RawClient(port, "lim_alpha")
    bravo = RawClient(port, "lim_bravo")
    charlie = RawClient(port, "lim_charlie")
    delta = RawClient(port, "lim_delta")
    try:
        cmd, text = alpha.request(CREATE_TEAM, "BlueSquad")
        assert (cmd, text) == (OK, "100 OK|1"), (cmd, text)

        # Kiểm tra chặn trùng tên đội không phân biệt hoa thường
        cmd, text = bravo.request(CREATE_TEAM, "bluesquad")
        assert (cmd, text) == (ERROR, "203 DENIED"), (cmd, text)

        # Thành viên thứ 2 vào bằng JOIN_REQUEST + JOIN_APPROVE
        cmd, text = bravo.request(JOIN_REQUEST, "1")
        assert (cmd, text) == (OK, "100 OK"), (cmd, text)
        alpha.expect_notify("JOIN_REQUEST|1|lim_bravo")
        cmd, text = alpha.request(JOIN_APPROVE, "lim_bravo|1")
        assert (cmd, text) == (OK, "100 OK"), (cmd, text)
        bravo.expect_notify("JOIN_APPROVED|1")

        # Thành viên thứ 3 vào bằng INVITE + INVITE_ACCEPT
        cmd, text = alpha.request(INVITE, "lim_charlie")
        assert (cmd, text) == (OK, "100 OK"), (cmd, text)
        charlie.expect_notify("INVITE|1|BlueSquad")
        cmd, text = charlie.request(INVITE_ACCEPT, "1|1")
        assert (cmd, text) == (OK, "100 OK"), (cmd, text)
        alpha.expect_notify("INVITE_ACCEPTED|1|lim_charlie")

        # Kiểm tra đội đã đủ 3/3 thành viên
        cmd, members = alpha.request(LIST_MEMBERS, "1")
        assert cmd == OK and members == "100 OK|lim_alpha:leader|lim_bravo|lim_charlie", (cmd, members)

        # Client thứ 4 bị từ chối khi tự xin vào (JOIN_REQUEST)
        cmd, text = delta.request(JOIN_REQUEST, "1")
        assert (cmd, text) == (ERROR, "203 DENIED"), f"JOIN_REQUEST phai bi tu choi: {(cmd, text)}"

        # Client thứ 4 cũng bị từ chối khi đội trưởng mời (INVITE)
        cmd, text = alpha.request(INVITE, "lim_delta")
        assert (cmd, text) == (ERROR, "203 DENIED"), f"INVITE phai bi tu choi: {(cmd, text)}"

        # Xác nhận danh sách thành viên vẫn đúng 3 người
        cmd, members_after = alpha.request(LIST_MEMBERS, "1")
        assert cmd == OK and len(members_after.split("|")[1:]) == 3, (cmd, members_after)
        assert "lim_delta" not in members_after, members_after

        # Rời đội để sinh log LEAVE_TEAM rồi đóng sạch
        cmd, text = charlie.request(LEAVE_TEAM)
        assert (cmd, text) == (OK, "100 OK"), (cmd, text)
        alpha.expect_notify("MEMBER_LEFT|1|lim_charlie")
        bravo.expect_notify("MEMBER_LEFT|1|lim_charlie")
        print("PASS: 3 clients joined team, 4th refused on both JOIN_REQUEST and INVITE")
    finally:
        for cli in (alpha, bravo, charlie, delta):
            cli.close()


def case_concurrent_lobby_burst(server, port):
    """Ca 2: 3 client gửi lệnh đội dồn dập song song cùng đội trưởng; server không sập, đội <= 3."""
    leader = RawClient(port, "burst_lead")
    workers = [RawClient(port, f"burst_w{i}") for i in range(1, 4)]
    errors = []
    barrier = threading.Barrier(len(workers) + 1)

    try:
        cmd, text = leader.request(CREATE_TEAM, "BurstTeam")
        assert cmd == OK and text.startswith("100 OK|"), (cmd, text)
        team_id = text.split("|")[1]

        def leader_burst():
            try:
                barrier.wait(timeout=5.0)
                for _ in range(8):
                    for idx in range(1, 4):
                        name = f"burst_w{idx}"
                        c1, _ = leader.request(INVITE, name, skip_notify=True)
                        assert c1 in (OK, ERROR), c1
                        c2, _ = leader.request(JOIN_APPROVE, f"{name}|1", skip_notify=True)
                        assert c2 in (OK, ERROR), c2
                    c3, mtext = leader.request(LIST_MEMBERS, team_id, skip_notify=True)
                    assert c3 == OK, (c3, mtext)
                    assert len(mtext.split("|")[1:]) <= 3, f"Doi vuot 3 nguoi: {mtext}"
            except Exception as exc:
                errors.append(f"leader: {exc!r}")

        def worker_burst(client):
            try:
                barrier.wait(timeout=5.0)
                for _ in range(8):
                    for cmd_id, payload in (
                        (CREATE_TEAM, "burstteam"),
                        (JOIN_REQUEST, team_id),
                        (INVITE_ACCEPT, f"{team_id}|1"),
                        (LIST_TEAMS, ""),
                        (LIST_MEMBERS, team_id),
                    ):
                        rcmd, rtext = client.request(cmd_id, payload, skip_notify=True)
                        assert rcmd in (OK, ERROR), (client.username, cmd_id, rcmd, rtext)
                        if cmd_id == LIST_MEMBERS and rcmd == OK:
                            assert len(rtext.split("|")[1:]) <= 3, f"Doi vuot 3 nguoi: {rtext}"
            except Exception as exc:
                errors.append(f"{client.username}: {exc!r}")

        threads = [threading.Thread(target=leader_burst)] + [
            threading.Thread(target=worker_burst, args=(w,)) for w in workers
        ]
        for th in threads:
            th.start()
        for th in threads:
            th.join(timeout=15.0)
            assert not th.is_alive(), "Luong kiem thu bi treo"

        assert not errors, errors
        assert server.poll() is None, f"Server bi sap voi ma {server.returncode}"

        cmd, final_members = leader.request(LIST_MEMBERS, team_id, skip_notify=True)
        assert cmd == OK, (cmd, final_members)
        member_list = final_members.split("|")[1:]
        assert 1 <= len(member_list) <= 3, f"So thanh vien sai: {member_list}"

        cmd, all_teams = leader.request(LIST_TEAMS, "", skip_notify=True)
        assert cmd == OK, (cmd, all_teams)
        for entry in all_teams.split("|")[1:]:
            if not entry:
                continue
            count_part = entry.rsplit(":", 1)[1]
            cur_count = int(count_part.split("/")[0])
            assert cur_count <= 3, f"Doi vuot gioi han trong LIST_TEAMS: {entry}"

        print(f"PASS: 3 concurrent clients burst lobby commands, server alive, team size={len(member_list)}/3")
    finally:
        leader.close()
        for w in workers:
            w.close()


def case_fd_leak_20_cycles(server, port, baseline_fds):
    """Ca 3: 20 lần kết nối rồi QUIT hoặc đóng đột ngột; /proc/<pid>/fd trở về baseline."""
    client_bin = ROOT / "client"
    assert client_bin.exists(), f"Khong tim thay {client_bin}; hay chay `make all` truoc"

    for i in range(20):
        if i % 2 == 0:
            # 10 lần kết nối bằng ./client rồi gõ QUIT thoát sạch
            proc = subprocess.run(
                [str(client_bin), "127.0.0.1", str(port)],
                input=b"QUIT\n",
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                timeout=5.0,
                check=False,
            )
            assert proc.returncode == 0, f"Cycle {i}: client QUIT exited {proc.returncode}"
        else:
            # 10 lần đăng nhập rồi đóng socket đột ngột bằng TCP RST (không LOGOUT)
            cli = RawClient(port, f"leak_u{i}")
            cli.close(abrupt=True)

    final_fds = wait_fd_count(server.pid, target=baseline_fds, timeout=2.5)
    assert server.poll() is None, f"Server bi sap sau 20 chu ky: {server.returncode}"
    assert final_fds == baseline_fds, (
        f"Ro ri FD trong /proc/{server.pid}/fd: ban dau={baseline_fds}, sau 20 lan={final_fds}"
    )

    # Kiểm tra server vẫn phục vụ bình thường sau 20 chu kỳ đóng/mở
    probe = RawClient(port, "leak_probe")
    try:
        cmd, text = probe.request(LIST_TEAMS)
        assert cmd == OK and text.startswith("100 OK"), (cmd, text)
    finally:
        probe.close()

    after_probe_fds = wait_fd_count(server.pid, target=baseline_fds, timeout=2.5)
    assert after_probe_fds == baseline_fds, (baseline_fds, after_probe_fds)
    print(f"PASS: 20 QUIT/abrupt disconnect cycles, /proc/{server.pid}/fd returned to baseline ({baseline_fds})")


def verify_server_logs(log_path):
    """Kiểm tra file logs/server.log có đủ từ khóa và không ghi mật khẩu."""
    content = log_path.read_text(encoding="utf-8", errors="replace")
    for keyword in ("CONNECT", "DISCONNECT", "JOIN_TEAM", "LEAVE_TEAM"):
        assert keyword in content, f"Thieu tu khoa log {keyword} trong {log_path}"
    assert TEST_PASSWORD not in content, f"Mat khau bi lo trong {log_path}"
    print("PASS: logs/server.log contains CONNECT/DISCONNECT/JOIN_TEAM/LEAVE_TEAM and no password")


def main():
    server_bin = ROOT / "server"
    assert server_bin.exists(), f"Khong tim thay {server_bin}; hay chay `make all` truoc"

    port = free_port()
    with tempfile.TemporaryDirectory(prefix="sfb_lobby_limit_") as folder:
        Path(folder, "logs").mkdir()
        Path(folder, "data").symlink_to(ROOT / "data")
        server = subprocess.Popen(
            [str(server_bin), str(port)],
            cwd=folder,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        try:
            wait_for_server(server, port)
            # Đợi socket kiểm tra cổng của wait_for_server() được server dọn xong rồi đo baseline FD
            baseline_fds = wait_fd_count(server.pid, target=None, timeout=2.0)

            case_team_limit_and_duplicate(port)
            assert wait_fd_count(server.pid, target=baseline_fds, timeout=2.5) == baseline_fds

            case_concurrent_lobby_burst(server, port)
            assert wait_fd_count(server.pid, target=baseline_fds, timeout=2.5) == baseline_fds

            case_fd_leak_20_cycles(server, port, baseline_fds)
            verify_server_logs(Path(folder, "logs", "server.log"))
        finally:
            if server.poll() is None:
                server.terminate()
                try:
                    server.wait(timeout=4)
                except subprocess.TimeoutExpired:
                    server.kill()
                    server.wait()


if __name__ == "__main__":
    main()
