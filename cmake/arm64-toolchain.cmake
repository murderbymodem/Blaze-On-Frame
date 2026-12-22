# Compiles for the Steam Frame (ARM64 Linux) on another computer, against Valve's
# Steam Runtime SDK. scripts/build_arm64.sh sets GGB_SYSROOT.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
if(NOT GGB_SYSROOT)
    set(GGB_SYSROOT "$ENV{GGB_SYSROOT}")
endif()
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES GGB_SYSROOT)
set(CMAKE_SYSROOT "${GGB_SYSROOT}")
set(CMAKE_C_COMPILER clang)
set(CMAKE_C_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_CXX_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_LIBRARY_ARCHITECTURE aarch64-linux-gnu)

# No fused multiply-add: it rounds once instead of twice, which changes the
# results of the PS2's vector units.
set(CMAKE_CXX_FLAGS_INIT "-march=armv8.2-a+fp16+dotprod -ffp-contract=off --gcc-install-dir=${GGB_SYSROOT}/usr/lib/gcc-14/lib/gcc/aarch64-linux-gnu/14")
set(CMAKE_C_FLAGS_INIT "-march=armv8.2-a+fp16+dotprod -ffp-contract=off --gcc-install-dir=${GGB_SYSROOT}/usr/lib/gcc-14/lib/gcc/aarch64-linux-gnu/14")
# The runtime's own libstdc++ is older than the one we compile with.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-fuse-ld=lld -static-libstdc++")

set(CMAKE_FIND_ROOT_PATH "${GGB_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# shm_open lives in librt in the SDK's glibc 2.31.
set(CMAKE_CXX_STANDARD_LIBRARIES_INIT "-lrt")
