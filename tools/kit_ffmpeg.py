"""Static, minimal LGPL FFmpeg with dav1d for every target, and nasm to assemble them."""
import os, shutil, sys

import kit_base as base

DEMUXERS = "mov,matroska,hls,mpegts,aac,mp3,ogg,flac,webvtt"
DECODERS = "h264,hevc,vp8,vp9,av1,libdav1d,aac,aac_latm,mp3,mp3float,opus,vorbis,flac,ac3,eac3,webvtt"
PARSERS = "h264,hevc,vp8,vp9,av1,aac,aac_latm,mpegaudio,opus,vorbis,flac,ac3"
BSFS = ("extract_extradata,h264_mp4toannexb,hevc_mp4toannexb,aac_adtstoasc,vp9_superframe,vp9_superframe_split,"
        "av1_frame_split,av1_frame_merge,null")
HWACCELS = {
    "windows-x86_64": [f"{c}_{a}" for c in ("h264", "hevc", "vp9", "av1") for a in ("d3d11va", "d3d11va2", "dxva2")],
}
OPTIONS = [
    "--disable-everything", "--disable-autodetect", "--disable-programs", "--disable-doc", "--disable-network",
    "--disable-avdevice", "--disable-avfilter", "--disable-swscale", "--disable-debug", "--disable-protocols",
    "--enable-static", "--disable-shared", "--enable-pic", "--enable-libdav1d",
    "--enable-demuxer=" + DEMUXERS, "--enable-decoder=" + DECODERS, "--enable-parser=" + PARSERS, "--enable-bsf=" + BSFS,
]
# FFmpeg's HLS reader refuses every link whose protocol is not compiled in, even if the program opens the
# links itself. Ours does, so for custom IO let http and https through (nothing else: no file:).
HLS_OLD = "    if (!proto_name)\n        return AVERROR_INVALIDDATA;\n"
HLS_NEW = """    if (!proto_name && (s->flags & AVFMT_FLAG_CUSTOM_IO)) {
        const char *plain = url;
        if (av_strstart(url, "crypto+", NULL) || av_strstart(url, "crypto:", NULL))
            plain += 7;
        if (av_strstart(plain, "https://", NULL) || av_strstart(plain, "http://", NULL)) {
            av_assert0(!*pb);
            av_dict_copy(&tmp, *opts, 0);
            av_dict_copy(&tmp, opts2, 0);
            ret = s->io_open(s, pb, url, AVIO_FLAG_READ, &tmp);
            av_dict_free(&tmp);
            if (is_http_out)
                *is_http_out = 0;
            return ret;
        }
    }
""" + HLS_OLD


def nasm(work, out):
    src = base.unpack("nasm", os.path.join(work, "src"))
    log = os.path.join(work, "log")
    base.run([os.path.join(src, "configure"), "--prefix=" + out], src, log=log)
    base.run(["make", "-j" + base.JOBS, "nasm"], src, log=log)
    os.makedirs(os.path.join(out, "bin"))
    shutil.copy2(os.path.join(src, "nasm"), os.path.join(out, "bin", "nasm"))


def toolchain(target):
    """cc (a list), ar, ranlib, nm, strip of one target."""
    system, cpu = target.split("-")
    llvm = ["llvm-ar-18"], ["llvm-ranlib-18"], ["llvm-nm-18"], ["llvm-strip-18"]
    if target == "linux-x86_64":
        return (["clang"],) + llvm
    if target == "linux-aarch64":
        return (["clang", "--target=aarch64-linux-gnu"],) + llvm
    if system == "windows":
        pre = "x86_64-w64-mingw32-"
        return [pre + "gcc"], [pre + "ar"], [pre + "ranlib"], [pre + "nm"], [pre + "strip"]
    if system == "macos":
        zig = os.path.join(base.KIT, "zig", "zig")
        return [zig, "cc", "-target", cpu + "-macos.11.0"], [zig, "ar"], [zig, "ranlib"], ["llvm-nm-18"], ["llvm-strip-18"]
    kit = base.ANDROID_KIT
    return ([
        "clang", f"--target={cpu}-linux-android26", f"--sysroot={kit}/sysroot", f"-resource-dir={kit}/resource",
        "-fuse-ld=lld", "--rtlib=compiler-rt", "--unwindlib=libunwind", "-Qunused-arguments"],) + llvm


def dav1d_source(target):
    """Shared by both builds of one target: meson's description of the compiler."""
    system, cpu = target.split("-")
    cc, ar, _, _, strip = toolchain(target)
    quote = lambda words: "[" + ", ".join(f"'{w}'" for w in words) + "]"
    names = {"macos": "darwin"}
    return (f"[binaries]\nc = {quote(cc)}\nar = {quote(ar)}\nstrip = {quote(strip)}\n"
            f"nasm = '{base.KIT}/nasm/bin/nasm'\n[host_machine]\nsystem = '{names.get(system, system)}'\n"
            f"cpu_family = '{cpu}'\ncpu = '{cpu}'\nendian = 'little'\n")


def build_dav1d(target, work, prefix):
    src = base.unpack("dav1d", os.path.join(work, "dav1d-src"))
    log, build = os.path.join(work, "dav1d.log"), os.path.join(work, "dav1d-build")
    cross = os.path.join(work, "cross.ini")
    with open(cross, "w") as f:
        f.write(dav1d_source(target))
    env = dict(os.environ, PATH=os.path.join(base.KIT, "nasm", "bin") + ":" + os.environ["PATH"])
    base.run(["meson", "setup", build, src, "--cross-file", cross, "--prefix=" + prefix, "--libdir=lib",
              "--buildtype=release", "-Ddefault_library=static", "-Db_staticpic=true", "-Denable_tools=false",
              "-Denable_tests=false", "-Dc_args=-fvisibility=hidden"], work, env, log)
    base.run(["ninja", "-C", build, "-j" + base.JOBS, "install"], work, env, log)


def configure_args(target):
    system, cpu = target.split("-")
    cc, ar, ranlib, nm, strip = toolchain(target)
    args = OPTIONS + ["--cc=" + " ".join(cc), "--ar=" + " ".join(ar), "--ranlib=" + " ".join(ranlib),
                      "--nm=" + " ".join(nm) + " -g", "--strip=" + " ".join(strip), "--arch=" + cpu]
    if target != "linux-x86_64":
        names = {"windows": "mingw32", "macos": "darwin"}
        args += ["--enable-cross-compile", "--host-cc=clang", "--target-os=" + names.get(system, system)]
    args += ["--enable-w32threads", "--enable-d3d11va", "--enable-dxva2"] if system == "windows" else ["--enable-pthreads"]
    if target in HWACCELS:
        args.append("--enable-hwaccel=" + ",".join(HWACCELS[target]))
    return args


def build_ffmpeg(target, work, out):
    prefix = os.path.join(work, "prefix")
    build_dav1d(target, work, prefix)
    src = base.unpack("ffmpeg", os.path.join(work, "ffmpeg-src"))
    hls = os.path.join(src, "libavformat", "hls.c")
    with open(hls) as f:
        text = f.read()
    if text.count(HLS_OLD) != 1:
        sys.exit("kit: libavformat/hls.c changed, look at HLS_OLD in tools/kit_ffmpeg.py")
    with open(hls, "w") as f:
        f.write(text.replace(HLS_OLD, HLS_NEW))
    build, log = os.path.join(work, "ffmpeg-build"), os.path.join(work, "ffmpeg.log")
    os.makedirs(build)
    env = dict(os.environ, PATH=os.path.join(base.KIT, "nasm", "bin") + ":" + os.environ["PATH"],
               PKG_CONFIG_LIBDIR=os.path.join(prefix, "lib", "pkgconfig"), PKG_CONFIG_PATH="")
    base.run([os.path.join(src, "configure"), "--prefix=" + prefix, "--extra-cflags=-fvisibility=hidden",
              "--pkg-config=pkg-config", "--pkg-config-flags=--static"] + configure_args(target), build, env, log)
    base.run(["make", "-j" + base.JOBS, "install-libs", "install-headers"], build, env, log)
    shutil.copy2(os.path.join(build, "config.h"), out)
    shutil.copy2(os.path.join(build, "config_components.h"), out)
    for name in ("include", "lib"):
        shutil.move(os.path.join(prefix, name), os.path.join(out, name))
    shutil.rmtree(os.path.join(out, "lib", "pkgconfig"))


def parts(target):
    flags = " ".join(configure_args(target)).replace(base.KIT, "$KIT").replace(base.ANDROID_KIT, "$ANDROID")
    recipe = "\n".join([base.pin("ffmpeg"), base.pin("dav1d"), flags, HLS_NEW])
    return [("nasm", base.pin("nasm"), nasm),
            ("ffmpeg/" + target, recipe, lambda work, out: build_ffmpeg(target, work, out))]
