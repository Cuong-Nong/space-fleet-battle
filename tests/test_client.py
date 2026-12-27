"""Check interactive redraw and battle packets using a local TCP peer."""
import os
import pty
import select
import socket
import struct
import subprocess
import time


def expect(fd, text):
    data = b""
    deadline = time.monotonic() + 4
    while text not in data:
        if not select.select([fd], [], [], max(0, deadline - time.monotonic()))[0]:
            raise AssertionError((text, data))
        data += os.read(fd, 4096)
    return data


def notify(peer, cmd, text):
    payload = text.encode()
    peer.sendall(struct.pack("!ii", len(payload), cmd) + payload)


def main():
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        listener.listen()
        listener.settimeout(4)
        master, slave = pty.openpty()
        client = subprocess.Popen(["./client", "127.0.0.1", str(listener.getsockname()[1])],
                                  stdin=slave, stdout=slave)
        try:
            with listener.accept()[0] as peer:
                peer.settimeout(4)
                expect(master, b"> ")
                os.write(master, b"ATTACK foe|")
                expect(master, b"ATTACK foe|")
                notify(peer, 22, "pilot|900|300|1200")
                board = expect(master, b"> ATTACK foe|")
                assert b"TRAN DAU" in board and b"Tong giap" in board and b"1200" in board
                notify(peer, 22, "pilot|800|200|500|100|laser:9,missile:1|foe,other")
                board = expect(master, b"> ATTACK foe|")
                for part in (b"Giap 1", b"Giap 2", b"laser:9", b"foe,other", b"500"):
                    assert part in board, board
                notify(peer, 22, "alpha|990|500|1200|1|0|48|10|1|500|0")
                board = expect(master, b"> ATTACK foe|")
                for part in (b"[TRAN DAU]", b"alpha", b"Doi 1, SONG", b"HP:990",
                             b"Giap:500 (500+0)", b"Coin:1200", b"30mm:48 Laze:10 TenLua:1"):
                    assert part in board, board
                assert b"STATE_UPDATE khong hop le" not in board, board
                notify(peer, 17, "7|DONG|Trong mo hinh OSI co tat ca bao nhieu tang?; A. 4; B. 5; C. 6; D. 7")
                chest = expect(master, b"> ATTACK foe|")
                for part in (b"[Ruong 7 - DONG (100 Coin)] Trong mo hinh OSI co tat ca bao nhieu tang?",
                             b"  A. 4", b"  B. 5", b"  C. 6", b"  D. 7",
                             b"  -> go: CHEST_ANSWER 7|<A/B/C/D>"):
                    assert part in chest, chest
                notify(peer, 17, "2|BAC|Cau hoi ngan?")
                chest2 = expect(master, b"> ATTACK foe|")
                for part in (b"[Ruong 2 - BAC (500 Coin)] Cau hoi ngan?",
                             b"  -> go: CHEST_ANSWER 2|<dap_an>"):
                    assert part in chest2, chest2
                os.write(master, b"2\n")
                assert peer.recv(13, socket.MSG_WAITALL) == struct.pack("!ii", 5, 20) + b"foe|2"
                notify(peer, 22, "invalid|1")
                expect(master, b"khong hop le")
                notify(peer, 23, "1")
                expect(master, b"=== DOI ===")
            assert client.wait(timeout=4) == 0
        finally:
            if client.poll() is None:
                client.kill()
                client.wait()
            os.close(master)
            os.close(slave)


if __name__ == "__main__":
    main()
    print("PASS: interactive battle UI (simulated server)")
