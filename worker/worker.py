"""pipe's extractor process: answers questions about videos with upstream yt-dlp.

One JSON object per line on stdin and stdout, stderr is a log. The protocol is docs/WORKER.md.
yt-dlp is replaced several times a week without a new version of this file. So: its public API is used
plainly, its private names only behind getattr or try, always with a way to go on without them.
"""
import argparse
import collections
import hashlib
import json
import os
import queue
import re
import shutil
import signal
import sys
import tempfile
import threading
import time
import urllib.parse
import zipfile

MAX_JOBS = 6              # running at once; the rest waits
MAX_FULL = 2              # each may run a QuickJS process
MAX_LINE = 1 << 20
MAX_ENTRIES = 3000        # of one list; a YouTube mix never ends
MEMORY = 1536 << 20       # per process, so a runaway cannot take the machine down
SESSION_S = 900           # how long an open list or a resolved video is remembered
PROBE_VIDEOS = ('aqz-KE-bpKQ', 'jNQXAC9IVRw', 'dQw4w9WgXcQ')
YOUTUBE = re.compile(r'https?://(?:[\w-]+\.)*(?:youtube\.com|youtu\.be|youtube-nocookie\.com)(?:[/?#]|$)', re.I)
YOUTUBE_ID = re.compile(r'(?:[?&]v=|/)([\w-]{11})(?:$|[?&/#])')
WATCH = 'https://www.youtube.com/watch?v='
SPONSOR = 'https://sponsor.ajay.app/api/skipSegments/'
VOTES = 'https://returnyoutubedislikeapi.com/votes?videoId='
SONGS = 'EgWKAQIIAWoKEAoQAxAEEAkQBQ=='                          # what the music search sends for its tab "Songs"
SKIPS = {'sponsor': 1, 'selfpromo': 2, 'interaction': 2, 'intro': 3, 'outro': 3, 'preview': 3, 'music_offtopic': 3}
SUGGEST = 'https://suggestqueries.google.com/complete/search?client=firefox&ds=yt&'


class Cancelled(BaseException):
    """Not an Exception, so that yt-dlp's own handlers let it through."""


class Failure(Exception):
    def __init__(self, kind, message):
        super().__init__(message)
        self.kind = kind


# ---- protocol output ----

class Output:
    """The only way to the real stdout. Whatever else prints ends up in the log."""

    def __init__(self):
        self.lock = threading.Lock()
        self.fd = os.dup(1)            # not inherited by QuickJS
        os.dup2(2, 1)
        sys.stdout = sys.stderr

    def send(self, message):
        data = json.dumps(message, separators=(',', ':')).encode() + b'\n'  # ASCII only
        with self.lock:
            view = memoryview(data)
            while view:
                try:
                    view = view[os.write(self.fd, view):]
                except OSError:
                    leave()            # nobody listens any more


def leave():
    """Ends at once, together with a running QuickJS: C puts the worker into its own process group."""
    try:
        if os.name == 'posix' and os.getpgrp() == os.getpid():
            os.killpg(0, signal.SIGKILL)
    finally:
        os._exit(0)


def log(text):
    try:
        sys.stderr.write(text.rstrip()[:600] + '\n')
    except (OSError, ValueError):
        pass


# ---- plain helpers ----

def text(value, limit=500):
    return value.strip()[:limit] if isinstance(value, str) else ''


def number(value, default=-1):
    if isinstance(value, bool) or not isinstance(value, (int, float)) or not 0 <= value < 1 << 62:
        return default
    return int(value)


def web(value):
    return value if isinstance(value, str) and re.match(r'https?://\S+$', value, re.I) and len(value) < 16384 else ''


def ago(stamp):
    """Relative text. YouTube only tells "7 years ago" and yt-dlp turns it into a rounded date, so lean upwards."""
    stamp = number(stamp)
    if stamp < 0:
        return ''
    seconds = time.time() - stamp
    if seconds < -3600:
        return time.strftime('%Y-%m-%d', time.gmtime(stamp))
    days = seconds / 86400
    if days < 1:
        n, unit = int((seconds + 60) // 3600), 'hour'
        if n < 1:
            n, unit = max(1, int(seconds // 60)), 'minute'
    elif days < 7:
        n, unit = int(days), 'day'
    elif days < 29:
        n, unit = int((days + .2) // 7), 'week'
    elif days < 363:
        n, unit = max(1, int((days + 1.5) // 30.44)), 'month'
    else:
        n, unit = int((days + 2.5) // 365.25) or 1, 'year'
    return f'{n} {unit}{"s" * (n != 1)} ago'


def day(info):
    date = info.get('release_date') or info.get('upload_date')
    if isinstance(date, str) and re.fullmatch(r'\d{8}', date):
        return f'{date[:4]}-{date[4:6]}-{date[6:]}'
    stamp = number(info.get('timestamp'))
    return time.strftime('%Y-%m-%d', time.gmtime(stamp)) if stamp >= 0 else ''


def thumb(info, avatar=False):
    """About 480 px wide, JPEG rather than WebP. Lists carry channel pictures and banners, told apart by id."""
    found = [t for t in info.get('thumbnails') or [] if isinstance(t, dict) and web(t.get('url'))]
    if avatar:
        found = [t for t in found if 'avatar' in str(t.get('id'))] or found

    def score(t):
        width = number(t.get('width')) if t.get('width') else -1
        points = abs(width - 480) if width > 0 else 900
        if 0 < width < 300:
            points += 400
        return points + 200 * ('.webp' in t['url'] or '/vi_webp/' in t['url'])
    if found:
        best = min(found, key=score)
        if best.get('width') or not web(info.get('thumbnail')):
            return best['url']
    return web(info.get('thumbnail'))


LIST_KEY = re.compile(r'(tab|playlist|channel|user|series|season|album|show|list|collection)$', re.I)


def as_video(info, parent=None):
    """VIDEO of the protocol from an info dict or a flat entry."""
    parent = parent or {}
    is_list = info.get('_type') in ('playlist', 'multi_video') or bool(
        info.get('_type') in ('url', 'url_transparent') and LIST_KEY.search(str(info.get('ie_key') or '')))
    url = web(info.get('webpage_url')) or web(info.get('original_url'))
    if info.get('_type') in ('url', 'url_transparent'):
        url = web(info.get('url')) or url
    title = text(info.get('title'))
    if not title and url:
        title = urllib.parse.unquote(urllib.parse.urlsplit(url).path.rstrip('/').rpartition('/')[2])[:200] or url[:200]
    live = info.get('live_status') == 'is_live' or info.get('is_live') is True
    published = ago(info.get('timestamp')) or day(info)
    if info.get('live_status') == 'is_upcoming':
        published = ago(info.get('release_timestamp')) or published
    views = number(info.get('view_count'))
    return {
        'id': text(info.get('id'), 200) or url[-200:],
        'url': url,
        'title': title,
        'channel': text(info.get('channel') or info.get('uploader') or info.get('creator')
                        or parent.get('channel') or parent.get('uploader'), 200),
        'channel_url': web(info.get('channel_url')) or web(info.get('uploader_url'))
        or web(parent.get('channel_url')) or web(parent.get('uploader_url')),
        'thumb': thumb(info, avatar=is_list),
        'published': published,
        'duration': number(info.get('duration')),
        'views': number(info.get('concurrent_view_count')) if views < 0 else views,
        'live': live,
        'is_list': is_list,
    }


# ---- links that are the stream themselves: no site knowledge needed, so no yt-dlp either ----

MEDIA = re.compile(r'\.(mp4|m4v|mov|webm|mkv|ogv|mp3|m4a|aac|ogg|opus|flac|wav|m3u8)$', re.I)
AUDIO = {'mp3', 'm4a', 'aac', 'ogg', 'opus', 'flac', 'wav'}
CLOUDFLARE = re.compile(r'(?:[\w-]+\.)*(?:cloudflarestream\.com|videodelivery\.net)$', re.I)
CLOUDFLARE_ID = re.compile(r'[0-9a-f]{32}|[\w-]+\.[\w-]+\.[\w-]+')     # plain or a signed token


def direct(url):
    """The answer to a resolve request, or None if a site has to be asked."""
    parts = urllib.parse.urlsplit(url)
    if parts.scheme.lower() not in ('http', 'https') or not parts.hostname:
        return None
    if CLOUDFLARE.fullmatch(parts.hostname):
        query = urllib.parse.parse_qs(parts.query).get('video', [])
        uid = next((p for p in [*parts.path.split('/'), *query] if CLOUDFLARE_ID.fullmatch(p)), None)
        if not uid:
            return None
        host = parts.hostname.lower()
        if not host.startswith('customer-'):
            host = 'videodelivery.net'
        base = f'https://{host}/{uid}'
        name = uid if len(uid) == 32 else 'Cloudflare Stream'
        return stream_answer(url, name, f'{base}/manifest/video.m3u8', True, False, f'{base}/thumbnails/thumbnail.jpg')
    match = MEDIA.search(parts.path)
    if not match or YOUTUBE.match(url):
        return None
    ext = match[1].lower()
    name = urllib.parse.unquote(parts.path.rpartition('/')[2])
    return stream_answer(url, name[:200], url, ext == 'm3u8', ext in AUDIO, '')


def stream_answer(page, title, url, hls, audio_only, picture):
    ident = hashlib.sha1(url.encode('utf-8', 'replace')).hexdigest()[:16]
    video = as_video({'id': ident, 'webpage_url': page, 'title': title, 'thumbnail': picture})
    return {'video': video, 'description': '', 'captions': [], 'durable': True, 'streams': [{
        'id': 'direct', 'url': url, 'headers': {}, 'vcodec': '' if audio_only else 'unknown', 'acodec': 'unknown',
        'height': 0, 'fps': 0, 'bitrate': 0, 'bytes': 0, 'hls': hls}]}


# ---- streams and captions of an info dict ----

def stream_id(f):
    """Equal ids must mean equal bytes, for quick and full alike. YouTube's links say which file they are;
    yt-dlp's "140-1" counts differently from client to client."""
    if '.googlevideo.com/videoplayback?' in f['url']:
        q = dict(urllib.parse.parse_qsl(urllib.parse.urlsplit(f['url']).query))
        if q.get('itag') and q.get('lmt'):
            extra = '-' + hashlib.sha1(q['xtags'].encode()).hexdigest()[:6] if q.get('xtags') else ''
            return f'{q["itag"]}-{q["lmt"]}{extra}'
    return text(str(f.get('format_id') or ''), 100)


def codec(value, missing):
    if value == 'none' or (missing and not value):
        return ''
    return text(value, 40) or 'unknown'


def streams(info, cookies_for):
    formats = [f for f in info.get('formats') or [] if isinstance(f, dict) and web(f.get('url'))
               and (not f.get('has_drm') or f['has_drm'] == 'maybe')
               and f.get('protocol') in ('http', 'https', 'm3u8', 'm3u8_native')
               and f.get('ext') != 'mhtml' and not (f.get('vcodec') == 'none' and f.get('acodec') == 'none')]
    # Dubbed tracks look like the original to the player, so only the best language stays.
    spoken = [f for f in formats if f.get('acodec') != 'none' and f.get('language')]
    if spoken:
        best = max(enumerate(spoken), key=lambda p: (number(p[1].get('language_preference')), p[0]))[1]['language']
        formats = [f for f in formats if f.get('acodec') == 'none' or f.get('language') in (None, best)]
    plain = [f for f in formats if '-drc' not in str(f.get('format_id'))]
    out, seen = [], set()
    for f in reversed(plain or formats):           # best first
        ident = stream_id(f)
        if ident in seen or len(out) >= 200:
            continue
        seen.add(ident)
        no_video = f.get('resolution') == 'audio only' or f.get('vcodec') == 'none'
        headers = {k: v for k, v in (f.get('http_headers') or {}).items()
                   if isinstance(k, str) and isinstance(v, str) and not re.search(r'[\r\n]', k + v)}
        if cookie := cookies_for(f['url']):        # set by the site during this very extraction
            headers['Cookie'] = cookie
        out.append({
            'id': ident, 'url': f['url'], 'headers': headers,
            'vcodec': codec(f.get('vcodec'), no_video), 'acodec': codec(f.get('acodec'), False),
            'height': number(f.get('height'), 0), 'fps': number(f.get('fps'), 0),
            'bitrate': number((f.get('tbr') or 0) * 1000, 0), 'bytes': number(f.get('filesize'), 0),
            'hls': f['protocol'].startswith('m3u8')})
    return out


def captions(info):
    out = []
    for key, automatic in (('subtitles', False), ('automatic_captions', True)):
        tracks = info.get(key)
        for lang, variants in (tracks.items() if isinstance(tracks, dict) else ()):
            for v in variants or []:
                url = web(v.get('url'))
                if (url and v.get('ext') == 'vtt' and not str(v.get('protocol')).startswith('m3u8')
                        and not (automatic and 'tlang=' in url)):     # hundreds of machine translations
                    out.append({'lang': text(lang, 40), 'name': text(v.get('name'), 100) or text(lang, 40),
                                'url': url, 'auto': automatic})
                    break
    # "en-orig" and "en" are the same track.
    languages = {c['lang'] for c in out if c['auto']}
    return [c for c in out if not (c['auto'] and c['lang'].removesuffix('-orig') != c['lang']
                                   and c['lang'].removesuffix('-orig') in languages)][:100]


def chapters(info):
    out = []
    for c in info.get('chapters') or []:
        at = c.get('start_time') if isinstance(c, dict) else None
        if isinstance(at, (int, float)) and at >= 0 and text(c.get('title')) and (not out or at > out[-1]['at']):
            out.append({'at': int(at), 'title': text(c.get('title'), 200)})
    return out[:100] if len(out) > 1 else []


# ---- jobs ----

class Job:
    def __init__(self, request):
        self.request = request
        self.id = request.get('id')
        self.cancelled = threading.Event()
        self.failed_js = False


class Current(threading.local):
    job = None


current = Current()


def checkpoint():
    if current.job and current.job.cancelled.is_set():
        raise Cancelled


class Logger:
    """yt-dlp reports every step here, which makes it the place where a cancelled job can end cleanly."""

    def debug(self, message):
        checkpoint()

    info = debug

    def warning(self, message, *args, **kwargs):
        checkpoint()
        if current.job and 'challenge solving failed' in str(message):
            current.job.failed_js = True
        log(f'warning: {message}')

    def error(self, message, *args, **kwargs):
        log(f'error: {message}')


LOGIN = re.compile(r'sign in|log ?in|registered users|members[- ]only|member[- ]exclusive|private video|video is private'
                   r'|confirm your age|age[- ]restricted|subscribers? only|requires? (?:payment|purchase|authentication)'
                   r'|account credentials|use --cookies', re.I)
UNAVAILABLE = re.compile(r'unavailable|not available|removed|terminated|deleted|does not exist|drm|unsupported url'
                         r'|premieres in|will begin|live event|has ended|blocked it|geo', re.I)


def classify(error):
    """(kind, text for people)"""
    chain, seen, todo = [], set(), [error]
    while todo:
        e = todo.pop(0)
        if e is None or id(e) in seen or not isinstance(e, BaseException):
            continue
        seen.add(id(e))
        chain.append(e)
        info = getattr(e, 'exc_info', None)
        todo += [info[1] if isinstance(info, tuple) and len(info) > 1 else None,
                 getattr(e, 'cause', None), getattr(e, 'reason', None), e.__cause__]
    names = {c.__name__ for e in chain for c in type(e).__mro__}
    message = next((str(e) for e in chain if str(e)), type(error).__name__)
    message = re.sub(r'\x1b\[[\d;]*m', '', message)
    message = re.sub(r'^(?:ERROR: *)?(?:\[[^\]]+\] *)?', '', message)
    message = re.split(r'; please report this issue|\. *Use --cookies|\(caused by|\nYou might want', message)[0]
    message = re.sub(r'^[\w-]{6,40}: ', '', message).strip()[:300] or 'Unknown error'

    if any(isinstance(e, Failure) for e in chain):
        failure = next(e for e in chain if isinstance(e, Failure))
        return failure.kind, str(failure)
    if re.search(r"not a (?:ro)?bot", message, re.I):
        return 'login', 'YouTube is asking this connection to prove it is not a bot. Try again later.'
    status = next((e.status for e in chain if isinstance(getattr(e, 'status', None), int)), 0)
    if status:
        if status in (404, 410):
            return 'unavailable', 'This page does not exist (any more).'
        if status == 429:
            return 'unavailable', 'The site receives too many requests from this network. Try again later.'
        if status >= 500:
            return 'unavailable', f'The site has a problem at the moment (HTTP {status}).'
        if status == 401:
            return 'login', 'This site wants a login.'
        return 'broken', message
    if names & {'TransportError', 'SSLError', 'ProxyError', 'URLError', 'TimeoutError', 'gaierror', 'ConnectionError'}:
        return 'offline', 'No connection to the site.'
    if LOGIN.search(message):
        return 'login', message
    if any(getattr(e, 'expected', None) is True for e in chain) or 'GeoRestrictedError' in names:
        return 'unavailable', message
    if 'DownloadError' in names and UNAVAILABLE.search(message):
        return 'unavailable', message
    return 'broken', message


# ---- yt-dlp ----

def load(zipapp, code_dir):
    """Imports yt-dlp. Unpacked it starts three times as fast, because Python can keep its compiled files."""
    os.environ['YTDLP_NO_PLUGINS'] = '1'
    places = [zipapp]
    if code_dir and zipfile.is_zipfile(zipapp):
        try:
            places.insert(0, unpack(zipapp, code_dir))
        except Exception as e:             # full disk, read-only: the zipapp itself works too
            log(f'cannot unpack: {e}')
    for i, place in enumerate(places):
        sys.path.insert(0, place)
        try:
            import yt_dlp
            import yt_dlp.version
            if not os.path.abspath(yt_dlp.__file__).startswith(os.path.abspath(place) + os.sep):
                raise ImportError('this file is no yt-dlp')    # and Python found an old one of the system
            return yt_dlp
        except Exception:
            if i == len(places) - 1:
                raise
            log(f'the unpacked copy is damaged: {sys.exc_info()[1]}')
            sys.path.remove(place)
            for name in [n for n in sys.modules if n.split('.')[0] in ('yt_dlp', 'yt_dlp_ejs')]:
                del sys.modules[name]
            shutil.rmtree(place, ignore_errors=True)


def unpack(zipapp, code_dir):
    with open(zipapp, 'rb') as f:
        name = hashlib.sha256(f.read()).hexdigest()[:24]
    target = os.path.join(code_dir, name)
    if not os.path.isdir(target):
        os.makedirs(code_dir, exist_ok=True)
        temp = tempfile.mkdtemp(prefix='tmp-', dir=code_dir)
        try:
            with zipfile.ZipFile(zipapp) as z:
                z.extractall(temp)
            os.rename(temp, target)        # another pipe may have been faster, then this fails
        except OSError:
            shutil.rmtree(temp, ignore_errors=True)
            if not os.path.isdir(target):
                raise
    os.utime(target)
    # The versions still in use were touched at their start; three are enough for current, fallback and trial.
    others = sorted((e for e in os.scandir(code_dir) if e.is_dir(follow_symlinks=False) and e.name != name),
                    key=lambda e: e.stat().st_mtime, reverse=True)
    for e in others[3:]:
        if time.time() - e.stat().st_mtime > 86400:
            shutil.rmtree(e.path, ignore_errors=True)
    return target


class Site:
    """Everything that talks to yt-dlp."""

    def __init__(self, yt_dlp, qjs, cache):
        self.yt_dlp = yt_dlp
        self.version = str(yt_dlp.version.__version__)
        # An update may change the format of what is cached, so each version keeps its own.
        self.cache = os.path.join(cache, re.sub(r'[^\w.-]', '_', self.version)) if cache else None
        self.lock = threading.Lock()
        self.pool = collections.defaultdict(list)
        self.titles = collections.OrderedDict()      # YouTube id -> title, for the related videos
        self.lists = collections.OrderedDict()
        self.nearby = collections.OrderedDict()      # YouTube id -> videos beside it, and how to get more
        self.words = collections.OrderedDict()       # what was suggested lately
        self.comments = collections.OrderedDict()
        self.running = {}
        self.full = threading.BoundedSemaphore(MAX_FULL)
        self.purged_at = 0
        name = os.path.basename(qjs).lower()
        self.runtimes = {} if not qjs else {'node' if name.startswith('node') else 'quickjs': {'path': qjs}}
        self.prepare()

    def prepare(self):
        try:
            from yt_dlp.extractor.youtube.jsc._builtin.ejs import EJSBaseJCP
            if hasattr(EJSBaseJCP, '_ENABLE_PREPROCESSED_PLAYER_CACHE'):
                EJSBaseJCP._ENABLE_PREPROCESSED_PLAYER_CACHE = True
        except Exception as e:
            log(f'no cache for preprocessed players: {e}')
        try:
            big = [p for root, _, files in os.walk(self.cache or '') for f in files
                   if os.path.getsize(p := os.path.join(root, f)) > 256 << 10]
            for p in sorted(big, key=os.path.getmtime, reverse=True)[6:]:
                os.unlink(p)                          # yt-dlp never removes old players
            if self.cache:
                os.makedirs(self.cache, exist_ok=True)
                os.utime(self.cache)
                for e in os.scandir(os.path.dirname(self.cache)):    # of versions not started for a week
                    if (re.match(r'20\d\d\.\d\d\.\d\d', e.name) and e.is_dir(follow_symlinks=False)
                            and time.time() - e.stat().st_mtime > 7 * 86400):
                        shutil.rmtree(e.path, ignore_errors=True)
        except OSError as e:
            log(f'cache: {e}')

    def options(self, profile):
        o = {
            'quiet': True, 'color': {'stdout': 'never', 'stderr': 'never'}, 'noprogress': True,
            'logger': Logger(), 'cachedir': self.cache or False,
            'socket_timeout': 12, 'extractor_retries': 2, 'js_runtimes': {}, 'noplaylist': True,
            'extract_flat': 'in_playlist', 'usenetrc': False, 'enable_file_urls': False, 'playlistend': 50,
            # Everything is offered to the player, nothing is chosen here. This also avoids test downloads.
            'format': lambda context: context['formats'][-1:],
            'extractor_args': {'youtube': {}, 'youtubetab': {'approximate_date': ['']}},
        }
        if profile == 'full':
            o['js_runtimes'] = self.runtimes
        elif profile == 'list':
            o['noplaylist'] = False
        elif profile.startswith('comments'):
            n = profile.partition(':')[2]
            o.update(getcomments=True, ignore_no_formats_error=True)
            o['extractor_args']['youtube'] = {'max_comments': [n, n, '0', '0'], 'comment_sort': ['top']}
        return o

    def borrow(self, profile):
        with self.lock:
            if self.pool[profile]:
                return self.pool[profile].pop()
        return self.yt_dlp.YoutubeDL(self.options(profile))

    def give_back(self, profile, ydl):
        """Reused for its open connections; not for ever, because it remembers things."""
        ydl.pipe_uses = getattr(ydl, 'pipe_uses', 0) + 1
        with self.lock:
            if len(self.pool[profile]) < 2 and ydl.pipe_uses < 25:
                self.pool[profile].append(ydl)
                return
        ydl.close()

    def extract(self, profile, url, **more):
        """(info, cookies_for)"""
        checkpoint()
        ydl = self.borrow(profile)
        info = ydl.extract_info(url, download=False, **more)
        if not isinstance(info, dict):
            raise Failure('unavailable', 'Nothing was found at this address.')

        def cookies_for(address):
            try:
                return ydl.cookiejar.get_cookie_header(address)
            except Exception:
                return None
        return info, cookies_for, ydl

    def remember(self, store, key, value, limit):
        with self.lock:
            store.pop(key, None)
            store[key] = value
            while len(store) > limit:
                store.popitem(last=False)

    # -- resolve --

    def resolve(self, url, stage):
        if not web(url):
            raise Failure('unavailable', 'This is not a web address.')
        if answer := direct(url):
            return answer
        if YOUTUBE.match(url):
            return self.resolve_once(url, 'full' if stage == 'full' else 'quick')
        return {**self.shared(url), 'durable': True}  # other sites have one stage, so both requests share the work

    def shared(self, url):
        with self.lock:
            entry = self.running.get(url)
            if entry and entry['done'].is_set() and time.time() - entry['at'] > 20:
                entry = None
            mine = entry is None
            if mine:
                entry = self.running[url] = {'done': threading.Event(), 'at': time.time(), 'answer': None}
        if mine:
            try:
                entry['answer'] = self.resolve_once(url, 'full')
                entry['at'] = time.time()
            finally:
                entry['done'].set()
                with self.lock:
                    if entry['answer'] is None:
                        self.running.pop(url, None)
                    for key in [k for k, e in self.running.items()
                                if e['done'].is_set() and time.time() - e['at'] > 20]:
                        del self.running[key]
            return entry['answer']
        while not entry['done'].wait(.1):
            checkpoint()
        return entry['answer'] or self.resolve_once(url, 'full')   # the other one failed or was cancelled

    def resolve_once(self, url, profile):
        if profile != 'full':
            return self.resolve_with(url, profile)
        while not self.full.acquire(timeout=.1):
            checkpoint()
        try:
            job = current.job
            job.failed_js = False
            answer = self.resolve_with(url, profile)
            if job.failed_js and self.runtimes and self.purge():
                job.failed_js = False
                answer = self.resolve_with(url, profile)
            if job.failed_js:
                answer['degraded'] = True
            return answer
        finally:
            self.full.release()

    def purge(self):
        """The JavaScript solve failed. Perhaps a cached player is damaged: start afresh, but not all the time."""
        with self.lock:
            if not self.cache or time.time() - self.purged_at < 600:
                return False
            self.purged_at = time.time()
        shutil.rmtree(self.cache, ignore_errors=True)
        return True

    def resolve_with(self, url, profile):
        url, _, index = url.partition('#pipe-entry=')
        info, cookies_for, ydl = self.extract(profile, url)
        for _ in range(4):                 # a page around one video, or one chosen entry of a page
            if info.get('_type') not in ('playlist', 'multi_video'):
                break
            entries = [e for e in info.get('entries') or [] if isinstance(e, dict)]
            if index.isdigit() and int(index) < len(entries):
                entry = entries[int(index)]
            elif len(entries) == 1:
                entry = entries[0]
            else:
                return {'video': {**as_video({**info, 'webpage_url': url}), 'is_list': True}, 'description':
                        text(info.get('description'), 20000), 'streams': [], 'captions': [], 'durable': True}
            index = ''
            info = entry
            if entry.get('_type') in ('url', 'url_transparent'):
                info, cookies_for, ydl = self.extract(profile, entry['url'], ie_key=entry.get('ie_key'))
        found = streams(info, cookies_for)
        if not found:
            if any(isinstance(f, dict) and f.get('has_drm') for f in info.get('formats') or []):
                raise Failure('unavailable', 'This video is copy protected (DRM).')
            raise Failure('unavailable' if info.get('formats') else 'broken',
                          'This video comes in no format that can be played here.')
        video = as_video({**info, 'webpage_url': info.get('webpage_url') or url, 'timestamp': None})
        video['published'] = day(info)
        if YOUTUBE.match(url):
            self.remember(self.titles, video['id'], video['title'], 200)
        if not (current.job and current.job.failed_js):    # it reports some warnings only once
            self.give_back(profile, ydl)
        return {'video': video, 'description': text(info.get('description'), 20000),
                'streams': found, 'captions': captions(info), 'chapters': chapters(info),
                'durable': profile == 'full'}

    # -- lists --

    def search(self, query, offset, count):
        query = text(query, 300)
        if not query:
            return {'items': [], 'more': False}
        return self.page(f'ytsearch{MAX_ENTRIES}:{query}', offset, count, search=True)

    def songs(self, query, offset, count):
        """Songs instead of videos. Artist and length are only in the site's own answer; without it the list is plainer."""
        query = text(query, 300)
        if not query:
            return {'items': [], 'more': False}
        try:
            answer = self.grow('songs ' + query, offset, count, lambda token: self.song_page(query, token), song_items)
            if answer['items'] or offset:
                return answer
        except Exception as e:
            if classify(e)[0] in ('offline', 'login'):
                raise
            log(f'no song search: {type(e).__name__}: {e}')
        return self.search(query, offset, count)

    def song_page(self, query, token):
        ydl = self.borrow('list')
        ie = ydl.get_info_extractor('YoutubeMusicSearchURL')
        ie.initialize()
        ask = {'continuation': token} if token else {'query': query, 'params': SONGS}
        page = ie._extract_response(item_id=query, ep='search', query=ask, default_client='web_music')
        self.give_back('list', ydl)
        return page

    def radio(self, url, title, offset, count):
        """Music that goes on from a song."""
        found = YOUTUBE_ID.search(url or '') if YOUTUBE.match(url or '') else None
        if found:
            try:
                answer = self.related(url, 'RD' + found[1], found[1], offset, count)
                if answer['items']:
                    return answer
            except Exception as e:
                if classify(e)[0] in ('offline', 'login'):
                    raise
                log(f'no radio for this song: {type(e).__name__}: {e}')
        return self.near(url, title, offset, count)

    def list(self, url, offset, count):
        if not web(url):
            raise Failure('unavailable', 'This is not a web address.')
        parts = urllib.parse.urlsplit(url)
        if YOUTUBE.match(url):
            query = urllib.parse.parse_qs(parts.query)
            mix = next((v for v in query.get('list', []) if v.startswith('RD')), None)
            if mix:
                return self.related(url, mix, query.get('v', [mix[-11:]])[0], offset, count)
            if re.fullmatch(r'/(?:channel/[^/]+|c/[^/]+|user/[^/]+|@[^/]+)/?', parts.path):
                try:
                    return self.page(url.split('?')[0].rstrip('/') + '/videos', offset, count)
                except Exception as e:
                    if 'does not have a' not in str(e):
                        raise                          # else: only shorts or streams, take the front page
        return self.page(url, offset, count)

    def near(self, url, title, offset, count):
        """What the site itself shows beside a video. Where that is unknown, a search for its title comes close."""
        if YOUTUBE.match(url or ''):
            found = YOUTUBE_ID.search(url)
            try:
                if found:
                    answer = self.beside(found[1], offset, count)
                    if answer['items'] or offset:
                        return answer
            except Exception as e:
                if classify(e)[0] in ('offline', 'login'):
                    raise
                log(f'nothing beside this video: {type(e).__name__}: {e}')
        answer = self.search(title, offset, count)
        answer['items'] = [v for v in answer['items'] if v['url'] != url]
        return answer

    def grow(self, key, offset, count, ask, read):
        """A list that comes in pages with tokens: `ask` gets a page, `read` adds its items and returns the next token."""
        with self.lock:
            entry = self.nearby.get(key)
        if not entry or (not offset and time.time() - entry['at'] > SESSION_S):
            entry = {'items': [], 'token': '', 'at': time.time()}
        rounds = 0
        while len(entry['items']) < offset + count and entry['token'] is not None and rounds < 2:
            rounds += 1
            checkpoint()
            page = ask(entry['token'])
            items, entry = list(entry['items']), dict(entry)
            entry['token'] = read(page, items)
            entry['items'] = items
        self.remember(self.nearby, key, entry, 40)
        return {'items': entry['items'][offset:offset + count],
                'more': len(entry['items']) > offset + count or entry['token'] is not None}

    def beside(self, video_id, offset, count):
        def ask(token):
            ydl = self.borrow('list')
            ie = ydl.get_info_extractor('YoutubeTab')
            ie.initialize()
            page = ie._call_api('next', {'continuation': token} if token else {'videoId': video_id}, video_id)
            self.give_back('list', ydl)
            return page
        return self.grow(video_id, offset, count, ask, lambda page, items: beside_items(page, items, video_id))

    def get_json(self, url):
        ydl = self.borrow('suggest')
        with ydl.urlopen(url) as r:
            answer = json.loads(r.read(MAX_LINE * 4))
        self.give_back('suggest', ydl)
        return answer

    def extra(self, url, what):
        """What viewers know about a video: parts to skip (SponsorBlock) and votes (Return YouTube Dislike). SponsorBlock
        only learns the first letters of a hash, not which video it is."""
        out = {'skips': [], 'likes': -1, 'dislikes': -1}
        found = YOUTUBE_ID.search(url or '') if YOUTUBE.match(url or '') else None
        if not found:
            return out
        ident = found[1]
        if 's' in what:
            try:
                head = hashlib.sha256(ident.encode()).hexdigest()[:4]
                names = urllib.parse.quote(json.dumps(list(SKIPS)))
                out['skips'] = skips(self.get_json(f'{SPONSOR}{head}?categories={names}'), ident)
            except Exception as e:
                log(f'no parts to skip: {type(e).__name__}')        # 404: nobody marked anything
        if 'd' in what:
            try:
                votes = self.get_json(VOTES + ident)
                out['likes'], out['dislikes'] = number(votes.get('likes')), number(votes.get('dislikes'))
            except Exception as e:
                log(f'no votes: {type(e).__name__}')
        return out

    def suggest(self, query, lang):
        """Empty when anything goes wrong: nobody waits for this."""
        query = text(query, 100)
        lang = lang if re.fullmatch(r'[a-z]{2}', str(lang)) else 'en'
        if not query:
            return {'words': []}
        with self.lock:
            known = self.words.get((lang, query))
        if known is None:
            try:
                ydl = self.borrow('suggest')
                with ydl.urlopen(SUGGEST + urllib.parse.urlencode({'hl': lang, 'q': query})) as r:
                    kind = r.headers.get_content_charset() or 'utf-8'
                    answer = json.loads(r.read(MAX_LINE).decode(kind, 'replace'))
                self.give_back('suggest', ydl)
                known = [text(w, 100) for w in answer[1] if isinstance(w, str) and w.strip()][:10]
            except Exception as e:
                log(f'no suggestions: {type(e).__name__}')     # what was typed stays out of the log
                return {'words': []}
            self.remember(self.words, (lang, query), known, 200)
        return {'words': known}

    def related(self, url, mix, video_id, offset, count):
        """YouTube makes a mix only for music. For everything else, a search for the title comes close."""
        def others(answer):
            answer['items'] = [v for v in answer['items'] if v['id'] != video_id]
            return answer
        try:
            answer = self.page(f'{WATCH}{video_id}&list={mix}', offset, count)
            if answer['list']['is_list'] and (offset or len(answer['items']) > 1):
                return others(answer)
        except Exception as e:
            if classify(e)[0] in ('offline', 'login'):     # more requests would only make it worse
                raise
        with self.lock:
            title = self.titles.get(video_id)
        if not title:
            title = self.resolve_once(WATCH + video_id, 'quick')['video']['title']
        answer = others(self.search(title, offset, count))
        answer['list'] = as_video({'_type': 'playlist', 'id': mix, 'webpage_url': url, 'title': title})
        return answer

    def page(self, url, offset, count, search=False):
        """An open list keeps its place, so page 5 costs one request and not five."""
        with self.lock:
            entry = self.lists.get(url)
            if entry is None or (time.time() - entry.at > SESSION_S) or (offset == 0 and time.time() - entry.at > 60):
                entry = OpenList(self, url)
                self.lists[url] = entry
                while len(self.lists) > 8:
                    self.lists.popitem(last=False)
            self.lists.move_to_end(url)
        while not entry.lock.acquire(timeout=.1):
            checkpoint()
        try:
            items, more = entry.read(offset, count)
        except BaseException:
            with self.lock:
                if self.lists.get(url) is entry:
                    del self.lists[url]
            raise
        finally:
            entry.lock.release()
        return {'items': items, 'more': more} if search else {'items': items, 'more': more, 'list': entry.head}

    # -- comments --

    def comment_page(self, url, offset, count):
        if not web(url):
            raise Failure('unavailable', 'This is not a web address.')
        with self.lock:
            known = self.comments.get(url)
        if not known or time.time() - known[0] > SESSION_S or (offset + count > len(known[1]) and known[2]):
            wanted = 40
            while wanted < offset + count + 1:
                wanted *= 2
            wanted = min(wanted, 640)
            profile = f'comments:{wanted}'
            info, _, ydl = self.extract(profile, url)
            if not isinstance(info.get('comments'), list):
                extractor = info.pop('__post_extractor', None)      # some versions leave this to the download
                info.update((extractor() if callable(extractor) else None) or {})
            found = [{'author': text(c.get('author'), 100), 'text': text(c.get('text'), 4000),
                      'published': ago(c.get('timestamp')) or text(c.get('_time_text'), 40),
                      'likes': number(c.get('like_count'))}
                     for c in info.get('comments') or [] if isinstance(c, dict) and text(c.get('text'))
                     and c.get('parent') in (None, 'root')]
            ydl.close()
            known = (time.time(), found, len(found) >= wanted * .9 and wanted < 640)
            self.remember(self.comments, url, known, 8)
        page = known[1][offset:offset + count]
        return {'comments': page, 'more': offset + count < len(known[1]) or (known[2] and bool(page))}

    # -- probe --

    def probe(self):
        """Would a user be happy with this version? Search, a full resolve, and bytes from far inside a file."""
        problem = None
        for video in PROBE_VIDEOS[:2]:
            try:
                answer = self.resolve_once(WATCH + video, 'full')
                if answer.get('degraded'):
                    raise Failure('broken', 'The JavaScript challenges of YouTube cannot be solved.')
                self.read_far(answer['streams'])
                break
            except Exception as e:
                problem = e
                if classify(e)[0] in ('offline', 'login'):     # more requests would only make it worse
                    raise
        else:
            raise problem
        if not OpenList(self, 'ytsearch5:music').read(0, 5)[0]:
            raise Failure('broken', 'The search finds nothing.')
        return {}

    def read_far(self, found):
        audio = [s for s in found if not s['vcodec'] and s['bytes'] > 100000 and not s['hls']]
        if not audio:
            raise Failure('broken', 'No audio file was found.')
        start = audio[0]['bytes'] * 9 // 10
        ydl = self.borrow('quick')
        request = self.yt_dlp.networking.Request(
            audio[0]['url'], headers={**audio[0]['headers'], 'Range': f'bytes={start}-{start + 65535}'})
        with ydl.urlopen(request) as response:
            if response.status != 206 or len(response.read(65536)) < 4096:
                raise Failure('broken', 'The links that were found do not work.')


class OpenList:
    def __init__(self, site, url):
        self.site, self.url = site, url
        self.lock = threading.Lock()
        self.at = time.time()
        self.items, self.seen = [], set()
        self.entries, self.head, self.raw = None, None, {}
        self.ended = False

    def open(self):
        """process=False gives the entries as they come, page by page, instead of a finished list."""
        info, _, self.ydl = self.site.extract('list', self.url, process=False)
        extra = {}
        for _ in range(6):
            if info.get('_type') not in ('url', 'url_transparent'):
                break
            if 'list=RD' in self.url and info.get('ie_key') == 'Youtube':
                break                                          # no mix, only its video: not worth resolving
            if info['_type'] == 'url_transparent':
                extra = {**extra, **{k: v for k, v in info.items() if v is not None}}
            info = self.ydl.extract_info(info['url'], download=False, ie_key=info.get('ie_key'), process=False)
            if not isinstance(info, dict):
                raise Failure('unavailable', 'Nothing was found at this address.')
        for key in ('title', 'thumbnails', 'channel', 'uploader'):
            if extra.get(key):
                info[key] = extra[key]
        self.raw = info
        self.head = as_video({'webpage_url': self.url if web(self.url) else '', **info})
        if info.get('_type') in ('playlist', 'multi_video'):
            entries = info.get('entries')
            self.entries = iter(entries if entries is not None else [])
            if YOUTUBE.match(self.url) and info.get('channel') and self.head['title'].startswith(info['channel']):
                self.head['title'] = text(info['channel'])     # not "Blender - Videos"
        else:                                                  # the address of one video
            self.entries = iter([info])

    def add(self, entry, index, depth=0):
        if not isinstance(entry, dict):
            return
        if entry.get('_type') == 'playlist' and depth < 2 and entry.get('entries') is not None:
            for sub in entry['entries']:                       # the tabs of a channel
                self.add(sub, index, depth + 1)
                if len(self.items) >= MAX_ENTRIES:
                    return
            return
        video = as_video(entry, self.raw)
        if not video['url'] and web(self.url):
            video['url'] = f'{self.url}#pipe-entry={index}'
        if (not video['url'] or video['url'] in self.seen
                or video['title'] in ('[Private video]', '[Deleted video]')):
            return
        self.seen.add(video['url'])
        self.items.append(video)

    def read(self, offset, count):
        want = min(offset + count, MAX_ENTRIES)
        had = len(self.items)
        try:
            if self.entries is None:
                self.open()
                self.index = -1
            useless = 0
            while len(self.items) < want and not self.ended and useless < 200:
                checkpoint()
                before = len(self.items)
                entry = next(self.entries, None)
                self.index += 1
                if entry is None:
                    self.ended = True
                else:
                    self.add(entry, self.index)
                useless = 0 if len(self.items) > before else useless + 1
            if useless >= 200:
                self.ended = True
        except IndexError:                                     # how a PagedList ends
            self.ended = True
        except Exception as e:
            if len(self.items) <= max(had, offset):
                raise
            log(f'list ends early: {e}')
            self.ended = True
        self.at = time.time()
        page = self.items[offset:offset + count]
        return page, bool(page) and (len(self.items) > offset + count or not self.ended) and want < MAX_ENTRIES


def skips(answer, ident):
    out = []
    for video in answer if isinstance(answer, list) else []:
        for s in video.get('segments') or [] if isinstance(video, dict) and video.get('videoID') == ident else []:
            part, level = s.get('segment'), SKIPS.get(s.get('category'))
            if (level and s.get('actionType', 'skip') == 'skip' and isinstance(part, list) and len(part) == 2
                    and all(isinstance(t, (int, float)) for t in part) and part[1] - part[0] >= 1):
                out.append({'from': int(part[0] * 1000), 'to': int(part[1] * 1000), 'level': level})
    return sorted(out, key=lambda s: s['from'])[:60]


def find_all(tree, name, out):
    if isinstance(tree, dict):
        for key, value in tree.items():
            if key == name:
                out.append(value)
            else:
                find_all(value, name, out)
    elif isinstance(tree, list):
        for value in tree:
            find_all(value, name, out)
    return out


def beside_items(page, items, video_id):
    """Adds the videos of an answer about what is beside a video to `items`; returns how to go on, or None."""
    try:
        part = page['contents']['twoColumnWatchNextResults']['secondaryResults']
    except (KeyError, TypeError):
        part = page.get('onResponseReceivedEndpoints')
    have = {video_id, *(v['id'] for v in items)}
    for box in find_all(part, 'lockupViewModel', []):
        ident = box.get('contentId')
        if box.get('contentType') != 'LOCKUP_CONTENT_TYPE_VIDEO' or not isinstance(ident, str) or ident in have:
            continue
        have.add(ident)
        data = (box.get('metadata') or {}).get('lockupMetadataViewModel') or {}
        rows = find_all(data, 'metadataParts', [])
        parts = [p for row in rows for p in row if isinstance(p, dict)]
        said = [text(p.get('accessibilityLabel') or (p.get('text') or {}).get('content')) for p in parts]
        badges = [text(b.get('text')) for b in find_all(box, 'thumbnailBadgeViewModel', [])]
        clock = next((b for b in badges if re.fullmatch(r'\d+(:\d\d){1,2}', b)), '')
        channel = next((b['browseId'] for b in find_all(data, 'browseEndpoint', [])
                        if str(b.get('browseId')).startswith('UC')), '')
        views = next((counted(s) for s in said if re.search(r'\d.* (views?|watching)$', s)), -1)
        items.append({
            'id': ident, 'url': WATCH + ident, 'title': text((data.get('title') or {}).get('content')),
            'channel': said[0] if said else '',
            'channel_url': f'https://www.youtube.com/channel/{channel}' if channel else '',
            'thumb': f'https://i.ytimg.com/vi/{ident}/hqdefault.jpg',
            'published': next((s for s in said if re.fullmatch(r'\d+ \w+ ago', s)), ''),
            'duration': seconds(clock),
            'views': views, 'live': any(b.upper() == 'LIVE' for b in badges), 'is_list': False})
    tokens = [t for c in find_all(part, 'continuationItemRenderer', []) for t in find_all(c, 'token', []) if isinstance(t, str)]
    return tokens[-1] if tokens else None


def song_items(page, items):
    """Adds the songs of an answer of the music search to `items`; returns how to go on, or None."""
    have = {v['id'] for v in items}
    for box in find_all(page, 'musicResponsiveListItemRenderer', []):
        ident = next((i for i in find_all(box.get('overlay'), 'videoId', []) if isinstance(i, str)), '')
        columns = [[p for p in find_all(c, 'runs', []) for p in p if isinstance(p, dict)] for c in box.get('flexColumns') or []]
        if not ident or ident in have or not columns or not columns[0]:
            continue
        have.add(ident)
        said = columns[1] if len(columns) > 1 else []
        artists = [p for p in said if str(next(iter(find_all(p, 'browseId', [])), '')).startswith('UC')]
        clock = next((text(p.get('text')) for p in said if re.fullmatch(r'\d+(:\d\d){1,2}', text(p.get('text')))), '')
        plays = next((text(p.get('text')) for c in columns[2:] for p in c), '')
        items.append({
            'id': ident, 'url': WATCH + ident, 'title': text(columns[0][0].get('text')),
            'channel': ', '.join(text(p.get('text')) for p in artists) or (text(said[0].get('text')) if said else ''),
            'channel_url': f"https://www.youtube.com/channel/{find_all(artists[0], 'browseId', [])[0]}" if artists else '',
            'thumb': f'https://i.ytimg.com/vi/{ident}/hqdefault.jpg', 'published': '', 'duration': seconds(clock),
            'views': counted(plays), 'live': False, 'is_list': False})
    more = [d.get('continuation') for d in find_all(page, 'nextContinuationData', []) if isinstance(d, dict)]
    return more[-1] if more and isinstance(more[-1], str) else None


def seconds(clock):
    return sum(int(n) * 60 ** i for i, n in enumerate(reversed(clock.split(':')))) if clock else -1


def counted(words):
    """'167 thousand views', '1.2M views' -> a number, -1 unknown"""
    m = re.match(r'([\d.,]+)\s*(thousand|million|billion|[KMB])?', words)
    unit = {'t': 1e3, 'k': 1e3, 'm': 1e6, 'b': 1e9}.get((m[2] or ' ')[0].lower(), 1) if m else 0
    try:
        return int(float(m[1].replace(',', '')) * unit)
    except (TypeError, ValueError):
        return -1


# ---- the server ----

class Server:
    def __init__(self, site, out):
        self.site, self.out = site, out
        self.lock = threading.Lock()
        self.jobs = {}
        self.queue = queue.SimpleQueue()
        self.quick = queue.SimpleQueue()                       # suggestions do not wait behind videos
        threading.stack_size(1 << 20 if sys.platform != 'darwin' else 0)
        for _ in range(MAX_JOBS):
            threading.Thread(target=self.work, daemon=True).start()
        threading.Thread(target=self.work, args=(self.quick,), daemon=True).start()

    def answer(self, job, message):
        """Exactly one answer per request: whoever removes the job may speak."""
        with self.lock:
            if self.jobs.get(job.id) is not job:
                return
            del self.jobs[job.id]
        self.out.send({'id': job.id, **message})

    def work(self, source=None):
        source = source or self.queue
        while True:
            job = source.get()
            if job.cancelled.is_set():
                continue
            current.job = job
            try:
                message = {'ok': True, **self.run(job.request)}
            except Cancelled:
                message = {'ok': False, 'error': 'cancelled', 'message': ''}
            except MemoryError:
                log('out of memory')
                leave()                                        # the program starts a fresh worker
            except Exception as e:
                kind, reason = classify(e)
                log(f'{job.request.get("op")} failed: {kind}: {type(e).__name__}: {e}')
                message = {'ok': False, 'error': kind, 'message': reason}
            finally:
                current.job = None
            self.answer(job, message)

    def run(self, r):
        op, site = r.get('op'), self.site
        offset = min(max(number(r.get('offset'), 0), 0), 100000)
        count = min(max(number(r.get('count'), 24), 1), 100)
        if op == 'search':
            return site.search(r.get('q'), offset, count)
        if op == 'songs':
            return site.songs(r.get('q'), offset, count)
        if op == 'radio':
            return site.radio(r.get('url'), r.get('title'), offset, count)
        if op == 'list':
            return site.list(r.get('url'), offset, count)
        if op == 'resolve':
            return site.resolve(r.get('url'), r.get('stage'))
        if op == 'comments':
            return site.comment_page(r.get('url'), offset, count)
        if op == 'related':
            return site.near(r.get('url'), r.get('title'), offset, count)
        if op == 'extra':
            return site.extra(r.get('url'), str(r.get('what')))
        if op == 'suggest':
            return site.suggest(r.get('q'), r.get('lang'))
        if op == 'probe':
            return site.probe()
        raise Failure('unavailable', 'Unknown request.')

    def take(self, line):
        try:
            request = json.loads(line)
            ident = request['id']
            if isinstance(ident, bool) or not isinstance(ident, int):
                raise ValueError('id')
        except (ValueError, KeyError, TypeError, RecursionError):
            log('ignored a line that is no request')
            return
        if request.get('op') == 'cancel':
            with self.lock:
                target = request.get('target')
                job = self.jobs.get(target) if isinstance(target, int) else None
            if job:
                job.cancelled.set()                            # ends at the next step of yt-dlp ...
                self.answer(job, {'ok': False, 'error': 'cancelled', 'message': ''})    # ... but is answered now
            return
        job = Job(request)
        with self.lock:
            if ident in self.jobs:
                log('ignored a request with an id that is in use')
                return
            self.jobs[ident] = job
        (self.quick if request.get('op') in ('suggest', 'extra') else self.queue).put(job)


def limit_memory():
    try:
        import resource
        _, hard = resource.getrlimit(resource.RLIMIT_DATA)
        soft = MEMORY if hard == resource.RLIM_INFINITY else min(MEMORY, hard)
        resource.setrlimit(resource.RLIMIT_DATA, (soft, hard))
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    except (ImportError, OSError, ValueError, AttributeError):
        pass                                                   # Windows: the job object limits it


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--ytdlp', required=True)
    parser.add_argument('--qjs', default='')
    parser.add_argument('--cache', default='')
    parser.add_argument('--code', default='')
    args = parser.parse_args()
    source = os.fdopen(os.dup(0), 'rb')
    with open(os.devnull, 'rb') as nothing:
        os.dup2(nothing.fileno(), 0)                           # QuickJS must not read our requests
    out = Output()
    limit_memory()
    try:
        site = Site(load(args.ytdlp, args.code), args.qjs, args.cache)
        site.give_back('quick', site.borrow('quick'))          # proves that it works, and warms it up
    except Exception as e:
        log(f'cannot start: {type(e).__name__}: {e}')
        out.send({'event': 'broken', 'message': f'{type(e).__name__}: {e}'[:300]})
        os._exit(3)
    server = Server(site, out)
    out.send({'event': 'ready', 'version': site.version, 'python': sys.version.split()[0]})
    while line := source.readline(MAX_LINE):
        if line.endswith(b'\n'):
            server.take(line)
        else:                                                  # too long, or cut off by the end
            while line and not line.endswith(b'\n'):
                line = source.readline(MAX_LINE)
    leave()


if __name__ == '__main__':
    main()
