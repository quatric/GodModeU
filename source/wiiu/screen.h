#ifndef GMU_SCREEN_H
#define GMU_SCREEN_H

#include <stdbool.h>
#include <stdint.h>

/* The picture GodModeU draws is an 852 x 480 YUY2 framebuffer, 16:9 (the Wii U always puts out 16:9). The
 * text console and the viewers shared with GodModeWii take its size from SCREEN_W (GodModeWii's is 640). A
 * thread on its own core shows it on both screens about 60 times a second: on the TV scaled by 1.5 (1278 x
 * 720, centered), on the GamePad 1:1 (centered in 854 x 480). Only the rows that changed are converted
 * again. 852 rather than 854 keeps whole YUY2 pixel pairs and an even 1.5 scale. */

#define SCREEN_W      852
#define SCREEN_H      480
/* where the picture sits on the GamePad's 854 x 480 screen */
#define SCREEN_DRC_X0 ((854 - SCREEN_W) / 2)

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
/* Around a redraw of the whole frame (clear, then draw), or a picture copied in: the screens keep the last
 * picture until it is done. */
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

/* Other GX2 work from the same thread (rendering off screen): lock holds the present thread, false (and
 * nothing held) while the screens aren't there; unlock lets it go on. The work sets its own context state. */
bool screen_gx2_lock(void);
void screen_gx2_unlock(void);

#endif
