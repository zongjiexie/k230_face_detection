#ifndef TOUCH_UI_H
#define TOUCH_UI_H

#ifdef __cplusplus
extern "C" {
#endif

enum TouchUIState {
    UI_STATE_ENTRY = 0,
    UI_STATE_HOME,
    UI_STATE_RECOGNIZING,
    UI_STATE_ACCESS_GRANTED,
    UI_STATE_STRANGER_ALARM,
    UI_STATE_ENROLLING,
    UI_STATE_ENROLL_SUCCESS,
    UI_STATE_ENROLL_FAILED
};

void touch_ui_init(void);
int  touch_ui_time_init(void);

void touch_ui_set_entry(void);
void touch_ui_set_home(void);
void touch_ui_set_recognizing(void);
void touch_ui_set_access_granted(const char *name);
void touch_ui_set_stranger_alarm(void);
void touch_ui_set_enroll_success(const char *name);
void touch_ui_set_enroll_failed(void);

int  touch_ui_is_entry(void);

void touch_ui_draw(void *osd_frame_ptr);  /* cv::Mat* */
void touch_ui_update_timeout(void);

#ifdef __cplusplus
}
#endif

#endif /* TOUCH_UI_H */
