#ifndef ACCESS_LOG_H
#define ACCESS_LOG_H

void access_log_init(void);
void access_log_write(const char *name, const char *result, const char *action, float score);

#endif
