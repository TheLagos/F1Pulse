cmake_minimum_required(VERSION 3.22)

project(F1Pulse LANGUAGES C CXX)

# The C++ standard itself is requested per target (cxx_std_23 in f1_add_module).
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---------------------------------------------------------------------------
# User-facing options
# ---------------------------------------------------------------------------
set(F1_GPU_BACKEND "CPU" CACHE STRING "GPU backend for llama.cpp: CPU, VULKAN, CUDA or METAL")
set_property(CACHE F1_GPU_BACKEND PROPERTY STRINGS CPU VULKAN CUDA METAL)

option(F1_BUILD_TESTS "Build F1Pulse tests" OFF)
option(F1_WARNINGS_AS_ERRORS "Treat compiler warnings in F1Pulse code as errors" OFF)
option(F1_BUILD_GUI "Build the Qt Quick desktop application (requires Qt 6.8)" OFF)

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")

include(Warnings)
include(F1Module)
include(Backends)

# ---------------------------------------------------------------------------
# llama.cpp (third_party/llama.cpp, not modified)
#
# Options are set as ordinary variables, not cache entries: the submodule
# requires CMake 3.14...3.28, so CMP0077 is NEW and option() honours them
# without writing anything into the cache. Names verified against
# third_party/llama.cpp/CMakeLists.txt and ggml/CMakeLists.txt.
# ---------------------------------------------------------------------------

# Link llama/ggml statically: no DLLs to copy next to f1_pulse.exe.
set(BUILD_SHARED_LIBS OFF)

set(LLAMA_BUILD_COMMON OFF)   # common/ + vendor/cpp-httplib (OpenSSL) are not needed
set(LLAMA_BUILD_TESTS OFF)
set(LLAMA_BUILD_TOOLS OFF)
set(LLAMA_BUILD_EXAMPLES OFF)
set(LLAMA_BUILD_SERVER OFF)
set(LLAMA_BUILD_APP OFF)
set(LLAMA_BUILD_UI OFF)       # Web UI may download a prebuilt bundle
set(LLAMA_OPENSSL OFF)        # no HTTPS/OpenSSL dependency

set(GGML_BUILD_TESTS OFF)
set(GGML_BUILD_EXAMPLES OFF)

add_subdirectory(third_party/llama.cpp)

# ---------------------------------------------------------------------------
# Project sources
# ---------------------------------------------------------------------------
if(F1_BUILD_TESTS)
    enable_testing()

    # doctest single header (third_party/doctest, v2.5.3). SYSTEM: our warning
    # flags must not report diagnostics from the vendored header.
    add_library(f1_doctest INTERFACE)
    add_library(doctest::doctest ALIAS f1_doctest)
    target_include_directories(f1_doctest SYSTEM INTERFACE "${PROJECT_SOURCE_DIR}/third_party/doctest")
endif()

# ---------------------------------------------------------------------------
# Qt (optional). Only src/gui and tests/gui use it; the core never links Qt.
# qt_standard_project_setup() is called in those directories only, so AUTOMOC
# and friends stay off for every other target.
# ---------------------------------------------------------------------------
if(F1_BUILD_GUI)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Quick QuickControls2 Svg Concurrent Test)
endif()

add_subdirectory(src)

if(F1_BUILD_TESTS)
    add_subdirectory(tests)
endif()
