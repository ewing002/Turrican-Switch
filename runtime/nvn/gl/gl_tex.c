// OpenGL textures for NVN textures: format table, images, uploads of texture memory the CPU wrote (the emulators'
// frames, the menus' art), samplers. As vulkan/textures.c, smaller: 2D (and 2D array) colour and depth textures.
// Two NVN textures over the same storage with the same shape share one GL texture (the menu is drawn into one and
// sampled through another: vulkan/textures.c share_find).
#include <stdlib.h>
#include <string.h>

#include "../../rt.h"
#include "../bc.h"
#include "../tegra.h"
#include "gl.h"

struct GlTex {
    GLuint tex;
    GLenum target, ifmt, fmt, type;
    uint32_t w, h, layers, levels, format;
    bool depth, alpha_one, expand_rgb, gpu, uploaded;
    bool dynamic;  // its contents changed after the first upload (the emulators' frames): hashed whole every frame
    int bc;  // bc.h kind decoded on the CPU (0: none)
    uint64_t data_hash, sample_hash, checked_frame, full_frame;
    uint64_t changed_frame;  // (diagnostics: when its contents last changed)
    NvnTexture *owner;  // (sharing: the first NVN texture; refs counts the NVN textures using this)
    int refs;
    struct GlTex *next;
};
static GlTex *live;
uint64_t gl_uploads;  // (texture uploads from guest memory: the fps line, gl_device.c)

typedef struct { GLenum ifmt, fmt, type; uint8_t alpha_one, expand_rgb, depth; int bc; } GlFmt;

static GlFmt fmt_of(uint32_t f) {
    switch (f) {
    case 0x01: return (GlFmt){GL_R8, GL_RED, GL_UNSIGNED_BYTE};
    case 0x05: return (GlFmt){GL_R16F, GL_RED, GL_HALF_FLOAT};
    case 0x06: return (GlFmt){GL_R16, GL_RED, GL_UNSIGNED_SHORT};
    case 0x0A: return (GlFmt){GL_R32F, GL_RED, GL_FLOAT};
    case 0x0D: return (GlFmt){GL_RG8, GL_RG, GL_UNSIGNED_BYTE};
    case 0x11: return (GlFmt){GL_RG16F, GL_RG, GL_HALF_FLOAT};
    case 0x12: return (GlFmt){GL_RG16, GL_RG, GL_UNSIGNED_SHORT};
    case 0x16: return (GlFmt){GL_RG32F, GL_RG, GL_FLOAT};
    case 0x19: return (GlFmt){GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, 1, 1};  // RGB8: expanded on upload
    case 0x25: return (GlFmt){GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE};
    case 0x29: return (GlFmt){GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT};
    case 0x2A: return (GlFmt){GL_RGBA16, GL_RGBA, GL_UNSIGNED_SHORT};
    case 0x2E: return (GlFmt){GL_RGBA32F, GL_RGBA, GL_FLOAT};
    case 0x31: return (GlFmt){GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, 0, 0, 1};
    case 0x32: return (GlFmt){GL_DEPTH_COMPONENT16, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, 0, 0, 1};
    case 0x33: case 0x34: return (GlFmt){GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT, 0, 0, 1};
    case 0x35: return (GlFmt){GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, 0, 0, 1};
    case 0x36: return (GlFmt){GL_DEPTH32F_STENCIL8, GL_DEPTH_STENCIL, GL_FLOAT_32_UNSIGNED_INT_24_8_REV, 0, 0, 1};
    case 0x37: return (GlFmt){GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, 1};
    case 0x38: return (GlFmt){GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE};
    case 0x39: return (GlFmt){GL_RGBA4, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4};
    case 0x3A: return (GlFmt){GL_RGB565, GL_RGB, GL_UNSIGNED_SHORT_5_6_5};
    case 0x3B: return (GlFmt){GL_RGB5_A1, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1};
    // NVN RGB565 (the emulators' frames): what Vulkan takes as B5G6R5 is GL's plain 5_6_5 with GL_RGB (5_6_5_REV gave
    // an orange sky instead of the blue one, as R5G6B5 did on Vulkan)
    case 0x3C: return (GlFmt){GL_RGB565, GL_RGB, GL_UNSIGNED_SHORT_5_6_5};
    case 0x3D: return (GlFmt){GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV};
    case 0x3F: return (GlFmt){GL_R11F_G11F_B10F, GL_RGB, GL_UNSIGNED_INT_10F_11F_11F_REV};
    case 0x41: case 0x42: return (GlFmt){GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, .bc = BC1_RGBA};
    case 0x43: return (GlFmt){GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, .bc = BC2};
    case 0x44: return (GlFmt){GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, .bc = BC3};
    case 0x45: case 0x46: return (GlFmt){GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, .bc = BC1_RGBA};
    case 0x47: return (GlFmt){GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, .bc = BC2};
    case 0x48: return (GlFmt){GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, .bc = BC3};
    case 0x4D: return (GlFmt){GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, .bc = BC7};
    case 0x4E: return (GlFmt){GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, .bc = BC7};
    case 0x6D: return (GlFmt){GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, 1};
    case 0x71: return (GlFmt){GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, 1};
    case 0x98: return (GlFmt){GL_RGBA8, GL_BGRA, GL_UNSIGNED_BYTE, 1};
    case 0x99: return (GlFmt){GL_RGBA8, GL_BGRA, GL_UNSIGNED_BYTE};
    case 0x9A: return (GlFmt){GL_SRGB8_ALPHA8, GL_BGRA, GL_UNSIGNED_BYTE, 1};
    case 0x9B: return (GlFmt){GL_SRGB8_ALPHA8, GL_BGRA, GL_UNSIGNED_BYTE};
    default: {
        static uint8_t told[256];
        if (f < 256 && !told[f]++) LOG("[gl] texture format %#x: not in the table, RGBA8\n", f);
        return (GlFmt){GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE};
    }
    }
}

static GlTex *share_find(const NvnTexture *t) {
    for (GlTex *g = live; g; g = g->next) {
        const NvnTexture *u = g->owner;
        if (u && u->addr == t->addr && u->format == t->format && u->width == t->width && u->height == t->height &&
            u->levels == t->levels && u->samples == t->samples && u->target == t->target && u->depth == t->depth)
            return g;
    }
    return NULL;
}

static GlTex *create(NvnTexture *t) {
    GlTex *g = calloc(1, sizeof *g);
    GlFmt f = fmt_of(t->format);
    g->ifmt = f.ifmt, g->fmt = f.fmt, g->type = f.type, g->alpha_one = f.alpha_one, g->expand_rgb = f.expand_rgb;
    g->depth = f.depth, g->bc = f.bc;
    g->format = t->format;
    g->w = t->width ? t->width : 1, g->h = t->height ? t->height : 1;
    g->levels = t->levels ? t->levels : 1;
    g->layers = t->target == 4 || t->target == 3 || t->target == 6 ? (t->depth ? t->depth : 1) : 1;
    g->target = g->layers > 1 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
    glGenTextures(1, &g->tex);
    glBindTexture(g->target, g->tex);
    GLenum ifmt = g->ifmt, fmt = g->fmt, type = g->type;
    for (uint32_t lv = 0; lv < g->levels; lv++) {
        uint32_t w = g->w >> lv ? g->w >> lv : 1, h = g->h >> lv ? g->h >> lv : 1;
        if (g->target == GL_TEXTURE_2D_ARRAY) glTexImage3D(g->target, (GLint)lv, (GLint)ifmt, (GLsizei)w, (GLsizei)h, (GLsizei)g->layers, 0, fmt, type, NULL);
        else glTexImage2D(g->target, (GLint)lv, (GLint)ifmt, (GLsizei)w, (GLsizei)h, 0, fmt, type, NULL);
    }
    glTexParameteri(g->target, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(g->target, GL_TEXTURE_MAX_LEVEL, (GLint)g->levels - 1);
    if (g->alpha_one) glTexParameteri(g->target, GL_TEXTURE_SWIZZLE_A, GL_ONE);
    g->owner = t;
    g->next = live;
    live = g;
    static int nlog;
    if (nlog++ < 64)
        LOG("[gl] texture %ux%u x%u levels %u nvn format %#x target %u%s\n", g->w, g->h, g->layers, g->levels, t->format, t->target,
            t->addr ? "" : " (no storage)");
    return g;
}

static uint64_t hash_full(const uint8_t *p, uint64_t n) {
    uint64_t h0 = 0x9E3779B97F4A7C15ull ^ n, h1 = 0xC2B2AE3D27D4EB4Full, i = 0;
    for (; i + 16 <= n; i += 16) {
        uint64_t v[2];
        memcpy(v, p + i, 16);
        h0 = (h0 ^ v[0]) * 0x100000001B3ull; h0 ^= h0 >> 29;
        h1 = (h1 ^ v[1]) * 0x100000001B3ull; h1 ^= h1 >> 29;
    }
    uint64_t h = h0 ^ (h1 * 0x9E3779B97F4A7C15ull);
    for (; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h ^ (h >> 31);
}
static uint64_t hash_sample(const uint8_t *p, uint64_t n) {
    uint64_t h = 1469598103934665603ull, step = n > 4096 ? n / 4096 : 1;
    for (uint64_t i = 0; i < n; i += step) { h ^= p[i]; h *= 1099511628211ull; }
    return h ^ n;
}

// Texture memory the CPU wrote, into the GL texture: checked once a frame (a sample of it; all of it every 2 s or when
// the sample changed), uploaded when its hash changed. A texture the GPU drew into is the GPU's from then on.
static void upload(NvnTexture *t, GlTex *g) {
    if (!t->addr || t->target == 10 || g->gpu || g->depth) return;
    uint64_t frame = gl_frame();
    if (g->uploaded && g->checked_frame == frame) return;
    g->checked_frame = frame;
    const FormatInfo *fi = t->layout.fmt;
    if (!fi || !fi->bpb) return;
    uint64_t total = nvn_texture_span(t);
    const uint8_t *mem = (const uint8_t *)(uintptr_t)t->addr;
    // A sample of a changing image missed small changes (a sprite moving on a still screen: the emulator's frame stayed
    // up until a jump scrolled it): a texture that changed once is hashed whole every frame (as vulkan/textures.c)
    static int sample_only = -1;  // (LARECOMP_GL_SAMPLE_ONLY=1, test: the old check, a sample unless 2 s passed)
    if (sample_only < 0) sample_only = getenv("LARECOMP_GL_SAMPLE_ONLY") != NULL;
    // (and anything up to 2 MB, every emulator frame among them: hashing that whole costs well under a millisecond)
    bool full = !g->uploaded || (!sample_only && (g->dynamic || total <= (2u << 20))) || frame - g->full_frame >= 120;
    if (!full && hash_sample(mem, total) == g->sample_hash) {
        static int miss_check = -1;  // (test: how often the sample missed a change the whole hash sees)
        if (miss_check < 0) miss_check = getenv("LARECOMP_GL_MISS_CHECK") != NULL;
        if (miss_check && hash_full(mem, total) != g->data_hash) {
            static int n;
            if (n++ < 40) LOG("[gl] frame %llu: the sample missed a change of a %ux%u texture\n", (unsigned long long)frame, g->w, g->h);
        }
        return;
    }
    uint64_t h = hash_full(mem, total);
    g->full_frame = frame;
    g->sample_hash = hash_sample(mem, total);
    if (g->uploaded && h == g->data_hash) return;
    // (diagnostics) a changing image (the emulator's) that stood still for a while: logged when it moves again - a
    // frozen picture while the game thread presents shows here
    if (g->dynamic && frame - g->changed_frame >= 15) {
        static int n;
        if (n++ < 100) LOG("[gl] %ux%u image (format %#x) stood still for %llu frames (frames %llu-%llu)\n", g->w, g->h, g->format,
                           (unsigned long long)(frame - g->changed_frame), (unsigned long long)g->changed_frame, (unsigned long long)frame);
    }
    g->changed_frame = frame;
    if (g->uploaded) g->dynamic = true;
    g->data_hash = h;
    gl_uploads++;
    {   // (diagnostics) LARECOMP_GL_UPLOAD_LOG=<from>:<to>: each upload in those frames, with the texture
        static long from = -2, to;
        if (from == -2) { from = -1; const char *e = getenv("LARECOMP_GL_UPLOAD_LOG"); if (e) sscanf(e, "%ld:%ld", &from, &to); }
        if (from >= 0 && (long)frame >= from && (long)frame < to)
            LOG("[gl] upload frame %llu: %ux%u format %#x addr %llx\n", (unsigned long long)frame, g->w, g->h, g->format,
                (unsigned long long)t->addr);
    }
    g->uploaded = true;
    bool linear = (t->flags & 0x10) != 0;
    uint64_t layer_size = tegra_layer_size(&t->layout);
    uint32_t levels = t->layout.levels < g->levels ? t->layout.levels : g->levels;
    if (!levels) levels = 1;
    glBindTexture(g->target, g->tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    for (uint32_t layer = 0; layer < g->layers; layer++) {
        for (uint32_t lv = 0; lv < levels; lv++) {
            LevelLayout l = tegra_level(&t->layout, lv);
            const uint8_t *src = mem + layer * layer_size + l.offset;
            uint32_t row = l.wb * fi->bpb;
            uint8_t *lin = malloc((uint64_t)row * l.hb + 16);
            if (linear) for (uint32_t y = 0; y < l.hb; y++) memcpy(lin + (uint64_t)y * row, src + (uint64_t)y * t->stride, row);
            else tegra_deswizzle(src, lin, l.wb, l.hb, 1, fi->bpb, l.block_height_log2, l.block_depth_log2);
            const void *px = lin;
            uint8_t *conv = NULL;
            if (g->bc) {
                conv = malloc((uint64_t)l.w * l.h * 4);
                bc_decode(g->bc, lin, l.w, l.h, conv);
                px = conv;
            } else if (g->expand_rgb && fi->bpb == 3) {
                uint64_t n = (uint64_t)l.wb * l.hb;
                conv = malloc(n * 4);
                for (uint64_t i = 0; i < n; i++) conv[i * 4] = lin[i * 3], conv[i * 4 + 1] = lin[i * 3 + 1], conv[i * 4 + 2] = lin[i * 3 + 2], conv[i * 4 + 3] = 255;
                px = conv;
            }
            uint32_t w = l.w < (g->w >> lv ? g->w >> lv : 1) ? l.w : (g->w >> lv ? g->w >> lv : 1);
            uint32_t hh = l.h < (g->h >> lv ? g->h >> lv : 1) ? l.h : (g->h >> lv ? g->h >> lv : 1);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, g->bc ? (GLint)l.w : (GLint)(l.wb * fi->bw));
            if (g->target == GL_TEXTURE_2D_ARRAY)
                glTexSubImage3D(g->target, (GLint)lv, 0, 0, (GLint)layer, (GLsizei)w, (GLsizei)hh, 1, g->fmt, g->type, px);
            else glTexSubImage2D(g->target, (GLint)lv, 0, 0, (GLsizei)w, (GLsizei)hh, g->fmt, g->type, px);
            free(conv);
            free(lin);
        }
    }
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
}

GlTex *gl_tex(NvnTexture *t) {
    GlTex *g = t->backend;
    if (!g) {
        g = t->addr ? share_find(t) : NULL;
        if (!g) g = create(t);
        g->refs++;
        t->backend = g;
    }
    upload(t, g);
    return g;
}

GLuint gl_tex_name(GlTex *g) { return g->tex; }
GLenum gl_tex_target(GlTex *g) { return g->target; }
void gl_tex_gpu_written(GlTex *g) { g->gpu = true; }

void gl_tex_destroyed(NvnTexture *t) {
    GlTex *g = t->backend;
    t->backend = NULL;
    if (!g || --g->refs > 0) {
        if (g && g->owner == t) {  // another NVN texture keeps it: that one is its owner now
            g->owner = NULL;
        }
        return;
    }
    for (GlTex **p = &live; *p; p = &(*p)->next)
        if (*p == g) { *p = g->next; break; }
    gl_exec_targets_forget();
    glDeleteTextures(1, &g->tex);
    free(g);
}

void gl_tex_reset(void) {
    // (in-place reboot: the NVN textures are gone with the game; their GL textures go too)
    while (live) {
        GlTex *g = live;
        live = g->next;
        glDeleteTextures(1, &g->tex);
        free(g);
    }
}

GLuint gl_sampler(const NvnSamplerDesc *dc) {
    NvnSamplerDesc *d = (NvnSamplerDesc *)dc;
    if (d->backend) return (GLuint)(uintptr_t)d->backend;
    GLuint s;
    glGenSamplers(1, &s);
    uint32_t mf = d->min_filter;
    bool min_lin = mf == 1 || mf == 3 || mf == 5;
    GLenum minf = mf <= 1 ? (min_lin ? GL_LINEAR : GL_NEAREST)
                : mf == 4 || mf == 5 ? (min_lin ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_LINEAR)
                                     : (min_lin ? GL_LINEAR_MIPMAP_NEAREST : GL_NEAREST_MIPMAP_NEAREST);
    glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, (GLint)minf);
    glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, d->mag_filter == 1 ? GL_LINEAR : GL_NEAREST);
    static const GLenum wraps[3] = {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R};
    for (int i = 0; i < 3; i++) {
        GLenum m;
        switch (d->wrap[i]) {
        case 0: case 7: m = GL_CLAMP_TO_EDGE; break;
        case 1: m = GL_REPEAT; break;
        case 2: case 3: m = GL_MIRRORED_REPEAT; break;  // (mirror-clamp: GL 4.4; mirrored repeat is close)
        case 4: case 5: m = GL_CLAMP_TO_BORDER; break;
        case 6: m = GL_MIRRORED_REPEAT; break;
        default: m = GL_REPEAT;
        }
        glSamplerParameteri(s, wraps[i], (GLint)m);
    }
    glSamplerParameterfv(s, GL_TEXTURE_BORDER_COLOR, d->border);
    glSamplerParameterf(s, GL_TEXTURE_MIN_LOD, d->lod_min);
    glSamplerParameterf(s, GL_TEXTURE_MAX_LOD, mf <= 1 ? d->lod_min + 0.25f : (d->lod_max > 1000 ? 1000 : d->lod_max));
    glSamplerParameterf(s, GL_TEXTURE_LOD_BIAS, d->lod_bias);
    if (d->compare_mode) {
        static const GLenum fn[8] = {GL_ALWAYS, GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL};
        glSamplerParameteri(s, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        glSamplerParameteri(s, GL_TEXTURE_COMPARE_FUNC, (GLint)fn[d->compare_func & 7]);
    }
    d->backend = (void *)(uintptr_t)s;
    return s;
}
