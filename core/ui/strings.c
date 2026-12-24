#include "strings.h"

#include <strings.h>

static Texts english = {
#define X(id, text) [id] = text,
    UI_STRINGS(X)
#undef X
};

static const struct { const char *code, *name; Texts *texts; } languages[UI_LANGUAGES] = {
    {"en", "English", &english}, {"de", "Deutsch", &texts_de}, {"es", "Español", &texts_es}, {"fr", "Français", &texts_fr},
    {"pt", "Português", &texts_pt}, {"tr", "Türkçe", &texts_tr}, {"ru", "Русский", &texts_ru}, {"ar", "العربية", &texts_ar}};

const char *lang_code(int lang) { return languages[lang].code; }
const char *lang_name(int lang) { return languages[lang].name; }

int lang_find(const char *tag)
{
    for (int i = 0; tag && i < UI_LANGUAGES; i++) {
        size_t n = strlen(languages[i].code);
        char after = strncasecmp(tag, languages[i].code, n) ? 'x' : tag[n];
        if (!((after >= 'a' && after <= 'z') || (after >= 'A' && after <= 'Z')))
            return i;
    }
    return -1;
}

int lang_plural(int lang, i64 n)
{
    const char *code = languages[lang].code;
    i64 ten = n % 10, hundred = n % 100;
    if (!strcmp(code, "fr"))
        return n > 1;
    if (!strcmp(code, "ru"))
        return ten == 1 && hundred != 11 ? 0 : ten >= 2 && ten <= 4 && (hundred < 12 || hundred > 14) ? 1 : 2;
    if (!strcmp(code, "ar"))
        return n == 1 ? 0 : n == 2 ? 1 : hundred >= 3 && hundred <= 10 ? 2 : 3;
    return n != 1;
}

const char *text_in(int lang, TextId id)
{
    if (id >= UI_STRING_COUNT)
        return "";
    const char *s = (*languages[lang].texts)[id];
    return s ? s : english[id];
}

Str text_part(const char *s, int i)
{
    const char *end = s + strcspn(s, "|");
    for (; i > 0 && *end; i--) {
        s = end + 1;
        end = s + strcspn(s, "|");
    }
    return (Str){s, (size_t)(end - s)};
}

static const char *const topics[UI_TOPICS] = {"music", "science", "technology", "nature", "cooking", "history", "gaming", "news",
                                              "sport", "diy", "travel", "comedy", "film", "space"};

const char *topic_key(int i) { return topics[i]; }
Str topic_name(int lang, int i) { return text_part(text_in(lang, T_TOPIC_NAMES), i); }
Str topic_query(int lang, int i) { return text_part(text_in(lang, T_TOPIC_QUERIES), i); }
