#ifndef PROTOCOL_H
#define PROTOCOL_H

/*
 * Quy ước giao thức:
 * - [ngoài bài giảng] Header nhị phân cố định 8 byte (2 số int32_t theo network byte order):
 *   payload_len, command_type. Cần dùng để tách ranh giới gói tin trên luồng byte TCP
 *   (tránh dính/tách gói như lưu ý ở bài tập 2.1); mục 4.3 chỉ minh họa giao thức text kết thúc bằng '\n'.
 * - Payload: chuỗi text (tối đa 1024 byte), các trường phân tách bằng ký tự '|'.
 * - Giá trị trả về của send_packet / recv_packet:
 *     > 0: Thành công (số byte đã gửi/nhận).
 *       0: Bên kia đóng kết nối bình thường (chỉ với recv_packet).
 *     < 0: Lỗi (lỗi socket, payload_len không hợp lệ, hoặc bên kia đóng giữa chừng).
 */

#include <stdint.h>

#define MAX_LEN 1024

/* Danh sách mã lệnh giữa Client và Server */
typedef enum {
    /* Đăng nhập & phiên */
    CMD_REGISTER = 1,       /* C->S: "username|password" */
    CMD_LOGIN,              /* C->S: "username|password" */
    CMD_LOGOUT,             /* C->S: "" */

    /* Quản lý đội */
    CMD_CREATE_TEAM,        /* C->S: "team_name" (1..32 byte, không chứa '|', ':' và ký tự điều khiển) */
    CMD_DELETE_TEAM,        /* C->S: "team_id" */
    CMD_LIST_TEAMS,         /* C->S: "" */
    CMD_LIST_MEMBERS,       /* C->S: "team_id" */
    CMD_JOIN_REQUEST,       /* C->S: "team_id" (server chuyển tiếp cho đội trưởng) */
    CMD_JOIN_APPROVE,       /* C->S: "username|1 hoặc 0" (đội trưởng duyệt) */
    CMD_INVITE,             /* C->S: "username" (đội trưởng mời) */
    CMD_INVITE_ACCEPT,      /* C->S: "team_id|1 hoặc 0" (người được mời trả lời) */
    CMD_LEAVE_TEAM,         /* C->S: "" */
    CMD_KICK_MEMBER,        /* C->S: "username" */

    /* Thách đấu & trận đấu */
    CMD_CHALLENGE,          /* C->S: "target_team_id" */
    CMD_CHALLENGE_ACCEPT,   /* C->S: "challenger_team_id|1 hoặc 0" */
    CMD_START_GAME,         /* C->S: "" */

    /* Tương tác trong game */
    CMD_BROADCAST_CHEST,    /* S->C: "chest_id|loại(COPPER/SILVER/GOLD)|câu hỏi" */
    CMD_CHEST_ANSWER,       /* C->S: "chest_id|đáp án" */
    CMD_BUY_ITEM,           /* C->S: "item_code" (1: thùng đạn pháo 30mm, 2: pháo laze, 3: bộ nguồn laze, 4: tên lửa, 5: giáp cơ bản, 6: giáp tăng cường) */
    CMD_ATTACK,             /* C->S: "target_username|weapon_code" (1: pháo 30mm, 2: laze, 3: tên lửa) */
    CMD_REPAIR,             /* C->S: "hp_amount" */
    CMD_STATE_UPDATE,       /* S->C: "username|hp|armor|coin|team_id|is_dead|ammo30|laser_shots|missiles|armor1|armor2"
                               (mỗi tàu một gói; 4 trường đầu giữ nguyên ý nghĩa cũ username|hp|armor|coin) */
    CMD_GAME_OVER,          /* S->C: "winning_team_id" */

    /* Thông báo & phản hồi */
    CMD_NOTIFY,             /* S->C: "nội dung thông báo tự do"
                               hoặc sự kiện đội:
                               "TEAM_DELETED" (đội trưởng vừa xóa đội)
                               "JOIN_REQUEST|team_id|username" (gửi đội trưởng)
                               "JOIN_APPROVED|team_id", "JOIN_REJECTED|team_id" (gửi người xin vào)
                               "INVITE|team_id|team_name" (gửi người được mời)
                               "INVITE_ACCEPTED|team_id|username",
                               "INVITE_REJECTED|team_id|username" (gửi đội trưởng)
                               "KICKED" (gửi người bị đuổi)
                               "MEMBER_LEFT|team_id|username",
                               "MEMBER_KICKED|team_id|username",
                               "LEADER_CHANGED|team_id|username" (gửi thành viên còn lại)
                               "CHALLENGE|team_id|team_name" (gửi đội trưởng bị thách đấu)
                               "CHALLENGE_REJECTED|team_id|team_name" (gửi đội trưởng thách đấu)
                               "MATCH_START|match_id|team1_id|team2_id" (gửi cả 2 đội) */
    CMD_OK,                 /* S->C: "<mã> <TEXT>[|dữ liệu kèm theo]" */
    CMD_ERROR               /* S->C: "<mã> <TEXT>[|dữ liệu kèm theo]" */
} CommandType;

// Theo bài giảng mục 4.3: thiết kế mã phản hồi 3 chữ số (100 OK, 2xx lỗi, 999 UNKNOWN ERROR)
/* Mã phản hồi từ Server */
#define RC_OK                 100  /* OK */
#define RC_INVALID_FORMAT     200  /* INVALID FORMAT */
#define RC_USERNAME_EXISTS    201  /* USERNAME EXISTS */
#define RC_WRONG_CREDENTIALS  202  /* WRONG CREDENTIALS */
#define RC_DENIED             203  /* DENIED */
#define RC_NOT_LOGGED_IN      204  /* NOT LOGGED IN */
#define RC_NOT_FOUND          205  /* NOT FOUND */
#define RC_NOT_ENOUGH_COIN    206  /* NOT ENOUGH COIN */
#define RC_INVALID_STATE      207  /* INVALID STATE */
#define RC_UNKNOWN_ERROR      999  /* UNKNOWN ERROR */

/* Header 8 byte cố định */
typedef struct {
    int32_t payload_len;
    int32_t command_type;
} PacketHeader;

/* Cấu trúc gói tin (dư 1 byte để luôn chèn được '\0' cuối chuỗi) */
typedef struct {
    PacketHeader header;
    char payload[MAX_LEN + 1];
} Packet;

/* Khởi tạo dữ liệu cho packet */
void packet_set(Packet *pkt, int command_type, const char *payload);

/* Gửi gói tin qua socket */
int send_packet(int fd, const Packet *pkt);

/* Nhận gói tin từ socket */
int recv_packet(int fd, Packet *pkt);

#endif /* PROTOCOL_H */
