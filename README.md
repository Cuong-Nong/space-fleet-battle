# Phi Đội Không Gian (Space Fleet Battle)

## 1. Môi trường phát triển
- Hệ điều hành: **Ubuntu 22.04 LTS / WSL**
- Trình biên dịch: **gcc** (chuẩn gnu11)
- Biên dịch flags: `-Wall -Wextra -g -pthread`
- Thư viện: Chỉ sử dụng thư viện chuẩn C và POSIX (không dùng thư viện ngoài).

---

## 2. Cấu trúc thư mục
- `src/`: Thư mục chứa toàn bộ mã nguồn (`.c`, `.h`).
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

## 5. Kiểm thử client và 2v2

Chạy từ thư mục gốc với GCC, GNU Make, gcov và Python 3 (thư viện chuẩn, chỉ dùng cho QA).

```bash
make clean && make all && make test
make coverage
make all
python3 -B tests/test_client.py
python3 -B tests/test_2v2.py
python3 -B tests/test_lobby.py
python3 -B tests/test_protocol_client.py
```

- `make test` chạy các bộ kiểm thử C với log và dữ liệu tạm. `make coverage` xuất các tệp `.gcov` cho các mô-đun dùng chung, không tính hai chương trình chính. Dùng `make clean` để dọn kết quả.
- `test_client.py` mô phỏng server để kiểm tra thông báo khi đang gõ lệnh, bảng chiến trường, gói sai định dạng, kết thúc trận và mất kết nối. Gói `STATE_UPDATE` cũ chỉ có tên, HP, tổng giáp và coin. Dạng mở rộng đề xuất trong `src/protocol.h` bổ sung giáp thứ hai, vũ khí/đạn và mục tiêu địch. Server phải gửi dạng này để hiển thị đủ thông tin.
- `test_2v2.py` chạy server thật và bốn client trên bốn terminal giả lập riêng, dùng thư mục tạm. Kịch bản kiểm tra đến khi cả bốn người vào trận.
- `test_protocol_client.py` (issue [#19](https://github.com/Cuong-Nong/space-fleet-battle/issues/19)) chạy server thật và bốn client CLI cho 3 ca nghiệm thu: 3 client vào một đội (người thứ 4 bị từ chối), lệnh sai cú pháp/thiếu tham số (client chặn trước khi gửi, server trả `200 INVALID FORMAT` khi gửi thẳng), server bị kill đột ngột (mọi client báo mất kết nối và thoát mã 0). Đặc tả bản tin và bảng mã lỗi: [docs/protocol.md](docs/protocol.md).
- `test_lobby.py` chạy server thật với sáu kết nối đồng thời, kiểm tra đủ 8 thao tác đội, thách đấu và phân quyền trong trận.

### Kết quả kiểm tra issue #7 trên nền main a0fbc89

Bốn người chơi đăng ký và đăng nhập thành công. Alpha tạo Blue, Bravo gửi `JOIN_REQUEST 1`, Alpha duyệt bằng `JOIN_APPROVE bravo|1`. Charlie tạo Red, mời Delta bằng `INVITE delta`. Delta gửi `INVITE_ACCEPT 2|1`. Hai lệnh `LIST_MEMBERS` xác nhận mỗi đội có hai thành viên.

**Đã xử lý trong [#6](https://github.com/Cuong-Nong/space-fleet-battle/issues/6)** — Trước đây `CHALLENGE 2` trả `207 INVALID STATE` vì server chưa xử lý `CMD_CHALLENGE`. Hiện Charlie nhận lời thách đấu, gửi `CHALLENGE_ACCEPT 1|1` và cả bốn người vào trận. Các lệnh trong trận (bắn, mua đồ, trả lời rương) thuộc [#5](https://github.com/Cuong-Nong/space-fleet-battle/issues/5).

Chưa kiểm thử được trận thật từ lúc nhận thách đấu đến khi có đội thắng. Repo chưa có danh sách chi tiết 39 đầu điểm để đối chiếu.
