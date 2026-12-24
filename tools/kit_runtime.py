"""The worker's runtime: a pruned Python for every target, yt-dlp to start with, CA roots, and zig for macOS.

What a Python part looks like:
    desktop   python/bin/python3 (Windows: python/python.exe), lib/python314.zip, lib/python3.14/lib-dynload
    android   jni/<cpu>/*.so under the names docs/ANDROID.md asks for, python314.zip for both CPUs, include/

The standard library is one zip of stored, precompiled modules: the quickest start of the layouts measured
(folder of .pyc 0.95 s, stored zip 0.90 s, deflated zip 1.1 s for `import yt_dlp`), and a single file to install.
"""
import hashlib, os, shutil, ssl, subprocess, urllib.request, zipfile

import kit_base as base

ROOTS = "https://curl.se/ca/cacert.pem"  # Mozilla's, as published by curl
# What no worker needs: tests, windows, the interactive prompt, installers, documentation.
SKIP_DIRS = {"test", "idlelib", "tkinter", "turtledemo", "ensurepip", "venv", "pydoc_data", "_pyrepl", "site-packages",
             "lib-dynload", "__phello__", "__pycache__", "lib2to3", "curses"}
SKIP_FILES = {"turtle.py", "antigravity.py", "this.py", "__hello__.py"}
SKIP_MODULES = ("_test", "_ctypes_test", "xx", "_xx", "_tkinter", "_curses", "readline", "_remote_debugging", "_lsprof",
                "_dbm", "winsound")
SKIP_DLLS = ("tcl", "libtommath")
# Runs in the pinned Linux Python, because .pyc files belong to one version: argv = file list, one path per line.
COMPILE = """
import py_compile, sys
for line in open(sys.argv[1], encoding="utf-8"):
    source, target, name = line.rstrip("\\n").split("\\t")
    py_compile.compile(source, target, dfile=name, doraise=True, invalidation_mode=py_compile.PycInvalidationMode.UNCHECKED_HASH)
"""


def library_files(folder):
    for root, dirs, files in os.walk(folder):
        dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS and not d.startswith("config-"))
        for name in sorted(files):
            if name.endswith(".py") and name not in SKIP_FILES:
                path = os.path.join(root, name)
                yield os.path.relpath(path, folder).replace(os.sep, "/"), path


def pack_library(folders, work, out):
    """Compiles the modules of all folders (the first one wins) into the zip `out`."""
    host = os.path.join(base.unpack("python-linux-x86_64", os.path.join(work, "host")), "bin", "python3.14")
    found = {}
    for folder in folders:
        for name, path in library_files(folder):
            found.setdefault(name, path)
    compiled, listing = os.path.join(work, "pyc"), os.path.join(work, "modules")
    os.makedirs(compiled)
    with open(listing, "w", encoding="utf-8") as f:
        for i, (name, path) in enumerate(found.items()):
            f.write(f"{path}\t{compiled}/{i}\t{name}\n")
    subprocess.run([host, "-I", "-B", "-c", COMPILE, listing], check=True, cwd=work)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_STORED) as z:
        for i, name in enumerate(found):
            with open(os.path.join(compiled, str(i)), "rb") as f:
                z.writestr(zipfile.ZipInfo(name + "c"), f.read())  # fixed date: the same input gives the same file


def wanted(module):
    return not module.startswith(SKIP_MODULES)


def copy(source, folder, name=None):
    os.makedirs(folder, exist_ok=True)
    path = os.path.join(folder, name or os.path.basename(source))
    shutil.copy(source, path)  # follows links
    return path


def desktop(target, work, out):
    src, python = base.unpack("python-" + target, os.path.join(work, "src")), os.path.join(out, "python")
    if target.startswith("windows"):
        for name in os.listdir(src):
            if name == "python.exe" or name.endswith(".dll") or name == "LICENSE.txt":
                copy(os.path.join(src, name), python)
        for name in os.listdir(os.path.join(src, "DLLs")):
            if wanted(name) and not name.startswith(SKIP_DLLS):
                copy(os.path.join(src, "DLLs", name), os.path.join(python, "DLLs"))
        pack_library([os.path.join(src, "Lib")], work, os.path.join(python, "python314.zip"))
        return
    lib = os.path.join(src, "lib", "python3.14")
    copy(os.path.join(src, "bin", "python3.14"), os.path.join(python, "bin"), "python3")
    copy(os.path.join(lib, "LICENSE.txt"), python)
    dynload = os.path.join(python, "lib", "python3.14", "lib-dynload")
    os.makedirs(dynload)  # must exist even if empty: Python looks for it to find itself
    for name in os.listdir(os.path.join(lib, "lib-dynload")):
        if wanted(name):
            copy(os.path.join(lib, "lib-dynload", name), dynload)
    pack_library([lib], work, os.path.join(python, "lib", "python314.zip"))


def android(work, out):
    folders = []
    for cpu in ("aarch64", "x86_64"):
        prefix = os.path.join(base.unpack("python-android-" + cpu, os.path.join(work, cpu)), "prefix")
        lib, jni = os.path.join(prefix, "lib"), os.path.join(out, "jni", cpu)
        folders.append(os.path.join(lib, "python3.14"))
        copies = [copy(os.path.join(lib, name), jni) for name in
                  ("libpython3.14.so", "libcrypto_python.so", "libssl_python.so", "libsqlite3_python.so")]
        for name in os.listdir(os.path.join(folders[-1], "lib-dynload")):
            if wanted(name):
                copies.append(copy(os.path.join(folders[-1], "lib-dynload", name), jni,
                                   "libpyext_" + name.split(".")[0] + ".so"))
        subprocess.run(["llvm-strip-18", "--strip-unneeded"] + copies, check=True)
        shutil.copytree(os.path.join(prefix, "include", "python3.14"), os.path.join(out, "include", cpu))
    copy(os.path.join(folders[0], "LICENSE.txt"), out)
    pack_library(folders, work, os.path.join(out, "python314.zip"))


def zig(work, out):
    src = base.unpack("zig", os.path.join(work, "src"))
    os.rmdir(out)
    os.rename(src, out)


def common(work, out):
    copy(base.download("yt-dlp"), out, "yt-dlp")


def roots(work, out):
    """Not pinned, because old roots are worse than new ones: the hash comes from the publisher, over TLS."""
    get = lambda url: urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "pipe-kit"}), timeout=60).read()
    data, want = get(ROOTS), get(ROOTS + ".sha256").split()[0].decode()
    if hashlib.sha256(data).hexdigest() != want:
        raise ValueError("cacert.pem does not have the hash curl.se publishes")
    names = ssl.create_default_context(cadata=data.decode("ascii", "ignore")).cert_store_stats()["x509_ca"]
    if names < 80:
        raise ValueError(f"cacert.pem has only {names} roots")
    with open(os.path.join(out, "cacert.pem"), "wb") as f:
        f.write(data)
    print(f"  {names} CA roots")


def parts(target):
    rules = f"layout 1 {sorted(SKIP_DIRS)} {sorted(SKIP_FILES)} {SKIP_MODULES} {SKIP_DLLS}"  # raise the number with the code
    pins = ["python-linux-x86_64"]
    if target.startswith("android"):
        pins += ["python-android-aarch64", "python-android-x86_64"]
        python = ("python/android", android)
    else:
        pins += ["python-" + target]
        python = ("python/" + target, lambda work, out: desktop(target, work, out))
    recipe = "\n".join([base.pin(p) for p in pins] + [rules])
    return [(python[0], recipe, python[1]), ("common", base.pin("yt-dlp"), common), ("roots", ROOTS, roots)]
