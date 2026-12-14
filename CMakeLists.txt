cmake_minimum_required(VERSION 3.16)

project(obsbot-control)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)

# Set output directories
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/bin)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_SOURCE_DIR}/bin)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_SOURCE_DIR}/bin)

# Find Qt6
find_package(Qt6 REQUIRED COMPONENTS Widgets Multimedia MultimediaWidgets OpenGLWidgets Concurrent)

# SDK paths
set(SDK_INCLUDE_DIR ${CMAKE_SOURCE_DIR}/sdk/include)
set(SDK_LIB_DIR ${CMAKE_SOURCE_DIR}/sdk/lib)

# GUI Application
add_executable(obsbot-gui
    src/gui/main.cpp
    src/gui/MainWindow.cpp
    src/gui/MainWindow.h
    src/gui/CameraController.cpp
    src/gui/CameraController.h
    src/gui/TrackingControlWidget.cpp
    src/gui/TrackingControlWidget.h
    src/gui/PTZControlWidget.cpp
    src/gui/PTZControlWidget.h
    src/gui/CameraSettingsWidget.cpp
    src/gui/CameraSettingsWidget.h
    src/gui/FilterPreviewWidget.cpp
    src/gui/FilterPreviewWidget.h
    src/gui/CameraPreviewWidget.cpp
    src/gui/CameraPreviewWidget.h
    src/gui/MeetSe2Preview.cpp
    src/gui/MeetSe2Preview.h
    src/gui/VideoEffectsWidget.cpp
    src/gui/VideoEffectsWidget.h
    src/gui/VirtualCameraStreamer.cpp
    src/gui/VirtualCameraStreamer.h
    src/gui/PreviewWindow.cpp
    src/gui/PreviewWindow.h
    src/gui/V4l2Backend.cpp
    src/gui/V4l2Backend.h
    src/gui/XYPad.cpp
    src/gui/XYPad.h
    src/common/Config.cpp
    src/common/Config.h
    resources/resources.qrc
)

target_include_directories(obsbot-gui PRIVATE
    ${SDK_INCLUDE_DIR}
    ${CMAKE_SOURCE_DIR}/src/common
)

target_link_directories(obsbot-gui PRIVATE
    ${SDK_LIB_DIR}
)

target_link_libraries(obsbot-gui PRIVATE
    Qt6::Widgets
    Qt6::Multimedia
    Qt6::MultimediaWidgets
    Qt6::OpenGLWidgets
    Qt6::Concurrent
    dev
)

# Use the SIMD conversion when libyuv development files are installed.
find_path(LIBYUV_INCLUDE_DIR libyuv/convert_from_argb.h)
find_library(LIBYUV_LIBRARY yuv)
if(LIBYUV_INCLUDE_DIR AND LIBYUV_LIBRARY)
    target_include_directories(obsbot-gui PRIVATE ${LIBYUV_INCLUDE_DIR})
    target_link_libraries(obsbot-gui PRIVATE ${LIBYUV_LIBRARY})
    target_compile_definitions(obsbot-gui PRIVATE OBSBOT_HAVE_LIBYUV)
endif()

target_compile_definitions(obsbot-gui PRIVATE
    $<$<CONFIG:Debug>:OBSBOT_DEBUG_GEOMETRY>
)

# CLI Application
add_executable(obsbot-cli
    src/cli/meet2_test.cpp
    src/gui/CameraController.cpp
    src/gui/CameraController.h
    src/common/Config.cpp
    src/common/Config.h
    src/gui/V4l2Backend.cpp
    src/gui/V4l2Backend.h
)

target_include_directories(obsbot-cli PRIVATE
    ${SDK_INCLUDE_DIR}
    ${CMAKE_SOURCE_DIR}/src/common
    ${CMAKE_SOURCE_DIR}/src/gui
)

target_link_directories(obsbot-cli PRIVATE
    ${SDK_LIB_DIR}
)

target_link_libraries(obsbot-cli PRIVATE
    Qt6::Core
    Qt6::Concurrent
    dev
)

# Set RPATH for finding libdev.so
# Build uses local SDK, install uses system library path
set_target_properties(obsbot-gui PROPERTIES
    BUILD_RPATH "${SDK_LIB_DIR}"
    INSTALL_RPATH "/usr/lib"
)

set_target_properties(obsbot-cli PROPERTIES
    BUILD_RPATH "${SDK_LIB_DIR}"
    INSTALL_RPATH "/usr/lib"
)

option(OBSBOT_BUILD_OBS_SOURCE "Build the Meet SE 2 direct USB source for OBS Studio" OFF)
if(OBSBOT_BUILD_OBS_SOURCE)
    find_package(libobs CONFIG REQUIRED)
    find_package(Threads REQUIRED)
    add_library(obsbot-meet-se2 MODULE
        src/obs/MeetSe2Source.cpp
        src/gui/MeetSe2Preview.cpp
        src/gui/V4l2Backend.cpp
    )
    target_include_directories(obsbot-meet-se2 PRIVATE src/gui src/common)
    target_link_libraries(obsbot-meet-se2 PRIVATE OBS::libobs Qt6::Gui Threads::Threads)
    set_target_properties(obsbot-meet-se2 PROPERTIES PREFIX "")
endif()

# Explicit target because running this check takes the webcam streaming interface.
add_executable(meet-se2-capture-check EXCLUDE_FROM_ALL
    src/cli/meet_se2_capture_check.cpp
    src/gui/MeetSe2Preview.cpp
    src/gui/V4l2Backend.cpp
)
target_include_directories(meet-se2-capture-check PRIVATE src/gui src/common)
target_link_libraries(meet-se2-capture-check PRIVATE Qt6::Gui)
