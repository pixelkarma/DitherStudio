#!/bin/bash
set -eu
root=$(pwd)
cd "${1:-build/release}"
app=DitherStudio.app
fw=$app/Contents/Frameworks
mkdir -p "$app/Contents/Resources"
printf "[Paths]\nPlugins = PlugIns\n" > "$app/Contents/Resources/qt.conf"
# The Homebrew deployment tool includes an unused SVG plugin without QtSvg.
rm -f "$app/Contents/PlugIns/iconengines/libqsvgicon.dylib"
for pair in 'brotlidec.1 brotlicommon.1' 'webp.7 sharpyuv.0'; do
  read -r parent dep <<< "$pair"
  if test -f "$fw/lib$dep.dylib"; then
    install_name_tool -id "@loader_path/lib$dep.dylib" "$fw/lib$dep.dylib"
    install_name_tool -change "@rpath/lib$dep.dylib" "@loader_path/lib$dep.dylib" "$fw/lib$parent.dylib"
  fi
done
plugin=$app/Contents/PlugIns/platforms/libqoffscreen.dylib
cp "$(qmake6 -query QT_INSTALL_PLUGINS)/platforms/libqoffscreen.dylib" "$plugin"
for qt in QtCore QtGui; do
  path="$qt.framework/Versions/A/$qt"
  install_name_tool -change "@rpath/$path" "@executable_path/../Frameworks/$path" "$plugin"
done
for dir in platforms imageformats styles; do
  ln -sfn "../PlugIns/$dir" "$app/Contents/MacOS/$dir"
done
find "$app/Contents" -name '*.dylib' -exec codesign --force --sign - {} \;
codesign --force --deep --sign - "$app"
for ext in "$app"/Contents/PlugIns/*.appex; do
  codesign --force --sign - --entitlements "$root/previews/sandbox.entitlements" "$ext"
done
codesign --force --sign - "$app"
codesign --verify --deep --strict "$app"
