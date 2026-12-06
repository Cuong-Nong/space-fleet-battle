#include "auth.h"
#include "protocol.h"

void auth_set_users_file(const char *path) {
    (void)path;
}

int auth_validate_username(const char *s) {
    (void)s;
    return 0;
}

int auth_validate_password(const char *s) {
    (void)s;
    return 0;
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
