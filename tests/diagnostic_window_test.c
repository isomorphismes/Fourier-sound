/* Same window and AAudio doubles as the dedicated backend tests. */
#define _POSIX_C_SOURCE 200809L
#define main window_backend_suite
#include "native_window_output_test.c"
#undef main
#ifdef SPEAKER_DIAGNOSTIC
#include "../android/speaker_main.c"
#define main speaker_backend_suite
#include "output_backend_test.c"
#else
#include "../android/native_main.c"
#define main microphone_backend_suite
#include "backend_test.c"
#endif
#undef main

int __android_log_print(int priority, const char *tag, const char *message, ...)
{
    (void)priority; (void)tag; (void)message;
    return 0;
}
void ANativeActivity_finish(ANativeActivity *activity)
{
    (void)activity;
    assert(0 && "unexpected diagnostic completion");
}
int ALooper_pollOnce(int timeout, int *fd, int *events, void **data)
{
    (void)timeout; (void)fd; (void)events; (void)data;
    assert(0 && "fixture drives individual commands");
    return ALOOPER_POLL_ERROR;
}
#ifndef SPEAKER_DIAGNOSTIC
bool microphone_permission(ANativeActivity *activity) { return activity != NULL; }
int ALooper_removeFd(ALooper *looper, int fd) { assert(looper && fd >= 0); return 1; }
int ALooper_addFd(ALooper *looper, int fd, int ident, int events,
                  int (*callback)(int, int, void *), void *data)
{
    (void)callback; (void)data;
    assert(looper && fd >= 0 && ident == INPUT_READY && events == ALOOPER_EVENT_INPUT);
    return 1;
}
#endif

static void advance_audio(struct application *state, unsigned int turn)
{
#ifdef SPEAKER_DIAGNOSTIC
    play_some(state);
    assert(state->written_frames == turn * 73U && writes == (int)turn);
    assert(state->pending_frames == BLOCK_FRAMES - turn * 73U);
#else
    float samples[8] = {0.25f,0.25f,0.5f,0.5f,0.125f,0.125f,0.25f,0.25f};
    send(samples, 4);
    consume(state);
    assert(state->check.frames == turn * 4U);
    assert(audio_input_dropped_frames(state->input) == 0U);
#endif
    assert(!state->finished && closes == 0);
}

static void first_frame(struct android_app *app, struct ANativeWindow *window)
{
    app->window = window;
    command(app, APP_CMD_INIT_WINDOW);
    assert(window->post_calls == 1 && window->lock_calls == 1);
    assert(window->requested_format == WINDOW_FORMAT_RGBA_8888);
    const unsigned char *bytes = window->buffer.bits;
    for (int offset = 0; offset < 24; ++offset) {
        int expected = offset % 12 >= 8 ? 0xcc : (offset % 4 == 3 ? 255 : 33);
        assert(bytes[offset] == expected);
    }
}

int main(void)
{
    unsigned char pixels[2][24];
    memset(pixels, 0xcc, sizeof(pixels));
    struct ANativeWindow first = ready_window(pixels[0]);
    struct ANativeWindow second = ready_window(pixels[1]);
    ALooper looper = {0};
    ANativeActivity activity = {0};
    struct android_app app = {.looper = &looper, .activity = &activity};
    struct application state = {.app = &app};
    app.userData = &state;
#ifdef SPEAKER_DIAGNOSTIC
    write_limit = 73;
#endif
    command(&app, APP_CMD_RESUME);
    command(&app, APP_CMD_GAINED_FOCUS);
    assert(live);
    AAudioStream *initial = live;
    first_frame(&app, &first);
    advance_audio(&state, 1);
    command(&app, APP_CMD_TERM_WINDOW);
    app.window = NULL;
    advance_audio(&state, 2);
    first_frame(&app, &second);
    advance_audio(&state, 3);
    advance_audio(&state, 4);
    assert(first.post_calls == 1 && second.post_calls == 1);
    assert(initial == live && !closes);
    command(&app, APP_CMD_PAUSE);
    assert(!live && closes == 1);
    puts("PASS two diagnostic windows, one frame each, uninterrupted simulated audio");
    return 0;
}
