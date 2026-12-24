// A small but real core: GL drawing from state, incremental loading, an own thread, a player that outlives it.
// Built many times with another -DCORE_BUILD. -DFAULT=1..: ways to be broken, see the enum.
#include "../../abi/pipe_abi.h"
#include "../../core/base/base.h"
#include "probe.h"
#include <GLES2/gl2.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#ifndef FAULT
#define FAULT 0
#endif
enum { FINE, BAD_SELF_TEST, CRASH_SELF_TEST, BAD_CREATE, BAD_PREPARE, CRASH_FIRST_FRAME, CRASH_LATER, BAD_ABI, CRASH_ADOPT, CRASH_LOAD };
#define TEX 256

typedef struct GL {
    PFNGLCREATESHADERPROC CreateShader; PFNGLSHADERSOURCEPROC ShaderSource; PFNGLCOMPILESHADERPROC CompileShader;
    PFNGLCREATEPROGRAMPROC CreateProgram; PFNGLATTACHSHADERPROC AttachShader; PFNGLLINKPROGRAMPROC LinkProgram;
    PFNGLBINDATTRIBLOCATIONPROC BindAttribLocation; PFNGLGETPROGRAMIVPROC GetProgramiv; PFNGLDELETESHADERPROC DeleteShader;
    PFNGLDELETEPROGRAMPROC DeleteProgram; PFNGLUSEPROGRAMPROC UseProgram; PFNGLGETUNIFORMLOCATIONPROC GetUniformLocation;
    PFNGLUNIFORM4FPROC Uniform4f; PFNGLUNIFORM1IPROC Uniform1i; PFNGLVERTEXATTRIBPOINTERPROC VertexAttribPointer;
    PFNGLENABLEVERTEXATTRIBARRAYPROC EnableVertexAttribArray; PFNGLBINDBUFFERPROC BindBuffer; PFNGLACTIVETEXTUREPROC ActiveTexture;
    PFNGLGENTEXTURESPROC GenTextures; PFNGLBINDTEXTUREPROC BindTexture; PFNGLTEXIMAGE2DPROC TexImage2D; PFNGLTEXSUBIMAGE2DPROC TexSubImage2D;
    PFNGLTEXPARAMETERIPROC TexParameteri; PFNGLDELETETEXTURESPROC DeleteTextures; PFNGLVIEWPORTPROC Viewport; PFNGLDRAWARRAYSPROC DrawArrays;
    PFNGLENABLEPROC Enable; PFNGLDISABLEPROC Disable; PFNGLSCISSORPROC Scissor; PFNGLCLEARCOLORPROC ClearColor; PFNGLCLEARPROC Clear;
} GL;

typedef struct Player {
    struct Player *next;
    GL gl;
    Probe *probe;
    GLuint tex;
    u8 *pixels;
    atomic_bool stop, done;
    pthread_t thread;
} Player;
// Players of this module that were closed or still play. Main thread only; this is what player.h's live count is.
static Player *players;

typedef struct Core {
    PipeHost *host;
    GL gl;
    Probe *probe;
    GLuint program, tex;
    GLint u_state, u_video;
    int rows;
    u64 n, clicks;
    PipePlayer player;
    Buf out;
    u8 *row;
    atomic_bool stop, done;
    pthread_t thread;
} Core;

static void load_gl(PipeHost *h, GL *g) {
#define L(f) g->f = (__typeof__(g->f))h->gl_proc(h, "gl" #f)
    L(CreateShader); L(ShaderSource); L(CompileShader); L(CreateProgram); L(AttachShader); L(LinkProgram); L(BindAttribLocation);
    L(GetProgramiv); L(DeleteShader); L(DeleteProgram); L(UseProgram); L(GetUniformLocation); L(Uniform4f); L(Uniform1i);
    L(VertexAttribPointer); L(EnableVertexAttribArray); L(BindBuffer); L(ActiveTexture); L(GenTextures); L(BindTexture); L(TexImage2D);
    L(TexSubImage2D); L(TexParameteri); L(DeleteTextures); L(Viewport); L(DrawArrays); L(Enable); L(Disable); L(Scissor); L(ClearColor); L(Clear);
}

static void crash(void) { __builtin_trap(); }

// ---- player ----
static void *play(void *arg) {
    Player *p = arg;
    u64 due = now_ns();
    while (!atomic_load(&p->stop)) {
        u64 now = now_ns(), last = atomic_exchange(&p->probe->last_tick, now), gap = last ? now - last : 0;
        if (gap > atomic_load(&p->probe->longest_gap)) atomic_store(&p->probe->longest_gap, gap);
        if (gap > 20000000) atomic_fetch_add(&p->probe->gaps_over_20ms, 1);
        atomic_fetch_add(&p->probe->ticks, 1);
        due += TICK_NS;
        now = now_ns();
        if (due > now) sleep_ns(due - now);
    }
    atomic_store(&p->probe->last_tick, 0);
    atomic_store(&p->done, true);
    return NULL;
}
static void p_state(void *self, PipePlayerState *o) { (void)self; o->status = PIPE_PLAYER_PLAYING; }
static void p_nop_i32(void *self, int32_t v) { (void)self; (void)v; }
static void p_nop_f(void *self, float v) { (void)self; (void)v; }
static void p_seek(void *self, int64_t v) { (void)self; (void)v; }
static void p_refresh(void *self, const PipeStream *s, int32_t n) { (void)self; (void)s; (void)n; }
static int p_texture(void *self, uint64_t t, PipeTexture *o) {
    Player *p = self;
    GL *g = &p->gl;
    g->ActiveTexture(GL_TEXTURE0);
    if (!p->tex) {
        g->GenTextures(1, &p->tex);
        g->BindTexture(GL_TEXTURE_2D, p->tex);
        g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    for (int i = 0; i < 64 * 64 * 4; i++) p->pixels[i] = (u8)(((u64)i * 7 + t / 1000000) >> (i & 3));
    g->BindTexture(GL_TEXTURE_2D, p->tex);
    g->TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, p->pixels);
    o->id[0] = p->tex;
    o->kind = PIPE_TEX_RGBA;
    return 1;
}
static void p_close(void *self) {
    Player *p = self;
    if (p->tex) p->gl.DeleteTextures(1, &p->tex);
    p->tex = 0;
    atomic_store(&p->stop, true);
}
// The old context may still be current or already be gone: forget, do not delete.
static void p_gl_lost(void *self) { ((Player *)self)->tex = 0; }
static const PipePlayerOps ops = {sizeof ops, p_state, p_nop_i32, p_seek, p_nop_f, p_nop_f, p_nop_i32, p_refresh, p_texture, p_close, p_gl_lost};
static void open_player(Core *c) {
    Player *p = NEW(Player);
    p->gl = c->gl;
    p->probe = c->probe;
    p->pixels = xalloc(64 * 64 * 4);
    p->next = players;
    players = p;
    pthread_create(&p->thread, NULL, play, p);
    c->player = (PipePlayer){sizeof c->player, PIPE_ABI, p, &ops};
}
static void close_player(Core *c) {
    if (c->player.ops) c->player.ops->close(c->player.self);
    c->player = (PipePlayer){0};
}
static bool reap(bool wait) {
    for (Player **at = &players; *at;) {
        Player *p = *at;
        if (!wait && !atomic_load(&p->done)) { at = &p->next; continue; }
        pthread_join(p->thread, NULL);
        *at = p->next;
        free(p->pixels);
        free(p);
    }
    return !players;
}

// ---- core ----
// Stands in for the updater: a folder named in <data>/offer is handed to the host.
static void *offers(void *arg) {
    Core *c = arg;
    Arena a = {0};
    const char *file = arena_fmt(&a, "%s/offer", c->host->data_dir);
    while (!atomic_load(&c->stop)) {
        Buf b = {0};
        if (file_read(file, 1000, &b) && b.n) {
            file_remove(file);
            c->host->offer_core(c->host, str_c(&a, str_trim((Str){b.p, b.n})));
        }
        buf_free(&b);
        sleep_ns(10000000);
    }
    arena_free(&a);
    atomic_store(&c->done, true);
    return NULL;
}
static int self_test(char *err, size_t n) {
    if (FAULT == BAD_SELF_TEST) { scopy(err, n, "broken on purpose"); return 1; }
    if (FAULT == CRASH_SELF_TEST) crash();
    return 0;
}
static void *create(PipeHost *h) {
    if (FAULT == BAD_CREATE) return NULL;
    Core *c = NEW(Core);
    c->host = h;
    c->row = xalloc(TEX * 4);
    Arena a = {0};
    int fd = open(arena_fmt(&a, "%s/probe", h->data_dir), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    arena_free(&a);
    if (fd < 0 || ftruncate(fd, sizeof(Probe))) abort();
    c->probe = mmap(NULL, sizeof(Probe), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (c->probe == MAP_FAILED) abort();
    pthread_create(&c->thread, NULL, offers, c);
    return c;
}
static GLuint shader(GL *g, GLenum kind, const char *src) {
    GLuint s = g->CreateShader(kind);
    g->ShaderSource(s, 1, &src, NULL);
    g->CompileShader(s);
    return s;
}
static int prepare(void *self, const PipeHandoff *preview, uint64_t budget) {
    (void)preview;
    Core *c = self;
    GL *g = &c->gl;
    u64 t0 = now_ns();
    if (FAULT == BAD_PREPARE && c->rows > 100) return -1;
    if (!g->Clear) return load_gl(c->host, g), 0;
    if (!c->program) {
        static const char vs[] = "attribute vec2 p; varying vec2 v; void main() { v = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }";
        static const char fs[] = "#ifdef GL_ES\nprecision highp float;\n#endif\nvarying vec2 v; uniform vec4 s; uniform sampler2D art, video;"
            "void main() { vec2 q = fract(v * 4.0 + s.xy); vec4 c = texture2D(art, q);"
            "if (s.w > 0.5 && v.x > 0.5 && v.y > 0.5) c = texture2D(video, v * 2.0 - 1.0);"
            "gl_FragColor = vec4(c.rgb * (0.4 + 0.6 * s.z), 1.0); }";
        GLuint a = shader(g, GL_VERTEX_SHADER, vs), b = shader(g, GL_FRAGMENT_SHADER, fs);
        c->program = g->CreateProgram();
        g->AttachShader(c->program, a), g->AttachShader(c->program, b);
        g->BindAttribLocation(c->program, 0, "p");
        g->LinkProgram(c->program);
        g->DeleteShader(a), g->DeleteShader(b);
        GLint ok = 0;
        g->GetProgramiv(c->program, GL_LINK_STATUS, &ok);
        c->u_state = g->GetUniformLocation(c->program, "s");
        c->u_video = g->GetUniformLocation(c->program, "video");
        return ok ? 0 : -1;
    }
    if (!c->tex) {
        g->GenTextures(1, &c->tex);
        g->ActiveTexture(GL_TEXTURE0);
        g->BindTexture(GL_TEXTURE_2D, c->tex);
        g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        g->TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, TEX, TEX, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    }
    g->ActiveTexture(GL_TEXTURE0);
    g->BindTexture(GL_TEXTURE_2D, c->tex);
    // 256 rows of about 200 us each: 50 ms of work, like fonts and pictures of a real core.
    while (c->rows < TEX) {
        u64 r0 = now_ns();
        for (int x = 0; x < TEX * 4; x++) c->row[x] = (u8)((x * 3 ^ c->rows * 5) | (x % 4 == 3 ? 255 : 0));
        g->TexSubImage2D(GL_TEXTURE_2D, 0, 0, c->rows++, TEX, 1, GL_RGBA, GL_UNSIGNED_BYTE, c->row);
        while (now_ns() - r0 < 200000) {}
        if (now_ns() - t0 + 200000 > budget) return 0;
    }
    return 1;
}
static void adopt(void *self, const PipeHandoff *from) {
    Core *c = self;
    if (!from) return;
    if (FAULT == CRASH_ADOPT) crash();
    Arena a = {0};
    J *j = json_parse(&a, (Str){from->state, (size_t)from->state_len});
    c->n = (u64)json_int(j, "n", 0);
    c->clicks = (u64)json_int(j, "clicks", 0);
    c->player = from->player;
    arena_free(&a);
}
static uint64_t frame(void *self, const PipeFrame *f) {
    static int drawn;
    Core *c = self;
    GL *g = &c->gl;
    if (FAULT == CRASH_FIRST_FRAME || (FAULT == CRASH_LATER && ++drawn > 20)) crash();
    for (int i = 0; i < f->n_events; i++) {
        const PipeEvent *e = &f->events[i];
        if (e->type == PIPE_EV_POINTER_UP) c->clicks++;
        if (e->type == PIPE_EV_KEY_DOWN && e->key == 'p' && !c->player.ops) open_player(c);
        if (e->type == PIPE_EV_KEY_DOWN && e->key == 'c') close_player(c);
    }
    c->n++;
    u64 k = atomic_fetch_add(&c->probe->frames, 1) % PROBE_FRAMES;
    c->probe->frame[k].at = now_ns(), c->probe->frame[k].build = CORE_BUILD, c->probe->frame[k].n = c->n;
    static const float quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
    PipeTexture t = {.size = sizeof t};
    int video = c->player.ops && c->player.ops->texture(c->player.self, f->now_ns, &t);
    g->Viewport(0, 0, f->width, f->height);
    g->Disable(GL_SCISSOR_TEST), g->Disable(GL_BLEND);
    g->UseProgram(c->program);
    g->ActiveTexture(GL_TEXTURE1), g->BindTexture(GL_TEXTURE_2D, video ? t.id[0] : 0);
    g->ActiveTexture(GL_TEXTURE0), g->BindTexture(GL_TEXTURE_2D, c->tex);
    g->Uniform1i(c->u_video, 1);
    g->Uniform4f(c->u_state, (float)(c->n % 256) / 256, (float)(c->clicks % 16) / 16, (float)(c->clicks % 5) / 4, video ? 1 : 0);
    g->BindBuffer(GL_ARRAY_BUFFER, 0);
    g->EnableVertexAttribArray(0);
    g->VertexAttribPointer(0, 2, GL_FLOAT, 0, 0, quad);
    g->DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    g->Enable(GL_SCISSOR_TEST);   // the version mark, lower left corner
    g->Scissor(0, 0, 8, 8);
    g->ClearColor((float)(CORE_BUILD % 7) / 6, (float)(CORE_BUILD % 5) / 4, (float)(CORE_BUILD % 3) / 2, 1);
    g->Clear(GL_COLOR_BUFFER_BIT);
    g->Disable(GL_SCISSOR_TEST);
    return 0;
}
static void state_out(Core *c, PipeHandoff *o) {
    c->out.n = 0;
    buf_fmt(&c->out, "{\"n\":%llu,\"clicks\":%llu,\"by\":%llu}", (unsigned long long)c->n, (unsigned long long)c->clicks, (unsigned long long)CORE_BUILD);
    o->state = c->out.p;
    o->state_len = c->out.n;
}
static void snapshot(void *self, PipeHandoff *o) { state_out(self, o); }
static void handoff(void *self, PipeHandoff *o) {
    Core *c = self;
    state_out(c, o);
    o->player = c->player;
    c->player = (PipePlayer){0};
    atomic_store(&c->stop, true);
}
static void drop_gl(Core *c) {
    if (c->program) c->gl.DeleteProgram(c->program);
    if (c->tex) c->gl.DeleteTextures(1, &c->tex);
    c->program = c->tex = 0;
}
static int retired(void *self) {
    Core *c = self;
    drop_gl(c);
    return reap(false) && atomic_load(&c->done);
}
static void destroy(void *self) {
    Core *c = self;
    close_player(c);
    drop_gl(c);
    atomic_store(&c->stop, true);
    pthread_join(c->thread, NULL);
    reap(true);
    munmap(c->probe, sizeof(Probe));
    buf_free(&c->out);
    free(c->row);
    free(c);
}
static const PipeCore core = {sizeof core, FAULT == BAD_ABI ? 99 : PIPE_ABI, CORE_BUILD, "test", self_test, create, prepare, adopt, frame, snapshot, handoff, retired, destroy};
PIPE_EXPORT const PipeCore *pipe_core_entry(uint32_t host_abi);
const PipeCore *pipe_core_entry(uint32_t host_abi) { return host_abi >= 1 ? &core : NULL; }
#if FAULT == 9
__attribute__((constructor)) static void on_load(void) { crash(); }
#endif
