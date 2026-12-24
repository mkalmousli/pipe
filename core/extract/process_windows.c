// Windows protocol pipes, restricted handle inheritance, and a kill-on-close job.
#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include "process.h"
#include <windows.h>
#include <stdlib.h>
#include <wchar.h>

typedef struct XWrite {
    OVERLAPPED operation;
    u8 bytes[16384];
    bool pending;
} XWrite;

static wchar_t *wide(Arena *a, const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    if (!n)
        return NULL;
    wchar_t *p = arena_alloc(a, (size_t)n * sizeof(*p));
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, p, n) ? p : NULL;
}

static wchar_t *command(Arena *a, const char *const argv[])
{
    Buf line = {0};
    for (size_t i = 0; argv[i]; ++i) {
        buf_str(&line, i ? " \"" : "\"");
        const char *p = argv[i];
        for (;;) {
            size_t slashes = 0;
            while (*p == '\\') {
                ++slashes;
                ++p;
            }
            if (*p == '"' || !*p)
                slashes *= 2;
            if (*p == '"')
                ++slashes;
            while (slashes--)
                buf_str(&line, "\\");
            if (!*p)
                break;
            buf_add(&line, p++, 1);
        }
        buf_str(&line, "\"");
    }
    wchar_t *result = wide(a, line.p);
    buf_free(&line);
    return result;
}

static int env_order(const void *a, const void *b)
{
    return _wcsicmp(*(const wchar_t *const *)a, *(const wchar_t *const *)b);
}

static wchar_t *environment(Arena *a, const XEnv *env, size_t nenv)
{
    LPWCH original = GetEnvironmentStringsW();
    if (!original)
        return NULL;
    size_t count = 0;
    for (const wchar_t *p = original; *p; p += wcslen(p) + 1)
        ++count;
    const wchar_t **entries = arena_alloc(a, (count + nenv + 1) * sizeof(*entries));
    const wchar_t **names = arena_alloc(a, (nenv + 1) * sizeof(*names));
    size_t used = 0;
    bool ok = true;
    for (size_t i = 0; i < nenv && ok; ++i) {
        names[i] = wide(a, env[i].name);
        ok = names[i] != NULL;
        if (ok && env[i].value) {
            entries[used] = wide(a, arena_fmt(a, "%s=%s", env[i].name, env[i].value));
            ok = entries[used++] != NULL;
        }
    }
    wchar_t *block = NULL;
    if (ok) {
        for (const wchar_t *p = original; *p; p += wcslen(p) + 1) {
            size_t i = 0;
            for (; i < nenv; ++i) {
                size_t n = wcslen(names[i]);
                if (!_wcsnicmp(p, names[i], n) && p[n] == L'=')
                    break;
            }
            if (i == nenv)
                entries[used++] = p;
        }
        qsort(entries, used, sizeof(*entries), env_order);
        size_t length = 2;
        for (size_t i = 0; i < used; ++i)
            length += wcslen(entries[i]) + 1;
        block = arena_alloc(a, length * sizeof(*block));
        wchar_t *at = block;
        for (size_t i = 0; i < used; ++i) {
            size_t n = wcslen(entries[i]) + 1;
            memcpy(at, entries[i], n * sizeof(*at));
            at += n;
        }
    }
    FreeEnvironmentStringsW(original);
    return block;
}

static void close_handle(HANDLE h)
{
    if (h && h != INVALID_HANDLE_VALUE)
        CloseHandle(h);
}

static bool input_pipe(HANDLE *parent, HANDLE *child, SECURITY_ATTRIBUTES *inherit)
{
    u64 random;
    if (!random_bytes(&random, sizeof(random)))
        return false;
    wchar_t name[96];
    swprintf(name, COUNT(name), L"\\\\.\\pipe\\pipe-extract-%016llx", (unsigned long long)random);
    *parent = CreateNamedPipeW(name, PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED |
                             FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_REJECT_REMOTE_CLIENTS,
                             1, 16384, 0, 0, NULL);
    if (*parent == INVALID_HANDLE_VALUE)
        return false;
    *child = CreateFileW(name, GENERIC_READ, 0, inherit, OPEN_EXISTING, 0, NULL);
    return *child != INVALID_HANDLE_VALUE;
}

bool xp_start(XProcess *p, const char *const argv[], const XEnv *env, size_t nenv)
{
    Arena mem = {0};
    wchar_t *line = command(&mem, argv);
    wchar_t *block = environment(&mem, env, nenv);
    SECURITY_ATTRIBUTES inherit = {sizeof(inherit), NULL, TRUE};
    HANDLE in = NULL, input = NULL, out = NULL, output = NULL, err = NULL;
    HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE job = CreateJobObjectW(NULL, NULL);
    PROCESS_INFORMATION process = {0};
    STARTUPINFOEXW startup = {0};
    startup.StartupInfo.cb = sizeof(startup);
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    startup.lpAttributeList = arena_alloc(&mem, size);
    bool attrs = InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
                                               JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    limits.ProcessMemoryLimit = 1024u * 1024u * 1024u;
    bool ok = attrs && event && job && line && block &&
              SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) &&
              input_pipe(&input, &in, &inherit) && CreatePipe(&output, &out, &inherit, 16384) &&
              SetHandleInformation(output, HANDLE_FLAG_INHERIT, 0);
    if (ok) {
        err = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                          &inherit, OPEN_EXISTING, 0, NULL);
        HANDLE handles[] = {in, out, err};
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = in;
        startup.StartupInfo.hStdOutput = out;
        startup.StartupInfo.hStdError = err;
        ok = err != INVALID_HANDLE_VALUE &&
             UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                       handles, sizeof(handles), NULL, NULL) &&
             CreateProcessW(NULL, line, NULL, NULL, TRUE,
                            EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_SUSPENDED |
                            CREATE_UNICODE_ENVIRONMENT, block, NULL, &startup.StartupInfo, &process);
    }
    if (ok)
        ok = AssignProcessToJobObject(job, process.hProcess) && ResumeThread(process.hThread) != (DWORD)-1;
    close_handle(process.hThread);
    close_handle(in);
    close_handle(out);
    close_handle(err);
    if (attrs)
        DeleteProcThreadAttributeList(startup.lpAttributeList);
    arena_free(&mem);
    if (ok) {
        *p = (XProcess){job, process.hProcess, input, output, event, NEW(XWrite)};
        return true;
    }
    if (process.hProcess) {
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, INFINITE);
        close_handle(process.hProcess);
    }
    close_handle(job);
    close_handle(input);
    close_handle(output);
    close_handle(event);
    return false;
}

int xp_read(XProcess *p, void *data, size_t n)
{
    DWORD available, got;
    if (!PeekNamedPipe(p->output, NULL, 0, NULL, &available, NULL))
        return -1;
    if (!available)
        return WaitForSingleObject(p->child, 0) == WAIT_OBJECT_0 ? -1 : 0;
    return ReadFile(p->output, data, (DWORD)MIN(n, available), &got, NULL) ? (int)got : -1;
}

int xp_write(XProcess *p, const void *data, size_t n)
{
    XWrite *w = p->write_state;
    DWORD sent;
    if (w->pending) {
        if (!GetOverlappedResult(p->input, &w->operation, &sent, FALSE))
            return GetLastError() == ERROR_IO_INCOMPLETE ? 0 : -1;
        w->pending = false;
        return sent ? (int)sent : -1;
    }
    size_t want = MIN(n, sizeof(w->bytes));
    memcpy(w->bytes, data, want);
    w->operation = (OVERLAPPED){.hEvent = p->write_event};
    ResetEvent(p->write_event);
    if (WriteFile(p->input, w->bytes, (DWORD)want, &sent, &w->operation))
        return sent ? (int)sent : -1;
    w->pending = GetLastError() == ERROR_IO_PENDING;
    return w->pending ? 0 : -1;
}

void xp_stop(XProcess *p)
{
    if (!p->child)
        return;
    TerminateJobObject(p->job, 1);
    XWrite *w = p->write_state;
    if (w->pending) {
        DWORD unused;
        CancelIoEx(p->input, &w->operation);
        (void)GetOverlappedResult(p->input, &w->operation, &unused, TRUE);
    }
    WaitForSingleObject(p->child, INFINITE);
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION members;
    while (QueryInformationJobObject(p->job, JobObjectBasicAccountingInformation,
                                     &members, sizeof(members), NULL) && members.ActiveProcesses)
        Sleep(1);
    close_handle(p->child);
    close_handle(p->job);
    close_handle(p->input);
    close_handle(p->output);
    close_handle(p->write_event);
    free(w);
    *p = (XProcess){0};
}

bool xl_take(XLock *lock, const char *path, bool shared)
{
    Arena mem = {0};
    const wchar_t *name = wide(&mem, path);
    HANDLE file = name ? CreateFileW(name, GENERIC_READ | GENERIC_WRITE,
                  FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL)
                       : INVALID_HANDLE_VALUE;
    arena_free(&mem);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    OVERLAPPED at = {0};
    if (!LockFileEx(file, LOCKFILE_FAIL_IMMEDIATELY | (shared ? 0 : LOCKFILE_EXCLUSIVE_LOCK), 0, 1, 0, &at)) {
        close_handle(file);
        return false;
    }
    *lock = (XLock){(intptr_t)file, true};
    return true;
}

void xl_drop(XLock *lock)
{
    if (lock->held)
        close_handle((HANDLE)lock->handle);
    *lock = (XLock){0};
}
#endif
