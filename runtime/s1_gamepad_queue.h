#pragma once
#include <stdint.h>

typedef struct __attribute__((packed)) {
    uint16_t buttons;
    uint8_t  left_trigger;
    uint8_t  right_trigger;
    int16_t  left_stick_x;
    int16_t  left_stick_y;
    int16_t  right_stick_x;
    int16_t  right_stick_y;
} S1XInputState; /* 12 bytes */

#define S1_GP_QUEUE_CAP 32
typedef struct {
    S1XInputState events[S1_GP_QUEUE_CAP];
    uint32_t head, tail, last_keys;
    double last_change;
} S1GamepadQueue;

static inline uint32_t s1_gp_keys(S1XInputState s) {
    // Keep trigger half-travel crossings distinct while merging stick jitter.
    // Only the queue key changes. Unity still receives the original analog bytes.
    return s.buttons | ((uint32_t)(s.left_trigger >= 128) << 16)
                     | ((uint32_t)(s.right_trigger >= 128) << 17);
}

static inline void s1_gp_push(S1GamepadQueue *q, S1XInputState next) {
    uint32_t pending = q->tail - q->head;
    if (pending && s1_gp_keys(q->events[(q->tail - 1) % S1_GP_QUEUE_CAP]) == s1_gp_keys(next)) {
        q->events[(q->tail - 1) % S1_GP_QUEUE_CAP] = next;
        return;
    }
    if (pending >= S1_GP_QUEUE_CAP) q->head++;
    q->events[q->tail++ % S1_GP_QUEUE_CAP] = next;
}

// Focus loss cancels pending input. Never introduce a pad into a touch-only session.
static inline void s1_gp_reset(S1GamepadQueue *q, int connected) {
    *q = (S1GamepadQueue){0};
    if (connected) s1_gp_push(q, (S1XInputState){0});
}

static inline int s1_gp_pop(S1GamepadQueue *q, double now, S1XInputState *out) {
    if (q->head == q->tail) return 0;
    S1XInputState next = q->events[q->head % S1_GP_QUEUE_CAP];
    uint32_t keys = s1_gp_keys(next);
    // Preserve a short press for polling menus, without delaying additional presses.
    if ((q->last_keys & ~keys) && now - q->last_change < 0.045) return 0;
    if (keys != q->last_keys) {
        q->last_keys = keys;
        q->last_change = now;
    }
    q->head++;
    *out = next;
    return 1;
}
