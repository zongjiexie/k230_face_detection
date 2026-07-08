#ifndef KEY_CONTROL_H
#define KEY_CONTROL_H

int key_init(void);

/*
 * 返回 1：检测到一次新的 KEY1 按下事件
 * 返回 0：没有新的按下事件
 */
int key_get_press_event(void);

/*
 * 返回 1：KEY1 当前处于按下状态
 * 返回 0：KEY1 当前处于松开状态
 */
int key_is_pressed(void);

int key2_is_pressed(void);
int key2_get_long_press_event(void);

void key_close(void);

#endif

/*
 * K3 = GPIO28 (行) + GPIO33 (列)
 * 返回 1：检测到一次新的 K3 短按事件
 */
int key3_get_press_event(void);
