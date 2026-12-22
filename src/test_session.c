#include "session.h"
#include "protocol.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

static int pass_count = 0;
static int fail_count = 0;

static void check(const char *name, int condition) {
    if (condition) {
        printf("[PASS] %s\n", name);
        pass_count++;
    } else {
        printf("[FAIL] %s\n", name);
        fail_count++;
    }
}

/* Tạo socket lắng nghe trên 127.0.0.1, cổng 0 để OS tự cấp cổng rảnh */
static int create_loopback_listener(int *out_port) {
    // Theo bài giảng mục 2.3: tạo TCP socket với IPPROTO_TCP
    int listen_fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listen_fd < 0) {
        return -1;
    }

    // [ngoài bài giảng] Dùng setsockopt(SO_REUSEADDR) để tránh lỗi cổng bận khi chạy test lặp lại
    int opt = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    // Theo bài giảng mục 2.2: khai báo sockaddr_in loopback 127.0.0.1 bằng inet_addr()
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    // [ngoài bài giảng] Đặt sin_port = 0 để HĐH tự chọn cổng rảnh cho unit test
    addr.sin_port = 0;

    // Theo bài giảng mục 2.3: gắn địa chỉ với bind() và chuyển sang trạng thái chờ với listen()
    if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
        listen(listen_fd, 1) < 0) {
        close(listen_fd);
        return -1;
    }

    // [ngoài bài giảng] Dùng getsockname() và ntohs() lấy cổng thực tế HĐH đã cấp
    socklen_t len = sizeof(addr);
    if (getsockname(listen_fd, (struct sockaddr *)&addr, &len) < 0) {
        close(listen_fd);
        return -1;
    }

    *out_port = ntohs(addr.sin_port);
    return listen_fd;
}

/* Kết nối client loopback tới cổng chỉ định */
static int connect_loopback(int port) {
    // Theo bài giảng mục 2.3: tạo TCP client socket với IPPROTO_TCP
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        return -1;
    }

    // Theo bài giảng mục 2.2 & 2.3: điền sockaddr_in (127.0.0.1, htons(port)) và gọi connect()
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    addr.sin_port = htons(port);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }

    return fd;
}

/* Kiểm tra fd có dữ liệu chờ đọc trong khoảng timeout_ms hay không */
static int has_pending_data(int fd, int timeout_ms) {
    // Theo bài giảng mục 3.5: dùng select(), fd_set (FD_ZERO, FD_SET) và struct timeval để theo dõi socket có timeout
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);

    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;

    return select(fd + 1, &rfds, NULL, NULL, &tv);
}

/*
 * Thử mọi mã lệnh ở trạng thái hiện tại của server_fd. Lệnh trong allowed (kết thúc bằng 0)
 * phải được phép; mọi lệnh khác phải bị chặn và client nhận đúng mã lỗi.
 */
static int state_allows_only(int server_fd, int client_fd,
                             const int *allowed, const char *error_code) {
    int ok = 1;
    for (int cmd = CMD_REGISTER; cmd <= CMD_ERROR; cmd++) {
        int expected = 0;
        for (const int *p = allowed; *p != 0; p++) {
            if (*p == cmd) {
                expected = 1;
            }
        }
        int actual = check_auth(server_fd, cmd);
        if (actual != expected) {
            printf("       lenh %d: mong doi %d, nhan %d\n", cmd, expected, actual);
            ok = 0;
        }
        if (actual == 0) {
            Packet pkt;
            if (has_pending_data(client_fd, 1000) <= 0 ||
                recv_packet(client_fd, &pkt) <= 0 ||
                pkt.header.command_type != CMD_ERROR ||
                strncmp(pkt.payload, error_code, 3) != 0) {
                printf("       lenh %d: khong nhan duoc ma %s\n", cmd, error_code);
                ok = 0;
            }
        }
    }
    return ok && has_pending_data(client_fd, 50) == 0;
}

int main(void) {
    printf("============================================================\n");
    printf("   KIEM THU MODULE SESSION (TEST SESSION)\n");
    printf("============================================================\n");

    /* 1. Sau session_init_all, mọi ô phải ở trạng thái trống */
    session_init_all();
    int all_empty = 1;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (sessions[i].socket_fd != -1 ||
            sessions[i].connected != 0 ||
            sessions[i].user_id != 0 ||
            sessions[i].username[0] != '\0' ||
            sessions[i].is_logged_in != 0 ||
            sessions[i].team_id != -1 ||
            sessions[i].is_in_game != 0) {
            all_empty = 0;
            break;
        }
    }
    check("Sau session_init_all() moi o deu trong", all_empty);

    /* 2. Mở kết nối fd = 5 */
    check("session_open(5) tra ve 0", session_open(5) == 0);
    check("session_is_valid_fd(5) == 1 sau session_open(5)", session_is_valid_fd(5) == 1);
    check("session_is_logged_in(5) == 0 khi chua dang nhap", session_is_logged_in(5) == 0);

    /* 3. Gán tay trạng thái đã đăng nhập cho fd = 5 */
    sessions[5].is_logged_in = 1;
    sessions[5].user_id = 7;
    snprintf(sessions[5].username, USERNAME_SESSION_MAX, "%s", "an");

    check("session_is_logged_in(5) == 1 sau khi gan dang nhap", session_is_logged_in(5) == 1);
    check("session_find_by_user_id(7) == 5", session_find_by_user_id(7) == 5);
    check("session_find_by_username(\"an\") == 5", session_find_by_username("an") == 5);

    /* 4. Reset fd = 5 */
    session_reset(5);
    check("session_is_valid_fd(5) == 0 sau session_reset(5)", session_is_valid_fd(5) == 0);
    check("session_is_logged_in(5) == 0 sau session_reset(5)", session_is_logged_in(5) == 0);
    check("session_find_by_user_id(7) == -1 sau session_reset(5)", session_find_by_user_id(7) == -1);
    check("session_find_by_username(\"an\") == -1 sau session_reset(5)", session_find_by_username("an") == -1);

    /* 5. Kiểm tra fd ngoài khoảng và tham số NULL */
    check("session_open(-1) == -1", session_open(-1) == -1);
    check("session_open(MAX_CLIENTS) == -1", session_open(MAX_CLIENTS) == -1);
    check("session_is_valid_fd(-1) == 0", session_is_valid_fd(-1) == 0);
    check("session_is_valid_fd(MAX_CLIENTS) == 0", session_is_valid_fd(MAX_CLIENTS) == 0);
    check("session_is_logged_in(-1) == 0", session_is_logged_in(-1) == 0);
    check("session_is_logged_in(MAX_CLIENTS) == 0", session_is_logged_in(MAX_CLIENTS) == 0);

    session_reset(-1);
    session_reset(MAX_CLIENTS);
    check("session_reset(-1) va session_reset(MAX_CLIENTS) khong crash", 1);
    check("session_find_by_user_id(0) == -1", session_find_by_user_id(0) == -1);
    check("session_find_by_user_id(-5) == -1", session_find_by_user_id(-5) == -1);
    check("session_find_by_username(NULL) == -1", session_find_by_username(NULL) == -1);
    check("session_get_state(-1) == STATE_CONNECTED",
          session_get_state(-1) == STATE_CONNECTED);
    check("session_get_state(MAX_CLIENTS) == STATE_CONNECTED",
          session_get_state(MAX_CLIENTS) == STATE_CONNECTED);

    /* 6. Kiểm thử check_auth qua TCP loopback 127.0.0.1 */
    int port = 0;
    int listen_fd = create_loopback_listener(&port);
    int client_fd = (listen_fd >= 0) ? connect_loopback(port) : -1;
    int server_fd = (client_fd >= 0) ? accept(listen_fd, NULL, NULL) : -1;

    check("Thiet lap cap socket loopback cho check_auth",
          listen_fd >= 0 && client_fd >= 0 && server_fd >= 0);

    if (server_fd >= 0 && client_fd >= 0) {
        session_open(server_fd);

        /* (a) Chưa đăng nhập gọi CMD_LOGIN -> được phép (1) */
        check("(a) check_auth(fd, CMD_LOGIN) khi chua dang nhap == 1",
              check_auth(server_fd, CMD_LOGIN) == 1);

        /* (b) Chưa đăng nhập gọi CMD_CREATE_TEAM -> bị chặn (0) và client nhận 204 */
        int auth_res = check_auth(server_fd, CMD_CREATE_TEAM);
        Packet pkt;
        int recv_res = recv_packet(client_fd, &pkt);
        check("(b) check_auth(fd, CMD_CREATE_TEAM) khi chua dang nhap == 0",
              auth_res == 0);
        check("(b) Client nhan duoc CMD_ERROR co payload bat dau bang \"204\"",
              recv_res > 0 &&
              pkt.header.command_type == CMD_ERROR &&
              strncmp(pkt.payload, "204", 3) == 0);

        /* (c) Sau khi gán is_logged_in = 1 -> được phép (1) và không gửi thêm gì */
        sessions[server_fd].is_logged_in = 1;
        check("(c) check_auth(fd, CMD_CREATE_TEAM) sau khi dang nhap == 1",
              check_auth(server_fd, CMD_CREATE_TEAM) == 1);
        check("(c) Client khong nhan them goi nao khi duoc phep",
              has_pending_data(client_fd, 50) == 0);

        /* (e) Bảng phân quyền đầy đủ theo từng trạng thái */
        static const int connected_cmds[] = {CMD_REGISTER, CMD_LOGIN, 0};
        static const int lobby_cmds[] = {
            CMD_LOGOUT, CMD_LIST_TEAMS, CMD_LIST_MEMBERS,
            CMD_CREATE_TEAM, CMD_JOIN_REQUEST, CMD_INVITE_ACCEPT, 0};
        static const int team_cmds[] = {
            CMD_LOGOUT, CMD_LIST_TEAMS, CMD_LIST_MEMBERS, CMD_DELETE_TEAM,
            CMD_JOIN_APPROVE, CMD_INVITE, CMD_LEAVE_TEAM, CMD_KICK_MEMBER,
            CMD_CHALLENGE, CMD_CHALLENGE_ACCEPT, CMD_START_GAME, 0};
        static const int match_cmds[] = {
            CMD_CHEST_ANSWER, CMD_BUY_ITEM, CMD_ATTACK, CMD_REPAIR, 0};

        session_open(server_fd);
        check("(e) CONNECTED chi cho REGISTER/LOGIN, con lai 204",
              session_get_state(server_fd) == STATE_CONNECTED &&
              state_allows_only(server_fd, client_fd, connected_cmds, "204"));

        sessions[server_fd].is_logged_in = 1;
        check("(e) LOBBY chi cho lenh sanh, con lai 207",
              session_get_state(server_fd) == STATE_LOBBY &&
              state_allows_only(server_fd, client_fd, lobby_cmds, "207"));

        sessions[server_fd].team_id = 1;
        check("(e) IN_TEAM chi cho lenh doi, con lai 207",
              session_get_state(server_fd) == STATE_IN_TEAM &&
              state_allows_only(server_fd, client_fd, team_cmds, "207"));

        sessions[server_fd].is_in_game = 1;
        check("(e) IN_MATCH chi cho lenh tran dau, con lai 207",
              session_get_state(server_fd) == STATE_IN_MATCH &&
              state_allows_only(server_fd, client_fd, match_cmds, "207"));

        sessions[server_fd].is_in_game = 0;
        check("(e) Het tran quay ve IN_TEAM",
              session_get_state(server_fd) == STATE_IN_TEAM);

        session_reset(server_fd);
    }

    if (server_fd >= 0) close(server_fd);
    if (client_fd >= 0) close(client_fd);
    if (listen_fd >= 0) close(listen_fd);

    /* (d) fd không hợp lệ không crash và trả 0 */
    check("(d) check_auth(-1, CMD_LOGIN) == 0", check_auth(-1, CMD_LOGIN) == 0);
    check("(d) check_auth(MAX_CLIENTS, CMD_LOGIN) == 0",
          check_auth(MAX_CLIENTS, CMD_LOGIN) == 0);

    printf("------------------------------------------------------------\n");
    printf("Tong ket test_session: %d PASS, %d FAIL\n", pass_count, fail_count);
    return (fail_count > 0) ? 1 : 0;
}
