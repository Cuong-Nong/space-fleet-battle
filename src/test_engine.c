#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <pthread.h>
#include "game_logic.h"
#include "shop.h"
#include "chest.h"
#include "combat.h"

static int race_res_10 = -99;
static int race_res_20 = -99;

void* worker_answer_10(void *arg) {
    (void)arg;
    char msg[256];
    race_res_10 = handle_chest_answer(10, "TCP", msg, sizeof(msg));
    return NULL;
}

void* worker_answer_20(void *arg) {
    (void)arg;
    char msg[256];
    race_res_20 = handle_chest_answer(20, "TCP", msg, sizeof(msg));
    return NULL;
}

int main(void) {
    printf("==================================================\n");
    printf(" KIEM THU TOAN BO GAME ENGINE (GIAI DOAN 1 & 2)\n");
    printf("==================================================\n");

    // Ca 1: Khoi tao phong dau 2v2
    int team1[] = {10, 11};
    int team2[] = {20, 21};
    Match *m = create_match(100, team1, 2, 200, team2, 2);
    assert(m != NULL);
    assert(m->ship_count == 4);
    printf("[PASS] Ca 1: Khoi tao phong dau 2v2 thanh cong (Match #%d)\n", m->match_id);

    // Ca 2: Thong so mac dinh khi vao tran
    Spaceship *s10 = NULL, *s11 = NULL, *s20 = NULL, *s21 = NULL;
    assert(find_match_by_fd(10, &s10) == m);
    assert(find_match_by_fd(11, &s11) == m);
    assert(find_match_by_fd(20, &s20) == m);
    assert(find_match_by_fd(21, &s21) == m);
    assert(s10->hp == 1000 && s10->armor == 0 && s10->weapon_count == 1);
    assert(s10->weapons[0].dam == 10 && s10->weapons[0].ammo == 50);
    printf("[PASS] Ca 2: Thong so tau mac dinh (HP=1000, Armor=0, Phao 30mm)\n");

    // Ca 3: Mua vu khi & dan duoc tai Shop
    s10->coin = 3500;
    assert(buy_item(10, ITEM_AMMO_30MM) == 0);      // -100c -> 100 vien 30mm
    assert(buy_item(10, ITEM_LASER_CANNON) == 0);   // -1000c -> Phao Laze (Dam=80, Ammo=10)
    assert(buy_item(10, ITEM_LASER_BATTERY) == 0);  // -100c -> 20 phat Laze
    assert(buy_item(10, ITEM_MISSILE) == 0);        // -2000c -> Ten lua (Dam=250, Ammo=2)
    assert(s10->coin == 300 && s10->weapon_count == 3);
    printf("[PASS] Ca 3: Mua Dan 30mm, Phao Laze, Nguon Laze, Ten lua thanh cong\n");

    // Ca 4: Mua giap & kiem tra gioi han 2 slot giap
    s20->coin = 5000;
    assert(buy_item(20, ITEM_BASIC_ARMOR) == 0);    // -1000c -> +300 Armor
    assert(buy_item(20, ITEM_HEAVY_ARMOR) == 0);    // -2000c -> +700 Armor
    assert(buy_item(20, ITEM_BASIC_ARMOR) == -5);   // Day 2 slot giap -> bi chan
    assert(s20->armor == 1000 && s20->coin == 2000);
    printf("[PASS] Ca 4: Mua Giap & chan vuot qua 2 slot giap thanh cong\n");

    // Ca 5: Nap cau hoi & Test Race Condition mo ruong da luong
    assert(load_questions("data/questions.txt") > 0);
    char broadcast[512];
    assert(spawn_random_chest(m->match_id, broadcast, sizeof(broadcast)) == 0);
    Chest *c = get_match_chest(m->match_id);
    strcpy(c->answer, "TCP");
    c->reward_coin = CHEST_SILVER; // 500 Coin

    int before_10 = s10->coin;
    int before_20 = s20->coin;
    pthread_t t1, t2;
    pthread_create(&t1, NULL, worker_answer_10, NULL);
    pthread_create(&t2, NULL, worker_answer_20, NULL);
    pthread_join(t1, NULL);
    pthread_join(t2, NULL);

    assert((race_res_10 == 500 && race_res_20 == -2) || (race_res_20 == 500 && race_res_10 == -2));
    assert((s10->coin - before_10) + (s20->coin - before_20) == 500);
    printf("[PASS] Ca 5: Mo ruong & Chong Race Condition thanh cong (+500 Coin cho nguoi nhanh nhat)\n");

    // Ca 6: Tan cong tru Giap truoc -> Tru Mau sau & Sua tau
    // s10 ban 4 qua Ten lua (4 * 250 = 1000 DMG) -> vo sach 1000 Armor cua s20
    for (int i = 0; i < 4; i++) {
        if (s10->weapons[2].ammo == 0) {
            s10->coin = 2000;
            buy_item(10, ITEM_MISSILE);
        }
        assert(handle_attack(10, 20, 3, broadcast, sizeof(broadcast)) == 250);
    }
    assert(s20->armor == 0 && s20->hp == 1000);
    // Ban them 1 phat Phao Laze (Dam=80) -> tru thang vao HP con 920
    assert(handle_attack(10, 20, 2, broadcast, sizeof(broadcast)) == 80);
    assert(s20->hp == 920);
    // s20 sua chua 80 HP (ton 80 Coin)
    int coin_pre_repair = s20->coin;
    assert(repair_ship(20, 80) == 80);
    assert(s20->hp == 1000 && s20->coin == coin_pre_repair - 80);
    printf("[PASS] Ca 6: Ban tru Armor -> HP & Sua tau (1 Coin = 1 HP) chinh xac\n");

    // Ca 7: Chan ban dong doi & Bao loi het dan
    assert(handle_attack(10, 11, 1, broadcast, sizeof(broadcast)) == -2);
    s11->weapons[0].ammo = 0;
    assert(handle_attack(11, 20, 1, broadcast, sizeof(broadcast)) == -5);
    printf("[PASS] Ca 7: Chan ban dong doi & Kiem tra het dan chinh xac\n");

    // Ca 8: Tieu diet het Team 200 -> Xac dinh Team 100 thang & Don dep Match
    s20->hp = 10;
    s21->hp = 10;
    assert(handle_attack(10, 20, 1, broadcast, sizeof(broadcast)) == 10);
    assert(s20->is_dead == true);
    assert(check_game_over(m->match_id) == 0);
    assert(handle_attack(10, 21, 1, broadcast, sizeof(broadcast)) == 10);
    assert(s21->is_dead == true);
    assert(check_game_over(m->match_id) == 100);
    destroy_match(m->match_id);
    assert(find_match_by_id(m->match_id) == NULL);
    printf("[PASS] Ca 8: Xac dinh Team 100 thang & Don dep Match thanh cong\n");

    printf("\n[SUCCESS] HOAN THANH 100%% THUAT TOAN GAME ENGINE!\n");
    return 0;
}