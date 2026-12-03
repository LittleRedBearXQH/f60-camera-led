#!/bin/sh
set -eu
cd /work
mkdir -p downloads logs src stock
fetch_tree() {
 name=$1 url=$2 commit=$3
 if [ ! -e "src/$name/.git" ]; then
  git init "src/$name"
  git -C "src/$name" remote add origin "$url"
 fi
 git -C "src/$name" -c http.version=HTTP/1.1 fetch --depth=1 origin "$commit"
 git -C "src/$name" checkout --detach FETCH_HEAD
 git -C "src/$name" rev-parse HEAD > "logs/$name.commit"
}
fetch_tree board https://github.com/charli2014/e5-linux.git 7ce1306537770bebc45995e928131ad8c6f59971 >logs/fetch-board.log 2>&1 &
board_pid=$!
fetch_tree linux https://github.com/sprd-linux-devs/linux.git 020b970e351eee3887e6caaf2d653926e7086e44 >logs/fetch-linux.log 2>&1 &
linux_pid=$!
fetch_tree bsp https://github.com/copslock/sprd_bsp_modules.git becb9f7d796c806c2923cd0de732217d4c1188e7 >logs/fetch-bsp.log 2>&1 &
bsp_pid=$!
echo '5a76c26d43b94c929a22a5d6a4b5622278f30bf1bab9e57027148836a22d6a8a  input/camera-led-stock-reference.tar.gz' | sha256sum -c -
tar -xzf input/camera-led-stock-reference.tar.gz -C stock
mkdir -p output/disassembly
find stock -name '*.ko' -print | sort > output/stock-modules.txt
flash=$(find stock -name flash_ic_ump9620.ko -print -quit)
for kind in '-dr' '-s' '-t' '-x'; do
 aarch64-linux-gnu-objdump "$kind" "$flash" > "output/disassembly/flash_ic_ump9620.$kind.txt"
done
readelf -aW "$flash" > output/disassembly/flash_ic_ump9620.readelf.txt
wait "$board_pid"
wait "$bsp_pid"
wait "$linux_pid"
touch logs/acquire.done
