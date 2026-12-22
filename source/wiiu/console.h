#ifndef GMU_CONSOLE_H
#define GMU_CONSOLE_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* Where the text cells are in the framebuffer, in pixels. 106 cells of 8 pixels fill the 852 wide picture but for 2 at
 * each side (libogc's 16 pixel margin left a black strip down both sides of the TV and the GamePad). */
#define CON_X0 2
#define CON_Y0 16
#define CON_CW 8
#define CON_CH 16

/* libogc's text console, drawn into the screen framebuffer (console.c). stdout goes to it. */
void con_init(void);
void con_write(const char *s, size_t len);
/* Drops what is printed to stdout: while the screensaver is up, a menu redrawing itself would land on top of it. */
void con_mute(bool on);
void con_clear(void);
/* One more than fits: the shared code draws up to con_cols() - 1, as libogc's console wraps after its last column. */
int con_cols(void);
int con_rows(void);
/* The 24 colours (normal, bright, dim; YUY2 pixel pairs) that themes rewrite. */
uint32_t *con_color_table(void);
void con_reset_colors(void);

#endif
