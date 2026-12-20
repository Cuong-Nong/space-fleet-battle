#include "session.h"
#include "protocol.h"
#include "logger.h"

#include <string.h>

/*
 * [ngoài bài giảng] Lưu phiên kết nối bằng mảng ánh xạ trực tiếp theo socket fd (truy cập O(1));
 * bài giảng mục 3.1 dùng mảng clients[] lưu danh sách fd duyệt tuyến tính.
 */
Session sessions[MAX_CLIENTS];

/* Kiểm tra fd có nằm trong giới hạn chỉ số mảng hay không */
static int is_fd_in_range(int fd) {
    return (fd >= 0 && fd < MAX_CLIENTS);
}

/* Đưa một ô trong mảng sessions về trạng thái trống ban đầu */
static void clear_slot(int fd) {
    if (!is_fd_in_range(fd)) {
        return;
    }
    sessions[fd].socket_fd = -1;
    sessions[fd].connected = 0;
    sessions[fd].user_id = 0;
    sessions[fd].username[0] = '\0';
    sessions[fd].is_logged_in = 0;
    sessions[fd].team_id = -1;
    sessions[fd].is_in_game = 0;
}

void session_init_all(void) {
    for (int i = 0; i < MAX_CLIENTS; i++) {
        clear_slot(i);
    }
}

int session_open(int fd) {
    if (!is_fd_in_range(fd)) {
        return -1;
    }
    /* Xóa sạch dữ liệu cũ (nếu có) trước khi đánh dấu kết nối mới */
    clear_slot(fd);
    sessions[fd].socket_fd = fd;
    sessions[fd].connected = 1;
    return 0;
}

void session_reset(int fd) {
    if (!is_fd_in_range(fd)) {
        return;
    }
    clear_slot(fd);
}

int session_is_valid_fd(int fd) {
    if (!is_fd_in_range(fd)) {
        return 0;
    }
    return (sessions[fd].connected == 1) ? 1 : 0;
}

int session_is_logged_in(int fd) {
    if (!session_is_valid_fd(fd)) {
        return 0;
    }
    return (sessions[fd].is_logged_in == 1) ? 1 : 0;
}

int session_find_by_user_id(int user_id) {
    if (user_id <= 0) {
        return -1;
    }
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (sessions[i].connected == 1 &&
            sessions[i].is_logged_in == 1 &&
            sessions[i].user_id == user_id) {
            return i;
        }
    }
    return -1;
}

int session_find_by_username(const char *name) {
    if (name == NULL) {
        return -1;
    }
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (sessions[i].connected == 1 &&
            sessions[i].is_logged_in == 1 &&
            strcmp(sessions[i].username, name) == 0) {
            return i;
        }
    }
    return -1;
}

SessionState session_get_state(int fd) {
    if (!session_is_logged_in(fd)) {
        return STATE_CONNECTED;
    }
    if (sessions[fd].is_in_game) {
        return STATE_IN_MATCH;
    }
    return (sessions[fd].team_id != -1) ? STATE_IN_TEAM : STATE_LOBBY;
}

/*
 * Bảng phân quyền: trả 1 nếu lệnh được phép ở trạng thái state, ngược lại trả 0.
 * Cần giữ khớp với hàm visible() trong client.c (menu lệnh theo ngữ cảnh).
 */
static int is_command_allowed(SessionState state, int command_type) {
    switch (command_type) {
        case CMD_REGISTER:
        case CMD_LOGIN:
            return state == STATE_CONNECTED;

        case CMD_LOGOUT:
        case CMD_LIST_TEAMS:
        case CMD_LIST_MEMBERS:
            return state == STATE_LOBBY || state == STATE_IN_TEAM;

        case CMD_CREATE_TEAM:
        case CMD_JOIN_REQUEST:
        case CMD_INVITE_ACCEPT:
            return state == STATE_LOBBY;

        /* Quyền đội trưởng do từng handler trong team.c kiểm tra tiếp (203 DENIED) */
        case CMD_DELETE_TEAM:
        case CMD_JOIN_APPROVE:
        case CMD_INVITE:
        case CMD_LEAVE_TEAM:
        case CMD_KICK_MEMBER:
        case CMD_CHALLENGE:
        case CMD_CHALLENGE_ACCEPT:
        case CMD_START_GAME:
            return state == STATE_IN_TEAM;

        case CMD_CHEST_ANSWER:
        case CMD_BUY_ITEM:
        case CMD_ATTACK:
        case CMD_REPAIR:
            return state == STATE_IN_MATCH;

        /* Các gói chỉ đi từ server xuống client và mã lệnh lạ */
        default:
            return 0;
    }
}

int check_auth(int fd, int command_type) {
    if (!session_is_valid_fd(fd)) {
        return 0;
    }

    SessionState state = session_get_state(fd);
    if (is_command_allowed(state, command_type)) {
        return 1;
    }

    /*
     * Theo bài giảng mục 4.3: giao thức làm việc theo phiên có xác thực và trả mã phản hồi 3 chữ số.
     * Lưu ý thiết kế: Đề gốc ghi "trả lỗi và đóng kết nối", nhưng hàm này
     * KHÔNG tự đóng kết nối. Việc đóng socket nằm ở server.c (close_client)
     * để dọn dẹp tài nguyên đúng chỗ; server.c quyết định có đóng hay chỉ từ chối lệnh.
     */
    Packet err_pkt;
    packet_set(&err_pkt, CMD_ERROR, state == STATE_CONNECTED
                   ? "204 NOT LOGGED IN"
                   : "207 INVALID STATE");
    send_packet(fd, &err_pkt);
    LOG_WARN("Rejected command %d from fd %d (state=%d)",
             command_type, fd, (int)state);
    return 0;
}
