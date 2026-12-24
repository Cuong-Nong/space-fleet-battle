#ifndef COMBAT_H
#define COMBAT_H

#include <stddef.h>

int handle_attack(int attacker_fd, int target_fd, int weapon_id,
                  char *out_broadcast_msg, size_t msg_size);

int check_game_over(int match_id);

#endif
/*
 * Ma tra ve cua handle_attack():
 *   -1: khong tim thay tran / lech tran / thieu con tro tau
 *   -2: ban dong doi
 *   -3: tau da chet hoac het HP
 *   -4: khong co vu khi loai nay
 *   -5: het dan
 *   -6: tran da co nguoi thang
 *   >0: sat thuong goc (dam) da ap dung
 */
