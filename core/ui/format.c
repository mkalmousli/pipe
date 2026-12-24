// Numbers, times and ages in words. Results live in the frame arena.
#include <stdlib.h>

#include "ui.h"

Str fmt_time(Ui *ui, i64 s)
{
    s = MAX(s, 0);
    int h = (int)MIN(s / 3600, 99999), m = (int)(s / 60 % 60), sec = (int)(s % 60);
    return str(h ? arena_fmt(&ui->frame, "%d:%02d:%02d", h, m, sec) : arena_fmt(&ui->frame, "%d:%02d", m, sec));
}

Str fmt_fill(Ui *ui, Str pattern, Str value)
{
    i64 at = str_find(pattern, S("{}"));
    if (at < 0)
        return pattern;
    Str rest = {pattern.p + at + 2, pattern.n - (size_t)at - 2};
    return str(arena_fmt(&ui->frame, "%.*s%.*s%.*s", (int)at, pattern.p, (int)value.n, value.p, (int)rest.n, rest.p));
}

Str fmt_count(Ui *ui, i64 n)
{
    static const struct { i64 unit; TextId name; } units[] = {{1000000000, T_BILLION}, {1000000, T_MILLION}, {1000, T_THOUSAND}};
    for (int i = 0; i < COUNT(units); i++)
        if (n >= units[i].unit) {
            i64 whole = n / units[i].unit, tenth = n % units[i].unit * 10 / units[i].unit;
            const char *name = ui_text(units[i].name);
            if (whole < 10 && tenth)
                return str(arena_fmt(&ui->frame, "%lld%s%lld%s", (long long)whole, ui_text(T_DECIMAL), (long long)tenth, name));
            return str(arena_fmt(&ui->frame, "%lld%s", (long long)whole, name));
        }
    return str(arena_fmt(&ui->frame, "%lld", (long long)MAX(n, 0)));
}

Str fmt_counted(Ui *ui, TextId id, i64 n)
{
    return fmt_fill(ui, text_part(ui_text(id), lang_plural(ui->lang, n)), fmt_count(ui, n));
}

Str fmt_age(Ui *ui, i64 at)
{
    i64 s = MAX(wall_s() - at, 0);
    static const struct { i64 unit; TextId name; } units[] = {
        {365 * 86400, T_YEARS_AGO}, {30 * 86400, T_MONTHS_AGO}, {7 * 86400, T_WEEKS_AGO}, {86400, T_DAYS_AGO},
        {3600, T_HOURS_AGO}, {60, T_MINUTES_AGO}};
    if (at <= 0)
        return T(T_NEVER);
    for (int i = 0; i < COUNT(units); i++)
        if (s >= units[i].unit)
            return fmt_counted(ui, units[i].name, s / units[i].unit);
    return T(T_NOW);
}

// Days since 1970 of a civil date (Howard Hinnant's formula).
i64 day_number(i64 y, i64 m, i64 d)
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
        i64 at = day_number(y, m, d) * 86400;
        if (wall_s() - at < 86400)
            return T(T_NOW);
        return fmt_age(ui, at);
    }
    // The worker says "5 days ago".
    static const struct { Str unit; TextId text; } units[] = {{S("minute"), T_MINUTES_AGO}, {S("hour"), T_HOURS_AGO},
        {S("day"), T_DAYS_AGO}, {S("week"), T_WEEKS_AGO}, {S("month"), T_MONTHS_AGO}, {S("year"), T_YEARS_AGO}};
    Str rest = s;
    i64 n;
    if (!str_ends(s, S(" ago")) || !str_i64(str_cut(&rest, ' '), &n))
        return s;
    for (int i = 0; i < COUNT(units); i++)
        if (str_starts(rest, units[i].unit))
            return fmt_counted(ui, units[i].text, n);
    return s;
}

Str fmt_meta(Ui *ui, const XVideo *v)
{
    Str when = fmt_published(ui, v->published);
    if (v->views < 0)
        return when;
    Str views = fmt_counted(ui, v->live ? T_N_WATCHING : T_N_VIEWS, v->views);
    if (!when.n)
        return views;
    return str(arena_fmt(&ui->frame, "%.*s  ·  %.*s", (int)views.n, views.p, (int)when.n, when.p));
}
