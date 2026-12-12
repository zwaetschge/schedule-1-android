#include <assert.h>
#include "../runtime/s1_gamepad_queue.h"

int main(void) {
    S1GamepadQueue q = {0};
    S1XInputState out;
    assert(sizeof(out) == 12);
    s1_gp_push(&q, (S1XInputState){.right_trigger=255});
    s1_gp_push(&q, (S1XInputState){0});
    assert(s1_gp_pop(&q, 1, &out) && out.right_trigger == 255);
    assert(!s1_gp_pop(&q, 1.01, &out));
    assert(s1_gp_pop(&q, 1.05, &out) && !out.right_trigger);

    // A controller Y press must survive stick motion and a simultaneous LT hold.
    s1_gp_push(&q, (S1XInputState){.left_trigger=180});
    for (int i=0; i<100; ++i)
        s1_gp_push(&q, (S1XInputState){.left_trigger=190, .left_stick_x=i});
    s1_gp_push(&q, (S1XInputState){.left_trigger=190, .buttons=0x8000});
    s1_gp_push(&q, (S1XInputState){.left_trigger=190});
    assert(s1_gp_pop(&q, 2, &out) && out.left_stick_x == 99);
    assert(s1_gp_pop(&q, 2, &out) && out.buttons == 0x8000);
    assert(!s1_gp_pop(&q, 2.02, &out));
    assert(s1_gp_pop(&q, 2.06, &out) && !out.buttons && out.left_trigger == 190);
    assert(!s1_gp_pop(&q, 3, &out));

    // A queued Y must not activate a dialog on returning from Home.
    s1_gp_push(&q, (S1XInputState){.buttons=0x8000});
    s1_gp_reset(&q, 1);
    s1_gp_reset(&q, 1); // window focus loss followed by onPause
    assert(s1_gp_pop(&q, 3.01, &out) && !s1_gp_keys(out));
    assert(!s1_gp_pop(&q, 3.02, &out));
    s1_gp_reset(&q, 0);
    assert(!s1_gp_pop(&q, 4, &out));
}
