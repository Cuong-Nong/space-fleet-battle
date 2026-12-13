#include "combat.h"
#include "game_logic.h"
#include "logger.h"
#include <stdio.h>

static Weapon* find_ship_weapon(Spaceship *ship, int weapon_id) {
    for (int i = 0; i < ship->weapon_count; i++) {
        if (ship->weapons[i].id == weapon_id) {
            return &ship->weapons[i];
        }
    }
    return NULL;
}

int check_game_over(int match_id) {
    Match *m = find_match_by_id(match_id);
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
        LOG_INFO("[Match #%d] Ket thuc! Team %d gianh chien thang!", match_id, m->team2_id);
        return m->team2_id;
    }
    if (team2_alive == 0) {
        LOG_INFO("[Match #%d] Ket thuc! Team %d gianh chien thang!", match_id, m->team1_id);
        return m->team1_id;
    }

    return 0;
}

int handle_attack(int attacker_fd, int target_fd, int weapon_id,
                  char *out_broadcast_msg, size_t msg_size) {
    Spaceship *attacker = NULL;
    Spaceship *target = NULL;
    Match *m1 = find_match_by_fd(attacker_fd, &attacker);
    Match *m2 = find_match_by_fd(target_fd, &target);

    if (!m1 || !m2 || m1 != m2 || !attacker || !target) {
        return -1;
    }
    if (attacker->team_id == target->team_id) {
        return -2;
    }
    if (attacker->is_dead || target->is_dead) {
        return -3;
    }

    Weapon *w = find_ship_weapon(attacker, weapon_id);
    if (!w) {
        return -4;
    }
    if (w->ammo <= 0) {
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

    int winning_team = check_game_over(m1->match_id);

    LOG_INFO("[Match #%d] FD %d ban FD %d bang %s (-%d DMG) -> Target HP=%d, Armor=%d (con %d dan)",
             m1->match_id, attacker_fd, target_fd, w->name, dam, target->hp, target->armor, w->ammo);

    if (out_broadcast_msg && msg_size > 0) {
        snprintf(out_broadcast_msg, msg_size,
                 "[STATE] FD %d ban FD %d (%s -%d DMG) | FD %d: HP=%d Armor=%d Dead=%d | Winner=%d",
                 attacker_fd, target_fd, w->name, dam,
                 target_fd, target->hp, target->armor, target->is_dead ? 1 : 0, winning_team);
    }

    return dam;
}