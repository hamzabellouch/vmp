cmake_minimum_required(VERSION 3.20)
project(VMPCLI VERSION 0.1.2 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_definitions(VMP_HEADLESS_CLI)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(NOT TARGET vmp_core)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../core ${CMAKE_CURRENT_BINARY_DIR}/core)
endif()

add_executable(vmp_cli
    src/main_cli.cpp
)
set_target_properties(vmp_cli PROPERTIES OUTPUT_NAME "vmp-cli")

if(NOT WIN32)
    add_custom_target(vmp_cli_symlink ALL
        COMMAND ${CMAKE_COMMAND} -E create_symlink $<TARGET_FILE_NAME:vmp_cli> ${CMAKE_CURRENT_BINARY_DIR}/vmp_cli
        DEPENDS vmp_cli
    )
endif()

target_link_libraries(vmp_cli
    PRIVATE
    vmp_core
)

if(WIN32)
    target_link_libraries(vmp_cli PRIVATE wininet shell32)
endif()

if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    if(NOT MSVC)
        target_compile_options(vmp_cli PRIVATE -mavx2 -mfma)
    else()
        target_compile_options(vmp_cli PRIVATE /arch:AVX2)
    endif()
endif()

if(MSVC)
    target_compile_options(vmp_cli PRIVATE /O2 /fp:fast)
else()
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        set(VMP_CLI_LTO_FLAG "-flto=auto")
    else()
        set(VMP_CLI_LTO_FLAG "-flto")
    endif()
    target_compile_options(vmp_cli PRIVATE
        -O3
        ${VMP_CLI_LTO_FLAG}
        -ffast-math
        -fomit-frame-pointer
        -pthread
    )
    target_link_options(vmp_cli PRIVATE ${VMP_CLI_LTO_FLAG} -pthread)
endif()

install(TARGETS vmp_cli DESTINATION bin)
