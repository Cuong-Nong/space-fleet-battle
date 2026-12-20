#include "team.h"
#include "session.h"

#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int pass_count;
static int fail_count;

static void check(const char *name, int condition) {
    if (condition) {
        pass_count++;
        printf("[PASS] %s\n", name);
    } else {
        fail_count++;
        printf("[FAIL] %s\n", name);
    }
}

#define PLAYER_COUNT 4

/* Người chơi giả lập: handler ghi vào server_fd, test đọc phản hồi ở client_fd */
typedef struct {
    int server_fd;
    int client_fd;
} Player;

static Player players[PLAYER_COUNT];

/* Tạo các phiên đã đăng nhập tên p0, p1, ...; trả 0 nếu ok, -1 nếu lỗi */
static int players_open(void) {
    session_init_all();
    team_init_all();
    for (int i = 0; i < PLAYER_COUNT; i++) {
        /* [ngoài bài giảng] socketpair() tạo sẵn cặp socket đã nối với nhau */
        int pair[2];
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) < 0) {
            perror("socketpair");
            return -1;
        }
        players[i].server_fd = pair[0];
        players[i].client_fd = pair[1];
        session_open(pair[0]);
        sessions[pair[0]].is_logged_in = 1;
        sessions[pair[0]].user_id = i + 1;
        snprintf(sessions[pair[0]].username, USERNAME_SESSION_MAX, "p%d", i);
    }
    return 0;
}

static void players_close(void) {
    for (int i = 0; i < PLAYER_COUNT; i++) {
        session_reset(players[i].server_fd);
        close(players[i].server_fd);
        close(players[i].client_fd);
    }
}

/* Trả 1 nếu gói kế tiếp của người chơi đúng loại và đúng toàn bộ payload */
static int received(int player, int command_type, const char *payload) {
    char pending;
    /* Handler gửi đồng bộ nên gói phải có sẵn; MSG_DONTWAIT tránh treo khi thiếu gói */
    if (recv(players[player].client_fd, &pending, 1, MSG_PEEK | MSG_DONTWAIT) <= 0) {
        printf("       p%d khong nhan duoc goi nao\n", player);
        return 0;
    }
    Packet pkt;
    if (recv_packet(players[player].client_fd, &pkt) <= 0) {
        return 0;
    }
    if (pkt.header.command_type != command_type || strcmp(pkt.payload, payload) != 0) {
        printf("       p%d nhan lenh %d \"%s\"\n",
               player, (int)pkt.header.command_type, pkt.payload);
        return 0;
    }
    return 1;
}

/* Trả 1 nếu không người chơi nào còn gói chưa đọc */
static int no_pending_packets(void) {
    for (int i = 0; i < PLAYER_COUNT; i++) {
        char pending;
        if (recv(players[i].client_fd, &pending, 1, MSG_PEEK | MSG_DONTWAIT) > 0) {
            return 0;
        }
    }
    return 1;
}

typedef void (*Handler)(int fd, char *payload);

/* Gọi handler như server: payload nằm trong bộ đệm ghi được */
static void call(Handler handler, int player, const char *payload) {
    char buffer[MAX_LEN + 1];
    snprintf(buffer, sizeof(buffer), "%s", payload);
    handler(players[player].server_fd, buffer);
}

static void test_team_crud(void) {
    if (players_open() != 0) {
        check("Tao nguoi choi gia lap", 0);
        return;
    }

    /* Tạo đội */
    static const char *const bad_names[] = {
        "", "   ", "a|b", "a:b", "a\tb", "123456789012345678901234567890123"};
    int rejected = 1;
    for (size_t i = 0; i < sizeof(bad_names) / sizeof(bad_names[0]); i++) {
        call(handle_create_team, 0, bad_names[i]);
        rejected &= received(0, CMD_ERROR, "200 INVALID FORMAT");
    }
    check("CREATE_TEAM ten khong hop le tra 200", rejected && team_get_count() == 0);
    call(handle_list_teams, 0, "");
    check("LIST_TEAMS khi chua co doi", received(0, CMD_OK, "100 OK"));
    call(handle_create_team, 0, "Doi Xanh");
    check("CREATE_TEAM hop le tra team_id", received(0, CMD_OK, "100 OK|1"));
    check("Nguoi tao doi chuyen sang IN_TEAM",
          session_get_state(players[0].server_fd) == STATE_IN_TEAM);
    call(handle_create_team, 0, "Khac");
    check("CREATE_TEAM khi da co doi tra 203", received(0, CMD_ERROR, "203 DENIED"));
    call(handle_create_team, 2, "12345678901234567890123456789012");
    check("CREATE_TEAM chap nhan ten dai 32 byte", received(2, CMD_OK, "100 OK|2"));

    /* Liệt kê */
    team_add_member(1, players[1].server_fd);
    call(handle_list_teams, 3, "");
    check("LIST_TEAMS tra id, ten va so thanh vien",
          received(3, CMD_OK,
                   "100 OK|1:Doi Xanh:2/3|2:12345678901234567890123456789012:1/3"));
    call(handle_list_members, 3, "1");
    check("LIST_MEMBERS danh dau doi truong", received(3, CMD_OK, "100 OK|p0:leader|p1"));
    static const char *const bad_ids[] = {
        "", "abc", "0", "-1", " 1", "1x", "4294967297", "99999999999999999999"};
    rejected = 1;
    for (size_t i = 0; i < sizeof(bad_ids) / sizeof(bad_ids[0]); i++) {
        call(handle_list_members, 3, bad_ids[i]);
        rejected &= received(3, CMD_ERROR, "200 INVALID FORMAT");
        call(handle_delete_team, 0, bad_ids[i]);
        rejected &= received(0, CMD_ERROR, "200 INVALID FORMAT");
    }
    check("LIST_MEMBERS/DELETE_TEAM id sai dinh dang tra 200", rejected);
    call(handle_list_members, 3, "9");
    check("LIST_MEMBERS doi khong ton tai tra 205", received(3, CMD_ERROR, "205 NOT FOUND"));
    check("team_find_by_id(-1) khong khop o trong", team_find_by_id(-1) == -1);

    /* Xóa đội */
    call(handle_delete_team, 0, "9");
    check("DELETE_TEAM doi khong ton tai tra 205", received(0, CMD_ERROR, "205 NOT FOUND"));
    call(handle_delete_team, 1, "1");
    check("DELETE_TEAM boi thanh vien thuong tra 203", received(1, CMD_ERROR, "203 DENIED"));
    call(handle_delete_team, 2, "1");
    check("DELETE_TEAM boi doi truong doi khac tra 203", received(2, CMD_ERROR, "203 DENIED"));
    teams[team_find_by_id(1)].is_in_match = 1;
    call(handle_delete_team, 0, "1");
    check("DELETE_TEAM khi dang trong tran tra 207",
          received(0, CMD_ERROR, "207 INVALID STATE") && team_find_by_id(1) >= 0);
    teams[team_find_by_id(1)].is_in_match = 0;
    call(handle_delete_team, 0, "1");
    check("DELETE_TEAM boi doi truong tra 100", received(0, CMD_OK, "100 OK"));
    check("Thanh vien nhan TEAM_DELETED", received(1, CMD_NOTIFY, "TEAM_DELETED"));
    check("Moi thanh vien ve LOBBY sau khi xoa doi",
          session_get_state(players[0].server_fd) == STATE_LOBBY &&
          session_get_state(players[1].server_fd) == STATE_LOBBY);
    check("Xoa doi khong anh huong doi khac",
          team_get_count() == 1 && team_is_leader(2, players[2].server_fd));

    /* Đầy bảng đội: LIST_TEAMS với mọi tên dài tối đa vẫn phải vừa một gói */
    team_init_all();
    for (int i = 0; i < MAX_TEAMS; i++) {
        teams[i].team_id = i + 1;
        teams[i].leader_fd = 100 + i;
        teams[i].member_fds[0] = 100 + i;
        teams[i].member_count = 1;
        memset(teams[i].team_name, 'x', TEAM_NAME_MAX);
        teams[i].team_name[TEAM_NAME_MAX] = '\0';
    }
    call(handle_create_team, 3, "Thua");
    check("CREATE_TEAM khi da du MAX_TEAMS tra 999",
          received(3, CMD_ERROR, "999 UNKNOWN ERROR"));
    call(handle_list_teams, 3, "");
    Packet pkt;
    check("LIST_TEAMS day du khi co MAX_TEAMS doi",
          recv_packet(players[3].client_fd, &pkt) > 0 &&
          strstr(pkt.payload, "|20:") != NULL &&
          strcmp(pkt.payload + strlen(pkt.payload) - 4, ":1/3") == 0);
    check("Khong co goi tin thua", no_pending_packets());

    team_init_all();
    players_close();
}

int main(void) {
    printf("============================================================\n");
    printf("   KIEM THU MODULE TEAM (TEST TEAM)\n");
    printf("============================================================\n");

    session_init_all();
    team_init_all();
    session_open(10);
    session_open(11);
    session_open(12);
    sessions[10].is_logged_in = 1;
    sessions[11].is_logged_in = 1;
    sessions[12].is_logged_in = 1;

    int team_id = team_create(10, "Alpha");
    check("team_create tao thanh cong va tra team_id", team_id > 0);
    check("team_create dat doi truong thanh fd 10",
          team_id > 0 && team_is_leader(team_id, 10));
    check("team_create gioi han thanh vien dau tien",
          team_id > 0 && teams[team_find_by_id(team_id)].member_count == 1);
    check("team_add_member them thanh vien thu hai",
          team_id > 0 && team_add_member(team_id, 11) == 0);
    check("team_add_member them thanh vien thu ba",
          team_id > 0 && team_add_member(team_id, 12) == 0);
    check("team_is_member nhan dien thanh vien",
          team_id > 0 && team_is_member(team_id, 11));
    check("team_remove_member loai thanh vien",
          team_id > 0 && team_remove_member(team_id, 11) == 0);
    check("team_remove_member cap nhat session",
          sessions[11].team_id == -1);
    check("team_delete chi huy duoc doi",
          team_id > 0 && team_delete(team_id) == 0);
    check("team_delete xoa khoi danh sach", team_get_count() == 0);

    test_team_crud();

    printf("------------------------------------------------------------\n");
    printf("Tong ket test_team: %d PASS, %d FAIL\n",
           pass_count, fail_count);
    return fail_count == 0 ? 0 : 1;
}
