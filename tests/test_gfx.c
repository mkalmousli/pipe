// Offscreen gfx integration test. Run in a writable build directory with Mesa.
#include "../core/gfx/gfx.h"
#include "../core/gfx/atlas.h"
#include "../core/gfx/image_io.h"
#include "../core/net/http.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <jpeglib.h>
#include <png.h>
#include <stdlib.h>
#include <time.h>
enum { WIDTH=1000, HEIGHT=740, BENCH_FRAMES=120, FONT_WAIT=1800 };
static int draws;
static bool skip_raster, skip_draw;
static u8 *frame;
static Buf fixtures[2];
static atomic_uint requests, slow_started, slow_cancelled, wakes;
static const Color bg = 0x111827ff;
static const Str title = S("Luma    /    Playback");
static const Str mixed = S("Inter + system fallback  •  العربية جميلة  •  中文 日本語  •  שלום עולם  •  😀 🌍");
static const Str arabic = S("العربية جميلة 123");
static const Str hebrew = S("שלום עולם 2026");
static const Str cjk = S("中文 日本語");
static const Str emoji = S("😀 🌍");
static const Str description = S("This caption wraps across two lines and ends with an ellipsis when its "
                                  "available space runs out.  العربية جميلة  •  中文 日本語");
struct Http { int unused; };
HttpError http_fetch(Http *http, const HttpRequest *req, HttpResponse *res)
{
    assert(http);
    atomic_fetch_add(&requests,1);
    if (str_starts(str(req->url),S("https://gfx.invalid/slow"))) {
        atomic_fetch_add(&slow_started,1);
        while (!atomic_load(&req->cancel->stop)) sleep_ns(1000000);
        atomic_fetch_add(&slow_cancelled,1);
        return HTTP_CANCELLED;
    }
    const Buf *b = &fixtures[str_ends(str(req->url),S(".jpg"))];
    assert(req->max_body >= b->n);
    buf_add(&res->body,b->p,b->n);
    res->status = 200;
    return HTTP_OK;
}
static void wake(PipeHost *host)
{
    (void)host;
    atomic_fetch_add(&wakes,1);
}
static void host_log(PipeHost *host, int level, const char *line)
{
    (void)host;
    fprintf(stderr,"GL %d %s\n",level,line);
}
static void counted_draw(GLenum mode, GLint first, GLsizei count)
{
    draws++;
    if (!skip_draw) glDrawArrays(mode,first,count);
}
static void counted_clear(GLbitfield mask)
{
    if (!skip_raster) glClear(mask);
    else { glEnable(GL_SCISSOR_TEST); glScissor(0,0,0,0); }
}
static void *gl_proc(PipeHost *host, const char *name)
{
    (void)host;
    if (!strcmp(name,"glDrawArrays")) return (void *)counted_draw;
    if (!strcmp(name,"glClear")) return (void *)counted_clear;
    return (void *)eglGetProcAddress(name);
}
typedef struct Offscreen { EGLDisplay dpy; EGLSurface surface; EGLContext context; } Offscreen;
static Offscreen offscreen(bool gles)
{
    Offscreen out;
    out.dpy = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA,EGL_DEFAULT_DISPLAY,NULL);
    assert(out.dpy != EGL_NO_DISPLAY && eglInitialize(out.dpy,NULL,NULL));
    assert(eglBindAPI(gles ? EGL_OPENGL_ES_API : EGL_OPENGL_API));
    const EGLint attr[] = {EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,
        gles ? EGL_OPENGL_ES2_BIT : EGL_OPENGL_BIT,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,
        EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
    EGLConfig cfg;
    EGLint n;
    assert(eglChooseConfig(out.dpy,attr,&cfg,1,&n) && n == 1);
    const EGLint surface[] = {EGL_WIDTH,WIDTH,EGL_HEIGHT,HEIGHT,EGL_NONE};
    const EGLint context[] = {EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
    out.surface = eglCreatePbufferSurface(out.dpy,cfg,surface);
    out.context = eglCreateContext(out.dpy,cfg,EGL_NO_CONTEXT,gles ? context : NULL);
    assert(out.surface != EGL_NO_SURFACE && out.context != EGL_NO_CONTEXT);
    assert(eglMakeCurrent(out.dpy,out.surface,out.surface,out.context));
    printf("GL %s / %s\n",glGetString(GL_VERSION),glGetString(GL_RENDERER));
    return out;
}
static void detach(Offscreen *s)
{
    assert(eglMakeCurrent(s->dpy,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT));
}
static void close_gl(Offscreen *s)
{
    detach(s);
    assert(eglDestroyContext(s->dpy,s->context) && eglDestroySurface(s->dpy,s->surface));
    assert(eglTerminate(s->dpy));
}
static void png_write(const char *path, int w, int h, const u8 *pixels)
{
    png_image info = {.version=PNG_IMAGE_VERSION,.width=(png_uint_32)w,.height=(png_uint_32)h,
                      .format=PNG_FORMAT_RGBA};
    assert(png_image_write_to_file(&info,path,0,pixels,4*w,NULL));
    png_image_free(&info);
}
static void make_images(void)
{
    enum { W=512,H=288 };
    u8 *p = NEW_N(u8,W*H*4);
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            u8 *q = p+(y*W+x)*4;
            float u = x*.5f, v = y*.5f;
            float ridge = 66+25*sinf(u*.029f)+14*sinf(u*.061f);
            float mountain = CLAMP((v-ridge)*2+.5f,0.f,1.f);
            float sun = CLAMP((15-hypotf(u-183,v-44))*2+.5f,0.f,1.f);
            const float sky[] = {27+v,71+v,150+v/2};
            const float rock[] = {31+(v-ridge)/2,39+v/2,88+v/2};
            const float light[] = {252,191,119};
            for (int i = 0; i < 3; i++) {
                float shade = sky[i]*(1-mountain)+rock[i]*mountain;
                q[i] = (u8)(shade*(1-sun)+light[i]*sun);
            }
            q[3] = 255;
        }
    }
    png_image info = {.version=PNG_IMAGE_VERSION,.width=W,.height=H,.format=PNG_FORMAT_RGBA};
    png_alloc_size_t length = 0;
    assert(png_image_write_to_memory(&info,NULL,&length,0,p,0,NULL));
    fixtures[0].p = xalloc(length);
    assert(png_image_write_to_memory(&info,fixtures[0].p,&length,0,p,0,NULL));
    fixtures[0].n = length;
    png_image_free(&info);
    struct jpeg_compress_struct j = {0};
    struct jpeg_error_mgr errors;
    j.err = jpeg_std_error(&errors);
    jpeg_create_compress(&j);
    unsigned char *encoded = NULL;
    unsigned long bytes = 0;
    jpeg_mem_dest(&j,&encoded,&bytes);
    j.image_width = W; j.image_height = H;
    j.input_components = 3; j.in_color_space = JCS_RGB;
    jpeg_set_defaults(&j);
    jpeg_set_quality(&j,88,TRUE);
    jpeg_start_compress(&j,TRUE);
    while (j.next_scanline < j.image_height) {
        u8 rgb[W*3];
        for (int x = 0; x < W; x++) memcpy(rgb+3*x,p+((size_t)j.next_scanline*W+x)*4,3);
        JSAMPROW row[] = {rgb};
        jpeg_write_scanlines(&j,row,1);
    }
    jpeg_finish_compress(&j);
    buf_add(&fixtures[1],encoded,bytes);
    free(encoded);
    jpeg_destroy_compress(&j);
    free(p);
}
static GLuint plane(GLenum format, const u8 *pixels)
{
    GLuint texture;
    glGenTextures(1,&texture);
    glBindTexture(GL_TEXTURE_2D,texture);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT,1);
    glTexImage2D(GL_TEXTURE_2D,0,format,4,1,0,format,GL_UNSIGNED_BYTE,pixels);
    return texture;
}
static PipeTexture pattern(unsigned kind)
{
    PipeTexture t = {.size=sizeof t,.kind=kind,.width=4,.height=1,.display_aspect=4,
        .uv={0,0,1,1},.yuv={1,0,1.402f,-.701f,1,-.344136f,-.714136f,.529136f,1,1.772f,0,-.886f}};
    const u8 y[] = {76,150,29,235}, u[] = {85,44,255,128}, v[] = {255,21,107,128};
    const u8 uv[] = {85,255,44,21,255,107,128,128};
    t.id[0] = plane(GL_LUMINANCE,y);
    t.id[1] = kind == PIPE_TEX_I420 ? plane(GL_LUMINANCE,u) : plane(GL_LUMINANCE_ALPHA,uv);
    if (kind == PIPE_TEX_I420) t.id[2] = plane(GL_LUMINANCE,v);
    return t;
}
static const u8 *pixel(int x, int y)
{
    return frame+((size_t)(HEIGHT-1-y)*WIDTH+x)*4;
}
static void rgb(int x, int y, int r, int g, int b, int tolerance)
{
    const u8 *p = pixel(x,y);
    if (abs(p[0]-r)>tolerance || abs(p[1]-g)>tolerance || abs(p[2]-b)>tolerance) {
        fprintf(stderr,"pixel %d,%d = %u,%u,%u expected %d,%d,%d (+/-%d)\n",
                x,y,p[0],p[1],p[2],r,g,b,tolerance);
        abort();
    }
}
static int ink(Rect r)
{
    int n = 0;
    for (int y = (int)r.y; y < r.y+r.h; y++)
        for (int x = (int)r.x; x < r.x+r.w; x++) {
            const u8 *p = pixel(x,y);
            if (p[0] > 105 || p[1] > 110 || p[2] > 135) n++;
        }
    return n;
}
static void read_frame(void)
{
    glReadPixels(0,0,WIDTH,HEIGHT,GL_RGBA,GL_UNSIGNED_BYTE,frame);
    assert(glGetError() == GL_NO_ERROR);
}
static void showcase(Gfx *g, Str png, Str jpeg, PipeTexture i420, PipeTexture nv12)
{
    Color white=0xeef3ffff, muted=0xa7b7d1ff;
    gfx_begin(g,WIDTH,HEIGHT,bg);
    gfx_text(g,FONT_BOLD,43,42,30,white,title);
    gfx_text(g,FONT_REGULAR,21,44,84,muted,mixed);
    gfx_shadow(g,(Rect){46,147,445,255},25,16,0x000000a0);
    gfx_gradient(g,(Rect){42,138,445,255},24,0x364c79ff,0x202e49ff);
    gfx_border(g,(Rect){42,138,445,255},24,1,0x6880adff);
    gfx_text(g,FONT_BOLD,27,64,158,white,S("Design primitives"));
    gfx_text_box(g,FONT_REGULAR,19,(Rect){64,199,390,58},muted,description,2,4,true);
    gfx_rect(g,(Rect){65,268,128,43},14,0x82e6c6ff);
    gfx_triangle(g,(float[]){79,282,79,297,92,289},0x16483dff);
    gfx_text(g,FONT_BOLD,17,101,278,0x163b37ff,S("Play now"));
    gfx_alpha(g,.65f);
    gfx_line(g,65,338,452,338,2,0xacc7ffff);
    gfx_alpha(g,1);
    gfx_clip(g,(Rect){65,352,368,25});
    gfx_clip(g,(Rect){91,349,346,26});
    gfx_rect(g,(Rect){65,357,368,13},6,0x9b8cff);
    gfx_unclip(g);
    gfx_unclip(g);
    gfx_shadow(g,(Rect){512,147,445,255},25,16,0x000000a0);
    assert(gfx_image(g,(Rect){512,138,445,255},24,png,true,0));
    gfx_border(g,(Rect){512,138,445,255},24,1,0x8c9fc1ff);
    gfx_rect(g,(Rect){532,330,145,43},13,0x142039e8);
    gfx_text(g,FONT_BOLD,18,546,341,white,S("PNG  /  cover"));
    gfx_text(g,FONT_BOLD,24,44,423,white,S("Video textures"));
    gfx_text(g,FONT_BOLD,24,710,423,white,S("System glyphs"));
    gfx_video(g,(Rect){44,467,596,45},11,&i420);
    gfx_video(g,(Rect){44,530,596,45},11,&nv12);
    gfx_text(g,FONT_REGULAR,15,44,449,muted,S("I420"));
    gfx_text(g,FONT_REGULAR,15,44,512,muted,S("NV12"));
    gfx_text(g,FONT_REGULAR,25,711,464,white,arabic);
    gfx_text(g,FONT_REGULAR,25,711,503,white,hebrew);
    gfx_text(g,FONT_REGULAR,25,711,542,white,cjk);
    gfx_text(g,FONT_REGULAR,32,711,580,white,emoji);
    gfx_image(g,(Rect){42,600,163,108},12,jpeg,false,0);
    gfx_text(g,FONT_BOLD,21,219,629,white,S("JPEG / contain"));
    gfx_text(g,FONT_REGULAR,17,219,657,muted,S("Asynchronous decode and upload"));
    gfx_end(g);
}
static void check_showcase(void)
{
    rgb(44,139,17,24,39,12);
    rgb(74,289,130,230,198,2);
    rgb(70,363,39,53,81,18);
    rgb(104,363,0,155,140,4);
    rgb(960,165,13,19,31,3);
    for (int y = 486; y <= 550; y += 64) {
        rgb(114,y,255,0,1,3);
        rgb(265,y,1,255,2,3);
        rgb(413,y,0,0,255,3);
        rgb(563,y,236,234,236,3);
    }
    int glyphs[] = {ink((Rect){711,464,230,28}),ink((Rect){711,503,230,28}),
                    ink((Rect){711,542,230,28}),ink((Rect){711,580,230,36})};
    printf("Script ink pixels Arabic/Hebrew/CJK/emoji %d/%d/%d/%d\n",
           glyphs[0],glyphs[1],glyphs[2],glyphs[3]);
    for (int i = 0; i < COUNT(glyphs); i++) assert(glyphs[i] > 100);
}
static void hdr_and_alpha(Gfx *g)
{
    const u8 gray[] = {128,128,128,255,128,128,128,255,128,128,128,255,128,128,128,255};
    PipeTexture tex = {.size=sizeof tex,.kind=PIPE_TEX_RGBA,.uv={0,0,1,1},.id={plane(GL_RGBA,gray)}};
    gfx_begin(g,WIDTH,HEIGHT,0x000000ff);
    gfx_video(g,(Rect){0,0,80,40},8,&tex);
    tex.transfer = 1;
    gfx_video(g,(Rect){80,0,80,40},8,&tex);
    tex.transfer = 2;
    gfx_video(g,(Rect){160,0,80,40},8,&tex);
    gfx_alpha(g,.5f);
    gfx_rect(g,(Rect){240,0,80,40},0,0xff0000ff);
    gfx_end(g);
    read_frame();
    rgb(40,20,128,128,128,1);
    rgb(120,20,183,183,183,5);
    rgb(200,20,156,156,156,5);
    rgb(280,20,128,0,0,1);
    rgb(80,0,0,0,0,1);
    glDeleteTextures(1,tex.id);
}
static void external(Gfx *g, Offscreen gl)
{
    if (!g->oes || !strstr(eglQueryString(gl.dpy,EGL_EXTENSIONS),"EGL_KHR_gl_texture_2D_image")) return;
    PFNEGLCREATEIMAGEKHRPROC create = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    PFNEGLDESTROYIMAGEKHRPROC destroy = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC target =
        (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    assert(create && destroy && target);
    const u8 pixels[] = {255,0,0,255,255,0,0,255,0,0,255,255,0,0,255,255};
    GLuint source = plane(GL_RGBA,pixels);
    EGLImageKHR image = create(gl.dpy,gl.context,EGL_GL_TEXTURE_2D_KHR,
                               (EGLClientBuffer)(uintptr_t)source,NULL);
    assert(image != EGL_NO_IMAGE_KHR);
    PipeTexture tex = {.size=sizeof tex,.kind=PIPE_TEX_EXTERNAL,.uv={0,0,1,1},
                       .transform={-1,0,0,0, 0,1,0,0, 0,0,1,0, 1,0,0,1}};
    glGenTextures(1,tex.id);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES,tex.id[0]);
    target(GL_TEXTURE_EXTERNAL_OES,image);
    gfx_begin(g,WIDTH,HEIGHT,0x000000ff);
    gfx_video(g,(Rect){0,0,120,40},8,&tex);
    gfx_end(g);
    read_frame();
    rgb(20,20,0,0,255,2);
    rgb(100,20,255,0,0,2);
    glDeleteTextures(1,tex.id);
    glDeleteTextures(1,&source);
    assert(destroy(gl.dpy,image));
}
static void atlas_eviction(Gfx *g)
{
    gfx_begin(g,WIDTH,HEIGHT,bg);
    Str alphabet = S("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789");
    for (int px = 47; px <= 119; px += 2)
        gfx_text(g,FONT_BOLD,px,0,800,0xffffffff,alphabet);
    gfx_end(g);
    unsigned evictions = 0;
    for (int i = 0; i < ATLAS_PAGES; i++)
        if (g->fonts->pages[i].generation) evictions += (unsigned)g->fonts->pages[i].generation-1;
    assert(evictions > 0);
    gfx_begin(g,WIDTH,HEIGHT,bg);
    gfx_text(g,FONT_BOLD,47,10,10,0xffffffff,S("Atlas eviction"));
    gfx_end(g);
    read_frame();
    assert(ink((Rect){0,0,350,65}) > 1000);
    printf("%u atlas page evictions\n",evictions);
}
static void cards(Gfx *g, const Str *urls)
{
    gfx_begin(g,WIDTH,HEIGHT,bg);
    for (int i = 0; i < 40; i++) {
        Rect r = {20+(i%8)*121,20+(i/8)*142,112,130};
        gfx_gradient(g,r,9,0x263855ff,0x1b2941ff);
        assert(gfx_image(g,(Rect){r.x+5,r.y+5,102,57},6,urls[i],true,0));
        gfx_text(g,FONT_BOLD,16,r.x+6,r.y+67,0xffffffff,S("Night drive"));
        gfx_text(g,FONT_REGULAR,13,r.x+6,r.y+86,0xc0cce0ff,S("Rainy streets"));
        gfx_text(g,FONT_REGULAR,12,r.x+6,r.y+105,0xa0b0c9ff,S("22 min  •  HD"));
    }
    gfx_end(g);
}
static int time_order(const void *av, const void *bv)
{
    u64 a = *(const u64 *)av, b = *(const u64 *)bv;
    return (a>b)-(a<b);
}
static void benchmark(Gfx *g, const Str *urls, bool driver)
{
    draws = 0;
    cards(g,urls);
    int calls = draws;
    skip_raster = true;
    skip_draw = !driver;
    u64 samples[BENCH_FRAMES];
    for (int i = 0; i < COUNT(samples); i++) {
        struct timespec start, finish;
        assert(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&start) == 0);
        cards(g,urls);
        assert(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&finish) == 0);
        samples[i] = (u64)((finish.tv_sec-start.tv_sec)*1000000000LL + finish.tv_nsec-start.tv_nsec);
    }
    skip_raster = skip_draw = false;
    qsort(samples,COUNT(samples),sizeof *samples,time_order);
    fprintf(stderr, "40 cards/images, 120 text runs, %d draws, %s: p50 %.3f ms, p95 %.3f ms (%d frames)\n",
           calls,driver ? "empty scissor" : "draws intercepted",samples[60]/1e6,samples[114]/1e6,COUNT(samples));
    assert(calls <= 121);   // per card: rounded shapes, its picture, its text with the cheap shader
}
static void wait_images(Gfx *g, const Str *urls, int n)
{
    for (int i = 0; i < 1000; i++) {
        if (gfx_images_ready(g,urls,n)) return;
        sleep_ns(3000000);
    }
    abort();
}
static void test_font_data(void)
{
    extern const u8 asset_inter_regular[];
    extern const u32 asset_inter_regular_len;
    FontFace face;
    FontSpan bytes = {asset_inter_regular,asset_inter_regular_len};
    assert(font_face(&face,bytes,0) && font_index(&face,'A') > 0);
    for (size_t i = 0; i < 500; i++) assert(!font_face(&face,(FontSpan){bytes.p,i},0));
    u8 *bad = NEW_N(u8,bytes.n);
    memcpy(bad,bytes.p,bytes.n);
    memset(bad+20,0xff,8);
    assert(!font_face(&face,(FontSpan){bad,bytes.n},0));
    free(bad);
    int w,h;
    u8 *p = gfx_decode(&fixtures[0],64,36,&w,&h,512);
    assert(p && w == 64 && h == 36);
    free(p);
    Buf malformed = {.p=fixtures[0].p,.n=20};
    assert(!gfx_decode(&malformed,64,36,&w,&h,512));
}
int main(int argc, char **argv)
{
    bool gles = argc < 2 || strcmp(argv[1],"desktop");
    Offscreen gl = offscreen(gles);
    make_images();
    test_font_data();
    frame = NEW_N(u8,(size_t)WIDTH*HEIGHT*4);
    char cache[80];
    snprintf(cache,sizeof cache,"./test-cache-%llu",(unsigned long long)now_ns());
    PipeHost host = {.size=sizeof host,.abi=PIPE_ABI,.gles=gles,.cache_dir=cache,
                     .wake=wake,.log=host_log,.gl_proc=gl_proc};
    Http http = {0};
    Gfx *g = gfx_new(&host);
    int status;
    do { status = gfx_prepare(g,0); assert(status >= 0); } while (!status);
    gfx_images_start(g,&http);
    char names[40][80];
    Str urls[40];
    for (int i = 0; i < COUNT(urls); i++) {
        snprintf(names[i],sizeof names[i],"https://gfx.invalid/%d.%s",i,i%2 ? "jpg" : "png");
        urls[i] = str(names[i]);
    }
    wait_images(g,urls,COUNT(urls));
    PipeTexture i420 = pattern(PIPE_TEX_I420), nv12 = pattern(PIPE_TEX_NV12);
    bool showcase_ready = false;
    for (int i = 0; i < FONT_WAIT; i++) {
        showcase(g,urls[0],urls[1],i420,nv12);
        read_frame();
        int orange = 0;
        for (int y = 579; y < 617; y++)
            for (int x = 710; x < 820; x++) {
                const u8 *p = pixel(x,y);
                if (p[0] > 160 && p[0] > p[2]*2) orange++;
            }
        unsigned header_color = 0;
        for (int y = 81; y < 111; y++)
            for (int x = 500; x < 720; x++) {   // how far left it is depends on the fonts of the system
                const u8 *p = pixel(x,y);
                if (p[0] > 160 && p[0] > p[2]*2) header_color++;
            }
        if (i > 5 && orange > 50 && header_color > 50 &&
            !gfx_animating(g) && ink((Rect){711,542,230,28})>100) { showcase_ready = true; break; }
        sleep_ns(5000000);
    }
    assert(showcase_ready);
    assert(gfx_text_width(g,FONT_REGULAR,24,S("é")) == gfx_text_width(g,FONT_REGULAR,24,S("e")));
    assert(gfx_text_box(g,FONT_REGULAR,20,(Rect){0,0,95,120},0xffffffff,description,2,4,false) == 44);
    if (gles) {
        u8 *top = NEW_N(u8,(size_t)WIDTH*HEIGHT*4);
        for (int y = 0; y < HEIGHT; y++)
            memcpy(top+(size_t)y*WIDTH*4,pixel(0,y),WIDTH*4);
        png_write("shot.png",WIDTH,HEIGHT,top);
        free(top);
    }
    check_showcase();
    hdr_and_alpha(g);
    external(g,gl);
    benchmark(g,urls,false);
    benchmark(g,urls,true);
    atlas_eviction(g);
    glDeleteTextures(3,i420.id);
    glDeleteTextures(2,nv12.id);
    assert(atomic_load(&requests) == 40);
    gfx_images_shutdown(g);
    for (int i = 0; i < 1000 && !gfx_images_stopped(g); i++) sleep_ns(1000000);
    assert(gfx_images_stopped(g));
    gfx_free(g);
    g = gfx_new(&host);
    assert(gfx_prepare(g,UINT64_MAX) == 1);
    gfx_images_start(g,&http);
    wait_images(g,urls,COUNT(urls));
    assert(atomic_load(&requests) == 40);
    const Str slow[] = {S("https://gfx.invalid/slow-a"),S("https://gfx.invalid/slow-b")};
    assert(!gfx_images_ready(g,slow,2));
    for (int i = 0; i < 1000 && atomic_load(&slow_started) != 2; i++) sleep_ns(1000000);
    assert(atomic_load(&slow_started) == 2);
    gfx_images_shutdown(g);
    for (int i = 0; i < 1000 && !gfx_images_stopped(g); i++) sleep_ns(1000000);
    assert(gfx_images_stopped(g) && atomic_load(&slow_cancelled) == 2);
    detach(&gl);
    gfx_free(g);
    close_gl(&gl);
    assert(dir_remove(cache));
    for (int i = 0; i < COUNT(fixtures); i++) buf_free(&fixtures[i]);
    free(frame);
    printf("40 disk hits, 2 cancelled requests, %u worker wakes\n",atomic_load(&wakes));
}
