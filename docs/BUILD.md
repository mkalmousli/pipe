# Building

`make` compiles `build.c` into `out/build` and runs it. That program is the whole build system: it finds the sources, compiles
them in parallel, and rebuilds only what changed.

| Command | Result |
|---|---|
| `make kit` | FFmpeg, dav1d, Python, QuickJS and yt-dlp in `~/.cache/pipe-kit` (or `$PIPE_KIT`); versions and checksums in `tools/kit.txt` |
| `make` | `out/linux/`: the program, the core and the runtime |
| `make run` | builds and starts it |
| `make FAKE=1` | the interface with made-up videos and no network, for work on `core/ui` |
| `make release` | optimised build in `out/linux-release/` |
| `make test`, `make test T=http` | all tests, or one of them, under the sanitizers |

## Packages

Ubuntu 24.04; `.github/workflows/ci.yml` has the full list including what the tests need:

    clang-18 lld-18 llvm-18 ninja-build meson python3 libx11-dev libxi-dev libxss-dev libxcursor-dev
    libgl-dev libegl-dev libgles-dev libasound2-dev libpulse-dev

## Settings for releases

| Variable | Meaning |
|---|---|
| `PIPE_FEED` | folder URL where the built program looks for updates |
| `PIPE_UPDATE_PUBKEY` | public key, 64 hex digits, that updates must be signed with |
| `PIPE_BUILD` | fixed build number, so that all platforms of one release share it |
