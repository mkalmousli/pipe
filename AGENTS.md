# Working on pipe

pipe is a video client in C11: YouTube and everything else yt-dlp supports, plus direct HLS/MP4 links such as
Cloudflare Stream. Read `docs/ARCHITECTURE.md` first; `abi/pipe_abi.h` is the contract everything hangs on.

## Rules
- C11 + pthreads. `-Wall -Wextra -Wshadow -Werror`, clean under ASan, UBSan and TSan. No C++, no frameworks.
- A `.c` file has at most 500 lines and one job; its header says what it offers. Split before it grows past that.
- Comments say why, or state a rule the code cannot show. Plain, short sentences.
- Memory: `xalloc`/`Arena` from `core/base/base.h`. One owner per allocation, named in the header. No raw
  `strcpy/strcat/sprintf/atoi`. Sizes from the network are checked before use; arithmetic on them cannot overflow.
- Never block the main thread: no file, network or lock that another thread holds during slow work.
- Every thread has an owner that stops it. A core that was replaced must be able to end ALL its threads, otherwise it
  can never be unloaded. No detached threads, no `atexit`, no thread-local destructors.
- No mutable globals in the core, except the ones in `core/base/log`. Two cores live in one process during a swap.
- In the ABI only append to structs. Read `abi/pipe_abi.h` before touching it.
- No web site knowledge in C. If a site breaks, the fix is upstream in yt-dlp.
- Keys, tokens and personal data never go into the repository or into logs. Do not log full stream URLs.
- Tests live in `tests/test_<module>.c`, one `main`, no framework, no network unless named `net_`.
