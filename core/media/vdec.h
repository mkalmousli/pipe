// A video decoder: packets in, pictures out. FFmpeg everywhere (software, or its hardware support where the
// platform has one), MediaCodec on Android with FFmpeg as the fallback.
#ifndef PIPE_VDEC_H
#define PIPE_VDEC_H
#include "demux.h"

#include <libavutil/frame.h>

// A decoded picture. Either frame (8 bit planar or NV12, in memory) or image (a hardware buffer) is set.
typedef struct ImageOps {
    void (*release)(void *image);
    // GL thread: makes the bound GL_TEXTURE_EXTERNAL_OES texture show the image.
    bool (*bind)(void *image, PipeHost *host, unsigned texture);
} ImageOps;
typedef struct VFrame {
    AVFrame *frame;
    void *image;
    const ImageOps *image_ops;
    i64 pts, dur;
    int width, height;
    float uv[4], aspect;             // visible part of the picture, display aspect ratio
    int space, trc;                  // AVColorSpace, AVColorTransferCharacteristic
    bool full_range;
} VFrame;
void vframe_drop(VFrame *f);
bool vframe_empty(const VFrame *f);

typedef struct VDec VDec;
struct VDec {
    // 0 taken, AVERROR(EAGAIN): fetch pictures first, else an error. NULL: no more data, give out the rest.
    int (*send)(VDec *d, const AVPacket *p);
    // 0 a picture, AVERROR(EAGAIN): needs data, AVERROR_EOF: all out, else an error.
    int (*receive)(VDec *d, VFrame *out);
    void (*flush)(VDec *d);
    void (*skip_unused)(VDec *d, bool on);   // leave out pictures nothing refers to
    void (*close)(VDec *d);
    bool hardware;
    char name[16];                   // "h264", "vp9", ...
};
VDec *vdec_open(const Codec *c, bool allow_hardware);    // NULL: cannot be decoded here
bool vdec_can(enum AVCodecID id);                        // is there any decoder for it, without trying
VDec *vdec_ffmpeg(const Codec *c, bool allow_hardware);
#if defined __ANDROID__
VDec *vdec_android(const Codec *c);
#endif
#endif
