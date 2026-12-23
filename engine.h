#pragma once
#include <QImage>
#include <QPainter>
#include <QVariantMap>
using Map = QVariantMap;
inline bool validSurface(QSize size) {
  return !size.isEmpty() && size.width() <= 32000 && size.height() <= 32000 &&
         qint64(size.width()) * size.height() <= 64000000;
}
struct ToneAlpha {
  enum Target : quint8 { Off, White, Black };
  Target target = Off;
  quint8 threshold = 0;
  bool hard = false;
  bool operator==(const ToneAlpha &) const = default;
  void apply(QImage &pixels) const;
};
enum class Filter { Invert, Blur, GaussianBlur, Sharpen };
struct Layer {
  ToneAlpha tone;
  QString name;
  QImage image, paint;
  QTransform position, paintPosition;
  int opacity = 100;
  bool visible = true;
  QRect bounds(const QTransform &view) const;
  void draw(QPainter &, const QTransform &view, bool corrections) const;
  bool preparePaint(const QTransform &view, QSize size);
  bool filter(Filter effect, const QTransform &view, const QPainterPath &region,
              int radius = 3);
  void eraseRegion(const QTransform &view, const QPainterPath &region);
  bool transformContent(const QTransform &view, const QTransform &move, const QPainterPath &region);
};
struct Doc {
  QList<Layer> layers;
  int selected = 0;
  Layer baseLayer() const;
  void ensureLayers();
  QImage composite(QSize target, const QTransform &view, bool edits) const;
  QImage src;
  QRect crop;
  // Map source pixels into the crop plane before flips, quarter turns and resize.
  QTransform cropTransform;
  QSize size;
  int turn = 0;
  bool flipX = false, flipY = false;
  Map p;
  QTransform transform() const;
  QString key() const;
};
struct Frame {
  QImage original, input, gray, adjusted, bits, result;
  std::array<int, 256> hist{};
};
extern const QStringList methods;
QImage dither(QImage, const Map &);
Frame render(const Doc &, const Doc &previous = {}, Frame cache = {});
QImage colorize(QImage, const Map &);
