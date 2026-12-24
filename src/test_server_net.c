#include "server_net.h"
#include "protocol.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

static int pass_count = 0;
static int fail_count = 0;

static void check(const char *name, int condition) {
    if (condition) {
        printf("[PASS] %s\n", name);
        pass_count++;
    } else {
        printf("[FAIL] %s\n", name);
        fail_count++;
    }
}

/* [ngoài bài giảng] Kiểm tra cờ O_NONBLOCK bằng fcntl(F_GETFL) để xác nhận socket bất đồng bộ */
static int is_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    return (flags >= 0 && (flags & O_NONBLOCK) != 0);
}

/* [ngoài bài giảng] Kiểm tra SO_KEEPALIVE và các thông số TCP_KEEP* bằng getsockopt() */
static int has_expected_keepalive(int fd) {
    int enabled = 0;
    int idle = 0;
    int interval = 0;
    int count = 0;
    socklen_t len = sizeof(int);

    if (getsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &enabled, &len) < 0 || enabled == 0) {
        return 0;
    }
    len = sizeof(int);
    if (getsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, &len) < 0 ||
        idle != SERVER_NET_KEEPALIVE_IDLE) {
        return 0;
    }
    len = sizeof(int);
    if (getsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &interval, &len) < 0 ||
        interval != SERVER_NET_KEEPALIVE_INTVL) {
        return 0;
    }
    len = sizeof(int);
    if (getsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &count, &len) < 0 ||
        count != SERVER_NET_KEEPALIVE_CNT) {
        return 0;
    }
    return 1;
}

/*
 * [ngoài bài giảng] Dùng getsockname() và ntohs() lấy họ địa chỉ (IPv4/IPv6) và cổng thực tế
 * do hệ điều hành tự cấp khi bind với cổng "0".
 */
static int get_bound_endpoint(int listener, int *out_family, int *out_port) {
    struct sockaddr_storage addr;
    socklen_t len = sizeof(addr);

    if (getsockname(listener, (struct sockaddr *)&addr, &len) < 0) {
        return -1;
    }

    if (addr.ss_family == AF_INET) {
        const struct sockaddr_in *in = (const struct sockaddr_in *)&addr;
        *out_family = AF_INET;
        *out_port = ntohs(in->sin_port);
        return 0;
    }

    if (addr.ss_family == AF_INET6) {
        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)&addr;
        *out_family = AF_INET6;
        *out_port = ntohs(in6->sin6_port);
        return 0;
    }

    return -1;
}

/* Kết nối TCP loopback (127.0.0.1 hoặc ::1) tới cổng đang lắng nghe của listener */
static int connect_loopback(int family, int port) {
    // Theo bài giảng mục 2.3: tạo TCP socket bằng socket() và kết nối bằng connect().
    int fd = socket(family, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        return -1;
    }

    if (family == AF_INET6) {
        struct sockaddr_in6 addr6;
        memset(&addr6, 0, sizeof(addr6));
        addr6.sin6_family = AF_INET6;
        addr6.sin6_port = htons((uint16_t)port);
        // Theo bài giảng mục 2.2: chuyển chuỗi địa chỉ loopback sang dạng nhị phân bằng inet_pton().
        if (inet_pton(AF_INET6, "::1", &addr6.sin6_addr) != 1 ||
            connect(fd, (struct sockaddr *)&addr6, sizeof(addr6)) < 0) {
            close(fd);
            return -1;
        }
        return fd;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    addr.sin_port = htons((uint16_t)port);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

/* Chờ fd sẵn sàng đọc trong timeout_ms để tránh sai lệch thời điểm trên loopback */
static int wait_readable(int fd, int timeout_ms) {
    // Theo bài giảng mục 3.5: dùng select(), fd_set và struct timeval chờ sự kiện đọc có giới hạn thời gian.
    fd_set rfds;
    struct timeval tv;

    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;

    return select(fd + 1, &rfds, NULL, NULL, &tv);
}

int main(void) {
    printf("============================================================\n");
    printf("   KIEM THU MODULE SERVER_NET (TEST SERVER NET)\n");
    printf("============================================================\n");

    /* 1. Kiểm tra giới hạn mô tả socket theo FD_SETSIZE và hằng MAX_CONNECTIONS */
    check("server_net_is_fd_valid(-1) == 0", server_net_is_fd_valid(-1) == 0);
    check("server_net_is_fd_valid(0) == 1", server_net_is_fd_valid(0) == 1);
    check("server_net_is_fd_valid(FD_SETSIZE - 1) == 1",
          server_net_is_fd_valid(FD_SETSIZE - 1) == 1);
    check("server_net_is_fd_valid(FD_SETSIZE) == 0",
          server_net_is_fd_valid(FD_SETSIZE) == 0);

    check("MAX_CONNECTIONS >= 61 (load_test) va < FD_SETSIZE",
          MAX_CONNECTIONS >= 61 && MAX_CONNECTIONS < FD_SETSIZE);
    check("server_net_can_accept(0, MAX_CONNECTIONS) == 1",
          server_net_can_accept(0, MAX_CONNECTIONS) == 1);
    check("server_net_can_accept(MAX_CONNECTIONS - 1, MAX_CONNECTIONS) == 1",
          server_net_can_accept(MAX_CONNECTIONS - 1, MAX_CONNECTIONS) == 1);
    check("server_net_can_accept(MAX_CONNECTIONS, MAX_CONNECTIONS) == 0",
          server_net_can_accept(MAX_CONNECTIONS, MAX_CONNECTIONS) == 0);
    check("server_net_can_accept(-1, MAX_CONNECTIONS) == 0",
          server_net_can_accept(-1, MAX_CONNECTIONS) == 0);
    check("server_net_can_accept(0, 0) == 0",
          server_net_can_accept(0, 0) == 0);
    check("server_net_can_accept(0, FD_SETSIZE) == 0",
          server_net_can_accept(0, FD_SETSIZE) == 0);

    /* 2. Kiểm tra đặt chế độ non-blocking và TCP Keepalive */
    check("server_net_set_nonblocking(-1) == -1",
          server_net_set_nonblocking(-1) == -1);
    check("server_net_enable_keepalive(-1) == -1",
          server_net_enable_keepalive(-1) == -1);

    int raw_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    check("Tao socket tam de test non-blocking va keepalive", raw_sock >= 0);
    if (raw_sock >= 0) {
        check("server_net_set_nonblocking(raw_sock) == 0",
              server_net_set_nonblocking(raw_sock) == 0);
        check("Socket da duoc bat co O_NONBLOCK", is_nonblocking(raw_sock));
        check("server_net_enable_keepalive(raw_sock) == 0",
              server_net_enable_keepalive(raw_sock) == 0);
        check("Socket da bat SO_KEEPALIVE va TCP_KEEP* (30s/10s/3)",
              has_expected_keepalive(raw_sock));

        /* Kiểm tra server_net_prepare_client với socket hợp lệ, fd âm, fd đã đóng và >= FD_SETSIZE */
        check("server_net_prepare_client(raw_sock) tra ve dung fd",
              server_net_prepare_client(raw_sock) == raw_sock);
        check("server_net_prepare_client(-1) == -1",
              server_net_prepare_client(-1) == -1);

        // [ngoài bài giảng] Thử nhân bản fd lên đúng vị trí FD_SETSIZE (nếu ulimit -n cho phép) để kiểm tra đóng fd vượt ngưỡng.
        int over_fd = dup2(raw_sock, FD_SETSIZE);
        if (over_fd == FD_SETSIZE) {
            check("server_net_prepare_client(FD_SETSIZE) tu choi va dong fd",
                  server_net_prepare_client(over_fd) == -1 &&
                  fcntl(over_fd, F_GETFD) < 0);
        }

        int closed_fd = raw_sock;
        close(closed_fd);
        check("server_net_prepare_client(fd da dong) == -1",
              server_net_prepare_client(closed_fd) == -1);

        /* Kiểm tra server_net_reject_full với fd âm và fd đã đóng (không crash) */
        server_net_reject_full(-1, MAX_CONNECTIONS, MAX_CONNECTIONS);
        server_net_reject_full(closed_fd, MAX_CONNECTIONS, MAX_CONNECTIONS);
        check("server_net_reject_full(-1 va fd da dong) xu ly an toan", 1);
    }

    /* 3. Kiểm tra các tham số cổng không hợp lệ của server_net_create_listener */
    check("server_net_create_listener(NULL) == -1",
          server_net_create_listener(NULL) == -1);
    check("server_net_create_listener(\"\") == -1",
          server_net_create_listener("") == -1);
    check("server_net_create_listener(ten dich vu khong ton tai) == -1",
          server_net_create_listener("khong_ton_tai_service_999") == -1);

    /* 4. Tạo listener trên cổng "0" (HĐH tự cấp cổng rảnh) và kiểm tra tùy chọn socket */
    int listener = server_net_create_listener("0");
    check("server_net_create_listener(\"0\") thanh cong va < FD_SETSIZE",
          listener >= 0 && listener < FD_SETSIZE);

    int family = AF_INET;
    int port = 0;
    if (listener >= 0) {
        // [ngoài bài giảng] Dùng getsockopt(SO_REUSEADDR) để xác nhận tùy chọn đã được bật trên listener.
        int reuse = 0;
        socklen_t optlen = sizeof(reuse);
        int opt_ok = (getsockopt(listener, SOL_SOCKET, SO_REUSEADDR,
                                 &reuse, &optlen) == 0 && reuse != 0);
        check("Listener da bat SO_REUSEADDR", opt_ok);
        check("Listener o che do O_NONBLOCK", is_nonblocking(listener));

        /* Chưa có client nào -> accept non-blocking trả -1 ngay với EAGAIN/EWOULDBLOCK */
        errno = 0;
        int none_fd = server_net_accept_client(listener);
        check("server_net_accept_client() khi chua co client tra -1 (EAGAIN/EWOULDBLOCK)",
              none_fd == -1 && (errno == EAGAIN || errno == EWOULDBLOCK));

        /* Truyền fd lỗi cho accept -> ghi lỗi và trả -1 */
        check("server_net_accept_client(-1) == -1",
              server_net_accept_client(-1) == -1);

        check("Lay cong thuc te cua listener bang getsockname()",
              get_bound_endpoint(listener, &family, &port) == 0 && port > 0);

        /* 5. Kết nối 2 client loopback và kiểm tra accept + non-blocking + truyền dữ liệu */
        int c1 = connect_loopback(family, port);
        int c2 = connect_loopback(family, port);
        check("Hai client loopback ket noi duoc toi listener",
              c1 >= 0 && c2 >= 0);

        int s1 = -1;
        int s2 = -1;
        if (c1 >= 0 && c2 >= 0) {
            if (wait_readable(listener, 500) > 0) {
                s1 = server_net_accept_client(listener);
            }
            if (wait_readable(listener, 500) > 0) {
                s2 = server_net_accept_client(listener);
            }

            check("Accept duoc 2 socket client hop le, khac nhau va < FD_SETSIZE",
                  s1 >= 0 && s2 >= 0 && s1 != s2 &&
                  s1 < FD_SETSIZE && s2 < FD_SETSIZE);
            check("Ca 2 socket client duoc dat O_NONBLOCK",
                  is_nonblocking(s1) && is_nonblocking(s2));
            check("Ca 2 socket client duoc bat TCP Keepalive (30s/10s/3)",
                  has_expected_keepalive(s1) && has_expected_keepalive(s2));

            /* Thử gửi/nhận dữ liệu qua cặp (c1, s1) */
            const char *ping = "ping";
            char buf[16];
            memset(buf, 0, sizeof(buf));
            ssize_t sent = send(c1, ping, strlen(ping), 0);
            ssize_t recvd = (wait_readable(s1, 500) > 0)
                                ? recv(s1, buf, sizeof(buf) - 1, 0)
                                : -1;
            check("Truyen nhan TCP loopback qua socket vua accept thanh cong",
                  sent == (ssize_t)strlen(ping) &&
                  recvd == (ssize_t)strlen(ping) &&
                  strcmp(buf, ping) == 0);

            /* Không còn kết nối chờ -> gọi accept tiếp phải trả -1 ngay */
            errno = 0;
            int extra = server_net_accept_client(listener);
            check("Het ket noi cho -> server_net_accept_client() tra -1 (EAGAIN/EWOULDBLOCK)",
                  extra == -1 && (errno == EAGAIN || errno == EWOULDBLOCK));

            /* 5b. Mô phỏng vượt giới hạn kết nối: gửi 207 INVALID STATE|SERVER FULL rồi đóng socket */
            int c3 = connect_loopback(family, port);
            int s3 = (c3 >= 0 && wait_readable(listener, 500) > 0)
                         ? server_net_accept_client(listener)
                         : -1;
            check("Accept client thu 3 de test tu choi SERVER FULL",
                  c3 >= 0 && s3 >= 0);
            if (c3 >= 0 && s3 >= 0) {
                check("server_net_can_accept(2, 2) == 0 khi da dat gioi han",
                      server_net_can_accept(2, 2) == 0);
                server_net_reject_full(s3, 2, 2);

                Packet err_pkt;
                int got_err = (wait_readable(c3, 500) > 0)
                                  ? recv_packet(c3, &err_pkt)
                                  : -1;
                check("Client vuot nguong nhan dung CMD_ERROR \"207 INVALID STATE|SERVER FULL\"",
                      got_err > 0 &&
                      err_pkt.header.command_type == CMD_ERROR &&
                      strcmp(err_pkt.payload, "207 INVALID STATE|SERVER FULL") == 0);

                Packet eof_pkt;
                int got_eof = (wait_readable(c3, 500) > 0)
                                  ? recv_packet(c3, &eof_pkt)
                                  : -1;
                check("Sau khi gui SERVER FULL, server da dong socket (client doc duoc EOF)",
                      got_eof == 0 && fcntl(s3, F_GETFD) < 0);
            }
            if (c3 >= 0) close(c3);
        }

        if (s1 >= 0) close(s1);
        if (s2 >= 0) close(s2);
        if (c1 >= 0) close(c1);
        if (c2 >= 0) close(c2);

        /* 6. Tạo listener trùng cổng đang có người lắng nghe -> bind() thất bại và trả -1 */
        char port_str[16];
        snprintf(port_str, sizeof(port_str), "%d", port);
        int dup1 = server_net_create_listener(port_str);
        int dup2 = -1;
        if (dup1 >= 0) {
            /* Trường hợp AF_UNSPEC tách riêng IPv4 và IPv6 (IPV6_V6ONLY=1), lần gọi thứ 3 chắc chắn hết địa chỉ */
            dup2 = server_net_create_listener(port_str);
        }
        check("server_net_create_listener() that bai khi cong da bi chiem het",
              dup1 == -1 || dup2 == -1);
        if (dup2 >= 0) close(dup2);
        if (dup1 >= 0) close(dup1);

        close(listener);
    }

    printf("------------------------------------------------------------\n");
    printf("Tong ket test_server_net: %d PASS, %d FAIL\n", pass_count, fail_count);
    return (fail_count > 0) ? 1 : 0;
}
