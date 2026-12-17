/*
 * GodModeU - a GodMode9-style file manager for the Wii U.
 * See README.md for credits and the brick-risk warning.
 */
#include <stdio.h>
#include <stdlib.h>
#include <coreinit/launch.h>
#include <coreinit/systeminfo.h>
#include <coreinit/title.h>
#include <coreinit/time.h>
#include <whb/proc.h>
#include <proc_ui/procui.h>
#include <sysapp/launch.h>
#include <sndcore2/core.h>

#include "app.h"
#include "pointer.h"
#include "ui.h"
#include "input.h"
#include "vfs.h"
#include "risk.h"
#include "irremote.h"
#include "ftp.h"
#include "sfx.h"
#include "colors.h"
#include "alarm.h"
#include "update.h"
#include "launch.h"

/* The same title IDs WHBProcInit treats as the Homebrew Launcher. */
bool launched_from_hbl(void)
{
    uint64_t id = OSGetTitleID();
    return id == 0x0005000013374842ULL || id == 0x000500101004A000ULL || id == 0x000500101004A100ULL ||
           id == 0x000500101004A200ULL;
}

int main(int argc, char **argv)
{
    /* HOME opens the app's own SYSTEM menu; this must come before ProcUI starts. */
    OSEnableHomeButtonMenu(FALSE);
    WHBProcInit();
    /* Started from the Homebrew Launcher (Tiramisu), WHBProcInit makes HOME end the app on the spot: ProcUI shut down
     * underneath a running program, so the app's own HOME menu froze (#9). HOME opens that menu here too, and it has
     * Exit to Homebrew Launcher. Nothing else is registered with ProcUI yet. */
    if (launched_from_hbl()) ProcUIClearCallbacks();
    /* Before the drawing setup: a Pro Controller that reconnects before it is allowed stays unsupported. */
    input_init();
    /* Starting the sound system silences the loading music, which otherwise keeps looping. */
    AXInit();
    AXQuit();
    ui_init();
    ptr_begin();
    ui_splash("Starting...");

    ui_splash("Looking for drives...");
    uint64_t began = OSTicksToMilliseconds(OSGetSystemTime());
    vfs_init();
    launch_set_self(argc, argv);
    /* Started again in Health & Safety only to launch the vWii (picked under the Homebrew Launcher): do it now. */
    bool vwii_only = launch_pending();
    int mode = EXIT_LAUNCH;
    if (vwii_only) {
        ui_splash("Starting the vWii...");
        goto leave;
    }
    bool toggled = risk_startup_poll(2000, began);
    risk_load_forced();
    sfx_load_setting();
    ptr_ir_load_setting();
    ui_saver_load();
    launch_restore();
    colors_load();
    alarm_load();
    update_start(argc, argv);
    sfx_play(SFX_STARTUP); /* the soft tick of B; in TiVo mode, the TiVo Central chime */
    if (toggled) {
        if (!risk_toggle_forced())
            ui_message("RISKY MODE", C_RED, "Could not save the setting. Is the SD card writable?");
        else if (risk_forced())
            ui_message(
                "RISKY MODE FORCED ON", C_RED,
                "Dangerous permissions are now ALWAYS enabled, and stay that way every time this program starts. "
                "Nothing will ask for a warning or code first, except a one-time warning for the Wii U NAND.");
        else
            ui_message("RISKY MODE OFF", C_GREEN,
                       "Dangerous permissions are no longer forced. Risky changes ask for the warning and code again.");
    }
    /* already forced on from an earlier start: no dialog again (it was shown when it was turned on) */

    /* 1 (Y on the GamePad and other pads) held while starting: straight to the IR remote */
    if (irremote_shortcut_held()) irremote_run(true);

    mode = app_run();

    ui_splash("Unmounting...");
    risk_lock();
    update_shutdown();
    ftp_net_shutdown();
leave:
    vfs_shutdown();
    input_shutdown();

    /* g_quit_request means ProcUI already ended the app. A title may only leave through the Wii U Menu, with ProcUI
     * running; only Exit to Homebrew Launcher goes back to the launcher, which WHBProcShutdown does with
     * SYSRelaunchTitle, which can hang once the console was told to power off or go to the Wii U Menu (#9). */
    bool hbl = launched_from_hbl(), to_hbl = false;
    if (!g_quit_request) {
        if (mode == EXIT_LAUNCH) {
            if (!launch_now()) SYSLaunchMenu();
            while (WHBProcIsRunning()) {
            }
        } else if (mode == EXIT_POWEROFF) {
            OSShutdown();
            while (WHBProcIsRunning()) {
            }
        } else if (mode == EXIT_RESTART) {
            OSForceFullRelaunch();
            SYSLaunchMenu();
            while (WHBProcIsRunning()) {
            }
        } else if (mode == EXIT_REBOOT) {
            OSLaunchTitlel(OS_TITLE_ID_REBOOT, 0);
            while (WHBProcIsRunning()) {
            }
        } else if (mode == EXIT_LOADER && hbl) {
            to_hbl = true;
        } else {
            SYSLaunchMenu();
            while (WHBProcIsRunning()) {
            }
        }
    }
    /* Only after the foreground is handed back: shutting OSScreen down first left
     * the Wii U Menu black on both screens. */
    ui_shutdown();
    if (to_hbl || !hbl) WHBProcShutdown();
    return 0;
}
