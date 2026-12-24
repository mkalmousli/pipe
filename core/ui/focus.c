// Spatial focus. Rules, in this order:
//   1. Candidates lie beyond the edge of the current item in the wanted direction.
//   2. Left and right stay in line: a candidate must overlap vertically. Only if there is none, another
//      group may be reached diagonally; the same group never wraps to a neighbouring line.
//   3. Up and down take the nearest line and in it the item closest to the current centre; another group that
//      lies to the side is only taken if nothing else is there.
//   4. Entering a group lands on its entry item (the open tab, the play button) if it has one.
#include "focus.h"

#include <float.h>
#include <math.h>

typedef struct Span { float a, b; } Span;

static Span along(Rect r, Dir d)
{
    return d == DIR_LEFT || d == DIR_RIGHT ? (Span){r.x, r.x + r.w} : (Span){r.y, r.y + r.h};
}

static Span across(Rect r, Dir d)
{
    return d == DIR_LEFT || d == DIR_RIGHT ? (Span){r.y, r.y + r.h} : (Span){r.x, r.x + r.w};
}

static float gap(Span a, Span b)
{
    return fmaxf(0, fmaxf(b.a - a.b, a.a - b.b));
}

static float cost(const FocusItem *from, const FocusItem *to, Dir d)
{
    Span fa = along(from->r, d), ta = along(to->r, d), fc = across(from->r, d), tc = across(to->r, d);
    bool forward = d == DIR_RIGHT || d == DIR_DOWN, level = d == DIR_LEFT || d == DIR_RIGHT;
    float slack = 0.3f * fminf(fa.b - fa.a, ta.b - ta.a);  // neighbours may touch or overlap slightly
    float distance = forward ? ta.a - fa.b : fa.a - ta.b;
    float advance = forward ? (ta.a + ta.b) - (fa.a + fa.b) : (fa.a + fa.b) - (ta.a + ta.b);
    if (distance < -slack || advance <= 1)
        return FLT_MAX;
    distance = fmaxf(distance, 0);
    float side = gap(fc, tc);
    float centre = fabsf((fc.a + fc.b) - (tc.a + tc.b)) / 2;
    if (level) {
        if (side > 0 || fminf(fc.b, tc.b) - fmaxf(fc.a, tc.a) < 1) {
            if (from->group == to->group)
                return FLT_MAX;
            return 1e6f + distance + 3 * side;
        }
        return distance * 2 + centre * 0.5f;
    }
    // Another group beside the current one is not "below" it: the rail must not catch the way down a page.
    float astray = side > 0 && from->group != to->group ? 1e5f : 0;
    return astray + distance * 6 + side * 2 + centre * 0.25f;
}

static u64 entry_of(const FocusItem *items, int n, const FocusItem *hit)
{
    for (int i = 0; i < n; i++)
        if (items[i].group == hit->group && items[i].entry)
            return items[i].id;
    return hit->id;
}

u64 focus_move(const FocusItem *items, int n, u64 from, Dir dir)
{
    const FocusItem *current = NULL, *best = NULL;
    for (int i = 0; i < n && !current; i++)
        if (items[i].id == from)
            current = &items[i];
    if (!current)
        return 0;
    float lowest = FLT_MAX;
    for (int i = 0; i < n; i++) {
        if (items[i].id == from)
            continue;
        float c = cost(current, &items[i], dir);
        if (c < lowest) {
            lowest = c;
            best = &items[i];
        }
    }
    if (!best)
        return 0;
    return best->group == current->group ? best->id : entry_of(items, n, best);
}

u64 focus_ring(const FocusItem *items, int n, u64 from, Dir dir)
{
    const FocusItem *current = NULL, *near = NULL, *far = NULL;
    for (int i = 0; i < n && !current; i++)
        if (items[i].id == from)
            current = &items[i];
    if (!current)
        return 0;
    static const Dir opposite[] = {DIR_DOWN, DIR_UP, DIR_RIGHT, DIR_LEFT};
    bool level = dir == DIR_LEFT || dir == DIR_RIGHT;
    Span line = across(current->r, dir);
    float lowest = FLT_MAX, highest = -1;
    for (int i = 0; i < n; i++) {
        const FocusItem *it = &items[i];
        if (it == current || it->group != current->group)
            continue;
        float c = cost(current, it, dir), back = cost(current, it, opposite[dir]);
        if (c < lowest) {
            lowest = c;
            near = it;
        }
        // The other end of this line or column: as far back as possible, then as straight as possible.
        Span s = across(it->r, dir), a = along(it->r, dir), b = along(current->r, dir);
        if (back == FLT_MAX || (level && gap(line, s) > 0))
            continue;
        float away = fabsf(a.a - b.a) * 100 - gap(line, s) * 10 - fabsf((s.a + s.b) - (line.a + line.b));
        if (away > highest) {
            highest = away;
            far = it;
        }
    }
    return near ? near->id : far ? far->id : 0;
}
