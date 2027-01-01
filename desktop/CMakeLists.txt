cmake_minimum_required(VERSION 3.20)
project(VMPDesktop VERSION 0.1.2 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT WIN32)
    add_definitions(-DGL_GLEXT_PROTOTYPES)
endif()

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(NOT TARGET vmp_core)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../core ${CMAKE_CURRENT_BINARY_DIR}/core)
endif()

if(MSVC OR DEFINED VCPKG_TARGET_TRIPLET)
    find_package(glfw3 CONFIG REQUIRED)
    find_package(Freetype REQUIRED)
    find_package(SDL2 CONFIG REQUIRED)
    find_path(FRIBIDI_INCLUDE_DIRS NAMES fribidi/fribidi.h REQUIRED)
    find_library(FRIBIDI_LIBRARIES NAMES fribidi REQUIRED)

    set(GL_LIBRARIES opengl32)
    set(GL_INCLUDE_DIRS "")
    set(GL_LIBRARY_DIRS "")
    set(EXTRA_WIN_LIBS comdlg32 shell32 ole32 dwmapi wininet gdiplus shlwapi)
    if(TARGET SDL2::SDL2main)
        list(APPEND EXTRA_WIN_LIBS SDL2::SDL2main)
    endif()

    set(DESKTOP_DEP_INCLUDES
        ${FRIBIDI_INCLUDE_DIRS}
    )
    set(DESKTOP_DEP_LIB_DIRS "")
    set(DESKTOP_DEP_LIBS
        glfw
        ${GL_LIBRARIES}
        Freetype::Freetype
        ${FRIBIDI_LIBRARIES}
        ${EXTRA_WIN_LIBS}
    )
    add_compile_definitions(FRIBIDI_LIB_STATIC FRIBIDI_STATIC)
else()
    find_package(PkgConfig REQUIRED)

    pkg_check_modules(GLFW REQUIRED glfw3)
    if(WIN32)
        set(GL_LIBRARIES opengl32)
        set(GL_INCLUDE_DIRS "")
        set(GL_LIBRARY_DIRS "")
        set(EXTRA_WIN_LIBS comdlg32 shell32 ole32 dwmapi wininet gdiplus shlwapi)
    elseif(APPLE)
        find_library(OPENGL_FRAMEWORK OpenGL REQUIRED)
        find_library(COCOA_FRAMEWORK Cocoa REQUIRED)
        find_library(IOKIT_FRAMEWORK IOKit REQUIRED)
        find_library(COREVIDEO_FRAMEWORK CoreVideo REQUIRED)
        set(GL_LIBRARIES ${OPENGL_FRAMEWORK})
        set(GL_INCLUDE_DIRS "")
        set(GL_LIBRARY_DIRS "")
        set(EXTRA_WIN_LIBS ${COCOA_FRAMEWORK} ${IOKIT_FRAMEWORK} ${COREVIDEO_FRAMEWORK})
    else()
        pkg_check_modules(GL REQUIRED gl)
        set(EXTRA_WIN_LIBS "")
    endif()
    pkg_check_modules(FREETYPE REQUIRED freetype2)
    pkg_check_modules(FRIBIDI REQUIRED fribidi)

    if(NOT WIN32 AND NOT APPLE)
        pkg_check_modules(DBUS dbus-1)
    endif()

    set(DESKTOP_DEP_INCLUDES
        ${GLFW_INCLUDE_DIRS}
        ${GL_INCLUDE_DIRS}
        ${FREETYPE_INCLUDE_DIRS}
        ${FRIBIDI_INCLUDE_DIRS}
        ${DBUS_INCLUDE_DIRS}
    )
    set(DESKTOP_DEP_LIB_DIRS
        ${GLFW_LIBRARY_DIRS}
        ${GL_LIBRARY_DIRS}
        ${FREETYPE_LIBRARY_DIRS}
        ${FRIBIDI_LIBRARY_DIRS}
        ${DBUS_LIBRARY_DIRS}
    )
    set(DESKTOP_DEP_LIBS
        ${GLFW_LIBRARIES}
        ${GL_LIBRARIES}
        ${FREETYPE_LIBRARIES}
        ${FRIBIDI_LIBRARIES}
        ${DBUS_LIBRARIES}
        ${EXTRA_WIN_LIBS}
    )
endif()

set(DESKTOP_SOURCES
    src/main_desktop.cpp
    src/shader_renderer.cpp
    src/mpris_manager.cpp
    src/updater.cpp
)

if(WIN32)
    list(APPEND DESKTOP_SOURCES src/vmp.rc)
endif()

if(DBUS_FOUND)
    add_compile_definitions(VMP_HAS_DBUS)
endif()

add_executable(vmp_engine
    ${DESKTOP_SOURCES}
)

if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    if(NOT MSVC)
        target_compile_options(vmp_engine PRIVATE -mavx2 -mfma)
    else()
        target_compile_options(vmp_engine PRIVATE /arch:AVX2)
    endif()
endif()

if(MSVC)
    target_compile_options(vmp_engine PRIVATE /O2 /fp:fast)
else()
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        set(VMP_LTO_FLAG "-flto=auto")
    else()
        set(VMP_LTO_FLAG "-flto")
    endif()
    target_compile_options(vmp_engine PRIVATE
        -O3
        ${VMP_LTO_FLAG}
        -ffast-math
        -fomit-frame-pointer
        -pthread
    )
    target_link_options(vmp_engine PRIVATE ${VMP_LTO_FLAG} -pthread)
endif()

target_include_directories(vmp_engine PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${DESKTOP_DEP_INCLUDES}
)

target_link_directories(vmp_engine PRIVATE
    ${DESKTOP_DEP_LIB_DIRS}
)

target_link_libraries(vmp_engine
    PRIVATE
    vmp_core
    ${DESKTOP_DEP_LIBS}
)

set_target_properties(vmp_engine PROPERTIES OUTPUT_NAME "VMP")
if(WIN32)
    set_target_properties(vmp_engine PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

if(NOT WIN32 AND NOT APPLE)
    add_custom_target(vmp_desktop ALL
        COMMAND ${CMAKE_COMMAND} -E create_symlink $<TARGET_FILE_NAME:vmp_engine> ${CMAKE_CURRENT_BINARY_DIR}/vmp
        COMMAND ${CMAKE_COMMAND} -E create_symlink $<TARGET_FILE_NAME:vmp_engine> ${CMAKE_CURRENT_BINARY_DIR}/vmp_engine
        COMMAND ${CMAKE_COMMAND} -E create_symlink $<TARGET_FILE_NAME:vmp_engine> ${CMAKE_CURRENT_BINARY_DIR}/vmp_desktop
        DEPENDS vmp_engine
    )
endif()

if(NOT WIN32)
    # Target 2: Shared Library (libvmp.so / libvmp.dylib)
    add_library(vmp SHARED
        src/shader_renderer.cpp
    )
    target_include_directories(vmp PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${DESKTOP_DEP_INCLUDES}
    )
    target_link_directories(vmp PRIVATE
        ${DESKTOP_DEP_LIB_DIRS}
    )
    target_link_libraries(vmp
        PRIVATE
        vmp_core
        ${DESKTOP_DEP_LIBS}
    )
    if(NOT MSVC)
        target_compile_options(vmp PRIVATE -O3 ${VMP_LTO_FLAG} -ffast-math -fomit-frame-pointer -pthread)
        target_link_options(vmp PRIVATE ${VMP_LTO_FLAG} -pthread)
    endif()
    set_target_properties(vmp PROPERTIES VERSION ${PROJECT_VERSION} SOVERSION 2)
    install(TARGETS vmp DESTINATION lib)
endif()

install(TARGETS vmp_engine DESTINATION bin)
