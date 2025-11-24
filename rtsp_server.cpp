// Refer onenote/gstreamer/gst-rtsp-server
// 11/10/2025
// rtsp_server.cpp
// gstreamer pipeline with hardware accelerated for Orin
// refer OneNote/technical/linux/Gstreamer/gst-rtsp-server
//
// only one rstp stream at a time
//
// run locally with     PycharmProjects/orin_01_pc/rstp_client.py
// gst-launch-1.0 rtspsrc location=rtsp://127.0.0.1:8554/localstream latency=0 protocols=udp ! rtpjitterbuffer latency=0 ! rtph265depay ! h265parse ! nvv4l2decoder ! nvvidconv ! 'video/x-raw(memory:NVMM),width=800,height=600' ! nv3dsink sync=false

// run PC with
// gst-launch-1.0 rtspsrc location=rtsp://10.1.1.72:8554/pcstream latency=0 ! rtpjitterbuffer latency=0 ! rtph265depay ! decodebin ! videoconvert ! videoscale ! "video/x-raw,width=800,height=600" ! autovideosink sync=false


#include <gst/gst.h>
#include <gst/rtsp-server/rtsp-server.h>
#include <glib.h>
#include <stdio.h>
#include <sys/wait.h> // For g_spawn_sync

// --- Configuration ---
#define RTSP_PORT "8554"
#define RTSP_MOUNT_POINT_PC "/pcstream"
#define RTSP_MOUNT_POINT_ORIN "/localstream"
#define CAMERA_DEVICE "/dev/video0"
#define BITRATE 2000000

/**
 * Configures the camera using v4l2-ctl shell commands.
 * This is necessary for v4l2src.
 */
static gboolean configure_camera() {
    g_print("Configuring %s...\n", CAMERA_DEVICE);
    GError *error = NULL;

    // Cast string literals to (gchar*) to fix C++ warnings
    gchar *cmd1[] = {
        (gchar*)"/usr/bin/v4l2-ctl", (gchar*)"-d", (gchar*)CAMERA_DEVICE,
        (gchar*)"--set-fmt-video=width=1920,height=1080,pixelformat=YUYV", NULL
    };

    if (!g_spawn_sync(NULL, cmd1, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, NULL, &error)) {
        g_printerr("ERROR: Failed to set format: %s\n", error->message);
        g_error_free(error);
        return FALSE;
    }

    gchar *cmd2[] = {
        (gchar*)"/usr/bin/v4l2-ctl", (gchar*)"-d", (gchar*)CAMERA_DEVICE,
        (gchar*)"--set-parm=30", NULL
    };

    if (!g_spawn_sync(NULL, cmd2, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, NULL, &error)) {
        g_printerr("ERROR: Failed to set framerate: %s\n", error->message);
        g_error_free(error);
        return FALSE;
    }

    g_print("Camera configured successfully.\n");
    return TRUE;
}

// --- Main Server Function ---
int main(int argc, char *argv[]) {

    // 1. Initialize GStreamer (MUST BE FIRST)
    gst_init(&argc, &argv);

    // 2. Configure the camera (Required for v4l2src)
    if (!configure_camera()) {
        return -1;
    }

    // 3. Create GObject main loop (using the default context)
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    if (!loop) {
        g_printerr("ERROR: Failed to create main loop.\n");
        return -1;
    }

    // 4. Create RTSP Server
    GstRTSPServer *server = gst_rtsp_server_new();
    if (!server) { g_printerr("ERROR: Failed to create RTSP server.\n"); return -1; }
    gst_rtsp_server_set_service(server, RTSP_PORT);

    // 5. Get the mount points
    GstRTSPMountPoints *mounts = gst_rtsp_server_get_mount_points(server);
    if (!mounts) { g_printerr("ERROR: Failed to get mount points.\n"); return -1; }

    // 6. Create the media factory
    GstRTSPMediaFactory *factory = gst_rtsp_media_factory_new();
    if (!factory) { g_printerr("ERROR: Failed to create media factory.\n"); return -1; }
    gst_rtsp_media_factory_set_latency(factory, 0);
    gst_rtsp_media_factory_set_shared(factory, TRUE); // <-- This is the key to multi-client

    // --- 7. Define the ON-DEMAND Pipeline String (Reverted to v4l2src) ---
    gchar *pipeline_str = g_strdup_printf(
        // Use the standard v4l2src with the low-latency queue-size=1 property
        "( v4l2src device=%s queue-size=1 "
        // nvvidconv copies from System RAM (YUYV) to NVMM memory (NV12)
        "! nvvidconv "
        "! video/x-raw(memory:NVMM),format=NV12 "
        "! queue max-size-buffers=1 leaky=downstream "
        "! nvv4l2h265enc bitrate=%d insert-sps-pps=true preset-level=1 vbv-buffer-size=200000 "
        "! rtph265pay name=pay0 pt=96 )",
        CAMERA_DEVICE, BITRATE
    );

    gst_rtsp_media_factory_set_launch(factory, pipeline_str);
    g_free(pipeline_str);

    // 8. Attach the factory to both mount points
    gst_rtsp_mount_points_add_factory(mounts, RTSP_MOUNT_POINT_PC, factory);
    gst_rtsp_mount_points_add_factory(mounts, RTSP_MOUNT_POINT_ORIN, factory);

    // 9. Unreference the factory (Server owns it now)
    // g_object_unref(factory); // Remains commented out to prevent crash

    // 10. Start the server (Attach to the default context)
    if (gst_rtsp_server_attach(server, NULL) == 0) {
        g_printerr("ERROR: Failed to attach server to port. Is another instance running?\n");
        g_main_loop_unref(loop);
        return -1;
    }

    g_print("\n🚀 RTSP Server running at:\n");
    g_print("  PC Client: rtsp://<your_orin_ip>:%s%s\n", RTSP_PORT, RTSP_MOUNT_POINT_PC);
    g_print("  Orin Client: rtsp://127.0.0.1:%s%s\n", RTSP_PORT, RTSP_MOUNT_POINT_ORIN);
    g_print("Waiting for a client to connect...\n");

    // 11. Run the main loop
    g_main_loop_run(loop);

    // 12. Cleanup
    g_print("\nStopping server...\n");
    g_main_loop_unref(loop);
    g_object_unref(factory); // Unref factory
    g_object_unref(server);  // Unref server

    return 0;
}