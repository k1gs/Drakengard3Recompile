#include "registry.h"
#include <cstdio>
#include <cstring>

extern "C"
{
    int port_check_movie_skip();
    int port_check_video_mode();
    int port_check_audio_clock();
    int port_check_graphics_config();
    int port_check_present_boundary();
    int port_check_queue_fence_gpu();
    int port_check_zpass_index_packet();
    int port_check_indexed_geometry_gpu();
    int port_check_texture_readout();
    int port_check_lwcond_layout();
    int port_check_memory_table();
    int port_check_queue();
    int port_check_queue_wake();
    int port_check_lfqueue();
    int port_check_spurs_events();
    int port_check_vertex_constants();
    int port_check_depth_state();
    int port_check_depth_surfaces();
    int port_check_depth_surfaces_gpu();
    int port_check_feedback_surfaces_gpu();
    int port_check_screen_copy_gpu();
    int port_check_vertex_cache();
    int port_check_vertex_program_identity();
    int port_check_pipeline_cache();
    int port_check_texture_units();
    int port_check_texture_prepass();
    int port_check_scissor_gpu();
    int port_check_samplers_gpu();
    int port_check_shadow_compare_gpu();
    int port_check_mip_uploads_gpu();
    int port_check_stencil_gpu();
    int port_check_rt_lifetime_gpu();
    int port_check_clear_gpu();
    int port_check_color_surfaces_gpu();
    int port_check_rt_layouts_gpu();
    int port_check_render_scale_gpu();
    int port_check_nv0039();
    int port_check_gcm_address_space();
    int port_check_vblank_counter();
    int port_check_texture_cache();
    int port_check_renderer_options();
    int port_check_gpu_writer_gate();
    int port_check_spu_image_cache();
    int port_check_gamepad();
    int port_check_compressed_vertices();
    int port_check_zero_stride_vertices();
    int port_check_indexed_vertices();
    int port_probe_gamepad();
    int port_check_msdsp();
    int port_check_spu_interpreter_cache();
    int port_check_audio_decoder();
    int port_check_fragment_constants();
    int port_check_jobchain_resume();
    int port_check_vpkswss();
    int port_check_spu_return();
    int port_check_spu_task_snapshot();
    int port_check_gcm_park();
    int port_check_fifo_flip_boundary();
    int port_check_fifo_engine_isolation();
    int port_check_fifo_semaphore();
    int port_check_gcm_constant_packet();
    int port_check_prepare_flip();
    int port_check_spu_interpreter_halt();
    int port_check_spu_task_null_branch();
    int port_check_spu_task_replay();
    int port_check_task_write_watch();
    int port_check_taskset_arguments();
    int port_check_overlay();
}

namespace
{
struct Check
{
    const char *argument;
    int (*run)();
};
const Check checks[] = {
    {"--check-video-mode", port_check_video_mode},
    {"--check-audio-clock", port_check_audio_clock},
    {"--check-graphics-config", port_check_graphics_config},
    {"--check-gcm-constant-packet", port_check_gcm_constant_packet},
    {"--check-nv0039", port_check_nv0039},
    {"--check-gcm-address-space", port_check_gcm_address_space},
    {"--check-rt-layouts-gpu", port_check_rt_layouts_gpu},
    {"--check-render-scale-gpu", port_check_render_scale_gpu},
    {"--check-color-surfaces-gpu", port_check_color_surfaces_gpu},
    {"--check-rt-lifetime-gpu", port_check_rt_lifetime_gpu},
    {"--check-clear-gpu", port_check_clear_gpu},
    {"--check-stencil-gpu", port_check_stencil_gpu},
    {"--check-mip-uploads-gpu", port_check_mip_uploads_gpu},
    {"--check-samplers-gpu", port_check_samplers_gpu},
    {"--check-shadow-compare-gpu", port_check_shadow_compare_gpu},
    {"--check-scissor-gpu", port_check_scissor_gpu},
    {"--check-vblank-counter", port_check_vblank_counter},
    {"--check-texture-prepass", port_check_texture_prepass},
    {"--check-queue-wake", port_check_queue_wake},
    {"--check-compressed-vertices", port_check_compressed_vertices},
    {"--check-zero-stride-vertices", port_check_zero_stride_vertices},
    {"--check-indexed-vertices", port_check_indexed_vertices},
    {"--check-gamepad", port_check_gamepad},
    {"--check-taskset-arguments", port_check_taskset_arguments},
    {"--check-task-write-watch", port_check_task_write_watch},
    {"--check-movie-skip", port_check_movie_skip},
    {"--check-present-boundary", port_check_present_boundary},
    {"--check-queue-fence-gpu", port_check_queue_fence_gpu},
    {"--check-zpass-index-packet", port_check_zpass_index_packet},
    {"--check-indexed-geometry-gpu", port_check_indexed_geometry_gpu},
    {"--check-texture-readout", port_check_texture_readout},
    {"--check-lwcond", port_check_lwcond_layout},
    {"--check-memory", port_check_memory_table},
    {"--check-queue", port_check_queue},
    {"--check-lfqueue", port_check_lfqueue},
    {"--check-spurs-events", port_check_spurs_events},
    {"--check-vertex-constants", port_check_vertex_constants},
    {"--check-depth-state", port_check_depth_state},
    {"--check-depth-surfaces", port_check_depth_surfaces},
    {"--check-depth-surfaces-gpu", port_check_depth_surfaces_gpu},
    {"--check-feedback-surfaces-gpu", port_check_feedback_surfaces_gpu},
    {"--check-screen-copy-gpu", port_check_screen_copy_gpu},
    {"--check-vertex-cache", port_check_vertex_cache},
    {"--check-vertex-program-identity", port_check_vertex_program_identity},
    {"--check-pipeline-cache", port_check_pipeline_cache},
    {"--check-texture-units", port_check_texture_units},
    {"--check-texture-cache", port_check_texture_cache},
    {"--check-renderer-options", port_check_renderer_options},
    {"--check-gpu-writer-gate", port_check_gpu_writer_gate},
    {"--check-spu-image-cache", port_check_spu_image_cache},
    {"--check-msdsp", port_check_msdsp},
    {"--check-spu-interpreter-cache", port_check_spu_interpreter_cache},
    {"--check-audio-decoder", port_check_audio_decoder},
    {"--check-fragment-constants", port_check_fragment_constants},
    {"--check-jobchain-resume", port_check_jobchain_resume},
    {"--check-vpkswss", port_check_vpkswss},
    {"--check-spu-return", port_check_spu_return},
    {"--check-spu-task-snapshot", port_check_spu_task_snapshot},
    {"--check-gcm-park", port_check_gcm_park},
    {"--check-fifo-flip-boundary", port_check_fifo_flip_boundary},
    {"--check-fifo-engine-isolation", port_check_fifo_engine_isolation},
    {"--check-overlay", port_check_overlay},
    {"--check-fifo-semaphore", port_check_fifo_semaphore},
    {"--check-prepare-flip", port_check_prepare_flip},
    {"--check-spu-interpreter-halt", port_check_spu_interpreter_halt},
    {"--check-spu-task-null-branch", port_check_spu_task_null_branch},
};
} // namespace

bool port_run_check(const char *argument, int &result)
{
    if (std::strcmp(argument, "--probe-gamepad") == 0)
    {
        result = port_probe_gamepad();
        return true;
    }
    // This diagnostic needs private captures and is not an asset-free check.
    if (std::strcmp(argument, "--replay-spu-task") == 0)
    {
        result = port_check_spu_task_replay();
        return true;
    }
    if (std::strcmp(argument, "--list-checks") == 0)
    {
        for (const auto &check : checks)
            std::puts(check.argument);
        result = 0;
        return true;
    }
    for (const auto &check : checks)
    {
        if (std::strcmp(argument, check.argument) == 0)
        {
            result = check.run();
            return true;
        }
    }
    return false;
}
