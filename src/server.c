#include "protocol.h"
#include "server_net.h"
#include "auth.h"
#include "session.h"
#include "team.h"
#include "game_logic.h"
#include "chest.h"
#include "shop.h"
#include "combat.h"
#include "logger.h"

#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define WIRE_HEADER_SIZE (sizeof(uint32_t) * 2)
#define MAX_PACKET_SIZE (WIRE_HEADER_SIZE + MAX_LEN)

/* [ngoài bài giảng] Dùng #ifndef cho phép ghi đè chu kỳ thả rương khi kiểm thử bằng cờ -D */
#ifndef CHEST_MIN_SEC
#define CHEST_MIN_SEC 15
#endif

#ifndef CHEST_MAX_SEC
#define CHEST_MAX_SEC 25
#endif

typedef struct {
    int active;
    unsigned char input[MAX_PACKET_SIZE];
    size_t input_len;
    size_t expected_len;
    unsigned char output[MAX_PACKET_SIZE];
    size_t output_len;
    size_t output_sent;
} Client;

typedef struct {
    int match_id;
    time_t next_chest;
    unsigned long last_tick;
} MatchTimer;

static Client clients[FD_SETSIZE];
static MatchTimer match_timers[MAX_MATCHES];
/*
 * [ngoài bài giảng] Dùng volatile sig_atomic_t cho cờ dừng vì signal handler chỉ nên ghi
 * một biến nguyên tử an toàn; không gọi hàm nặng (LOG_*, send_packet, close...) trong handler
 * để tránh deadlock mutex hoặc hành vi không xác định (không async-signal-safe).
 */
static volatile sig_atomic_t stop_server;
static int shutting_down;

/*
 * Theo bài giảng mục 3.4: dùng pthread_mutex_t khởi tạo bằng PTHREAD_MUTEX_INITIALIZER
 * để bảo vệ vùng tài nguyên chung (đội, rương kho báu, HP/giáp và phiên trận đấu).
 * Lưu ý trung thực: server hiện chạy một luồng ghép kênh select() nên chưa xảy ra race
 * condition thật; mutex được thêm để đáp ứng yêu cầu bảo vệ trạng thái chung và sẵn sàng
 * khi mở rộng thêm worker thread về sau.
 */
static pthread_mutex_t state_mutex = PTHREAD_MUTEX_INITIALIZER;

/*
 * Khóa state_mutex quanh vùng truy cập trạng thái chung.
 * [ngoài bài giảng] Kiểm tra mã trả về rc != 0 của pthread_mutex_lock() và dùng strerror(rc)
 * (nhóm hàm pthread trả trực tiếp mã lỗi, không gán errno) để ghi log lỗi từ khóa ERR_LOCK.
 */
static int lock_state(void) {
    // Theo bài giảng mục 3.4: gọi pthread_mutex_lock() trước khi vào vùng găng.
    int rc = pthread_mutex_lock(&state_mutex);
    if (rc != 0) {
        LOG_ERROR("ERR_LOCK pthread_mutex_lock failed: %s", strerror(rc));
        return -1;
    }
    return 0;
}

/*
 * Mở khóa state_mutex ngay sau khi rời vùng truy cập trạng thái chung.
 * [ngoài bài giảng] Kiểm tra mã trả về rc != 0 của pthread_mutex_unlock() để ghi log ERR_LOCK.
 */
static void unlock_state(void) {
    // Theo bài giảng mục 3.4: gọi pthread_mutex_unlock() ngay khi ra khỏi vùng găng.
    int rc = pthread_mutex_unlock(&state_mutex);
    if (rc != 0) {
        LOG_ERROR("ERR_LOCK pthread_mutex_unlock failed: %s", strerror(rc));
    }
}

// Theo bài giảng mục 3.3: hàm xử lý tín hiệu nhận tham số là mã tín hiệu (signo)
static void handle_stop_signal(int signal_number) {
    (void)signal_number;
    stop_server = 1;
}

static int queue_response(Client *client, int command_type, const char *payload) {
    uint32_t header[2];
    size_t payload_len = strlen(payload);

    if (payload_len > MAX_LEN) {
        return -1;
    }

    header[0] = htonl((uint32_t)payload_len);
    header[1] = htonl((uint32_t)command_type);
    memcpy(client->output, header, WIRE_HEADER_SIZE);
    memcpy(client->output + WIRE_HEADER_SIZE, payload, payload_len);
    client->output_len = WIRE_HEADER_SIZE + payload_len;
    client->output_sent = 0;
    return 0;
}

/*
 * [ngoài bài giảng] Dùng strtol() để đổi chuỗi sang số nguyên có kiểm tra tràn số
 * và ký tự thừa ở cuối; bài giảng không trình bày strtol/atoi.
 */
static int parse_int_strict(const char *str, int *out) {
    char *end = NULL;
    long val;

    if (str == NULL || *str == '\0' || out == NULL) {
        return 0;
    }
    if (*str == ' ' || *str == '\t' || *str == '\r' || *str == '\n') {
        return 0;
    }

    errno = 0;
    val = strtol(str, &end, 10);
    if (errno != 0 || end == str || *end != '\0' ||
        val < INT_MIN || val > INT_MAX) {
        return 0;
    }

    *out = (int)val;
    return 1;
}

/*
 * Gửi phản hồi cho 1 client theo dạng "<rc> <text>" hoặc "<rc> <text>|<extra>".
 * Theo bài giảng mục 4.3: phản hồi lệnh bằng mã 3 chữ số kèm mô tả (100 OK, 2xx lỗi).
 * Theo bài giảng mục 2.3: kiểm tra giá trị trả về của send() (qua send_packet dùng MSG_NOSIGNAL).
 */
static void reply_to(int fd, int cmd, int rc, const char *text, const char *extra) {
    char msg[MAX_LEN + 1];
    Packet pkt;

    if (extra != NULL && extra[0] != '\0') {
        snprintf(msg, sizeof(msg), "%d %s|%s", rc, text, extra);
    } else {
        snprintf(msg, sizeof(msg), "%d %s", rc, text);
    }

    packet_set(&pkt, cmd, msg);
    if (send_packet(fd, &pkt) < 0) {
        LOG_WARN("Gui goi tin (cmd=%d, rc=%d) den fd=%d that bai", cmd, rc, fd);
    }
}

/*
 * Gửi thông điệp đến mọi người chơi còn kết nối trong cùng trận đấu.
 * Theo bài giảng mục 4.3: server chủ động gửi thông báo sự kiện đến các client.
 * Theo bài giảng mục 2.3: kiểm tra giá trị trả về của send() (qua send_packet).
 */
static void send_to_match(const Match *m, int cmd, const char *payload) {
    Packet pkt;

    if (m == NULL) {
        return;
    }

    packet_set(&pkt, cmd, payload);
    for (int i = 0; i < m->ship_count; i++) {
        int fd = m->ships[i].owner_fd;
        if (fd >= 0 && fd < FD_SETSIZE && clients[fd].active) {
            if (send_packet(fd, &pkt) < 0) {
                LOG_WARN("Gui thong diep (cmd=%d) trong Match #%d den fd=%d that bai",
                         cmd, m->match_id, fd);
            }
        }
    }
}

/*
 * Gửi snapshot trạng thái từng tàu trong trận (mỗi tàu một gói CMD_STATE_UPDATE) cho cả trận.
 * Theo bài giảng mục 4.3: quy ước định dạng bản tin cố định, phân tách trường bằng '|'.
 * Theo bài giảng mục 2.3: gửi tới từng socket qua send_to_match -> send_packet (dùng send + MSG_NOSIGNAL).
 */
static void broadcast_match_state(int match_id) {
    Match *m = find_match_by_id(match_id);
    if (m == NULL) {
        return;
    }

    for (int i = 0; i < m->ship_count; i++) {
        const Spaceship *ship = &m->ships[i];
        int owner_fd = ship->owner_fd;
        if (owner_fd < 0 || owner_fd >= MAX_CLIENTS ||
            sessions[owner_fd].username[0] == '\0') {
            continue;
        }

        int ammo30 = 0;
        int laser_shots = 0;
        int missiles = 0;
        for (int w = 0; w < ship->weapon_count; w++) {
            if (ship->weapons[w].id == 1) {
                ammo30 += ship->weapons[w].ammo;
            } else if (ship->weapons[w].id == 2) {
                laser_shots += ship->weapons[w].ammo;
            } else if (ship->weapons[w].id == 3) {
                missiles += ship->weapons[w].ammo;
            }
        }

        int armor1 = (ship->armor_count >= 1) ? ship->armors[0].armor_points : 0;
        int armor2 = (ship->armor_count >= 2) ? ship->armors[1].armor_points : 0;

        char payload[MAX_LEN + 1];
        int n = snprintf(payload, sizeof(payload),
                         "%s|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d",
                         sessions[owner_fd].username,
                         ship->hp,
                         ship->armor,
                         ship->coin,
                         ship->team_id,
                         ship->is_dead ? 1 : 0,
                         ammo30,
                         laser_shots,
                         missiles,
                         armor1,
                         armor2);
        if (n > 0 && (size_t)n < MAX_LEN) {
            send_to_match(m, CMD_STATE_UPDATE, payload);
        } else {
            LOG_WARN("Payload CMD_STATE_UPDATE vuot MAX_LEN cho Match #%d", match_id);
        }
    }
}

/* Kiểm tra kết thúc trận, thông báo đội thắng và giải phóng trạng thái phiên/đội/trận */
static void finish_match_if_over(int match_id) {
    int winner = check_game_over(match_id);
    if (winner <= 0) {
        return;
    }

    if (team_finish_match(match_id, winner) == 0) {
        LOG_INFO("Match #%d ket thuc: team %d gianh chien thang", match_id, winner);
    }
}

/*
 * Dọn dẹp trạng thái trận đấu, đội, phiên và đóng socket khi client ngắt kết nối.
 * Theo bài giảng mục 2.3 & 3.5: khi recv() trả về 0 (bên kia đóng) hoặc -1 (lỗi),
 * server đóng socket bằng close() và loại client khỏi danh sách theo dõi.
 */
static void cleanup_client(int fd) {
    if (fd < 0 || fd >= FD_SETSIZE || !clients[fd].active) {
        return;
    }

    /* Đánh dấu không còn active ngay để send_to_match() không gửi ngược về chính fd đã rớt */
    clients[fd].active = 0;

    if (!shutting_down) {
        /* Bước b: Nếu đang trong trận thì đánh dấu tàu chết, thông báo, đồng bộ và kiểm tra kết trận */
        Spaceship *ship = NULL;
        Match *m = find_match_by_fd(fd, &ship);
        if (m != NULL && ship != NULL) {
            int match_id = m->match_id;
            const char *username = (sessions[fd].username[0] != '\0')
                                       ? sessions[fd].username
                                       : "unknown";
            char leave_msg[MAX_LEN + 1];

            ship->hp = 0;
            ship->is_dead = true;
            LOG_INFO("Match #%d: fd=%d (%s) rot mang giua tran, danh dau tau chet",
                     match_id, fd, username);

            snprintf(leave_msg, sizeof(leave_msg), "%s da roi tran", username);
            send_to_match(m, CMD_NOTIFY, leave_msg);
            /* Gọi trước session_reset() vì lúc này username vẫn còn trong session */
            broadcast_match_state(match_id);
            finish_match_if_over(match_id);

            if (find_match_by_id(match_id) != NULL) {
                /* Đặt owner_fd = -1 để khi OS cấp lại đúng số fd cho client mới không nhận nhầm tàu cũ */
                ship->owner_fd = -1;
            }
        }

        /*
         * Bước c: Xử lý đội SAU bước b (vì finish_match_if_over đã trả is_in_match về 0 nếu trận kết thúc).
         * Sau PR #11, team_leave(fd) trong team.c đã cho phép rút khỏi đội cả khi đang is_in_match
         * (tự chuyển quyền đội trưởng hoặc giải tán đội khi hết thành viên); nếu trả < 0 vẫn ghi LOG_WARN và dọn tiếp.
         */
        int team_slot = team_find_by_member_fd(fd);
        if (team_slot >= 0 && team_leave(fd) < 0) {
            LOG_WARN("Khong the rut fd=%d khoi doi (team_id=%d), van tiep tuc don dep",
                     fd, teams[team_slot].team_id);
        }
        team_clear_requests(fd);
    }

    /* Lưu lại tên người chơi (nếu đã đăng nhập) trước khi session_reset() xóa sạch phiên */
    char disconnected_user[USERNAME_SESSION_MAX];
    snprintf(disconnected_user, sizeof(disconnected_user), "%s",
             (session_is_logged_in(fd) && sessions[fd].username[0] != '\0')
                 ? sessions[fd].username
                 : "guest");

    /*
     * Bước d: Xóa phiên, đóng socket (theo bài giảng mục 2.3: close()) và xóa bộ đệm client.
     * Theo bài giảng mục 3.5: thông thường phải gọi FD_CLR(fd, &fdset) để gỡ fd khỏi tập select();
     * nhưng run_server() dựng lại read_fds/write_fds từ clients[].active ở mỗi vòng nên không cần FD_CLR
     * (nếu có nơi nào giữ fd_set lâu dài giữa các vòng thì bắt buộc phải gọi FD_CLR).
     */
    session_reset(fd);
    close(fd);
    memset(&clients[fd], 0, sizeof(clients[fd]));

    /* Bước e: Ghi log ngắt kết nối theo từ khóa DISCONNECT (không ghi mật khẩu) */
    LOG_INFO("DISCONNECT fd=%d user=%s", fd, disconnected_user);
}

/* Xử lý CMD_ATTACK: payload dạng "target_username|weapon_code" */
static void on_attack(int fd, const char *payload) {
    const char *sep = strchr(payload, '|');
    if (sep == NULL) {
        reply_to(fd, CMD_ERROR, RC_INVALID_FORMAT, "INVALID FORMAT", NULL);
        LOG_INFO("fd=%d CMD_ATTACK -> 200 (INVALID FORMAT)", fd);
        return;
    }

    size_t name_len = (size_t)(sep - payload);
    int weapon_code = 0;
    if (name_len == 0 || name_len >= USERNAME_SESSION_MAX ||
        !parse_int_strict(sep + 1, &weapon_code) ||
        weapon_code < 1 || weapon_code > 3) {
        reply_to(fd, CMD_ERROR, RC_INVALID_FORMAT, "INVALID FORMAT", NULL);
        LOG_INFO("fd=%d CMD_ATTACK -> 200 (INVALID FORMAT)", fd);
        return;
    }

    char target_name[USERNAME_SESSION_MAX];
    memcpy(target_name, payload, name_len);
    target_name[name_len] = '\0';

    Match *m = find_match_by_fd(fd, NULL);
    if (m == NULL) {
        reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", NULL);
        LOG_INFO("fd=%d CMD_ATTACK -> 207 (khong trong tran)", fd);
        return;
    }
    int match_id = m->match_id;

    int target_fd = session_find_by_username(target_name);
    if (target_fd < 0) {
        reply_to(fd, CMD_ERROR, RC_NOT_FOUND, "NOT FOUND", NULL);
        LOG_INFO("fd=%d CMD_ATTACK target=%s -> 205 (khong tim thay)", fd, target_name);
        return;
    }

    char buf[MAX_LEN + 1];
    buf[0] = '\0';
    int res = handle_attack(fd, target_fd, weapon_code, buf, sizeof(buf));
    if (res > 0) {
        char dam_str[32];
        snprintf(dam_str, sizeof(dam_str), "%d", res);
        reply_to(fd, CMD_OK, RC_OK, "OK ATTACK", dam_str);
        send_to_match(m, CMD_NOTIFY, buf);
        LOG_INFO("fd=%d CMD_ATTACK target=%s weapon=%d -> 100 (dam=%d)",
                 fd, target_name, weapon_code, res);
        broadcast_match_state(match_id);
        finish_match_if_over(match_id);
        return;
    }

    switch (res) {
        case -2:
            reply_to(fd, CMD_ERROR, RC_DENIED, "DENIED", NULL);
            break;
        case -4:
            reply_to(fd, CMD_ERROR, RC_NOT_FOUND, "NOT FOUND", NULL);
            break;
        case -5:
            reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", "OUT OF AMMO");
            break;
        case -1:
        case -3:
        case -6:
            reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", NULL);
            break;
        default:
            reply_to(fd, CMD_ERROR, RC_UNKNOWN_ERROR, "UNKNOWN ERROR", NULL);
            break;
    }
    LOG_INFO("fd=%d CMD_ATTACK target=%s weapon=%d -> err=%d",
             fd, target_name, weapon_code, res);
}

/* Xử lý CMD_BUY_ITEM: payload là mã vật phẩm 1..6 */
static void on_buy_item(int fd, const char *payload) {
    int item_code = 0;
    if (!parse_int_strict(payload, &item_code) || item_code < 1 || item_code > 6) {
        reply_to(fd, CMD_ERROR, RC_INVALID_FORMAT, "INVALID FORMAT", NULL);
        LOG_INFO("fd=%d CMD_BUY_ITEM -> 200 (INVALID FORMAT)", fd);
        return;
    }

    int res = buy_item(fd, item_code);
    switch (res) {
        case 0: {
            reply_to(fd, CMD_OK, RC_OK, "OK BOUGHT", NULL);
            Match *m = find_match_by_fd(fd, NULL);
            if (m != NULL) {
                broadcast_match_state(m->match_id);
            }
            break;
        }
        case -1:
            reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", NULL);
            break;
        case -2:
            reply_to(fd, CMD_ERROR, RC_NOT_ENOUGH_COIN, "NOT ENOUGH COIN", NULL);
            break;
        case -3:
            reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", "NO WEAPON");
            break;
        case -4:
            reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", "SLOT FULL");
            break;
        case -5:
            reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE",
                     "ARMOR NOT APPLICABLE");
            break;
        case -6:
            reply_to(fd, CMD_ERROR, RC_INVALID_FORMAT, "INVALID FORMAT", NULL);
            break;
        default:
            reply_to(fd, CMD_ERROR, RC_UNKNOWN_ERROR, "UNKNOWN ERROR", NULL);
            break;
    }
    LOG_INFO("fd=%d CMD_BUY_ITEM item=%d -> res=%d", fd, item_code, res);
}

/* Xử lý CMD_REPAIR: payload là số HP cần sửa (> 0) */
static void on_repair(int fd, const char *payload) {
    int hp = 0;
    if (!parse_int_strict(payload, &hp) || hp <= 0) {
        reply_to(fd, CMD_ERROR, RC_INVALID_FORMAT, "INVALID FORMAT", NULL);
        LOG_INFO("fd=%d CMD_REPAIR -> 200 (INVALID FORMAT)", fd);
        return;
    }

    int res = repair_ship(fd, hp);
    if (res > 0) {
        char hp_str[32];
        snprintf(hp_str, sizeof(hp_str), "%d", res);
        reply_to(fd, CMD_OK, RC_OK, "OK REPAIRED", hp_str);
        Match *m = find_match_by_fd(fd, NULL);
        if (m != NULL) {
            broadcast_match_state(m->match_id);
        }
    } else if (res == 0) {
        reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", "HP FULL");
    } else if (res == -1) {
        reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", NULL);
    } else if (res == -2) {
        reply_to(fd, CMD_ERROR, RC_NOT_ENOUGH_COIN, "NOT ENOUGH COIN", NULL);
    } else {
        reply_to(fd, CMD_ERROR, RC_UNKNOWN_ERROR, "UNKNOWN ERROR", NULL);
    }
    LOG_INFO("fd=%d CMD_REPAIR hp=%d -> res=%d", fd, hp, res);
}

/* Xử lý CMD_CHEST_ANSWER: payload dạng "chest_id|đáp án" (đáp án có thể chứa khoảng trắng) */
static void on_chest_answer(int fd, const char *payload) {
    const char *sep = strchr(payload, '|');
    if (sep == NULL) {
        reply_to(fd, CMD_ERROR, RC_INVALID_FORMAT, "INVALID FORMAT", NULL);
        LOG_INFO("fd=%d CMD_CHEST_ANSWER -> 200 (INVALID FORMAT)", fd);
        return;
    }

    size_t id_len = (size_t)(sep - payload);
    const char *answer = sep + 1;
    char id_buf[32];
    int chest_id = 0;

    if (id_len == 0 || id_len >= sizeof(id_buf) || answer[0] == '\0') {
        reply_to(fd, CMD_ERROR, RC_INVALID_FORMAT, "INVALID FORMAT", NULL);
        LOG_INFO("fd=%d CMD_CHEST_ANSWER -> 200 (INVALID FORMAT)", fd);
        return;
    }
    memcpy(id_buf, payload, id_len);
    id_buf[id_len] = '\0';
    if (!parse_int_strict(id_buf, &chest_id) || chest_id <= 0) {
        reply_to(fd, CMD_ERROR, RC_INVALID_FORMAT, "INVALID FORMAT", NULL);
        LOG_INFO("fd=%d CMD_CHEST_ANSWER -> 200 (INVALID FORMAT)", fd);
        return;
    }

    Match *m = find_match_by_fd(fd, NULL);
    if (m == NULL) {
        reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", NULL);
        LOG_INFO("fd=%d CMD_CHEST_ANSWER chest=%d -> 207 (khong trong tran)", fd, chest_id);
        return;
    }

    Chest *c = get_match_chest(m->match_id);
    if (c == NULL || (!c->is_active && c->id == 0)) {
        reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", "CHEST CLOSED");
        LOG_INFO("fd=%d CMD_CHEST_ANSWER chest=%d -> 207 (CHEST CLOSED)", fd, chest_id);
        return;
    }
    if (c->id != chest_id) {
        reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", "STALE CHEST");
        LOG_INFO("fd=%d CMD_CHEST_ANSWER chest=%d (cur=%d) -> 207 (STALE CHEST)",
                 fd, chest_id, c->id);
        return;
    }

    char buf[MAX_LEN + 1];
    buf[0] = '\0';
    int res = handle_chest_answer(fd, answer, buf, sizeof(buf));
    if (res > 0) {
        char reward_str[32];
        snprintf(reward_str, sizeof(reward_str), "%d", res);
        reply_to(fd, CMD_OK, RC_OK, "OK CHEST OPENED", reward_str);
        send_to_match(m, CMD_NOTIFY, buf);
        broadcast_match_state(m->match_id);
    } else if (res == 0) {
        reply_to(fd, CMD_ERROR, RC_DENIED, "DENIED", "WRONG ANSWER");
    } else if (res == -2) {
        reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", "CHEST CLOSED");
    } else if (res == -1) {
        reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", NULL);
    } else {
        reply_to(fd, CMD_ERROR, RC_UNKNOWN_ERROR, "UNKNOWN ERROR", NULL);
    }
    LOG_INFO("fd=%d CMD_CHEST_ANSWER chest=%d -> res=%d", fd, chest_id, res);
}

/* Xử lý CMD_START_GAME: báo trạng thái vào trận (hoặc ép tạo trận khi bật DEBUG_FORCE_MATCH) */
static void on_start_game(int fd, const char *payload) {
#ifdef DEBUG_FORCE_MATCH
    /*
     * [ngoài bài giảng] Biên dịch có điều kiện (#ifdef / cờ -DDEBUG_FORCE_MATCH) là kỹ thuật
     * tiền xử lý C dùng để mở đường tắt tạo trận kiểm thử khi luồng thách đấu chưa xong;
     * mặc định tắt khi biên dịch thông thường.
     */
    int other_team_id = 0;
    if (!parse_int_strict(payload, &other_team_id) || other_team_id <= 0) {
        reply_to(fd, CMD_ERROR, RC_INVALID_FORMAT, "INVALID FORMAT", NULL);
        LOG_INFO("fd=%d CMD_START_GAME (DEBUG) -> 200 (INVALID FORMAT)", fd);
        return;
    }

    int my_slot = team_find_by_leader_fd(fd);
    if (my_slot < 0) {
        reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", "NOT TEAM LEADER");
        LOG_INFO("fd=%d CMD_START_GAME (DEBUG) -> 207 (NOT TEAM LEADER)", fd);
        return;
    }

    int other_slot = team_find_by_id(other_team_id);
    if (other_slot < 0) {
        reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", "OTHER TEAM NOT FOUND");
        LOG_INFO("fd=%d CMD_START_GAME (DEBUG) target_team=%d -> 207 (OTHER TEAM NOT FOUND)",
                 fd, other_team_id);
        return;
    }

    if (other_slot == my_slot) {
        reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", "SAME TEAM");
        LOG_INFO("fd=%d CMD_START_GAME (DEBUG) target_team=%d -> 207 (SAME TEAM)",
                 fd, other_team_id);
        return;
    }

    if (teams[my_slot].is_in_match || teams[other_slot].is_in_match) {
        reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", "TEAM IN MATCH");
        LOG_INFO("fd=%d CMD_START_GAME (DEBUG) target_team=%d -> 207 (TEAM IN MATCH)",
                 fd, other_team_id);
        return;
    }

    int c1 = teams[my_slot].member_count;
    int c2 = teams[other_slot].member_count;
    if (c1 < 1 || c1 > TEAM_MAX_MEMBERS || c2 < 1 || c2 > TEAM_MAX_MEMBERS) {
        reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE", "EMPTY TEAM");
        LOG_INFO("fd=%d CMD_START_GAME (DEBUG) target_team=%d -> 207 (EMPTY TEAM)",
                 fd, other_team_id);
        return;
    }

    int fds1[TEAM_MAX_MEMBERS];
    int fds2[TEAM_MAX_MEMBERS];
    for (int i = 0; i < c1; i++) {
        fds1[i] = teams[my_slot].member_fds[i];
    }
    for (int i = 0; i < c2; i++) {
        fds2[i] = teams[other_slot].member_fds[i];
    }

    int team1_id = teams[my_slot].team_id;
    int team2_id = teams[other_slot].team_id;
    Match *m = create_match(team1_id, fds1, c1, team2_id, fds2, c2);
    if (m == NULL) {
        reply_to(fd, CMD_ERROR, RC_UNKNOWN_ERROR, "UNKNOWN ERROR", NULL);
        LOG_INFO("fd=%d CMD_START_GAME (DEBUG) team1=%d team2=%d -> 999 (create_match NULL)",
                 fd, team1_id, team2_id);
        return;
    }

    teams[my_slot].is_in_match = 1;
    teams[my_slot].match_id = m->match_id;
    teams[other_slot].is_in_match = 1;
    teams[other_slot].match_id = m->match_id;
    for (int i = 0; i < c1; i++) {
        if (fds1[i] >= 0 && fds1[i] < MAX_CLIENTS) {
            sessions[fds1[i]].is_in_game = 1;
        }
    }
    for (int i = 0; i < c2; i++) {
        if (fds2[i] >= 0 && fds2[i] < MAX_CLIENTS) {
            sessions[fds2[i]].is_in_game = 1;
        }
    }

    send_to_match(m, CMD_NOTIFY, "Tran dau bat dau (DEBUG)");
    reply_to(fd, CMD_OK, RC_OK, "OK MATCH STARTED", NULL);
    LOG_INFO("fd=%d CMD_START_GAME (DEBUG) -> 100 (Match #%d: team %d vs team %d)",
             fd, m->match_id, team1_id, team2_id);
#else
    (void)payload;

    if (find_match_by_fd(fd, NULL) != NULL) {
        reply_to(fd, CMD_OK, RC_OK, "OK ALREADY IN MATCH", NULL);
        LOG_INFO("fd=%d CMD_START_GAME -> 100 (ALREADY IN MATCH)", fd);
    } else {
        reply_to(fd, CMD_ERROR, RC_INVALID_STATE, "INVALID STATE",
                 "MATCH STARTS WHEN CHALLENGE IS ACCEPTED");
        LOG_INFO("fd=%d CMD_START_GAME -> 207 (chua trong tran)", fd);
    }
#endif
}

static int process_packet(Client *client, int fd) {
    uint32_t wire_header[2];
    uint32_t command_type;
    Packet pkt;

    memcpy(wire_header, client->input, WIRE_HEADER_SIZE);
    command_type = ntohl(wire_header[1]);

    if (command_type < CMD_REGISTER || command_type > CMD_ERROR) {
        LOG_WARN("Invalid command from fd=%d: %u", fd, command_type);
        return queue_response(client, CMD_ERROR, "200 INVALID FORMAT");
    }

    LOG_INFO("Received command %u from fd=%d", command_type, fd);
    if (!check_auth(fd, (int)command_type)) {
        return 0;
    }

    uint32_t wire_payload_len;
    memcpy(&wire_payload_len, client->input, sizeof(wire_payload_len));
    uint32_t payload_len = ntohl(wire_payload_len);
    char payload[MAX_LEN + 1];
    if (payload_len > MAX_LEN) {
        packet_set(&pkt, CMD_ERROR, "200 INVALID FORMAT");
        send_packet(fd, &pkt);
        return 0;
    }
    memcpy(payload, client->input + WIRE_HEADER_SIZE, payload_len);
    payload[payload_len] = '\0';

    /*
     * Kiểm tra cú pháp payload tập trung (protocol_validate_request) trước khi vào handler:
     * sai số trường, token quá dài, số âm/số 0 ở REPAIR, CHEST_ANSWER... đều trả 200.
     * Lệnh chỉ Server được gửi (OK, NOTIFY...) vẫn rơi xuống nhánh default như trước.
     * Với DEBUG_FORCE_MATCH, START_GAME nhận thêm team_id nên bỏ qua bước này.
     */
#ifdef DEBUG_FORCE_MATCH
    int skip_validate = (command_type == CMD_START_GAME);
#else
    int skip_validate = 0;
#endif
    if (!skip_validate && protocol_is_client_cmd((int)command_type) &&
        (memchr(payload, '\0', payload_len) != NULL ||
         !protocol_validate_request((int)command_type, payload))) {
        reply_to(fd, CMD_ERROR, RC_INVALID_FORMAT, "INVALID FORMAT", NULL);
        LOG_INFO("fd=%d %s -> 200 (INVALID FORMAT)", fd,
                 protocol_cmd_name((int)command_type));
        return 0;
    }

    switch ((int)command_type) {
        case CMD_REGISTER:
            handle_register(fd, payload);
            break;
        case CMD_LOGIN:
            handle_login(fd, payload);
            break;
        case CMD_LOGOUT:
            handle_logout(fd);
            break;
        case CMD_CREATE_TEAM:
            handle_create_team(fd, payload);
            break;
        case CMD_DELETE_TEAM:
            handle_delete_team(fd, payload);
            break;
        case CMD_LIST_TEAMS:
            handle_list_teams(fd, payload);
            break;
        case CMD_LIST_MEMBERS:
            handle_list_members(fd, payload);
            break;
        case CMD_JOIN_REQUEST:
            handle_join_request(fd, payload);
            break;
        case CMD_JOIN_APPROVE:
            handle_join_approve(fd, payload);
            break;
        case CMD_INVITE:
            handle_invite(fd, payload);
            break;
        case CMD_INVITE_ACCEPT:
            handle_invite_accept(fd, payload);
            break;
        case CMD_LEAVE_TEAM:
            handle_leave_team(fd, payload);
            break;
        case CMD_KICK_MEMBER:
            handle_kick_member(fd, payload);
            break;
        case CMD_CHALLENGE:
            handle_challenge(fd, payload);
            break;
        case CMD_CHALLENGE_ACCEPT:
            handle_challenge_accept(fd, payload);
            break;
        case CMD_START_GAME:
            on_start_game(fd, payload);
            break;
        case CMD_CHEST_ANSWER:
            on_chest_answer(fd, payload);
            break;
        case CMD_BUY_ITEM:
            on_buy_item(fd, payload);
            break;
        case CMD_REPAIR:
            on_repair(fd, payload);
            break;
        case CMD_ATTACK:
            on_attack(fd, payload);
            break;
        default:
            packet_set(&pkt, CMD_ERROR, "207 INVALID STATE");
            send_packet(fd, &pkt);
            break;
    }
    return 0;
}

static int read_client(int fd) {
    Client *client = &clients[fd];
    ssize_t bytes_read;

    // Theo bài giảng mục 2.3: recv() trả >0 số byte nhận được, 0 khi bên kia đóng kết nối, -1 khi lỗi
    bytes_read = recv(fd, client->input + client->input_len,
                      client->expected_len - client->input_len, 0);
    if (bytes_read == 0) {
        return -1;
    }
    if (bytes_read < 0) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
            return 0;
        }
        // Theo bài giảng mục 2.3 & 3.5: khi recv() trả -1 (kể cả ETIMEDOUT/ECONNRESET do TCP Keepalive
        // phát hiện peer chết), trả -1 để run_server() gọi cleanup_client(fd) dọn trận/đội/phiên và close().
        LOG_ERROR("recv failed on fd=%d: %s", fd, strerror(errno));
        return -1;
    }

    client->input_len += (size_t)bytes_read;
    if (client->input_len == WIRE_HEADER_SIZE &&
        client->expected_len == WIRE_HEADER_SIZE) {
        uint32_t wire_header[2];
        uint32_t payload_len;

        memcpy(wire_header, client->input, WIRE_HEADER_SIZE);
        payload_len = ntohl(wire_header[0]);
        if (payload_len > MAX_LEN) {
            LOG_WARN("Invalid payload length from fd=%d: %u", fd, payload_len);
            return -1;
        }
        client->expected_len = WIRE_HEADER_SIZE + payload_len;
    }

    if (client->input_len == client->expected_len) {
        // Theo bài giảng mục 3.4: khóa state_mutex quanh đường vào xử lý gói tin (đội, rương, HP/giáp)
        // và luôn mở khóa trước khi trả về -1 để tránh khóa lồng khi run_server() gọi cleanup_client().
        int res = -1;
        if (lock_state() == 0) {
            res = process_packet(client, fd);
            unlock_state();
        }
        if (res < 0) {
            LOG_ERROR("Could not queue response for fd=%d", fd);
            return -1;
        }
        client->input_len = 0;
        client->expected_len = WIRE_HEADER_SIZE;
    }

    return 0;
}

static int write_client(int fd) {
    Client *client = &clients[fd];
    // Theo bài giảng mục 2.3: send() hỗ trợ MSG_NOSIGNAL tránh SIGPIPE và trả -1 khi lỗi
    ssize_t bytes_sent = send(fd, client->output + client->output_sent,
                              client->output_len - client->output_sent, MSG_NOSIGNAL);

    if (bytes_sent < 0) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
            return 0;
        }
        LOG_ERROR("send failed on fd=%d: %s", fd, strerror(errno));
        return -1;
    }
    if (bytes_sent == 0) {
        return -1;
    }

    client->output_sent += (size_t)bytes_sent;
    if (client->output_sent == client->output_len) {
        client->output_len = 0;
        client->output_sent = 0;
    }

    return 0;
}

/* Đếm số client đang hoạt động từ mảng clients[] để kiểm tra ngưỡng MAX_CONNECTIONS */
static int count_active_clients(void) {
    int count = 0;

    for (int fd = 0; fd < FD_SETSIZE; ++fd) {
        if (clients[fd].active) {
            count++;
        }
    }
    return count;
}

static void accept_clients(int listener) {
    for (;;) {
        int fd = server_net_accept_client(listener);
        if (fd < 0) {
            return;
        }

        // Theo bài giảng mục 3.5: giới hạn số kết nối dưới FD_SETSIZE; vượt ngưỡng thì gửi lỗi và đóng ngay.
        int active = count_active_clients();
        if (!server_net_can_accept(active, MAX_CONNECTIONS)) {
            server_net_reject_full(fd, active, MAX_CONNECTIONS);
            continue;
        }

        memset(&clients[fd], 0, sizeof(clients[fd]));
        clients[fd].active = 1;
        clients[fd].expected_len = WIRE_HEADER_SIZE;
        session_open(fd);
        LOG_INFO("CONNECT fd=%d", fd);
    }
}

/*
 * [ngoài bài giảng] Dùng rand() lấy khoảng thời gian ngẫu nhiên trong đoạn [CHEST_MIN_SEC, CHEST_MAX_SEC];
 * bài giảng không trình bày srand/rand.
 */
static int random_chest_interval(void) {
    int min_sec = CHEST_MIN_SEC;
    int max_sec = CHEST_MAX_SEC;

    if (min_sec < 1) {
        min_sec = 1;
    }
    if (max_sec < min_sec) {
        max_sec = min_sec;
    }
    return min_sec + (rand() % (max_sec - min_sec + 1));
}

static MatchTimer *find_match_timer(int match_id) {
    for (int i = 0; i < MAX_MATCHES; i++) {
        if (match_timers[i].match_id == match_id) {
            return &match_timers[i];
        }
    }
    return NULL;
}

static MatchTimer *alloc_match_timer(int match_id, time_t now, unsigned long tick) {
    for (int i = 0; i < MAX_MATCHES; i++) {
        if (match_timers[i].match_id == 0) {
            match_timers[i].match_id = match_id;
            match_timers[i].next_chest = now + random_chest_interval();
            match_timers[i].last_tick = tick;
            LOG_INFO("Match #%d bat dau theo doi ruong", match_id);
            return &match_timers[i];
        }
    }
    return NULL;
}

/*
 * Theo dõi hẹn giờ và thả rương kho báu định kỳ cho các trận đang hoạt động.
 * Lưu ý: nếu rương cũ chưa ai mở mà tới hạn thả rương mới thì rương mới sẽ thay thế rương cũ.
 */
static void tick_matches(void) {
    static unsigned long current_tick = 0;
    current_tick++;
    if (current_tick == 0) {
        current_tick = 1;
    }

    /* [ngoài bài giảng] Dùng time(NULL) lấy thời gian giây hiện tại của hệ thống để so sánh hạn thả rương */
    time_t now = time(NULL);

    /* Giải phóng các ô timer thuộc trận đã kết thúc */
    for (int i = 0; i < MAX_MATCHES; i++) {
        if (match_timers[i].match_id != 0 &&
            find_match_by_id(match_timers[i].match_id) == NULL) {
            memset(&match_timers[i], 0, sizeof(match_timers[i]));
        }
    }

    /* Duyệt các client active vì game_logic.h không có hàm duyệt trực tiếp mảng match */
    for (int fd = 0; fd < FD_SETSIZE; fd++) {
        if (!clients[fd].active) {
            continue;
        }

        Match *m = find_match_by_fd(fd, NULL);
        if (m == NULL) {
            continue;
        }

        MatchTimer *timer = find_match_timer(m->match_id);
        if (timer != NULL && timer->last_tick == current_tick) {
            continue;
        }

        if (timer == NULL) {
            timer = alloc_match_timer(m->match_id, now, current_tick);
            if (timer == NULL) {
                LOG_WARN("Het o match_timers cho Match #%d", m->match_id);
                continue;
            }
            send_to_match(m, CMD_NOTIFY, "Tran dau bat dau");
            broadcast_match_state(m->match_id);
            continue;
        }

        timer->last_tick = current_tick;

        if (now >= timer->next_chest) {
            char msg[MAX_LEN + 1];
            msg[0] = '\0';

            /* Nếu rương cũ chưa ai mở thì spawn_random_chest() sẽ thay thế bằng rương mới */
            if (spawn_random_chest(m->match_id, msg, sizeof(msg)) == 0) {
                Chest *c = get_match_chest(m->match_id);
                if (c != NULL) {
                    char chest_payload[MAX_LEN + 1];
                    int n = snprintf(chest_payload, sizeof(chest_payload),
                                     "%d|%s|%s", c->id, c->type_name, c->question);
                    if (n > 0 && (size_t)n < MAX_LEN) {
                        send_to_match(m, CMD_BROADCAST_CHEST, chest_payload);
                    } else {
                        LOG_WARN("Payload CMD_BROADCAST_CHEST vuot MAX_LEN cho Match #%d",
                                 m->match_id);
                    }
                }
                if (msg[0] != '\0') {
                    send_to_match(m, CMD_NOTIFY, msg);
                }
            } else {
                LOG_WARN("Khong the tha ruong cho Match #%d", m->match_id);
            }

            timer->next_chest = now + random_chest_interval();
        }
    }
}

/*
 * Vòng lặp chính ghép kênh bằng select() kết hợp socket non-blocking (mục 3.1 & 3.5).
 * Theo bài giảng mục 3.1: socket non-blocking tránh chặn luồng khi accept/recv/send chưa sẵn sàng.
 */
static void run_server(int listener) {
    while (!stop_server) {
        // Theo bài giảng mục 3.5: dựng lại fd_set trước mỗi lần gọi select() vì select() thay đổi tập fd_set
        fd_set read_fds;
        fd_set write_fds;
        // Theo bài giảng mục 3.5: dùng struct timeval timeout 1 giây để select() không chờ vô hạn
        // [ngoài bài giảng] Trên Linux select() thay đổi giá trị tv còn lại (bài giảng chỉ nêu fd_set bị thay đổi), nên phải gán lại tv trước mỗi lần gọi
        struct timeval tv = {1, 0};
        int max_fd = listener;
        int fd;
        int ready;

        FD_ZERO(&read_fds);
        FD_ZERO(&write_fds);
        FD_SET(listener, &read_fds);

        for (fd = 0; fd < FD_SETSIZE; ++fd) {
            if (!clients[fd].active) {
                continue;
            }
            if (clients[fd].output_len == 0) {
                FD_SET(fd, &read_fds);
            } else {
                FD_SET(fd, &write_fds);
            }
            if (fd > max_fd) {
                max_fd = fd;
            }
        }

        ready = select(max_fd + 1, &read_fds, &write_fds, NULL, &tv);
        if (ready < 0) {
            // [ngoài bài giảng] Khi bị ngắt bởi tín hiệu (errno == EINTR) hoặc đang tắt (stop_server), quay lại đầu vòng kiểm tra stop_server
            if (stop_server || errno == EINTR) {
                continue;
            }
            LOG_ERROR("select failed: %s", strerror(errno));
            break;
        }

        if (ready > 0) {
            if (FD_ISSET(listener, &read_fds)) {
                accept_clients(listener);
            }

            for (fd = 0; fd <= max_fd; ++fd) {
                if (!clients[fd].active) {
                    continue;
                }
                // Theo bài giảng mục 3.5: khi recv() trả <= 0 (read_client trả -1) thì gọi cleanup_client()
                if (FD_ISSET(fd, &read_fds) && read_client(fd) < 0) {
                    // Theo bài giảng mục 3.4: khóa state_mutex ở mức vòng lặp quanh cleanup_client().
                    if (lock_state() == 0) {
                        cleanup_client(fd);
                        unlock_state();
                    }
                    continue;
                }
                if (clients[fd].active && FD_ISSET(fd, &write_fds) &&
                    write_client(fd) < 0) {
                    // Theo bài giảng mục 3.4: khóa state_mutex ở mức vòng lặp quanh cleanup_client().
                    if (lock_state() == 0) {
                        cleanup_client(fd);
                        unlock_state();
                    }
                }
            }
        }

        // Theo bài giảng mục 3.4: khóa state_mutex ở mức vòng lặp quanh tick_matches() (rương, trạng thái trận).
        if (lock_state() == 0) {
            tick_matches();
            unlock_state();
        }
    }
}

static int valid_port(const char *value) {
    char *end;
    long port;

    errno = 0;
    port = strtol(value, &end, 10);
    return errno == 0 && *value != '\0' && *end == '\0' &&
           port >= 1 && port <= 65535;
}

/*
 * Đóng server gọn gàng sau khi vòng lặp chính thoát: gửi thông báo cho mọi client
 * đang kết nối (best-effort) rồi đóng toàn bộ kết nối mà không phát sinh sự kiện trận/đội.
 * server.c không cấp phát bộ nhớ bằng malloc() nên không cần free() khi dừng.
 */
static void server_shutdown(void) {
    Packet pkt;

    LOG_INFO("Server dang dong cua");
    shutting_down = 1;

    packet_set(&pkt, CMD_NOTIFY, "SERVER SHUTDOWN|Server dong cua");
    for (int fd = 0; fd < FD_SETSIZE; ++fd) {
        if (clients[fd].active) {
            /* Best-effort: send_packet() dùng send(..., MSG_NOSIGNAL) (mục 2.3), bỏ qua nếu client đã rớt */
            (void)send_packet(fd, &pkt);
        }
    }

    for (int fd = 0; fd < FD_SETSIZE; ++fd) {
        if (clients[fd].active) {
            // Theo bài giảng mục 2.3: shutdown(SHUT_WR) báo hết dữ liệu trước khi close() trong cleanup_client()
            shutdown(fd, SHUT_WR);
            // Theo bài giảng mục 3.4: khóa state_mutex quanh cleanup_client() khi dọn kết nối lúc tắt server.
            if (lock_state() == 0) {
                cleanup_client(fd);
                unlock_state();
            }
        }
    }

    LOG_INFO("Server da dung");
}

int main(int argc, char **argv) {
    int listener;

    if (argc != 2 || !valid_port(argv[1])) {
        LOG_ERROR("Usage: %s <port 1-65535>", argv[0]);
        return EXIT_FAILURE;
    }

    // Theo bài giảng mục 3.3: dùng signal() đăng ký hàm xử lý tín hiệu dừng server (SIGINT, SIGTERM)
    // Theo bài giảng mục 2.3: bỏ qua SIGPIPE kết hợp MSG_NOSIGNAL để tránh chấm dứt server khi gửi tới socket đã đóng
    if (signal(SIGINT, handle_stop_signal) == SIG_ERR ||
        signal(SIGTERM, handle_stop_signal) == SIG_ERR ||
        signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        LOG_ERROR("signal registration failed: %s", strerror(errno));
        return EXIT_FAILURE;
    }

    listener = server_net_create_listener(argv[1]);
    if (listener < 0) {
        return EXIT_FAILURE;
    }

    session_init_all();
    team_init_all();

    // [ngoài bài giảng] Dùng srand((unsigned)time(NULL)) tạo hạt giống ngẫu nhiên cho rương kho báu; bài giảng không có srand/rand và time()
    srand((unsigned)time(NULL));
    int loaded_questions = load_questions("data/questions.txt");
    if (loaded_questions <= 0) {
        LOG_WARN("Khong nap duoc cau hoi kho bau tu data/questions.txt (ket qua=%d), server van chay",
                 loaded_questions);
    } else {
        LOG_INFO("Server da nap %d cau hoi kho bau tu data/questions.txt", loaded_questions);
    }

#ifdef DEBUG_FORCE_MATCH
    /* [ngoài bài giảng] Biên dịch có điều kiện (#ifdef / -D) cảnh báo khi bật chế độ ép tạo trận kiểm thử */
    LOG_WARN("DEBUG_FORCE_MATCH dang bat, khong dung khi nop bai");
#endif

    LOG_INFO("Server listening on port %s", argv[1]);
    run_server(listener);

    // Theo bài giảng mục 2.3: đóng socket lắng nghe bằng close() trước khi dọn các client
    close(listener);
    server_shutdown();

    return EXIT_SUCCESS;
}
