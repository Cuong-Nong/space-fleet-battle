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

int main(void) {
    printf("============================================================\n");
    printf("   KIEM THU MODULE AUTH (TEST AUTH)\n");
    printf("============================================================\n");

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
