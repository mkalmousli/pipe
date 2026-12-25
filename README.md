<div align="center">
<img src="assets/pipe.svg" width="96" alt="">

# pipe

**A small, fast video client written in C. It updates itself while your video keeps playing.**

[![build](https://github.com/mkalmousli/pipe/actions/workflows/ci.yml/badge.svg)](https://github.com/mkalmousli/pipe/actions/workflows/ci.yml)
[![release](https://img.shields.io/github/v/release/mkalmousli/pipe?label=release&color=e32d46)](https://github.com/mkalmousli/pipe/releases/latest)
[![licence](https://img.shields.io/badge/licence-GPL--3.0--or--later-blue)](LICENSE)

<img src="docs/images/desktop.webp" width="860" alt="A video page on the desktop">

<img src="docs/images/tv.webp" width="610" alt="A video on a TV with the comments beside it, driven by a remote">&nbsp;<img src="docs/images/phone.webp" width="164" alt="A video page on a phone">

<img src="docs/images/tv-search.webp" width="610" alt="Typing on a TV: suggestions and results beside the letters">

<sub>The desktop, TV and phone layouts, drawn by pipe with made-up videos.</sub>
</div>

## What it does

- **Plays** YouTube, the other sites [yt-dlp](https://github.com/yt-dlp/yt-dlp) supports, and direct HLS and MP4 links such as
  Cloudflare Stream.
- **No account.** Subscriptions, history and saved videos stay in a file on your device.
- **Home is only suggestions**, what YouTube shows beside the videos you watched with interest. Topics and new videos have their own page.
- **Search suggestions** come from YouTube while you type; one switch in the settings turns that off.
- **Audio only.** One tap on the headphones and only the sound is loaded, for music and for the car. Search then looks
  for songs, and what follows is more of the same music.
- **A queue you can shape.** Drag, remove, shuffle, repeat, save as a list; on Android all of it is in the media notification.
- **A TV view with everything beside the video.** Comments, chapters and what comes next, while it plays.
- **Skips sponsors.** Parts that viewers marked in [SponsorBlock](https://sponsor.ajay.app) (data: CC BY-NC-SA 4.0) are jumped
  over, as many kinds as you choose. pipe sends the first four letters of a hash, not which video you watch.
- **Likes and dislikes.** The dislikes come from [Return YouTube Dislike](https://returnyoutubedislike.com), which is told the id
  of the video you open. One switch turns that off.
- **Your own lists.** Favourites, watch later and more, to sort, play in one go and find under Library.
- **Any view on any device.** The TV view, four sizes and a light theme are a setting away.
- **Tries again by itself** when the connection breaks. A ring around the play button shows how far it is and when it tries.
- **One interface** for mouse, touch and remote control.
- **Made for a remote.** Suggestions and results appear while you type, holding OK takes a suggestion, and each setting
  changes with left and right.
- **Speaks** English, German, Spanish, French, Portuguese, Turkish, Russian and Arabic, with a TV keyboard for each.
- **Starts playing early.** It begins with the first usable link and switches to longer-lasting ones unnoticed.
- **Follows the sites.** The official yt-dlp nightly builds are fetched, checked and tried out in the background. Nothing in
  the C code knows how a web site works.
- **Updates in place.** A new version takes over between two frames. The picture stays, the sound does not break.

## Install

**Linux, x86-64**, glibc 2.35 or newer (Ubuntu 22.04, Debian 12, Fedora 36 and later):

```sh
curl -fsSL https://github.com/mkalmousli/pipe/releases/latest/download/install.sh | sh
```

It installs for your user only, needs no root, and adds a menu entry. To remove it, run the same script with `--remove`.
You install once; app and extractor updates then arrive by themselves.

## Where it runs

| System | State |
|---|---|
| Linux (X11, or Wayland through XWayland) | works |
| Android and Android TV | early releases: `pipe-android.apk`, updates itself while it runs |
| Windows | code is there, not built or tested as a whole yet |
| macOS | code is there, never built yet |

## How the update works

The installed program is a thin shell. Everything you see and hear is one signed file, the core. When a new core is
released, pipe checks its signature, loads it beside the running one and lets it prepare while the old one keeps drawing.
Then it swaps them between two frames. A video that is playing stays with the old code until it ends. A core that crashes
is dropped at the next start and never tried again. More in [docs/UPDATES.md](docs/UPDATES.md).

## Build

```sh
make kit     # once: FFmpeg, dav1d, Python, QuickJS
make         # build
make run     # start it
make test    # tests under address, undefined-behaviour and thread sanitizers
```

[docs/BUILD.md](docs/BUILD.md) lists the packages. To find your way around, start with
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md); the rules for changes, for people and for coding agents, are in
[AGENTS.md](AGENTS.md).

If a site stops working, it is nearly always fixed in yt-dlp first, and pipe picks that up by itself.

## Licence

pipe is free software under the [GNU GPL, version 3 or later](LICENSE). The parts it builds on and their licences are listed in
[THIRD_PARTY.md](THIRD_PARTY.md).

pipe is not affiliated with YouTube, Google, Cloudflare or the yt-dlp project. Please follow the terms of the sites you use.
