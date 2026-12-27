cmake_minimum_required(VERSION 3.24)

project(kinoko_modern LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(KINOKO_RUNTIME_DIR "${CMAKE_SOURCE_DIR}/runtime-builds/default" CACHE PATH "Runtime output directory")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${KINOKO_RUNTIME_DIR}")
foreach(config DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${config} "${KINOKO_RUNTIME_DIR}")
endforeach()
option(KINOKO_PLATFORM_ONLY "Build portable SDL and codec modules without the legacy game" OFF)
include(cmake/ModernPlatform.cmake)
if(KINOKO_PLATFORM_ONLY)
    include(cmake/Xiph.cmake)
    add_executable(kinoko_vorbis_decoder_contract tests/vorbis_decoder_contract.cpp)
    target_link_libraries(kinoko_vorbis_decoder_contract PRIVATE kinoko_vorbis_decoder kinoko_vorbisenc)
    add_test(NAME vorbis_decoder_contract COMMAND kinoko_vorbis_decoder_contract --snapshot "${CMAKE_BINARY_DIR}/vorbis-snapshot.bin")
    add_executable(kinoko_audio_runtime_contract tests/audio_runtime_contract.cpp tests/allocation_failure.cpp
        src/platform/audio_math.cpp)
    target_link_libraries(kinoko_audio_runtime_contract PRIVATE kinoko_audio_output kinoko_vorbis_decoder kinoko_runtime_services)
    add_test(NAME audio_runtime_contract COMMAND kinoko_audio_runtime_contract)
    return()
endif()
if(WIN32)
    enable_language(RC)
endif()

option(KINOKO_EXPERIMENTAL_X64 "Compatibility option for existing build scripts" OFF)
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4 AND NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "The game requires 32-bit or 64-bit pointers")
endif()
if(NOT MSVC)
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-include${CMAKE_CURRENT_SOURCE_DIR}/include/kinoko/compiler_compat.h>"
        -ffunction-sections -fdata-sections -frounding-math -ffp-contract=off)
endif()

if(MSVC)
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/W4;/permissive-;/EHsc;/utf-8>")
    add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX)
endif()

add_library(kinoko_core STATIC
    src/reconstructed/archive.cpp
    src/reconstructed/asset_store.cpp
)
target_include_directories(kinoko_core PUBLIC include)

add_library(kinoko_actor_collision STATIC src/reconstructed/actor_collision.cpp src/platform/game_math.cpp src/platform/audio_math.cpp)
target_include_directories(kinoko_actor_collision PUBLIC include)
option(KINOKO_MATH_AUDIT "Record the first update-thread rounding change (Windows MSVC only)" OFF)
if(KINOKO_MATH_AUDIT)
    if(NOT WIN32 OR NOT MSVC)
        message(FATAL_ERROR "KINOKO_MATH_AUDIT requires Windows and MSVC for CRT rounding controls and stack capture")
    endif()
    target_compile_definitions(kinoko_actor_collision PUBLIC KINOKO_MATH_AUDIT)
endif()


add_library(kinoko_native_methods STATIC
    src/reconstructed/quad_transform.cpp
    src/reconstructed/angle_math.cpp
    src/reconstructed/act_resource.cpp
    src/reconstructed/native_buffer.cpp
    src/reconstructed/act_array.cpp
    src/reconstructed/act_list.cpp
    src/reconstructed/act_clone.cpp
    src/reconstructed/act_key_clone.cpp
    src/reconstructed/act_document_clone.cpp
    src/reconstructed/act_layer_clone.cpp
    src/reconstructed/actor_methods.cpp
    src/reconstructed/physical_input.cpp
    src/reconstructed/input_aggregation.cpp
    src/reconstructed/input_keys.cpp
    src/reconstructed/input_copy.cpp
    src/reconstructed/input_frame.cpp
    src/platform/input_action_runtime.cpp
    src/reconstructed/input_runtime.cpp
    src/reconstructed/pat_animation.cpp
    src/reconstructed/pat_frame.cpp
    src/reconstructed/camera_runtime.cpp
    src/reconstructed/camera_projection.cpp
    src/reconstructed/actor_render.cpp
    src/reconstructed/actor_animation.cpp
    src/reconstructed/animation_storage.cpp
    src/reconstructed/integer_vector.cpp
    src/reconstructed/integer_map.cpp
    src/reconstructed/actor_priority.cpp
    src/reconstructed/actor_manager.cpp
    src/reconstructed/actor_cleanup.cpp
    src/reconstructed/stage_cleanup.cpp
    src/reconstructed/stage_runtime.cpp
    src/reconstructed/act_source.cpp
    src/reconstructed/renderer.cpp
    src/reconstructed/device_runtime.cpp
    src/reconstructed/device_initialization.cpp
    src/reconstructed/quad_submit.cpp
    src/reconstructed/act_render_state.cpp
    src/reconstructed/act_layout_3d.cpp
    src/reconstructed/mesh_model.cpp
    src/reconstructed/mesh_archive.cpp
    src/reconstructed/act_mesh.cpp
    src/reconstructed/render_state.cpp
    src/reconstructed/sprite.cpp
    src/reconstructed/sprite_rect.cpp
    src/reconstructed/sprite_color.cpp
    src/reconstructed/texture_binding.cpp
    src/reconstructed/texture_image.cpp
    src/reconstructed/bitmap.cpp
    src/reconstructed/texture_store.cpp
    src/reconstructed/map_containers.cpp
    src/reconstructed/map_manager.cpp
    src/reconstructed/map_loading.cpp
    src/reconstructed/map_copy.cpp
    src/reconstructed/map_layers.cpp
    src/reconstructed/map_activation.cpp
    src/reconstructed/map_collision.cpp
    src/reconstructed/collision_manager.cpp
    src/reconstructed/collision_queries.cpp
    src/reconstructed/actor_motion.cpp
    src/reconstructed/map_chip_cache.cpp
    src/reconstructed/map_layout_lifetime.cpp
    src/reconstructed/map_render.cpp)
target_include_directories(kinoko_native_methods PUBLIC include)
target_link_libraries(kinoko_native_methods PUBLIC kinoko_input_actions kinoko_platform kinoko_file_service kinoko_input_service)

include(cmake/Xiph.cmake)
add_library(kinoko_audio_runtime STATIC src/reconstructed/audio_runtime.cpp)
target_include_directories(kinoko_audio_runtime PUBLIC include)
target_compile_definitions(kinoko_audio_runtime PRIVATE _CRT_SECURE_NO_WARNINGS
    $<TARGET_PROPERTY:kinoko_modern_gpu,COMPILE_DEFINITIONS>)
if(MSVC)
target_compile_options(kinoko_audio_runtime PRIVATE /Gy)
endif()
target_link_libraries(kinoko_audio_runtime PUBLIC kinoko_audio_output kinoko_vorbis_decoder kinoko_actor_collision)

add_library(kinoko_legacy_string STATIC
    src/reconstructed/legacy_string.cpp
    src/platform/legacy_string_scan.cpp)
target_include_directories(kinoko_legacy_string PUBLIC include)
if(MSVC)
target_compile_options(kinoko_legacy_string PRIVATE /Gy)
endif()

add_library(kinoko_native_control STATIC src/reconstructed/native_control.cpp)
target_include_directories(kinoko_native_control PUBLIC include)
include(cmake/BoostCount.cmake)
target_link_libraries(kinoko_native_control PUBLIC kinoko_boost_count)

# Production uses reconstructed explicit-receiver entries. The original true
# thiscall helper is retained only for the historical ABI contracts.
add_library(kinoko_method_entries STATIC src/reconstructed/legacy_method_entries.cpp)
target_include_directories(kinoko_method_entries PUBLIC include)
add_library(kinoko_legacy_abi STATIC EXCLUDE_FROM_ALL src/reconstructed/legacy_abi.cpp)
target_include_directories(kinoko_legacy_abi PUBLIC include)
target_link_libraries(kinoko_legacy_abi PUBLIC kinoko_method_entries)

add_library(kinoko_retdec_support STATIC
    src/platform/legacy_memory_ops.cpp)
target_include_directories(kinoko_retdec_support PUBLIC include)
target_compile_definitions(kinoko_retdec_support PRIVATE _CRT_SECURE_NO_WARNINGS)
if(MSVC)
target_compile_options(kinoko_retdec_support PRIVATE /Gy)
endif()
if(WIN32)
    add_library(kinoko_diagnostics STATIC src/platform/diagnostics.cpp)
else()
    add_library(kinoko_diagnostics STATIC src/platform/portable_diagnostics.cpp)
    target_link_libraries(kinoko_diagnostics PUBLIC kinoko_platform kinoko_runtime_services)
endif()
target_include_directories(kinoko_diagnostics PUBLIC include)
target_compile_definitions(kinoko_diagnostics PRIVATE _CRT_SECURE_NO_WARNINGS
    $<TARGET_PROPERTY:kinoko_modern_gpu,COMPILE_DEFINITIONS>)

# The original embeds zlib 1.2.3. Use that source for its damaged RetDec codec.
set(KINOKO_ZLIB_DIR "${CMAKE_SOURCE_DIR}/third_party/zlib-1.2.3")
add_library(kinoko_zlib STATIC
    ${KINOKO_ZLIB_DIR}/adler32.c
    ${KINOKO_ZLIB_DIR}/crc32.c
    ${KINOKO_ZLIB_DIR}/compress.c
    ${KINOKO_ZLIB_DIR}/deflate.c
    ${KINOKO_ZLIB_DIR}/trees.c
    ${KINOKO_ZLIB_DIR}/inflate.c
    ${KINOKO_ZLIB_DIR}/inftrees.c
    ${KINOKO_ZLIB_DIR}/inffast.c
    ${KINOKO_ZLIB_DIR}/zutil.c
)
target_include_directories(kinoko_zlib PUBLIC ${KINOKO_ZLIB_DIR})

add_library(kinoko_base_utilities STATIC
    src/reconstructed/buffer_codec.cpp
    src/reconstructed/process_paths.cpp
    src/reconstructed/critical_section.cpp)
target_include_directories(kinoko_base_utilities PUBLIC include)
if(MSVC)
target_compile_options(kinoko_base_utilities PRIVATE /Gy)
endif()
target_link_libraries(kinoko_base_utilities PUBLIC kinoko_zlib)
target_link_libraries(kinoko_native_methods PUBLIC kinoko_base_utilities)

add_executable(kinoko_modern_gpu WIN32
    src/reconstructed/runtime_host.cpp
    src/reconstructed/runtime_method_tables.cpp
)
if(WIN32)
    target_sources(kinoko_modern_gpu PRIVATE src/platform/windows_entry.cpp src/platform/resources/windows_resources.rc)
else()
    target_sources(kinoko_modern_gpu PRIVATE src/platform/sdl_entry.cpp)
endif()
set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT kinoko_modern_gpu)
target_include_directories(kinoko_modern_gpu PRIVATE
    include
    src/platform/resources
)
target_compile_definitions(kinoko_modern_gpu PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
set(KINOKO_SQUIRREL2_ROOT
    "${CMAKE_SOURCE_DIR}/third_party/squirrel-2.2.2"
    CACHE PATH
    "Squirrel 2.2.2 source root for compilation and verified C++ runtime helpers")
# Generated C callers use the public API; only representation conversions
# remain in squirrel_api_types.h. Do not expose private VM layouts to C.
target_include_directories(kinoko_modern_gpu PRIVATE "${KINOKO_SQUIRREL2_ROOT}/include")
target_include_directories(kinoko_native_methods PRIVATE "${KINOKO_SQUIRREL2_ROOT}/include")
option(KINOKO_RETDEC_DISABLE_TRACE
    "Default to quiet output; KINOKO_TRACE=1 enables tracing without a rebuild"
    ON)
option(KINOKO_RETDEC_TRACE_FILTER
    "Keep only graphics/audio/input markers in RetDec diagnostic traces"
    OFF)
option(KINOKO_CAPTURE_FIRST_CHANCE
    "Default to first-fault context and full-memory dumps for diagnostic runs"
    OFF)
option(KINOKO_CAPTURE_SCRIPT_FAILURE "Capture the first VM script error before unwinding" OFF)
option(KINOKO_RETDEC_TRACE_ERRORS_ONLY "Only write VM failures and exception markers" OFF)
if(KINOKO_CAPTURE_SCRIPT_FAILURE)
    target_compile_definitions(kinoko_modern_gpu PRIVATE RETDEC_CAPTURE_SCRIPT_FAILURE)
endif()
if(KINOKO_RETDEC_TRACE_ERRORS_ONLY)
    target_compile_definitions(kinoko_modern_gpu PRIVATE RETDEC_TRACE_ERRORS_ONLY)
endif()
if(KINOKO_CAPTURE_FIRST_CHANCE)
    target_compile_definitions(kinoko_modern_gpu PRIVATE RETDEC_CAPTURE_FIRST_CHANCE)
endif()
option(KINOKO_RETDEC_DIAGNOSTIC_NO_BGM_SERVICE
    "Disable background BGM ring-buffer service for diagnosis"
    OFF)
option(KINOKO_RETDEC_DIAGNOSTIC_NO_BGM_WRITE
    "Skip BGM DirectSound writes for diagnosis"
    OFF)
set(KINOKO_RETDEC_MAP_FILE "" CACHE FILEPATH
    "Optional linker map file for the RetDec runtime target")
if(KINOKO_RETDEC_DISABLE_TRACE)
    target_compile_definitions(kinoko_modern_gpu PRIVATE
        RETDEC_DISABLE_TRACE RETDEC_DISABLE_RENDER_CAPTURE)
endif()
if(KINOKO_RETDEC_TRACE_FILTER)
    target_compile_definitions(kinoko_modern_gpu PRIVATE RETDEC_TRACE_FILTER)
endif()
if(KINOKO_RETDEC_DIAGNOSTIC_NO_BGM_SERVICE)
    target_compile_definitions(kinoko_modern_gpu PRIVATE
        RETDEC_DIAGNOSTIC_NO_BGM_SERVICE)
endif()
if(KINOKO_RETDEC_DIAGNOSTIC_NO_BGM_WRITE)
    target_compile_definitions(kinoko_modern_gpu PRIVATE
        RETDEC_DIAGNOSTIC_NO_BGM_WRITE)
endif()

if(NOT EXISTS "${KINOKO_SQUIRREL2_ROOT}/squirrel/sqvm.cpp")
    message(FATAL_ERROR
        "ACT source compilation requires Squirrel 2.2.2 at "
        "${KINOKO_SQUIRREL2_ROOT}")
endif()

# ACT compilation uses a separate VM; runtime compile APIs use the current VM.
# Runtime uses the supplied core; CallNative has one receiver-scope hook.
# All ABI and ownership adapters live in src/squirrel/.
add_library(kinoko_squirrel_cpp_vm STATIC
    src/squirrel/collision_callbacks.cpp
    src/reconstructed/act_frame_update.cpp
    src/reconstructed/act_frame_render.cpp
    src/reconstructed/act_draw_storage.cpp
    src/reconstructed/act_layer_access.cpp
    src/reconstructed/act_runtime_lifecycle.cpp
    src/reconstructed/act_lifetime.cpp
    src/reconstructed/act_layer_lifecycle.cpp
    src/reconstructed/act_script_lifecycle.cpp
    src/reconstructed/act_serializable.cpp
    src/reconstructed/actor_owner_list.cpp
    src/reconstructed/actor_pool.cpp
    src/reconstructed/timer_events.cpp
    src/reconstructed/application_runtime.cpp
    src/reconstructed/game_runtime.cpp
    src/reconstructed/runtime_bootstrap.cpp
    src/reconstructed/scene_operations.cpp
    src/squirrel/game_script_api.cpp
    src/squirrel/game_script_entries.cpp
    src/reconstructed/scene_queue.cpp
    src/reconstructed/file_io.cpp
    src/reconstructed/archive_store.cpp
    src/reconstructed/archive_random.cpp
    src/reconstructed/render_target.cpp
    src/reconstructed/render_queue.cpp
    src/reconstructed/string_layout_render.cpp
    src/reconstructed/string_render.cpp
    src/reconstructed/string_font.cpp
    src/reconstructed/string_font_configure.cpp
    src/reconstructed/string_text.cpp
    src/reconstructed/string_glyph_cache.cpp
    src/reconstructed/act_document.cpp
    src/reconstructed/act_document_io.cpp
    src/reconstructed/act_document_resources.cpp
    src/reconstructed/act_document_association.cpp
    src/reconstructed/act_script_io.cpp
    src/reconstructed/act_texture_io.cpp
    src/reconstructed/map_layer_binding.cpp
    src/reconstructed/act_map.cpp
    src/reconstructed/act_layout.cpp
    src/squirrel/act_binding.cpp
    src/squirrel/act_view_binding.cpp
    src/squirrel/squirrel_legacy_api.cpp
    src/squirrel/squirrel_host_compat.cpp
    src/squirrel/squirrel_vm_bootstrap.cpp
    src/squirrel/actor_initialization.cpp
    src/reconstructed/script_callbacks.cpp
    src/squirrel/script_callback_invocation.cpp
    src/squirrel/actor_state.cpp
    src/squirrel/actor_diagnostics.cpp
    src/squirrel/actor_lifecycle.cpp
    src/squirrel/squirrel_native_calls.cpp
    src/squirrel/script_file.cpp
    src/squirrel/input_script_adapter.cpp
    src/squirrel/replay_runtime.cpp
    src/squirrel/squirrel_game_objects.cpp
    src/squirrel/squirrel_table_values.cpp
    src/squirrel/table_diagnostics.cpp
    src/squirrel/sqrat_object_bridge.cpp
    src/squirrel/native_property_bridge.cpp
    src/squirrel/squirrel_native_arguments.cpp
    src/squirrel/squirrel_class_binding.cpp
    src/squirrel/actor_registration.cpp
    src/squirrel/input_registration.cpp
    src/squirrel/global_registration.cpp
    src/squirrel/table_serialization.cpp
    src/squirrel/camera_map_binding.cpp
    src/squirrel/squirrel_native_variables.cpp
    src/squirrel/squirrel_method_dispatch.cpp
    src/reconstructed/squirrel_object.cpp
    src/reconstructed/native_instance.cpp
    src/squirrel/squirrel_source_runtime.cpp
    src/squirrel/squirrel_source_gc.cpp
    src/squirrel/squirrel_compile_bridge.cpp
    src/squirrel/squirrel_value_bridge.cpp
    src/squirrel/squirrel_operations.cpp
    src/squirrel/squirrel_thread.cpp
    src/squirrel/squirrel_csv.cpp
    src/squirrel/squirrel_generator_bridge.cpp
    src/squirrel/squirrel_array_bridge.cpp
    "${KINOKO_SQUIRREL2_ROOT}/sqstdlib/sqstdaux.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/sqstdlib/sqstdblob.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/sqstdlib/sqstdio.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/sqstdlib/sqstdmath.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/sqstdlib/sqstdrex.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/sqstdlib/sqstdstream.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/sqstdlib/sqstdstring.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/squirrel/sqapi.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/squirrel/sqbaselib.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/squirrel/sqclass.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/squirrel/sqcompiler.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/squirrel/sqdebug.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/squirrel/sqfuncstate.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/squirrel/sqlexer.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/squirrel/sqmem.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/squirrel/sqobject.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/squirrel/sqstate.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/squirrel/sqtable.cpp"
    "${KINOKO_SQUIRREL2_ROOT}/squirrel/sqvm.cpp"
)
target_link_libraries(kinoko_squirrel_cpp_vm PUBLIC kinoko_replay kinoko_native_control kinoko_zlib kinoko_platform kinoko_audio_output kinoko_file_service)
if(KINOKO_MATH_AUDIT)
    # application_runtime.cpp owns the checkpoints and needs the same definition as game_math.cpp.
    target_link_libraries(kinoko_squirrel_cpp_vm PRIVATE kinoko_actor_collision)
endif()
target_include_directories(kinoko_squirrel_cpp_vm PRIVATE
    third_party/stb
    "${KINOKO_SQUIRREL2_ROOT}/include"
    "${KINOKO_SQUIRREL2_ROOT}/squirrel"
    include
)
target_compile_definitions(kinoko_squirrel_cpp_vm PRIVATE
    WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
)
if(MSVC)
    target_compile_options(kinoko_squirrel_cpp_vm PRIVATE
        /permissive /Gy /wd4100 /wd4244 /wd4267 /wd4706
    )
endif()
include(cmake/Bindings.cmake)
target_link_libraries(kinoko_squirrel_cpp_vm PUBLIC kinoko_legacy_string kinoko_upstream_bindings)
target_link_libraries(kinoko_modern_gpu PRIVATE kinoko_squirrel_cpp_vm)
if(MSVC)
target_compile_options(kinoko_modern_gpu PRIVATE
    $<$<COMPILE_LANGUAGE:C>:/TC>
    "$<$<COMPILE_LANGUAGE:C,CXX>:/Gy;/wd4100;/wd4244;/wd4267;/wd4706>")
# Match the original PE subsystem version and its non-client frame metrics.
target_link_options(kinoko_modern_gpu PRIVATE /OPT:REF /OPT:ICF)
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    target_link_options(kinoko_modern_gpu PRIVATE /SUBSYSTEM:WINDOWS,5.01)
else()
    target_link_options(kinoko_modern_gpu PRIVATE /SUBSYSTEM:WINDOWS,6.00)
endif()
if(KINOKO_RETDEC_MAP_FILE)
    target_link_options(kinoko_modern_gpu PRIVATE "/MAP:${KINOKO_RETDEC_MAP_FILE}")
endif()
endif()

target_link_libraries(kinoko_modern_gpu PRIVATE
    kinoko_audio_runtime
    kinoko_actor_collision
    kinoko_native_methods
    kinoko_method_entries
    kinoko_retdec_support
    kinoko_diagnostics
    kinoko_zlib
)

if(WIN32)
    target_link_libraries(kinoko_modern_gpu PRIVATE user32 winmm dbghelp)
endif()
target_link_libraries(kinoko_native_methods PUBLIC kinoko_game_graphics)
foreach(target kinoko_native_methods kinoko_squirrel_cpp_vm kinoko_audio_runtime)
    target_link_libraries(${target} PUBLIC kinoko_runtime_services)
endforeach()
add_dependencies(kinoko_modern_gpu kinoko_gpu_shaders kinoko_font_assets)
add_executable(kinoko_savedata_file_contract tests/savedata_file_contract.cpp
    src/reconstructed/buffer_codec.cpp)
target_include_directories(kinoko_savedata_file_contract PRIVATE
    include "${KINOKO_SQUIRREL2_ROOT}/include")
target_link_libraries(kinoko_savedata_file_contract PRIVATE kinoko_squirrel_cpp_vm)
if(MSVC)
    target_link_options(kinoko_savedata_file_contract PRIVATE /OPT:REF /OPT:ICF)
endif()
add_test(NAME savedata_file_contract COMMAND kinoko_savedata_file_contract)
set_tests_properties(savedata_file_contract PROPERTIES TIMEOUT 60)
add_executable(kinoko_replay_runtime_contract tests/replay_runtime_contract.cpp src/reconstructed/actor_priority.cpp)
target_include_directories(kinoko_replay_runtime_contract PRIVATE include "${KINOKO_SQUIRREL2_ROOT}/include")
target_link_libraries(kinoko_replay_runtime_contract PRIVATE kinoko_squirrel_cpp_vm kinoko_input_actions)
if(MSVC)
    target_link_options(kinoko_replay_runtime_contract PRIVATE /OPT:REF /OPT:ICF)
endif()
add_test(NAME replay_runtime_contract COMMAND kinoko_replay_runtime_contract)
set_tests_properties(replay_runtime_contract PROPERTIES TIMEOUT 60)
if(WIN32)
    add_test(NAME replay_session_contract COMMAND powershell -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_SOURCE_DIR}/tests/replay_session_contract.ps1"
        -OutputRoot "${CMAKE_BINARY_DIR}/Testing/fixtures" -SessionScript "${CMAKE_SOURCE_DIR}/tools/replay_session.ps1")
endif()

add_executable(kinoko_input_script_contract tests/input_script_contract.cpp)
target_include_directories(kinoko_input_script_contract PRIVATE include "${KINOKO_SQUIRREL2_ROOT}/include")
target_link_libraries(kinoko_input_script_contract PRIVATE kinoko_squirrel_cpp_vm)
if(MSVC)
    target_link_options(kinoko_input_script_contract PRIVATE /OPT:REF /OPT:ICF)
endif()
add_test(NAME input_script_contract COMMAND kinoko_input_script_contract)

add_executable(kinoko_bytecode_wire_contract tests/bytecode_wire_contract.cpp)
target_include_directories(kinoko_bytecode_wire_contract PRIVATE "${KINOKO_SQUIRREL2_ROOT}/include")
target_link_libraries(kinoko_bytecode_wire_contract PRIVATE kinoko_squirrel_cpp_vm)
if(MSVC)
    target_link_options(kinoko_bytecode_wire_contract PRIVATE /OPT:REF /OPT:ICF)
endif()
add_test(NAME bytecode_wire_contract COMMAND kinoko_bytecode_wire_contract)
set_tests_properties(bytecode_wire_contract PROPERTIES TIMEOUT 60)
add_executable(kinoko_file_archive_contract tests/file_archive_contract.cpp tests/allocation_failure.cpp
    src/reconstructed/file_io.cpp src/reconstructed/archive_store.cpp
    src/reconstructed/archive_random.cpp)
target_include_directories(kinoko_file_archive_contract PRIVATE include)
target_link_libraries(kinoko_file_archive_contract PRIVATE kinoko_core kinoko_zlib kinoko_file_service)
add_test(NAME file_archive_contract COMMAND kinoko_file_archive_contract)
include(cmake/Mods.cmake)

add_executable(kinoko_bitmap_contract tests/bitmap_contract.cpp src/reconstructed/bitmap.cpp)
target_include_directories(kinoko_bitmap_contract PRIVATE include)
add_test(NAME bitmap_contract COMMAND kinoko_bitmap_contract)

add_executable(kinoko_actor_pool_contract tests/actor_pool_contract.cpp src/reconstructed/actor_pool.cpp)
target_include_directories(kinoko_actor_pool_contract PRIVATE include)
add_test(NAME actor_pool_contract COMMAND kinoko_actor_pool_contract)

add_executable(kinoko_actor_manager_contract tests/actor_manager_contract.cpp
    src/reconstructed/actor_manager.cpp src/reconstructed/actor_priority.cpp
    src/reconstructed/actor_owner_list.cpp src/reconstructed/native_buffer.cpp
    src/reconstructed/animation_storage.cpp src/reconstructed/integer_vector.cpp
    src/reconstructed/runtime_bootstrap.cpp)
target_include_directories(kinoko_actor_manager_contract PRIVATE include)
if(MSVC)
    target_compile_options(kinoko_actor_manager_contract PRIVATE /Od /RTC1)
endif()
add_test(NAME actor_manager_contract COMMAND kinoko_actor_manager_contract)

add_executable(kinoko_scene_operations_contract tests/scene_operations_contract.cpp
    src/reconstructed/scene_operations.cpp src/reconstructed/render_queue.cpp)
target_include_directories(kinoko_scene_operations_contract PRIVATE include)
if(MSVC)
    target_compile_options(kinoko_scene_operations_contract PRIVATE /O2 /fp:strict)
endif()
add_test(NAME scene_operations_contract COMMAND kinoko_scene_operations_contract)

add_executable(kinoko_string_atlas_contract tests/string_atlas_contract.cpp src/reconstructed/string_render.cpp)
target_link_libraries(kinoko_string_atlas_contract PRIVATE kinoko_legacy_string)
add_test(NAME string_atlas_contract COMMAND kinoko_string_atlas_contract)

add_executable(kinoko_act_layer_span_contract tests/act_layer_span_contract.cpp)
target_include_directories(kinoko_act_layer_span_contract PRIVATE include)
add_test(NAME act_layer_span_contract COMMAND kinoko_act_layer_span_contract)

add_executable(kinoko_act_script_text_contract tests/act_script_text_contract.cpp tests/allocation_failure.cpp)
target_include_directories(kinoko_act_script_text_contract PRIVATE include "${KINOKO_SQUIRREL2_ROOT}/include")
target_link_libraries(kinoko_act_script_text_contract PRIVATE kinoko_squirrel_cpp_vm kinoko_legacy_string)
add_test(NAME act_script_text_contract COMMAND kinoko_act_script_text_contract)

# Keep the focused build and CTest selection together. GPU readback remains manual.
add_custom_target(kinoko_compatibility_contracts)
function(kinoko_add_compatibility_contracts)
    foreach(name IN LISTS ARGN)
        add_dependencies(kinoko_compatibility_contracts kinoko_${name}_contract)
        set_tests_properties(${name}_contract PROPERTIES LABELS compatibility)
    endforeach()
endfunction()
kinoko_add_compatibility_contracts(
    map_layer_binding act_layer_span act_script_text actor_pool actor_manager bitmap savedata_file bytecode_wire
    file_archive script_random runtime_services tas_edit directory_search platform input_service input_actions input_script
    replay replay_runtime mod_resources mod_scripts scene_operations graphics_runtime gpu_resource string_runtime text_encoding
)

if(NOT WIN32)
    # Static reconstructed modules have bidirectional references. Repeat the group
    # on Apple (no GNU start-group); use CMake RESCAN on ELF platforms.
    if(APPLE)
        target_link_libraries(kinoko_modern_gpu PRIVATE kinoko_squirrel_cpp_vm kinoko_native_methods kinoko_squirrel_cpp_vm kinoko_native_methods kinoko_legacy_string kinoko_base_utilities kinoko_actor_collision)
    else()
        target_link_libraries(kinoko_modern_gpu PRIVATE "$<LINK_GROUP:RESCAN,kinoko_squirrel_cpp_vm,kinoko_native_methods,kinoko_audio_runtime,kinoko_upstream_bindings,kinoko_legacy_string,kinoko_base_utilities,kinoko_actor_collision>")
    endif()
    return() # Historical Windows-only test/tools targets below; portable contracts already exist.
endif()

add_executable(kinoko_archive_inspect
    tools/inspect_archive.cpp
)
target_include_directories(kinoko_archive_inspect PRIVATE include)
target_link_libraries(kinoko_archive_inspect PRIVATE kinoko_core)

add_executable(kinoko_asset_probe
    tools/probe_asset.cpp
)
target_include_directories(kinoko_asset_probe PRIVATE include)
target_link_libraries(kinoko_asset_probe PRIVATE kinoko_core)

add_executable(kinoko_dump_inspect
    tools/inspect_minidump.cpp
)
target_link_libraries(kinoko_dump_inspect PRIVATE dbghelp)

add_executable(kinoko_process_dump
    tools/capture_process_dump.cpp
)
target_link_libraries(kinoko_process_dump PRIVATE dbghelp)

add_executable(kinoko_archive_smoke
    tests/archive_smoke.cpp
)
target_include_directories(kinoko_archive_smoke PRIVATE include)
target_link_libraries(kinoko_archive_smoke PRIVATE kinoko_core)

set(KINOKO_REFERENCE_DIR "${CMAKE_SOURCE_DIR}/../6kinoko" CACHE PATH "Directory containing the original DAT files")
add_executable(kinoko_application_contract tests/application_contract.cpp tests/allocation_failure.cpp
    src/reconstructed/application_runtime.cpp src/reconstructed/scene_queue.cpp)
target_include_directories(kinoko_application_contract PRIVATE include)
target_compile_options(kinoko_application_contract PRIVATE /Gy /O2)
target_link_options(kinoko_application_contract PRIVATE /OPT:REF /OPT:ICF)
target_link_libraries(kinoko_application_contract PRIVATE kinoko_platform user32 gdi32 winmm
    kinoko_runtime_services kinoko_mod_resources)
add_test(NAME application_contract COMMAND kinoko_application_contract)

add_executable(kinoko_game_lifecycle_contract tests/game_lifecycle_contract.cpp
    src/reconstructed/game_runtime.cpp)
target_include_directories(kinoko_game_lifecycle_contract PRIVATE include)
target_compile_options(kinoko_game_lifecycle_contract PRIVATE /O2)
add_test(NAME game_lifecycle_contract COMMAND kinoko_game_lifecycle_contract)

add_executable(kinoko_game_script_contract tests/game_script_contract.cpp)
target_include_directories(kinoko_game_script_contract PRIVATE include
    "${KINOKO_SQUIRREL2_ROOT}/include" "${KINOKO_SQUIRREL2_ROOT}/squirrel")
target_link_libraries(kinoko_game_script_contract PRIVATE kinoko_squirrel_cpp_vm)
target_link_options(kinoko_game_script_contract PRIVATE /OPT:REF /OPT:ICF)
add_test(NAME game_script_contract COMMAND kinoko_game_script_contract)

add_test(
    NAME archive_smoke
    COMMAND kinoko_archive_smoke "${KINOKO_REFERENCE_DIR}"
)

add_executable(kinoko_quad_transform_contract tests/quad_transform_contract.cpp src/reconstructed/quad_transform.cpp src/reconstructed/angle_math.cpp)
target_include_directories(kinoko_quad_transform_contract PRIVATE include)
add_test(NAME quad_transform_contract COMMAND kinoko_quad_transform_contract)

add_executable(kinoko_angle_math_contract tests/angle_math_contract.cpp src/reconstructed/angle_math.cpp)
target_include_directories(kinoko_angle_math_contract PRIVATE include)
target_compile_options(kinoko_angle_math_contract PRIVATE /fp:strict)
add_test(NAME angle_math_contract COMMAND kinoko_angle_math_contract)

add_executable(kinoko_game_math_contract tests/game_math_contract.cpp)
target_link_libraries(kinoko_game_math_contract PRIVATE kinoko_actor_collision)
target_compile_options(kinoko_game_math_contract PRIVATE /fp:strict)
add_test(NAME game_math_contract COMMAND kinoko_game_math_contract)

add_executable(kinoko_legacy_abi_contract tests/legacy_abi_contract.cpp)
target_link_libraries(kinoko_legacy_abi_contract PRIVATE kinoko_legacy_abi)
add_test(NAME legacy_abi_contract COMMAND kinoko_legacy_abi_contract)

add_executable(kinoko_sprite_rect_contract tests/sprite_rect_contract.cpp src/reconstructed/sprite_rect.cpp)
target_include_directories(kinoko_sprite_rect_contract PRIVATE include)
add_test(NAME sprite_rect_contract COMMAND kinoko_sprite_rect_contract)

add_executable(kinoko_diagnostics_capture tests/diagnostics_capture.cpp)
target_link_libraries(kinoko_diagnostics_capture PRIVATE kinoko_diagnostics dbghelp)
add_test(NAME diagnostics_capture COMMAND kinoko_diagnostics_capture)

add_executable(kinoko_upstream_bindings_contract tests/upstream_bindings_contract.cpp)
target_include_directories(kinoko_upstream_bindings_contract PRIVATE "${KINOKO_SQUIRREL2_ROOT}/squirrel" "${KINOKO_SQPLUS_DIR}"
    "${KINOKO_BINDING_ROOT}/third_party/sqrat-0.8.1/include")
target_link_libraries(kinoko_upstream_bindings_contract PRIVATE kinoko_squirrel_cpp_vm)
add_test(NAME upstream_bindings_contract COMMAND kinoko_upstream_bindings_contract)
set_tests_properties(upstream_bindings_contract PROPERTIES TIMEOUT 120)

add_executable(kinoko_script_callback_status_contract tests/script_callback_status_contract.cpp
    src/squirrel/script_callback_invocation.cpp)
target_include_directories(kinoko_script_callback_status_contract PRIVATE
    include "${KINOKO_SQUIRREL2_ROOT}/include")
add_test(NAME script_callback_status_contract COMMAND kinoko_script_callback_status_contract)

add_executable(kinoko_squirrel_source_vm_contract tests/squirrel_source_vm_contract.cpp)
target_include_directories(kinoko_squirrel_source_vm_contract PRIVATE
    include "${KINOKO_SQUIRREL2_ROOT}/include")
target_link_libraries(kinoko_squirrel_source_vm_contract PRIVATE kinoko_squirrel_cpp_vm)
target_link_options(kinoko_squirrel_source_vm_contract PRIVATE /OPT:REF /OPT:ICF)
add_test(NAME squirrel_source_vm_contract COMMAND kinoko_squirrel_source_vm_contract)
set_tests_properties(squirrel_source_vm_contract PROPERTIES TIMEOUT 60)

add_executable(kinoko_native_record_view_contract tests/native_record_view_contract.cpp)
target_include_directories(kinoko_native_record_view_contract PRIVATE include)
add_test(NAME native_record_view_contract COMMAND kinoko_native_record_view_contract)

add_executable(kinoko_actor_records_contract tests/actor_records_contract.cpp)
target_include_directories(kinoko_actor_records_contract PRIVATE include)
target_link_libraries(kinoko_actor_records_contract PRIVATE kinoko_native_methods)
add_test(NAME actor_records_contract COMMAND kinoko_actor_records_contract)

add_executable(kinoko_com_owner_contract tests/com_owner_contract.cpp)
target_include_directories(kinoko_com_owner_contract PRIVATE include)
add_test(NAME com_owner_contract COMMAND kinoko_com_owner_contract)

add_executable(kinoko_vorbis_decoder_contract tests/vorbis_decoder_contract.cpp)
target_link_libraries(kinoko_vorbis_decoder_contract PRIVATE kinoko_vorbis_decoder kinoko_vorbisenc)
add_test(NAME vorbis_decoder_contract COMMAND kinoko_vorbis_decoder_contract --snapshot "${CMAKE_BINARY_DIR}/vorbis-snapshot.bin")

add_executable(kinoko_audio_runtime_contract tests/audio_runtime_contract.cpp tests/allocation_failure.cpp)
target_include_directories(kinoko_audio_runtime_contract PRIVATE include)
target_compile_definitions(kinoko_audio_runtime_contract PRIVATE _CRT_SECURE_NO_WARNINGS)
target_link_libraries(kinoko_audio_runtime_contract PRIVATE kinoko_audio_output kinoko_vorbis_decoder
    kinoko_actor_collision kinoko_runtime_services)
add_test(NAME audio_runtime_contract COMMAND kinoko_audio_runtime_contract)
set_tests_properties(audio_runtime_contract PROPERTIES TIMEOUT 60)

add_executable(kinoko_squirrel_c_api_contract
    tests/squirrel_c_api_contract.c tests/squirrel_c_api_driver.cpp)
target_include_directories(kinoko_squirrel_c_api_contract PRIVATE include
    "${KINOKO_SQUIRREL2_ROOT}/include")
target_link_libraries(kinoko_squirrel_c_api_contract PRIVATE kinoko_squirrel_cpp_vm)
target_link_options(kinoko_squirrel_c_api_contract PRIVATE /OPT:REF /OPT:ICF)
add_test(NAME squirrel_c_api_contract COMMAND kinoko_squirrel_c_api_contract)
set_tests_properties(squirrel_c_api_contract PROPERTIES TIMEOUT 60)

add_executable(kinoko_legacy_method_entries_contract tests/legacy_method_entries_contract.cpp)
target_link_libraries(kinoko_legacy_method_entries_contract PRIVATE kinoko_legacy_abi)
add_test(NAME legacy_method_entries_contract COMMAND kinoko_legacy_method_entries_contract)

add_executable(kinoko_legacy_string_contract tests/legacy_string_contract.cpp)
target_link_libraries(kinoko_legacy_string_contract PRIVATE kinoko_legacy_string)
target_compile_options(kinoko_legacy_string_contract PRIVATE /Od /RTC1)
add_test(NAME legacy_string_contract COMMAND kinoko_legacy_string_contract)

# These scoped owners call reconstructed C++ functions through C-linkage ports.
# /EHsc incorrectly promises that such ports cannot throw; /EHsc- retains
# synchronous C++ unwinding without enabling asynchronous SEH recovery.
# Apply to the production sources as well as the fault-injection test caller.
set_source_files_properties(src/reconstructed/scene_operations.cpp PROPERTIES COMPILE_OPTIONS "/fp:strict")

set_source_files_properties(
    src/squirrel/game_script_api.cpp
    src/squirrel/global_registration.cpp
    src/squirrel/actor_initialization.cpp
    src/squirrel/script_callback_invocation.cpp
    src/squirrel/squirrel_source_runtime.cpp
    tests/actor_initialization_contract.cpp
    tests/script_callback_status_contract.cpp
    src/reconstructed/act_document_io.cpp
    src/reconstructed/stage_runtime.cpp
    src/reconstructed/act_source.cpp
    tests/act_document_contract.cpp
    tests/stage_owner_contract.cpp
    src/reconstructed/act_document.cpp
    src/reconstructed/act_document_clone.cpp
    src/reconstructed/map_loading.cpp
    src/squirrel/act_binding.cpp
    src/squirrel/act_view_binding.cpp
    PROPERTIES COMPILE_OPTIONS "/EHsc-")

add_executable(kinoko_act_layer_contract
    tests/act_layer_contract.cpp src/reconstructed/act_layer_access.cpp)
target_include_directories(kinoko_act_layer_contract PRIVATE include)
target_compile_options(kinoko_act_layer_contract PRIVATE /O2)
add_test(NAME act_layer_contract COMMAND kinoko_act_layer_contract)

add_executable(kinoko_act_clock_contract tests/act_clock_contract.cpp)
target_include_directories(kinoko_act_clock_contract PRIVATE include)
target_compile_options(kinoko_act_clock_contract PRIVATE /O2)
add_test(NAME act_clock_contract COMMAND kinoko_act_clock_contract)

add_executable(kinoko_act_association_contract
    tests/act_association_contract.cpp src/reconstructed/act_document_association.cpp
    src/reconstructed/act_array.cpp)
target_include_directories(kinoko_act_association_contract PRIVATE include)
target_compile_options(kinoko_act_association_contract PRIVATE /O2)
add_test(NAME act_association_contract COMMAND kinoko_act_association_contract)

add_executable(kinoko_act_resource_pass_contract
    tests/act_resource_pass_contract.cpp src/reconstructed/act_document_resources.cpp)
target_include_directories(kinoko_act_resource_pass_contract PRIVATE include)
target_link_libraries(kinoko_act_resource_pass_contract PRIVATE kinoko_legacy_string)
target_compile_options(kinoko_act_resource_pass_contract PRIVATE /O2)
add_test(NAME act_resource_pass_contract COMMAND kinoko_act_resource_pass_contract)

add_executable(kinoko_act_document_contract
    tests/act_document_contract.cpp
    src/reconstructed/act_document_io.cpp)
target_include_directories(kinoko_act_document_contract PRIVATE include)
target_link_libraries(kinoko_act_document_contract PRIVATE kinoko_legacy_string)
target_compile_options(kinoko_act_document_contract PRIVATE /Od /RTC1)
add_test(NAME act_document_contract COMMAND kinoko_act_document_contract)
add_executable(kinoko_act_document_optimized_contract
    tests/act_document_contract.cpp src/reconstructed/act_document_io.cpp)
target_include_directories(kinoko_act_document_optimized_contract PRIVATE include)
target_link_libraries(kinoko_act_document_optimized_contract PRIVATE kinoko_legacy_string)
target_compile_options(kinoko_act_document_optimized_contract PRIVATE /O2)
add_test(NAME act_document_optimized_contract COMMAND kinoko_act_document_optimized_contract)

add_executable(kinoko_stage_owner_contract
    tests/stage_owner_contract.cpp tests/allocation_failure.cpp
    src/reconstructed/stage_runtime.cpp src/reconstructed/stage_cleanup.cpp
    src/reconstructed/act_source.cpp src/reconstructed/integer_map.cpp)
target_include_directories(kinoko_stage_owner_contract PRIVATE include "${KINOKO_SQUIRREL2_ROOT}/include")
target_compile_options(kinoko_stage_owner_contract PRIVATE /O2)
add_test(NAME stage_owner_contract COMMAND kinoko_stage_owner_contract)

add_executable(kinoko_act_runtime_owner_contract tests/act_runtime_owner_contract.cpp tests/allocation_failure.cpp
    src/reconstructed/act_runtime_lifecycle.cpp)
target_include_directories(kinoko_act_runtime_owner_contract PRIVATE include
    "${KINOKO_SQUIRREL2_ROOT}/include" "${KINOKO_SQUIRREL2_ROOT}/squirrel")
target_link_libraries(kinoko_act_runtime_owner_contract PRIVATE kinoko_squirrel_cpp_vm kinoko_legacy_string)
add_test(NAME act_runtime_owner_contract COMMAND kinoko_act_runtime_owner_contract)
# This is the real CFileReader + ACT payload + source/runtime/cleanup path.
# Its generated ACT fixture needs neither DAT files nor graphics/VM startup.


set_tests_properties(legacy_string_contract PROPERTIES TIMEOUT 60)

add_executable(kinoko_retdec_memory_contract tests/retdec_memory_contract.cpp)
target_link_libraries(kinoko_retdec_memory_contract PRIVATE kinoko_retdec_support)
add_test(NAME retdec_memory_contract COMMAND kinoko_retdec_memory_contract)

add_executable(kinoko_diagnostics_filter_contract tests/diagnostics_filter_contract.cpp)
target_include_directories(kinoko_diagnostics_filter_contract PRIVATE include)
add_test(NAME diagnostics_filter_contract COMMAND kinoko_diagnostics_filter_contract)

add_executable(kinoko_squirrel_refcount_contract tests/squirrel_refcount_contract.cpp)
target_include_directories(kinoko_squirrel_refcount_contract PRIVATE include
    "${KINOKO_SQUIRREL2_ROOT}/include" "${KINOKO_SQUIRREL2_ROOT}/squirrel")
target_link_libraries(kinoko_squirrel_refcount_contract PRIVATE kinoko_squirrel_cpp_vm kinoko_legacy_abi)
add_test(NAME squirrel_refcount_contract COMMAND kinoko_squirrel_refcount_contract)

add_executable(kinoko_squirrel_vm_bootstrap_contract tests/squirrel_vm_bootstrap_contract.cpp
    tests/allocation_failure.cpp)
target_include_directories(kinoko_squirrel_vm_bootstrap_contract PRIVATE include "${KINOKO_SQUIRREL2_ROOT}/include")
target_link_libraries(kinoko_squirrel_vm_bootstrap_contract PRIVATE kinoko_squirrel_cpp_vm)
add_test(NAME squirrel_vm_bootstrap_contract COMMAND kinoko_squirrel_vm_bootstrap_contract)

add_executable(kinoko_squirrel_host_object_contract tests/squirrel_host_object_contract.cpp)
target_include_directories(kinoko_squirrel_host_object_contract PRIVATE include
    "${KINOKO_SQUIRREL2_ROOT}/include" "${KINOKO_SQUIRREL2_ROOT}/squirrel")
target_link_libraries(kinoko_squirrel_host_object_contract PRIVATE kinoko_squirrel_cpp_vm)
add_test(NAME squirrel_host_object_contract COMMAND kinoko_squirrel_host_object_contract)
set_tests_properties(squirrel_host_object_contract PROPERTIES TIMEOUT 60)

add_executable(kinoko_squirrel_pair_contract tests/squirrel_pair_contract.cpp)
target_include_directories(kinoko_squirrel_pair_contract PRIVATE include
    "${KINOKO_SQUIRREL2_ROOT}/include" "${KINOKO_SQUIRREL2_ROOT}/squirrel")
target_link_libraries(kinoko_squirrel_pair_contract PRIVATE kinoko_squirrel_cpp_vm)
target_link_options(kinoko_squirrel_pair_contract PRIVATE /OPT:REF /OPT:ICF)
add_test(NAME squirrel_pair_contract COMMAND kinoko_squirrel_pair_contract)
set_tests_properties(squirrel_pair_contract PROPERTIES TIMEOUT 60)

foreach(contract IN ITEMS sqrat_object native_property)
    add_executable(kinoko_${contract}_contract tests/${contract}_contract.cpp)
    target_include_directories(kinoko_${contract}_contract PRIVATE include
        "${KINOKO_SQUIRREL2_ROOT}/include" "${KINOKO_SQUIRREL2_ROOT}/squirrel")
    target_link_libraries(kinoko_${contract}_contract PRIVATE kinoko_squirrel_cpp_vm)
    add_test(NAME ${contract}_contract COMMAND kinoko_${contract}_contract)
    set_tests_properties(${contract}_contract PROPERTIES TIMEOUT 60)
endforeach()
add_executable(kinoko_squirrel_binding_contract tests/squirrel_binding_contract.cpp)
target_include_directories(kinoko_squirrel_binding_contract PRIVATE include
    "${KINOKO_SQUIRREL2_ROOT}/include" "${KINOKO_SQUIRREL2_ROOT}/squirrel")
target_link_libraries(kinoko_squirrel_binding_contract PRIVATE kinoko_squirrel_cpp_vm kinoko_legacy_abi)
target_link_options(kinoko_squirrel_binding_contract PRIVATE /OPT:REF /OPT:ICF)
add_test(NAME squirrel_binding_contract COMMAND kinoko_squirrel_binding_contract)
set_tests_properties(squirrel_binding_contract PROPERTIES TIMEOUT 60)

foreach(contract IN ITEMS squirrel_native_calls squirrel_game_objects)
    add_executable(kinoko_${contract}_contract tests/${contract}_contract.cpp)
    target_include_directories(kinoko_${contract}_contract PRIVATE include
        "${KINOKO_SQUIRREL2_ROOT}/include" "${KINOKO_SQUIRREL2_ROOT}/squirrel")
    target_link_libraries(kinoko_${contract}_contract PRIVATE kinoko_squirrel_cpp_vm)
    target_link_options(kinoko_${contract}_contract PRIVATE /OPT:REF /OPT:ICF)
    add_test(NAME ${contract}_contract COMMAND kinoko_${contract}_contract)
    set_tests_properties(${contract}_contract PROPERTIES TIMEOUT 60)
endforeach()

add_executable(kinoko_act_callback_ownership_contract tests/act_callback_ownership_contract.cpp
    src/reconstructed/act_layer_clone.cpp src/reconstructed/act_array.cpp src/reconstructed/act_list.cpp)
target_include_directories(kinoko_act_callback_ownership_contract PRIVATE include "${KINOKO_SQUIRREL2_ROOT}/include")
target_link_libraries(kinoko_act_callback_ownership_contract PRIVATE kinoko_squirrel_cpp_vm kinoko_legacy_string)
target_link_options(kinoko_act_callback_ownership_contract PRIVATE /OPT:REF /OPT:ICF)
add_test(NAME act_callback_ownership_contract COMMAND kinoko_act_callback_ownership_contract)
set_tests_properties(act_callback_ownership_contract PROPERTIES TIMEOUT 60)

# /RTC1 checks caller/callee stack agreement without hand-written ESP probes.
add_executable(kinoko_boost_control_contract tests/boost_control_contract.cpp)
target_include_directories(kinoko_boost_control_contract PRIVATE "${KINOKO_BOOST_ROOT}")
target_link_libraries(kinoko_boost_control_contract PRIVATE kinoko_boost_count)
add_test(NAME boost_control_contract COMMAND kinoko_boost_control_contract)
set_tests_properties(boost_control_contract PROPERTIES TIMEOUT 120)

add_executable(kinoko_native_control_contract tests/native_control_contract.cpp)
add_executable(kinoko_base_utilities_contract tests/base_utilities_contract.cpp)
target_link_libraries(kinoko_base_utilities_contract PRIVATE kinoko_base_utilities)
add_test(NAME base_utilities_contract COMMAND kinoko_base_utilities_contract)
target_include_directories(kinoko_native_control_contract PRIVATE "${KINOKO_BOOST_ROOT}")
target_link_libraries(kinoko_native_control_contract PRIVATE kinoko_native_control)
add_test(NAME native_control_contract COMMAND kinoko_native_control_contract)
set_tests_properties(native_control_contract PROPERTIES TIMEOUT 120)

add_executable(kinoko_camera_contract tests/camera_contract.cpp
    src/reconstructed/camera_runtime.cpp src/reconstructed/camera_projection.cpp)
target_include_directories(kinoko_camera_contract PRIVATE include)
add_test(NAME camera_contract COMMAND kinoko_camera_contract)

add_executable(kinoko_map_chip_cache_contract tests/map_chip_cache_contract.cpp tests/allocation_failure.cpp
    src/reconstructed/map_chip_cache.cpp src/reconstructed/act_map.cpp
    src/reconstructed/map_layout_lifetime.cpp src/reconstructed/native_buffer.cpp)
target_include_directories(kinoko_map_chip_cache_contract PRIVATE include)
add_test(NAME map_chip_cache_contract COMMAND kinoko_map_chip_cache_contract)

add_executable(kinoko_map_visible_contract tests/map_visible_contract.cpp)
target_include_directories(kinoko_map_visible_contract PRIVATE include)
add_test(NAME map_visible_contract COMMAND kinoko_map_visible_contract)

add_executable(kinoko_actor_render_contract tests/actor_render_contract.cpp)
target_include_directories(kinoko_actor_render_contract PRIVATE include)
target_link_libraries(kinoko_actor_render_contract PRIVATE kinoko_native_methods)
add_test(NAME actor_render_contract COMMAND kinoko_actor_render_contract)

add_executable(kinoko_pat_animation_contract tests/pat_animation_contract.cpp tests/allocation_failure.cpp)
target_include_directories(kinoko_pat_animation_contract PRIVATE include)
target_link_libraries(kinoko_pat_animation_contract PRIVATE kinoko_native_methods)
add_test(NAME pat_animation_contract COMMAND kinoko_pat_animation_contract)

add_executable(kinoko_act_key_clone_contract tests/act_key_clone_contract.cpp src/reconstructed/act_key_clone.cpp)
target_link_libraries(kinoko_act_key_clone_contract PRIVATE kinoko_legacy_string)
add_test(NAME act_key_clone_contract COMMAND kinoko_act_key_clone_contract)

add_executable(kinoko_collision_support_contract tests/collision_support_contract.cpp)
target_link_libraries(kinoko_collision_support_contract PRIVATE kinoko_native_methods kinoko_actor_collision kinoko_native_control)
add_test(NAME collision_support_contract COMMAND kinoko_collision_support_contract)

add_executable(kinoko_actor_initialization_contract tests/actor_initialization_contract.cpp
    src/squirrel/actor_initialization.cpp)
target_include_directories(kinoko_actor_initialization_contract PRIVATE include
    "${KINOKO_SQUIRREL2_ROOT}/include")
target_compile_options(kinoko_actor_initialization_contract PRIVATE /Od /RTC1)
add_test(NAME actor_initialization_contract COMMAND kinoko_actor_initialization_contract)

add_executable(kinoko_actor_lifecycle_contract tests/actor_lifecycle_contract.cpp)
target_include_directories(kinoko_actor_lifecycle_contract PRIVATE include "${KINOKO_BOOST_ROOT}"
    "${KINOKO_SQUIRREL2_ROOT}/include" "${KINOKO_SQUIRREL2_ROOT}/squirrel")
target_link_libraries(kinoko_actor_lifecycle_contract PRIVATE kinoko_squirrel_cpp_vm kinoko_legacy_abi)
target_compile_options(kinoko_actor_lifecycle_contract PRIVATE /Od /RTC1)
target_link_options(kinoko_actor_lifecycle_contract PRIVATE /OPT:REF /OPT:ICF)
add_test(NAME actor_lifecycle_contract COMMAND kinoko_actor_lifecycle_contract)
set_tests_properties(actor_lifecycle_contract PROPERTIES TIMEOUT 120)


# Compile-only handoff: execution remains user-controlled.
add_executable(kinoko_map_loading_contract tests/map_loading_contract.cpp
    src/reconstructed/map_loading.cpp)
target_include_directories(kinoko_map_loading_contract PRIVATE include "${KINOKO_SQUIRREL2_ROOT}/include")
target_compile_options(kinoko_map_loading_contract PRIVATE /O2 /EHsc-)
add_test(NAME map_loading_contract COMMAND kinoko_map_loading_contract)

add_executable(kinoko_map_manager_contract tests/map_manager_contract.cpp tests/allocation_failure.cpp
    src/reconstructed/map_manager.cpp src/reconstructed/map_copy.cpp
    src/reconstructed/map_containers.cpp)
target_include_directories(kinoko_map_manager_contract PRIVATE include)
target_compile_options(kinoko_map_manager_contract PRIVATE /O2 /fp:strict)
add_test(NAME map_manager_contract COMMAND kinoko_map_manager_contract)

add_executable(kinoko_map_activation_contract tests/map_activation_contract.cpp tests/allocation_failure.cpp
    src/reconstructed/map_activation.cpp src/reconstructed/map_containers.cpp)
target_include_directories(kinoko_map_activation_contract PRIVATE include
    "${KINOKO_SQUIRREL2_ROOT}/include" "${KINOKO_SQUIRREL2_ROOT}/squirrel")
target_link_libraries(kinoko_map_activation_contract PRIVATE kinoko_squirrel_cpp_vm)
target_link_options(kinoko_map_activation_contract PRIVATE /OPT:REF /OPT:ICF)
add_test(NAME map_activation_contract COMMAND kinoko_map_activation_contract)

add_executable(kinoko_actor_state_contract tests/actor_state_contract.cpp src/squirrel/actor_state.cpp)
target_include_directories(kinoko_actor_state_contract PRIVATE include)
target_compile_options(kinoko_actor_state_contract PRIVATE /O2)
add_test(NAME actor_state_contract COMMAND kinoko_actor_state_contract)

add_executable(kinoko_input_keys_contract tests/input_keys_contract.cpp src/reconstructed/input_keys.cpp)
target_include_directories(kinoko_input_keys_contract PRIVATE include)
add_test(NAME input_keys_contract COMMAND kinoko_input_keys_contract)

add_executable(kinoko_input_device_contract tests/input_device_contract.cpp src/reconstructed/physical_input.cpp)
target_include_directories(kinoko_input_device_contract PRIVATE include)
add_test(NAME input_device_contract COMMAND kinoko_input_device_contract)

add_executable(kinoko_input_cluster_contract tests/input_cluster_contract.cpp src/reconstructed/input_aggregation.cpp)
target_include_directories(kinoko_input_cluster_contract PRIVATE include)
add_test(NAME input_cluster_contract COMMAND kinoko_input_cluster_contract)

add_executable(kinoko_input_copy_contract tests/input_copy_contract.cpp src/reconstructed/input_copy.cpp src/reconstructed/input_aggregation.cpp src/reconstructed/input_keys.cpp)
target_include_directories(kinoko_input_copy_contract PRIVATE include)
add_test(NAME input_copy_contract COMMAND kinoko_input_copy_contract)

add_executable(kinoko_input_frame_contract tests/input_frame_contract.cpp tests/allocation_failure.cpp
    src/reconstructed/input_frame.cpp src/reconstructed/input_copy.cpp src/reconstructed/input_aggregation.cpp
    src/reconstructed/input_keys.cpp src/reconstructed/input_runtime.cpp)
target_link_libraries(kinoko_input_frame_contract PRIVATE kinoko_input_service kinoko_file_service kinoko_runtime_services)
add_test(NAME input_frame_contract COMMAND kinoko_input_frame_contract)

kinoko_add_compatibility_contracts(
    script_callback_status string_atlas input_device input_frame act_key_clone act_association map_chip_cache collision_support
    pat_animation audio_runtime act_callback_ownership squirrel_source_vm squirrel_vm_bootstrap squirrel_native_calls
    game_script game_lifecycle application sqrat_object squirrel_game_objects squirrel_host_object
    act_document_optimized act_resource_pass act_runtime_owner stage_owner map_manager map_activation map_loading
)
# This Windows-only fixture runs in PowerShell, without a corresponding binary.
set_tests_properties(replay_session_contract PROPERTIES LABELS compatibility)

set(KINOKO_TOOL_TARGETS
    kinoko_map_loading_contract
    kinoko_input_frame_contract
    kinoko_input_copy_contract
    kinoko_input_cluster_contract
    kinoko_input_device_contract
    kinoko_input_keys_contract


    kinoko_bitmap_contract
    kinoko_string_atlas_contract
    kinoko_actor_state_contract kinoko_actor_initialization_contract
    kinoko_map_manager_contract kinoko_map_activation_contract
    kinoko_scene_operations_contract
    kinoko_game_script_contract
    kinoko_game_lifecycle_contract
    kinoko_squirrel_vm_bootstrap_contract
    kinoko_file_archive_contract
    kinoko_act_layer_contract
    kinoko_act_clock_contract
    kinoko_act_document_optimized_contract
    kinoko_act_resource_pass_contract
    kinoko_act_association_contract
    kinoko_stage_owner_contract
    kinoko_act_runtime_owner_contract
    kinoko_act_document_contract
    kinoko_boost_control_contract
    kinoko_upstream_bindings_contract kinoko_sprite_rect_contract
    kinoko_vorbis_decoder_contract
    kinoko_native_control_contract
    kinoko_legacy_string_contract

    kinoko_native_record_view_contract
    kinoko_actor_records_contract
    kinoko_com_owner_contract
    kinoko_audio_runtime_contract
    kinoko_squirrel_c_api_contract kinoko_bytecode_wire_contract kinoko_script_callback_status_contract
    kinoko_actor_lifecycle_contract
    kinoko_actor_manager_contract kinoko_application_contract kinoko_base_utilities_contract
    kinoko_actor_render_contract


    kinoko_map_chip_cache_contract
    kinoko_map_visible_contract
    kinoko_camera_contract


    kinoko_pat_animation_contract kinoko_act_key_clone_contract kinoko_collision_support_contract
    kinoko_archive_inspect kinoko_archive_smoke
    kinoko_asset_probe kinoko_dump_inspect kinoko_process_dump
    kinoko_legacy_abi_contract kinoko_game_math_contract

    kinoko_diagnostics_capture
    kinoko_squirrel_source_vm_contract
    kinoko_savedata_file_contract
    kinoko_legacy_method_entries_contract kinoko_retdec_memory_contract
    kinoko_diagnostics_filter_contract kinoko_squirrel_refcount_contract
    kinoko_squirrel_host_object_contract
    kinoko_squirrel_pair_contract
    kinoko_sqrat_object_contract kinoko_native_property_contract
    kinoko_squirrel_binding_contract
    kinoko_squirrel_native_calls_contract kinoko_squirrel_game_objects_contract kinoko_act_callback_ownership_contract
)

option(KINOKO_BUILD_ORIGINAL_ORACLE "Build offline original-PE VM comparison tool" OFF)
if(KINOKO_BUILD_ORIGINAL_ORACLE)
    add_library(kinoko_original_vm_probe SHARED tools/original_vm_oracle.cpp)
    target_include_directories(kinoko_original_vm_probe PRIVATE include)
    target_link_libraries(kinoko_original_vm_probe PRIVATE kinoko_squirrel_cpp_vm kinoko_actor_collision)
    add_executable(kinoko_original_vm_oracle tools/original_vm_oracle_host.cpp)
    list(APPEND KINOKO_TOOL_TARGETS kinoko_original_vm_oracle kinoko_original_vm_probe)
endif()

# Migration contracts are compiled with every Win32 build. Execution remains
# opt-in, separate from the existing CI asset-free test selection (AGENTS.md).
add_executable(kinoko_act_layer_storage_contract tests/act_layer_storage_contract.cpp)
target_include_directories(kinoko_act_layer_storage_contract PRIVATE include)
target_compile_options(kinoko_act_layer_storage_contract PRIVATE /O2)
option(KINOKO_REGISTER_MIGRATION_TESTS "Register opt-in migration contracts" OFF)
if(KINOKO_REGISTER_MIGRATION_TESTS)
    add_test(NAME act_layer_storage_contract COMMAND kinoko_act_layer_storage_contract)
endif()

list(APPEND KINOKO_TOOL_TARGETS kinoko_act_layer_storage_contract)

foreach(config Debug Release RelWithDebInfo MinSizeRel)
    string(TOUPPER "${config}" config_upper)
    set_target_properties(
        ${KINOKO_TOOL_TARGETS}
        PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY_${config_upper} "${KINOKO_RUNTIME_DIR}/tools"
        PDB_OUTPUT_DIRECTORY_${config_upper} "${KINOKO_RUNTIME_DIR}/tools"
    )
endforeach()

set_source_files_properties(src/reconstructed/map_manager.cpp PROPERTIES COMPILE_OPTIONS "/fp:strict")

# Angle lookup must honor the caller rounding mode and original float stores.
set_source_files_properties(src/reconstructed/angle_math.cpp PROPERTIES COMPILE_OPTIONS "/fp:strict")

include(cmake/GameRenderer.cmake)
