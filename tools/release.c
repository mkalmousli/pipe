// Makes and uses the key that signs cores.
//   release keygen                      writes ~/.config/pipe/release.key (0600), prints the public key
//   release public                      prints the public key again
//   release sign <core file> --platform P --build N --version V --abi 1 -o DIR
//                                       copies the core into DIR and writes DIR/core-P.meta: that folder is the feed
//   release sign ... --install          also writes DIR/<build>/core.<ext> + core.meta, as in <data>/cores
#include "../core/update/meta.h"
#include "../third_party/monocypher/monocypher-ed25519.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static int die(const char *what) {
    fprintf(stderr, "release: %s\n", what);
    return 1;
}

static char *key_path(Arena *a) {
    const char *config = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    if (config && *config == '/') return arena_fmt(a, "%s/pipe/release.key", config);
    return home && *home == '/' ? arena_fmt(a, "%s/.config/pipe/release.key", home) : NULL;
}

static void print_hex(const u8 *p, size_t n) {
    for (size_t i = 0; i < n; i++) printf("%02x", p[i]);
    printf("\n");
}

static bool write_all(int fd, const u8 *p, size_t n) {
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return false;
        p += w;
        n -= (size_t)w;
    }
    return true;
}

static int keygen(Arena *a) {
    char *path = key_path(a);
    if (!path) return die("HOME is not set");
    char *dir = str_c(a, str(path));
    *strrchr(dir, '/') = 0;
    if (!dir_make(dir)) return die("cannot create the folder for the key");
    u8 seed[32], secret[64], public_key[32];
    if (!random_bytes(seed, sizeof seed)) return die("no random numbers");
    // EXCL: an existing key is never replaced, installed programs trust only that one.
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return die(errno == EEXIST ? "there is a key already; it stays as it is" : "cannot create the key file");
    crypto_ed25519_key_pair(secret, public_key, seed);   // wipes the seed
    bool ok = !fchmod(fd, 0600) && write_all(fd, secret, sizeof secret) && !fsync(fd);
    ok = !close(fd) && ok;
    crypto_wipe(secret, sizeof secret);
    if (!ok) return unlink(path), die("cannot write the key file");
    print_hex(public_key, sizeof public_key);
    return 0;
}

static bool read_key(Arena *a, u8 secret[64]) {
    char *path = key_path(a);
    struct stat st;
    Buf b = {0};
    if (!path || stat(path, &st)) return die("no key yet: run `release keygen`"), false;
    if (st.st_mode & 077) return die("the key file must be readable by its owner only (chmod 600)"), false;
    bool ok = file_read(path, 64, &b) && b.n == 64;
    if (ok) {
        memcpy(secret, b.p, 64);
        crypto_wipe(b.p, b.n);
    }
    buf_free(&b);
    if (!ok) die("the key file is damaged");
    return ok;
}

static const char *extension(const char *platform) {
    return !strncmp(platform, "windows", 7) ? "dll" : !strncmp(platform, "macos", 5) ? "dylib" : "so";
}

typedef struct Args { const char *file, *platform, *version, *out; i64 build, abi; bool install; } Args;

static bool parse(int argc, char **argv, Args *o) {
    for (int i = 2; i < argc; i++) {
        const char *k = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(k, "--install")) { o->install = true; continue; }
        if (k[0] != '-') {
            if (o->file) return false;
            o->file = k;
            continue;
        }
        if (!v) return false;
        i++;
        if (!strcmp(k, "--platform")) o->platform = v;
        else if (!strcmp(k, "--version")) o->version = v;
        else if (!strcmp(k, "-o")) o->out = v;
        else if (!strcmp(k, "--build")) { if (!str_i64(str(v), &o->build)) return false; }
        else if (!strcmp(k, "--abi")) { if (!str_i64(str(v), &o->abi)) return false; }
        else return false;
    }
    return o->file && o->platform && o->version && o->out && o->build > 0 && o->abi > 0 && o->abi < 1 << 20;
}

static int sign(Arena *a, int argc, char **argv) {
    Args o = {0};
    if (!parse(argc, argv, &o)) return die("usage: release sign <core file> --platform P --build N --version V --abi 1 -o DIR [--install]");
    Buf core = {0}, text = {0};
    if (!file_read(o.file, 256u << 20, &core) || !core.n) return die("cannot read the core file");
    CoreMeta m = {.abi = (u32)o.abi, .build = (u64)o.build, .size = core.n}, check;
    const char *name = arena_fmt(a, "core-%lld-%s.%s", (long long)o.build, o.platform, extension(o.platform));
    if (strlen(o.version) >= sizeof m.version || strlen(o.platform) >= sizeof m.platform || strlen(name) >= sizeof m.file) return die("a name is too long");
    scopy(m.version, sizeof m.version, o.version);
    scopy(m.platform, sizeof m.platform, o.platform);
    scopy(m.file, sizeof m.file, name);
    crypto_blake2b(m.hash, sizeof m.hash, (const u8 *)core.p, core.n);
    u8 secret[64];
    if (!read_key(a, secret)) return 1;
    meta_write(&text, &m, secret);
    char err[160] = "";
    bool ok = meta_verify((Str){text.p, text.n}, secret + 32, &check, err, sizeof err);   // the public half
    crypto_wipe(secret, sizeof secret);
    if (!ok) return die(arena_fmt(a, "the result would not be accepted: %s", err));
    // The core first: a feed never names a file that is not there yet.
    ok = dir_make(o.out) && file_write_atomic(arena_fmt(a, "%s/%s", o.out, name), core.p, core.n) &&
         file_write_atomic(arena_fmt(a, "%s/core-%s.meta", o.out, o.platform), text.p, text.n);
    if (ok && o.install) {
        const char *dir = arena_fmt(a, "%s/%lld", o.out, (long long)o.build);
        ok = dir_make(dir) && file_write_atomic(arena_fmt(a, "%s/core.%s", dir, extension(o.platform)), core.p, core.n) &&
             file_write_atomic(arena_fmt(a, "%s/core.meta", dir), text.p, text.n);
    }
    buf_free(&core);
    buf_free(&text);
    if (!ok) return die("cannot write the output");
    printf("%s/core-%s.meta\n", o.out, o.platform);
    return 0;
}

int main(int argc, char **argv) {
    Arena a = {0};
    int r;
    if (argc == 2 && !strcmp(argv[1], "keygen")) r = keygen(&a);
    else if (argc == 2 && !strcmp(argv[1], "public")) {
        u8 secret[64];
        r = !read_key(&a, secret);
        if (!r) print_hex(secret + 32, 32);
        crypto_wipe(secret, sizeof secret);
    } else if (argc > 2 && !strcmp(argv[1], "sign")) r = sign(&a, argc, argv);
    else r = die("usage: release keygen | public | sign ...");
    arena_free(&a);
    return r;
}
