// OpenGL 3.3 core backend (runtime/nvn/gl): only what Turrican Flashback's renderer needs - 2D quads, the emulators'
// frames, Dear ImGui's menus. Entry points glb_* (runtime/nvn/backend_switch.c picks them or Vulkan's).
#pragma once
#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

#define GL_GLEXT_PROTOTYPES 0
#include <GL/glcorearb.h>

#include "../nvn.h"

// Every GL function the backend calls, loaded once a context exists (gl_device.c gl_load): glFoo is a pointer.
#define GL_FUNCS(X)                                                                                                    \
    X(PFNGLGETSTRINGPROC, glGetString) X(PFNGLGETSTRINGIPROC, glGetStringi) X(PFNGLGETINTEGERVPROC, glGetIntegerv)     \
    X(PFNGLGETERRORPROC, glGetError) X(PFNGLENABLEPROC, glEnable) X(PFNGLDISABLEPROC, glDisable)                       \
    X(PFNGLVIEWPORTPROC, glViewport) X(PFNGLSCISSORPROC, glScissor) X(PFNGLCLEARPROC, glClear)                         \
    X(PFNGLCLEARCOLORPROC, glClearColor) X(PFNGLFINISHPROC, glFinish) X(PFNGLFLUSHPROC, glFlush)                       \
    X(PFNGLGENTEXTURESPROC, glGenTextures) X(PFNGLDELETETEXTURESPROC, glDeleteTextures)                                \
    X(PFNGLBINDTEXTUREPROC, glBindTexture) X(PFNGLTEXIMAGE2DPROC, glTexImage2D) X(PFNGLTEXIMAGE3DPROC, glTexImage3D)   \
    X(PFNGLTEXSUBIMAGE2DPROC, glTexSubImage2D) X(PFNGLTEXSUBIMAGE3DPROC, glTexSubImage3D)                              \
    X(PFNGLTEXPARAMETERIPROC, glTexParameteri) X(PFNGLTEXPARAMETERIVPROC, glTexParameteriv)                            \
    X(PFNGLPIXELSTOREIPROC, glPixelStorei) X(PFNGLREADPIXELSPROC, glReadPixels) X(PFNGLACTIVETEXTUREPROC, glActiveTexture) \
    X(PFNGLDRAWARRAYSINSTANCEDPROC, glDrawArraysInstanced)                                                             \
    X(PFNGLDRAWELEMENTSINSTANCEDBASEVERTEXPROC, glDrawElementsInstancedBaseVertex) X(PFNGLDRAWARRAYSPROC, glDrawArrays) \
    X(PFNGLPRIMITIVERESTARTINDEXPROC, glPrimitiveRestartIndex) X(PFNGLCOLORMASKIPROC, glColorMaski)                    \
    X(PFNGLCOLORMASKPROC, glColorMask) X(PFNGLDEPTHMASKPROC, glDepthMask) X(PFNGLDEPTHFUNCPROC, glDepthFunc)           \
    X(PFNGLDEPTHRANGEPROC, glDepthRange) X(PFNGLCULLFACEPROC, glCullFace) X(PFNGLFRONTFACEPROC, glFrontFace)           \
    X(PFNGLPOLYGONOFFSETPROC, glPolygonOffset) X(PFNGLPOLYGONMODEPROC, glPolygonMode)                                  \
    X(PFNGLBLENDFUNCSEPARATEPROC, glBlendFuncSeparate) X(PFNGLBLENDEQUATIONSEPARATEPROC, glBlendEquationSeparate)      \
    X(PFNGLBLENDCOLORPROC, glBlendColor) X(PFNGLENABLEIPROC, glEnablei) X(PFNGLDISABLEIPROC, glDisablei)               \
    X(PFNGLSTENCILFUNCSEPARATEPROC, glStencilFuncSeparate) X(PFNGLSTENCILOPSEPARATEPROC, glStencilOpSeparate)          \
    X(PFNGLSTENCILMASKSEPARATEPROC, glStencilMaskSeparate) X(PFNGLSTENCILMASKPROC, glStencilMask)                                                             \
    X(PFNGLGENBUFFERSPROC, glGenBuffers) X(PFNGLDELETEBUFFERSPROC, glDeleteBuffers) X(PFNGLBINDBUFFERPROC, glBindBuffer) \
    X(PFNGLBUFFERDATAPROC, glBufferData) X(PFNGLBUFFERSUBDATAPROC, glBufferSubData)                                    \
    X(PFNGLBINDBUFFERRANGEPROC, glBindBufferRange) X(PFNGLMAPBUFFERRANGEPROC, glMapBufferRange)                        \
    X(PFNGLUNMAPBUFFERPROC, glUnmapBuffer)                                                                             \
    X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays) X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray)                      \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray)                                                     \
    X(PFNGLDISABLEVERTEXATTRIBARRAYPROC, glDisableVertexAttribArray)                                                   \
    X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer) X(PFNGLVERTEXATTRIBIPOINTERPROC, glVertexAttribIPointer)    \
    X(PFNGLVERTEXATTRIBDIVISORPROC, glVertexAttribDivisor) X(PFNGLVERTEXATTRIB4FPROC, glVertexAttrib4f)                \
    X(PFNGLVERTEXATTRIBI4IPROC, glVertexAttribI4i) X(PFNGLVERTEXATTRIBI4UIPROC, glVertexAttribI4ui)                    \
    X(PFNGLCREATESHADERPROC, glCreateShader) X(PFNGLSHADERSOURCEPROC, glShaderSource)                                  \
    X(PFNGLCOMPILESHADERPROC, glCompileShader) X(PFNGLGETSHADERIVPROC, glGetShaderiv)                                  \
    X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog) X(PFNGLDELETESHADERPROC, glDeleteShader)                          \
    X(PFNGLCREATEPROGRAMPROC, glCreateProgram) X(PFNGLATTACHSHADERPROC, glAttachShader)                                \
    X(PFNGLLINKPROGRAMPROC, glLinkProgram) X(PFNGLGETPROGRAMIVPROC, glGetProgramiv)                                    \
    X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog) X(PFNGLUSEPROGRAMPROC, glUseProgram)                            \
    X(PFNGLDELETEPROGRAMPROC, glDeleteProgram) X(PFNGLGETUNIFORMBLOCKINDEXPROC, glGetUniformBlockIndex)                \
    X(PFNGLUNIFORMBLOCKBINDINGPROC, glUniformBlockBinding) X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation)        \
    X(PFNGLUNIFORM1IPROC, glUniform1i) X(PFNGLUNIFORM4FVPROC, glUniform4fv)                                            \
    X(PFNGLBINDATTRIBLOCATIONPROC, glBindAttribLocation) X(PFNGLBINDFRAGDATALOCATIONPROC, glBindFragDataLocation)      \
    X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers) X(PFNGLDELETEFRAMEBUFFERSPROC, glDeleteFramebuffers)                \
    X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer) X(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D)            \
    X(PFNGLFRAMEBUFFERTEXTURELAYERPROC, glFramebufferTextureLayer)                                                     \
    X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus) X(PFNGLDRAWBUFFERSPROC, glDrawBuffers)                \
    X(PFNGLREADBUFFERPROC, glReadBuffer) X(PFNGLBLITFRAMEBUFFERPROC, glBlitFramebuffer)                                \
    X(PFNGLCLEARBUFFERFVPROC, glClearBufferfv) X(PFNGLCLEARBUFFERIVPROC, glClearBufferiv)                              \
    X(PFNGLCLEARBUFFERUIVPROC, glClearBufferuiv) X(PFNGLCLEARBUFFERFIPROC, glClearBufferfi)                            \
    X(PFNGLGENSAMPLERSPROC, glGenSamplers) X(PFNGLBINDSAMPLERPROC, glBindSampler)                                      \
    X(PFNGLSAMPLERPARAMETERIPROC, glSamplerParameteri) X(PFNGLSAMPLERPARAMETERFPROC, glSamplerParameterf)              \
    X(PFNGLSAMPLERPARAMETERFVPROC, glSamplerParameterfv) X(PFNGLGENERATEMIPMAPPROC, glGenerateMipmap)                  \
     X(PFNGLGETACTIVEUNIFORMBLOCKIVPROC, glGetActiveUniformBlockiv)

#define GL_DECL(type, name) extern type name##_p;
GL_FUNCS(GL_DECL)
#undef GL_DECL
#include "gl_alias.h"

extern SDL_Window *gl_window;
extern int gl_glsl_version;  // the GLSL version the shaders are written for (330 .. 430)

// gl_exec.c
void gl_exec_init(void);
void gl_exec_reset(void);
void gl_exec_targets_forget(void);  // (a texture went: framebuffers naming it too)
uint64_t gl_frame(void);  // the presented frame count

// gl_tex.c: the GL texture of an NVN texture, its contents up to date (CPU-written texture memory uploaded)
typedef struct GlTex GlTex;
GlTex *gl_tex(NvnTexture *t);
GLuint gl_tex_name(GlTex *g);
void gl_tex_gpu_written(GlTex *g);  // rendered into: its guest memory no longer describes it
GLenum gl_tex_target(GlTex *g);
void gl_tex_destroyed(NvnTexture *t);
void gl_tex_reset(void);
GLuint gl_sampler(const NvnSamplerDesc *d);

// gl_shader.c: Vulkan GLSL (the Maxwell translator's) -> SPIR-V (shaderc) -> GLSL for this context (SPIRV-Cross). The
// names of the stage's resources get the stage's prefix ("v_" / "f_"); out: the source, binding of each resource.
typedef struct {
    char name[40];
    int kind;     // 0 uniform block, 1 sampler
    int binding;  // the Vulkan binding (the translator's: cbuf k, 18 RScale, 19 Tint, 32 + i texture i)
} GlRes;
char *gl_cross_compile(const char *vk_glsl, int stage, GlRes *res, int *nres, int max_res);
