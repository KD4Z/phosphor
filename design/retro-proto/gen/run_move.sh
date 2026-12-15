#!/bin/zsh
# the move reminder's pictures (25 min sitting, 5 min walking): home office and park path, one pair per machine
cd "$(dirname $0)"
run() { codex exec --skip-git-repo-check -s workspace-write -i "$(cat $1.guide)" < $1.txt > $1.log 2>&1 }
for m in c64 amiga atari; do for k in sit walk; do run move${k}_$m & done; done; wait
echo ALL DONE; ls -la move*.png
