#include "auth.h"
#include "protocol.h"
#include "session.h"
#include "team.h"

#include <stdio.h>
#include <string.h>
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

/* Đọc một gói ở phía client: trả 1 nếu đúng loại lệnh và payload bắt đầu bằng prefix */
static int got_reply(int client_fd, int command_type, const char *prefix) {
    Packet pkt;
    return recv_packet(client_fd, &pkt) > 0 &&
           pkt.header.command_type == command_type &&
           strncmp(pkt.payload, prefix, strlen(prefix)) == 0;
}

/* Gọi handle_login với bản sao payload (handler nhận char * không const) */
static void login(int fd, const char *credentials) {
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

int main(void) {
    printf("============================================================\n");
    printf("   KIEM THU MODULE AUTH (TEST AUTH)\n");
    printf("============================================================\n");

    test_validation();
    test_storage();
    test_register_login_core();

    remove(TEST_USERS_FILE);
    auth_set_users_file(TEST_USERS_FILE);
    session_init_all();
    team_init_all();

    /* [ngoài bài giảng] socketpair() tạo sẵn cặp socket đã nối: [0] phía server, [1] phía client */
    int a[2], b[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, a) < 0 ||
        socketpair(AF_UNIX, SOCK_STREAM, 0, b) < 0) {
        perror("socketpair");
        return 1;
    }
    /* Thiếu phản hồi thì recv() báo lỗi sau 2 giây thay vì treo test */
    struct timeval timeout = {2, 0};
    setsockopt(a[1], SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(b[1], SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    session_open(a[0]);
    session_open(b[0]);

    /* 1. Đăng ký */
    char alpha[] = "alpha|Demo1234";
    handle_register(a[0], alpha);
    check("Dang ky tai khoan moi tra 100", got_reply(a[1], CMD_OK, "100 OK|1"));
    handle_register(a[0], alpha);
    check("Dang ky trung username tra 201", got_reply(a[1], CMD_ERROR, "201"));

    /* 2. Đăng nhập sai không làm đổi trạng thái */
    login(a[0], "alpha|saimatkhau");
    check("Sai mat khau tra 202", got_reply(a[1], CMD_ERROR, "202"));
    login(a[0], "alpha");
    check("Sai dinh dang tra 200", got_reply(a[1], CMD_ERROR, "200"));
    check("Dang nhap that bai van o CONNECTED",
          session_get_state(a[0]) == STATE_CONNECTED);

    /* 3. Đăng nhập đúng */
    login(a[0], "alpha|Demo1234");
    check("Dang nhap dung tra 100", got_reply(a[1], CMD_OK, "100 OK|1"));
    check("Dang nhap xong chuyen sang LOBBY",
          session_get_state(a[0]) == STATE_LOBBY);
    login(a[0], "alpha|Demo1234");
    check("Dang nhap lai tren cung socket tra 207",
          got_reply(a[1], CMD_ERROR, "207"));

    /* 4. Chống đăng nhập trùng từ socket khác */
    login(b[0], "alpha|Demo1234");
    check("Tai khoan dang online o socket khac tra 203",
          got_reply(b[1], CMD_ERROR, "203"));
    check("Socket bi tu choi van o CONNECTED",
          session_get_state(b[0]) == STATE_CONNECTED);
    check("Phien dang online khong bi anh huong",
          session_find_by_username("alpha") == a[0]);

    /* 5. Đăng xuất thì tài khoản được giải phóng */
    handle_logout(a[0]);
    check("Dang xuat tra 100", got_reply(a[1], CMD_OK, "100 OK"));
    check("Dang xuat xong ve CONNECTED",
          session_get_state(a[0]) == STATE_CONNECTED);
    login(b[0], "alpha|Demo1234");
    check("Dang nhap duoc o socket khac sau khi dang xuat",
          got_reply(b[1], CMD_OK, "100 OK|1"));

    /* 6. Mất kết nối (server gọi session_reset) cũng giải phóng tài khoản */
    session_reset(b[0]);
    login(a[0], "alpha|Demo1234");
    check("Dang nhap lai duoc sau khi phien cu mat ket noi",
          got_reply(a[1], CMD_OK, "100 OK|1"));

    for (int i = 0; i < 2; i++) {
        close(a[i]);
        close(b[i]);
    }
    remove(TEST_USERS_FILE);

    printf("------------------------------------------------------------\n");
    printf("Tong ket test_auth: %d PASS, %d FAIL\n", pass_count, fail_count);
    return fail_count == 0 ? 0 : 1;
}
