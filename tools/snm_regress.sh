#!/bin/sh
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
# Sam & Max regression: every oracle run (build/oracle) against scumm_pc with a cache of HEAP KB
# (default 765, the Jaguar's; 400-450 forces expiries over poisoned memory).
#   sh tools/snm_regress.sh [HEAP]
#   CD=build/snm/cd sh tools/snm_regress.sh     the resources from the simulated GameDrive
#                                               (tools/snm_cd.py; scumm_pc --cd, cd_sim.c)
cd "$(dirname "$0")/.."
H=${1:-765}
G=${SNM_DIR:-$(sed -n 's/^SNM_DIR=//p' local.ini 2>/dev/null | tr -d '\r')}   # the game (local.ini)
[ -n "$G" ] || { echo "snm_regress: set SNM_DIR (local.ini or the environment)"; exit 1; }
X=build/pc/scumm_pc.exe
CDOPT=${CD:+--cd $CD}
O=build/p3; mkdir -p $O
run() { # name oracle args...
  n=$1; o=$2; shift 2
  $X "$G" "$@" --soundcard 3 --debugmode 1 --heap $H $CDOPT --heapstats --sccrc --palcrc --curcrc > $O/$n.txt 2>$O/$n.err
  t=$(python tools/trace_cmp.py $o $O/$n.txt --vars | head -1 | cut -c1-60)
  sc=$(python tools/screen_cmp.py $o $O/$n.txt | cut -c1-24 | tr '\n' ' ')
  echo "$n | $t | $sc| $(grep '^heap:' $O/$n.err) $(grep '^cd:' $O/$n.err) $(grep -m1 -i 'FATAL\|^cd: no\|marker' $O/$n.txt $O/$n.err | head -1)"
}
for n in 03 04 05 06 07 08 09 10 11 12 13 14; do
  r=800; [ $n = 03 ] && r=300
  run s$n build/oracle/svm_s$n.out $r --scummvm-save build/svm/s$n.raw
done
run s07a build/oracle/hv_s07a.out 2200 --scummvm-save build/svm/s07.raw --input build/oracle/s07a.in
[ -f build/oracle/hv_s13a.out ] && run s13a build/oracle/hv_s13a.out 2400 --scummvm-save build/svm/s13.raw --input build/oracle/s13a.in
# s11v (session 8): Snuckey's -> DeSoto (USE) -> map -> Mystery Vortex 36 -> Escher 37 -> shop 40
[ -f build/oracle/hv_s11v.out ] && run s11v build/oracle/hv_s11v.out 2400 --scummvm-save build/svm/s11.raw --input build/oracle/s11v.in
[ -f build/oracle/hv_s10a.out ] && run s10a build/oracle/hv_s10a.out 2400 --scummvm-save build/svm/s10.raw --input build/oracle/s10a.in
for n in 1 2 3; do run office$n build/oracle/snm_office$n.out 3000 --input build/oracle/office$n.in; done
run ad12 build/oracle/snm_ad12.out 9000
# sp_office1 (session 9): the intro and the office with the voice on (voice + subtitles), the
# oracle's -SpeechRounds (its time by the rounds, its length from the VOC header: sound.c)
# (MONSTER.SOU's entries from the Jaguar's table when tools/snm_voices.py has made it)
ST=; [ -f build/snm/voices/soutab.bin ] && ST="--soutab build/snm/voices/soutab.bin"
[ -f build/oracle/sp_office1.out ] && run sp_office1 build/oracle/sp_office1.out 1500 --voicemode 1 --input build/oracle/office1.in $ST
