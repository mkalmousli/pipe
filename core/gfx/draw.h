// Internal draw interface. Gfx owns its GL objects, batch, clip stack, fonts and images.
#ifndef GFX_DRAW_H
#define GFX_DRAW_H
#include "gfx.h"
#include "gl.h"

typedef struct Vertex {
    float xy[2], uv[2], local[2], shape[4], mode;
    u8 top[4], bottom[4];
} Vertex;
enum { DRAW_SOLID, DRAW_FILL, DRAW_BORDER, DRAW_SHADOW, DRAW_GLYPH, DRAW_IMAGE };
enum { GFX_BATCH_VERTICES = 12288, GFX_BATCH_RUNS = 2048 };
typedef struct DrawRun { GLuint texture; int first; bool flat; } DrawRun;   // flat: no corners, the cheap shader
typedef struct Program {
    GLuint id;
    GLint screen, sample[3], kind, transfer, matrix, transform, alpha;
} Program;
typedef struct GfxFonts GfxFonts;
typedef struct GfxImages GfxImages;

struct Gfx {
    PipeHost *host;
    Gl gl;
    Program batch, flat, video, external;
    GLuint buffer, white, texture, bound_texture, current_program;
    Vertex vertices[GFX_BATCH_VERTICES];
    DrawRun runs[GFX_BATCH_RUNS];
    int count, run_count, stage, width, height, max_texture, attributes;
    Rect *clips;
    int clip_count, clip_cap;
    bool mirror;                  // positions are flipped, letters and pictures are not
    float alpha, scale, dx, dy;    // on screen = drawn * scale + (dx, dy)
    bool drawing, oes, unpack_buffer;
    GfxFonts *fonts;
    GfxImages *images;
};

bool gfx_gl_load(Gfx *g);
typedef enum { PROGRAM_SHAPES, PROGRAM_FLAT, PROGRAM_VIDEO, PROGRAM_EXTERNAL } ProgramKind;
bool gfx_program(Gfx *g, Program *p, ProgramKind kind);
void gfx_use(Gfx *g, const Program *p);
Rect gfx_place(const Gfx *g, Rect r);   // where the transform puts it
void gfx_flush(Gfx *g);
void gfx_submit(Gfx *g, const Vertex *v, int n);
GLuint gfx_texture(Gfx *g, GLenum format, int w, int h, const void *pixels);
bool gfx_texture_write(Gfx *g, GLuint id, GLenum format, int x, int y, int w, int h, const void *pixels);
void gfx_texture_drop(Gfx *g, GLuint id);
void gfx_quad(Gfx *g, Rect r, float rad, float extra, Color a, Color b,
              int mode, GLuint tex, const float uv[4], float opacity);
void gfx_vertices(Vertex out[6], Rect r, float rad, float extra, Color a, Color b,
                  int mode, const float uv[4], float opacity);
bool gfx_fonts_init(Gfx *g);
void gfx_fonts_shutdown(Gfx *g);
bool gfx_fonts_stopped(const Gfx *g);
void gfx_fonts_free(Gfx *g, bool gl);
void gfx_images_pump(Gfx *g, unsigned limit);
void gfx_images_free(Gfx *g, bool gl);
#endif
