#ifndef FOURIER_GPU_VOICE_PIPELINE_H
#define FOURIER_GPU_VOICE_PIPELINE_H

#include <android/native_window.h>

#include <stdbool.h>
#include <stddef.h>

enum gpu_voice_result {
    GPU_VOICE_OK = 0,
    GPU_VOICE_INVALID,
    GPU_VOICE_EGL_ERROR,
    GPU_VOICE_GL_ERROR,
    GPU_VOICE_SWAP_ERROR
};

struct gpu_voice_pipeline;
#ifdef FOURIER_GPU_DIAGNOSTICS
bool gpu_voice_pipeline_read_coefficients(struct gpu_voice_pipeline *, float *, size_t);
#endif

struct gpu_voice_pipeline *gpu_voice_pipeline_create(
    ANativeWindow *window,
    size_t sample_count,
    size_t term_count,
    int requested_width,
    int requested_height);

void gpu_voice_pipeline_destroy(struct gpu_voice_pipeline **pipeline);

/* Zoom 1/32 covers the full field and zoom 1 restores the original
 * rectangle. The caller selects the samples. Held selects the play icon.
 * A negative cutoff keeps complex coefficients. Otherwise plot magnitudes
 * at or above the supplied cutoff. Meter heights always use the input. */
void gpu_voice_pipeline_stabilize(struct gpu_voice_pipeline *pipeline, bool enabled,
                                  bool redraw, bool reset);
void gpu_voice_pipeline_view(struct gpu_voice_pipeline *pipeline,
    float zoom, float center_real, float center_imaginary, bool held, float cutoff);

enum gpu_voice_result gpu_voice_pipeline_render(
    struct gpu_voice_pipeline *pipeline,
    const float *samples,
    size_t sample_count);

/* On the 96x192, 24-term voice surface add the broadband peak (0..92
 * pixels) and magnitudes of bins 1..23 from the resident spectrum.
 * Other surface sizes and term counts retain the plain field. */
enum gpu_voice_result gpu_voice_pipeline_render_live(
    struct gpu_voice_pipeline *pipeline,
    const float *samples,
    size_t sample_count,
    unsigned int peak_width);

const char *gpu_voice_result_text(enum gpu_voice_result result);

#endif
