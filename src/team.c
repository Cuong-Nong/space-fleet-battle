#include "team.h"
#include "session.h"
#include "logger.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Team teams[MAX_TEAMS];

typedef struct {
    int target_fd;
    int team_id;
    int active;
} PendingInvite;

static PendingInvite pending_invites[MAX_TEAMS * TEAM_MAX_MEMBERS];

static int valid_team_slot(int slot) {
    return slot >= 0 && slot < MAX_TEAMS;
}

static int parse_positive_int(const char *s) {
    char *end;
    long value;

    if (s == NULL || *s == '\0') {
        return -1;
    }
    value = strtol(s, &end, 10);
    if (*s == '\0' || *end != '\0' || value <= 0) {
        return -1;
    }
    return (int)value;
}

static void send_response(int fd, int command_type, const char *payload) {
    Packet pkt;
    packet_set(&pkt, command_type, payload);
    send_packet(fd, &pkt);
}

void team_init_all(void) {
    memset(teams, 0, sizeof(teams));
    for (int i = 0; i < MAX_TEAMS; i++) {
        teams[i].team_id = -1;
        teams[i].leader_fd = -1;
        teams[i].member_count = 0;
        teams[i].is_in_match = 0;
        teams[i].team_name[0] = '\0';
        for (int m = 0; m < TEAM_MAX_MEMBERS; m++) {
            teams[i].member_fds[m] = -1;
        }
    }
    memset(pending_invites, 0, sizeof(pending_invites));
    for (int i = 0; i < (int)(MAX_TEAMS * TEAM_MAX_MEMBERS); i++) {
        pending_invites[i].team_id = -1;
        pending_invites[i].target_fd = -1;
    }
}

int team_init(void) {
    team_init_all();
    return 0;
}

int team_get_slot_by_id(int team_id) {
    return team_find_by_id(team_id);
}

int team_get_count(void) {
    int count = 0;
    for (int i = 0; i < MAX_TEAMS; i++) {
        if (teams[i].team_id != -1) {
            count++;
        }
    }
    return count;
}

int team_find_by_id(int team_id) {
    for (int i = 0; i < MAX_TEAMS; i++) {
        if (teams[i].team_id == team_id) {
            return i;
        }
    }
    return -1;
}

int team_find_by_leader_fd(int leader_fd) {
    for (int i = 0; i < MAX_TEAMS; i++) {
        if (teams[i].team_id != -1 && teams[i].leader_fd == leader_fd) {
            return i;
        }
    }
    return -1;
}

int team_find_by_member_fd(int member_fd) {
    for (int i = 0; i < MAX_TEAMS; i++) {
        if (teams[i].team_id == -1) {
            continue;
        }
        for (int m = 0; m < teams[i].member_count; m++) {
            if (teams[i].member_fds[m] == member_fd) {
                return i;
            }
        }
    }
    return -1;
}

int team_is_leader(int team_id, int fd) {
    int slot = team_find_by_id(team_id);
    return valid_team_slot(slot) && teams[slot].leader_fd == fd;
}

int team_is_member(int team_id, int fd) {
    int slot = team_find_by_id(team_id);
    if (!valid_team_slot(slot)) {
        return 0;
    }
    for (int i = 0; i < teams[slot].member_count; i++) {
        if (teams[slot].member_fds[i] == fd) {
            return 1;
        }
    }
    return 0;
}

int team_add_member(int team_id, int fd) {
    int slot = team_find_by_id(team_id);
    if (!valid_team_slot(slot) || teams[slot].is_in_match ||
        teams[slot].member_count >= TEAM_MAX_MEMBERS ||
        team_find_by_member_fd(fd) != -1) {
        return -1;
    }
    teams[slot].member_fds[teams[slot].member_count++] = fd;
    if (session_is_valid_fd(fd)) {
        sessions[fd].team_id = team_id;
    }
    return 0;
}

int team_remove_member(int team_id, int fd) {
    int slot = team_find_by_id(team_id);
    if (!valid_team_slot(slot)) {
        return -1;
    }
    for (int i = 0; i < teams[slot].member_count; i++) {
        if (teams[slot].member_fds[i] == fd) {
            for (int j = i + 1; j < teams[slot].member_count; j++) {
                teams[slot].member_fds[j - 1] = teams[slot].member_fds[j];
            }
            teams[slot].member_count--;
            teams[slot].member_fds[teams[slot].member_count] = -1;
            if (session_is_valid_fd(fd)) {
                sessions[fd].team_id = -1;
            }
            return 0;
        }
    }
    return -1;
}

int team_create(int leader_fd, const char *team_name) {
    if (!session_is_logged_in(leader_fd) ||
        team_name == NULL || *team_name == '\0' ||
        strlen(team_name) > TEAM_NAME_MAX ||
        team_find_by_leader_fd(leader_fd) != -1 ||
        team_find_by_member_fd(leader_fd) != -1) {
        return -1;
    }
    int slot = -1;
    for (int i = 0; i < MAX_TEAMS; i++) {
        if (teams[i].team_id == -1) {
            slot = i;
            break;
        }
    }
    if (slot == -1) {
        return -2;
    }

    int team_id = 1;
    for (;;) {
        if (team_find_by_id(team_id) == -1) {
            break;
        }
        team_id++;
    }

    teams[slot].team_id = team_id;
    snprintf(teams[slot].team_name, sizeof(teams[slot].team_name), "%s", team_name);
    teams[slot].leader_fd = leader_fd;
    teams[slot].member_fds[0] = leader_fd;
    teams[slot].member_count = 1;
    teams[slot].is_in_match = 0;
    if (session_is_valid_fd(leader_fd)) {
        sessions[leader_fd].team_id = team_id;
    }
    LOG_INFO("Team #%d created by fd=%d", team_id, leader_fd);
    return team_id;
}

int create_team(int fd, const char *team_name) {
    return team_create(fd, team_name);
}

int team_delete(int team_id) {
    int slot = team_find_by_id(team_id);
    if (!valid_team_slot(slot) || teams[slot].is_in_match) {
        return -1;
    }
    for (int i = 0; i < teams[slot].member_count; i++) {
        int fd = teams[slot].member_fds[i];
        if (session_is_valid_fd(fd)) {
            sessions[fd].team_id = -1;
        }
    }
    teams[slot].team_id = -1;
    teams[slot].leader_fd = -1;
    teams[slot].member_count = 0;
    teams[slot].team_name[0] = '\0';
    teams[slot].is_in_match = 0;
    for (int i = 0; i < TEAM_MAX_MEMBERS; i++) {
        teams[slot].member_fds[i] = -1;
    }
    LOG_INFO("Team #%d deleted", team_id);
    return 0;
}

int delete_team(int team_id) {
    return team_delete(team_id);
}

void handle_create_team(int fd, char *payload) {
    if (!session_is_logged_in(fd)) {
        send_response(fd, CMD_ERROR, "204 NOT LOGGED IN");
        return;
    }
    if (payload == NULL || *payload == '\0') {
        send_response(fd, CMD_ERROR, "200 INVALID FORMAT");
        return;
    }
    int team_id = team_create(fd, payload);
    if (team_id > 0) {
        char response[MAX_LEN + 1];
        snprintf(response, sizeof(response), "100 OK|%d", team_id);
        send_response(fd, CMD_OK, response);
    } else if (team_id == -2) {
        send_response(fd, CMD_ERROR, "999 UNKNOWN ERROR");
    } else {
        send_response(fd, CMD_ERROR, "203 DENIED");
    }
}

void handle_delete_team(int fd, char *payload) {
    int team_id = parse_positive_int(payload);
    if (team_id < 0) {
        send_response(fd, CMD_ERROR, "200 INVALID FORMAT");
        return;
    }
    if (!team_is_leader(team_id, fd)) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    if (team_delete(team_id) == 0) {
        send_response(fd, CMD_OK, "100 OK");
    } else {
        send_response(fd, CMD_ERROR, "207 INVALID STATE");
    }
}

void handle_list_teams(int fd, char *payload) {
    (void)payload;
    char response[MAX_LEN + 1];
    size_t used = (size_t)snprintf(response, sizeof(response), "100 OK");
    for (int i = 0; i < MAX_TEAMS && used < sizeof(response); i++) {
        if (teams[i].team_id == -1) {
            continue;
        }
        int n = snprintf(response + used, sizeof(response) - used,
                         "|%d:%s:%d/%d",
                         teams[i].team_id, teams[i].team_name,
                         teams[i].member_count, TEAM_MAX_MEMBERS);
        if (n < 0) {
            break;
        }
        used += (size_t)n;
    }
    send_response(fd, CMD_OK, response);
}

void handle_list_members(int fd, char *payload) {
    int team_id = parse_positive_int(payload);
    int slot = team_find_by_id(team_id);
    if (slot < 0) {
        send_response(fd, CMD_ERROR, "205 NOT FOUND");
        return;
    }
    char response[MAX_LEN + 1];
    size_t used = (size_t)snprintf(response, sizeof(response), "100 OK");
    for (int i = 0; i < teams[slot].member_count && used < sizeof(response); i++) {
        int member_fd = teams[slot].member_fds[i];
        const char *name = session_is_valid_fd(member_fd)
                               ? sessions[member_fd].username
                               : "";
        int n = snprintf(response + used, sizeof(response) - used,
                         "|%s%s", name,
                         member_fd == teams[slot].leader_fd ? ":leader" : "");
        if (n < 0) {
            break;
        }
        used += (size_t)n;
    }
    send_response(fd, CMD_OK, response);
}

void handle_join_request(int fd, char *payload) {
    int team_id = parse_positive_int(payload);
    int slot = team_find_by_id(team_id);
    if (slot < 0) {
        send_response(fd, CMD_ERROR, "205 NOT FOUND");
        return;
    }
    if (team_find_by_member_fd(fd) != -1 ||
        teams[slot].member_count >= TEAM_MAX_MEMBERS ||
        teams[slot].is_in_match) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    char notification[MAX_LEN + 1];
    snprintf(notification, sizeof(notification),
             "JOIN_REQUEST|%d|%s", team_id, sessions[fd].username);
    send_response(teams[slot].leader_fd, CMD_NOTIFY, notification);
    send_response(fd, CMD_OK, "100 OK");
}

void handle_join_approve(int fd, char *payload) {
    char *separator = payload == NULL ? NULL : strchr(payload, '|');
    if (payload == NULL || separator == NULL) {
        send_response(fd, CMD_ERROR, "200 INVALID FORMAT");
        return;
    }
    *separator = '\0';
    int accept = atoi(separator + 1);
    int slot = team_find_by_leader_fd(fd);
    if (slot < 0) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    int target_fd = session_find_by_username(payload);
    if (target_fd < 0) {
        send_response(fd, CMD_ERROR, "205 NOT FOUND");
        return;
    }
    if (accept == 1) {
        if (team_add_member(teams[slot].team_id, target_fd) == 0) {
            char notify[MAX_LEN + 1];
            snprintf(notify, sizeof(notify), "JOIN_APPROVED|%d",
                     teams[slot].team_id);
            send_response(target_fd, CMD_NOTIFY, notify);
            send_response(fd, CMD_OK, "100 OK");
            return;
        }
        send_response(fd, CMD_ERROR, "203 DENIED");
    } else {
        send_response(target_fd, CMD_NOTIFY, "JOIN_REJECTED");
        send_response(fd, CMD_OK, "100 OK");
    }
}

void handle_invite(int fd, char *payload) {
    int slot = team_find_by_leader_fd(fd);
    if (slot < 0) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    if (payload == NULL || *payload == '\0') {
        send_response(fd, CMD_ERROR, "200 INVALID FORMAT");
        return;
    }
    int target_fd = session_find_by_username(payload);
    if (target_fd < 0) {
        send_response(fd, CMD_ERROR, "205 NOT FOUND");
        return;
    }
    if (teams[slot].member_count >= TEAM_MAX_MEMBERS ||
        team_find_by_member_fd(target_fd) != -1 ||
        teams[slot].is_in_match) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    PendingInvite *pending = NULL;
    for (int i = 0; i < (int)(MAX_TEAMS * TEAM_MAX_MEMBERS); i++) {
        if (!pending_invites[i].active) {
            pending = &pending_invites[i];
            break;
        }
    }
    if (pending == NULL) {
        send_response(fd, CMD_ERROR, "999 UNKNOWN ERROR");
        return;
    }
    pending->active = 1;
    pending->target_fd = target_fd;
    pending->team_id = teams[slot].team_id;
    char notification[MAX_LEN + 1];
    snprintf(notification, sizeof(notification), "INVITE|%d|%s",
             teams[slot].team_id, teams[slot].team_name);
    send_response(target_fd, CMD_NOTIFY, notification);
    send_response(fd, CMD_OK, "100 OK");
}

void handle_invite_accept(int fd, char *payload) {
    char *separator = payload == NULL ? NULL : strchr(payload, '|');
    if (payload == NULL || separator == NULL) {
        send_response(fd, CMD_ERROR, "200 INVALID FORMAT");
        return;
    }
    *separator = '\0';
    int team_id = parse_positive_int(payload);
    int accept = atoi(separator + 1);
    PendingInvite *pending = NULL;
    for (int i = 0; i < (int)(MAX_TEAMS * TEAM_MAX_MEMBERS); i++) {
        if (pending_invites[i].active &&
            pending_invites[i].target_fd == fd &&
            pending_invites[i].team_id == team_id) {
            pending = &pending_invites[i];
            break;
        }
    }
    if (pending == NULL) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    pending->active = 0;
    if (accept == 1) {
        if (team_add_member(team_id, fd) == 0) {
            send_response(fd, CMD_OK, "100 OK");
        } else {
            send_response(fd, CMD_ERROR, "203 DENIED");
        }
    } else {
        send_response(fd, CMD_OK, "100 OK");
    }
}

void handle_leave_team(int fd, char *payload) {
    (void)payload;
    int slot = team_find_by_member_fd(fd);
    if (slot < 0) {
        send_response(fd, CMD_ERROR, "207 INVALID STATE");
        return;
    }
    if (teams[slot].leader_fd == fd) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    if (team_remove_member(teams[slot].team_id, fd) == 0) {
        send_response(fd, CMD_OK, "100 OK");
    } else {
        send_response(fd, CMD_ERROR, "999 UNKNOWN ERROR");
    }
}

void handle_kick_member(int fd, char *payload) {
    int slot = team_find_by_leader_fd(fd);
    if (slot < 0) {
        send_response(fd, CMD_ERROR, "203 DENIED");
        return;
    }
    if (payload == NULL || *payload == '\0') {
        send_response(fd, CMD_ERROR, "200 INVALID FORMAT");
        return;
    }
    int target_fd = session_find_by_username(payload);
    if (target_fd < 0 ||
        target_fd == fd ||
        team_remove_member(teams[slot].team_id, target_fd) != 0) {
        send_response(fd, CMD_ERROR, "205 NOT FOUND");
        return;
    }
    send_response(target_fd, CMD_NOTIFY, "KICKED");
    send_response(fd, CMD_OK, "100 OK");
}
