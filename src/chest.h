#ifndef CHEST_H
#define CHEST_H

#include <stdbool.h>
#include <stddef.h>

#define MAX_QUESTIONS 64

typedef enum {
    CHEST_BRONZE = 100,
    CHEST_SILVER = 500,
    CHEST_GOLD   = 2000
} ChestReward;

typedef struct {
    int id;
    char type_name[16];
    int reward_coin;
    char question[256];
    char answer[64];
    bool is_active;
    bool is_opened;
} Chest;

int load_questions(const char *filepath);
int spawn_random_chest(int match_id, char *out_broadcast_msg, size_t msg_size);
int handle_chest_answer(int fd, const char *player_answer, char *out_broadcast_msg, size_t msg_size);
Chest* get_match_chest(int match_id);

#endif