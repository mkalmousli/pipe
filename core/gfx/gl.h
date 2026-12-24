// The GL 2.1 / ES 2 entry points used by gfx, resolved per context.
#ifndef GFX_GL_H
#define GFX_GL_H
#include <stddef.h>
#ifdef _WIN32
#define GL_CALL __stdcall
#else
#define GL_CALL
#endif
typedef unsigned GLenum, GLuint;
typedef int GLint, GLsizei;
typedef unsigned char GLboolean;
enum {
    GL_TEXTURE_2D=0x0de1, GL_TEXTURE_EXTERNAL=0x8d65, GL_TEXTURE0=0x84c0,
    GL_ARRAY_BUFFER=0x8892, GL_PIXEL_UNPACK_BUFFER=0x88ec, GL_STREAM_DRAW=0x88e0,
    GL_FLOAT=0x1406, GL_UNSIGNED_BYTE=0x1401, GL_TRIANGLES=4,
    GL_VERTEX_SHADER=0x8b31, GL_FRAGMENT_SHADER=0x8b30,
    GL_COMPILE_STATUS=0x8b81, GL_LINK_STATUS=0x8b82, GL_EXTENSIONS=0x1f03,
    GL_VERSION=0x1f02, GL_MAX_TEXTURE_SIZE=0x0d33, GL_MAX_VERTEX_ATTRIBS=0x8869,
    GL_RGBA=0x1908, GL_ALPHA=0x1906, GL_UNPACK_ALIGNMENT=0x0cf5,
    GL_UNPACK_ROW_LENGTH=0x0cf2, GL_UNPACK_SKIP_ROWS=0x0cf3, GL_UNPACK_SKIP_PIXELS=0x0cf4,
    GL_TEXTURE_MIN_FILTER=0x2801, GL_TEXTURE_MAG_FILTER=0x2800,
    GL_TEXTURE_WRAP_S=0x2802, GL_TEXTURE_WRAP_T=0x2803, GL_LINEAR=0x2601,
    GL_CLAMP_TO_EDGE=0x812f, GL_BLEND=0x0be2, GL_FUNC_ADD=0x8006, GL_ONE=1,
    GL_ONE_MINUS_SRC_ALPHA=0x0303, GL_SCISSOR_TEST=0x0c11, GL_DEPTH_TEST=0x0b71,
    GL_CULL_FACE=0x0b44, GL_STENCIL_TEST=0x0b90, GL_DITHER=0x0bd0,
    GL_SAMPLE_ALPHA_TO_COVERAGE=0x809e, GL_SAMPLE_COVERAGE=0x80a0,
    GL_COLOR_LOGIC_OP=0x0bf2, GL_COLOR_BUFFER_BIT=0x4000
};
#define GFX_GL_FUNCTIONS(X) \
    X(const unsigned char *, GetString, (GLenum)) \
    X(GLenum, GetError, (void)) \
    X(void, GetIntegerv, (GLenum, GLint *)) \
    X(GLuint, CreateShader, (GLenum)) \
    X(void, ShaderSource, (GLuint, GLsizei, const char *const *, const GLint *)) \
    X(void, CompileShader, (GLuint)) \
    X(void, GetShaderiv, (GLuint, GLenum, GLint *)) \
    X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei *, char *)) \
    X(void, DeleteShader, (GLuint)) \
    X(GLuint, CreateProgram, (void)) \
    X(void, AttachShader, (GLuint, GLuint)) \
    X(void, BindAttribLocation, (GLuint, GLuint, const char *)) \
    X(void, LinkProgram, (GLuint)) \
    X(void, GetProgramiv, (GLuint, GLenum, GLint *)) \
    X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei *, char *)) \
    X(void, DeleteProgram, (GLuint)) \
    X(void, UseProgram, (GLuint)) \
    X(GLint, GetUniformLocation, (GLuint, const char *)) \
    X(void, Uniform1i, (GLint, GLint)) \
    X(void, Uniform1f, (GLint, float)) \
    X(void, Uniform2f, (GLint, float, float)) \
    X(void, Uniform4fv, (GLint, GLsizei, const float *)) \
    X(void, UniformMatrix4fv, (GLint, GLsizei, GLboolean, const float *)) \
    X(void, GenBuffers, (GLsizei, GLuint *)) \
    X(void, DeleteBuffers, (GLsizei, const GLuint *)) \
    X(void, BindBuffer, (GLenum, GLuint)) \
    X(void, BufferData, (GLenum, ptrdiff_t, const void *, GLenum)) \
    X(void, EnableVertexAttribArray, (GLuint)) \
    X(void, DisableVertexAttribArray, (GLuint)) \
    X(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) \
    X(void, ActiveTexture, (GLenum)) \
    X(void, GenTextures, (GLsizei, GLuint *)) \
    X(void, DeleteTextures, (GLsizei, const GLuint *)) \
    X(void, BindTexture, (GLenum, GLuint)) \
    X(void, TexParameteri, (GLenum, GLenum, GLint)) \
    X(void, PixelStorei, (GLenum, GLint)) \
    X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    X(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
    X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) \
    X(void, Scissor, (GLint, GLint, GLsizei, GLsizei)) \
    X(void, Enable, (GLenum)) \
    X(void, Disable, (GLenum)) \
    X(void, BlendEquation, (GLenum)) \
    X(void, BlendFunc, (GLenum, GLenum)) \
    X(void, ColorMask, (GLboolean, GLboolean, GLboolean, GLboolean)) \
    X(void, ClearColor, (float, float, float, float)) \
    X(void, Clear, (GLenum)) \
    X(void, DrawArrays, (GLenum, GLint, GLsizei))

#define GL_MEMBER(ret, name, args) ret (GL_CALL *name) args;
typedef struct Gl { GFX_GL_FUNCTIONS(GL_MEMBER) } Gl;
#undef GL_MEMBER
#endif
