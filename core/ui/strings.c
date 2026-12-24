#include "strings.h"

static const char *const english[UI_STRING_COUNT] = {
#define X(id, text) [id] = text,
    UI_STRINGS(X)
#undef X
};

const char *ui_text(TextId id)
{
    return id < UI_STRING_COUNT ? english[id] : "";
}

static const struct { const char *key, *name, *query; } topics[UI_TOPICS] = {
    {"music", "Music", "new music"},
    {"science", "Science", "science explained"},
    {"technology", "Technology", "technology review"},
    {"nature", "Nature", "nature documentary"},
    {"cooking", "Cooking", "cooking recipe"},
    {"history", "History", "history documentary"},
    {"gaming", "Gaming", "gameplay"},
    {"news", "News", "news today"},
    {"sport", "Sport", "sport highlights"},
    {"diy", "Making things", "workshop build"},
    {"travel", "Travel", "travel film"},
    {"comedy", "Comedy", "stand up comedy"},
    {"film", "Film", "short film"},
    {"space", "Space", "space exploration"},
};

const char *ui_topic_key(int i) { return topics[i].key; }
const char *ui_topic_name(int i) { return topics[i].name; }
const char *ui_topic_query(int i) { return topics[i].query; }
