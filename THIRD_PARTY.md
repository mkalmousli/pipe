# Third-party software

pipe itself is GPL-3.0-or-later (see `LICENSE`). It is built from and shipped with the work of others, each under
its own licence. Exact versions and checksums: `third_party/VERSIONS.md` and `tools/kit.txt`.

| Part | Used for | Licence |
|---|---|---|
| [FFmpeg](https://ffmpeg.org) | demuxing and decoding | LGPL-2.1-or-later (built without GPL or nonfree parts) |
| [dav1d](https://code.videolan.org/videolan/dav1d) | AV1 | BSD-2-Clause |
| [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) | HTTPS | Apache-2.0 OR GPL-2.0-or-later |
| [Monocypher](https://monocypher.org) | update signatures | BSD-2-Clause OR CC0-1.0 |
| [libwebp](https://chromium.googlesource.com/webm/libwebp) | WebP pictures | BSD-3-Clause |
| [stb](https://github.com/nothings/stb) | JPEG, PNG, fonts | MIT OR public domain |
| [Inter](https://github.com/rsms/inter) | typeface | OFL-1.1 |
| [yt-dlp](https://github.com/yt-dlp/yt-dlp) | finding videos and streams, separate process | Unlicense; its release files bundle parts under ISC and MIT |
| [CPython](https://python.org) | runs yt-dlp, separate process | PSF-2.0 |
| [QuickJS-ng](https://github.com/quickjs-ng/quickjs) | runs scripts for yt-dlp, separate process | MIT |
| [Mozilla CA list](https://curl.se/docs/caextract.html) | trusted certificates | MPL-2.0 |

FFmpeg's exact build options and source address are in `tools/kit_ffmpeg.py` and `tools/kit.txt`; `make kit` rebuilds it.
