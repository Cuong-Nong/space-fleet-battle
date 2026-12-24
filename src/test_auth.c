#include "auth.h"
#include "protocol.h"
#include "session.h"
#include "team.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#define TEST_USERS_FILE "test_users.txt"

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

/* Tạo socket lắng nghe TCP loopback 127.0.0.1, cổng 0 để HĐH tự cấp cổng rảnh */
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
        listen(listen_fd, 4) < 0) {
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

/* Kết nối client TCP loopback tới cổng chỉ định */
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
    addr.sin_port = htons((uint16_t)port);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }

    return fd;
}

/* Tạo cặp socket TCP loopback đã kết nối: *out_server phía server, *out_client phía client */
static int create_loopback_pair(int *out_server, int *out_client) {
    int port = 0;
    int listen_fd = create_loopback_listener(&port);
    if (listen_fd < 0) {
        return -1;
    }
    int client_fd = connect_loopback(port);
    if (client_fd < 0) {
        close(listen_fd);
        return -1;
    }
    // Theo bài giảng mục 2.3: chấp nhận kết nối đến bằng accept()
    int server_fd = accept(listen_fd, NULL, NULL);
    close(listen_fd);
    if (server_fd < 0) {
        close(client_fd);
        return -1;
    }
    *out_server = server_fd;
    *out_client = client_fd;
    return 0;
}

/* Kiểm tra fd có dữ liệu chờ đọc trong khoảng timeout_ms hay không */
static int has_pending_data(int fd, int timeout_ms) {
    // Theo bài giảng mục 3.5: dùng select(), fd_set (FD_ZERO, FD_SET) và struct timeval có timeout
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);

    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;

    return select(fd + 1, &rfds, NULL, NULL, &tv);
}

/* Đọc một gói ở phía client có timeout: trả 1 nếu đúng loại lệnh và payload bắt đầu bằng prefix */
static int got_reply(int client_fd, int command_type, const char *prefix) {
    Packet pkt;
    return has_pending_data(client_fd, 2000) > 0 &&
           recv_packet(client_fd, &pkt) > 0 &&
           pkt.header.command_type == command_type &&
           strncmp(pkt.payload, prefix, strlen(prefix)) == 0;
}

/* Gọi handle_register với bản sao payload (handler nhận char * không const) */
static void send_register(int fd, const char *credentials) {
    char payload[MAX_LEN + 1];
    snprintf(payload, sizeof(payload), "%s", credentials);
    handle_register(fd, payload);
}

/* Gọi handle_login với bản sao payload (handler nhận char * không const) */
static void send_login(int fd, const char *credentials) {
    char payload[MAX_LEN + 1];
    snprintf(payload, sizeof(payload), "%s", credentials);
    handle_login(fd, payload);
}

/* 1. Kiểm thử auth_validate_username và auth_validate_password */
static void test_validation(void) {
    char max_user[USERNAME_MAX + 1];
    char over_user[USERNAME_MAX + 2];
    char max_pass[PASSWORD_MAX + 1];
    char over_pass[PASSWORD_MAX + 2];

    memset(max_user, 'a', USERNAME_MAX);
    max_user[USERNAME_MAX] = '\0';
    memset(over_user, 'a', USERNAME_MAX + 1);
    over_user[USERNAME_MAX + 1] = '\0';

    memset(max_pass, 'p', PASSWORD_MAX);
    max_pass[PASSWORD_MAX] = '\0';
    memset(over_pass, 'p', PASSWORD_MAX + 1);
    over_pass[PASSWORD_MAX + 1] = '\0';

    /* Username hợp lệ và biên */
    check("validate_username: hop le thuong (alpha_1)", auth_validate_username("alpha_1") == 1);
    check("validate_username: bien duoi 3 ky tu (abc)", auth_validate_username("abc") == 1);
    check("validate_username: bien tren 20 ky tu", auth_validate_username(max_user) == 1);
    check("validate_username: chu hoa thuong so gach duoi", auth_validate_username("A_z09") == 1);

    /* Username không hợp lệ */
    check("validate_username: NULL -> 0", auth_validate_username(NULL) == 0);
    check("validate_username: rong -> 0", auth_validate_username("") == 0);
    check("validate_username: qua ngan 2 ky tu -> 0", auth_validate_username("ab") == 0);
    check("validate_username: qua dai 21 ky tu -> 0", auth_validate_username(over_user) == 0);
    check("validate_username: chua dau cach -> 0", auth_validate_username("ab c") == 0);
    check("validate_username: chua '|' -> 0", auth_validate_username("ab|c") == 0);
    check("validate_username: chua dau '-' -> 0", auth_validate_username("ab-c") == 0);
    check("validate_username: chua ky tu dieu khien -> 0", auth_validate_username("ab\nc") == 0);
    check("validate_username: chua byte ngoai ASCII -> 0", auth_validate_username("\xc3\xa1" "bc") == 0);

    /* Password hợp lệ và biên */
    check("validate_password: hop le thuong (Pass1234!)", auth_validate_password("Pass1234!") == 1);
    check("validate_password: bien duoi 4 ky tu (abcd)", auth_validate_password("abcd") == 1);
    check("validate_password: bien tren 32 ky tu", auth_validate_password(max_pass) == 1);

    /* Password không hợp lệ */
    check("validate_password: NULL -> 0", auth_validate_password(NULL) == 0);
    check("validate_password: rong -> 0", auth_validate_password("") == 0);
    check("validate_password: qua ngan 3 ky tu -> 0", auth_validate_password("abc") == 0);
    check("validate_password: qua dai 33 ky tu -> 0", auth_validate_password(over_pass) == 0);
    check("validate_password: chua dau cach -> 0", auth_validate_password("ab cd") == 0);
    check("validate_password: chua '|' -> 0", auth_validate_password("ab|cd") == 0);
    check("validate_password: chua tab -> 0", auth_validate_password("ab\tcd") == 0);
    check("validate_password: chua newline -> 0", auth_validate_password("ab\ncd") == 0);
    check("validate_password: chua ky tu dieu khien 0x01 -> 0", auth_validate_password("ab\x01" "cd") == 0);
    check("validate_password: chua byte ngoai ASCII -> 0", auth_validate_password("\xc3\xa1" "bcd") == 0);
}

/* 2. Kiểm thử auth_set_users_file, auth_find_user, auth_add_user và parse dòng hỏng/CRLF */
static void test_storage(void) {
    User u;
    int id = 0;

    /* Kiểm tra đặt đường dẫn mặc định khi NULL hoặc rỗng, sau đó chuyển sang file test */
    auth_set_users_file(NULL);
    auth_set_users_file("");
    auth_set_users_file(TEST_USERS_FILE);
    remove(TEST_USERS_FILE);

    /* File chưa tồn tại và tham số NULL */
    check("auth_find_user(NULL) -> 0", auth_find_user(NULL, &u) == 0);
    check("auth_find_user khi file chua ton tai -> 0", auth_find_user("alice", &u) == 0);
    check("auth_add_user(NULL, pass) -> -1", auth_add_user(NULL, "Pass123", &id) == -1);
    check("auth_add_user(user, NULL) -> -1", auth_add_user("alice", NULL, &id) == -1);

    /* Thêm 2 user liên tiếp -> id 1, 2; thêm user thứ 3 với new_id = NULL */
    check("auth_add_user #1 thanh cong, id=1",
          auth_add_user("alice", "Pass1!", &id) == 0 && id == 1);
    check("auth_add_user #2 thanh cong, id=2",
          auth_add_user("Bob_2", "Secret2@", &id) == 0 && id == 2);
    check("auth_add_user #3 voi new_id=NULL thanh cong",
          auth_add_user("charlie", "Pass3#", NULL) == 0);

    /* Tìm đúng user, out = NULL và phân biệt hoa/thường */
    memset(&u, 0, sizeof(u));
    check("auth_find_user tim thay alice dung id/user/pass",
          auth_find_user("alice", &u) == 1 &&
          u.user_id == 1 &&
          strcmp(u.username, "alice") == 0 &&
          strcmp(u.password, "Pass1!") == 0);
    check("auth_find_user voi out=NULL van tra 1",
          auth_find_user("Bob_2", NULL) == 1);
    check("auth_find_user phan biet hoa/thuong (Alice != alice)",
          auth_find_user("Alice", &u) == 0);
    check("auth_find_user phan biet hoa/thuong (bob_2 != Bob_2)",
          auth_find_user("bob_2", &u) == 0);
    check("auth_find_user khong ton tai -> 0",
          auth_find_user("nobody", &u) == 0);

    /* File chứa nhiều loại dòng hỏng, tràn strtol/INT_MAX và dòng hợp lệ kết thúc CRLF */
    FILE *fp = fopen(TEST_USERS_FILE, "w");
    check("Tao file test co dong hong va CRLF", fp != NULL);
    if (fp != NULL) {
        fprintf(fp, "\n");
        fprintf(fp, "\r\n");
        fprintf(fp, "rac\n");
        fprintf(fp, "|emptyid|Pass123\n");
        fprintf(fp, "5|thieutruong\n");
        fprintf(fp, "6|du|truong|nua\n");
        fprintf(fp, "0|zeroid|Pass123\n");
        fprintf(fp, "-7|negid|Pass123\n");
        fprintf(fp, "12abc|badid|Pass123\n");
        fprintf(fp, "9999999999999999999999999999|overflow|Pass123\n");
        fprintf(fp, "2147483648|overint|Pass123\n");
        fprintf(fp, "7||EmptyUserPass\n");
        fprintf(fp, "8|ten_nguoi_dung_dai_hon_20_ky_tu|Pass123\n");
        fprintf(fp, "9|empty_pass|\n");
        fprintf(fp, "10|long_pass|mat_khau_dai_hon_ba_muoi_hai_ky_tu_123456\n");
        fprintf(fp, "10|crlf_user|CrlfPass!\r\n");
        fclose(fp);
    }

    check("Bo qua dong hong: rac/overflow/overint/badid",
          auth_find_user("overflow", &u) == 0 &&
          auth_find_user("overint", &u) == 0 &&
          auth_find_user("badid", &u) == 0 &&
          auth_find_user("zeroid", &u) == 0 &&
          auth_find_user("empty_pass", &u) == 0);

    memset(&u, 0, sizeof(u));
    check("Doc dung dong CRLF (id=10, bo \\r\\n o cuoi password)",
          auth_find_user("crlf_user", &u) == 1 &&
          u.user_id == 10 &&
          strcmp(u.username, "crlf_user") == 0 &&
          strcmp(u.password, "CrlfPass!") == 0);

    check("auth_add_user tinh max_id bo qua dong hong -> id=11",
          auth_add_user("after_crlf", "Next1234", &id) == 0 && id == 11);

    /* Đường dẫn không mở được: thư mục không tồn tại (ENOENT khi mở đọc, NULL khi mở ghi) */
    auth_set_users_file("no_such_dir_auth_test/users.txt");
    check("auth_find_user thu muc khong ton tai (ENOENT) -> 0",
          auth_find_user("alice", &u) == 0);
    check("auth_add_user thu muc khong ton tai -> -1",
          auth_add_user("alice", "Pass123", &id) == -1);

    /* Đường dẫn gây ENOTDIR (khác ENOENT) vì test_users.txt đang là file thường */
    auth_set_users_file(TEST_USERS_FILE "/sub");
    check("auth_find_user loi file khac ENOENT (ENOTDIR) -> -1",
          auth_find_user("alice", &u) == -1);
    check("auth_add_user loi mo doc khac ENOENT (ENOTDIR) -> -1",
          auth_add_user("alice", "Pass123", &id) == -1);

    /* Khôi phục file test sạch cho các phần kiểm thử tiếp theo */
    auth_set_users_file(TEST_USERS_FILE);
    remove(TEST_USERS_FILE);
}

/* 3. Kiểm thử auth_register_core và auth_login_core */
static void test_register_login_core(void) {
    int new_id = 0;
    User out;

    auth_set_users_file(TEST_USERS_FILE);
    remove(TEST_USERS_FILE);

    /* auth_register_core: thành công, trùng, khác hoa/thường */
    check("register_core: dang ky hop le (alice) -> RC_OK, id=1",
          auth_register_core("alice|Pass1234", &new_id) == RC_OK && new_id == 1);
    check("register_core: trung username (alice) -> RC_USERNAME_EXISTS",
          auth_register_core("alice|Other999", &new_id) == RC_USERNAME_EXISTS);
    check("register_core: khac hoa/thuong (Alice) van tao duoc -> RC_OK, id=2",
          auth_register_core("Alice|Pass5678", &new_id) == RC_OK && new_id == 2);
    check("register_core: new_id=NULL van thanh cong -> RC_OK",
          auth_register_core("bob_99|Pass9999", NULL) == RC_OK);

    /* auth_register_core: payload sai định dạng (split_credentials) */
    check("register_core: NULL -> RC_INVALID_FORMAT",
          auth_register_core(NULL, &new_id) == RC_INVALID_FORMAT);
    check("register_core: rong -> RC_INVALID_FORMAT",
          auth_register_core("", &new_id) == RC_INVALID_FORMAT);
    check("register_core: thieu '|' (\"a\") -> RC_INVALID_FORMAT",
          auth_register_core("a", &new_id) == RC_INVALID_FORMAT);
    check("register_core: rong password (\"a|\") -> RC_INVALID_FORMAT",
          auth_register_core("a|", &new_id) == RC_INVALID_FORMAT);
    check("register_core: rong username (\"|p\") -> RC_INVALID_FORMAT",
          auth_register_core("|p", &new_id) == RC_INVALID_FORMAT);
    check("register_core: nhieu hon 1 '|' (\"a|b|c\") -> RC_INVALID_FORMAT",
          auth_register_core("a|b|c", &new_id) == RC_INVALID_FORMAT);
    check("register_core: username vuot buffer (>20) -> RC_INVALID_FORMAT",
          auth_register_core("abcdefghijklmnopqrstu|Pass1234", &new_id) == RC_INVALID_FORMAT);
    check("register_core: password vuot buffer (>32) -> RC_INVALID_FORMAT",
          auth_register_core("validu|123456789012345678901234567890123", &new_id) == RC_INVALID_FORMAT);

    /* auth_register_core: tách được nhưng username/password không hợp lệ */
    check("register_core: username qua ngan (\"ab|Pass1234\") -> RC_INVALID_FORMAT",
          auth_register_core("ab|Pass1234", &new_id) == RC_INVALID_FORMAT);
    check("register_core: username ky tu cam (\"ab-cd|Pass1234\") -> RC_INVALID_FORMAT",
          auth_register_core("ab-cd|Pass1234", &new_id) == RC_INVALID_FORMAT);
    check("register_core: password qua ngan (\"validu|123\") -> RC_INVALID_FORMAT",
          auth_register_core("validu|123", &new_id) == RC_INVALID_FORMAT);
    check("register_core: password chua dau cach -> RC_INVALID_FORMAT",
          auth_register_core("validu|ab cd", &new_id) == RC_INVALID_FORMAT);

    /* auth_login_core: đúng, khác hoa/thường, out=NULL, sai mật khẩu, không tồn tại */
    memset(&out, 0, sizeof(out));
    check("login_core: dang nhap dung (alice) -> RC_OK, dung thong tin",
          auth_login_core("alice|Pass1234", &out) == RC_OK &&
          out.user_id == 1 &&
          strcmp(out.username, "alice") == 0 &&
          strcmp(out.password, "Pass1234") == 0);
    memset(&out, 0, sizeof(out));
    check("login_core: dang nhap dung (Alice) -> RC_OK, id=2",
          auth_login_core("Alice|Pass5678", &out) == RC_OK && out.user_id == 2);
    check("login_core: out=NULL van tra RC_OK",
          auth_login_core("bob_99|Pass9999", NULL) == RC_OK);
    check("login_core: sai mat khau -> RC_WRONG_CREDENTIALS",
          auth_login_core("alice|WrongPass", &out) == RC_WRONG_CREDENTIALS);
    check("login_core: user khong ton tai -> RC_WRONG_CREDENTIALS",
          auth_login_core("no_such_user|Pass1234", &out) == RC_WRONG_CREDENTIALS);
    check("login_core: sai hoa/thuong (ALICE) -> RC_WRONG_CREDENTIALS",
          auth_login_core("ALICE|Pass1234", &out) == RC_WRONG_CREDENTIALS);

    /* auth_login_core: payload sai định dạng */
    check("login_core: NULL -> RC_INVALID_FORMAT",
          auth_login_core(NULL, &out) == RC_INVALID_FORMAT);
    check("login_core: thieu '|' -> RC_INVALID_FORMAT",
          auth_login_core("alice", &out) == RC_INVALID_FORMAT);
    check("login_core: rong password -> RC_INVALID_FORMAT",
          auth_login_core("alice|", &out) == RC_INVALID_FORMAT);
    check("login_core: rong username -> RC_INVALID_FORMAT",
          auth_login_core("|Pass1234", &out) == RC_INVALID_FORMAT);
    check("login_core: nhieu '|' -> RC_INVALID_FORMAT",
          auth_login_core("alice|Pass|1234", &out) == RC_INVALID_FORMAT);

    /* Lỗi file -> RC_UNKNOWN_ERROR cho cả auth_register_core và auth_login_core */
    auth_set_users_file("no_such_dir_auth_test/users.txt");
    check("register_core: loi ghi file (thu muc khong ton tai) -> RC_UNKNOWN_ERROR",
          auth_register_core("newuser|Pass1234", &new_id) == RC_UNKNOWN_ERROR);

    /* TEST_USERS_FILE đang là file thường nên đường dẫn con gây ENOTDIR (!= ENOENT) */
    auth_set_users_file(TEST_USERS_FILE "/sub");
    check("register_core: loi doc file (ENOTDIR) -> RC_UNKNOWN_ERROR",
          auth_register_core("newuser|Pass1234", &new_id) == RC_UNKNOWN_ERROR);
    check("login_core: loi doc file (ENOTDIR) -> RC_UNKNOWN_ERROR",
          auth_login_core("alice|Pass1234", &out) == RC_UNKNOWN_ERROR);

    auth_set_users_file(TEST_USERS_FILE);
    remove(TEST_USERS_FILE);
}

/* 4. Kiểm thử handle_register, handle_login, handle_logout qua TCP loopback 127.0.0.1 */
static void test_handlers_over_loopback(void) {
    int s1 = -1, c1 = -1;
    int s2 = -1, c2 = -1;

    remove(TEST_USERS_FILE);
    auth_set_users_file(TEST_USERS_FILE);
    session_init_all();
    team_init_all();

    check("Thiet lap 2 cap socket TCP loopback 127.0.0.1",
          create_loopback_pair(&s1, &c1) == 0 &&
          create_loopback_pair(&s2, &c2) == 0);
    if (s1 < 0 || c1 < 0 || s2 < 0 || c2 < 0) {
        if (s1 >= 0) close(s1);
        if (c1 >= 0) close(c1);
        if (s2 >= 0) close(s2);
        if (c2 >= 0) close(c2);
        return;
    }

    /* 4.1. Gọi handler với fd không hợp lệ hoặc chưa session_open -> không crash, không gửi gói */
    send_register(-1, "badfd|Pass1234");
    send_register(MAX_CLIENTS, "badfd|Pass1234");
    send_register(s1, "unopened|Pass1234");
    send_login(-1, "alpha|Demo1234");
    send_login(MAX_CLIENTS, "alpha|Demo1234");
    send_login(s1, "alpha|Demo1234");
    handle_logout(-1);
    handle_logout(MAX_CLIENTS);
    check("fd khong hop le (-1, MAX_CLIENTS, chua session_open) khong crash va khong gui goi",
          has_pending_data(c1, 50) == 0);

    session_open(s1);
    session_open(s2);

    /* 4.2. handle_register: thành công (100), trùng (201), sai định dạng (200), lỗi file (999) */
    send_register(s1, "alpha|Demo1234");
    check("handle_register: tai khoan moi (alpha) -> CMD_OK 100 OK|1",
          got_reply(c1, CMD_OK, "100 OK|1"));
    send_register(s1, "alpha|Demo1234");
    check("handle_register: trung username -> CMD_ERROR 201",
          got_reply(c1, CMD_ERROR, "201"));
    send_register(s1, "sai_dinh_dang");
    check("handle_register: sai dinh dang -> CMD_ERROR 200",
          got_reply(c1, CMD_ERROR, "200"));

    auth_set_users_file("no_such_dir_auth_test/users.txt");
    send_register(s1, "fileerr|Pass1234");
    check("handle_register: loi file -> CMD_ERROR 999",
          got_reply(c1, CMD_ERROR, "999"));
    auth_set_users_file(TEST_USERS_FILE);

    send_register(s2, "bravo|Demo5678");
    check("handle_register: tai khoan thu 2 (bravo) -> CMD_OK 100 OK|2",
          got_reply(c2, CMD_OK, "100 OK|2"));

    /* 4.3. handle_logout khi chưa đăng nhập -> 204 */
    handle_logout(s1);
    check("handle_logout: chua dang nhap -> CMD_ERROR 204",
          got_reply(c1, CMD_ERROR, "204"));

    /* 4.4. handle_login: sai mật khẩu (202), không tồn tại (202), sai định dạng (200), lỗi file (999) */
    send_login(s1, "alpha|saimatkhau");
    check("handle_login: sai mat khau -> CMD_ERROR 202",
          got_reply(c1, CMD_ERROR, "202"));
    send_login(s1, "khongtontai|Demo1234");
    check("handle_login: user khong ton tai -> CMD_ERROR 202",
          got_reply(c1, CMD_ERROR, "202"));
    send_login(s1, "alpha");
    check("handle_login: sai dinh dang -> CMD_ERROR 200",
          got_reply(c1, CMD_ERROR, "200"));

    auth_set_users_file(TEST_USERS_FILE "/sub");
    send_login(s1, "alpha|Demo1234");
    check("handle_login: loi doc file (ENOTDIR) -> CMD_ERROR 999",
          got_reply(c1, CMD_ERROR, "999"));
    auth_set_users_file(TEST_USERS_FILE);

    check("handle_login that bai giu nguyen trang thai CONNECTED",
          session_get_state(s1) == STATE_CONNECTED && sessions[s1].is_logged_in == 0);

    /* 4.5. handle_login thành công -> cập nhật đầy đủ session (is_logged_in, user_id, username) */
    send_login(s1, "alpha|Demo1234");
    check("handle_login: dung -> CMD_OK 100 OK|1",
          got_reply(c1, CMD_OK, "100 OK|1"));
    check("handle_login: cap nhat session (is_logged_in=1, user_id=1, username=alpha, LOBBY)",
          sessions[s1].is_logged_in == 1 &&
          sessions[s1].user_id == 1 &&
          strcmp(sessions[s1].username, "alpha") == 0 &&
          session_get_state(s1) == STATE_LOBBY);

    /*
     * Gọi trực tiếp handle_register() khi fd đã đăng nhập:
     * Lưu ý thiết kế: việc chặn CMD_REGISTER khi đã đăng nhập nằm ở check_auth() (session_manager.c);
     * bản thân handle_register() chỉ kiểm tra session_is_valid_fd(), tạo tài khoản mới và giữ nguyên phiên hiện tại.
     */
    send_register(s1, "charlie|Pass9999");
    check("handle_register khi da dang nhap: tao tai khoan moi (100 OK|3) va giu nguyen phien alpha",
          got_reply(c1, CMD_OK, "100 OK|3") &&
          sessions[s1].is_logged_in == 1 &&
          strcmp(sessions[s1].username, "alpha") == 0);

    /* 4.6. Đăng nhập lần hai trên cùng kết nối (207) và cùng tài khoản trên kết nối khác (203) */
    send_login(s1, "alpha|Demo1234");
    check("handle_login: dang nhap lan 2 tren cung socket -> CMD_ERROR 207",
          got_reply(c1, CMD_ERROR, "207"));

    send_login(s2, "alpha|Demo1234");
    check("handle_login: cung tai khoan tren socket khac -> CMD_ERROR 203",
          got_reply(c2, CMD_ERROR, "203"));
    check("handle_login: socket bi tu choi van o CONNECTED, phien s1 khong doi",
          session_get_state(s2) == STATE_CONNECTED &&
          session_find_by_username("alpha") == s1);

    /* 4.7. handle_logout khi đội đang trong trận -> bị chặn 207 */
    int tid1 = team_create(s1, "SquadOne");
    int slot1 = team_find_by_id(tid1);
    check("Tao doi SquadOne cho alpha truoc khi test logout", tid1 > 0 && slot1 >= 0);
    if (slot1 >= 0) {
        teams[slot1].is_in_match = 1;
        handle_logout(s1);
        check("handle_logout: dang trong tran (is_in_match=1) -> CMD_ERROR 207 va giu phien",
              got_reply(c1, CMD_ERROR, "207") && sessions[s1].is_logged_in == 1);
        teams[slot1].is_in_match = 0;
    }

    /* 4.8. handle_logout khi là thành viên duy nhất của đội -> giải tán đội và xóa phiên */
    handle_logout(s1);
    check("handle_logout: thanh cong khi dang o doi 1 nguoi -> CMD_OK 100 OK",
          got_reply(c1, CMD_OK, "100 OK"));
    check("handle_logout: xoa sach phien (CONNECTED) va giai tan doi rong",
          session_get_state(s1) == STATE_CONNECTED &&
          sessions[s1].is_logged_in == 0 &&
          sessions[s1].user_id == 0 &&
          sessions[s1].username[0] == '\0' &&
          sessions[s1].team_id == -1 &&
          team_find_by_id(tid1) == -1);

    /* 4.9. Sau khi s1 đăng xuất, s2 đăng nhập lại được cùng tài khoản alpha */
    send_login(s2, "alpha|Demo1234");
    check("handle_login: dang nhap duoc o socket khac sau khi s1 dang xuat",
          got_reply(c2, CMD_OK, "100 OK|1"));

    /* 4.10. Mất kết nối (session_reset) cũng giải phóng tài khoản để s1 đăng nhập lại */
    session_reset(s2);
    session_open(s2);
    send_login(s1, "alpha|Demo1234");
    check("handle_login: dang nhap lai duoc sau khi phien cu session_reset",
          got_reply(c1, CMD_OK, "100 OK|1"));

    /* 4.11. handle_logout của đội trưởng khi đội còn thành viên khác -> chuyển quyền đội trưởng */
    send_login(s2, "bravo|Demo5678");
    check("handle_login: bravo dang nhap o s2 -> CMD_OK 100 OK|2",
          got_reply(c2, CMD_OK, "100 OK|2"));
    int tid2 = team_create(s1, "SquadTwo");
    int added = (tid2 > 0) ? team_add_member(tid2, s2) : -1;
    check("Tao doi SquadTwo (alpha truong, bravo thanh vien)", tid2 > 0 && added == 0);

    handle_logout(s1);
    check("handle_logout: doi truong alpha dang xuat -> CMD_OK 100 OK",
          got_reply(c1, CMD_OK, "100 OK"));
    check("handle_logout: bravo nhan MEMBER_LEFT va LEADER_CHANGED, tro thanh doi truong",
          got_reply(c2, CMD_NOTIFY, "MEMBER_LEFT|") &&
          got_reply(c2, CMD_NOTIFY, "LEADER_CHANGED|") &&
          team_is_leader(tid2, s2) == 1);

    /* 4.12. bravo đăng xuất nốt -> giải tán SquadTwo và về CONNECTED */
    handle_logout(s2);
    check("handle_logout: thanh vien cuoi bravo dang xuat -> 100 OK va giai tan doi",
          got_reply(c2, CMD_OK, "100 OK") &&
          session_get_state(s2) == STATE_CONNECTED &&
          team_find_by_id(tid2) == -1);

    close(s1);
    close(c1);
    close(s2);
    close(c2);
    remove(TEST_USERS_FILE);
}

int main(void) {
    printf("============================================================\n");
    printf("   KIEM THU MODULE AUTH (TEST AUTH)\n");
    printf("============================================================\n");

    test_validation();
    test_storage();
    test_register_login_core();
    test_handlers_over_loopback();

    printf("------------------------------------------------------------\n");
    printf("Tong ket test_auth: %d PASS, %d FAIL\n", pass_count, fail_count);
    return fail_count == 0 ? 0 : 1;
}
