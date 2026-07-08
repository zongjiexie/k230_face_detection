#ifndef TOUCH_RAW_CONTROL_H
#define TOUCH_RAW_CONTROL_H

#ifdef __cplusplus
extern "C" {
#endif

int touch_raw_init(void);
void touch_raw_poll(void);
int touch_raw_recognize_pressed(void);
int touch_raw_enroll_long_pressed_once(void);
void touch_raw_close(void);

#ifdef __cplusplus
}
#endif

#endif /* TOUCH_RAW_CONTROL_H */
