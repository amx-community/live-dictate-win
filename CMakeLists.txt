cmake_minimum_required(VERSION 3.24)
project(live_dictate_win VERSION 0.2.0 LANGUAGES C CXX RC)

if (NOT WIN32)
    message(FATAL_ERROR "live-dictate-win is a Windows app")
endif()
if (NOT (CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC"))
    message(WARNING "Build with clang-cl: MSVC's cl has no optimized_v1 kernels and no AMX paths in audio.cpp")
endif()

set(LDW_AUDIOCPP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/audio.cpp" CACHE PATH
    "audio.cpp source tree (amx-community/audio.cpp, branch win-amx-2)")
if (NOT EXISTS "${LDW_AUDIOCPP_DIR}/include/audiocpp.h")
    message(FATAL_ERROR "audio.cpp not found at ${LDW_AUDIOCPP_DIR}: see README, Build")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static C/C++ runtime everywhere (audio.cpp's dependencies with old cmake_minimum_required included): the exe then
# needs no Visual C++ Redistributable, only libomp.dll next to it.
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
# OpenMP: LLVM's libomp (libomp.dll, redistributable, static CRT), not the libomp.lib of the MSVC toolset that the
# linker would find first (it imports libomp140.x86_64.dll, which Visual Studio does not let apps redistribute).
get_filename_component(LDW_LLVM_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
if (EXISTS "${LDW_LLVM_BIN}/../lib/libomp.lib")
    get_filename_component(LDW_LLVM_LIBOMP "${LDW_LLVM_BIN}/../lib/libomp.lib" ABSOLUTE)
    set(OpenMP_libomp_LIBRARY "${LDW_LLVM_LIBOMP}" CACHE FILEPATH "LLVM libomp import library" FORCE)
endif()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>")

# --- audio.cpp, linked in-process (its C ABI, static) -----------------------------------------------------------
# One exe for every x86-64 CPU with AVX2: ggml's baseline kernels are built for AVX2 (no -march=native), and the
# faster paths are picked at run time: optimized_v1 (AVX2 / AVX-512 / AMX-INT8 tiers), GigaEdge's conv1d_direct
# (AVX2 / AVX-512, AMX-BF16 opt-in).
set(AUDIOCPP_BUILD_C_API ON CACHE BOOL "" FORCE)
set(AUDIOCPP_BUILD_C_API_STATIC ON CACHE BOOL "" FORCE)
set(AUDIOCPP_DEPLOYMENT_BUILD ON CACHE BOOL "" FORCE)
set(AUDIOCPP_MODEL_SET custom CACHE STRING "" FORCE)
set(AUDIOCPP_MODELS "gigaam_asr,nemotron_3_diar,gigaedge_tts" CACHE STRING "" FORCE)
set(AUDIOCPP_BUILD_NATIVE_MODEL_MANAGER OFF CACHE BOOL "" FORCE)
set(AUDIOCPP_VERSION "live-dictate-win" CACHE STRING "" FORCE)
option(LDW_NATIVE_CPU "Build ggml for this machine's CPU only (comparisons; the exe may not run elsewhere)" OFF)
set(ENGINE_ENABLE_NATIVE_CPU ${LDW_NATIVE_CPU} CACHE BOOL "" FORCE)
set(ENGINE_ENABLE_OPENMP ON CACHE BOOL "" FORCE)
set(ENGINE_ENABLE_LLAMAFILE ON CACHE BOOL "" FORCE)
set(ENGINE_ENABLE_CUDA OFF CACHE BOOL "" FORCE)
set(ENGINE_ENABLE_VULKAN OFF CACHE BOOL "" FORCE)
set(ENGINE_ENABLE_METAL OFF CACHE BOOL "" FORCE)
set(ENGINE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ENGINE_BUILD_EXTENDED_TESTS OFF CACHE BOOL "" FORCE)
set(GGML_OPENMP ON CACHE BOOL "" FORCE)
if (NOT LDW_NATIVE_CPU)
    set(GGML_AVX ON CACHE BOOL "" FORCE)
    set(GGML_AVX2 ON CACHE BOOL "" FORCE)
    set(GGML_FMA ON CACHE BOOL "" FORCE)
    set(GGML_F16C ON CACHE BOOL "" FORCE)
    set(GGML_BMI2 ON CACHE BOOL "" FORCE)
    set(GGML_AVX512 OFF CACHE BOOL "" FORCE)
endif()
add_subdirectory("${LDW_AUDIOCPP_DIR}" "${CMAKE_BINARY_DIR}/audio.cpp" EXCLUDE_FROM_ALL)

# --- the app ------------------------------------------------------------------------------------------------------
add_executable(live-dictate-win WIN32
    src/main.cpp
    src/app.cpp
    src/audio.cpp
    src/capture.cpp
    src/cleanup.cpp
    src/decode.cpp
    src/engine.cpp
    src/hotkey.cpp
    src/i18n.cpp
    src/jobs.cpp
    src/json.cpp
    src/models.cpp
    src/paste.cpp
    src/recordings.cpp
    src/settings.cpp
    src/speakers.cpp
    src/text.cpp
    src/ui.cpp
    src/util.cpp
    src/windows.cpp
    res/app.rc
)
target_compile_definitions(live-dictate-win PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    LDW_VERSION="${PROJECT_VERSION}")
set_source_files_properties(res/app.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/res/replacements-ru.tsv;${CMAKE_CURRENT_SOURCE_DIR}/res/replacements-ru-common-words.tsv;${CMAKE_CURRENT_SOURCE_DIR}/res/app.manifest")
set_source_files_properties(res/app.rc PROPERTIES COMPILE_DEFINITIONS
    "LDW_VERSION=\"${PROJECT_VERSION}\";LDW_VERSION_RC=${PROJECT_VERSION_MAJOR},${PROJECT_VERSION_MINOR},${PROJECT_VERSION_PATCH},0")
target_link_libraries(live-dictate-win PRIVATE audiocpp_static
    winhttp bcrypt ole32 shell32 user32 comdlg32 advapi32 gdi32 comctl32 uxtheme
    mfplat mfreadwrite mfuuid propsys winmm wtsapi32 psapi)
# The manifest comes from res/app.rc.
target_link_options(live-dictate-win PRIVATE /MANIFEST:NO)
find_file(LDW_LIBOMP_DLL libomp.dll HINTS "${LDW_LLVM_BIN}" "$ENV{ProgramFiles}/LLVM/bin" NO_DEFAULT_PATH)
# libomp.dll next to the exe in the build tree too, so bin\live-dictate-win.exe runs as built.
add_custom_command(TARGET live-dictate-win POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${LDW_LIBOMP_DLL}" "$<TARGET_FILE_DIR:live-dictate-win>/"
    VERBATIM)

# --- package: exe + libomp.dll + LICENSE files in a zip -------------------------------------------------------------
set(LDW_PACKAGE_DIR "${CMAKE_BINARY_DIR}/package/live-dictate-win-${PROJECT_VERSION}-x64")
add_custom_target(package_zip
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${LDW_PACKAGE_DIR}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${LDW_PACKAGE_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:live-dictate-win>" "${LDW_PACKAGE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy "${LDW_LIBOMP_DLL}" "${LDW_PACKAGE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE" "${LDW_PACKAGE_DIR}/LICENSE.txt"
    COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/THIRD-PARTY-NOTICES.txt" "${LDW_PACKAGE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/README.md" "${LDW_PACKAGE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E chdir "${CMAKE_BINARY_DIR}/package"
            ${CMAKE_COMMAND} -E tar cf "live-dictate-win-${PROJECT_VERSION}-x64.zip" --format=zip
            "live-dictate-win-${PROJECT_VERSION}-x64"
    DEPENDS live-dictate-win
    COMMENT "Packaging build/package/live-dictate-win-${PROJECT_VERSION}-x64.zip"
    VERBATIM)
