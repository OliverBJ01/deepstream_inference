# Set the minimum CMake version
cmake_minimum_required(VERSION 3.10)
cmake_policy(SET CMP0146 OLD)

# Define the project name (with CUDA)
project(deepstream CXX CUDA)

# Set the C++ standard
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED On)

# --- Find CUDA ---
find_package(CUDA REQUIRED)

# 87 = Compute Capability 8.7 (NVIDIA Orin)
set(CMAKE_CUDA_ARCHITECTURES 87)

# --- Find GStreamer and GLib Packages ---
find_package(PkgConfig REQUIRED)
pkg_check_modules(GST REQUIRED
        gstreamer-1.0
        glib-2.0
        gstreamer-app-1.0
        gstreamer-rtsp-server-1.0
)

# --- NVIDIA DeepStream Path ---
set(DEEPSTREAM_DIR "/opt/nvidia/deepstream/deepstream-7.1")

# --- Configure Include Directories ---
include_directories(
        ${GST_INCLUDE_DIRS}
        ${CUDA_INCLUDE_DIRS}
        "${DEEPSTREAM_DIR}/sources/includes"
)

# --- Configure Link Directories ---
link_directories(
        "${DEEPSTREAM_DIR}/lib"
        ${CUDA_LIBRARY_DIRS}
)

# --- Configure Compiler Flags ---
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -pthread")

add_compile_options(${GST_CFLAGS})

# --- Define the Executables ---

add_executable(rtsp_server rtsp_server.cpp)
add_executable(scratch scratch.cpp)
add_executable(detect_rtsp detect_rtsp.cpp)
add_executable(detect_sink detect_sink.cpp)
add_executable(tracker tracker.cpp)

# --- Define Library Groups (Interface Libraries) ---

# Group 1: Base GStreamer libs (for all targets)
add_library(gstreamer_libs INTERFACE)
target_link_libraries(gstreamer_libs INTERFACE ${GST_LIBRARIES} )

# Group 2: Full DeepStream libs (for DS targets)
add_library(deepstream_core_libs INTERFACE)
target_link_libraries(deepstream_core_libs
        INTERFACE
        gstreamer_libs # Inherit base GStreamer libs
        nvdsgst_meta
        nvds_meta
        nvds_yml_parser
        ${CUDA_LIBRARIES}
        m
        rt
        -Wl,-rpath,"${DEEPSTREAM_DIR}/lib"
)

# --- Link Libraries ---

# Link DeepStream targets to the DS group
target_link_libraries(tracker PUBLIC deepstream_core_libs)
target_link_libraries(detect_rtsp PUBLIC deepstream_core_libs)
target_link_libraries(detect_sink PUBLIC deepstream_core_libs)
target_link_libraries(scratch PUBLIC deepstream_core_libs)

# Link RTSP target to the GStreamer group + its specific lib
target_link_libraries(rtsp_server PUBLIC gstreamer_libs)
