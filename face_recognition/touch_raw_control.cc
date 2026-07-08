/*
 * touch_raw_control.cc - Raw I2C touch input for face_recognition
 *
 * EMI-robust touch detection using stable sampling:
 * - Requires points == 1 (single finger)
 * - Requires event == DOWN or CONTACT
 * - Requires coordinates stable between consecutive polls
 * - Requires 3 consecutive stable samples in button area
 *
 * I2C bus: /dev/i2c3, addr: 0x38
 */

#include "touch_raw_control.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/time.h>

/* ============================================================
 * I2C definitions (same as raw_i2c_touch_test)
 * ============================================================ */
#define RT_I2C_DEV_CTRL_BASE_I2CBUS  0x800
#define RT_I2C_DEV_CTRL_RW           (RT_I2C_DEV_CTRL_BASE_I2CBUS + 0x04)
#define RT_I2C_WR  0x0000
#define RT_I2C_RD  0x0001

struct rt_i2c_msg {
    unsigned short addr;
    unsigned short flags;
    unsigned short len;
    unsigned char  *buf;
};

struct rt_i2c_priv_data {
    struct rt_i2c_msg *msgs;
    unsigned long number;
};

/* ============================================================
 * FT5x06 constants
 * ============================================================ */
#define FT_REG_CHIP_ID    0xA3
#define FT_REG_TOUCH1     0x02
#define FT_CHIP_ID_VALUE  0x55
#define FT_I2C_BUS        "/dev/i2c3"
#define FT_I2C_ADDR       0x38
#define FT_MAX_POINTS     5
#define FT_READ_LEN       (1 + FT_MAX_POINTS * 6)

/* FT5x06 event types */
#define FT_EVENT_DOWN      0x00
#define FT_EVENT_UP        0x01
#define FT_EVENT_CONTACT   0x02

/* ============================================================
 * Stable sampling parameters
 * ============================================================ */
#define TOUCH_STABLE_NEED     3
#define TOUCH_JUMP_MAX_X     50
#define TOUCH_JUMP_MAX_Y     50
#define TOUCH_VALID_X_MIN     0
#define TOUCH_VALID_X_MAX   600
#define TOUCH_VALID_Y_MIN    80
#define TOUCH_VALID_Y_MAX  1100

/* ============================================================
 * Button areas (raw touch coordinates)
 * ============================================================ */
#define RECOGNIZE_X1  20
#define RECOGNIZE_X2  250
#define RECOGNIZE_Y1  850
#define RECOGNIZE_Y2  1030

#define ENROLL_X1     300
#define ENROLL_X2     540
#define ENROLL_Y1     850
#define ENROLL_Y2     1030

#define ENROLL_LONG_PRESS_MS  2000

/* ============================================================
 * Global state
 * ============================================================ */
static int g_touch_fd = -1;

/* Recognize state */
static int g_rec_stable_count = 0;
static int g_recognize_reported = 0;

/* Enroll state */
static int g_enroll_stable_count = 0;
static long long g_enroll_press_start_ms = 0;
static int g_enroll_already_triggered = 0;
static int g_enroll_long_reported = 0;

/* Last valid coordinate for stability check */
static int g_last_x = 0;
static int g_last_y = 0;
static int g_last_valid = 0;

static long long get_now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

/* ============================================================
 * I2C combined read
 * ============================================================ */
static int ft_i2c_read_reg(int fd, unsigned char reg, unsigned char *buf, int len)
{
    struct rt_i2c_msg msgs[2];
    struct rt_i2c_priv_data priv;

    msgs[0].addr  = FT_I2C_ADDR;
    msgs[0].flags = RT_I2C_WR;
    msgs[0].buf   = &reg;
    msgs[0].len   = 1;

    msgs[1].addr  = FT_I2C_ADDR;
    msgs[1].flags = RT_I2C_RD;
    msgs[1].buf   = buf;
    msgs[1].len   = len;

    priv.msgs   = msgs;
    priv.number = 2;

    return ioctl(fd, RT_I2C_DEV_CTRL_RW, &priv);
}

/* ============================================================
 * Button area checks
 * ============================================================ */
static int in_recognize_area(int x, int y)
{
    return x >= RECOGNIZE_X1 && x <= RECOGNIZE_X2 &&
           y >= RECOGNIZE_Y1 && y <= RECOGNIZE_Y2;
}

static int in_enroll_area(int x, int y)
{
    return x >= ENROLL_X1 && x <= ENROLL_X2 &&
           y >= ENROLL_Y1 && y <= ENROLL_Y2;
}

/* ============================================================
 * Coordinate stability check
 * ============================================================ */
static int coord_is_stable(int x, int y)
{
    if (!g_last_valid)
        return 1;

    int dx = x - g_last_x;
    int dy = y - g_last_y;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;

    return dx <= TOUCH_JUMP_MAX_X && dy <= TOUCH_JUMP_MAX_Y;
}

/* ============================================================
 * Reset all touch state
 * ============================================================ */
static void touch_reset_all_states(void)
{
    g_rec_stable_count = 0;
    g_recognize_reported = 0;
    g_enroll_stable_count = 0;
    g_enroll_press_start_ms = 0;
    g_enroll_already_triggered = 0;
    g_enroll_long_reported = 0;
    g_last_valid = 0;
}

/* ============================================================
 * Public API
 * ============================================================ */
int touch_raw_init(void)
{
    g_touch_fd = open(FT_I2C_BUS, O_RDWR);
    if (g_touch_fd < 0) {
        printf("[TOUCH] Failed to open I2C bus: %s\n", FT_I2C_BUS);
        return -1;
    }

    /* Verify chip ID */
    unsigned char chip_id = 0;
    int ret = ft_i2c_read_reg(g_touch_fd, FT_REG_CHIP_ID, &chip_id, 1);
    if (ret < 0 || chip_id != FT_CHIP_ID_VALUE) {
        printf("[TOUCH] Chip ID check failed (got 0x%02x, expected 0x%02x)\n",
               chip_id, FT_CHIP_ID_VALUE);
        close(g_touch_fd);
        g_touch_fd = -1;
        return -1;
    }

    printf("[TOUCH] Touch raw initialized, chip ID = 0x%02x\n", chip_id);
    return 0;
}

void touch_raw_poll(void)
{
    if (g_touch_fd < 0)
        return;

    unsigned char buf[FT_READ_LEN];
    memset(buf, 0, sizeof(buf));

    int ret = ft_i2c_read_reg(g_touch_fd, FT_REG_TOUCH1, buf, FT_READ_LEN);
    if (ret < 0)
        return;

    int points = buf[0] & 0x0F;

    /* --- Only accept single finger, discard all multi-touch --- */
    if (points > 1) {
        return;
    }

    /* --- No touch --- */
    if (points <= 0) {
        touch_reset_all_states();
        return;
    }

    /* --- Parse first touch point --- */
    int off = 1;
    unsigned char xh = buf[off + 0];
    unsigned char xl = buf[off + 1];
    unsigned char yh = buf[off + 2];
    unsigned char yl = buf[off + 3];

    int event = (xh >> 6) & 0x03;
    int x = ((xh & 0x0F) << 8) | xl;
    int y = ((yh & 0x0F) << 8) | yl;

    /* --- Reject UP events --- */
    if (event == FT_EVENT_UP) {
        printf("[TOUCH] UP event, reset all states\n");
        touch_reset_all_states();
        return;
    }

    /* --- Coordinate range check --- */
    if (x < TOUCH_VALID_X_MIN || x > TOUCH_VALID_X_MAX ||
        y < TOUCH_VALID_Y_MIN || y > TOUCH_VALID_Y_MAX) {
        printf("[TOUCH] invalid coord x=%d y=%d, reset\n", x, y);
        touch_reset_all_states();
        return;
    }

    /* --- Coordinate stability check --- */
    if (!coord_is_stable(x, y)) {
        printf("[TOUCH] coord jump x=%d y=%d, reset (last=%d,%d)\n", x, y, g_last_x, g_last_y);
        touch_reset_all_states();
        /* Still update last coordinate for next comparison */
        g_last_x = x;
        g_last_y = y;
        g_last_valid = 1;
        return;
    }

    /* --- Update last valid coordinate --- */
    g_last_x = x;
    g_last_y = y;
    g_last_valid = 1;

    /* ============================================================
     * Recognize area: stable count + one-shot
     * ============================================================ */
    if (in_recognize_area(x, y)) {
        g_rec_stable_count++;
        if (g_rec_stable_count >= TOUCH_STABLE_NEED && !g_recognize_reported) {
            printf("[TOUCH] recognize stable x=%d y=%d count=%d\n", x, y, g_rec_stable_count);
            g_recognize_reported = 1;
        }
    }
    /* Don't reset if in enroll area - only reset when finger leaves all button areas */
    else if (!in_enroll_area(x, y)) {
        if (g_rec_stable_count > 0) {
            g_rec_stable_count = 0;
        }
        g_recognize_reported = 0;
    }

    /* ============================================================
     * Enroll area: stable count + one-shot (5 consecutive stable samples)
     * ============================================================ */
    if (in_enroll_area(x, y)) {
        g_enroll_stable_count++;
        if (g_enroll_stable_count >= 5 && !g_enroll_long_reported) {
            printf("[TOUCH] enroll stable x=%d y=%d count=%d\n", x, y, g_enroll_stable_count);
            g_enroll_long_reported = 1;
        }
    } else if (!in_recognize_area(x, y)) {
        if (g_enroll_stable_count > 0) {
            g_enroll_stable_count = 0;
        }
        g_enroll_long_reported = 0;
    }
}

int touch_raw_recognize_pressed(void)
{
    if (g_touch_fd < 0)
        return 0;

    if (g_recognize_reported) {
        g_recognize_reported = 0;
        return 1;
    }
    return 0;
}

int touch_raw_enroll_long_pressed_once(void)
{
    if (g_touch_fd < 0)
        return 0;

    if (g_enroll_long_reported) {
        g_enroll_long_reported = 0;
        return 1;
    }
    return 0;
}

void touch_raw_close(void)
{
    if (g_touch_fd >= 0) {
        close(g_touch_fd);
        g_touch_fd = -1;
        printf("[TOUCH] Touch raw closed\n");
    }
}
