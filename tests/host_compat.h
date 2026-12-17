/* The few POSIX calls the Libretro harness needs, for Windows hosts. */
#ifndef BALLERCADE_HOST_COMPAT_H
#define BALLERCADE_HOST_COMPAT_H

#ifdef _WIN32

#include <direct.h>
#include <process.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <windows.h>

#define RTLD_NOW 0
#define RTLD_LOCAL 0

static inline void *dlopen(const char *path, int mode) {
    (void)mode;
    return (void *)LoadLibraryA(path);
}

static inline void *dlsym(void *module, const char *name) {
    FARPROC function = GetProcAddress((HMODULE)module, name);
    void *address = NULL;
    _Static_assert(sizeof(function) == sizeof(address), "function pointer size");
    memcpy(&address, &function, sizeof(address));
    return address;
}

static inline int dlclose(void *module) {
    return FreeLibrary((HMODULE)module) ? 0 : -1;
}

/* Replaces the XXXXXX suffix with a name unique to this process. */
static inline char *mkdtemp(char *pattern) {
    size_t length = strlen(pattern);
    if (length < 6u) return NULL;
    for (unsigned attempt = 0u; attempt < 100u; attempt++) {
        (void)snprintf(pattern + length - 6u, 7u, "%04x%02u",
                       (unsigned)_getpid() & 0xffffu, attempt);
        if (_mkdir(pattern) == 0) return pattern;
    }
    return NULL;
}

/* The harness writes its scratch directory under the working directory. */
#define BALLERCADE_SCRATCH_PATTERN "ballercade-libretro.XXXXXX"

#else

#include <dlfcn.h>
#include <stdlib.h>
#include <unistd.h>

#define BALLERCADE_SCRATCH_PATTERN "/tmp/ballercade-libretro.XXXXXX"

#endif
#endif
