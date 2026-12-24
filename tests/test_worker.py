"""worker.py against a made-up yt-dlp: no network. Run: python3 tests/test_worker.py [other python]"""
import json
import os
import pathlib
import queue
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
WORKER = ROOT / 'worker' / 'worker.py'
PYTHON = sys.argv[1] if len(sys.argv) > 1 else sys.executable
sys.dont_write_bytecode = True
sys.path.insert(0, str(WORKER.parent))
import worker as w  # noqa: E402

# What the made-up yt-dlp does depends on the address. It prints on purpose: nothing of that may reach the protocol.
FAKE = r'''
import os, subprocess, sys, time
import yt_dlp.networking
print('noise at import')
class DownloadError(Exception):
    def __init__(self, msg, exc_info=None):
        super().__init__(msg); self.exc_info = exc_info
class ExtractorError(Exception):
    def __init__(self, msg, expected=False, cause=None):
        super().__init__(msg); self.expected = expected; self.cause = cause
class TransportError(Exception): pass
class HTTPError(Exception):
    def __init__(self, status): super().__init__(f'HTTP Error {status}'); self.status = status
def fail(e):
    try: raise e
    except Exception: raise DownloadError('ERROR: [youtube] abcdefghijk: ' + str(e), sys.exc_info())
class Jar:
    def get_cookie_header(self, url): return 'a=b' if 'cookie' in url else None
class Response:
    status = 206
    def __enter__(self): return self
    def __exit__(self, *a): pass
    def read(self, n): return b'x' * n
CALLS = {}
def item(n): return {'_type': 'url', 'ie_key': 'Youtube', 'id': f'v{n}', 'url': f'https://www.youtube.com/watch?v=v{n}', 'title': f'T{n}'}
class YoutubeDL:
    def __init__(self, params): self.params, self.cookiejar = params, Jar()
    def close(self): pass
    def urlopen(self, request): return Response()
    def extract_info(self, url, download=True, ie_key=None, process=True):
        assert download is False
        CALLS[url] = CALLS.get(url, 0) + 1
        print('noise', url); os.write(1, b'raw noise\n')
        log = self.params['logger']
        if 'slow' in url:
            for _ in range(100): time.sleep(.1); log.debug('step')
        if 'stuck' in url: time.sleep(60)
        if 'child' in url: subprocess.run(['sleep', '4242'])
        if 'bot' in url: fail(ExtractorError("Sign in to confirm you\u2019re not a bot. Use --cookies", True))
        if 'private' in url: fail(ExtractorError('Private video. Sign in if you have access', True))
        if 'gone' in url: fail(ExtractorError('Video unavailable', True))
        if 'offline' in url: fail(ExtractorError('Unable to download', True, TransportError('no route')))
        if 'http404' in url: fail(ExtractorError('Unable to download', True, HTTPError(404)))
        if 'bug' in url: raise KeyError('x')
        if 'badjs' in url and self.params['js_runtimes']: log.warning('n challenge solving failed: Some')
        if url.startswith('ytsearch') or 'endless' in url:
            def entries():
                n = 0
                while True:
                    print('page', n); yield item(n % 1000); n += 1
            return {'_type': 'playlist', 'id': 'q', 'title': 'q', 'entries': entries()}
        if '/videos' in url:
            return {'_type': 'playlist', 'id': 'c', 'title': 'Chan - Videos', 'channel': 'Chan',
                    'channel_url': 'https://www.youtube.com/channel/c', 'entries': [item(1), item(1), item(2)]}
        if 'two' in url:
            return {'_type': 'playlist', 'id': 'two', 'title': 'two', 'entries': [self.video(url, 'x'), self.video(url, 'y')]}
        if 'list=RD' in url: return {'_type': 'url', 'ie_key': 'Youtube', 'url': 'https://www.youtube.com/watch?v=v3'}
        v = self.video(url, 'v3' if 'v3' in url else url[-11:])
        v['calls'] = CALLS[url]
        if self.params.get('getcomments'):
            most = int(self.params['extractor_args']['youtube']['max_comments'][0])
            v['comments'] = [{'text': f'c{i}', 'author': 'A', 'parent': 'root', 'like_count': i} for i in range(min(most, 70))]
        return v
    def video(self, url, ident):
        f = {'protocol': 'https', 'url': 'https://h/' + ident, 'http_headers': {'User-Agent': 'U'}}
        return {'id': ident, 'title': 'Title ' + ident, 'upload_date': '20260102', 'duration': 10.5, 'description': 'D',
                'webpage_url': url if 'two' not in url else None,
                'formats': [dict(f, format_id='140', vcodec='none', acodec='mp4a', filesize=200000),
                            dict(f, format_id='22', vcodec='avc1', acodec='mp4a', height=720, tbr=1000.5)]}
'''
checks = 0


def check(ok, what=''):
    global checks
    checks += 1
    if not ok:
        raise SystemExit(f'FAILED line {sys._getframe(1).f_lineno}: {what}')


def fake_zip(path, code=FAKE):
    with zipfile.ZipFile(path, 'w') as z:
        z.writestr('yt_dlp/__init__.py', code)
        z.writestr('yt_dlp/version.py', "__version__ = '2026.01.02'\n")
        z.writestr('yt_dlp/networking.py', 'class Request:\n    def __init__(self, url, headers=None): self.url = url\n')
    return path


class Client:
    def __init__(self, folder, zipapp, *more):
        self.log = open(folder / 'log', 'ab')
        self.p = subprocess.Popen([PYTHON, '-s', '-P', '-u', str(WORKER), '--ytdlp', str(zipapp), '--qjs', '/bin/true',
                                   '--cache', str(folder / 'cache'), *more], stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=self.log, start_new_session=True)
        self.lines, self.answers, self.n = queue.Queue(), {}, 0
        threading.Thread(target=self.read, daemon=True).start()
        self.first = self.lines.get(timeout=20)

    def read(self):
        for line in self.p.stdout:
            self.lines.put(json.loads(line))      # anything that is no JSON makes the test hang and fail

    def raw(self, data):
        self.p.stdin.write(data)
        self.p.stdin.flush()

    def send(self, op, **fields):
        self.n += 1
        self.raw(json.dumps({'id': self.n, 'op': op, **fields}).encode() + b'\n')
        return self.n

    def wait(self, ident, seconds=20):
        end = time.time() + seconds
        while ident not in self.answers:
            m = self.lines.get(timeout=max(.01, end - time.time()))
            check(m['id'] not in self.answers, 'two answers')
            self.answers[m['id']] = m
        return self.answers[ident]

    def ask(self, op, **fields):
        return self.wait(self.send(op, **fields))

    def close(self):
        self.p.stdin.close()
        started = time.time()
        self.p.wait(5)
        self.log.close()
        return time.time() - started


def units():
    now = time.time()
    day = 86400
    for back, want in ((90, '1 minute ago'), (3 * 3600, '3 hours ago'), (day * 1.5, '1 day ago'), (14 * day, '2 weeks ago'),
                       (31 * day, '1 month ago'), (365 * day, '1 year ago'), (2556 * day, '7 years ago')):
        check(w.ago(now - back) == want, (back, w.ago(now - back)))
    check(w.ago(None) == '' and w.ago('x') == '' and w.number(True) == -1 and w.number(float('nan')) == -1)
    check(w.number(float('inf')) == -1)

    uid = '0123456789abcdef' * 2
    for url in (f'https://customer-ab.cloudflarestream.com/{uid}/iframe', f'https://customer-ab.cloudflarestream.com/{uid}/watch?x=1',
                f'https://customer-ab.cloudflarestream.com/{uid}/manifest/video.mpd'):
        s = w.direct(url)['streams'][0]
        check(s['url'] == f'https://customer-ab.cloudflarestream.com/{uid}/manifest/video.m3u8' and s['hls'], url)
    check(w.direct(f'https://iframe.videodelivery.net/{uid}')['streams'][0]['url'].startswith('https://videodelivery.net/'))
    check(w.direct(f'https://embed.cloudflarestream.com/embed/sdk.js?video={uid}') is not None)
    check(w.direct(f'https://evilcloudflarestream.com/{uid}/iframe') is None)
    check(w.direct('https://a.b/My%20Film.MP4?t=1')['video']['title'] == 'My Film.MP4')
    check(w.direct('https://a.b/x.mp3')['streams'][0]['vcodec'] == '')
    check(w.direct('https://a.b/x.html') is None and w.direct('file:///x.mp4') is None)

    base = {'protocol': 'https', 'vcodec': 'none', 'acodec': 'opus'}
    link = 'https://r1.googlevideo.com/videoplayback?itag=251&lmt=%s&xtags=%s'
    info = {'formats': [
        {**base, 'format_id': '251-0', 'url': link % (5, 'de'), 'language': 'de', 'language_preference': -1},
        {**base, 'format_id': '251-1', 'url': link % (5, 'en'), 'language': 'en', 'language_preference': 10},
        {**base, 'format_id': '251-drc', 'url': link % (6, 'drc'), 'language': 'en', 'language_preference': 10},
        {**base, 'format_id': 'd', 'url': 'https://a/d', 'has_drm': True},
        {**base, 'format_id': 'm', 'url': 'https://a/m', 'protocol': 'mhtml'},
        {**base, 'format_id': 's', 'url': 'https://a/s', 'protocol': 'http_dash_segments'},
        {'format_id': 'h', 'url': 'https://a/cookie.m3u8', 'protocol': 'm3u8_native', 'height': 720,
         'http_headers': {'Good': '1', 'Bad': 'x\r\ny'}}]}
    got = w.streams(info, lambda url: 'a=b' if 'cookie' in url else None)
    check(len(got) == 2 and got[0]['headers'] == {'Good': '1', 'Cookie': 'a=b'} and got[0]['hls'], got)
    check(got[0]['vcodec'] == 'unknown' and got[1]['vcodec'] == '' and got[1]['id'].startswith('251-5-'), got)
    vtt = {'ext': 'vtt', 'url': 'https://a/t'}
    caps = w.captions({'subtitles': {'en': [{'ext': 'json3', 'url': 'https://a/j'}, vtt], 'live_chat': [{'ext': 'json'}]},
                       'automatic_captions': {'en-orig': [vtt], 'en': [vtt], 'fr': [{**vtt, 'url': 'https://a/t?tlang=fr'}]}})
    check([(c['lang'], c['auto']) for c in caps] == [('en', False), ('en', True)], caps)
    thumbs = [{'url': 'https://i/a.webp', 'width': 480}, {'url': 'https://i/b.jpg', 'width': 360}, {'url': 'https://i/c.jpg', 'width': 1280}]
    check(w.thumb({'thumbnails': thumbs}) == 'https://i/b.jpg')


def beside():
    def box(ident, *said, clock='1:02:03', kind='VIDEO'):
        return {'lockupViewModel': {'contentId': ident, 'contentType': 'LOCKUP_CONTENT_TYPE_' + kind, 'contentImage': [
            {'thumbnailBadgeViewModel': {'text': clock}}], 'metadata': {'lockupMetadataViewModel': {'title': {'content': 'T ' + ident},
            'image': {'browseEndpoint': {'browseId': 'UCx'}}, 'rows': [{'metadataParts': [
                {'text': {'content': 'x'}, 'accessibilityLabel': s} for s in said]}]}}}}
    more = {'continuationItemRenderer': {'continuationCommand': {'token': 'next'}}}
    page = {'contents': {'twoColumnWatchNextResults': {'secondaryResults': [box('a', 'Channel', '167 thousand views', '4 days ago'),
            box('me'), box('p', kind='PLAYLIST'), box('a'), box('b', 'C2', '1.2M views', clock='LIVE'), {'lockupViewModel': {'contentId': 5}}, more]}}}
    items = []
    check(w.beside_items(page, items, 'me') == 'next' and [v['id'] for v in items] == ['a', 'b'], items)
    a, b = items
    check(a['duration'] == 3723 and a['views'] == 167000 and a['published'] == '4 days ago' and a['channel'] == 'Channel', a)
    check(b['live'] and b['duration'] == -1 and b['views'] == 1200000, b)
    check(w.beside_items({}, items, 'me') is None and w.beside_items({'contents': None}, [], 'me') is None)
    check(w.beside_items({'onResponseReceivedEndpoints': [box('a'), box('c')]}, items, 'me') is None and len(items) == 3, items)


def songs():
    def run(said, **more):
        return {'text': said, **more}
    def song(ident, title, artist, clock='3:05', plays='26K plays'):
        column = [[run(title)], [run(artist, navigationEndpoint={'browseEndpoint': {'browseId': 'UCa'}}), run(' • '), run(clock)], [run(plays)]]
        return {'musicResponsiveListItemRenderer': {'overlay': {'x': {'videoId': ident}}, 'flexColumns': [
            {'musicResponsiveListItemFlexColumnRenderer': {'text': {'runs': c}}} for c in column]}}
    page = {'a': [song('a', 'One', 'Band'), song('a', 'One', 'Band'), {'musicResponsiveListItemRenderer': {}}, song('b', 'Two', 'Duo', '1:00:01')],
            'c': [{'nextContinuationData': {'continuation': 'next'}}]}
    items = []
    check(w.song_items(page, items) == 'next' and [v['id'] for v in items] == ['a', 'b'], items)
    check(items[0]['channel'] == 'Band' and items[0]['duration'] == 185 and items[0]['views'] == 26000 and items[1]['duration'] == 3601, items)
    check(w.song_items({}, items) is None and w.song_items(None, items) is None and len(items) == 2)


def sponsors():
    def part(a, b, kind='sponsor', act='skip'):
        return {'segment': [a, b], 'category': kind, 'actionType': act}
    answer = [{'videoID': 'other', 'segments': [part(1, 9)]},
              {'videoID': 'abc', 'segments': [part(30, 40.5, 'intro'), part(5, 9), part(1, 2, 'sponsor', 'mute'), part(3, 3.2),
                                              part('a', 4), part(7, 9, 'poi'), {}, {'segment': None}]}, None, 7]
    check(w.skips(answer, 'abc') == [{'from': 5000, 'to': 9000, 'level': 1}, {'from': 30000, 'to': 40500, 'level': 3}], w.skips(answer, 'abc'))
    check(w.skips({}, 'abc') == [] and w.skips(None, 'abc') == [])


def protocol(folder):
    old, other = folder / 'cache' / '2020.01.01', folder / 'cache' / 'images'
    for d in (old, other):
        d.mkdir(parents=True)
        os.utime(d, (1, 1))
    app = fake_zip(folder / 'yt-dlp')
    c = Client(folder, app, '--code', str(folder / 'code'))
    check(c.first['event'] == 'ready' and c.first['version'] == '2026.01.02', c.first)
    yt = 'https://www.youtube.com/watch?v='
    check(not old.exists() and other.exists(), 'only old versions are cleaned up')

    c.raw(b'garbage\n[]\n{"id":"x","op":"search"}\n\xff\xfe\n' + b'[' * 100000 + b'\n' + b'x' * 3000000 + b'\n')
    a = c.ask('search', q='cats', offset=0, count=24)
    check(a['ok'] and a['more'] and [v['id'] for v in a['items']] == [f'v{i}' for i in range(24)], a)
    b = c.ask('search', q='cats', offset=24, count=24)
    check(b['items'][0]['id'] == 'v24' and len(b['items']) == 24)
    check(c.ask('search', q='', offset=0)['items'] == [] and c.ask('nonsense')['error'] == 'unavailable')
    a = c.ask('list', url='https://www.youtube.com/@chan', offset=0, count=24)
    check(a['list']['title'] == 'Chan' and a['list']['is_list'] and len(a['items']) == 2 and not a['more'], a)
    check(a['items'][0]['channel'] == 'Chan')
    a = c.ask('list', url='https://a.b/endless', offset=990, count=24)      # repeats after 1000, must end
    check(len(a['items']) == 10 and not a['more'], len(a['items']))
    a = c.ask('list', url=yt + 'v3&list=RDv3', offset=0, count=5)          # no mix: falls back to the search
    check([v['id'] for v in a['items']] == ['v0', 'v1', 'v2', 'v4'] and a['more'], a)

    q, f = c.ask('resolve', url=yt + 'v3', stage='quick'), c.ask('resolve', url=yt + 'v3', stage='full')
    check(q['ok'] and not q['durable'] and f['durable'] and 'degraded' not in f, (q, f))
    check(f['video']['published'] == '2026-01-02' and f['video']['duration'] == 10 and f['streams'][0]['bitrate'] == 1000500, f)
    check(c.ask('resolve', url=yt + 'badjs', stage='full')['degraded'] is True)
    check(c.ask('resolve', url='https://a.b/page', stage='quick')['durable'] is True)
    a = c.ask('resolve', url='https://a.b/two', stage='quick')
    check(a['video']['is_list'] and not a['streams'])
    items = c.ask('list', url='https://a.b/two', offset=0)['items']
    check(items[1]['url'].endswith('#pipe-entry=1'), items)
    check(c.ask('resolve', url=items[1]['url'], stage='quick')['video']['title'] == 'Title y')
    a = c.ask('comments', url=yt + 'v3', offset=0, count=20)
    check(len(a['comments']) == 20 and a['more'] and a['comments'][3]['likes'] == 3, a)
    a = c.ask('comments', url=yt + 'v3', offset=60, count=20)
    check(len(a['comments']) == 10 and not a['more'], a)
    check(c.ask('probe')['ok'])
    for word, kind in (('bot', 'login'), ('private', 'login'), ('gone', 'unavailable'), ('offline', 'offline'),
                       ('http404', 'unavailable'), ('bug', 'broken')):
        a = c.ask('resolve', url='https://a.b/' + word, stage='full')
        check(a.get('error') == kind and '--cookies' not in a['message'] and 'ERROR' not in a['message'], (word, a))

    # Cancel answers at once, frees the thread, and the late result is never sent.
    slow = [c.send('resolve', url=f'https://a.b/slow{i}', stage='quick') for i in range(8)]
    time.sleep(.3)
    started = time.time()
    for ident in slow:
        c.raw(json.dumps({'id': 999, 'op': 'cancel', 'target': ident}).encode() + b'\n')
    check(all(c.wait(i, 1)['error'] == 'cancelled' for i in slow) and time.time() - started < .5)
    started = time.time()
    check(c.ask('search', q='after', offset=0, count=3)['ok'] and time.time() - started < 1, 'threads are free again')

    c.send('resolve', url='https://a.b/stuck', stage='quick')
    c.send('resolve', url='https://a.b/child', stage='quick')
    time.sleep(.5)
    group = c.p.pid
    check(c.close() < 1, 'ends at EOF')
    time.sleep(.2)
    try:
        os.killpg(group, 0)
        alive = [p for p in pathlib.Path('/proc').glob('[0-9]*/stat') if stat(p)[2:4:1] and stat(p)[4] == str(group) and stat(p)[2] != 'Z']
        check(not alive, 'children are left')
    except ProcessLookupError:
        check(True)


def stat(path):
    try:
        text = path.read_text()
        return ['', '', *text.rpartition(')')[2].split()]
    except OSError:
        return [''] * 9


def damage(folder):
    app = fake_zip(folder / 'yt-dlp')
    code = folder / 'code'
    Client(folder, app, '--code', str(code)).close()
    unpacked = [p for p in code.iterdir()]
    check(len(unpacked) == 1, unpacked)
    (unpacked[0] / 'yt_dlp' / 'version.py').unlink()
    shutil.rmtree(unpacked[0] / 'yt_dlp' / '__pycache__', ignore_errors=True)
    for _ in range(2):                             # from the zipapp, then unpacked again
        c = Client(folder, app, '--code', str(code))
        check(c.first['event'] == 'ready', c.first)
        c.close()
    blocker = folder / 'file'
    blocker.write_text('')
    c = Client(folder, app, '--code', str(blocker / 'x'))
    check(c.first['event'] == 'ready', c.first)
    c.p.send_signal(signal.SIGKILL)
    c.p.wait()
    for content in (b'', b'not a zip', fake_zip(folder / 'bad', 'raise RuntimeError("no")').read_bytes()):
        (folder / 'bad').write_bytes(content)
        c = Client(folder, folder / 'bad', '--code', str(code))
        check(c.first['event'] == 'broken' and c.p.wait(5) == 3, c.first)


units()


beside()
sponsors()
songs()
for test in (protocol, damage):
    with tempfile.TemporaryDirectory(prefix='pipe-worker-') as d:
        test(pathlib.Path(d))
print(f'worker: {checks} checks passed')
