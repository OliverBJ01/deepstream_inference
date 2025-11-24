
This project is a high-performance, low-latency video analytics server built in C++ for the NVIDIA Jetson Orin
 platform. It captures video from a V4L2 (USB) camera, processes it through a hardware-accelerated
 NVIDIA DeepStream pipeline for real-time YOLO object detection and tracking, and then serves the
 resulting video (with bounding boxes) to multiple clients via an RTSP stream.

The core of the server is built in C++ (main.cpp) and leverages the GStreamer framework for pipeline
 management and the GstRtspServer library for handling client connections. The entire application is
 compiled using CMake, with the build dependencies and library links defined in CMakeLists.txt.
 This build script is configured to find GStreamer, GLib, and the necessary NVIDIA DeepStream
 libraries (like nvdsgst_meta) required for processing video analytics metadata.

At the heart of the pipeline are the DeepStream components, which are configured by external text files.
The config_infer_yolo.txt file manages the nvinfer element, specifying the path to the converted
YOLO TensorRT engine (.engine file), the labels file, and the custom parsing library
(libnvds_yolo.so) needed to interpret the model's output. Following inference, the nvtracker element
uses config_tracker.txt to load a high-performance tracking library (like NvDCF) to follow detected
objects across frames.

The server is designed to be robust, pre-configuring the USB camera to a known format using v4l2-ctl
commands before launch and including a graceful shutdown handler for Ctrl+C. The repository also
contains a simple hello.cpp and compile_instructions.txt as a basic utility for verifying the C++
build environment on the Orin.



Provide yolo11 for deepstream
instructions at https://github.com/marcoslucianops/DeepStream-Yolo?tab=readme-ov-file
- to compile the parser, making sure you select the options for YOLOv11 if they are available.

Convert yolo11 to a TensorRT engine file (e.g., yolov11n.engine).

Update config_infer_yolo.txt to point to the  model
    model-engine-file=/path/to/yolov11n.engine

    parse-bbox-func-name=NvDsInferParseCustomYoloV11