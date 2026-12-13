// Force-included (-include) into every translation unit of the plugin module by CMake.
//
// The VST3 SDK's platform detection (pluginterfaces/base/fplatform.h) keys its Linux branch off
// __gnu_linux__, which glibc-targeting GCC defines but Android's clang does not (Android defines
// __linux__ and __ANDROID__). Android is a Linux kernel with a POSIX-ish bionic libc, which is
// all the SDK needs, so we let it take the Linux branch.
//
// If your SDK version already recognises Android, configure with
//   -DOBCT_FORCE_GNU_LINUX_MACRO=OFF
// to drop this shim.
#pragma once
#if defined(__ANDROID__) && !defined(__gnu_linux__)
#define __gnu_linux__ 1
#endif
