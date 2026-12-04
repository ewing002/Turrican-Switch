// Two renderers in one program: Vulkan (runtime/nvn/vulkan, its entry points renamed vkb_* by vk_rename.h) and
// OpenGL 3.3 (runtime/nvn/gl, glb_*), for PCs without a Vulkan 1.3 GPU. The choice is made once, before the window
// opens (ui_run): LARECOMP_RENDERER=vulkan|opengl, else the renderer setting, else automatic - Vulkan on a real Vulkan
// 1.3 GPU, OpenGL where a 3.3 context can be made, Vulkan on the CPU (lavapipe, vulkan/device.c) last.
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#include "../rt.h"
#include "../settings.h"
#include "hud_stats.h"
#include "nvn.h"
#include "rqueue.h"
#include "shader_prep.h"
#include "slowframe.h"

bool g_backend_gl;

// A Vulkan 1.3 device that isn't the CPU
static bool vulkan_gpu(void) {
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VkInstance inst;
    if (vkCreateInstance(&ci, NULL, &inst) != VK_SUCCESS) return false;
    uint32_t n = 0;
    VkPhysicalDevice pd[16];
    bool ok = false;
    if (vkEnumeratePhysicalDevices(inst, &n, NULL) == VK_SUCCESS && n) {
        if (n > 16) n = 16;
        vkEnumeratePhysicalDevices(inst, &n, pd);
        for (uint32_t i = 0; i < n && !ok; i++) {
            VkPhysicalDeviceProperties p;
            vkGetPhysicalDeviceProperties(pd[i], &p);
            ok = p.apiVersion >= VK_API_VERSION_1_3 && p.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU;
        }
    }
    vkDestroyInstance(inst, NULL);
    return ok;
}

bool glb_context_possible(void);  // (gl/gl_device.c: a hidden window gets a 3.3 core context)

static bool choose_gl(void) {
    const char *e = getenv("LARECOMP_RENDERER");
    if (!e || !*e) e = g_settings.renderer == RENDERER_OPENGL ? "opengl" : g_settings.renderer == RENDERER_VULKAN ? "vulkan" : "";
    if (!strcmp(e, "opengl") || !strcmp(e, "gl")) { LOG("[renderer] OpenGL (chosen)\n"); return true; }
    if (!strcmp(e, "vulkan") || !strcmp(e, "vk")) { LOG("[renderer] Vulkan (chosen)\n"); return false; }
    if (vulkan_gpu()) { LOG("[renderer] Vulkan (a Vulkan 1.3 GPU)\n"); return false; }
    if (glb_context_possible()) { LOG("[renderer] OpenGL (no Vulkan 1.3 GPU)\n"); return true; }
    LOG("[renderer] Vulkan (no Vulkan 1.3 GPU and no OpenGL 3.3: the software renderer)\n");
    return false;
}

// ---- the entry points
#define PICK(name, args) (g_backend_gl ? glb_##name args : vkb_##name args)
#define FWD_V(name, params, args) void vkb_##name params; void glb_##name params; void name params { PICK(name, args); }
#define FWD_R(type, name, params, args) type vkb_##name params; type glb_##name params; type name params { return PICK(name, args); }

int vkb_ui_run(void);
int glb_ui_run(void);
int ui_run(void) {
    static int chosen;
    if (!chosen) { chosen = 1; settings_load(); g_backend_gl = choose_gl(); }
    return g_backend_gl ? glb_ui_run() : vkb_ui_run();
}

FWD_V(backend_clear_window, (void), ())
FWD_V(backend_execute, (uint64_t handle), (handle))
FWD_V(backend_guest_memory_reset, (void), ())
FWD_V(backend_init, (void), ())
FWD_R(void *, backend_pool_push, (void), ())
FWD_V(backend_pool_pop, (void *p), (p))
FWD_V(backend_pool_written, (uint64_t addr, uint64_t size), (addr, size))
FWD_V(backend_present, (NvnTexture *t), (t))
FWD_V(backend_present_now, (NvnTexture *t, uint64_t frame), (t, frame))
FWD_V(backend_quit, (void), ())
FWD_V(backend_represent, (void), ())
FWD_V(backend_reset, (void), ())
FWD_V(backend_texture_destroyed, (NvnTexture *t), (t))
FWD_V(backend_texture_view_format, (NvnTexture *t, uint32_t format), (t, format))
FWD_V(backend_upload_now, (NvnTexture *t, int kind, void *data, uint32_t w, uint32_t h, uint32_t stride, uint32_t uv_off),
      (t, kind, data, w, h, stride, uv_off))
FWD_R(int64_t, pace_gpu_ns, (void), ())
FWD_R(uint64_t, renderer_fence_seq, (void), ())
FWD_V(renderer_flush, (void), ())
FWD_V(renderer_get_scale, (float *sx, float *sy), (sx, sy))
FWD_V(renderer_hud, (RendererHud *r), (r))
FWD_R(uint64_t, renderer_issued_seq, (void), ())
FWD_R(bool, renderer_prepare, (const ShaderRec *r, const ShaderBlob *vs, const ShaderBlob *fs), (r, vs, fs))
FWD_R(bool, renderer_prepare_begin, (void), ())
FWD_V(renderer_prepare_end, (void), ())
FWD_R(int, renderer_prepare_pending, (void), ())
FWD_R(uint64_t, renderer_present_count, (void), ())
FWD_V(renderer_slow_counters, (uint64_t *submits, uint64_t *gpu_wait_ns, uint64_t *imports), (submits, gpu_wait_ns, imports))
FWD_R(uint64_t, renderer_submit_seq, (void), ())
FWD_V(renderer_sync, (void), ())
FWD_V(renderer_wait_seq, (uint64_t seq), (seq))
FWD_R(bool, ui_window_focused, (void), ())
FWD_R(bool, vk_gpu_split_ns, (uint64_t out[4]), (out))
FWD_R(bool, vk_imgui_backend_init, (void), ())
FWD_V(vk_imgui_fonts_rebuild, (void), ())
FWD_R(void *, vk_overlay_begin, (void *window_cmd), (window_cmd))
FWD_V(vk_overlay_end, (void *window_cmd, void *cmd), (window_cmd, cmd))
FWD_V(vk_plastic_bg, (void *scene, const float uv[4]), (scene, uv))
FWD_V(vk_plastic_draw, (VkCommandBuffer cb, const void *push, uint32_t size, int x, int y, uint32_t w, uint32_t h, float vw,
                        float vh, bool has_bg, int repeat),
      (cb, push, size, x, y, w, h, vw, vh, has_bg, repeat))
FWD_R(bool, vk_plastic_init, (const char *vs, const char *fs, const char *bg_fs), (vs, fs, bg_fs))

// Fullscreen at 60 / 120 Hz: plain SDL, the same for both
void vkb_rt_fullscreen_mode(SDL_Window *w);
void rt_fullscreen_mode(SDL_Window *w) { vkb_rt_fullscreen_mode(w); }
