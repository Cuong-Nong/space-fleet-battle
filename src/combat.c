#include "combat.h"
#include "game_logic.h"
#include "logger.h"
#include <pthread.h>
#include <stdio.h>

static pthread_mutex_t combat_mutex = PTHREAD_MUTEX_INITIALIZER;

static Weapon* find_ship_weapon(Spaceship *ship, int weapon_id) {
    for (int i = 0; i < ship->weapon_count; i++) {
        if (ship->weapons[i].id == weapon_id) {
            return &ship->weapons[i];
        }
    }
    return NULL;
}

static int check_game_over_unlocked(Match *m) {
    if (!m) return -1;

    int team1_alive = 0;
    int team2_alive = 0;

    for (int i = 0; i < m->ship_count; i++) {
        if (!m->ships[i].is_dead && m->ships[i].hp > 0) {
            if (m->ships[i].team_id == m->team1_id) team1_alive++;
            else if (m->ships[i].team_id == m->team2_id) team2_alive++;
        }
    }

    if (team1_alive == 0) {
        LOG_INFO("[Match #%d] Ket thuc! Team %d gianh chien thang!", m->match_id, m->team2_id);
        return m->team2_id;
    }
    if (team2_alive == 0) {
        LOG_INFO("[Match #%d] Ket thuc! Team %d gianh chien thang!", m->match_id, m->team1_id);
        return m->team1_id;
    }

    return 0;
}

int check_game_over(int match_id) {
    pthread_mutex_lock(&combat_mutex);
    Match *m = find_match_by_id(match_id);
    int res = check_game_over_unlocked(m);
    pthread_mutex_unlock(&combat_mutex);
    return res;
}

int handle_attack(int attacker_fd, int target_fd, int weapon_id,
                  char *out_broadcast_msg, size_t msg_size) {
    pthread_mutex_lock(&combat_mutex);

    Spaceship *attacker = NULL;
    Spaceship *target = NULL;
    Match *m1 = find_match_by_fd(attacker_fd, &attacker);
    Match *m2 = find_match_by_fd(target_fd, &target);

    if (!m1 || !m2 || m1 != m2 || !attacker || !target) {
        pthread_mutex_unlock(&combat_mutex);
        return -1;
    }
    if (attacker->team_id == target->team_id) {
        pthread_mutex_unlock(&combat_mutex);
        return -2;
    }
    if (attacker->is_dead || target->is_dead) {
        pthread_mutex_unlock(&combat_mutex);
        return -3;
    }

    Weapon *w = find_ship_weapon(attacker, weapon_id);
    if (!w) {
        pthread_mutex_unlock(&combat_mutex);
        return -4;
    }
    if (w->ammo <= 0) {
        pthread_mutex_unlock(&combat_mutex);
        return -5;
    }

    w->ammo -= 1;
    int dam = w->dam;

    if (target->armor >= dam) {
        target->armor -= dam;
    } else {
        int remaining_dam = dam - target->armor;
        target->armor = 0;
        target->hp -= remaining_dam;
        if (target->hp <= 0) {
            target->hp = 0;
            target->is_dead = true;
        }
    }

    int winning_team = check_game_over_unlocked(m1);

    LOG_INFO("[Match #%d] FD %d ban FD %d bang %s (-%d DMG) -> Target HP=%d, Armor=%d (con %d dan)",
             m1->match_id, attacker_fd, target_fd, w->name, dam, target->hp, target->armor, w->ammo);

    if (out_broadcast_msg && msg_size > 0) {
        snprintf(out_broadcast_msg, msg_size,
                 "[STATE] FD %d ban FD %d (%s -%d DMG) | FD %d: HP=%d Armor=%d Dead=%d | Winner=%d",
                 attacker_fd, target_fd, w->name, dam,
                 target_fd, target->hp, target->armor, target->is_dead ? 1 : 0, winning_team);
    }

    pthread_mutex_unlock(&combat_mutex);
    return dam;
}

int format_match_state(int match_id, char *out_buf, size_t buf_size) {
    if (!out_buf || buf_size == 0) return -1;

    pthread_mutex_lock(&combat_mutex);
    Match *m = find_match_by_id(match_id);
    if (!m) {
        pthread_mutex_unlock(&combat_mutex);
        return -1;
    }

    size_t offset = 0;
    int written = snprintf(out_buf, buf_size, "[MATCH_STATE] Match #%d:", m->match_id);
    if (written < 0) {
        pthread_mutex_unlock(&combat_mutex);
        return -1;
    }
    offset = ((size_t)written >= buf_size) ? buf_size - 1 : (size_t)written;

    for (int i = 0; i < m->ship_count && offset < buf_size - 1; i++) {
        Spaceship *s = &m->ships[i];
        written = snprintf(out_buf + offset, buf_size - offset,
                           " [FD=%d T=%d HP=%d ARM=%d COIN=%d DEAD=%d]",
                           s->owner_fd, s->team_id, s->hp, s->armor, s->coin, s->is_dead ? 1 : 0);
        if (written < 0) break;
        if ((size_t)written >= buf_size - offset) {
            offset = buf_size - 1;
            break;
        }
        offset += (size_t)written;
    }

    pthread_mutex_unlock(&combat_mutex);
    return 0;
}

int handle_player_disconnect(int fd, char *out_broadcast_msg, size_t msg_size) {
    pthread_mutex_lock(&combat_mutex);

    Spaceship *ship = NULL;
    Match *m = find_match_by_fd(fd, &ship);
    if (!m || !ship) {
        pthread_mutex_unlock(&combat_mutex);
        return -1;
    }

    ship->hp = 0;
    ship->is_dead = true;
    int winning_team = check_game_over_unlocked(m);

    LOG_WARN("[Match #%d] FD %d (Team %d) ngat ket noi dot ngot -> danh dau pha huy (Winner=%d)",
             m->match_id, fd, ship->team_id, winning_team);

    if (out_broadcast_msg && msg_size > 0) {
        snprintf(out_broadcast_msg, msg_size,
                 "[DISCONNECT] FD %d (Team %d) mat ket noi! Tau bi loai | Winner=%d",
                 fd, ship->team_id, winning_team);
    }

    pthread_mutex_unlock(&combat_mutex);
    return winning_team;
}