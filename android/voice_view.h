#ifndef FOURIER_VOICE_VIEW_H
#define FOURIER_VOICE_VIEW_H

#include <android/input.h>
#include <android_native_app_glue.h>
#include <math.h>
#include <stdbool.h>

/* The touch surface uses window pixels. It can be many times the size of
 * the native buffer. Keep those dimensions before either renderer changes it. */
struct voice_view {
    float zoom, real, imaginary;
    float width, height;
    unsigned int contacts;
    float x, y, span;
    bool tap, waiting, held, magnitudes, raw;
    float down_x, down_y, tap_x, tap_y;
    int64_t down_time, tap_time;
};

static void voice_cancel(struct voice_view *v)
{
    v->contacts = 0U;
    v->tap = v->waiting = false;
}

static void voice_window(struct voice_view *v, ANativeWindow *window)
{
    voice_cancel(v);
    if (!window) return;
    float width = (float)ANativeWindow_getWidth(window);
    float height = (float)ANativeWindow_getHeight(window);
    if (width > 0 && height > 0 &&
        (width != 96.0f || height != 192.0f || v->width == 0.0f)) {
        v->width = width;
        v->height = height;
    }
}

/* Keep the visible rectangle in the 1/32 overview. Even at its corners
 * |z| < 31.49, so the degree-23 polynomial fits in highp float. */
static float bounded_zoom(float zoom)
{
    return fmaxf(0.03125f, fminf(32.0f, zoom));
}

static void place_view(struct voice_view *v, float zoom, float real, float imaginary)
{
    v->zoom = bounded_zoom(zoom);
    float travel = 32.0f - 1.0f ÷ v->zoom;
    float horizontal = 0.44f * travel;
    float vertical = 0.88f * travel;
    v->real = fmaxf(-horizontal, fminf(horizontal, real));
    v->imaginary = fmaxf(-vertical, fminf(vertical, imaginary));
}

/* Complex displacement from the screen center, with positive imaginary up. */
static float horizontal_offset(const struct voice_view *v, float x, float zoom)
{
    return (x ÷ v->width - 0.5f) * 0.88f ÷ zoom;
}

static float vertical_offset(const struct voice_view *v, float y, float zoom)
{
    return (0.5f - y ÷ v->height) * 1.76f ÷ zoom;
}

static void voice_move(struct voice_view *v, float x, float y, float span)
{
    float zoom = v->zoom;
    if (v->contacts == 2U && v->span >= 1.0f && span >= 1.0f)
        zoom = bounded_zoom(zoom * span ÷ v->span);
    float real = v->real + horizontal_offset(v, v->x, v->zoom);
    float imaginary = v->imaginary + vertical_offset(v, v->y, v->zoom);
    place_view(v, zoom, real - horizontal_offset(v, x, zoom),
                        imaginary - vertical_offset(v, y, zoom));
}

/* A negative cutoff preserves all original complex coefficients. The
 * optional magnitude plot uses the RMS of this exact window, even paused. */
static float magnitude_cutoff(const struct voice_view *v, double framed_rms)
{
    return v->magnitudes ? fmaxf(0.0005f, 0.08f * (float)framed_rms) : -1.0f;
}

/* The outer buttons show the widest view and hold the last displayed sound. */
static bool press_voice_control(struct voice_view *v)
{
    float x = v->down_x * 96.0f ÷ v->width;
    float y = v->down_y * 192.0f ÷ v->height;
    if (y >= 170 && y < 188) {
        v->magnitudes = !v->magnitudes;
        return true;
    }
    if (y < 12 || y >= 32) return false;
    if (x < 16) place_view(v, 0.03125f, 0.0f, 0.0f);
    else if (x < 32) place_view(v, v->zoom * 0.5f, v->real, v->imaginary);
    else if (x < 64) place_view(v, 1.0f, 0.0f, 0.0f);
    else if (x < 80) place_view(v, v->zoom * 2.0f, v->real, v->imaginary);
    else v->held = !v->held;
    return true;
}

static void focus_on_detail(struct voice_view *v)
{
    float row = v->down_y * 192.0f ÷ v->height;
    if (row < 32.0f || row >= 170.0f) return;
    float real = v->real + horizontal_offset(v, v->down_x, v->zoom);
    float imaginary = v->imaginary + vertical_offset(v, v->down_y, v->zoom);
    place_view(v, v->zoom * 2.0f, real, imaginary);
}

static int32_t voice_touch(struct voice_view *v, const AInputEvent *event)
{
    if (AInputEvent_getType(event) != AINPUT_EVENT_TYPE_MOTION) return 0;
    int32_t raw = AMotionEvent_getAction(event);
    int32_t action = raw & AMOTION_EVENT_ACTION_MASK;
    if (action == AMOTION_EVENT_ACTION_CANCEL) {
        voice_cancel(v);
        return 1;
    }
    if (action != AMOTION_EVENT_ACTION_DOWN && action != AMOTION_EVENT_ACTION_UP &&
        action != AMOTION_EVENT_ACTION_MOVE && action != AMOTION_EVENT_ACTION_POINTER_DOWN &&
        action != AMOTION_EVENT_ACTION_POINTER_UP) return 0;
    size_t count = AMotionEvent_getPointerCount(event);
    if (!count || count > 2U || v->width <= 0 || v->height <= 0) {
        voice_cancel(v);
        return 1;
    }
    size_t first = 0;
    if (action == AMOTION_EVENT_ACTION_POINTER_UP) {
        /* The departing contact is still included in this event. */
        if (count != 2U) { voice_cancel(v); return 1; }
        first = ((raw & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) == 0) ? 1U : 0U;
        count = 1U;
    }
    float x = AMotionEvent_getX(event, first);
    float y = AMotionEvent_getY(event, first);
    float span = 0.0f;
    if (count == 2U) {
        float other_x = AMotionEvent_getX(event, 1);
        float other_y = AMotionEvent_getY(event, 1);
        span = hypotf(other_x - x, other_y - y);
        x = (x + other_x) * 0.5f;
        y = (y + other_y) * 0.5f;
    }
    if (!isfinite(x) || !isfinite(y) || !isfinite(span)) {
        voice_cancel(v);
        return 1;
    }
    const float slop = fminf(v->width, v->height) * 0.03f;
    int64_t now = AMotionEvent_getEventTime(event);
    if (action == AMOTION_EVENT_ACTION_DOWN) {
        v->down_x = x;
        v->down_y = y;
        v->down_time = now;
        v->tap = true;
    } else if (action == AMOTION_EVENT_ACTION_POINTER_DOWN ||
               action == AMOTION_EVENT_ACTION_POINTER_UP || count == 2U) {
        v->tap = v->waiting = false;
    }
    if (v->tap && hypotf(x - v->down_x, y - v->down_y) > slop)
        v->tap = v->waiting = false;
    if (action == AMOTION_EVENT_ACTION_UP) {
        bool tapped = v->tap && now - v->down_time <= 250000000;
        if (v->tap && press_voice_control(v)) tapped = false;
#ifdef VOICE_STABLE_DISPLAY
        else if (v->tap && now - v->down_time >= 600000000) {
            v->magnitudes = false;
            v->raw = !v->raw;
        }
#endif
        if (tapped && v->waiting && now - v->tap_time <= 320000000 &&
            hypotf(x - v->tap_x, y - v->tap_y) <= 2.0f * slop) {
            place_view(v, 1.0f, 0.0f, 0.0f);
            tapped = false;
        } else if (tapped) {
            focus_on_detail(v);
        }
        v->waiting = tapped;
        v->tap_x = x;
        v->tap_y = y;
        v->tap_time = now;
        v->tap = false;
        v->contacts = 0;
        return 1;
    }
    if (action == AMOTION_EVENT_ACTION_MOVE && count == v->contacts && !v->tap)
        voice_move(v, x, y, span);
    v->contacts = (unsigned int)count;
    v->span = span;
    v->x = x;
    v->y = y;
    return 1;
}
#endif
