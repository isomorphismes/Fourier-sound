#define _POSIX_C_SOURCE 200809L
#include <android/log.h>
#include <android_native_app_glue.h>

#include "aaudio_input.h"
#include "framing.h"
#include "gpu_voice_pipeline.h"
#include "voice_level.h"
#define VOICE_STABLE_DISPLAY 1
#include "voice_view.h"
#include "pcm_block.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define INPUT_READY (LOOPER_ID_USER + 1)
#define SAMPLE_COUNT 1024U
#define TERM_COUNT 24U
#define READ_FRAMES 512U
#define RENDER_WIDTH 96
#define RENDER_HEIGHT 192
#define FRAME_INTERVAL_MS 33
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "FourierVoice", __VA_ARGS__)

bool microphone_permission(ANativeActivity *activity);

struct application {
    struct voice_view view;
    struct android_app *app;
    audio_input *input;
    struct gpu_voice_pipeline *gpu;
    struct audio_properties properties;
    bool resumed;
    bool focused;
    bool window_ready;
    float recent[SAMPLE_COUNT];
    float displayed[SAMPLE_COUNT], displayed_peak;
    bool has_display, redraw;
    size_t recent_count;
    float peak;
    uint32_t dropped;
    int64_t last_render_ms;
    uint64_t frame_number;
};

#include "voice_capture.h"

static void close_gpu(struct application *a)
{
    if (!a->gpu) return;
    gpu_voice_pipeline_destroy(&a->gpu);
    LOG("VOICE_GPU_CLOSE");
}

static bool prepare_gpu(struct application *a)
{
    if (a->gpu) return true;
    if (!a->window_ready || !a->app->window) return false;

    a->gpu = gpu_voice_pipeline_create(
        a->app->window, SAMPLE_COUNT, TERM_COUNT,
        RENDER_WIDTH, RENDER_HEIGHT);
    if (!a->gpu) {
        LOG("VOICE_GPU_CREATE_ERROR");
        return false;
    }
    LOG("VOICE_GPU_PATH fft=compute-shader spectrum=SSBO "
        "renderer=fragment-shader spectrum_readback=none");
    return true;
}

static bool render_voice(struct application *a)
{
    float samples[SAMPLE_COUNT];
    memcpy(samples, a->displayed, sizeof(samples));

    double input_rms = 0.0;
    double framed_rms = 0.0;
    if (!fourier_frame_rms(samples, SAMPLE_COUNT, &input_rms) ||
        !fourier_frame_remove_mean(samples, SAMPLE_COUNT) ||
        !fourier_frame_apply_hann_periodic(samples, SAMPLE_COUNT) ||
        !fourier_frame_rms(samples, SAMPLE_COUNT, &framed_rms))
        return false;

    if (!prepare_gpu(a)) return false;
    bool filtered = !a->view.raw && !a->view.magnitudes;
    gpu_voice_pipeline_stabilize(a->gpu, filtered, a->redraw,
                                 !a->has_display || (!a->redraw && !filtered));
    gpu_voice_pipeline_view(a->gpu, a->view.zoom, a->view.real, a->view.imaginary,
                            a->view.held, magnitude_cutoff(&a->view, framed_rms));
    enum gpu_voice_result result =
        gpu_voice_pipeline_render_live(a->gpu, samples, SAMPLE_COUNT,
                                       voice_peak_width(a->displayed_peak));
    if (result != GPU_VOICE_OK) {
        LOG("VOICE_GPU_RENDER_ERROR %s", gpu_voice_result_text(result));
        close_gpu(a);
        return false;
    }

    ++a->frame_number;
    LOG("VOICE_FRAME number=%" PRIu64
        " rate=%u samples=%u window_ms=%.3f terms=%u "
        "logical_size=%dx%d input_rms=%.7g framed_rms=%.7g "
        "spectrum_readback=none",
        a->frame_number, a->properties.sample_rate, SAMPLE_COUNT,
        1000.0 * (double)SAMPLE_COUNT ÷ (double)a->properties.sample_rate,
        TERM_COUNT, RENDER_WIDTH, RENDER_HEIGHT, input_rms, framed_rms);
    return true;
}

static void start_if_ready(struct application *a)
{
    if (!a->resumed || !a->focused || !a->window_ready || a->input || a->view.held) return;
    if (!microphone_permission(a->app->activity)) {
        LOG("VOICE_PERMISSION microphone permission required");
        return;
    }
    if (!prepare_gpu(a)) return;

    struct audio_error error;
    enum audio_result result = audio_input_open(&a->input, &error);
    if (result != AUDIO_OK) {
        LOG("VOICE_MIC_OPEN_ERROR %s native_error=%d",
            audio_result_text(result), error.native_code);
        return;
    }

    a->properties = audio_input_properties(a->input);
    if (ALooper_addFd(a->app->looper,
                      android_audio_input_ready_fd(a->input),
                      INPUT_READY, ALOOPER_EVENT_INPUT, NULL, NULL) < 0) {
        LOG("VOICE_READINESS_ERROR");
        close_input(a);
        return;
    }

    result = audio_input_start(a->input);
    if (result != AUDIO_OK) {
        LOG("VOICE_MIC_START_ERROR %s", audio_result_text(result));
        close_input(a);
        return;
    }

    reset_capture(a);
    LOG("VOICE_STARTED rate=%u channels=%u format=%s samples=%u "
        "window_ms=%.3f render=%dx%d interval_ms=%d terms=%u "
        "fft=gpu-radix2 wegert=gpu spectrum_readback=none",
        a->properties.sample_rate, a->properties.channels,
        a->properties.format == AUDIO_FLOAT32 ? "float32" : "signed16",
        SAMPLE_COUNT,
        1000.0 * (double)SAMPLE_COUNT ÷ (double)a->properties.sample_rate,
        RENDER_WIDTH, RENDER_HEIGHT, FRAME_INTERVAL_MS, TERM_COUNT);
}

static void command(struct android_app *app, int32_t code)
{
    struct application *a = app->userData;
    switch (code) {
    case APP_CMD_INIT_WINDOW:
        voice_window(&a->view, app->window);
        a->window_ready = true;
        start_if_ready(a);
        break;
    case APP_CMD_TERM_WINDOW:
        release_display(a);
        a->window_ready = false;
        close_input(a);
        close_gpu(a);
        break;
    case APP_CMD_RESUME:
        a->resumed = true;
        start_if_ready(a);
        break;
    case APP_CMD_GAINED_FOCUS:
        a->focused = true;
        start_if_ready(a);
        break;
    case APP_CMD_LOST_FOCUS:
        release_display(a);
        a->focused = false;
        close_input(a);
        break;
    case APP_CMD_PAUSE:
        release_display(a);
        a->resumed = false;
        close_input(a);
        break;
    default:
        break;
    }
}

static void consume(struct application *a)
{
    if (!a->input) return;
    consume_capture(a);
}

void android_main(struct android_app *app)
{
    struct application a = {.app = app, .view = {.zoom = 0.25f}};
    app->userData = &a;
    app->onAppCmd = command;
    app->onInputEvent = handle_touch;

    LOG("VOICE_APP started path=gpu-resident version=14 display=peak-relative");
    while (!app->destroyRequested) {
        struct android_poll_source *source = NULL;
        int ident = ALooper_pollOnce(-1, NULL, NULL, (void **)&source);
        if (source) source->process(app, source);
        if (app->destroyRequested) break;
        if (ident == INPUT_READY) consume(&a);
        if (ident == ALOOPER_POLL_ERROR) {
            LOG("VOICE_LOOPER_ERROR");
            break;
        }
    }

    close_input(&a);
    close_gpu(&a);
    app->onAppCmd ← NULL;
    app->onInputEvent = NULL;
    app->userData ← NULL;
    LOG("VOICE_APP stopped");
}
