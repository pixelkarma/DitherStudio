#!/bin/bash
set -euo pipefail
work=build/native-linux
mkdir -p dist
cache="$HOME/vlua/cache"
if [[ ${DITHER_VM_QT:-} == aarch64 ]]; then
  export CMAKE_PREFIX_PATH="$HOME/dstools/sdk"
  export QMAKE="$CMAKE_PREFIX_PATH/bin/qmake"
  export APPIMAGE_RUNTIME="$HOME/dstools/type2-runtime"
  export PATH="$HOME/dstools:$CMAKE_PREFIX_PATH/bin:$PATH"
elif [[ -n "${DITHER_VM_QT:-}" ]]; then
  qt=$(find "$cache/sdk" -path '*/qt-linux-*/*/gcc_64/bin/qmake' | sort -V | tail -1)
  export QMAKE="$qt" CMAKE_PREFIX_PATH="${qt%/bin/qmake}"
  export PATH="$cache/tools/appimage:$CMAKE_PREFIX_PATH/bin:$PATH"
  export APPIMAGE_RUNTIME=$(find "$cache/downloads" -name runtime-x86_64 | head -1)
fi
cmake -S . -B "$work" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$work" --parallel 3
ctest --test-dir "$work" --output-on-failure
arch=$(uname -m)
out="DitherStudio-linux-$arch"
stage=$(mktemp -d build/linux-stage.XXXXXX)
trap 'rm -rf "$stage"' EXIT
app="$stage/DitherStudio.AppDir"
cmake --install "$work" --prefix "$app/usr"
notice="$app/usr/share/DitherStudio/notices"
version=$("${QMAKE:-qmake6}" -query QT_VERSION)
rm -f "$notice/Qt/qtbase-6.12.1.spdx"
printf 'DitherStudio Linux uses Qt %s and WebP %s. See Qt/NOTICE.txt and webp/COPYING.\n' "$version" "$(pkg-config --modversion libwebp)" > "$notice/NOTICES.txt"
cat > "$notice/Qt/NOTICE.txt" <<NOTICE
DitherStudio for Linux dynamically links Qt $version by The Qt Company Ltd.
and contributors under GNU LGPL version 3. See the adjacent license files.
Qt source https://download.qt.io/archive/qt/${version%.*}/$version/submodules/
The AppImage bundles Qt. Extract with --appimage-extract to replace libraries.
NOTICE
tar -C "$app" -czf "$stage/$out.tar.gz" usr
cp "$app/usr/bin/DitherStudio" "dist/$out"
mv "$stage/$out.tar.gz" dist/
if [[ "${1:-}" == --no-appimage ]]; then exit 0; fi
export QMAKE="${QMAKE:-qmake6}" APPIMAGE_EXTRACT_AND_RUN=1
export LD_LIBRARY_PATH="$("$QMAKE" -query QT_INSTALL_LIBS)${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export EXTRA_PLATFORM_PLUGINS=libqoffscreen.so
for name in libqwayland.so libqwayland-egl.so libqwayland-generic.so; do
 if [[ -f "$("$QMAKE" -query QT_INSTALL_PLUGINS)/platforms/$name" ]]; then EXTRA_PLATFORM_PLUGINS+=";$name"; fi
done
# Limit plugin discovery to the image formats used here. Other Qt SDK
# plugins can depend on database clients and legacy versions of libtiff.
export DS_QMAKE=$(command -v "$QMAKE")
export DS_PLUGINS="$PWD/$stage/plugins"
mkdir -p "$DS_PLUGINS"
cp -R "$("$DS_QMAKE" -query QT_INSTALL_PLUGINS)/." "$DS_PLUGINS/"
rm -rf "$DS_PLUGINS/sqldrivers"
find "$DS_PLUGINS/imageformats" -name '*.so' ! -name 'libqjpeg.so' ! -name 'libqgif.so' ! -name 'libqico.so' ! -name 'libqwebp.so' -delete
export QMAKE="$PWD/$stage/qmake"
cat > "$QMAKE" <<'PROXY'
#!/bin/bash
set -eo pipefail
if [[ "$*" == "-query QT_INSTALL_PLUGINS" ]]; then echo "$DS_PLUGINS"; exit; fi
"$DS_QMAKE" "$@" | sed "s|^QT_INSTALL_PLUGINS:.*|QT_INSTALL_PLUGINS:$DS_PLUGINS|"
PROXY
chmod +x "$QMAKE"
id=com.pixelkarma.ditherstudio
linuxdeploy --appdir "$app" --desktop-file "assets/$id.desktop" \
 --icon-file "assets/$id.png" \
 --executable "$app/usr/bin/DitherStudio" --executable "$app/usr/bin/dstudio-thumbnailer" --plugin qt
unset LD_LIBRARY_PATH
ARCH="$arch" appimagetool --runtime-file "${APPIMAGE_RUNTIME:?Set APPIMAGE_RUNTIME to the matching type2 runtime}" "$app" "$stage/$out.AppImage"
chmod +x "$stage/$out.AppImage"
"$stage/$out.AppImage" --appimage-extract-and-run -platform offscreen --test
mv "$stage/$out.AppImage" dist/
