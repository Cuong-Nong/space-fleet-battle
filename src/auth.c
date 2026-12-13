#include "auth.h"
#include "protocol.h"

#include <ctype.h>
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Đường dẫn file lưu tài khoản (có thể đổi bằng auth_set_users_file khi test) */
static char g_users_file[256] = USERS_FILE;

void auth_set_users_file(const char *path) {
    if (path == NULL || path[0] == '\0') {
        snprintf(g_users_file, sizeof(g_users_file), "%s", USERS_FILE);
        return;
    }
    snprintf(g_users_file, sizeof(g_users_file), "%s", path);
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

/* Bỏ ký tự xuống dòng '\n' và '\r' ở cuối chuỗi đọc từ fgets */
static void strip_newline(char *s) {
    if (s == NULL) {
        return;
    }
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r')) {
        s[len - 1] = '\0';
        len--;
    }
}

/*
 * Tách một dòng "id|username|password" trong users.txt thành struct User.
 * Trả 1 nếu dòng đúng định dạng và vừa bộ đệm; trả 0 nếu dòng hỏng/rỗng.
 */
static int parse_user_line(const char *line, User *out) {
    if (line == NULL || line[0] == '\0') {
        return 0;
    }

    const char *sep1 = strchr(line, '|');
    if (sep1 == NULL || sep1 == line) {
        return 0;
    }

    const char *sep2 = strchr(sep1 + 1, '|');
    if (sep2 == NULL) {
        return 0;
    }

    /* Dòng đúng chỉ có đúng 2 dấu '|' */
    if (strchr(sep2 + 1, '|') != NULL) {
        return 0;
    }

    /* Kiểm tra và chuyển phần id thành số nguyên dương */
    char *endptr = NULL;
    long parsed_id = strtol(line, &endptr, 10);
    if (endptr != sep1 || parsed_id <= 0) {
        return 0;
    }

    size_t user_len = (size_t)(sep2 - (sep1 + 1));
    const char *pass_start = sep2 + 1;
    size_t pass_len = strlen(pass_start);

    if (user_len == 0 || user_len > USERNAME_MAX ||
        pass_len == 0 || pass_len > PASSWORD_MAX) {
        return 0;
    }

    if (out != NULL) {
        out->user_id = (int)parsed_id;
        memcpy(out->username, sep1 + 1, user_len);
        out->username[user_len] = '\0';
        memcpy(out->password, pass_start, pass_len);
        out->password[pass_len] = '\0';
    }
    return 1;
}

int auth_find_user(const char *username, User *out) {
    if (username == NULL) {
        return 0;
    }

    FILE *fp = fopen(g_users_file, "r");
    if (fp == NULL) {
        /* File chưa tồn tại thì coi như chưa có user nào */
        if (errno == ENOENT) {
            return 0;
        }
        return -1;
    }

    char line[128];
    User current;
    while (fgets(line, sizeof(line), fp) != NULL) {
        strip_newline(line);
        if (!parse_user_line(line, &current)) {
            continue;
        }
        /* So sánh phân biệt hoa thường */
        if (strcmp(current.username, username) == 0) {
            if (out != NULL) {
                *out = current;
            }
            fclose(fp);
            return 1;
        }
    }

    fclose(fp);
    return 0;
}

int auth_add_user(const char *username, const char *password, int *new_id) {
    if (username == NULL || password == NULL) {
        return -1;
    }

    /* Tìm user_id lớn nhất hiện có trong file (nếu file chưa có/rỗng thì là 0) */
    int max_id = 0;
    FILE *rfp = fopen(g_users_file, "r");
    if (rfp != NULL) {
        char line[128];
        User current;
        while (fgets(line, sizeof(line), rfp) != NULL) {
            strip_newline(line);
            if (parse_user_line(line, &current) && current.user_id > max_id) {
                max_id = current.user_id;
            }
        }
        fclose(rfp);
    } else if (errno != ENOENT) {
        return -1;
    }

    int next_id = max_id + 1;

    /* Ghi nối vào cuối file; không kiểm tra trùng ở đây (việc của auth_register_core) */
    FILE *afp = fopen(g_users_file, "a");
    if (afp == NULL) {
        return -1;
    }

    if (fprintf(afp, "%d|%s|%s\n", next_id, username, password) < 0) {
        fclose(afp);
        return -1;
    }
    if (fflush(afp) != 0) {
        fclose(afp);
        return -1;
    }
    if (fclose(afp) != 0) {
        return -1;
    }

    if (new_id != NULL) {
        *new_id = next_id;
    }
    return 0;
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
