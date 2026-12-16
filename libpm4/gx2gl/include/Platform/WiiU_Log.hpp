#ifndef GX2GL_WIIU_LOG_HPP
#define GX2GL_WIIU_LOG_HPP

#include <coreinit/debug.h>
#include <stdarg.h>
#include <stdio.h>

/* GodModeU: gx2gl's messages also go to pm4.log (pm4.cpp), where a failed start can be read afterwards */
extern "C" void pm4_note(const char *line);

static inline void WiiU_Log(const char *format, ...) {
    va_list args;
    char buffer[1024];

    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    OSReport("%s\n", buffer);
    pm4_note(buffer);
}

static inline const char *WiiU_GetGX2GLInitLogPath(void) {
    return "gx2gl_init.log";
}

#endif
