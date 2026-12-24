# The interface (core/ui)

State is retained in `Ui` (ui.h), drawing is immediate: every frame draws everything visible from that state.
An element registers itself with `hit()` while it is drawn. Events are matched against what the last drawing
registered, and the element learns about its click from `hit()` in the next drawing. When several events come in one
frame, it is drawn again between them. Nothing moving means no frame: `ui_need(ui, ns)` asks for the next one.

| Files | Job |
|---|---|
| ui.c, input.c, keys.c, nav.c | frame, pointer and touch, keys, stack of pages |
| focus.c, scroll.c, anim.c | arithmetic only: spatial focus, scroll physics, small motions |
| draw.c, icons.c, widgets.c, cards.c, menu.c, shell.c, field.c, format.c | what screens are made of |
| screen_*.c, feed.c | home (feed mixed on the device), search, lists and library, settings, video page |
| watch.c, watch_act.c, player_view.c, player_controls.c, captions*.c | the open video |
| item.c, store.c, store_file.c | what is kept in `state.json`, written by its own thread |
| state_json.c | everything one core hands to the next |
| strings.h, theme.h | all texts, all colours and sizes |

Rules
- Pages change only in `nav_apply`, after drawing. Asking for it during drawing is fine.
- Something new on screen that must survive a swap goes into state_json.c, and into the test in tests/test_ui.c.
- Lengths are design units through `UX()`. A TV is always 600 units high, whatever the host says about its scale.
- Lists register items up to one screen beyond the edge, so the focus can walk on and pull the page along.
- Everything must be reachable with four arrows, OK and Back.

## Working without a network

    make FAKE=1 && out/fake/pipe

`tests/fakes` then replaces extractor, network, player and updater: sixty invented videos, painted thumbnails, a moving
test picture. Search for `offline`, `broken` or `nothing` to see how that looks. `PIPE_FORM=touch|tv`, `PIPE_SIZE`,
`PIPE_SCALE`, `PIPE_SCRIPT` and `PIPE_SHOT` work as described in host/host_linux_testio.c.

Tests: `make test T=test_ui`.
