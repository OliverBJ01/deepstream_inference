/*
 *detect_sink.cpp
 * Minimal DeepStream test app for debugging.
 * Stage 3: Re-introduces nvinfer (pgie) and the metadata probe.
 * This will likely reproduce the original segmentation fault.
 */

#include <gst/gst.h>
#include <glib.h>
#include <stdio.h>
#include <cuda_runtime_api.h>
#include "gstnvdsmeta.h"
#include "nvds_yml_parser.h"

#define MAX_DISPLAY_LEN 64

#define PGIE_CLASS_ID_VEHICLE 0
#define PGIE_CLASS_ID_PERSON 2

#define MUXER_OUTPUT_WIDTH 1920
#define MUXER_OUTPUT_HEIGHT 1080
#define MUXER_BATCH_TIMEOUT_USEC 40000

// Hardcoded file path
const gchar *H265_FILE_PATH = "/opt/nvidia/deepstream/deepstream-7.1/samples/streams/sample_1080p_h265.mp4";
// Config file (ABSOLUTE PATH TO YOLO CONFIG)
//const gchar *PGIE_CONFIG_FILE_PATH = "/home/bernard/CLionProjects/ds_perception/pgie_yolo_config.txt";
const gchar *PGIE_CONFIG_FILE_PATH = "/home/bernard/CLionProjects/ds_perception/pgie_yolov8_config.txt";

gint frame_number = 0;

// Data struct to hold elements we need in the on_pad_added callback
typedef struct {
    GstElement *h265parser;
} CustomData;

/*
 * This is the probe function from your original file.
 */
static GstPadProbeReturn
osd_sink_pad_buffer_probe(GstPad *pad, GstPadProbeInfo *info,
                          gpointer u_data) {
    GstBuffer *buf = (GstBuffer *) info->data;
    guint num_rects = 0;
    NvDsObjectMeta *obj_meta = NULL;
    guint vehicle_count = 0;
    guint person_count = 0;
    NvDsMetaList *l_frame = NULL;
    NvDsMetaList *l_obj = NULL;
    NvDsDisplayMeta *display_meta = NULL;

    NvDsBatchMeta *batch_meta = gst_buffer_get_nvds_batch_meta(buf);

    if (!batch_meta) {
        g_printerr("Batch meta is NULL. Exiting probe.\n");
        return GST_PAD_PROBE_OK;
    }

    for (l_frame = batch_meta->frame_meta_list; l_frame != NULL;
         l_frame = l_frame->next) {
        NvDsFrameMeta *frame_meta = (NvDsFrameMeta *) (l_frame->data);
        if (!frame_meta) {
            g_printerr("Frame meta is NULL. Continuing.\n");
            continue;
        }

        int offset = 0;
        vehicle_count = 0;
        person_count = 0;
        num_rects = 0;

        for (l_obj = frame_meta->obj_meta_list; l_obj != NULL;
             l_obj = l_obj->next) {
            obj_meta = (NvDsObjectMeta *) (l_obj->data);
            if (!obj_meta) {
                g_printerr("Object meta is NULL. Continuing.\n");
                continue;
            }

            if (obj_meta->class_id == PGIE_CLASS_ID_VEHICLE) {
                vehicle_count++;
                num_rects++;
            }
            if (obj_meta->class_id == PGIE_CLASS_ID_PERSON) {
                person_count++;
                num_rects++;
            }
        }
        display_meta = nvds_acquire_display_meta_from_pool(batch_meta);
        if (!display_meta) {
            g_print("Warning: Unable to acquire display meta from pool. Skipping OSD update.\n");
            return GST_PAD_PROBE_OK;
        }

        NvOSD_TextParams *txt_params = &display_meta->text_params[0];
        display_meta->num_labels = 1;
        txt_params->display_text = (gchar *)g_malloc0(MAX_DISPLAY_LEN);
        offset = snprintf(txt_params->display_text, MAX_DISPLAY_LEN, "Person = %d ", person_count);
        offset = snprintf(txt_params->display_text + offset, MAX_DISPLAY_LEN, "Vehicle = %d ", vehicle_count);

        txt_params->x_offset = 10;
        txt_params->y_offset = 12;
        txt_params->font_params.font_name = (gchar *)"Serif";
        txt_params->font_params.font_size = 10;
        txt_params->font_params.font_color.red = 1.0;
        txt_params->font_params.font_color.green = 1.0;
        txt_params->font_params.font_color.blue = 1.0;
        txt_params->font_params.font_color.alpha = 1.0;
        txt_params->set_bg_clr = 1;
        txt_params->text_bg_clr.red = 0.0;
        txt_params->text_bg_clr.green = 0.0;
        txt_params->text_bg_clr.blue = 0.0;
        txt_params->text_bg_clr.alpha = 1.0;

        nvds_add_display_meta_to_frame(frame_meta, display_meta);

        g_print("Frame Number = %d Number of objects = %d "
            "Vehicle Count = %d Person Count = %d\n",
            frame_number, num_rects, vehicle_count, person_count);
    }

    frame_number++;
    return GST_PAD_PROBE_OK;
}


/* on_pad_added callback for the qtdemux element */
static void
on_pad_added(GstElement *element, GstPad *pad, gpointer data) {
    CustomData *customData = (CustomData *) data;
    GstCaps *caps = gst_pad_query_caps(pad, NULL);
    GstStructure *str = gst_caps_get_structure(caps, 0);
    const gchar *name = gst_structure_get_name(str);

    g_print("qtdemux pad added, caps name: %s\n", name);

    // Check for H.265 video stream
    if (g_str_equal(name, "video/x-h265")) {
        GstPad *sinkpad = gst_element_get_static_pad(customData->h265parser, "sink");

        if (gst_pad_is_linked(sinkpad)) {
             g_print("H.265 parser sink pad already linked.\n");
        } else if (gst_pad_link(pad, sinkpad) != GST_PAD_LINK_OK) {
            g_printerr("Failed to link demux pad to h265parser sink pad.\n");
        } else {
            g_print("Successfully linked qtdemux to h265parser.\n");
        }

        gst_object_unref(sinkpad);
    }
    gst_caps_unref(caps);
}

/* Bus call handler */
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
            g_printerr("ERROR from element %s: %s\n",
                       GST_OBJECT_NAME(msg->src), error->message);
            if (debug)
                g_printerr("Error details: %s\n", debug);
            g_free(debug);
            g_error_free(error);
            g_main_loop_quit(loop);
            break;
        }
        default:
            break;
    }
    return TRUE;
}

int
main(int argc, char *argv[]) {
    GMainLoop *loop = NULL;
    GstElement *pipeline = NULL, *source = NULL, *demuxer = NULL, *h265parser = NULL,
            *decoder = NULL, *streammux = NULL, *sink = NULL,
            *pgie = NULL, // <-- RE-ADDED
            *nvvidconv = NULL, *nvosd = NULL;
    GstBus *bus = NULL;
    guint bus_watch_id;
    GstPad *osd_sink_pad = NULL; // <-- RE-ADDED
    CustomData data = {0};

    int current_device = -1;
    cudaGetDevice(&current_device);
    struct cudaDeviceProp prop;
    cudaGetDeviceProperties(&prop, current_device);

    gst_init(&argc, &argv);
    loop = g_main_loop_new(NULL, FALSE);

    pipeline = gst_pipeline_new("dstest1-pipeline");
    source = gst_element_factory_make("filesrc", "file-source");
    demuxer = gst_element_factory_make("qtdemux", "mp4-demuxer");
    h265parser = gst_element_factory_make("h265parse", "h265-parser");
    decoder = gst_element_factory_make("nvv4l2decoder", "nvv4l2-decoder");
    streammux = gst_element_factory_make("nvstreammux", "stream-muxer");

    // --- Create the pgie element ---
    pgie = gst_element_factory_make("nvinfer", "primary-nvinference-engine");

    nvvidconv = gst_element_factory_make("nvvideoconvert", "nvvideo-converter");
    nvosd = gst_element_factory_make("nvdsosd", "nv-onscreendisplay");

    if (prop.integrated) {
        sink = gst_element_factory_make("nv3dsink", "nv3d-sink");
        printf("sink is nv3dsink\n");
    } else {
        sink = gst_element_factory_make("nveglglessink", "nvvideo-renderer");
        printf("sink is nveglessink\n");
    }

    if (!pipeline || !source || !demuxer || !h265parser || !decoder || !streammux || !sink || !pgie || !nvvidconv ||
        !nvosd) {
        g_printerr("One or more elements could not be created. Exiting.\n");
        if (!pgie) g_printerr("Failed to create pgie (nvinfer)\n");
        return -1;
    }

    g_object_set(G_OBJECT(source), "location", H265_FILE_PATH, NULL);
    g_object_set(G_OBJECT(streammux), "batch-size", 1, NULL);
    g_object_set(G_OBJECT(streammux), "width", MUXER_OUTPUT_WIDTH, "height",
                 MUXER_OUTPUT_HEIGHT, "batched-push-timeout", MUXER_BATCH_TIMEOUT_USEC, NULL);

    // --- Set pgie config file path ---
    g_object_set(G_OBJECT (pgie),
                 "config-file-path", PGIE_CONFIG_FILE_PATH, NULL);

    bus = gst_pipeline_get_bus(GST_PIPELINE(pipeline));
    bus_watch_id = gst_bus_add_watch(bus, bus_call, loop);
    gst_object_unref(bus);

    gst_bin_add_many(GST_BIN(pipeline),
                     source, demuxer, h265parser, decoder, streammux,
                     pgie, nvvidconv, nvosd, sink, NULL);

    /* Manually link file-source to demuxer */
    if (!gst_element_link(source, demuxer)) {
        g_printerr("Elements could not be linked: source -> demuxer. Exiting.\n");
        return -1;
    }

    data.h265parser = h265parser; // Pass parser to callback
    g_signal_connect(demuxer, "pad-added", G_CALLBACK(on_pad_added), &data);

    /* Manually link parser to decoder */
    if (!gst_element_link(h265parser, decoder)) {
        g_printerr("Elements could not be linked: parser -> decoder. Exiting.\n");
        return -1;
    }

    /* Link the decoder to the streammux */
    GstPad *sinkpad, *srcpad;
    gchar pad_name_sink[16] = "sink_0";
    sinkpad = gst_element_request_pad_simple(streammux, pad_name_sink);
    if (!sinkpad) {
        g_printerr("Streammux request sink pad failed. Exiting.\n");
        return -1;
    }

    srcpad = gst_element_get_static_pad(decoder, "src");
    if (!srcpad) {
        g_printerr("Decoder request src pad failed. Exiting.\n");
        return -1;
    }

    if (gst_pad_link(srcpad, sinkpad) != GST_PAD_LINK_OK) {
        g_printerr("Failed to link decoder to stream muxer. Exiting.\n");
        return -1;
    }
    gst_object_unref(sinkpad);
    gst_object_unref(srcpad);

    //  * Link the rest of the pipeline:
    //  * streammux -> pgie -> nvvidconv -> nvosd -> sink
    if (!gst_element_link_many(streammux, pgie, nvvidconv, nvosd, sink, NULL)) {
        g_printerr("Elements could not be linked: streammux -> pgie -> ... -> sink. Exiting.\n");
        return -1;
    }

    //  * Add the probe to the OSD sink pad
    //  * This is where the metadata from pgie will be processed
    osd_sink_pad = gst_element_get_static_pad(nvosd, "sink");
    if (!osd_sink_pad)
        g_print("Unable to get osd sink pad\n");
    else
        gst_pad_add_probe(osd_sink_pad, GST_PAD_PROBE_TYPE_BUFFER,
                          osd_sink_pad_buffer_probe, NULL, NULL);
    gst_object_unref(osd_sink_pad);


    g_print("Using file: %s\n", H265_FILE_PATH);
    g_print("Using pgie config: %s\n", PGIE_CONFIG_FILE_PATH);
    gst_element_set_state(pipeline, GST_STATE_PLAYING);

    g_print("Running...\n");
    g_main_loop_run(loop);

    /* Out of the main loop, clean up nicely */
    g_print ("Returned, stopping playback\n");
    gst_element_set_state(pipeline, GST_STATE_NULL);
    g_print("Deleting pipeline\n");
    gst_object_unref(GST_OBJECT(pipeline));
    g_source_remove(bus_watch_id);
    g_main_loop_unref(loop);
    return 0;
}