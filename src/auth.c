#include "auth.h"
#include "protocol.h"
#include "session.h"
#include "team.h"
#include "logger.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

static char users_file_path[1024] = USERS_FILE;

void auth_set_users_file(const char *path) {
    if (path != NULL && *path != '\0') {
        snprintf(users_file_path, sizeof(users_file_path), "%s", path);
    }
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
    if (username == NULL || out == NULL) {
        return 0;
    }
    FILE *file = fopen(users_file_path, "r");
    if (file == NULL) {
        return -1;
    }
    char line[USERNAME_MAX + PASSWORD_MAX + 32];
    while (fgets(line, sizeof(line), file) != NULL) {
        line[strcspn(line, "\r\n")] = '\0';
        int id;
        char name[USERNAME_MAX + 1];
        char password[PASSWORD_MAX + 1];
        if (sscanf(line, "%d|%20[^|]|%32s", &id, name, password) == 3 &&
            strcmp(name, username) == 0) {
            out->user_id = id;
            snprintf(out->username, sizeof(out->username), "%s", name);
            snprintf(out->password, sizeof(out->password), "%s", password);
            fclose(file);
            return 1;
        }
    }
    fclose(file);
    return 0;
}

int auth_add_user(const char *username, const char *password, int *new_id) {
    if (!auth_validate_username(username) || !auth_validate_password(password)) {
        return -1;
    }

    FILE *file = fopen(users_file_path, "r");
    int max_id = 0;
    if (file != NULL) {
        char line[USERNAME_MAX + PASSWORD_MAX + 32];
        while (fgets(line, sizeof(line), file) != NULL) {
            int id;
            char name[USERNAME_MAX + 1];
            char pass[PASSWORD_MAX + 1];
            if (sscanf(line, "%d|%20[^|]|%32[^|\r\n]", &id, name, pass) >= 1 &&
                id > max_id) {
                max_id = id;
            }
            if (sscanf(line, "%d|%20[^|]|%32[^|\r\n]", &id, name, pass) == 3 &&
                strcmp(name, username) == 0) {
                fclose(file);
                return -1;
            }
        }
        fclose(file);
    }

    file = fopen(users_file_path, "a");
    if (file == NULL) {
        return -1;
    }
    int id = max_id + 1;
    if (fprintf(file, "%d|%s|%s\n", id, username, password) < 0) {
        fclose(file);
        return -1;
    }
    fclose(file);
    if (new_id != NULL) {
        *new_id = id;
    }
    return 0;
}

int auth_register_core(const char *payload, int *new_id) {
    char username[USERNAME_MAX + 1];
    char password[PASSWORD_MAX + 1];
    if (!split_credentials(payload, username, sizeof(username),
                            password, sizeof(password))) {
        return RC_INVALID_FORMAT;
    }
    if (!auth_validate_username(username) || !auth_validate_password(password)) {
        return RC_INVALID_FORMAT;
    }
    User existing;
    int found = auth_find_user(username, &existing);
    if (found < 0) {
        return RC_UNKNOWN_ERROR;
    }
    if (found > 0) {
        return RC_USERNAME_EXISTS;
    }
    if (auth_add_user(username, password, new_id) != 0) {
        return RC_UNKNOWN_ERROR;
    }
    return RC_OK;
}

int auth_login_core(const char *payload, User *out) {
    char username[USERNAME_MAX + 1];
    char password[PASSWORD_MAX + 1];
    if (!split_credentials(payload, username, sizeof(username),
                            password, sizeof(password))) {
        return RC_INVALID_FORMAT;
    }
    User found;
    int result = auth_find_user(username, &found);
    if (result < 0) {
        return RC_UNKNOWN_ERROR;
    }
    if (result == 0 || strcmp(found.password, password) != 0) {
        return RC_WRONG_CREDENTIALS;
    }
    if (out != NULL) {
        *out = found;
    }
    return RC_OK;
}

void handle_register(int fd, char *payload) {
    int new_id = 0;
    int rc = auth_register_core(payload, &new_id);
    Packet pkt;
    if (rc == RC_OK) {
        char response[MAX_LEN + 1];
        snprintf(response, sizeof(response), "100 OK|%d", new_id);
        packet_set(&pkt, CMD_OK, response);
    } else {
        packet_set(&pkt, CMD_ERROR, rc == RC_USERNAME_EXISTS
                       ? "201 USERNAME EXISTS"
                       : rc == RC_INVALID_FORMAT
                       ? "200 INVALID FORMAT"
                       : "999 UNKNOWN ERROR");
    }
    send_packet(fd, &pkt);
}

void handle_login(int fd, char *payload) {
    User user;
    int rc = auth_login_core(payload, &user);
    Packet pkt;
    if (rc == RC_OK) {
        sessions[fd].is_logged_in = 1;
        sessions[fd].user_id = user.user_id;
        snprintf(sessions[fd].username, sizeof(sessions[fd].username),
                 "%s", user.username);
        char response[MAX_LEN + 1];
        snprintf(response, sizeof(response), "100 OK|%d", user.user_id);
        packet_set(&pkt, CMD_OK, response);
    } else {
        packet_set(&pkt, CMD_ERROR, rc == RC_WRONG_CREDENTIALS
                       ? "202 WRONG CREDENTIALS"
                       : rc == RC_INVALID_FORMAT
                       ? "200 INVALID FORMAT"
                       : "999 UNKNOWN ERROR");
    }
    send_packet(fd, &pkt);
}

void handle_logout(int fd) {
    if (!session_is_logged_in(fd)) {
        Packet pkt;
        packet_set(&pkt, CMD_ERROR, "204 NOT LOGGED IN");
        send_packet(fd, &pkt);
        return;
    }
    int team_slot = team_find_by_member_fd(fd);
    if (team_slot >= 0) {
        if (teams[team_slot].leader_fd == fd) {
            team_delete(teams[team_slot].team_id);
        } else {
            team_remove_member(teams[team_slot].team_id, fd);
        }
    }
    session_reset(fd);
    session_open(fd);
    Packet pkt;
    packet_set(&pkt, CMD_OK, "100 OK");
    send_packet(fd, &pkt);
}
