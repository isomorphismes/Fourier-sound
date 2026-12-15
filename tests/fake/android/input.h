#ifndef FOURIER_TEST_INPUT_H
#define FOURIER_TEST_INPUT_H
#include <stdint.h>
#include <stddef.h>
typedef struct AInputEvent {
    int32_t type, action;
    int64_t time;
    size_t count;
    float x[2], y[2];
} AInputEvent;
enum {
    AINPUT_EVENT_TYPE_MOTION = 2, AMOTION_EVENT_ACTION_MASK = 255,
    AMOTION_EVENT_ACTION_DOWN = 0, AMOTION_EVENT_ACTION_UP = 1,
    AMOTION_EVENT_ACTION_MOVE = 2, AMOTION_EVENT_ACTION_CANCEL = 3,
    AMOTION_EVENT_ACTION_POINTER_DOWN = 5, AMOTION_EVENT_ACTION_POINTER_UP = 6,
    AMOTION_EVENT_ACTION_POINTER_INDEX_MASK = 0xff00
};
static inline int32_t AInputEvent_getType(const AInputEvent *e) { return e->type; }
static inline int32_t AMotionEvent_getAction(const AInputEvent *e) { return e->action; }
static inline size_t AMotionEvent_getPointerCount(const AInputEvent *e) { return e->count; }
static inline int64_t AMotionEvent_getEventTime(const AInputEvent *e) { return e->time; }
static inline float AMotionEvent_getX(const AInputEvent *e, size_t i) { return e->x[i]; }
static inline float AMotionEvent_getY(const AInputEvent *e, size_t i) { return e->y[i]; }
#endif
