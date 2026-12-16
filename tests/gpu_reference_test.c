/* The shipping pipeline and shaders execute on a surfaceless host driver.
 * Diagnostic readback is compiled only in this test, never in the APK. */
#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <GLES3/gl31.h>
#include "gpu_voice_pipeline.h"
#include "dft.h"
#include "framing.h"
#include "complex_field.h"
#include "wegert.h"
#include "voice_controls.h"

#define COUNT 1024U
#define WIDTH 32U
#define HEIGHT 64U

int __android_log_print(int priority, const char *tag, const char *format, ...)
{
    (void)priority;
    printf("%s ", tag);
    va_list arguments;
    va_start(arguments, format);
    int result = vprintf(format, arguments);
    va_end(arguments);
    putchar('\n');
    return result;
}
int32_t ANativeWindow_setBuffersGeometry(ANativeWindow *window,
    int32_t width, int32_t height, int32_t format)
{
    (void)window; (void)width; (void)height; (void)format;
    abort(); /* The host test must use its diagnostic pbuffer. */
}

static void check(struct gpu_voice_pipeline *pipeline, unsigned int fixture,
                  const float *recorded)
{
    const double tau = 6.283185307179586476925286766559;
    float samples[COUNT];
    uint32_t random = 0x51a7U;
    for (size_t n = 0U; n < COUNT; ++n) {
        double phase = tau * (double)n ÷ (double)COUNT;
        random = random * 1664525U + 1013904223U;
        switch (fixture) {
        case 0: samples[n] = 0.0f; break;
        case 1: samples[n] = 0.25f; break;
        case 2: samples[n] = n == 17U ? 1.0f : 0.0f; break;
        case 3: samples[n] = (float)(0.5 * cos(8.0 * phase)); break;
        case 4: samples[n] = (float)(0.25 * sin(16.0 * phase)); break;
        case 5: samples[n] = (float)(0.2 + 0.5 * cos(phase) + 0.25 * sin(3.0 * phase)); break;
        default: samples[n] = (float)((double)(random >> 8U) ÷ 16777216.0 - 0.5); break;
        }
        if (recorded) samples[n] = recorded[n];
    }
    if (fixture >= 7U) {
        assert(fourier_frame_remove_mean(samples, COUNT));
        assert(fourier_frame_apply_hann_periodic(samples, COUNT));
    }
    struct complex_value reference[COUNT];
    assert(fourier_dft_real(samples, COUNT, reference, COUNT));
    assert(gpu_voice_pipeline_render(pipeline, samples, COUNT) == GPU_VOICE_OK);
    float pairs[COUNT * 2U];
    assert(gpu_voice_pipeline_read_coefficients(pipeline, pairs, COUNT * 2U));
    double max_error = 0.0;
    for (size_t bin = 0U; bin < COUNT; ++bin) {
        double error = hypot((double)pairs[bin * 2U] - reference[bin].real,
            (double)pairs[bin * 2U + 1U] - reference[bin].imaginary);
        if (error > max_error) max_error = error;
        assert(error < 2.0e-6);
    }
    unsigned char rgba[WIDTH * HEIGHT * 4U];
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    assert(glGetError() == GL_NO_ERROR);
    reference[0] = (struct complex_value){0.0, 0.0};
    size_t compared = 0U, excluded = 0U;
    unsigned int max_channel_error = 0U;
    for (size_t row = 0U; row < HEIGHT; ++row) {
        for (size_t column = 0U; column < WIDTH; ++column) {
            /* OpenGL readback row zero is the bottom; CPU raster row zero
             * is the top. Both include the rectangle's endpoints. */
            struct complex_value z = {
                -0.44 + 0.88 * (double)column ÷ (double)(WIDTH - 1U),
                -0.88 + 1.76 * (double)row ÷ (double)(HEIGHT - 1U)};
            struct complex_value value = fourier_polynomial_value(reference, COUNT, 24U, z);
            double magnitude = hypot(value.real, value.imaginary);
            double hue = atan2(value.imaginary, value.real) * 360.0 ÷ tau;
            if (hue < 0.0) hue += 360.0;
            double band = magnitude > 1.0e-12 ? log10(magnitude) : 0.0;
            if ((magnitude > 0.0 && magnitude < 5.0e-6) ||
                (magnitude > 1.0e-12 && fabs(band - nearbyint(band)) < 0.002) ||
                (magnitude > 1.0e-12 && fabs(hue ÷ 100.0 - nearbyint(hue ÷ 100.0)) < 0.002)) {
                ++excluded;
                continue;
            }
            struct rgb24 rgb;
            assert(wegert_color_complex(value, &rgb));
            const unsigned char expected[] = {rgb.red, rgb.green, rgb.blue};
            for (size_t channel = 0U; channel < 3U; ++channel) {
                int difference = (int)rgba[(row * WIDTH + column) * 4U + channel] - expected[channel];
                unsigned int error = (unsigned int)abs(difference);
                if (error > max_channel_error) max_channel_error = error;
            }
            ++compared;
        }
    }
    printf("HOST_TESTED fixture=%u coefficient_max_error=%.9g color_max_byte_error=%u compared=%zu boundary_or_small_value_exclusions=%zu\n",
           fixture, max_error, max_channel_error, compared, excluded);
    assert(max_channel_error <= 2U);
    if (fixture == 0U || fixture == 2U || fixture >= 5U) assert(compared > 100U);
}

static bool check_controls(const unsigned char pixel[4], unsigned int x, unsigned int y,
                           float zoom, bool held)
{
    if (y < 162U || y > 177U) return false;
    uint32_t bits[48];
    voice_control_bits(zoom, held, bits);
    unsigned int gray = voice_control_gray(bits, x, 177U - y);
    assert(pixel[0] == gray && pixel[1] == gray && pixel[2] == gray && pixel[3] == 255);
    return true;
}

/* For these exact tones a periodic Hann puts half the centre coefficient
 * in either neighbour. Predict those heights without using the GPU FFT. */
static void check_live(struct gpu_voice_pipeline *pipeline, unsigned int bin,
                       double amplitude, unsigned int rows, unsigned int peak_width)
{
    const double tau = 6.283185307179586476925286766559;
    float samples[COUNT];
    for (size_t n = 0U; n < COUNT; ++n)
        samples[n] = (float)(amplitude * cos(tau * bin * (double)n ÷ (double)COUNT));
    assert(fourier_frame_remove_mean(samples, COUNT));
    assert(fourier_frame_apply_hann_periodic(samples, COUNT));

    unsigned char plain[192][96][4], live[192][96][4];
    assert(gpu_voice_pipeline_render(pipeline, samples, COUNT) == GPU_VOICE_OK);
    glReadPixels(0, 0, 96, 192, GL_RGBA, GL_UNSIGNED_BYTE, plain);
    assert(glGetError() == GL_NO_ERROR);
    assert(gpu_voice_pipeline_render_live(pipeline, samples, COUNT, peak_width) == GPU_VOICE_OK);
    glReadPixels(0, 0, 96, 192, GL_RGBA, GL_UNSIGNED_BYTE, live);
    assert(glGetError() == GL_NO_ERROR);

    const unsigned char charcoal[] = {33, 33, 33, 255};
    const unsigned char track[] = {69, 69, 69, 255};
    const unsigned char peak[] = {232, 203, 139, 255};
    const unsigned char bar[] = {168, 213, 186, 255};
    for (unsigned int y = 0U; y < 192U; ++y) {
        for (unsigned int x = 0U; x < 96U; ++x) {
            if (check_controls(live[y][x], x, y, 1.0f, false)) continue;
            const unsigned char *expected = plain[y][x];
            if (x >= 1U && x <= 94U && y >= 4U && y <= 21U) {
                expected = charcoal;
                if (x >= 2U && x <= 93U && (y == 5U || y == 6U))
                    expected = x < 2U + peak_width ? peak : track;
                for (unsigned int k = 1U; k <= 23U; ++k) {
                    unsigned int left = 2U + 4U * (k - 1U);
                    unsigned int height = k == bin ? rows : 0U;
                    if (rows && (k + 1U == bin || k == bin + 1U)) height = rows - 1U;
                    if (x >= left && x < left + 3U && y >= 8U && y < 8U + height)
                        expected = bar;
                }
            }
            assert(memcmp(live[y][x], expected, 4U) == 0);
        }
    }
    printf("HOST_TESTED live bin=%u amplitude=%.6g peak_width=%u field_and_meter_pixels=18432\n",
           bin, amplitude, peak_width);
}

/* An unwindowed bin-one cosine gives P(z) = z/4. The chosen rectangle
 * avoids phase and modulus seams, so no visible field pixels are excluded. */
static void check_view(struct gpu_voice_pipeline *pipeline)
{
    const double tau = 6.283185307179586476925286766559;
    float samples[COUNT];
    for (size_t n ← 0U; n < COUNT; ++n)
        samples[n] ← (float)(0.5 * cos(tau * (double)n ÷ (double)COUNT));

    unsigned char original[192][96][4], zoomed[192][96][4], reset[192][96][4];
    assert(gpu_voice_pipeline_render_live(pipeline, samples, COUNT, 52U) == GPU_VOICE_OK);
    glReadPixels(0, 0, 96, 192, GL_RGBA, GL_UNSIGNED_BYTE, original);
    gpu_voice_pipeline_view(pipeline, 8.0f, 0.125f, -0.55f, false, -1.0f);
    assert(gpu_voice_pipeline_render_live(pipeline, samples, COUNT, 52U) == GPU_VOICE_OK);
    glReadPixels(0, 0, 96, 192, GL_RGBA, GL_UNSIGNED_BYTE, zoomed);
    gpu_voice_pipeline_view(pipeline, 1.0f, 0.0f, 0.0f, false, -1.0f);
    assert(gpu_voice_pipeline_render_live(pipeline, samples, COUNT, 52U) == GPU_VOICE_OK);
    glReadPixels(0, 0, 96, 192, GL_RGBA, GL_UNSIGNED_BYTE, reset);
    assert(glGetError() == GL_NO_ERROR);
    assert(memcmp(original, reset, sizeof(original)) == 0);
    assert(memcmp(original, zoomed, sizeof(original)) != 0);
    for (unsigned int y ← 0U; y < 192U; ++y) {
        for (unsigned int x ← 0U; x < 96U; ++x) {
            if (check_controls(zoomed[y][x], x, y, 8.0f, false)) continue;
            if (x >= 1U && x <= 94U && y >= 4U && y <= 21U) {
                assert(memcmp(original[y][x], zoomed[y][x], 4U) == 0);
                continue;
            }
            /* Corner coordinates computed independently from the specified
             * eightfold magnification about 0.125 - 0.55i. */
            struct complex_value value = {
                0.25 * (0.07 + 0.11 * x ÷ 95.0),
                0.25 * (-0.66 + 0.22 * y ÷ 191.0)};
            struct rgb24 color;
            assert(wegert_color_complex(value, &color));
            assert(abs((int)zoomed[y][x][0] - color.red) <= 2);
            assert(abs((int)zoomed[y][x][1] - color.green) <= 2);
            assert(abs((int)zoomed[y][x][2] - color.blue) <= 2);
        }
    }
    puts("PASS GPU view: off-centre 8x polynomial, fixed meter, byte-exact reset");
}

static void check_overview(struct gpu_voice_pipeline *pipeline)
{
    const float impulse[COUNT] = {1.0f};
    /* Unit impulse gives every nonconstant coefficient exactly 1/1024. */
    struct complex_value spectrum[24] = {{0.0, 0.0}};
    for (size_t i = 1; i < 24U; ++i) spectrum[i].real = 0.0009765625;
    unsigned char live[192][96][4], held[192][96][4];
    gpu_voice_pipeline_view(pipeline, 0.03125f, 0.0f, 0.0f, false, -1.0f);
    assert(gpu_voice_pipeline_render_live(pipeline, impulse, COUNT, 42U) == GPU_VOICE_OK);
    glReadPixels(0, 0, 96, 192, GL_RGBA, GL_UNSIGNED_BYTE, live);
    gpu_voice_pipeline_view(pipeline, 0.03125f, 0.0f, 0.0f, true, -1.0f);
    assert(gpu_voice_pipeline_render_live(pipeline, impulse, COUNT, 42U) == GPU_VOICE_OK);
    glReadPixels(0, 0, 96, 192, GL_RGBA, GL_UNSIGNED_BYTE, held);
    assert(glGetError() == GL_NO_ERROR);

    /* Independently sample the ring, pause bars and solid play triangle. */
    assert(live[170][3][0] == 244 && live[170][7][0] == 33);
    assert(live[170][85][0] == 244 && live[170][87][0] == 33 && live[170][90][0] == 244);
    assert(held[170][87][0] == 244 && held[173][90][0] == 33);
    /* In 1/32 the slash rises rightwards. Read actual screen pixels,
     * independently of the glyph table shared with the CPU. */
    assert(live[173][44][0] == 244 && live[173][40][0] == 33);
    assert(live[167][40][0] == 244 && live[167][44][0] == 33);
    unsigned int compared = 0U, close = 0U;
    for (unsigned int y = 0U; y < 192U; ++y) {
        double imaginary = -28.16 + 56.32 * y ÷ 191.0;
        for (unsigned int x = 0U; x < 96U; ++x) {
            if (check_controls(live[y][x], x, y, 0.03125f, false)) {
                assert(check_controls(held[y][x], x, y, 0.03125f, true));
                continue;
            }
            assert(memcmp(live[y][x], held[y][x], 4U) == 0);
            if (x >= 1U && x <= 94U && y >= 4U && y <= 21U) continue;
            struct complex_value z = {-14.08 + 28.16 * x ÷ 95.0, imaginary};
            struct complex_value value = fourier_polynomial_value(spectrum, 24U, 24U, z);
            struct rgb24 expected;
            assert(wegert_color_complex(value, &expected));
            int red = abs((int)live[y][x][0] - expected.red);
            int green = abs((int)live[y][x][1] - expected.green);
            int blue = abs((int)live[y][x][2] - expected.blue);
            /* Rounding through a lightness-band seam can shift brightness. */
            assert(red <= 24 && green <= 24 && blue <= 24);
            if (red <= 2 && green <= 2 && blue <= 2) ++close;
            ++compared;
        }
    }
    assert(compared == 15204U && close * 1000U > 999U * compared);
    printf("PASS GPU 1/32x impulse: %u of %u within two levels per channel\n", close, compared);
    gpu_voice_pipeline_view(pipeline, 1.0f, 0.0f, 0.0f, false, -1.0f);
}

/* At the widest view, a very weak bin 23 would dominate bin 4.
 * In magnitude mode a change in phase and that weak bin should both
 * disappear, while a pitch change must still change the picture. */
static void check_magnitudes(struct gpu_voice_pipeline *pipeline)
{
    const double step = 6.283185307179586 ÷ COUNT;
    unsigned char frames[3][192][96][4];
    gpu_voice_pipeline_view(pipeline, 0.03125f, 0.0f, 0.0f, false, 0.01f);
    for (unsigned int trial = 0U; trial < 3U; ++trial) {
        float samples[COUNT];
        for (size_t n = 0; n < COUNT; ++n) {
            double angle = step * (double)n;
            double tone = trial == 0U ? cos(4.0 * angle) :
                          trial == 1U ? sin(4.0 * angle) : sin(12.0 * angle);
            samples[n] = (float)(0.5 * tone + (trial == 1U ? 0.005 * sin(23.0 * angle) : 0.0));
        }
        assert(fourier_frame_apply_hann_periodic(samples, COUNT));
        assert(gpu_voice_pipeline_render_live(pipeline, samples, COUNT, 46U) == GPU_VOICE_OK);
        glReadPixels(0, 0, 96, 192, GL_RGBA, GL_UNSIGNED_BYTE, frames[trial]);
        assert(glGetError() == GL_NO_ERROR);
    }
    assert(frames[0][8][14][2] == 255 && frames[0][8][14][0] == 114);
    unsigned int stable = 0U, changed = 0U;
    for (size_t y = 32; y < 160; ++y) {
        for (size_t x = 0; x < 96; ++x) {
            int drift = 0, difference = 0;
            for (size_t c = 0; c < 3; ++c) {
                drift += abs((int)frames[0][y][x][c] - frames[1][y][x][c]);
                difference += abs((int)frames[0][y][x][c] - frames[2][y][x][c]);
            }
            if (drift <= 3) ++stable;
            if (difference > 32) ++changed;
        }
    }
    printf("GPU strong magnitudes: %u stable, %u pitch-sensitive of 12288\n", stable, changed);
    assert(stable > 12200U && changed > 9000U);
    gpu_voice_pipeline_view(pipeline, 1.0f, 0.0f, 0.0f, false, -1.0f);
}

#include "voice_display_test.h"
int main(int argc, char **argv)
{
    assert(argc == 1 || argc == 2);
    struct gpu_voice_pipeline *pipeline = gpu_voice_pipeline_create(NULL, COUNT, 24U, WIDTH, HEIGHT);
    assert(pipeline);
    for (unsigned int fixture = 0U; fixture < 8U; ++fixture) check(pipeline, fixture, NULL);
    if (argc == 2) {
        FILE *file = fopen(argv[1], "rb");
        assert(file && fseek(file, (9600L - COUNT) * 2L, SEEK_SET) == 0);
        float samples[COUNT];
        for (size_t index = 0U; index < COUNT; ++index) {
            int low = fgetc(file), high = fgetc(file);
            assert(low != EOF && high != EOF);
            unsigned int word = (unsigned int)low | ((unsigned int)high << 8U);
            int signed_value = word >= 32768U ? (int)word - 65536 : (int)word;
            samples[index] = (float)signed_value ÷ 32768.0f;
        }
        assert(fclose(file) == 0);
        check(pipeline, 8U, samples);
    }
    gpu_voice_pipeline_destroy(&pipeline);
    assert(!pipeline);
    pipeline = gpu_voice_pipeline_create(NULL, COUNT, 24U, 96, 192);
    assert(pipeline);
    const float silent[COUNT] = {0};
    check_display(pipeline, getenv("VOICE_SINGING_F32"));
    check_view(pipeline);
    check_overview(pipeline);
    check_magnitudes(pipeline);
    assert(gpu_voice_pipeline_render_live(pipeline, silent, COUNT, 93U) == GPU_VOICE_INVALID);
    check_live(pipeline, 0U, 0.0, 0U, 0U);
    check_live(pipeline, 2U, 0.03125, 7U, 19U);
    check_live(pipeline, 2U, 0.25, 10U, 65U);
    check_live(pipeline, 16U, 0.25, 10U, 65U);
    check_live(pipeline, 23U, 1.0, 12U, 92U);
    check_live(pipeline, 32U, 1.0, 12U, 92U); /* Above the 23 displayed bins. */
    check_live(pipeline, 0U, 0.0, 0U, 0U);
    gpu_voice_pipeline_destroy(&pipeline);
    assert(!pipeline);
    puts("PASS host driver FFT/SSBO/polynomial/Wegert comparison; physical PowerVR/Mali execution NOT_RUN");
    return 0;
}
