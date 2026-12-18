# CUDA/HIP GPU objects via add_custom_command around nvcc/hipcc — mirrors
# makefiles/cuda.mk and hip.mk. enable_language(CUDA/HIP) comes in a later
# phase. Buildable standalone (CLIENT=OFF SERVER=OFF) for the docker
# gpu-prebuilt path: objects land under ${REPGAME_GPU_OUT}/linux/{cuda,hip}
# so `make gpu-prebuilt` keeps producing the layout the flatpak consumes.

set(REPGAME_NVCC /usr/bin/nvcc)
set(REPGAME_HIPCC /usr/bin/hipcc)

if(REPGAME_CUDA AND EXISTS ${REPGAME_NVCC})
	set(REPGAME_CUDA_BUILT 1)
else()
	set(REPGAME_CUDA_BUILT 0)
endif()
if(REPGAME_HIP AND EXISTS ${REPGAME_HIPCC})
	set(REPGAME_HIP_BUILT 1)
else()
	set(REPGAME_HIP_BUILT 0)
endif()

if(CMAKE_CXX_COMPILER_LAUNCHER)
	set(_gpu_launcher ${CMAKE_CXX_COMPILER_LAUNCHER})
else()
	set(_gpu_launcher)
endif()

# ---- CUDA ----------------------------------------------------------------
set(REPGAME_CUDA_LINK_OBJECTS)
if(REPGAME_CUDA_BUILT)
	set(_cuda_dir ${REPGAME_GPU_OUT}/linux/cuda)
	# Debug builds only need the dev GPU's arch — the full fatbin set turns
	# each .cu into ~a minute of nvcc. Release and gpu-prebuilt (no build type)
	# keep the full lists.
	if(CMAKE_BUILD_TYPE STREQUAL "Debug")
		set(_cuda_archs
			-gencode=arch=compute_75,code=sm_75
			-gencode=arch=compute_75,code=compute_75)
	else()
		set(_cuda_archs
			-arch=sm_50
			-gencode=arch=compute_50,code=sm_50
			-gencode=arch=compute_52,code=sm_52
			-gencode=arch=compute_60,code=sm_60
			-gencode=arch=compute_61,code=sm_61
			-gencode=arch=compute_70,code=sm_70
			-gencode=arch=compute_75,code=sm_75
			-gencode=arch=compute_75,code=compute_75)
	endif()
	set(_cuda_flags
		-Xcompiler -Wall
		-Xcompiler -Wextra
		-Xcompiler -Werror
		-Xcompiler -Wno-unused-parameter
		-Xcompiler -Wno-unused-variable
		${_cuda_archs}
		-Xcompiler -fPIC -DREPGAME_LINUX)
	set(_cuda_includes
		-I${CMAKE_SOURCE_DIR}/include/
		-I${CMAKE_SOURCE_DIR}/imgui_build
		-I${CMAKE_SOURCE_DIR}/imgui_build/backends
		-isystem ${CMAKE_SOURCE_DIR}/entt_build/src)
	file(GLOB _cuda_srcs CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/linux/cuda/*.cu)
	set(_cuda_objects)
	foreach(src ${_cuda_srcs})
		get_filename_component(name ${src} NAME_WE)
		set(obj ${_cuda_dir}/${name}.o)
		set(dep ${CMAKE_BINARY_DIR}/gpu-deps/${name}.cu.d)
		add_custom_command(OUTPUT ${obj}
			COMMAND ${CMAKE_COMMAND} -E make_directory ${_cuda_dir}
			COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/gpu-deps
			COMMAND ${_gpu_launcher} ${REPGAME_NVCC} -x cu -dc -c ${_cuda_includes} ${_cuda_flags}
				-MT ${obj} -MD -MF ${dep} ${src} -o ${obj}
			DEPFILE ${dep}
			DEPENDS ${src}
			COMMENT "nvcc ${name}.cu"
			VERBATIM
			COMMAND_EXPAND_LISTS)
		list(APPEND _cuda_objects ${obj})
	endforeach()
	set(_cuda_device ${_cuda_dir}/libRepGame_device.o)
	set(_cuda_lib ${_cuda_dir}/libRepGame.o)
	add_custom_command(OUTPUT ${_cuda_device}
		COMMAND ${_gpu_launcher} ${REPGAME_NVCC} ${_cuda_flags} --lib ${_cuda_objects} -o ${_cuda_device}
		DEPENDS ${_cuda_objects}
		COMMENT "nvcc --lib libRepGame_device.o"
		VERBATIM
		COMMAND_EXPAND_LISTS)
	add_custom_command(OUTPUT ${_cuda_lib}
		COMMAND ${_gpu_launcher} ${REPGAME_NVCC} ${_cuda_flags} -dlink ${_cuda_device} -o ${_cuda_lib}
		DEPENDS ${_cuda_device}
		COMMENT "nvcc -dlink libRepGame.o"
		VERBATIM
		COMMAND_EXPAND_LISTS)
	set(REPGAME_CUDA_LINK_OBJECTS ${_cuda_lib} ${_cuda_device})
	add_custom_target(repgame_cuda DEPENDS ${REPGAME_CUDA_LINK_OBJECTS})
else()
	add_custom_target(repgame_cuda
		COMMAND ${CMAKE_COMMAND} -E echo "repgame_cuda: nvcc not found or REPGAME_CUDA=OFF")
endif()

# ---- HIP -----------------------------------------------------------------
set(REPGAME_HIP_LINK_OBJECTS)
if(REPGAME_HIP_BUILT)
	set(_hip_dir ${REPGAME_GPU_OUT}/linux/hip)
	# Generic code objects target an entire GPU family with one arch, so a
	# single binary runs on every supported AMD GPU (including future ones
	# within each family) without listing each chip individually. Requires
	# Code Object V6 (ROCm 6.0+); gfx12-generic / gfx1151 need a newer ROCm
	# on the build machine. Debug builds only compile the dev GPU's family.
	if(CMAKE_BUILD_TYPE STREQUAL "Debug")
		set(_hip_archs --offload-arch=gfx12-generic)
	else()
		set(_hip_archs
			--offload-arch=gfx9-generic
			--offload-arch=gfx10-1-generic
			--offload-arch=gfx10-3-generic
			--offload-arch=gfx11-generic
			--offload-arch=gfx12-generic)
	endif()
	set(_hip_flags
		-Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-variable
		-Wno-c++20-designator
		${_hip_archs}
		-fPIC -DREPGAME_LINUX)
	set(_hip_includes
		-I${CMAKE_SOURCE_DIR}/include/
		-I${CMAKE_SOURCE_DIR}/imgui_build
		-I${CMAKE_SOURCE_DIR}/imgui_build/backends
		-isystem ${CMAKE_SOURCE_DIR}/entt_build/src)
	file(GLOB _hip_srcs CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/linux/hip/*.hip)
	set(_hip_objects)
	foreach(src ${_hip_srcs})
		get_filename_component(name ${src} NAME_WE)
		set(obj ${_hip_dir}/${name}.o)
		set(dep ${CMAKE_BINARY_DIR}/gpu-deps/${name}.hip.d)
		add_custom_command(OUTPUT ${obj}
			COMMAND ${CMAKE_COMMAND} -E make_directory ${_hip_dir}
			COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/gpu-deps
			COMMAND ${_gpu_launcher} ${REPGAME_HIPCC} -x hip -c -fno-rtti ${_hip_includes} ${_hip_flags}
				-MT ${obj} -MD -MF ${dep} ${src} -o ${obj}
			DEPFILE ${dep}
			DEPENDS ${src}
			COMMENT "hipcc ${name}.hip"
			VERBATIM
			COMMAND_EXPAND_LISTS)
		list(APPEND _hip_objects ${obj})
	endforeach()
	set(REPGAME_HIP_LINK_OBJECTS ${_hip_objects})
	add_custom_target(repgame_hip DEPENDS ${REPGAME_HIP_LINK_OBJECTS})
else()
	add_custom_target(repgame_hip
		COMMAND ${CMAKE_COMMAND} -E echo "repgame_hip: hipcc not found or REPGAME_HIP=OFF")
endif()

# repgame_gpu_link(<target>): add GPU objects, defines and runtime libs —
# freshly built when a toolchain is present, otherwise the prebuilt objects
# from REPGAME_GPU_PREBUILT_DIR (same else-branch flags as the old makefiles).
# HIP never links -lamdhip64: hip_shim.cpp satisfies the objects' hip* calls
# and dlopens libamdhip64 at first use, so the binary still launches (CPU
# fallback) on machines without the ROCm runtime installed.
function(repgame_gpu_link target)
	if(REPGAME_CUDA_BUILT)
		target_sources(${target} PRIVATE ${REPGAME_CUDA_LINK_OBJECTS})
		target_compile_definitions(${target} PRIVATE REPGAME_BUILD_WITH_CUDA)
		target_link_libraries(${target} PRIVATE -lcudart_static)
	# No CUDA toolchain (e.g. the flatpak sandbox): link objects prebuilt in
	# the Docker image by `make gpu-prebuilt` (makefiles/docker.mk). cudart
	# is static, so only libcudart_static.a is needed from
	# $(GPU_PREBUILT_DIR)/lib at link time.
	elseif(NOT "${REPGAME_GPU_PREBUILT_DIR}" STREQUAL "" AND
			EXISTS ${REPGAME_GPU_PREBUILT_DIR}/linux/cuda/libRepGame.o)
		target_sources(${target} PRIVATE
			${REPGAME_GPU_PREBUILT_DIR}/linux/cuda/libRepGame.o
			${REPGAME_GPU_PREBUILT_DIR}/linux/cuda/libRepGame_device.o)
		target_compile_definitions(${target} PRIVATE REPGAME_BUILD_WITH_CUDA)
		target_link_libraries(${target} PRIVATE
			-L${REPGAME_GPU_PREBUILT_DIR}/lib
			-Wl,-rpath-link,${REPGAME_GPU_PREBUILT_DIR}/lib
			-lcudart_static)
	endif()

	if(REPGAME_HIP_BUILT)
		target_sources(${target} PRIVATE ${REPGAME_HIP_LINK_OBJECTS}
			${CMAKE_SOURCE_DIR}/src/linux/hip/hip_shim.cpp)
		target_compile_definitions(${target} PRIVATE REPGAME_BUILD_WITH_HIP)
	# No HIP toolchain (e.g. the flatpak sandbox): link objects prebuilt in
	# the Docker image by `make gpu-prebuilt`. The ROCm runtime libs are
	# dlopened at runtime by hip_shim.cpp, not linked.
	elseif(NOT "${REPGAME_GPU_PREBUILT_DIR}" STREQUAL "")
		file(GLOB _hip_prebuilt ${REPGAME_GPU_PREBUILT_DIR}/linux/hip/*.o)
		if(_hip_prebuilt)
			target_sources(${target} PRIVATE ${_hip_prebuilt}
				${CMAKE_SOURCE_DIR}/src/linux/hip/hip_shim.cpp)
			target_compile_definitions(${target} PRIVATE REPGAME_BUILD_WITH_HIP)
		endif()
	endif()
endfunction()
