#include "protocol.h"

#include <sys/types.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <errno.h>
#include <stddef.h>
#include <limits.h>
#include <string.h>
#include <strings.h>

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

/* ===================== Tầng nội dung (payload parser) ===================== */

/*
 * Bảng lệnh dùng chung: tên text, cú pháp payload (cho HELP) và chiều gửi.
 * Thứ tự trùng với thứ tự trong enum CommandType.
 */
typedef struct {
    int cmd;
    const char *name;
    const char *usage;
    int from_client; /* 1: Client -> Server; 0: Server -> Client */
} CommandInfo;

static const CommandInfo COMMANDS[] = {
    {CMD_REGISTER,         "REGISTER",         "username|password",                  1},
    {CMD_LOGIN,            "LOGIN",            "username|password",                  1},
    {CMD_LOGOUT,           "LOGOUT",           "(rong)",                             1},
    {CMD_CREATE_TEAM,      "CREATE_TEAM",      "team_name",                          1},
    {CMD_DELETE_TEAM,      "DELETE_TEAM",      "team_id",                            1},
    {CMD_LIST_TEAMS,       "LIST_TEAMS",       "(rong)",                             1},
    {CMD_LIST_MEMBERS,     "LIST_MEMBERS",     "team_id",                            1},
    {CMD_JOIN_REQUEST,     "JOIN_REQUEST",     "team_id",                            1},
    {CMD_JOIN_APPROVE,     "JOIN_APPROVE",     "username|1_hoac_0",                  1},
    {CMD_INVITE,           "INVITE",           "username",                           1},
    {CMD_INVITE_ACCEPT,    "INVITE_ACCEPT",    "team_id|1_hoac_0",                   1},
    {CMD_LEAVE_TEAM,       "LEAVE_TEAM",       "(rong)",                             1},
    {CMD_KICK_MEMBER,      "KICK_MEMBER",      "username",                           1},
    {CMD_CHALLENGE,        "CHALLENGE",        "target_team_id",                     1},
    {CMD_CHALLENGE_ACCEPT, "CHALLENGE_ACCEPT", "challenger_team_id|1_hoac_0",        1},
    {CMD_START_GAME,       "START_GAME",       "(rong)",                             1},
    {CMD_BROADCAST_CHEST,  "BROADCAST_CHEST",  "",                                   0},
    {CMD_CHEST_ANSWER,     "CHEST_ANSWER",     "chest_id|dap_an",                    1},
    {CMD_BUY_ITEM,         "BUY_ITEM",         "item_code (1..6)",                   1},
    {CMD_ATTACK,           "ATTACK",           "target_username|weapon_code (1..3)", 1},
    {CMD_REPAIR,           "REPAIR",           "hp_amount (> 0)",                    1},
    {CMD_STATE_UPDATE,     "STATE_UPDATE",     "",                                   0},
    {CMD_GAME_OVER,        "GAME_OVER",        "",                                   0},
    {CMD_NOTIFY,           "NOTIFY",           "",                                   0},
    {CMD_OK,               "OK",               "",                                   0},
    {CMD_ERROR,            "ERROR",            "",                                   0},
};

#define COMMAND_COUNT (sizeof(COMMANDS) / sizeof(COMMANDS[0]))

static const CommandInfo *find_command(int cmd) {
    for (size_t i = 0; i < COMMAND_COUNT; i++) {
        if (COMMANDS[i].cmd == cmd) {
            return &COMMANDS[i];
        }
    }
    return NULL;
}

const char *protocol_cmd_name(int cmd) {
    const CommandInfo *info = find_command(cmd);
    return info ? info->name : NULL;
}

int protocol_cmd_from_name(const char *name) {
    if (name == NULL) {
        return -1;
    }
    for (size_t i = 0; i < COMMAND_COUNT; i++) {
        // [ngoài bài giảng] strcasecmp() so sánh chuỗi không phân biệt hoa thường (POSIX <strings.h>)
        if (COMMANDS[i].from_client && strcasecmp(COMMANDS[i].name, name) == 0) {
            return COMMANDS[i].cmd;
        }
    }
    return -1;
}

int protocol_is_client_cmd(int cmd) {
    const CommandInfo *info = find_command(cmd);
    return info != NULL && info->from_client;
}

const char *protocol_cmd_usage(int cmd) {
    const CommandInfo *info = find_command(cmd);
    return info ? info->usage : "";
}

int protocol_serialize(Packet *pkt, int cmd, const char *const fields[], int count) {
    if (pkt == NULL || count < 0 || (count > 0 && fields == NULL)) {
        return -1;
    }

    char buf[MAX_LEN + 1];
    size_t used = 0;
    for (int i = 0; i < count; i++) {
        const char *field = fields[i] ? fields[i] : "";
        size_t len = strlen(field);
        /* Trường không được chứa dấu phân tách, nếu không bên nhận sẽ tách sai */
        if (memchr(field, PROTOCOL_SEP, len) != NULL) {
            return -1;
        }
        if (used + len + (i > 0 ? 1u : 0u) > MAX_LEN) {
            return -1; /* Không cắt cụt âm thầm như packet_set: báo lỗi cho bên gọi */
        }
        if (i > 0) {
            buf[used++] = PROTOCOL_SEP;
        }
        memcpy(buf + used, field, len);
        used += len;
    }
    buf[used] = '\0';
    packet_set(pkt, cmd, buf);
    return 0;
}

int protocol_deserialize(const Packet *pkt, char *buf, size_t buf_size,
                         char *fields[], int max_fields) {
    if (pkt == NULL || buf == NULL || fields == NULL || max_fields < 1) {
        return -1;
    }
    int32_t len = pkt->header.payload_len;
    if (len < 0 || len > MAX_LEN || (size_t)len >= buf_size) {
        return -1;
    }
    /* Không tin vào '\0' trong payload: chỉ lấy đúng payload_len byte */
    memcpy(buf, pkt->payload, (size_t)len);
    buf[len] = '\0';
    if (memchr(buf, '\0', (size_t)len) != NULL) {
        return -1; /* Payload chứa byte 0 giữa chừng: không phải text hợp lệ */
    }

    int count = 1;
    fields[0] = buf;
    for (char *p = buf; *p; p++) {
        if (*p == PROTOCOL_SEP) {
            if (count == max_fields) {
                return -1;
            }
            *p = '\0';
            fields[count++] = p + 1;
        }
    }
    return count;
}

int protocol_parse_uint(const char *s, int min, int max, int *out) {
    if (s == NULL || *s == '\0' || min > max) {
        return 0;
    }
    /* Tự đọc từng chữ số để từ chối "-1", "+1", " 1", "1a" và phát hiện tràn số */
    long long value = 0;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9') {
            return 0;
        }
        value = value * 10 + (*p - '0');
        if (value > INT_MAX) {
            return 0;
        }
    }
    if (value < min || value > max) {
        return 0;
    }
    if (out != NULL) {
        *out = (int)value;
    }
    return 1;
}

/* Token: 1..max_len ký tự in được, không có khoảng trắng và không có '|' */
static int valid_token(const char *s, size_t max_len) {
    size_t len = strlen(s);
    if (len == 0 || len > max_len) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c <= ' ' || c == 127 || c == PROTOCOL_SEP) {
            return 0;
        }
    }
    return 1;
}

/* Text tự do: 1..max_len byte, không có ký tự điều khiển và không có '|' (cho phép dấu cách, UTF-8) */
static int valid_text(const char *s, size_t max_len) {
    size_t len = strlen(s);
    if (len == 0 || len > max_len) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < ' ' || c == 127 || c == PROTOCOL_SEP) {
            return 0;
        }
    }
    return 1;
}

static int is_flag(const char *s) {
    return strcmp(s, "0") == 0 || strcmp(s, "1") == 0;
}

int protocol_validate_request(int cmd, const char *payload) {
    if (payload == NULL || !protocol_is_client_cmd(cmd)) {
        return 0;
    }

    Packet pkt;
    char buf[MAX_LEN + 1];
    char *f[PROTOCOL_MAX_FIELDS];
    if (strlen(payload) > MAX_LEN) {
        return 0;
    }
    packet_set(&pkt, cmd, payload);
    int n = protocol_deserialize(&pkt, buf, sizeof(buf), f, PROTOCOL_MAX_FIELDS);
    if (n < 0) {
        return 0;
    }

    switch (cmd) {
        case CMD_REGISTER:
        case CMD_LOGIN:
            return n == 2 && valid_token(f[0], PROTOCOL_TOKEN_MAX) &&
                   valid_token(f[1], PROTOCOL_TOKEN_MAX);

        case CMD_LOGOUT:
        case CMD_LIST_TEAMS:
        case CMD_LEAVE_TEAM:
        case CMD_START_GAME:
            return n == 1 && f[0][0] == '\0';

        case CMD_CREATE_TEAM:
            return n == 1 && valid_text(f[0], PROTOCOL_TOKEN_MAX);

        case CMD_INVITE:
        case CMD_KICK_MEMBER:
            return n == 1 && valid_token(f[0], PROTOCOL_TOKEN_MAX);

        case CMD_DELETE_TEAM:
        case CMD_LIST_MEMBERS:
        case CMD_JOIN_REQUEST:
        case CMD_CHALLENGE:
            return n == 1 && protocol_parse_uint(f[0], 1, INT_MAX, NULL);

        case CMD_REPAIR:
            /* Từ chối số âm, số 0 và giá trị tràn int */
            return n == 1 && protocol_parse_uint(f[0], 1, INT_MAX, NULL);

        case CMD_JOIN_APPROVE:
            return n == 2 && valid_token(f[0], PROTOCOL_TOKEN_MAX) && is_flag(f[1]);

        case CMD_INVITE_ACCEPT:
        case CMD_CHALLENGE_ACCEPT:
            return n == 2 && protocol_parse_uint(f[0], 1, INT_MAX, NULL) && is_flag(f[1]);

        case CMD_CHEST_ANSWER:
            /* chest_id phải > 0; đáp án là text tự do (có thể có dấu cách) */
            return n == 2 && protocol_parse_uint(f[0], 1, INT_MAX, NULL) &&
                   valid_text(f[1], MAX_LEN);

        case CMD_BUY_ITEM:
            return n == 1 && protocol_parse_uint(f[0], 1, 6, NULL);

        case CMD_ATTACK:
            return n == 2 && valid_token(f[0], PROTOCOL_TOKEN_MAX) &&
                   protocol_parse_uint(f[1], 1, 3, NULL);

        default:
            return 0;
    }
}
