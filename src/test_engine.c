#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include "game_logic.h"
#include "shop.h"
#include "chest.h"
#include "combat.h"

static int pass_count = 0;
static int fail_count = 0;

static void check(const char *name, int condition) {
    if (condition) {
        pass_count++;
        printf("[PASS] %s\n", name);
    } else {
        fail_count++;
        printf("[FAIL] %s\n", name);
    }
}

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
    int fails_before = fail_count;
    int team1[] = {10, 11};
    int team2[] = {20, 21};
    Match *m = create_match(100, team1, 2, 200, team2, 2);
    check("Ca 1: create_match() != NULL", m != NULL);
    if (m == NULL) {
        printf("------------------------------------------------------------\n");
        printf("Tong ket test_engine: %d PASS, %d FAIL\n", pass_count, fail_count);
        return 1;
    }
    check("Ca 1: m->ship_count == 4", m->ship_count == 4);
    printf("[%s] Ca 1: Khoi tao phong dau 2v2 thanh cong (Match #%d)\n",
           fail_count == fails_before ? "PASS" : "FAIL", m->match_id);

    // Ca 2: Thong so mac dinh khi vao tran
    fails_before = fail_count;
    Spaceship *s10 = NULL, *s11 = NULL, *s20 = NULL, *s21 = NULL;
    check("Ca 2: find_match_by_fd(10, &s10) == m", find_match_by_fd(10, &s10) == m);
    check("Ca 2: find_match_by_fd(11, &s11) == m", find_match_by_fd(11, &s11) == m);
    check("Ca 2: find_match_by_fd(20, &s20) == m", find_match_by_fd(20, &s20) == m);
    check("Ca 2: find_match_by_fd(21, &s21) == m", find_match_by_fd(21, &s21) == m);
    if (s10 == NULL || s11 == NULL || s20 == NULL || s21 == NULL) {
        printf("------------------------------------------------------------\n");
        printf("Tong ket test_engine: %d PASS, %d FAIL\n", pass_count, fail_count);
        return 1;
    }
    check("Ca 2: s10 hp==1000, armor==0, weapon_count==1",
          s10->hp == 1000 && s10->armor == 0 && s10->weapon_count == 1);
    check("Ca 2: s10 weapons[0] dam==10, ammo==50",
          s10->weapons[0].dam == 10 && s10->weapons[0].ammo == 50);
    printf("[%s] Ca 2: Thong so tau mac dinh (HP=1000, Armor=0, Phao 30mm)\n",
           fail_count == fails_before ? "PASS" : "FAIL");

    // Ca 3: Mua vu khi & dan duoc tai Shop
    fails_before = fail_count;
    s10->coin = 3500;
    check("Ca 3: buy_item(10, ITEM_AMMO_30MM) == 0",
          buy_item(10, ITEM_AMMO_30MM) == 0);      // -100c -> 100 vien 30mm
    check("Ca 3: buy_item(10, ITEM_LASER_CANNON) == 0",
          buy_item(10, ITEM_LASER_CANNON) == 0);   // -1000c -> Phao Laze (Dam=80, Ammo=10)
    check("Ca 3: buy_item(10, ITEM_LASER_BATTERY) == 0",
          buy_item(10, ITEM_LASER_BATTERY) == 0);  // -100c -> 20 phat Laze
    check("Ca 3: buy_item(10, ITEM_MISSILE) == 0",
          buy_item(10, ITEM_MISSILE) == 0);        // -2000c -> Ten lua (Dam=250, Ammo=2)
    check("Ca 3: s10->coin == 300 && s10->weapon_count == 3",
          s10->coin == 300 && s10->weapon_count == 3);
    printf("[%s] Ca 3: Mua Dan 30mm, Phao Laze, Nguon Laze, Ten lua thanh cong\n",
           fail_count == fails_before ? "PASS" : "FAIL");

    // Ca 4: Mua giap & kiem tra gioi han 2 slot giap
    fails_before = fail_count;
    s20->coin = 5000;
    check("Ca 4: buy_item(20, ITEM_BASIC_ARMOR) == 0",
          buy_item(20, ITEM_BASIC_ARMOR) == 0);    // -1000c -> +300 Armor
    check("Ca 4: buy_item(20, ITEM_HEAVY_ARMOR) == 0",
          buy_item(20, ITEM_HEAVY_ARMOR) == 0);    // -2000c -> +700 Armor
    check("Ca 4: buy_item(20, ITEM_BASIC_ARMOR) == -5",
          buy_item(20, ITEM_BASIC_ARMOR) == -5);   // Day 2 slot giap -> bi chan
    check("Ca 4: s20->armor == 1000 && s20->coin == 2000",
          s20->armor == 1000 && s20->coin == 2000);
    printf("[%s] Ca 4: Mua Giap & chan vuot qua 2 slot giap thanh cong\n",
           fail_count == fails_before ? "PASS" : "FAIL");

    // Ca 5: Nap cau hoi & Test Race Condition mo ruong da luong
    fails_before = fail_count;
    check("Ca 5: load_questions(\"data/questions.txt\") > 0",
          load_questions("data/questions.txt") > 0);
    char broadcast[512];
    check("Ca 5: spawn_random_chest(m->match_id, ...) == 0",
          spawn_random_chest(m->match_id, broadcast, sizeof(broadcast)) == 0);
    Chest *c = get_match_chest(m->match_id);
    check("Ca 5: get_match_chest(m->match_id) != NULL", c != NULL);
    if (c != NULL) {
        strcpy(c->answer, "TCP");
        c->reward_coin = CHEST_SILVER; // 500 Coin

        int before_10 = s10->coin;
        int before_20 = s20->coin;
        // Theo bài giảng mục 3.4: tạo 2 luồng kiểm tra tranh chấp mở rương bằng pthread_create/join
        pthread_t t1, t2;
        pthread_create(&t1, NULL, worker_answer_10, NULL);
        pthread_create(&t2, NULL, worker_answer_20, NULL);
        pthread_join(t1, NULL);
        pthread_join(t2, NULL);

        check("Ca 5: mot nguoi nhan 500 coin, nguoi kia -2",
              (race_res_10 == 500 && race_res_20 == -2) ||
              (race_res_20 == 500 && race_res_10 == -2));
        check("Ca 5: tong coin tang dung 500",
              (s10->coin - before_10) + (s20->coin - before_20) == 500);
    }
    printf("[%s] Ca 5: Mo ruong & Chong Race Condition thanh cong (+500 Coin cho nguoi nhanh nhat)\n",
           fail_count == fails_before ? "PASS" : "FAIL");

    // Ca 6: Tan cong tru Giap truoc -> Tru Mau sau & Sua tau
    // s10 ban 4 qua Ten lua (4 * 250 = 1000 DMG) -> vo sach 1000 Armor cua s20
    fails_before = fail_count;
    for (int i = 0; i < 4; i++) {
        if (s10->weapons[2].ammo == 0) {
            s10->coin = 2000;
            buy_item(10, ITEM_MISSILE);
        }
        char label[96];
        snprintf(label, sizeof(label),
                 "Ca 6: handle_attack(10, 20, 3) lan %d == 250", i + 1);
        check(label, handle_attack(10, 20, 3, broadcast, sizeof(broadcast)) == 250);
    }
    check("Ca 6: s20->armor == 0 && s20->hp == 1000",
          s20->armor == 0 && s20->hp == 1000);
    // Ban them 1 phat Phao Laze (Dam=80) -> tru thang vao HP con 920
    check("Ca 6: handle_attack(10, 20, 2) == 80",
          handle_attack(10, 20, 2, broadcast, sizeof(broadcast)) == 80);
    check("Ca 6: s20->hp == 920", s20->hp == 920);
    // s20 sua chua 80 HP (ton 80 Coin)
    int coin_pre_repair = s20->coin;
    check("Ca 6: repair_ship(20, 80) == 80", repair_ship(20, 80) == 80);
    check("Ca 6: s20->hp == 1000 && s20->coin == coin_pre_repair - 80",
          s20->hp == 1000 && s20->coin == coin_pre_repair - 80);
    printf("[%s] Ca 6: Ban tru Armor -> HP & Sua tau (1 Coin = 1 HP) chinh xac\n",
           fail_count == fails_before ? "PASS" : "FAIL");

    // Ca 7: Chan ban dong doi & Bao loi het dan
    fails_before = fail_count;
    check("Ca 7: handle_attack(10, 11, 1) == -2 (ban dong doi)",
          handle_attack(10, 11, 1, broadcast, sizeof(broadcast)) == -2);
    s11->weapons[0].ammo = 0;
    check("Ca 7: handle_attack(11, 20, 1) == -5 (het dan)",
          handle_attack(11, 20, 1, broadcast, sizeof(broadcast)) == -5);
    printf("[%s] Ca 7: Chan ban dong doi & Kiem tra het dan chinh xac\n",
           fail_count == fails_before ? "PASS" : "FAIL");

    // Ca 8: Tieu diet het Team 200 -> Xac dinh Team 100 thang & Don dep Match
    fails_before = fail_count;
    s20->hp = 10;
    s21->hp = 10;
    check("Ca 8: handle_attack(10, 20, 1) == 10",
          handle_attack(10, 20, 1, broadcast, sizeof(broadcast)) == 10);
    check("Ca 8: s20->is_dead == true", s20->is_dead == true);
    check("Ca 8: check_game_over(m->match_id) == 0",
          check_game_over(m->match_id) == 0);
    check("Ca 8: handle_attack(10, 21, 1) == 10",
          handle_attack(10, 21, 1, broadcast, sizeof(broadcast)) == 10);
    check("Ca 8: s21->is_dead == true", s21->is_dead == true);
    check("Ca 8: check_game_over(m->match_id) == 100",
          check_game_over(m->match_id) == 100);
    destroy_match(m->match_id);
    check("Ca 8: find_match_by_id(m->match_id) == NULL",
          find_match_by_id(m->match_id) == NULL);
    printf("[%s] Ca 8: Xac dinh Team 100 thang & Don dep Match thanh cong\n",
           fail_count == fails_before ? "PASS" : "FAIL");

    printf("------------------------------------------------------------\n");
    printf("Tong ket test_engine: %d PASS, %d FAIL\n", pass_count, fail_count);
    if (fail_count == 0) {
        printf("\n[SUCCESS] HOAN THANH 100%% THUAT TOAN GAME ENGINE!\n");
    }
    return fail_count ? 1 : 0;
}
