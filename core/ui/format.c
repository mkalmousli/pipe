// Numbers, times and ages in words. Results live in the frame arena.
#include <stdlib.h>

#include "ui.h"

Str fmt_time(Ui *ui, i64 s)
{
    s = MAX(s, 0);
    int h = (int)MIN(s / 3600, 99999), m = (int)(s / 60 % 60), sec = (int)(s % 60);
    return str(h ? arena_fmt(&ui->frame, "%d:%02d:%02d", h, m, sec) : arena_fmt(&ui->frame, "%d:%02d", m, sec));
}

Str fmt_count(Ui *ui, i64 n)
{
    static const struct { i64 unit; const char *name; } units[] = {{1000000000, "B"}, {1000000, "M"}, {1000, "K"}};
    for (int i = 0; i < COUNT(units); i++)
        if (n >= units[i].unit) {
            i64 whole = n / units[i].unit, tenth = n % units[i].unit * 10 / units[i].unit;
            if (whole < 10 && tenth)
                return str(arena_fmt(&ui->frame, "%lld.%lld%s", (long long)whole, (long long)tenth, units[i].name));
            return str(arena_fmt(&ui->frame, "%lld%s", (long long)whole, units[i].name));
        }
    return str(arena_fmt(&ui->frame, "%lld", (long long)MAX(n, 0)));
}

Str fmt_age(Ui *ui, i64 at)
{
    i64 s = MAX(wall_s() - at, 0);
    static const struct { i64 unit; TextId name; } units[] = {
        {365 * 86400, T_YEAR}, {30 * 86400, T_MONTH}, {7 * 86400, T_WEEK}, {86400, T_DAY}, {3600, T_HOUR}, {60, T_MINUTE}};
    if (at <= 0)
        return T(T_NEVER);
    for (int i = 0; i < COUNT(units); i++)
        if (s >= units[i].unit) {
            i64 n = s / units[i].unit;
            return str(arena_fmt(&ui->frame, "%lld %s%s %s", (long long)n, ui_text(units[i].name), n > 1 ? "s" : "",
                                 ui_text(T_AGO)));
        }
    return T(T_NOW);
}

// Days since 1970 of a civil date (Howard Hinnant's formula).
static i64 days(i64 y, i64 m, i64 d)
{
    y -= m <= 2;
    i64 era = y / 400, yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

Str fmt_published(Ui *ui, Str s)
{
    i64 y, m, d;
    if (s.n == 10 && s.p[4] == '-' && s.p[7] == '-' && str_i64((Str){s.p, 4}, &y) && str_i64((Str){s.p + 5, 2}, &m) &&
        str_i64((Str){s.p + 8, 2}, &d) && y >= 1970 && m >= 1 && m <= 12 && d >= 1 && d <= 31) {
        i64 at = days(y, m, d) * 86400;
        if (wall_s() - at < 86400)
            return T(T_NOW);
        return fmt_age(ui, at);
    }
    return s;
}

Str fmt_meta(Ui *ui, const XVideo *v)
{
    char *views = NULL;
    if (v->views >= 0)
        views = arena_fmt(&ui->frame, "%s %s", fmt_count(ui, v->views).p,
                          ui_text(v->live ? T_WATCHING : v->views == 1 ? T_VIEW : T_VIEWS));
    Str when = fmt_published(ui, v->published);
    if (!views)
        return when;
    if (!when.n)
        return str(views);
    return str(arena_fmt(&ui->frame, "%s  ·  %.*s", views, (int)when.n, when.p));
}
