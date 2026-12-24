#ifndef SERVER_NET_H
#define SERVER_NET_H

/*
 * Module tiện ích tầng mạng thuần túy cho TCP server.
 * Độc lập hoàn toàn với server.c (không phụ thuộc biến hay hàm của server.c)
 * để Makefile có thể liên kết chung vào server và mọi bộ unit test.
 */

/*
 * Chuyển socket fd sang chế độ bất đồng bộ (O_NONBLOCK).
 * Trả 0 nếu thành công, -1 nếu lỗi.
 */
int server_net_set_nonblocking(int fd);

/*
 * Kiểm tra mô tả socket fd có nằm trong phạm vi dùng được với select() (0 <= fd < FD_SETSIZE).
 * Trả 1 nếu hợp lệ, 0 nếu âm hoặc >= FD_SETSIZE.
 */
int server_net_is_fd_valid(int fd);

/*
 * Kiểm tra socket client mới nhận (fd < FD_SETSIZE) và bật O_NONBLOCK.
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
 * Tự kiểm tra fd < FD_SETSIZE và bật O_NONBLOCK cho socket client; socket không hợp lệ sẽ bị đóng và bỏ qua.
 * Trả fd >= 0 nếu nhận được client hợp lệ, -1 nếu hết kết nối đang chờ (EAGAIN/EWOULDBLOCK) hoặc có lỗi.
 */
int server_net_accept_client(int listener);

#endif /* SERVER_NET_H */
