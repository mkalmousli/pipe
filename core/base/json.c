// Depth-limited JSON reader. The caller's arena owns the tree and its strings.
#include <stdio.h>
#include "base.h"

#include <limits.h>
#include <locale.h>
#include <math.h>
#include <stdlib.h>
#ifdef __APPLE__
#include <xlocale.h>
#endif

#ifdef _WIN32
typedef _locale_t NumberLocale;
#else
typedef locale_t NumberLocale;
#endif

typedef struct Parser {
    Arena *arena;
    Str input;
    NumberLocale locale;
} Parser;

static void skip_space(Parser *p)
{
    while (p->input.n) {
        char c = *p->input.p;
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
            break;
        ++p->input.p;
        --p->input.n;
    }
}

static bool take(Parser *p, Str token)
{
    if (!str_starts(p->input, token))
        return false;
    p->input.p += token.n;
    p->input.n -= token.n;
    return true;
}

static bool hex4(const char **at, const char *end, u32 *cp)
{
    if (end - *at < 4)
        return false;
    *cp = 0;
    for (int i = 0; i < 4; ++i) {
        unsigned char c = (unsigned char)*(*at)++;
        unsigned digit;
        if (c >= '0' && c <= '9')
            digit = c - '0';
        else if (c >= 'a' && c <= 'f')
            digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F')
            digit = c - 'A' + 10;
        else
            return false;
        *cp = (*cp << 4) | digit;
    }
    return true;
}

static bool unicode_escape(const char **at, const char *end, char **out)
{
    u32 cp;
    if (!hex4(at, end, &cp))
        return false;
    if (cp >= 0xd800 && cp <= 0xdbff) {
        if (end - *at < 2 || (*at)[0] != '\\' || (*at)[1] != 'u')
            return false;
        *at += 2;
        u32 low;
        if (!hex4(at, end, &low) || low < 0xdc00 || low > 0xdfff)
            return false;
        cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
    } else if (cp >= 0xdc00 && cp <= 0xdfff) {
        return false;
    }
    *out += utf8_put(*out, cp);
    return true;
}

static bool quoted(Parser *p, Str *result)
{
    if (!take(p, S("\"")))
        return false;
    const char *start = p->input.p, *end = start + p->input.n;
    const char *at = start;
    bool escaped = false;
    while (at != end && *at != '"') {
        unsigned char c = (unsigned char)*at++;
        if (c < 0x20)
            return false;
        if (c == '\\') {
            if (at == end)
                return false;
            escaped = true;
            ++at;
        }
    }
    if (at == end)
        return false;
    size_t n = (size_t)(at - start);
    p->input = (Str){at + 1, (size_t)(end - at - 1)};
    if (!escaped) {
        *result = str_dup(p->arena, (Str){start, n});
        return true;
    }

    char *data = arena_alloc(p->arena, n + 1);
    char *out = data;
    end = at;
    for (at = start; at != end;) {
        char c = *at++;
        if (c != '\\') {
            *out++ = c;
            continue;
        }
        switch (*at++) {
        case '"': *out++ = '"'; break;
        case '\\': *out++ = '\\'; break;
        case '/': *out++ = '/'; break;
        case 'b': *out++ = '\b'; break;
        case 'f': *out++ = '\f'; break;
        case 'n': *out++ = '\n'; break;
        case 'r': *out++ = '\r'; break;
        case 't': *out++ = '\t'; break;
        case 'u':
            if (!unicode_escape(&at, end, &out))
                return false;
            break;
        default: return false;
        }
    }
    *out = '\0';
    *result = (Str){data, (size_t)(out - data)};
    return true;
}

static bool digit(const char *p, const char *end)
{
    return p != end && *p >= '0' && *p <= '9';
}

static bool number(Parser *p, double *out)
{
    const char *start = p->input.p, *end = start + p->input.n, *at = start;
    if (*at == '-')
        ++at;
    if (!digit(at, end))
        return false;
    if (*at == '0')
        ++at;
    else
        do {
            ++at;
        } while (digit(at, end));
    if (at != end && *at == '.') {
        ++at;
        if (!digit(at, end))
            return false;
        do {
            ++at;
        } while (digit(at, end));
    }
    if (at != end && (*at == 'e' || *at == 'E')) {
        ++at;
        if (at != end && (*at == '+' || *at == '-'))
            ++at;
        if (!digit(at, end))
            return false;
        do {
            ++at;
        } while (digit(at, end));
    }

    if (!p->locale) {
#ifdef _WIN32
        p->locale = _create_locale(LC_NUMERIC, "C");
#else
        p->locale = newlocale(LC_NUMERIC_MASK, "C", (locale_t)0);
#endif
        if (!p->locale)
            return false;
    }
    size_t n = (size_t)(at - start);
    char local[128];
    char *s = n < sizeof(local) ? local : xalloc(n + 1);
    memcpy(s, start, n);
    s[n] = '\0';
    char *tail;
#ifdef _WIN32
    *out = _strtod_l(s, &tail, p->locale);
#else
    *out = strtod_l(s, &tail, p->locale);
#endif
    bool ok = tail == s + n;
    if (s != local)
        free(s);
    p->input = (Str){at, (size_t)(end - at)};
    return ok;
}

static J *value(Parser *p, unsigned depth);

static bool children(Parser *p, J *parent, unsigned depth, Str close)
{
    skip_space(p);
    if (take(p, close))
        return true;

    J **link = &parent->child;
    do {
        Str key = {0};
        skip_space(p);
        if (parent->kind == J_OBJ) {
            if (!quoted(p, &key))
                return false;
            skip_space(p);
            if (!take(p, S(":")))
                return false;
        }
        if (parent->count == INT_MAX)
            return false;
        J *child = value(p, depth);
        if (!child)
            return false;
        child->key = key;
        *link = child;
        link = &child->next;
        ++parent->count;
        skip_space(p);
    } while (take(p, S(",")));
    return take(p, close);
}

static J *value(Parser *p, unsigned depth)
{
    skip_space(p);
    if (!p->input.n)
        return NULL;
    J node = {0};
    switch (*p->input.p) {
    case 'n':
        if (!take(p, S("null")))
            return NULL;
        break;
    case 't':
        node.kind = J_BOOL;
        node.b = true;
        if (!take(p, S("true")))
            return NULL;
        break;
    case 'f':
        node.kind = J_BOOL;
        if (!take(p, S("false")))
            return NULL;
        break;
    case '"':
        node.kind = J_STR;
        if (!quoted(p, &node.str))
            return NULL;
        break;
    case '[':
        if (depth == 64)
            return NULL;
        node.kind = J_ARR;
        take(p, S("["));
        if (!children(p, &node, depth + 1, S("]")))
            return NULL;
        break;
    case '{':
        if (depth == 64)
            return NULL;
        node.kind = J_OBJ;
        take(p, S("{"));
        if (!children(p, &node, depth + 1, S("}")))
            return NULL;
        break;
    default:
        node.kind = J_NUM;
        if (!number(p, &node.num))
            return NULL;
        break;
    }
    J *j = arena_alloc(p->arena, sizeof(*j));
    *j = node;
    return j;
}

J *json_parse(Arena *a, Str text)
{
    Parser p = {.arena = a, .input = text};
    J *root = value(&p, 0);
    skip_space(&p);
    if (p.locale) {
#ifdef _WIN32
        _free_locale(p.locale);
#else
        freelocale(p.locale);
#endif
    }
    return p.input.n ? NULL : root;
}

const J *json_get(const J *o, const char *key)
{
    if (!o || o->kind != J_OBJ || !key)
        return NULL;
    Str name = str(key);
    for (const J *j = o->child; j; j = j->next)
        if (str_eq(j->key, name))
            return j;
    return NULL;
}

const J *json_at(const J *arr, int i)
{
    if (!arr || arr->kind != J_ARR || i < 0 || i >= arr->count)
        return NULL;
    const J *j = arr->child;
    while (i--)
        j = j->next;
    return j;
}

Str json_str(const J *o, const char *key)
{
    const J *j = json_get(o, key);
    return j && j->kind == J_STR ? j->str : (Str){0};
}

double json_num(const J *o, const char *key, double def)
{
    const J *j = json_get(o, key);
    return j && j->kind == J_NUM ? j->num : def;
}

i64 json_int(const J *o, const char *key, i64 def)
{
    double n = json_num(o, key, NAN);
    if (isnan(n))
        return def;
    if (n >= 0x1p63)
        return INT64_MAX;
    if (n <= -0x1p63)
        return INT64_MIN;
    return (i64)n;
}

bool json_bool(const J *o, const char *key, bool def)
{
    const J *j = json_get(o, key);
    return j && j->kind == J_BOOL ? j->b : def;
}
