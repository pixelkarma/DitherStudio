#include "engine.h"
#include <QJsonDocument>
#include <algorithm>
#include <cmath>
#include <map>
#include <random>
using namespace std;
QTransform Doc::transform() const {
  QTransform r;
  r.rotate(turn * 90);
  r.scale(flipX ? -1 : 1, flipY ? -1 : 1);
  auto b = r.mapRect(QRectF(crop));
  return r * QTransform::fromTranslate(-b.x(), -b.y()) *
         QTransform::fromScale(size.width() / b.width(),
                               size.height() / b.height());
}
QString Doc::key() const {
  auto m = p;
  if (m["PixelationPercent"].toInt() == 0)
    m.remove("PixelationPercent");
  m.remove("Ink");
  m.remove("Paper");
  return QString::fromUtf8(
             QJsonDocument::fromVariant(m).toJson(QJsonDocument::Compact)) +
         QString::number(size.width()) + "x" + QString::number(size.height()) +
         QString::number(turn) + QString::number(flipX) +
         QString::number(flipY) + QString::number(crop.x()) + "," +
         QString::number(crop.y()) + "," + QString::number(crop.width()) + "," +
         QString::number(crop.height());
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
  if (geometry) {
    auto a = d.src.copy(d.crop).scaled(
        d.turn % 2 ? d.size.transposed() : d.size, Qt::IgnoreAspectRatio,
        Qt::SmoothTransformation);
    QTransform r;
    r.rotate(d.turn * 90);
    r.scale(d.flipX ? -1 : 1, d.flipY ? -1 : 1);
    f.original = a.transformed(r).convertToFormat(QImage::Format_RGB32);
  }
  bool dirty = geometry;
  for (auto k : {"Channel", "Red", "Green", "Blue", "Black", "White", "Gamma",
                 "Low", "High", "Invert", "Smooth", "Edge", "Median", "Tones",
                 "Highlights", "Shadows"})
    dirty |= p[k] != old.p[k];
  int w = d.size.width(), h = d.size.height();
  if (dirty) {
    f.gray = QImage(d.size, QImage::Format_Grayscale8);
    f.input = QImage(d.size, QImage::Format_Grayscale8);
    f.hist.fill(0);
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
      int v = round(val("Low") + t * (val("High") - val("Low")));
      lut[i] = val("Invert") ? 255 - v : v;
    }
    for (int y = 0; y < h; y++) {
      auto s = (const QRgb *)f.original.constScanLine(y);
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
  bool first = dirty || d.mask[0].cacheKey() != old.mask[0].cacheKey() ||
               d.enabled[0] != old.enabled[0];
  first |= p["PixelationPercent"] != old.p["PixelationPercent"];
  bool effect = first || d.key() != old.key();
  if (effect || d.mask[1].cacheKey() != old.mask[1].cacheKey() ||
      d.enabled[1] != old.enabled[1]) {
    f.overlay = QImage(d.size, QImage::Format_ARGB32);
    f.overlay.fill(0);
    auto apply = [&](int stage, QImage a) {
      f.marked[stage] = false;
      f.legacy[stage] = false;
      if (d.mask[stage].isNull())
        return a;
      auto mask = project(d.mask[stage], false);
      QImage tags;
      if (!d.tools[stage].isNull())
        tags = project(d.tools[stage], false);
      for (int y = 0; y < h; y++) {
        auto s = (const QRgb *)mask.constScanLine(y);
        auto row = a.scanLine(y);
        auto mark = (QRgb *)f.overlay.scanLine(y);
        for (int x = 0; x < w; x++) {
          int alpha = qAlpha(s[x]);
          if (!alpha)
            continue;
          f.marked[stage] = true;
          int id = tags.isNull() ? 0 : qRed(tags.pixel(x, y));
          // Older black, white and sampled-tone edits share the Brush marker.
          if (id == 3 || id == 4)
            id = 2;
          if (id < 2 || id > 8)
            f.legacy[stage] = true;
          auto color = editColors[id >= 2 && id <= 8 ? id : stage];
          color.setAlpha(180);
          mark[x] = color.rgba();
          if (d.enabled[stage])
            row[x] =
                min(255, qRed(s[x]) + (row[x] * (255 - alpha) + 127) / 255);
        }
      }
      return a;
    };
    auto adjusted = apply(0, f.gray);
    if (first) {
      pixelate(adjusted, clamp(val("PixelationPercent"), 0, 100));
      f.adjusted = adjusted;
    }
    if (effect)
      f.bits = dither(f.adjusted, p);
    auto final = apply(1, f.bits);
    f.result = colorize(final, p);
    if (first) {
      f.spots = QImage(d.size, QImage::Format_ARGB32);
      f.spots.fill(0);
      for (int y = 0; y < h; y++) {
        auto s = f.adjusted.constScanLine(y);
        auto a = (QRgb *)f.spots.scanLine(y);
        for (int x = 0; x < w; x++)
          if ((s[x] && s[x] < 15) || (s[x] > 240 && s[x] != 255))
            a[x] = qRgba(255, 145, 10, 190);
      }
    }
  } else if (p != old.p)
    f.result.setColorTable(
        {p["Ink"].value<QColor>().rgba(), p["Paper"].value<QColor>().rgba()});
  return f;
}
