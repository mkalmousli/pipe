# go.sh <name> <with feed 1|0>
H=$(cd "$(dirname "$0")" && pwd); T=${PIPE_SWAP_DIR:?a prepared folder, see README.md}; cd $T; N=$1; rm -rf d-$N c-$N; F=$T/feed; [ $2 = 0 ] && F=$T/pa
python3 -I $H/server.py $F 18555 & S1=$!; python3 -I $H/server.py $T/www 18556 & S2=$!
Xvfb -displayfd 3 -screen 0 1280x800x24 -nolisten tcp 3>dn >/dev/null 2>&1 & X=$!; sleep 1.2; export DISPLAY=:$(tr -d '\n' <dn)
printf '500 open http://127.0.0.1:18556/clip.mp4\n19000 quit\n' > s.txt
https_proxy=http://127.0.0.1:1 LD_LIBRARY_PATH=$T/lib FAKE_PCM=$T/$N.pcm FAKE_LOG=$T/$N.snd PULSE_SERVER=unix:/nonexistent PIPE_DATA=$T/d-$N PIPE_CACHE=$T/c-$N PIPE_SIZE=1280x800 PIPE_SCALE=1 PIPE_SCRIPT=s.txt PIPE_SHOT=$T/$N-%d.ppm PIPE_SHOT_AT=17000 timeout 40 app/pipe 2> >(while IFS= read -r l; do echo "$(awk '{print $1}' /proc/uptime) $l"; done > $N.log) & P=$!
sleep 3.5; awk '{print "grab from",$1}' /proc/uptime > $N.t; ffmpeg -v error -y -f x11grab -framerate 60 -video_size 1280x800 -t 13 -i $DISPLAY -filter_complex "split[a][b];[a]crop=600:300:130:90[v];[b]crop=80:800:0:0[u]" -map "[v]" -f framemd5 $N.vmd5 -map "[u]" -f framemd5 $N.umd5
wait $P; echo "$N exit $?"; kill $X $S1 $S2; grep -vE 'libEGL|ALSA' $N.log | cut -c1-170; cat $N.t $N.snd
python3 -I - $N <<'P'
import sys
def runs(f):
    h=[l.split(",")[-1].strip() for l in open(f) if l[0]!="#"];r=[];s=0
    for i in range(1,len(h)+1):
        if i==len(h) or h[i]!=h[s]:r.append((i-s,s));s=i
    return h,r
h,r=runs(sys.argv[1]+".vmd5");r2=sorted(r[1:-1],reverse=True)[:5]
print("video: %d grabs, %d pictures, longest standing still (ms, at s):"%(len(h),len(r)),[(round(n*1000/60),round(s/60,2)) for n,s in r2])
h,r=runs(sys.argv[1]+".umd5");print("menu area: distinct pictures",len(set(h)))
P
