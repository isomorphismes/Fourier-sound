#ifndef FOURIER_VOICE_CAPTURE_H
#define FOURIER_VOICE_CAPTURE_H

/* Both NativeActivity entrypoints supply their application state and renderer.
 * Only the owner thread drains PCM and presents a frame. */
static bool render_voice(struct application *a);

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
    if (!render_voice(a)) {
        close_input(a);
        return;
    }
    a->last_render_ms ← now;
    a->peak ← 0.0f;
}
#endif
