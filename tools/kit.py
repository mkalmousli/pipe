#!/usr/bin/env python3
"""Fetches and builds what pipe needs but does not keep in its tree, once, into ~/.cache/pipe-kit (or $PIPE_KIT).

    python3 -I tools/kit.py TARGET...      linux-x86_64 windows-x86_64 macos-aarch64 macos-x86_64
                                           android-aarch64 android-x86_64 linux-aarch64
    python3 -I tools/kit.py refresh TARGET the same, and fetches the newest CA roots (this is `make kit`)
    python3 -I tools/kit.py check TARGET   exit status 1 if something is missing or outdated

Every download is pinned by sha256 in tools/kit.txt. Each part remembers the recipe it was made from, so
changing a version or an option rebuilds exactly that part.
"""
import fcntl, os, sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__))))
import kit_base as base
import kit_android as android
import kit_ffmpeg as ffmpeg
import kit_runtime as runtime


def parts(target):
    """The parts of one target, in build order: (folder in the kit, recipe text, function that fills it)."""
    compiler = [("zig", base.pin("zig"), runtime.zig)] if target.startswith("macos") else []
    return compiler + android.parts(target) + runtime.parts(target) + ffmpeg.parts(target)


def main():
    args = sys.argv[1:]
    check, refresh = args[:1] == ["check"], args[:1] == ["refresh"]
    targets = args[1:] if check or refresh else args
    if not targets or any(t not in base.TARGETS for t in targets):
        sys.exit("usage: kit.py [check|refresh] TARGET...   targets: " + " ".join(base.TARGETS))
    todo = [p for t in targets for p in parts(t)]
    if check:
        sys.exit(any(not base.is_current(folder, recipe) for folder, recipe, _ in todo))
    os.makedirs(base.KIT, exist_ok=True)
    with open(os.path.join(base.KIT, "lock"), "w") as lock:  # two builds at once must not share a half-made part
        fcntl.flock(lock, fcntl.LOCK_EX)
        for folder, recipe, make in todo:
            if folder == "roots" and refresh and base.is_current(folder, recipe):
                try:
                    base.make_part(folder, recipe, make)
                except (OSError, ValueError) as e:  # offline: the roots that are there still work
                    print(f"  keeping the CA roots there are: {e}")
                refresh = False
            elif not base.is_current(folder, recipe):
                base.make_part(folder, recipe, make)


if __name__ == "__main__":
    main()
