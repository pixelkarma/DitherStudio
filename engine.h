#pragma once
#include <QImage>
#include <QPainter>
#include <QVariantMap>
using Map = QVariantMap;
struct Doc {
  QImage src, mask[2], tools[2];
  QRect crop;
  QSize size;
  int turn = 0;
  bool flipX = false, flipY = false;
  Map p;
  bool enabled[2] = {true, true};
  QString signature;
  QTransform transform() const;
  QString key() const;
};
inline const QColor editColors[] = {
    QColor("#ff0fa5"), QColor("#00ebff"), QColor("#00bfff"),
    QColor("#ff5252"), QColor("#ffbf00"), QColor("#be77ff"),
    QColor("#28dd78"), QColor("#ff873e"), QColor("#f5ec54")};
struct Frame {
  QImage original, input, gray, adjusted, bits, result, overlay, spots;
  std::array<int, 256> hist{};
  bool marked[2] = {}, legacy[2] = {};
};
extern const QStringList methods;
QImage dither(QImage, const Map &);
Frame render(const Doc &, const Doc &previous = {}, Frame cache = {});
QImage colorize(QImage, const Map &);
