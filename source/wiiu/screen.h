#ifndef GMU_SCREEN_H
#define GMU_SCREEN_H

#include <stdbool.h>
#include <stdint.h>

/* The picture GodModeU draws is a YUY2 framebuffer 480 rows high: 852 pixels wide in 16:9 (the default), or
 * 640 in 4:3, the Wii's own layout. The text console and the viewers shared with GodModeWii take its size
 * from SCREEN_W. A thread on its own core shows it on both screens about 60 times a second: on the TV scaled
 * by 1.5 (1278 x 720 or 960 x 720, centered), on the GamePad 1:1 (centered in 854 x 480). Only the rows that
 * changed are converted again. */

extern int screen_w;
#define SCREEN_W screen_w
#define SCREEN_W_MAX 852
#define SCREEN_H 480
/* where the picture sits on the GamePad's 854 x 480 screen */
#define SCREEN_DRC_X0 ((854 - SCREEN_W) / 2)

/* 16:9 (852 wide) or 4:3 (640 wide). Only before screen_init(); the choice is kept on the SD card by
 * screen_save_wide() and read back by screen_load_wide(). */
void screen_set_wide(bool wide);
bool screen_wide(void);
void screen_load_wide(void);
bool screen_saved_wide(void);                /* what the next start will use */
bool screen_save_wide(bool wide);

/* GX2 scan and colour buffers (taken back by the system while the app is in the background), the present
 * thread. False if the screen memory could not be had. */
bool screen_init(void);
void screen_shutdown(void);

/* The framebuffer everything draws into. */
uint8_t *screen_xfb(void);
/* Shows another YUY2 buffer of the same size instead (video frames); NULL goes back to the xfb. */
void screen_show(const uint8_t *yuy2);
/* The colour around the picture (the theme's background, as a YUY2 pixel pair). */
void screen_set_border(uint32_t yuy2_pair);
/* Around a redraw of the whole frame (clear, then draw): the screens keep the last picture until it is done. */
void screen_hold(bool on);
/* Fills the whole framebuffer with one YUY2 pixel pair. */
void screen_clear(uint32_t yuy2_pair);
/* Waits for the next frame to be shown (VIDEO_WaitVSync). */
void screen_vsync(void);
/* Shows the framebuffer now, from the calling thread (before a long blocking call). */
void screen_flush(void);

/* Lets Aroma's plugin menu (L + Down + Minus) open over the app, then redraws. */
void screen_plugin_menu(void);

/* The system keyboard on both screens: begin holds the picture (false if the screens aren't there), each frame
 * puts the picture back, calls draw_tv / draw_drc over it and shows them (a NULL one shows the other screen's
 * picture, scaled), and end gives the screens back to the picture. Only from the thread that called screen_init(). */
bool screen_gx2_begin(void);
void screen_gx2_frame(void (*draw_tv)(void), void (*draw_drc)(void));
void screen_gx2_end(void);

#endif
