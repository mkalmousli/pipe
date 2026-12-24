// OpenPGP framing for the binary detached signatures used by yt-dlp releases.
#include "openpgp.h"
#include <mbedtls/md.h>
#include <mbedtls/rsa.h>

static bool take(Str *s, size_t n, Str *out)
{
    if (s->n < n)
        return false;
    *out = (Str){s->p, n};
    s->p += n;
    s->n -= n;
    return true;
}

static bool number(Str *s, size_t n, u32 *out)
{
    Str bytes;
    if (!take(s, n, &bytes))
        return false;
    *out = 0;
    for (size_t i = 0; i < n; ++i)
        *out = (*out << 8) | (u8)bytes.p[i];
    return true;
}

static bool new_length(Str *s, u32 *length, bool subpacket)
{
    u32 a, b;
    if (!number(s, 1, &a))
        return false;
    if (a < 192)
        *length = a;
    else if (a == 255)
        return number(s, 4, length);
    else if ((subpacket || a < 224) && number(s, 1, &b))
        *length = (a - 192) * 256 + b + 192;
    else
        return false;
    return true;
}

static bool packet(Str s, u32 tag, Str *body)
{
    u32 h, n;
    if (!number(&s, 1, &h) || !(h & 0x80))
        return false;
    if (h & 0x40) {
        if ((h & 63) != tag || !new_length(&s, &n, false))
            return false;
    } else {
        u32 width = h & 3;
        if (((h >> 2) & 15) != tag || width == 3 || !number(&s, (size_t)1 << width, &n))
            return false;
    }
    return take(&s, n, body) && !s.n;
}

static bool mpi(Str *body, Str *out)
{
    u32 bits;
    if (!number(body, 2, &bits) || !bits || bits > 4096 ||
        !take(body, (bits + 7) / 8, out))
        return false;
    unsigned least = 1u << ((bits - 1) % 8);
    unsigned first = (u8)out->p[0];
    return first >= least && first < 2 * least;
}

static bool subpackets(Str s)
{
    while (s.n) {
        u32 n, type;
        Str entry;
        if (!new_length(&s, &n, true) || !take(&s, n, &entry) || !number(&entry, 1, &type))
            return false;
        // The release format uses no critical subpackets. Fail closed on new semantics.
        if (type & 128)
            return false;
        if ((type == 2 && entry.n != 4) || (type == 16 && entry.n != 8) ||
            (type == 33 && (entry.n != 21 || (u8)entry.p[0] != 4)))
            return false;
    }
    return true;
}

static const mbedtls_md_info_t *digest(u32 id)
{
    if (id == 8)
        return mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (id == 9)
        return mbedtls_md_info_from_type(MBEDTLS_MD_SHA384);
    if (id == 10)
        return mbedtls_md_info_from_type(MBEDTLS_MD_SHA512);
    return NULL;
}

static bool hash(const mbedtls_md_info_t *md, Str message, Str header, u8 out[64])
{
    u32 n = (u32)header.n;
    const u8 trailer[] = {4, 255, (u8)(n >> 24), (u8)(n >> 16), (u8)(n >> 8), (u8)n};
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    bool ok = !mbedtls_md_setup(&ctx, md, 0) && !mbedtls_md_starts(&ctx) &&
              !mbedtls_md_update(&ctx, (const u8 *)message.p, message.n) &&
              !mbedtls_md_update(&ctx, (const u8 *)header.p, header.n) &&
              !mbedtls_md_update(&ctx, trailer, sizeof(trailer)) && !mbedtls_md_finish(&ctx, out);
    mbedtls_md_free(&ctx);
    return ok;
}

bool xpgp_verify(Str key, Str message, Str signature)
{
    Str pub, sig, ignored, n, e, hashed, extras, value;
    u32 version, algorithm, type, hash_id, length, prefix;
    if (!packet(key, 6, &pub) || !number(&pub, 1, &version) || version != 4 ||
        !take(&pub, 4, &ignored) || !number(&pub, 1, &algorithm) || algorithm != 1 ||
        !mpi(&pub, &n) || n.n < 256 || !mpi(&pub, &e) || e.n > 4 || pub.n ||
        !packet(signature, 2, &sig))
        return false;
    Str header = sig;
    if (!number(&sig, 1, &version) || version != 4 || !number(&sig, 1, &type) || type != 0 ||
        !number(&sig, 1, &algorithm) || algorithm != 1 || !number(&sig, 1, &hash_id) ||
        !number(&sig, 2, &length) || !take(&sig, length, &hashed) || !subpackets(hashed))
        return false;
    header.n -= sig.n;
    if (!number(&sig, 2, &length) || !take(&sig, length, &extras) || !subpackets(extras) ||
        !number(&sig, 2, &prefix) || !mpi(&sig, &value) || sig.n || value.n > n.n)
        return false;
    u8 sum[64], padded[512] = {0};
    const mbedtls_md_info_t *md = digest(hash_id);
    if (!md || !hash(md, message, header, sum) || prefix != ((u32)sum[0] << 8 | sum[1]))
        return false;
    memcpy(padded + n.n - value.n, value.p, value.n);
    mbedtls_rsa_context rsa;
    mbedtls_rsa_init(&rsa);
    bool ok = !mbedtls_rsa_import_raw(&rsa, (const u8 *)n.p, n.n, NULL, 0, NULL, 0, NULL, 0,
                                    (const u8 *)e.p, e.n) &&
              !mbedtls_rsa_complete(&rsa) && !mbedtls_rsa_check_pubkey(&rsa) &&
              mbedtls_rsa_get_len(&rsa) == n.n &&
              !mbedtls_rsa_pkcs1_verify(&rsa, mbedtls_md_get_type(md), mbedtls_md_get_size(md), sum, padded);
    mbedtls_rsa_free(&rsa);
    return ok;
}
