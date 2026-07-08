#include "access_log.h"
#include <cstdio>
#include <ctime>
#include <cstring>

#define LOG_FILE "/sharefs/access_log.csv"
#define TIME_BASE_FILE "/sharefs/time_base.txt"
#define LOG_TIMEZONE_OFFSET_SEC (8 * 3600)

static time_t g_base_epoch = 0;
static time_t g_start_tick = 0;

static void format_time_string(char *buf, int buf_size)
{
    time_t now_tick = time(nullptr);

    time_t event_time;

        if (g_base_epoch > 0)
    {
        event_time = g_base_epoch + (now_tick - g_start_tick);
    }
    else
    {
        event_time = now_tick;
    }

    // RT-Smart 这里默认按 UTC 显示，所以手动转换为北京时间/CST
    event_time += LOG_TIMEZONE_OFFSET_SEC;

    struct tm *tm_info = localtime(&event_time);

    if (tm_info == nullptr)
    {
        snprintf(buf, buf_size, "TIME_ERROR");
        return;
    }

    strftime(buf, buf_size, "%Y-%m-%d %H:%M:%S", tm_info);
}

void access_log_init(void)
{
    g_start_tick = time(nullptr);

    FILE *tfp = fopen(TIME_BASE_FILE, "r");
    if (tfp != nullptr)
    {
        long long base = 0;
        if (fscanf(tfp, "%lld", &base) == 1)
        {
            g_base_epoch = (time_t)base;
            printf("[LOG] time base loaded: %lld\n", base);
        }
        else
        {
            printf("[LOG] read time base failed, use system time\n");
        }
        fclose(tfp);
    }
    else
    {
        printf("[LOG] no time_base.txt, use system time\n");
    }

    FILE *fp = fopen(LOG_FILE, "a");
    if (fp == nullptr)
    {
        printf("[LOG] open %s failed\n", LOG_FILE);
        return;
    }

    fclose(fp);
}

void access_log_write(const char *name, const char *result, const char *action, float score)
{
    FILE *fp = fopen(LOG_FILE, "a");
    if (fp == nullptr)
    {
        printf("[LOG] open %s failed\n", LOG_FILE);
        return;
    }

    char time_str[32];
    format_time_string(time_str, sizeof(time_str));

    fprintf(fp, "%s,%s,%s,%s,%.2f\n", time_str, name, result, action, score);
    fclose(fp);

    printf("[LOG] saved: %s, %s, %s, %s, score=%.2f\n",
           time_str, name, result, action, score);
}
