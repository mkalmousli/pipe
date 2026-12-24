// Reads and writes core.meta. Strict: exactly these lines in exactly this order, so there is one way to say
// a thing and nothing unsigned is ever looked at.
#include "meta.h"
#include "../../third_party/monocypher/monocypher-ed25519.h"

#define MAX_CORE_SIZE (256ll << 20)

static bool refuse(char *err, size_t n, const char *why) {
    if (err && n) scopy(err, n, why);
    return false;
}

static int hex_digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

static bool hex_read(Str s, u8 *out, size_t n) {
    if (s.n != n * 2) return false;
    for (size_t i = 0; i < n; i++) {
        int hi = hex_digit(s.p[2 * i]), lo = hex_digit(s.p[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (u8)(hi << 4 | lo);
    }
    return true;
}

static void hex_write(Buf *b, const u8 *p, size_t n) {
    for (size_t i = 0; i < n; i++) buf_fmt(b, "%02x", p[i]);
}

// Letters, digits and ._- only: such a name can be used in a path and in a URL as it is.
static bool plain_name(Str s, char *out, size_t cap) {
    if (!s.n || s.n >= cap || s.p[0] == '.' || s.p[0] == '-') return false;
    for (size_t i = 0; i < s.n; i++) {
        char c = s.p[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) return false;
    }
    memcpy(out, s.p, s.n);
    out[s.n] = 0;
    return true;
}

static bool number(Str s, i64 max, i64 *out) {
    return s.n && s.p[0] >= '1' && s.p[0] <= '9' && str_i64(s, out) && *out <= max;
}

// Takes one line "<key> <value>\n" off *rest.
static bool field(Str *rest, const char *key, Str *value) {
    i64 end = str_find(*rest, S("\n"));
    size_t k = strlen(key);
    if (end < 0 || (size_t)end < k + 2 || memcmp(rest->p, key, k) || rest->p[k] != ' ') return false;
    *value = (Str){rest->p + k + 1, (size_t)end - k - 1};
    rest->p += end + 1;
    rest->n -= (size_t)end + 1;
    return true;
}

bool meta_verify(Str text, const u8 key[32], CoreMeta *out, char *err, size_t err_len) {
    memset(out, 0, sizeof *out);
    // The signature is the last line, of fixed length: "sig " + 128 digits + newline.
    const size_t sig_line = 4 + 128 + 1;
    u8 any = 0, sig[64];
    for (int i = 0; i < 32; i++) any |= key[i];
    if (!any) return refuse(err, err_len, "no update key in this build");
    if (text.n <= sig_line || text.n > 4096) return refuse(err, err_len, "not a core description");
    Str body = {text.p, text.n - sig_line}, tail = {text.p + body.n, sig_line}, v;
    if (body.p[body.n - 1] != '\n' || !field(&tail, "sig", &v) || tail.n || !hex_read(v, sig, 64))
        return refuse(err, err_len, "no signature");
    if (crypto_ed25519_check(sig, key, (const u8 *)body.p, body.n)) return refuse(err, err_len, "the signature is wrong");

    CoreMeta m = {0};
    i64 n;
    if (!field(&body, "pipe-core", &v) || !str_eq(v, S("1"))) return refuse(err, err_len, "unknown format");
    bool ok = field(&body, "abi", &v) && number(v, 1 << 20, &n);
    if (ok) m.abi = (u32)n;
    ok = ok && field(&body, "build", &v) && number(v, INT64_MAX, &n);
    if (ok) m.build = (u64)n;
    ok = ok && field(&body, "version", &v) && plain_name(v, m.version, sizeof m.version);
    ok = ok && field(&body, "platform", &v) && plain_name(v, m.platform, sizeof m.platform);
    ok = ok && field(&body, "file", &v) && plain_name(v, m.file, sizeof m.file);
    ok = ok && field(&body, "size", &v) && number(v, MAX_CORE_SIZE, &n);
    if (ok) m.size = (u64)n;
    ok = ok && field(&body, "blake2b", &v) && hex_read(v, m.hash, 64) && !body.n;
    if (!ok) return refuse(err, err_len, "damaged description");
    *out = m;
    return true;
}

bool meta_check_file(const CoreMeta *m, const char *path) {
    if (!m->size || file_size(path) != (i64)m->size) return false;
    Buf b = {0};
    bool ok = file_read(path, (size_t)m->size, &b) && b.n == m->size;
    if (ok) {
        u8 hash[64];
        crypto_blake2b(hash, sizeof hash, (const u8 *)b.p, b.n);
        ok = !crypto_verify64(hash, m->hash);
    }
    buf_free(&b);
    return ok;
}

void meta_write(Buf *out, const CoreMeta *m, const u8 secret[64]) {
    size_t start = out->n;
    buf_fmt(out, "pipe-core 1\nabi %u\nbuild %llu\nversion %s\nplatform %s\nfile %s\nsize %llu\nblake2b ", m->abi,
            (unsigned long long)m->build, m->version, m->platform, m->file, (unsigned long long)m->size);
    hex_write(out, m->hash, sizeof m->hash);
    buf_str(out, "\n");
    u8 sig[64];
    crypto_ed25519_sign(sig, secret, (const u8 *)out->p + start, out->n - start);
    buf_str(out, "sig ");
    hex_write(out, sig, sizeof sig);
    buf_str(out, "\n");
}
