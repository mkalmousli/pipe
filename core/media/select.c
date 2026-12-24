#include "select.h"
#include "vdec.h"

#include <libavutil/cpu.h>

static bool begins(const char *s, const char *with) { return !strncmp(s, with, strlen(with)); }

int stream_kind(const char *c)
{
    if (!c[0])
        return KIND_UNKNOWN;
    if (begins(c, "avc") || begins(c, "h264"))
        return KIND_H264;
    if (begins(c, "vp9") || begins(c, "vp09"))
        return KIND_VP9;
    if (begins(c, "av01") || begins(c, "av1"))
        return KIND_AV1;
    if (begins(c, "hev1") || begins(c, "hvc1") || begins(c, "hevc") || begins(c, "h265"))
        return KIND_HEVC;
    return KIND_OTHER;
}

static bool decodable(int kind)
{
    static const enum AVCodecID ID[KINDS] = {[KIND_H264] = AV_CODEC_ID_H264, [KIND_VP9] = AV_CODEC_ID_VP9,
                                             [KIND_AV1] = AV_CODEC_ID_AV1, [KIND_HEVC] = AV_CODEC_ID_HEVC};
    return !ID[kind] || vdec_can(ID[kind]);
}

// H.264 is the cheapest up to 1080p; above it only exists at absurd sizes, there VP9 comes before AV1.
static int rank(int kind, int height)
{
    static const int LOW[KINDS] = {[KIND_H264] = 5, [KIND_VP9] = 4, [KIND_AV1] = 3, [KIND_HEVC] = 2},
                     HIGH[KINDS] = {[KIND_VP9] = 5, [KIND_AV1] = 4, [KIND_HEVC] = 3, [KIND_H264] = 2};
    return height <= 1080 ? LOW[kind] : HIGH[kind];
}

static i64 score(const StreamInfo *s, const Limits *l)
{
    int kind = stream_kind(s->vcodec), want = l->max_height < 0 ? 1 : l->max_height;   // no sound of its own: the smallest
    if (!want) {
        want = MAX(l->screen_height ? l->screen_height * 5 / 4 : 1080, 360);
        if (av_cpu_count() < 4)
            want = MIN(want, 1080);
    }
    int height = MAX(s->height, 1);
    bool slow = l->bitrate && s->bitrate > l->bitrate;
    if (l->kind_height[kind] == 0)
        return -1;
    // Too high or too heavy streams come last, the least excessive first.
    if (height > want || height > l->kind_height[kind] || slow)
        return MAX(1000000 - height - (slow ? s->bitrate / 1000 : 0), 0);
    return 1000000 + (i64)MIN(height, 100000) * 1000000 + (i64)CLAMP(s->fps, 0, 999) * 1000 + rank(kind, height) * 100 +
           (s->hls ? 0 : 50) + (s->acodec[0] ? 0 : 20) + CLAMP(s->bitrate / 1000000, 0, 19);
}

int select_video(const StreamInfo *s, int n, const Limits *l)
{
    int best = -1;
    i64 high = -1;
    for (int i = 0; i < n && l->max_height < 0; i++)
        if (info_audio(&s[i]) && !info_video(&s[i]))
            return -1;
    for (int i = 0; i < n; i++) {
        if (!info_video(&s[i]) || !decodable(stream_kind(s[i].vcodec)))
            continue;
        i64 v = score(&s[i], l);
        if (v > high)
            high = v, best = i;
    }
    return best;
}

int select_audio(const StreamInfo *s, int n, int video)
{
    if (video >= 0 && !s[video].audio_group[0] && info_audio(&s[video]))
        return video;
    int best = -1, muxed = -1;
    for (int i = 0; i < n; i++) {
        if (!info_audio(&s[i]))
            continue;
        if (video >= 0 && s[video].audio_group[0]) {
            if (!info_video(&s[i]) && begins(s[i].id, s[video].audio_group))
                return i;
        } else if (info_video(&s[i])) {
            muxed = muxed < 0 || s[i].bitrate < s[muxed].bitrate ? i : muxed;
        } else if (best < 0 || s[i].bitrate > s[best].bitrate) {
            best = i;
        }
    }
    return best >= 0 ? best : muxed;
}
