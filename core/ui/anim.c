// Small motions. A value that rests at 0 is not stored, so the table only holds what is raised or moving.
#include <math.h>

#include "ui.h"

u64 id_of(const char *s, size_t n)
{
    u64 h = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < n; i++)
        h = (h ^ (u8)s[i]) * UINT64_C(1099511628211);
    return h ? h : 1;
}

u64 id_at(u64 base, u64 n)
{
    u64 h = base ^ (n + 1) * UINT64_C(0x9e3779b97f4a7c15);
    h ^= h >> 29;
    h *= UINT64_C(0xbf58476d1ce4e5b9);
    h ^= h >> 32;
    return h ? h : 1;
}

static Anim *find(Ui *ui, u64 id, bool add)
{
    Anim *spare = NULL;
    for (int i = 0; i < 24; i++) {
        Anim *a = &ui->anims[(id + (u64)i) % MAX_ANIMS];
        if (a->id == id)
            return a;
        // Entries that were not drawn lately belong to something that is gone.
        if (!spare && (!a->id || ui->tick - a->used > 2))
            spare = a;
    }
    if (!add || !spare)
        return NULL;
    *spare = (Anim){.id = id, .used = ui->tick};
    return spare;
}

float anim(Ui *ui, u64 id, float target, float ms)
{
    Anim *a = find(ui, id, target != 0);
    if (!a)
        return target;
    bool fresh = a->target == 0 && a->value == 0 && ui->first;
    a->used = ui->tick;
    a->target = target;
    if (fresh)
        a->value = target;
    if (a->value != target) {
        a->value += (target - a->value) * (1 - expf(-ui->dt * 1000 / fmaxf(ms / 3, 1)));
        if (fabsf(a->value - target) < 0.004f)
            a->value = target;
        else
            ui_need(ui, 0);
    }
    float value = a->value;
    if (value == 0 && target == 0)
        a->id = 0;
    return value;
}

void anim_set(Ui *ui, u64 id, float value)
{
    Anim *a = find(ui, id, true);
    if (a) {
        a->value = value;
        a->used = ui->tick;
    }
}

float smooth(float t)
{
    t = CLAMP(t, 0.f, 1.f);
    return t * t * (3 - 2 * t);
}
