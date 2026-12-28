# Cross toolchain: Linux aarch64 (R36S / RK3326 handhelds and other arm64 Linux boxes).
#
#   cmake -G Ninja -B build/port/obj-r36s -S port \
#     -DCMAKE_TOOLCHAIN_FILE=port/tools/tc-aarch64-linux.cmake \
#     -DKHDAYS_GEN=$PWD/build/port/gen-arm64 \
#     -DCMAKE_BUILD_TYPE=Release
#
# Host: clang from MSYS2's clang64 (any clang with the aarch64-linux-gnu target and ld.lld works).
# Sysroot: an arm64 Linux rootfs (Debian trixie: docker image rootfs + libc6-dev, libstdc++-14-dev,
# libgcc-14-dev, linux-libc-dev, libvulkan-dev, libdrm-dev, libwayland-dev, libxkbcommon-dev,
# libasound2-dev, libudev-dev ...). Override with -DKHDAYS_SYSROOT=<rootfs>.

if(NOT DEFINED KHDAYS_SYSROOT)
    set(KHDAYS_SYSROOT "C:/Users/Admin/r36s-sysroot/rootfs" CACHE PATH "arm64 Linux rootfs to build against")
endif()
set(CMAKE_SYSROOT "${KHDAYS_SYSROOT}")

set(KHDAYS_LLVM_BIN "C:/msys64/clang64/bin" CACHE PATH "clang + lld directory on the host")
set(CMAKE_C_COMPILER   "${KHDAYS_LLVM_BIN}/clang.exe")
set(CMAKE_CXX_COMPILER "${KHDAYS_LLVM_BIN}/clang++.exe")
set(CMAKE_ASM_COMPILER "${KHDAYS_LLVM_BIN}/clang.exe")
set(CMAKE_C_COMPILER_TARGET   aarch64-linux-gnu)
set(CMAKE_CXX_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_ASM_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_AR "${KHDAYS_LLVM_BIN}/llvm-ar.exe" CACHE FILEPATH "")
set(CMAKE_RANLIB "${KHDAYS_LLVM_BIN}/llvm-ranlib.exe" CACHE FILEPATH "")

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

# libgcc/libstdc++ crt objects from the sysroot's GCC 14 directory.
set(KHDAYS_GCC_DIR "${KHDAYS_SYSROOT}/usr/lib/gcc/aarch64-linux-gnu/14")
# libgcc instead of compiler-rt: the host's clang has no aarch64 builtins/libunwind.
# MSYS2's clang defaults to libc++: the target's GCC C++ runtime is libstdc++.
# Pass --gcc-install-dir so clang++ locates libstdc++ headers in the sysroot.
set(CMAKE_CXX_FLAGS_INIT "--gcc-install-dir=${KHDAYS_GCC_DIR} -stdlib=libstdc++")
# libgcc instead of compiler-rt: the host's clang has no aarch64 builtins/libunwind.
set(KHDAYS_LD_FLAGS "-fuse-ld=lld --gcc-install-dir=${KHDAYS_GCC_DIR} -rtlib=libgcc -unwindlib=libgcc -stdlib=libstdc++ -Wl,--build-id=none")
set(CMAKE_EXE_LINKER_FLAGS_INIT    "${KHDAYS_LD_FLAGS}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${KHDAYS_LD_FLAGS}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${KHDAYS_LD_FLAGS}")

# pkg-config: use mingw64's native pkg-config (the MSYS2 /usr/bin/pkg-config ignores
# PKG_CONFIG_LIBDIR / PKG_CONFIG_SYSROOT_DIR). Pass --dont-define-prefix so pkgconf does not
# relocate prefix to .../usr/lib or double-prefix ${pc_sysrootdir}.
if(EXISTS "C:/msys64/mingw64/bin/pkg-config.exe")
    set(PKG_CONFIG_EXECUTABLE "C:/msys64/mingw64/bin/pkg-config.exe" CACHE FILEPATH "")
    set(PKG_CONFIG_ARGN "--dont-define-prefix" CACHE STRING "")
    set(ENV{PKG_CONFIG_SYSROOT_DIR} "${KHDAYS_SYSROOT}")
    set(ENV{PKG_CONFIG_LIBDIR}
        "${KHDAYS_SYSROOT}/usr/lib/aarch64-linux-gnu/pkgconfig;${KHDAYS_SYSROOT}/usr/lib/pkgconfig;${KHDAYS_SYSROOT}/usr/share/pkgconfig")
endif()

set(CMAKE_FIND_ROOT_PATH "${KHDAYS_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# NOTE: do not set CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY here: SDL3's link-flag probes
# (-Wl,--version-script) only answer correctly when try_compile really links.
