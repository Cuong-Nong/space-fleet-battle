#include "auth.h"
#include "protocol.h"

#include <ctype.h>
#include <stddef.h>
#include <string.h>

void auth_set_users_file(const char *path) {
    (void)path;
}

int auth_validate_username(const char *s) {
    if (s == NULL) {
        return 0;
    }

    size_t len = strlen(s);
    if (len < USERNAME_MIN || len > USERNAME_MAX) {
        return 0;
    }

    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        /* Chỉ cho phép chữ cái, chữ số ASCII và dấu gạch dưới '_' */
        if (c >= 128 || (!isalnum(c) && c != '_')) {
            return 0;
        }
    }
    return 1;
}

int auth_validate_password(const char *s) {
    if (s == NULL) {
        return 0;
    }

    size_t len = strlen(s);
    if (len < PASSWORD_MIN || len > PASSWORD_MAX) {
        return 0;
    }

    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        /* Ký tự in được, không chứa dấu cách và không chứa '|' (dấu phân tách trường) */
        if (!isprint(c) || c == ' ' || c == '|') {
            return 0;
        }
    }
    return 1;
}

/*
 * Tách payload dạng "username|password" thành 2 chuỗi mà không làm hỏng payload gốc.
 * Trả 1 nếu có đúng một dấu '|', cả hai phần không rỗng và vừa bộ đệm; ngược lại trả 0.
 */
static int split_credentials(const char *payload,
                             char *user, size_t user_size,
                             char *pass, size_t pass_size) {
    if (payload == NULL || user == NULL || pass == NULL ||
        user_size == 0 || pass_size == 0) {
        return 0;
    }

    const char *sep = strchr(payload, '|');
    if (sep == NULL) {
        return 0;
    }

    /* Không chấp nhận nhiều hơn một dấu '|' */
    if (strchr(sep + 1, '|') != NULL) {
        return 0;
    }

    size_t user_len = (size_t)(sep - payload);
    const char *pass_start = sep + 1;
    size_t pass_len = strlen(pass_start);

    if (user_len == 0 || pass_len == 0) {
        return 0;
    }
    if (user_len >= user_size || pass_len >= pass_size) {
        return 0;
    }

    memcpy(user, payload, user_len);
    user[user_len] = '\0';

    memcpy(pass, pass_start, pass_len);
    pass[pass_len] = '\0';
    return 1;
}

int auth_find_user(const char *username, User *out) {
    (void)username;
    (void)out;
    return 0;
}

int auth_add_user(const char *username, const char *password, int *new_id) {
    (void)username;
    (void)password;
    (void)new_id;
    return -1;
}

int auth_register_core(const char *payload, int *new_id) {
    (void)split_credentials;
    (void)payload;
    (void)new_id;
    return RC_UNKNOWN_ERROR;
}

int auth_login_core(const char *payload, User *out) {
    (void)payload;
    (void)out;
    return RC_UNKNOWN_ERROR;
}

void handle_register(int fd, char *payload) {
    (void)fd;
    (void)payload;
}

void handle_login(int fd, char *payload) {
    (void)fd;
    (void)payload;
}

void handle_logout(int fd) {
    (void)fd;
}
