// Scroll physics.
#include "scroll.h"

#include <math.h>

#define OMEGA 17.f       // spring frequency: settles in about a third of a second
#define FRICTION 2.1f    // share of the speed lost per second, as e^-kt
#define CLAMPF(x, lo, hi) fminf(fmaxf(x, lo), hi)

void scroll_to(Scroll *s, float target)
{
    s->target = roundf(fmaxf(target, 0));
    s->mode = SCROLL_EASE;
}

void scroll_wheel(Scroll *s, float delta)
{
    float from = s->mode == SCROLL_EASE ? s->target : s->pos;
    scroll_to(s, CLAMPF(from + delta, 0, s->max));
}

void scroll_grab(Scroll *s)
{
    s->vel = 0;
    s->mode = SCROLL_DRAG;
}

void scroll_drag(Scroll *s, float delta, float view)
{
    s->mode = SCROLL_DRAG;
    float over = s->pos < 0 ? -s->pos : s->pos > s->max ? s->pos - s->max : 0;
    bool outward = (s->pos < 0 && delta < 0) || (s->pos > s->max && delta > 0);
    if (over > 0 && outward)
        delta *= 0.5f * fmaxf(0, 1 - over / fmaxf(view * 0.35f, 1));
    s->pos += delta;
}

static void settle(Scroll *s)
{
    s->target = roundf(CLAMPF(s->pos, 0, s->max));
    s->mode = SCROLL_EASE;
}

void scroll_release(Scroll *s, float velocity)
{
    s->vel = velocity;
    if (s->pos < 0 || s->pos > s->max || fabsf(velocity) < 60)
        settle(s);
    else
        s->mode = SCROLL_FLING;
}

bool scroll_step(Scroll *s, float dt)
{
    switch (s->mode) {
    case SCROLL_REST:
    case SCROLL_DRAG:
        return false;
    case SCROLL_FLING: {
        float keep = expf(-FRICTION * dt);
        s->pos += s->vel * (1 - keep) / FRICTION;
        s->vel *= keep;
        if (s->pos < 0 || s->pos > s->max || fabsf(s->vel) < 24)
            settle(s);
        return true;
    }
    case SCROLL_EASE: {
        // Critically damped spring, solved exactly, so any frame length gives the same path.
        float x = s->pos - s->target, c = s->vel + OMEGA * x, e = expf(-OMEGA * dt);
        s->pos = s->target + (x + c * dt) * e;
        s->vel = (s->vel - OMEGA * c * dt) * e;
        if (fabsf(s->pos - s->target) < 0.4f && fabsf(s->vel) < 12) {
            s->pos = s->target;
            s->vel = 0;
            s->mode = SCROLL_REST;
        }
        return s->mode != SCROLL_REST;
    }
    }
    return false;
}

void scroll_extent(Scroll *s, float content, float view)
{
    s->max = floorf(fmaxf(0, content - view));
    if (s->mode == SCROLL_REST && s->pos > s->max)
        settle(s);
    if (s->mode == SCROLL_EASE && s->target > s->max)
        s->target = s->max;
}

void scroll_reveal(Scroll *s, float from, float to, float view, float margin)
{
    float now = s->mode == SCROLL_EASE ? s->target : s->pos;
    margin = fminf(margin, fmaxf(0, (view - (to - from)) / 2));
    float target = now;
    if (from - margin < now)
        target = from - margin;
    else if (to + margin > now + view)
        target = to + margin - view;
    if (target != now)
        scroll_to(s, target);
}
