# Live update, checked from outside

`run.sh DIR` (folder made by `build.sh DIR`, some minutes): 50 swaps in a row, context loss, broken cores, kill -9 at
random moments, with small test cores. `live.sh`, described here, runs the real app on a private X server while a clip plays, lets it update itself, records screen and sound, and
prints how long any picture stood still. Not part of `make test`: it needs Xvfb, ffmpeg and about 25 seconds.

1. `export XDG_CONFIG_HOME=$DIR/cfg PIPE_FEED=http://127.0.0.1:18555`: a throwaway key, never the real one.
2. Build `tools/release.c`, run `release keygen`, `make`, copy `out/linux/{pipe,core.so,runtime}` to `$DIR/app`.
3. `touch core/core.c`, `make`, `release sign out/linux/core.so --platform linux-x86_64 --build N ... -o $DIR/feed`.
4. `$DIR/www/clip.mp4`: 720p, 30 fps, sine tone. `$DIR/pa`: empty. `fake_asound.c` built as `$DIR/lib/libasound.so.2`.
5. `PIPE_SWAP_DIR=$DIR ./live.sh swap 1`, and `./live.sh base 0` without an update to compare.
6. Build again without these variables afterwards.

Measured 2026-12-24 (software rendering): handover 0.4 ms, longest prepare slice 2.8 ms, 0 breaks in the tone, held
pictures the same as without an update except one 67 ms picture in one of two runs. `crash_core.c`: the app dies once,
the next start uses the old core and never tries that build again.
