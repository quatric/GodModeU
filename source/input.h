#ifndef INPUT_H
#define INPUT_H

#include <gccore.h>
#include <wiiuse/wpad.h>

/* All controllers are folded into WPAD_BUTTON_* bits (see input.c). */
#define IN_DOWN 0
#define IN_HELD 1

void input_init(void);
void input_shutdown(void);

/* Raw poll; waits for vsync like GlowWii's DetectInput(). */
u32 DetectInput(u8 down_or_held);

/* Edge-triggered presses plus auto-repeat on the D-Pad, for scrolling. */
u32 input_pressed(void);

/* Like DetectInput(IN_DOWN) but without waiting for vsync. */
u32 input_poll_nowait(void);

/* A bare poll (no vsync wait, no cursor, hint or alarm handling) for the thread that reads the
 * start-up code. */
u32 input_poll_raw(void);

/* Drops presses made while the program was busy (so they don't act on what comes next). */
void input_flush(void);

/* Non-blocking check used by long operations to allow cancelling. */
bool input_cancel_held(void);
/* This poll's A came from a GamePad tap or a mouse click, which act on what they land on (and on nothing when
 * they land beside every row), rather than from the A button. */
bool input_pointer_click(void);
/* A stick (INPUT_STICK_LEFT / RIGHT) with a dead zone: x and y from -1 to 1, both 0 when it rests. False at rest. */
bool input_stick(int which, float *x, float *y);
/* The Wii Remote channel (0-3, Pro Controllers too) that pressed a button last, or -1 when it was the GamePad or
 * another controller. */
int input_last_remote(void);

#endif
