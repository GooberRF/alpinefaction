# CMake 3.20 is required for `cxx_std_23`.
cmake_minimum_required(VERSION 3.20)
project(AlpineFaction)

if(NOT "${CMAKE_SIZEOF_VOID_P}" STREQUAL "4")
    message(FATAL_ERROR "Only x86 (32-bit) platforms are supported!")
endif()

set(CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(ALPINE_BUILD_PACKFILE "Compile the shaders and build alpinefaction.vpp" ON)

# Set our target version to Windows 7.
add_compile_definitions(
    _WIN32_WINNT=0x0601
    NTDDI_VERSION=0x06010000
    WINVER=0x0601
    _WIN32_IE=0x0800
    ALPINE_FACTION
    "$<$<CONFIG:Debug>:DEBUG>"
)

if(MSVC)
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /MANIFEST:NO")
    set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} /MANIFEST:NO")
else()
    # Use static linking
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -static")
    set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -static")
endif()

# Output all 'exe' and 'dll' files into 'bin' directory.
if(NOT DEFINED CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
endif()

if(MSVC)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
    add_compile_options(/arch:SSE2)
    # MSBuild compiles a project's sources serially without /MP. Ninja already parallelizes per file.
    if(CMAKE_GENERATOR MATCHES "Visual Studio")
        add_compile_options(/MP)
    endif()
    # Statically link Microsoft's CRT.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
    # RF.exe calls our hooks with a 4-byte aligned stack, so GCC must not assume its ABI default
    # of 16, or aligned locals (Bullet's btVector3/btTransform) get no realignment prologue.
    add_compile_options(-msse2 -mincoming-stack-boundary=2)
    # Likewise the 32-bit Windows heap only aligns to 8, as MSVC assumes, so 16-aligned types
    # (the D3D11 RenderContext) must take the aligned operator new.
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-faligned-new=8>)
endif()

# Macros

macro(enable_warnings target)
    if(NOT MSVC)
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wundef
            -Wformat -Wformat-security -Werror=format-security)
    else()
        target_compile_options(${target} PRIVATE
            /W3
            /w34100 # Unused parameters.
            /w34189 # Unused local variables.
        )
    endif()
endmacro()

macro(setup_debug_info target)
    if(MSVC)
        # MSVC - generate PDB files
        target_link_options(${target} PRIVATE /DEBUG)
    else()
        # Keep debugging info in Release configuration - it is stripped later
        target_compile_options(${target} PRIVATE $<$<CONFIG:Release>:-g>$<$<CONFIG:RelWithDebInfo>:-g>)
        # MinGW - copy symbols to separate file and strip from executable
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_OBJCOPY} --only-keep-debug "$<TARGET_FILE:${target}>" "$<TARGET_FILE:${target}>.debug"
            COMMAND ${CMAKE_STRIP} --strip-debug --strip-unneeded "$<TARGET_FILE:${target}>"
            COMMAND ${CMAKE_OBJCOPY} --add-gnu-debuglink="$<TARGET_FILE:${target}>.debug" "$<TARGET_FILE:${target}>")
    endif()
endmacro()

add_subdirectory(vendor)

# Pin both charsets for Alpine Faction's own code. Sources are UTF-8; narrow string literals are Windows-1252,
# because the .vf bitmap fonts are indexed by Windows-1252 byte value and several literals embed those bytes
# directly (\x95 bullet, \xA6 chat prefix, ...). Without this the ordinary literal encoding follows the build
# machine's system code page: on a DBCS locale such as 932 those bytes become invalid multi-byte sequences and
# std::format throws std::format_error at runtime.
# This is applied AFTER vendor/ so third-party code keeps its own charset settings.
if(MSVC)
    add_compile_options(/source-charset:utf-8 /execution-charset:windows-1252)
else()
    add_compile_options(-finput-charset=UTF-8 -fexec-charset=WINDOWS-1252)
endif()

add_subdirectory(launcher_common)
add_subdirectory(launcher)
add_subdirectory(common)
add_subdirectory(game_patch)
add_subdirectory(editor_patch)
add_subdirectory(patch_common)
add_subdirectory(xlog)
add_subdirectory(crash_handler)
add_subdirectory(crash_handler_stub)
add_subdirectory(resources)
add_subdirectory(tools)
