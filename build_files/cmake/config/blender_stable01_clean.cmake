# SPDX-License-Identifier: GPL-2.0-or-later
# Full official Blender release profile, plus BSE requirements.
# Configure a NEW Windows x64 build directory using -C this file.
# Do not apply to a prior validated installation or to ARM64.
include("${CMAKE_CURRENT_LIST_DIR}/blender_release.cmake")
set(WITH_CYCLES ON CACHE BOOL "" FORCE)
set(WITH_CYCLES_DEVICE_CUDA ON CACHE BOOL "" FORCE)
set(WITH_CYCLES_DEVICE_OPTIX ON CACHE BOOL "" FORCE)
set(WITH_CYCLES_DEVICE_HIP ON CACHE BOOL "" FORCE)
set(WITH_CYCLES_DEVICE_HIPRT ON CACHE BOOL "" FORCE)
set(WITH_CYCLES_CUDA_BINARIES ON CACHE BOOL "" FORCE)
set(WITH_CYCLES_HIP_BINARIES ON CACHE BOOL "" FORCE)
set(WITH_CUDA_DYNLOAD ON CACHE BOOL "" FORCE)
# Do not narrow architecture lists to the development GPU.
# Sculpt experimental SDKs/flags remain separate and must be qualified.
