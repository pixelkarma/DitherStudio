#!/bin/bash
set -euo pipefail
build=build/native-mac
cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$build" --parallel
ctest --test-dir "$build" --output-on-failure
stage=$(mktemp -d build/mac-stage.XXXXXX)
trap 'rm -rf "$stage"' EXIT
cmake --install "$build" --prefix "$stage"
macdeployqt "$stage/DitherStudio.app" -always-overwrite -codesign=-
bash finish-macos.sh "$stage"
"$stage/DitherStudio.app/Contents/MacOS/DitherStudio" -platform offscreen --test
mkdir -p dist
ditto -c -k --norsrc --noextattr --noacl --keepParent "$stage/DitherStudio.app" "$stage/local.zip"
ditto -x -k "$stage/local.zip" "$stage/check"
codesign --verify --deep --strict "$stage/check/DitherStudio.app"
"$stage/check/DitherStudio.app/Contents/MacOS/DitherStudio" -platform offscreen --test
mv "$stage/local.zip" "dist/DitherStudio-macos-$(uname -m)-local.zip"
if [[ -n "${1:-}" ]]; then
  args=()
  if [[ $1 == --notarize ]]; then args+=(--notarize); fi
  python3 release-macos.py --app "$stage/DitherStudio.app" --output dist ${args[@]+"${args[@]}"}
fi
if [[ -e dist/DitherStudio.app ]]; then mv dist/DitherStudio.app "$stage/old.app"; fi
mv "$stage/DitherStudio.app" dist/
