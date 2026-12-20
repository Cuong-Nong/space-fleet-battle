#include "logger.h"

#include <stdio.h>
#include <time.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <errno.h>

// Theo bài giảng mục 3.4: dùng pthread_mutex_t với PTHREAD_MUTEX_INITIALIZER để đồng bộ vùng ghi log chung
static pthread_mutex_t log_mutex = PTHREAD_MUTEX_INITIALIZER;

/*
 * Ghi log ra đồng thời màn hình stdout và file logs/server.log.
 * Định dạng dòng log: [YYYY-MM-DD HH:MM:SS] [LEVEL] message
 */
void log_event(const char *level, const char *message) {
    if (level == NULL) {
        level = "INFO";
    }
    if (message == NULL) {
        message = "";
    }

    /*
     * 1. Lấy thời gian hiện tại và định dạng chuỗi.
     * [ngoài bài giảng] Dùng time(), localtime_r() (bản an toàn đa luồng thay cho localtime()),
     * và strftime() để gắn nhãn thời gian như bài tập 2.5 yêu cầu.
     */
    time_t now = time(NULL);
    struct tm tm_buf;
    localtime_r(&now, &tm_buf);

    char time_str[32];
    strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm_buf);

    // Theo bài giảng mục 3.4: khóa mutex trước khi vào vùng găng (stdout và file log)
    pthread_mutex_lock(&log_mutex);

    /* 3. In ra màn hình console (stdout) */
    printf("[%s] [%s] %s\n", time_str, level, message);
    fflush(stdout);

    // [ngoài bài giảng] Tự động tạo thư mục logs/ bằng mkdir() nếu chưa có; bỏ qua lỗi EEXIST
    if (mkdir("logs", 0755) == -1) {
        if (errno != EEXIST) {
            /* Bỏ qua nếu đã tồn tại, nếu lỗi khác thì vẫn tiếp tục ghi stdout */
        }
    }

    // [ngoài bài giảng] Ghi nối vào file logs/server.log bằng fopen/fprintf/fflush/fclose (phục vụ bài tập 2.5)
    FILE *fp = fopen("logs/server.log", "a");
    if (fp != NULL) {
        fprintf(fp, "[%s] [%s] %s\n", time_str, level, message);
        fflush(fp);
        fclose(fp);
    }

    // Theo bài giảng mục 3.4: mở khóa mutex sau khi kết thúc vùng găng
    pthread_mutex_unlock(&log_mutex);
}
