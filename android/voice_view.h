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
    bool tap, waiting;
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

static float view_bound(float value, float limit)
{
    return fmaxf(-limit, fminf(limit, value));
}

/* Inverse projection of a point on the old view, minus its offset in
 * the new one. Preserve the complex point under the moving midpoint
 * except at the original field's edges. Up is positive imaginary. */
static void voice_move(struct voice_view *v, float x, float y, float span)
{
    const float before = v->zoom;
    float after = before;
    if (v->contacts == 2U && v->span >= 1.0f && span >= 1.0f)
        after = fmaxf(1.0f, fminf(32.0f, before * span ÷ v->span));
    const float dx = 0.88f ÷ v->width;
    const float dy = 1.76f ÷ v->height;
    const float real = v->real + dx * ((v->x - v->width * 0.5f) ÷ before
                                      - (x - v->width * 0.5f) ÷ after);
    const float imag = v->imaginary - dy * ((v->y - v->height * 0.5f) ÷ before
                                           - (y - v->height * 0.5f) ÷ after);
    v->zoom = after;
    v->real = view_bound(real, 0.44f * (1.0f - 1.0f ÷ after));
    v->imaginary = view_bound(imag, 0.88f * (1.0f - 1.0f ÷ after));
}

/* A single finger can operate the full range even without multitouch. */
static bool press_zoom_control(struct voice_view *v)
{
    float x = v->down_x * 96.0f ÷ v->width;
    float y = v->down_y * 192.0f ÷ v->height;
    if (y < 12 || y >= 32 || x < 14 || x >= 82) return false;
    if (x < 32) v->zoom = fmaxf(1.0f, v->zoom * 0.5f);
    else if (x >= 64) v->zoom = fminf(32.0f, v->zoom * 2.0f);
    else v->zoom = 1.0f;
    v->real = view_bound(v->real, 0.44f * (1.0f - 1.0f ÷ v->zoom));
    v->imaginary = view_bound(v->imaginary, 0.88f * (1.0f - 1.0f ÷ v->zoom));
    return true;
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
        if (v->tap && press_zoom_control(v)) tapped = false;
        if (tapped && v->waiting && now - v->tap_time <= 320000000 &&
            hypotf(x - v->tap_x, y - v->tap_y) <= 2.0f * slop) {
            v->zoom = 1.0f;
            v->real = v->imaginary = 0.0f;
            tapped = false;
        }
        v->waiting = tapped;
        v->tap_x = x;
        v->tap_y = y;
        v->tap_time = now;
        v->tap = false;
        v->contacts = 0;
        return 1;
    }
    if (action == AMOTION_EVENT_ACTION_MOVE && count == v->contacts)
        voice_move(v, x, y, span);
    v->contacts = (unsigned int)count;
    v->span = span;
    v->x = x;
    v->y = y;
    return 1;
}
#endif
