#include "gpio_led_control.h"

#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>

#define GPIO_PIN 43

#define GPIO_DM_OUTPUT           _IOW('G', 0, int)
#define GPIO_WRITE_LOW           _IOW('G', 4, int)
#define GPIO_WRITE_HIGH          _IOW('G', 5, int)

typedef struct kd_pin_mode
{
    unsigned short pin;
    unsigned short mode;
} pin_mode_t;

static int g_gpio_fd = -1;
static int g_led_state = -1;

static int gpio_led_init(void)
{
    pin_mode_t mode;

    if (g_gpio_fd >= 0)
    {
        return 0;
    }

    g_gpio_fd = open("/dev/gpio", O_RDWR);
    if (g_gpio_fd < 0)
    {
        perror("[LED] open /dev/gpio failed");
        return -1;
    }

    mode.pin = GPIO_PIN;
    mode.mode = 0;

    if (ioctl(g_gpio_fd, GPIO_DM_OUTPUT, &mode) != 0)
    {
        perror("[LED] set GPIO output failed");
        close(g_gpio_fd);
        g_gpio_fd = -1;
        return -1;
    }

    printf("[LED] GPIO%d init success\n", GPIO_PIN);

    return 0;
}

int gpio_led_on(void)
{
    pin_mode_t mode;

    if (gpio_led_init() != 0)
    {
        return -1;
    }

    if (g_led_state == 1)
    {
        return 0;
    }

    mode.pin = GPIO_PIN;
    mode.mode = 1;

    if (ioctl(g_gpio_fd, GPIO_WRITE_HIGH, &mode) != 0)
    {
        perror("[LED] GPIO write high failed");
        return -1;
    }

    g_led_state = 1;
    printf("[LED] GPIO%d HIGH, LED ON\n", GPIO_PIN);

    return 0;
}

int gpio_led_off(void)
{
    pin_mode_t mode;

    if (gpio_led_init() != 0)
    {
        return -1;
    }

    if (g_led_state == 0)
    {
        return 0;
    }

    mode.pin = GPIO_PIN;
    mode.mode = 0;

    if (ioctl(g_gpio_fd, GPIO_WRITE_LOW, &mode) != 0)
    {
        perror("[LED] GPIO write low failed");
        return -1;
    }

    g_led_state = 0;
    printf("[LED] GPIO%d LOW, LED OFF\n", GPIO_PIN);

    return 0;
}

void gpio_led_close(void)
{
    if (g_gpio_fd >= 0)
    {
        gpio_led_off();
        close(g_gpio_fd);
        g_gpio_fd = -1;
        g_led_state = -1;
    }
}
