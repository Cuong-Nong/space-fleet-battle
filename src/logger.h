#ifndef LOGGER_H
#define LOGGER_H

#include <stdio.h>

/*
 * Ghi log với mức độ (level) và nội dung (message).
 * Theo bài giảng mục 3.4: dùng pthread_mutex trong logger.c để đảm bảo an toàn đa luồng.
 * Tự động gắn nhãn thời gian [YYYY-MM-DD HH:MM:SS] theo yêu cầu ghi log dạng bài tập 2.5.
 */
void log_event(const char *level, const char *message);

/*
 * Các macro tiện ích định dạng chuỗi trước khi gọi log_event().
 * [ngoài bài giảng] Dùng snprintf và mở rộng GNU ##__VA_ARGS__ (cần cho lời gọi
 * không kèm tham số phụ như LOG_INFO("...")) để mọi module ghi log kiểu printf thống nhất.
 */
#define LOG_INFO(fmt, ...) do { \
    char _log_buf[512]; \
    snprintf(_log_buf, sizeof(_log_buf), fmt, ##__VA_ARGS__); \
    log_event("INFO", _log_buf); \
} while (0)

#define LOG_WARN(fmt, ...) do { \
    char _log_buf[512]; \
    snprintf(_log_buf, sizeof(_log_buf), fmt, ##__VA_ARGS__); \
    log_event("WARN", _log_buf); \
} while (0)

#define LOG_ERROR(fmt, ...) do { \
    char _log_buf[512]; \
    snprintf(_log_buf, sizeof(_log_buf), fmt, ##__VA_ARGS__); \
    log_event("ERROR", _log_buf); \
} while (0)

#endif /* LOGGER_H */
