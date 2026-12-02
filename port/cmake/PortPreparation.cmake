# PortPreparation.cmake
#
# Resolve the toolkit and this title's generated lift, then prepare the small
# compatibility translation units that are specific to that combination.  The
# executable definition stays in the parent CMakeLists.txt so the build target
# and its platform/link policy remain visible in one place.

# ---------------------------------------------------------------------------
# Toolkit and generated lift inputs
# ---------------------------------------------------------------------------
if(NOT DEFINED PS3RECOMP_DIR)
    set(PS3RECOMP_DIR "${PORT_SOURCE_DIR}/../third_party/ps3recomp")
endif()
get_filename_component(PS3RECOMP_DIR "${PS3RECOMP_DIR}" ABSOLUTE)

set(RECOMP_DIR "${PORT_SOURCE_DIR}/../work/full-ppu-001" CACHE PATH
    "Directory holding the lifter's output: ppu_recomp.h and the lifted sources")
get_filename_component(RECOMP_DIR "${RECOMP_DIR}" ABSOLUTE)

message(STATUS "ps3recomp SDK:   ${PS3RECOMP_DIR}")
message(STATUS "Lifted output:   ${RECOMP_DIR}")

if(NOT EXISTS "${RECOMP_DIR}/ppu_recomp.h")
    message(FATAL_ERROR
        "No ppu_recomp.h in ${RECOMP_DIR}.\n"
        "That header and the lifted sources beside it are what "
        "tools/ppu_lifter.py writes. Run the lifter, drop its output there, "
        "or point -DRECOMP_DIR= at wherever it already is.")
endif()

# A lift is intentionally discovered rather than copied into the port source
# tree.  Re-running CMake after a fresh lift picks up the new translation units.
file(GLOB RECOMP_SOURCES CONFIGURE_DEPENDS
    "${RECOMP_DIR}/*.c"
    "${RECOMP_DIR}/*.cpp")
if(NOT RECOMP_SOURCES)
    message(FATAL_ERROR
        "${RECOMP_DIR} has a ppu_recomp.h but no .c or .cpp beside it. The "
        "lifted functions and the function table live in those; without them "
        "there is nothing to run.")
endif()
list(LENGTH RECOMP_SOURCES RECOMP_SOURCE_COUNT)
message(STATUS "Lifted sources:  ${RECOMP_SOURCE_COUNT} file(s)")

# Build the SDK as a subdirectory so its transitive platform/link dependencies
# remain attached to ps3recomp_runtime instead of being lost in an archive.
add_subdirectory("${PS3RECOMP_DIR}" "${CMAKE_BINARY_DIR}/ps3recomp_sdk"
                 EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------------------
# HLE table and generated compatibility sources
# ---------------------------------------------------------------------------
if(EXISTS "${RECOMP_DIR}/ppu_hle_nids.cpp")
    set(HLE_NID_TABLE "${RECOMP_DIR}/ppu_hle_nids.cpp")
    message(STATUS "HLE NID table:   ${HLE_NID_TABLE}")
else()
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(HLE_NID_TABLE "${CMAKE_CURRENT_BINARY_DIR}/ppu_hle_nids.cpp")
    add_custom_command(
        OUTPUT "${HLE_NID_TABLE}"
        COMMAND "${Python3_EXECUTABLE}"
                "${PS3RECOMP_DIR}/tools/gen_hle_nids.py"
                --out "${HLE_NID_TABLE}" --all
        DEPENDS "${PS3RECOMP_DIR}/tools/gen_hle_nids.py"
                "${PS3RECOMP_DIR}/tools/nid_database.py"
        COMMENT "Generating the HLE NID -> handler table")
    message(STATUS "HLE NID table:   generated (every module)")
endif()

set(PS3RECOMP_SCAFFOLD
    "${CMAKE_CURRENT_BINARY_DIR}/ppu_loader_compat.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/ppu_hle_compat.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/ppu_fs.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/ppu_sysprx.cpp")

# These are the checked-in scripts, SDK inputs and generated-includes whose
# changes must trigger CMake's configure-time preparation again.  Keep this
# inventory beside the preparation commands so adding a generator cannot be
# silently forgotten.
set(PORT_PREPARATION_INPUTS
    "${PORT_SOURCE_DIR}/../scripts/compat_source.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_runtime.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_edat.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_input.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_audio.py"
    "${PS3RECOMP_DIR}/libs/audio/cellAudio.c"
    "${PORT_SOURCE_DIR}/../scripts/prepare_video_out.py"
    "${PS3RECOMP_DIR}/libs/video/cellVideoOut.c"
    "${PS3RECOMP_DIR}/libs/video/cellVideoOut.h"
    "${PORT_SOURCE_DIR}/../scripts/prepare_spu_tasks.py"
    "${PS3RECOMP_DIR}/runtime/spu/spurs_job.c"
    "${PORT_SOURCE_DIR}/../scripts/prepare_spu_dispatch.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_gcm.py"
    "${PS3RECOMP_DIR}/libs/video/sys_rsx.c"
    "${PORT_SOURCE_DIR}/rsx/fifo/recycle.inc"
    "${PORT_SOURCE_DIR}/rsx/fifo/display_queue.inc"
    "${PS3RECOMP_DIR}/libs/video/cellGcmSys.h"
    "${PORT_SOURCE_DIR}/../scripts/prepare_renderer.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_frame_capture.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_fragment_shader.py"
    "${PORT_SOURCE_DIR}/renderer/shaders/vertex_cache.inc"
    "${PORT_SOURCE_DIR}/renderer/shaders/fragment_program.inc"
    "${PORT_SOURCE_DIR}/renderer/shaders/fragment_cache.inc"
    "${PORT_SOURCE_DIR}/checks/pipeline_cache.inc"
    "${PORT_SOURCE_DIR}/rsx/fifo/prepare_flip.inc"
    "${PORT_SOURCE_DIR}/checks/vblank_counter.inc"
    "${PORT_SOURCE_DIR}/../scripts/prepare_gcm_display.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_gcm_semaphore.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_renderer_options.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_queue_fence.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_queue_timestamps.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_index_upload.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_texture_gamma.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_shadow_sampling.py"
    "${PORT_SOURCE_DIR}/shaders/shadow_compare.hlsl"
    "${PORT_SOURCE_DIR}/renderer/textures/shadow_state.inc"
    "${PORT_SOURCE_DIR}/shaders/texture_gamma.hlsl"
    "${PORT_SOURCE_DIR}/../scripts/prepare_fifo_constant_stream.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_report_readers.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_fragment_precision.py"
    "${PORT_SOURCE_DIR}/shaders/fragment_half.hlsl"
    "${PORT_SOURCE_DIR}/checks/zpass_readers.inc"
    "${PORT_SOURCE_DIR}/rsx/fifo/constant_packet.inc"
    "${PORT_SOURCE_DIR}/checks/gcm_constant_packet.inc"
    "${PORT_SOURCE_DIR}/renderer/options.inc"
    "${PORT_SOURCE_DIR}/../scripts/prepare_frame_boundaries.py"
    "${PS3RECOMP_DIR}/libs/video/rsx_fp_decompiler.c"
    "${PS3RECOMP_DIR}/libs/video/rsx_vp_decompiler.c"
    "${PS3RECOMP_DIR}/libs/video/rsx_vertex_fetch.c"
    "${PORT_SOURCE_DIR}/../scripts/prepare_vertex_fetch.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_texcoord_varyings.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_pipeline_storage.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_feedback_surfaces.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_pix_capture.py"
    "${PORT_SOURCE_DIR}/renderer/diagnostics/pix.inc"
    "${PORT_SOURCE_DIR}/renderer/surfaces/feedback.inc"
    "${PORT_SOURCE_DIR}/checks/feedback_surfaces_gpu.inc"
    "${PORT_SOURCE_DIR}/../scripts/prepare_texture_prepass.py"
    "${PORT_SOURCE_DIR}/checks/texture_prepass.inc"
    "${PORT_SOURCE_DIR}/checks/fp_registers.inc"
    "${PORT_SOURCE_DIR}/../scripts/prepare_scissor.py"
    "${PORT_SOURCE_DIR}/checks/scissor_gpu.inc"
    "${PORT_SOURCE_DIR}/../scripts/prepare_samplers.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_texture_units.py"
    "${PORT_SOURCE_DIR}/renderer/textures/samplers.inc"
    "${PORT_SOURCE_DIR}/checks/samplers_gpu.inc"
    "${PORT_SOURCE_DIR}/checks/shadow_compare_gpu.inc"
    "${PORT_SOURCE_DIR}/../scripts/prepare_mip_uploads.py"
    "${PORT_SOURCE_DIR}/renderer/textures/mip_uploads.inc"
    "${PORT_SOURCE_DIR}/checks/mip_uploads_gpu.inc"
    "${PORT_SOURCE_DIR}/../scripts/prepare_stencil.py"
    "${PORT_SOURCE_DIR}/../scripts/prepare_depth_surfaces.py"
    "${PORT_SOURCE_DIR}/renderer/surfaces/stencil.inc"
    "${PORT_SOURCE_DIR}/checks/stencil_gpu.inc"
    "${PORT_SOURCE_DIR}/../scripts/prepare_rt_lifetime.py"
    "${PORT_SOURCE_DIR}/renderer/surfaces/lifetime.inc"
    "${PORT_SOURCE_DIR}/checks/rt_lifetime_gpu.inc"
    "${PORT_SOURCE_DIR}/../scripts/prepare_clear.py"
    "${PORT_SOURCE_DIR}/renderer/surfaces/clear.inc"
    "${PORT_SOURCE_DIR}/checks/clear_gpu.inc"
    "${PORT_SOURCE_DIR}/../scripts/prepare_color_surfaces.py"
    "${PORT_SOURCE_DIR}/renderer/surfaces/color.inc"
    "${PORT_SOURCE_DIR}/checks/color_surfaces_gpu.inc"
    "${PORT_SOURCE_DIR}/checks/display_buffers_gpu.inc"
    "${PORT_SOURCE_DIR}/../scripts/prepare_rt_layouts.py"
    "${PORT_SOURCE_DIR}/renderer/surfaces/layouts.inc"
    "${PORT_SOURCE_DIR}/renderer/surfaces/depth_alias.inc"
    "${PORT_SOURCE_DIR}/renderer_fp_snapshot.inc"
    "${PORT_SOURCE_DIR}/renderer/surfaces/zpass.inc"
    "${PORT_SOURCE_DIR}/rsx/fifo/zpass.inc"
    "${PORT_SOURCE_DIR}/checks/rt_layouts_gpu.inc"
    "${PORT_SOURCE_DIR}/../scripts/prepare_nv0039.py"
    "${PORT_SOURCE_DIR}/checks/depth_surfaces_gpu.inc"
    "${PORT_SOURCE_DIR}/rsx/nv0039_transfer.inc"
    "${PORT_SOURCE_DIR}/checks/nv0039.inc")

list(APPEND PORT_PREPARATION_INPUTS "${PORT_SOURCE_DIR}/lwcond_wait.inc")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${PORT_PREPARATION_INPUTS})

find_package(Python3 COMPONENTS Interpreter REQUIRED)
execute_process(COMMAND "${Python3_EXECUTABLE}"
    "${PORT_SOURCE_DIR}/../scripts/prepare_ppu_vmx.py"
    --lift "${RECOMP_DIR}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${Python3_EXECUTABLE}"
    "${PORT_SOURCE_DIR}/../scripts/prepare_runtime.py"
    --sdk "${PS3RECOMP_DIR}" --out "${CMAKE_CURRENT_BINARY_DIR}/ppu_sysprx.cpp"
    COMMAND_ERROR_IS_FATAL ANY)
