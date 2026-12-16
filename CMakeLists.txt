cmake_minimum_required(VERSION 3.20)

# CMake initializes Apple deployment defaults during the first project() call.
# Explicit settings and toolchains retain ownership of their target platform.
if (CMAKE_HOST_APPLE AND (NOT CMAKE_SYSTEM_NAME OR CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        AND NOT CMAKE_TOOLCHAIN_FILE AND "$ENV{CMAKE_TOOLCHAIN_FILE}" STREQUAL ""
        AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET AND "$ENV{MACOSX_DEPLOYMENT_TARGET}" STREQUAL "")
    set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS deployment target")
endif ()

project(lib_lottie VERSION 0.1.0 LANGUAGES NONE)

include("${CMAKE_CURRENT_SOURCE_DIR}/HuxerUIProject.cmake")

file(GLOB_RECURSE LIBRARY_SOURCE_FILES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cc"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cxx"
)
if (EMSCRIPTEN)
    list(APPEND LIBRARY_SOURCE_FILES
            "${CMAKE_CURRENT_SOURCE_DIR}/platform/web/work_queue.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/platform/web/frame_presenter.cpp"
    )
elseif (ANDROID)
    list(APPEND LIBRARY_SOURCE_FILES "${CMAKE_CURRENT_SOURCE_DIR}/platform/android/src/main/cpp/frame_presenter.cpp")
elseif (WIN32)
    list(APPEND LIBRARY_SOURCE_FILES
            "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows/frame_presenter.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows/gpu_renderer.cpp"
    )
elseif (NOT APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "Lib-Lottie has no frame presenter for ${CMAKE_SYSTEM_NAME}")
endif ()

huxerui_add_library(huxerui_lottie
        SOURCES
            ${LIBRARY_SOURCE_FILES}
        PUBLIC_INCLUDES
            "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
            "$<INSTALL_INTERFACE:include>"
)

add_library(HuxerUI::Lottie ALIAS huxerui_lottie)

huxerui_add_resources(huxerui_lottie
        ROOT resources
        NAMESPACE huxerui_lottie
)

if (HUXERUI_LIBRARY_GRAPH_ONLY)
    return()
endif ()

add_subdirectory(cmake/thorvg "${CMAKE_BINARY_DIR}/lottie-thorvg")
target_include_directories(huxerui_lottie PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(huxerui_lottie PRIVATE lottie_thorvg)
if (WIN32)
    target_include_directories(huxerui_lottie PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows")
    target_compile_definitions(huxerui_lottie PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(huxerui_lottie PRIVATE d3d11 opengl32 gdi32 user32)
endif ()
if (APPLE)
    target_link_libraries(huxerui_lottie PRIVATE "-framework CoreVideo")
endif ()
if (ANDROID)
    target_link_libraries(huxerui_lottie PRIVATE jnigraphics)
endif ()
if (NOT EMSCRIPTEN)
    find_package(Threads REQUIRED)
    target_link_libraries(huxerui_lottie PRIVATE Threads::Threads)
endif ()

option(LOTTIE_BUILD_TESTS "Build Lib-Lottie tests" OFF)
if (LOTTIE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif ()
