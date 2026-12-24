#include "team.h"
#include "auth.h"
#include "game_logic.h"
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

#define PLAYER_COUNT 5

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
    call(handle_create_team, 3, "Doi Xanh");
    check("CREATE_TEAM trung ten chinh xac tra 203",
          received(3, CMD_ERROR, "203 DENIED") && team_get_count() == 1 &&
          session_get_state(players[3].server_fd) == STATE_LOBBY);
    call(handle_create_team, 3, "doi xanh");
    check("CREATE_TEAM trung ten khac hoa thuong (chu thuong) tra 203",
          received(3, CMD_ERROR, "203 DENIED") && team_get_count() == 1);
    call(handle_create_team, 3, "DOI XANH");
    check("CREATE_TEAM trung ten khac hoa thuong (chu hoa) tra 203",
          received(3, CMD_ERROR, "203 DENIED") && team_get_count() == 1 &&
          session_get_state(players[3].server_fd) == STATE_LOBBY);
    check("team_create() trung ten khac hoa thuong tra -1",
          team_create(players[3].server_fd, "dOi XaNh") == -1);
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
    call(handle_create_team, 3, "doi xanh");
    check("CREATE_TEAM dung lai ten sau khi doi cu bi xoa thanh cong",
          received(3, CMD_OK, "100 OK|1") && team_get_count() == 2);
    check("Don doi vua tao lai truoc ca kiem thu day bang doi",
          team_delete(1) == 0 && session_get_state(players[3].server_fd) == STATE_LOBBY);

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

/* Gọi handler rồi kiểm tra phản hồi trả về cho chính người gọi */
static int replies(Handler handler, int player, const char *payload,
                   int command_type, const char *expected) {
    call(handler, player, payload);
    return received(player, command_type, expected);
}

#define DENIED CMD_ERROR, "203 DENIED"
#define OK CMD_OK, "100 OK"

static void test_team_join(void) {
    if (players_open() != 0) {
        check("Tao nguoi choi gia lap", 0);
        return;
    }
    replies(handle_create_team, 0, "Xanh", CMD_OK, "100 OK|1");
    replies(handle_create_team, 4, "Do", CMD_OK, "100 OK|2");

    check("JOIN_REQUEST id sai dinh dang tra 200",
          replies(handle_join_request, 1, "abc", CMD_ERROR, "200 INVALID FORMAT"));
    check("JOIN_REQUEST doi khong ton tai tra 205",
          replies(handle_join_request, 1, "9", CMD_ERROR, "205 NOT FOUND"));
    check("JOIN_APPROVE nguoi chua xin vao tra 203",
          replies(handle_join_approve, 0, "p1|1", DENIED) &&
          !team_is_member(1, players[1].server_fd));

    check("JOIN_REQUEST hop le tra 100", replies(handle_join_request, 1, "1", OK));
    check("Doi truong nhan JOIN_REQUEST", received(0, CMD_NOTIFY, "JOIN_REQUEST|1|p1"));
    check("JOIN_REQUEST gui lai khi dang cho tra 203",
          replies(handle_join_request, 1, "1", DENIED));
    check("Doi truong doi khac khong duyet duoc",
          replies(handle_join_approve, 4, "p1|1", DENIED));
    check("Nguoi xin khong tu duyet duoc",
          replies(handle_join_approve, 1, "p1|1", DENIED));

    static const char *const bad_decisions[] = {"", "p1", "p1|", "|1", "p1|2", "p1|abc", "p1|1|1"};
    int rejected = 1;
    for (size_t i = 0; i < sizeof(bad_decisions) / sizeof(bad_decisions[0]); i++) {
        rejected &= replies(handle_join_approve, 0, bad_decisions[i],
                            CMD_ERROR, "200 INVALID FORMAT");
        rejected &= replies(handle_invite_accept, 1, bad_decisions[i],
                            CMD_ERROR, "200 INVALID FORMAT");
    }
    check("Tra loi sai dinh dang tra 200", rejected);

    check("JOIN_APPROVE tu choi", replies(handle_join_approve, 0, "p1|0", OK) &&
          received(1, CMD_NOTIFY, "JOIN_REJECTED|1"));
    check("Don da bi tu choi khong duyet lai duoc",
          replies(handle_join_approve, 0, "p1|1", DENIED));
    check("Bi tu choi roi van xin lai duoc",
          replies(handle_join_request, 1, "1", OK) &&
          received(0, CMD_NOTIFY, "JOIN_REQUEST|1|p1"));
    check("Xin vao nhieu doi cung luc", replies(handle_join_request, 1, "2", OK) &&
          received(4, CMD_NOTIFY, "JOIN_REQUEST|2|p1"));
    check("JOIN_APPROVE dong y", replies(handle_join_approve, 0, "p1|1", OK) &&
          received(1, CMD_NOTIFY, "JOIN_APPROVED|1") &&
          session_get_state(players[1].server_fd) == STATE_IN_TEAM);
    check("Vao doi roi thi don o doi khac het hieu luc",
          replies(handle_join_approve, 4, "p1|1", DENIED));

    check("Khong con goi tin thua (xin gia nhap)", no_pending_packets());
    players_close();
}

static void test_team_invite(void) {
    if (players_open() != 0) {
        check("Tao nguoi choi gia lap", 0);
        return;
    }
    replies(handle_create_team, 0, "Xanh", CMD_OK, "100 OK|1");
    check("INVITE khi khong phai doi truong tra 203",
          replies(handle_invite, 1, "p2", DENIED));
    check("INVITE nguoi khong online tra 205",
          replies(handle_invite, 0, "khongco", CMD_ERROR, "205 NOT FOUND"));
    check("INVITE chinh minh tra 203", replies(handle_invite, 0, "p0", DENIED));
    check("INVITE hop le duoc chuyen tiep", replies(handle_invite, 0, "p1", OK) &&
          received(1, CMD_NOTIFY, "INVITE|1|Xanh"));
    check("INVITE gui lai khi dang cho tra 203",
          replies(handle_invite, 0, "p1", DENIED));
    check("Nguoi khong duoc moi khong nhan loi duoc",
          replies(handle_invite_accept, 2, "1|1", DENIED));
    check("Duoc moi khong co nghia la da xin vao",
          replies(handle_join_approve, 0, "p1|1", DENIED));
    check("INVITE_ACCEPT tu choi", replies(handle_invite_accept, 1, "1|0", OK) &&
          received(0, CMD_NOTIFY, "INVITE_REJECTED|1|p1"));
    check("Loi moi da tu choi khong dung lai duoc",
          replies(handle_invite_accept, 1, "1|1", DENIED));

    /* Khóa cứng 3 người/đội: 4 lời mời/đơn xin đang chờ nhưng chỉ còn 2 chỗ */
    for (int i = 1; i <= 3; i++) {
        char name[8];
        snprintf(name, sizeof(name), "p%d", i);
        replies(handle_invite, 0, name, OK);
        received(i, CMD_NOTIFY, "INVITE|1|Xanh");
    }
    replies(handle_join_request, 4, "1", OK);
    received(0, CMD_NOTIFY, "JOIN_REQUEST|1|p4");
    check("INVITE_ACCEPT dong y", replies(handle_invite_accept, 1, "1|1", OK) &&
          received(0, CMD_NOTIFY, "INVITE_ACCEPTED|1|p1") &&
          session_get_state(players[1].server_fd) == STATE_IN_TEAM);
    replies(handle_invite_accept, 2, "1|1", OK);
    received(0, CMD_NOTIFY, "INVITE_ACCEPTED|1|p2");
    check("Doi du 3 nguoi: nhan loi moi tra 203",
          replies(handle_invite_accept, 3, "1|1", DENIED));
    check("Doi du 3 nguoi: duyet don tra 203",
          replies(handle_join_approve, 0, "p4|1", DENIED));
    check("Doi du 3 nguoi: moi them va xin them tra 203",
          replies(handle_invite, 0, "p4", DENIED) &&
          replies(handle_join_request, 3, "1", DENIED));
    check("Doi khong vuot qua 3 nguoi",
          teams[team_find_by_id(1)].member_count == TEAM_MAX_MEMBERS);
    team_remove_member(1, players[2].server_fd);
    check("Co cho trong lai thi loi moi cu van dung duoc",
          replies(handle_invite_accept, 3, "1|1", OK) &&
          received(0, CMD_NOTIFY, "INVITE_ACCEPTED|1|p3"));

    /* Yêu cầu cũ không được áp dụng cho đội mới dùng lại id, hay người mới dùng lại fd */
    team_delete(1);
    replies(handle_create_team, 0, "Moi", CMD_OK, "100 OK|1");
    check("Don xin vao doi da xoa khong ap dung cho doi moi cung id",
          replies(handle_join_approve, 0, "p4|1", DENIED));
    replies(handle_invite, 0, "p4", OK);
    received(4, CMD_NOTIFY, "INVITE|1|Moi");
    handle_logout(players[4].server_fd);
    received(4, OK);
    sessions[players[4].server_fd].is_logged_in = 1;
    check("Dang xuat lam mat hieu luc loi moi cu tren cung socket",
          replies(handle_invite_accept, 4, "1|1", DENIED));

    check("Khong con goi tin thua (moi tham gia)", no_pending_packets());
    players_close();
}

/* Tạo đội 1 gồm p0 (đội trưởng), p1, p2 */
static void make_full_team(void) {
    team_create(players[0].server_fd, "Xanh");
    team_add_member(1, players[1].server_fd);
    team_add_member(1, players[2].server_fd);
}

static void test_team_leave_kick(void) {
    if (players_open() != 0) {
        check("Tao nguoi choi gia lap", 0);
        return;
    }
    check("LEAVE_TEAM khi chua co doi tra 207",
          replies(handle_leave_team, 0, "", CMD_ERROR, "207 INVALID STATE"));

    /* Đuổi thành viên */
    make_full_team();
    replies(handle_create_team, 3, "Do", CMD_OK, "100 OK|2");
    check("KICK_MEMBER payload rong tra 200",
          replies(handle_kick_member, 0, "", CMD_ERROR, "200 INVALID FORMAT"));
    check("KICK_MEMBER boi thanh vien thuong tra 203",
          replies(handle_kick_member, 1, "p2", DENIED));
    check("KICK_MEMBER chinh minh tra 203", replies(handle_kick_member, 0, "p0", DENIED));
    check("KICK_MEMBER nguoi khong online hoac o doi khac tra 205",
          replies(handle_kick_member, 0, "khongco", CMD_ERROR, "205 NOT FOUND") &&
          replies(handle_kick_member, 0, "p3", CMD_ERROR, "205 NOT FOUND"));
    teams[0].is_in_match = 1;
    check("KICK_MEMBER/LEAVE_TEAM khi dang trong tran tra 207",
          replies(handle_kick_member, 0, "p1", CMD_ERROR, "207 INVALID STATE") &&
          replies(handle_leave_team, 1, "", CMD_ERROR, "207 INVALID STATE"));
    teams[0].is_in_match = 0;
    check("KICK_MEMBER hop le bao cho ca doi",
          replies(handle_kick_member, 0, "p1", OK) &&
          received(1, CMD_NOTIFY, "KICKED") &&
          received(2, CMD_NOTIFY, "MEMBER_KICKED|1|p1"));
    check("Mang member_fds duoc don lai sau khi kick",
          teams[0].member_count == 2 &&
          teams[0].member_fds[0] == players[0].server_fd &&
          teams[0].member_fds[1] == players[2].server_fd &&
          teams[0].member_fds[2] == -1);
    check("Nguoi bi kick ve LOBBY",
          session_get_state(players[1].server_fd) == STATE_LOBBY);

    /* Thành viên thường rời đội */
    check("LEAVE_TEAM boi thanh vien thuong",
          replies(handle_leave_team, 2, "", OK) &&
          received(0, CMD_NOTIFY, "MEMBER_LEFT|1|p2") &&
          session_get_state(players[2].server_fd) == STATE_LOBBY &&
          team_is_leader(1, players[0].server_fd));

    /* Đội trưởng rời đội khi đang có đơn chờ duyệt */
    team_add_member(1, players[1].server_fd);
    replies(handle_join_request, 4, "1", OK);
    received(0, CMD_NOTIFY, "JOIN_REQUEST|1|p4");
    check("Doi truong LEAVE_TEAM: quyen chuyen cho thanh vien ke tiep",
          replies(handle_leave_team, 0, "", OK) &&
          received(1, CMD_NOTIFY, "MEMBER_LEFT|1|p0") &&
          received(1, CMD_NOTIFY, "LEADER_CHANGED|1|p1") &&
          team_is_leader(1, players[1].server_fd) &&
          session_get_state(players[0].server_fd) == STATE_LOBBY);
    check("Doi truong moi nhan lai don dang cho va duyet duoc",
          received(1, CMD_NOTIFY, "JOIN_REQUEST|1|p4") &&
          replies(handle_join_approve, 1, "p4|1", OK) &&
          received(4, CMD_NOTIFY, "JOIN_APPROVED|1"));
    check("Doi truong cu mat quyen", replies(handle_kick_member, 0, "p4", DENIED));

    /* Đăng xuất cũng chuyển quyền; người cuối cùng rời đi thì giải tán */
    check("Doi truong LOGOUT: quyen chuyen cho thanh vien ke tiep",
          (handle_logout(players[1].server_fd), received(1, OK)) &&
          received(4, CMD_NOTIFY, "MEMBER_LEFT|1|p1") &&
          received(4, CMD_NOTIFY, "LEADER_CHANGED|1|p4") &&
          team_is_leader(1, players[4].server_fd));
    check("Nguoi cuoi cung roi di thi doi giai tan",
          replies(handle_leave_team, 4, "", OK) && team_find_by_id(1) == -1 &&
          team_get_count() == 1);

    /* Rớt mạng giữa trận: đội không được giữ lại fd đã đóng */
    team_add_member(2, players[0].server_fd);
    teams[team_find_by_id(2)].is_in_match = 1;
    check("Doi truong rot mang giua tran: quyen duoc chuyen",
          team_leave(players[3].server_fd) == 0 &&
          team_find_by_member_fd(players[3].server_fd) == -1 &&
          team_is_leader(2, players[0].server_fd) &&
          received(0, CMD_NOTIFY, "MEMBER_LEFT|2|p3") &&
          received(0, CMD_NOTIFY, "LEADER_CHANGED|2|p0"));
    check("Ca doi rot mang giua tran thi doi giai tan",
          team_leave(players[0].server_fd) == 0 && team_get_count() == 0);
    check("team_leave khi khong co doi tra -1", team_leave(players[0].server_fd) == -1);

    check("Khong con goi tin thua (roi doi, kick)", no_pending_packets());
    players_close();
}

/* Trả 1 nếu p0..p3 đều ở trạng thái state */
static int four_players_in(SessionState state) {
    for (int i = 0; i < 4; i++) {
        if (session_get_state(players[i].server_fd) != state) {
            return 0;
        }
    }
    return 1;
}

static void test_team_challenge(void) {
    if (players_open() != 0) {
        check("Tao nguoi choi gia lap", 0);
        return;
    }
    /* Đội 1: p0, p1; đội 2: p2, p3; đội 3: p4 */
    team_create(players[0].server_fd, "Xanh");
    team_add_member(1, players[1].server_fd);
    team_create(players[2].server_fd, "Do");
    team_add_member(2, players[3].server_fd);
    team_create(players[4].server_fd, "Vang");

    check("CHALLENGE id sai dinh dang tra 200",
          replies(handle_challenge, 0, "abc", CMD_ERROR, "200 INVALID FORMAT"));
    check("CHALLENGE boi thanh vien thuong tra 203",
          replies(handle_challenge, 1, "2", DENIED));
    check("CHALLENGE doi khong ton tai tra 205",
          replies(handle_challenge, 0, "9", CMD_ERROR, "205 NOT FOUND"));
    check("CHALLENGE chinh doi minh tra 203", replies(handle_challenge, 0, "1", DENIED));
    check("CHALLENGE_ACCEPT khi khong duoc thach dau tra 203",
          replies(handle_challenge_accept, 2, "1|1", DENIED));
    check("CHALLENGE hop le duoc chuyen toi doi truong",
          replies(handle_challenge, 0, "2", OK) &&
          received(2, CMD_NOTIFY, "CHALLENGE|1|Xanh"));
    check("CHALLENGE gui lai khi dang cho tra 203",
          replies(handle_challenge, 0, "2", DENIED));
    check("CHALLENGE_ACCEPT sai dinh dang tra 200",
          replies(handle_challenge_accept, 2, "1|x", CMD_ERROR, "200 INVALID FORMAT") &&
          replies(handle_challenge_accept, 2, "x|1", CMD_ERROR, "200 INVALID FORMAT"));
    check("Chi doi truong doi bi thach dau moi tra loi duoc",
          replies(handle_challenge_accept, 3, "1|1", DENIED) &&
          replies(handle_challenge_accept, 4, "1|1", DENIED) &&
          replies(handle_challenge_accept, 0, "1|1", DENIED));
    check("CHALLENGE_ACCEPT tu choi",
          replies(handle_challenge_accept, 2, "1|0", OK) &&
          received(0, CMD_NOTIFY, "CHALLENGE_REJECTED|2|Do") &&
          four_players_in(STATE_IN_TEAM));
    check("Loi thach dau da tu choi khong dung lai duoc",
          replies(handle_challenge_accept, 2, "1|1", DENIED));

    /* Đội trưởng đội 2 rời đi khi có lời thách đấu đang chờ: p3 lên thay và nhận lại lời thách đấu */
    replies(handle_challenge, 0, "2", OK);
    received(2, CMD_NOTIFY, "CHALLENGE|1|Xanh");
    replies(handle_challenge, 4, "1", OK);
    received(0, CMD_NOTIFY, "CHALLENGE|3|Vang");
    check("Doi truong moi nhan lai loi thach dau dang cho",
          replies(handle_leave_team, 2, "", OK) &&
          received(3, CMD_NOTIFY, "MEMBER_LEFT|2|p2") &&
          received(3, CMD_NOTIFY, "LEADER_CHANGED|2|p3") &&
          received(3, CMD_NOTIFY, "CHALLENGE|1|Xanh"));
    team_add_member(2, players[2].server_fd);

    /* Hết chỗ tạo trận thì không được khóa đội */
    int fake_fd = 900;
    int fake_ids[MAX_MATCHES];
    int fake_count = 0;
    Match *fake;
    while (fake_count < MAX_MATCHES &&
           (fake = create_match(90, &fake_fd, 1, 91, &fake_fd, 1)) != NULL) {
        fake_ids[fake_count++] = fake->match_id;
    }
    check("Het cho tao tran tra 999 va khong khoa doi",
          replies(handle_challenge_accept, 3, "1|1", CMD_ERROR, "999 UNKNOWN ERROR") &&
          four_players_in(STATE_IN_TEAM) && !teams[0].is_in_match);
    for (int i = 0; i < fake_count; i++) {
        destroy_match(fake_ids[i]);
    }

    /* Chấp nhận: tạo trận và khóa trạng thái */
    call(handle_challenge_accept, 3, "1|1");
    Match *match = find_match_by_fd(players[0].server_fd, NULL);
    check("CHALLENGE_ACCEPT goi create_match voi du 2 doi",
          match != NULL && match->team1_id == 1 && match->team2_id == 2 &&
          match->ship_count == 4 &&
          find_match_by_fd(players[2].server_fd, NULL) == match);
    int match_id = match != NULL ? match->match_id : -1;
    char start[64];
    snprintf(start, sizeof(start), "MATCH_START|%d|1|2", match_id);
    int started = 1;
    for (int i = 0; i < 4; i++) {
        started &= received(i, CMD_NOTIFY, start);
    }
    check("Ca 2 doi nhan MATCH_START", started && received(3, OK));
    check("Ca 2 doi bi khoa o IN_MATCH", four_players_in(STATE_IN_MATCH) &&
          teams[0].is_in_match && teams[1].is_in_match);
    check("Nguoi ngoai tran khong bi anh huong",
          session_get_state(players[4].server_fd) == STATE_IN_TEAM);
    check("Thach dau doi dang trong tran tra 207",
          replies(handle_challenge, 4, "2", CMD_ERROR, "207 INVALID STATE"));
    check("Vao tran thi loi thach dau khac bi huy",
          replies(handle_challenge_accept, 0, "3|1", DENIED));

    /* Kết thúc trận: trở về đội và đấu lại được */
    check("team_finish_match tran khong ton tai tra -1", team_finish_match(-5, 1) == -1);
    int finished = team_finish_match(match_id, 1) == 0;
    for (int i = 0; i < 4; i++) {
        finished &= received(i, CMD_GAME_OVER, "1");
    }
    check("Ket thuc tran: ca 2 doi nhan GAME_OVER", finished);
    check("Ket thuc tran: tro ve IN_TEAM va dong match",
          four_players_in(STATE_IN_TEAM) && !teams[0].is_in_match &&
          !teams[1].is_in_match && find_match_by_id(match_id) == NULL);
    check("Dau lai duoc sau khi ket thuc tran",
          replies(handle_challenge, 3, "1", OK) &&
          received(0, CMD_NOTIFY, "CHALLENGE|2|Do"));

    /* Đội bị xóa thì lời thách đấu không được áp dụng cho đội mới dùng lại id */
    team_delete(2);
    team_create(players[2].server_fd, "Moi");
    check("Loi thach dau cua doi da xoa het hieu luc",
          team_is_leader(2, players[2].server_fd) &&
          replies(handle_challenge_accept, 0, "2|1", DENIED));

    check("Khong con goi tin thua (thach dau)", no_pending_packets());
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
    test_team_join();
    test_team_invite();
    test_team_leave_kick();
    test_team_challenge();

    printf("------------------------------------------------------------\n");
    printf("Tong ket test_team: %d PASS, %d FAIL\n",
           pass_count, fail_count);
    return fail_count == 0 ? 0 : 1;
}
