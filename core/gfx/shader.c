#include "draw.h"

bool gfx_gl_load(Gfx *g)
{
    if (!g->host->gl_proc) return false;
#define GL_LOAD(ret, name, args) \
    g->gl.name = (ret (GL_CALL *) args)g->host->gl_proc(g->host, "gl" #name); \
    if (!g->gl.name) return false;
    GFX_GL_FUNCTIONS(GL_LOAD)
#undef GL_LOAD
    const char *version = (const char *)g->gl.GetString(GL_VERSION);
    if (!version) return false;
    const char *ext = (const char *)g->gl.GetString(GL_EXTENSIONS);
    g->oes = g->host->gles && ext && strstr(ext, "GL_OES_EGL_image_external") != NULL;
    g->unpack_buffer = !g->host->gles || strncmp(version, "OpenGL ES 3.", 12) == 0;
    g->gl.GetIntegerv(GL_MAX_TEXTURE_SIZE, &g->max_texture);
    g->gl.GetIntegerv(GL_MAX_VERTEX_ATTRIBS, &g->attributes);
    return g->max_texture >= 512 && g->attributes >= 7;
}

static const char vertex[] =
    "attribute positionp vec2 pos; attribute vec2 uv; attribute geom vec2 local;"
    "attribute geom vec4 shape; attribute vec4 top, bottom; attribute float mode;\n"
    "uniform positionp vec2 screen; varying vec2 vUV; varying geom vec2 p;"
    "varying geom vec4 s; varying vec4 a, b; varying float m;\n"
    "void main(){ gl_Position=vec4(pos*screen+vec2(-1.,1.),0.,1.);"
    "vUV=uv; p=local; s=shape; a=top; b=bottom; m=mode; }\n";

// Text, plain rectangles and square pictures: one look into a texture and no branch. Weak GPUs live from this.
// k.x: the texture's colour does not count, k.y: nor does its alpha.
static const char flat_vertex[] =
    "attribute positionp vec2 pos; attribute vec2 uv; attribute vec4 top; attribute float mode;\n"
    "uniform positionp vec2 screen; varying vec2 vUV; varying vec4 a; varying vec2 k;\n"
    "void main(){ gl_Position=vec4(pos*screen+vec2(-1.,1.),0.,1.);"
    "vUV=uv; a=top; k=vec2(mode<4.5?1.:0.,mode<.5?1.:0.); }\n";
static const char flat_fragment[] =
    "uniform sampler2D tex0; varying vec2 vUV; varying vec4 a; varying vec2 k;\n"
    "void main(){vec4 c=a*max(texture2D(tex0,vUV),k.xxxy); gl_FragColor=vec4(c.rgb*c.a,c.a);}\n";

#define SDF "geom float sd(){geom vec2 q=abs(p)-(s.xy-vec2(s.z));" \
            "geom vec2 e=max(q,0.); geom float d=max(e.x,e.y);" \
            "return d*length(e/max(d,1.))+min(max(q.x,q.y),0.)-s.z;}\n"
static const char fragment[] =
    "uniform sampler2D tex0; varying vec2 vUV; varying geom vec2 p; varying geom vec4 s; varying vec4 a,b; varying float m;\n"
    SDF
    "void main(){vec4 c=a; float k=1.;"
    "if(m>3.5){vec4 t=texture2D(tex0,vUV);"
    "if(m<4.5) k=t.a; else {c*=t; if(s.z>0.) k=clamp(.5-sd(),0.,1.);}}"
    "else if(m>.5){float d=sd(); k=clamp(.5-d,0.,1.);"
    "if(m<1.5) c=mix(a,b,clamp(.5+p.y/max(2.*s.y,1.),0.,1.));"
    "else if(m<2.5) k=max(0.,k-clamp(.5-d-s.w,0.,1.));"
    "else k=1.-smoothstep(-s.w,s.w,d);}"
    "c.a*=k; gl_FragColor=vec4(c.rgb*c.a,c.a);}\n";

static const char video_sample[] =
    "uniform sampler2D tex0,tex1,tex2; uniform int kind;"
    "uniform vec4 matrix[3];\n"
    "vec4 sampleVideo(vec2 uv){vec4 t=texture2D(tex0,uv);"
    "if(kind==1) return t;"
    // ES 2.0 NV12 uses LUMINANCE_ALPHA, so V is in alpha.
    "vec4 u=texture2D(tex1,uv);"
    "vec4 x=vec4(t.r,u.r,kind==2?texture2D(tex2,uv).r:u.a,1.);"
    "return vec4(dot(matrix[0],x),dot(matrix[1],x),dot(matrix[2],x),1.);}\n";
static const char external_sample[] =
    "uniform samplerExternalOES tex0; uniform mat4 transform;\n"
    "vec4 sampleVideo(vec2 uv){return texture2D(tex0,(transform*vec4(uv,0.,1.)).xy);}\n";

static const char video_fragment[] =
    "varying vec2 vUV; varying geom vec2 p; varying geom vec4 s; uniform int transfer; uniform float alpha;\n"
    SDF
    // PQ is evaluated as normalized luminance. Only the final scale uses nits.
    "vec3 tone(highp_video vec3 x){x=clamp(x,0.,1.); highp_video vec3 l;"
    "if(transfer==1){highp_video vec3 z=pow(x,vec3(1./78.84375));"
    "l=100.*pow(max(z-vec3(.8359375),0.)/max(vec3(18.8515625)-18.6875*z,.16),vec3(1./.1593017578));}"
    "else {highp_video vec3 hi=(exp((x-vec3(.55991073))/.17883277)+.28466892)/12.;"
    "l=10.*pow(mix(x*x/3.,hi,step(vec3(.5),x)),vec3(1.2));}"
    "vec3 rgb=mat3(1.6605,-.1246,-.0182,-.5876,1.1329,-.1006,-.0729,-.0083,1.1187)*l;"
    "float peak=max(max(rgb.r,rgb.g),max(rgb.b,0.));"
    "return pow(clamp(rgb/(1.+peak),0.,1.),vec3(1./2.2));}\n"
    "void main(){vec4 c=sampleVideo(vUV); if(transfer!=0)c.rgb=tone(c.rgb);"
    "c.a*=alpha*clamp(.5-sd(),0.,1.); gl_FragColor=vec4(c.rgb*c.a,c.a);}\n";

static void report(Gfx *g, GLuint id, bool program)
{
    char message[1024] = {0};
    if (!g->host->log) return;
    if (program) g->gl.GetProgramInfoLog(id, sizeof message, NULL, message);
    else g->gl.GetShaderInfoLog(id, sizeof message, NULL, message);
    g->host->log(g->host, L_ERROR, message);
}

static GLuint compile(Gfx *g, GLenum type, const char *extension, const char *first, const char *second)
{
    const char *precision = "#define positionp\n#define geom\n#define highp_video\n";
    if (g->host->gles)
        precision = "precision mediump float;\n#define positionp highp\n"
                     "#ifdef GL_FRAGMENT_PRECISION_HIGH\n#define geom highp\n#define highp_video highp\n"
                     "#else\n#define geom mediump\n#define highp_video mediump\n#endif\n";
    const char *source[] = {g->host->gles ? "#version 100\n" : "#version 120\n",
                            extension, precision, first, second};
    GLuint id = g->gl.CreateShader(type);
    if (!id) return 0;
    g->gl.ShaderSource(id, COUNT(source), source, NULL);
    g->gl.CompileShader(id);
    GLint ok = 0;
    g->gl.GetShaderiv(id, GL_COMPILE_STATUS, &ok);
    if (ok) return id;
    report(g, id, false);
    g->gl.DeleteShader(id);
    return 0;
}

bool gfx_program(Gfx *g, Program *p, ProgramKind kind)
{
    bool flat = kind == PROGRAM_FLAT, external = kind == PROGRAM_EXTERNAL, video = external || kind == PROGRAM_VIDEO;
    GLuint vs = compile(g, GL_VERTEX_SHADER, "", flat ? flat_vertex : vertex, "");
    GLuint fs = compile(g, GL_FRAGMENT_SHADER,
                         external ? "#extension GL_OES_EGL_image_external : require\n" : "",
                         video ? (external ? external_sample : video_sample) : flat ? flat_fragment : fragment,
                         video ? video_fragment : "");
    GLuint id = vs && fs ? g->gl.CreateProgram() : 0;
    GLint ok = 0;
    if (id) {
        const char *names[] = {"pos","uv","local","shape","top","bottom","mode"};
        g->gl.AttachShader(id, vs);
        g->gl.AttachShader(id, fs);
        for (int i = 0; i < COUNT(names); i++) g->gl.BindAttribLocation(id, i, names[i]);
        g->gl.LinkProgram(id);
        g->gl.GetProgramiv(id, GL_LINK_STATUS, &ok);
        if (!ok) {
            report(g, id, true);
            g->gl.DeleteProgram(id);
        }
    }
    if (vs) g->gl.DeleteShader(vs);
    if (fs) g->gl.DeleteShader(fs);
    if (!ok) return false;
    p->id = id;
    p->screen = g->gl.GetUniformLocation(id, "screen");
    p->kind = g->gl.GetUniformLocation(id, "kind");
    p->transfer = g->gl.GetUniformLocation(id, "transfer");
    p->matrix = g->gl.GetUniformLocation(id, "matrix[0]");
    p->transform = g->gl.GetUniformLocation(id, "transform");
    p->alpha = g->gl.GetUniformLocation(id, "alpha");
    const char *samples[] = {"tex0", "tex1", "tex2"};
    g->gl.UseProgram(id);
    for (int i = 0; i < COUNT(samples); i++) {
        p->sample[i] = g->gl.GetUniformLocation(id, samples[i]);
        if (p->sample[i] >= 0) g->gl.Uniform1i(p->sample[i], i);
    }
    g->current_program = 0;
    return true;
}
