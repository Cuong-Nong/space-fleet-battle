#include "protocol.h"

#include <sys/types.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <errno.h>
#include <stddef.h>
#include <string.h>

/*
 * Khởi tạo dữ liệu cho một Packet.
 * - command_type: Loại lệnh cần gán.
 * - payload: Chuỗi dữ liệu (nếu NULL thì coi như rỗng "").
 */
void packet_set(Packet *pkt, int command_type, const char *payload) {
    if (pkt == NULL) {
        return;
    }

    pkt->header.command_type = command_type;

    if (payload == NULL) {
        pkt->header.payload_len = 0;
        pkt->payload[0] = '\0';
    } else {
        size_t len = strlen(payload);
        if (len > MAX_LEN) {
            len = MAX_LEN;
        }
        memcpy(pkt->payload, payload, len);
        pkt->payload[len] = '\0';
        pkt->header.payload_len = (int32_t)len;
    }
}

/*
 * Hàm phụ trợ: Gửi chính xác len byte dữ liệu qua socket.
 * Theo bài giảng mục 2.1 & 2.3: TCP là giao thức hướng dòng nên send() trả về
 * số byte thực sự gửi được (có thể ít hơn len), cần lặp để gửi đủ.
 */
static int send_all(int fd, const void *buf, size_t len) {
    size_t total_sent = 0;
    const char *ptr = (const char *)buf;

    while (total_sent < len) {
        // Theo bài giảng mục 2.3: hàm send() hỗ trợ cờ MSG_NOSIGNAL để tránh SIGPIPE khi bên kia đóng kết nối
        ssize_t bytes_sent = send(fd, ptr + total_sent, len - total_sent, MSG_NOSIGNAL);

        if (bytes_sent < 0) {
            // [ngoài bài giảng] Xử lý EINTR để thử lại khi bị tín hiệu ngắt; bài giảng không xử lý riêng EINTR
            if (errno == EINTR) {
                continue;
            }
            /* Lỗi socket thực sự */
            return -1;
        }

        if (bytes_sent == 0) {
            /* Đối phương đã đóng kết nối */
            return -1;
        }

        total_sent += (size_t)bytes_sent;
    }

    return (int)total_sent;
}

/*
 * Gửi một gói tin hoàn chỉnh gồm Header (8 byte) và Payload.
 */
int send_packet(int fd, const Packet *pkt) {
    if (pkt == NULL) {
        return -1;
    }

    /* Kiểm tra độ dài payload hợp lệ trong khoảng [0, MAX_LEN] */
    if (pkt->header.payload_len < 0 || pkt->header.payload_len > MAX_LEN) {
        return -1;
    }

    // Theo bài giảng mục 2.2 & 2.3: chuyển dữ liệu sang network byte order (big-endian) bằng htonl()
    PacketHeader net_header;
    net_header.payload_len = htonl(pkt->header.payload_len);
    net_header.command_type = htonl(pkt->header.command_type);

    /* 1. Gửi Header 8 byte */
    if (send_all(fd, &net_header, sizeof(net_header)) < 0) {
        return -1;
    }

    /* 2. Gửi Payload nếu có dữ liệu */
    if (pkt->header.payload_len > 0) {
        if (send_all(fd, pkt->payload, (size_t)pkt->header.payload_len) < 0) {
            return -1;
        }
    }

    /* Trả về tổng số byte thực tế đã gửi qua mạng */
    return (int)(sizeof(net_header) + (size_t)pkt->header.payload_len);
}

/*
 * Hàm phụ trợ: Nhận chính xác len byte dữ liệu từ socket.
 * Theo bài giảng mục 2.3 & bài tập 2.1: dữ liệu TCP có thể bị tách qua nhiều lần recv();
 * recv() trả >0 số byte thực nhận, 0 khi bên kia đóng kết nối, -1 khi lỗi.
 * Trả về:
 *   +  1: Nhận đủ len byte thành công.
 *   +  0: Bên kia đóng kết nối khi chưa nhận byte nào của lần gọi này.
 *   + -1: Lỗi socket hoặc bên kia đóng kết nối khi đang nhận dở dang.
 */
static int recv_all(int fd, void *buf, size_t len) {
    size_t total_recv = 0;
    char *ptr = (char *)buf;

    while (total_recv < len) {
        // Theo bài giảng mục 2.3: gọi recv() với cờ mặc định 0 và kiểm tra giá trị trả về (>0, 0, -1)
        ssize_t n = recv(fd, ptr + total_recv, len - total_recv, 0);

        if (n < 0) {
            // [ngoài bài giảng] Xử lý EINTR để thử lại khi bị tín hiệu ngắt; bài giảng không xử lý riêng EINTR
            if (errno == EINTR) {
                continue;
            }
            /* Lỗi socket thực sự */
            return -1;
        }

        if (n == 0) {
            /* Bên kia đã đóng kết nối (EOF) */
            if (total_recv == 0) {
                return 0; /* Chưa nhận byte nào thì đóng bình thường */
            }
            return -1;    /* Đã nhận dở dang thì coi là lỗi đứt kết nối */
        }

        total_recv += (size_t)n;
    }

    return 1; /* Nhận đủ len byte */
}

/*
 * Nhận một gói tin hoàn chỉnh từ socket.
 * Trả về:
 *   +  1: Thành công.
 *   +  0: Bên kia đóng kết nối bình thường trước khi truyền gói mới.
 *   + -1: Lỗi socket, payload_len sai hoặc đóng kết nối giữa chừng.
 */
int recv_packet(int fd, Packet *pkt) {
    if (pkt == NULL) {
        return -1;
    }

    /* 1. Đọc đủ 8 byte header */
    PacketHeader net_header;
    int ret = recv_all(fd, &net_header, sizeof(net_header));

    if (ret == 0) {
        /* Bên kia đóng kết nối trước khi gửi bất kỳ byte nào */
        return 0;
    }
    if (ret < 0) {
        /* Lỗi socket hoặc đóng giữa chừng khi nhận header */
        return -1;
    }

    // [ngoài bài giảng] ntohl() là hàm đối xứng của htonl() (mục 2.2/2.3) để đổi từ network byte order về host byte order
    pkt->header.payload_len = ntohl(net_header.payload_len);
    pkt->header.command_type = ntohl(net_header.command_type);

    /* 3. Kiểm tra an toàn: payload_len phải nằm trong khoảng [0, MAX_LEN] */
    if (pkt->header.payload_len < 0 || pkt->header.payload_len > MAX_LEN) {
        return -1; /* Không đọc tiếp để chống tràn bộ đệm */
    }

    /* 4. Đọc đúng payload_len byte nếu có payload */
    if (pkt->header.payload_len > 0) {
        int payload_ret = recv_all(fd, pkt->payload, (size_t)pkt->header.payload_len);

        if (payload_ret != 1) {
            /* Lỗi hoặc bên kia đóng kết nối khi đang gửi dở payload */
            return -1;
        }
    }

    /* 5. Luôn thêm ký tự kết thúc chuỗi '\0' an toàn */
    pkt->payload[pkt->header.payload_len] = '\0';

    return 1;
}
