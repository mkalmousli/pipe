#include "draw.h"
#include <math.h>
#include <stdlib.h>

Gfx *gfx_new(PipeHost *host)
{
    if (!host) return NULL;
    Gfx *g = NEW(Gfx);
    g->host = host;
    return g;
}

static void unpack(Gfx *g)
{
    if (g->unpack_buffer) {
        g->gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        g->gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        g->gl.PixelStorei(GL_UNPACK_SKIP_ROWS, 0);
        g->gl.PixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    }
    g->gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
}

int gfx_prepare(Gfx *g, u64 budget_ns)
{
    u64 start = now_ns();
    if (g->stage < 0) return -1;
    while (g->stage < 5) {
        bool ok = true;
        switch (g->stage) {
        case 0: ok = gfx_gl_load(g); break;
        case 1: ok = gfx_program(g, &g->batch, PROGRAM_SHAPES) && gfx_program(g, &g->flat, PROGRAM_FLAT); break;
        case 2: ok = gfx_program(g, &g->video, PROGRAM_VIDEO); break;
        case 3:
            if (g->oes) g->oes = gfx_program(g, &g->external, PROGRAM_EXTERNAL);
            break;
        case 4: {
            const u8 white[] = {255,255,255,255};
            g->gl.GenBuffers(1, &g->buffer);
            unpack(g);
            g->white = gfx_texture(g, GL_RGBA, 1, 1, white);
            ok = g->buffer && g->white && gfx_fonts_init(g);
            break;
        }
        }
        if (!ok) return g->stage = -1;
        g->stage++;
        if (g->stage < 5 && now_ns() - start >= budget_ns) return 0;
    }
    gfx_images_pump(g, 1);
    return 1;
}

void gfx_free(Gfx *g)
{
    if (!g) return;
    bool gl = g->gl.GetString && g->gl.GetString(GL_VERSION);
    gfx_images_shutdown(g);
    gfx_images_free(g, gl);
    gfx_fonts_free(g, gl);
    if (gl) {
        if (g->buffer) g->gl.DeleteBuffers(1, &g->buffer);
        if (g->white) g->gl.DeleteTextures(1, &g->white);
        if (g->batch.id) g->gl.DeleteProgram(g->batch.id);
        if (g->flat.id) g->gl.DeleteProgram(g->flat.id);
        if (g->video.id) g->gl.DeleteProgram(g->video.id);
        if (g->external.id) g->gl.DeleteProgram(g->external.id);
    }
    free(g->clips);
    free(g);
}

static void bind(Gfx *g, GLuint id)
{
    if (g->bound_texture == id) return;
    g->gl.ActiveTexture(GL_TEXTURE0);
    g->gl.BindTexture(GL_TEXTURE_2D, id);
    g->bound_texture = id;
}

GLuint gfx_texture(Gfx *g, GLenum format, int w, int h, const void *pixels)
{
    GLuint id = 0;
    g->gl.GenTextures(1, &id);
    if (!id) return 0;
    // Preparing can interleave with another core using the same context.
    if (!g->drawing) {
        unpack(g);
        g->bound_texture = 0;
    }
    bind(g, id);
    g->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    g->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    g->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    g->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    g->gl.TexImage2D(GL_TEXTURE_2D, 0, (GLint)format, w, h, 0, format, GL_UNSIGNED_BYTE, pixels);
    if (!g->gl.GetError()) return id;
    gfx_texture_drop(g,id);
    return 0;
}

bool gfx_texture_write(Gfx *g, GLuint id, GLenum format, int x, int y, int w, int h, const void *pixels)
{
    bind(g, id);
    g->gl.TexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, format, GL_UNSIGNED_BYTE, pixels);
    return !g->gl.GetError();
}

void gfx_texture_drop(Gfx *g, GLuint id)
{
    if (!id) return;
    if (g->drawing) {
        gfx_flush(g);
        if (g->texture == id) g->texture = g->white;
    }
    if (g->bound_texture == id) g->bound_texture = 0;
    g->gl.DeleteTextures(1, &id);
}

void gfx_begin(Gfx *g, int width, int height, Color clear)
{
    if (g->stage != 5 || width <= 0 || height <= 0) return;
    g->width = width;
    g->height = height;
    g->mirror = false;
    g->alpha = g->scale = 1;
    g->dx = g->dy = 0;
    g->drawing = true;
    g->clip_count = g->count = g->run_count = 0;
    g->texture = g->white;
    g->bound_texture = g->current_program = 0;
    Gl *gl = &g->gl;
    gl->Viewport(0, 0, width, height);
    const GLenum disabled[] = {GL_SCISSOR_TEST, GL_DEPTH_TEST, GL_CULL_FACE, GL_STENCIL_TEST,
                               GL_DITHER, GL_SAMPLE_ALPHA_TO_COVERAGE, GL_SAMPLE_COVERAGE};
    for (int i = 0; i < COUNT(disabled); i++) gl->Disable(disabled[i]);
    if (!g->host->gles) gl->Disable(GL_COLOR_LOGIC_OP);
    gl->ColorMask(1,1,1,1);
    gl->Enable(GL_BLEND);
    gl->BlendEquation(GL_FUNC_ADD);
    gl->BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    float a = (clear & 255) / 255.f;
    gl->ClearColor((clear >> 24) / 255.f * a, ((clear >> 16) & 255) / 255.f * a,
                   ((clear >> 8) & 255) / 255.f * a, a);
    gl->Clear(GL_COLOR_BUFFER_BIT);
    unpack(g);
    gl->BindBuffer(GL_ARRAY_BUFFER, g->buffer);
    const size_t offsets[] = {offsetof(Vertex,xy),offsetof(Vertex,uv),offsetof(Vertex,local),
                              offsetof(Vertex,shape),offsetof(Vertex,top),offsetof(Vertex,bottom),
                              offsetof(Vertex,mode)};
    const int sizes[] = {2,2,2,4,4,4,1};
    for (int i = 0; i < g->attributes; i++) {
        if (i >= COUNT(sizes)) {
            gl->DisableVertexAttribArray(i);
            continue;
        }
        bool color = i == 4 || i == 5;
        gl->EnableVertexAttribArray(i);
        gl->VertexAttribPointer(i, sizes[i], color ? GL_UNSIGNED_BYTE : GL_FLOAT, color,
                                sizeof(Vertex), (const void *)offsets[i]);
    }
    gfx_images_pump(g, 2);
}

void gfx_use(Gfx *g, const Program *p)
{
    if (g->current_program == p->id) return;
    g->gl.UseProgram(p->id);
    g->gl.Uniform2f(p->screen, 2.f/g->width, -2.f/g->height);
    g->current_program = p->id;
}

void gfx_submit(Gfx *g, const Vertex *v, int n)
{
    g->gl.BufferData(GL_ARRAY_BUFFER, (ptrdiff_t)n * sizeof *v, v, GL_STREAM_DRAW);
    g->gl.DrawArrays(GL_TRIANGLES, 0, n);
}

void gfx_flush(Gfx *g)
{
    if (!g->count) return;
    g->gl.BufferData(GL_ARRAY_BUFFER,(ptrdiff_t)g->count*sizeof(Vertex),g->vertices,GL_STREAM_DRAW);
    for (int i = 0; i < g->run_count; i++) {
        const DrawRun *r = &g->runs[i];
        int end = i+1 == g->run_count ? g->count : g->runs[i+1].first;
        gfx_use(g,r->flat ? &g->flat : &g->batch);
        bind(g,r->texture);
        g->gl.DrawArrays(GL_TRIANGLES,r->first,end-r->first);
    }
    g->count = g->run_count = 0;
}

void gfx_end(Gfx *g)
{
    if (!g->drawing) return;
    gfx_flush(g);
    g->gl.Disable(GL_SCISSOR_TEST);
    g->drawing = false;
}

static void scissor(Gfx *g)
{
    if (!g->clip_count) {
        g->gl.Disable(GL_SCISSOR_TEST);
        return;
    }
    Rect r = g->clips[g->clip_count - 1];
    int x0 = (int)floorf(r.x), y0 = (int)floorf(r.y);
    int x1 = r.w > 0 ? (int)ceilf(r.x+r.w) : x0;
    int y1 = r.h > 0 ? (int)ceilf(r.y+r.h) : y0;
    g->gl.Enable(GL_SCISSOR_TEST);
    g->gl.Scissor(x0, g->height-y1, x1-x0, y1-y0);
}

void gfx_transform(Gfx *g, float scale, float dx, float dy)
{
    bool ok = isfinite(scale) && scale > 0 && isfinite(dx) && isfinite(dy);
    g->scale = ok ? scale : 1;
    g->dx = ok ? dx : 0;
    g->dy = ok ? dy : 0;
}

Rect gfx_place(const Gfx *g, Rect r)
{
    float x = r.x*g->scale+g->dx, w = r.w*g->scale;
    return (Rect){g->mirror ? (float)g->width-x-w : x,r.y*g->scale+g->dy,w,r.h*g->scale};
}

bool gfx_mirror(Gfx *g, bool on)
{
    bool was = g->mirror;
    g->mirror = on;
    return was;
}

Rect gfx_mirrored(const Gfx *g, Rect r)
{
    r.x = ((float)g->width-2*g->dx)/g->scale-r.x-r.w;
    return r;
}

void gfx_clip(Gfx *g, Rect r)
{
    if (!g->drawing) return;
    gfx_flush(g);
    if (g->clip_count == g->clip_cap) {
        g->clip_cap = g->clip_cap ? 2*g->clip_cap : 8;
        g->clips = xrealloc(g->clips, (size_t)g->clip_cap*sizeof *g->clips);
    }
    Rect p = g->clip_count ? g->clips[g->clip_count-1] : (Rect){0,0,g->width,g->height};
    if (!isfinite(r.x) || !isfinite(r.y) || !isfinite(r.w) || !isfinite(r.h)) r = (Rect){0};
    r = gfx_place(g,r);
    float x0 = CLAMP(r.x,p.x,p.x+p.w), y0 = CLAMP(r.y,p.y,p.y+p.h);
    float x1 = CLAMP(r.x+r.w,x0,p.x+p.w), y1 = CLAMP(r.y+r.h,y0,p.y+p.h);
    g->clips[g->clip_count++] = (Rect){x0,y0,x1-x0,y1-y0};
    scissor(g);
}

void gfx_unclip(Gfx *g)
{
    if (!g->drawing || !g->clip_count) return;
    gfx_flush(g);
    g->clip_count--;
    scissor(g);
}

void gfx_alpha(Gfx *g, float a)
{
    g->alpha = isfinite(a) ? CLAMP(a,0.f,1.f) : 0;
}

static void color(u8 out[4], Color c, float a)
{
    out[0] = c >> 24;
    out[1] = c >> 16;
    out[2] = c >> 8;
    out[3] = (u8)((c & 255)*a + .5f);
}

void gfx_vertices(Vertex out[6], Rect r, float rad, float extra, Color a, Color b,
                  int mode, const float uv[4], float opacity)
{
    const int corners[] = {0,1,2,2,1,3};
    float half_w = r.w*.5f, half_h = r.h*.5f;
    float pad = mode == DRAW_SHADOW ? extra : 0.f;
    Vertex common = {.shape={half_w,half_h,CLAMP(rad,0.f,MIN(half_w,half_h)),extra},.mode=mode};
    color(common.top,a,opacity);
    color(common.bottom,b,opacity);
    for (int i = 0; i < 6; i++) {
        bool right = corners[i]&1, bottom = corners[i]&2;
        out[i] = common;
        out[i].xy[0] = right ? r.x+r.w+pad : r.x-pad;
        out[i].xy[1] = bottom ? r.y+r.h+pad : r.y-pad;
        out[i].local[0] = right ? half_w+pad : -half_w-pad;
        out[i].local[1] = bottom ? half_h+pad : -half_h-pad;
        if (uv) {
            out[i].uv[0] = uv[right ? 2 : 0];
            out[i].uv[1] = uv[bottom ? 3 : 1];
        }
    }
}

static Vertex *reserve(Gfx *g, int n, GLuint tex, bool flat)
{
    if (g->count+n > GFX_BATCH_VERTICES || g->run_count == GFX_BATCH_RUNS) gfx_flush(g);
    if (!g->run_count || (tex && tex != g->texture) || flat != g->runs[g->run_count-1].flat) {
        if (tex) g->texture = tex;
        g->runs[g->run_count++] = (DrawRun){g->texture,g->count,flat};
    }
    Vertex *v = g->vertices+g->count;
    g->count += n;
    return v;
}

void gfx_quad(Gfx *g, Rect r, float rad, float extra, Color a, Color b,
              int mode, GLuint tex, const float uv[4], float opacity)
{
    if (!g->drawing || !(r.w > 0 && r.h > 0 && opacity > 0)) return;
    float alpha = g->alpha * opacity;
    if (!(alpha > 0) || (!((a|b)&255))) return;
    r = gfx_place(g,r);
    if (r.x >= g->width || r.y >= g->height || r.x+r.w <= 0 || r.y+r.h <= 0) {
        if (mode != DRAW_SHADOW) return;
    }
    bool flat = mode == DRAW_SOLID || mode == DRAW_GLYPH || (mode == DRAW_IMAGE && rad <= 0);
    // Small ones go along with their neighbours: changing the shader costs more than they do.
    if (flat && g->run_count && !g->runs[g->run_count-1].flat && (!tex || tex == g->texture) && r.w*r.h < 4096) flat = false;
    gfx_vertices(reserve(g,6,tex,flat),r,rad*g->scale,extra*g->scale,a,b,mode,uv,alpha);
}

void gfx_rect(Gfx *g, Rect r, float radius, Color c)
{
    gfx_quad(g,r,radius,0,c,c,radius>0 ? DRAW_FILL : DRAW_SOLID,0,NULL,1);
}

void gfx_border(Gfx *g, Rect r, float radius, float width, Color c)
{
    if (width > 0) gfx_quad(g,r,radius,width,c,c,DRAW_BORDER,0,NULL,1);
}

void gfx_gradient(Gfx *g, Rect r, float radius, Color top, Color bottom)
{
    gfx_quad(g,r,radius,0,top,bottom,DRAW_FILL,0,NULL,1);
}

void gfx_shadow(Gfx *g, Rect r, float radius, float blur, Color c)
{
    if (blur > 0) gfx_quad(g,r,radius,blur,c,c,DRAW_SHADOW,0,NULL,1);
    else gfx_rect(g,r,radius,c);
}

static void polygon(Gfx *g, const float *xy, int n, Color c)
{
    if (!g->drawing || !g->alpha || !(c&255)) return;
    Vertex *v = reserve(g,n,0,true);
    Vertex common = {0};
    color(common.top,c,g->alpha);
    for (int i = 0; i < n; i++) {
        v[i] = common;
        float x = xy[2*i]*g->scale+g->dx;
        v[i].xy[0] = g->mirror ? (float)g->width-x : x;
        v[i].xy[1] = xy[2*i+1]*g->scale+g->dy;
    }
}

void gfx_triangle(Gfx *g, const float xy[6], Color c)
{
    polygon(g,xy,3,c);
}

void gfx_line(Gfx *g, float x0, float y0, float x1, float y1, float width, Color c)
{
    float dx = x1-x0, dy = y1-y0, length = hypotf(dx,dy);
    if (!(length > 0 && width > 0)) return;
    float x = -dy/length*width*.5f, y = dx/length*width*.5f;
    float xy[] = {x0+x,y0+y,x0-x,y0-y,x1+x,y1+y,x1+x,y1+y,x0-x,y0-y,x1-x,y1-y};
    polygon(g,xy,6,c);
}

// ---- rings: a strip of three bands, the outer two fade to nothing over one pixel, so edges are smooth ----
typedef struct Arc { Vertex *v; int n; float cx, cy; Gfx *g; } Arc;

static Color blend(Color a, Color b, float t)
{
    Color out = 0;
    for (int s = 0; s < 32; s += 8) {
        float x = (float)((a >> s) & 255), y = (float)((b >> s) & 255);
        out |= (Color)(x+(y-x)*t+.5f) << s;
    }
    return out;
}

static void corner(Arc *a, float x, float y, Color c, float opacity)
{
    Vertex *v = &a->v[a->n++];
    *v = (Vertex){0};
    color(v->top,c,a->g->alpha*opacity);
    x = (a->cx+x)*a->g->scale+a->g->dx;
    v->xy[0] = a->g->mirror ? (float)a->g->width-x : x;
    v->xy[1] = (a->cy+y)*a->g->scale+a->g->dy;
}

typedef struct Edge { float x, y; Color c; float opacity; } Edge;
static void patch(Arc *a, Edge p, Edge q, Edge r, Edge s)
{
    const Edge e[] = {p,q,r,r,q,s};
    for (int i = 0; i < 6; i++) corner(a,e[i].x,e[i].y,e[i].c,e[i].opacity);
}

void gfx_arc(Gfx *g, float cx, float cy, float radius, float width, float from, float to, Color tail, Color head)
{
    if (!g->drawing || !g->alpha || !(radius > 0) || !(width > 0) || !(to > from) || !isfinite(cx+cy+radius+width+from+to)) return;
    const float turn = 6.2831853f;
    bool whole = to-from >= 0.9999f;
    if (whole) to = from+1;
    enum { MOST = 96, CAP = 6 };
    int n = CLAMP((int)(turn*radius*(to-from)*g->scale/5),3,MOST), caps = whole ? 0 : 2*CAP;
    float soft = 0.5f/g->scale, half = MAX(width/2,soft);
    Arc a = {.v = reserve(g,18*n+9*caps,0,true),.cx = cx,.cy = cy,.g = g};
    const float at[] = {radius-half-soft,radius-half+soft,radius+half-soft,radius+half+soft}, op[] = {0,1,1,0};
    for (int i = 0; i < n; i++) {
        float t0 = (float)i/(float)n, t1 = (float)(i+1)/(float)n;
        float p = turn*(from+(to-from)*t0), q = turn*(from+(to-from)*t1), sp = sinf(p), cp = -cosf(p), sq = sinf(q), cq = -cosf(q);
        Color c0 = blend(tail,head,t0), c1 = blend(tail,head,t1);
        for (int b = 0; b < 3; b++)
            patch(&a,(Edge){sp*at[b],cp*at[b],c0,op[b]},(Edge){sp*at[b+1],cp*at[b+1],c0,op[b+1]},
                  (Edge){sq*at[b],cq*at[b],c1,op[b]},(Edge){sq*at[b+1],cq*at[b+1],c1,op[b+1]});
    }
    for (int end = 0; end < (whole ? 0 : 2); end++) {   // half a disc at each end
        float t = turn*(end ? to : from), ox = sinf(t)*radius, oy = -cosf(t)*radius, in = half-soft, out = half+soft;
        Color c = end ? head : tail;
        for (int i = 0; i < CAP; i++) {
            float p = t+(end ? 0 : turn/2)+turn/2*(float)i/CAP, q = p+turn/2/CAP;
            // From the outer edge of the ring over its end to the inner one.
            float px = sinf(p), py = -cosf(p), qx = sinf(q), qy = -cosf(q);
            corner(&a,ox,oy,c,1);
            corner(&a,ox+px*in,oy+py*in,c,1);
            corner(&a,ox+qx*in,oy+qy*in,c,1);
            patch(&a,(Edge){ox+px*in,oy+py*in,c,1},(Edge){ox+px*out,oy+py*out,c,0},
                  (Edge){ox+qx*in,oy+qy*in,c,1},(Edge){ox+qx*out,oy+qy*out,c,0});
        }
    }
}
