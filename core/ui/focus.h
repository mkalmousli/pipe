// Where the focus goes when an arrow key is pressed. Knows nothing about drawing: it gets the rectangles
// that were on screen (and a bit beyond, so that long lists continue) and picks the neighbour.
#ifndef UI_FOCUS_H
#define UI_FOCUS_H
#include "../gfx/gfx.h"

typedef enum { DIR_UP, DIR_DOWN, DIR_LEFT, DIR_RIGHT } Dir;
typedef struct FocusItem {
    u64 id;
    Rect r;
    int group;       // items that belong together: the rail, a row, a menu
    bool entry;      // coming from another group, this one is chosen first
} FocusItem;

// Returns the id to go to, or 0 if there is nothing in that direction.
u64 focus_move(const FocusItem *items, int n, u64 from, Dir dir);
// The same inside the group of `from`, which is treated as a ring: beyond an edge follows the other side.
u64 focus_ring(const FocusItem *items, int n, u64 from, Dir dir);
#endif
