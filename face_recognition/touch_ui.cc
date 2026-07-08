/*
 * touch_ui.cc - OSD overlay for entry screen + touch button display
 *
 * Draws on the existing face_recognition OSD canvas (CV_8UC4, 540x960).
 * Uses cv::rectangle() and cv::putText() consistent with existing OSD code.
 *
 * States:
 *   ENTRY    - Entry screen (title + time + "Press K3 to Start")
 *   HOME     - Normal screen (WAITING + RECOGNIZE/ENROLL buttons)
 *   others   - Recognizing, granted, alarm, enroll states
 */

#include "touch_ui.h"
#include <opencv2/opencv.hpp>
#include <opencv2/imgcodecs.hpp>
#include <vector>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <sys/time.h>

/* ============================================================
 * Entry background image
 * ============================================================ */
#define ENTRY_BG_PATH "/sharefs/face_recognize_vote/entry_bg.png"

static cv::Mat g_entry_bg_original;  /* original BGR from imread */
static cv::Mat g_entry_bg_resized;   /* resized BGR (3ch) */
static int g_entry_bg_w = 0;
static int g_entry_bg_h = 0;
static int g_entry_bg_loaded = 0;

/* ============================================================
 * OSD canvas dimensions (must match vi_vo.h)
 * ============================================================ */
#define OSD_W 540
#define OSD_H 960

/* ============================================================
 * Button positions (proportional to OSD size)
 * ============================================================ */
#define BTN_LEFT_X1   ((int)(OSD_W * 0.05))
#define BTN_LEFT_Y1   ((int)(OSD_H * 0.82))
#define BTN_LEFT_X2   ((int)(OSD_W * 0.45))
#define BTN_LEFT_Y2   ((int)(OSD_H * 0.96))

#define BTN_RIGHT_X1  ((int)(OSD_W * 0.55))
#define BTN_RIGHT_Y1  ((int)(OSD_H * 0.82))
#define BTN_RIGHT_X2  ((int)(OSD_W * 0.95))
#define BTN_RIGHT_Y2  ((int)(OSD_H * 0.96))

#define STATUS_X      ((int)(OSD_W * 0.30))
#define STATUS_Y      ((int)(OSD_H * 0.05))

#define STATUS_TIMEOUT_MS  3000

/* ============================================================
 * Entry screen positions (proportional)
 * ============================================================ */
#define ENTRY_TITLE_X   ((int)(OSD_W * 0.10))
#define ENTRY_TITLE_Y   ((int)(OSD_H * 0.30))
#define ENTRY_TIME_X    ((int)(OSD_W * 0.10))
#define ENTRY_TIME_Y    ((int)(OSD_H * 0.46))
#define ENTRY_HINT_X    ((int)(OSD_W * 0.10))
#define ENTRY_HINT_Y    ((int)(OSD_H * 0.74))

/* ============================================================
 * Time handling
 * ============================================================ */
#define TIME_BASE_FILE "/sharefs/time_base.txt"
#define TIMEZONE_OFFSET_SEC (8 * 3600)

static time_t g_time_base_epoch = 0;
static time_t g_time_start_tick = 0;
static int g_time_valid = 0;

int touch_ui_time_init(void)
{
    g_time_start_tick = time(nullptr);

    FILE *tfp = fopen(TIME_BASE_FILE, "r");
    if (tfp != NULL) {
        long long base = 0;
        if (fscanf(tfp, "%lld", &base) == 1) {
            g_time_base_epoch = (time_t)base;
            g_time_valid = 1;
            printf("[TOUCH_UI] time base loaded: %lld\n", base);
        }
        fclose(tfp);
    } else {
        printf("[TOUCH_UI] time_base.txt not found, time will show --:--\n");
        g_time_valid = 0;
    }
    return g_time_valid ? 0 : -1;
}

void touch_ui_format_time(char *buf, size_t size)
{
    if (!g_time_valid) {
        snprintf(buf, size, "--:--");
        return;
    }

    time_t now_tick = time(nullptr);
    time_t event_time = g_time_base_epoch + (now_tick - g_time_start_tick);
    event_time += TIMEZONE_OFFSET_SEC;

    struct tm *tm_info = localtime(&event_time);
    strftime(buf, size, "%Y-%m-%d %H:%M", tm_info);
}

/* ============================================================
 * UI state
 * ============================================================ */
static enum TouchUIState g_ui_state = UI_STATE_ENTRY;
static char g_status_text[128] = "WAITING";
static long long g_status_show_time_ms = 0;

/* Colors: BGR format for cv::putText/rectangle */
#define COLOR_WHITE   cv::Scalar(255, 255, 255)
#define COLOR_GREEN   cv::Scalar(0, 255, 0)
#define COLOR_RED     cv::Scalar(0, 0, 255)
#define COLOR_YELLOW  cv::Scalar(0, 255, 255)
#define COLOR_BLUE    cv::Scalar(255, 0, 0)
#define COLOR_BLACK   cv::Scalar(0, 0, 0)

/* Semi-transparent overlay color for buttons */
#define COLOR_BTN_BG  cv::Scalar(180, 80, 80)     /* Blue-ish, BGR */
#define COLOR_BTN_BORDER cv::Scalar(255, 255, 255) /* White border */

static long long get_now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

void touch_ui_init(void)
{
    g_ui_state = UI_STATE_ENTRY;
    strncpy(g_status_text, "WAITING", sizeof(g_status_text));
    g_status_show_time_ms = get_now_ms();

    /* Load entry background image */
    g_entry_bg_original = cv::imread(ENTRY_BG_PATH, cv::IMREAD_COLOR);
    if (!g_entry_bg_original.empty()) {
        g_entry_bg_loaded = 1;
        printf("[SCREEN] entry bg loaded: path=%s\n", ENTRY_BG_PATH);
        printf("[SCREEN] entry bg original: w=%d h=%d channels=%d\n",
               g_entry_bg_original.cols, g_entry_bg_original.rows, g_entry_bg_original.channels());
    } else {
        g_entry_bg_loaded = 0;
        printf("[SCREEN] entry bg load failed, use fallback background\n");
    }

    printf("[TOUCH_UI] Initialized (entry screen)\n");
}

/* ============================================================
 * State setters
 * ============================================================ */

void touch_ui_set_entry(void)
{
    g_ui_state = UI_STATE_ENTRY;
    g_status_show_time_ms = get_now_ms();
}

void touch_ui_set_home(void)
{
    g_ui_state = UI_STATE_HOME;
    strncpy(g_status_text, "WAITING", sizeof(g_status_text));
    g_status_show_time_ms = get_now_ms();
}

void touch_ui_set_recognizing(void)
{
    g_ui_state = UI_STATE_RECOGNIZING;
    strncpy(g_status_text, "RECOGNIZING", sizeof(g_status_text));
    g_status_show_time_ms = get_now_ms();
}

void touch_ui_set_access_granted(const char *name)
{
    g_ui_state = UI_STATE_ACCESS_GRANTED;
    snprintf(g_status_text, sizeof(g_status_text), "ACCESS GRANTED: %s", name);
    g_status_show_time_ms = get_now_ms();
}

void touch_ui_set_stranger_alarm(void)
{
    g_ui_state = UI_STATE_STRANGER_ALARM;
    strncpy(g_status_text, "STRANGER ALARM", sizeof(g_status_text));
    g_status_show_time_ms = get_now_ms();
}

void touch_ui_set_enroll_success(const char *name)
{
    g_ui_state = UI_STATE_ENROLL_SUCCESS;
    snprintf(g_status_text, sizeof(g_status_text), "ENROLL SUCCESS: %s", name);
    g_status_show_time_ms = get_now_ms();
}

void touch_ui_set_enroll_failed(void)
{
    g_ui_state = UI_STATE_ENROLL_FAILED;
    strncpy(g_status_text, "ENROLL FAILED", sizeof(g_status_text));
    g_status_show_time_ms = get_now_ms();
}

int touch_ui_is_entry(void)
{
    return (g_ui_state == UI_STATE_ENTRY) ? 1 : 0;
}

/* ============================================================
 * Entry screen draw
 * ============================================================ */
static void touch_ui_draw_entry(cv::Mat &osd)
{
    int W = osd.cols;
    int H = osd.rows;
    int channels = osd.channels();

    if (g_entry_bg_loaded && !g_entry_bg_original.empty()) {
        /* Resize BGR only when needed */
        if (g_entry_bg_resized.empty() || g_entry_bg_w != W || g_entry_bg_h != H) {
            cv::resize(g_entry_bg_original, g_entry_bg_resized, cv::Size(W, H));
            g_entry_bg_w = W;
            g_entry_bg_h = H;
            printf("[SCREEN] entry bg resized to %dx%d\n", W, H);
        }

        if (channels == 3) {
            /* OSD is 3-channel BGR: direct copy */
            g_entry_bg_resized.copyTo(osd);
        } else if (channels == 4) {
            /*
             * OSD hardware is ARGB8888: memory byte order is A, R, G, B
             * OpenCV CV_8UC4 stores as B, G, R, A
             * We must create a Mat with memory order A, R, G, B
             * so hardware reads alpha=255 correctly.
             */
            cv::Mat ch[3];
            cv::split(g_entry_bg_resized, ch);  /* ch[0]=B, ch[1]=G, ch[2]=R */
            cv::Mat alpha = cv::Mat::ones(H, W, CV_8UC1);
            alpha.setTo(255);
            /* Merge in ARGB order: [A, R, G, B] */
            cv::merge(std::vector<cv::Mat>{alpha, ch[2], ch[1], ch[0]}, osd);
            printf("[SCREEN] ENTRY draw ARGB (A=255, forced opaque)\n");
        }
        return;
    }

    /* Fallback: solid dark background + text */
    osd.setTo(cv::Scalar(0, 0, 0, 255));
    cv::putText(osd, "Face Access Control System",
                cv::Point(ENTRY_TITLE_X, ENTRY_TITLE_Y),
                cv::FONT_HERSHEY_SIMPLEX, 1.2, COLOR_WHITE, 2, 8, 0);
    cv::putText(osd, "Press K3 to Start",
                cv::Point(ENTRY_HINT_X, ENTRY_HINT_Y),
                cv::FONT_HERSHEY_SIMPLEX, 0.8, COLOR_WHITE, 2, 8, 0);
}

/* ============================================================
 * Home / normal screen draw (buttons + status)
 * ============================================================ */
static void touch_ui_draw_home(void)
{
    /* No drawing here - caller handles status text on the OSD frame */
}

static void draw_buttons(cv::Mat &osd)
{
    /* ---- Draw left button: RECOGNIZE ---- */
    cv::rectangle(osd, cv::Rect(BTN_LEFT_X1, BTN_LEFT_Y1,
                                 BTN_LEFT_X2 - BTN_LEFT_X1,
                                 BTN_LEFT_Y2 - BTN_LEFT_Y1),
                  COLOR_BTN_BORDER, 3, 8, 0);

    cv::rectangle(osd, cv::Rect(BTN_LEFT_X1 + 2, BTN_LEFT_Y1 + 2,
                                 BTN_LEFT_X2 - BTN_LEFT_X1 - 4,
                                 BTN_LEFT_Y2 - BTN_LEFT_Y1 - 4),
                  COLOR_BTN_BG, -1, 8, 0);

    cv::Size left_txt = cv::getTextSize("RECOGNIZE", cv::FONT_HERSHEY_SIMPLEX, 0.8, 2, nullptr);
    int left_tx = BTN_LEFT_X1 + (BTN_LEFT_X2 - BTN_LEFT_X1 - left_txt.width) / 2;
    int left_ty = BTN_LEFT_Y1 + (BTN_LEFT_Y2 - BTN_LEFT_Y1 + left_txt.height) / 2;
    cv::putText(osd, "RECOGNIZE", cv::Point(left_tx, left_ty),
                cv::FONT_HERSHEY_SIMPLEX, 0.8, COLOR_WHITE, 2, 8, 0);

    /* ---- Draw right button: ENROLL ---- */
    cv::rectangle(osd, cv::Rect(BTN_RIGHT_X1, BTN_RIGHT_Y1,
                                 BTN_RIGHT_X2 - BTN_RIGHT_X1,
                                 BTN_RIGHT_Y2 - BTN_RIGHT_Y1),
                  COLOR_BTN_BORDER, 3, 8, 0);

    cv::rectangle(osd, cv::Rect(BTN_RIGHT_X1 + 2, BTN_RIGHT_Y1 + 2,
                                 BTN_RIGHT_X2 - BTN_RIGHT_X1 - 4,
                                 BTN_RIGHT_Y2 - BTN_RIGHT_Y1 - 4),
                  COLOR_BTN_BG, -1, 8, 0);

    cv::Size right_txt = cv::getTextSize("ENROLL", cv::FONT_HERSHEY_SIMPLEX, 0.8, 2, nullptr);
    int right_tx = BTN_RIGHT_X1 + (BTN_RIGHT_X2 - BTN_RIGHT_X1 - right_txt.width) / 2;
    int right_ty = BTN_RIGHT_Y1 + (BTN_RIGHT_Y2 - BTN_RIGHT_Y1 + right_txt.height) / 2;
    cv::putText(osd, "ENROLL", cv::Point(right_tx, right_ty),
                cv::FONT_HERSHEY_SIMPLEX, 0.8, COLOR_WHITE, 2, 8, 0);
}

/* ============================================================
 * Main draw entry point
 * ============================================================ */
void touch_ui_draw(void *osd_frame_ptr)
{
    if (!osd_frame_ptr)
        return;

    cv::Mat &osd = *(cv::Mat *)osd_frame_ptr;

    /* ---- Entry screen: draw entry content only ---- */
    if (g_ui_state == UI_STATE_ENTRY) {
        touch_ui_draw_entry(osd);
        return;
    }

    /* ---- Normal screens: status text + buttons ---- */

    /* Draw status text */
    cv::Scalar text_color;
    switch (g_ui_state) {
        case UI_STATE_ACCESS_GRANTED:  text_color = COLOR_GREEN; break;
        case UI_STATE_STRANGER_ALARM:  text_color = COLOR_RED;   break;
        case UI_STATE_ENROLL_SUCCESS:  text_color = COLOR_GREEN; break;
        case UI_STATE_ENROLL_FAILED:   text_color = COLOR_RED;   break;
        case UI_STATE_RECOGNIZING:     text_color = COLOR_YELLOW;break;
        default:                       text_color = COLOR_WHITE; break;
    }

    cv::putText(osd, g_status_text, cv::Point(STATUS_X, STATUS_Y),
                cv::FONT_HERSHEY_SIMPLEX, 0.8, text_color, 2, 8, 0);

    /* Draw buttons (only on HOME state) */
    if (g_ui_state == UI_STATE_HOME) {
        draw_buttons(osd);
    }
}

void touch_ui_update_timeout(void)
{
    /* Entry screen never auto-times out */
    if (g_ui_state == UI_STATE_ENTRY)
        return;

    /* Other states: timeout back to HOME after 3s */
    if (g_ui_state > UI_STATE_HOME &&
        (get_now_ms() - g_status_show_time_ms >= STATUS_TIMEOUT_MS)) {
        g_ui_state = UI_STATE_HOME;
        strncpy(g_status_text, "WAITING", sizeof(g_status_text));
    }
}
