#include "team.h"
#include "session.h"
#include "game_logic.h"
#include "logger.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

Team teams[MAX_TEAMS];

/*
 * Yêu cầu vào đội đang chờ trả lời, tra theo [ô đội][fd người chơi]. Mỗi ô là tổ hợp bit PENDING_*.
 * Mỗi cặp (đội, người chơi) có sẵn một ô nên không thể bị đầy và không có yêu cầu trùng.
 */
#define PENDING_JOIN   1    /* Người chơi xin vào, chờ đội trưởng duyệt */
#define PENDING_INVITE 2    /* Đội trưởng mời, chờ người chơi trả lời */

static unsigned char pending_requests[MAX_TEAMS][MAX_CLIENTS];

/* Lời thách đấu đang chờ trả lời, tra theo [ô đội thách đấu][ô đội bị thách đấu] */
static unsigned char pending_challenges[MAX_TEAMS][MAX_TEAMS];

static int valid_team_slot(int slot) {
    return slot >= 0 && slot < MAX_TEAMS;
}

/* Chuyển chuỗi chỉ gồm chữ số thành số nguyên dương; trả -1 nếu sai định dạng hoặc tràn int */
static int parse_positive_int(const char *s) {
    char *end;
    long value;

    if (s == NULL || !isdigit((unsigned char)*s)) {
        return -1;
    }
    errno = 0;
    value = strtol(s, &end, 10);
    if (errno == ERANGE || *end != '\0' || value <= 0 || value > INT_MAX) {
        return -1;
    }
    return (int)value;
}

/*
 * Tên đội dài 1..TEAM_NAME_MAX byte, không chỉ gồm dấu cách, không chứa ký tự điều khiển
 * và không chứa '|' hay ':' (dấu phân tách trong phản hồi LIST_TEAMS).
 */
static int valid_team_name(const char *name) {
    if (name == NULL) {
        return 0;
    }
    size_t len = strlen(name);
    if (len == 0 || len > TEAM_NAME_MAX || strspn(name, " ") == len) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        if (iscntrl((unsigned char)name[i]) || name[i] == '|' || name[i] == ':') {
            return 0;
        }
    }
    return 1;
}

/*
 * Tách payload "đối tượng|1 hoặc 0" ngay trên bộ đệm (payload còn lại phần đối tượng).
 * Trả 1 nếu đồng ý, 0 nếu từ chối, -1 nếu sai định dạng.
 */
static int split_decision(char *payload) {
    char *separator = payload == NULL ? NULL : strchr(payload, '|');
    if (separator == NULL || separator == payload ||
        (strcmp(separator + 1, "0") != 0 && strcmp(separator + 1, "1") != 0)) {
        return -1;
    }
    *separator = '\0';
    return separator[1] - '0';
}

static void send_response(int fd, int command_type, const char *payload) {
    Packet pkt;
    packet_set(&pkt, command_type, payload);
    send_packet(fd, &pkt);
}

/* Lấy username của phiên hợp lệ để ghi log sự kiện đội (không bao giờ ghi mật khẩu) */
static const char *session_name_or_unknown(int fd) {
    if (session_is_valid_fd(fd) && sessions[fd].username[0] != '\0') {
        return sessions[fd].username;
    }
    return "unknown";
}

/*
 * Kiểm tra tên đội đã tồn tại trong danh sách đội đang hoạt động hay chưa (không phân biệt hoa thường).
 * [ngoài bài giảng] Dùng strcasecmp() (<strings.h>) để so sánh chuỗi bỏ qua hoa/thường; bài giảng chỉ dùng strcmp().
 */
static int team_name_exists(const char *team_name) {
    for (int i = 0; i < MAX_TEAMS; i++) {
        if (teams[i].team_id != -1 &&
            strcasecmp(teams[i].team_name, team_name) == 0) {
            return 1;
        }
    }
    return 0;
}

void team_init_all(void) {
    memset(teams, 0, sizeof(teams));
    for (int i = 0; i < MAX_TEAMS; i++) {
        teams[i].team_id = -1;
        teams[i].leader_fd = -1;
        teams[i].member_count = 0;
        teams[i].is_in_match = 0;
        teams[i].team_name[0] = '\0';
        for (int m = 0; m < TEAM_MAX_MEMBERS; m++) {
            teams[i].member_fds[m] = -1;
        }
    }
    memset(pending_requests, 0, sizeof(pending_requests));
    memset(pending_challenges, 0, sizeof(pending_challenges));
}

void team_clear_requests(int fd) {
    if (fd < 0 || fd >= MAX_CLIENTS) {
        return;
    }
    for (int i = 0; i < MAX_TEAMS; i++) {
        pending_requests[i][fd] = 0;
    }
}

int team_init(void) {
    team_init_all();
    return 0;
}

int team_get_slot_by_id(int team_id) {
    return team_find_by_id(team_id);
}

int team_get_count(void) {
    int count = 0;
    for (int i = 0; i < MAX_TEAMS; i++) {
        if (teams[i].team_id != -1) {
            count++;
        }
    }
    return count;
}

int team_find_by_id(int team_id) {
    /* Ô trống có team_id = -1 nên phải loại id không hợp lệ trước khi so sánh */
    if (team_id <= 0) {
        return -1;
    }
    for (int i = 0; i < MAX_TEAMS; i++) {
        if (teams[i].team_id == team_id) {
            return i;
        }
    }
    return -1;
}

int team_find_by_leader_fd(int leader_fd) {
    for (int i = 0; i < MAX_TEAMS; i++) {
        if (teams[i].team_id != -1 && teams[i].leader_fd == leader_fd) {
            return i;
        }
    }
    return -1;
}

int team_find_by_member_fd(int member_fd) {
    for (int i = 0; i < MAX_TEAMS; i++) {
        if (teams[i].team_id == -1) {
            continue;
        }
        for (int m = 0; m < teams[i].member_count; m++) {
            if (teams[i].member_fds[m] == member_fd) {
                return i;
            }
        }
    }
    return -1;
}

int team_is_leader(int team_id, int fd) {
    int slot = team_find_by_id(team_id);
    return valid_team_slot(slot) && teams[slot].leader_fd == fd;
}

int team_is_member(int team_id, int fd) {
    int slot = team_find_by_id(team_id);
    if (!valid_team_slot(slot)) {
        return 0;
    }
    for (int i = 0; i < teams[slot].member_count; i++) {
        if (teams[slot].member_fds[i] == fd) {
            return 1;
        }
    }
    return 0;
}

int team_add_member(int team_id, int fd) {
    int slot = team_find_by_id(team_id);
    if (!valid_team_slot(slot) || teams[slot].is_in_match ||
        teams[slot].member_count >= TEAM_MAX_MEMBERS ||
        team_find_by_member_fd(fd) != -1) {
        return -1;
    }
    teams[slot].member_fds[teams[slot].member_count++] = fd;
    if (session_is_valid_fd(fd)) {
        sessions[fd].team_id = team_id;
    }
    /* Đã có đội thì mọi lời mời và đơn xin khác của người này hết hiệu lực */
    team_clear_requests(fd);
    LOG_INFO("JOIN_TEAM team_id=%d fd=%d user=%s",
             team_id, fd, session_name_or_unknown(fd));
    return 0;
}

/* Hủy mọi lời thách đấu mà đội này đã gửi hoặc đã nhận */
static void clear_challenges(int slot) {
    for (int i = 0; i < MAX_TEAMS; i++) {
        pending_challenges[slot][i] = 0;
        pending_challenges[i][slot] = 0;
    }
}

/* Đưa một ô đội về trạng thái trống và hủy mọi yêu cầu đang chờ của đội đó */
static void clear_team_slot(int slot) {
    teams[slot].team_id = -1;
    teams[slot].leader_fd = -1;
    teams[slot].member_count = 0;
    teams[slot].team_name[0] = '\0';
    teams[slot].is_in_match = 0;
    teams[slot].match_id = 0;
    for (int i = 0; i < TEAM_MAX_MEMBERS; i++) {
        teams[slot].member_fds[i] = -1;
    }
    /* team_id sẽ được dùng lại nên yêu cầu của đội cũ không được áp dụng cho đội mới */
    memset(pending_requests[slot], 0, sizeof(pending_requests[slot]));
    clear_challenges(slot);
}

int team_remove_member(int team_id, int fd) {
    int slot = team_find_by_id(team_id);
    if (!valid_team_slot(slot)) {
        return -1;
    }
    for (int i = 0; i < teams[slot].member_count; i++) {
        if (teams[slot].member_fds[i] == fd) {
            for (int j = i + 1; j < teams[slot].member_count; j++) {
                teams[slot].member_fds[j - 1] = teams[slot].member_fds[j];
            }
            teams[slot].member_count--;
            teams[slot].member_fds[teams[slot].member_count] = -1;
            if (session_is_valid_fd(fd)) {
                sessions[fd].team_id = -1;
                sessions[fd].is_in_game = 0;
            }
            LOG_INFO("LEAVE_TEAM team_id=%d fd=%d user=%s",
                     team_id, fd, session_name_or_unknown(fd));
            if (teams[slot].member_count == 0) {
                clear_team_slot(slot);
                LOG_INFO("Team #%d disbanded: no members left", team_id);
            } else if (teams[slot].leader_fd == fd) {
                /* Mảng giữ thứ tự vào đội nên phần tử đầu là thành viên kế tiếp */
                teams[slot].leader_fd = teams[slot].member_fds[0];
                LOG_INFO("Team #%d leader changed: fd=%d -> fd=%d",
                         team_id, fd, teams[slot].leader_fd);
            }
            return 0;
        }
    }
    return -1;
}

int team_create(int leader_fd, const char *team_name) {
    // Theo bài giảng mục 4.3: từ chối tạo định danh trùng bằng mã phản hồi lỗi sẵn có (handle_create_team trả 203 DENIED).
    if (!session_is_logged_in(leader_fd) ||
        !valid_team_name(team_name) ||
        team_find_by_leader_fd(leader_fd) != -1 ||
        team_find_by_member_fd(leader_fd) != -1 ||
        team_name_exists(team_name)) {
        return -1;
    }
    int slot = -1;
    for (int i = 0; i < MAX_TEAMS; i++) {
        if (teams[i].team_id == -1) {
            slot = i;
            break;
        }
    }
    if (slot == -1) {
        return -2;
    }

    int team_id = 1;
    for (;;) {
        if (team_find_by_id(team_id) == -1) {
            break;
        }
        team_id++;
    }

    teams[slot].team_id = team_id;
    snprintf(teams[slot].team_name, sizeof(teams[slot].team_name), "%s", team_name);
    teams[slot].leader_fd = leader_fd;
    teams[slot].member_fds[0] = leader_fd;
    teams[slot].member_count = 1;
    teams[slot].is_in_match = 0;
    if (session_is_valid_fd(leader_fd)) {
        sessions[leader_fd].team_id = team_id;
    }
    team_clear_requests(leader_fd);
    LOG_INFO("Team #%d created by fd=%d", team_id, leader_fd);
    return team_id;
}

int create_team(int fd, const char *team_name) {
    return team_create(fd, team_name);
}

int team_delete(int team_id) {
    int slot = team_find_by_id(team_id);
    if (!valid_team_slot(slot) || teams[slot].is_in_match) {
        return -1;
    }
    for (int i = 0; i < teams[slot].member_count; i++) {
        int fd = teams[slot].member_fds[i];
        if (session_is_valid_fd(fd)) {
            sessions[fd].team_id = -1;
        }
    }
    clear_team_slot(slot);
    LOG_INFO("Team #%d deleted", team_id);
    return 0;
}

int delete_team(int team_id) {
    return team_delete(team_id);
}

/* Gửi cùng một thông báo cho mọi thành viên hiện tại của đội */
static void notify_team(int slot, const char *message) {
    for (int i = 0; i < teams[slot].member_count; i++) {
        send_response(teams[slot].member_fds[i], CMD_NOTIFY, message);
    }
}

/* Chuyển lời thách đấu của đội challenger tới đội trưởng đội target */
static void notify_challenge(int challenger, int target) {
    char message[MAX_LEN + 1];
    snprintf(message, sizeof(message), "CHALLENGE|%d|%s",
             teams[challenger].team_id, teams[challenger].team_name);
    send_response(teams[target].leader_fd, CMD_NOTIFY, message);
}

int team_leave(int fd) {
    int slot = team_find_by_member_fd(fd);
    if (slot < 0) {
        return -1;
    }
    int team_id = teams[slot].team_id;
    int was_leader = (teams[slot].leader_fd == fd);
    char message[MAX_LEN + 1];
    snprintf(message, sizeof(message), "MEMBER_LEFT|%d|%s",
             team_id, sessions[fd].username);

    if (team_remove_member(team_id, fd) != 0) {
        return -1;
    }
    if (teams[slot].team_id != team_id) {
        return 0; /* Người cuối cùng rời đi, đội đã giải tán */
    }
    notify_team(slot, message);
    if (!was_leader) {
        return 0;
    }

    int leader_fd = teams[slot].leader_fd;
    snprintf(message, sizeof(message), "LEADER_CHANGED|%d|%s",
             team_id, sessions[leader_fd].username);
    notify_team(slot, message);
    /* Đội trưởng mới chưa từng thấy các đơn và lời thách đấu đang chờ nên cần chuyển tiếp lại */
    for (int i = 0; i < MAX_TEAMS; i++) {
        if (pending_challenges[i][slot]) {
            notify_challenge(i, slot);
        }
    }
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (pending_requests[slot][i] & PENDING_JOIN) {
            snprintf(message, sizeof(message), "JOIN_REQUEST|%d|%s",
                     team_id, sessions[i].username);
            send_response(leader_fd, CMD_NOTIFY, message);
        }
    }
    return 0;
}

void handle_create_team(int fd, char *payload) {
    if (!session_is_logged_in(fd)) {
        send_response(fd, CMD_ERROR, "204 NOT LOGGED IN");
        return;
    }
    if (!valid_team_name(payload)) {
        send_response(fd, CMD_ERROR, "200 INVALID FORMAT");
        return;
    }
    int team_id = team_create(fd, payload);
    if (team_id > 0) {
        char response[MAX_LEN + 1];
        snprintf(response, sizeof(response), "100 OK|%d", team_id);
        send_response(fd, CMD_OK, response);
    } else if (team_id == -2) {
        send_response(fd, CMD_ERROR, "999 UNKNOWN ERROR");
    } else {
        send_response(fd, CMD_ERROR, "203 DENIED");
    }
}

void handle_delete_team(int fd, char *payload) {
    int team_id = parse_positive_int(payload);
    if (team_id < 0) {
        send_response(fd, CMD_ERROR, "200 INVALID FORMAT");
        return;
    }
    int slot = team_find_by_id(team_id);
    if (slot < 0) {
        send_response(fd, CMD_ERROR, "205 NOT FOUND");
        return;
    }
    if (!team_is_leader(team_id, fd)) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    /* team_delete() xóa sạch ô đội nên phải giữ lại danh sách thành viên để thông báo */
    Team deleted = teams[slot];
    if (team_delete(team_id) != 0) {
        send_response(fd, CMD_ERROR, "207 INVALID STATE");
        return;
    }
    for (int i = 0; i < deleted.member_count; i++) {
        if (deleted.member_fds[i] != fd) {
            send_response(deleted.member_fds[i], CMD_NOTIFY, "TEAM_DELETED");
        }
    }
    send_response(fd, CMD_OK, "100 OK");
}

void handle_list_teams(int fd, char *payload) {
    (void)payload;
    char response[MAX_LEN + 1];
    size_t used = (size_t)snprintf(response, sizeof(response), "100 OK");
    for (int i = 0; i < MAX_TEAMS && used < sizeof(response); i++) {
        if (teams[i].team_id == -1) {
            continue;
        }
        int n = snprintf(response + used, sizeof(response) - used,
                         "|%d:%s:%d/%d",
                         teams[i].team_id, teams[i].team_name,
                         teams[i].member_count, TEAM_MAX_MEMBERS);
        if (n < 0) {
            break;
        }
        used += (size_t)n;
    }
    send_response(fd, CMD_OK, response);
}

void handle_list_members(int fd, char *payload) {
    int team_id = parse_positive_int(payload);
    if (team_id < 0) {
        send_response(fd, CMD_ERROR, "200 INVALID FORMAT");
        return;
    }
    int slot = team_find_by_id(team_id);
    if (slot < 0) {
        send_response(fd, CMD_ERROR, "205 NOT FOUND");
        return;
    }
    char response[MAX_LEN + 1];
    size_t used = (size_t)snprintf(response, sizeof(response), "100 OK");
    for (int i = 0; i < teams[slot].member_count && used < sizeof(response); i++) {
        int member_fd = teams[slot].member_fds[i];
        const char *name = session_is_valid_fd(member_fd)
                               ? sessions[member_fd].username
                               : "";
        int n = snprintf(response + used, sizeof(response) - used,
                         "|%s%s", name,
                         member_fd == teams[slot].leader_fd ? ":leader" : "");
        if (n < 0) {
            break;
        }
        used += (size_t)n;
    }
    send_response(fd, CMD_OK, response);
}

void handle_join_request(int fd, char *payload) {
    int team_id = parse_positive_int(payload);
    if (team_id < 0) {
        send_response(fd, CMD_ERROR, "200 INVALID FORMAT");
        return;
    }
    int slot = team_find_by_id(team_id);
    if (slot < 0) {
        send_response(fd, CMD_ERROR, "205 NOT FOUND");
        return;
    }
    /* Đơn đang chờ duyệt thì từ chối gửi lại để không làm phiền đội trưởng */
    if (team_find_by_member_fd(fd) != -1 ||
        teams[slot].member_count >= TEAM_MAX_MEMBERS ||
        teams[slot].is_in_match ||
        (pending_requests[slot][fd] & PENDING_JOIN)) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    pending_requests[slot][fd] |= PENDING_JOIN;
    char notification[MAX_LEN + 1];
    snprintf(notification, sizeof(notification),
             "JOIN_REQUEST|%d|%s", team_id, sessions[fd].username);
    send_response(teams[slot].leader_fd, CMD_NOTIFY, notification);
    send_response(fd, CMD_OK, "100 OK");
}

void handle_join_approve(int fd, char *payload) {
    int accept = split_decision(payload);
    if (accept < 0) {
        send_response(fd, CMD_ERROR, "200 INVALID FORMAT");
        return;
    }
    int slot = team_find_by_leader_fd(fd);
    if (slot < 0) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    int target_fd = session_find_by_username(payload);
    if (target_fd < 0) {
        send_response(fd, CMD_ERROR, "205 NOT FOUND");
        return;
    }
    /* Chỉ duyệt được người đã thật sự gửi đơn xin vào đúng đội này */
    if (!(pending_requests[slot][target_fd] & PENDING_JOIN)) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    /* Đội đầy hoặc đang trong trận: giữ lại đơn để đội trưởng duyệt lại sau */
    if (accept && team_add_member(teams[slot].team_id, target_fd) != 0) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    pending_requests[slot][target_fd] &= (unsigned char)~PENDING_JOIN;
    char notification[MAX_LEN + 1];
    snprintf(notification, sizeof(notification), "%s|%d",
             accept ? "JOIN_APPROVED" : "JOIN_REJECTED", teams[slot].team_id);
    send_response(target_fd, CMD_NOTIFY, notification);
    send_response(fd, CMD_OK, "100 OK");
}

void handle_invite(int fd, char *payload) {
    if (payload == NULL || *payload == '\0') {
        send_response(fd, CMD_ERROR, "200 INVALID FORMAT");
        return;
    }
    int slot = team_find_by_leader_fd(fd);
    if (slot < 0) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    int target_fd = session_find_by_username(payload);
    if (target_fd < 0) {
        send_response(fd, CMD_ERROR, "205 NOT FOUND");
        return;
    }
    if (teams[slot].member_count >= TEAM_MAX_MEMBERS ||
        team_find_by_member_fd(target_fd) != -1 ||
        teams[slot].is_in_match ||
        (pending_requests[slot][target_fd] & PENDING_INVITE)) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    pending_requests[slot][target_fd] |= PENDING_INVITE;
    char notification[MAX_LEN + 1];
    snprintf(notification, sizeof(notification), "INVITE|%d|%s",
             teams[slot].team_id, teams[slot].team_name);
    send_response(target_fd, CMD_NOTIFY, notification);
    send_response(fd, CMD_OK, "100 OK");
}

void handle_invite_accept(int fd, char *payload) {
    int accept = split_decision(payload);
    int team_id = accept < 0 ? -1 : parse_positive_int(payload);
    if (team_id < 0) {
        send_response(fd, CMD_ERROR, "200 INVALID FORMAT");
        return;
    }
    /* Chỉ đúng người được mời mới trả lời được; đội đã xóa thì lời mời cũng không còn */
    int slot = team_find_by_id(team_id);
    if (slot < 0 || !(pending_requests[slot][fd] & PENDING_INVITE)) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    /* Đội đầy hoặc đang trong trận: giữ lại lời mời để người chơi thử lại sau */
    if (accept && team_add_member(team_id, fd) != 0) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    pending_requests[slot][fd] &= (unsigned char)~PENDING_INVITE;
    char notification[MAX_LEN + 1];
    snprintf(notification, sizeof(notification), "%s|%d|%s",
             accept ? "INVITE_ACCEPTED" : "INVITE_REJECTED",
             team_id, sessions[fd].username);
    send_response(teams[slot].leader_fd, CMD_NOTIFY, notification);
    send_response(fd, CMD_OK, "100 OK");
}

void handle_leave_team(int fd, char *payload) {
    (void)payload;
    int slot = team_find_by_member_fd(fd);
    if (slot < 0 || teams[slot].is_in_match) {
        send_response(fd, CMD_ERROR, "207 INVALID STATE");
        return;
    }
    if (team_leave(fd) == 0) {
        send_response(fd, CMD_OK, "100 OK");
    } else {
        send_response(fd, CMD_ERROR, "999 UNKNOWN ERROR");
    }
}

void handle_kick_member(int fd, char *payload) {
    if (payload == NULL || *payload == '\0') {
        send_response(fd, CMD_ERROR, "200 INVALID FORMAT");
        return;
    }
    int slot = team_find_by_leader_fd(fd);
    if (slot < 0) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    if (teams[slot].is_in_match) {
        send_response(fd, CMD_ERROR, "207 INVALID STATE");
        return;
    }
    int target_fd = session_find_by_username(payload);
    /* Đội trưởng muốn rời đội phải dùng LEAVE_TEAM */
    if (target_fd == fd) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    int team_id = teams[slot].team_id;
    if (target_fd < 0 || team_remove_member(team_id, target_fd) != 0) {
        send_response(fd, CMD_ERROR, "205 NOT FOUND");
        return;
    }
    send_response(target_fd, CMD_NOTIFY, "KICKED");
    char message[MAX_LEN + 1];
    snprintf(message, sizeof(message), "MEMBER_KICKED|%d|%s",
             team_id, sessions[target_fd].username);
    for (int i = 0; i < teams[slot].member_count; i++) {
        if (teams[slot].member_fds[i] != fd) {
            send_response(teams[slot].member_fds[i], CMD_NOTIFY, message);
        }
    }
    send_response(fd, CMD_OK, "100 OK");
}

void handle_challenge(int fd, char *payload) {
    int target_id = parse_positive_int(payload);
    if (target_id < 0) {
        send_response(fd, CMD_ERROR, "200 INVALID FORMAT");
        return;
    }
    int slot = team_find_by_leader_fd(fd);
    if (slot < 0) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    int target = team_find_by_id(target_id);
    if (target < 0) {
        send_response(fd, CMD_ERROR, "205 NOT FOUND");
        return;
    }
    if (teams[slot].is_in_match || teams[target].is_in_match) {
        send_response(fd, CMD_ERROR, "207 INVALID STATE");
        return;
    }
    if (target == slot || pending_challenges[slot][target]) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    pending_challenges[slot][target] = 1;
    notify_challenge(slot, target);
    send_response(fd, CMD_OK, "100 OK");
}

/* Khóa một đội và toàn bộ thành viên vào trận match_id */
static void enter_match(int slot, int match_id) {
    teams[slot].is_in_match = 1;
    teams[slot].match_id = match_id;
    for (int i = 0; i < teams[slot].member_count; i++) {
        sessions[teams[slot].member_fds[i]].is_in_game = 1;
    }
    clear_challenges(slot);
}

void handle_challenge_accept(int fd, char *payload) {
    int accept = split_decision(payload);
    int challenger_id = accept < 0 ? -1 : parse_positive_int(payload);
    if (challenger_id < 0) {
        send_response(fd, CMD_ERROR, "200 INVALID FORMAT");
        return;
    }
    /* Chỉ đội trưởng của đội thật sự được thách đấu mới trả lời được */
    int slot = team_find_by_leader_fd(fd);
    int challenger = team_find_by_id(challenger_id);
    if (slot < 0 || challenger < 0 || !pending_challenges[challenger][slot]) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    char message[MAX_LEN + 1];
    if (!accept) {
        pending_challenges[challenger][slot] = 0;
        snprintf(message, sizeof(message), "CHALLENGE_REJECTED|%d|%s",
                 teams[slot].team_id, teams[slot].team_name);
        send_response(teams[challenger].leader_fd, CMD_NOTIFY, message);
        send_response(fd, CMD_OK, "100 OK");
        return;
    }

    /* enter_match() hủy mọi lời thách đấu của 2 đội nên ở đây cả hai chắc chắn chưa vào trận */
    Match *match = create_match(teams[challenger].team_id, teams[challenger].member_fds,
                                teams[challenger].member_count,
                                teams[slot].team_id, teams[slot].member_fds,
                                teams[slot].member_count);
    if (match == NULL) {
        send_response(fd, CMD_ERROR, "999 UNKNOWN ERROR");
        return;
    }
    enter_match(challenger, match->match_id);
    enter_match(slot, match->match_id);
    snprintf(message, sizeof(message), "MATCH_START|%d|%d|%d",
             match->match_id, match->team1_id, match->team2_id);
    notify_team(challenger, message);
    notify_team(slot, message);
    send_response(fd, CMD_OK, "100 OK");
}

int team_finish_match(int match_id, int winning_team_id) {
    if (find_match_by_id(match_id) == NULL) {
        return -1;
    }
    destroy_match(match_id);

    char payload[32];
    snprintf(payload, sizeof(payload), "%d", winning_team_id);
    /* So theo match_id, không theo team_id: id của đội đã giải tán có thể được đội mới dùng lại */
    for (int slot = 0; slot < MAX_TEAMS; slot++) {
        if (teams[slot].team_id == -1 || teams[slot].match_id != match_id) {
            continue;
        }
        teams[slot].is_in_match = 0;
        teams[slot].match_id = 0;
        for (int i = 0; i < teams[slot].member_count; i++) {
            int fd = teams[slot].member_fds[i];
            sessions[fd].is_in_game = 0;
            send_response(fd, CMD_GAME_OVER, payload);
        }
    }
    LOG_INFO("Match #%d finished, winning team #%d", match_id, winning_team_id);
    return 0;
}
