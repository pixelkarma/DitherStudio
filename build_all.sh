#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
if [[ ${1:-} == --release ]]; then shift; exec python3 scripts/release.py "$@"; fi
host=$(uname -s)
target=all
[[ $host == Linux ]] && target=linux
option=
sign=
doctor=false
for arg in "$@"; do
  case "$arg" in
    --linux|--macos) target=${arg#--} ;;
    --no-appimage) option=$arg ;;
    --signed|--notarize) sign=$arg ;;
    --doctor) doctor=true ;;
    --help) echo "Usage: ./build_all.sh --release [--dry-run | --resume] OR ./build_all.sh [--macos | --linux] [--no-appimage] [--signed | --notarize] [--doctor]"; exit ;;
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
    tools+=(qemu-system-x86_64 ssh scp)
    cache=${VLUA_CACHE:-"$HOME/.local/share/visual-lua-release"}
    for f in vms/x86_64/builder.qcow2 ssh/id_ed25519 ssh/known_hosts; do
      [[ -r "$cache/$f" ]] || { echo "Missing worker file $f. Set VLUA_CACHE or use --macos."; exit 1; }
    done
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
  if [[ $host == Darwin ]]; then bash scripts/linux-vm.sh "$option"; else bash scripts/linux.sh "$option"; fi
fi
echo "Build complete in $PWD/dist"
