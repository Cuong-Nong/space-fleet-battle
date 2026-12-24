#ifndef SERVER_NET_H
#define SERVER_NET_H

/*
 * Module tiện ích tầng mạng thuần túy cho TCP server.
 * Độc lập hoàn toàn với server.c (không phụ thuộc biến hay hàm của server.c)
 * để Makefile có thể liên kết chung vào server và mọi bộ unit test.
 */

/*
 * Theo bài giảng mục 3.5: tập fd_set của select() giới hạn bởi FD_SETSIZE (1024 trên Linux).
 * Đặt MAX_CONNECTIONS = 256 (< FD_SETSIZE) để chừa dư mô tả cho stdin/stdout/stderr,
 * socket lắng nghe, file log và tệp dữ liệu, đồng thời lớn hơn hẳn mức tối đa 61 kết nối
 * đồng thời của tests/load_test.py (10 trận x 2 đội x 3 người + 1 kết nối kiểm tra sức khỏe).
 * [ngoài bài giảng] Dùng #ifndef cho phép ghi đè ngưỡng bằng -DMAX_CONNECTIONS khi kiểm thử.
 */
#ifndef MAX_CONNECTIONS
#define MAX_CONNECTIONS 256
#endif

/*
 * [ngoài bài giảng] Tham số TCP Keepalive để kernel tự phát hiện client rút cáp/chết mạng.
 * Không dùng idle timeout ở tầng ứng dụng vì người chơi thường ngồi chờ trong sảnh/đội
 * mà không gửi lệnh nào, idle timeout sẽ ngắt nhầm kết nối đang hoạt động bình thường.
 */
#define SERVER_NET_KEEPALIVE_IDLE  30 /* Giây im lặng trước khi gửi probe đầu tiên */
#define SERVER_NET_KEEPALIVE_INTVL 10 /* Giây cách nhau giữa các gói probe kế tiếp */
#define SERVER_NET_KEEPALIVE_CNT   3  /* Số probe thất bại liên tiếp trước khi báo lỗi socket */

/*
 * Chuyển socket fd sang chế độ bất đồng bộ (O_NONBLOCK).
 * Trả 0 nếu thành công, -1 nếu lỗi.
 */
int server_net_set_nonblocking(int fd);

/*
 * [ngoài bài giảng] Bật TCP Keepalive (SO_KEEPALIVE, TCP_KEEPIDLE=30s, TCP_KEEPINTVL=10s,
 * TCP_KEEPCNT=3) cho socket client fd để phát hiện kết nối chết khi bị rút cáp.
 * Trả 0 nếu thành công, -1 nếu lỗi.
 */
int server_net_enable_keepalive(int fd);

/*
 * Kiểm tra mô tả socket fd có nằm trong phạm vi dùng được với select() (0 <= fd < FD_SETSIZE).
 * Trả 1 nếu hợp lệ, 0 nếu âm hoặc >= FD_SETSIZE.
 */
int server_net_is_fd_valid(int fd);

/*
 * Kiểm tra số kết nối đang hoạt động có còn dưới ngưỡng max_connections (< FD_SETSIZE) hay không.
 * Trả 1 nếu được phép nhận thêm kết nối, 0 nếu đã đầy hoặc tham số không hợp lệ.
 */
int server_net_can_accept(int active_connections, int max_connections);

/*
 * Từ chối một kết nối mới vượt giới hạn: gửi CMD_ERROR "207 INVALID STATE|SERVER FULL",
 * ghi LOG_WARN và đóng socket fd.
 */
void server_net_reject_full(int fd, int active_connections, int max_connections);

/*
 * Kiểm tra socket client mới nhận (fd < FD_SETSIZE), bật O_NONBLOCK và bật TCP Keepalive.
 * Nếu không hợp lệ: ghi cảnh báo, đóng socket (khi fd >= 0) và trả -1.
 */
int server_net_prepare_client(int fd);

/*
 * Tạo socket TCP lắng nghe trên cổng port (ví dụ "8080", hoặc "0" khi test):
 * phân giải địa chỉ bằng getaddrinfo(), bật SO_REUSEADDR, đặt non-blocking, bind() và listen().
 * Trả fd >= 0 (và < FD_SETSIZE) nếu thành công, -1 nếu thất bại.
 */
int server_net_create_listener(const char *port);

/*
 * Chấp nhận một kết nối client mới từ socket lắng nghe non-blocking listener.
 * Tự kiểm tra fd < FD_SETSIZE, bật O_NONBLOCK và bật TCP Keepalive cho socket client.
 * Trả fd >= 0 nếu nhận được client hợp lệ, -1 nếu hết kết nối đang chờ (EAGAIN/EWOULDBLOCK) hoặc có lỗi.
 */
int server_net_accept_client(int listener);

#endif /* SERVER_NET_H */
