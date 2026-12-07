# Windows viewer. Kallesync.cpp is the Win32 + Direct3D 11 window. Everything else
# (handshake, settings, video decode, telemetry, keyboard/mouse hooks, audio) is in
# kallesync_viewer_core, so another front end (a Qt UI is planned) or tests can link
# the same code.
enable_language(RC)

# libjpeg-turbo comes from vcpkg (see vcpkg.json and the windows-* presets).
find_package(libjpeg-turbo CONFIG REQUIRED)

add_library(kallesync_viewer_core STATIC
    audio.cpp
    audio.h
    config.cpp
    config.h
    kbm.cpp
    kbm.h
    packet_pipeline.cpp
    packet_pipeline.h
    Telemetry.cpp
    Telemetry.h
    temp.cpp
    temp.h
    threadStructures.cpp
    threadStructures.h
    udpViewPort.cpp
    udpViewPort.h
    ViewportTracking.cpp
    ViewportTracking.h
    viewport.h)
target_include_directories(kallesync_viewer_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
# The old Visual Studio project was a Unicode build: the code calls the W APIs through the
# generic names (MessageBox, CreateWindow, ...).
target_compile_definitions(kallesync_viewer_core PUBLIC UNICODE _UNICODE _WINDOWS)
target_link_libraries(kallesync_viewer_core
    PUBLIC
        kallesync_shared
    PRIVATE
        kallesync_options
        # vcpkg's static triplet only builds turbojpeg-static; a dynamic one builds turbojpeg.
        $<IF:$<TARGET_EXISTS:libjpeg-turbo::turbojpeg>,libjpeg-turbo::turbojpeg,libjpeg-turbo::turbojpeg-static>
        ole32     # COM: WASAPI (audio.cpp), CoTaskMemFree (config.cpp)
        shell32)  # SHGetKnownFolderPath (config.cpp)

add_executable(Kallesync WIN32 Kallesync.cpp Kallesync.rc)
target_link_libraries(Kallesync PRIVATE kallesync_viewer_core kallesync_options d3d11 dxgi d3dcompiler)
