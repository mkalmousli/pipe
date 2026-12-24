#include "draw.h"

void gfx_video(Gfx *g, Rect r, float radius, const PipeTexture *t)
{
    if (!g->drawing || !t || !PIPE_HAS(t, uv) || !(r.w > 0 && r.h > 0 && g->alpha > 0))
        return;
    bool external = t->kind == PIPE_TEX_EXTERNAL;
    if (!t->id[0] || t->kind == PIPE_TEX_NONE || t->kind > PIPE_TEX_EXTERNAL ||
        (external && (!g->oes || !PIPE_HAS(t, transform)))) return;
    int planes = t->kind == PIPE_TEX_I420 ? 3 : t->kind == PIPE_TEX_NV12 ? 2 : 1;
    if (planes > 1 && (!PIPE_HAS(t, yuv) || !t->id[1] || (planes == 3 && !t->id[2]))) return;
    gfx_flush(g);
    Program *p = external ? &g->external : &g->video;
    gfx_use(g,p);
    for (int i = 0; i < planes; i++) {
        g->gl.ActiveTexture(GL_TEXTURE0+i);
        g->gl.BindTexture(external ? GL_TEXTURE_EXTERNAL : GL_TEXTURE_2D,t->id[i]);
    }
    g->gl.ActiveTexture(GL_TEXTURE0);
    if (!external) g->bound_texture = t->id[0];
    if (p->kind >= 0) g->gl.Uniform1i(p->kind,t->kind);
    if (p->matrix >= 0 && planes > 1) g->gl.Uniform4fv(p->matrix,3,t->yuv);
    if (p->transform >= 0) g->gl.UniformMatrix4fv(p->transform,1,0,t->transform);
    unsigned transfer = PIPE_HAS(t, transfer) ? t->transfer : 0;
    g->gl.Uniform1i(p->transfer,transfer <= 2 ? (int)transfer : 0);
    g->gl.Uniform1f(p->alpha,g->alpha);
    Vertex v[6];
    r = gfx_place(g,r);
    gfx_vertices(v,r,radius*g->scale,0,0,0,DRAW_IMAGE,t->uv,1);
    gfx_submit(g,v,6);
}
