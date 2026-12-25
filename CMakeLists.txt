cmake_minimum_required(VERSION 3.21)
project(RepGame CXX)

# One CMake build parameterized by platform (REPGAME_PLATFORM):
# linux (client/server/GPU), arm, steamframe, windows, wasm. Android reuses
# cmake/RepGameSources.cmake and cmake/RepGameBlobs.cmake from its own
# Gradle-driven CMakeLists.
# Make stays the task runner — see makefiles/*.mk.
set(REPGAME_PLATFORM "linux" CACHE STRING "Target platform: linux|arm|steamframe|windows|wasm")
set_property(CACHE REPGAME_PLATFORM PROPERTY STRINGS linux arm steamframe windows wasm)

# Blobs are .S files on every platform except wasm, which ships files in the
# WASMFS preload instead.
if(NOT REPGAME_PLATFORM STREQUAL "wasm")
	enable_language(ASM)
	# The cross toolchains set CMAKE_CXX_COMPILER_TARGET; ASM doesn't inherit
	# it, so the integrated assembler would default to the host CPU.
	if(CMAKE_CXX_COMPILER_TARGET)
		set(CMAKE_ASM_FLAGS "${CMAKE_ASM_FLAGS} --target=${CMAKE_CXX_COMPILER_TARGET}")
	endif()
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# CMake's default Release adds -DNDEBUG, which would change assert behaviour.
# Keep today's flag sets exactly. Debug uses -Og (clang = -O1, keeps inlining):
# -O0 made lighting/meshing/mapgen several times slower — perf showed glm ctors,
# get_index_from_coords, block_cell_id etc. as real calls. This intentionally
# applies to the linux-asan/linux-tsan presets too.
set(CMAKE_CXX_FLAGS_RELEASE "-O3" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_DEBUG "-Og -g" CACHE STRING "" FORCE)

option(REPGAME_BUILD_CLIENT "Build the client" ON)
option(REPGAME_BUILD_SERVER "Build the dedicated server (linux only)" OFF)
set(REPGAME_OUTPUT_DIR "${CMAKE_BINARY_DIR}" CACHE PATH "Directory the client binary is written to")
option(REPGAME_OPENXR "Build with OpenXR (VR) support" OFF)
set(REPGAME_OPENXR_PREFIX "${CMAKE_SOURCE_DIR}/out/openxr-host/install" CACHE PATH "OpenXR loader install prefix")
option(REPGAME_AUDIO "Embed sounds (requires converted .ogg files)" OFF)
set(REPGAME_SOUND_OGG_DIR "${CMAKE_SOURCE_DIR}/out/sounds" CACHE PATH "Directory containing converted .ogg files")
# Final link goes through lld: fastest maintained linker and produces the
# smallest binaries here. Link-only flag — clang's -Werror rejects -fuse-ld
# on -c compiles as an unused argument.
option(REPGAME_USE_LLD "Link with -fuse-ld=lld" ON)
option(REPGAME_LTO "Link-time optimization for Release builds (linux client)" ON)
# Precompile the vendored headers every TU parses (~40% of a typical TU's
# compile time). Project headers are deliberately excluded — a header in the
# PCH would rebuild the serialized pch on every edit.
option(REPGAME_PCH "Precompiled headers for vendored libraries" ON)
option(REPGAME_FRAME_POINTERS "Keep frame pointers (perf --call-graph fp)" OFF)
set(REPGAME_SANITIZER "" CACHE STRING "Sanitizer variant: '' or 'asan' or 'tsan'")
# Real LTO via CMake's IPO support: clang gets -flto=thin on compile AND link,
# gcc -flto/-fno-fat-lto-objects. Set globally before targets exist so RepGame
# and the repgame_imgui OBJECT library both pick it up; Release config only.
# No check_ipo_supported() — its probe wouldn't use our -fuse-ld=lld and can
# fail spuriously with clang + GNU ld.
if(REPGAME_LTO AND REPGAME_PLATFORM STREQUAL "linux")
	set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
endif()
set(REPGAME_GPU_PREBUILT_DIR "" CACHE PATH "Prebuilt GPU objects (prebuilt/gpu) when no toolchain is present")
set(REPGAME_GPU_OUT "${CMAKE_BINARY_DIR}/gpu" CACHE PATH "Output directory for built GPU objects")
# Static SDL3 install prefix for the cross builds (arm-sdl3 / steamframe-sdl3
# make targets build it; the headers are on every compile line).
set(REPGAME_SDL3_PREFIX "" CACHE PATH "Static SDL3 install prefix (arm/steamframe/windows)")
if(EXISTS /usr/bin/nvcc)
	set(_cuda_default ON)
else()
	set(_cuda_default OFF)
endif()
if(EXISTS /usr/bin/hipcc)
	set(_hip_default ON)
else()
	set(_hip_default OFF)
endif()
option(REPGAME_CUDA "Build CUDA GPU objects" ${_cuda_default})
option(REPGAME_HIP "Build HIP GPU objects" ${_hip_default})

# The dedicated server never includes EnTT or ImGui, so a server-only host
# doesn't need entt_build/ or imgui_build/.
if(REPGAME_BUILD_CLIENT AND NOT EXISTS ${CMAKE_SOURCE_DIR}/entt_build)
	message(FATAL_ERROR "entt_build/ is missing — run `make install` first")
endif()
if(REPGAME_BUILD_CLIENT AND NOT EXISTS ${CMAKE_SOURCE_DIR}/imgui_build)
	message(FATAL_ERROR "imgui_build/ is missing — run `make install` first")
endif()

# SQLite world storage (world.db) backs the per-chunk file kinds on the
# server and every native client (linux/arm/steamframe/windows — the blob
# lock is pthread_mutex_t, which mingw provides via winpthreads).
# wasm/android are the only exclusions: they never persist world files.
set(REPGAME_SQLITE OFF)
if(REPGAME_BUILD_SERVER OR REPGAME_PLATFORM STREQUAL "linux" OR
		REPGAME_PLATFORM STREQUAL "arm" OR REPGAME_PLATFORM STREQUAL "steamframe" OR
		REPGAME_PLATFORM STREQUAL "windows")
	set(REPGAME_SQLITE ON)
endif()
if(REPGAME_SQLITE AND NOT EXISTS ${CMAKE_SOURCE_DIR}/sqlite_build/sqlite3.c)
	message(FATAL_ERROR "sqlite_build/ is missing — run `make install` (or `make server-install` on a server-only host) first")
endif()

# Opt-in MCP agent attach (docs/mcp.md): every platform that defines
# REPGAME_LINUX gets it — the `RepGame --mcp` shim lives in src/linux/, so
# the AppImage is covered. windows/wasm/android compile it out (the
# src/common/mcp/*.cpp bodies are REPGAME_MCP-guarded).
set(REPGAME_MCP OFF)
if(REPGAME_PLATFORM STREQUAL "linux" OR REPGAME_PLATFORM STREQUAL "arm" OR
		REPGAME_PLATFORM STREQUAL "steamframe")
	set(REPGAME_MCP ON)
endif()
if(REPGAME_MCP AND REPGAME_BUILD_CLIENT AND NOT EXISTS ${CMAKE_SOURCE_DIR}/json_build/nlohmann/json.hpp)
	message(FATAL_ERROR "json_build/ is missing — run `make install` first")
endif()

list(APPEND CMAKE_MODULE_PATH ${CMAKE_SOURCE_DIR}/cmake)
include(RepGameSources)
include(RepGameBlobs)
if(REPGAME_PLATFORM STREQUAL "linux")
	include(RepGameGpu)
endif()

# Shared compile flags — the same warning set on every platform: warnings are
# errors so a warning on one toolchain can't silently ship on another.
add_library(repgame_flags INTERFACE)
target_compile_options(repgame_flags INTERFACE
	-Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-variable)
if(REPGAME_FRAME_POINTERS)
	target_compile_options(repgame_flags INTERFACE
		-fno-omit-frame-pointer -mno-omit-leaf-frame-pointer)
endif()
# Sanitizer variants (make linux_asan / linux_tsan presets). Debug-ish -O1
# keeps stacks readable; no LTO. When set, the linux link drops
# -static-libgcc/-static-libstdc++ (see the RepGame link line).
if(REPGAME_SANITIZER STREQUAL "asan")
	target_compile_options(repgame_flags INTERFACE -O1 -g -fno-omit-frame-pointer
		-fsanitize=address,undefined)
	target_link_options(repgame_flags INTERFACE
		-fsanitize=address,undefined)
elseif(REPGAME_SANITIZER STREQUAL "tsan")
	target_compile_options(repgame_flags INTERFACE -O1 -g -fno-omit-frame-pointer
		-fsanitize=thread)
	target_link_options(repgame_flags INTERFACE -fsanitize=thread)
endif()
# In release mode, don't check for GL errors. HW vsync is a runtime toggle on
# the 'v' key (default on), not a compile flag.
target_compile_definitions(repgame_flags INTERFACE
	$<$<CONFIG:Release>:REPGAME_SKIP_CHECK_FOR_GL_ERRORS>
	$<$<CONFIG:Debug>:REPGAME_DEBUG>)
target_include_directories(repgame_flags INTERFACE
	${CMAKE_SOURCE_DIR}/include
	${CMAKE_SOURCE_DIR}/imgui_build
	${CMAKE_SOURCE_DIR}/imgui_build/backends)

# Platform-specific compile/link config. repgame_platform carries the
# defines/includes/pic flags that differ per platform.
add_library(repgame_platform INTERFACE)

if(REPGAME_PLATFORM STREQUAL "linux")
	# Nothing uses GLU (gluErrorString has a local replacement in
	# Logging.hpp); GLEW_NO_GLU stops glew.h from pulling in <GL/glu.h>.
	target_compile_definitions(repgame_platform INTERFACE REPGAME_LINUX GLEW_NO_GLU)
	if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		# clang compiles -fPIE (it wins over -fno-pie in the old flags) and
		# links the toolchain default; -Wno-c++20-designator for the C++20
		# designated initializers used throughout.
		target_compile_options(repgame_platform INTERFACE -fPIE -Wno-c++20-designator)
	else()
		# g++: non-PIE objects and a non-PIE link.
		target_compile_options(repgame_platform INTERFACE -fno-pie)
		target_link_options(repgame_platform INTERFACE -no-pie)
		# GCC 15 (flatpak SDK) flags every bounded snprintf whose %s args
		# could exceed the buffer; truncation there is intended, so don't
		# fail on it.
		target_compile_options(repgame_platform INTERFACE -Wno-format-truncation)
	endif()
	set(REPGAME_PLATFORM_SHADER_DEFINES -DREPGAME_LINUX)
	set(REPGAME_IMGUI_BACKEND ${CMAKE_SOURCE_DIR}/imgui_build/backends/imgui_impl_sdl3.cpp)
	# SDL3 is dynamically linked, because it's too hard to statically link
	# against X11, and I don't want to compile it from source. Client-only:
	# the dedicated server has no client deps (repkap11.com builds it via
	# `make server` on a host without SDL3/Wayland dev packages).
	if(REPGAME_BUILD_CLIENT)
		find_package(PkgConfig REQUIRED)
		pkg_check_modules(SDL3 REQUIRED sdl3)
		pkg_check_modules(WAYLAND REQUIRED wayland-client)
		target_compile_options(repgame_platform INTERFACE ${SDL3_CFLAGS_OTHER} ${WAYLAND_CFLAGS_OTHER})
		target_include_directories(repgame_platform INTERFACE ${SDL3_INCLUDE_DIRS} ${WAYLAND_INCLUDE_DIRS})
	endif()
elseif(REPGAME_PLATFORM STREQUAL "arm" OR REPGAME_PLATFORM STREQUAL "steamframe")
	# Same warning/std/pic flags as the linux clang build, but GLES instead
	# of desktop GL+GLEW and the static SDL3 headers from the sysroot build.
	target_compile_definitions(repgame_platform INTERFACE
		REPGAME_LINUX GLEW_NO_GLU REPGAME_GLES IMGUI_IMPL_OPENGL_ES3)
	target_include_directories(repgame_platform INTERFACE ${REPGAME_SDL3_PREFIX}/include)
	set(REPGAME_IMGUI_BACKEND ${CMAKE_SOURCE_DIR}/imgui_build/backends/imgui_impl_sdl3.cpp)
	if(REPGAME_PLATFORM STREQUAL "arm")
		target_compile_options(repgame_platform INTERFACE -fno-pie -fPIE -Wno-c++20-designator)
		set(REPGAME_PLATFORM_SHADER_DEFINES -DREPGAME_LINUX -DREPGAME_GLES)
	else()
		# -march=armv8.2-a stays a platform flag (NOT the toolchain file) so
		# the SDL3/OpenXR builds keep their flags. steamframe adds GLES +
		# OpenXR on top of the arm config.
		target_compile_options(repgame_platform INTERFACE -march=armv8.2-a -fPIE -Wno-c++20-designator)
		target_compile_definitions(repgame_platform INTERFACE REPGAME_STEAMFRAME)
		set(REPGAME_PLATFORM_SHADER_DEFINES -DREPGAME_LINUX -DREPGAME_GLES -DREPGAME_STEAMFRAME)
	endif()
elseif(REPGAME_PLATFORM STREQUAL "windows")
	# SDL3 is a static libSDL3.a built from source (make windows-sdl3) so the
	# exe needs no DLLs beyond the ones Windows ships.
	target_compile_definitions(repgame_platform INTERFACE
		GLEW_STATIC GLEW_NO_GLU _WIN32_WINNT=0x0A00 REPGAME_WINDOWS)
	target_compile_options(repgame_platform INTERFACE -fno-pie -mwindows)
	target_link_options(repgame_platform INTERFACE -mwindows)
	# windows_build (make windows_build): static SDL3 + glew, used before the
	# common includes just like INCLUDES_WINDOWS.
	target_include_directories(repgame_platform BEFORE INTERFACE
		${REPGAME_SDL3_PREFIX}/include/SDL3
		${REPGAME_SDL3_PREFIX}/include
		${CMAKE_SOURCE_DIR}/windows_build/glew/include)
	set(REPGAME_PLATFORM_SHADER_DEFINES -DREPGAME_WINDOWS)
	set(REPGAME_IMGUI_BACKEND ${CMAKE_SOURCE_DIR}/imgui_build/backends/imgui_impl_sdl3.cpp)
elseif(REPGAME_PLATFORM STREQUAL "wasm")
	# USE_SDL is needed at compile time too: modern emscripten ports are no
	# longer installed into the shared sysroot, the flag injects the SDL2
	# include path. emdawnwebgpu likewise injects <webgpu/webgpu.h> — the
	# Dawn-based WebGPU binding for browser GPU mapgen (see
	# src/shaders/map_gen.wgsl and src/wasm/webgpu_mapgen.cpp).
	target_compile_definitions(repgame_platform INTERFACE REPGAME_WASM)
	target_compile_options(repgame_platform INTERFACE
		-Wno-c++20-designator -pthread -s USE_SDL=2 --use-port=emdawnwebgpu)
	set(REPGAME_IMGUI_BACKEND ${CMAKE_SOURCE_DIR}/imgui_build/backends/imgui_impl_sdl2.cpp)
else()
	message(FATAL_ERROR "Unknown REPGAME_PLATFORM: ${REPGAME_PLATFORM}")
endif()

if(REPGAME_AUDIO)
	target_compile_definitions(repgame_flags INTERFACE REPGAME_AUDIO)
	target_include_directories(repgame_flags INTERFACE ${CMAKE_BINARY_DIR}/include)
	# Generated MK_BLOB decls + music/sfx tables included by audio.cpp.
	set(SOUNDS_MANIFEST_HPP ${CMAKE_BINARY_DIR}/include/sounds_manifest.hpp)
	add_custom_command(OUTPUT ${SOUNDS_MANIFEST_HPP}
		COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/include
		COMMAND ${CMAKE_SOURCE_DIR}/tools/convert_sounds.sh gen ${SOUNDS_MANIFEST_HPP}
		DEPENDS ${CMAKE_SOURCE_DIR}/tools/sounds_manifest.txt ${CMAKE_SOURCE_DIR}/tools/convert_sounds.sh
		COMMENT "convert_sounds.sh gen sounds_manifest.hpp"
		VERBATIM)
	set_source_files_properties(${CMAKE_SOURCE_DIR}/src/common/audio.cpp
		PROPERTIES OBJECT_DEPENDS ${SOUNDS_MANIFEST_HPP})
endif()

# ---- blobs (every platform except wasm) -----------------------------------
set(REPGAME_BLOB_SOURCES)
if(REPGAME_BUILD_CLIENT AND NOT REPGAME_PLATFORM STREQUAL "wasm")
	repgame_asset_blobs(asset_blobs shader_processed DEFINES ${REPGAME_PLATFORM_SHADER_DEFINES})
	list(APPEND REPGAME_BLOB_SOURCES ${asset_blobs})
	# Window/taskbar icon for SDL_SetWindowIcon. bitmaps/icons/ stays outside
	# the bitmaps/*.png glob — Android uses its launcher mipmaps instead.
	repgame_blob(icon_blob icons window_icon png ${CMAKE_SOURCE_DIR}/bitmaps/icons/icon_512.png)
	list(APPEND REPGAME_BLOB_SOURCES ${icon_blob})

	if(REPGAME_AUDIO)
		# Sound blob per manifest entry; the .ogg conversion stays in make —
		# the wrapper builds the files before cmake runs.
		file(STRINGS ${CMAKE_SOURCE_DIR}/tools/sounds_manifest.txt _sound_lines)
		foreach(line IN LISTS _sound_lines)
			if(line MATCHES "^([a-z][a-z0-9_]*)\\|")
				set(name ${CMAKE_MATCH_1})
				repgame_blob(blob out_sounds ${name} ogg ${REPGAME_SOUND_OGG_DIR}/${name}.ogg)
				list(APPEND REPGAME_BLOB_SOURCES ${blob})
			endif()
		endforeach()
	endif()
endif()

# ---- wasm preload fs -------------------------------------------------------
# Sounds can't be embedded via ld -b binary on wasm — they ship as files in
# the WASMFS preload and audio.cpp loads "sounds/<name>.ogg" at runtime.
# LINK_DEPENDS on every staged file so asset changes repackage.
set(REPGAME_WASM_FS_FILES)
if(REPGAME_BUILD_CLIENT AND REPGAME_PLATFORM STREQUAL "wasm")
	set(_fs ${CMAKE_BINARY_DIR}/fs)
	# Same bitmap set as the blob builds (bitmaps/*.png — icons/ is a subdir
	# and doesn't ship in the preload).
	file(GLOB bitmap_pngs CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/bitmaps/*.png)
	repgame_preprocess_glsl(${_fs}/src/shaders wasm_glsl DEFINES -DREPGAME_WASM)
	repgame_preprocess_wgsl(${_fs}/src/shaders ${CMAKE_BINARY_DIR}/gen wasm_wgsl)
	list(APPEND REPGAME_WASM_FS_FILES ${wasm_glsl} ${wasm_wgsl})

	foreach(png ${bitmap_pngs})
		get_filename_component(name ${png} NAME_WE)
		set(out ${_fs}/bitmaps/${name}.bin)
		add_custom_command(OUTPUT ${out}
			COMMAND ${CMAKE_COMMAND} -E make_directory ${_fs}/bitmaps
			COMMAND ${CMAKE_COMMAND} -E copy ${png} ${out}
			DEPENDS ${png}
			VERBATIM)
		list(APPEND REPGAME_WASM_FS_FILES ${out})
	endforeach()

	file(GLOB font_ttfs CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/fonts/*.ttf)
	foreach(ttf ${font_ttfs})
		get_filename_component(name ${ttf} NAME)
		set(out ${_fs}/fonts/${name})
		add_custom_command(OUTPUT ${out}
			COMMAND ${CMAKE_COMMAND} -E make_directory ${_fs}/fonts
			COMMAND ${CMAKE_COMMAND} -E copy ${ttf} ${out}
			DEPENDS ${ttf}
			VERBATIM)
		list(APPEND REPGAME_WASM_FS_FILES ${out})
	endforeach()

	if(REPGAME_AUDIO)
		file(STRINGS ${CMAKE_SOURCE_DIR}/tools/sounds_manifest.txt _sound_lines)
		foreach(line IN LISTS _sound_lines)
			if(line MATCHES "^([a-z][a-z0-9_]*)\\|")
				set(name ${CMAKE_MATCH_1})
				set(out ${_fs}/sounds/${name}.ogg)
				add_custom_command(OUTPUT ${out}
					COMMAND ${CMAKE_COMMAND} -E make_directory ${_fs}/sounds
					COMMAND ${CMAKE_COMMAND} -E copy ${REPGAME_SOUND_OGG_DIR}/${name}.ogg ${out}
					DEPENDS ${REPGAME_SOUND_OGG_DIR}/${name}.ogg
					VERBATIM)
				list(APPEND REPGAME_WASM_FS_FILES ${out})
			endif()
		endforeach()
	endif()
endif()

# ---- imgui (vendored: -Wall/-Wextra but not -Werror) -----------------------
if(REPGAME_BUILD_CLIENT)
	add_library(repgame_imgui OBJECT
		${REPGAME_IMGUI_CORE_SOURCES}
		${REPGAME_IMGUI_BACKEND})
	target_link_libraries(repgame_imgui PRIVATE repgame_flags repgame_platform)
	# Source-level options append after the interface -Werror, so this wins.
	set(_imgui_options -Wno-error)
	if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|Emscripten")
		# clang-only warning: imgui_widgets.cpp passes an uninitialized
		# empty_string to stb_textedit_replace. Vendored — don't patch it.
		list(APPEND _imgui_options -Wno-uninitialized-const-pointer)
	endif()
	if(REPGAME_PLATFORM STREQUAL "wasm")
		# imgui_impl_opengl3 auto-detects Emscripten as GLES2/WebGL1, but the
		# game creates a WebGL2/GLES3 context (SDL_GL_CONTEXT_MAJOR_VERSION=3,
		# MAX_WEBGL_VERSION=2), so force the ES3 path ("#version 300 es").
		list(APPEND _imgui_options -DIMGUI_IMPL_OPENGL_ES3)
	endif()
	set_source_files_properties(${REPGAME_IMGUI_CORE_SOURCES} ${REPGAME_IMGUI_BACKEND}
		PROPERTIES COMPILE_OPTIONS "${_imgui_options}")
	# No PCH on this target: imgui.cpp/imgui_draw/... define
	# IMGUI_DEFINE_MATH_OPERATORS before including imgui.h — a pch without
	# the define freezes the header without the ImVec2 operators and they
	# fail to compile. Six sources compile once; the win would be nil.
endif()

# ---- clay (vendored: warnings are not errors in the upstream impl) --------
if(REPGAME_BUILD_CLIENT)
	# Same treatment as imgui: the vendored clay.h implementation trips
	# -Wmissing-(designated-)field-initializers, which we don't want to
	# patch out of the vendored file. -Wno-missing-field-initializers is
	# the only flag gcc has and covers the designated sub-group on clang,
	# so one flag works everywhere.
	set_source_files_properties(${CMAKE_SOURCE_DIR}/src/common/vendor/clay.cpp
		PROPERTIES COMPILE_OPTIONS "-Wno-error;-Wno-missing-field-initializers")
	# Project sources declaring Clay elements leave the rest of the
	# declaration designated-initializers unmentioned on purpose.
	set(REPGAME_CLAY_SOURCES ${CMAKE_SOURCE_DIR}/src/common/ui_layout.cpp)
	set_source_files_properties(${REPGAME_CLAY_SOURCES}
		PROPERTIES COMPILE_OPTIONS -Wno-missing-field-initializers)
endif()

# ---- sqlite (vendored amalgamation; warnings are not errors) --------------
if(REPGAME_SQLITE)
	enable_language(C)
	add_library(repgame_sqlite OBJECT ${CMAKE_SOURCE_DIR}/sqlite_build/sqlite3.c)
	# Vendored C — don't hold it to the project warning set.
	target_compile_options(repgame_sqlite PRIVATE -w)
	# CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE is global; without this the
	# gcc-compiled TU would emit .gnu.lto bitcode that ld.lld can't read.
	# The <CONFIG> property wins over the generic one, so clear each config.
	foreach(cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
		set_target_properties(repgame_sqlite PROPERTIES INTERPROCEDURAL_OPTIMIZATION_${cfg} OFF)
	endforeach()
	target_compile_definitions(repgame_platform INTERFACE REPGAME_MAP_SQLITE)
	target_include_directories(repgame_platform SYSTEM INTERFACE ${CMAKE_SOURCE_DIR}/sqlite_build)
endif()

# ---- client ---------------------------------------------------------------
if(REPGAME_BUILD_CLIENT)
	if(REPGAME_PLATFORM STREQUAL "wasm")
		file(GLOB platform_srcs CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/wasm/*.cpp)
	elseif(REPGAME_PLATFORM STREQUAL "windows")
		file(GLOB platform_srcs CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/windows/*.cpp)
		# The Windows client shares the Linux native socket transport via
		# the socket_compat shim (winsock2).
		list(APPEND platform_srcs ${CMAKE_SOURCE_DIR}/src/linux/multiplayer.cpp)
		# windres embeds the .ico into RepGame.exe (explorer/taskbar icon);
		# the .rc is generated with an absolute path since windres resolves
		# ICON filenames against the build dir, not the source dir.
		enable_language(RC)
		file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/repgame.rc
			CONTENT "IDI_ICON1 ICON \"${CMAKE_SOURCE_DIR}/bitmaps/icons/icon.ico\"\n")
		list(APPEND platform_srcs ${CMAKE_BINARY_DIR}/repgame.rc)
	else()
		file(GLOB platform_srcs CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/linux/*.cpp)
	endif()
	add_executable(RepGame
		${REPGAME_COMMON_SOURCES}
		${platform_srcs}
		${REPGAME_BLOB_SOURCES}
		$<$<BOOL:${REPGAME_SQLITE}>:$<TARGET_OBJECTS:repgame_sqlite>>
		$<TARGET_OBJECTS:repgame_imgui>)
	if(REPGAME_AUDIO)
		target_sources(RepGame PRIVATE ${SOUNDS_MANIFEST_HPP})
	endif()
	# Build the preprocessed shaders before the .S blobs that .incbin them.
	if(shader_processed)
		set_source_files_properties(${shader_processed} PROPERTIES HEADER_FILE_ONLY TRUE)
		target_sources(RepGame PRIVATE ${shader_processed})
	endif()

	target_link_libraries(RepGame PRIVATE repgame_flags repgame_platform)
	# Client-only: the dedicated server must build without entt_build/.
	target_include_directories(RepGame SYSTEM PRIVATE ${CMAKE_SOURCE_DIR}/entt_build/src)
	# MCP attach mode: client target only — never the server, never the PCH.
	if(REPGAME_MCP)
		target_compile_definitions(RepGame PRIVATE REPGAME_MCP)
		target_include_directories(RepGame SYSTEM PRIVATE ${CMAKE_SOURCE_DIR}/json_build)
	endif()

	# Vendored headers only — glm/entt/imgui are ~40% of a typical TU's
	# parse time. No project headers (a pch edit would rebuild the
	# serialized pch before every TU) and no GL headers (glew must precede
	# gl.h, which SDL_opengl.h pulls in).
	if(REPGAME_PCH)
		if(REPGAME_PLATFORM STREQUAL "wasm")
			set(_pch_sdl <SDL2/SDL.h>)
		else()
			set(_pch_sdl <SDL3/SDL.h>)
		endif()
		target_precompile_headers(RepGame PRIVATE
			<glm/glm.hpp> <glm/gtx/hash.hpp> <glm/gtc/matrix_transform.hpp>
			<glm/gtc/quaternion.hpp> <entt/entity/registry.hpp> <imgui.h>
			${_pch_sdl})
	endif()

	if(REPGAME_PLATFORM STREQUAL "linux")
		if(REPGAME_USE_LLD)
			target_link_options(RepGame PRIVATE -fuse-ld=lld)
		endif()
		# ThinLTO cache: a one-file change re-optimizes only that module at
		# link instead of the whole binary. Lives in the build dir so
		# clean-linux wipes it. Clang+lld only — gcc/GNU ld (e.g. flatpak)
		# just doesn't get a cache.
		if(REPGAME_LTO AND REPGAME_USE_LLD AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
			target_link_options(RepGame PRIVATE
				$<$<CONFIG:Release>:-Wl,--thinlto-cache-dir=${CMAKE_BINARY_DIR}/thinlto-cache>
				$<$<CONFIG:Release>:-Wl,--thinlto-cache-policy=cache_size_bytes=2g>)
		endif()
		repgame_gpu_link(RepGame)
		# Link line kept literal from linux.mk; LTO comes from REPGAME_LTO /
		# CMAKE_INTERPROCEDURAL_OPTIMIZATION (-flto=thin on compile+link).
		target_link_libraries(RepGame PRIVATE
			-lSDL3 -Wl,-Bstatic -lGLEW -Wl,-Bdynamic -lGL -lpthread -lm -ldl
			-lwayland-client)
		# Sanitizer runtimes need the shared C++ runtime; the default builds
		# keep the static link.
		if(NOT REPGAME_SANITIZER)
			target_link_libraries(RepGame PRIVATE -static-libgcc -static-libstdc++)
		endif()
	elseif(REPGAME_PLATFORM STREQUAL "arm")
		# The old arm.mk's link-only -flto was a no-op (objects were never
		# LTO-compiled) and is dropped here.
		target_link_options(RepGame PRIVATE -fuse-ld=lld)
		target_link_libraries(RepGame PRIVATE
			${REPGAME_SDL3_PREFIX}/lib/libSDL3.a -lGLESv2 -lwayland-client
			-lpthread -lm -ldl -static-libgcc -static-libstdc++)
	elseif(REPGAME_PLATFORM STREQUAL "steamframe")
		# SDL3 loads most X11/Wayland extension libs via dlopen at runtime;
		# -lX11 and -lwayland-client cover the core entry points, all present
		# in sniper. A static libSDL3.a resolves its video backends at link
		# time (SDL_*_SHARED ended up OFF), so the Wayland/X11 support libs
		# it recorded must be linked too — all present in the sniper runtime.
		target_link_options(RepGame PRIVATE -fuse-ld=lld)
		target_link_libraries(RepGame PRIVATE
			${REPGAME_SDL3_PREFIX}/lib/libSDL3.a -lGLESv2 -lEGL
			-lwayland-client -lwayland-cursor -lwayland-egl -lxkbcommon
			-lX11 -lXext -lXcursor -lXi -lXfixes -lXrandr -lXss -lXtst
			-lpulse
			-lpthread -lm -ldl -static-libgcc -static-libstdc++)
	elseif(REPGAME_PLATFORM STREQUAL "windows")
		target_link_libraries(RepGame PRIVATE
			${CMAKE_SOURCE_DIR}/windows_build/glew/lib/libglew32.a
			${REPGAME_SDL3_PREFIX}/lib/libSDL3.a
			-Wl,--no-undefined -Wl,--dynamicbase -Wl,--nxcompat -Wl,--high-entropy-va
			-lm -luser32 -lgdi32 -lwinmm -limm32 -lole32 -loleaut32 -lshell32
			-lsetupapi -lversion -luuid -lws2_32 -ladvapi32 -lcfgmgr32
			-lopengl32 -lpthread
			# -static (not just -static-libgcc/-static-libstdc++) also pulls
			# winpthread in, so no libwinpthread-1.dll is needed.
			-static)
	elseif(REPGAME_PLATFORM STREQUAL "wasm")
		set_target_properties(RepGame PROPERTIES SUFFIX ".js")
		# SHELL: keeps each `-s X=Y` pair together — CMake would otherwise
		# de-duplicate the repeated `-s` tokens in the link line.
		target_link_options(RepGame PRIVATE
			"SHELL:-s WASMFS=1"
			"SHELL:-s USE_SDL=2"
			--use-port=emdawnwebgpu
			"SHELL:-s MAX_WEBGL_VERSION=2"
			"SHELL:-s ASSERTIONS=1"
			"SHELL:-s EXPORTED_FUNCTIONS='[\"_main\", \"_repgame_wasm_start_storage\", \"_repgame_wasm_request_exit\", \"_repgame_wasm_request_menu\", \"_repgame_wasm_pointer_lock_result\", \"_repgame_wasm_set_server\", \"_repgame_main_probe_get\", \"_repgame_wasm_back\", \"_repgame_wasm_touch_ui\", \"_repgame_wasm_wants_text\", \"_repgame_wasm_text\", \"_repgame_wasm_text_key\", \"_repgame_wasm_player_x\", \"_repgame_wasm_player_z\", \"_repgame_wasm_touch_rect\"]'"
			-lwebsocket.js
			"SHELL:-s EXPORTED_RUNTIME_METHODS='[\"ccall\", \"cwrap\"]'"
			-pthread
			"SHELL:-s PTHREAD_POOL_SIZE=navigator.hardwareConcurrency"
			# INITIAL_MEMORY=3968MB (wasm4gb): the default 2GB cap was hit
			# while loading chunks — WebGPU mapgen fills the loader faster so
			# more chunks are resident (observed demand ~3.77GB). Preallocate
			# rather than grow: with pthreads, ALLOW_MEMORY_GROWTH makes a
			# heap grow sync-park every worker on a futex, which deadlocks
			# against a worker blocked in pthread_cond_wait (observed as a
			# full-page freeze when the UI allocated while a worker waited on
			# a WebGPU job); and the alternative — GROWABLE_ARRAYBUFFERS
			# resizable SharedArrayBuffers — is rejected by Chrome's WebGL
			# entry points (bufferSubData et al. refuse resizable-buffer
			# views). A fixed SharedArrayBuffer commits lazily and sidesteps
			# both. Stay under 4GB: exactly 4GB wraps wasm32 heap accounting
			# (arena computes to ~0 -> instant OOM). >2GB needs wasm4gb,
			# supported by modern Chrome/Safari and Firefox 154+.
			"SHELL:-s INITIAL_MEMORY=3968MB"
			# Default STACK_SIZE is 64KB. emdawnwebgpu delivers JS
			# error/diagnostic strings to wasm callbacks via
			# stringToUTF8OnStack — a large Dawn message (validation errors
			# embed indented context) overflows a small stack and shows up as
			# a stack-cookie smash. 8MB covers arbitrarily large messages.
			"SHELL:-s STACK_SIZE=8MB"
			--preload-file ${CMAKE_BINARY_DIR}/fs@)
		set_target_properties(RepGame PROPERTIES LINK_DEPENDS "${REPGAME_WASM_FS_FILES}")
		target_sources(RepGame PRIVATE ${REPGAME_WASM_FS_FILES})
		# src/wasm/input.cpp is just #include "../linux/input.cpp" — the
		# compiler depfile covers it.
	endif()

	if(REPGAME_OPENXR)
		target_compile_definitions(RepGame PRIVATE REPGAME_OPENXR)
		target_include_directories(RepGame PRIVATE ${REPGAME_OPENXR_PREFIX}/include)
		if(REPGAME_PLATFORM STREQUAL "steamframe")
			target_link_libraries(RepGame PRIVATE ${REPGAME_OPENXR_PREFIX}/lib/libopenxr_loader.a)
		else()
			target_link_libraries(RepGame PRIVATE ${REPGAME_OPENXR_PREFIX}/lib/libopenxr_loader.a -lEGL)
		endif()
	endif()

	set_target_properties(RepGame PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY ${REPGAME_OUTPUT_DIR})
endif()

# ---- server (linux only) ---------------------------------------------------
if(REPGAME_BUILD_SERVER)
	file(GLOB server_srcs CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/server/*.cpp)
	# Exactly the common objects the old server.mk linked from the debug tree.
	set(server_common
		src/common/utils/file_utils.cpp
		src/common/utils/map_storage.cpp
		src/common/utils/player_data.cpp
		src/common/chunk_buffer_pool.cpp
		src/common/container.cpp
		src/common/container_ops.cpp
		src/common/furnace.cpp
		src/common/net/packet.cpp
		src/common/net/framed_socket.cpp
		src/common/chat.cpp
		src/common/sign.cpp
		src/common/smelting.cpp
		src/common/item.cpp
		src/common/external_content.cpp
		src/common/mob_types.cpp
		src/common/vehicle_types.cpp
		src/common/weather.cpp
		src/common/block_definitions.cpp)
	add_executable(RepGameServer ${server_srcs} ${server_common}
		$<$<BOOL:${REPGAME_SQLITE}>:$<TARGET_OBJECTS:repgame_sqlite>>)
	target_link_libraries(RepGameServer PRIVATE repgame_flags repgame_platform)
	# No SDL/imgui: the server host builds without client deps.
	if(REPGAME_PCH)
		target_precompile_headers(RepGameServer PRIVATE <glm/glm.hpp>)
	endif()
	set_target_properties(RepGameServer PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/out/server)
endif()
