#ifndef COMBAT_H
#define COMBAT_H

#include <stddef.h>

int handle_attack(int attacker_fd, int target_fd, int weapon_id,
                  char *out_broadcast_msg, size_t msg_size);

int check_game_over(int match_id);

int format_match_state(int match_id, char *out_buf, size_t buf_size);

int handle_player_disconnect(int fd, char *out_broadcast_msg, size_t msg_size);

#endif