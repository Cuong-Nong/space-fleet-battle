# Phi Đội Không Gian (Space Fleet Battle)

## 1. Môi trường phát triển
- Hệ điều hành: **Ubuntu 22.04 LTS / WSL**
- Trình biên dịch: **gcc** (chuẩn gnu11)
- Biên dịch flags: `-Wall -Wextra -g -pthread`
- Thư viện: Chỉ sử dụng thư viện chuẩn C và POSIX (không dùng thư viện ngoài).

---

## 2. Cấu trúc thư mục
- `src/`: Thư mục chứa toàn bộ mã nguồn (`.c`, `.h`): server, client, engine trò chơi và các bộ unit test `test_*.c`.
- `data/`: `questions.txt` chứa câu hỏi rương kho báu. Server lưu tài khoản vào `users.txt` ở thư mục đang chạy.
- `tests/`: Kịch bản kiểm thử Python (client, 2v2, sảnh chờ, giao thức, load test).
- `scripts/`: `coverage.sh` in bảng độ phủ theo từng file, `e2e_2v2.py` chạy thử trận 2v2.
- `docs/`: `lecture_mapping.md` đối chiếu kỹ thuật với bài giảng.
- `logs/`: Thư mục lưu trữ file log khi ứng dụng chạy.
- `Makefile`: Script tự động hóa biên dịch, dọn dẹp và chạy kiểm thử.

---

## 3. Hướng dẫn biên dịch
- Biên dịch toàn bộ ứng dụng (server và client):
  ```bash
  make all
  ```
- Biên dịch và chạy bộ kiểm thử tự động (test_auth, test_engine, test_logger, test_protocol, test_session, test_team):
  ```bash
  make test
  ```
- Dọn dẹp các file đối tượng (`.o`) và file thực thi:
  ```bash
  make clean
  ```

---

## 4. Chạy trên Linux hoặc WSL

Ở thư mục gốc, chạy `./server 8080`. Mở một terminal khác cho mỗi người chơi và chạy `./client 127.0.0.1 8080`. Đổi IP nếu server nằm trên máy khác.

Ví dụ cho người chơi đầu tiên trên server mới, dùng tài khoản thử nghiệm:

```text
REGISTER alpha|Demo1234
LOGIN alpha|Demo1234
CREATE_TEAM Blue
LIST_TEAMS
```

Gõ `HELP` để xem lệnh theo trạng thái, `Ctrl+U` để xóa dòng hoặc `QUIT` để thoát. Mỗi lệnh nằm trên một dòng. Khi có thông báo, client vẽ lại phần đang nhập. Mật khẩu hiện trên terminal, chỉ dùng dữ liệu thử nghiệm.

## 5. Kiểm thử

Chạy từ thư mục gốc với GCC, GNU Make, gcov và Python 3 (thư viện chuẩn, chỉ dùng cho QA).

```bash
make clean && make all && make test
make coverage
make all
python3 -B tests/test_client.py
python3 -B tests/test_2v2.py
python3 -B tests/test_lobby.py
python3 -B tests/test_protocol_client.py
python3 -B tests/load_test.py
```

- `make test` chạy các bộ kiểm thử C với log và dữ liệu tạm. `make coverage` xuất các tệp `.gcov` cho các mô-đun dùng chung, không tính hai chương trình chính. Dùng `make clean` để dọn kết quả.
- `test_engine` (issue [#21](https://github.com/Cuong-Nong/space-fleet-battle/issues/21)) gồm 14 ca cho `combat.c`, `shop.c`, `chest.c` và `game_logic.c`, kể cả các ca biên: 0 coin, vượt trần 4 pháo / 4 tên lửa / 2 giáp, sửa quá 1000 HP, tàu bị hạ, mã lỗi khi bắn, trả lời rương sai / đúng / đã có người mở, file câu hỏi lỗi và giới hạn `MAX_MATCHES`. Đo bằng `make coverage`, cả bốn file engine đạt 100% số dòng.
- `scripts/coverage.sh` in bảng độ phủ của từng file và đánh dấu `THIEU` khi dưới 90%. Thêm `--min N` để đặt ngưỡng cho tổng, `--list-uncovered src/combat.c` để liệt kê các dòng chưa chạy.
- `test_client.py` mô phỏng server để kiểm tra thông báo khi đang gõ lệnh, bảng chiến trường, gói sai định dạng, kết thúc trận và mất kết nối. Gói `STATE_UPDATE` cũ chỉ có tên, HP, tổng giáp và coin. Dạng mở rộng đề xuất trong `src/protocol.h` bổ sung giáp thứ hai, vũ khí/đạn và mục tiêu địch. Server phải gửi dạng này để hiển thị đủ thông tin.
- `test_2v2.py` chạy server thật và bốn client trên bốn terminal giả lập riêng, dùng thư mục tạm. Kịch bản kiểm tra đến khi cả bốn người vào trận.
- `test_protocol_client.py` (issue [#19](https://github.com/Cuong-Nong/space-fleet-battle/issues/19)) chạy server thật và bốn client CLI cho 3 ca nghiệm thu: 3 client vào một đội (người thứ 4 bị từ chối), lệnh sai cú pháp/thiếu tham số (client chặn trước khi gửi, server trả `200 INVALID FORMAT` khi gửi thẳng), server bị kill đột ngột (mọi client báo mất kết nối và thoát mã 0). Đặc tả bản tin và bảng mã lỗi: [docs/protocol.md](docs/protocol.md).
- `test_lobby.py` chạy server thật với sáu kết nối đồng thời, kiểm tra đủ 8 thao tác đội, thách đấu và phân quyền trong trận.

### Load test (issue [#21](https://github.com/Cuong-Nong/space-fleet-battle/issues/21))

```bash
make all
python3 -B tests/load_test.py
python3 -B tests/load_test.py --fast-chest --matches 10 --duration 10
python3 -B tests/load_test.py --host 127.0.0.1 --port 8080
```

- Mặc định script tự chạy `./server` trong thư mục tạm, mở 4 trận × 2 đội × 3 người (24 kết nối) và đánh 30 giây trong trận. Dòng thứ ba dùng server đang chạy sẵn thay vì tự khởi động.
- Mỗi client đi đủ luồng thật: `REGISTER` → `LOGIN` → `CREATE_TEAM` / `JOIN_REQUEST` / `JOIN_APPROVE` → `CHALLENGE` / `CHALLENGE_ACCEPT` → `ATTACK`, `REPAIR`, `CHEST_ANSWER`, và `BUY_ITEM` để mua đạn 30mm khi hết đạn mà đã có coin từ rương. Mỗi client gửi tuần tự từng lệnh và chờ phản hồi, các client chạy song song.
- `--fast-chest` tự biên dịch một bản server thả rương mỗi 1–2 giây (bản thường là 15–25 giây). Các tùy chọn khác: `--matches` (1–10), `--team-size` (1–3), `--duration`, `--timeout`, `--think`, `--seed`.
- Kết quả là bảng theo từng lệnh: số lần gửi, số `100`, các mã khác, số timeout và độ trễ trung bình / p95 / lớn nhất. Sau đó script kiểm tra server còn sống và còn trả lời kết nối mới, để phát hiện treo hoặc deadlock.
- Mã thoát 0 khi không có timeout, mất kết nối hay mã phản hồi ngoài dự kiến. Với `ATTACK`, `REPAIR`, `BUY_ITEM`, `CHEST_ANSWER`, các mã `206` / `207` (hết đạn, chưa có coin, đầy HP, rương đã có người mở) là diễn biến bình thường của trận.
- Tối đa 10 trận cùng lúc vì server chỉ giữ 20 đội (`MAX_TEAMS` trong `src/team.h`), dù `MAX_MATCHES` là 16.

### Kết quả load test trên nền main 9c31503 (WSL Ubuntu)

Lệnh `--fast-chest --matches 10 --duration 10 --seed 21`: 60 kết nối, 6165 yêu cầu trong 10.8 giây, không có timeout, mất kết nối hay mã lỗi ngoài dự kiến. Sau tải, server vẫn trả lời kết nối mới. Trong trận, `ATTACK` mất trung bình 63 ms, p95 114 ms, lâu nhất 228 ms. Số đo thay đổi giữa các lần chạy và giữa các máy. `LOGIN`, `JOIN_APPROVE`, `CHALLENGE_ACCEPT` luôn mất khoảng 45 ms, trong khi `REGISTER`, `CREATE_TEAM`, `JOIN_REQUEST` dưới 3 ms.

### Kết quả kiểm tra issue #7 trên nền main a0fbc89

Bốn người chơi đăng ký và đăng nhập thành công. Alpha tạo Blue, Bravo gửi `JOIN_REQUEST 1`, Alpha duyệt bằng `JOIN_APPROVE bravo|1`. Charlie tạo Red, mời Delta bằng `INVITE delta`. Delta gửi `INVITE_ACCEPT 2|1`. Hai lệnh `LIST_MEMBERS` xác nhận mỗi đội có hai thành viên.

**Đã xử lý trong [#6](https://github.com/Cuong-Nong/space-fleet-battle/issues/6)** — Trước đây `CHALLENGE 2` trả `207 INVALID STATE` vì server chưa xử lý `CMD_CHALLENGE`. Hiện Charlie nhận lời thách đấu, gửi `CHALLENGE_ACCEPT 1|1` và cả bốn người vào trận. Các lệnh trong trận (bắn, mua đồ, trả lời rương) thuộc [#5](https://github.com/Cuong-Nong/space-fleet-battle/issues/5).

Chưa kiểm thử được trận thật từ lúc nhận thách đấu đến khi có đội thắng. Repo chưa có danh sách chi tiết 39 đầu điểm để đối chiếu.
