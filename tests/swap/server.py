import http.server,sys,os,re,threading
class H(http.server.BaseHTTPRequestHandler):
    protocol_version="HTTP/1.1"
    def log_message(s,*a):pass
    def do_HEAD(s):s.do_GET()
    def do_GET(s):
        p=os.path.join(sys.argv[1],os.path.basename(s.path))
        if not os.path.exists(p):s.send_response(404);s.send_header("Content-Length","0");s.end_headers();return
        n=os.path.getsize(p);m=re.match(r"bytes=(\d+)-(\d*)",s.headers.get("Range",""));a,b=0,n-1
        if m:a=int(m[1]);b=min(n-1,int(m[2]) if m[2] else n-1)
        if a>=n:s.send_response(416);s.send_header("Content-Range",f"bytes */{n}");s.send_header("Content-Length","0");s.end_headers();return
        s.send_response(206 if m else 200);s.send_header("Content-Type","video/mp4" if p.endswith("mp4") else "application/octet-stream");s.send_header("Content-Length",str(b-a+1));s.send_header("Accept-Ranges","bytes")
        if m:s.send_header("Content-Range",f"bytes {a}-{b}/{n}")
        s.end_headers()
        if s.command=="GET":
            
                try:
                    f=open(p,"rb");f.seek(a);s.wfile.write(f.read(b-a+1))
                except OSError:pass
http.server.ThreadingHTTPServer(("127.0.0.1",int(sys.argv[2])),H).serve_forever()
