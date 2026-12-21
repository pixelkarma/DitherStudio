#pragma once
#include "header.h"
#include <QBuffer>
#include <QDataStream>
#include <QFile>
#include <QImage>
namespace Preview {
inline QImage read(QIODevice &in) {
  auto header = in.read(8);
  if (header.size() != 8)
    return {};
  unsigned n = length(header.constData());
  if (!n)
    return {};
  auto bytes = in.read(n);
  if (bytes.size() != n || !valid(bytes.constData()))
    return {};
  return QImage::fromData(bytes, "PNG");
}
inline QImage thumbnail(QImage image, int size = limit) {
  if (image.width() <= size && image.height() <= size)
    return image;
  return image.convertToFormat(QImage::Format_ARGB32_Premultiplied)
      .scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}
inline bool write(QIODevice &out, const QImage &result) {
  QBuffer png;
  if (!png.open(QIODevice::WriteOnly) || !thumbnail(result).save(&png, "PNG") ||
      png.size() > maxBytes)
    return false;
  QDataStream stream(&out);
  stream << quint32(0x44535432) << quint32(png.size());
  return stream.status() == QDataStream::Ok &&
         out.write(png.data()) == png.size();
}
} // namespace Preview
