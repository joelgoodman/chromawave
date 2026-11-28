# Third-party code for the WP-4 spike (ADR 003, ADR 004). Every dependency is fetched by
# FetchContent at configure time and pinned by commit SHA, because tags can move. Nothing
# is vendored into the repo. Licences were read from each project's own LICENSE file on
# 2026-11-27. See THIRD_PARTY_NOTICES and the ADRs.
#
# The VST3 SDK and AudioUnitSDK are only downloaded, never add_subdirectory()'d:
# clap-wrapper compiles the parts it needs from VST3_SDK_ROOT / AUDIOUNIT_SDK_ROOT. The
# versions are the ones clap-wrapper v0.18.0 pins in its cmake/base_sdks.cmake, so this is
# the combination upstream tests.
include(FetchContent)
set(FETCHCONTENT_QUIET ON)

# CLAP SDK 1.2.10 (MIT)
FetchContent_Declare(clap
    GIT_REPOSITORY https://github.com/free-audio/clap.git
    GIT_TAG        195b42a004144fab0b3cf95e9c067187d15365b7)

# clap-wrapper v0.18.0 (MIT)
FetchContent_Declare(clap-wrapper
    GIT_REPOSITORY https://github.com/free-audio/clap-wrapper.git
    GIT_TAG        c3a2531a5e66572b4246fc64271e2103d0de37bb)

# VST3 SDK v3.8.0_build_66 (MIT). Only the submodules clap-wrapper and the validator use.
FetchContent_Declare(vst3sdk
    GIT_REPOSITORY https://github.com/steinbergmedia/vst3sdk.git
    GIT_TAG        9fad9770f2ae8542ab1a548a68c1ad1ac690abe0
    GIT_SUBMODULES base public.sdk pluginterfaces cmake
    SOURCE_SUBDIR  do-not-add)

# AudioUnitSDK 1.1.0 (Apache-2.0). Tag object dca901d, commit 53a9a20.
FetchContent_Declare(audiounitsdk
    GIT_REPOSITORY https://github.com/apple/AudioUnitSDK.git
    GIT_TAG        53a9a2008aae7fb1b0a9f093dd523b9b12f6c0d9
    SOURCE_SUBDIR  do-not-add)

# choc (ISC), header-only. VERSION.txt says 1.0.1 at this commit (master on 2026-11-27).
FetchContent_Declare(choc
    GIT_REPOSITORY https://github.com/Tracktion/choc.git
    GIT_TAG        8af031c2ba4f5723f4b0a5ca14e0b4984af15b0e
    SOURCE_SUBDIR  do-not-add)

FetchContent_MakeAvailable(clap vst3sdk audiounitsdk choc)

set(VST3_SDK_ROOT "${vst3sdk_SOURCE_DIR}" CACHE PATH "VST3 SDK (fetched)" FORCE)
set(AUDIOUNIT_SDK_ROOT "${audiounitsdk_SOURCE_DIR}" CACHE PATH "AudioUnitSDK (fetched)" FORCE)
set(CHOC_ROOT "${choc_SOURCE_DIR}")

# ADR 003 decision 2: no ASIO in any standalone (it brings GPL-3 or Steinberg terms).
# RtAudio is not used on macOS at all (clap-wrapper uses CoreAudio/CoreMIDI there); the
# switch is set so that a Windows build cannot pick ASIO up either.
set(RTAUDIO_API_ASIO OFF CACHE BOOL "No ASIO (ADR 003)" FORCE)
set(CLAP_WRAPPER_STANDALONE_RTAUDIO OFF CACHE BOOL "Native audio/MIDI backends" FORCE)
set(CLAP_WRAPPER_DOWNLOAD_DEPENDENCIES OFF CACHE BOOL "Roots are given explicitly" FORCE)

FetchContent_MakeAvailable(clap-wrapper)
