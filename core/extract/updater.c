// Discovers releases on GitHub and stages only a signed, matching yt-dlp zipapp.
#include "updater.h"
#include "openpgp.h"
#include <mbedtls/sha256.h>

const XFeed x_public_feed = {"https://api.github.com", "https://github.com", {0}};

static const char *const repos[] = {"yt-dlp/yt-dlp-nightly-builds", "yt-dlp/yt-dlp"};

static HttpError get(XDownload *d, const char *url, size_t max, HttpResponse *r)
{
    return http_fetch(d->http, &(HttpRequest){.url = url, .max_body = max, .timeout_ms = 10000,
                                             .cancel = d->cancel}, r);
}

static bool latest(XDownload *d, Arena *a, const char *repo, XVersion tag)
{
    HttpResponse r = {0};
    const char *api = arena_fmt(a, "%s/repos/%s/releases/latest", d->feed->api, repo);
    HttpError error = get(d, api, 1024 * 1024, &r);
    Str version = {0};
    if (error == HTTP_OK && r.status == 200) {
        const J *j = json_parse(a, (Str){r.body.p, r.body.n});
        version = json_str(j, "tag_name");
    } else if (r.status == 403 || r.status == 429) {
        buf_free(&r.body);
        r = (HttpResponse){0};
        const char *url = arena_fmt(a, "%s/%s/releases/latest", d->feed->web, repo);
        error = get(d, url, 2 * 1024 * 1024, &r);
        Str prefix = str(arena_fmt(a, "%s/%s/releases/tag/", d->feed->web, repo));
        Str final = str(r.final_url);
        if ((error == HTTP_OK || error == HTTP_TOO_BIG) && r.status == 200 && str_starts(final, prefix))
            version = (Str){final.p + prefix.n, final.n - prefix.n};
    }
    bool ok = xu_version(version);
    if (ok) {
        memcpy(tag, version.p, version.n);
        tag[version.n] = 0;
    }
    buf_free(&r.body);
    return ok;
}

static bool asset(XDownload *d, const char *base, const char *name, size_t max, Buf *bytes)
{
    Arena a = {0};
    HttpResponse r = {0};
    HttpError e = get(d, arena_fmt(&a, "%s/%s", base, name), max, &r);
    bool ok = e == HTTP_OK && r.status == 200 && r.body.n;
    if (ok)
        *bytes = r.body;
    else
        buf_free(&r.body);
    arena_free(&a);
    return ok;
}

static int hex(unsigned ch)
{
    if (ch >= '0' && ch <= '9')
        return (int)(ch - '0');
    ch |= 32;
    return ch >= 'a' && ch <= 'f' ? (int)(ch - 'a') + 10 : -1;
}

static bool checksum(Str manifest, Str payload)
{
    u8 sum[32];
    if (mbedtls_sha256((const u8 *)payload.p, payload.n, sum, 0))
        return false;
    bool matched = false;
    while (manifest.n) {
        Str line = str_cut(&manifest, '\n');
        if (str_ends(line, S("\r")))
            --line.n;
        if (line.n != 72 || line.p[64] != ' ' || (line.p[65] != ' ' && line.p[65] != '*') ||
            memcmp(line.p + 66, "yt-dlp", 6))
            continue;
        if (matched)
            return false;
        for (size_t i = 0; i < sizeof(sum); ++i) {
            int high = hex((u8)line.p[2 * i]), low = hex((u8)line.p[2 * i + 1]);
            if (high < 0 || low < 0 || high * 16 + low != sum[i])
                return false;
        }
        matched = true;
    }
    return matched;
}

static const char *fetch(XDownload *d, const char *repo, const char *tag)
{
    Arena a = {0};
    Buf sums = {0}, signature = {0}, payload = {0};
    const char *base = arena_fmt(&a, "%s/%s/releases/download/%s", d->feed->web, repo, tag);
    Str key = d->feed->key.n ? d->feed->key : yt_dlp_release_key;
    const char *problem = NULL;
    if (!asset(d, base, "SHA2-256SUMS", 65536, &sums) ||
        !asset(d, base, "SHA2-256SUMS.sig", 8192, &signature))
        problem = "Could not download extractor verification files.";
    else if (!xpgp_verify(key, (Str){sums.p, sums.n}, (Str){signature.p, signature.n}))
        problem = "Extractor update signature is invalid.";
    else if (!asset(d, base, "yt-dlp", 32 * 1024 * 1024, &payload))
        problem = "Could not download the extractor.";
    else if (!checksum((Str){sums.p, sums.n}, (Str){payload.p, payload.n}))
        problem = "Extractor update checksum does not match.";
    else if (!atomic_load(&d->cancel->stop)) {
        XLock lock = {0};
        if (!xu_lease(&lock, d->root, tag, false) ||
            !dir_make(arena_fmt(&a, "%s/%s", d->root, tag)) ||
            !file_write_atomic(xu_path(&a, d->root, tag), payload.p, payload.n))
            problem = "Could not install the extractor candidate.";
        else
            scopy(d->candidate, sizeof(d->candidate), tag);
        xl_drop(&lock);
    }
    buf_free(&payload);
    buf_free(&signature);
    buf_free(&sums);
    arena_free(&a);
    return problem;
}

void *xu_download(void *arg)
{
    XDownload *d = arg;
    Arena a = {0};
    d->problem = "Could not check for extractor updates.";
    for (int i = 0; i < COUNT(repos) && !atomic_load(&d->cancel->stop); ++i) {
        XVersion latest_tag = {0};
        if (!latest(d, &a, repos[i], latest_tag))
            continue;
        if (xu_compare(latest_tag, d->floor) <= 0) {
            d->problem = NULL;
            break;
        }
        d->problem = fetch(d, repos[i], latest_tag);
        if (!d->problem || strstr(d->problem, "invalid") || strstr(d->problem, "checksum"))
            break;
    }
    arena_free(&a);
    return NULL;
}
