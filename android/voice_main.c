#define _POSIX_C_SOURCE 200809L
#include <android/log.h>
#include <android_native_app_glue.h>

#include "aaudio_input.h"
#include "complex_field.h"
#include "complex_plot.h"
#include "fft.h"
#include "framing.h"
#include "native_window_output.h"
#include "pcm_block.h"
#include "wegert.h"
#include "charcoal.h"
#include "voice_level.h"
#include "voice_view.h"
#include "voice_controls.h"

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define INPUT_READY (LOOPER_ID_USER + 1)
#define SAMPLE_COUNT 1024U
#define TERM_COUNT 24U
#define READ_FRAMES 512U
#define RENDER_WIDTH 96U
#define RENDER_HEIGHT 192U
#define RENDER_PIXELS (RENDER_WIDTH * RENDER_HEIGHT)
#define FRAME_INTERVAL_MS 50
#define PEAK_COUNT 5U
#define FIELD_X_RADIUS 0.44
#define FIELD_Y_RADIUS 0.88
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "FourierVoice", __VA_ARGS__)

bool microphone_permission(ANativeActivity *activity);

#ifdef FOURIER_USE_ICK_POLYNOMIAL
void fourier_polynomial_cartesian_ick(
    const double *coefficients_cartesian, unsigned int coefficient_count,
    unsigned int term_count, double z_real, double z_imag,
    double output_cartesian[static 2]);
#endif

struct spectral_peak {
    size_t bin;
    double magnitude;
};

struct application {
    struct voice_view view;
    struct android_app *app;
    audio_input *input;
    struct audio_properties properties;
    bool resumed;
    bool focused;
    bool window_ready;
    bool validation_passed;
    float recent[SAMPLE_COUNT];
    float displayed[SAMPLE_COUNT], displayed_peak;
    bool has_display;
    size_t recent_count;
    float peak;
    uint32_t dropped;
    int64_t last_render_ms;
    uint64_t frame_number;
};

#include "voice_capture.h"

static bool near(double actual, double expected, double tolerance)
{
    return fabs(actual - expected) <= tolerance;
}

static bool coefficient_self_test(void)
{
    const double tau = 6.283185307179586476925286766559;
    float samples[SAMPLE_COUNT];
    struct complex_value coefficients[SAMPLE_COUNT];

    for (size_t n = 0U; n < SAMPLE_COUNT; ++n) {
        double phase = tau * (double)n ÷ (double)SAMPLE_COUNT;
        samples[n] = (float)(
            0.1 +
            0.5 * cos(8.0 * phase) +
            0.25 * sin(16.0 * phase)
        );
    }

    bool transformed = fourier_fft_real_radix2(
        samples, SAMPLE_COUNT, coefficients, SAMPLE_COUNT);
    bool passed = transformed &&
        near(coefficients[0].real, 0.1, 2e-6) &&
        near(coefficients[0].imaginary, 0.0, 2e-6) &&
        near(coefficients[8].real, 0.25, 2e-6) &&
        near(coefficients[8].imaginary, 0.0, 2e-6) &&
        near(coefficients[16].real, 0.0, 2e-6) &&
        near(coefficients[16].imaginary, -0.125, 2e-6) &&
        near(coefficients[SAMPLE_COUNT - 8U].real, 0.25, 2e-6) &&
        near(coefficients[SAMPLE_COUNT - 8U].imaginary, 0.0, 2e-6) &&
        near(coefficients[SAMPLE_COUNT - 16U].real, 0.0, 2e-6) &&
        near(coefficients[SAMPLE_COUNT - 16U].imaginary, 0.125, 2e-6);

    if (!transformed) {
        LOG("VOICE_SELF_TEST status=FAIL transform=0");
        return false;
    }

    LOG("VOICE_SELF_TEST status=%s test_rate=48000 samples=%u "
        "bin8_hz=375 c8=(%.9g,%.9g) bin16_hz=750 c16=(%.9g,%.9g)",
        passed ? "PASS" : "FAIL", SAMPLE_COUNT,
        coefficients[8].real, coefficients[8].imaginary,
        coefficients[16].real, coefficients[16].imaginary);
    return passed;
}

static void strongest_positive_bins(
    const struct complex_value *coefficients,
    struct spectral_peak peaks[PEAK_COUNT])
{
    for (size_t index = 0U; index < PEAK_COUNT; ++index)
        peaks[index] = (struct spectral_peak){0U, -1.0};

    for (size_t bin = 1U; bin < SAMPLE_COUNT ÷ 2U; ++bin) {
        double magnitude = hypot(
            coefficients[bin].real, coefficients[bin].imaginary);
        for (size_t position = 0U; position < PEAK_COUNT; ++position) {
            if (magnitude <= peaks[position].magnitude) continue;
            for (size_t shift = PEAK_COUNT - 1U; shift > position; --shift)
                peaks[shift] = peaks[shift - 1U];
            peaks[position] = (struct spectral_peak){bin, magnitude};
            break;
        }
    }
}

static void log_spectrum(
    const struct application *a,
    const struct complex_value *coefficients,
    double input_rms, double framed_rms, uint64_t frame_number)
{
    struct spectral_peak peaks[PEAK_COUNT];
    strongest_positive_bins(coefficients, peaks);

    double frequency[PEAK_COUNT];
    double phase[PEAK_COUNT];
    for (size_t index = 0U; index < PEAK_COUNT; ++index) {
        frequency[index] =
            (double)a->properties.sample_rate *
            (double)peaks[index].bin ÷ (double)SAMPLE_COUNT;
        phase[index] = atan2(
            coefficients[peaks[index].bin].imaginary,
            coefficients[peaks[index].bin].real);
    }

    LOG("VOICE_SPECTRUM frame=%" PRIu64
        " input_rms=%.7g framed_rms=%.7g "
        "p1=%zu:%.3fHz:%.7g:%.5frad "
        "p2=%zu:%.3fHz:%.7g:%.5frad "
        "p3=%zu:%.3fHz:%.7g:%.5frad "
        "p4=%zu:%.3fHz:%.7g:%.5frad "
        "p5=%zu:%.3fHz:%.7g:%.5frad",
        frame_number, input_rms, framed_rms,
        peaks[0].bin, frequency[0], peaks[0].magnitude, phase[0],
        peaks[1].bin, frequency[1], peaks[1].magnitude, phase[1],
        peaks[2].bin, frequency[2], peaks[2].magnitude, phase[2],
        peaks[3].bin, frequency[3], peaks[3].magnitude, phase[3],
        peaks[4].bin, frequency[4], peaks[4].magnitude, phase[4]);
}

#if defined(FOURIER_USE_ICK_POLYNOMIAL) && defined(FOURIER_ICK_VERIFY)
static bool ick_polynomial_self_test(void)
{
    const struct complex_value coefficients[] = {
        {1.0, 0.0},
        {2.0, 3.0},
        {-0.5, 1.0}
    };
    double packed[6];
    for (size_t index = 0U; index < 3U; ++index) {
        packed[index * 2U] = coefficients[index].real;
        packed[index * 2U + 1U] = coefficients[index].imaginary;
    }

    struct complex_value z = {0.25, -0.5};
    struct complex_value reference = fourier_polynomial_value(
        coefficients, 3U, 3U, z);
    double output[2];
    fourier_polynomial_cartesian_ick(
        packed, 3U, 3U, z.real, z.imaginary, output);

    bool passed =
        near(output[0], reference.real, 1e-12) &&
        near(output[1], reference.imaginary, 1e-12);
    LOG("VOICE_ICK_SELF_TEST status=%s got=(%.12g,%.12g) ref=(%.12g,%.12g)",
        passed ? "PASS" : "FAIL",
        output[0], output[1], reference.real, reference.imaginary);
    return passed;
}
#endif

static bool frame_voice_spectrum(const struct application *a,
    struct complex_value coefficients[SAMPLE_COUNT], double *input_rms, double *framed_rms)
{
    float samples[SAMPLE_COUNT];
    memcpy(samples, a->displayed, sizeof(samples));

    if (!fourier_frame_rms(samples, SAMPLE_COUNT, input_rms) ||
        !fourier_frame_remove_mean(samples, SAMPLE_COUNT) ||
        !fourier_frame_apply_hann_periodic(samples, SAMPLE_COUNT) ||
        !fourier_frame_rms(samples, SAMPLE_COUNT, framed_rms))
        return false;

    if (!fourier_fft_real_radix2(
            samples, SAMPLE_COUNT, coefficients, SAMPLE_COUNT))
        return false;
    coefficients[0] = (struct complex_value){0.0, 0.0};
    return true;
}

#ifdef FOURIER_USE_ICK_POLYNOMIAL
static struct complex_value evaluate_ick_polynomial(const void *state, struct complex_value point)
{
    double output[2];
    fourier_polynomial_cartesian_ick(state, TERM_COUNT, TERM_COUNT,
                                    point.real, point.imaginary, output);
    return (struct complex_value){output[0], output[1]};
}
#endif

static bool render_spectral_field(const struct complex_value coefficients[TERM_COUNT],
                                   const struct voice_view *view,
                                   struct rgb24 pixels[RENDER_PIXELS])
{
#ifdef FOURIER_USE_ICK_POLYNOMIAL
    double packed_coefficients[TERM_COUNT * 2U];
    for (size_t index = 0U; index < TERM_COUNT; ++index) {
        packed_coefficients[index * 2U] = coefficients[index].real;
        packed_coefficients[index * 2U + 1U] = coefficients[index].imaginary;
    }
    struct complex_mapping mapping = {packed_coefficients, evaluate_ick_polynomial};
#else
    struct fourier_polynomial polynomial = {coefficients, TERM_COUNT, TERM_COUNT};
    struct complex_mapping mapping = {&polynomial, fourier_polynomial_evaluate};
#endif
    struct complex_plot_domain domain = {FIELD_X_RADIUS ÷ view->zoom,
        FIELD_Y_RADIUS ÷ view->zoom, RENDER_WIDTH, RENDER_HEIGHT};
    struct complex_value center = {view->real, view->imaginary};
    return complex_plot_raster_at(mapping, domain, center, pixels, RENDER_PIXELS);
}

static struct rgb24 meter_color(uint32_t argb)
{
    return (struct rgb24){(uint8_t)(argb >> 16), (uint8_t)(argb >> 8), (uint8_t)argb};
}

/* Same coordinates as the live shader, measured from the lower left.
 * With a normalized FFT and periodic Hann, a bin-centered cosine of
 * amplitude A contributes A/4 to its positive-frequency bin. */
static void draw_voice_levels(struct rgb24 *pixels,
                              const struct complex_value *coefficients,
                              unsigned int peak_width, bool magnitudes)
{
    _Static_assert(RENDER_WIDTH == 96U && RENDER_HEIGHT == 192U &&
                   TERM_COUNT == 24U, "live meter geometry");
    const struct rgb24 background = meter_color(CHARCOAL_BACKGROUND);
    const struct rgb24 spectrum = magnitudes ?
        (struct rgb24){114, 186, 255} : meter_color(CHARCOAL_SUCCESS);
    const struct rgb24 peak = meter_color(CHARCOAL_WARNING);
    const struct rgb24 track = magnitudes ?
        (struct rgb24){42, 76, 115} : meter_color(CHARCOAL_BORDER);
    for (size_t y = 4U; y <= 21U; ++y) {
        struct rgb24 *row = pixels + (RENDER_HEIGHT - 1U - y) * RENDER_WIDTH;
        for (size_t x = 1U; x <= 94U; ++x) row[x] = background;
        if (y == 5U || y == 6U)
            for (size_t x = 0U; x < 92U; ++x)
                row[2U + x] = x < peak_width ? peak : track;
    }
    for (size_t bin = 1U; bin < TERM_COUNT; ++bin) {
        struct complex_value c = coefficients[bin];
        float amplitude = 4.0f * hypotf((float)c.real, (float)c.imaginary);
        float rows = floorf(12.5f + log2f(fmaxf(0x1p-12f, amplitude)));
        size_t height = (size_t)fminf(12.0f, rows);
        size_t x = 2U + 4U * (bin - 1U);
        for (size_t y = 8U; y < 8U + height; ++y) {
            struct rgb24 *row = pixels + (RENDER_HEIGHT - 1U - y) * RENDER_WIDTH;
            row[x] = row[x + 1U] = row[x + 2U] = spectrum;
        }
    }
}

/* On AArch64, ICK emits a sign-extended MOVI byte for gray 244
 * that the NDK assembler rejects. Limit scalar stores to this overlay. */
#if defined(__aarch64__) && defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("no-tree-vectorize"), noinline))
#endif
static void draw_zoom_controls(struct rgb24 *pixels, const struct voice_view *view)
{
    uint32_t bits[48];
    voice_control_bits(view->zoom, view->held, bits);
    for (unsigned int y = 0U; y < 16U; ++y)
        for (unsigned int x = 0U; x < 96U; ++x) {
            uint8_t gray = (uint8_t)voice_control_gray(bits, x, y);
            pixels[(14U + y) * RENDER_WIDTH + x] = (struct rgb24){gray, gray, gray};
        }
}

static void select_strong_magnitudes(struct complex_value *terms, float cutoff)
{
    for (size_t k = 1U; k < TERM_COUNT; ++k) {
        float amplitude = hypotf((float)terms[k].real, (float)terms[k].imaginary);
        terms[k] = (struct complex_value){amplitude >= cutoff ? amplitude : 0.0f, 0.0};
    }
}

static bool render_voice(struct application *a)
{
    if (!a->validation_passed) return false;
    struct complex_value coefficients[SAMPLE_COUNT];
    double input_rms, framed_rms;
    if (!frame_voice_spectrum(a, coefficients, &input_rms, &framed_rms)) return false;
    uint64_t frame_number = a->frame_number + 1U;
    if (frame_number == 1U || frame_number % 20U == 0U)
        log_spectrum(a, coefficients, input_rms, framed_rms, frame_number);
    struct rgb24 pixels[RENDER_PIXELS];
    struct complex_value terms[TERM_COUNT];
    memcpy(terms, coefficients, sizeof(terms));
    if (a->view.magnitudes)
        select_strong_magnitudes(terms, magnitude_cutoff(&a->view, framed_rms));
    if (!render_spectral_field(terms, &a->view, pixels)) return false;
    draw_voice_levels(pixels, coefficients, voice_peak_width(a->displayed_peak),
                      a->view.magnitudes);
    draw_zoom_controls(pixels, &a->view);

    enum native_window_output_result result = android_window_present_rgb24(
        a->app->window, pixels, RENDER_WIDTH, RENDER_HEIGHT, RENDER_PIXELS);
    if (result != NATIVE_WINDOW_OUTPUT_OK) {
        LOG("VOICE_DISPLAY_ERROR %s", native_window_output_result_text(result));
        return false;
    }

    a->frame_number = frame_number;
    if (a->frame_number == 1U || a->frame_number % 20U == 0U) {
        LOG("VOICE_FRAME number=%" PRIu64
            " rate=%u samples=%u window_ms=%.3f terms=%u size=%ux%u "
            "field_x=%.5f field_y=%.5f field_max_radius=%.6f",
            a->frame_number, a->properties.sample_rate, SAMPLE_COUNT,
            1000.0 * (double)SAMPLE_COUNT ÷ (double)a->properties.sample_rate,
            TERM_COUNT, RENDER_WIDTH, RENDER_HEIGHT,
            FIELD_X_RADIUS ÷ a->view.zoom, FIELD_Y_RADIUS ÷ a->view.zoom,
            hypot(fabs(a->view.real) + FIELD_X_RADIUS ÷ a->view.zoom,
                           fabs(a->view.imaginary) + FIELD_Y_RADIUS ÷ a->view.zoom));
    }
    return true;
}

static void start_if_ready(struct application *a)
{
    if (!a->validation_passed || !a->resumed || !a->focused ||
        !a->window_ready || a->input || a->view.held) return;
    if (!microphone_permission(a->app->activity)) {
        LOG("VOICE_PERMISSION microphone permission required");
        return;
    }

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
        "window_ms=%.3f render=%ux%u interval_ms=%d terms=%u "
        "field_max_radius=%.6f noise_gate=none",
        a->properties.sample_rate, a->properties.channels,
        a->properties.format == AUDIO_FLOAT32 ? "float32" : "signed16",
        SAMPLE_COUNT,
        1000.0 * (double)SAMPLE_COUNT ÷ (double)a->properties.sample_rate,
        RENDER_WIDTH, RENDER_HEIGHT, FRAME_INTERVAL_MS, TERM_COUNT,
        hypot(fabs(a->view.real) + FIELD_X_RADIUS ÷ a->view.zoom,
              fabs(a->view.imaginary) + FIELD_Y_RADIUS ÷ a->view.zoom));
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
    if (!a->validation_passed || !a->input) return;
    consume_capture(a);
}

void android_main(struct android_app *app)
{
    struct application a = {.app = app, .view = {.zoom = 0.25f}};
    app->userData = &a;
    app->onAppCmd = command;
    app->onInputEvent = handle_touch;

    LOG("VOICE_APP started");
    a.validation_passed = coefficient_self_test();
    if (!a.validation_passed)
        LOG("VOICE_STARTUP_BLOCKED test=coefficient");
#ifdef FOURIER_USE_ICK_POLYNOMIAL
#ifdef FOURIER_ICK_VERIFY
    if (!ick_polynomial_self_test()) {
        a.validation_passed = false;
        LOG("VOICE_STARTUP_BLOCKED test=ick-polynomial");
    }
#endif
    LOG("VOICE_COMPILER_PATH application_c=ICK polynomial_leaf=ICK armv7-a32 platform_link=Android-NDK");
#else
    LOG("VOICE_COMPILER_PATH application_c=ICK polynomial=ICK platform_link=Android-NDK");
#endif

    if (!a.validation_passed) {
        LOG("VOICE_STARTUP status=FAIL microphone=blocked frames=blocked");
        ANativeActivity_finish(app->activity);
    } else {
        LOG("VOICE_STARTUP status=PASS");
    }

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
    app->onAppCmd = NULL;
    app->onInputEvent = NULL;
    app->userData = NULL;
    LOG("VOICE_APP stopped");
}
