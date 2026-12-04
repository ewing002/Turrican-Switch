// Forced into every Vulkan backend file (Makefile: -include): its entry points get a vkb_ prefix, and
// runtime/nvn/backend_switch.c routes the real names to it or to the OpenGL backend (runtime/nvn/gl), whichever runs.
// What the rest of the program calls in the backend (llvm-nm: defined here, undefined elsewhere). Variables stay shared.
#pragma once
#define backend_clear_window vkb_backend_clear_window
#define backend_execute vkb_backend_execute
#define backend_guest_memory_reset vkb_backend_guest_memory_reset
#define backend_init vkb_backend_init
#define backend_pool_pop vkb_backend_pool_pop
#define backend_pool_push vkb_backend_pool_push
#define backend_pool_written vkb_backend_pool_written
#define backend_present vkb_backend_present
#define backend_present_now vkb_backend_present_now
#define backend_quit vkb_backend_quit
#define backend_represent vkb_backend_represent
#define backend_reset vkb_backend_reset
#define backend_texture_destroyed vkb_backend_texture_destroyed
#define backend_texture_view_format vkb_backend_texture_view_format
#define backend_upload_now vkb_backend_upload_now
#define pace_gpu_ns vkb_pace_gpu_ns
#define renderer_fence_seq vkb_renderer_fence_seq
#define renderer_flush vkb_renderer_flush
#define renderer_get_scale vkb_renderer_get_scale
#define renderer_hud vkb_renderer_hud
#define renderer_issued_seq vkb_renderer_issued_seq
#define renderer_prepare vkb_renderer_prepare
#define renderer_prepare_begin vkb_renderer_prepare_begin
#define renderer_prepare_end vkb_renderer_prepare_end
#define renderer_prepare_pending vkb_renderer_prepare_pending
#define renderer_present_count vkb_renderer_present_count
#define renderer_slow_counters vkb_renderer_slow_counters
#define renderer_submit_seq vkb_renderer_submit_seq
#define renderer_sync vkb_renderer_sync
#define renderer_wait_seq vkb_renderer_wait_seq
#define rt_fullscreen_mode vkb_rt_fullscreen_mode
#define ui_run vkb_ui_run
#define ui_window_focused vkb_ui_window_focused
#define vk_gpu_split_ns vkb_vk_gpu_split_ns
#define vk_imgui_backend_init vkb_vk_imgui_backend_init
#define vk_imgui_fonts_rebuild vkb_vk_imgui_fonts_rebuild
#define vk_overlay_begin vkb_vk_overlay_begin
#define vk_overlay_end vkb_vk_overlay_end
#define vk_plastic_bg vkb_vk_plastic_bg
#define vk_plastic_draw vkb_vk_plastic_draw
#define vk_plastic_init vkb_vk_plastic_init
