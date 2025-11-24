#include <gst/gst.h>
#include <glib.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <cuda_runtime_api.h>
#include "gstnvdsmeta.h"
#include <gst/rtsp-server/rtsp-server.h>

// ==========================================
//    USER CONFIGURATION (EDIT THIS SECTION)
// ==========================================

// SET TO 1 for USB Camera, 0 for Video File
#define USE_USB_CAMERA 1

// Configuration Constants
#define RTSP_PORT "8554"
#define RTSP_MOUNT_POINT "/ds-test" 
#define CAMERA_DEVICE "/dev/video0"

// File Paths
const gchar *H265_FILE_PATH = "/opt/nvidia/deepstream/deepstream-7.1/samples/streams/sample_1080p_h265.mp4";
const gchar *PGIE_CONFIG_FILE_PATH = "/home/bernard/CLionProjects/ds_perception/pgie_yolov8_config.txt";
const gchar *TRACKER_CONFIG_FILE = "/home/bernard/CLionProjects/ds_perception/tracker_config.txt";

// ==========================================

#define MAX_DISPLAY_LEN 64
#define PGIE_CLASS_ID_VEHICLE 0
#define PGIE_CLASS_ID_PERSON 2
#define MUXER_OUTPUT_WIDTH 1920
#define MUXER_OUTPUT_HEIGHT 1080
#define MUXER_BATCH_TIMEOUT_USEC 40000

gint frame_number = 0;

typedef struct {
    GstElement *h265parser;
} CustomData;

static gboolean configure_camera() {
    g_print("Configuring %s...\n", CAMERA_DEVICE);
    GError *error = NULL;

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

static GstPadProbeReturn
osd_sink_pad_buffer_probe(GstPad *pad, GstPadProbeInfo *info, gpointer u_data) {
    GstBuffer *buf = (GstBuffer *) info->data;
    NvDsBatchMeta *batch_meta = gst_buffer_get_nvds_batch_meta(buf);
    if (!batch_meta) return GST_PAD_PROBE_OK;

    NvDsMetaList *l_frame = NULL;
    NvDsMetaList *l_obj = NULL;
    NvDsDisplayMeta *display_meta = NULL;

    for (l_frame = batch_meta->frame_meta_list; l_frame != NULL; l_frame = l_frame->next) {
        NvDsFrameMeta *frame_meta = (NvDsFrameMeta *) (l_frame->data);
        if (!frame_meta) continue;

        guint vehicle_count = 0;
        guint person_count = 0;

        for (l_obj = frame_meta->obj_meta_list; l_obj != NULL; l_obj = l_obj->next) {
            NvDsObjectMeta *obj_meta = (NvDsObjectMeta *) (l_obj->data);
            if (!obj_meta) continue;
            if (obj_meta->class_id == PGIE_CLASS_ID_PERSON) person_count++;
            if (obj_meta->class_id == PGIE_CLASS_ID_VEHICLE) vehicle_count++;
        }

        display_meta = nvds_acquire_display_meta_from_pool(batch_meta);
        if(display_meta) {
            NvOSD_TextParams *txt_params = &display_meta->text_params[0];
            display_meta->num_labels = 1;
            txt_params->display_text = (gchar *) g_malloc0(MAX_DISPLAY_LEN);
            snprintf(txt_params->display_text, MAX_DISPLAY_LEN, "Person = %d Vehicle = %d", person_count, vehicle_count);
            txt_params->x_offset = 10;
            txt_params->y_offset = 12;
            txt_params->font_params.font_name = (gchar *) "Serif";
            txt_params->font_params.font_size = 10;
            txt_params->font_params.font_color = {1.0, 1.0, 1.0, 1.0};
            txt_params->set_bg_clr = 1;
            txt_params->text_bg_clr = {0.0, 0.0, 0.0, 1.0};
            nvds_add_display_meta_to_frame(frame_meta, display_meta);
        }
    }
    frame_number++;
    return GST_PAD_PROBE_OK;
}

static void
on_pad_added(GstElement *element, GstPad *pad, gpointer data) {
    CustomData *customData = (CustomData *) data;
    GstCaps *caps = gst_pad_query_caps(pad, NULL);
    GstStructure *str = gst_caps_get_structure(caps, 0);
    const gchar *name = gst_structure_get_name(str);
    if (g_str_equal(name, "video/x-h265")) {
        GstPad *sinkpad = gst_element_get_static_pad(customData->h265parser, "sink");
        if (!gst_pad_is_linked(sinkpad)) gst_pad_link(pad, sinkpad);
        gst_object_unref(sinkpad);
    }
    gst_caps_unref(caps);
}

static gboolean
bus_call(GstBus *bus, GstMessage *msg, gpointer data) {
    GMainLoop *loop = (GMainLoop *) data;
    switch (GST_MESSAGE_TYPE(msg)) {
        case GST_MESSAGE_EOS:
            g_print("End of stream\n");
            g_main_loop_quit(loop);
            break;
        case GST_MESSAGE_ERROR: {
            gchar *debug = NULL;
            GError *error = NULL;
            gst_message_parse_error(msg, &error, &debug);
            g_printerr("ERROR: %s\n", error->message);
            g_free(debug);
            g_error_free(error);
            g_main_loop_quit(loop);
            break;
        }
        default: break;
    }
    return TRUE;
}

int
main(int argc, char *argv[]) {
    GMainLoop *loop = NULL;
    GstElement *pipeline = NULL, *source = NULL, *streammux = NULL, *pgie = NULL,
            *tracker = NULL, *nvvidconv = NULL, *nvosd = NULL,
            *nvvidconv_postosd = NULL, *caps_filter = NULL,
            *encoder = NULL, *rtppay = NULL, *sink = NULL;
            
    // File elements
    GstElement *demuxer = NULL, *h265parser = NULL, *decoder = NULL;
    // USB elements
    GstElement *usb_conv = NULL, *usb_caps = NULL;

    GstBus *bus = NULL;
    guint bus_watch_id;
    GstPad *osd_sink_pad = NULL;
    CustomData data = {0};

    GstRTSPServer *server;
    GstRTSPMountPoints *mounts;
    GstRTSPMediaFactory *factory;

    gst_init(&argc, &argv);

    if (USE_USB_CAMERA) {
        g_print("\n>>> MODE SET TO: USB CAMERA\n");
        if (!configure_camera()) return -1;
    } else {
        g_print("\n>>> MODE SET TO: VIDEO FILE\n");
    }

    loop = g_main_loop_new(NULL, FALSE);
    pipeline = gst_pipeline_new("deepstream-pipeline");

    streammux = gst_element_factory_make("nvstreammux", "stream-muxer");
    pgie = gst_element_factory_make("nvinfer", "primary-nvinference-engine");
    tracker = gst_element_factory_make("nvtracker", "tracker");
    nvvidconv = gst_element_factory_make("nvvideoconvert", "nvvideo-converter");
    nvosd = gst_element_factory_make("nvdsosd", "nv-onscreendisplay");
    nvvidconv_postosd = gst_element_factory_make("nvvideoconvert", "convertor_postosd");
    caps_filter = gst_element_factory_make("capsfilter", "capsfilter");
    encoder = gst_element_factory_make("nvv4l2h265enc", "encoder");
    rtppay = gst_element_factory_make("rtph265pay", "rtppay");
    sink = gst_element_factory_make("udpsink", "udpsink");

    if (!pipeline || !streammux || !pgie || !tracker || !nvvidconv || !nvosd ||
        !nvvidconv_postosd || !caps_filter || !encoder || !rtppay || !sink) {
        g_printerr("Common elements could not be created.\n");
        return -1;
    }

    if (USE_USB_CAMERA) {
        source = gst_element_factory_make("v4l2src", "usb-cam-source");
        usb_conv = gst_element_factory_make("nvvideoconvert", "usb-converter");
        usb_caps = gst_element_factory_make("capsfilter", "usb-caps");
        
        if (!source || !usb_conv || !usb_caps) { g_printerr("USB elements failed\n"); return -1; }
        
        g_object_set(G_OBJECT(source), "device", CAMERA_DEVICE, NULL);
        GstCaps *c = gst_caps_from_string("video/x-raw(memory:NVMM), format=NV12, width=1920, height=1080, framerate=30/1");
        g_object_set(G_OBJECT(usb_caps), "caps", c, NULL);
        gst_caps_unref(c);
    } else {
        source = gst_element_factory_make("filesrc", "file-source");
        demuxer = gst_element_factory_make("qtdemux", "mp4-demuxer");
        h265parser = gst_element_factory_make("h265parse", "h265-parser");
        decoder = gst_element_factory_make("nvv4l2decoder", "nvv4l2-decoder");
        
        if (!source || !demuxer || !h265parser || !decoder) { g_printerr("File elements failed\n"); return -1; }
        g_object_set(G_OBJECT(source), "location", H265_FILE_PATH, NULL);
    }

    g_object_set(G_OBJECT(streammux), "batch-size", 1, "width", MUXER_OUTPUT_WIDTH, "height", MUXER_OUTPUT_HEIGHT, "batched-push-timeout", MUXER_BATCH_TIMEOUT_USEC, NULL);
    g_object_set(G_OBJECT (pgie), "config-file-path", PGIE_CONFIG_FILE_PATH, NULL);
    g_object_set(G_OBJECT(tracker), "ll-lib-file", "/opt/nvidia/deepstream/deepstream/lib/libnvds_nvmultiobjecttracker.so", "ll-config-file", TRACKER_CONFIG_FILE, "tracker-width", 640, "tracker-height", 384, NULL);
    g_object_set(G_OBJECT(encoder), "bitrate", 4000000, "preset-level", 1, "insert-sps-pps", 1, NULL);
    g_object_set(G_OBJECT(sink), "host", "224.224.255.255", "port", 5400, "async", FALSE, "sync", 1, NULL);

    GstCaps *caps = gst_caps_from_string("video/x-raw(memory:NVMM), format=I420");
    g_object_set(G_OBJECT(caps_filter), "caps", caps, NULL);
    gst_caps_unref(caps);

    bus = gst_pipeline_get_bus(GST_PIPELINE(pipeline));
    bus_watch_id = gst_bus_add_watch(bus, bus_call, loop);
    gst_object_unref(bus);

    gst_bin_add_many(GST_BIN(pipeline), streammux, pgie, tracker, nvvidconv, nvosd, nvvidconv_postosd, caps_filter, encoder, rtppay, sink, NULL);

    if (USE_USB_CAMERA) {
        gst_bin_add_many(GST_BIN(pipeline), source, usb_conv, usb_caps, NULL);
        gst_element_link_many(source, usb_conv, usb_caps, NULL);
        GstPad *sinkpad = gst_element_request_pad_simple(streammux, "sink_0");
        GstPad *srcpad = gst_element_get_static_pad(usb_caps, "src");
        gst_pad_link(srcpad, sinkpad);
        gst_object_unref(sinkpad); gst_object_unref(srcpad);
    } else {
        gst_bin_add_many(GST_BIN(pipeline), source, demuxer, h265parser, decoder, NULL);
        gst_element_link(source, demuxer);
        data.h265parser = h265parser;
        g_signal_connect(demuxer, "pad-added", G_CALLBACK(on_pad_added), &data);
        gst_element_link(h265parser, decoder);
        GstPad *sinkpad = gst_element_request_pad_simple(streammux, "sink_0");
        GstPad *srcpad = gst_element_get_static_pad(decoder, "src");
        gst_pad_link(srcpad, sinkpad);
        gst_object_unref(sinkpad); gst_object_unref(srcpad);
    }

    if (!gst_element_link_many(streammux, pgie, tracker, nvvidconv, nvosd, NULL)) { g_printerr("Processing chain failed.\n"); return -1; }
    if (!gst_element_link_many(nvosd, nvvidconv_postosd, caps_filter, encoder, rtppay, sink, NULL)) { g_printerr("Output chain failed.\n"); return -1; }

    osd_sink_pad = gst_element_get_static_pad(nvosd, "sink");
    gst_pad_add_probe(osd_sink_pad, GST_PAD_PROBE_TYPE_BUFFER, osd_sink_pad_buffer_probe, NULL, NULL);
    gst_object_unref(osd_sink_pad);

    server = gst_rtsp_server_new();
    g_object_set(server, "service", RTSP_PORT, NULL);
    mounts = gst_rtsp_server_get_mount_points(server);
    factory = gst_rtsp_media_factory_new();
    gst_rtsp_media_factory_set_launch(factory, "( udpsrc name=pay0 port=5400 buffer-size=524288 caps=\"application/x-rtp, media=video, clock-rate=90000, encoding-name=(string)H265, payload=96 \" )");
    gst_rtsp_media_factory_set_shared(factory, TRUE);
    gst_rtsp_mount_points_add_factory(mounts, RTSP_MOUNT_POINT, factory);
    g_object_unref(mounts);
    gst_rtsp_server_attach(server, NULL);

    g_print("\n *** RTSP STREAMING AT rtsp://127.0.0.1:%s%s *** \n", RTSP_PORT, RTSP_MOUNT_POINT);

    gst_element_set_state(pipeline, GST_STATE_PLAYING);
    g_main_loop_run(loop);
    
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(GST_OBJECT(pipeline));
    g_source_remove(bus_watch_id);
    g_main_loop_unref(loop);
    return 0;
}