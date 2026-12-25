# The interface (core/ui)

State is retained in `Ui` (ui.h), drawing is immediate: every frame draws everything visible from that state.
An element registers itself with `hit()` while it is drawn. Events are matched against what the last drawing
registered, and the element learns about its click from `hit()` in the next drawing. When several events come in one
frame, it is drawn again between them. Nothing moving means no frame: `ui_need(ui, ns)` asks for the next one.

| Files | Job |
|---|---|
| ui.c, input.c, keys.c, nav.c | frame, pointer and touch, keys, stack of pages |
| focus.c, scroll.c, anim.c | arithmetic only: spatial focus, scroll physics, small motions |
| motion.c, gesture.c | springs, how pages are put together while they move, what fingers mean |
| draw.c, icons.c, widgets.c, cards.c, menu.c, shell.c, field.c, format.c | what screens are made of |
| ring.c, notes.c | rings (progress, busy, countdown); loader, toast icons, eye and clock line, votes bar |
| screen_*.c, feed.c | home (feed mixed on the device), search, lists and library, settings, video page |
| watch.c, watch_act.c, player_view.c, player_controls.c, captions*.c | the open video |
| tv_keyboard.c, complete.c | the letters of a TV, and guesses at what is being typed |
| strings.c, lang_*.c | all texts in all languages, plurals, topics |
| item.c, store.c, store_file.c | what is kept in `state.json`, written by its own thread |
| state_json.c | everything one core hands to the next |
| strings.h, theme.h | all English texts, all colours and sizes |

Rules
- Pages change only in `nav_apply`, after drawing. Asking for it during drawing is fine.
- Something new on screen that must survive a swap goes into state_json.c, and into the test in tests/test_ui.c.
- Lengths are design units through `UX()`. A TV is always 600 units high, whatever the host says about its scale.
- Lists register items up to one screen beyond the edge, so the focus can walk on and pull the page along.
- Everything must be reachable with four arrows, OK and Back.
- A new text goes into strings.h and every lang_*.c; test_ui_logic fails if a longer one is missing. A new language is
  one file, one line in strings.c, its plural rule and its letters in tv_keyboard.c.

## Fingers

On a touch screen everything that moves is a spring (motion.c): a finger sets its value, letting go hands over the speed, and
a new touch may take hold at any moment. gesture.c decides what a movement means from where it began:

| Where | Movement | What happens |
|---|---|---|
| picture of the video | down / up | becomes the small player / fills the screen |
| | sideways | seeks, the width of the screen is 90 s |
| | held | double speed until let go |
| | tapped twice at a side | 10 s back or on |
| whole screen | down, or up and down on the right | leaves it, volume |
| | two fingers | fills the screen or shows everything |
| small player | up / sideways | opens it / ends it |
| a tab | sideways | the tab beside it |
| a pushed page | to the right | back |
| home, at the top | down | new videos |
| a card, held | | its menu; that goes away downwards |

- The system's back gesture (Android 14 on) moves the same springs: PIPE_EV_BACK_MOVE.
- Two pages are drawn only while they move, and what one covers of the other is clipped away. At rest nothing is drawn at all.
- Plain rectangles, text and square pictures use a shader without branches (`PROGRAM_FLAT`); do not paint what a picture will cover.
- Taking hold of a new thing: a `Spring` and a `Grip` in ui.h, a line in each switch of gesture.c, and a case in tests/test_touch.c.

## A remote

Every press counts; tests/test_tv.c measures the letters.

- OK held: the menu of a card, or on a letter the best suggestion. Back: to the letters or the top, then the rail, then out.
- Resting on a tab opens it. Right leads back to where the viewer was. The letters are a ring, no edge is a dead end.
- Settings are pages by topic (`topics` in screen_settings.c); resting on a topic shows its page. A setting with several
  values opens a list (`menu_choice`, the answer comes with `dropdown_picked`) and changes
  with left and right (`HIT_ADJUST`). An arrow held while seeking gets faster.
- Typing looks results up after a pause of 0.9 s (`live_search`). Suggestions come only from what is on the device.

## Working without a network

    make FAKE=1 && out/fake/pipe

`tests/fakes` then replaces extractor, network, player and updater: sixty invented videos, painted thumbnails, a moving
test picture. Search for `offline`, `broken` or `nothing` to see how that looks. `PIPE_FORM=touch|tv`, `PIPE_SIZE`,
`PIPE_SCALE`, `PIPE_SCRIPT` and `PIPE_SHOT` work as described in host/host_linux_testio.c.

Tests: `make test T=test_ui`.

## Right to left
In Arabic every x counts from the right edge: `gfx_mirror` flips the position of what is drawn, `input_event` flips
pointers and the left and right keys, so pages are written once. Text, pictures and most icons are not turned; arrows
are. The player keeps its direction in every language: what it draws is between `plain_begin` and `plain_end`.

## What Home shows
Only what the site itself suggests beside the videos that were watched gladly (`X_RELATED`). `taste.c` weighs channels and
title words by how much of a video was watched, how long ago, and what was hidden; `feed.c` sorts by that, age and views,
keeps channels apart, and leaves every sixth place to something the taste would not have chosen. While fewer than three
videos were liked, the topics chosen at the first start fill the page. All of it stays on the device.

## Topics
`screen_topics.c`: a tile per topic, below it what a search for `topic_query` finds, kept for half an hour (`Ui.topics`).
The first tile is what is new in the subscriptions (`store.shelf_new`, collected by `feed.c`). On a TV resting on a tile
opens it.

## Colours
`theme.h` holds all of them. Red is the brand (`accent`), amber means trouble (`danger`), and on a TV the frame around what
is focused is white. The mark is one path, drawn by `draw_mark`, `assets/pipe.svg` and `ic_mark.xml` alike.

## Search
`complete.c` guesses from this device at once; `suggest.c` adds what the site suggests, asked after a pause of 140 ms and
only while "Search suggestions" is on in the settings. On a TV the row above the letters holds the ones that probably
follow (`next_letters`); after one of them the focus is on the next guess. Results appear for the likely meaning while
the last word is unfinished.

## Below a video
Phones and TVs show one section at a time, `Page.tab`: up next, comments, about. On the desktop everything is in sight. A
comment that names a moment leads there. `extras.c` holds what makes watching smoother: `watch_skip` jumps over a part once,
so going back into it shows it; `retry_due` tries again after 3, 8, 20 and 45 s; `loading_note` (notes.c) fills a ring by the
time the last videos needed (`Settings.load_ms`) and lights an icon per stage. A toast gets its icon from its text
(`sign_of`), so a swap needs nothing new.

## Queue, notification, audio only
- `queue.c` owns the order: `store.queue` waits, `store.played` lies behind. `watch_prev`, `watch_next` and `watch_play_next`
  are the only ways through it; buttons, keys and the notification all end there.
- `now.c` tells the host what plays (`PipeHost.now_playing`), after every frame and only when something changed. The host
  answers with keys and `PIPE_EV_SEEK`.
- Audio only is `Settings.sound_only`. `watch_limit()` turns it, or an app nobody looks at, into a max_height of -1: the
  player then drops the picture and the sound plays on. `sound_button()` is the one switch, wherever it is drawn.

## The TV page of a video
- `screen_tv.c`. `Watch.panel` says what is beside the picture; menus of the player take the same place. Back closes it.
- Scrolling down lays the rows over the running video.
