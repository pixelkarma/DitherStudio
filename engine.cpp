#include "engine.h"
#include <QJsonDocument>
#include <QPainterPath>
#include <QVector4D>
#include <vector>
#include <QDataStream>
#include <QIODevice>
#include <algorithm>
#include <cmath>
#include <map>
#include <random>
using namespace std;
// Layer coordinates are independent of the document crop and output resolution.
// Position maps each original bitmap into the uncropped document.
Layer Doc::baseLayer() const {
  Layer layer;
  layer.name = "Background";
  layer.image = src;
  return layer;
}
void Doc::ensureLayers() {
  if (!layers.isEmpty())
    return;
  layers.append(baseLayer());
}
QRect Layer::bounds(const QTransform &view) const {
  QRectF result;
  auto include = [&](const QImage &pixels, const QTransform &placement) {
    if (pixels.isNull())
      return;
    QRect bounds = pixels.rect();
    if (pixels.hasAlphaChannel()) {
      int l = pixels.width(), t = pixels.height(), r = -1, b = -1;
      for (int y = 0; y < pixels.height(); ++y) {
        auto row = reinterpret_cast<const QRgb *>(pixels.constScanLine(y));
        for (int x = 0; x < pixels.width(); ++x)
          if (qAlpha(row[x])) {
            l = min(l, x);
            r = max(r, x);
            t = min(t, y);
            b = y;
          }
      }
      if (r < l)
        return;
      bounds = QRect(QPoint(l, t), QPoint(r, b));
    }
    result |= (placement * view).mapRect(QRectF(bounds));
  };
  include(image, position);
  include(paint, paintPosition);
  return result.toAlignedRect();
}

static void drawPlane(QPainter &q, const QImage &image, QTransform matrix,
                      bool smooth = true) {
  if (image.isNull())
    return;
  q.save();
  q.setRenderHint(QPainter::SmoothPixmapTransform, smooth);
  q.setTransform(matrix, true);
  q.drawImage(QPointF(), image);
  q.restore();
}

// Operate on an isolated premultiplied composite, preserving existing alpha.
void ToneAlpha::apply(QImage &pixels) const {
  if (target == Off || pixels.isNull())
    return;
  Q_ASSERT(pixels.format() == QImage::Format_ARGB32_Premultiplied);
  for (int y = 0; y < pixels.height(); ++y) {
    auto row = reinterpret_cast<QRgb *>(pixels.scanLine(y));
    for (int x = 0; x < pixels.width(); ++x) {
      const auto pixel = row[x];
      int alpha = qAlpha(pixel);
      if (!alpha)
        continue;
      int gray = qGray(qUnpremultiply(pixel));
      int distance = target == White ? 255 - gray : gray;
      if (distance <= threshold) {
        row[x] = 0;
      } else if (!hard) {
        int range = 255 - threshold;
        int a = (alpha * (distance - threshold) + range / 2) / range;
        int v = target == White ? 0 : a;
        row[x] = qRgba(v, v, v, a);
      }
    }
  }
}

void Layer::draw(QPainter &q, const QTransform &view, bool corrections) const {
  drawPlane(q, image, position * view);
  if (corrections) {
    const auto t = paintPosition * view;
    bool integerScale = t.type() <= QTransform::TxScale &&
                        t.m11() == round(t.m11()) && t.m22() == round(t.m22());
    drawPlane(q, paint, t, !integerScale);
  }
}

// Rebase paint only when a subsequent stroke needs canvas outside its bitmap.
bool Layer::preparePaint(const QTransform &view, QSize size) {
  if (paint.isNull()) {
    paintPosition = view.inverted();
    paint = QImage(size, QImage::Format_ARGB32_Premultiplied);
    paint.fill(0);
    return !paint.isNull();
  }
  const auto matrix = paintPosition * view;
  QRectF canvas(QPointF(), size);
  if (QRectF(paint.rect()).adjusted(-1e-6, -1e-6, 1e-6, 1e-6)
          .contains(matrix.inverted().mapRect(canvas)))
    return true;
  auto area = (matrix.mapRect(QRectF(paint.rect())) | canvas).toAlignedRect();
  if (!validSurface(area.size()))
    return false;
  QImage out(area.size(), paint.format());
  if (out.isNull())
    return false;
  out.fill(0);
  QPainter q(&out);
  q.translate(-area.topLeft());
  drawPlane(q, paint, matrix);
  q.end();
  paint = out;
  paintPosition = QTransform::fromTranslate(area.x(), area.y()) * view.inverted();
  return !paint.isNull();
}

// Separable Gaussian. Cache only the horizontal rows needed by the vertical
// pass, retaining fractional premultiplied channels until the final write.
static void gaussianBlur(const QImage &source, QRect area, int radius, QImage &patch) {
  const int taps = 2 * radius + 1, width = area.width();
  const double sigma = radius / 2.;
  vector<float> weights(taps);
  double total = 0;
  for (int i = -radius; i <= radius; ++i) {
    weights[i + radius] = exp(-.5 * i * i / (sigma * sigma));
    total += weights[i + radius];
  }
  for (auto &w : weights)
    w /= total;

  vector<QVector4D> padded(width + 2 * radius), rows(width * taps), sum(width);
  int next = max(0, area.top() - radius);
  for (int y = area.top(); y <= area.bottom(); ++y) {
    for (; next <= min(y + radius, source.height() - 1); ++next) {
      auto src = reinterpret_cast<const QRgb *>(source.constScanLine(next));
      for (int x = 0; x < width + 2 * radius; ++x) {
        auto v = src[clamp(area.left() + x - radius, 0, source.width() - 1)];
        padded[x] = QVector4D(qRed(v), qGreen(v), qBlue(v), qAlpha(v));
      }
      auto row = rows.data() + (next % taps) * width;
      fill_n(row, width, QVector4D());
      for (int k = 0; k < taps; ++k)
        for (int x = 0; x < width; ++x)
          row[x] += padded[x + k] * weights[k];
    }
    fill(sum.begin(), sum.end(), QVector4D());
    for (int k = 0; k < taps; ++k) {
      int j = clamp(y + k - radius, 0, source.height() - 1);
      auto row = rows.data() + (j % taps) * width;
      for (int x = 0; x < width; ++x)
        sum[x] += row[x] * weights[k];
    }
    auto out = reinterpret_cast<QRgb *>(patch.scanLine(y - area.top()));
    for (int x = 0; x < width; ++x) {
      const auto &v = sum[x];
      out[x] = qRgba(qRound(v.x()), qRound(v.y()), qRound(v.z()), qRound(v.w()));
    }
  }
}

bool Layer::filter(Filter effect, const QTransform &view, const QPainterPath &region,
                   int radius) {
  // Read neighbours from the unmodified plane. The marquee limits writes only.
  auto apply = [&](QImage &pixels, const QTransform &position) {
    if (pixels.isNull())
      return false;
    auto path = (position * view).inverted().map(region);
    auto area = pixels.rect();
    if (!region.isEmpty())
      area &= path.boundingRect().toAlignedRect();
    if (area.isEmpty())
      return false;
    if (pixels.format() != QImage::Format_RGB32 &&
        pixels.format() != QImage::Format_ARGB32_Premultiplied) {
      pixels = pixels.convertToFormat(QImage::Format_ARGB32_Premultiplied);
      if (pixels.isNull())
        return false;
    }
    QImage patch(area.size(), QImage::Format_ARGB32_Premultiplied);
    if (patch.isNull())
      return false;
    if (effect == Filter::GaussianBlur) {
      gaussianBlur(pixels, area, clamp(radius, 1, 50), patch);
    } else {
      for (int y = area.top(); y <= area.bottom(); ++y) {
        auto line = [&](int row) {
          return reinterpret_cast<const QRgb *>(pixels.constScanLine(clamp(row, 0, pixels.height() - 1)));
        };
        auto above = line(y - 1), current = line(y), below = line(y + 1);
        auto out = reinterpret_cast<QRgb *>(patch.scanLine(y - area.top()));
        for (int x = area.left(); x <= area.right(); ++x) {
          auto v = current[x];
          int a = qAlpha(v);
          if (effect == Filter::Invert) {
            *out++ = qRgba(a - qRed(v), a - qGreen(v), a - qBlue(v), a);
            continue;
          }
          // 3x3 Gaussian in premultiplied color, with edge replication.
          int l = max(0, x - 1), r = min(pixels.width() - 1, x + 1);
          auto channel = [&](int shift) {
            auto sample = [shift](QRgb p) { return int((p >> shift) & 255); };
            auto sum = [&](const QRgb *row) {
              return sample(row[l]) + 2 * sample(row[x]) + sample(row[r]);
            };
            int blur = (sum(above) + 2 * sum(current) + sum(below) + 8) / 16;
            return effect == Filter::Blur ? blur : 2 * sample(v) - blur;
          };
          a = clamp(channel(24), 0, 255);
          *out++ = qRgba(clamp(channel(16), 0, a), clamp(channel(8), 0, a),
                         clamp(channel(0), 0, a), a);
        }
      }
    }
    QPainter painter(&pixels);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    if (!region.isEmpty())
      painter.setClipPath(path);
    painter.drawImage(area.topLeft(), patch);
    return true;
  };
  bool edited = apply(image, position);
  return apply(paint, paintPosition) || edited;
}

void Layer::eraseRegion(const QTransform &view, const QPainterPath &region) {
  // Clear each bitmap in its native coordinates.
  auto clear = [&](QImage &pixels, const QTransform &placement) {
    if (pixels.isNull())
      return;
    if (!pixels.hasAlphaChannel())
      pixels = pixels.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QPainter p(&pixels);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillPath((placement * view).inverted().map(region),
               Qt::transparent);
  };
  clear(image, position);
  clear(paint, paintPosition);
}

bool Layer::transformContent(const QTransform &view, const QTransform &move,
                             const QPainterPath &region) {
  if (region.isEmpty()) {
    auto delta = view * move * view.inverted();
    position *= delta;
    paintPosition *= delta;
    return true;
  }
  // A cut and move is a pixel edit. Retain off-canvas content in the union.
  const QImage originalImage = image;
  const auto originalPosition = position;
  auto cut = [&](QImage &pixels, QTransform &placement) {
    if (pixels.isNull())
      return true;
    auto matrix = placement * view;
    auto inverse = matrix.inverted();
    auto selected = inverse.map(region);
    QPainterPath original;
    original.addRect(QRectF(pixels.rect()));
    selected = selected.intersected(original);
    if (selected.isEmpty())
      return true;
    auto localMove = matrix * move * inverse;
    auto extent = original.boundingRect() | localMove.map(selected).boundingRect();
    if (extent.width() > 32000 || extent.height() > 32000)
      return false;
    auto area = extent.toAlignedRect();
    if (!validSurface(area.size()))
      return false;
    QImage out(area.size(), QImage::Format_ARGB32_Premultiplied);
    if (out.isNull())
      return false;
    out.fill(0);
    QPainter q(&out);
    q.translate(-area.topLeft());
    q.setClipPath(original.subtracted(selected));
    q.drawImage(QPointF(), pixels);
    q.setClipping(false);
    if (&pixels == &paint && !originalImage.isNull()) {
      // A moving photo fragment covers stationary brush strokes at its destination.
      q.save();
      q.setCompositionMode(QPainter::CompositionMode_DestinationOut);
      q.setTransform(move * inverse, true);
      q.setClipPath(region);
      drawPlane(q, originalImage, originalPosition * view);
      q.restore();
    }
    q.setTransform(localMove, true);
    q.setClipPath(selected);
    q.setRenderHint(QPainter::SmoothPixmapTransform, true);
    q.drawImage(QPointF(), pixels);
    q.end();
    pixels = out;
    placement = QTransform::fromTranslate(area.x(), area.y()) * placement;
    return true;
  };
  return cut(image, position) && cut(paint, paintPosition);
}

QImage Doc::composite(QSize target, const QTransform &view, bool edits) const {
  QImage out(target, QImage::Format_RGB32);
  out.fill(Qt::white);
  QPainter q(&out);
  for (auto &layer : layers) {
    if (!layer.visible || !layer.opacity)
      continue;
    q.setOpacity(layer.opacity / 100.);
    if (layer.tone.target != ToneAlpha::Off ||
        (layer.opacity < 100 && edits && !layer.image.isNull() && !layer.paint.isNull())) {
      // Apply opacity once to the isolated layer, including its painted pixels.
      QImage isolated(target, QImage::Format_ARGB32_Premultiplied);
      isolated.fill(0);
      QPainter group(&isolated);
      layer.draw(group, view, edits);
      group.end();
      layer.tone.apply(isolated);
      q.drawImage(0, 0, isolated);
    } else {
      layer.draw(q, view, edits);
    }
  }
  return out;
}

QTransform Doc::transform() const {
  QTransform r;
  r.rotate(turn * 90);
  r.scale(flipX ? -1 : 1, flipY ? -1 : 1);
  auto b = r.mapRect(QRectF(crop));
  return cropTransform * r * QTransform::fromTranslate(-b.x(), -b.y()) *
         QTransform::fromScale(size.width() / b.width(),
                               size.height() / b.height());
}
QString Doc::key() const {
  auto m = p;
  if (m["PixelationPercent"].toInt() == 0)
    m.remove("PixelationPercent");
  m.remove("Ink");
  m.remove("Paper");
  QString placement;
  if (!cropTransform.isIdentity()) {
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    stream << cropTransform;
    placement = "/" + QString::fromLatin1(bytes.toHex());
  }
  return QString::fromUtf8(
             QJsonDocument::fromVariant(m).toJson(QJsonDocument::Compact)) +
         QString::number(size.width()) + "x" + QString::number(size.height()) +
         QString::number(turn) + QString::number(flipX) +
         QString::number(flipY) + QString::number(crop.x()) + "," +
         QString::number(crop.y()) + "," + QString::number(crop.width()) + "," +
         QString::number(crop.height()) + placement;
}
const QStringList methods = {"Clustered dot",    "Floyd–Steinberg",
                             "Bayer 2×2",        "Bayer 4×4",
                             "Bayer 8×8",        "Bayer 16×16",
                             "Atkinson",         "Jarvis–Judice–Ninke",
                             "Stucki",           "Burkes",
                             "Sierra",           "Two-row Sierra",
                             "Sierra Lite",      "False Floyd–Steinberg",
                             "Stevenson–Arce",   "Round dots",
                             "Square dots",      "Diamond dots",
                             "Horizontal lines", "Vertical lines",
                             "Angled lines",     "Crosshatch",
                             "Threshold",        "White noise",
                             "Diagonal",         "Checkerboard",
                             "Blue noise",       "Riemersma"};
// Diffusion taps are relative to the current scan direction.
struct Tap {
  int x, y, w;
};
struct Kernel {
  int divisor;
  vector<Tap> taps;
};
static const map<int, Kernel> kernels = {
    {1, {16, {{1, 0, 7}, {-1, 1, 3}, {0, 1, 5}, {1, 1, 1}}}},
    {6,
     {8, {{1, 0, 1}, {2, 0, 1}, {-1, 1, 1}, {0, 1, 1}, {1, 1, 1}, {0, 2, 1}}}},
    {7,
     {48,
      {{1, 0, 7},
       {2, 0, 5},
       {-2, 1, 3},
       {-1, 1, 5},
       {0, 1, 7},
       {1, 1, 5},
       {2, 1, 3},
       {-2, 2, 1},
       {-1, 2, 3},
       {0, 2, 5},
       {1, 2, 3},
       {2, 2, 1}}}},
    {8,
     {42,
      {{1, 0, 8},
       {2, 0, 4},
       {-2, 1, 2},
       {-1, 1, 4},
       {0, 1, 8},
       {1, 1, 4},
       {2, 1, 2},
       {-2, 2, 1},
       {-1, 2, 2},
       {0, 2, 4},
       {1, 2, 2},
       {2, 2, 1}}}},
    {9,
     {32,
      {{1, 0, 8},
       {2, 0, 4},
       {-2, 1, 2},
       {-1, 1, 4},
       {0, 1, 8},
       {1, 1, 4},
       {2, 1, 2}}}},
    {10,
     {32,
      {{1, 0, 5},
       {2, 0, 3},
       {-2, 1, 2},
       {-1, 1, 4},
       {0, 1, 5},
       {1, 1, 4},
       {2, 1, 2},
       {-1, 2, 2},
       {0, 2, 3},
       {1, 2, 2}}}},
    {11,
     {16,
      {{1, 0, 4},
       {2, 0, 3},
       {-2, 1, 1},
       {-1, 1, 2},
       {0, 1, 3},
       {1, 1, 2},
       {2, 1, 1}}}},
    {12, {4, {{1, 0, 2}, {-1, 1, 1}, {0, 1, 1}}}},
    {13, {8, {{1, 0, 3}, {0, 1, 3}, {1, 1, 2}}}},
    {14,
     {200,
      {{2, 0, 32},
       {-3, 1, 12},
       {-1, 1, 26},
       {1, 1, 30},
       {3, 1, 16},
       {-2, 2, 12},
       {0, 2, 26},
       {2, 2, 12},
       {-3, 3, 5},
       {-1, 3, 12},
       {1, 3, 12},
       {3, 3, 5}}}}};
// Rank a periodic noise tile by progressively filling the largest voids.
static auto noiseTile() {
  array<double, 4096> density{}, rank{};
  for (int i = 0; i < 4096; i++) {
    int k = min_element(density.begin(), density.end()) - density.begin();
    rank[k] = (i + .5) / 4096;
    density[k] = 1e9;
    for (int y = -10; y <= 10; y++)
      for (int x = -10; x <= 10; x++)
        density[((k / 64 + y) & 63) * 64 + ((k + x) & 63)] +=
            exp(-(x * x + y * y) / 4.5);
  }
  return rank;
}
QImage dither(QImage a, const Map &p) {
  int id = p["Method"].toInt(), cell = max(1, p["Size"].toInt()), w = a.width(),
      h = a.height();
  double threshold = p.value("Threshold", 128).toInt(),
         strength = p.value("Strength", 100).toInt() / 100.;
  if (id == 27) {
    // Hilbert traversal with a decaying error history.
    int n = 1;
    while (n < max(w, h))
      n *= 2;
    double errors[16] = {};
    int pos = 0;
    auto walk = [&](auto &&self, int x, int y, int ax, int ay, int bx, int by,
                    int len) -> void {
      if (min({x, x + ax, x + bx, x + ax + bx}) >= w ||
          min({y, y + ay, y + by, y + ay + by}) >= h)
        return;
      if (len == 1) {
        x = min({x, x + ax, x + bx});
        y = min({y, y + ay, y + by});
        if (x >= w || y >= h)
          return;
        auto &v = a.scanLine(y)[x];
        double e = 0;
        for (int i = 0; i < 16; i++)
          e = e * .75 + errors[(pos + i) % 16];
        int out = v + e * .25 * strength >= threshold ? 255 : 0;
        errors[pos] = v - out;
        pos = (pos + 1) % 16;
        v = out;
        return;
      }
      ax /= 2;
      ay /= 2;
      bx /= 2;
      by /= 2;
      self(self, x, y, bx, by, ax, ay, len / 2);
      self(self, x + ax, y + ay, ax, ay, bx, by, len / 2);
      self(self, x + ax + bx, y + ay + by, ax, ay, bx, by, len / 2);
      self(self, x + ax + 2 * bx, y + ay + 2 * by, -bx, -by, -ax, -ay, len / 2);
    };
    walk(walk, 0, 0, n, 0, 0, n, n);
    return a;
  }
  if (kernels.count(id)) {
    auto &k = kernels.at(id);
    vector<float> e(4 * w);
    for (int y = 0; y < h; y++) {
      auto row = a.scanLine(y);
      int dir = p["Serpentine"].toBool() && y % 2 ? -1 : 1;
      for (int x = dir == 1 ? 0 : w - 1; x >= 0 && x < w; x += dir) {
        auto &err = e[(y % 4) * w + x];
        double v = row[x] + err;
        err = 0;
        row[x] = v >= threshold ? 255 : 0;
        double delta = (v - row[x]) * strength / k.divisor;
        for (auto t : k.taps) {
          int j = x + dir * t.x;
          if (j >= 0 && j < w)
            e[((y + t.y) % 4) * w + j] += delta * t.w;
        }
      }
    }
    return a;
  }
  mt19937 rng(37);
  double angle = p["Angle"].toInt() * M_PI / 180, cs = cos(angle),
         sn = sin(angle);
  static const auto blue = noiseTile();
  static const int cluster[36] = {
      34, 25, 21, 17, 29, 33, 30, 13, 9, 5,  12, 24, 18, 6,  1,  0,  8,  20,
      22, 10, 2,  3,  4,  16, 26, 14, 7, 11, 15, 28, 35, 31, 19, 23, 27, 32};
  for (int y = 0; y < h; y++) {
    auto row = a.scanLine(y);
    for (int x = 0; x < w; x++) {
      int u = x / cell, v = y / cell;
      double t = .5;
      if (id == 0)
        t = (cluster[(v % 6) * 6 + u % 6] + .5) / 36;
      else if (id >= 2 && id <= 5) {
        int z = 0, n = 1 << (id - 1);
        for (int b = 1; b < n; b *= 2)
          z = 4 * z + 2 * bool((u ^ v) & b) + bool(v & b);
        t = (z + .5) / (n * n);
      } else if (id == 23)
        t = (rng() + .5) / 4294967296.;
      else if (id == 26)
        t = blue[(v % 64) * 64 + u % 64];
      else if (id == 24)
        t = ((u + v) % 8 + .5) / 8;
      else if (id == 25)
        t = ((u + v) % 2 + .5) / 2;
      else if (id >= 15 && id <= 21) {
        double dx = 2 *
                    abs(remainder(((x + .5) * cs - (y + .5) * sn) / cell, 1.)),
               dy = 2 *
                    abs(remainder(((x + .5) * sn + (y + .5) * cs) / cell, 1.));
        double r = hypot(dx, dy);
        switch (id) {
        case 15:
          t = M_PI * r * r / 4;
          if (r > 1)
            t -= r * r * acos(1 / r) - sqrt(r * r - 1);
          break;
        case 16:
          t = pow(max(dx, dy), 2);
          break;
        case 17:
          t = dx + dy < 1 ? pow(dx + dy, 2) / 2 : 1 - pow(2 - dx - dy, 2) / 2;
          break;
        case 19:
          t = dx;
          break;
        case 21:
          t = 1 - pow(1 - min(dx, dy), 2);
          break;
        default:
          t = dy;
        }
      }
      row[x] = row[x] >= clamp(threshold + (t - .5) * 255 * strength, 1., 255.)
                   ? 255
                   : 0;
    }
  }
  return a;
}
QImage colorize(QImage a, const Map &p) {
  QImage out(a.size(), QImage::Format_Indexed8);
  out.setColorTable(
      {p["Ink"].value<QColor>().rgba(), p["Paper"].value<QColor>().rgba()});
  for (int y = 0; y < a.height(); y++) {
    auto s = a.constScanLine(y);
    auto d = out.scanLine(y);
    for (int x = 0; x < a.width(); x++)
      d[x] = s[x] > 127;
  }
  return out;
}
// Resample only the adjusted grayscale buffer. Keep the dither grid at
// full resolution, with nearest-neighbor expansion to preserve pixel edges.
static void pixelate(QImage &image, int percent) {
  if (percent <= 0)
    return;
  auto full = image.size();
  double scale = 1. - percent / 200.;
  QSize reduced(max(1, qRound(full.width() * scale)),
                max(1, qRound(full.height() * scale)));
  if (reduced == full)
    return;
  image = image.scaled(reduced, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
              .scaled(full, Qt::IgnoreAspectRatio, Qt::FastTransformation)
              .convertToFormat(QImage::Format_Grayscale8);
}
Frame render(const Doc &d, const Doc &old, Frame f) {
  auto &p = d.p;
  auto val = [&](QString k) { return p[k].toInt(); };
  auto project = [&](QImage src, bool smooth) {
    QImage a(d.size, QImage::Format_ARGB32_Premultiplied);
    a.fill(Qt::transparent);
    QPainter q(&a);
    q.setRenderHint(QPainter::SmoothPixmapTransform, smooth);
    q.setTransform(d.transform());
    q.drawImage(d.src.rect(), src);
    q.end();
    return a;
  };
  bool geometry = old.src.cacheKey() != d.src.cacheKey() ||
                  old.transform() != d.transform() || old.size != d.size ||
                  f.original.isNull();
  bool layered = !d.layers.isEmpty();
  bool paintChanged = false;
  geometry |= d.layers.size() != old.layers.size();
  for (int i = 0; !geometry && i < d.layers.size(); ++i) {
    const auto &a = d.layers[i], &b = old.layers[i];
    geometry = a.visible != b.visible || a.opacity != b.opacity || a.tone != b.tone ||
               a.position != b.position || a.image.cacheKey() != b.image.cacheKey();
    paintChanged |= a.paintPosition != b.paintPosition ||
                    a.paint.cacheKey() != b.paint.cacheKey();
  }
  if (geometry && layered) {
    f.original = d.composite(d.size, d.transform(), false);
  } else if (geometry && !d.cropTransform.isIdentity()) {
    f.original = project(d.src, true).convertToFormat(QImage::Format_RGB32);
  } else if (geometry) {
    auto a = d.src.copy(d.crop).scaled(
        d.turn % 2 ? d.size.transposed() : d.size, Qt::IgnoreAspectRatio,
        Qt::SmoothTransformation);
    QTransform r;
    r.rotate(d.turn * 90);
    r.scale(d.flipX ? -1 : 1, d.flipY ? -1 : 1);
    f.original = a.transformed(r).convertToFormat(QImage::Format_RGB32);
  }
  bool dirty = geometry || paintChanged;
  for (auto k : {"Channel", "Red", "Green", "Blue", "Black", "White", "Gamma",
                 "Low", "High", "Smooth", "Edge", "Median", "Tones",
                 "Highlights", "Shadows"})
    dirty |= p[k] != old.p[k];
  int w = d.size.width(), h = d.size.height();
  if (dirty) {
    f.gray = QImage(d.size, QImage::Format_Grayscale8);
    f.input = QImage(d.size, QImage::Format_Grayscale8);
    f.hist.fill(0);
    auto source = f.original;
    if (layered && any_of(d.layers.cbegin(), d.layers.cend(),
          [](const Layer &l) { return l.visible && !l.paint.isNull(); }))
      source = d.composite(d.size, d.transform(), true);
    double R = .2126, G = .7152, B = .0722;
    switch (val("Channel")) {
    case 1:
      R = G = B = 1. / 3;
      break;
    case 2:
      R = 1;
      G = B = 0;
      break;
    case 3:
      G = 1;
      R = B = 0;
      break;
    case 4:
      B = 1;
      R = G = 0;
      break;
    case 5:
      R = val("Red") * .01;
      G = val("Green") * .01;
      B = val("Blue") * .01;
    }
    uchar lut[256];
    for (int i = 0; i < 256; i++) {
      double t = pow(
          clamp(double(i - val("Black")) / max(1, val("White") - val("Black")),
                0., 1.),
          100. / max(1, val("Gamma")));
      lut[i] = round(val("Low") + t * (val("High") - val("Low")));
    }
    for (int y = 0; y < h; y++) {
      auto s = (const QRgb *)source.constScanLine(y);
      auto a = f.gray.scanLine(y);
      auto input = f.input.scanLine(y);
      for (int x = 0; x < w; x++) {
        int i = min(
            255, int(.5 + R * qRed(s[x]) + G * qGreen(s[x]) + B * qBlue(s[x])));
        input[x] = i;
        f.hist[i]++;
        a[x] = lut[i];
      }
    }
    for (auto k : {"Median", "Smooth", "Edge"}) {
      int r = val(k);
      if (!r)
        continue;
      bool median = QString(k) == "Median", edge = QString(k) == "Edge";
      auto src = f.gray;
      f.gray.detach();
      for (int y = 0; y < h; y++) {
        auto a = f.gray.scanLine(y);
        for (int x = 0; x < w; x++) {
          int sum = 0, n = 0;
          int samples[9];
          for (int j = max(0, y - r); j <= min(h - 1, y + r); j++) {
            auto s = src.constScanLine(j);
            for (int i = max(0, x - r); i <= min(w - 1, x + r); i++) {
              if (edge && abs(s[i] - a[x]) > 25)
                continue;
              if (median)
                samples[n] = s[i];
              sum += s[i];
              n++;
            }
          }
          if (median) {
            sort(samples, samples + n);
            a[x] = samples[n / 2];
          } else
            a[x] = (sum + n / 2) / n;
        }
      }
    }
    int steps = max(1, val("Tones") - 1), lo = val("Shadows"),
        hi = 255 - val("Highlights");
    for (int y = 0; y < h; y++) {
      auto a = f.gray.scanLine(y);
      for (int x = 0; x < w; x++)
        a[x] = a[x] <= lo   ? 0
               : a[x] >= hi ? 255
                            : round(round(a[x] * steps / 255.) * 255 / steps);
    }
  }
  dirty |= p["PixelationPercent"] != old.p["PixelationPercent"];
  if (dirty) {
    f.adjusted = f.gray;
    pixelate(f.adjusted, clamp(val("PixelationPercent"), 0, 100));
  }
  if (dirty || d.key() != old.key()) {
    f.bits = dither(f.adjusted, p);
    f.result = colorize(f.bits, p);
  } else if (p != old.p)
    f.result.setColorTable(
        {p["Ink"].value<QColor>().rgba(), p["Paper"].value<QColor>().rgba()});
  return f;
}
