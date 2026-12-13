#include "chest.h"
#include "game_logic.h"
#include "logger.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>

typedef struct {
    int id;
    char type_name[16];
    int reward_coin;
    char question[256];
    char answer[64];
} QuestionEntry;

typedef struct {
    int match_id;
    Chest chest;
    pthread_mutex_t lock;
} MatchChestSlot;

static QuestionEntry question_bank[MAX_QUESTIONS];
static int question_count = 0;

static MatchChestSlot chest_slots[MAX_MATCHES];
static pthread_once_t slots_init_once = PTHREAD_ONCE_INIT;

static void init_chest_slots(void) {
    for (int i = 0; i < MAX_MATCHES; i++) {
        chest_slots[i].match_id = 0;
        memset(&chest_slots[i].chest, 0, sizeof(Chest));
        pthread_mutex_init(&chest_slots[i].lock, NULL);
    }
    srand((unsigned int)time(NULL));
}

static MatchChestSlot* get_or_bind_slot(int match_id) {
    pthread_once(&slots_init_once, init_chest_slots);

    for (int i = 0; i < MAX_MATCHES; i++) {
        if (chest_slots[i].match_id == match_id) {
            return &chest_slots[i];
        }
    }
    for (int i = 0; i < MAX_MATCHES; i++) {
        if (chest_slots[i].match_id == 0 || !find_match_by_id(chest_slots[i].match_id)) {
            chest_slots[i].match_id = match_id;
            memset(&chest_slots[i].chest, 0, sizeof(Chest));
            return &chest_slots[i];
        }
    }
    return NULL;
}

static void trim_whitespace(char *str) {
    char *start = str;
    while (isspace((unsigned char)*start)) start++;
    if (start != str) {
        memmove(str, start, strlen(start) + 1);
    }
    size_t len = strlen(str);
    while (len > 0 && isspace((unsigned char)str[len - 1])) {
        str[--len] = '\0';
    }
}

int load_questions(const char *filepath) {
    FILE *f = fopen(filepath, "r");
    if (!f) {
        LOG_ERROR("Khong the mo file cau hoi: %s", filepath);
        return -1;
    }

    question_count = 0;
    char line[512];
    while (fgets(line, sizeof(line), f) && question_count < MAX_QUESTIONS) {
        line[strcspn(line, "\r\n")] = '\0';
        if (strlen(line) == 0) continue;

        char *tok_id   = strtok(line, "|");
        char *tok_type = strtok(NULL, "|");
        char *tok_q    = strtok(NULL, "|");
        char *tok_ans  = strtok(NULL, "|");

        if (tok_id && tok_type && tok_q && tok_ans) {
            QuestionEntry *q = &question_bank[question_count];
            q->id = atoi(tok_id);
            strncpy(q->type_name, tok_type, sizeof(q->type_name) - 1);
            q->type_name[sizeof(q->type_name) - 1] = '\0';
            strncpy(q->question, tok_q, sizeof(q->question) - 1);
            q->question[sizeof(q->question) - 1] = '\0';
            strncpy(q->answer, tok_ans, sizeof(q->answer) - 1);
            q->answer[sizeof(q->answer) - 1] = '\0';

            if (strcmp(tok_type, "VANG") == 0) q->reward_coin = CHEST_GOLD;
            else if (strcmp(tok_type, "BAC") == 0) q->reward_coin = CHEST_SILVER;
            else q->reward_coin = CHEST_BRONZE;

            question_count++;
        }
    }
    fclose(f);
    LOG_INFO("Da nap %d cau hoi kho bau tu %s", question_count, filepath);
    return question_count;
}

int spawn_random_chest(int match_id, char *out_broadcast_msg, size_t msg_size) {
    Match *m = find_match_by_id(match_id);
    if (!m || question_count <= 0) return -1;

    MatchChestSlot *slot = get_or_bind_slot(match_id);
    if (!slot) return -1;

    pthread_mutex_lock(&slot->lock);
    int idx = rand() % question_count;
    QuestionEntry *q = &question_bank[idx];

    slot->chest.id = q->id;
    strncpy(slot->chest.type_name, q->type_name, sizeof(slot->chest.type_name) - 1);
    slot->chest.reward_coin = q->reward_coin;
    strncpy(slot->chest.question, q->question, sizeof(slot->chest.question) - 1);
    strncpy(slot->chest.answer, q->answer, sizeof(slot->chest.answer) - 1);
    slot->chest.is_active = true;
    slot->chest.is_opened = false;

    if (out_broadcast_msg && msg_size > 0) {
        snprintf(out_broadcast_msg, msg_size,
                 "[CHEST] Ruong %s (%d Coin) xuat hien! Cau hoi: %s",
                 slot->chest.type_name, slot->chest.reward_coin, slot->chest.question);
    }
    LOG_INFO("[Match #%d] Tha Ruong %s (%dc) - ID #%d",
             match_id, slot->chest.type_name, slot->chest.reward_coin, slot->chest.id);
    pthread_mutex_unlock(&slot->lock);

    return 0;
}

int handle_chest_answer(int fd, const char *player_answer, char *out_broadcast_msg, size_t msg_size) {
    if (!player_answer) return -1;

    Spaceship *ship = NULL;
    Match *m = find_match_by_fd(fd, &ship);
    if (!m || !ship || ship->is_dead) {
        return -1;
    }

    MatchChestSlot *slot = get_or_bind_slot(m->match_id);
    if (!slot) return -2;

    char clean_ans[64];
    strncpy(clean_ans, player_answer, sizeof(clean_ans) - 1);
    clean_ans[sizeof(clean_ans) - 1] = '\0';
    trim_whitespace(clean_ans);

    pthread_mutex_lock(&slot->lock);

    if (!slot->chest.is_active || slot->chest.is_opened) {
        pthread_mutex_unlock(&slot->lock);
        return -2;
    }

    if (strcasecmp(clean_ans, slot->chest.answer) == 0) {
        slot->chest.is_opened = true;
        slot->chest.is_active = false;
        int reward = slot->chest.reward_coin;
        ship->coin += reward;

        if (out_broadcast_msg && msg_size > 0) {
            snprintf(out_broadcast_msg, msg_size,
                     "[CHEST] Nguoi choi FD %d (Team %d) mo thanh cong Ruong %s (+%d Coin)!",
                     fd, ship->team_id, slot->chest.type_name, reward);
        }
        LOG_INFO("[Match #%d] FD %d mo Ruong %s thanh cong (+%dc, tong %dc)",
                 m->match_id, fd, slot->chest.type_name, reward, ship->coin);

        pthread_mutex_unlock(&slot->lock);
        return reward;
    }

    pthread_mutex_unlock(&slot->lock);
    return 0;
}

Chest* get_match_chest(int match_id) {
    MatchChestSlot *slot = get_or_bind_slot(match_id);
    return slot ? &slot->chest : NULL;
}