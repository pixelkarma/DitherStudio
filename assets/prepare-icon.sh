#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/DitherStudio.iconset
magick "$1" -resize 1024x1024 -strip -depth 8 PNG24:assets/DitherStudio.png
magick assets/DitherStudio.png -resize 512x512 -strip PNG24:assets/com.pixelkarma.ditherstudio.png
for size in 16 32 128 256 512; do
  for scale in 1 2; do
    suffix=""
    if [ "$scale" = 2 ]; then suffix="@2x"; fi
    magick assets/DitherStudio.png -resize "$((size*scale))x$((size*scale))" -depth 8 "PNG32:build/DitherStudio.iconset/icon_${size}x${size}${suffix}.png"
  done
done
ruby <<'RUBY'
chunk = ->(type,data){[type,data.bytesize+8].pack('a4N')+data}
entries = {icp4:"16",icp5:"32",ic11:"16@2x",ic12:"32@2x",ic07:"128",ic13:"128@2x",ic08:"256",ic14:"256@2x",ic09:"512",ic10:"512@2x"}
icons=entries.map do |id,name|
 size=name.to_i
 chunk.call(id.to_s,File.binread("build/DitherStudio.iconset/icon_#{size}x#{name}.png"))
end
File.binwrite("assets/DitherStudio.icns",chunk.call("icns",icons.join))
RUBY
