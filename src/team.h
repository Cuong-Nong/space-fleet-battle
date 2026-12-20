#ifndef TEAM_H
#define TEAM_H

#include "protocol.h"

#define MAX_TEAMS 20
#define TEAM_MAX_MEMBERS 3
#define TEAM_NAME_MAX 32

typedef struct {
    int team_id;
    char team_name[TEAM_NAME_MAX + 1];
    int leader_fd;
    int member_fds[TEAM_MAX_MEMBERS];
    int member_count;
    int is_in_match;
    int match_id;           /* id trận đang đấu, 0 khi không ở trong trận */
} Team;

extern Team teams[MAX_TEAMS];

void team_init_all(void);
int team_find_by_id(int team_id);
int team_find_by_leader_fd(int leader_fd);
int team_find_by_member_fd(int member_fd);
int team_is_leader(int team_id, int fd);
int team_is_member(int team_id, int fd);
int team_add_member(int team_id, int fd);

/*
 * Xóa fd khỏi đội và dồn mảng member_fds. Nếu fd là đội trưởng thì thành viên kế tiếp lên thay;
 * nếu không còn ai thì đội bị giải tán. Trả 0 nếu ok, -1 nếu fd không thuộc đội.
 */
int team_remove_member(int team_id, int fd);

/*
 * Cho fd rời đội hiện tại (rời đội, đăng xuất, rớt mạng) và báo cho các thành viên còn lại.
 * Phải gọi trước session_reset(fd). Trả 0 nếu ok, -1 nếu fd không ở trong đội nào.
 */
int team_leave(int fd);

/* Hủy mọi lời mời và đơn xin của fd; gọi khi đăng xuất/mất kết nối vì fd sẽ được dùng lại */
void team_clear_requests(int fd);

int team_create(int leader_fd, const char *team_name);
int team_delete(int team_id);
int team_init(void);
int team_get_slot_by_id(int team_id);
int team_get_count(void);

/*
 * Kết thúc trận: đóng match, đưa thành viên 2 đội về STATE_IN_TEAM và gửi CMD_GAME_OVER.
 * Server gọi hàm này khi check_game_over() trả về đội thắng (winning_team_id).
 * Trả 0 nếu ok, -1 nếu không có trận match_id.
 */
int team_finish_match(int match_id, int winning_team_id);

/* Core helpers used by unit tests and server handlers. */
int create_team(int fd, const char *team_name);
int delete_team(int team_id);

void handle_create_team(int fd, char *payload);
void handle_delete_team(int fd, char *payload);
void handle_list_teams(int fd, char *payload);
void handle_list_members(int fd, char *payload);
void handle_join_request(int fd, char *payload);
void handle_join_approve(int fd, char *payload);
void handle_invite(int fd, char *payload);
void handle_invite_accept(int fd, char *payload);
void handle_leave_team(int fd, char *payload);
void handle_kick_member(int fd, char *payload);
void handle_challenge(int fd, char *payload);
void handle_challenge_accept(int fd, char *payload);

#endif /* TEAM_H */
