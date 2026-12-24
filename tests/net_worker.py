"""worker.py against the real yt-dlp and the real YouTube, with timings.
It makes about 40 requests to YouTube, which blocks an address that asks too much: run it rarely.
Run: python3 tests/net_worker.py PYTHON YT-DLP QJS WORKDIR [rounds of the resolve test]"""
import json
import pathlib
import queue
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request

PYTHON, YTDLP, QJS, WORK = sys.argv[1:5]
WORKER = pathlib.Path(__file__).resolve().parent.parent / 'worker' / 'worker.py'
YT = 'https://www.youtube.com/'
VIDEOS = ('dQw4w9WgXcQ', 'aqz-KE-bpKQ', 'jNQXAC9IVRw')
failures = 0
pathlib.Path(WORK).mkdir(parents=True, exist_ok=True)
born = time.time()
process = subprocess.Popen([PYTHON, '-s', '-P', '-u', str(WORKER), '--ytdlp', YTDLP, '--qjs', QJS, '--cache', WORK + '/cache',
                            '--code', WORK + '/code'], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                           stderr=open(WORK + '/log', 'wb'), start_new_session=True)
lines, sent, answers = queue.Queue(), {}, {}


def read():
    for line in process.stdout:
        lines.put((time.time(), json.loads(line)))


def send(**request):
    request['id'] = len(sent) + 1
    sent[request['id']] = time.time()
    process.stdin.write(json.dumps(request).encode() + b'\n')
    process.stdin.flush()
    return request['id']


def wait(ident):
    while ident not in answers:
        at, m = lines.get(timeout=100)
        answers[m['id']] = (at - sent[m['id']], m)
    return answers[ident]


def show(name, ident, good=lambda m: True, details=lambda m: ''):
    global failures
    seconds, m = wait(ident)
    ok = m['ok'] and good(m)
    failures += not ok
    print(f'{"ok  " if ok else "FAIL"} {seconds:6.2f} s  {name}: {details(m) if m["ok"] else m["error"] + ": " + m["message"]}', flush=True)
    return m


def read_bytes(streams):
    """Status or size of a piece from 90 % into the smallest plain file."""
    files = [s for s in streams if s['bytes'] > 100000 and not s['hls']]
    if not files:
        return 'no file'
    s = min(files, key=lambda s: s['bytes'])
    start = s['bytes'] * 9 // 10
    try:
        r = urllib.request.Request(s['url'], headers={**s['headers'], 'Range': f'bytes={start}-{start + 9999}'})
        with urllib.request.urlopen(r, timeout=15) as f:
            return len(f.read())
    except (urllib.error.URLError, OSError) as e:
        return str(e)


threading.Thread(target=read, daemon=True).start()
at, first = lines.get(timeout=60)
print(f'{at - born:6.2f} s  {first}', flush=True)


def listed(m):
    return f'{len(m["items"])} items, more {m["more"]}, "{m.get("list", {}).get("title", "")}", first {json.dumps(m["items"][:1], ensure_ascii=False)[:420]}'


def page(name, **request):
    show(name, send(offset=request.pop('offset', 0), count=24, **request), lambda m: len(m['items']) > 3, listed)


page('search', op='search', q='lofi hip hop')
page('search, page 2', op='search', q='lofi hip hop', offset=24)
page('channel', op='list', url=YT + 'channel/UCSMOQeBJ2RAnuFungnQOxLg')
page('channel, page 2', op='list', url=YT + 'channel/UCSMOQeBJ2RAnuFungnQOxLg', offset=24)
page('playlist', op='list', url=YT + 'playlist?list=PLa1F2ddGya_-UvuAqHAksYnB0qL9yWDO6')
page('related, with a mix', op='list', url=f'{YT}watch?v={VIDEOS[0]}&list=RD{VIDEOS[0]}')
page('related, without', op='list', url=f'{YT}watch?v={VIDEOS[1]}&list=RD{VIDEOS[1]}')
for n in range(int(sys.argv[5]) if len(sys.argv) > 5 else 1):
    for v in VIDEOS:
        both = [send(op='resolve', url=f'{YT}watch?v={v}', stage=s) for s in ('quick', 'full')]
        found = []
        for stage, ident in zip(('quick', 'full'), both):
            m = show(f'{stage} {v} round {n + 1}', ident, lambda m: m['streams'] and not m.get('degraded'),
                     lambda m: f'{len(m["streams"])} streams up to {max(s["height"] for s in m["streams"])}p, {len(m["captions"])} captions, '
                               f'degraded {m.get("degraded", False)}, bytes at 90 %: {read_bytes(m["streams"])}')
            found.append({s['id']: s['bytes'] for s in m.get('streams', []) if not s['hls']})
        same = found[0].keys() & found[1].keys()
        print(f'                {len(same)} common files, all of equal size: {all(found[0][i] == found[1][i] for i in same)}')
for offset in (0, 20):
    show(f'comments from {offset}', send(op='comments', url=f'{YT}watch?v={VIDEOS[0]}', offset=offset, count=20),
         lambda m: len(m['comments']) > 5, lambda m: f'{len(m["comments"])}, more {m["more"]}, {json.dumps(m["comments"][:1])[:200]}')
show('probe', send(op='probe'))
status = pathlib.Path(f'/proc/{process.pid}/status')
if status.exists():
    print([x for x in status.read_text().splitlines() if x.startswith(('VmHWM', 'VmRSS'))])
process.stdin.close()
print('exit', process.wait(5), 'failures', failures)
sys.exit(bool(failures))
