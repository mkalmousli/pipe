#include "texture.h"

#include <libavutil/pixdesc.h>
#include <stdlib.h>

#ifdef _WIN32
#define GL_CALL __stdcall
#else
#define GL_CALL
#endif
enum { TEX_2D = 0x0DE1, TEX_BINDING = 0x8069, TEX_EXTERNAL = 0x8D65, TEX_EXTERNAL_BINDING = 0x8D67, LUMINANCE = 0x1909,
       LUMINANCE_ALPHA = 0x190A, UNSIGNED_BYTE = 0x1401, ALIGNMENT = 0x0CF5, ROW_LENGTH = 0x0CF2, MIN_FILTER = 0x2801,
       MAG_FILTER = 0x2800, WRAP_S = 0x2802, WRAP_T = 0x2803, LINEAR = 0x2601, CLAMP_EDGE = 0x812F, VERSION = 0x1F02,
       EXTENSIONS = 0x1F03, SETS = 3 };
#define GL_FUNCTIONS(X) \
    X(void, GenTextures, (int, unsigned *)) X(void, DeleteTextures, (int, const unsigned *)) \
    X(void, BindTexture, (unsigned, unsigned)) X(void, TexParameteri, (unsigned, unsigned, int)) \
    X(void, PixelStorei, (unsigned, int)) X(void, GetIntegerv, (unsigned, int *)) \
    X(const unsigned char *, GetString, (unsigned)) \
    X(void, TexImage2D, (unsigned, int, int, int, int, int, unsigned, unsigned, const void *)) \
    X(void, TexSubImage2D, (unsigned, int, int, int, int, int, unsigned, unsigned, const void *))

typedef struct Plane { unsigned id; int w, h, bytes; } Plane;
struct Textures {
    PipeHost *host;
    bool loaded, usable, row_length;
#define DECLARE(ret, name, args) ret (GL_CALL *name) args;
    GL_FUNCTIONS(DECLARE)
#undef DECLARE
    Plane set[SETS][3];              // in turn, so an upload does not wait for the picture being drawn
    unsigned external[SETS];
    int at;
    u8 *rows;                        // for GL without GL_UNPACK_ROW_LENGTH
    size_t rows_size;
};

Textures *textures_new(PipeHost *host)
{
    Textures *t = NEW(Textures);
    t->host = host;
    return t;
}

static bool load(Textures *t)
{
    if (t->loaded)
        return t->usable;
    t->loaded = true;
#define LOAD(ret, name, args) \
    void *name##_proc = t->host->gl_proc(t->host, "gl" #name); \
    if (!name##_proc) return false; \
    memcpy(&t->name, &name##_proc, sizeof t->name);
    GL_FUNCTIONS(LOAD)
#undef LOAD
    const char *version = (const char *)t->GetString(VERSION), *ext = (const char *)t->GetString(EXTENSIONS);
    t->row_length = !t->host->gles || (version && str_find(str(version), S("OpenGL ES 3")) >= 0) ||
                    (ext && strstr(ext, "GL_EXT_unpack_subimage"));
    return t->usable = version != NULL;
}

static void parameters(Textures *t, unsigned target)
{
    t->TexParameteri(target, MIN_FILTER, LINEAR);
    t->TexParameteri(target, MAG_FILTER, LINEAR);
    t->TexParameteri(target, WRAP_S, CLAMP_EDGE);
    t->TexParameteri(target, WRAP_T, CLAMP_EDGE);
}

static void upload(Textures *t, Plane *p, const u8 *data, int stride, int w, int h, int bytes)
{
    unsigned format = bytes == 1 ? LUMINANCE : LUMINANCE_ALPHA;
    if (!p->id) {
        t->GenTextures(1, &p->id);
        t->BindTexture(TEX_2D, p->id);
        parameters(t, TEX_2D);
    } else {
        t->BindTexture(TEX_2D, p->id);
    }
    if (p->w != w || p->h != h || p->bytes != bytes)
        t->TexImage2D(TEX_2D, 0, (int)format, w, h, 0, format, UNSIGNED_BYTE, NULL);
    p->w = w, p->h = h, p->bytes = bytes;
    if (t->row_length) {
        t->PixelStorei(ROW_LENGTH, stride / bytes);
    } else if (stride != w * bytes) {
        size_t line = (size_t)w * (size_t)bytes, need = mul_size(line, (size_t)h);
        if (need > t->rows_size)
            t->rows = xrealloc(t->rows, t->rows_size = need);
        for (int y = 0; y < h; y++)
            memcpy(t->rows + (size_t)y * line, data + (ptrdiff_t)y * stride, line);
        data = t->rows;
    }
    t->TexSubImage2D(TEX_2D, 0, 0, 0, w, h, format, UNSIGNED_BYTE, data);
}

void texture_matrix(int space, bool full, int height, float m[12])
{
    double kr = 0.299, kb = 0.114;
    if (space == AVCOL_SPC_BT2020_NCL || space == AVCOL_SPC_BT2020_CL)
        kr = 0.2627, kb = 0.0593;
    else if (space == AVCOL_SPC_BT709 || (space != AVCOL_SPC_SMPTE170M && space != AVCOL_SPC_BT470BG && height > 576))
        kr = 0.2126, kb = 0.0722;
    double kg = 1 - kr - kb, y = full ? 1 : 255.0 / 219, c = full ? 1 : 255.0 / 224;
    double y0 = full ? 0 : -16.0 / 255 * y, half = 128.0 / 255;
    double u[3] = {0, -2 * kb * (1 - kb) / kg * c, 2 * (1 - kb) * c}, v[3] = {2 * (1 - kr) * c, -2 * kr * (1 - kr) / kg * c, 0};
    for (int i = 0; i < 3; i++) {
        m[4 * i] = (float)y;
        m[4 * i + 1] = (float)u[i];
        m[4 * i + 2] = (float)v[i];
        m[4 * i + 3] = (float)(y0 - half * (u[i] + v[i]));
    }
}

static bool show_frame(Textures *t, const VFrame *f, PipeTexture *out)
{
    const AVFrame *a = f->frame;
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(a->format);
    bool semi = a->format == AV_PIX_FMT_NV12, gray = desc->nb_components == 1;
    int cw = AV_CEIL_RSHIFT(a->width, desc->log2_chroma_w), ch = AV_CEIL_RSHIFT(a->height, desc->log2_chroma_h);
    if (a->linesize[0] < a->width || (!gray && a->linesize[1] < cw * (semi ? 2 : 1)))
        return false;
    Plane *p = t->set[t->at];
    int bound, alignment, row = 0;
    t->GetIntegerv(TEX_BINDING, &bound);
    t->GetIntegerv(ALIGNMENT, &alignment);
    if (t->row_length)
        t->GetIntegerv(ROW_LENGTH, &row);
    t->PixelStorei(ALIGNMENT, 1);
    upload(t, &p[0], a->data[0], a->linesize[0], a->width, a->height, 1);
    static const u8 middle = 128;
    if (semi)
        upload(t, &p[1], a->data[1], a->linesize[1], cw, ch, 2);
    else
        for (int i = 1; i < 3; i++)
            upload(t, &p[i], gray ? &middle : a->data[i], gray ? 1 : a->linesize[i], gray ? 1 : cw, gray ? 1 : ch, 1);
    t->PixelStorei(ALIGNMENT, alignment);
    if (t->row_length)
        t->PixelStorei(ROW_LENGTH, row);
    t->BindTexture(TEX_2D, (unsigned)bound);
    out->kind = semi ? PIPE_TEX_NV12 : PIPE_TEX_I420;
    for (int i = 0; i < 3; i++)
        out->id[i] = semi && i == 2 ? 0 : p[i].id;
    texture_matrix(f->space, f->full_range, f->height, out->yuv);
    return true;
}

static bool show_image(Textures *t, const VFrame *f, PipeTexture *out)
{
    unsigned *id = &t->external[t->at];
    int bound;
    t->GetIntegerv(TEX_EXTERNAL_BINDING, &bound);
    if (!*id)
        t->GenTextures(1, id);
    t->BindTexture(TEX_EXTERNAL, *id);
    parameters(t, TEX_EXTERNAL);
    bool good = f->image_ops->bind(f->image, t->host, *id);
    t->BindTexture(TEX_EXTERNAL, (unsigned)bound);
    out->kind = PIPE_TEX_EXTERNAL;
    out->id[0] = *id;
    return good;
}

bool textures_show(Textures *t, const VFrame *f, PipeTexture *out)
{
    if (!load(t))
        return false;
    t->at = (t->at + 1) % SETS;
    memset(out->id, 0, sizeof out->id);
    if (!(f->frame ? show_frame(t, f, out) : show_image(t, f, out)))
        return false;
    out->width = f->width;
    out->height = f->height;
    out->display_aspect = f->aspect;
    memcpy(out->uv, f->uv, sizeof out->uv);
    for (int i = 0; i < 16; i++)
        out->transform[i] = i % 5 == 0;
    out->transfer = f->trc == AVCOL_TRC_SMPTE2084 ? 1 : f->trc == AVCOL_TRC_ARIB_STD_B67 ? 2 : 0;
    return true;
}

void textures_lost(Textures *t)
{
    memset(t->set, 0, sizeof t->set);
    memset(t->external, 0, sizeof t->external);
    t->loaded = t->usable = false;       // another context may have other functions
}

void textures_free(Textures *t)
{
    if (t->usable)
        for (int s = 0; s < SETS; s++) {
            for (int i = 0; i < 3; i++)
                if (t->set[s][i].id)
                    t->DeleteTextures(1, &t->set[s][i].id);
            if (t->external[s])
                t->DeleteTextures(1, &t->external[s]);
        }
    free(t->rows);
    free(t);
}
