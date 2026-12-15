#ifndef LAUNCH_H
#define LAUNCH_H

#include <stdbool.h>

enum { LAUNCH_BACK, LAUNCH_CLOSE, LAUNCH_PICKED };
/* HOME > Launch. LAUNCH_PICKED: leave the app with EXIT_LAUNCH, and main calls launch_now. */
int launch_menu(void);
/* A Wii U program on the SD card (sd:/...wuhb or .rpx), started through RPXLoader as launch_menu's are. */
bool launch_program(const char *sd_path);
/* Once the drives are let go, ProcUI still running. False when it couldn't start (the Wii U Menu then). */
bool launch_now(void);
/* argv from main: which .rpx is running, for the vWii launch from the Homebrew Launcher. */
void launch_set_self(int argc, char **argv);
/* At start-up, once the drives are up: true when this start is only to launch the vWii (picked from the Homebrew
 * Launcher, then started again in Health & Safety); main then leaves with EXIT_LAUNCH straight away. */
bool launch_pending(void);
/* At start-up: the user's own sd:/hbl2hbc.txt back, if a launch through hbl2hbc replaced it. */
void launch_restore(void);

#endif
