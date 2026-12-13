#ifndef COMBAT_H
#define COMBAT_H

#include <stddef.h>

int handle_attack(int attacker_fd, int target_fd, int weapon_id,
                  char *out_broadcast_msg, size_t msg_size);

int check_game_over(int match_id);

#endif