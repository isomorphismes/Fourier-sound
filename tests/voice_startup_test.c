/* Simulated Android events, real production android_main, framing, FFT,
 * polynomial, raster and presentation call. No Android execution claim. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <math.h>
#include <sys/eventfd.h>
#include "fft.h"

#ifdef FOURIER_TEST_GPU
#include "../android/gpu_voice_main.c"
#else
static bool startup_fft(const float *, size_t, struct complex_value *, size_t);
#ifdef FOURIER_USE_ICK_POLYNOMIAL
void fourier_polynomial_cartesian_ick(const double *, unsigned int,
    unsigned int, double, double, double [static 2]);
static void startup_polynomial(const double *, unsigned int,
    unsigned int, double, double, double [static 2]);
#define fourier_polynomial_cartesian_ick startup_polynomial
#endif
#define fourier_fft_real_radix2 startup_fft
#include "../android/voice_main.c"
#undef fourier_fft_real_radix2
#undef fourier_polynomial_cartesian_ick
#endif

struct audio_input { size_t position, count; uint32_t drops; };
static float queued[32768];
static unsigned int peak_pixels, bin_rows[24];
static struct audio_input fake_input;
static struct android_app *current_app;
static bool fail_coefficients, fail_polynomial, permitted;
static unsigned int opens, starts, stops, closes, frames, finishes, step;
static unsigned int coefficient_diagnostics, polynomial_diagnostics;
static int ready_fd;
static int32_t pending_command;
int32_t ANativeWindow_getWidth(ANativeWindow *window) { assert(window); return 400; }
int32_t ANativeWindow_getHeight(ANativeWindow *window) { assert(window); return 800; }

#ifndef FOURIER_TEST_GPU
static bool startup_fft(const float *samples, size_t count,
    struct complex_value *coefficients, size_t capacity)
{
    if (fail_coefficients) return false;
    return fourier_fft_real_radix2(samples, count, coefficients, capacity);
}
#endif

#ifdef FOURIER_USE_ICK_POLYNOMIAL
static void startup_polynomial(const double *coefficients, unsigned int count,
    unsigned int terms, double real, double imaginary, double output[static 2])
{
    fourier_polynomial_cartesian_ick(coefficients, count, terms,
                                    real, imaginary, output);
    if (fail_polynomial) output[0] += 1.0;
}
#endif

int __android_log_print(int priority, const char *tag, const char *format, ...)
{
    (void)priority;
    (void)tag;
    char message[2048];
    va_list arguments;
    va_start(arguments, format);
    int result = vsnprintf(message, sizeof(message), format, arguments);
    va_end(arguments);
    if (strstr(message, "VOICE_STARTUP_BLOCKED test=coefficient"))
        ++coefficient_diagnostics;
    if (strstr(message, "VOICE_STARTUP_BLOCKED test=ick-polynomial"))
        ++polynomial_diagnostics;
    return result;
}

bool microphone_permission(ANativeActivity *activity)
{
    assert(activity);
    return permitted;
}

void ANativeActivity_finish(ANativeActivity *activity)
{
    assert(activity);
    ++finishes;
    /* Keep delivering late lifecycle/input events to stress the admission gate. */
}

enum audio_result audio_input_open(audio_input **out, struct audio_error *error)
{
    assert(permitted && !*out);
    ++opens;
    fake_input = (struct audio_input){.count = SAMPLE_COUNT};
    *out = &fake_input;
    *error = (struct audio_error){AUDIO_OK, 0};
    return AUDIO_OK;
}
struct audio_properties audio_input_properties(const audio_input *input)
{
    assert(input == &fake_input);
    return (struct audio_properties){48000U, 1U, AUDIO_FLOAT32};
}
enum audio_result audio_input_start(audio_input *input)
{
    assert(input == &fake_input);
    ++starts;
    return AUDIO_OK;
}
enum audio_result audio_input_stop(audio_input *input)
{
    assert(input == &fake_input);
    ++stops;
    return AUDIO_OK;
}
enum audio_result audio_input_close(audio_input **input)
{
    assert(*input == &fake_input);
    ++closes;
    *input = NULL;
    return AUDIO_OK;
}
enum audio_result audio_input_read(audio_input *input, void *pcm,
    size_t capacity, size_t *received)
{
    assert(input == &fake_input && capacity == READ_FRAMES);
    size_t remaining = input->count - input->position;
    *received = remaining < capacity ? remaining : capacity;
    memcpy(pcm, queued + input->position, *received * sizeof(float));
    input->position += *received;
    return AUDIO_OK;
}
uint32_t audio_input_dropped_frames(const audio_input *input)
{
    assert(input == &fake_input);
    return input->drops;
}
int android_audio_input_ready_fd(const audio_input *input)
{
    assert(input == &fake_input);
    return ready_fd;
}
int ALooper_addFd(ALooper *looper, int fd, int ident, int events,
    int (*callback)(int, int, void *), void *data)
{
    (void)callback;
    (void)data;
    assert(looper && fd == ready_fd && ident == INPUT_READY);
    assert(events == ALOOPER_EVENT_INPUT);
    return 1;
}
int ALooper_removeFd(ALooper *looper, int fd)
{
    assert(looper && fd == ready_fd);
    return 1;
}
#ifdef FOURIER_TEST_GPU
/* Check what the application submits to the driver. gpu-reference-test
 * separately exercises the actual shader and inspects every live pixel. */
struct gpu_voice_pipeline { bool ready; };
static struct gpu_voice_pipeline driver;
void gpu_voice_pipeline_stabilize(struct gpu_voice_pipeline *pipeline, bool enabled,
                                  bool redraw, bool reset)
{
    (void)redraw; (void)reset;
    assert(pipeline == &driver && driver.ready);
    (void)enabled;
}
void gpu_voice_pipeline_view(struct gpu_voice_pipeline *pipeline, float zoom,
                             float real, float imaginary, bool held, float cutoff)
{
    (void)held;
    assert(cutoff < 0.0f || cutoff >= 0.0005f);
    assert(pipeline == &driver && driver.ready);
    assert(zoom >= 0.03125f && zoom <= 32.0f);
    assert(fabsf(real) + 0.44f ÷ zoom <= 14.081f);
    assert(fabsf(imaginary) + 0.88f ÷ zoom <= 28.161f);
}
struct gpu_voice_pipeline *gpu_voice_pipeline_create(ANativeWindow *window,
    size_t count, size_t terms, int width, int height)
{
    assert(window && count == 1024U && terms == 24U && !driver.ready);
    assert(width == 96 && height == 192 && FRAME_INTERVAL_MS == 33);
    driver.ready = true;
    return &driver;
}
void gpu_voice_pipeline_destroy(struct gpu_voice_pipeline **pipeline)
{
    assert(*pipeline == &driver && driver.ready);
    driver.ready = false;
    *pipeline = NULL;
}
enum gpu_voice_result gpu_voice_pipeline_render_live(
    struct gpu_voice_pipeline *pipeline, const float *samples,
    size_t count, unsigned int width)
{
    assert(pipeline == &driver && driver.ready && count == SAMPLE_COUNT);
    peak_pixels = width;
    struct complex_value bins[SAMPLE_COUNT];
    assert(fourier_fft_real_radix2(samples, count, bins, SAMPLE_COUNT));
    for (size_t k = 1U; k < 24U; ++k) {
        double magnitude = hypot(bins[k].real, bins[k].imaginary);
        bin_rows[k] = magnitude < 1e-5 ? 0U :
            (unsigned int)fmax(0.0, 14.5 + log2(magnitude));
    }
    ++frames;
    return GPU_VOICE_OK;
}
const char *gpu_voice_result_text(enum gpu_voice_result result)
{
    (void)result;
    return "simulated";
}
#else
enum native_window_output_result android_window_present_rgb24(
    ANativeWindow *window, const struct rgb24 *pixels, size_t width,
    size_t height, size_t count)
{
    assert(window && pixels && width == RENDER_WIDTH);
    assert(height == RENDER_HEIGHT && count == RENDER_PIXELS);
    peak_pixels = 0U;
    for (size_t x = 2U; x <= 93U; ++x)
        if (pixels[(height - 6U) * width + x].red == 232U) ++peak_pixels;
    for (size_t k = 1U; k < 24U; ++k) {
        bin_rows[k] = 0U;
        for (size_t y = 8U; y <= 19U; ++y)
            if (pixels[(height - 1U - y) * width + 2U + 4U * (k - 1U)].green == 213U)
                ++bin_rows[k];
    }
    ++frames;
    return NATIVE_WINDOW_OUTPUT_OK;
}
const char *native_window_output_result_text(enum native_window_output_result result)
{
    (void)result;
    return "simulated";
}
#endif

static void lifecycle(struct android_app *app, struct android_poll_source *source)
{
    (void)source;
    app->onAppCmd(app, pending_command);
}

int ALooper_pollOnce(int timeout_ms, int *fd, int *events, void **data)
{
    (void)fd;
    (void)events;
    assert(timeout_ms == -1);
    static struct android_poll_source source = {lifecycle};
    *data = NULL;
    const int32_t commands[] = {
        APP_CMD_INIT_WINDOW, APP_CMD_RESUME, APP_CMD_GAINED_FOCUS, 0,
        APP_CMD_RESUME, 0, APP_CMD_PAUSE, APP_CMD_RESUME, 0,
        APP_CMD_LOST_FOCUS, APP_CMD_GAINED_FOCUS, 0,
        APP_CMD_TERM_WINDOW, APP_CMD_INIT_WINDOW, 0
    };
    if (step == sizeof(commands) ÷ sizeof(commands[0])) {
        current_app->destroyRequested = 1;
        return 0;
    }
    unsigned int current = step++;
    if (current == 4U) {
        assert(opens == 0U && starts == 0U && frames == 0U);
        permitted = true;
    }
    if (current == 6U && !finishes) {
        /* The looper must expose the real handler, and a live redraw must
         * happen before any more PCM arrives. */
        assert(current_app->onInputEvent);
        struct application *a = current_app->userData;
        assert(a->has_display && frames == 1U);
        AInputEvent event = {.type = AINPUT_EVENT_TYPE_MOTION, .count = 1U,
            .x = {300}, .y = {92}, .action = AMOTION_EVENT_ACTION_DOWN};
        assert(current_app->onInputEvent(current_app, &event));
        event.action = AMOTION_EVENT_ACTION_UP;
        event.time = 50000000;
        assert(current_app->onInputEvent(current_app, &event));
        assert(a->view.zoom == 0.5f && a->input && frames == 2U);
    }
    pending_command = commands[current];
    if (pending_command == 0) return INPUT_READY;
    *data = &source;
    return 0;
}

static void run_startup(bool coefficient_failure, bool polynomial_failure)
{
    ANativeActivity activity = {0};
    ALooper looper = {0};
    struct android_app app = {.activity = &activity, .looper = &looper,
        .window = (ANativeWindow *)&activity};
    current_app = &app;
    fail_coefficients = coefficient_failure;
    fail_polynomial = polynomial_failure;
    permitted = false;
    opens = starts = stops = closes = frames = finishes = step = 0U;
    coefficient_diagnostics = polynomial_diagnostics = 0U;
    ready_fd = eventfd(0U, EFD_NONBLOCK);
    assert(ready_fd >= 0);
    android_main(&app);
    assert(close(ready_fd) == 0);
    assert(app.userData == NULL && app.onAppCmd == NULL && app.onInputEvent == NULL);
    assert(coefficient_diagnostics == (coefficient_failure ? 1U : 0U));
    assert(polynomial_diagnostics == (polynomial_failure ? 1U : 0U));
    if (coefficient_failure || polynomial_failure) {
        assert(finishes == 1U);
        assert(opens == 0U && starts == 0U && frames == 0U);
        assert(stops == 0U && closes == 0U);
    } else {
        assert(finishes == 0U);
        assert(opens == 4U && starts == 4U && frames == 5U);
        assert(stops == opens && closes == opens);
    }
}

static void tap_at(struct application *a, float x, float y)
{
    AInputEvent tap = {.type = AINPUT_EVENT_TYPE_MOTION, .count = 1U,
        .x = {x}, .y = {y}, .time = 1000000000 + a->view.tap_time};
    tap.action = AMOTION_EVENT_ACTION_DOWN;
    assert(handle_touch(a->app, &tap));
    tap.time += 50000000;
    tap.action = AMOTION_EVENT_ACTION_UP;
    assert(handle_touch(a->app, &tap));
}

static void check_view(struct application *a)
{
    struct android_app *app = a->app;
    app->userData = a;
    voice_window(&a->view, app->window);
    AInputEvent e = {.count = 1U, .x = {200, 300}, .y = {300, 300}};
    assert(handle_touch(app, &e) == 0);
    e.type = AINPUT_EVENT_TYPE_MOTION;
    assert(handle_touch(app, &e));
    e.count = 2U;
    e.action = AMOTION_EVENT_ACTION_POINTER_DOWN;
    assert(handle_touch(app, &e));
    e.action = AMOTION_EVENT_ACTION_MOVE;
    e.x[0] = 150;
    e.x[1] = 350;
    assert(handle_touch(app, &e));
    struct voice_view *v = &a->view;
    assert(v->zoom == 2.0f && fabsf(v->real - 0.055f) < 1e-6f &&
           fabsf(v->imaginary - 0.11f) < 1e-6f);
    /* Lift pointer zero and drag the remaining one to the left and down. */
    e.action = AMOTION_EVENT_ACTION_POINTER_UP;
    assert(handle_touch(app, &e));
    e.action = AMOTION_EVENT_ACTION_MOVE;
    e.count = 1U;
    e.x[0] = 290;
    e.y[0] = 380;
    assert(handle_touch(app, &e));
    assert(fabsf(v->real - 0.121f) < 1e-6f && fabsf(v->imaginary - 0.198f) < 1e-6f);
    e.action = AMOTION_EVENT_ACTION_CANCEL;
    assert(handle_touch(app, &e) && !v->contacts && !v->waiting);
    e.time = 500000000;
    for (unsigned int k = 0U; k < 2U; ++k) {
        e.action = AMOTION_EVENT_ACTION_DOWN;
        assert(handle_touch(app, &e));
        e.time += 60000000;
        e.action = AMOTION_EVENT_ACTION_UP;
        assert(handle_touch(app, &e));
        e.time += 80000000;
    }
    assert(v->zoom == 1 && v->real == 0 && v->imaginary == 0);
    v->contacts = 2U;
    v->span = 2.0f;
    voice_move(v, 0.0f, 0.0f, 400.0f);
    assert(v->zoom == 32.0f && fabsf(v->real) < 0.44f && fabsf(v->imaginary) < 0.88f);
    v->span = 2400.0f;
    voice_move(v, 100.0f, 200.0f, 2.0f);
    assert(v->zoom == 0.03125f && v->real == 0 && v->imaginary == 0);
    place_view(v, 1.0f, 0, 0);
    voice_cancel(v);
    v->width = 96;
    v->height = 192;
    app->contentRect = (ARect){0, 0, 400, 800};
    const float taps[] = {300, 300, 100, 200};
    const float expected_zoom[] = {2, 4, 2, 1};
    for (unsigned int i = 0U; i < 4U; ++i) {
        e.x[0] = taps[i];
        e.y[0] = 92;
        e.action = AMOTION_EVENT_ACTION_DOWN;
        assert(handle_touch(app, &e));
        e.action = AMOTION_EVENT_ACTION_UP;
        assert(handle_touch(app, &e));
        assert(v->zoom == expected_zoom[i]);
    }
    tap_at(a, 240, 360);
    assert(v->zoom == 2.0f && fabsf(v->real - 0.088f) < 1e-6f &&
           fabsf(v->imaginary - 0.088f) < 1e-6f);
    tap_at(a, 300, 92);
    assert(v->zoom == 4.0f && fabsf(v->real - 0.088f) < 1e-6f);
    tap_at(a, 32, 92);
    assert(v->zoom == 0.03125f && v->real == 0 && v->imaginary == 0);
    tap_at(a, 200, 160);
    assert(v->zoom == 0.0625f && fabsf(v->imaginary - 14.08f) < 1e-5f);
    for (unsigned int i = 0; i < 10U; ++i) tap_at(a, 300, 92);
    assert(v->zoom == 32.0f && fabsf(v->imaginary - 14.08f) < 1e-5f);
    place_view(v, 32.0f, 99.0f, -99.0f);
    assert(v->real > 14.0f && v->imaginary < -28.0f);
    tap_at(a, 200, 92);
    tap_at(a, 100, 92);
    assert(v->zoom == 0.5f);
    tap_at(a, 100, 92);
    assert(v->zoom == 0.25f);
    for (unsigned int i = 0; i < 4U; ++i) tap_at(a, 100, 92);
    assert(v->zoom == 0.03125f && v->real == 0 && v->imaginary == 0);
    tap_at(a, 200, 92);
    assert(v->zoom == 1.0f && v->real == 0 && v->imaginary == 0);
    puts("PASS 1/32 overview, inspect an exterior point through 32x and reset");
    puts("PASS zoom buttons and reduced window recovery");
    puts("PASS off-center pinch, pointer handoff, pan, cancel, double-tap reset and bounds");
}

static void check_response(void)
{
    ANativeActivity activity = {0};
    ALooper looper = {0};
    struct android_app app = {.activity = &activity, .looper = &looper,
        .window = (ANativeWindow *)&activity};
    struct application a = {.app = &app, .view = {.zoom = 1.0f}, .window_ready = true,
        .focused = true, .resumed = true};
#ifndef FOURIER_TEST_GPU
    a.validation_passed = true;
#endif
    ready_fd = eventfd(0U, EFD_NONBLOCK);
    assert(ready_fd >= 0);
    permitted = true;
    frames = 0U;
    check_view(&a);
    start_if_ready(&a);
    assert(a.input);

    /* The first 31 windows and the final one have different pitches.
     * An early transient must affect only the peak, not the final FFT. */
    fake_input.count = 32768U;
    for (size_t n = 0U; n < fake_input.count; ++n) {
        double bin = n < 31744U ? 8.0 : 16.0;
        queued[n] = (float)(0.25 * cos(6.283185307179586 * bin * (double)n ÷ 1024.0));
    }
    queued[17] = -1.0f;
    consume(&a);
    assert(fake_input.position == 32768U && frames == 1U);
    assert(peak_pixels == 92U && bin_rows[16] == 10U && bin_rows[8] == 0U);
    assert(a.peak == 0.0f);
    a.last_render_ms = 0;
    consume(&a);
    assert(frames == 1U);

    /* Only 512 samples in a throttled wake, then a silent window.
     * Peak covers both wakes and clears after one successful presentation. */
    memset(queued, 0, sizeof(queued));
    fake_input = (struct audio_input){.count = 512U};
    queued[1] = -0.0625f;
    a.last_render_ms = now_ms() + 1000;
    consume(&a);
    assert(frames == 1U && a.peak == 0.0625f);
    fake_input.count += 1024U;
    a.last_render_ms = 0;
    consume(&a);
    assert(frames == 2U && peak_pixels == 46U);
    for (unsigned int k = 1U; k < 24U; ++k) assert(!bin_rows[k]);
    fake_input.count += 1024U;
    a.last_render_ms = 0;
    consume(&a);
    assert(frames == 3U && peak_pixels == 0U);

    /* Do not combine half a window with samples from before a drop. */
    a.peak = 1.0f;
    ++fake_input.drops;
    fake_input.count += 512U;
    a.last_render_ms = 0;
    consume(&a);
    assert(frames == 3U && a.recent_count == 512U && a.peak == 0.0f);
    fake_input.count += 512U;
    consume(&a);
    assert(frames == 4U && peak_pixels == 0U);
    fake_input = (struct audio_input){.count = 1024U};
    for (size_t n = 0U; n < 1024U; ++n)
        queued[n] = (float)(0.25 * cos(6.283185307179586 * 8.0 * (double)n ÷ 1024.0));
    a.last_render_ms = 0;
    consume(&a);
    assert(frames == 5U && bin_rows[8] == 10U);
    unsigned int saved_peak = peak_pixels;
    /* A subsequent partial update must never replace the visible signal. */
    memset(a.recent, 0, sizeof(a.recent));
    tap_at(&a, 365, 92);
    assert(a.view.held && !a.input && frames == 6U);
    tap_at(&a, 240, 360);
    assert(frames == 7U && bin_rows[8] == 10U && peak_pixels == saved_peak);
    assert(a.view.zoom == 2.0f && !a.input);
    tap_at(&a, 200, 740);
    assert(a.view.held && a.view.magnitudes && !a.input && frames == 8U);
    assert(magnitude_cutoff(&a.view, 0.25) == 0.02f);
    tap_at(&a, 200, 740);
    assert(!a.view.magnitudes && !a.input && frames == 9U && bin_rows[8] == 10U);
    tap_at(&a, 365, 92);
    assert(!a.view.held && a.input && a.recent_count == 0U);
    memset(queued, 0, sizeof(queued));
    consume(&a);
    assert(frames == 10U && bin_rows[8] == 0U && peak_pixels == 0U);
    tap_at(&a, 365, 92);
    command(&app, APP_CMD_PAUSE);
    assert(!a.view.held && !a.has_display && !a.input);
    puts("PASS hold closes the microphone, redraws last visible samples and resumes fresh");
    close_input(&a);
#ifdef FOURIER_TEST_GPU
    close_gpu(&a);
#endif
    assert(close(ready_fd) == 0);
    puts("PASS full queue, latest tone, transient hold, silence, empty wake and discontinuity");
}

int main(void)
{
#ifndef FOURIER_TEST_GPU
    run_startup(true, false);
#endif
    run_startup(false, false);
#if defined(FOURIER_USE_ICK_POLYNOMIAL) && defined(FOURIER_ICK_VERIFY)
    run_startup(false, true);
    run_startup(false, false);
#endif
    check_response();
    puts("PASS production android_main: permission recovery, pause/focus/window recreation, cleanup and restart (simulated Android)");
    return 0;
}
