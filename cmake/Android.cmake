set(CUBATARIUM_DESKTOP_ONLY
    src/main.cpp
    src/App/Utils.cpp
src/App/CreateWorldCli.cpp
    src/App/Platform/WindowManager.cpp
    src/App/Platform/InputManager.cpp
    src/App/Platform/CursorCapture.cpp
    src/App/Platform/DesktopPlatformPaths.cpp
    src/Core/Platform/GameDataRoot.cpp
    src/App/Platform/DesktopPlatformWindow.cpp
)
set(CUBATARIUM_ANDROID_SOURCES
    platforms/android/native/android_main.cpp
    platforms/android/native/egl_context.cpp
    platforms/android/native/android_jni.cpp
    platforms/android/native/android_soft_keyboard.cpp
    src/App/Platform/AppRunner.cpp
    src/App/Platform/AndroidPlatformPaths.cpp
    src/App/Platform/AndroidPlatformWindow.cpp
    src/App/Platform/TouchInputBridge.cpp
    src/Gui/Widgets/GuiTouchControls.cpp
    src/Core/Platform/IUPlatformPaths.cpp
)
set(CUBATARIUM_COMMON_SOURCES ${SOURCES})
foreach(_desktop_only ${CUBATARIUM_DESKTOP_ONLY})
    list(REMOVE_ITEM CUBATARIUM_COMMON_SOURCES ${_desktop_only})
endforeach()

include(FetchContent)
FetchContent_Declare(
    glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG 1.0.1
)
FetchContent_Declare(
    json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
)
FetchContent_Declare(
    freetype
    GIT_REPOSITORY https://github.com/freetype/freetype.git
    GIT_TAG VER-2-13-2
)
FetchContent_Declare(
    glog
    GIT_REPOSITORY https://github.com/google/glog.git
    GIT_TAG v0.6.0
)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
set(WITH_GFLAGS OFF CACHE BOOL "" FORCE)
set(WITH_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(glm json freetype glog)

find_library(android-lib android)
find_library(log-lib log)
find_library(egl-lib EGL)
find_library(glesv3-lib GLESv3)

include(cmake/StaticLibs.cmake)

add_library(cubatarium SHARED
    ${CUBATARIUM_COMMON_SOURCES}
    ${CUBATARIUM_ANDROID_SOURCES}
)
add_dependencies(cubatarium cubatarium_version)

target_include_directories(cubatarium PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/platforms/android/native
    ${CUBATARIUM_GENERATED_DIR}
)

target_compile_definitions(cubatarium PRIVATE
    CUBATARIUM_GLES=1
    $<$<CONFIG:Debug>:CUBATARIUM_DEBUG>
)

find_package(game-activity REQUIRED CONFIG)

# Keep GameActivity JNI entry points when linking the static prefab.
set(CMAKE_SHARED_LINKER_FLAGS
    "${CMAKE_SHARED_LINKER_FLAGS} -u Java_com_google_androidgamesdk_GameActivity_initializeNativeCode")

target_link_libraries(cubatarium
    ${CUBATARIUM_STATIC_LIBS}
    glm::glm
    nlohmann_json::nlohmann_json
    freetype
    glog::glog
    game-activity::game-activity_static
    ${android-lib}
    ${log-lib}
    ${egl-lib}
    ${glesv3-lib}
)
target_link_options(cubatarium PRIVATE -rdynamic)
