// Scrolling along one axis: wheel and keys ease towards a target, a finger moves it directly and lets go
// with momentum, both ends give a little and spring back. Pure arithmetic in physical pixels.
#ifndef UI_SCROLL_H
#define UI_SCROLL_H
#include <stdbool.h>

typedef enum { SCROLL_REST, SCROLL_EASE, SCROLL_FLING, SCROLL_DRAG } ScrollMode;
typedef struct Scroll {
    float pos, vel, target;  // pos may leave [0, max] while a finger pulls or it springs back
    float max;               // set by scroll_extent
    ScrollMode mode;
} Scroll;

void scroll_wheel(Scroll *s, float delta);
void scroll_to(Scroll *s, float target);
void scroll_grab(Scroll *s);                    // a finger came down: stop here
void scroll_drag(Scroll *s, float delta, float view);
void scroll_release(Scroll *s, float velocity); // pixels per second
bool scroll_step(Scroll *s, float dt);          // true while it moves
void scroll_extent(Scroll *s, float content, float view);
void scroll_reveal(Scroll *s, float from, float to, float view, float margin);  // content coordinates
#endif
