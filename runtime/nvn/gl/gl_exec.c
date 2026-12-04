// OpenGL executor of recorded NVN command lists (counterpart of vulkan/exec.c exec_list, for what Turrican records):
// state binds, render targets, viewport / scissor, clears, draws, uniform updates, fences. Everything runs in order on
// the game thread's context, so no fences or barriers are needed; vertex, index and uniform data are copied from guest
// memory at each draw (Turrican draws a handful of quads a frame).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../platform.h"
#include "../../rt.h"
#include "../maxwell/shader.h"
#include "gl.h"
#include "../renderer.h"

// ---- recorded state (as vulkan/exec.c st)
typedef struct {
    NvnTexture *color[8];
    int ncolor;
    NvnTexture *depth;
} RtState;
typedef struct { uint64_t addr, size; } Range;
static struct {
    RtState rt;
    NvnProgram *program;
    uint8_t blend[8][8];
    uint32_t channel_mask;
    uint8_t color_state[4], ds[8], ms[0x18], poly[4];
    float poly_offset[3];
    uint32_t attrib[16];
    int nattrib;
    uint32_t stream[16][2];
    int nstream;
    Range vbuf[16], ubuf[6][18];
    uint64_t tex[6][32];
    NvnDescPool *tpool, *spool;
    float viewport[16][4];
    int32_t scissor[16][4];
    float depth_range[16][2];
    float blend_color[4];
    bool prim_restart;
    uint32_t restart_index;
} st;

static void st_defaults(void) {
    memset(&st, 0, sizeof st);
    for (int i = 0; i < 16; i++) {
        st.viewport[i][2] = 1280; st.viewport[i][3] = 720;
        st.scissor[i][2] = 16384; st.scissor[i][3] = 16384;
        st.depth_range[i][1] = 1.0f;
    }
    st.channel_mask = 0xFFFFFFFF;
    st.ds[1] = 1; st.ds[2] = 2;
    st.poly[1] = 1; st.poly[2] = 2;
    for (int i = 0; i < 8; i++) { st.blend[i][1] = 2; st.blend[i][2] = 1; st.blend[i][3] = 2; st.blend[i][4] = 1; st.blend[i][5] = 1; st.blend[i][6] = 1; }
}

uint32_t nvn_window_origin(void);
uint32_t nvn_depth_mode(void);
extern const uint8_t *maxwell_const_data;

// ---- streaming buffers: data copied per draw into a ring (orphaned when it wraps)
typedef struct { GLuint buf; GLenum target; uint64_t size, at; } Ring;
static Ring vring = {0, GL_ARRAY_BUFFER, 8 << 20}, iring = {0, GL_ELEMENT_ARRAY_BUFFER, 4 << 20}, uring = {0, GL_UNIFORM_BUFFER, 8 << 20};
static GLint ubo_align = 256;
static GLuint vao, dummy_tex;

static uint64_t ring_put(Ring *r, const void *data, uint64_t n, uint64_t align) {
    uint64_t at = (r->at + align - 1) / align * align;
    glBindBuffer(r->target, r->buf);
    if (at + n > r->size) {
        if (n > r->size) { r->size = n * 2; }
        glBufferData(r->target, (GLsizeiptr)r->size, NULL, GL_STREAM_DRAW);
        at = 0;
    }
    glBufferSubData(r->target, (GLintptr)at, (GLsizeiptr)n, data);
    r->at = at + n;
    return at;
}

void gl_exec_init(void) {
    st_defaults();
    Ring *rings[3] = {&vring, &iring, &uring};
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    for (int i = 0; i < 3; i++) {
        glGenBuffers(1, &rings[i]->buf);
        glBindBuffer(rings[i]->target, rings[i]->buf);
        glBufferData(rings[i]->target, (GLsizeiptr)rings[i]->size, NULL, GL_STREAM_DRAW);
    }
    glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &ubo_align);
    if (ubo_align < 16) ubo_align = 16;
    static const uint8_t black[4] = {0, 0, 0, 0};
    glGenTextures(1, &dummy_tex);
    glBindTexture(GL_TEXTURE_2D, dummy_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, black);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
}

// ---- programs: the translator's Vulkan GLSL, cross-compiled (gl_shader.c), linked, resources bound by name
enum { MAX_RES = 48 };
typedef struct {
    GLuint prog;
    bool failed;
    ShaderInfo *si[2];
    int nubo, nsmp;
    struct { int stage, binding; GLuint point; GLint size; } ubo[MAX_RES];
    struct { int stage, tex; GLint unit; } smp[MAX_RES];
} GlProg;

typedef struct { uint64_t key; GlProg *p; } ProgSlot;
static ProgSlot prog_tab[1024];

static GLuint compile(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(s, sizeof log, NULL, log);
        LOG("[gl] %s shader compile failed: %s\n%s\n", type == GL_VERTEX_SHADER ? "vertex" : "fragment", log, src);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static int rt_kind(uint32_t f) {
    switch (f) {
    case 0x03: case 0x08: case 0x0B: case 0x0F: case 0x14: case 0x17: case 0x27: case 0x2C: case 0x2F: case 0x3E: return 2;
    case 0x04: case 0x09: case 0x0C: case 0x10: case 0x15: case 0x18: case 0x28: case 0x2D: case 0x30: return 1;
    default: return 0;
    }
}

// NVN vertex format -> GL: components, type, normalized, integer (0x01..0x30: 4 groups of 12 by component count)
typedef struct { int comps; GLenum type; bool norm, integer; } VFmt;
static VFmt vfmt(uint32_t f) {
    static const GLenum types[12] = {GL_UNSIGNED_BYTE, GL_BYTE, GL_UNSIGNED_BYTE, GL_BYTE, GL_HALF_FLOAT, GL_UNSIGNED_SHORT,
                                     GL_SHORT, GL_UNSIGNED_SHORT, GL_SHORT, GL_FLOAT, GL_UNSIGNED_INT, GL_INT};
    static const uint8_t kind[12] = {1, 1, 2, 2, 0, 1, 1, 2, 2, 0, 2, 2};  // 0 float, 1 normalized, 2 integer
    if (f >= 0x01 && f <= 0x30) {
        int i = (int)(f - 1) % 12, c = (int)(f - 1) / 12 + 1;
        return (VFmt){c, types[i], kind[i] == 1, kind[i] == 2};
    }
    if (f == 0x3D) return (VFmt){4, GL_UNSIGNED_INT_2_10_10_10_REV, true, false};
    if (f == 0x51) return (VFmt){1, GL_UNSIGNED_BYTE, false, true};
    return (VFmt){4, GL_FLOAT, false, false};
}
static int attr_kind(uint32_t f) {
    VFmt v = vfmt(f);
    if (!v.integer) return 0;
    return v.type == GL_BYTE || v.type == GL_SHORT || v.type == GL_INT ? 1 : 2;
}

static GlProg *build(NvnProgram *np, ShaderKey *vkey, ShaderKey *fkey) {
    GlProg *p = calloc(1, sizeof *p);
    uint64_t code[2];
    uint32_t cmax[2], csize[2];
    for (int i = 0; i < 2; i++) {
        code[i] = np->stages[i].code_addr;
        cmax[i] = np->stages[i].const_offset ? np->stages[i].const_offset : 0x10000;
        csize[i] = np->stages[i].const_size;
    }
    maxwell_const_data = (const uint8_t *)(uintptr_t)(code[0] + cmax[0]), maxwell_const_size = cmax[0] != 0x10000 ? csize[0] : 0;
    p->si[0] = maxwell_translate((const uint8_t *)(uintptr_t)code[0], cmax[0], STAGE_VERTEX, vkey);
    if (p->si[0]->msl) {
        fkey->vs_out_mask = p->si[0]->out_mask;
        maxwell_const_data = (const uint8_t *)(uintptr_t)(code[1] + cmax[1]), maxwell_const_size = cmax[1] != 0x10000 ? csize[1] : 0;
        p->si[1] = maxwell_translate((const uint8_t *)(uintptr_t)code[1], cmax[1], STAGE_FRAGMENT, fkey);
    }
    maxwell_const_data = NULL, maxwell_const_size = 0;
    if (!p->si[0]->msl || !p->si[1] || !p->si[1]->msl) {
        LOG("[gl] translate failed: %s\n", !p->si[0]->msl ? p->si[0]->error : p->si[1] ? p->si[1]->error : "");
        p->failed = true;
        return p;
    }
    GlRes res[2][MAX_RES];
    int nres[2] = {0, 0};
    char *src[2];
    for (int s = 0; s < 2; s++) src[s] = gl_cross_compile(p->si[s]->msl, s ? STAGE_FRAGMENT : STAGE_VERTEX, res[s], &nres[s], MAX_RES);
    GLuint vs = src[0] ? compile(GL_VERTEX_SHADER, src[0]) : 0, fs = src[1] ? compile(GL_FRAGMENT_SHADER, src[1]) : 0;
    if (getenv("LARECOMP_GL_DUMP")) LOG("[gl] program %llx/%llx:\n%s\n%s\n", (unsigned long long)code[0], (unsigned long long)code[1],
                                        src[0] ? src[0] : "(none)", src[1] ? src[1] : "(none)");
    free(src[0]);
    free(src[1]);
    if (!vs || !fs) { p->failed = true; return p; }
    p->prog = glCreateProgram();
    glAttachShader(p->prog, vs);
    glAttachShader(p->prog, fs);
    glLinkProgram(p->prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p->prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(p->prog, sizeof log, NULL, log);
        LOG("[gl] link failed: %s\n", log);
        p->failed = true;
        return p;
    }
    glUseProgram(p->prog);
    GLuint point = 0;
    GLint unit = 0;
    for (int s = 0; s < 2; s++) {
        for (int i = 0; i < nres[s]; i++) {
            if (res[s][i].kind == 0) {
                GLuint idx = glGetUniformBlockIndex(p->prog, res[s][i].name);
                if (idx == GL_INVALID_INDEX || p->nubo >= MAX_RES) continue;
                glUniformBlockBinding(p->prog, idx, point);
                GLint size = 0;
                glGetActiveUniformBlockiv(p->prog, idx, GL_UNIFORM_BLOCK_DATA_SIZE, &size);
                p->ubo[p->nubo].stage = s, p->ubo[p->nubo].binding = res[s][i].binding, p->ubo[p->nubo].point = point++;
                p->ubo[p->nubo++].size = size;
            } else {
                GLint loc = glGetUniformLocation(p->prog, res[s][i].name);
                if (loc < 0 || p->nsmp >= MAX_RES) continue;
                glUniform1i(loc, unit);
                p->smp[p->nsmp].stage = s, p->smp[p->nsmp].tex = res[s][i].binding - 32, p->smp[p->nsmp++].unit = unit++;
            }
        }
    }
    LOG("[gl] program %llx/%llx: %d uniform blocks, %d textures\n", (unsigned long long)code[0], (unsigned long long)code[1], p->nubo, p->nsmp);
    return p;
}

static GlProg *get_program(NvnProgram *np, ShaderKey *vkey, ShaderKey *fkey) {
    if (!(np->stage_mask & 1) || !(np->stage_mask & 2)) return NULL;
    uint64_t h = 0xcbf29ce484222325ull;
    for (int i = 0; i < 2; i++) { uint64_t a = np->stages[i].code_addr; for (int k = 0; k < 8; k++) { h ^= (a >> (k * 8)) & 0xFF; h *= 0x100000001B3ull; } }
    const uint8_t *vb = (const uint8_t *)vkey;
    for (size_t i = 0; i < sizeof *vkey; i++) { h ^= vb[i]; h *= 0x100000001B3ull; }
    for (int i = 0; i < 8; i++) { h ^= fkey->rt_kind[i]; h *= 0x100000001B3ull; }
    if (!h) h = 1;
    uint32_t slot = (uint32_t)(h ^ (h >> 31)) & 1023;
    for (int n = 0; prog_tab[slot].key && prog_tab[slot].key != h && n < 1024; n++) slot = (slot + 1) & 1023;
    if (prog_tab[slot].key == h) return prog_tab[slot].p;
    GlProg *p = build(np, vkey, fkey);
    prog_tab[slot].key = h;
    prog_tab[slot].p = p;
    return p;
}

// ---- render targets: one framebuffer object per set of attachments
typedef struct { GLuint color[8], depth; int ncolor; GLuint fbo; uint64_t used; } FboEnt;
static FboEnt fbos[32];
static uint64_t fbo_clock;
static int cur_w, cur_h;  // (the bound targets' size)

static void bind_targets(void) {
    FboEnt k = {0};
    k.ncolor = st.rt.ncolor;
    cur_w = cur_h = 0;
    for (int i = 0; i < st.rt.ncolor; i++) {
        NvnTexture *t = st.rt.color[i];
        if (!t) continue;
        GlTex *g = gl_tex(t);
        gl_tex_gpu_written(g);
        k.color[i] = gl_tex_name(g);
        if (!cur_w) cur_w = (int)t->width, cur_h = (int)t->height;
    }
    if (st.rt.depth) {
        GlTex *g = gl_tex(st.rt.depth);
        gl_tex_gpu_written(g);
        k.depth = gl_tex_name(g);
        if (!cur_w) cur_w = (int)st.rt.depth->width, cur_h = (int)st.rt.depth->height;
    }
    int lru = 0;
    for (int i = 0; i < 32; i++) {
        if (fbos[i].fbo && fbos[i].ncolor == k.ncolor && fbos[i].depth == k.depth && !memcmp(fbos[i].color, k.color, sizeof k.color)) {
            fbos[i].used = ++fbo_clock;
            glBindFramebuffer(GL_FRAMEBUFFER, fbos[i].fbo);
            return;
        }
        if (fbos[i].used < fbos[lru].used) lru = i;
    }
    FboEnt *e = &fbos[lru];
    if (e->fbo) glDeleteFramebuffers(1, &e->fbo);
    *e = k;
    e->used = ++fbo_clock;
    glGenFramebuffers(1, &e->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, e->fbo);
    GLenum bufs[8];
    for (int i = 0; i < 8; i++) {
        bufs[i] = i < k.ncolor && k.color[i] ? GL_COLOR_ATTACHMENT0 + i : GL_NONE;
        if (i < k.ncolor && k.color[i]) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, k.color[i], 0);
    }
    glDrawBuffers(k.ncolor > 0 ? k.ncolor : 1, bufs);
    if (k.depth) {
        bool stencil = renderer_format_has_stencil(st.rt.depth->format);
        glFramebufferTexture2D(GL_FRAMEBUFFER, stencil ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, k.depth, 0);
    }
    GLenum s = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (s != GL_FRAMEBUFFER_COMPLETE) LOG("[gl] framebuffer incomplete (%#x): %d colour targets, depth %u\n", s, k.ncolor, k.depth);
}

void gl_exec_targets_forget(void) {
    for (int i = 0; i < 32; i++) if (fbos[i].fbo) glDeleteFramebuffers(1, &fbos[i].fbo);
    memset(fbos, 0, sizeof fbos);
}

static void apply_scissor(void) {
    int32_t *s = st.scissor[0];
    glEnable(GL_SCISSOR_TEST);
    int x = s[0] < 0 ? 0 : s[0], y = s[1] < 0 ? 0 : s[1];
    int w = s[2] > 16384 ? 16384 : s[2], h = s[3] > 16384 ? 16384 : s[3];
    glScissor(x, y, w < 0 ? 0 : w, h < 0 ? 0 : h);
}

static void clear(int index, int kind, const void *color, uint32_t mask, bool depth, float dval, bool stencil, uint32_t sval) {
    bind_targets();
    apply_scissor();
    if (index >= 0) {
        glColorMaski((GLuint)index, (mask & 1) != 0, (mask & 2) != 0, (mask & 4) != 0, (mask & 8) != 0);
        if (kind == 1) glClearBufferiv(GL_COLOR, index, (const GLint *)color);
        else if (kind == 2) glClearBufferuiv(GL_COLOR, index, (const GLuint *)color);
        else glClearBufferfv(GL_COLOR, index, (const GLfloat *)color);
        glColorMaski((GLuint)index, 1, 1, 1, 1);
        return;
    }
    if (depth) glDepthMask(GL_TRUE);
    if (stencil) glStencilMask(0xFF);
    if (depth && stencil) glClearBufferfi(GL_DEPTH_STENCIL, 0, dval, (GLint)sval);
    else if (depth) glClearBufferfv(GL_DEPTH, 0, &dval);
    else if (stencil) { GLint s = (GLint)sval; glClearBufferiv(GL_STENCIL, 0, &s); }
}

static GLenum blend_factor(uint8_t f) {
    switch (f) {
    case 1: return GL_ZERO; case 2: return GL_ONE; case 3: return GL_SRC_COLOR; case 4: return GL_ONE_MINUS_SRC_COLOR;
    case 5: return GL_SRC_ALPHA; case 6: return GL_ONE_MINUS_SRC_ALPHA; case 7: return GL_DST_ALPHA;
    case 8: return GL_ONE_MINUS_DST_ALPHA; case 9: return GL_DST_COLOR; case 10: return GL_ONE_MINUS_DST_COLOR;
    case 11: return GL_SRC_ALPHA_SATURATE; case 0x10: return GL_SRC1_COLOR; case 0x11: return GL_ONE_MINUS_SRC1_COLOR;
    case 0x12: return GL_SRC1_ALPHA; case 0x13: return GL_ONE_MINUS_SRC1_ALPHA; case 0x61: return GL_CONSTANT_COLOR;
    case 0x62: return GL_ONE_MINUS_CONSTANT_COLOR; case 0x63: return GL_CONSTANT_ALPHA; case 0x64: return GL_ONE_MINUS_CONSTANT_ALPHA;
    default: return GL_ONE;
    }
}
static GLenum blend_eq(uint8_t e) {
    return e == 2 ? GL_FUNC_SUBTRACT : e == 3 ? GL_FUNC_REVERSE_SUBTRACT : e == 4 ? GL_MIN : e == 5 ? GL_MAX : GL_FUNC_ADD;
}
static GLenum compare_fn(uint8_t f) {
    switch (f) {
    case 1: return GL_NEVER; case 2: return GL_LESS; case 3: return GL_EQUAL; case 4: return GL_LEQUAL;
    case 5: return GL_GREATER; case 6: return GL_NOTEQUAL; case 7: return GL_GEQUAL; default: return GL_ALWAYS;
    }
}

static void apply_fixed(bool flip_y) {
    // blending: per target on / off; the factors of target 0 for all (GL 3.3 has no per-target factors)
    for (int i = 0; i < 8; i++) {
        if ((st.color_state[0] >> i) & 1) glEnablei(GL_BLEND, (GLuint)i);
        else glDisablei(GL_BLEND, (GLuint)i);
        uint32_t m = st.channel_mask >> (i * 4);
        glColorMaski((GLuint)i, (m & 1) != 0, (m & 2) != 0, (m & 4) != 0, (m & 8) != 0);
    }
    const uint8_t *b = st.blend[0];
    glBlendFuncSeparate(blend_factor(b[1]), blend_factor(b[2]), blend_factor(b[3]), blend_factor(b[4]));
    glBlendEquationSeparate(blend_eq(b[5]), blend_eq(b[6]));
    glBlendColor(st.blend_color[0], st.blend_color[1], st.blend_color[2], st.blend_color[3]);
    // depth (stencil: not used by the game; logged once)
    if (st.ds[0] && st.rt.depth) { glEnable(GL_DEPTH_TEST); glDepthFunc(compare_fn(st.ds[2])); }
    else glDisable(GL_DEPTH_TEST);
    glDepthMask(st.ds[0] && st.ds[1] && st.rt.depth ? GL_TRUE : GL_FALSE);
    glDisable(GL_STENCIL_TEST);
    if (st.ds[3]) { static int told; if (!told++) LOG("[gl] a draw with the stencil test: not done\n"); }
    // culling: Vulkan's front face is as seen on the image (first row on top); GL's is as seen with the first row at
    // the bottom - the opposite (vulkan/exec.c: front_ccw = (ccw != flip_y))
    uint8_t cull = st.poly[0];
    if (cull == 0) glDisable(GL_CULL_FACE);
    else { glEnable(GL_CULL_FACE); glCullFace(cull == 1 ? GL_FRONT : cull == 2 ? GL_BACK : GL_FRONT_AND_BACK); }
    bool vk_ccw = (st.poly[1] == 1) != flip_y;
    glFrontFace(vk_ccw ? GL_CW : GL_CCW);
    if ((st.poly[3] & 4) && (st.poly_offset[0] || st.poly_offset[1])) { glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(st.poly_offset[1], st.poly_offset[0]); }
    else glDisable(GL_POLYGON_OFFSET_FILL);
    // viewport (rows from the top: the shaders' y is flipped, gl_shader.c) and depth range
    float *v = st.viewport[0];
    glViewport((GLint)v[0], (GLint)v[1], (GLsizei)(v[2] > 0 ? v[2] : 1), (GLsizei)(v[3] > 0 ? v[3] : 1));
    glDepthRange(st.depth_range[0][0], st.depth_range[0][1]);
    apply_scissor();
}

// The constant buffer a program's block reads: hardware cbuf k (0 driver constants, 1 compiler constants, 3 + i the
// game's uniform buffer i), the scale table (18: all 1, no resolution scaling here) or the tint (19: none)
static void bind_ubo(GlProg *p, int i) {
    static uint8_t zeros[0x10000];
    static float ones[66 * 4];
    if (!ones[0]) for (int k = 0; k < 66 * 4; k++) ones[k] = 1.0f;
    int stage = p->ubo[i].stage, b = p->ubo[i].binding;
    uint64_t size = (uint64_t)p->ubo[i].size;
    if (!size) return;
    const uint8_t *src = zeros;
    uint64_t have = sizeof zeros;
    uint8_t *tmp = NULL;
    if (b == 18) src = (const uint8_t *)ones, have = sizeof ones;
    else if (b == 1) {
        NvnShaderStage *ss = &st.program->stages[stage];
        src = (const uint8_t *)(uintptr_t)(ss->code_addr + ss->const_offset);
        have = ss->const_size ? ss->const_size : 16;
    } else if (b >= 3 && b - 3 < 18) {
        Range r = st.ubuf[stage][b - 3];
        if (r.addr) src = (const uint8_t *)(uintptr_t)r.addr, have = r.size ? r.size : size;
    }
    if (have < size) {  // (the block is bigger than the data: zero the rest)
        tmp = calloc(1, size);
        memcpy(tmp, src, have);
        src = tmp;
    }
    if (size > sizeof zeros && src == zeros) size = sizeof zeros;
    uint64_t at = ring_put(&uring, src, size, (uint64_t)ubo_align);
    glBindBufferRange(GL_UNIFORM_BUFFER, p->ubo[i].point, uring.buf, (GLintptr)at, (GLsizeiptr)size);
    free(tmp);
}

static void bind_texture(GlProg *p, int i) {
    int stage = p->smp[i].stage, ti = p->smp[i].tex;
    ShaderTexture *stx = &p->si[stage]->tex[ti];
    int slot = ((int)stx->handle_offset - 0x20) / 8;
    uint64_t h = slot >= 0 && slot < 32 ? st.tex[stage][slot] : 0;
    uint32_t tic = h & 0xFFFFF, tsc = (uint32_t)(h >> 20) & 0xFFF;
    glActiveTexture(GL_TEXTURE0 + (GLenum)p->smp[i].unit);
    GLuint name = dummy_tex;
    GLenum target = GL_TEXTURE_2D;
    if (h && st.tpool && tic < (uint32_t)st.tpool->count) {
        NvnTexEntry *e = &((NvnTexEntry *)st.tpool->entries)[tic];
        if (e->tex) {
            GlTex *g = gl_tex(e->tex);
            name = gl_tex_name(g), target = gl_tex_target(g);
        }
    }
    glBindTexture(target, name);
    GLuint smp = 0;
    if (h && st.spool && tsc < (uint32_t)st.spool->count) smp = gl_sampler(&((NvnSamplerDesc *)st.spool->entries)[tsc]);
    glBindSampler((GLuint)p->smp[i].unit, smp);
}

static GLenum prim(uint32_t mode, bool *quads) {
    *quads = false;
    switch (mode) {
    case 0: return GL_POINTS; case 1: return GL_LINES; case 2: return GL_LINE_LOOP; case 3: return GL_LINE_STRIP;
    case 4: return GL_TRIANGLES; case 5: return GL_TRIANGLE_STRIP; case 6: return GL_TRIANGLE_FAN;
    case 7: *quads = true; return GL_TRIANGLES;
    case 9: return GL_TRIANGLE_FAN;  // (polygon)
    default: { static int told; if (!told++) LOG("[gl] draw mode %u: drawn as triangles\n", mode); return GL_TRIANGLES; }
    }
}

static void draw(CmdRec *r, bool indexed) {
    if (!st.program) return;
    ShaderKey vkey = {0}, fkey = {0};
    vkey.glsl = fkey.glsl = 1;
    vkey.flip_y = fkey.flip_y = nvn_window_origin() == 0;
    vkey.depth_minus_one = nvn_depth_mode() == 0;
    for (int i = 0; i < st.nattrib; i++) vkey.attr_kind[i] = (uint8_t)attr_kind(st.attrib[i] & 0xFF);
    for (int i = 0; i < st.rt.ncolor; i++) if (st.rt.color[i]) fkey.rt_kind[i] = (uint8_t)rt_kind(st.rt.color[i]->format);
    GlProg *p = get_program(st.program, &vkey, &fkey);
    if (!p || p->failed) return;
    bind_targets();
    glUseProgram(p->prog);
    apply_fixed(vkey.flip_y);
    for (int i = 0; i < p->nubo; i++) bind_ubo(p, i);
    for (int i = 0; i < p->nsmp; i++) bind_texture(p, i);

    // ---- indices (copied), the vertex range they reach
    uint32_t mode = (uint32_t)r->x[0], count = (uint32_t)r->x[2], first = 0, inst = 1, max_index = 0;
    int32_t base_vertex = 0;
    bool quads;
    GLenum gp = prim(mode, &quads);
    GLenum itype = GL_UNSIGNED_INT;
    uint64_t ioff = 0;
    uint32_t icount = count;
    uint32_t *qidx = NULL;
    if (!indexed) {
        first = (uint32_t)r->x[1];
        inst = (uint32_t)r->x[4] ? (uint32_t)r->x[4] : 1;
        max_index = first + count;
        if (quads) {
            icount = count / 4 * 6;
            qidx = malloc((size_t)icount * 4 + 4);
            for (uint32_t q = 0, o = 0; q < count / 4; q++, o += 6) {
                uint32_t v = first + q * 4;
                qidx[o] = v, qidx[o + 1] = v + 1, qidx[o + 2] = v + 2, qidx[o + 3] = v, qidx[o + 4] = v + 2, qidx[o + 5] = v + 3;
            }
        }
    } else {
        uint32_t it = (uint32_t)r->x[1];
        const void *src = (const void *)(uintptr_t)r->x[3];
        base_vertex = (int32_t)r->x[4];
        inst = (uint32_t)r->x[6] ? (uint32_t)r->x[6] : 1;
        uint32_t restart = st.prim_restart ? st.restart_index : 0xFFFFFFFFu;
        uint32_t isz = it == 0 ? 1 : it == 1 ? 2 : 4;
        qidx = malloc((size_t)(quads ? count / 4 * 6 : count) * 4 + 4);
        uint32_t *all = malloc((size_t)count * 4 + 4);
        for (uint32_t i = 0; i < count; i++) {
            uint32_t v = isz == 1 ? ((const uint8_t *)src)[i] : isz == 2 ? ((const uint16_t *)src)[i] : ((const uint32_t *)src)[i];
            bool rs = st.prim_restart && (isz == 1 ? v == (restart & 0xFF) : isz == 2 ? v == (restart & 0xFFFF) : v == restart);
            all[i] = rs ? 0xFFFFFFFFu : v;
            if (!rs && v > max_index) max_index = v;
        }
        if (quads) {
            icount = count / 4 * 6;
            for (uint32_t q = 0, o = 0; q < count / 4; q++, o += 6) {
                const uint32_t *v = all + q * 4;
                qidx[o] = v[0], qidx[o + 1] = v[1], qidx[o + 2] = v[2], qidx[o + 3] = v[0], qidx[o + 4] = v[2], qidx[o + 5] = v[3];
            }
            free(all);
        } else {
            free(qidx);
            qidx = all;
        }
        max_index += 1;
        if (base_vertex > 0) max_index += (uint32_t)base_vertex;
    }
    if (qidx) ioff = ring_put(&iring, qidx, (uint64_t)icount * 4, 4);
    free(qidx);
    if (st.prim_restart && indexed) { glEnable(GL_PRIMITIVE_RESTART); glPrimitiveRestartIndex(0xFFFFFFFFu); }
    else glDisable(GL_PRIMITIVE_RESTART);

    // ---- vertex streams: the range the draw reads, copied
    uint64_t stream_off[16];
    uint32_t done = 0;
    uint32_t base_inst = indexed ? (uint32_t)r->x[5] : (uint32_t)r->x[3];
    for (int i = 0; i < 16; i++) {
        if (!(p->si[0]->attr_mask & (1u << i))) { glDisableVertexAttribArray((GLuint)i); continue; }
        uint32_t a = i < st.nattrib ? st.attrib[i] : 0;
        uint32_t fmt = a & 0xFF, s = (a >> 8) & 0x1F, off = a >> 13;
        if (!fmt || s >= 16 || !st.vbuf[s].addr) {
            glDisableVertexAttribArray((GLuint)i);
            glVertexAttrib4f((GLuint)i, 0, 0, 0, 1);
            continue;
        }
        uint32_t stride = s < (uint32_t)st.nstream ? st.stream[s][0] : 0, div = s < (uint32_t)st.nstream ? st.stream[s][1] : 0;
        if (!(done & (1u << s))) {
            uint64_t need = !stride ? 256 : div ? ((uint64_t)base_inst + inst + div - 1) / div * stride + 256 : (uint64_t)max_index * stride + 256;
            if (st.vbuf[s].size && need > st.vbuf[s].size) need = st.vbuf[s].size;
            stream_off[s] = ring_put(&vring, (const void *)(uintptr_t)st.vbuf[s].addr, need, 256);
            done |= 1u << s;
        }
        glBindBuffer(GL_ARRAY_BUFFER, vring.buf);
        VFmt v = vfmt(fmt);
        glEnableVertexAttribArray((GLuint)i);
        const void *ptr = (const void *)(uintptr_t)(stream_off[s] + off);
        if (v.integer && vkey.attr_kind[i]) glVertexAttribIPointer((GLuint)i, v.comps, v.type, (GLsizei)stride, ptr);
        else glVertexAttribPointer((GLuint)i, v.comps, v.type, v.norm, (GLsizei)stride, ptr);
        glVertexAttribDivisor((GLuint)i, div);
    }
    if (base_inst) { static int told; if (!told++) LOG("[gl] a draw with a base instance: not done\n"); }

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, iring.buf);
    if (indexed || quads) glDrawElementsInstancedBaseVertex(gp, (GLsizei)icount, itype, (const void *)(uintptr_t)ioff, (GLsizei)inst, indexed ? base_vertex : 0);
    else glDrawArraysInstanced(gp, (GLint)first, (GLsizei)count, (GLsizei)inst);
}

static void exec_list(uint64_t handle, int depth) {
    uint64_t p = handle;
    for (int guard = 0; guard < 10000000; guard++) {
        CmdRec *r = (CmdRec *)(uintptr_t)p;
        void *x = r->extra;
        switch (r->op) {
        case CMD_END: return;
        case CMD_JUMP: p = r->x[0]; continue;
        case CMD_CALL: {
            const uint64_t *h = x;
            for (uint64_t i = 0; i < r->x[0] && depth < 8; i++) exec_list(h[i], depth + 1);
            break;
        }
        case CMD_BIND_PROGRAM: st.program = (NvnProgram *)(uintptr_t)r->x[0]; break;
        case CMD_BIND_BLEND: { uint8_t *b = x; memcpy(st.blend[b[0] & 7], b, 8); break; }
        case CMD_BIND_CHANNEL_MASK: memcpy(&st.channel_mask, x, 4); break;
        case CMD_BIND_COLOR: memcpy(st.color_state, x, 4); break;
        case CMD_BIND_DEPTH_STENCIL: memcpy(st.ds, x, 8); break;
        case CMD_BIND_MULTISAMPLE: memcpy(st.ms, x, 0x18); break;
        case CMD_BIND_POLYGON: memcpy(st.poly, x, 4); break;
        case CMD_BIND_VERTEX_ATTRIB:
            st.nattrib = (int)r->x[0] > 16 ? 16 : (int)r->x[0];
            memcpy(st.attrib, x, st.nattrib * 4);
            break;
        case CMD_BIND_VERTEX_STREAM:
            st.nstream = (int)r->x[0] > 16 ? 16 : (int)r->x[0];
            memcpy(st.stream, x, st.nstream * 8);
            break;
        case CMD_BIND_VERTEX_BUFFERS:
            for (uint64_t i = 0; i < r->x[1] && r->x[0] + i < 16; i++) memcpy(&st.vbuf[r->x[0] + i], (uint8_t *)x + i * 16, 16);
            break;
        case CMD_BIND_UNIFORM_BUFFERS:
            for (uint64_t i = 0; i < r->x[2] && r->x[1] + i < 18 && r->x[0] < 6; i++)
                memcpy(&st.ubuf[r->x[0]][r->x[1] + i], (uint8_t *)x + i * 16, 16);
            break;
        case CMD_BIND_TEXTURES:
            for (uint64_t i = 0; i < r->x[2] && r->x[1] + i < 32 && r->x[0] < 6; i++)
                memcpy(&st.tex[r->x[0]][r->x[1] + i], (uint8_t *)x + i * 8, 8);
            break;
        case CMD_SET_TEXTURE_POOL: st.tpool = (NvnDescPool *)(uintptr_t)r->x[0]; break;
        case CMD_SET_SAMPLER_POOL: st.spool = (NvnDescPool *)(uintptr_t)r->x[0]; break;
        case CMD_SET_RENDER_TARGETS: {
            const struct { uint64_t tex[8]; NvnTextureView views[8]; uint8_t has_view[8]; uint64_t depth;
                           NvnTextureView dview; uint8_t has_dview; } *rt = x;
            memset(&st.rt, 0, sizeof st.rt);
            st.rt.ncolor = (int)r->x[0] > 8 ? 8 : (int)r->x[0];
            for (int i = 0; i < st.rt.ncolor; i++) st.rt.color[i] = (NvnTexture *)(uintptr_t)rt->tex[i];
            st.rt.depth = (NvnTexture *)(uintptr_t)rt->depth;
            break;
        }
        case CMD_SET_VIEWPORTS:
            for (uint64_t i = 0; i < r->x[1] && r->x[0] + i < 16; i++) memcpy(st.viewport[r->x[0] + i], (uint8_t *)x + i * 16, 16);
            break;
        case CMD_SET_SCISSORS:
            for (uint64_t i = 0; i < r->x[1] && r->x[0] + i < 16; i++) memcpy(st.scissor[r->x[0] + i], (uint8_t *)x + i * 16, 16);
            break;
        case CMD_SET_DEPTH_RANGES:
            for (uint64_t i = 0; i < r->x[1] && r->x[0] + i < 16; i++) memcpy(st.depth_range[r->x[0] + i], (uint8_t *)x + i * 8, 8);
            break;
        case CMD_SET_BLEND_COLOR: memcpy(st.blend_color, x, 16); break;
        case CMD_SET_POLYGON_OFFSET: memcpy(st.poly_offset, r->f, sizeof st.poly_offset); break;
        case CMD_SET_PRIMITIVE_RESTART: st.prim_restart = r->x[0] != 0; st.restart_index = (uint32_t)r->x[1]; break;
        case CMD_CLEAR_COLOR: {
            int index = (int)r->x[0];
            if (index < st.rt.ncolor && st.rt.color[index]) clear(index, (int)r->x[5], x, (uint32_t)r->x[2], false, 0, false, 0);
            break;
        }
        case CMD_CLEAR_TEXTURE: {
            const struct { uint64_t tex; NvnTextureView view; uint8_t has_view; int32_t region[6]; float color[4]; } *ct = x;
            NvnTexture *t = (NvnTexture *)(uintptr_t)ct->tex;
            if (!t) break;
            RtState saved = st.rt;
            int32_t sc[4];
            memcpy(sc, st.scissor[0], sizeof sc);
            memset(&st.rt, 0, sizeof st.rt);
            st.rt.ncolor = 1;
            st.rt.color[0] = t;
            const int32_t *rg = ct->region;
            if (rg[3] > 0 && rg[4] > 0) { st.scissor[0][0] = rg[0]; st.scissor[0][1] = rg[1]; st.scissor[0][2] = rg[3]; st.scissor[0][3] = rg[4]; }
            else { st.scissor[0][0] = st.scissor[0][1] = 0; st.scissor[0][2] = st.scissor[0][3] = 16384; }
            clear(0, (int)r->x[6], ct->color, (uint32_t)r->x[4] ? (uint32_t)r->x[4] : 0xF, false, 0, false, 0);
            st.rt = saved;
            memcpy(st.scissor[0], sc, sizeof sc);
            break;
        }
        case CMD_CLEAR_DEPTH_STENCIL:
            if (st.rt.depth) {
                bool has_stencil = renderer_format_has_stencil(st.rt.depth->format);
                clear(-1, 0, NULL, 0, r->x[0] != 0, r->f[0], has_stencil && r->x[2] != 0, (uint32_t)r->x[1]);
            }
            break;
        case CMD_DRAW_ARRAYS: draw(r, false); break;
        case CMD_DRAW_ELEMENTS: draw(r, true); break;
        case CMD_UPDATE_UNIFORM_BUFFER: memcpy((void *)(uintptr_t)(r->x[0] + r->x[2]), x, r->x[3]); break;
        case CMD_FENCE_SYNC: {
            extern void nvn_sync_set_seq(uint64_t guest, uint64_t seq);
            if (r->x[1]) nvn_sync_set_seq(r->x[1], 0);
            break;
        }
        case CMD_REPORT_COUNTER: {
            uint64_t *out = (uint64_t *)(uintptr_t)r->x[1];
            if (out) { out[0] = 0; out[1] = (uint64_t)((unsigned __int128)plat_now_ns() * 384 / 625); }  // (Switch GPU ticks)
            break;
        }
        case CMD_COPY_BUFFER_TO_BUFFER: memmove((void *)(uintptr_t)r->x[1], (void *)(uintptr_t)r->x[0], r->x[2]); break;
        case CMD_BIND_STORAGE_BUFFERS: case CMD_BIND_IMAGES: case CMD_SET_STENCIL: case CMD_SET_COPY_STRIDES:
        case CMD_WAIT_SYNC: case CMD_BARRIER: case CMD_SIGNAL_EVENT: case CMD_WAIT_EVENT: case CMD_DISCARD_COLOR:
        case CMD_DISCARD_DEPTH_STENCIL: case CMD_SET_ALPHA_REF: case CMD_SET_DEPTH_BOUNDS: case CMD_SET_LINE_WIDTH:
        case CMD_SET_POINT_SIZE: case CMD_SET_SAMPLE_MASK: case CMD_SET_RENDER_ENABLE:
            break;
        default: {
            static uint8_t told[CMD_COUNT + 1];
            uint32_t op = r->op < CMD_COUNT ? r->op : CMD_COUNT;
            if (!told[op]++) LOG("[gl] command %u: not done with OpenGL\n", r->op);
            break;
        }
        }
        p += r->size;
    }
}

void glb_backend_execute(uint64_t handle) { exec_list(handle, 0); }

void gl_exec_reset(void) {
    st_defaults();
    gl_exec_targets_forget();
}
