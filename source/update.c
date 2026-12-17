#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <whb/proc.h>
#include <wiiuupdate.h>

#include "update.h"
#include "app.h"
#include "ui.h"
#include "input.h"

/* Runs on the update library's download thread. WHBProcIsRunning (ProcUIProcessMessages) may only be called from the
 * main thread: from another one it can swallow the HOME/EXIT message or block while the app is in the background,
 * and the main thread then waits for it forever. The main thread's own polls set g_quit_request instead. */
static int quit_check(void)
{
    return g_quit_request;
}

/* Under Aroma the update library asks the RPX loader which file is running. The Homebrew Launcher (Tiramisu) has
 * no RPX loader, so without this the update went to a new sd:/wiiu/apps/GodModeU/ as a .wuhb, which Tiramisu can't
 * start, and the .rpx that was running stayed old (#9). */
static void hbl_app_path(int argc, char **argv)
{
    if (!launched_from_hbl()) return;
    struct stat st;
    if (argc > 0 && argv && argv[0]) {
        const char *a = argv[0];
        size_t n = strlen(a);
        char fs[300] = "";
        if (!strncmp(a, "sd:/", 4))
            snprintf(fs, sizeof(fs), "fs:/vol/external01/%s", a + 4);
        else if (!strncmp(a, "fs:/vol/external01/", 19))
            snprintf(fs, sizeof(fs), "%s", a);
        else if (!strncmp(a, "/vol/external01/", 16))
            snprintf(fs, sizeof(fs), "fs:%s", a);
        if (n > 4 && !strcasecmp(a + n - 4, ".rpx") && fs[0] && stat(fs, &st) == 0) {
            WIIUUPDATE_SetAppPath(a);
            return;
        }
    }
    if (stat("fs:/vol/external01/wiiu/apps/GodModeU/GodModeU.rpx", &st) == 0)
        WIIUUPDATE_SetAppPath("sd:/wiiu/apps/GodModeU/GodModeU.rpx");
}

void update_start(int argc, char **argv)
{
    hbl_app_path(argc, argv);
    WIIUUPDATE_SetQuitCheck(quit_check);
    WIIUUPDATE_SetUserAgent("GodModeU/" GMW_VERSION
                            " ( https://github.com/quatric/GodModeU )"); /* MusicBrainz asks for it */
    WIIUUPDATE_Start("quatric", "GodModeU", GMW_VERSION);
}

int update_poll(void)
{
    if (!WIIUUPDATE_TakeNotice()) return 0;

    char text[320];
    snprintf(text, sizeof(text), "%s\n\n%s", WIIUUPDATE_Message(),
             WIIUUPDATE_CanInstall() ? "Download and install it now?"
                                     : "Get it from:\n"
                                       "github.com/quatric/GodModeU/releases");
    if (!WIIUUPDATE_CanInstall()) {
        ui_message("UPDATE AVAILABLE", C_CYAN, text);
        return 1;
    }
    if (!ui_confirm("UPDATE AVAILABLE", C_CYAN, text)) return 1;

    if (WIIUUPDATE_Install() != 0) {
        ui_message("UPDATE", C_RED, "Couldn't start the update.");
        return 1;
    }
    ui_busy_begin("update");
    for (;;) {
        wiiuupdate_install_state st = WIIUUPDATE_InstallState();
        if (st == WIIUUPDATE_INSTALL_DONE || st == WIIUUPDATE_INSTALL_FAILED) break;
        if (!WHBProcIsRunning()) {
            g_quit_request = true;
            break;
        }
        if (st == WIIUUPDATE_INSTALL_DOWNLOADING && input_cancel_held()) WIIUUPDATE_Cancel();
        ui_busy_progress((u64)WIIUUPDATE_Progress(), 100);
        ui_busy_tick();
        usleep(50000);
    }
    ui_busy_end();

    if (WIIUUPDATE_InstallState() == WIIUUPDATE_INSTALL_DONE) {
        ui_message(
            "UPDATED", C_GREEN,
            launched_from_hbl()
                ? "The new version is installed.\n\nGodModeU will close now; start it again from the Homebrew Launcher."
                : "The new version is installed.\n\nGodModeU will close now; start it again from the Wii U Menu.");
        return 2;
    }
    snprintf(text, sizeof(text), "The update failed: %s.\n\nThe installed copy was not changed.",
             WIIUUPDATE_InstallError());
    ui_message("UPDATE FAILED", C_RED, text);
    return 1;
}

void update_shutdown(void)
{
    WIIUUPDATE_Cancel(); /* a check still running stops now instead of finishing first */
    WIIUUPDATE_Shutdown();
}
