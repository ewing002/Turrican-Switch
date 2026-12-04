// OpenGL backend: the window (UI thread), the context (made on the game thread, which does all the drawing: the render
// thread stays off), presentation, and the renderer queries the rest of the runtime makes. Counterpart of
// vulkan/device.c for the subset Turrican needs: no overlay menu (Dear ImGui settings), no frame interpolation, no
// resolution scaling - the game's own 1920x1080 targets, fitted into the window.
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../paths.h"
#include "../../platform.h"
#include "../../ui/menu.h"
#include "../../rt.h"
#include "../../settings.h"
#include "../hud_stats.h"
#include "../rqueue.h"
#include "../shader_prep.h"
#include "gl.h"
#include "../renderer.h"

#define GL_DEF(type, name) type name##_p;
GL_FUNCS(GL_DEF)
#undef GL_DEF

SDL_Window *gl_window;
int gl_glsl_version = 330;
static SDL_GLContext ctx;
static atomic_bool ui_ready;
static uint64_t frames;
void rt_fullscreen_mode(SDL_Window *w);  // (backend_switch.c)
extern bool g_present_paces;  // (vulkan/device.c: the display paces the game; objects.c present_pace)

static void gl_attrs(void) {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
}

// (backend_switch.c, before the window: whether this PC makes a 3.3 core context at all)
bool glb_context_possible(void) {
    if (!SDL_Init(SDL_INIT_VIDEO)) return false;
    gl_attrs();
    SDL_Window *w = SDL_CreateWindow("probe", 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!w) return false;
    SDL_GLContext c = SDL_GL_CreateContext(w);
    bool ok = c != NULL;
    if (c) {
        const GLubyte *(*get)(GLenum) = (const GLubyte *(*)(GLenum))SDL_GL_GetProcAddress("glGetString");
        if (get) LOG("[gl] probe: %s, OpenGL %s\n", (const char *)get(GL_RENDERER), (const char *)get(GL_VERSION));
        SDL_GL_DestroyContext(c);
    } else {
        LOG("[gl] probe: no OpenGL 3.3 core context (%s)\n", SDL_GetError());
    }
    SDL_DestroyWindow(w);
    return ok;
}

static void pacing_check(void);

static void quit_handler(void) {
    fflush(stdout);
    fflush(stderr);
#if defined(_WIN32) || defined(__linux__)
    plat_terminate();
#endif
}

static void window_init(void) {
    atexit(quit_handler);
    settings_load();
    input_apply_background();
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) FATAL("SDL_Init: %s\n", SDL_GetError());
    input_load_user_mappings();
    int win_w = 1280, win_h = 720;
    if (getenv("LARECOMP_WINDOW")) sscanf(getenv("LARECOMP_WINDOW"), "%dx%d", &win_w, &win_h);
    else rt_window_size(&win_w, &win_h);
    SDL_WindowFlags wflags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (getenv("LARECOMP_HIDDEN")) wflags |= SDL_WINDOW_HIDDEN;
    const char *v = getenv("LARECOMP_NO_USER_INPUT");
    bool scripted = v ? atoi(v) != 0 : (getenv("LARECOMP_INPUT") || getenv("LARECOMP_HOST_INPUT"));
    if (scripted) SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
    gl_attrs();
    gl_window = SDL_CreateWindow(rt_window_title(), win_w, win_h, wflags);
    if (!gl_window) FATAL("SDL_CreateWindow (OpenGL): %s\n", SDL_GetError());
    rt_window_icon(gl_window);
    rt_window_remember(gl_window);
    if (g_settings.fullscreen && !getenv("LARECOMP_WINDOW") && !getenv("LARECOMP_HIDDEN")) {
        rt_fullscreen_mode(gl_window);
        SDL_SetWindowFullscreen(gl_window, true);
    }
}

// F11 / Alt+Enter (the overlay menu's other keys do nothing here: it isn't drawn with OpenGL)
static bool fullscreen_key(const SDL_Event *e) {
    if (e->type != SDL_EVENT_KEY_DOWN || e->key.repeat) return false;
    bool alt_enter = e->key.scancode == SDL_SCANCODE_RETURN && (e->key.mod & (SDL_KMOD_ALT | SDL_KMOD_GUI));
    if (e->key.scancode != SDL_SCANCODE_F11 && !alt_enter) return false;
    g_settings.fullscreen = !g_settings.fullscreen;
    settings_save();
    if (g_settings.fullscreen) rt_fullscreen_mode(gl_window);
    SDL_SetWindowFullscreen(gl_window, g_settings.fullscreen);
    return true;
}

int glb_ui_run(void) {
    window_init();
    atomic_store(&ui_ready, true);
    for (;;) {
        if (rt_reboot_requested()) return rt_reboot_requested();
        SDL_Event e;
        while (SDL_WaitEventTimeout(&e, 16)) {
            input_rumble_poll();
            if (e.type == SDL_EVENT_QUIT) {
                input_rumble_stop();
                input_led_stop();
                LOG("window closed\n");
                exit(0);
            }
            if (input_user_blocked(&e)) continue;
            input_cursor_event(&e);
            if (fullscreen_key(&e)) continue;
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.scancode == SDL_SCANCODE_F12) {
                // a bug report's marker: the player saw something wrong here (input_record.txt has the same frames)
                LOG("[marker] F12 at frame %llu\n", (unsigned long long)gl_frame());
                continue;
            }
            input_handle_event(&e);
        }
        input_rumble_poll();
        input_led_poll();
        input_pad_poll();
    }
}

static void APIENTRY debug_cb(GLenum src, GLenum type, GLuint id, GLenum sev, GLsizei len, const GLchar *msg, const void *u) {
    (void)src, (void)id, (void)len, (void)u;
    if (sev == GL_DEBUG_SEVERITY_NOTIFICATION) return;
    static int n;
    if (n++ < 50) LOG("[gl] debug (type %#x): %s\n", type, msg);
}

// On the game thread (nvnDeviceInitialize): the context, the functions, the executor
void glb_backend_init(void) {
    while (!atomic_load(&ui_ready)) SDL_Delay(1);
    gl_attrs();
    if (getenv("LARECOMP_GL_DEBUG")) SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);
    ctx = SDL_GL_CreateContext(gl_window);
    if (!ctx) FATAL("OpenGL 3.3 context: %s\n", SDL_GetError());
    SDL_GL_MakeCurrent(gl_window, ctx);
#define GL_LOAD(type, name)                                                                                            \
    name##_p = (type)SDL_GL_GetProcAddress(#name);                                                                     \
    if (!name##_p) FATAL("OpenGL: no %s\n", #name);
    GL_FUNCS(GL_LOAD)
#undef GL_LOAD
    GLint major = 3, minor = 3;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    int ver = major * 100 + minor * 10;
    gl_glsl_version = ver >= 430 ? 430 : ver >= 420 ? 420 : ver >= 410 ? 410 : ver >= 400 ? 400 : 330;
    const char *gv = getenv("LARECOMP_GL_GLSL");  // (test: the shaders as for an older GPU, e.g. 330)
    if (gv && atoi(gv) >= 330 && atoi(gv) < gl_glsl_version) gl_glsl_version = atoi(gv);
    LOG("[gl] %s / %s, OpenGL %s: GLSL %d\n", (const char *)glGetString(GL_VENDOR), (const char *)glGetString(GL_RENDERER),
        (const char *)glGetString(GL_VERSION), gl_glsl_version);
    if (getenv("LARECOMP_GL_DEBUG")) {
        PFNGLDEBUGMESSAGECALLBACKPROC cb = (PFNGLDEBUGMESSAGECALLBACKPROC)SDL_GL_GetProcAddress("glDebugMessageCallback");
        if (cb) { glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS); cb(debug_cb, NULL); LOG("[gl] debug output on\n"); }
    }
    SDL_GL_SetSwapInterval(getenv("LARECOMP_UNCAPPED") ? 0 : 1);
    pacing_check();
    gl_exec_init();
}

// The display paces the game at ~60 Hz (vsync), elsewhere the 60 Hz timer (objects.c present_pace); vsync on always.
// Checked again now and then: fullscreen switches a 100 Hz display to 59.97 Hz (rt_fullscreen_mode) and back.
static void pacing_check(void) {
    static double last = -1;
    SDL_DisplayID did = SDL_GetDisplayForWindow(gl_window);
    const SDL_DisplayMode *dm = did ? SDL_GetCurrentDisplayMode(did) : NULL;
    double hz = dm && dm->refresh_rate > 1 ? dm->refresh_rate : 0;
    if (hz == last) return;
    last = hz;
    bool vsync = !getenv("LARECOMP_UNCAPPED");
    g_present_paces = vsync && hz > 58.5 && hz < 61.5;
    LOG("[gl] display %.2f Hz: vsync %s, %s\n", hz, vsync ? "on" : "off", g_present_paces ? "the display paces the game" : "60 Hz timer");
}

// ---- presentation: the game's image fitted into the window (aspect kept, black bars)
static GLuint blit_prog, blit_vao;
static GLint blit_rect_loc;
static void blit_init(void) {
    static const char *vs =
        "#version 330 core\n"
        "uniform vec4 rect;\n"  // (x0, y0, x1, y1) in clip space
        "out vec2 uv;\n"
        "void main() {\n"
        "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 0.5;\n"  // (0..1, two triangles as a strip)
        "  gl_Position = vec4(mix(rect.xy, rect.zw, p), 0.0, 1.0);\n"
        "  uv = vec2(p.x, 1.0 - p.y);\n"  // (the image's first row is its top)
        "}\n";
    static const char *fs =
        "#version 330 core\n"
        "uniform sampler2D img;\n"
        "in vec2 uv;\n"
        "out vec4 o;\n"
        "void main() { o = vec4(texture(img, uv).rgb, 1.0); }\n";
    GLuint s[2];
    const char *src[2] = {vs, fs};
    blit_prog = glCreateProgram();
    for (int i = 0; i < 2; i++) {
        s[i] = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        glShaderSource(s[i], 1, &src[i], NULL);
        glCompileShader(s[i]);
        glAttachShader(blit_prog, s[i]);
    }
    glLinkProgram(blit_prog);
    GLint ok = 0;
    glGetProgramiv(blit_prog, GL_LINK_STATUS, &ok);
    if (!ok) { char log[1024]; glGetProgramInfoLog(blit_prog, sizeof log, NULL, log); FATAL("[gl] present shader: %s\n", log); }
    glUseProgram(blit_prog);
    glUniform1i(glGetUniformLocation(blit_prog, "img"), 0);
    blit_rect_loc = glGetUniformLocation(blit_prog, "rect");
    glGenVertexArrays(1, &blit_vao);
}

static void save_window_shot(int w, int h) {
    extern char g_window_shot_request[256];  // runtime/hle/hookshot.c (LARECOMP_HOST_INPUT "shot")
    if (!g_window_shot_request[0]) return;
    uint8_t *px = malloc((size_t)w * h * 4), *flip = malloc((size_t)w * h * 4);
    glReadBuffer(GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    for (int y = 0; y < h; y++) memcpy(flip + (size_t)y * w * 4, px + (size_t)(h - 1 - y) * w * 4, (size_t)w * 4);
    SDL_Surface *s = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_ABGR8888, flip, w * 4);
    if (!s || !SDL_SavePNG(s, g_window_shot_request)) LOG("[gl] saving %s failed: %s\n", g_window_shot_request, SDL_GetError());
    else LOG("[gl] saved %s (%dx%d)\n", g_window_shot_request, w, h);
    SDL_DestroySurface(s);
    free(px);
    free(flip);
    g_window_shot_request[0] = 0;
}

// (diagnostics) LARECOMP_WRITE_WATCH=<hex addr>:<from>:<to>: in those frames the page at addr is made read-only each
// frame, and the first write to it is logged with the recompiled function that wrote it (the nearest function entry
// below the faulting instruction) and the guest link register.
#ifdef _WIN32
#include <windows.h>
#include "../../gamelib.h"
static uint64_t ww_addr;
static LONG CALLBACK ww_handler(EXCEPTION_POINTERS *ep) {
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    uint64_t at = ep->ExceptionRecord->ExceptionInformation[1];
    if (!ww_addr || at < ww_addr || at >= ww_addr + 4096) return EXCEPTION_CONTINUE_SEARCH;
    DWORD old;
    VirtualProtect((void *)(uintptr_t)ww_addr, 4096, PAGE_READWRITE, &old);
    uint64_t rip = ep->ContextRecord->Rip, best = 0, best_fn = 0;
    const GameLibTables *t = gamelib_tables();
    for (uint64_t i = 0; t && i < *t->main_count; i++) {
        uint64_t f = (uint64_t)(uintptr_t)t->main_fns[i];
        if (f <= rip && f > best_fn) best_fn = f, best = t->main_addrs[i];
    }
    extern Cpu *kernel_current_cpu(void);
    Cpu *c = kernel_current_cpu();
    LOG("[ww] frame %llu: write to %llx by guest function %llx (+%#llx host), guest lr %llx, x0 %llx x1 %llx x2 %llx\n", (unsigned long long)gl_frame(),
        (unsigned long long)at, (unsigned long long)best, (unsigned long long)(rip - best_fn),
        (unsigned long long)(c ? c->x[30] : 0), (unsigned long long)(c ? c->x[0] : 0), (unsigned long long)(c ? c->x[1] : 0), (unsigned long long)(c ? c->x[2] : 0));
    return EXCEPTION_CONTINUE_EXECUTION;
}
static void write_watch_frame(uint64_t frame) {
    static long from = -2, to;
    static uint64_t addr;
    if (from == -2) {
        from = -1;
        const char *e = getenv("LARECOMP_WRITE_WATCH");
        unsigned long long a;
        if (e && sscanf(e, "%llx:%ld:%ld", &a, &from, &to) == 3) { addr = a & ~4095ull; AddVectoredExceptionHandler(1, ww_handler); }
        else from = -1;
    }
    if (from < 0 || (long)frame < from || (long)frame >= to) { ww_addr = 0; return; }
    DWORD old;
    ww_addr = addr;
    VirtualProtect((void *)(uintptr_t)addr, 4096, PAGE_READONLY, &old);
}
#else
static void write_watch_frame(uint64_t frame) { (void)frame; }
#endif

static NvnTexture *last_presented;
void glb_backend_present_now(NvnTexture *t, uint64_t frame) {
    (void)frame;
    if (!blit_prog) blit_init();
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(gl_window, &w, &h);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glViewport(0, 0, w, h);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (t && w > 0 && h > 0) {
        GlTex *g = gl_tex(t);
        float ia = (float)t->width / (float)(t->height ? t->height : 1), wa = (float)w / (float)h;
        float sx = ia > wa ? 1.0f : ia / wa, sy = ia > wa ? wa / ia : 1.0f;
        glUseProgram(blit_prog);
        float rect[4] = {-sx, -sy, sx, sy};
        glUniform4fv(blit_rect_loc, 1, rect);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, gl_tex_name(g));
        glBindSampler(0, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glBindVertexArray(blit_vao);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    save_window_shot(w, h);
    SDL_GL_SwapWindow(gl_window);
}

void glb_backend_present(NvnTexture *t) {
    last_presented = t;
    glb_backend_present_now(t, frames);
    frames++;
    extern void input_frame(uint64_t frame);  // (scripted test input, window shots: runtime/hle/input.c)
    input_frame(frames);
    {   // (diagnostics) LARECOMP_AMIGA_DUMP=<frame>,...: the Turrican 1 emulator's Amiga memory (its first MB, a static
        // array in main's bss: kernel.c m68k_note found it at 0x7001217BE8) into amiga_<frame>.bin
        static const char *e = (const char *)1;
        if (e == (const char *)1) e = getenv("LARECOMP_AMIGA_DUMP");
        if (e) {
            char key[24];
            snprintf(key, sizeof key, ",%llu,", (unsigned long long)frames);
            char list[512];
            snprintf(list, sizeof list, ",%s,", e);
            if (strstr(list, key)) {
                char path[64];
                snprintf(path, sizeof path, "amiga_%llu.bin", (unsigned long long)frames);
                FILE *f = fopen(path, "wb");
                if (f) { fwrite((const void *)(uintptr_t)0x7001217BE8ull, 1, 1 << 20, f); fclose(f); }
                // its custom chip registers (main +0x87db40 points at them: the register read at main +0x76b90)
                uint64_t regs = *(const uint64_t *)(uintptr_t)0x700087db40ull;
                snprintf(path, sizeof path, "amiga_regs_%llu.bin", (unsigned long long)frames);
                if (regs && (f = fopen(path, "wb"))) { fwrite((const void *)(uintptr_t)regs, 1, 0x200, f); fclose(f); }
            }
        }
    }
    if (frames % 30 == 0) pacing_check();
    write_watch_frame(frames);
    static uint64_t t0, f0;
    uint64_t now = plat_now_ns();
    if (!t0) t0 = now, f0 = frames;
    if (now - t0 >= 2000000000ull) {
        static uint64_t start;
        if (!start) start = t0;
        extern uint64_t gl_uploads;
        static uint64_t up0;
        LOG("[gl] t=%.1f frame %llu %.1f fps, %llu texture uploads\n", (now - start) / 1e9 + 2, (unsigned long long)frames,
            (double)(frames - f0) * 1e9 / (double)(now - t0), (unsigned long long)(gl_uploads - up0));
        up0 = gl_uploads;
        t0 = now, f0 = frames;
    }
}
void glb_backend_represent(void) {
    if (last_presented) glb_backend_present_now(last_presented, frames);
    else SDL_Delay(16);
}
uint64_t gl_frame(void) { return frames; }

// ---- the rest of the interface: nothing to do with one in-order context
void glb_backend_quit(void) {}
void glb_backend_reset(void) { gl_exec_reset(); gl_tex_reset(); last_presented = NULL; }
void glb_backend_guest_memory_reset(void) {}
void glb_backend_clear_window(void) {
    if (!ctx) return;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    SDL_GL_SwapWindow(gl_window);
}
void *glb_backend_pool_push(void) { return NULL; }
void glb_backend_pool_pop(void *p) { (void)p; }
void glb_backend_pool_written(uint64_t addr, uint64_t size) { (void)addr, (void)size; }
void glb_backend_texture_destroyed(NvnTexture *t) { if (ctx) gl_tex_destroyed(t); }
void glb_backend_texture_view_format(NvnTexture *t, uint32_t format) { (void)t, (void)format; }
void glb_backend_upload_now(NvnTexture *t, int kind, void *data, uint32_t w, uint32_t h, uint32_t stride, uint32_t uv_off) {
    (void)t, (void)kind, (void)data, (void)w, (void)h, (void)stride, (void)uv_off;  // (movies: Turrican has none)
}
int64_t glb_pace_gpu_ns(void) { return 0; }
uint64_t glb_renderer_fence_seq(void) { return 0; }
void glb_renderer_flush(void) {}
void glb_renderer_get_scale(float *sx, float *sy) { *sx = *sy = 1; }
void glb_renderer_hud(RendererHud *r) { memset(r, 0, sizeof *r); }
uint64_t glb_renderer_issued_seq(void) { return 0; }
bool glb_renderer_prepare(const ShaderRec *r, const ShaderBlob *vs, const ShaderBlob *fs) { (void)r, (void)vs, (void)fs; return false; }
bool glb_renderer_prepare_begin(void) { return false; }
void glb_renderer_prepare_end(void) {}
int glb_renderer_prepare_pending(void) { return 0; }
uint64_t glb_renderer_present_count(void) { return frames; }
void glb_renderer_slow_counters(uint64_t *submits, uint64_t *gpu_wait_ns, uint64_t *imports) { *submits = *gpu_wait_ns = *imports = 0; }
uint64_t glb_renderer_submit_seq(void) { return 0; }
void glb_renderer_sync(void) {}
void glb_renderer_wait_seq(uint64_t seq) { (void)seq; }
bool glb_ui_window_focused(void) { return gl_window && (SDL_GetWindowFlags(gl_window) & SDL_WINDOW_INPUT_FOCUS); }
bool glb_vk_gpu_split_ns(uint64_t out[4]) { (void)out; return false; }
bool glb_vk_imgui_backend_init(void) { return false; }
void glb_vk_imgui_fonts_rebuild(void) {}
void *glb_vk_overlay_begin(void *window_cmd) { (void)window_cmd; return NULL; }
void glb_vk_overlay_end(void *window_cmd, void *cmd) { (void)window_cmd, (void)cmd; }
void glb_vk_plastic_bg(void *scene, const float uv[4]) { (void)scene, (void)uv; }
void glb_vk_plastic_draw(void *cb, const void *push, uint32_t size, int x, int y, uint32_t w, uint32_t h, float vw, float vh,
                         bool has_bg, int repeat) {
    (void)cb, (void)push, (void)size, (void)x, (void)y, (void)w, (void)h, (void)vw, (void)vh, (void)has_bg, (void)repeat;
}
bool glb_vk_plastic_init(const char *vs, const char *fs, const char *bg_fs) { (void)vs, (void)fs, (void)bg_fs; return false; }
