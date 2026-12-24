// Every English text of the program in one table. The other languages are in lang_*.c; what one of them lacks
// is shown in English.
#ifndef UI_STRINGS_H
#define UI_STRINGS_H
#include "../base/base.h"

#define UI_STRINGS(X) \
    X(T_APP, "pipe") \
    X(T_HOME, "Home") X(T_SEARCH, "Search") X(T_LIBRARY, "Library") X(T_SETTINGS, "Settings") \
    X(T_SEARCH_HINT, "Search, or paste a link") \
    X(T_WELCOME, "What are you in the mood for?") \
    X(T_WELCOME_TEXT, "Search for anything, paste a link, or pick a few topics to fill this page. No account needed.") \
    X(T_CONTINUE, "Continue watching") X(T_FOR_YOU, "For you") \
    X(T_SUBSCRIPTIONS, "Subscriptions") X(T_HISTORY, "History") X(T_SAVED, "Saved") \
    X(T_RECENT_SEARCHES, "Recent searches") X(T_OPEN_LINK, "Open this link") X(T_SEARCH_FOR, "Search for “{}”") \
    X(T_NO_RESULTS, "Nothing found") X(T_NO_RESULTS_TEXT, "Try fewer or different words.") \
    X(T_SEARCH_START, "Search every video") \
    X(T_SEARCH_START_TEXT, "Titles, channels, topics. A link from any site works too.") \
    X(T_RETRY, "Try again") \
    X(T_ERR_OFFLINE, "No connection") \
    X(T_ERR_OFFLINE_TEXT, "Check the network, then try again.") \
    X(T_ERR_UNAVAILABLE, "Not available") \
    X(T_ERR_UNAVAILABLE_TEXT, "It may be private, removed, or not shown in your region.") \
    X(T_ERR_LOGIN, "Members only") \
    X(T_ERR_LOGIN_TEXT, "The site shows this only to people who are signed in.") \
    X(T_ERR_BROKEN, "The site changed something") \
    X(T_ERR_BROKEN_TEXT, "pipe is already looking for a fix. Try again in a moment.") \
    X(T_ERR_PLAYBACK, "Playback stopped") \
    X(T_ERR_NO_STREAM, "No playable version of this video was found.") \
    X(T_SUBSCRIBE, "Subscribe") X(T_SUBSCRIBED, "Subscribed") X(T_SAVE, "Save") \
    X(T_REMOVE_SAVED, "Remove from saved") X(T_REMOVE_HISTORY, "Remove from history") \
    X(T_COPY_LINK, "Copy link") X(T_COPIED, "Link copied") \
    X(T_GO_CHANNEL, "Go to channel") X(T_OPEN_BROWSER, "Open in browser") \
    X(T_NOW_SAVED, "Saved to your library") X(T_NOW_UNSAVED, "Removed from saved") \
    X(T_NOW_SUBSCRIBED, "Subscribed. New videos appear on Home.") X(T_NOW_UNSUBSCRIBED, "Subscription removed") \
    X(T_SHOW_MORE, "Show more") X(T_SHOW_LESS, "Show less") \
    X(T_COMMENTS, "Comments") X(T_NO_COMMENTS, "No comments to show") X(T_MORE_COMMENTS, "More comments") \
    X(T_RELATED, "More like this") X(T_UP_NEXT, "Up next") X(T_PLAY_NOW, "Play now") X(T_CANCEL, "Cancel") \
    X(T_LIVE, "LIVE") X(T_LIST, "PLAYLIST") \
    X(T_QUALITY, "Quality") X(T_SPEED, "Speed") X(T_CAPTIONS, "Captions") X(T_AUTO, "Automatic") X(T_OFF, "Off") \
    X(T_NORMAL, "Normal") X(T_AUTO_CAPTION, "automatic") X(T_PLAYBACK, "Playback") X(T_NO_CAPTIONS, "No captions") \
    X(T_CAPTIONS_FAILED, "The captions could not be loaded") \
    X(T_LOOK, "Look") X(T_THEME, "A bright background, for daytime.") X(T_LIGHT, "Light theme") \
    X(T_QUALITY_LIMIT, "Highest quality") \
    X(T_QUALITY_LIMIT_TEXT, "Automatic follows the screen and the connection.") \
    X(T_SAVER, "Save data") X(T_SAVER_TEXT, "Plays at 480p or lower.") \
    X(T_AUTOPLAY, "Autoplay") X(T_AUTOPLAY_TEXT, "Plays the next video when one ends.") \
    X(T_CAPTIONS_TEXT, "Shows captions whenever a video has them.") \
    X(T_PRIVACY, "Privacy") X(T_CLEAR_HISTORY, "Clear history") \
    X(T_CLEAR_HISTORY_TEXT, "Everything you watched and searched, kept only on this device.") \
    X(T_CLEAR, "Clear") X(T_CLEAR_SURE, "Really clear") X(T_CLEARED, "History cleared") \
    X(T_ABOUT, "About") X(T_VERSION, "pipe") X(T_EXTRACTOR, "yt-dlp") X(T_LAST_CHECK, "Last check") \
    X(T_CHECK_NOW, "Check now") X(T_CHECKING, "Checking") \
    X(T_UPDATES_TEXT, "Updates install themselves, even while a video plays.") \
    X(T_NEVER, "never") X(T_STARTING, "starting") X(T_UPDATE_DOWNLOADING, "Downloading") \
    X(T_UPDATE_READY, "Switching over") X(T_UPDATES_OFF, "Updates are off in this build") \
    X(T_NO_HISTORY, "Nothing watched yet") X(T_NO_HISTORY_TEXT, "Videos you watch are listed here, only on this device.") \
    X(T_NO_SAVED, "Nothing saved yet") X(T_NO_SAVED_TEXT, "Save a video to find it here again.") \
    X(T_NO_SUBS, "No subscriptions yet") X(T_NO_SUBS_TEXT, "Subscribe to a channel and its videos appear on Home.") \
    X(T_EMPTY_LIST, "This list is empty") X(T_EMPTY_FEED, "Nothing to show right now") \
    X(T_EMPTY_FEED_TEXT, "Pick other topics above, or search.") \
    X(T_KEY_SPACE, "Space") X(T_KEY_HINT, "Hold OK to take the suggestion. Back leaves the keyboard.") \
    X(T_LANGUAGE, "Language") X(T_LANGUAGE_TEXT, "For all texts and for what Home looks for.") \
    X(T_LANGUAGE_AUTO, "Same as the device") \
    X(T_KEYBOARD, "Second keyboard") X(T_KEYBOARD_TEXT, "One key of the TV keyboard switches between two alphabets.") \
    X(T_PLAY_NEXT, "Play next") \
    X(T_QUEUE_ADD, "Add to queue") \
    X(T_QUEUE_REMOVE, "Remove from queue") \
    X(T_QUEUED, "Added to the queue") \
    X(T_QUEUE, "Queue") \
    X(T_NOT_INTERESTED, "Not interested") \
    X(T_HIDE_CHANNEL, "Never suggest this channel") \
    X(T_NOW_HIDDEN, "Understood. Home learns from this.") \
    X(T_CHAPTERS, "Chapters") \
    X(T_SLEEP, "Sleep timer") \
    X(T_SLEEP_END, "When this video ends") \
    X(T_SLEPT, "Paused by the sleep timer") \
    X(T_N_MINUTES, "{} minute|{} minutes") \
    X(T_NEW_VIDEOS, "New from your subscriptions") \
    X(T_BECAUSE, "Because you watched “{}”") \
    X(T_SUGGEST, "Search suggestions") \
    X(T_SUGGEST_TEXT, "What you type is sent to YouTube, which answers with suggestions.") \
    X(T_SKIP, "Skip sponsors") \
    X(T_SKIP_TEXT, "Jumps over what viewers marked in SponsorBlock.") \
    X(T_SKIP_1, "Sponsors") \
    X(T_SKIP_2, "All advertising") \
    X(T_SKIP_3, "Ads, intros, endings") \
    X(T_SKIPPED, "Skipped {} s") \
    X(T_VOTES, "Likes and dislikes") \
    X(T_VOTES_TEXT, "Asks Return YouTube Dislike about each video you open.") \
    X(T_SIZE, "Size") \
    X(T_SIZE_TEXT, "Of texts, pictures and buttons.") \
    X(T_VIEW, "View") \
    X(T_VIEW_TEXT, "TV has big pictures and works with arrows alone. It needs a wide screen.") \
    X(T_VIEW_DESKTOP, "Desktop") \
    X(T_VIEW_TOUCH, "Touch") \
    X(T_VIEW_TV, "TV") \
    X(T_HOME_SEARCH, "Home and search") \
    X(T_SAVE_TO, "Save to a list") \
    X(T_NEW_LIST, "New list") \
    X(T_WATCH_LATER, "Watch later") \
    X(T_FAVOURITES, "Favourites") \
    X(T_DELETE_LIST, "Delete list") \
    X(T_PLAY_ALL, "Play all") \
    X(T_SORT_NEW, "Added last") \
    X(T_SORT_TITLE, "Title") \
    X(T_SORT_CHANNEL, "Channel") \
    X(T_SORT_LENGTH, "Shortest first") \
    X(T_RETRY_IN, "Trying again in {} s") \
    X(T_STAGE_FIND, "Finding the video") \
    X(T_STAGE_OPEN, "Opening") \
    X(T_STAGE_BUFFER, "Loading") \
    X(T_ABOUT_SECONDS, "about {} s") \
    X(T_SOURCES, "Looking for videos  {}") \
    X(T_REPEAT_OFF, "Repeat off") \
    X(T_REPEAT_ALL, "Repeat all") \
    X(T_REPEAT_ONE, "Repeat this video") \
    X(T_SHUFFLED, "Queue shuffled") \
    X(T_PLAYED, "Played") \
    X(T_NOW_PLAYING, "Now playing") \
    X(T_EMPTY_QUEUE, "Nothing is waiting") \
    X(T_EMPTY_QUEUE_TEXT, "Hold a video and choose “Add to queue”.") \
    X(T_SOUND_ONLY, "Audio only") \
    X(T_SOUND_ONLY_TEXT, "For music: loads no picture, saves data and battery. Tap the headphones to switch.") \
    X(T_SOUND_ON, "Audio only: on") \
    X(T_SOUND_OFF, "Audio only: off") \
    X(T_SONGS, "Songs") \
    X(T_VIDEOS, "Videos") \
    X(T_NOW, "just now") \
    X(T_VOLUME, "Volume") \
    X(T_MINUTES_AGO, "{} minute ago|{} minutes ago") X(T_HOURS_AGO, "{} hour ago|{} hours ago") \
    X(T_DAYS_AGO, "{} day ago|{} days ago") X(T_WEEKS_AGO, "{} week ago|{} weeks ago") \
    X(T_MONTHS_AGO, "{} month ago|{} months ago") X(T_YEARS_AGO, "{} year ago|{} years ago") \
    X(T_N_VIEWS, "{} view|{} views") X(T_N_WATCHING, "{} watching") \
    X(T_THOUSAND, "K") X(T_MILLION, "M") X(T_BILLION, "B") X(T_DECIMAL, ".") \
    X(T_TOPIC_NAMES, "Music|Science|Technology|Nature|Cooking|History|Gaming|News|Sport|Making things|Travel|Comedy|Film|Space") \
    X(T_TOPIC_QUERIES, "new music|science explained|technology review|nature documentary|cooking recipe|history documentary|" \
      "gameplay|news today|sport highlights|workshop build|travel film|stand up comedy|short film|space exploration")

typedef enum {
#define X(id, text) id,
    UI_STRINGS(X)
#undef X
    UI_STRING_COUNT
} TextId;

// Languages. 0 is English. Forms of a text that depend on a number are separated by '|', "{}" is where the
// number or word goes.
enum { UI_LANGUAGES = 8 };
const char *lang_code(int lang);                  // "de"
const char *lang_name(int lang);                  // "Deutsch"
int lang_find(const char *tag);                   // "de-AT", "de_DE.UTF-8" -> German; -1 if there is no such language
int lang_plural(int lang, i64 n);                 // which form
const char *text_in(int lang, TextId id);
Str text_part(const char *s, int i);              // the i-th part between '|', or the last one there is

// Topics: the key is stored and never changes, the name is shown, the query is what is searched.
enum { UI_TOPICS = 14 };
const char *topic_key(int i);
Str topic_name(int lang, int i);
Str topic_query(int lang, int i);

typedef const char *const Texts[UI_STRING_COUNT];
extern Texts texts_de, texts_es, texts_fr, texts_pt, texts_tr, texts_ru, texts_ar;
#endif
