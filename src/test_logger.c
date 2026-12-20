#include "logger.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LOG_TEST_THREADS 4
#define LOG_TEST_PER_THREAD 5

static void *log_worker(void *arg) {
    int tid = *(int *)arg;
    for (int i = 0; i < LOG_TEST_PER_THREAD; i++) {
        LOG_INFO("Thread %d ghi log dong %d", tid, i);
    }
    return NULL;
}

/*
 * Kiểm tra cấu trúc thời gian và nhãn log cố định:
 * "[YYYY-MM-DD HH:MM:SS] [INFO] "
 *  01234567890123456789012345678
 */
static int verify_log_format(const char *line, const char *expected_level, const char *expected_text) {
    if (line == NULL) return 0;
    size_t len = strlen(line);

    /* Độ dài tối thiểu cho "[YYYY-MM-DD HH:MM:SS] [LEVEL] " là 29 ký tự */
    if (len < 29) return 0;

    /* Kiểm tra các ký tự cố định của timestamp: [YYYY-MM-DD HH:MM:SS] */
    if (line[0] != '[') return 0;
    for (int i = 1; i <= 4; i++) if (!isdigit((unsigned char)line[i])) return 0;
    if (line[5] != '-') return 0;
    for (int i = 6; i <= 7; i++) if (!isdigit((unsigned char)line[i])) return 0;
    if (line[8] != '-') return 0;
    for (int i = 9; i <= 10; i++) if (!isdigit((unsigned char)line[i])) return 0;
    if (line[11] != ' ') return 0;
    for (int i = 12; i <= 13; i++) if (!isdigit((unsigned char)line[i])) return 0;
    if (line[14] != ':') return 0;
    for (int i = 15; i <= 16; i++) if (!isdigit((unsigned char)line[i])) return 0;
    if (line[17] != ':') return 0;
    for (int i = 18; i <= 19; i++) if (!isdigit((unsigned char)line[i])) return 0;
    if (line[20] != ']' || line[21] != ' ') return 0;

    /* Kiểm tra phần level: ví dụ [INFO] */
    char level_tag[32];
    snprintf(level_tag, sizeof(level_tag), "[%s] ", expected_level);
    if (strncmp(line + 22, level_tag, strlen(level_tag)) != 0) {
        return 0;
    }

    /* Kiểm tra chuỗi thông điệp */
    if (expected_text != NULL && strstr(line, expected_text) == NULL) {
        return 0;
    }

    return 1;
}

int main(void) {
    printf("============================================================\n");
    printf("   KIỂM THỬ MODULE LOGGER (TEST LOGGER)\n");
    printf("============================================================\n");

    /* 1. Ghi vài dòng log mẫu qua cả macro LOG_* và hàm log_event() trực tiếp */
    LOG_INFO("Khoi dong module test logger: ID=%d", 1001);
    LOG_WARN("Canh bao thu nghiem: Tai nguyen sap day (%d%%)", 85);
    LOG_ERROR("Loi he thong mo phong: Mat ket noi toi cong %d", 8080);
    log_event("INFO", "Kiem tra goi truc tiep ham log_event()");

    /* 2. Kiểm thử ghi log đa luồng để xác minh mutex trong logger.c */
    // Theo bài giảng mục 3.4: dùng pthread_create() và pthread_join() chạy nhiều luồng đồng thời
    pthread_t workers[LOG_TEST_THREADS];
    int worker_ids[LOG_TEST_THREADS];
    for (int i = 0; i < LOG_TEST_THREADS; i++) {
        worker_ids[i] = i + 1;
        if (pthread_create(&workers[i], NULL, log_worker, &worker_ids[i]) != 0) {
            printf("[FAIL] Khong tao duoc luong test logger.\n");
            return 1;
        }
    }
    for (int i = 0; i < LOG_TEST_THREADS; i++) {
        pthread_join(workers[i], NULL);
    }

    LOG_INFO("Kiem tra dong log cuoi cung: Hoan tat ghi log test");

    /* 3. [ngoài bài giảng] Đọc lại file logs/server.log bằng fopen/fgets/fclose để kiểm tra định dạng */
    FILE *fp = fopen("logs/server.log", "r");
    if (fp == NULL) {
        printf("[FAIL] Khong the mo file logs/server.log de kiem tra.\n");
        return 1;
    }

    char line_buf[1024];
    char last_line[1024] = {0};
    int direct_found = 0;
    int mt_valid_count = 0;

    while (fgets(line_buf, sizeof(line_buf), fp) != NULL) {
        /* Bỏ toàn bộ ký tự xuống dòng '\n' và '\r' ở cuối dòng */
        size_t l = strlen(line_buf);
        while (l > 0 && (line_buf[l - 1] == '\n' || line_buf[l - 1] == '\r')) {
            line_buf[--l] = '\0';
        }
        if (strstr(line_buf, "Kiem tra goi truc tiep ham log_event()") != NULL &&
            verify_log_format(line_buf, "INFO", "Kiem tra goi truc tiep ham log_event()")) {
            direct_found = 1;
        }
        if (strstr(line_buf, "ghi log dong ") != NULL &&
            verify_log_format(line_buf, "INFO", "ghi log dong ")) {
            mt_valid_count++;
        }
        strncpy(last_line, line_buf, sizeof(last_line) - 1);
        last_line[sizeof(last_line) - 1] = '\0';
    }
    fclose(fp);

    /* 4. Kiểm tra kết quả cả 3 ca: định dạng dòng cuối, log_event trực tiếp, và đa luồng */
    int is_valid = verify_log_format(last_line, "INFO", "Kiem tra dong log cuoi cung: Hoan tat ghi log test");
    int mt_ok = (mt_valid_count >= LOG_TEST_THREADS * LOG_TEST_PER_THREAD);

    if (is_valid && direct_found && mt_ok) {
        printf("[PASS] Ca 1: Dinh dang thoi gian va level hop le.\n");
        printf("[PASS] Ca 2: Goi truc tiep log_event() thanh cong.\n");
        printf("[PASS] Ca 3: Ghi log da luong an toan (%d dong hop le).\n", mt_valid_count);
        printf("       Dong cuoi doc duoc: \"%s\"\n", last_line);
        printf("============================================================\n");
        printf("Ket qua: 3/3 ca kiem thu Logger THANH CONG (PASS).\n");
        printf("============================================================\n");
        return 0;
    } else {
        printf("[FAIL] Ca kiem thu Logger that bai (format=%d, direct=%d, mt_count=%d).\n",
               is_valid, direct_found, mt_valid_count);
        printf("       Dong cuoi nhan duoc: \"%s\"\n", last_line);
        return 1;
    }
}
