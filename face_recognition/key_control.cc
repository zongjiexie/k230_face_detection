#include "key_control.h"

#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/time.h>

#define KEY_ROW_PIN 28
#define KEY_COL_PIN 18
#define KEY2_COL_PIN 19
#define KEY3_COL_PIN 33
#define KEY2_LONG_PRESS_MS 2000

#define GPIO_DM_OUTPUT           _IOW('G', 0, int)
#define GPIO_DM_INPUT_PULL_UP    _IOW('G', 2, int)
#define GPIO_WRITE_LOW           _IOW('G', 4, int)
#define GPIO_READ_VALUE          _IOW('G', 12, int)

typedef struct kd_pin_mode
{
    unsigned short pin;
    unsigned short mode;
} pin_mode_t;

static int g_key_fd = -1;
static int g_last_stable_state = 0;
/*
 * 0 = 未按下
 * 1 = 已按下
 */

static int gpio_read_value(int fd, int pin)
{
    pin_mode_t mode;
    mode.pin = pin;
    mode.mode = 0;

    if (ioctl(fd, GPIO_READ_VALUE, &mode) != 0)
    {
        perror("[KEY] read value failed");
        return -1;
    }

    return mode.mode;
}

int key_init(void)
{
    pin_mode_t mode;

    if (g_key_fd >= 0)
    {
        return 0;
    }

    g_key_fd = open("/dev/gpio", O_RDWR);
    if (g_key_fd < 0)
    {
        perror("[KEY] open /dev/gpio failed");
        return -1;
    }

    /*
     * KEY1 = GPIO28 行线 + GPIO18 列线
     * GPIO28 输出低电平
     */
    mode.pin = KEY_ROW_PIN;
    mode.mode = 0;

    if (ioctl(g_key_fd, GPIO_DM_OUTPUT, &mode) != 0)
    {
        perror("[KEY] set row output failed");
        close(g_key_fd);
        g_key_fd = -1;
        return -1;
    }

    mode.pin = KEY_ROW_PIN;
    mode.mode = 0;

    if (ioctl(g_key_fd, GPIO_WRITE_LOW, &mode) != 0)
    {
        perror("[KEY] write row low failed");
        close(g_key_fd);
        g_key_fd = -1;
        return -1;
    }

    /*
     * GPIO18 输入上拉
     */
    mode.pin = KEY_COL_PIN;
    mode.mode = 0;

    if (ioctl(g_key_fd, GPIO_DM_INPUT_PULL_UP, &mode) != 0)
    {
        perror("[KEY] set col input pullup failed");
        close(g_key_fd);
        g_key_fd = -1;
        return -1;
    }

    int value = gpio_read_value(g_key_fd, KEY_COL_PIN);
    if (value == 0)
    {
        g_last_stable_state = 1;
    }
    else
    {
        g_last_stable_state = 0;
    }

    printf("[KEY] KEY1 init success: row GPIO%d LOW, col GPIO%d INPUT_PULL_UP\n",
           KEY_ROW_PIN, KEY_COL_PIN);


    /*
     * K3 = GPIO28 row + GPIO33 column
     */
    mode.pin = KEY3_COL_PIN;
    mode.mode = 0;

    if (ioctl(g_key_fd, GPIO_DM_INPUT_PULL_UP, &mode) != 0)
    {
        perror("[KEY] set K3 col input pullup failed");
        close(g_key_fd);
        g_key_fd = -1;
        return -1;
    }

    printf("[KEY] K3 enabled: col GPIO%d INPUT_PULL_UP\n", KEY3_COL_PIN);

    return 0;
}

int key_is_pressed(void)
{
    int value;

    if (key_init() != 0)
    {
        return 0;
    }

    value = gpio_read_value(g_key_fd, KEY_COL_PIN);

    /*
     * 低电平表示按下
     */
    if (value == 0)
    {
        return 1;
    }

    return 0;
}

int key_get_press_event(void)
{
    int now_state;

    if (key_init() != 0)
    {
        return 0;
    }

    now_state = key_is_pressed();

    /*
     * 状态变化后做 30ms 防抖
     */
    if (now_state != g_last_stable_state)
    {
        usleep(30 * 1000);

        now_state = key_is_pressed();

        if (now_state != g_last_stable_state)
        {
            g_last_stable_state = now_state;

            if (now_state == 1)
            {
                printf("[KEY] KEY1 press event\n");
                return 1;
            }
            else
            {
                printf("[KEY] KEY1 released\n");
                return 0;
            }
        }
    }

    return 0;
}


static int g_key2_last_pressed = 0;
static int g_key2_long_reported = 0;
static long long g_key2_press_start_ms = 0;

static long long key_get_time_ms_local(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000LL + tv.tv_usec / 1000;
}

static int key2_read_pressed_raw(void)
{
    int value;
    if (g_key_fd < 0) return 0;
    value = gpio_read_value(g_key_fd, KEY2_COL_PIN);
    if (value == 0) return 1;
    return 0;
}

int key2_is_pressed(void)
{
    return key2_read_pressed_raw();
}

int key2_get_long_press_event(void)
{
    int pressed = key2_is_pressed();
    long long now_ms = key_get_time_ms_local();
    if (pressed && !g_key2_last_pressed) {
        g_key2_press_start_ms = now_ms;
        g_key2_long_reported = 0;
    }
    if (pressed && !g_key2_long_reported) {
        if (now_ms - g_key2_press_start_ms >= KEY2_LONG_PRESS_MS) {
            g_key2_long_reported = 1;
            g_key2_last_pressed = pressed;
            return 1;
        }
    }
    if (!pressed) {
        g_key2_press_start_ms = 0;
        g_key2_long_reported = 0;
    }
    g_key2_last_pressed = pressed;
    return 0;
}

void key_close(void)
{
    if (g_key_fd >= 0)
    {
        close(g_key_fd);
        g_key_fd = -1;
    }
}

/* ============================================================
 * K3 detection (GPIO28 row + GPIO33 column)
 * Short press, one-shot, 30ms debounce
 * ============================================================ */

static int g_key3_last_stable_state = 0;

int key3_get_press_event(void)
{
    int now_state;

    if (g_key_fd < 0) return 0;

    int value = gpio_read_value(g_key_fd, KEY3_COL_PIN);
    now_state = (value == 0) ? 1 : 0;

    if (now_state != g_key3_last_stable_state)
    {
        usleep(30 * 1000);

        value = gpio_read_value(g_key_fd, KEY3_COL_PIN);
        now_state = (value == 0) ? 1 : 0;

        if (now_state != g_key3_last_stable_state)
        {
            g_key3_last_stable_state = now_state;

            if (now_state == 1)
            {
                printf("[KEY] K3 press event\n");
                return 1;
            }
        }
    }

    return 0;
}
