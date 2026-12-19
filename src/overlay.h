#pragma once
#include <stdint.h>

enum { IND_OFF = 0, IND_TOAST = 1, IND_ALWAYS = 2 };
enum { OV_NONE = 0, OV_ON = 1, OV_OFF = 2, OV_PASSIVE = 3 };

/* Pure timing/visibility state machine (tested without a live window). */
typedef struct {
    int      mode;         /* IND_OFF, IND_TOAST, IND_ALWAYS */
    int      status;       /* OV_NONE, OV_ON, OV_OFF, OV_PASSIVE */
    int      pending;      /* waiting for foreground window to begin hold timer */
    uint32_t start_ms;
    uint32_t hold_ms;
    uint32_t fade_ms;
} overlay_state;

void    overlay_state_init(overlay_state *s, int mode);
void    overlay_state_notify(overlay_state *s, int status, uint32_t now_ms, int foreground);
uint8_t overlay_state_alpha(overlay_state *s, uint32_t now_ms, int foreground);

/* Runtime entry points: notify is thread-safe; tick runs on the writer thread only. */
void overlay_notify(int status);
void overlay_tick(void);
