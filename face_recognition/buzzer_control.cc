#include "buzzer_control.h"

#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>

#define BUZZER_PIN 27

#define GPIO_DM_OUTPUT           _IOW('G', 0, int)
#define GPIO_WRITE_LOW           _IOW('G', 4, int)
#define GPIO_WRITE_HIGH          _IOW('G', 5, int)

typedef struct kd_pin_mode
{
    unsigned short pin;
    unsigned short mode;
} pin_mode_t;

static int g_buzzer_fd = -1;
static int g_buzzer_state = -1;

/*
 * 低电平触发蜂鸣器：
 * GPIO27 LOW  = buzzer on
 * GPIO27 HIGH = buzzer off
 */

static int buzzer_write_high_raw(void)
{
    pin_mode_t mode;

    if (g_buzzer_fd < 0)
    {
        return -1;
    }

    mode.pin = BUZZER_PIN;
    mode.mode = 1;

    if (ioctl(g_buzzer_fd, GPIO_WRITE_HIGH, &mode) != 0)
    {
        perror("[BUZZER] GPIO write high failed");
        return -1;
    }

    g_buzzer_state = 0;
    printf("[BUZZER] GPIO%d HIGH, BUZZER OFF\n", BUZZER_PIN);

    return 0;
}

int buzzer_init(void)
{
    pin_mode_t mode;

    if (g_buzzer_fd >= 0)
    {
        return 0;
    }

    g_buzzer_fd = open("/dev/gpio", O_RDWR);
    if (g_buzzer_fd < 0)
    {
        perror("[BUZZER] open /dev/gpio failed");
        return -1;
    }

    mode.pin = BUZZER_PIN;
    mode.mode = 0;

    if (ioctl(g_buzzer_fd, GPIO_DM_OUTPUT, &mode) != 0)
    {
        perror("[BUZZER] set GPIO output failed");
        close(g_buzzer_fd);
        g_buzzer_fd = -1;
        return -1;
    }

    /*
     * 低电平触发，所以初始化后立即拉高，防止误响
     */
    buzzer_write_high_raw();

    printf("[BUZZER] GPIO%d init success, low level active\n", BUZZER_PIN);

    return 0;
}

int buzzer_on(void)
{
    pin_mode_t mode;

    if (buzzer_init() != 0)
    {
        return -1;
    }

    mode.pin = BUZZER_PIN;
    mode.mode = 0;

    /*
     * 低电平触发：LOW = ON
     */
    if (ioctl(g_buzzer_fd, GPIO_WRITE_LOW, &mode) != 0)
    {
        perror("[BUZZER] GPIO write low failed");
        return -1;
    }

    g_buzzer_state = 1;
    printf("[BUZZER] GPIO%d LOW, BUZZER ON\n", BUZZER_PIN);

    return 0;
}

int buzzer_off(void)
{
    if (buzzer_init() != 0)
    {
        return -1;
    }

    return buzzer_write_high_raw();
}

void buzzer_beep_alarm(void)
{
    printf("[BUZZER] alarm beep start\n");

    for (int i = 0; i < 3; i++)
    {
        printf("[BUZZER] beep %d on\n", i + 1);
        buzzer_on();
        usleep(300 * 1000);

        printf("[BUZZER] beep %d off\n", i + 1);
        buzzer_off();
        usleep(300 * 1000);
    }

    printf("[BUZZER] alarm beep end\n");
}

void buzzer_close(void)
{
    if (g_buzzer_fd >= 0)
    {
        buzzer_write_high_raw();
        close(g_buzzer_fd);
        g_buzzer_fd = -1;
        g_buzzer_state = -1;
    }
}
