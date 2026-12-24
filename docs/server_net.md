# Tài liệu kỹ thuật tầng mạng Server (`server_net`, `server`, `session_manager`, `team`)

Tài liệu này mô tả đúng các cơ chế hiện có trong mã nguồn của **Phi đội không gian** (Issue #18), đồng thời phân biệt rõ phần áp dụng theo giáo trình **IT4062 (`Bài giảng_IT4062.md`)** và các phần **`[ngoài bài giảng]`**.

---

## 1. Kiến trúc module tầng mạng và ghép kênh `select()`

- `src/server_net.h` và `src/server_net.c` tách riêng phần khởi tạo và quản lý socket thuần túy, **độc lập hoàn toàn** với `src/server.c` (không truy cập mảng `clients[]`, `sessions[]` hay logic game) nên `Makefile` liên kết chung được vào cả `server` và mọi unit test (`test_*`).
- `src/server.c` vận hành vòng lặp chính đơn luồng `run_server()` dùng ghép kênh `select()` (**mục 3.5**) kết hợp socket bất đồng bộ `O_NONBLOCK` (**mục 3.1**), với `struct timeval tv = {1, 0}` được khởi tạo lại trước mỗi lần gọi `select()` (`[ngoài bài giảng]`: trên Linux `select()` ghi đè thời gian còn lại vào `tv`).
- `src/session_manager.c` (đổi tên từ `session.c`, giữ nguyên `src/session.h`) quản lý bảng phiên `sessions[FD_SETSIZE]` ánh xạ trực tiếp theo số `fd` (`[ngoài bài giảng]`: tra cứu O(1), khác với mảng danh sách duyệt tuyến tính ở mục 3.1).

---

## 2. Khởi tạo listener và `SO_REUSEADDR`

Thực hiện trong `server_net_create_listener()` và `try_bind_address()` (`src/server_net.c`):

1. Phân giải địa chỉ cổng bằng `getaddrinfo()`, báo lỗi bằng `gai_strerror()` và giải phóng bằng `freeaddrinfo()` (**mục 2.2**).
   - `[ngoài bài giảng]`: dùng `hints.ai_family = AF_UNSPEC` và `hints.ai_flags = AI_PASSIVE` để lắng nghe linh hoạt trên mọi giao diện IPv4/IPv6.
2. Tạo socket TCP bằng `socket()`, gắn địa chỉ bằng `bind()` và chuyển sang chờ kết nối bằng `listen()` (**mục 2.3**).
   - `[ngoài bài giảng]`: đặt `setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, ...)` để có thể khởi động lại server hoặc chạy test lặp lại ngay trên cùng cổng mà không vướng lỗi `Address already in use` do trạng thái `TIME_WAIT`.
   - `[ngoài bài giảng]`: dùng `SOMAXCONN` cho tham số `backlog` của `listen()` thay vì hằng số 5–128 trong ví dụ mục 2.3.
3. Đặt socket lắng nghe sang chế độ bất đồng bộ bằng `server_net_set_nonblocking()` (**mục 3.1**):
   - `[ngoài bài giảng]`: gọi `fcntl(fd, F_GETFL, 0)` trước khi gọi `fcntl(fd, F_SETFL, flags | O_NONBLOCK)` để bảo toàn các cờ hiện có của descriptor.
4. Khi chấp nhận kết nối mới trong `server_net_accept_client()`:
   - Gọi `accept(listener, NULL, NULL)` (**mục 2.3**).
   - `[ngoài bài giảng]`: nếu `errno == EINTR` (bị tín hiệu hệ thống làm gián đoạn) thì thử gọi lại `accept()`.
   - Nếu `errno == EAGAIN` hoặc `errno == EWOULDBLOCK` thì trả `-1` kết thúc lượt chấp nhận (**mục 3.1**).
   - Mỗi socket mới đi qua `server_net_prepare_client()`: kiểm tra `0 <= fd < FD_SETSIZE`, bật `O_NONBLOCK` và bật TCP Keepalive; nếu không đạt thì ghi `LOG_WARN` và `close(fd)`.

---

## 3. Giới hạn kết nối đồng thời (`MAX_CONNECTIONS`)

- Định nghĩa trong `src/server_net.h`:
  ```c
  #ifndef MAX_CONNECTIONS
  #define MAX_CONNECTIONS 256
  #endif
  ```
- Cơ sở chọn giá trị `256`:
  - Theo **mục 3.5**, `fd_set` của `select()` có giới hạn cứng `FD_SETSIZE = 1024` trên Linux. Đặt `MAX_CONNECTIONS = 256` nhỏ hơn hẳn `FD_SETSIZE` để chừa dư mô tả tệp cho `stdin`/`stdout`/`stderr`, socket lắng nghe, file log (`logs/server.log`) và các tệp dữ liệu (`users.txt`, `data/questions.txt`).
  - Trong `tests/load_test.py`, tải tối đa là `10 trận × 2 đội × 3 người + 1 kết nối kiểm tra sức khỏe = 61` kết nối đồng thời; `256` cao hơn gấp 4 lần đỉnh tải này.
  - `[ngoài bài giảng]`: dùng `#ifndef MAX_CONNECTIONS` cho phép ghi đè ngưỡng bằng cờ `-DMAX_CONNECTIONS=...` khi thử nghiệm, và dùng `_Static_assert(MAX_CONNECTIONS > 0 && MAX_CONNECTIONS < FD_SETSIZE, ...)` trong `src/server_net.c` để chặn cấu hình vượt `FD_SETSIZE` ngay lúc biên dịch.
- Xử lý khi vượt giới hạn (`accept_clients()` trong `src/server.c` gọi `count_active_clients()`, `server_net_can_accept()` và `server_net_reject_full()`):
  1. Gửi gói `CMD_ERROR` với payload `"207 INVALID STATE|SERVER FULL"` (**mục 4.3**).
  2. Ghi `LOG_WARN("Rejecting client fd=%d: server full (%d/%d)", ...)`.
  3. Gọi `shutdown(fd, SHUT_WR)` và `close(fd)` (**mục 2.3**).

---

## 4. Phát hiện kết nối chết bằng TCP Keepalive (`[ngoài bài giảng]`)

Thực hiện trong `server_net_enable_keepalive()` (`src/server_net.c`), gọi tự động cho mọi socket client mới qua `server_net_prepare_client()`:

| Tùy chọn `setsockopt()` | Tầng | Giá trị | Hằng số trong `server_net.h` | Ý nghĩa |
| :--- | :--- | :--- | :--- | :--- |
| `SO_KEEPALIVE` | `SOL_SOCKET` | `1` | — | Bật cơ chế dò kết nối tầng TCP của kernel |
| `TCP_KEEPIDLE` | `IPPROTO_TCP` | `30` giây | `SERVER_NET_KEEPALIVE_IDLE` | Thời gian im lặng trước khi gửi gói probe đầu tiên |
| `TCP_KEEPINTVL` | `IPPROTO_TCP` | `10` giây | `SERVER_NET_KEEPALIVE_INTVL` | Chu kỳ gửi lại các gói probe tiếp theo |
| `TCP_KEEPCNT` | `IPPROTO_TCP` | `3` lần | `SERVER_NET_KEEPALIVE_CNT` | Số lần probe không có ACK trước khi báo lỗi socket |

- **Vì sao không dùng idle timeout ở tầng ứng dụng:** Người chơi có thể ngồi chờ trong sảnh, chờ đồng đội vào phòng hoặc chờ lượt lâu mà không gửi gói ứng dụng nào. Idle timeout ở tầng ứng dụng sẽ ngắt nhầm người chơi hợp lệ; ngược lại, TCP Keepalive để hệ điều hành phía client tự trả ACK ngầm khi mạng còn thông và chỉ báo lỗi sau khoảng `30 + 10 × 3 = 60` giây khi đường truyền thật sự đứt (rút cáp, mất mạng, treo máy).
- **Đường đi xử lý lỗi:** Khi Keepalive thất bại, kernel đánh dấu lỗi trên socket (`ETIMEDOUT` / `EHOSTUNREACH` / `ECONNRESET`), `select()` đánh thức `fd` trong `read_fds`, `read_client()` gọi `recv()` (**mục 2.3**) nhận `-1` (khác `EINTR`/`EAGAIN`/`EWOULDBLOCK`), ghi `LOG_ERROR("recv failed ...")` và trả `-1`, buộc `run_server()` gọi `cleanup_client(fd)`.
- **Cách thử tay trường hợp rút cáp** (không giả lập được rút cáp vật lý trên loopback `127.0.0.1`):
  1. Chạy `./server 8080` trên máy A, kết nối `./client <IP_A> 8080` từ máy B cùng mạng LAN, đăng nhập và tạo/vào đội (hoặc dùng `iptables` chặn gói hai chiều giữa hai máy để không sinh TCP FIN/RST).
  2. Rút cáp mạng / tắt Wi-Fi trên máy B khi client đang im lặng.
  3. Theo dõi `logs/server.log` trên máy A: sau ~60 giây sẽ xuất hiện `recv failed ... Connection timed out`, tiếp theo là `LEAVE_TEAM` (nếu đang trong đội) và `DISCONNECT`, đồng thời số mục trong `/proc/<pid>/fd` giảm về ban đầu.

---

## 5. Khung gói tin Header 8 byte (`[ngoài bài giảng]`)

- Định nghĩa trong `src/protocol.h` và cài đặt trong `src/protocol.c`, `src/server.c`:
  - `PacketHeader` gồm đúng 8 byte (`WIRE_HEADER_SIZE = sizeof(uint32_t) * 2`):
    - 4 byte đầu: `int32_t payload_len` theo network byte order (`htonl()` / `ntohl()`, giá trị hợp lệ `0..MAX_LEN`, `MAX_LEN = 1024`).
    - 4 byte sau: `int32_t command_type` theo network byte order (`enum CommandType`).
  - Theo sau là `payload_len` byte nội dung chuỗi, phân tách các trường bằng ký tự `'|'`.
  - `[ngoài bài giảng]`: bài giảng mục 4.3 chỉ minh họa giao thức text kết thúc bằng `\n`; dự án dùng header nhị phân cố định 8 byte cùng `ntohl()` (đảo chiều của `htonl()` ở mục 2.2/2.3) để tách chính xác ranh giới gói trên luồng byte TCP khi xảy ra dính gói hoặc tách gói.
- Trên server (`read_client()` trong `src/server.c`):
  - Mỗi client có bộ đệm đọc `input[MAX_PACKET_SIZE]` với `expected_len` khởi tạo bằng `WIRE_HEADER_SIZE` (8 byte).
  - Sau khi nhận đủ 8 byte header, server giải mã `payload_len = ntohl(wire_header[0])`; nếu `payload_len > MAX_LEN` thì ghi `LOG_WARN` và trả `-1` để đóng kết nối ngay, tránh tràn bộ đệm.
  - Chỉ khi `input_len == expected_len` mới gọi `process_packet()`, sau đó đặt lại `input_len = 0` và `expected_len = WIRE_HEADER_SIZE`.
- Khi gửi (`send_all()` trong `src/protocol.c` và `write_client()` trong `src/server.c`): dùng `send(..., MSG_NOSIGNAL)` (**mục 2.3**) kết hợp `signal(SIGPIPE, SIG_IGN)` (**mục 3.3**) để tránh tiến trình bị chấm dứt bởi `SIGPIPE` khi ghi vào socket đã đóng.

---

## 6. Bảo vệ trạng thái chung bằng Mutex (`state_mutex`)

- Trong `src/server.c`:
  - Khai báo `static pthread_mutex_t state_mutex = PTHREAD_MUTEX_INITIALIZER;` (**mục 3.4**).
  - Hai helper `lock_state()` và `unlock_state()` gọi `pthread_mutex_lock()` / `pthread_mutex_unlock()` (**mục 3.4**).
  - `[ngoài bài giảng]`: kiểm tra mã trả về `rc != 0` của hai hàm pthread và ghi `LOG_ERROR("ERR_LOCK ...: %s", strerror(rc))` (nhóm hàm `pthread_*` trả trực tiếp mã lỗi, không gán `errno`). Chỉ gọi `unlock_state()` khi `lock_state()` trả `0`.
- **Điểm đặt khóa ở mức vòng lặp** quanh 3 đường vào trạng thái chung (đội, rương kho báu, HP/giáp và phiên trận):
  1. `process_packet()` — bọc ngay tại điểm gọi trong `read_client()`, mở khóa trước khi `read_client()` trả `-1` nên không bao giờ lồng khóa khi `run_server()` gọi tiếp `cleanup_client()`.
  2. `cleanup_client()` — bọc tại 2 điểm gọi trong `run_server()` (`read_client < 0`, `write_client < 0`) và 1 điểm gọi trong `server_shutdown()`.
  3. `tick_matches()` — bọc tại điểm gọi cuối mỗi vòng trong `run_server()`.
- **An toàn không deadlock:** Không hàm nào trong 3 hàm trên gọi chéo lẫn nhau (cả 3 đều `static` trong `src/server.c`), và toàn bộ tiến trình tuân thủ thứ tự khóa một chiều:
  `state_mutex` (`src/server.c`) → `chest_slots[i].lock` (`src/chest.c`) → `log_mutex` (`src/logger.c`).
- **Ghi chú trung thực:** Server hiện tại chạy trên một luồng duy nhất với `select()` nên chưa phát sinh race condition thật giữa nhiều luồng; `state_mutex` được bổ sung để đáp ứng yêu cầu bảo vệ trạng thái chung và sẵn sàng cho việc mở rộng sang worker thread sau này.

---

## 7. Dọn dẹp khi ngắt kết nối và tắt server

Khi `recv()` trả `0` (đối phương đóng sạch), `recv()`/`send()` trả `-1` (lỗi mạng hoặc Keepalive hết hạn), hoặc gói tin vượt `MAX_LEN`, `cleanup_client(fd)` trong `src/server.c` chạy theo trình tự cố định:

1. Kiểm tra `fd` hợp lệ và `clients[fd].active`, đặt ngay `clients[fd].active = 0` để không gửi ngược bản tin vào socket đã rớt.
2. Nếu server không đang trong quá trình tắt (`!shutting_down`):
   - **Nếu đang trong trận (`find_match_by_fd`):** đánh dấu tàu chết (`hp = 0`, `is_dead = true`), gửi `CMD_NOTIFY`, gọi `broadcast_match_state()`, gọi `finish_match_if_over()` kiểm tra kết trận và đặt `ship->owner_fd = -1` nếu trận còn tiếp diễn để tránh tái sử dụng nhầm `fd`.
   - **Rời đội và hủy yêu cầu chờ:** gọi `team_leave(fd)` (tự chuyển quyền đội trưởng hoặc giải tán đội nếu hết thành viên, đồng thời ghi `LEAVE_TEAM`) và `team_clear_requests(fd)`.
3. Lưu lại `username` (hoặc `"guest"`), gọi `session_reset(fd)`, đóng socket bằng `close(fd)` (**mục 2.3**), xóa trắng `clients[fd]` bằng `memset()`.
4. Ghi `LOG_INFO("DISCONNECT fd=%d user=%s", ...)`.

Khi nhận tín hiệu `SIGINT` hoặc `SIGTERM` (**mục 3.3**): `handle_stop_signal()` chỉ gán cờ `volatile sig_atomic_t stop_server = 1` (`[ngoài bài giảng]`: async-signal-safe, tránh gọi `LOG_*` hay khóa mutex trong signal handler). Sau khi `run_server()` thoát, `main()` đóng `listener` rồi gọi `server_shutdown()` để gửi `CMD_NOTIFY "SERVER SHUTDOWN|Server dong cua"` (best-effort), gọi `shutdown(fd, SHUT_WR)` và `cleanup_client(fd)` cho từng client đang kết nối.

---

## 8. Quy ước log theo từ khóa

- Mọi bản ghi đi qua `log_event()` trong `src/logger.c` (được bảo vệ bởi `log_mutex` theo **mục 3.4**), ghi đồng thời ra `stdout` và nối vào `logs/server.log` theo định dạng `[YYYY-MM-DD HH:MM:SS] [LEVEL] <message>` (`[ngoài bài giảng]`: dùng `time()`, `localtime_r()`, `strftime()`, `mkdir()`, `fopen()`/`fprintf()`/`fflush()`/`fclose()`).
- **Không ghi mật khẩu** trong bất kỳ dòng log nào.
- Các từ khóa chuẩn phục vụ tra cứu (`grep <KEYWORD> logs/server.log`):

| Từ khóa | Mức | Nơi ghi | Thời điểm phát sinh |
| :--- | :--- | :--- | :--- |
| `CONNECT` | `INFO` | `src/server.c` (`accept_clients`) | Sau khi chấp nhận socket client hợp lệ và mở phiên (`CONNECT fd=...`) |
| `DISCONNECT` | `INFO` | `src/server.c` (`cleanup_client`) | Sau khi đóng socket và dọn xong phiên (`DISCONNECT fd=... user=...`) |
| `JOIN_TEAM` | `INFO` | `src/team.c` (`team_add_member`) | Chỉ khi thêm thành viên thành công (duyệt đơn `JOIN_APPROVE` hoặc chấp nhận lời mời `INVITE_ACCEPT`) |
| `LEAVE_TEAM` | `INFO` | `src/team.c` (`team_remove_member`) | Chỉ khi rời đội thành công (tự rời `LEAVE_TEAM`, bị đuổi `KICK_MEMBER`, hoặc rớt mạng/đăng xuất) |
| `ERR_LOCK` | `ERROR` | `src/server.c` (`lock_state`, `unlock_state`) | Khi `pthread_mutex_lock()` hoặc `pthread_mutex_unlock()` trả mã lỗi khác `0` |

- Chặn trùng tên đội trong `src/team.c` (`team_name_exists()` / `team_create()`): dùng `strcasecmp()` (`[ngoài bài giảng]`, `<strings.h>`) so sánh không phân biệt hoa thường; tên trùng trả `-1` để `handle_create_team()` gửi đúng `CMD_ERROR "203 DENIED"` (**mục 4.3**).

---

## 9. Kiểm thử tự động

```bash
make clean && make all
make test
python3 -B tests/test_2v2.py
python3 -B tests/test_lobby_limit.py
python3 -B tests/load_test.py
./scripts/coverage.sh
```
