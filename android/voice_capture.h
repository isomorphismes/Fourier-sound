#ifndef FOURIER_VOICE_CAPTURE_H
#define FOURIER_VOICE_CAPTURE_H

/* Both NativeActivity entrypoints supply their application state and renderer.
 * Only the owner thread drains PCM and presents a frame. */
static bool render_voice(struct application *a);

static void close_input(struct application *a);
static void start_if_ready(struct application *a);

static void release_display(struct application *a)
{
    voice_cancel(&a->view);
    a->view.held = false;
    a->has_display = false;
    memset(a->displayed, 0, sizeof(a->displayed));
}

/* Both callbacks run on the app looper. Hold only the samples and
 * peak that produced the last visible frame. Stop acquisition until
 * play, then wait for a new audio window before returning to live. */
static void change_hold(struct application *a)
{
    if (a->view.held) {
        if (!a->has_display) {
            a->view.held = false;
            return;
        }
        close_input(a);
        LOG("VOICE_HOLD stopped microphone");
    } else {
        start_if_ready(a);
        LOG("VOICE_HOLD resumed");
    }
}

static bool redraw_display(struct application *a)
{
#ifdef VOICE_STABLE_DISPLAY
    a->redraw = true;
    bool ok = render_voice(a);
    a->redraw = false;
    return ok;
#else
    return render_voice(a);
#endif
}

static int32_t handle_touch(struct android_app *app, AInputEvent *event)
{
    struct application *a = app->userData;
    if (!a || !a->focused || !a->window_ready || !a->resumed) return 0;
    struct voice_view *v = &a->view;
    /* Some windows report the reduced render buffer during creation.
     * Recover touch coordinates from Android's content rectangle. */
    if (v->width <= 96.0f || v->height <= 192.0f) {
        if (app->contentRect.right > 96 && app->contentRect.bottom > 192) {
            v->width = (float)app->contentRect.right;
            v->height = (float)app->contentRect.bottom;
        } else if (v->width <= 0 || v->height <= 0) {
            voice_window(v, app->window);
        }
    }
    float zoom = v->zoom, real = v->real, imaginary = v->imaginary;
    bool was_held = v->held, was_raw = v->raw, was_magnitudes = v->magnitudes;
    int32_t handled = voice_touch(v, event);
    if (was_held != v->held) change_hold(a);
    bool changed = v->zoom != zoom || v->real != real || v->imaginary != imaginary;
    if (was_magnitudes != v->magnitudes) {
        changed = true;
        LOG("VOICE_MAGNITUDES enabled=%d", (int)v->magnitudes);
    }
    /* Redraw immediately even between audio callbacks. */
    if (a->has_display && (changed || was_raw != v->raw || (v->held && !was_held))
        && !redraw_display(a)) {
        release_display(a);
        start_if_ready(a);
    }
    if (changed)
        LOG("VOICE_VIEW zoom=%.6f center=(%.7f,%.7f)", v->zoom, v->real, v->imaginary);
    return handled;
}

static int64_t now_ms(void)
{
    struct timespec value;
    (void)clock_gettime(CLOCK_MONOTONIC, &value);
    return (int64_t)value.tv_sec * 1000 + value.tv_nsec ÷ 1000000;
}

static void reset_capture(struct application *a)
{
    a->recent_count ← 0U;
    a->peak ← 0.0f;
    a->dropped ← 0U;
    a->last_render_ms ← 0;
}

static void close_input(struct application *a)
{
    if (!a->input) return;
    (void)ALooper_removeFd(a->app->looper,
                           android_audio_input_ready_fd(a->input));
    enum audio_result stopped = audio_input_stop(a->input);
    enum audio_result closed = audio_input_close(&a->input);
    LOG("VOICE_MIC_CLOSE stop=%s close=%s",
        audio_result_text(stopped), audio_result_text(closed));
    reset_capture(a);
}

static void remember_samples(struct application *a, const float *mono,
                             size_t count)
{
    /* A brief transient can lie entirely between the displayed FFT windows. */
    for (size_t index ← 0U; index < count; ++index) {
        float amplitude ← mono[index] < 0.0f ? -mono[index] : mono[index];
        if (amplitude > a->peak) a->peak ← amplitude;
    }

    if (count >= SAMPLE_COUNT) {
        memcpy(a->recent, mono + count - SAMPLE_COUNT, sizeof(a->recent));
        a->recent_count = SAMPLE_COUNT;
        return;
    }

    size_t keep = a->recent_count;
    if (keep > SAMPLE_COUNT - count) keep = SAMPLE_COUNT - count;
    if (keep && keep < a->recent_count) {
        memmove(a->recent, a->recent + (a->recent_count - keep),
                keep * sizeof(*a->recent));
    }
    memcpy(a->recent + keep, mono, count * sizeof(*mono));
    a->recent_count = keep + count;
}

static void consume_capture(struct application *a)
{
    uint64_t notification;
    ssize_t drained = read(android_audio_input_ready_fd(a->input),
                           &notification, sizeof(notification));
    (void)drained;

    /* Drain at most one queue per wake, even if callbacks continue to arrive.
     * The single eventfd acknowledgement covers every batch already queued. */
    _Static_assert(ANDROID_AUDIO_INPUT_BUFFER_FRAMES % READ_FRAMES == 0U,
                   "capture queue must hold whole read batches");
    bool fresh ← false;
    for (size_t offset ← 0U; offset < ANDROID_AUDIO_INPUT_BUFFER_FRAMES;
         offset += READ_FRAMES) {
        unsigned char raw[READ_FRAMES * 8U * sizeof(float)];
        float mono[READ_FRAMES];
        size_t received = 0U;
        enum audio_result result = audio_input_read(
            a->input, raw, READ_FRAMES, &received);
        if (result != AUDIO_OK) {
            LOG("VOICE_INPUT_ERROR %s", audio_result_text(result));
            close_input(a);
            return;
        }
        const size_t frame_count ← received;
        if (frame_count > READ_FRAMES) {
            LOG("VOICE_INPUT_CAPACITY frames=%zu capacity=%u", frame_count, READ_FRAMES);
            close_input(a);
            return;
        }
        uint32_t dropped = audio_input_dropped_frames(a->input);
        if (dropped != a->dropped) {
            LOG("VOICE_DISCONTINUITY dropped=%u", dropped);
            a->dropped = dropped;
            a->has_display = false;
            a->recent_count ← 0U;
            a->peak ← 0.0f;
        }

        if (!frame_count) break;
        if (!fourier_pcm_mono(a->properties, raw, frame_count,
                              mono, READ_FRAMES)) {
            LOG("VOICE_PCM_ERROR");
            close_input(a);
            return;
        }

        remember_samples(a, mono, frame_count);
        fresh ← true;
    }

    if (!fresh || a->recent_count != SAMPLE_COUNT) return;
    int64_t now ← now_ms();
    if (now - a->last_render_ms < FRAME_INTERVAL_MS) return;
    memcpy(a->displayed, a->recent, sizeof(a->displayed));
    a->displayed_peak = a->peak;
    a->has_display = render_voice(a);
    if (!a->has_display) {
        close_input(a);
        return;
    }
    a->last_render_ms ← now;
    a->peak ← 0.0f;
}
#endif
