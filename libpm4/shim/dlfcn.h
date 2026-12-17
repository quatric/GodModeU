/* libpm4: the Wii U has no dlopen. projectM's GL resolver tries the system's GL libraries first and then the
 * resolver GodModeU hands it (gx2gl's GX2GL_GetProcAddress), so these just say there are none. */
#ifndef PM4_DLFCN_H
#define PM4_DLFCN_H
#define RTLD_LAZY    1
#define RTLD_NOW     2
#define RTLD_GLOBAL  0x100
#define RTLD_LOCAL   0
#define RTLD_NOLOAD  4
#define RTLD_DEFAULT ((void *)0)
#ifdef __cplusplus
extern "C" {
#endif
static inline void *dlopen(const char *file, int mode)
{
    (void)file;
    (void)mode;
    return 0;
}
static inline void *dlsym(void *handle, const char *name)
{
    (void)handle;
    (void)name;
    return 0;
}
static inline int dlclose(void *handle)
{
    (void)handle;
    return 0;
}
static inline char *dlerror(void)
{
    return (char *)"no dynamic libraries on the Wii U";
}
#ifdef __cplusplus
}
#endif
#endif
