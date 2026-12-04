// The Maxwell translator's Vulkan GLSL as GLSL for the OpenGL context: shaderc to SPIR-V (optimised: the translator's
// unused helpers go, and with them the extensions they need), then SPIRV-Cross to GLSL gl_glsl_version. Vulkan's sets
// and bindings don't exist there: each resource is renamed with its stage's prefix (a vertex and a fragment "CB3" are
// different buffers, and GL links blocks and samplers by name) and bound by name after linking (gl_exec.c).
// Clip space: SPIRV-Cross flips y (FLIP_VERTEX_Y: the image's first row stays its top, as in Vulkan) and maps the
// translator's z in [0, 1] back to GL's [-1, 1] (FIXUP_DEPTH_CONVENTION).
#include <shaderc/shaderc.h>
#include <spirv_cross/spirv_cross_c.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../rt.h"
#include "../maxwell/shader.h"
#include "gl.h"

static uint32_t *to_spirv(const char *src, int stage, size_t *nwords) {
    static shaderc_compiler_t comp;
    if (!comp) comp = shaderc_compiler_initialize();
    shaderc_compile_options_t o = shaderc_compile_options_initialize();
    shaderc_compile_options_set_target_env(o, shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_1);
    shaderc_compile_options_set_optimization_level(o, shaderc_optimization_level_performance);
    shaderc_compilation_result_t r = shaderc_compile_into_spv(
        comp, src, strlen(src), stage == STAGE_VERTEX ? shaderc_vertex_shader : shaderc_fragment_shader, "gl", "main", o);
    shaderc_compile_options_release(o);
    if (shaderc_result_get_compilation_status(r) != shaderc_compilation_status_success) {
        LOG("[gl] GLSL -> SPIR-V failed: %s\n", shaderc_result_get_error_message(r));
        shaderc_result_release(r);
        return NULL;
    }
    size_t n = shaderc_result_get_length(r);
    uint32_t *out = malloc(n);
    memcpy(out, shaderc_result_get_bytes(r), n);
    *nwords = n / 4;
    shaderc_result_release(r);
    return out;
}

static void cross_error(void *ud, const char *e) { (void)ud; LOG("[gl] SPIRV-Cross: %s\n", e); }

// One kind of resource: renamed, its Vulkan binding noted, its set / binding decorations dropped
static void take(spvc_compiler c, spvc_resources res, spvc_resource_type type, int kind, const char *prefix, GlRes *out,
                 int *n, int max) {
    const spvc_reflected_resource *list = NULL;
    size_t count = 0;
    spvc_resources_get_resource_list_for_type(res, type, &list, &count);
    for (size_t i = 0; i < count; i++) {
        int binding = (int)spvc_compiler_get_decoration(c, list[i].id, SpvDecorationBinding);
        char name[40];
        if (kind == 0) snprintf(name, sizeof name, "%sB%d", prefix, binding);
        else snprintf(name, sizeof name, "%st%d", prefix, binding - 32);
        if (kind == 0) {
            spvc_compiler_set_name(c, list[i].base_type_id, name);  // (the block's name: what GL links by)
            char inst[48];
            snprintf(inst, sizeof inst, "%s_i", name);
            spvc_compiler_set_name(c, list[i].id, inst);
        } else {
            spvc_compiler_set_name(c, list[i].id, name);
        }
        spvc_compiler_unset_decoration(c, list[i].id, SpvDecorationBinding);
        spvc_compiler_unset_decoration(c, list[i].id, SpvDecorationDescriptorSet);
        if (*n < max) {
            snprintf(out[*n].name, sizeof out[*n].name, "%s", name);
            out[*n].kind = kind;
            out[*n].binding = binding;
            (*n)++;
        }
    }
}

char *gl_cross_compile(const char *vk_glsl, int stage, GlRes *res_out, int *nres, int max_res) {
    size_t nw = 0;
    uint32_t *spv = to_spirv(vk_glsl, stage, &nw);
    if (!spv) return NULL;
    spvc_context ctx = NULL;
    spvc_context_create(&ctx);
    spvc_context_set_error_callback(ctx, cross_error, NULL);
    spvc_parsed_ir ir = NULL;
    spvc_compiler c = NULL;
    char *out = NULL;
    if (spvc_context_parse_spirv(ctx, spv, nw, &ir) != SPVC_SUCCESS ||
        spvc_context_create_compiler(ctx, SPVC_BACKEND_GLSL, ir, SPVC_CAPTURE_MODE_TAKE_OWNERSHIP, &c) != SPVC_SUCCESS)
        goto done;
    spvc_resources res = NULL;
    spvc_compiler_create_shader_resources(c, &res);
    const char *prefix = stage == STAGE_VERTEX ? "v_" : "f_";
    *nres = 0;
    take(c, res, SPVC_RESOURCE_TYPE_UNIFORM_BUFFER, 0, prefix, res_out, nres, max_res);
    take(c, res, SPVC_RESOURCE_TYPE_SAMPLED_IMAGE, 1, prefix, res_out, nres, max_res);
    {   // varyings: GLSL before 4.10 links them by name, and the optimiser dropped the translator's (v0 ...): named
        // after their location on both sides
        const spvc_reflected_resource *list = NULL;
        size_t count = 0;
        spvc_resources_get_resource_list_for_type(
            res, stage == STAGE_VERTEX ? SPVC_RESOURCE_TYPE_STAGE_OUTPUT : SPVC_RESOURCE_TYPE_STAGE_INPUT, &list, &count);
        for (size_t i = 0; i < count; i++) {
            char name[32];
            snprintf(name, sizeof name, "vary%u", spvc_compiler_get_decoration(c, list[i].id, SpvDecorationLocation));
            spvc_compiler_set_name(c, list[i].id, name);
        }
    }
    spvc_compiler_options o = NULL;
    spvc_compiler_create_compiler_options(c, &o);
    spvc_compiler_options_set_uint(o, SPVC_COMPILER_OPTION_GLSL_VERSION, (unsigned)gl_glsl_version);
    spvc_compiler_options_set_bool(o, SPVC_COMPILER_OPTION_GLSL_ES, SPVC_FALSE);
    spvc_compiler_options_set_bool(o, SPVC_COMPILER_OPTION_GLSL_ENABLE_420PACK_EXTENSION, SPVC_FALSE);
    spvc_compiler_options_set_bool(o, SPVC_COMPILER_OPTION_FLIP_VERTEX_Y, stage == STAGE_VERTEX);
    spvc_compiler_options_set_bool(o, SPVC_COMPILER_OPTION_FIXUP_DEPTH_CONVENTION, stage == STAGE_VERTEX);
    spvc_compiler_install_compiler_options(c, o);
    const char *src = NULL;
    if (spvc_compiler_compile(c, &src) == SPVC_SUCCESS && src) out = strdup(src);
done:
    spvc_context_destroy(ctx);
    free(spv);
    return out;
}
