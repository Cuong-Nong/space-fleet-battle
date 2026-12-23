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

/* Lay con tro tau theo fd (NULL neu fd khong o trong tran nao) */
static Spaceship *ship_of(int fd) {
    Spaceship *ship = NULL;
    find_match_by_fd(fd, &ship);
    return ship;
}

static void report_case(const char *title, int fails_before) {
    printf("[%s] %s\n", fail_count == fails_before ? "PASS" : "FAIL", title);
}

// Ca 9: Ma loi cua handle_attack, phat ban ket lieu va tran da ket thuc
static void test_combat_error_codes(void) {
    int fails_before = fail_count;
    char msg[256];
    int team300[] = {30};
    int team400[] = {40, 41};
    int team500[] = {50};
    int team600[] = {60};
    Match *m = create_match(300, team300, 1, 400, team400, 2);
    Match *other = create_match(500, team500, 1, 600, team600, 1);
    check("Ca 9: tao 2 tran doc lap", m != NULL && other != NULL);
    if (m == NULL || other == NULL) {
        report_case("Ca 9: Ma loi tan cong & tau bi ha guc", fails_before);
        return;
    }
    Spaceship *a = ship_of(30);
    Spaceship *b1 = ship_of(40);
    Spaceship *b2 = ship_of(41);

    check("Ca 9: check_game_over(match khong ton tai) == -1",
          check_game_over(-12345) == -1);
    check("Ca 9: nguoi ban khong o tran nao -> -1",
          handle_attack(99, 40, 1, msg, sizeof(msg)) == -1);
    check("Ca 9: muc tieu khong o tran nao -> -1",
          handle_attack(30, 99, 1, msg, sizeof(msg)) == -1);
    check("Ca 9: ban sang tran khac -> -1",
          handle_attack(30, 60, 1, msg, sizeof(msg)) == -1);
    check("Ca 9: chua trang bi Phao Laze -> -4",
          handle_attack(30, 40, 2, msg, sizeof(msg)) == -4);
    check("Ca 9: ma vu khi khong ton tai -> -4",
          handle_attack(30, 40, 99, msg, sizeof(msg)) == -4);
    check("Ca 9: cac lan ban loi khong tru dan", a->weapons[0].ammo == 50);

    // Theo de: HP <= 0 thi tau bi ha; HP chan ve 0 chu khong am
    b1->hp = 5;
    check("Ca 9: phat ban ket lieu tra ve 10",
          handle_attack(30, 40, 1, msg, sizeof(msg)) == 10);
    check("Ca 9: HP chan ve 0 va is_dead == true", b1->hp == 0 && b1->is_dead);
    check("Ca 9: ban tin bao muc tieu da chet", strstr(msg, "Dead=1") != NULL);
    check("Ca 9: doi 400 con tau 41 nen chua ket thuc",
          check_game_over(m->match_id) == 0);
    check("Ca 9: ban vao tau da ha -> -3",
          handle_attack(30, 40, 1, msg, sizeof(msg)) == -3);
    check("Ca 9: tau da ha khong the ban -> -3",
          handle_attack(40, 30, 1, msg, sizeof(msg)) == -3);

    b2->hp = 10;
    check("Ca 9: ha tau cuoi cua doi 400",
          handle_attack(30, 41, 1, msg, sizeof(msg)) == 10);
    check("Ca 9: ban tin ghi Winner=300", strstr(msg, "Winner=300") != NULL);
    check("Ca 9: check_game_over == 300", check_game_over(m->match_id) == 300);
    check("Ca 9: ban sau khi tran ket thuc -> -6",
          handle_attack(30, 41, 1, msg, sizeof(msg)) == -6);
    check("Ca 9: doi 600 chua ban phat nao nen tran kia van tiep tuc",
          check_game_over(other->match_id) == 0);

    destroy_match(m->match_id);
    destroy_match(other->match_id);
    report_case("Ca 9: Ma loi tan cong & tau bi ha guc", fails_before);
}

// Ca 10: Sat thuong qua giap, giap kieu cu, chon vu khi con dan va het ten lua
static void test_combat_armor_and_weapons(void) {
    int fails_before = fail_count;
    char msg[256];
    int team700[] = {31};
    int team800[] = {42};
    Match *m = create_match(700, team700, 1, 800, team800, 1);
    check("Ca 10: tao tran 1v1", m != NULL);
    if (m == NULL) {
        report_case("Ca 10: Giap, chon vu khi & het ten lua", fails_before);
        return;
    }
    Spaceship *a = ship_of(31);
    Spaceship *b = ship_of(42);

    // Theo de: Ten lua 800 vao Giap co ban 500 -> giap ve 0, du 300 tru vao HP
    a->coin = 2000;
    b->coin = 1000;
    check("Ca 10: a mua Ten lua", buy_item(31, ITEM_MISSILE) == 0);
    check("Ca 10: b lap Giap co ban", buy_item(42, ITEM_BASIC_ARMOR) == 0);
    check("Ca 10: Ten lua tra ve 800",
          handle_attack(31, 42, 3, msg, sizeof(msg)) == 800);
    check("Ca 10: giap ve 0, HP con 700",
          b->armors[0].armor_points == 0 && b->armor == 0 && b->hp == 700);
    check("Ca 10: ban tiep khi het ten lua -> -5",
          handle_attack(31, 42, 3, msg, sizeof(msg)) == -5);

    // Giap kieu cu (armor > 0 nhung khong co lop giap nao): tru vao armor truoc
    b->armor_count = 0;
    b->armor = 15;
    check("Ca 10: giap kieu cu hap thu het 10 DMG",
          handle_attack(31, 42, 1, msg, sizeof(msg)) == 10 &&
          b->armor == 5 && b->hp == 700);
    check("Ca 10: giap kieu cu vo, 5 DMG con lai vao HP",
          handle_attack(31, 42, 1, msg, sizeof(msg)) == 10 &&
          b->armor == 0 && b->hp == 695);

    // Hai Phao Laze: khau dau het dan thi dung khau con dan
    a->coin = 2000;
    check("Ca 10: mua Phao Laze thu nhat", buy_item(31, ITEM_LASER_CANNON) == 0);
    check("Ca 10: mua Phao Laze thu hai", buy_item(31, ITEM_LASER_CANNON) == 0);
    a->weapons[2].ammo = 0;
    a->weapons[3].ammo = 3;
    check("Ca 10: ban Laze dung khau con dan",
          handle_attack(31, 42, 2, msg, sizeof(msg)) == 100 &&
          a->weapons[2].ammo == 0 && a->weapons[3].ammo == 2);

    // Khong can ban tin broadcast: truyen NULL van tinh sat thuong binh thuong
    int hp_before = b->hp;
    check("Ca 10: handle_attack voi out_broadcast_msg == NULL",
          handle_attack(31, 42, 1, NULL, 0) == 10 && b->hp == hp_before - 10);

    destroy_match(m->match_id);
    report_case("Ca 10: Giap, chon vu khi & het ten lua", fails_before);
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
          buy_item(10, ITEM_AMMO_30MM) == 0);      // Theo de: 100c/thung 50 vien -> 100 vien 30mm
    check("Ca 3: buy_item(10, ITEM_LASER_CANNON) == 0",
          buy_item(10, ITEM_LASER_CANNON) == 0);   // Theo de: Phao Laze 1000c, Dam=100 (chua co nguon)
    check("Ca 3: buy_item(10, ITEM_LASER_BATTERY) == 0",
          buy_item(10, ITEM_LASER_BATTERY) == 0);  // Theo de: Bo nguon Laze 100c cho 10 lan ban
    check("Ca 3: buy_item(10, ITEM_MISSILE) == 0",
          buy_item(10, ITEM_MISSILE) == 0);        // Theo de: Ten lua 2000c, Dam=800 (1 qua)
    check("Ca 3: s10->coin == 300 && s10->weapon_count == 3",
          s10->coin == 300 && s10->weapon_count == 3);
    printf("[%s] Ca 3: Mua Dan 30mm, Phao Laze, Nguon Laze, Ten lua thanh cong\n",
           fail_count == fails_before ? "PASS" : "FAIL");

    // Ca 4: Mua giap & kiem tra gioi han 2 slot giap
    fails_before = fail_count;
    s20->coin = 5000;
    check("Ca 4: buy_item(20, ITEM_BASIC_ARMOR) == 0",
          buy_item(20, ITEM_BASIC_ARMOR) == 0);    // Theo de: Giap co ban 1000c, Armor 500
    check("Ca 4: buy_item(20, ITEM_HEAVY_ARMOR) == 0",
          buy_item(20, ITEM_HEAVY_ARMOR) == 0);    // Theo de: Giap tang cuong 2000c, Armor 1500
    check("Ca 4: buy_item(20, ITEM_BASIC_ARMOR) == -5",
          buy_item(20, ITEM_BASIC_ARMOR) == -5);   // Day 2 slot giap (500 & 1500), giap co ban 500 khong thay the duoc
    // Theo de: tong 2 lop giap = 500 + 1500 = 2000 Armor; con lai 5000 - 1000 - 2000 = 2000 Coin
    check("Ca 4: s20->armor == 2000 && s20->coin == 2000",
          s20->armor == 2000 && s20->coin == 2000);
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
    // Theo de: Ten lua Dam=800, Phao Laze Dam=100; s20 dang co 2000 Armor (500 + 1500) va 1000 HP.
    // Ban 2 qua Ten lua (2 * 800 = 1600 DMG) + 4 phat Phao Laze (4 * 100 = 400 DMG) -> vo sach 2000 Armor, HP van 1000.
    fails_before = fail_count;
    for (int i = 0; i < 2; i++) {
        if (s10->weapons[2].ammo == 0) {
            s10->coin = 2000;
            buy_item(10, ITEM_MISSILE);
        }
        char label[96];
        snprintf(label, sizeof(label),
                 "Ca 6: handle_attack(10, 20, 3) lan %d == 800 (Ten lua)", i + 1);
        check(label, handle_attack(10, 20, 3, broadcast, sizeof(broadcast)) == 800);
        if (i == 0) {
            check("Ca 6: Ten lua xuyen lop giap thu nhat",
                  s20->armors[0].armor_points == 0 && s20->armors[1].armor_points == 1200);
        }
    }
    for (int i = 0; i < 4; i++) {
        char label[96];
        snprintf(label, sizeof(label),
                 "Ca 6: handle_attack(10, 20, 2) pha giap lan %d == 100 (Laze)", i + 1);
        check(label, handle_attack(10, 20, 2, broadcast, sizeof(broadcast)) == 100);
    }
    check("Ca 6: s20->armor == 0 && s20->hp == 1000",
          s20->armor == 0 && s20->hp == 1000);
    // Theo de: Phao Laze Dam=100 -> het giap nen tru thang 100 vao HP con 900
    check("Ca 6: handle_attack(10, 20, 2) == 100",
          handle_attack(10, 20, 2, broadcast, sizeof(broadcast)) == 100);
    check("Ca 6: s20->hp == 900", s20->hp == 900);
    // Theo de: Sua tau 1 Coin/1 HP -> sua 100 HP ton 100 Coin
    int coin_pre_repair = s20->coin;
    check("Ca 6: repair_ship(20, 100) == 100", repair_ship(20, 100) == 100);
    check("Ca 6: s20->hp == 1000 && s20->coin == coin_pre_repair - 100",
          s20->hp == 1000 && s20->coin == coin_pre_repair - 100);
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

    test_combat_error_codes();
    test_combat_armor_and_weapons();

    printf("------------------------------------------------------------\n");
    printf("Tong ket test_engine: %d PASS, %d FAIL\n", pass_count, fail_count);
    if (fail_count == 0) {
        printf("\n[SUCCESS] HOAN THANH 100%% THUAT TOAN GAME ENGINE!\n");
    }
    return fail_count ? 1 : 0;
}
