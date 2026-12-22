cmake_minimum_required(VERSION 3.22)
project(CD_DAW VERSION 1.0.1)
set(CD_DAW_BUILD "dev" CACHE STRING "The build number (CI's run number), shown in the app")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(APPLE AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "" FORCE)   # Tracktion Engine needs macOS 12
endif()
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# Tracktion Engine (GPLv3) and the JUCE commit it is pinned to.
# -DJUCE_LOCAL_DIR=... / -DTE_LOCAL_DIR=... build against local checkouts instead.
set(TE_COMMIT   a0d03c5d7f2c6c24c7c25f6e8ead39e7cccf2d99)
set(JUCE_COMMIT 7ff644f65d7daa1428c34b9738ebb5c449dc9172)
include(FetchContent)
if(JUCE_LOCAL_DIR)
    add_subdirectory(${JUCE_LOCAL_DIR} JUCE)
else()
    FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG ${JUCE_COMMIT} GIT_SHALLOW FALSE)
    FetchContent_MakeAvailable(JUCE)
endif()
if(TE_LOCAL_DIR)
    set(TE_DIR ${TE_LOCAL_DIR})
else()
    FetchContent_Declare(tracktion GIT_REPOSITORY https://github.com/Tracktion/tracktion_engine.git GIT_TAG ${TE_COMMIT}
                         GIT_SUBMODULES "" SOURCE_SUBDIR do-not-configure)
    FetchContent_MakeAvailable(tracktion)
    set(TE_DIR ${tracktion_SOURCE_DIR})
endif()
# The engine's renderer waits half a second of real time before every render ("to give plugins time to warm up").
# Crucible's effects are ready when they're set up, and a MIX makes hundreds of renders: the wait is kept only for
# real-time renders.
set(_nrc_file ${TE_DIR}/modules/tracktion_engine/playback/graph/tracktion_NodeRenderContext.cpp)
file(READ ${_nrc_file} _nrc)
string(FIND "${_nrc}" "if (r.realTimeRender) juce::Thread::sleep ((int) (blockLength" _nrc_done)
if(_nrc_done EQUAL -1)
    string(REPLACE "juce::Thread::sleep ((int) (blockLength.inSeconds() * 1000));"
                   "if (r.realTimeRender) juce::Thread::sleep ((int) (blockLength.inSeconds() * 1000));" _nrc_new "${_nrc}")
    if(_nrc_new STREQUAL _nrc)
        message(FATAL_ERROR "The engine's render wait wasn't found: check tracktion_NodeRenderContext.cpp")
    endif()
    file(WRITE ${_nrc_file} "${_nrc_new}")
endif()
add_subdirectory(${TE_DIR}/modules tracktion)

set(DAW_DEFS
    JUCE_PLUGINHOST_AU=1
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_LADSPA=0
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_STRICT_REFCOUNTEDPOINTER=1
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    TRACKTION_ENABLE_TIMESTRETCH_SOUNDTOUCH=1
    "CD_DAW_VERSION=\"${PROJECT_VERSION}\""
    "CD_DAW_BUILD=\"${CD_DAW_BUILD}\"")
set(DAW_LIBS
    tracktion::tracktion_core tracktion::tracktion_engine tracktion::tracktion_graph
    juce::juce_audio_devices juce::juce_audio_processors juce::juce_audio_utils
    juce::juce_recommended_config_flags)
if(WIN32)   # Windows' own decoders read MP3 and AAC (.m4a), like the Mac's do: references and suggestion previews
    list(APPEND DAW_DEFS JUCE_USE_WINDOWS_MEDIA_FORMAT=1)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND DAW_LIBS atomic)
    find_path(ALSA_HEADER alsa/asoundlib.h)
    if(NOT ALSA_HEADER)   # a build box with no ALSA headers: no audio devices (the checks render offline)
        list(APPEND DAW_DEFS JUCE_ALSA=0 JUCE_JACK=0)
    endif()
endif()

# pictures the app draws (the CRUCIBLE logo)
juce_add_binary_data(CrucibleAssets HEADER_NAME CrucibleAssets.h NAMESPACE CrucibleAssets SOURCES app/assets/crucible-logo.png app/assets/crucible-c.png app/assets/crucible-word.png)
set_target_properties(CrucibleAssets PROPERTIES POSITION_INDEPENDENT_CODE ON)
list(APPEND DAW_LIBS CrucibleAssets)

# each build its own bundle version (0.1.0.19), so the installer and the Finder can tell builds apart
if(CD_DAW_BUILD MATCHES "^[0-9]+$")
    set(CD_DAW_BUILD_VERSION "${PROJECT_VERSION}.${CD_DAW_BUILD}")
else()
    set(CD_DAW_BUILD_VERSION "${PROJECT_VERSION}")
endif()

# the app
juce_add_gui_app(Crucible
    PRODUCT_NAME "CDMC Crucible"
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/app/assets/crucible-icon.png"
    COMPANY_NAME "Castle Danger Music Company"
    BUNDLE_ID com.castledanger.crucible
    DOCUMENT_EXTENSIONS crucible cdsession
    VERSION ${PROJECT_VERSION}
    BUILD_VERSION ${CD_DAW_BUILD_VERSION}
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "Recording"
    NEEDS_CURL FALSE NEEDS_WEB_BROWSER FALSE
    PLUGINHOST_AU TRUE)
target_sources(Crucible PRIVATE app/Main.cpp)
target_include_directories(Crucible PRIVATE app)
target_compile_definitions(Crucible PRIVATE ${DAW_DEFS})
target_link_libraries(Crucible PRIVATE ${DAW_LIBS})
if(WIN32)   # Apple's AAC song previews (and .m4a references) through Windows' Media Foundation
    target_sources(Crucible PRIVATE app/MediaFoundationDecode.cpp)
    target_link_libraries(Crucible PRIVATE mfplat mfreadwrite mfuuid ole32)
endif()
if(APPLE)
    target_compile_options(Crucible PRIVATE -fno-aligned-allocation)
endif()

# credits and licences for Tracktion Engine, JUCE and the code they bundle, from the exact checkouts built:
# inside the app on the Mac (Contents/Resources), next to the .exe on Windows. About Crucible opens it.
include(installer/notices/notices.cmake)
if(JUCE_LOCAL_DIR)
    set(_juce_dir ${JUCE_LOCAL_DIR})
else()
    set(_juce_dir ${juce_SOURCE_DIR})
endif()
set(CD_NOTICES ${CMAKE_CURRENT_BINARY_DIR}/THIRD-PARTY-NOTICES.txt)
cd_write_notices(${CD_NOTICES} ${_juce_dir} ${TE_DIR})
if(APPLE)
    target_sources(Crucible PRIVATE ${CD_NOTICES})
    set_source_files_properties(${CD_NOTICES} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
else()
    add_custom_command(TARGET Crucible POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CD_NOTICES} $<TARGET_FILE_DIR:Crucible>/THIRD-PARTY-NOTICES.txt)
endif()

# headless checks: sessions, alignment, render, save/open, and a picture of the window
juce_add_console_app(DawTests PRODUCT_NAME "DawTests")
target_sources(DawTests PRIVATE tests/DawTests.cpp)
target_include_directories(DawTests PRIVATE app)
target_compile_definitions(DawTests PRIVATE ${DAW_DEFS})
target_link_libraries(DawTests PRIVATE ${DAW_LIBS})
if(WIN32)
    # the checks are one long main(); with every part's locals in one frame it outgrew Windows' 1 MB stack
    # (run 89: exception 0xC00000FD, a stack overflow, between two parts of "basics")
    target_link_options(DawTests PRIVATE /STACK:16777216)
    target_sources(DawTests PRIVATE app/MediaFoundationDecode.cpp)
    target_link_libraries(DawTests PRIVATE mfplat mfreadwrite mfuuid ole32)
endif()
if(APPLE)
    target_compile_options(DawTests PRIVATE -fno-aligned-allocation)
endif()
