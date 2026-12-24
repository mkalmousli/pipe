// Windows file I/O with UTF-16 paths and reparse-safe directory removal.
#ifdef _WIN32
#include <stdio.h>
#include "base.h"

#include <stdlib.h>
#include <wchar.h>
#include <windows.h>

static bool missing(DWORD error)
{
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

static size_t root_length(const wchar_t *path)
{
    if (!wcsncmp(path, L"\\\\?\\UNC\\", 8)) {
        const wchar_t *server = path + 8;
        const wchar_t *share = wcschr(server, L'\\');
        if (!share || share == server || !share[1] || share[1] == L'\\')
            return 0;
        const wchar_t *end = wcschr(share + 1, L'\\');
        return end ? (size_t)(end - path) + 1 : wcslen(path);
    }
    if (!wcsncmp(path, L"\\\\?\\", 4) &&
        ((path[4] >= L'A' && path[4] <= L'Z') || (path[4] >= L'a' && path[4] <= L'z')) &&
        path[5] == L':' && path[6] == L'\\')
        return 7;
    return 0;
}

static wchar_t *wide_path(const char *path)
{
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (n <= 1)
        return NULL;
    wchar_t *input = NEW_N(wchar_t, n);
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, input, n)) {
        free(input);
        return NULL;
    }
    for (wchar_t *c = input; *c; ++c)
        if (*c == L'/')
            *c = L'\\';

    if (!wcsncmp(input, L"\\\\?\\", 4)) {
        if (root_length(input))
            return input;
        free(input);
        return NULL;
    }
    if (!wcsncmp(input, L"\\\\.\\", 4)) {
        free(input);
        return NULL;
    }

    DWORD need = GetFullPathNameW(input, 0, NULL, NULL);
    if (!need || need > 32767) {
        free(input);
        return NULL;
    }
    wchar_t *wide = NEW_N(wchar_t, (size_t)need + 8);
    DWORD actual = GetFullPathNameW(input, need, wide + 8, NULL);
    free(input);
    if (!actual || actual >= need) {
        free(wide);
        return NULL;
    }
    if (wide[8] == L'\\' && wide[9] == L'\\') {
        memmove(wide + 8, wide + 10, ((size_t)actual - 1) * sizeof(*wide));
        memcpy(wide, L"\\\\?\\UNC\\", 8 * sizeof(*wide));
    } else {
        memmove(wide + 4, wide + 8, ((size_t)actual + 1) * sizeof(*wide));
        memcpy(wide, L"\\\\?\\", 4 * sizeof(*wide));
    }
    if (!root_length(wide)) {
        free(wide);
        return NULL;
    }
    return wide;
}

bool file_read(const char *path, size_t max, Buf *out)
{
    wchar_t *wide = wide_path(path);
    if (!wide)
        return false;
    HANDLE file = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    free(wide);
    if (file == INVALID_HANDLE_VALUE)
        return false;

    LARGE_INTEGER size;
    bool ok = GetFileType(file) == FILE_TYPE_DISK && GetFileSizeEx(file, &size) &&
              (u64)size.QuadPart <= max;
    Buf data = {0};
    char chunk[16384];
    while (ok) {
        size_t left = max - data.n;
        DWORD want = (DWORD)(left < sizeof(chunk) ? left + 1 : sizeof(chunk));
        DWORD got;
        if (!ReadFile(file, chunk, want, &got, NULL) || got > left || got >= SIZE_MAX - data.n) {
            ok = false;
            break;
        }
        if (!got)
            break;
        buf_add(&data, chunk, got);
    }
    if (!CloseHandle(file))
        ok = false;
    if (ok) {
        if (!data.p)
            buf_add(&data, NULL, 0);
        buf_free(out);
        *out = data;
    } else {
        buf_free(&data);
    }
    return ok;
}

static HANDLE create_temp(wchar_t *path, wchar_t *suffix)
{
    static const wchar_t hex[] = L"0123456789abcdef";
    for (int attempt = 0; attempt < 16; ++attempt) {
        u8 bytes[12];
        if (!random_bytes(bytes, sizeof(bytes)))
            break;
        for (size_t i = 0; i < sizeof(bytes); ++i) {
            suffix[2 * i] = hex[bytes[i] >> 4];
            suffix[2 * i + 1] = hex[bytes[i] & 15];
        }
        HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE)
            return file;
        if (GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS)
            break;
    }
    return INVALID_HANDLE_VALUE;
}

bool file_write_atomic(const char *path, const void *p, size_t n)
{
    wchar_t *wide = wide_path(path);
    if (!wide)
        return false;
    const wchar_t *slash = wcsrchr(wide, L'\\');
    if (!slash[1]) {
        free(wide);
        return false;
    }
    size_t dir = (size_t)(slash - wide) + 1;
    wchar_t *temp = NEW_N(wchar_t, dir + 31);
    memcpy(temp, wide, dir * sizeof(*temp));
    memcpy(temp + dir, L".pipe-", 6 * sizeof(*temp));
    HANDLE file = create_temp(temp, temp + dir + 6);
    bool ok = file != INVALID_HANDLE_VALUE;
    if (ok) {
        const char *bytes = p;
        while (n) {
            DWORD sent;
            DWORD chunk = (DWORD)MIN(n, (size_t)1024 * 1024);
            if (!WriteFile(file, bytes, chunk, &sent, NULL) || !sent) {
                ok = false;
                break;
            }
            bytes += sent;
            n -= sent;
        }
        if (ok)
            ok = FlushFileBuffers(file) != 0;
        if (!CloseHandle(file))
            ok = false;
        if (ok)
            ok = MoveFileExW(temp, wide, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
        if (!ok)
            DeleteFileW(temp);
    }
    free(temp);
    free(wide);
    return ok;
}

bool file_exists(const char *path)
{
    wchar_t *wide = wide_path(path);
    if (!wide)
        return false;
    DWORD attrs = GetFileAttributesW(wide);
    free(wide);
    return attrs != INVALID_FILE_ATTRIBUTES;
}

i64 file_size(const char *path)
{
    wchar_t *wide = wide_path(path);
    if (!wide)
        return -1;
    HANDLE file = CreateFileW(wide, FILE_READ_ATTRIBUTES,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    free(wide);
    if (file == INVALID_HANDLE_VALUE)
        return -1;
    LARGE_INTEGER size;
    bool ok = GetFileSizeEx(file, &size) != 0;
    CloseHandle(file);
    return ok ? size.QuadPart : -1;
}

static bool remove_leaf(const wchar_t *wide, DWORD attrs)
{
    BOOL removed = attrs & FILE_ATTRIBUTE_DIRECTORY ? RemoveDirectoryW(wide) : DeleteFileW(wide);
    return removed || missing(GetLastError());
}

bool file_remove(const char *path)
{
    wchar_t *wide = wide_path(path);
    if (!wide)
        return false;
    DWORD attrs = GetFileAttributesW(wide);
    bool ok;
    if (attrs == INVALID_FILE_ATTRIBUTES)
        ok = missing(GetLastError());
    else if ((attrs & FILE_ATTRIBUTE_DIRECTORY) && !(attrs & FILE_ATTRIBUTE_REPARSE_POINT))
        ok = false;
    else
        ok = remove_leaf(wide, attrs);
    free(wide);
    return ok;
}

bool file_rename(const char *from, const char *to)
{
    wchar_t *src = wide_path(from), *dst = wide_path(to);
    bool ok = src && dst && MoveFileExW(src, dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    free(src);
    free(dst);
    return ok;
}

static bool make_one(const wchar_t *path)
{
    if (CreateDirectoryW(path, NULL))
        return true;
    if (GetLastError() != ERROR_ALREADY_EXISTS)
        return false;
    DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

bool dir_make(const char *path)
{
    wchar_t *wide = wide_path(path);
    if (!wide)
        return false;
    size_t root = root_length(wide), n = wcslen(wide);
    while (n > root && wide[n - 1] == L'\\')
        wide[--n] = L'\0';
    bool ok = true;
    if (n == root) {
        DWORD attrs = GetFileAttributesW(wide);
        ok = attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
    } else {
        for (wchar_t *c = wide + root; *c; ++c) {
            if (*c != L'\\' || c[-1] == L'\\')
                continue;
            *c = L'\0';
            ok = make_one(wide);
            *c = L'\\';
            if (!ok)
                break;
        }
        if (ok)
            ok = make_one(wide);
    }
    free(wide);
    return ok;
}

static HANDLE find_first(const wchar_t *path, WIN32_FIND_DATAW *entry)
{
    size_t n = wcslen(path);
    wchar_t *pattern = NEW_N(wchar_t, n + 3);
    memcpy(pattern, path, n * sizeof(*path));
    if (path[n - 1] != L'\\')
        pattern[n++] = L'\\';
    pattern[n] = L'*';
    HANDLE find = FindFirstFileW(pattern, entry);
    DWORD error = GetLastError();
    free(pattern);
    SetLastError(error);
    return find;
}

static bool dot_entry(const wchar_t *name)
{
    return name[0] == L'.' && (!name[1] || (name[1] == L'.' && !name[2]));
}

bool dir_list(const char *path, bool (*fn)(void *, const char *, bool), void *ctx)
{
    wchar_t *wide = wide_path(path);
    if (!wide)
        return false;
    WIN32_FIND_DATAW entry;
    HANDLE find = find_first(wide, &entry);
    DWORD error = GetLastError();
    free(wide);
    if (find == INVALID_HANDLE_VALUE)
        return error == ERROR_FILE_NOT_FOUND;
    bool ok = true;
    for (;;) {
        if (!dot_entry(entry.cFileName)) {
            char name[4 * COUNT(entry.cFileName)];
            if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, entry.cFileName,
                                     -1, name, COUNT(name), NULL, NULL)) {
                ok = false;
                break;
            }
            bool is_dir = (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                          !(entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
            if (!fn(ctx, name, is_dir))
                break;
        }
        if (!FindNextFileW(find, &entry)) {
            ok = GetLastError() == ERROR_NO_MORE_FILES;
            break;
        }
    }
    return FindClose(find) && ok;
}

typedef struct Removal {
    struct Removal *parent;
    HANDLE lock, find;
    size_t n;
    WIN32_FIND_DATAW entry;
    bool pending;
} Removal;

static HANDLE open_dir(const wchar_t *path, DWORD *attrs)
{
    // Keeping this handle open prevents renames and reparse changes during traversal.
    HANDLE dir = CreateFileW(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (dir == INVALID_HANDLE_VALUE)
        return dir;
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(dir, &info)) {
        DWORD error = GetLastError();
        CloseHandle(dir);
        SetLastError(error);
        return INVALID_HANDLE_VALUE;
    }
    *attrs = info.dwFileAttributes;
    return dir;
}

static bool remove_tree(wchar_t **wide_ptr, size_t n)
{
    wchar_t *wide = *wide_ptr;
    size_t cap = n + 1;
    Removal *top = NULL;
    bool ok = true;
    do {
        DWORD attrs;
        HANDLE lock = open_dir(wide, &attrs);
        if (lock == INVALID_HANDLE_VALUE) {
            ok = missing(GetLastError());
        } else if (!(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) {
            CloseHandle(lock);
            ok = (top || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) && remove_leaf(wide, attrs);
        } else {
            Removal *next = NEW(Removal);
            next->lock = lock;
            next->parent = top;
            next->n = n;
            next->find = find_first(wide, &next->entry);
            next->pending = next->find != INVALID_HANDLE_VALUE;
            ok = next->pending || GetLastError() == ERROR_FILE_NOT_FOUND;
            top = next;
        }

        bool descend = false;
        while (top && ok && !descend) {
            if (!top->pending && top->find != INVALID_HANDLE_VALUE) {
                top->pending = FindNextFileW(top->find, &top->entry) != 0;
                if (!top->pending && GetLastError() != ERROR_NO_MORE_FILES) {
                    ok = false;
                    break;
                }
            }
            if (!top->pending) {
                Removal *done = top;
                top = done->parent;
                wide[done->n] = L'\0';
                if (done->find != INVALID_HANDLE_VALUE)
                    FindClose(done->find);
                CloseHandle(done->lock);
                ok = remove_leaf(wide, FILE_ATTRIBUTE_DIRECTORY);
                free(done);
                continue;
            }

            top->pending = false;
            const wchar_t *name = top->entry.cFileName;
            if (dot_entry(name))
                continue;
            size_t len = wcslen(name);
            n = top->n + 1 + len;
            if (n >= 32767) {
                ok = false;
                break;
            }
            if (n >= cap) {
                cap = MAX(cap * 2, n + 1);
                wide = xrealloc(wide, cap * sizeof(*wide));
                *wide_ptr = wide;
            }
            wide[top->n] = L'\\';
            memcpy(wide + top->n + 1, name, (len + 1) * sizeof(*name));
            // Open entries again with OPEN_REPARSE_POINT before following a directory.
            descend = true;
        }
        if (!descend)
            break;
    } while (ok);

    while (top) {
        Removal *done = top;
        top = done->parent;
        if (done->find != INVALID_HANDLE_VALUE)
            FindClose(done->find);
        CloseHandle(done->lock);
        free(done);
    }
    return ok;
}

bool dir_remove(const char *path)
{
    if (strlen(path) < 8)
        return false;
    const char *part = path;
    while (*part) {
        size_t len = strcspn(part, "/\\");
        if (len == 2 && part[0] == '.' && part[1] == '.')
            return false;
        part += len;
        if (*part)
            ++part;
    }

    wchar_t *wide = wide_path(path);
    if (!wide)
        return false;
    size_t n = wcslen(wide), root = root_length(wide);
    while (n > root && wide[n - 1] == L'\\')
        wide[--n] = L'\0';

    bool ok = false;
    HANDLE *parents = NULL;
    size_t count = 0;
    if (n > root && n < 32767 && n - (wide[4] == L'U' ? 6 : 4) >= 8) {
        parents = NEW_N(HANDLE, n / 2 + 1);
        for (size_t i = root;; ++i) {
            if (i != root && wide[i] == L'\0') {
                ok = !dot_entry(wcsrchr(wide, L'\\') + 1) && remove_tree(&wide, n);
                break;
            }
            if (i != root && (wide[i] != L'\\' || wide[i - 1] == L'\\'))
                continue;
            wchar_t saved = wide[i];
            wide[i] = L'\0';
            DWORD attrs;
            HANDLE lock = open_dir(wide, &attrs);
            wide[i] = saved;
            if (lock == INVALID_HANDLE_VALUE) {
                ok = missing(GetLastError());
                break;
            }
            parents[count++] = lock;
            if (!(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
                break;
        }
    }
    while (count)
        CloseHandle(parents[--count]);
    free(parents);
    free(wide);
    return ok;
}
#endif
