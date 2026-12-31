cmake_minimum_required(VERSION 3.20)
project(VMPCore VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC OR DEFINED VCPKG_TARGET_TRIPLET)
    find_package(FFMPEG REQUIRED)
    find_package(SDL2 CONFIG REQUIRED)
    set(CORE_MEDIA_INCLUDES ${FFMPEG_INCLUDE_DIRS})
    set(CORE_MEDIA_LIB_DIRS ${FFMPEG_LIBRARY_DIRS})
    set(CORE_MEDIA_LIBS ${FFMPEG_LIBRARIES})
    if(TARGET SDL2::SDL2-static)
        list(APPEND CORE_MEDIA_LIBS SDL2::SDL2-static)
    else()
        list(APPEND CORE_MEDIA_LIBS SDL2::SDL2)
    endif()
else()
    find_package(PkgConfig REQUIRED)

    pkg_check_modules(AVCODEC REQUIRED libavcodec)
    pkg_check_modules(AVFORMAT REQUIRED libavformat)
    pkg_check_modules(SWSCALE REQUIRED libswscale)
    pkg_check_modules(SWRESAMPLE REQUIRED libswresample)
    pkg_check_modules(AVUTIL REQUIRED libavutil)
    pkg_check_modules(SDL2 REQUIRED sdl2)
    pkg_check_modules(LIBVA libva)

    set(CORE_MEDIA_INCLUDES
        ${AVCODEC_INCLUDE_DIRS}
        ${AVFORMAT_INCLUDE_DIRS}
        ${SWSCALE_INCLUDE_DIRS}
        ${SWRESAMPLE_INCLUDE_DIRS}
        ${AVUTIL_INCLUDE_DIRS}
        ${SDL2_INCLUDE_DIRS}
    )
    set(CORE_MEDIA_LIB_DIRS
        ${AVCODEC_LIBRARY_DIRS}
        ${AVFORMAT_LIBRARY_DIRS}
        ${SWSCALE_LIBRARY_DIRS}
        ${SWRESAMPLE_LIBRARY_DIRS}
        ${AVUTIL_LIBRARY_DIRS}
        ${SDL2_LIBRARY_DIRS}
    )
    set(CORE_MEDIA_LIBS
        ${AVCODEC_LIBRARIES}
        ${AVFORMAT_LIBRARIES}
        ${SWSCALE_LIBRARIES}
        ${SWRESAMPLE_LIBRARIES}
        ${AVUTIL_LIBRARIES}
        ${SDL2_LIBRARIES}
    )
endif()

set(CORE_SOURCES
    src/hw_decoder.cpp
    src/audio_engine.cpp
    src/telemetry.cpp
    src/subtitles.cpp
    src/resume_manager.cpp
    src/thumbnail_generator.cpp
    src/config_manager.cpp
    src/video_player.cpp
    src/sonic.c
)

add_library(vmp_core STATIC
    ${CORE_SOURCES}
)
set_target_properties(vmp_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

# SIMD & CPU optimizations conditionally enabled for x86_64
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    if(NOT MSVC)
        target_compile_options(vmp_core PRIVATE -mavx2 -mfma)
    else()
        target_compile_options(vmp_core PRIVATE /arch:AVX2)
    endif()
endif()

if(MSVC)
    target_compile_options(vmp_core PRIVATE /O2 /fp:fast)
else()
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        set(VMP_CORE_LTO_FLAG "-flto=auto")
    else()
        set(VMP_CORE_LTO_FLAG "-flto")
    endif()
    target_compile_options(vmp_core PRIVATE
        -O3
        ${VMP_CORE_LTO_FLAG}
        -ffast-math
        -fomit-frame-pointer
        -pthread
    )
endif()

target_include_directories(vmp_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
        ${CORE_MEDIA_INCLUDES}
)

target_link_directories(vmp_core
    PUBLIC
        ${CORE_MEDIA_LIB_DIRS}
)

target_link_libraries(vmp_core
    PUBLIC
        ${CORE_MEDIA_LIBS}
)

if(WIN32)
    if(MINGW)
        target_link_libraries(vmp_core PUBLIC pthread)
    elseif(MSVC)
        target_link_libraries(vmp_core PUBLIC
            bcrypt
            secur32
            ws2_32
            crypt32
            strmiids
            mfplat
            mfuuid
            wmcodecdspuuid
            ole32
            oleaut32
            winmm
            imm32
            version
            setupapi
            shlwapi
            vfw32
            user32
            gdi32
            advapi32
        )
    endif()
elseif(APPLE)
    find_library(VIDEOTOOLBOX_FRAMEWORK VideoToolbox REQUIRED)
    find_library(COREMEDIA_FRAMEWORK CoreMedia REQUIRED)
    find_library(COREVIDEO_FRAMEWORK CoreVideo REQUIRED)
    target_link_libraries(vmp_core PUBLIC pthread ${VIDEOTOOLBOX_FRAMEWORK} ${COREMEDIA_FRAMEWORK} ${COREVIDEO_FRAMEWORK})
else()
    target_link_libraries(vmp_core PUBLIC pthread dl)
endif()
