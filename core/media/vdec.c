#include "vdec.h"

#include <libavutil/cpu.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <stdlib.h>

typedef struct FfDec {
    VDec base;
    AVCodecContext *ctx;
    AVFrame *raw;
    enum AVPixelFormat hw_format;
    AVBufferPool *pool;              // for pictures we write ourselves
    size_t pool_size;
} FfDec;

void vframe_drop(VFrame *f)
{
    av_frame_free(&f->frame);
    if (f->image)
        f->image_ops->release(f->image);
    *f = (VFrame){0};
}

bool vframe_empty(const VFrame *f) { return !f->frame && !f->image; }

// A picture in memory from the pool: fresh pages for every 4K frame would cost more than the copy itself.
static AVFrame *pool_frame(FfDec *d, enum AVPixelFormat fmt, int w, int h)
{
    AVFrame *f = av_frame_alloc();
    int lines[4], stride = FFALIGN(w, 64);
    if (!f || av_image_fill_linesizes(f->linesize, fmt, stride) < 0)
        goto fail;
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(fmt);
    size_t size = 0, at[4] = {0};
    for (int i = 0; i < 4 && f->linesize[i]; i++) {
        lines[i] = i ? AV_CEIL_RSHIFT(h, desc->log2_chroma_h) : h;
        at[i] = size;
        size += (size_t)f->linesize[i] * (size_t)lines[i] + 64;
    }
    if (size != d->pool_size) {
        av_buffer_pool_uninit(&d->pool);
        d->pool = av_buffer_pool_init(size, NULL);
        d->pool_size = size;
    }
    f->buf[0] = d->pool ? av_buffer_pool_get(d->pool) : NULL;
    if (!f->buf[0])
        goto fail;
    for (int i = 0; i < 4 && f->linesize[i]; i++)
        f->data[i] = f->buf[0]->data + at[i];
    f->format = fmt;
    f->width = w;
    f->height = h;
    return f;
fail:
    av_frame_free(&f);
    return NULL;
}

static void narrow(u8 *to, int to_stride, const u8 *from, int from_stride, int n, int lines, int shift)
{
    for (int y = 0; y < lines; y++, to += to_stride, from += from_stride) {
        const u16 *in = (const u16 *)(const void *)from;
        for (int x = 0; x < n; x++)
            to[x] = (u8)MIN(in[x] >> shift, 255);
    }
}

// Pictures the GL side can take as they are; more than 8 bits are cut to 8. NULL: a layout we do not show.
static AVFrame *to_8bit(FfDec *d, AVFrame *f)
{
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(f->format);
    if (!desc || (desc->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_BE | AV_PIX_FMT_FLAG_FLOAT | AV_PIX_FMT_FLAG_PAL)))
        return NULL;
    bool semi = f->format == AV_PIX_FMT_NV12 || f->format == AV_PIX_FMT_P010LE;
    bool planar = desc->nb_components == 1 || (desc->nb_components == 3 && (desc->flags & AV_PIX_FMT_FLAG_PLANAR) &&
                  desc->comp[1].plane == 1 && desc->comp[2].plane == 2);
    if (!semi && !planar)
        return NULL;
    if (desc->comp[0].depth == 8)
        return av_frame_clone(f);
    enum AVPixelFormat fmt = semi ? AV_PIX_FMT_NV12 : desc->nb_components == 1 ? AV_PIX_FMT_GRAY8 :
        desc->log2_chroma_h ? AV_PIX_FMT_YUV420P : desc->log2_chroma_w ? AV_PIX_FMT_YUV422P : AV_PIX_FMT_YUV444P;
    AVFrame *out = pool_frame(d, fmt, f->width, f->height);
    if (!out)
        return NULL;
    int shift = desc->comp[0].depth - 8 + desc->comp[0].shift;
    int cw = AV_CEIL_RSHIFT(f->width, desc->log2_chroma_w), ch = AV_CEIL_RSHIFT(f->height, desc->log2_chroma_h);
    narrow(out->data[0], out->linesize[0], f->data[0], f->linesize[0], f->width, f->height, shift);
    if (semi)
        narrow(out->data[1], out->linesize[1], f->data[1], f->linesize[1], 2 * cw, ch, shift);
    else if (desc->nb_components == 3)
        for (int i = 1; i < 3; i++)
            narrow(out->data[i], out->linesize[i], f->data[i], f->linesize[i], cw, ch, shift);
    return out;
}

static enum AVPixelFormat get_format(AVCodecContext *c, const enum AVPixelFormat *list)
{
    FfDec *d = c->opaque;
    for (int i = 0; list[i] != AV_PIX_FMT_NONE; i++)
        if (d->hw_format != AV_PIX_FMT_NONE && list[i] == d->hw_format)
            return list[i];
    d->hw_format = AV_PIX_FMT_NONE;       // this profile or size is not for the hardware
    return avcodec_default_get_format(c, list);
}

static int ff_send(VDec *v, const AVPacket *p) { return avcodec_send_packet(((FfDec *)v)->ctx, p); }

static int ff_receive(VDec *v, VFrame *out)
{
    FfDec *d = (FfDec *)v;
    int e = avcodec_receive_frame(d->ctx, d->raw);
    if (e < 0)
        return e;
    AVFrame *f = d->raw, *shown = NULL;
    if (f->hw_frames_ctx) {
        enum AVPixelFormat sw = ((AVHWFramesContext *)(void *)f->hw_frames_ctx->data)->sw_format;
        // The surface can be bigger than the picture, so the copy must be as big as the surface.
        const AVHWFramesContext *h = (AVHWFramesContext *)(void *)f->hw_frames_ctx->data;
        AVFrame *copy = pool_frame(d, sw, h->width, h->height);
        e = copy ? av_hwframe_transfer_data(copy, f, 0) : AVERROR(ENOMEM);
        if (e >= 0) {
            copy->width = f->width, copy->height = f->height;
            shown = to_8bit(d, copy);
        }
        av_frame_free(&copy);
        v->hardware = true;
    } else {
        v->hardware = false;
        shown = to_8bit(d, f);
    }
    if (!shown) {
        av_frame_unref(f);
        return e < 0 ? e : AVERROR_PATCHWELCOME;
    }
    *out = (VFrame){.frame = shown, .pts = f->best_effort_timestamp, .dur = f->duration,
                    .width = f->width, .height = f->height, .uv = {0, 0, 1, 1}, .space = f->colorspace,
                    .trc = f->color_trc, .full_range = f->color_range == AVCOL_RANGE_JPEG};
    float sar = f->sample_aspect_ratio.num > 0 && f->sample_aspect_ratio.den > 0 ? (float)av_q2d(f->sample_aspect_ratio) : 1;
    out->aspect = sar * (float)f->width / (float)f->height;
    av_frame_unref(f);
    return 0;
}

static void ff_flush(VDec *v) { avcodec_flush_buffers(((FfDec *)v)->ctx); }

static void ff_skip(VDec *v, bool on)
{
    ((FfDec *)v)->ctx->skip_frame = on ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
}

static void ff_close(VDec *v)
{
    FfDec *d = (FfDec *)v;
    avcodec_free_context(&d->ctx);
    av_frame_free(&d->raw);
    av_buffer_pool_uninit(&d->pool);
    free(d);
}

// The only AV1 decoder of FFmpeg that is called "av1" works with hardware alone.
static const AVCodec *software(enum AVCodecID id)
{
    if (id == AV_CODEC_ID_AV1)
        return avcodec_find_decoder_by_name("libdav1d");
    return avcodec_find_decoder(id);
}

bool vdec_can(enum AVCodecID id) { return software(id) != NULL; }

static const AVCodec *hardware(enum AVCodecID id, AVBufferRef **device, enum AVPixelFormat *format)
{
    const AVCodec *codec = id == AV_CODEC_ID_AV1 ? avcodec_find_decoder_by_name("av1") : avcodec_find_decoder(id);
    const AVCodecHWConfig *hw;
    for (int i = 0; codec && (hw = avcodec_get_hw_config(codec, i)); i++) {
        if (!(hw->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX))
            continue;
        if (av_hwdevice_ctx_create(device, hw->device_type, NULL, NULL, 0) < 0)
            continue;
        *format = hw->pix_fmt;
        return codec;
    }
    return NULL;
}

VDec *vdec_ffmpeg(const Codec *c, bool allow_hardware)
{
    AVBufferRef *device = NULL;
    enum AVPixelFormat format = AV_PIX_FMT_NONE;
    const AVCodec *codec = allow_hardware ? hardware(c->par->codec_id, &device, &format) : NULL;
    if (!codec)
        codec = software(c->par->codec_id);
    FfDec *d = NEW(FfDec);
    d->hw_format = format;
    d->raw = av_frame_alloc();
    d->ctx = codec ? avcodec_alloc_context3(codec) : NULL;
    if (!d->ctx || !d->raw || avcodec_parameters_to_context(d->ctx, c->par) < 0)
        goto fail;
    d->ctx->opaque = d;
    d->ctx->pkt_timebase = AV_TIME_BASE_Q;
    if (device) {
        d->ctx->hw_device_ctx = device;
        device = NULL;
        d->ctx->get_format = get_format;
        d->ctx->extra_hw_frames = 4;
    } else {
        int cpus = av_cpu_count(), h = MIN(c->par->width, c->par->height);
        d->ctx->thread_count = CLAMP(cpus, 1, h > 1100 ? 16 : h > 500 ? 8 : 4);
        d->ctx->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    }
    if (avcodec_open2(d->ctx, codec, NULL) < 0)
        goto fail;
    d->base = (VDec){.send = ff_send, .receive = ff_receive, .flush = ff_flush, .skip_unused = ff_skip,
                     .close = ff_close, .hardware = d->ctx->hw_device_ctx != NULL};
    scopy(d->base.name, sizeof d->base.name, avcodec_get_name(c->par->codec_id));
    return &d->base;
fail:
    av_buffer_unref(&device);
    ff_close(&d->base);
    // AV1 without a working hardware decoder: once more with the software one.
    return allow_hardware && c->par->codec_id == AV_CODEC_ID_AV1 ? vdec_ffmpeg(c, false) : NULL;
}

VDec *vdec_open(const Codec *c, bool allow_hardware)
{
#if defined __ANDROID__
    VDec *d = allow_hardware ? vdec_android(c) : NULL;
    return d ? d : vdec_ffmpeg(c, false);
#else
    return vdec_ffmpeg(c, allow_hardware);
#endif
}
