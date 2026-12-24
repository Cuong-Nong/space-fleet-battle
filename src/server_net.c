#include "server_net.h"
#include "logger.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

int server_net_set_nonblocking(int fd) {
    // [ngoài bài giảng] Gọi fcntl(fd, F_GETFL, 0) trước để bảo toàn các cờ cũ khi bật thêm O_NONBLOCK.
    // Theo bài giảng mục 3.1: chuyển socket sang chế độ bất đồng bộ (Non-blocking) bằng fcntl() và O_NONBLOCK.
    int flags = fcntl(fd, F_GETFL, 0);

    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        return -1;
    }

    return 0;
}

int server_net_is_fd_valid(int fd) {
    // [ngoài bài giảng] Kiểm tra tường minh 0 <= fd < FD_SETSIZE để tránh ghi tràn fd_set của select() (mục 3.5).
    return (fd >= 0 && fd < FD_SETSIZE) ? 1 : 0;
}

int server_net_prepare_client(int fd) {
    // Theo bài giảng mục 3.1: đặt socket client mới chấp nhận sang chế độ non-blocking.
    if (!server_net_is_fd_valid(fd) || server_net_set_nonblocking(fd) < 0) {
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
        // Theo bài giảng mục 2.3: chấp nhận kết nối TCP từ client bằng hàm accept().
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
