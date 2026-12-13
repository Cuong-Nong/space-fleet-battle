#include "team.h"
#include "session.h"

#include <stdio.h>

static int pass_count;
static int fail_count;

static void check(const char *name, int condition) {
    if (condition) {
        pass_count++;
        printf("[PASS] %s\n", name);
    } else {
        fail_count++;
        printf("[FAIL] %s\n", name);
    }
}

int main(void) {
    printf("============================================================\n");
    printf("   KIEM THU MODULE TEAM (TEST TEAM)\n");
    printf("============================================================\n");

    session_init_all();
    team_init_all();
    session_open(10);
    session_open(11);
    session_open(12);
    sessions[10].is_logged_in = 1;
    sessions[11].is_logged_in = 1;
    sessions[12].is_logged_in = 1;

    int team_id = team_create(10, "Alpha");
    check("team_create tao thanh cong va tra team_id", team_id > 0);
    check("team_create dat doi truong thanh fd 10",
          team_id > 0 && team_is_leader(team_id, 10));
    check("team_create gioi han thanh vien dau tien",
          team_id > 0 && teams[team_find_by_id(team_id)].member_count == 1);
    check("team_add_member them thanh vien thu hai",
          team_id > 0 && team_add_member(team_id, 11) == 0);
    check("team_add_member them thanh vien thu ba",
          team_id > 0 && team_add_member(team_id, 12) == 0);
    check("team_is_member nhan dien thanh vien",
          team_id > 0 && team_is_member(team_id, 11));
    check("team_remove_member loai thanh vien",
          team_id > 0 && team_remove_member(team_id, 11) == 0);
    check("team_remove_member cap nhat session",
          sessions[11].team_id == -1);
    check("team_delete chi huy duoc doi",
          team_id > 0 && team_delete(team_id) == 0);
    check("team_delete xoa khoi danh sach", team_get_count() == 0);

    printf("------------------------------------------------------------\n");
    printf("Tong ket test_team: %d PASS, %d FAIL\n",
           pass_count, fail_count);
    return fail_count == 0 ? 0 : 1;
}
