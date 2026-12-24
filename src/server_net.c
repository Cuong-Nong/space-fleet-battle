#include "server_net.h"
#include "protocol.h"
#include "logger.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

/* [ngoài bài giảng] Kiểm tra tĩnh lúc biên dịch để chắc chắn MAX_CONNECTIONS luôn nhỏ hơn FD_SETSIZE. */
_Static_assert(MAX_CONNECTIONS > 0 && MAX_CONNECTIONS < FD_SETSIZE,
               "MAX_CONNECTIONS must be positive and strictly less than FD_SETSIZE");

int server_net_set_nonblocking(int fd) {
    // [ngoài bài giảng] Gọi fcntl(fd, F_GETFL, 0) trước để bảo toàn các cờ cũ khi bật thêm O_NONBLOCK.
    // Theo bài giảng mục 3.1: chuyển socket sang chế độ bất đồng bộ (Non-blocking) bằng fcntl() và O_NONBLOCK.
    int flags = fcntl(fd, F_GETFL, 0);

    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        return -1;
    }

    return 0;
}

int server_net_enable_keepalive(int fd) {
    int enable = 1;
    int idle = SERVER_NET_KEEPALIVE_IDLE;
    int interval = SERVER_NET_KEEPALIVE_INTVL;
    int count = SERVER_NET_KEEPALIVE_CNT;

    // [ngoài bài giảng] Bật SO_KEEPALIVE + TCP_KEEPIDLE (30s) + TCP_KEEPINTVL (10s) + TCP_KEEPCNT (3)
    // để tầng TCP tự dò peer chết (rút cáp/mất mạng đột ngột) rồi báo lỗi qua recv(),
    // tránh dùng idle timeout ở tầng ứng dụng vì sẽ ngắt nhầm người chơi đang ngồi chờ trong sảnh.
    if (setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &enable, sizeof(enable)) < 0 ||
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle)) < 0 ||
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof(interval)) < 0 ||
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof(count)) < 0) {
        return -1;
    }

    return 0;
}

int server_net_is_fd_valid(int fd) {
    // Theo bài giảng mục 3.5: fd_set của select() có giới hạn FD_SETSIZE (1024), nên chỉ nhận 0 <= fd < FD_SETSIZE.
    return (fd >= 0 && fd < FD_SETSIZE) ? 1 : 0;
}

int server_net_can_accept(int active_connections, int max_connections) {
    // Theo bài giảng mục 3.5: ngưỡng kết nối đồng thời phải nhỏ hơn FD_SETSIZE để chừa fd cho listener và log.
    if (max_connections <= 0 || max_connections >= FD_SETSIZE) {
        return 0;
    }
    return (active_connections >= 0 && active_connections < max_connections) ? 1 : 0;
}

void server_net_reject_full(int fd, int active_connections, int max_connections) {
    Packet err_pkt;

    if (fd < 0) {
        return;
    }

    // Theo bài giảng mục 4.3 & 2.3: gửi phản hồi mã lỗi 3 chữ số cho client rồi đóng socket bằng close().
    packet_set(&err_pkt, CMD_ERROR, "207 INVALID STATE|SERVER FULL");
    if (send_packet(fd, &err_pkt) < 0) {
        LOG_WARN("Khong gui duoc thong bao SERVER FULL toi fd=%d", fd);
    }

    LOG_WARN("Rejecting client fd=%d: server full (%d/%d)",
             fd, active_connections, max_connections);
    // Theo bài giảng mục 2.3: shutdown(SHUT_WR) báo hết dữ liệu trước khi close() để client kịp đọc gói lỗi.
    shutdown(fd, SHUT_WR);
    close(fd);
}

int server_net_prepare_client(int fd) {
    // Theo bài giảng mục 3.1: đặt socket client mới chấp nhận sang chế độ non-blocking.
    // [ngoài bài giảng] Bật thêm TCP Keepalive để phát hiện kết nối chết (rút cáp) cho mọi client.
    if (!server_net_is_fd_valid(fd) ||
        server_net_set_nonblocking(fd) < 0 ||
        server_net_enable_keepalive(fd) < 0) {
        LOG_WARN("Rejecting client: descriptor unavailable (fd=%d)", fd);
        if (fd >= 0) {
            // Theo bài giảng mục 2.3: đóng socket không sử dụng bằng close().
            close(fd);
        }
        return -1;
    }

    return fd;
}

/*
 * Thử tạo và khởi tạo socket lắng nghe cho một địa chỉ do getaddrinfo() trả về.
 * Trả fd >= 0 nếu thành công, -1 nếu không bind/listen được trên địa chỉ này.
 */
static int try_bind_address(const struct addrinfo *address) {
    int reuse_address = 1;

    // Theo bài giảng mục 2.3: tạo socket TCP bằng hàm socket().
    int listener = socket(address->ai_family, address->ai_socktype,
                          address->ai_protocol);
    if (listener < 0) {
        return -1;
    }

    // [ngoài bài giảng] Dùng setsockopt(SO_REUSEADDR) để bind lại ngay trên cổng đang ở trạng thái TIME_WAIT.
    // Theo bài giảng mục 2.3: gắn socket với địa chỉ bằng bind() và chuyển sang chờ kết nối bằng listen().
    // [ngoài bài giảng] Dùng SOMAXCONN lấy độ dài hàng đợi tối đa của hệ thống thay vì hằng số 5..128 ở mục 2.3.
    if (!server_net_is_fd_valid(listener) ||
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse_address,
                   sizeof(reuse_address)) < 0 ||
        server_net_set_nonblocking(listener) < 0 ||
        bind(listener, address->ai_addr, address->ai_addrlen) < 0 ||
        listen(listener, SOMAXCONN) < 0) {
        // Theo bài giảng mục 2.3: đóng socket bằng close() khi khởi tạo thất bại.
        close(listener);
        return -1;
    }

    return listener;
}

int server_net_create_listener(const char *port) {
    struct addrinfo hints;
    struct addrinfo *addresses = NULL;
    struct addrinfo *address;
    int listener = -1;
    int result;

    if (port == NULL || port[0] == '\0') {
        LOG_ERROR("Invalid port for listening socket");
        return -1;
    }

    // Theo bài giảng mục 2.2: chuẩn bị struct addrinfo và gọi getaddrinfo() để phân giải địa chỉ cổng.
    // [ngoài bài giảng] Dùng AF_UNSPEC và AI_PASSIVE để lắng nghe linh hoạt trên mọi giao diện IPv4/IPv6.
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;

    result = getaddrinfo(NULL, port, &hints, &addresses);
    if (result != 0) {
        // Theo bài giảng mục 2.2: dùng gai_strerror() chuyển mã lỗi getaddrinfo() thành chuỗi mô tả.
        LOG_ERROR("getaddrinfo failed: %s", gai_strerror(result));
        return -1;
    }

    for (address = addresses; address != NULL; address = address->ai_next) {
        listener = try_bind_address(address);
        if (listener >= 0) {
            break;
        }
    }

    // Theo bài giảng mục 2.2: giải phóng danh sách kết quả của getaddrinfo() bằng freeaddrinfo().
    freeaddrinfo(addresses);
    if (listener < 0) {
        LOG_ERROR("Could not create listening socket on port %s", port);
    }
    return listener;
}

int server_net_accept_client(int listener) {
    for (;;) {
        // Theo bài giảng mục 2.3: chấp nhận kết nối TCP mới bằng hàm accept().
        int fd = accept(listener, NULL, NULL);

        if (fd < 0) {
            // [ngoài bài giảng] Thử gọi lại accept() nếu bị tín hiệu hệ thống làm gián đoạn (EINTR).
            if (errno == EINTR) {
                continue;
            }
            // Theo bài giảng mục 3.1: socket non-blocking chưa có kết nối mới sẽ trả EWOULDBLOCK/EAGAIN.
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                // Theo bài giảng mục 2.3: đọc errno và dùng strerror() để ghi mô tả lỗi.
                LOG_ERROR("accept failed: %s", strerror(errno));
            }
            return -1;
        }

        fd = server_net_prepare_client(fd);
        if (fd >= 0) {
            return fd;
        }
    }
}
