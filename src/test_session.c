#include "session.h"

#include <stdio.h>
#include <string.h>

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

int main(void) {
    printf("============================================================\n");
    printf("   KIEM THU MODULE SESSION (TEST SESSION)\n");
    printf("============================================================\n");

    /* 1. Sau session_init_all, moi o phai o trang thai trong */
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

    /* 2. Mo ket noi fd = 5 */
    check("session_open(5) tra ve 0", session_open(5) == 0);
    check("session_is_valid_fd(5) == 1 sau session_open(5)", session_is_valid_fd(5) == 1);
    check("session_is_logged_in(5) == 0 khi chua dang nhap", session_is_logged_in(5) == 0);

    /* 3. Gan tay trang thai da dang nhap cho fd = 5 */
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

    /* 5. Kiem tra fd ngoai khoang va tham so NULL */
    check("session_open(-1) == -1", session_open(-1) == -1);
    check("session_open(MAX_CLIENTS) == -1", session_open(MAX_CLIENTS) == -1);
    check("session_is_valid_fd(-1) == 0", session_is_valid_fd(-1) == 0);
    check("session_is_valid_fd(MAX_CLIENTS) == 0", session_is_valid_fd(MAX_CLIENTS) == 0);
    check("session_is_logged_in(-1) == 0", session_is_logged_in(-1) == 0);
    check("session_is_logged_in(MAX_CLIENTS) == 0", session_is_logged_in(MAX_CLIENTS) == 0);

    session_reset(-1);
    session_reset(MAX_CLIENTS);
    check("session_reset(-1) va session_reset(MAX_CLIENTS) khong crash", 1);
    check("session_find_by_username(NULL) == -1", session_find_by_username(NULL) == -1);

    printf("------------------------------------------------------------\n");
    printf("Tong ket test_session: %d PASS, %d FAIL\n", pass_count, fail_count);
    return (fail_count > 0) ? 1 : 0;
}
