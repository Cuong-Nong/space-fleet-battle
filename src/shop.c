#include "shop.h"
#include "game_logic.h"
#include "logger.h"
#include <string.h>

#define MAX_CANNONS_PER_SHIP 4
#define MAX_MISSILES_PER_SHIP 4

static Weapon* find_weapon_on_ship(Spaceship *ship, int weapon_id) {
    for (int i = 0; i < ship->weapon_count; i++) {
        if (ship->weapons[i].id == weapon_id) {
            return &ship->weapons[i];
        }
    }
    return NULL;
}

static int count_cannons_on_ship(const Spaceship *ship) {
    int count = 0;
    for (int i = 0; i < ship->weapon_count; i++) {
        if (ship->weapons[i].id == 1 || ship->weapons[i].id == 2) {
            count++;
        }
    }
    return count;
}

static Weapon* find_lowest_ammo_laser(Spaceship *ship) {
    Weapon *best = NULL;
    for (int i = 0; i < ship->weapon_count; i++) {
        if (ship->weapons[i].id == 2) {
            if (!best || ship->weapons[i].ammo < best->ammo) {
                best = &ship->weapons[i];
            }
        }
    }
    return best;
}

static void recalculate_total_armor(Spaceship *ship) {
    int total = 0;
    for (int i = 0; i < ship->armor_count; i++) {
        total += ship->armors[i].armor_points;
    }
    ship->armor = total;
}

static int equip_or_replace_armor(Spaceship *ship, int armor_id, const char *name, int points) {
    if (ship->armor_count < MAX_ARMORS) {
        Armor *a = &ship->armors[ship->armor_count++];
        a->id = armor_id;
        memset(a->name, 0, sizeof(a->name));
        strncpy(a->name, name, sizeof(a->name) - 1);
        a->armor_points = points;
        recalculate_total_armor(ship);
        return 1; 
    }

    int weakest_idx = 0;
    for (int i = 1; i < ship->armor_count; i++) {
        if (ship->armors[i].armor_points < ship->armors[weakest_idx].armor_points) {
            weakest_idx = i;
        }
    }

    if (ship->armors[weakest_idx].armor_points >= points) {
        return 0;
    }

    Armor *target = &ship->armors[weakest_idx];
    target->id = armor_id;
    memset(target->name, 0, sizeof(target->name));
    strncpy(target->name, name, sizeof(target->name) - 1);
    target->armor_points = points;
    recalculate_total_armor(ship);
    return 2; 
}

int buy_item(int fd, int item_code) {
    Spaceship *ship = NULL;
    Match *m = find_match_by_fd(fd, &ship);
    if (!m || !ship || ship->is_dead) {
        return -1;
    }

    switch (item_code) {
        case ITEM_AMMO_30MM: {
            if (ship->coin < 100) return -2;
            Weapon *w = find_weapon_on_ship(ship, 1);
            if (!w) return -3;
            ship->coin -= 100;
            w->ammo += 50;
            LOG_INFO("[Match #%d] FD %d mua 50 dan Phao 30mm (-100c, con %dc)",
                     m->match_id, fd, ship->coin);
            return 0;
        }

        case ITEM_LASER_CANNON: {
            if (ship->coin < 1000) return -2;
            if (count_cannons_on_ship(ship) >= MAX_CANNONS_PER_SHIP ||
                ship->weapon_count >= MAX_WEAPONS) {
                return -4;
            }
            ship->coin -= 1000;
            Weapon *w = &ship->weapons[ship->weapon_count++];
            w->id = 2;
            memset(w->name, 0, sizeof(w->name));
            strncpy(w->name, "Phao Laze", sizeof(w->name) - 1);
            w->dam = 100;
            w->ammo = 0;
            LOG_INFO("[Match #%d] FD %d trang bi Phao Laze (-1000c, con %dc)",
                     m->match_id, fd, ship->coin);
            return 0;
        }

        case ITEM_LASER_BATTERY: {
            if (ship->coin < 100) return -2;
            Weapon *w = find_lowest_ammo_laser(ship);
            if (!w) return -3;
            ship->coin -= 100;
            w->ammo += 10;
            LOG_INFO("[Match #%d] FD %d mua Nguon Laze +10 lan ban (-100c, con %dc)",
                     m->match_id, fd, ship->coin);
            return 0;
        }

        case ITEM_MISSILE: {
            if (ship->coin < 2000) return -2;
            Weapon *existing = find_weapon_on_ship(ship, 3);
            if (existing) {
                if (existing->ammo >= MAX_MISSILES_PER_SHIP) return -4;
                ship->coin -= 2000;
                existing->ammo += 1;
                LOG_INFO("[Match #%d] FD %d mua them 1 Ten lua (-2000c, tong %d qua, con %dc)",
                         m->match_id, fd, existing->ammo, ship->coin);
                return 0;
            }
            if (ship->weapon_count >= MAX_WEAPONS) return -4;
            ship->coin -= 2000;
            Weapon *w = &ship->weapons[ship->weapon_count++];
            w->id = 3;
            memset(w->name, 0, sizeof(w->name));
            strncpy(w->name, "Ten lua", sizeof(w->name) - 1);
            w->dam = 800;
            w->ammo = 1;
            LOG_INFO("[Match #%d] FD %d trang bi 1 Ten lua (-2000c, con %dc)",
                     m->match_id, fd, ship->coin);
            return 0;
        }

        case ITEM_BASIC_ARMOR: {
            if (ship->coin < 1000) return -2;
            int res = equip_or_replace_armor(ship, 1, "Giap co ban", 500);
            if (res == 0) return -5;
            ship->coin -= 1000;
            LOG_INFO("[Match #%d] FD %d %s Giap co ban (+500 Armor, tong %d, con %dc)",
                     m->match_id, fd, (res == 2) ? "thay the" : "lap", ship->armor, ship->coin);
            return 0;
        }

        case ITEM_HEAVY_ARMOR: {
            if (ship->coin < 2000) return -2;
            int res = equip_or_replace_armor(ship, 2, "Giap tang cuong", 1500);
            if (res == 0) return -5;
            ship->coin -= 2000;
            LOG_INFO("[Match #%d] FD %d %s Giap tang cuong (+1500 Armor, tong %d, con %dc)",
                     m->match_id, fd, (res == 2) ? "thay the" : "lap", ship->armor, ship->coin);
            return 0;
        }

        default:
            return -6;
    }
}

int repair_ship(int fd, int hp_amount) {
    if (hp_amount <= 0) return -1;

    Spaceship *ship = NULL;
    Match *m = find_match_by_fd(fd, &ship);
    if (!m || !ship || ship->is_dead) {
        return -1;
    }

    int missing_hp = ship->max_hp - ship->hp;
    if (missing_hp <= 0) return 0;

    int actual_repair = hp_amount;
    if (actual_repair > missing_hp) actual_repair = missing_hp;
    if (actual_repair > ship->coin) actual_repair = ship->coin;

    if (actual_repair <= 0) return -2;

    ship->coin -= actual_repair;
    ship->hp += actual_repair;

    LOG_INFO("[Match #%d] FD %d sua chua +%d HP (HP hien tai: %d/%d, con %dc)",
             m->match_id, fd, actual_repair, ship->hp, ship->max_hp, ship->coin);
    return actual_repair;
}