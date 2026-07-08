#ifndef ACCESS_CONTROL_H
#define ACCESS_CONTROL_H

void process_face_result_limited(const char *name, int known, float score);

void access_control_poll(void);

void access_control_force_close(void);

#endif
