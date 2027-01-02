#ifndef GAME_INPUT_H
#define GAME_INPUT_H

/* Abstract input state consumed by the player controller.
 * Populated by platform code (keyboard, touch joystick, mouse drag). */
typedef struct {
    float move_x;   /* -1..1, right positive */
    float move_z;   /* -1..1, forward positive */
    int   jump;     /* 1 while jump is requested this frame */
    /* camera look delta in radians, applied this frame */
    float look_dx;
    float look_dy;
} game_input_t;

#endif /* GAME_INPUT_H */
