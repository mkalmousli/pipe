// Video decoding with Android's MediaCodec. Pictures never leave graphics memory: the codec writes into the
// buffers of an image reader, and each becomes a GL texture through an EGLImage.
//
// Only hardware decoders are used; Android's own software ones are slower than ours. When the hardware fails, every
// further packet is an error, which makes the player open the stream again with FFmpeg (handle_failures in control.c).
#ifdef __ANDROID__
#include "vdec.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <android/hardware_buffer.h>
#include <dlfcn.h>
#include <libavcodec/bsf.h>
#include <media/NdkImageReader.h>
#include <media/NdkMediaCodec.h>
#include <stdlib.h>

enum { IMAGES = 9 };                 // four queued, one before a seek target, one in hand, two on the screen, one arriving
static const i64 SHIFT_US = 1000000000;     // times before zero happen, the codec knows none
enum { LOST_MAX = 4 };               // so many in a row, and this reader will never work
static const u64 LOST_NS = 500000000, DRAIN_NS = 1000000000, STUCK_NS = 3000000000;

// Owns the buffers. Outlives the decoder while pictures of it are queued or on the screen.
typedef struct Reader {
    AImageReader *reader;
    atomic_int refs;
    atomic_int held;                 // pictures given out
    atomic_bool unusable;            // GL cannot show these buffers
} Reader;
typedef struct Picture { Reader *from; AImage *image; } Picture;

typedef struct Droid {
    VDec base;
    AMediaCodec *codec;
    AMediaFormat *format;
    AVBSFContext *filter;            // MP4's H.264 and HEVC to the start-code form MediaCodec wants; else NULL
    AVPacket *packet;                // filtered, waiting for an input buffer
    Reader *reader;
    bool started, answered;          // answered: something came out since the start
    bool waiting;                    // for the picture with time `coming`, on its way through the reader
    i64 coming;
    int lost;                        // pictures in a row that never came out of the reader
    u64 since, stuck;                // since: waiting; stuck: since when the codec takes and gives nothing, 0: it works
    bool drain, end_sent, ended, broken;     // drain: no more packets, give out the rest
    int width, height, space, trc;
    bool full_range;
    float sar;
} Droid;

// ---- pictures ----
static void reader_unref(Reader *r)
{
    if (atomic_fetch_sub(&r->refs, 1) != 1)
        return;
    AImageReader_delete(r->reader);
    free(r);
}

static void picture_release(void *image)
{
    Picture *p = image;
    AImage_delete(p->image);
    atomic_fetch_sub(&p->from->held, 1);
    reader_unref(p->from);
    free(p);
}

static bool picture_bind(void *image, PipeHost *host, unsigned texture)
{
    (void)texture;                   // it is bound already
    Picture *p = image;
    PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC client =
        (PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC)eglGetProcAddress("eglGetNativeClientBufferANDROID");
    PFNEGLCREATEIMAGEKHRPROC create = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    PFNEGLDESTROYIMAGEKHRPROC destroy = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
    void (*target)(unsigned, void *) = NULL;
    unsigned (*gl_error)(void) = NULL;
    *(void **)&target = host->gl_proc(host, "glEGLImageTargetTexture2DOES");
    *(void **)&gl_error = host->gl_proc(host, "glGetError");
    AHardwareBuffer *buffer = NULL;
    bool good = false;
    if (client && create && destroy && target && gl_error &&
        AImage_getHardwareBuffer(p->image, &buffer) == AMEDIA_OK && buffer) {
        EGLDisplay display = eglGetCurrentDisplay();
        const EGLint keep[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
        EGLImageKHR egl = create(display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, client(buffer), keep);
        if (egl != EGL_NO_IMAGE_KHR) {
            for (int i = 0; i < 8 && gl_error(); i++) {}      // older errors are not ours
            target(0x8D65, egl);     // GL_TEXTURE_EXTERNAL_OES
            good = !gl_error();
            destroy(display, egl);   // the texture keeps the buffer
        }
    }
    if (!good && !atomic_exchange(&p->from->unusable, true))
        LOGW("media: GL cannot show the decoder's pictures");
    return good;
}
static const ImageOps PICTURE_OPS = {.release = picture_release, .bind = picture_bind};

// ---- the codec ----
static int broken(Droid *d, const char *what, i64 code)
{
    if (!d->broken)
        LOGW("media: hardware decoder: %s (%lld)", what, (long long)code);
    d->broken = true;
    return AVERROR_EXTERNAL;
}

static bool start(Droid *d)
{
    ANativeWindow *window = NULL;    // belongs to the reader
    if (AImageReader_getWindow(d->reader->reader, &window) != AMEDIA_OK ||
        AMediaCodec_configure(d->codec, d->format, window, NULL, 0) != AMEDIA_OK)
        return false;
    d->answered = false;
    return d->started = AMediaCodec_start(d->codec) == AMEDIA_OK;
}

static int fill(Droid *d, const AVPacket *p)
{
    ssize_t at = AMediaCodec_dequeueInputBuffer(d->codec, 5000);
    if (at == AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
        u64 now = now_ns();
        if (!d->stuck)
            d->stuck = now;
        return now - d->stuck > STUCK_NS ? broken(d, "stuck", 0) : AVERROR(EAGAIN);
    }
    if (at < 0)
        return broken(d, "input", at);
    d->stuck = 0;
    size_t room = 0;
    u8 *to = AMediaCodec_getInputBuffer(d->codec, (size_t)at, &room);
    size_t n = p ? (size_t)p->size : 0;
    bool fits = to && n <= room;
    if (fits && n)
        memcpy(to, p->data, n);
    // A buffer that was taken has to go back, even with nothing in it.
    u64 time = p && p->pts != AV_NOPTS_VALUE ? (u64)MAX(p->pts + SHIFT_US, 0) : 0;
    media_status_t s = AMediaCodec_queueInputBuffer(d->codec, (size_t)at, 0, fits ? n : 0, time,
                                                    p ? 0 : AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
    if (s != AMEDIA_OK)
        return broken(d, "input", s);
    return fits ? 0 : broken(d, "packet too big", (i64)n);
}

static int droid_send(VDec *v, const AVPacket *p)
{
    Droid *d = (Droid *)v;
    if (atomic_load(&d->reader->unusable))
        return broken(d, "no pictures", 0);
    if (d->broken)
        return AVERROR_EXTERNAL;
    if (!p) {                        // receive() announces the end as soon as there is room
        d->drain = true;
        return 0;
    }
    if (!d->filter)
        return p->size > 0 ? fill(d, p) : 0;
    if (d->packet->data && d->packet->pts != p->pts)
        av_packet_unref(d->packet);  // the caller gave up on it
    if (!d->packet->data) {
        // The filter takes the packet it is given, and this one may have to be offered again.
        AVPacket *copy = av_packet_clone(p);
        int e = copy ? av_bsf_send_packet(d->filter, copy) : AVERROR(ENOMEM);
        av_packet_free(&copy);
        if (e >= 0)
            e = av_bsf_receive_packet(d->filter, d->packet);
        if (e < 0)
            return e == AVERROR(EAGAIN) ? 0 : AVERROR_INVALIDDATA;
    }
    int e = fill(d, d->packet);
    if (e != AVERROR(EAGAIN))
        av_packet_unref(d->packet);
    return e;
}

static void read_format(Droid *d)
{
    AMediaFormat *f = AMediaCodec_getOutputFormat(d->codec);
    i32 n;
    if (!f)
        return;
    // MediaFormat's numbers, which the stream itself knows better than the container.
    if (AMediaFormat_getInt32(f, "color-transfer", &n) && n > 0)
        d->trc = n == 6 ? AVCOL_TRC_SMPTE2084 : n == 7 ? AVCOL_TRC_ARIB_STD_B67 : AVCOL_TRC_BT709;
    if (AMediaFormat_getInt32(f, "color-range", &n) && n > 0)
        d->full_range = n == 1;
    AMediaFormat_delete(f);
}

// Wraps the picture that arrived, if it is the awaited one. A flush can leave older ones behind.
static bool take(Droid *d, VFrame *out)
{
    AImage *image = NULL;
    i64 ns = 0;
    while (AImageReader_acquireNextImage(d->reader->reader, &image) == AMEDIA_OK && image) {
        if (AImage_getTimestamp(image, &ns) == AMEDIA_OK && ns / 1000 == d->coming)
            break;
        AImage_delete(image);
        image = NULL;
    }
    if (!image)
        return false;
    d->waiting = false;
    d->lost = 0;
    AImageCropRect crop = {0};
    AHardwareBuffer *buffer = NULL;
    AHardwareBuffer_Desc size = {0};
    if (AImage_getHardwareBuffer(image, &buffer) == AMEDIA_OK && buffer)
        AHardwareBuffer_describe(buffer, &size);
    AImage_getCropRect(image, &crop);
    int w = crop.right - crop.left, h = crop.bottom - crop.top;
    if (w <= 0 || h <= 0 || crop.left < 0 || crop.top < 0 || (u32)crop.right > size.width || (u32)crop.bottom > size.height) {
        w = d->width, h = d->height;
        crop = (AImageCropRect){0, 0, w, h};
        size.width = MAX(size.width, (u32)w), size.height = MAX(size.height, (u32)h);
    }
    Picture *p = NEW(Picture);
    *p = (Picture){d->reader, image};
    atomic_fetch_add(&d->reader->refs, 1);
    atomic_fetch_add(&d->reader->held, 1);
    *out = (VFrame){.image = p, .image_ops = &PICTURE_OPS, .pts = d->coming - SHIFT_US, .width = w, .height = h,
                    .space = d->space, .trc = d->trc, .full_range = d->full_range, .aspect = d->sar * (float)w / (float)h};
    // Beside the visible part lies padding: stay half a pixel away from it, or a green line shines through.
    float bw = (float)size.width, bh = (float)size.height;
    out->uv[0] = ((float)crop.left + (crop.left ? 0.5f : 0)) / bw;
    out->uv[1] = ((float)crop.top + (crop.top ? 0.5f : 0)) / bh;
    out->uv[2] = ((float)crop.right - ((u32)crop.right < size.width ? 0.5f : 0)) / bw;
    out->uv[3] = ((float)crop.bottom - ((u32)crop.bottom < size.height ? 0.5f : 0)) / bh;
    return true;
}

// One step. 0: a picture, AVERROR(EAGAIN): nothing now, 1: something happened, ask again.
static int step(Droid *d, VFrame *out)
{
    if (d->waiting) {
        if (take(d, out))
            return 0;
        if (now_ns() - d->since > LOST_NS) {
            LOGD("media: a picture got lost in the reader");
            d->waiting = false;
            if (++d->lost >= LOST_MAX)
                return broken(d, "no picture arrives", d->lost);
            return 1;
        }
        return AVERROR(EAGAIN);
    }
    if (d->ended)
        return AVERROR_EOF;
    if (d->drain && !d->end_sent) {
        int e = fill(d, NULL);
        if (e < 0 && e != AVERROR(EAGAIN))
            return e;
        d->end_sent = !e;
    }
    // Without a free buffer in the reader the codec would block.
    if (atomic_load(&d->reader->held) >= IMAGES - 1)
        return AVERROR(EAGAIN);
    AMediaCodecBufferInfo info;
    ssize_t at = AMediaCodec_dequeueOutputBuffer(d->codec, &info, 0);
    if (at == AMEDIACODEC_INFO_TRY_AGAIN_LATER)
        return AVERROR(EAGAIN);
    d->answered = true;
    d->stuck = 0;
    if (at == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED)
        return read_format(d), 1;
    if (at == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED)
        return 1;
    if (at < 0)
        return broken(d, "output", at);
    bool end = info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM, picture = info.size > 0 || !end;
    media_status_t s = AMediaCodec_releaseOutputBuffer(d->codec, (size_t)at, picture);
    if (s != AMEDIA_OK)
        return broken(d, "output", s);
    d->ended = end;
    if (picture)
        d->waiting = true, d->coming = info.presentationTimeUs, d->since = now_ns();
    return 1;
}

static int droid_receive(VDec *v, VFrame *out)
{
    Droid *d = (Droid *)v;
    if (d->broken)
        return AVERROR_EXTERNAL;
    u64 quiet = now_ns();            // since when nothing happens in here
    for (int naps = 0;;) {
        int e = step(d, out);
        if (e == 1) {
            quiet = now_ns();
            continue;
        }
        if (e != AVERROR(EAGAIN))
            return e;
        // A rendered picture needs a moment. At the end the caller asks only once, so wait for the rest here.
        if (d->drain ? now_ns() - quiet > DRAIN_NS : !d->waiting || naps >= 10)
            return d->drain ? AVERROR_EOF : AVERROR(EAGAIN);
        sleep_ns(1000000);
        naps++;
    }
}

static void droid_flush(VDec *v)
{
    Droid *d = (Droid *)v;
    d->waiting = d->drain = d->end_sent = d->ended = false;
    d->stuck = 0;
    av_packet_unref(d->packet);
    if (d->filter)
        av_bsf_flush(d->filter);
    if (!d->broken) {
        // Flushed before its first answer, a codec forgets the parameter sets: start it anew then.
        media_status_t s = d->answered ? AMediaCodec_flush(d->codec) : AMediaCodec_stop(d->codec);
        if (s != AMEDIA_OK || (!d->answered && !start(d)))
            broken(d, "flush", s);
    }
    AImage *old = NULL;
    while (AImageReader_acquireNextImage(d->reader->reader, &old) == AMEDIA_OK && old) {
        AImage_delete(old);
        old = NULL;
    }
}

// MediaCodec has no such switch. Late pictures cost it little; the video thread drops them.
static void droid_skip(VDec *v, bool on) { (void)v, (void)on; }

static void droid_close(VDec *v)
{
    Droid *d = (Droid *)v;
    if (d->started)
        AMediaCodec_stop(d->codec);
    if (d->codec)
        AMediaCodec_delete(d->codec);
    if (d->format)
        AMediaFormat_delete(d->format);
    av_bsf_free(&d->filter);
    av_packet_free(&d->packet);
    if (d->reader)
        reader_unref(d->reader);
    free(d);
}

// ---- opening ----
static const char *mime_of(enum AVCodecID id)
{
    switch (id) {
    case AV_CODEC_ID_H264: return "video/avc";
    case AV_CODEC_ID_HEVC: return "video/hevc";
    case AV_CODEC_ID_VP8: return "video/x-vnd.on2.vp8";
    case AV_CODEC_ID_VP9: return "video/x-vnd.on2.vp9";
    case AV_CODEC_ID_AV1: return "video/av01";
    default: return NULL;
    }
}

static bool open_filter(Droid *d, const AVCodecParameters *par, const char *name)
{
    const AVBitStreamFilter *f = av_bsf_get_by_name(name);
    if (!f || av_bsf_alloc(f, &d->filter) < 0 || avcodec_parameters_copy(d->filter->par_in, par) < 0)
        return false;
    d->filter->time_base_in = AV_TIME_BASE_Q;
    return av_bsf_init(d->filter) >= 0;
}

// H.264 wants the two kinds of parameter sets apart; everything else goes in as it is.
static void set_parameter_sets(AMediaFormat *f, enum AVCodecID id, const AVCodecParameters *par)
{
    const u8 *p = par->extradata;
    size_t n = par->extradata_size > 0 ? (size_t)par->extradata_size : 0;
    if (!p || !n || id == AV_CODEC_ID_VP8 || id == AV_CODEC_ID_VP9)
        return;
    size_t split = 0;
    for (size_t i = 0; id == AV_CODEC_ID_H264 && !split && i + 4 < n; i++)
        if (!p[i] && !p[i + 1] && p[i + 2] == 1 && (p[i + 3] & 31) == 8)
            split = i && !p[i - 1] ? i - 1 : i;
    AMediaFormat_setBuffer(f, "csd-0", p, split ? split : n);
    if (split)
        AMediaFormat_setBuffer(f, "csd-1", p + split, n - split);
}

// Android 8 cannot tell; there the codec Android prefers is taken as it is.
static bool is_software(AMediaCodec *c)
{
    media_status_t (*get)(AMediaCodec *, char **) = NULL;
    void (*release)(AMediaCodec *, char *) = NULL;
    *(void **)&get = dlsym(RTLD_DEFAULT, "AMediaCodec_getName");
    *(void **)&release = dlsym(RTLD_DEFAULT, "AMediaCodec_releaseName");
    char *name = NULL;
    if (!get || !release || get(c, &name) != AMEDIA_OK || !name)
        return false;
    bool soft = str_starts(str(name), S("c2.android.")) || str_starts(str(name), S("OMX.google."));
    LOGI("media: %s%s", name, soft ? " is software, using our own" : "");
    release(c, name);
    return soft;
}

VDec *vdec_android(const Codec *c)
{
    const AVCodecParameters *par = c->par;
    const char *mime = mime_of(par->codec_id);
    if (!mime || par->width <= 0 || par->height <= 0 || par->width > 16384 || par->height > 16384)
        return NULL;
    Droid *d = NEW(Droid);
    d->packet = av_packet_alloc();
    d->codec = AMediaCodec_createDecoderByType(mime);
    d->format = AMediaFormat_new();
    if (!d->packet || !d->codec || !d->format || is_software(d->codec))
        goto fail;
    if ((par->codec_id == AV_CODEC_ID_H264 && !open_filter(d, par, "h264_mp4toannexb")) ||
        (par->codec_id == AV_CODEC_ID_HEVC && !open_filter(d, par, "hevc_mp4toannexb")))
        goto fail;
    AMediaFormat_setString(d->format, AMEDIAFORMAT_KEY_MIME, mime);
    AMediaFormat_setInt32(d->format, AMEDIAFORMAT_KEY_WIDTH, par->width);
    AMediaFormat_setInt32(d->format, AMEDIAFORMAT_KEY_HEIGHT, par->height);
    AMediaFormat_setInt32(d->format, AMEDIAFORMAT_KEY_MAX_INPUT_SIZE, CLAMP(par->width * par->height * 3 / 4, 1 << 18, 1 << 23));
    AMediaFormat_setInt32(d->format, "priority", 0);         // real time
    if (c->fps > 0)
        AMediaFormat_setInt32(d->format, AMEDIAFORMAT_KEY_FRAME_RATE, c->fps);
    set_parameter_sets(d->format, par->codec_id, d->filter ? d->filter->par_out : par);
    d->reader = NEW(Reader);
    atomic_init(&d->reader->refs, 1);
    if (AImageReader_newWithUsage(par->width, par->height, AIMAGE_FORMAT_PRIVATE, AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE,
                                  IMAGES, &d->reader->reader) != AMEDIA_OK) {
        free(d->reader);
        d->reader = NULL;
        goto fail;
    }
    if (!start(d))
        goto fail;
    d->width = par->width, d->height = par->height;
    d->space = par->color_space, d->trc = par->color_trc;
    d->full_range = par->color_range == AVCOL_RANGE_JPEG;
    d->sar = par->sample_aspect_ratio.num > 0 && par->sample_aspect_ratio.den > 0 ? (float)av_q2d(par->sample_aspect_ratio) : 1;
    d->base = (VDec){.send = droid_send, .receive = droid_receive, .flush = droid_flush, .skip_unused = droid_skip,
                     .close = droid_close, .hardware = true};
    scopy(d->base.name, sizeof d->base.name, avcodec_get_name(par->codec_id));
    return &d->base;
fail:
    LOGI("media: no hardware decoder for %s %dx%d", mime, par->width, par->height);
    droid_close(&d->base);
    return NULL;
}
#endif
