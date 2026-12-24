# Architecture

    host (small, installed once)         window, input, GL context, module loading, rollback
      └─ core.so (signed, swapped live)  everything you see and hear
           ├─ ui/       screens, focus, navigation
           ├─ gfx/      drawing on GL
           ├─ media/    player: FFmpeg demux and decode, audio output, clock, range reader
           ├─ net/      HTTP over mbedTLS
           ├─ extract/  talks to the worker, keeps yt-dlp current
           └─ update/   finds, verifies and hands over a new core
    worker (own process)                 Python + QuickJS + upstream yt-dlp

Three things update by themselves, separately:

| What | From | How it takes effect |
|---|---|---|
| yt-dlp (site knowledge, changes weekly) | its own nightly releases, checksum and signature checked | new worker beside the old one, probed with a real video, then takes over |
| core (the app) | the signed feed | swapped between two frames; a playing video runs on in the old code |
| host | the feed (desktop) or a new APK | next start; needed only when the ABI changes |

## A live swap

1. `update/` downloads `core.<ext>` and `core.meta` into `<data>/cores/<build>/`, checks signature and hash, calls `offer_core`.
2. The host checks both again, loads the module on a side thread and runs `self_test`.
3. The old core keeps drawing. Between its frames the new one gets a small time budget in `prepare` for shaders,
   fonts and the pictures on screen.
4. In one frame: `old.handoff` → `new.adopt` → `new.frame`. UI state travels as JSON, the player as a live object.
5. The old module stays loaded until its threads and its player are finished (`retired`), then it is unloaded.

If the new core crashes or never draws, the next start sees the trial mark it left and goes back to the previous core;
that build is not tried again. The core shipped with the install is always there as the last resort.

## Files and ownership of platforms

`x_linux.c`, `x_windows.c`, `x_android.c`, `x_macos.c`, `x_posix.c` (all but Windows) are compiled only there;
everything else everywhere. Core = `core/**/*.c`, host = `host/*.c` + `core/base/*.c` + `core/update/meta.c` + monocypher.

## Data

`<data>/state.json` settings, subscriptions, history · `<data>/cores/` · `<data>/extractor/<version>/yt-dlp` ·
`<cache>/images`, `<cache>/player` (yt-dlp cache).
