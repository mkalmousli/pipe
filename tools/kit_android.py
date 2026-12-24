"""The Android files a build needs, into the kit's folder `android`. No SDK, no NDK, no accounts.

Google publishes these only inside big zips. Single files are read out of them with HTTP range requests, so the
650 MB NDK costs its headers, the system libraries of two CPUs and the compiler runtime, about 60 MB in all.
The compiler, linker and Java are the computer's own: clang 18, lld, any Java 11 or later.
Pinned like everything else: DIGEST covers name and contents of every file that comes from outside.
"""
import hashlib, io, os, re, shutil, subprocess, sys, urllib.request, zipfile

import kit_base as base

REPO = "https://dl.google.com/android/repository/"
LLVM = r"[^/]+/toolchains/llvm/prebuilt/linux-x86_64/"
CPUS = r"(?:aarch64|x86_64)"
# zip: (entry, whose group is the path; folder it goes to)
SOURCES = {
    "android-ndk-r27c-linux.zip": [
        (LLVM + r"sysroot/(usr/include/.*)", "sysroot"),
        (LLVM + rf"sysroot/(usr/lib/{CPUS}-linux-android/26/.*)", "sysroot"),
        (LLVM + rf"lib/clang/18/(lib/linux/(?:libclang_rt\.builtins-{CPUS}-android\.a|{CPUS}/libunwind\.a))", "resource"),
    ],
    "platform-35_r02.zip": [(r"[^/]+/(android\.jar)", "")],
    "build-tools_r35_linux.zip": [
        (r"[^/]+/lib/((?:d8|apksigner)\.jar)", ""),
        (r"[^/]+/(aapt2|zipalign|lib64/libc\+\+\.so)", ""),
    ],
}
PROGRAMS = {"aapt2", "zipalign"}
DIGEST = "7d82c8ef9058fb04a47383e27e12b9904c9fd6516d3a55df43550850764dd5a6"
BLOCK = 1 << 20


class Remote(io.RawIOBase):
    """A file on a web server that zipfile can seek in."""

    def __init__(self, url):
        self.url, self.pos, self.got, self.blocks = url, 0, 0, {}
        with self.ask(method="HEAD") as head:
            self.size = int(head.headers["Content-Length"])

    def ask(self, method="GET", **headers):
        request = urllib.request.Request(self.url, method=method, headers={"User-Agent": "pipe-kit", **headers})
        return urllib.request.urlopen(request, timeout=120)

    def seekable(self): return True
    def readable(self): return True
    def tell(self): return self.pos

    def seek(self, offset, whence=0):
        self.pos = offset + (0, self.pos, self.size)[whence]
        return self.pos

    def block(self, i):
        if i not in self.blocks:
            end = min(self.size, (i + 1) * BLOCK) - 1
            with self.ask(Range=f"bytes={i * BLOCK}-{end}") as answer:
                data = answer.read()
            if len(data) != end - i * BLOCK + 1:
                raise OSError("short read from " + self.url)
            if len(self.blocks) > 16:
                self.blocks.pop(next(iter(self.blocks)))
            self.blocks[i] = data
            self.got += len(data)
        return self.blocks[i]

    def read(self, n=-1):
        n = self.size - self.pos if n < 0 else min(n, self.size - self.pos)
        out = bytearray()
        while len(out) < n:
            i, offset = divmod(self.pos, BLOCK)
            part = self.block(i)[offset:offset + n - len(out)]
            out += part
            self.pos += len(part)
        return bytes(out)


def fetch(name, rules, out):
    remote = Remote(REPO + name)
    with zipfile.ZipFile(remote) as z:
        for info in sorted(z.infolist(), key=lambda i: i.header_offset):
            hit = next(((m, folder) for pattern, folder in rules if (m := re.fullmatch(pattern, info.filename))), None)
            if not hit or info.is_dir():
                continue
            inside = os.path.normpath(hit[0].group(1))
            if inside.startswith("..") or os.path.isabs(inside):
                sys.exit("kit: unsafe path in " + name)
            data = z.read(info)
            if (info.external_attr >> 16) & 0o170000 == 0o120000:  # a link: copy what it points to
                data = z.read(os.path.normpath(os.path.join(os.path.dirname(info.filename), data.decode())))
            path = os.path.join(out, hit[1], inside)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)
    print(f"  {name}: read {remote.got >> 20} of {remote.size >> 20} MB", flush=True)


def ours(name):
    """Is this a file SOURCES brings? Another project's folder may hold more."""
    if name.startswith("resource/include/"):
        return False
    return re.fullmatch(rf"sysroot/usr/(include|lib/{CPUS}-linux-android/26)/.*|resource/lib/linux/(libclang_rt\.builtins-{CPUS}"
                        rf"-android\.a|{CPUS}/libunwind\.a)|android\.jar|(d8|apksigner)\.jar|aapt2|zipalign|lib64/libc\+\+\.so",
                        name) is not None


def files_in(folder):
    names = [os.path.relpath(os.path.join(root, f), folder) for root, _, files in os.walk(folder) for f in files]
    return sorted(filter(ours, names))


def digest(folder):
    h = hashlib.sha256()
    for name in files_in(folder):
        h.update(f"{base.sha256(os.path.join(folder, name))}  {name}\n".encode())
    return h.hexdigest()


def clang_headers():
    return os.path.join(subprocess.check_output(["clang", "-print-resource-dir"], text=True).strip(), "include")


def build(work, out):
    linker = subprocess.check_output(["clang", "-print-prog-name=ld.lld"], text=True).strip()  # clang knows its own folder
    missing = [t for t in ("clang", linker, "java") if not shutil.which(t)]
    if missing:
        sys.exit("kit: missing on this computer: " + " ".join(missing) + "  (apt install clang lld default-jre-headless)")
    # Another project on this computer may have fetched the same files already; only read, and checked like a download.
    there = os.path.expanduser("~/Android/kit")
    if os.path.isdir(there) and digest(there) == DIGEST:
        print("  copying from ~/Android/kit", flush=True)
        for name in files_in(there):
            os.makedirs(os.path.dirname(os.path.join(out, name)), exist_ok=True)
            shutil.copyfile(os.path.join(there, name), os.path.join(out, name))
    else:
        for name, rules in SOURCES.items():
            fetch(name, rules, out)
        got = digest(out)
        if got != DIGEST:
            sys.exit(f"kit: the Android files have digest {got}, tools/kit_android.py wants {DIGEST}")
    for name in PROGRAMS:
        os.chmod(os.path.join(out, name), 0o755)
    shutil.copytree(clang_headers(), os.path.join(out, "resource", "include"))  # these belong to the compiler
    shutil.copyfile(base.download("ecj"), os.path.join(out, "ecj.jar"))         # a plain JRE has no Java compiler


def parts(target):
    if not target.startswith("android"):
        return []
    compiler = subprocess.check_output(["clang", "--version"], text=True).splitlines()[0]
    recipe = "\n".join(["layout 1", DIGEST, base.pin("ecj"), compiler] + list(SOURCES))
    return [("android", recipe, build)]
