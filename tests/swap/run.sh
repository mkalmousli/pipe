#!/bin/bash
# The proof that a swap is invisible and inaudible and that no broken core gets stuck.
#   run.sh DIR [kills]     DIR: made by build.sh. Prints one line per check, numbers in between.
set -u
B=$(cd "$1" && pwd); kills=${2:-60}; K=$(cat "$B/key"); W=$B/run; fails=0
export LIBGL_ALWAYS_SOFTWARE=1 LP_NUM_THREADS=2
rm -rf "$W"; mkdir -p "$W"
ok() { echo "PASS $*"; }; bad() { echo "FAIL $*"; fails=$((fails + 1)); }
check() { local what=$1; shift; if "$@"; then ok "$what"; else bad "$what"; fi; }
h() { # name args...: a session in data folder $W/name
    local n=$1; shift; mkdir -p "$W/$n"
    "$B/harness" --data "$W/$n" --bundled "$B/mods/bundled.so" --key "$K" "$@" >"$W/$n.log" 2>&1; local rc=$?
    grep -E "^(frames|swaps|own|sound|maps)|ERROR|WARNING: Thread|runtime error" "$W/$n.log" | sed 's/^/    /'; return $rc; }
same() { cmp -s <(head -"$3" "$W/$1") <(head -"$3" "$W/$2"); }
crashed() { h "$@"; [ $? -gt 128 ] || grep -q "Sanitizer" "$W/$1.log"; }

echo "-- pictures, sound, state: the same input with and without swaps"
check "reference session" h ref --frames 420 --play 10 --close 330 --hashes "$W/ref.txt" --expect-build 1000
check "two swaps while the first core's player runs" h two --frames 420 --play 10 --close 330 --offer 100:"$B/feed/n0" --offer 200:"$B/feed/n1" --hashes "$W/two.txt" --expect-build 200101
check "all 420 frames pixel-identical but for the mark" same ref.txt two.txt 420
check "the first core is unmapped" grep -q "mappings of the bundled core 0" "$W/two.log"
check "context lost and made again while a player runs" h lost --frames 420 --play 10 --close 330 --lose 150 --hashes "$W/lost.txt" --expect-build 1000
check "... pictures identical" same ref.txt lost.txt 420
for at in 102 110 125; do
check "context lost at $at, in the middle of a swap" h lost$at --frames 420 --play 10 --close 330 --offer 100:"$B/feed/n0" --lose $at --hashes "$W/lost$at.txt" --expect-build 200100
check "... pictures identical" same ref.txt lost$at.txt 420; done

echo "-- limits"
check "a video still playing in the first core does not hold up later updates" h limit --frames 400 --play 10 --offer 40:"$B/feed/n0" --offer 120:"$B/feed/n1" --offer 200:"$B/feed/n2" --expect-build 200102
check "never more than 3 modules" grep -q "max 3," "$W/limit.log"
check "50 swaps in a row" h many --frames 6000 --chain "$B/feed/n:50" --expect-build 200149
check "older build refused" h older --frames 200 --offer 40:"$B/feed/n5" --offer 100:"$B/feed/n0" --expect-build 200105 --expect-rejected 1

echo "-- a core proves itself, folders are cleaned"
check "15 s with build 200100" h proof --frames 900 --offer 30:"$B/feed/n0" --expect-build 200100
check "marked as proven" test -f "$W/proof/cores/proven-200100" -a ! -e "$W/proof/cores/trial-200100"

echo "-- broken cores"
mkdir -p "$W/base/cores"; cp -rL "$B/feed/n0" "$W/base/cores/200100"; touch "$W/base/cores/proven-200100"
fresh() { rm -rf "${W:?}/$1"; cp -r "$W/base" "$W/$1"; }
for f in 1 3 4 7; do fresh fault$f; n="fault $f"
check "$n: rejected, the old core goes on" h fault$f --frames 200 --offer 30:"$B/feed/300$f" --expect-build 200100 --expect-rejected 1
done

echo "-- kill -9 at random moments: whatever is left on disk, the next start works"
# One session starts a build it has not tried before and swaps to it; it is killed somewhere on the way.
RANDOM=7; stuck=0
for i in $(seq "$kills"); do
    [ $((i % 5)) = 1 ] && fresh kill
    "$B/harness" --data "$W/kill" --bundled "$B/mods/bundled.so" --key "$K" --frames 900 --offer 5:"$B/feed/n$((i % 50))" >"$W/kill.log" 2>&1 & p=$!
    sleep "0.$(printf %03d $((RANDOM % 600)))"; kill -9 $p 2>/dev/null; wait $p 2>/dev/null
    "$B/harness" --data "$W/kill" --bundled "$B/mods/bundled.so" --key "$K" --frames 5 >"$W/after.log" 2>&1 || { stuck=$((stuck + 1)); cp "$W/after.log" "$W/stuck$i.log"; }
done
check "$kills kills, $stuck starts failed" test $stuck = 0

echo "$fails failed"
exit $((fails > 0))
