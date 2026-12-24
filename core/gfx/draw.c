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
        case 1: ok = gfx_program(g, &g->batch, false, false); break;
        case 2: ok = gfx_program(g, &g->video, true, false); break;
        case 3:
            if (g->oes) g->oes = gfx_program(g, &g->external, true, true);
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
    g->alpha = 1;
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
    gfx_use(g, &g->batch);
    g->gl.BufferData(GL_ARRAY_BUFFER,(ptrdiff_t)g->count*sizeof(Vertex),g->vertices,GL_STREAM_DRAW);
    for (int i = 0; i < g->run_count; i++) {
        const DrawRun *r = &g->runs[i];
        int end = i+1 == g->run_count ? g->count : g->runs[i+1].first;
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

static Vertex *reserve(Gfx *g, int n, GLuint tex)
{
    if (g->count+n > GFX_BATCH_VERTICES || g->run_count == GFX_BATCH_RUNS) gfx_flush(g);
    if (!g->run_count || (tex && tex != g->texture)) {
        if (tex) g->texture = tex;
        g->runs[g->run_count++] = (DrawRun){g->texture,g->count};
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
    gfx_vertices(reserve(g,6,tex),r,rad,extra,a,b,mode,uv,alpha);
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
    Vertex *v = reserve(g,n,0);
    Vertex common = {0};
    color(common.top,c,g->alpha);
    for (int i = 0; i < n; i++) {
        v[i] = common;
        v[i].xy[0] = xy[2*i];
        v[i].xy[1] = xy[2*i+1];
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
