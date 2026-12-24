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

// Ca 11: Het coin, tran 4 phao / 4 ten lua, nguon Laze va ma vat pham la trong Shop
static void test_shop_limits(void) {
    int fails_before = fail_count;
    char label[96];
    int team900[] = {32, 33};
    int team1000[] = {43};
    Match *m = create_match(900, team900, 2, 1000, team1000, 1);
    check("Ca 11: tao tran 2v1", m != NULL);
    if (m == NULL) {
        report_case("Ca 11: Gioi han Shop & het coin", fails_before);
        return;
    }
    Spaceship *s = ship_of(32);
    Spaceship *mate = ship_of(33);

    // 0 coin: moi vat pham deu tra -2 va khong thay doi trang bi
    s->coin = 0;
    for (int item = ITEM_AMMO_30MM; item <= ITEM_HEAVY_ARMOR; item++) {
        snprintf(label, sizeof(label), "Ca 11: 0 coin mua vat pham %d -> -2", item);
        check(label, buy_item(32, item) == -2);
    }
    check("Ca 11: het coin khong thay doi trang bi",
          s->weapon_count == 1 && s->armor_count == 0 && s->weapons[0].ammo == 50);

    // Vua du coin: thung dan 30mm 100c -> con 0 coin, +50 vien
    s->coin = 100;
    check("Ca 11: du dung 100c mua thung dan 30mm",
          buy_item(32, ITEM_AMMO_30MM) == 0 && s->coin == 0 && s->weapons[0].ammo == 100);

    s->coin = 100;
    check("Ca 11: mua Nguon Laze khi chua co Phao Laze -> -3",
          buy_item(32, ITEM_LASER_BATTERY) == -3 && s->coin == 100);

    // Theo de: toi da 4 phao (Phao 30mm mac dinh + 3 Phao Laze)
    s->coin = 4000;
    for (int i = 0; i < 3; i++) {
        snprintf(label, sizeof(label), "Ca 11: mua Phao Laze thu %d", i + 1);
        check(label, buy_item(32, ITEM_LASER_CANNON) == 0);
    }
    check("Ca 11: phao thu 5 -> -4, khong tru coin",
          buy_item(32, ITEM_LASER_CANNON) == -4 && s->coin == 1000 && s->weapon_count == 4);

    // Nguon Laze nap vao khau Laze it dan nhat
    s->weapons[1].ammo = 7;
    s->weapons[2].ammo = 0;
    s->weapons[3].ammo = 4;
    s->coin = 100;
    check("Ca 11: Nguon Laze nap cho khau it dan nhat",
          buy_item(32, ITEM_LASER_BATTERY) == 0 && s->weapons[1].ammo == 7 &&
          s->weapons[2].ammo == 10 && s->weapons[3].ammo == 4 && s->coin == 0);

    // Theo de: toi da 4 ten lua, gop chung mot o vu khi
    mate->coin = 10000;
    for (int i = 0; i < 4; i++) {
        snprintf(label, sizeof(label), "Ca 11: mua Ten lua thu %d", i + 1);
        check(label, buy_item(33, ITEM_MISSILE) == 0);
    }
    check("Ca 11: 4 Ten lua nam chung mot o vu khi",
          mate->weapon_count == 2 && mate->weapons[1].id == 3 && mate->weapons[1].ammo == 4);
    check("Ca 11: Ten lua thu 5 -> -4, khong tru coin",
          buy_item(33, ITEM_MISSILE) == -4 && mate->coin == 2000);

    check("Ca 11: ma vat pham 0 -> -6", buy_item(33, 0) == -6);
    check("Ca 11: ma vat pham 7 -> -6", buy_item(33, 7) == -6);
    check("Ca 11: ma vat pham sai khong tru coin", mate->coin == 2000);

    check("Ca 11: fd khong o tran nao -> -1", buy_item(98, ITEM_AMMO_30MM) == -1);
    mate->is_dead = true;
    check("Ca 11: tau da ha khong mua duoc -> -1",
          buy_item(33, ITEM_AMMO_30MM) == -1 && mate->coin == 2000);

    destroy_match(m->match_id);
    report_case("Ca 11: Gioi han Shop & het coin", fails_before);
}

// Ca 12: Thay lop giap yeu nhat & Sua tau (tran 1000 HP, thieu coin, tau bi ha)
static void test_armor_replace_and_repair(void) {
    int fails_before = fail_count;
    int team1100[] = {34};
    int team1200[] = {44};
    Match *m = create_match(1100, team1100, 1, 1200, team1200, 1);
    check("Ca 12: tao tran 1v1", m != NULL);
    if (m == NULL) {
        report_case("Ca 12: Thay giap & Sua tau", fails_before);
        return;
    }
    Spaceship *s = ship_of(34);

    // Giap tang cuong 1500 + Giap co ban bi danh con 100 -> Giap tang cuong moi thay lop yeu nhat
    s->coin = 5000;
    check("Ca 12: lap Giap tang cuong", buy_item(34, ITEM_HEAVY_ARMOR) == 0);
    check("Ca 12: lap Giap co ban", buy_item(34, ITEM_BASIC_ARMOR) == 0);
    s->armors[1].armor_points = 100;
    s->armor = 1600;
    check("Ca 12: Giap tang cuong thay lop con 100 diem",
          buy_item(34, ITEM_HEAVY_ARMOR) == 0 && s->armor_count == 2 &&
          s->armors[1].id == 2 && s->armors[1].armor_points == 1500 &&
          s->armor == 3000 && s->coin == 0);
    s->coin = 1000;
    check("Ca 12: Giap co ban khong thay duoc 2 lop 1500 -> -5",
          buy_item(34, ITEM_BASIC_ARMOR) == -5 && s->coin == 1000 && s->armor == 3000);

    check("Ca 12: sua 0 HP -> -1", repair_ship(34, 0) == -1);
    check("Ca 12: sua so HP am -> -1", repair_ship(34, -50) == -1);

    s->coin = 500;
    check("Ca 12: day HP thi sua tra 0, khong tru coin",
          repair_ship(34, 100) == 0 && s->hp == 1000 && s->coin == 500);

    // Theo de: 1 Coin = 1 HP, khong vuot max_hp 1000
    s->hp = 900;
    check("Ca 12: xin sua 500 khi thieu 100 HP -> chi sua 100",
          repair_ship(34, 500) == 100 && s->hp == 1000 && s->coin == 400);

    s->hp = 500;
    s->coin = 50;
    check("Ca 12: con 50 coin -> chi sua 50 HP",
          repair_ship(34, 300) == 50 && s->hp == 550 && s->coin == 0);
    check("Ca 12: 0 coin khi thieu HP -> -2",
          repair_ship(34, 10) == -2 && s->hp == 550);

    check("Ca 12: fd khong o tran nao -> -1", repair_ship(97, 10) == -1);
    s->coin = 100;
    s->hp = 0;
    s->is_dead = true;
    check("Ca 12: tau da ha khong sua duoc -> -1",
          repair_ship(34, 10) == -1 && s->hp == 0 && s->coin == 100);

    destroy_match(m->match_id);
    report_case("Ca 12: Thay giap & Sua tau", fails_before);
}

static int write_text_file(const char *path, const char *content) {
    FILE *f = fopen(path, "w");
    if (f == NULL) {
        return -1;
    }
    fputs(content, f);
    fclose(f);
    return 0;
}

/* Nap file chi co 1 cau hoi, tha ruong va kiem tra loai ruong + tien thuong */
static void check_single_question_reward(int match_id, const char *line,
                                         const char *type_name, int reward) {
    const char *path = "test_questions_tmp.txt";
    char label[128];
    char msg[512];

    snprintf(label, sizeof(label), "Ca 13: ruong %s thuong %d coin", type_name, reward);
    if (write_text_file(path, line) != 0 || load_questions(path) != 1 ||
        spawn_random_chest(match_id, msg, sizeof(msg)) != 0) {
        check(label, 0);
        return;
    }
    Chest *c = get_match_chest(match_id);
    check(label, c != NULL && strcmp(c->type_name, type_name) == 0 &&
                 c->reward_coin == reward && c->is_active && !c->is_opened);
}

// Ca 13: Nap file cau hoi, loai ruong, tra loi sai / dung / mo lai va nguoi khong hop le
static void test_chest_questions_and_answers(void) {
    int fails_before = fail_count;
    const char *path = "test_questions_tmp.txt";
    char msg[512];

    check("Ca 13: file cau hoi khong ton tai -> -1",
          load_questions("data/khong_ton_tai.txt") == -1);

    // Dong trong, dong thieu truong va dong CRLF: chi nap 3 cau hop le
    check("Ca 13: tao file cau hoi tam",
          write_text_file(path, "\n1|VANG|Cau vang?|Dap An\nthieu-truong|BAC\n"
                                "2|BAC|Cau bac?|b\r\n3|DONG|Cau dong?|c\n") == 0);
    check("Ca 13: bo dong trong / thieu truong, nap 3 cau", load_questions(path) == 3);

    int team1300[] = {35};
    int team1400[] = {45};
    Match *m = create_match(1300, team1300, 1, 1400, team1400, 1);
    check("Ca 13: tao tran 1v1", m != NULL);
    if (m == NULL) {
        remove(path);
        report_case("Ca 13: Cau hoi & tra loi ruong kho bau", fails_before);
        return;
    }
    Spaceship *a = ship_of(35);
    Spaceship *b = ship_of(45);

    check("Ca 13: chua tha ruong -> -2",
          handle_chest_answer(35, "Dap An", msg, sizeof(msg)) == -2);

    // Theo de: Ruong Dong 100, Bac 500, Vang 2000 coin; loai la tinh nhu Dong
    check_single_question_reward(m->match_id, "4|DONG|Cau dong?|c\n", "DONG", CHEST_BRONZE);
    check_single_question_reward(m->match_id, "5|LA|Cau loai la?|d\n", "LA", CHEST_BRONZE);
    check_single_question_reward(m->match_id, "6|BAC|Cau bac?|b\n", "BAC", CHEST_SILVER);
    check_single_question_reward(m->match_id, "7|VANG|Cau vang?|Dap An\n", "VANG", CHEST_GOLD);

    check("Ca 13: dap an NULL -> -1", handle_chest_answer(35, NULL, msg, sizeof(msg)) == -1);
    check("Ca 13: fd khong o tran nao -> -1",
          handle_chest_answer(96, "Dap An", msg, sizeof(msg)) == -1);
    check("Ca 13: tra loi sai -> 0, khong cong coin",
          handle_chest_answer(35, "sai roi", msg, sizeof(msg)) == 0 && a->coin == 0);
    check("Ca 13: tra loi sai khong dong ruong",
          get_match_chest(m->match_id)->is_active);
    // Dap an duoc bo khoang trang dau/cuoi va so sanh khong phan biet hoa thuong
    check("Ca 13: '  dAP an \\t' mo duoc Ruong Vang",
          handle_chest_answer(35, "  dAP an \t", msg, sizeof(msg)) == CHEST_GOLD &&
          a->coin == CHEST_GOLD);
    check("Ca 13: ban tin mo ruong ghi +2000 Coin", strstr(msg, "+2000 Coin") != NULL);
    check("Ca 13: ruong da mo -> -2",
          handle_chest_answer(45, "Dap An", msg, sizeof(msg)) == -2 && b->coin == 0);

    check("Ca 13: tha ruong moi", spawn_random_chest(m->match_id, msg, sizeof(msg)) == 0);
    b->is_dead = true;
    check("Ca 13: tau da ha khong mo ruong -> -1",
          handle_chest_answer(45, "Dap An", msg, sizeof(msg)) == -1 && b->coin == 0);

    check("Ca 13: tha ruong cho tran khong ton tai -> -1",
          spawn_random_chest(-1, msg, sizeof(msg)) == -1);
    check("Ca 13: file rong -> 0 cau hoi",
          write_text_file(path, "") == 0 && load_questions(path) == 0);
    check("Ca 13: khong co cau hoi thi khong tha ruong -> -1",
          spawn_random_chest(m->match_id, msg, sizeof(msg)) == -1);

    remove(path);
    check("Ca 13: nap lai data/questions.txt", load_questions("data/questions.txt") > 0);
    destroy_match(m->match_id);
    report_case("Ca 13: Cau hoi & tra loi ruong kho bau", fails_before);
}

// Ca 14: Tham so tao tran sai, tran 3v3, gioi han MAX_MATCHES va het o ruong
static void test_match_limits(void) {
    int fails_before = fail_count;
    int one[] = {70};
    int four[] = {71, 72, 73, 74};

    check("Ca 14: doi 1 khong co nguoi -> NULL", create_match(1, one, 0, 2, one, 1) == NULL);
    check("Ca 14: doi 1 vuot TEAM_SIZE -> NULL", create_match(1, four, 4, 2, one, 1) == NULL);
    check("Ca 14: doi 2 khong co nguoi -> NULL", create_match(1, one, 1, 2, one, 0) == NULL);
    check("Ca 14: doi 2 vuot TEAM_SIZE -> NULL", create_match(1, one, 1, 2, four, 4) == NULL);

    init_spaceship(NULL, 1, 1);  // khong duoc crash
    Spaceship dummy;
    Spaceship *none = &dummy;
    check("Ca 14: fd khong o tran nao -> NULL", find_match_by_fd(12345, &none) == NULL && none == NULL);
    check("Ca 14: match_id khong ton tai -> NULL", find_match_by_id(-1) == NULL);
    destroy_match(-1);  // khong duoc crash

    Match *made[MAX_MATCHES];
    int created = 0;
    for (int i = 0; i < MAX_MATCHES; i++) {
        int t1[TEAM_SIZE] = {1000 + i * 10, 1001 + i * 10, 1002 + i * 10};
        int t2[TEAM_SIZE] = {1005 + i * 10, 1006 + i * 10, 1007 + i * 10};
        made[i] = create_match(5000 + 2 * i, t1, TEAM_SIZE, 5001 + 2 * i, t2, TEAM_SIZE);
        if (made[i] != NULL) {
            created++;
        }
    }
    check("Ca 14: tao du MAX_MATCHES tran 3v3", created == MAX_MATCHES);
    if (created != MAX_MATCHES) {
        for (int i = 0; i < MAX_MATCHES; i++) {
            if (made[i] != NULL) destroy_match(made[i]->match_id);
        }
        report_case("Ca 14: Gioi han tran dau & o ruong", fails_before);
        return;
    }
    check("Ca 14: tran 3v3 co 6 tau", made[0]->ship_count == MAX_SHIPS_PER_MATCH);
    check("Ca 14: tran thu MAX_MATCHES + 1 bi tu choi",
          create_match(9001, one, 1, 9002, one, 1) == NULL);

    // Moi tran dang chay giu mot o ruong; ma tran la khong con o trong
    int bound = 0;
    for (int i = 0; i < MAX_MATCHES; i++) {
        if (get_match_chest(made[i]->match_id) != NULL) {
            bound++;
        }
    }
    check("Ca 14: moi tran dang chay co o ruong", bound == MAX_MATCHES);
    check("Ca 14: het o ruong -> NULL", get_match_chest(999999) == NULL);
    destroy_match(made[0]->match_id);
    check("Ca 14: o ruong cua tran da huy duoc dung lai", get_match_chest(999999) != NULL);

    for (int i = 1; i < MAX_MATCHES; i++) {
        destroy_match(made[i]->match_id);
    }
    report_case("Ca 14: Gioi han tran dau & o ruong", fails_before);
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
    test_shop_limits();
    test_armor_replace_and_repair();
    test_chest_questions_and_answers();
    test_match_limits();

    printf("------------------------------------------------------------\n");
    printf("Tong ket test_engine: %d PASS, %d FAIL\n", pass_count, fail_count);
    if (fail_count == 0) {
        printf("\n[SUCCESS] HOAN THANH 100%% THUAT TOAN GAME ENGINE!\n");
    }
    return fail_count ? 1 : 0;
}
