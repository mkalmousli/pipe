# Worker protocol

`worker.py` runs in its own process and loads yt-dlp (upstream's zipapp, unmodified). One JSON object per
line, UTF-8, on stdin and stdout; stderr is a log. EOF on stdin ends the worker. Several requests may run at
once; answers carry the request's `id` and may come in any order.

Start: `python -I -u worker.py --ytdlp FILE [--qjs FILE] [--cache DIR] [--code DIR]`

- On Android `-s -P -u` instead, because `-I` ignores `PYTHONHOME`. The script switches yt-dlp's plugins off; it reads no configuration, cookies or netrc.
- `--qjs` may also be a `node` (told by the file name). Without it, full answers have fewer streams.
- `--cache` may be emptied at any time. Each yt-dlp version keeps its own folder in it.
- `--code` is a lasting folder (`<data>/extractor/code`): yt-dlp is unpacked there once per version, so Python can keep
  its compiled files, and the worker cleans it up itself. Without it, or if it is damaged, the zipapp is used directly.
- On Linux, Android and macOS start it as leader of its own process group (`setpgid(0,0)`): at its end it kills that
  group, so that no QuickJS is left (it then ends by SIGKILL, which is normal). On Windows a job object has to do that, and limit the memory.
- It may exit at any time (out of memory: exit without an answer). Start a new one and ask again.

First line from the worker: `{"event":"ready","version":"2026.12.22.232701","python":"3.14.11"}`
or `{"event":"broken","message":"..."}`, after which it exits with code 3. Requests sent before `ready` are answered after it.

| Request | Answer |
|---|---|
| `{"id":1,"op":"search","q":"...","offset":0,"count":24}` | `{"id":1,"ok":true,"items":[VIDEO],"more":true}` |
| `{"id":2,"op":"list","url":"...","offset":0,"count":24}` | the same plus `"list":VIDEO` |
| `{"id":3,"op":"resolve","url":"...","stage":"quick"}` | `{"id":3,"ok":true,"video":VIDEO,"description":"","streams":[STREAM],"captions":[CAPTION],"durable":false}` |
| `{"id":4,"op":"resolve","url":"...","stage":"full"}` | the same |
| `{"id":5,"op":"comments","url":"...","offset":0,"count":20}` | `{"id":5,"ok":true,"comments":[COMMENT],"more":false}` |
| `{"id":8,"op":"related","url":"...","title":"...","offset":0,"count":24}` | like search: what the site shows beside this video, else a search for the title |
| `{"id":7,"op":"songs","q":"lofi","offset":0,"count":24}` | like `search`, but songs with their artists |
| `{"id":7,"op":"radio","url":"…","title":"…","offset":0,"count":24}` | like `related`: music that goes on from this song |
| `{"id":9,"op":"suggest","q":"lofi h","lang":"en"}` | `{"id":9,"ok":true,"words":["lofi hip hop"]}`; never waits for other requests, empty if anything goes wrong |
| `{"id":10,"op":"extra","url":"...","what":"sd"}` | `{"id":10,"ok":true,"skips":[{"from":MS,"to":MS,"level":1}],"likes":-1,"dislikes":-1}`; s: SponsorBlock, d: Return YouTube Dislike. Level 1 sponsors, 2 own ads, 3 intros and the like |
| `{"id":6,"op":"probe"}` | `{"id":6,"ok":true}` if a real video resolves fully, bytes at 90 % of an audio file can be read AND the search finds something |
| `{"id":7,"op":"cancel","target":3}` | none; request 3 answers with `cancelled` at once, or has already answered |

`id` is an integer, unique among the open requests. Every request gets exactly one answer. A line that is not a valid
request, or longer than 1 MB, is ignored. Six requests run at once (two full resolves), the others wait their turn.
`count` is at most 100. A page can be shorter than `count` while `more` is true: the next `offset` is always
the old one plus `count`.

Answers to `resolve` can have more fields:
- `"chapters":[{"at":SECONDS,"title"}]`, in order, at least two or none.
- `"durable":true`: nothing better will come. A quick answer with it makes the full request superfluous: cancel it.
  That is so for every site except YouTube.
- `"degraded":true` (full only): usable, but yt-dlp could not solve the JavaScript challenges. A reason to look for a
  newer yt-dlp in the background, not to ask again.

If the address is a list, `resolve` answers with `video.is_list` true and no streams: open it with `list`. The other
way round, `list` for a single video gives a list with that one item. An item's `url` can end in `#pipe-entry=N`
(a video without an address of its own): pass it back unchanged.

Lists: a YouTube channel means its videos. Related videos: `list` with `https://www.youtube.com/watch?v=ID&list=RDID`
gives YouTube's mix, or a search for the title where YouTube has no mix (it has them mostly for music); ID itself is
left out. The program itself just searches for the title, which costs YouTube fewer requests. Direct links (.mp4, .m3u8, ..., Cloudflare Stream pages) are answered without the network and without yt-dlp:
codecs are then `unknown`, height, size and duration are unknown.

Failure: `{"id":1,"ok":false,"error":"offline|unavailable|login|broken|cancelled","message":"..."}`.
`broken` means yt-dlp itself failed: the program then looks for a newer yt-dlp and asks again. YouTube refusing the network ("not a bot") is `login`, not
`broken`: a newer yt-dlp does not help, only waiting does. During a probe everything but `broken` means "not known". `message` is always for people.

- VIDEO `{"id","url","title","channel","channel_url","thumb","published","duration","views","live","is_list"}`; unknown numbers are -1, unknown strings "". `thumb` is JPEG/PNG/WebP, about 480 px wide for items.
- STREAM `{"id","url","headers":{},"vcodec","acodec","height","fps","bitrate","bytes","hls"}`; no DRM, no storyboards. Missing track: "", codec not known: "unknown".
  Best first; one language only, the original. Unknown height, fps, bitrate (bit/s) and bytes are 0.
- CAPTION `{"lang","name","url","auto"}` in WebVTT. COMMENT `{"author","text","published","likes"}`.

## Timings (2026-12-24, desktop, Python 3.14, other builds running: `tests/net_worker.py`)

Ready 0.8-2.3 s. Search 2.5-3.1 s, its next page 0.9-1.1 s. Channel 0.8-1.1 s. Related 1.2-1.5 s with a mix; without
one 5-6.4 s, less once the video has been resolved. Quick 1.5-3.3 s. Full 21.6 s with an empty cache, then 4.1-10.4 s.
Comments 3.7-4.9 s, the second page is there already. Probe 10-13 s. Memory up to 240 MB, plus QuickJS while it solves.

## Why two stages (measured 2026-12-24)

- quick: yt-dlp is told that there is no JavaScript runtime and itself picks the client that needs none. 1.6 s. For some videos its links
  answer 403 after the first minute.
- full: upstream's defaults. The JavaScript solve costs 10 s in QuickJS once per YouTube player version, then about
  2 s per video, because the worker switches on `_ENABLE_PREPROCESSED_PLAYER_CACHE` (a private name: if it is gone, carry on without).
- Both return byte-identical files for equal stream ids (format number, modification time and track, taken from the link), so the player continues at the same byte with the new link.

Private names of yt-dlp are only ever used behind `getattr` with a fallback: an update must never break the worker.
