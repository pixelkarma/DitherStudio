#!/bin/bash
set -euo pipefail
dir=${DITHER_ARM_CACHE:-"$PWD/build/arm-tools"}
mkdir -p "$dir"
fetch() {
 local path="$dir/$1" repo=$2 id=$3 hash=$4
 if [[ ! -f $path ]]; then
  if [[ $repo == qt ]]; then
    curl -fSL --retry 3 "$base/$id$1" -o "$path.part"
  elif [[ $repo == ubuntu ]]; then
    curl -fSL --retry 3 "https://ports.ubuntu.com/ubuntu-ports/pool/main/$id" -o "$path.part"
  else
    gh api "repos/$repo/releases/assets/$id" -H 'Accept: application/octet-stream' > "$path.part"
  fi
  echo "$hash  $path.part" | shasum -a 256 -c -
  mv "$path.part" "$path"
 fi
 echo "$hash  $path" | shasum -a 256 -c -
}
stage=${1:?Specify a fresh tool staging directory}
base=https://download.qt.io/online/qtsdkrepository/linux_arm64/desktop/qt6_6103/qt6_6103/qt.qt6.6103.linux_gcc_arm64
for spec in \
  "qtbase-Linux-Ubuntu_24_04-GCC-Linux-Ubuntu_24_04-AARCH64.7z 5a340420793c1a1c0d608080c67320ff2c335300d74c5fbc75e9fa6c5234c5ab" \
  "qtsvg-Linux-Ubuntu_24_04-GCC-Linux-Ubuntu_24_04-AARCH64.7z 8dc22c14719b7f44c86e34b1991a660a83b5f526409d61069fbd0e9ba4f99556" \
  "qtwayland-Linux-Ubuntu_24_04-GCC-Linux-Ubuntu_24_04-AARCH64.7z d27127fd00bfec8c231abd6e86b9e38ddd60a7efdb6d726a6c2791964bc87266" \
  "icu-linux-Debian11.6-arm64.7z 57fd809fb24cb7952ebfd2349e5033c37bf6364bc08213c1e70e5bf5aebb880d"
do
  file=${spec% *}
  dest="$stage/sdk"
  [[ $file != icu-* ]] || dest="$dest/lib"
  fetch "$file" qt 6.10.3-0-202603310406 "${spec#* }"
  7z x -y "-o$dest" "$dir/$file" >/dev/null
done
printf '[Paths]\nPrefix=..\n' > "$stage/sdk/bin/qt.conf"
fetch x11-common.deb ubuntu x/xorg/x11-common_7.7+23ubuntu3_all.deb b545fa5196dd7467ba3770d6ce575abcd7941071961ea9f7535a319d9d20fd46
fetch libsm6.deb ubuntu libs/libsm/libsm6_1.2.3-1build3_arm64.deb 4740e3b3c9584aedc8639c47307333f4eff0906a07f3e4b37f825c5202a65926
fetch libice6.deb ubuntu libi/libice/libice6_1.0.10-1build3_arm64.deb 6e619ba1611f8733aac8fa6ac2cec2af9348e679db381f64c01a8856c67af511
cp "$dir/x11-common.deb" "$dir/libsm6.deb" "$dir/libice6.deb" "$stage/"
if [[ ${2:-} == --no-appimage ]]; then exit 0; fi
fetch linuxdeploy linuxdeploy/linuxdeploy 817815609 25703f02796c400e02126d3caa844048f6bc9701e38a723e3f2644346ecec287
fetch linuxdeploy-plugin-qt linuxdeploy/linuxdeploy-plugin-qt 525032070 d5b5a9020065cefda8c7af7c9500f686b23640eac50c88201a81752c6ee2e49c
fetch appimagetool AppImage/appimagetool 715388203 d6a061996de690434996c2a523eafedd0a23780aaf02d69ce364537e71607e94
fetch type2-runtime AppImage/type2-runtime 657373827 9a72a744d221576c9347ec074243acc5c3c7568896b12714e0e82e9f0bf47900
for tool in linuxdeploy linuxdeploy-plugin-qt appimagetool type2-runtime; do
  install -m 755 "$dir/$tool" "$stage/$tool"
done
