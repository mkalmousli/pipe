"""Shared by the kit scripts: pinned downloads, safe unpacking, parts that are rebuilt when their recipe changes."""
import hashlib, os, shutil, subprocess, sys, tarfile, time, urllib.request, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
KIT = os.environ.get("PIPE_KIT") or os.path.expanduser("~/.cache/pipe-kit")
ANDROID_KIT = os.path.join(KIT, "android")  # made by kit_android.py
JOBS = os.environ.get("PIPE_JOBS") or "3"
TARGETS = ("linux-x86_64", "windows-x86_64", "macos-aarch64", "macos-x86_64", "android-aarch64", "android-x86_64",
           "linux-aarch64")


def pins():
    out = {}
    with open(os.path.join(HERE, "kit.txt")) as f:
        for line in f:
            if line.strip() and not line.startswith("#"):
                name, sha, url = line.split()
                out[name] = (sha, url)
    return out


PINS = pins()


def pin(name):
    """The text that identifies a download inside a recipe."""
    return " ".join((name,) + PINS[name])


def sha256(path):
    total = hashlib.sha256()   # by hand: hashlib.file_digest needs Python 3.11, the release is built with 3.10
    with open(path, "rb") as f:
        while block := f.read(1 << 20):
            total.update(block)
    return total.hexdigest()


def download(name):
    """Returns the path of a pinned download, fetching it if it is not there yet."""
    want, url = PINS[name]
    path = os.path.join(KIT, "dl", want[:12] + "-" + url.rsplit("/", 1)[1].replace("%2B", "+"))
    if os.path.exists(path) and sha256(path) == want:
        return path
    os.makedirs(os.path.dirname(path), exist_ok=True)
    print(f"  fetching {url}", flush=True)
    request = urllib.request.Request(url, headers={"User-Agent": "pipe-kit"})
    for left in reversed(range(6)):   # servers are busy at times, above all for the shared addresses of CI machines
        try:
            with urllib.request.urlopen(request, timeout=120) as r, open(path + ".part", "wb") as f:
                shutil.copyfileobj(r, f, 1 << 20)
            break
        except OSError as e:
            if not left or getattr(e, "code", 500) in (401, 403, 404, 410):
                raise
            print(f"  {e}, trying again", flush=True)
            # The hash decides what is accepted, so any mirror will do.
            request.full_url = request.full_url.replace("//repo1.maven.org/", "//maven-central.storage-download.googleapis.com/")
            time.sleep(4 * (6 - left))
    got = sha256(path + ".part")
    if got != want:
        os.unlink(path + ".part")
        sys.exit(f"kit: {url} has sha256 {got}, tools/kit.txt wants {want}")
    os.rename(path + ".part", path)
    return path


def unpack(name, into):
    """Unpacks a pinned archive into a new folder and returns the folder that holds its files."""
    path = download(name)
    os.makedirs(into)
    if zipfile.is_zipfile(path):
        with zipfile.ZipFile(path) as z:
            z.extractall(into)
    else:
        with tarfile.open(path) as t:
            t.extractall(into, filter="tar")
    inner = os.listdir(into)
    return os.path.join(into, inner[0]) if len(inner) == 1 else into


def run(argv, cwd, env=None, log=None):
    """Runs a command. With a log its output goes there and only the end is shown when it fails."""
    print("  $ " + " ".join(argv)[:400], flush=True)
    with open(log, "ab") if log else open(os.devnull, "wb") as out:
        code = subprocess.run(argv, cwd=cwd, env=env, stdin=subprocess.DEVNULL, stdout=out, stderr=out).returncode
    if code:
        if log:
            with open(log, errors="replace") as f:
                sys.stderr.write("".join(f.readlines()[-40:]))
        sys.exit(f"kit: {argv[0]} failed ({code}), log: {log}")


def recipe_file(folder):
    return os.path.join(KIT, folder, ".recipe")


def is_current(folder, recipe):
    try:
        with open(recipe_file(folder)) as f:
            return f.read() == recipe
    except OSError:
        return False


def make_part(folder, recipe, make):
    """make(work, out) fills `out`. The part appears in the kit only when it is complete."""
    start = time.monotonic()
    print(f"kit: {folder}", flush=True)
    final, work = os.path.join(KIT, folder), os.path.join(KIT, "work", folder.replace("/", "-"))
    shutil.rmtree(work, ignore_errors=True)
    out = os.path.join(work, "out")
    os.makedirs(out)
    make(work, out)
    with open(os.path.join(out, ".recipe"), "w") as f:
        f.write(recipe)
    shutil.rmtree(final, ignore_errors=True)
    os.makedirs(os.path.dirname(final), exist_ok=True)
    os.rename(out, final)
    shutil.rmtree(work, ignore_errors=True)
    print(f"kit: {folder} done in {time.monotonic() - start:.0f}s", flush=True)
