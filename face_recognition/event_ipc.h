#ifndef EVENT_IPC_H
#define EVENT_IPC_H

#ifdef __cplusplus
extern "C" {
#endif

int event_ipc_init(void);

int event_ipc_send(const char *name,
                   const char *result,
                   const char *action,
                   float score);

void event_ipc_close(void);

#ifdef __cplusplus
}
#endif

#endif /* EVENT_IPC_H */
