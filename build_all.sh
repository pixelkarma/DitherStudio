#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
export DITHER_ARM_CACHE="${DITHER_ARM_CACHE:-$PWD/build/arm-tools}"
if [[ ${1:-} == --release ]]; then shift; exec python3 scripts/release.py "$@"; fi
host=$(uname -s)
arches=(x86_64 aarch64)
target=all
[[ $host == Linux ]] && target=linux
option=
sign=
doctor=false
for arg in "$@"; do
  case "$arg" in
    --linux-arm64) target=linux; arches=(aarch64) ;;
    --linux-x86_64) target=linux; arches=(x86_64) ;;
    --linux|--macos) target=${arg#--} ;;
    --no-appimage) option=$arg ;;
    --signed|--notarize) sign=$arg ;;
    --doctor) doctor=true ;;
    --help) echo "Usage: ./build_all.sh --release [--dry-run | --resume] OR ./build_all.sh [--macos | --linux | --linux-arm64 | --linux-x86_64] [--no-appimage] [--signed | --notarize] [--doctor]"; exit ;;
    *) echo "Unknown option $arg" >&2; exit 2 ;;
  esac
done
python3 scripts/check.py
tools=(cmake ninja pkg-config tar)
if [[ $target != linux ]]; then
  [[ $host == Darwin ]] || { echo 'macOS builds require a Mac.' >&2; exit 1; }
  tools+=(macdeployqt qmake6 codesign ditto)
  pkg-config --exists libwebp
elif [[ -n "$sign" ]]; then echo 'Signing applies only to macOS.' >&2; exit 2; fi
if [[ $target != macos ]]; then
  if [[ $host == Darwin ]]; then
    tools+=(ssh scp)
    disks=()
    for arch in "${arches[@]}"; do
      tools+=("qemu-system-$arch")
      disks+=("vms/$arch/builder.qcow2")
      if [[ $arch == aarch64 ]]; then
        tools+=(7z curl shasum)
        if [[ -z "$option" ]]; then tools+=(gh); fi
      fi
    done
    cache=${VLUA_CACHE:-"$HOME/.local/share/visual-lua-release"}
    for f in "${disks[@]}" ssh/id_ed25519 ssh/known_hosts; do
      [[ -r "$cache/$f" ]] || { echo "Missing worker file $f. Set VLUA_CACHE or use --macos."; exit 1; }
    done
  elif [[ ${#arches[@]} == 1 && ${arches[0]} != "$(uname -m)" ]]; then
    echo "Linux hosts build only their native architecture." >&2; exit 2
  elif [[ -z "$option" ]]; then
    tools+=(linuxdeploy linuxdeploy-plugin-qt appimagetool)
    test -r "${APPIMAGE_RUNTIME:?Set APPIMAGE_RUNTIME or use --no-appimage}"
  fi
fi
for tool in "${tools[@]}"; do command -v "$tool" >/dev/null || { echo "Missing $tool"; exit 1; }; done
echo "Build prerequisites present for $target."
if $doctor; then exit 0; fi
mkdir -p build dist
if [[ $target != linux ]]; then bash scripts/macos.sh "$sign"; fi
if [[ $target != macos ]]; then
  if [[ $host == Darwin ]]; then
    for arch in "${arches[@]}"; do bash scripts/linux-vm.sh "$option" "$arch"; done
  else bash scripts/linux.sh "$option"; fi
fi
echo "Build complete in $PWD/dist"
