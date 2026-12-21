#!/bin/sh
# zipup.sh - package WIP: <project>_<timestamp>.zip containing folder <project>; excludes out/ and rom/raw. Run from project root.
P=$(basename "$(pwd)" | sed 's/-main$//'); TS=$(date +%Y%m%d_%H%M%S); T=/tmp/zipup.$$; mkdir -p $T/$P
tar --exclude=./rom/raw --exclude=./out --exclude=./dist --exclude=./tools/host/romtest --exclude=__pycache__ -cf - . | (cd $T/$P && tar xf -)
mkdir -p ${OUT:-/mnt/user-data/outputs}; (cd $T && zip -qr ${OUT:-/mnt/user-data/outputs}/${P}_${TS}.zip $P); rm -rf $T; ls -la ${OUT:-/mnt/user-data/outputs}/${P}_${TS}.zip
