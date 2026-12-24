// Modules and held files on Windows.
#ifdef _WIN32
#include <stdio.h>   // before base.h: names the printf flavour of MinGW
#include "host_private.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>

static wchar_t *wide_path(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = NEW_N(wchar_t, n);
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n)) return w;
    free(w);
    return NULL;
}

void *module_open(const char *path, char *err, size_t err_len) {
    wchar_t *w = wide_path(path);
    // Libraries the core needs come from its own folder or the system, never from the current directory.
    HMODULE lib = w ? LoadLibraryExW(w, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS) : NULL;
    DWORD code = GetLastError();
    free(w);
    if (!lib) {
        Buf b = {0};
        buf_fmt(&b, "LoadLibrary failed, error %u", (unsigned)code);
        scopy(err, err_len, b.p);
        buf_free(&b);
    }
    return (void *)lib;
}

void *module_symbol(void *lib, const char *name) {
    return (void *)(uintptr_t)GetProcAddress((HMODULE)lib, name);
}

void module_close(void *lib) { FreeLibrary((HMODULE)lib); }
i64 uptime_s(void) { return (i64)(GetTickCount64() / 1000); }

HeldResult held_open(HeldFile *f, const char *path) {
    f->on = false;
    wchar_t *w = wide_path(path);
    if (!w) return HELD_FAILED;
    // No sharing: the open handle itself is the lock.
    HANDLE h = CreateFileW(w, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD code = GetLastError();
    free(w);
    if (h == INVALID_HANDLE_VALUE) return code == ERROR_SHARING_VIOLATION ? HELD_BUSY : HELD_FAILED;
    f->h = (intptr_t)h;
    f->on = true;
    return HELD_OK;
}

static bool rewind_file(HANDLE h) { return SetFilePointerEx(h, (LARGE_INTEGER){0}, NULL, FILE_BEGIN); }

size_t held_read(HeldFile *f, char *out, size_t cap) {
    DWORD n = 0;
    HANDLE h = (HANDLE)f->h;
    DWORD want = (DWORD)MIN(cap, (size_t)65536);
    return rewind_file(h) && ReadFile(h, out, want, &n, NULL) ? n : 0;
}

bool held_write(HeldFile *f, const char *path, const char *p, size_t n, bool durable) {
    (void)path;   // NTFS journals the name with the file
    HANDLE h = (HANDLE)f->h;
    DWORD done = 0;
    if (n > 65536 || !rewind_file(h) || !SetEndOfFile(h)) return false;
    if (!WriteFile(h, p, (DWORD)n, &done, NULL) || done != n) return false;
    return !durable || FlushFileBuffers(h);
}

void held_close(HeldFile *f, const char *path, bool remove) {
    if (!f->on) return;
    if (remove) held_write(f, path, "", 0, false);   // empty means nothing, should the removal below lose a race
    CloseHandle((HANDLE)f->h);
    f->on = false;
    if (remove) file_remove(path);
}
#else
typedef int host_module_windows_is_empty_here;
#endif
