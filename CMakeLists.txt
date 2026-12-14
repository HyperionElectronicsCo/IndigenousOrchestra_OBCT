cmake_minimum_required(VERSION 3.20)
project(OBCT VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(OBCT_BUILD_PLUGIN "Build the VST3 module (needs VST3_SDK_ROOT)" ON)
option(OBCT_BUILD_TOOLS "Build host-side tests + offline renderer (no SDK needed)" OFF)
option(OBCT_FORCE_GNU_LINUX_MACRO "Android only: define __gnu_linux__ so the SDK's Linux branch is taken" ON)
set(VST3_SDK_ROOT "" CACHE PATH "Path to a checkout of https://github.com/steinbergmedia/vst3sdk (with submodules)")
# File/bundle name. The *display* name hosts show ("Indigenous Orchestra's - OBCT") comes from
# src/obct_branding.h; the on-disk name is kept shell/CMake-safe (no spaces or apostrophes).
# You can force the literal name with -DOBCT_BUNDLE_NAME="Indigenous Orchestra's - OBCT" (untested).
set(OBCT_BUNDLE_NAME "IndigenousOrchestra_OBCT" CACHE STRING "Bundle / binary base name, e.g. ExampleSynth -> ExampleSynth.vst3")

# ---- bundle architecture folder ---------------------------------------------------------
# VST3 "Linux-style" bundle:  <Name>.vst3/Contents/<arch>-<os>/<Name>.so
if(DEFINED OBCT_ARCH_DIR)
  # explicit override
elseif(ANDROID)
  if(ANDROID_ABI STREQUAL "arm64-v8a")
    set(OBCT_ARCH_DIR "aarch64-android")
  else()
    message(FATAL_ERROR "Obct targets ARM64 only: use -DANDROID_ABI=arm64-v8a (got '${ANDROID_ABI}')")
  endif()
else()
  set(OBCT_ARCH_DIR "${CMAKE_SYSTEM_PROCESSOR}-linux")  # desktop smoke-test builds
endif()

# ---- the plug-in ------------------------------------------------------------------------
if(OBCT_BUILD_PLUGIN)
  if(NOT EXISTS "${VST3_SDK_ROOT}/pluginterfaces/base/funknown.h")
    message(FATAL_ERROR
      "VST3_SDK_ROOT is not set or does not point at a vst3sdk checkout.\n"
      "  git clone --recursive https://github.com/steinbergmedia/vst3sdk.git\n"
      "  cmake ... -DVST3_SDK_ROOT=/path/to/vst3sdk")
  endif()

  # Compile the SDK's helper sources directly into the module. (We avoid the SDK's own CMake
  # because its platform detection does not know about Android.)
  set(_SDK_SRC
    base/source/baseiids.cpp base/source/fbuffer.cpp base/source/fdebug.cpp base/source/fobject.cpp base/source/timer.cpp
    base/source/fstreamer.cpp base/source/fstring.cpp base/source/updatehandler.cpp
    base/thread/source/fcondition.cpp base/thread/source/flock.cpp
    pluginterfaces/base/conststringtable.cpp pluginterfaces/base/funknown.cpp
    pluginterfaces/base/ustring.cpp pluginterfaces/base/coreiids.cpp
    public.sdk/source/common/commoniids.cpp public.sdk/source/common/pluginview.cpp
    public.sdk/source/main/pluginfactory.cpp
    public.sdk/source/vst/vstaudioeffect.cpp public.sdk/source/vst/vstbus.cpp
    public.sdk/source/vst/vstcomponent.cpp public.sdk/source/vst/vstcomponentbase.cpp
    public.sdk/source/vst/vsteditcontroller.cpp public.sdk/source/vst/vstinitiids.cpp
    public.sdk/source/vst/vstparameters.cpp)
  set(_SDK_FILES "")
  foreach(f IN LISTS _SDK_SRC)
    if(EXISTS "${VST3_SDK_ROOT}/${f}")
      list(APPEND _SDK_FILES "${VST3_SDK_ROOT}/${f}")
    else()
      message(WARNING "SDK source not found (layout differs in this SDK version?): ${f}")
    endif()
  endforeach()

  add_library(Obct MODULE src/obct_vst3.cpp ${_SDK_FILES})
  set_target_properties(Obct PROPERTIES PREFIX "" SUFFIX ".so" OUTPUT_NAME "${OBCT_BUNDLE_NAME}")
  target_include_directories(Obct PRIVATE src "${VST3_SDK_ROOT}")
  target_compile_definitions(Obct PRIVATE
    $<$<CONFIG:Debug>:DEVELOPMENT=1>
    $<$<NOT:$<CONFIG:Debug>>:RELEASE=1>)
  target_compile_options(Obct PRIVATE -ffunction-sections -fdata-sections)
  if(ANDROID AND OBCT_FORCE_GNU_LINUX_MACRO)
    target_compile_options(Obct PRIVATE -include "${CMAKE_CURRENT_SOURCE_DIR}/src/android_compat.h")
  endif()
  target_link_options(Obct PRIVATE -Wl,--gc-sections -Wl,--exclude-libs,ALL)
  if(ANDROID)
    # 16 KB page-size compatible ELF (required for Android 15+ devices that use 16 KB pages)
    target_link_options(Obct PRIVATE -Wl,-z,max-page-size=16384)
  endif()

  set(OBCT_BUNDLE_DIR "${CMAKE_BINARY_DIR}/${OBCT_BUNDLE_NAME}.vst3")
  set(OBCT_BUNDLE_SO "${OBCT_BUNDLE_DIR}/Contents/${OBCT_ARCH_DIR}/${OBCT_BUNDLE_NAME}.so")
  add_custom_command(TARGET Obct POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${OBCT_BUNDLE_DIR}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${OBCT_BUNDLE_DIR}/Contents/${OBCT_ARCH_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:Obct>" "${OBCT_BUNDLE_SO}"
    COMMENT "Assembling ${OBCT_BUNDLE_NAME}.vst3 -> Contents/${OBCT_ARCH_DIR}/")
  if(CMAKE_STRIP AND NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_custom_command(TARGET Obct POST_BUILD
      COMMAND ${CMAKE_STRIP} --strip-unneeded "${OBCT_BUNDLE_SO}")
  endif()
endif()

# ---- host-side tools (tests + offline renderer) -----------------------------------------
if(OBCT_BUILD_TOOLS AND NOT ANDROID)
  add_executable(obct_test tests/test_core.cpp)
  target_include_directories(obct_test PRIVATE src)
  add_executable(obct_render tools/render_demo.cpp)
  target_include_directories(obct_render PRIVATE src)
  add_executable(obct_panel tools/render_panel.cpp)
  target_include_directories(obct_panel PRIVATE src)
  enable_testing()
  add_test(NAME obct_core COMMAND obct_test)
endif()


option(OBCT_BUILD_CLAP "Build the CLAP module (no Steinberg SDK required)" OFF)
if(OBCT_BUILD_CLAP)
  include(FetchContent)
  FetchContent_Declare(clap
    GIT_REPOSITORY https://github.com/free-audio/clap.git
    GIT_TAG 1.2.7
    GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(clap)
  add_library(ObctClap MODULE src/obct_clap.cpp)
  target_include_directories(ObctClap PRIVATE src \${clap_SOURCE_DIR}/include)
  target_compile_features(ObctClap PRIVATE cxx_std_17)
  target_compile_options(ObctClap PRIVATE -Wall -Wextra -Wpedantic -ffunction-sections -fdata-sections)
  set_target_properties(ObctClap PROPERTIES PREFIX "" SUFFIX ".clap"
    OUTPUT_NAME "\${OBCT_BUNDLE_NAME}" CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
  target_link_options(ObctClap PRIVATE -Wl,--gc-sections)
  if(ANDROID)
    target_link_options(ObctClap PRIVATE -Wl,-z,max-page-size=16384)
  endif()
endif()
