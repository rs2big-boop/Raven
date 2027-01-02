cmake_minimum_required(VERSION 3.20)
project(Raven VERSION 1.4.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(RAVEN_ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(RAVEN_ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)
option(RAVEN_ENABLE_TSAN "Enable ThreadSanitizer" OFF)

if(RAVEN_ENABLE_ASAN AND RAVEN_ENABLE_TSAN)
    message(FATAL_ERROR "Cannot enable both RAVEN_ENABLE_ASAN and RAVEN_ENABLE_TSAN simultaneously.")
endif()

if(RAVEN_ENABLE_ASAN)
    add_compile_options(-fsanitize=address -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address)
endif()

if(RAVEN_ENABLE_UBSAN)
    add_compile_options(-fsanitize=undefined -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=undefined)
endif()

if(RAVEN_ENABLE_TSAN)
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=thread)
endif()

if(MSVC)
    add_compile_options(/W4 /permissive-)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# Core Library
add_library(raven_core
    # Frontend (Lexer, Parser, AST, Diagnostics)
    src/frontend/lexer/lexer.cpp
    src/frontend/lexer/token.cpp
    src/frontend/parser/parser.cpp
    src/frontend/parser/parser_error.cpp
    src/frontend/ast/expressions.cpp
    src/frontend/ast/statements.cpp
    src/frontend/diagnostics/diagnostic.cpp
    src/frontend/diagnostics/source_location.cpp

    # Semantic Analysis (Resolver, Scopes, Symbol Table, Types, Analyzer)
    src/semantic/symbols.cpp
    src/semantic/scopes.cpp
    src/semantic/resolver.cpp
    src/semantic/analyzer.cpp
    src/semantic/types.cpp

    # Compiler & Optimization (AST -> Bytecode, Constant Folding, Serialization)
    src/compiler/compiler.cpp
    src/compiler/bytecode_generator.cpp
    src/compiler/optimizer.cpp
    src/compiler/bytecode_serializer.cpp

    # Native Ahead-of-Time (AOT) Compiler
    src/native/native_compiler.cpp

    # Intermediate Representation (IR) Subsystem & Passes
    src/ir/ir_node.cpp
    src/ir/ir_builder.cpp
    src/ir/passes/constant_folding.cpp
    src/ir/passes/dead_code_elimination.cpp
    src/ir/passes/common_subexpression.cpp

    # Tree-Walk Execution Engine
    src/interpreter/interpreter.cpp
    src/interpreter/evaluator.cpp
    src/interpreter/environment.cpp

    # Corvus Virtual Machine Engine
    src/vm/vm.cpp
    src/vm/engine.cpp
    src/vm/stack.cpp
    src/vm/frames.cpp
    src/vm/opcodes.cpp
    src/vm/loader.cpp
    src/vm/verifier.cpp

    # Concurrency Subsystem
    src/concurrency/channel.cpp
    src/concurrency/wait_group.cpp
    src/concurrency/mutex.cpp
    src/concurrency/spawn_registry.cpp
    src/concurrency/thread.cpp
    src/concurrency/task.cpp
    src/concurrency/scheduler.cpp
    src/concurrency/cancellation.cpp

    # Runtime & Memory Management
    src/runtime/values/value.cpp
    src/runtime/values/array.cpp
    src/runtime/values/map.cpp
    src/runtime/values/string.cpp
    src/runtime/values/callable.cpp
    src/runtime/exceptions/runtime_error.cpp
    src/runtime/exceptions/stack_trace.cpp
    src/runtime/modules/module_loader.cpp
    src/runtime/builtins/builtin_registry.cpp
    src/runtime/builtins/json_codec.cpp
    src/runtime/builtins/csv_codec.cpp
    src/runtime/builtins/binary_codec.cpp
    src/runtime/builtins/gzip_codec.cpp
    src/runtime/source_bundle.cpp
    src/runtime/memory/memory_manager.cpp
    src/runtime/memory/root_registry.cpp
    src/runtime/memory/managed_heap.cpp
    src/runtime/memory/object_header.cpp
    src/runtime/memory/reference_counter.cpp
    src/runtime/memory/cycle_collector.cpp

    # Package Management Subsystem
    src/packages/lockfile.cpp
    src/packages/dependency_resolver.cpp
    src/packages/package_manager.cpp

    # Platform Subsystem (Sockets, HTTP Client, Crypto, Filesystem, System Info)
    src/audio/mixer.cpp
    src/audio/device.cpp
    src/graphics/engine.cpp
    src/graphics/font.cpp
    src/graphics/shaping.cpp
    src/graphics/grapheme.cpp
    src/graphics/ui.cpp
    src/graphics/obj.cpp
    src/physics/collision.cpp
    src/platform/crypto.cpp
    src/platform/sockets.cpp
    src/platform/http_client.cpp
    src/platform/filesystem.cpp
    src/platform/system_info.cpp
    src/platform/env.cpp
    src/platform/process.cpp

    # Developer Tooling (Linter/Vet, Formatter, Documentation Generator, Language Server, Debugger)
    src/tools/linter.cpp
    src/tools/formatter.cpp
    src/tools/doc_generator.cpp
    src/tools/lsp.cpp
    src/tools/debugger.cpp
    src/tools/dap.cpp
)

target_include_directories(raven_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# Optional font rasterizer: compile against public FreeType headers but
# dynamically load the runtime only when requested. No linked dependency.
option(RAVEN_ENABLE_FREETYPE "Enable optional FreeType font support when headers are available" ON)
if(RAVEN_ENABLE_FREETYPE)
    find_path(RAVEN_FREETYPE_INCLUDE_DIR ft2build.h PATH_SUFFIXES freetype2)
    if(RAVEN_FREETYPE_INCLUDE_DIR)
        target_include_directories(raven_core SYSTEM PRIVATE "${RAVEN_FREETYPE_INCLUDE_DIR}")
        target_compile_definitions(raven_core PRIVATE RAVEN_FREETYPE_HEADERS)
        message(STATUS "Raven FreeType runtime font support enabled")
    else()
        message(STATUS "FreeType headers not found; Raven bitmap font remains available")
    endif()
endif()

# Optional Unicode text shaping; public headers only, runtime loaded on demand.
option(RAVEN_ENABLE_TEXT_SHAPING "Enable optional HarfBuzz and FriBidi text shaping" ON)
if(RAVEN_ENABLE_TEXT_SHAPING)
    find_path(RAVEN_HARFBUZZ_INCLUDE_DIR hb.h PATH_SUFFIXES harfbuzz)
    find_path(RAVEN_FRIBIDI_INCLUDE_DIR fribidi.h PATH_SUFFIXES fribidi)
    if(RAVEN_HARFBUZZ_INCLUDE_DIR AND RAVEN_FRIBIDI_INCLUDE_DIR)
        set_property(SOURCE src/graphics/shaping.cpp APPEND PROPERTY INCLUDE_DIRECTORIES
            "${RAVEN_HARFBUZZ_INCLUDE_DIR}" "${RAVEN_FRIBIDI_INCLUDE_DIR}")
        set_property(SOURCE src/graphics/shaping.cpp APPEND PROPERTY COMPILE_DEFINITIONS RAVEN_SHAPING_HEADERS)
        message(STATUS "Raven HarfBuzz/FriBidi text shaping enabled")
    else()
        message(STATUS "Text shaping headers not found; basic font layout remains available")
    endif()
endif()

# Optional in-process gzip support: compile against public zlib headers,
# dynamically load the runtime only when requested, no hard link dependency.
option(RAVEN_ENABLE_GZIP "Enable optional zlib-based gzip codec" ON)
if(RAVEN_ENABLE_GZIP)
    find_path(RAVEN_ZLIB_INCLUDE_DIR zlib.h)
    if(RAVEN_ZLIB_INCLUDE_DIR)
        if(NOT RAVEN_ZLIB_INCLUDE_DIR IN_LIST CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES)
            set_property(SOURCE src/runtime/builtins/gzip_codec.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${RAVEN_ZLIB_INCLUDE_DIR}")
        endif()
        set_property(SOURCE src/runtime/builtins/gzip_codec.cpp APPEND PROPERTY COMPILE_DEFINITIONS RAVEN_GZIP_HEADERS)
        message(STATUS "Raven optional gzip codec enabled")
    else()
        message(STATUS "zlib headers not found; gzip codec unavailable")
    endif()
endif()

option(RAVEN_COMPACT_VALUES "Share immutable strings to shrink Value slots" OFF)
if(RAVEN_COMPACT_VALUES)
    target_compile_definitions(raven_core PUBLIC RAVEN_COMPACT_VALUES)
endif()

option(RAVEN_LLVM_JIT "Experimental numeric JIT and text object emission (LLVM 17-19)" OFF)
if(RAVEN_LLVM_JIT)
    find_program(RAVEN_LLVM_CONFIG NAMES llvm-config-19 llvm-config-18 llvm-config-17 llvm-config REQUIRED)
    execute_process(COMMAND ${RAVEN_LLVM_CONFIG} --version OUTPUT_VARIABLE LLVM_VERSION_STRING OUTPUT_STRIP_TRAILING_WHITESPACE)
    string(REGEX MATCH "^[0-9]+" LLVM_MAJOR "${LLVM_VERSION_STRING}")
    if(LLVM_MAJOR LESS 17 OR LLVM_MAJOR GREATER 19)
        message(FATAL_ERROR "Raven JIT requires LLVM 17, 18 or 19")
    endif()
    execute_process(COMMAND ${RAVEN_LLVM_CONFIG} --includedir OUTPUT_VARIABLE LLVM_HEADERS OUTPUT_STRIP_TRAILING_WHITESPACE)
    execute_process(COMMAND ${RAVEN_LLVM_CONFIG} --libdir OUTPUT_VARIABLE LLVM_LIBDIR OUTPUT_STRIP_TRAILING_WHITESPACE)
    find_library(RAVEN_LLVM NAMES LLVM-${LLVM_MAJOR} LLVM HINTS "${LLVM_LIBDIR}" NO_DEFAULT_PATH REQUIRED)
    target_sources(raven_core PRIVATE src/vm/loop_jit.cpp src/native/object_emitter.cpp)
    add_library(raven_text STATIC src/native/text_runtime.cpp)
    target_include_directories(raven_core SYSTEM PRIVATE "${LLVM_HEADERS}")
    target_compile_definitions(raven_core PUBLIC RAVEN_LLVM_JIT)
    target_link_libraries(raven_core PRIVATE ${RAVEN_LLVM})
    # The standalone C++ backend links raven_core outside of CMake.
    target_compile_definitions(raven_core PRIVATE RAVEN_NATIVE_LLVM_LIBRARY="${RAVEN_LLVM}")

endif()

find_package(OpenSSL REQUIRED)
target_link_libraries(raven_core PUBLIC OpenSSL::Crypto ${CMAKE_DL_LIBS})
# The optional C++ backend must use the compiler and crypto library that
# produced this runtime, including Homebrew/vcpkg's non-standard locations.
target_compile_definitions(raven_core PRIVATE
    RAVEN_NATIVE_CXX_PATH="${CMAKE_CXX_COMPILER}"
    RAVEN_NATIVE_CRYPTO_LIBRARY="$<TARGET_FILE:OpenSSL::Crypto>"
    $<$<CONFIG:Debug>:RAVEN_NATIVE_DEBUG_BUILD>
)

# FindOpenSSL's compatibility list includes the static Crypto archive's
# transitive dependencies (e.g. zlib/zstd on some Unix distributions).
# The out-of-process C++ backend does not inherit CMake's link interface.
# Preserve the configured library order, using the compiler driver's syntax.
include(cmake/RavenNativeCryptoDependencies.cmake)
set(RAVEN_NATIVE_CRYPTO_DEPENDENCY_ARGS "")
if(UNIX)
    raven_native_crypto_dependencies(RAVEN_NATIVE_CRYPTO_DEPENDENCY_ARGS)
endif()
# Dynamic loading is a core dependency, independent of how Crypto is
# linked or whether the caller supplied an alternate Crypto library.
set(RAVEN_NATIVE_SYSTEM_DEPENDENCY_ARGS "")
if(UNIX)
    foreach(dep IN LISTS CMAKE_DL_LIBS)
        if(IS_ABSOLUTE "${dep}" OR dep MATCHES "^-")
            set(arg "${dep}")
        elseif(dep MATCHES "^[A-Za-z0-9_.+-]+$")
            set(arg "-l${dep}")
        else()
            continue()
        endif()
        string(REPLACE "\\" "\\\\" arg "${arg}")
        string(REPLACE "\"" "\\\"" arg "${arg}")
        string(APPEND RAVEN_NATIVE_SYSTEM_DEPENDENCY_ARGS "    \"${arg}\",\n")
    endforeach()
endif()
# A generated, quoted list avoids shell splitting or delimiter-based parsing
# and permits dependency paths containing spaces.
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/raven_native_crypto_dependencies.hpp"
    CONTENT "#pragma once\n#include <string_view>\ninline constexpr std::string_view raven_native_crypto_dependency_args[] = {\n@RAVEN_NATIVE_CRYPTO_DEPENDENCY_ARGS@    {}\n};\ninline constexpr std::string_view raven_native_system_dependency_args[] = {\n@RAVEN_NATIVE_SYSTEM_DEPENDENCY_ARGS@    {}\n};\n"
    @ONLY)
set_property(SOURCE src/native/native_compiler.cpp APPEND PROPERTY
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")

# Windows: suppress min/max macros and enable Unicode
if(WIN32)
    target_compile_definitions(raven_core PUBLIC
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
        UNICODE
        _UNICODE
    )
endif()

# CLI Binaries (like Go's cmd/)
add_executable(raven src/cmd/raven/main.cpp)
target_link_libraries(raven PRIVATE raven_core)
target_compile_definitions(raven PRIVATE RAVEN_PROJECT_VERSION="${PROJECT_VERSION}")

add_executable(ravenc src/cmd/ravenc/main.cpp)
target_link_libraries(ravenc PRIVATE raven_core)

add_executable(rvm src/cmd/rvm/main.cpp)
target_link_libraries(rvm PRIVATE raven_core)

add_executable(rvndb src/cmd/rvndb/main.cpp)
target_link_libraries(rvndb PRIVATE raven_core)

# Make build-tree tools runnable from an unrelated project directory, including
# multi-config outputs such as build/Release/raven.exe. The runtime already
# looks in the executable's directory and its parent; stage a single stdlib
# in the build root instead of broadening module search into arbitrary ancestors.
if(NOT CMAKE_CURRENT_BINARY_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    file(GLOB_RECURSE RAVEN_STDLIB_SOURCE_FILES CONFIGURE_DEPENDS
        LIST_DIRECTORIES false "${CMAKE_CURRENT_SOURCE_DIR}/stdlib/*")
    set(RAVEN_STDLIB_STAGED_FILES "")
    foreach(module IN LISTS RAVEN_STDLIB_SOURCE_FILES)
        file(RELATIVE_PATH module_relative "${CMAKE_CURRENT_SOURCE_DIR}/stdlib" "${module}")
        list(APPEND RAVEN_STDLIB_STAGED_FILES "${CMAKE_CURRENT_BINARY_DIR}/stdlib/${module_relative}")
    endforeach()
    # GLOB reconfigures when modules are added/removed. The manifest changes
    # in that case, so even removal of a dependency forces a fresh stage.
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/raven-stdlib-manifest.txt"
        CONTENT "${RAVEN_STDLIB_SOURCE_FILES}\n")
    add_custom_command(
        OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/raven-stdlib.stamp" ${RAVEN_STDLIB_STAGED_FILES}
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${CMAKE_CURRENT_BINARY_DIR}/stdlib"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/stdlib" "${CMAKE_CURRENT_BINARY_DIR}/stdlib"
        COMMAND "${CMAKE_COMMAND}" -E touch "${CMAKE_CURRENT_BINARY_DIR}/raven-stdlib.stamp"
        DEPENDS ${RAVEN_STDLIB_SOURCE_FILES} "${CMAKE_CURRENT_BINARY_DIR}/raven-stdlib-manifest.txt"
        COMMENT "Staging Raven standard library for build-tree tools"
        VERBATIM)
    add_custom_target(raven_stdlib DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/raven-stdlib.stamp" ${RAVEN_STDLIB_STAGED_FILES})
    foreach(tool raven ravenc rvm rvndb)
        add_dependencies(${tool} raven_stdlib)
    endforeach()
endif()

# Optional standalone benchmark, independent of GoogleTest.
add_executable(native_loops EXCLUDE_FROM_ALL tests/benchmark/native_loops.cpp)
add_executable(corvus_loops EXCLUDE_FROM_ALL tests/benchmark/corvus_loops.cpp)
target_link_libraries(corvus_loops PRIVATE raven_core)
add_executable(gc_churn EXCLUDE_FROM_ALL tests/benchmark/gc_churn.cpp)
target_link_libraries(gc_churn PRIVATE raven_core)
add_executable(json_codec_bench EXCLUDE_FROM_ALL tests/benchmark/json_codec.cpp)
target_link_libraries(json_codec_bench PRIVATE raven_core)
add_executable(value_graph_bench EXCLUDE_FROM_ALL tests/benchmark/value_graph.cpp)
target_link_libraries(value_graph_bench PRIVATE raven_core)
add_executable(graphics_raster EXCLUDE_FROM_ALL tests/benchmark/graphics_raster.cpp)
target_link_libraries(graphics_raster PRIVATE raven_core)
add_executable(ui_layout_bench EXCLUDE_FROM_ALL tests/benchmark/ui_layout.cpp)
target_link_libraries(ui_layout_bench PRIVATE raven_core)
add_executable(ui_hit_bench EXCLUDE_FROM_ALL tests/benchmark/ui_hit.cpp)
target_link_libraries(ui_hit_bench PRIVATE raven_core)
add_executable(ui_widgets_bench EXCLUDE_FROM_ALL tests/benchmark/ui_widgets.cpp)
target_link_libraries(ui_widgets_bench PRIVATE raven_core)
add_executable(ui_image_cache_bench EXCLUDE_FROM_ALL tests/benchmark/ui_image_cache.cpp)
target_link_libraries(ui_image_cache_bench PRIVATE raven_core)
add_executable(ui_thumbnail_browser_bench EXCLUDE_FROM_ALL tests/benchmark/ui_thumbnail_browser.cpp)
target_link_libraries(ui_thumbnail_browser_bench PRIVATE raven_core)
add_executable(ui_virtual_rows_bench EXCLUDE_FROM_ALL tests/benchmark/ui_virtual_rows.cpp)
target_link_libraries(ui_virtual_rows_bench PRIVATE raven_core)
add_executable(ui_text_edits_bench EXCLUDE_FROM_ALL tests/benchmark/ui_text_edits.cpp)
target_link_libraries(ui_text_edits_bench PRIVATE raven_core)

# Tests
option(RAVEN_BUILD_TESTS "Build Raven test suite" ON)
option(RAVEN_TEST_SDL2_ABI "Test graphics ABI using SDL2 development headers" OFF)
if(CMAKE_CROSSCOMPILING)
    set(RAVEN_BUILD_TESTS OFF)
endif()

if(RAVEN_BUILD_TESTS)
    find_package(GTest QUIET)
    if(NOT GTest_FOUND)
        message(STATUS "GTest not found; skipping test targets.")
        set(RAVEN_BUILD_TESTS OFF)
    endif()
endif()

if(RAVEN_BUILD_TESTS)
    include(GoogleTest)
    enable_testing()
    add_test(NAME CLI.NativeCryptoDependencyArgs
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/native_crypto_dependencies.cmake)
    add_test(NAME CLI.BuildPathsWithSpaces
        COMMAND ${CMAKE_COMMAND}
            -DRAVEN=$<TARGET_FILE:raven>
            -DRVM=$<TARGET_FILE:rvm>
            -DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}
            -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli_build_test
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/build_paths.cmake)

    # Local temporary Git repositories only: no credentials/network required.
    find_package(Git 2.28 QUIET)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Git_FOUND AND Python3_Interpreter_FOUND)
        add_test(NAME CLI.PackageLocalGitFixture
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/package_local_fixture.py
              $<TARGET_FILE:raven> $<TARGET_FILE:ravenc> $<TARGET_FILE:rvm> "${CMAKE_EXECUTABLE_SUFFIX}")
        set_tests_properties(CLI.PackageLocalGitFixture PROPERTIES TIMEOUT 120)
    endif()

    if(Python3_Interpreter_FOUND)
        add_test(NAME CLI.PortableSourceBundle
          COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/portable_bundle_fixture.py
            $<TARGET_FILE:raven> $<TARGET_FILE:ravenc> $<TARGET_FILE:rvm>)
        set_tests_properties(CLI.PortableSourceBundle PROPERTIES TIMEOUT 120)
    endif()

    if(Python3_Interpreter_FOUND)
        add_test(NAME CLI.ArtifactTransaction
          COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/artifact_fixture.py
            $<TARGET_FILE:raven> $<TARGET_FILE:ravenc> $<TARGET_FILE:rvm>)
        set_tests_properties(CLI.ArtifactTransaction PROPERTIES TIMEOUT 120)
    endif()

    if(Python3_Interpreter_FOUND)
        add_test(NAME CLI.LauncherArtifacts
          COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/launcher_artifact_fixture.py
            $<TARGET_FILE:raven> $<TARGET_FILE:ravenc>)
        set_tests_properties(CLI.LauncherArtifacts PROPERTIES TIMEOUT 60)
    endif()

    if(Python3_Interpreter_FOUND)
        add_test(NAME CLI.RavenTestRunner
          COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/test_runner_fixture.py
            $<TARGET_FILE:raven>)
        set_tests_properties(CLI.RavenTestRunner PROPERTIES TIMEOUT 60)
    endif()

    if(Python3_Interpreter_FOUND)
        add_test(NAME CLI.ProjectScaffold
          COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/scaffold_fixture.py
            $<TARGET_FILE:raven>)
        set_tests_properties(CLI.ProjectScaffold PROPERTIES TIMEOUT 60)
    endif()

    if(Python3_Interpreter_FOUND)
        add_test(NAME CLI.TransitiveImportCheck
          COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/import_check_fixture.py
            $<TARGET_FILE:raven>)
        set_tests_properties(CLI.TransitiveImportCheck PROPERTIES TIMEOUT 60)
    endif()

    if(Python3_Interpreter_FOUND)
        add_test(NAME CLI.LocalHttpService
          COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/http_local_fixture.py
            $<TARGET_FILE:raven> ${CMAKE_CURRENT_SOURCE_DIR} "${CMAKE_EXECUTABLE_SUFFIX}")
        set_tests_properties(CLI.LocalHttpService PROPERTIES TIMEOUT 60)
    endif()

    if(Python3_Interpreter_FOUND)
        add_test(NAME CLI.SourceDocumentation
          COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/doc_fixture.py
            $<TARGET_FILE:raven>)
        set_tests_properties(CLI.SourceDocumentation PROPERTIES TIMEOUT 60)
    endif()

    if(Python3_Interpreter_FOUND)
        add_test(NAME CLI.EnvironmentDiagnostics
          COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/doctor_fixture.py
            $<TARGET_FILE:raven>)
        set_tests_properties(CLI.EnvironmentDiagnostics PROPERTIES TIMEOUT 60)
    endif()

    if(Python3_Interpreter_FOUND)
        add_test(NAME CLI.PackageArchiveReproducibility
          COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/package_archive_fixture.py)
        set_tests_properties(CLI.PackageArchiveReproducibility PROPERTIES TIMEOUT 60)
    endif()

    if(Python3_Interpreter_FOUND)
        add_test(NAME CLI.RepeatedBenchmark
          COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/benchmark_fixture.py
            $<TARGET_FILE:raven>)
        set_tests_properties(CLI.RepeatedBenchmark PROPERTIES TIMEOUT 60)
    endif()

    if(UNIX AND Python3_Interpreter_FOUND)
        add_test(NAME CLI.LogBenchmarkHarness
          COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/log_benchmark_fixture.py)
        set_tests_properties(CLI.LogBenchmarkHarness PROPERTIES TIMEOUT 60)
    endif()

    add_executable(audio_tests tests/audio/audio_tests.cpp)
    target_link_libraries(audio_tests PRIVATE raven_core GTest::gtest_main)
    gtest_discover_tests(audio_tests WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    add_executable(graphics_tests tests/graphics/graphics_tests.cpp)
    target_link_libraries(graphics_tests PRIVATE raven_core GTest::gtest_main)
    gtest_discover_tests(graphics_tests WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    if(RAVEN_TEST_SDL2_ABI)
        find_package(SDL2 CONFIG REQUIRED)
        add_executable(ui_present_bench EXCLUDE_FROM_ALL tests/benchmark/ui_present.cpp)
        target_link_libraries(ui_present_bench PRIVATE raven_core SDL2::SDL2)
        add_executable(ui_idle_wait_bench EXCLUDE_FROM_ALL tests/benchmark/ui_idle_wait.cpp)
        target_link_libraries(ui_idle_wait_bench PRIVATE raven_core SDL2::SDL2)
        add_executable(ui_native_poll_bench EXCLUDE_FROM_ALL tests/benchmark/ui_native_poll.cpp)
        target_link_libraries(ui_native_poll_bench PRIVATE raven_core SDL2::SDL2)
        add_executable(graphics_sdl2_abi_tests tests/graphics/sdl2_abi_tests.cpp)
        target_link_libraries(graphics_sdl2_abi_tests PRIVATE raven_core GTest::gtest_main SDL2::SDL2)
        # Optional SDL3 headers for SDL2-compat synthetic input tests.
        # SDL3 symbols are resolved from the exact shared library at runtime;
        # do not link SDL2 and SDL3 implementations of the same C symbols.
        find_package(SDL3 3.2.12 CONFIG QUIET)
        set(sdl3_test_env "")
        if(TARGET SDL3::Headers AND TARGET SDL3::SDL3-shared)
            target_sources(graphics_sdl2_abi_tests PRIVATE tests/graphics/sdl3_event_inject.cpp)
            target_compile_definitions(graphics_sdl2_abi_tests PRIVATE RAVEN_TEST_SDL3_INJECTOR)
            target_link_libraries(graphics_sdl2_abi_tests PRIVATE SDL3::Headers ${CMAKE_DL_LIBS})
            set(sdl3_test_env ";RAVEN_TEST_SDL3_LIBRARY=$<TARGET_FILE:SDL3::SDL3-shared>")
        endif()
        # Windows imports vcpkg's app-local SDL2 DLL before main(). Loading
        # the original absolute vcpkg path can load a second DLL with an
        # independent event queue. Resolve the imported module by its file
        # name; keep the explicit development library path elsewhere.
        set(sdl2_test_library "$<TARGET_FILE:SDL2::SDL2>")
        if(WIN32)
            set(sdl2_test_library "$<TARGET_FILE_NAME:SDL2::SDL2>")
        endif()
        add_test(NAME Graphics.SDL2HeaderABI COMMAND graphics_sdl2_abi_tests)
        set_tests_properties(Graphics.SDL2HeaderABI PROPERTIES
            ENVIRONMENT "SDL_AUDIODRIVER=dummy;SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;RAVEN_SDL2_LIBRARY=${sdl2_test_library}${sdl3_test_env}")
    endif()

    add_executable(physics_tests tests/physics/physics_tests.cpp)
    target_link_libraries(physics_tests PRIVATE raven_core GTest::gtest_main)
    gtest_discover_tests(physics_tests WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    add_executable(lexer_tests tests/lexer_tests.cpp)
    target_link_libraries(lexer_tests PRIVATE raven_core GTest::gtest_main)
    gtest_discover_tests(lexer_tests WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    add_executable(parser_tests tests/parser_tests.cpp)
    target_link_libraries(parser_tests PRIVATE raven_core GTest::gtest_main)
    gtest_discover_tests(parser_tests WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    # Use a known ABI and exports rather than symbols in the host process.
    add_library(raven_ffi_fixture SHARED tests/fixtures/ffi_fixture.cpp)
    add_executable(interpreter_tests tests/interpreter_tests.cpp)
    add_dependencies(interpreter_tests raven_ffi_fixture)
    target_compile_definitions(interpreter_tests PRIVATE
        RAVEN_FFI_FIXTURE_NAME="$<TARGET_FILE_NAME:raven_ffi_fixture>")
    target_link_libraries(interpreter_tests PRIVATE raven_core GTest::gtest_main)
    gtest_discover_tests(interpreter_tests WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    add_executable(memory_tests tests/memory/memory_tests.cpp)
    target_link_libraries(memory_tests PRIVATE raven_core GTest::gtest_main)
    gtest_discover_tests(memory_tests WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    add_executable(semantic_tests tests/semantic/semantic_tests.cpp)
    target_link_libraries(semantic_tests PRIVATE raven_core GTest::gtest_main)
    gtest_discover_tests(semantic_tests WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    add_executable(package_tests tests/packages/package_tests.cpp)
    target_link_libraries(package_tests PRIVATE raven_core GTest::gtest_main)
    gtest_discover_tests(package_tests WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    add_executable(platform_tests tests/platform_tests.cpp)
    target_link_libraries(platform_tests PRIVATE raven_core GTest::gtest_main)
    gtest_discover_tests(platform_tests WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} PROPERTIES TIMEOUT 60)

    add_executable(ir_tests tests/ir/ir_tests.cpp)
    target_link_libraries(ir_tests PRIVATE raven_core GTest::gtest_main)
    gtest_discover_tests(ir_tests WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    add_executable(differential_tests tests/differential/differential_tests.cpp)
    target_link_libraries(differential_tests PRIVATE raven_core GTest::gtest_main)
    gtest_discover_tests(differential_tests WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    add_executable(memory_benchmarks tests/benchmark/memory_benchmarks.cpp)
    target_link_libraries(memory_benchmarks PRIVATE raven_core GTest::gtest_main)
    gtest_discover_tests(memory_benchmarks WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    add_executable(http_integration_benchmark tests/benchmark/http_integration_benchmark.cpp)
    target_link_libraries(http_integration_benchmark PRIVATE raven_core GTest::gtest_main)
    gtest_discover_tests(http_integration_benchmark WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    add_executable(native_compiler_tests tests/native/native_compiler_tests.cpp)
    target_link_libraries(native_compiler_tests PRIVATE raven_core GTest::gtest_main)
    gtest_discover_tests(native_compiler_tests WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endif()

# Installation targets
include(GNUInstallDirs)
install(TARGETS raven ravenc rvm rvndb
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(DIRECTORY stdlib/
    DESTINATION ${CMAKE_INSTALL_DATADIR}/raven/stdlib
    FILES_MATCHING PATTERN "*.rvn"
)
install(DIRECTORY include/raven/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/raven
    FILES_MATCHING PATTERN "*.hpp"
)
if(TARGET raven_text)
    install(TARGETS raven_text ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
endif()
install(TARGETS raven_core
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
