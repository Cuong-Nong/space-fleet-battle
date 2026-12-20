#ifndef LOGGER_H
#define LOGGER_H

#include <stdio.h>
#include <stdarg.h>
#include <time.h>

static inline void _engine_log(const char *level, const char *fmt, ...) {
    time_t now = time(NULL);
    struct tm *t = localtime(&now);
    char time_buf[32];
    strftime(time_buf, sizeof(time_buf), "%Y-%m-%d %H:%M:%S", t);

    char msg_buf[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg_buf, sizeof(msg_buf), fmt, args);
    va_end(args);   

    printf("[%s] [%s] %s\n", time_buf, level, msg_buf);

    FILE *f = fopen("logs/server.log", "a");
    if (f) {
        fprintf(f, "[%s] [%s] %s\n", time_buf, level, msg_buf);
        fclose(f);
    }
}

#define LOG_INFO(...)  _engine_log("INFO", __VA_ARGS__)
#define LOG_WARN(...)  _engine_log("WARN", __VA_ARGS__)
#define LOG_ERROR(...) _engine_log("ERROR", __VA_ARGS__)

#endif