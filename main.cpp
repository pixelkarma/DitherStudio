#include "controls.h"
#include "engine.h"
#include "icons.h"
#include "previews/preview.h"
#include <QtConcurrent>
#include <QtWidgets>
#include <webp/decode.h>
#include <webp/encode.h>
using namespace std;
void upgradePixelation(Map &p) {
  // Old projects specified whole blocks. Two pixels is the new maximum.
  if (!p.contains("PixelationPercent"))
    p["PixelationPercent"] = p.take("Pixelation").toInt() > 1 ? 100 : 0;
}
Map defaults() {
  return {{"PixelationPercent", 0},
          {"Channel", 0},
          {"Red", 21},
          {"Green", 72},
          {"Blue", 7},
          {"Black", 0},
          {"White", 255},
          {"Gamma", 100},
          {"Low", 0},
          {"High", 255},
          {"Invert", 0},
          {"Median", 0},
          {"Smooth", 0},
          {"Edge", 0},
          {"Tones", 256},
          {"Highlights", 0},
          {"Shadows", 0},
          {"Method", 1},
          {"Strength", 100},
          {"Size", 1},
          {"Threshold", 128},
          {"Angle", 0},
          {"Serpentine", 1},
          {"Ink", QColor(Qt::black)},
          {"Paper", QColor(Qt::white)}};
}
struct EditSwitch : QCheckBox {
  explicit EditSwitch(const QString &label) : QCheckBox(label) {
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  }
  QSize sizeHint() const override {
    return {fontMetrics().horizontalAdvance(text()) + 48,
            max(26, fontMetrics().height() + 6)};
  }
  bool hitButton(const QPoint &p) const override { return rect().contains(p); }
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    int y = height() / 2;
    p.setPen(hasFocus() ? QPen(Qt::white) : QPen(Qt::NoPen));
    p.setBrush(isChecked() ? QColor("#428bd1")
                           : QColor(underMouse() ? "#727272" : "#555555"));
    p.drawRoundedRect(QRectF(6, y - 8, 28, 16), 8, 8);
    p.setPen(Qt::NoPen);
    p.setBrush(Qt::white);
    p.drawEllipse(QPointF(isChecked() ? 26 : 14, y), 6, 6);
    p.setPen(palette().windowText().color());
    p.drawText(rect().adjusted(40, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter,
               text());
  }
};
struct Canvas : QWidget {
  Doc d;
  Frame f;
  double zoom = 1;
  bool fit = true, drag = false, pan = false, peek = false, marks = false,
       spots = false;
  QPointF offset, start, last, mouse, anchor, delta;
  QRect selection;
  int view = 2, tool = 0, stage = 0, diameter = 24, opacity = 100;
  // Keep the grayscale choice separate from the final ink/paper bit.
  int brushGray = 255, brushBit = 255;
  int brushSteps() const {
    return stage ? 2 : clamp(d.p.value("Tones", 256).toInt(), 2, 256);
  }
  int brushValue() const {
    if (stage)
      return brushBit;
    int steps = brushSteps() - 1;
    return qRound(qRound(brushGray * steps / 255.) * 255. / steps);
  }
  enum Shape { Circle, Square, Triangle };
  Shape shape = Circle;
  static void drawShape(QPainter &p, Shape shape, QPointF center, double size) {
    const double r = size * .5;
    if (shape == Circle)
      p.drawEllipse(center, r, r);
    else if (shape == Square)
      p.drawRect(QRectF(center - QPointF(r, r), QSizeF(size, size)));
    else
      p.drawPolygon(QPolygonF{center + QPointF(0, -r), center + QPointF(r, r),
                              center + QPointF(-r, r)});
  }
  // Normalized distance from the center to each shape's boundary.
  static double distanceToEdge(Shape shape, double dx, double dy) {
    if (shape == Square)
      return max(abs(dx), abs(dy));
    if (shape == Triangle)
      return max(dy, 2 * abs(dx) - dy);
    return hypot(dx, dy);
  }
  bool sampling = false;
  QPoint sampleOffset;
  function<void()> brushPicked;
  QPoint brushPixel() const {
    auto point = pixel(mouse);
    return QPoint(qFloor(point.x()), qFloor(point.y())) + sampleOffset;
  }
  // At a small zoom a single mouse step can skip several image pixels.
  bool nudgeSample(int key) {
    QPoint step;
    switch (key) {
    case Qt::Key_Left:
      step = {-1, 0};
      break;
    case Qt::Key_Right:
      step = {1, 0};
      break;
    case Qt::Key_Up:
      step = {0, -1};
      break;
    case Qt::Key_Down:
      step = {0, 1};
      break;
    default:
      return false;
    }
    auto hit = brushPixel();
    if (!sampleImage().rect().contains(hit))
      return false;
    if (sampleImage().rect().contains(hit + step)) {
      sampleOffset += step;
      update();
    }
    return true;
  }
  const QImage &sampleImage() const { return stage ? f.result : f.adjusted; }
  // Zoom and sampling share the same pixels, independent of overlays and
  // display scaling.
  void drawLoupe(QPainter &p) const {
    const auto &image = sampleImage();
    const auto hit = brushPixel();
    if (image.size() != d.size || !image.rect().contains(hit))
      return;
    p.save();
    p.resetTransform();
    p.setRenderHint(QPainter::Antialiasing, false);
    constexpr int cell = 13, side = 9 * cell;
    QRect panel(0, 0, side + 12, side + 36);
    const int x = mouse.x() + 22 + panel.width() <= width()
                      ? int(mouse.x()) + 22
                      : int(mouse.x()) - 22 - panel.width();
    const int y = mouse.y() + 18 + panel.height() <= height()
                      ? int(mouse.y()) + 18
                      : int(mouse.y()) - 18 - panel.height();
    panel.moveTo(qBound(3, x, width() - panel.width() - 3),
                 qBound(3, y, height() - panel.height() - 3));
    p.setBrush(QColor("#202020"));
    p.setPen(QColor("#777"));
    p.drawRoundedRect(panel, 6, 6);
    auto grid = panel.topLeft() + QPoint(6, 6);
    for (int j = 0; j < 9; ++j)
      for (int i = 0; i < 9; ++i) {
        QPoint point = hit + QPoint(i - 4, j - 4);
        QRect box(grid + QPoint(i * cell, j * cell), QSize(cell - 1, cell - 1));
        p.fillRect(box, QColor("#494949"));
        if (image.rect().contains(point))
          p.fillRect(box, image.pixelColor(point));
      }
    QRect center(grid + QPoint(cell * 4, cell * 4), QSize(cell - 1, cell - 1));
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(Qt::black, 4));
    p.drawRect(center);
    p.setPen(QPen(QColor("#5fc6ff"), 2));
    p.drawRect(center);
    p.setPen(Qt::white);
    QString label =
        stage ? (image.pixelIndex(hit) ? "Paper" : "Ink")
              : QString("Gray %1").arg(image.constScanLine(hit.y())[hit.x()]);
    p.drawText(QRect(grid + QPoint(0, side), QSize(side, 24)), Qt::AlignCenter,
               label);
    p.restore();
  }
  bool anchored = false;
  double aspect = 0;
  QRect initialCrop;
  int handle = -1;
  // The nine positions form a 3x3 grid. The center moves the selection.
  QPointF grip(int i) const {
    return origin() + zoom * (QPointF(selection.topLeft()) +
                              QPointF(selection.width() * (i % 3) * .5,
                                      selection.height() * (i / 3) * .5));
  }
  int gripAt(QPointF pos) const {
    if (tool != 1 || selection.isEmpty())
      return -1;
    int best = -1;
    double distance = 9;
    for (int i = 0; i < 9; i++)
      if (i != 4) {
        double d = QLineF(pos, grip(i)).length();
        if (d < distance) {
          best = i;
          distance = d;
        }
      }
    return best >= 0 ? best : QRectF(selection).contains(pixel(pos)) ? 4 : -1;
  }
  void adjustCrop() {
    QPoint diff = ((mouse - start) / zoom).toPoint();
    if (handle == 4) {
      selection = initialCrop;
      selection.moveTo(clamp(initialCrop.x() + diff.x(), 0,
                             d.size.width() - selection.width()),
                       clamp(initialCrop.y() + diff.y(), 0,
                             d.size.height() - selection.height()));
      return;
    }
    int sx = handle % 3 - 1, sy = handle / 3 - 1;
    QPointF center = QRectF(initialCrop).center();
    double ax = center.x() - sx * initialCrop.width() * .5,
           ay = center.y() - sy * initialCrop.height() * .5;
    auto limit = [](int side, double a, int extent) {
      return side < 0 ? a : side > 0 ? extent - a : 2 * min(a, extent - a);
    };
    double mw = limit(sx, ax, d.size.width()),
           mh = limit(sy, ay, d.size.height());
    double w = clamp(double(initialCrop.width() + sx * diff.x()), 1., mw);
    double h = clamp(double(initialCrop.height() + sy * diff.y()), 1., mh);
    if (aspect > 0) {
      if (!sx || (sy && abs(diff.y()) * aspect > abs(diff.x())))
        w = h * aspect;
      w = min({w, mw, mh * aspect});
      h = w / aspect;
    }
    selection =
        QRect(qRound(ax + (sx - 1) * w * .5), qRound(ay + (sy - 1) * h * .5),
              max(1, qRound(w)), max(1, qRound(h)))
            .intersected(QRect({}, d.size));
  }
  int picking = 0;
  function<void(int, int)> pick;
  void constrain() {
    if (!aspect || selection.isEmpty())
      return;
    if (selection.width() > selection.height() * aspect)
      selection.setWidth(max(1, qRound(selection.height() * aspect)));
    else
      selection.setHeight(max(1, qRound(selection.width() / aspect)));
  }
  function<void()> change, snapshot, status, cropNow;
  function<void(bool)> cropAvailable;
  void clearCrop() {
    selection = {};
    cropAvailable(false);
  }
  function<void(QStringList)> openPaths;
  Canvas() {
    cloneTimer.setSingleShot(true);
    connect(&cloneTimer, &QTimer::timeout, this, &Canvas::startClonePreview);
    connect(&cloneWorker, &QFutureWatcher<ClonePreview>::finished, this,
            [this] {
              cloneBusy = false;
              preview = cloneWorker.result();
              update();
            });
    setMouseTracking(true);
    setAcceptDrops(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(260, 240);
  }
  void dragEnterEvent(QDragEnterEvent *e) override {
    if (e->mimeData()->hasUrls())
      e->acceptProposedAction();
  }
  void dropEvent(QDropEvent *e) override {
    QStringList files;
    for (const auto &url : e->mimeData()->urls())
      if (url.isLocalFile())
        files << url.toLocalFile();
    if (files.isEmpty())
      return;
    e->acceptProposedAction();
    openPaths(files);
  }
  void scaleFit() {
    if (fit && !d.src.isNull()) {
      zoom = min((width() - 48.) / d.size.width(),
                 (height() - 48.) / d.size.height());
      offset = {};
    }
    update();
    if (status)
      status();
  }
  void resizeEvent(QResizeEvent *) override { scaleFit(); }
  QPointF origin() const {
    return QPointF(width(), height()) / 2 + offset -
           QPointF(d.size.width(), d.size.height()) * (zoom / 2);
  }
  QPointF pixel(QPointF pos) const { return (pos - origin()) / zoom; }
  void setZoom(double z, QPointF point) {
    if (d.src.isNull())
      return;
    fit = false;
    z = clamp(z, .002, 128.);
    auto center = QPointF(width(), height()) / 2;
    offset = point - center - (point - center - offset) * z / zoom;
    zoom = z;
    scaleFit();
  }
  void panBy(QPointF amount) {
    if (amount.isNull() || d.src.isNull())
      return;
    fit = false;
    offset += amount;
    update();
  }
  bool event(QEvent *e) override {
    if (e->type() == QEvent::NativeGesture) {
      auto g = static_cast<QNativeGestureEvent *>(e);
      if (g->gestureType() == Qt::ZoomNativeGesture) {
        setZoom(zoom * (1 + g->value()), g->position());
        g->accept();
        return true;
      }
      if (g->gestureType() == Qt::PanNativeGesture) {
        panBy(g->delta());
        g->accept();
        return true;
      }
    }
    return QWidget::event(e);
  }
  void wheelEvent(QWheelEvent *e) override {
    if (!e->pixelDelta().isNull() ||
        e->device()->type() == QInputDevice::DeviceType::TouchPad ||
        e->phase() != Qt::NoScrollPhase)
      panBy(e->pixelDelta().isNull() ? QPointF(e->angleDelta()) / 3
                                     : e->pixelDelta());
    else
      setZoom(zoom * pow(1.2, e->angleDelta().y() / 120.), e->position());
    e->accept();
  }
  double splitRatio = .5;
  bool splitting = false;
  QRectF visibleImage() const {
    return QRectF(origin(), QSizeF(d.size) * zoom).intersected(QRectF(rect()));
  }
  double divider() const {
    auto r = visibleImage();
    return r.left() + splitRatio * r.width();
  }
  bool onDivider(QPointF pos) const {
    auto r = visibleImage();
    return view == 3 && !peek && !picking && !r.isEmpty() &&
           pos.y() >= r.top() && pos.y() <= r.bottom() &&
           abs(pos.x() - divider()) <= 7;
  }
  void paintEvent(QPaintEvent *) override {
    QPainter q(this);
    q.fillRect(rect(), QColor("#181818"));
    if (d.src.isNull()) {
      q.setPen(QColor("#dddddd"));
      q.setFont(QFont(font().family(), 21, QFont::DemiBold));
      q.drawText(rect().translated(0, -27), Qt::AlignCenter, "DitherStudio");
      q.setFont(font());
      q.setPen(QColor("#aaa"));
      q.drawText(rect().translated(0, 12), Qt::AlignCenter,
                 "Drop an image here or click to open");
      return;
    }
    q.translate(origin());
    q.scale(zoom, zoom);
    QRectF box(QPointF(), d.size);
    q.setRenderHint(QPainter::SmoothPixmapTransform, zoom < 1);
    if (f.result.hasAlphaChannel())
      drawChecker(q, box);
    int mode = peek ? 1 : view;
    q.drawImage(box, mode == 0   ? f.original
                     : mode == 1 ? f.adjusted
                                 : f.result);
    if (mode == 3) {
      q.save();
      q.setClipRect(
          QRectF(0, 0, (divider() - origin().x()) / zoom, box.height()));
      q.drawImage(box, f.adjusted);
      q.restore();
    }
    q.setRenderHint(QPainter::SmoothPixmapTransform, false);
    if (spots)
      q.drawImage(box, f.spots);
    if (marks)
      q.drawImage(box, f.overlay);
    if (!selection.isEmpty()) {
      QPainterPath path;
      path.addRect(box);
      path.addRect(selection);
      q.fillPath(path, QColor(0, 0, 0, 150));
      q.setPen(QPen(Qt::white, 0, Qt::DashLine));
      q.drawRect(QRectF(selection));
      q.save();
      q.resetTransform();
      q.setPen(QColor("#232323"));
      q.setBrush(Qt::white);
      for (int i = 0; i < 9; i++)
        if (i != 4)
          q.drawRect(QRectF(grip(i) - QPointF(4, 4), QSizeF(8, 8)));
      q.restore();
    }
    if (mode == 3 && !visibleImage().isEmpty()) {
      q.save();
      q.resetTransform();
      auto r = visibleImage();
      double x = divider(), y = r.center().y();
      QLineF line(x, r.top(), x, r.bottom());
      q.setPen(QPen(QColor(0, 0, 0, 140), 3));
      q.drawLine(line);
      q.setPen(QPen(Qt::white, 1));
      q.drawLine(line);
      q.setRenderHint(QPainter::Antialiasing);
      q.setBrush(QColor("#303030"));
      q.drawRoundedRect(QRectF(x - 7, y - 14, 14, 28), 6, 6);
      for (int dx : {-2, 2})
        q.drawLine(QLineF(x + dx, y - 5, x + dx, y + 5));
      q.restore();
    }
    if (tool == 5 && anchored && !sampling) {
      if (canPreviewClone())
        drawClonePreview(q, mode);
      auto src = drag && !pan ? pixel(mouse) + delta : anchor;
      for (auto color : {Qt::black, Qt::white}) {
        q.setPen(QPen(color, (color == Qt::black ? 3. : 1.) / zoom));
        q.drawLine(src - QPointF(7 / zoom, 0), src + QPointF(7 / zoom, 0));
        q.drawLine(src - QPointF(0, 7 / zoom), src + QPointF(0, 7 / zoom));
      }
    }
    if (tool == MatchTone && !toneSource.isNull()) {
      q.setPen(QPen(Qt::white, 0));
      q.setBrush(QColor(baseTone, baseTone, baseTone));
      q.drawRect(
          QRectF(pixel(mouse) + QPointF(9, 9) / zoom, QSizeF(12, 12) / zoom));
      q.setBrush(Qt::NoBrush);
    }
    if (tool == 2 && sampling && !drag && !picking && underMouse()) {
      drawLoupe(q);
      return;
    }
    if (tool >= 2 && tool != Bucket && !picking && underMouse() && !splitting &&
        (sampling || !onDivider(mouse))) {
      q.setRenderHint(QPainter::Antialiasing);
      for (auto color : {Qt::black, Qt::white}) {
        q.setPen(QPen(color, (color == Qt::black ? 3. : 1.) / zoom));
        auto center =
            tool == 5 && anchored && !sampling
                ? QRectF(cloneTarget(pixelPoint(pixel(mouse)), diameter))
                      .center()
                : pixel(mouse);
        drawShape(q, shape, center, diameter);
      }
    }
  }
  QImage cloneSource, smoothSource;
  static QPoint pixelPoint(QPointF p) { return {qFloor(p.x()), qFloor(p.y())}; }
  static QRect cloneTarget(QPoint p, int size) {
    return QRect(p - QPoint(size / 2, size / 2), QSize(size, size));
  }
  struct Stamp {
    QRect dest;
    QImage patch;
  };
  static Stamp cloneStamp(const QImage &source, QPoint point, QPoint offset,
                          int size, Shape shape) {
    auto target = cloneTarget(point, size);
    auto dest = target.intersected(source.rect())
                    .intersected(source.rect().translated(-offset));
    if (dest.isEmpty())
      return {};
    auto patch = source.copy(dest.translated(offset))
                     .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    auto center = QRectF(target).center() - dest.topLeft();
    for (int y = 0; y < patch.height(); ++y) {
      auto row = reinterpret_cast<QRgb *>(patch.scanLine(y));
      double dy = y + .5 - center.y();
      for (int x = 0; x < patch.width(); ++x) {
        double dx = x + .5 - center.x();
        if (distanceToEdge(shape, dx, dy) > size * .5)
          row[x] = 0;
      }
    }
    return {dest, patch};
  }
  struct CloneKey {
    QPoint point, offset;
    int size = 0, opacity = 0;
    Shape shape = Circle;
    int threshold = -1;
    bool finalStage = false;
    qint64 adjusted = 0, result = 0, mask = 0;
    bool operator==(const CloneKey &) const = default;
  };
  struct ClonePreview {
    CloneKey key;
    QImage adjusted, result;
    QRegion clip;
  };
  ClonePreview preview;
  QTimer cloneTimer;
  QFutureWatcher<ClonePreview> cloneWorker;
  bool cloneBusy = false;
  CloneKey cloneKey() const {
    auto point = pixelPoint(pixel(mouse));
    return {point,
            pixelPoint(anchor) - point,
            diameter,
            opacity,
            shape,
            contiguous ? tolerance : -1,
            bool(stage),
            f.adjusted.cacheKey(),
            f.result.cacheKey(),
            d.mask[0].cacheKey()};
  }
  bool canPreviewClone() const {
    return tool == 5 && anchored && !sampling && underMouse() && !drag &&
           !splitting && !picking && !onDivider(mouse) && d.enabled[stage] &&
           sampleImage().size() == d.size &&
           sampleImage().rect().contains(pixelPoint(pixel(mouse)));
  }
  // Re-render a hypothetical single dab on a private document. Diffusion
  // depends on pixels outside the brush, so cropping before rendering is wrong.
  static ClonePreview predictClone(Doc doc, Frame frame, CloneKey key) {
    auto src = doc;
    auto stamp =
        cloneStamp(frame.adjusted, key.point, key.offset, key.size, key.shape);
    if (stamp.dest.isEmpty())
      return {};
    QRegion clip;
    if (key.threshold >= 0) {
      clip = localClip(
          connectedArea(key.finalStage ? frame.result : frame.adjusted,
                        key.point, key.threshold),
          stamp.dest);
      if (key.finalStage)
        return {key, {}, {}, clip};
    }
    QImage base, strength;
    paintMask(doc, 0, 5, key.size, false, base, strength,
              QPointF(key.point) + QPointF(.5, .5),
              [&](QPainter &p, const QTransform &, QPoint) {
                p.setClipRect(QRect({}, doc.size));
                if (key.threshold >= 0)
                  p.setClipRegion(clip, Qt::IntersectClip);
                p.setOpacity(key.opacity / 100.);
                p.drawImage(stamp.dest.topLeft(), stamp.patch);
              });
    auto after = ::render(doc, src, frame);
    return {key, after.adjusted.copy(stamp.dest), after.result.copy(stamp.dest),
            clip};
  }
  void startClonePreview() {
    if (!canPreviewClone() || (stage && !contiguous) || cloneBusy ||
        preview.key == cloneKey())
      return;
    cloneBusy = true;
    cloneWorker.setFuture(
        QtConcurrent::run(&Canvas::predictClone, d, f, cloneKey()));
  }
  static void drawChecker(QPainter &q, QRectF box) {
    QPixmap tile(20, 20);
    tile.fill(QColor("#999"));
    QPainter t(&tile);
    t.fillRect(0, 0, 10, 10, Qt::gray);
    t.fillRect(10, 10, 10, 10, Qt::gray);
    t.end();
    q.fillRect(box, QBrush(tile));
  }
  void drawClonePreview(QPainter &p, int mode) {
    auto key = cloneKey();
    auto stamp =
        cloneStamp(sampleImage(), key.point, key.offset, key.size, key.shape);
    if (stamp.dest.isEmpty())
      return;
    if (contiguous && preview.key != key) {
      if (!cloneBusy && !cloneTimer.isActive())
        cloneTimer.start(32);
      return;
    }
    p.save();
    p.setClipRect(QRect({}, d.size));
    if (contiguous)
      p.setClipRegion(preview.clip, Qt::IntersectClip);
    bool ready = !stage && preview.key == key && !preview.result.isNull();
    if (f.result.hasAlphaChannel() && (stage || ready)) {
      // Restore the backing checker only inside the actual stamp footprint.
      auto center = QRectF(cloneTarget(key.point, key.size)).center();
      QRegion footprint;
      for (int y = stamp.dest.top(); y <= stamp.dest.bottom(); ++y) {
        double dy = y + .5 - center.y();
        double rHalf = key.size * .5;
        double dx = key.shape == Square ? rHalf
                    : key.shape == Triangle
                        ? (rHalf + dy) * .5
                        : sqrt(max(0., rHalf * rHalf - dy * dy));
        int l = max(stamp.dest.left(), qCeil(center.x() - dx - .5));
        int r = min(stamp.dest.right(), qFloor(center.x() + dx - .5));
        if (l <= r)
          footprint += QRect(l, y, r - l + 1, 1);
      }
      p.setClipRegion(footprint, Qt::IntersectClip);
      drawChecker(p, stamp.dest);
    }
    if (ready) {
      bool adjusted = mode == 0 || mode == 1;
      auto image = (adjusted ? preview.adjusted : preview.result)
                       .convertToFormat(QImage::Format_ARGB32_Premultiplied);
      for (int y = 0; y < image.height(); ++y) {
        auto row = reinterpret_cast<QRgb *>(image.scanLine(y));
        auto mask =
            reinterpret_cast<const QRgb *>(stamp.patch.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
          if (!mask[x])
            row[x] = 0;
          else if (mode == 3 &&
                   origin().x() + (stamp.dest.x() + x + .5) * zoom < divider())
            row[x] = preview.adjusted.pixel(x, y);
        }
      }
      p.drawImage(stamp.dest.topLeft(), image);
    } else {
      if (!stage) {
        p.setOpacity(opacity / 100.);
        if (!cloneBusy && !cloneTimer.isActive())
          cloneTimer.start(32);
      }
      p.drawImage(stamp.dest.topLeft(), stamp.patch);
    }
    p.restore();
  }
  // Bilateral weighting keeps ink outlines out of adjacent light areas.
  QImage smoothPatch(QRect area, QPointF at) const {
    QImage patch(area.size(), QImage::Format_ARGB32_Premultiplied);
    int r = clamp(diameter / 8, 1, 5);
    for (int y = 0; y < area.height(); ++y) {
      auto out = reinterpret_cast<QRgb *>(patch.scanLine(y));
      for (int x = 0; x < area.width(); ++x) {
        int px = x + area.x(), py = y + area.y();
        double dist =
            distanceToEdge(shape, px + .5 - at.x(), py + .5 - at.y()) * 2 /
            diameter;
        if (dist >= 1) {
          out[x] = 0;
          continue;
        }
        int base = smoothSource.constScanLine(py)[px], sum = 0, total = 0;
        for (int j = max(0, py - r);
             j <= min(smoothSource.height() - 1, py + r); ++j) {
          auto row = smoothSource.constScanLine(j);
          for (int i = max(0, px - r);
               i <= min(smoothSource.width() - 1, px + r); ++i) {
            int weight = max(0, 64 - abs(row[i] - base)) *
                         (r + 1 - abs(i - px)) * (r + 1 - abs(j - py));
            total += weight;
            sum += weight * row[i];
          }
        }
        int v = (sum + total / 2) / total;
        int alpha = qRound(255 * min(1., (1 - dist) * 3));
        out[x] = v == base ? 0 : qPremultiply(qRgba(v, v, v, alpha));
      }
    }
    return patch;
  }
  static constexpr int MatchTone = 8, Bucket = 9;
  bool contiguous = false;
  QImage strokeArea;
  // Flood horizontal runs from the seed. Scan only the rows directly above
  // and below each run, so matching diagonal corners stay disconnected.
  template <class Visit>
  static QImage flood(const QImage &src, QPoint seed, int threshold,
                      Visit visit) {
    QImage mask(src.size(), QImage::Format_Grayscale8);
    if (mask.isNull() || !src.rect().contains(seed))
      return {};
    mask.fill(0);
    const int base = src.constScanLine(seed.y())[seed.x()];
    QList<QPoint> pending{seed};
    while (!pending.isEmpty()) {
      auto pt = pending.takeLast();
      int y = pt.y(), left = pt.x(), right = left;
      uchar *seen = mask.scanLine(y);
      if (seen[left])
        continue;
      const uchar *row = src.constScanLine(y);
      auto match = [&](int x) {
        return !seen[x] && abs(row[x] - base) <= threshold;
      };
      while (left > 0 && match(left - 1))
        --left;
      while (right + 1 < src.width() && match(right + 1))
        ++right;
      memset(seen + left, 255, right - left + 1);
      visit(QRect(left, y, right - left + 1, 1));
      for (int ny : {y - 1, y + 1}) {
        if (ny < 0 || ny >= src.height())
          continue;
        auto marked = mask.constScanLine(ny), neighbor = src.constScanLine(ny);
        bool inRun = false;
        for (int x = left; x <= right; ++x) {
          bool inside = !marked[x] && abs(neighbor[x] - base) <= threshold;
          if (inside && !inRun)
            pending.append({x, ny});
          inRun = inside;
        }
      }
    }
    return mask;
  }
  static QImage connectedArea(const QImage &src, QPoint seed, int threshold) {
    // Final output contains binary ink/paper indices, regardless of palette.
    return flood(src, seed,
                 src.format() == QImage::Format_Indexed8 ? 0 : threshold,
                 [](QRect) {});
  }
  static QRegion localClip(const QImage &mask, QRect bounds) {
    QRegion region;
    bounds = bounds.intersected(mask.rect());
    for (int y = bounds.top(); y <= bounds.bottom(); ++y) {
      auto row = mask.constScanLine(y);
      int x = bounds.left();
      while (x <= bounds.right()) {
        if (!row[x]) {
          ++x;
          continue;
        }
        int start = x++;
        while (x <= bounds.right() && row[x])
          ++x;
        region += QRect(start, y, x - start, 1);
      }
    }
    return region;
  }
  int tolerance = 16, baseTone = 0;
  QImage toneSource;
  QImage strokeBase, coverage;
  // Freeze the source and target per stroke. Overlapping dabs must not
  // progressively expand the range or accumulate extra opacity.
  QImage matchPatch(QRect area, QPointF center) {
    QImage patch(area.size(), QImage::Format_ARGB32_Premultiplied);
    patch.fill(0);
    const auto paint = qRgb(baseTone, baseTone, baseTone);
    for (int y = area.top(); y <= area.bottom(); ++y) {
      const auto src = toneSource.constScanLine(y);
      auto row = reinterpret_cast<QRgb *>(patch.scanLine(y - area.top()));
      for (int x = area.left(); x <= area.right(); ++x) {
        double dx = x + .5 - center.x(), dy = y + .5 - center.y();
        if (diameter > 1 && distanceToEdge(shape, dx, dy) > diameter * .5)
          continue;
        if (abs(src[x] - baseTone) > tolerance)
          continue;
        row[x - area.left()] = paint;
      }
    }
    return patch;
  }
  void dab(QPointF at) {
    int v = tool == 2 ? brushValue() : 0;
    if (stage)
      v = v >= 128 ? 255 : 0;
    paintMask(d, stage, tool, diameter, drag, strokeBase, coverage, at,
              [&](QPainter &q, const QTransform &mapping, QPoint point) {
                drawDab(q, mapping, at, point, v);
              });
  }
  template <typename Paint>
  static void paintMask(Doc &d, int stage, int tool, int diameter, bool drag,
                        QImage &strokeBase, QImage &coverage, QPointF at,
                        Paint paint) {
    auto &m = d.mask[stage];
    if (m.isNull()) {
      m = QImage(d.src.size(), QImage::Format_ARGB32_Premultiplied);
      m.fill(0);
    }
    double factor =
        max(1., max(double(d.size.width()) /
                        (d.turn % 2 ? d.crop.height() : d.crop.width()),
                    double(d.size.height()) /
                        (d.turn % 2 ? d.crop.width() : d.crop.height())));
    if (m.width() < d.src.width() * factor &&
        factor * factor * d.src.width() * d.src.height() <= 64000000) {
      m = m.scaled(qCeil(d.src.width() * factor),
                   qCeil(d.src.height() * factor));
    }
    auto point = QPoint(floor(at.x()), floor(at.y()));
    if (!QRect({}, d.size).contains(point))
      return;

    auto mapping = d.transform().inverted() *
                   QTransform::fromScale(double(m.width()) / d.src.width(),
                                         double(m.height()) / d.src.height());
    if (stage || tool == Bucket) {
      QPainter q(&m);
      q.setTransform(mapping);
      paint(q, mapping, point);
      return;
    }

    // Measure coverage in mask coordinates, including scaled or rotated crops.
    // Keep the strongest dab at each pixel, always blended over the mask as it
    // was at mouse-down. A soft edge can still be filled by the brush centre.
    if (!drag || coverage.size() != m.size()) {
      strokeBase = m;
      coverage = QImage(m.size(), QImage::Format_Grayscale8);
      coverage.fill(0);
    }
    const double extent = diameter * .5 + 2;
    auto bounds = mapping
                      .mapRect(QRectF(at.x() - extent, at.y() - extent,
                                      2 * extent, 2 * extent))
                      .toAlignedRect()
                      .intersected(m.rect());
    if (bounds.isEmpty())
      return;
    QImage ink(bounds.size(), QImage::Format_ARGB32_Premultiplied);
    ink.fill(0);
    {
      QPainter q(&ink);
      q.setTransform(mapping *
                     QTransform::fromTranslate(-bounds.x(), -bounds.y()));
      paint(q, mapping, point);
    }
    for (int y = 0; y < ink.height(); ++y) {
      int row = bounds.y() + y;
      auto dab = reinterpret_cast<const QRgb *>(ink.constScanLine(y));
      auto original =
          reinterpret_cast<const QRgb *>(strokeBase.constScanLine(row)) +
          bounds.x();
      auto result = reinterpret_cast<QRgb *>(m.scanLine(row)) + bounds.x();
      auto strength = coverage.scanLine(row) + bounds.x();
      for (int x = 0; x < ink.width(); ++x) {
        int a = qAlpha(dab[x]);
        if (a <= strength[x])
          continue;
        strength[x] = a;
        // Restore takes away the same fraction of the old correction.
        int retained = 255 - a;
        int gray = (tool == 7 ? 0 : qRed(dab[x])) +
                   (qRed(original[x]) * retained + 127) / 255;
        int alpha =
            (tool == 7 ? 0 : a) + (qAlpha(original[x]) * retained + 127) / 255;
        result[x] = qRgba(gray, gray, gray, alpha);
      }
    }
  }
  void drawDab(QPainter &q, const QTransform &mapping, QPointF at, QPoint point,
               int v) {
    auto &m = d.mask[stage];
    q.setClipRect(QRect({}, d.size));
    if (stage && tool == 7)
      q.setCompositionMode(QPainter::CompositionMode_DestinationOut);
    q.setPen(Qt::NoPen);
    QColor color(v, v, v);
    if (!stage) {
      q.setOpacity(opacity / 100.);
      q.setRenderHint(QPainter::Antialiasing, diameter > 1);
    }
    auto &ids = d.tools[stage];
    if (ids.isNull()) {
      ids = QImage(m.size(), QImage::Format_Grayscale8);
      ids.fill(0);
    } else if (ids.size() != m.size())
      ids = ids.scaled(m.size());
    if (tool == Bucket) {
      QPainter id(&ids);
      id.setTransform(mapping);
      q.setOpacity(1);
      q.setRenderHint(QPainter::Antialiasing, false);
      auto gray = f.adjusted.constScanLine(point.y())[point.x()];
      QColor tone(gray, gray, gray);
      flood(f.adjusted, point, tolerance, [&](QRect span) {
        q.fillRect(span, tone);
        id.fillRect(span, QColor(8, 8, 8));
      });
      return;
    }
    QRegion clip;
    if (!strokeArea.isNull()) {
      clip = localClip(strokeArea,
                       cloneTarget(point, diameter).adjusted(-2, -2, 2, 2));
      if (clip.isEmpty())
        return;
      q.setClipRegion(clip, Qt::IntersectClip);
    }
    auto tag = [&](QRect area, const QImage &patch = QImage()) {
      if (tool == 7 || !opacity && !stage)
        return;
      QPainter id(&ids);
      id.setTransform(mapping);
      id.setClipRect(QRect({}, d.size));
      if (!strokeArea.isNull())
        id.setClipRegion(clip, Qt::IntersectClip);
      // Restore (7) erases the mask and never needs a legend entry.
      int idValue = tool == MatchTone ? 7 : tool;
      QColor label(idValue, idValue, idValue);
      if (!patch.isNull()) {
        QImage stamps(patch.size(), QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < patch.height(); ++y) {
          auto dest = (QRgb *)stamps.scanLine(y);
          auto src = (const QRgb *)patch.constScanLine(y);
          for (int x = 0; x < patch.width(); ++x)
            dest[x] = qAlpha(src[x]) ? label.rgb() : 0;
        }
        id.drawImage(area.topLeft(), stamps);
      } else {
        id.setPen(Qt::NoPen);
        id.setBrush(label);
        if (diameter == 1)
          id.drawRect(QRect(point, QSize(1, 1)));
        else
          drawShape(id, shape, at, diameter);
      }
    };
    if (tool == MatchTone) {
      if (toneSource.isNull() || !opacity)
        return;
      auto area = diameter == 1
                      ? QRect(point, QSize(1, 1))
                      : QRectF(at - QPointF(diameter * .5, diameter * .5),
                               QSizeF(diameter, diameter))
                            .toAlignedRect()
                            .intersected(toneSource.rect());
      if (area.isEmpty())
        return;
      auto patch = matchPatch(area, at);
      q.drawImage(area.topLeft(), patch);
      tag(area, patch);
      return;
    }
    if (tool == 6) {
      QRect area = QRectF(at - QPointF(diameter * .5, diameter * .5),
                          QSizeF(diameter, diameter))
                       .toAlignedRect()
                       .intersected(smoothSource.rect());
      if (area.isEmpty())
        return;
      auto patch = smoothPatch(area, at);
      q.drawImage(area.topLeft(), patch);
      tag(area, patch);
      return;
    }
    if (tool == 5) {
      auto stamp =
          cloneStamp(cloneSource, point, delta.toPoint(), diameter, shape);
      if (stamp.dest.isEmpty())
        return;
      q.drawImage(stamp.dest.topLeft(), stamp.patch);
      tag(stamp.dest, stamp.patch);
      return;
    }
    tag({});
    q.setBrush(color);
    if (diameter == 1)
      q.drawRect(QRect(point, QSize(1, 1)));
    else
      drawShape(q, shape, at, diameter);
  }
  void mousePressEvent(QMouseEvent *e) override {
    if (d.src.isNull()) {
      openPaths({});
      return;
    }
    if (!sampling || mouse != e->position())
      sampleOffset = {};
    start = last = mouse = e->position();
    if (tool == 2 && !picking && e->button() != Qt::MiddleButton &&
        (e->modifiers().testFlag(Qt::AltModifier) ||
         e->button() == Qt::RightButton)) {
      drag = false;
      const auto hit = brushPixel();
      const auto &image = sampleImage();
      if (image.size() == d.size && image.rect().contains(hit)) {
        if (stage)
          brushBit = 255 * image.pixelIndex(hit);
        else
          brushGray = image.constScanLine(hit.y())[hit.x()];
        brushPicked();
      }
      update();
      return;
    }
    if (tool == 5)
      sampling = e->modifiers().testFlag(Qt::AltModifier);
    handle = gripAt(start);
    initialCrop = selection;
    if (e->button() == Qt::LeftButton && !sampling && onDivider(start) &&
        (handle < 0 || handle == 4)) {
      splitting = true;
      setCursor(Qt::SplitHCursor);
      return;
    }
    auto pos = pixel(start);
    QPoint hit(qFloor(pos.x()), qFloor(pos.y()));
    if (picking && f.input.rect().contains(hit)) {
      pick(picking, f.input.constScanLine(hit.y())[hit.x()]);
      picking = 0;
      setCursor(tool ? Qt::CrossCursor : Qt::OpenHandCursor);
      return;
    }
    pan = tool == 0 || e->button() == Qt::MiddleButton;
    drag = true;
    if (pan || tool == 1)
      return;
    if (f.adjusted.size() != d.size || !f.adjusted.rect().contains(hit)) {
      drag = false;
      return;
    }
    if ((e->modifiers() & Qt::AltModifier) || e->button() == Qt::RightButton ||
        (tool == 5 && !anchored)) {
      anchor = pos;
      anchored = true;
      update();
      drag = false;
      status();
      return;
    }
    coverage = strokeBase = {};
    strokeArea = {};
    if (contiguous && tool != Bucket) {
      strokeArea = connectedArea(sampleImage(), hit, tolerance);
      if (strokeArea.isNull()) {
        drag = false;
        return;
      }
    }
    if (tool == MatchTone) {
      toneSource = f.adjusted;
      baseTone = toneSource.constScanLine(hit.y())[hit.x()];
    }
    if (tool == 6)
      smoothSource = f.adjusted;
    delta = pixelPoint(anchor) - hit;
    if (tool == 5) {
      cloneSource = stage ? f.result : f.adjusted;
      if (stage)
        cloneSource.setColorTable({qRgb(0, 0, 0), qRgb(255, 255, 255)});
    }
    snapshot();
    if (stage && (!f.marked[1] || d.signature.isEmpty()) && tool != 7)
      d.signature = d.key();
    dab(pos);
    if (tool == Bucket)
      drag = false;
    change();
  }
  void mouseMoveEvent(QMouseEvent *e) override {
    if (mouse != e->position())
      sampleOffset = {};
    mouse = e->position();
    sampling =
        (tool == 2 || tool == 5) && e->modifiers().testFlag(Qt::AltModifier);
    if (splitting) {
      auto r = visibleImage();
      if (r.width() > 0)
        splitRatio = clamp((mouse.x() - r.left()) / r.width(), 0., 1.);
      update();
      return;
    }
    static const Qt::CursorShape cursors[] = {
        Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor,
        Qt::SizeHorCursor,   Qt::SizeAllCursor, Qt::SizeHorCursor,
        Qt::SizeBDiagCursor, Qt::SizeVerCursor, Qt::SizeFDiagCursor};
    int hover = gripAt(mouse);
    if (!drag && hover >= 0 && (hover != 4 || !onDivider(mouse)))
      setCursor(cursors[hover]);
    else if (!drag)
      setCursor(sampling           ? Qt::CrossCursor
                : onDivider(mouse) ? Qt::SplitHCursor
                : tool == 5 && anchored && !picking &&
                        sampleImage().rect().contains(pixelPoint(pixel(mouse)))
                    ? Qt::BlankCursor
                : tool || picking ? Qt::CrossCursor
                                  : Qt::OpenHandCursor);
    if (drag) {
      if (pan)
        panBy(mouse - last);
      else if (tool == 1) {
        if (handle >= 0)
          adjustCrop();
        else {
          selection = QRect(pixel(start).toPoint(), pixel(mouse).toPoint())
                          .normalized()
                          .intersected(QRect({}, d.size));
          constrain();
        }
        cropAvailable(selection.isValid());
      } else {
        int n = max(1, int(ceil(QLineF(last, mouse).length() / zoom /
                                max(.5, diameter * .08))));
        for (int i = 1; i <= n; i++)
          dab(pixel(last + (mouse - last) * double(i) / n));
        change();
      }
      last = mouse;
    }
    update();
  }
  void mouseReleaseEvent(QMouseEvent *e) override {
    if ((drag || splitting) && mouse != e->position())
      mouseMoveEvent(e);
    toneSource = strokeArea = {};
    coverage = strokeBase = {};
    drag = splitting = false;
    update();
  }
  void mouseDoubleClickEvent(QMouseEvent *) override {
    if (tool == 1 && selection.isValid() && gripAt(mouse) == 4)
      cropNow();
  }
  void leaveEvent(QEvent *) override {
    sampling = false;
    update();
  }
};
struct Histogram : QWidget {
  Canvas *c;
  QSpinBox *black = nullptr, *gamma = nullptr, *white = nullptr,
           *active = nullptr;
  double offset = 0;
  Histogram(Canvas *a) : c(a) {
    setFixedHeight(84);
    setFocusPolicy(Qt::ClickFocus);
    setCursor(Qt::SizeHorCursor);
    setToolTip("Drag black, gamma or white. Use ↑ and ↓ to fine-tune after "
               "release. Double-click a handle to reset it.");
  }
  double span() const { return max(1, width() - 16); }
  double location(QSpinBox *spin) const {
    double value = spin->value();
    // The gamma marker is the input that maps to the middle output gray.
    if (spin == gamma)
      value = black->value() +
              (white->value() - black->value()) * exp2(-value / 100.);
    return 8 + span() * value / 255.;
  }
  QSpinBox *nearest(QPointF pos) const {
    if (pos.y() < 15 && abs(pos.x() - location(gamma)) <= 8)
      return gamma;
    auto best =
        pos.x() <= (location(black) + location(white)) * .5 ? black : white;
    if (pos.y() < height() - 15 &&
        abs(pos.x() - location(gamma)) < abs(pos.x() - location(best)))
      return gamma;
    return best;
  }
  void drag(double x) {
    double v = (x - offset - 8) * 255 / span();
    if (active == gamma) {
      double fraction =
          (v - black->value()) / (white->value() - black->value());
      active->setValue(qRound(-100 * log2(clamp(fraction, 0.0625, 1.0))));
    } else if (active == black)
      active->setValue(min(qRound(v), white->value() - 1));
    else
      active->setValue(max(qRound(v), black->value() + 1));
  }
  void mousePressEvent(QMouseEvent *e) override {
    if (e->button() != Qt::LeftButton)
      return;
    active = nearest(e->position());
    double startX = e->position().x();
    offset = startX - location(active);
    if (abs(offset) > 7) {
      offset = 0;
      drag(startX);
    }
    update();
  }
  void mouseMoveEvent(QMouseEvent *e) override {
    if (active)
      drag(e->position().x());
  }
  void mouseReleaseEvent(QMouseEvent *e) override {
    if (!active || e->button() != Qt::LeftButton)
      return;
    drag(e->position().x());
    auto spin = active;
    active = nullptr;
    spin->setFocus(Qt::MouseFocusReason);
    spin->selectAll();
    update();
  }
  void mouseDoubleClickEvent(QMouseEvent *e) override {
    if (e->button() != Qt::LeftButton)
      return;
    auto spin = nearest(e->position());
    spin->setValue(spin == black ? 0 : spin == white ? 255 : 100);
    spin->setFocus(Qt::MouseFocusReason);
    spin->selectAll();
  }
  void paintEvent(QPaintEvent *) override {
    QPainter q(this);
    q.fillRect(rect(), palette().base());
    auto &h = c->f.hist;
    double peak = sqrt(max(1, *max_element(h.begin(), h.end())));
    int bottom = height() - 14;
    q.setPen(QPen(palette().midlight(), span() / 255. + .5));
    for (int i = 0; i < 256; i++) {
      if (!h[i])
        continue;
      int x = qRound(8 + i * span() / 255);
      q.drawLine(x, bottom, x,
                 bottom - qRound(sqrt(h[i]) / peak * (bottom - 15)));
    }
    q.setRenderHint(QPainter::Antialiasing);
    for (auto spin : {black, gamma, white}) {
      int x = qRound(location(spin));
      int tip = spin == gamma ? 13 : bottom, dir = spin == gamma ? -1 : 1;
      q.setPen(QPen(palette().base(), active == spin ? 4 : 3));
      q.drawLine(x, 13, x, bottom);
      q.setPen(QPen(palette().highlight(), active == spin ? 2.5 : 1.5));
      q.drawLine(x, 13, x, bottom);
      q.setBrush(spin == black   ? Qt::black
                 : spin == white ? Qt::white
                                 : Qt::gray);
      q.drawPolygon(QPolygon{{x, tip},
                             {x - 5, tip + dir * 5},
                             {x - 5, tip + dir * 11},
                             {x + 5, tip + dir * 11},
                             {x + 5, tip + dir * 5}});
    }
  }
};
struct Slider : QSlider {
  int initial;
  Slider(int v) : QSlider(Qt::Horizontal), initial(v) {}
  void mouseDoubleClickEvent(QMouseEvent *) override { setValue(initial); }
};
struct Studio : QMainWindow {
  Canvas *c = new Canvas;
  Doc &d = c->d;
  Histogram *hist = new Histogram(c);
  QLabel *info = new QLabel, *notice = new QLabel;
  QComboBox *method = new QComboBox, *channel = new QComboBox;
  QTabBar *stage = new QTabBar;
  QToolBar *options = new QToolBar("Tool options");
  QLabel *toolName = new QLabel;
  QMap<int, QPair<int, int>> brushSettings;
  QSlider *graySlider = new QSlider(Qt::Horizontal);
  QToolButton *bucket = new QToolButton;
  QWidget *paletteStrip = new QWidget;
  QGridLayout *colors = new QGridLayout(paletteStrip);
  QList<QToolButton *> tones;
  void setBrushGray(QColor color) {
    if (color.isValid()) {
      c->brushGray = qGray(color.rgb());
      updateBrushColor();
    }
  }
  void updateBrushColor() {
    if (!rows.contains("Color"))
      return;
    rows["Color"]->setVisible(c->tool == 2);
    if (c->tool != 2)
      return;
    const int count = c->brushSteps();
    const int gray = c->brushValue();
    const bool palette = count <= 16;
    graySlider->setVisible(!palette);
    bucket->setVisible(!palette);
    paletteStrip->setVisible(palette);
    if (!palette) {
      QSignalBlocker blocker(graySlider);
      graySlider->setRange(0, count - 1);
      graySlider->setValue(qRound(gray * (count - 1) / 255.));
      bucket->setIcon(toolIcon(9, QColor(gray, gray, gray)));
      bucket->setToolTip(QString("Choose a color · Gray %1 of 255").arg(gray));
      return;
    }
    const int columns = count > 8 && width() < 830 ? (count + 1) / 2 : count;
    for (int i = 0; i < tones.size(); ++i) {
      auto cell = tones[i];
      cell->setVisible(i < count);
      if (i >= count)
        continue;
      int value = qRound(i * 255. / (count - 1));
      const QString name =
          c->stage ? (i ? "Paper" : "Ink") : QString("Gray %1").arg(value);
      QColor color =
          c->stage ? d.p[name].value<QColor>() : QColor(value, value, value);
      QPixmap swatch(18, 18);
      swatch.fill(Qt::white);
      QPainter p(&swatch);
      if (color.alpha() < 255)
        for (int y = 0; y < 18; y += 6)
          for (int x = 0; x < 18; x += 6)
            if ((x + y) % 12)
              p.fillRect(x, y, 6, 6, Qt::lightGray);
      p.fillRect(swatch.rect(), color);
      p.end();
      cell->setIcon(QIcon(swatch));
      cell->setFixedSize(columns > 8 || count > columns ? 19 : 23,
                         count > columns ? 18 : 23);
      cell->setIconSize(cell->size() - QSize(4, 4));
      cell->setChecked(gray == value);
      cell->setToolTip(name);
      cell->setAccessibleName(name);
      colors->addWidget(cell, i / columns, i % columns);
    }
  }
  void setupColors(QHBoxLayout *layout) {
    auto row = new QFrame;
    rows["Color"] = row;
    row->setObjectName("brushOption");
    auto line = new QHBoxLayout(row);
    line->setContentsMargins(7, 3, 4, 3);
    line->setSpacing(4);
    line->addWidget(new QLabel("Color"));
    line->addWidget(paletteStrip);
    colors->setContentsMargins(0, 0, 0, 0);
    colors->setSpacing(1);
    for (int i = 0; i < 16; ++i) {
      auto cell = new QToolButton(paletteStrip);
      cell->setCheckable(true);
      cell->setStyleSheet("QToolButton{padding:0;border:2px solid "
                          "transparent;border-radius:3px;} "
                          "QToolButton:hover{border-color:#999;} "
                          "QToolButton:checked{border-color:#69a9e8;}");
      cell->hide();
      tones.append(cell);
      connect(cell, &QToolButton::clicked, this, [this, i] {
        if (c->stage)
          c->brushBit = i * 255;
        else
          c->brushGray = qRound(i * 255. / (c->brushSteps() - 1));
        updateBrushColor();
      });
    }
    graySlider->setAccessibleName("Brush gray");
    graySlider->setMinimumWidth(42);
    graySlider->setMaximumWidth(130);
    graySlider->setStyleSheet(
        "QSlider::groove:horizontal{height:10px;border-radius:3px;"
        "background:qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 black,stop:1 "
        "white);}"
        "QSlider::sub-page:horizontal{background:transparent;}"
        "QSlider::handle:horizontal{width:6px;background:white;border:2px "
        "solid #5799e0;margin:-4px 0;}");
    connect(graySlider, &QSlider::valueChanged, this, [this](int value) {
      c->brushGray = qRound(value * 255. / (c->brushSteps() - 1));
      updateBrushColor();
    });
    bucket->setAccessibleName("Choose brush color");
    bucket->setIconSize(QSize(22, 22));
    bucket->setStyleSheet("QToolButton{padding:2px;}");
    connect(bucket, &QToolButton::clicked, this, [this] {
      int g = c->brushValue();
      setBrushGray(QColorDialog::getColor(QColor(g, g, g), this,
                                          "Brush color · converted to gray"));
    });
    line->addWidget(graySlider);
    line->addWidget(bucket);
    layout->addWidget(row);
    row->hide();
  }
  QToolButton *shapeButton = new QToolButton;
  QMap<int, Canvas::Shape> shapes;
  void setShape(Canvas::Shape shape) {
    c->shape = shape;
    auto action = shapeButton->menu()->actions().at(shape);
    action->setChecked(true);
    shapeButton->setIcon(action->icon());
    shapeButton->setToolTip("Brush shape · " + action->text());
    c->update();
  }
  QCheckBox *connected = new QCheckBox("Contiguous");
  QBoxLayout *optionGroups = nullptr;
  void showRange() {
    bool bucket = c->tool == Canvas::Bucket;
    connected->setVisible(!bucket);
    rows["Tolerance"]->setVisible(bucket || c->tool == Canvas::MatchTone ||
                                  (c->contiguous && !c->stage));
    rows["Opacity"]->setVisible(!bucket && !c->stage);
    rows["Brush"]->setVisible(!bucket);
    shapeButton->setVisible(!bucket);
    optionGroups->setDirection(width() < 870 && !bucket
                                   ? QBoxLayout::TopToBottom
                                   : QBoxLayout::LeftToRight);
  }
  void setupOptions() {
    addToolBarBreak(Qt::TopToolBarArea);
    addToolBar(Qt::TopToolBarArea, options);
    options->setMovable(false);
    options->setStyleSheet("QFrame#brushOption {background:#303030; border:1px "
                           "solid #414141; border-radius:6px;}"
                           "QFrame#brushOption QLabel {font-size:12px;}");
    options->setFloatable(false);
    auto strip = new QWidget;
    optionGroups = new QBoxLayout(QBoxLayout::LeftToRight, strip);
    optionGroups->setContentsMargins(0, 0, 0, 0);
    optionGroups->setSpacing(4);
    auto layout = new QHBoxLayout;
    optionGroups->addLayout(layout);
    layout->setContentsMargins(6, 0, 6, 0);
    layout->setSpacing(5);
    auto titleFont = toolName->font();
    titleFont.setBold(true);
    toolName->setFont(titleFont);
    toolName->setContentsMargins(0, 0, 12, 0);
    layout->addWidget(toolName);
    auto shapesMenu = new QMenu(shapeButton);
    shapeButton->setAccessibleName("Brush shape");
    shapeButton->setMenu(shapesMenu);
    shapeButton->setPopupMode(QToolButton::InstantPopup);
    shapeButton->setFixedSize(40, 28);
    auto group = new QActionGroup(shapesMenu);
    for (QString label : {"Circle", "Square", "Triangle"}) {
      auto shape = static_cast<Canvas::Shape>(group->actions().size());
      QPixmap icon(36, 36);
      icon.setDevicePixelRatio(2);
      icon.fill(Qt::transparent);
      QPainter paint(&icon);
      paint.setRenderHint(QPainter::Antialiasing);
      paint.setPen(Qt::NoPen);
      paint.setBrush(options->palette().buttonText());
      Canvas::drawShape(paint, shape, {9, 9}, 14);
      paint.end();
      auto action = shapesMenu->addAction(QIcon(icon), label);
      action->setCheckable(true);
      group->addAction(action);
      connect(action, &QAction::triggered, this,
              [this, shape] { setShape(shape); });
    }
    setShape(Canvas::Circle);
    layout->addWidget(shapeButton);
    auto option = [this, &layout](QString key, QString label, int minimum,
                                  int maximum, int *target) {
      auto row = new QFrame;
      row->setObjectName("brushOption");
      auto line = new QHBoxLayout(row);
      line->setContentsMargins(7, 3, 4, 3);
      line->setSpacing(4);
      auto slider = new Slider(*target);
      slider->setRange(minimum, maximum);
      slider->setValue(*target);
      slider->setMaximumWidth(110);
      slider->setMinimumWidth(18);
      auto number = new QSpinBox;
      number->setRange(minimum, maximum);
      number->setValue(*target);
      number->setFixedWidth(key == "Opacity" ? 58 : 50);
      number->setKeyboardTracking(false);
      if (key == "Opacity")
        number->setSuffix("%");
      number->setAccessibleName(label);
      slider->setAccessibleName(label);
      line->addWidget(new QLabel(label));
      line->addWidget(slider);
      line->addWidget(number);
      connect(slider, &QSlider::valueChanged, number, &QSpinBox::setValue);
      connect(number, &QSpinBox::valueChanged, slider, &QSlider::setValue);
      connect(number, &QSpinBox::valueChanged, this, [this, target](int n) {
        *target = n;
        c->update();
      });
      rows[key] = row;
      layout->addWidget(row);
    };
    setupColors(layout);
    option("Brush", "Size", 1, 250, &c->diameter);
    option("Opacity", "Opacity", 1, 100, &c->opacity);
    rows["Opacity"]->setToolTip("Opacity applies once per stroke. Lift and "
                                "paint again to build up the effect.");
    layout = new QHBoxLayout;
    layout->setContentsMargins(6, 0, 6, 0);
    optionGroups->addLayout(layout);
    connected->setToolTip("Limit each stroke to matching pixels connected to "
                          "its starting point.");
    layout->addWidget(connected);
    connect(connected, &QCheckBox::toggled, this, [this](bool checked) {
      c->contiguous = checked;
      showRange();
      c->update();
    });
    option("Tolerance", "Tolerance", 0, 50, &c->tolerance);
    rows["Tolerance"]->setToolTip(
        "Maximum difference from the first gray, in levels from 0 to 50. A "
        "new stroke samples a new gray.");
    layout->addStretch();
    options->addWidget(strip);
    options->hide();
  }
  QList<QAction *> toleranceActions;
  void selectTool(int i, QString name) {
    for (auto action : toleranceActions)
      action->setEnabled(i == Canvas::MatchTone);
    if (c->tool >= 2) {
      brushSettings[c->tool] = {c->diameter, c->opacity};
      shapes[c->tool] = c->shape;
    }
    setShape(shapes.value(i, Canvas::Circle));
    c->tool = i;
    c->sampling = false;
    bool grayOnly = i == 6 || i == Canvas::MatchTone || i == Canvas::Bucket;
    if (grayOnly)
      stage->setCurrentIndex(0);
    stage->setEnabled(!grayOnly);
    toolName->setText(name);
    updateBrushColor();
    auto settings = brushSettings.value(i, {24, 100});
    rows["Brush"]->findChild<QSpinBox *>()->setValue(settings.first);
    rows["Opacity"]->findChild<QSpinBox *>()->setValue(settings.second);
    showRange();
    options->setVisible(i >= 2 && !top->isHidden());
  }
  CanvasLegend *legend = new CanvasLegend(c);
  QAction *legendAction = nullptr;
  QButtonGroup *views = new QButtonGroup(this);
  QSpinBox *W = new QSpinBox, *H = new QSpinBox;
  QCheckBox *lock = new QCheckBox("Lock ratio"),
            *enabled = new QCheckBox("Apply corrections");
  QMap<QString, QSpinBox *> values;
  QMap<QString, QWidget *> rows;
  QMap<QString, QCheckBox *> checks;
  QMap<QString, QPushButton *> swatches;
  QVBoxLayout *side = new QVBoxLayout, *section = nullptr;
  QToolBar *top = new QToolBar, *left = new QToolBar;
  QScrollArea *panel = new QScrollArea;
  QFutureWatcher<Frame> worker;
  Doc active, previous;
  Frame cache;
  QTimer timer;
  int serial = 0, running = 0;
  bool sync = false, dirty = false, busy = false;
  QList<Doc> undo, redo;
  QString path, project, lastSetting;
  QElapsedTimer elapsed;
  void saveState(QString setting = {}) {
    if (!setting.isEmpty() && lastSetting == setting && elapsed.isValid() &&
        elapsed.elapsed() < 400) {
      elapsed.restart();
      return;
    }
    elapsed.start();
    lastSetting = setting;
    undo << d;
    redo.clear();
    while (undo.size() > 32)
      undo.removeFirst();
    QSet<qint64> seen;
    qsizetype bytes = 0;
    for (int i = undo.size() - 1; i >= 0; --i) {
      for (auto images : {undo.at(i).mask, undo.at(i).tools})
        for (int j = 0; j < 2; ++j) {
          auto &m = images[j];
          if (!seen.contains(m.cacheKey())) {
            seen.insert(m.cacheKey());
            bytes += m.sizeInBytes();
          }
        }
      if (bytes > 384 * 1024 * 1024 && i < undo.size() - 1) {
        undo.remove(0, i + 1);
        break;
      }
    }
  }
  void refresh() {
    if (d.src.isNull())
      return;
    bool late = c->f.marked[1] && d.signature != d.key();
    notice->setText(late ? "Final edits use earlier settings"
                    : c->f.marked[0] || c->f.marked[1]
                        ? "Manual edits present   ·   M to view"
                        : "");
    notice->setStyleSheet(late ? "color:#ffc070" : "color:#aaa");
    info->setText(QString("  %1 × %2 px     %3    %4")
                      .arg(d.size.width())
                      .arg(d.size.height())
                      .arg(methods[d.p["Method"].toInt()])
                      .arg(busy ? "Rendering…" : ""));
  }
  void changed(bool edited = true) {
    if (d.src.isNull())
      return;
    if (edited) {
      dirty = true;
      setWindowModified(true);
    }
    serial++;
    if (!timer.isActive() && !busy)
      timer.start(12);
    hist->update();
    refresh();
  }
  void launch() {
    if (busy || d.src.isNull())
      return;
    busy = true;
    active = d;
    running = serial;
    refresh();
    worker.setFuture(QtConcurrent::run(
        [a = active, b = previous, f = cache] { return ::render(a, b, f); }));
  }
  void history(bool forward) {
    auto &from = forward ? redo : undo;
    auto &to = forward ? undo : redo;
    if (from.empty())
      return;
    to << d;
    d = from.takeLast();
    lastSetting.clear();
    populate();
    changed();
  }
  void geometry() {
    c->fit = true;
    c->anchored = false;
    c->clearCrop();
    c->scaleFit();
  }
  void populate() {
    sync = true;
    W->setValue(d.size.width());
    H->setValue(d.size.height());
    for (auto k : values.keys())
      values[k]->setValue(d.p[k].toInt());
    for (auto k : checks.keys())
      checks[k]->setChecked(d.p[k].toBool());
    for (auto k : swatches.keys())
      swatches[k]->setStyleSheet(
          "background:" + d.p[k].value<QColor>().name(QColor::HexArgb) +
          ";border:1px solid #888");
    channel->setCurrentIndex(d.p["Channel"].toInt());
    method->setCurrentIndex(d.p["Method"].toInt());
    enabled->setText(c->stage ? "Apply after-dither edits"
                              : "Apply pre-dither edits");
    enabled->setChecked(d.enabled[c->stage]);
    sync = false;
    updateBrushColor();
    visibility();
    c->scaleFit();
  }
  void visibility() {
    int i = method->currentIndex();
    bool diffusion = i == 1 || (i >= 6 && i <= 14);
    rows["Serpentine"]->setVisible(diffusion);
    rows["Size"]->setVisible(!diffusion && i != 22 && i != 27);
    rows["Angle"]->setVisible(i >= 15 && i <= 21);
    rows["Strength"]->setVisible(i != 22);
    for (auto k : {"Red", "Green", "Blue"})
      rows[k]->setVisible(channel->currentIndex() == 5);
  }
  void set(QString key, int n) {
    if (sync || d.p[key].toInt() == n)
      return;
    saveState(key);
    d.p[key] = n;
    if (key == "Tones")
      updateBrushColor();
    if (key == "Method") {
      if (n >= 15 && n <= 21) {
        d.p["Size"] = 8;
        d.p["Angle"] = n == 20 ? 45 : 0;
      } else if (d.p["Size"].toInt() == 8)
        d.p["Size"] = 1;
    }
    if (key == "Black" && n >= d.p["White"].toInt())
      d.p["White"] = n + 1;
    if (key == "White" && n <= d.p["Black"].toInt())
      d.p["Black"] = n - 1;
    if (key == "Method" || key == "Channel" || key == "Black" || key == "White")
      populate();
    changed();
  }
  void group(QString title, bool expanded) {
    auto b = new QToolButton;
    b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    b->setText(title);
    b->setCheckable(true);
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    b->setFixedHeight(31);
    b->setStyleSheet("font-weight:600;text-align:left;background:#353535;"
                     "border:0;padding-left:5px");
    auto box = new QWidget;
    section = new QVBoxLayout(box);
    section->setContentsMargins(10, 7, 10, 10);
    section->setSpacing(5);
    side->addWidget(b);
    side->addWidget(box);
    connect(b, &QToolButton::toggled, this, [=](bool on) {
      box->setVisible(on);
      b->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
    });
    b->setChecked(!expanded);
    b->setChecked(expanded);
  }
  QPushButton *button(QBoxLayout *l, QString name, function<void()> fn) {
    auto b = new QPushButton(name);
    l->addWidget(b);
    connect(b, &QPushButton::clicked, this, fn);
    return b;
  }
  QHBoxLayout *line() {
    auto l = new QHBoxLayout;
    section->addLayout(l);
    return l;
  }
  void slider(QString key, int lo, int hi, int *local = nullptr,
              QString label = {}) {
    auto row = new QWidget;
    auto l = new QHBoxLayout(row);
    l->setContentsMargins(0, 0, 0, 0);
    auto text = new QLabel(label.isEmpty() ? key : label);
    text->setFixedWidth(79);
    l->addWidget(text);
    int init = local ? *local : d.p[key].toInt();
    auto s = new Slider(init);
    s->setRange(lo, hi);
    s->setValue(init);
    l->addWidget(s, 1);
    auto n = new QSpinBox;
    n->setRange(lo, hi);
    n->setValue(init);
    n->setFixedWidth(58);
    n->setKeyboardTracking(false);
    l->addWidget(n);
    connect(s, &QSlider::valueChanged, n, &QSpinBox::setValue);
    connect(n, &QSpinBox::valueChanged, s, &QSlider::setValue);
    connect(n, &QSpinBox::valueChanged, this, [this, key, local](int v) {
      if (local)
        *local = v;
      else
        set(key, v);
    });
    if (!local)
      values[key] = n;
    rows[key] = row;
    section->addWidget(row);
  }
  void check(QString key, QString label) {
    auto b = new QCheckBox(label);
    checks[key] = b;
    rows[key] = b;
    section->addWidget(b);
    connect(b, &QCheckBox::toggled, this,
            [this, key](bool on) { set(key, on); });
  }
  void controls() {
    auto body = new QWidget;
    body->setLayout(side);
    side->setContentsMargins(0, 0, 0, 0);
    side->setSpacing(2);
    panel->setWidgetResizable(true);
    panel->setWidget(body);
    panel->setMinimumWidth(282);
    panel->setMaximumWidth(460);
    panel->setFrameShape(QFrame::NoFrame);
    group("Image", false);
    slider("PixelationPercent", 0, 100, nullptr, "Pixelation");
    values["PixelationPercent"]->setSuffix("%");
    rows["PixelationPercent"]->setToolTip(
        "100% samples at half width and height before dithering. Output "
        "dimensions stay the same.");
    auto l = line();
    for (auto n : {W, H}) {
      n->setRange(1, 32000);
      n->setSuffix(" px");
      l->addWidget(n);
      connect(n, &QSpinBox::editingFinished, this, [this, n] {
        if (!lock->isChecked())
          return;
        double ratio = double(d.size.width()) / d.size.height();
        if (n == W)
          H->setValue(round(W->value() / ratio));
        else
          W->setValue(round(H->value() * ratio));
      });
    }
    lock->setChecked(true);
    l = line();
    l->addWidget(lock);
    button(l, "Resize", [this] {
      if (1LL * W->value() * H->value() > 64000000) {
        error("Maximum output is 64 megapixels.");
        return;
      }
      saveState();
      d.size = {W->value(), H->value()};
      geometry();
      changed();
    });
    auto ratios = new QComboBox;
    ratios->addItems({"Free crop", "Square", "4 : 3", "3 : 2", "16 : 9",
                      "3 : 4", "2 : 3", "9 : 16"});
    section->addWidget(ratios);
    connect(ratios, &QComboBox::currentIndexChanged, this, [this](int i) {
      double r[] = {0, 1, 4. / 3, 1.5, 16. / 9, .75, 2. / 3, 9. / 16};
      c->aspect = r[i];
      c->constrain();
      c->update();
    });
    l = line();
    auto applyCrop = button(l, "Crop", [this] { crop(); });
    applyCrop->setObjectName("applyCrop");
    applyCrop->setStyleSheet(R"(
      QPushButton:disabled { background:#363636; color:#888; }
      QPushButton:enabled { background:#69a9e8; color:#101820; }
      QPushButton:enabled:hover { background:#86bdf4; }
      QPushButton:enabled:pressed { background:#508dcc; }
    )");
    applyCrop->setEnabled(false);
    c->cropAvailable = [applyCrop](bool valid) {
      applyCrop->setEnabled(valid);
    };
    button(l, "Reset", [this] {
      saveState();
      d.crop = d.src.rect();
      d.size = d.turn % 2 ? d.crop.size().transposed() : d.crop.size();
      geometry();
      populate();
      changed();
    });
    l = line();
    button(l, "Rotate 90°", [this] {
      saveState();
      d.turn = (d.turn + 1) % 4;
      d.size.transpose();
      geometry();
      populate();
      changed();
    });
    for (int i : {0, 1})
      button(l, i ? "Flip V" : "Flip H", [this, i] {
        saveState();
        bool &b = (i ^ (d.turn % 2)) ? d.flipY : d.flipX;
        b = !b;
        geometry();
        changed();
      });
    channel->addItems(
        {"Luminance", "Average", "Red", "Green", "Blue", "RGB mixer"});
    section->addWidget(channel);
    connect(channel, &QComboBox::currentIndexChanged, this,
            [this](int i) { set("Channel", i); });
    for (auto k : {"Red", "Green", "Blue"})
      slider(k, 0, 150);
    check("Invert", "Invert grayscale");
    checks["Invert"]->setToolTip("Reverse light and dark after levels, before "
                                 "texture cleanup and dithering.");
    group("Levels", true);
    section->addWidget(hist);
    l = line();
    auto level = [this, l](QString key, int low, int high) {
      auto column = new QVBoxLayout;
      column->setSpacing(2);
      auto label = new QLabel(key == "Gamma" ? "Gamma %" : key);
      auto font = label->font();
      font.setPointSizeF(font.pointSizeF() * .9);
      label->setFont(font);
      auto spin = new QSpinBox;
      spin->setRange(low, high);
      spin->setValue(d.p[key].toInt());
      spin->setKeyboardTracking(false);
      spin->setAccessibleName(label->text());
      label->setBuddy(spin);
      auto heading = new QHBoxLayout;
      heading->setSpacing(3);
      if (key != "Gamma") {
        auto pick = new QToolButton;
        pick->setFixedSize(20, 20);
        pick->setStyleSheet("QToolButton { padding: 0; }");
        pick->setAutoRaise(true);
        pick->setFocusPolicy(Qt::ClickFocus);
        pick->setAccessibleName("Pick " + key.toLower());
        pick->setToolTip(pick->accessibleName() + " point from the image");
        QPixmap icon(32, 32);
        icon.fill(Qt::transparent);
        icon.setDevicePixelRatio(2);
        QPainter painter(&icon);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(pick->palette().buttonText(), 1.4));
        painter.translate(8, 8);
        painter.drawEllipse(QPointF(), 4.5, 4.5);
        for (int i = 0; i < 4; i++) {
          painter.drawLine(0, -7, 0, -2);
          painter.rotate(90);
        }
        painter.end();
        pick->setIcon(QIcon(icon));
        pick->setIconSize({16, 16});
        connect(pick, &QToolButton::clicked, this, [this, key] {
          c->picking = key == "Black" ? 1 : 2;
          c->setCursor(Qt::CrossCursor);
          c->update();
          statusBar()->showMessage("Click a pixel to set the " + key.toLower() +
                                       " point. Escape cancels.",
                                   4500);
        });
        heading->addWidget(pick);
      }
      heading->addWidget(label);
      heading->addStretch();
      column->addLayout(heading);
      column->addWidget(spin);
      l->addLayout(column, 1);
      values[key] = spin;
      connect(spin, &QSpinBox::valueChanged, this,
              [this, key](int v) { set(key, v); });
      return spin;
    };
    hist->black = level("Black", 0, 254);
    hist->gamma = level("Gamma", 10, 400);
    hist->white = level("White", 1, 255);
    l = line();
    button(l, "Auto", [this] {
      int a = 0, b = 255, n = d.size.width() * d.size.height() / 200;
      auto h = c->f.hist;
      int sum = 0;
      while (a < 254 && (sum += h[a]) <= n)
        a++;
      sum = 0;
      while (b > a + 1 && (sum += h[b]) <= n)
        b--;
      saveState();
      d.p["Black"] = a;
      d.p["White"] = b;
      populate();
      changed();
    });
    button(l, "Reset", [this] {
      saveState();
      for (auto k : {"Black", "White", "Gamma"})
        d.p[k] = defaults()[k];
      populate();
      changed();
    });
    c->pick = [this](int i, int v) {
      set(i == 1 ? "Black" : "White", i == 1 ? min(254, v) : max(1, v));
    };
    group("Tone", false);
    auto tabs = new QTabWidget;
    tabs->setObjectName("toneTabs");
    auto easy = new QWidget;
    auto advanced = new QWidget;
    tabs->addTab(easy, "Easy");
    tabs->addTab(advanced, "Advanced");
    section->addWidget(tabs);
    section = new QVBoxLayout(advanced);
    section->setContentsMargins(4, 6, 4, 6);
    section->setSpacing(5);
    slider("Low", 0, 255, nullptr, "Output low");
    slider("High", 0, 255, nullptr, "Output high");

    slider("Shadows", 0, 120);
    slider("Highlights", 0, 120);
    auto simple = new QVBoxLayout(easy);
    simple->setContentsMargins(7, 7, 7, 7);
    simple->addWidget(new QLabel("Output range"));
    simple->addWidget(new ToneRange(values["Low"], values["High"], false));
    simple->addWidget(new QLabel("Clean shadows and highlights"));
    simple->addWidget(
        new ToneRange(values["Shadows"], values["Highlights"], true));
    simple->addStretch();
    group("Texture", false);
    slider("Smooth", 0, 5);
    slider("Edge", 0, 5, nullptr, "Edge aware");
    check("Median", "Despeckle");
    group("Dither", true);
    method->setFocusPolicy(Qt::StrongFocus);
    method->setAccessibleName("Dither pattern");
    // Wait for the popup to finish restoring focus on macOS.
    connect(
        method, &QComboBox::activated, method,
        [this] {
          if (!QApplication::activePopupWidget() &&
              !QApplication::activeModalWidget())
            method->setFocus(Qt::OtherFocusReason);
        },
        Qt::QueuedConnection);
    method->addItems(methods);
    section->addWidget(method);
    connect(method, &QComboBox::currentIndexChanged, this,
            [this](int i) { set("Method", i); });
    button(section, "Compare patterns…", [this] { browse(); });
    slider("Size", 1, 48);
    slider("Angle", -90, 90);
    slider("Strength", 0, 100, nullptr, "Strength %");
    slider("Threshold", 1, 255);
    check("Serpentine", "Serpentine scan");
    group("Cleanup", false);
    stage->addTab("Before dithering");
    stage->addTab("After dithering");
    stage->setTabToolTip(0, "Paint or restore grayscale corrections before the "
                            "dither pattern is generated.");
    stage->setTabToolTip(1, "Paint or restore individual black and white "
                            "pixels in the final pattern.");
    stage->setExpanding(true);
    stage->setUsesScrollButtons(false);
    stage->setStyleSheet(
        "QTabBar::tab {padding:5px 3px; "
        "background:palette(button);color:palette(button-text);} "
        "QTabBar::tab:selected{background:palette(highlight);color:palette("
        "highlighted-text);}");
    section->addWidget(stage);
    connect(stage, &QTabBar::currentChanged, this, [this](int i) {
      c->stage = i;
      c->anchored = false;
      populate();
      showRange();
    });

    section->addWidget(enabled);
    connect(enabled, &QCheckBox::toggled, this, [this](bool on) {
      if (!sync) {
        saveState();
        d.enabled[c->stage] = on;
        changed();
      }
    });
    button(section, "Clear selected corrections", [this] {
      saveState();
      d.mask[c->stage] = {};
      d.tools[c->stage] = {};
      if (c->stage)
        d.signature.clear();
      changed();
    });
    group("Output", false);
    slider("Tones", 2, 256, nullptr, "Gray levels");
    rows["Tones"]->setToolTip(
        "Limit gray shades before dithering. Full keeps all 256 shades.");
    auto choices = [this](QString key, QStringList names, QList<int> options) {
      auto row = new QHBoxLayout;
      row->setSpacing(2);
      section->addLayout(row);
      auto spin = values[key];
      for (int i = 0; i < names.size(); ++i) {
        int v = options[i];
        auto b = button(row, names[i], [spin, v] { spin->setValue(v); });
        b->setStyleSheet("QPushButton{padding:5px 3px;} "
                         "QPushButton:checked{background:palette(highlight);"
                         "color:palette(highlighted-text);}");
        b->setCheckable(true);
        b->setChecked(spin->value() == v);
        connect(b, &QPushButton::clicked, b, [b] { b->setChecked(true); });
        connect(spin, &QSpinBox::valueChanged, b,
                [b, v](int n) { b->setChecked(n == v); });
      }
    };
    choices("Tones", {"2", "4", "8", "16", "Full"}, {2, 4, 8, 16, 256});

    l = line();
    for (QString key : {"Ink", "Paper"}) {
      l->addWidget(new QLabel(key));
      swatches[key] = button(l, "   ", [this, key] {
        auto color = QColorDialog::getColor(d.p[key].value<QColor>(), this, key,
                                            QColorDialog::ShowAlphaChannel);
        if (color.isValid()) {
          saveState();
          d.p[key] = color;
          populate();
          changed();
        }
      });
    }
    button(section, "Copy to clipboard", [this] {
      if (ready())
        QApplication::clipboard()->setImage(c->f.result);
    });
    side->addStretch();
  }
  void error(QString s) { QMessageBox::warning(this, "DitherStudio", s); }
  bool ready() {
    if (d.src.isNull())
      return false;
    if (timer.isActive() || busy) {
      error("The preview is still rendering. Try again when it finishes.");
      return false;
    }
    return true;
  }
  void crop() {
    if (!c->selection.isValid())
      return;
    saveState();
    auto r = c->selection;
    d.crop =
        d.transform().inverted().mapRect(QRectF(r)).toAlignedRect().intersected(
            d.crop);
    d.size = r.size();
    geometry();
    populate();
    changed();
  }
  void browse() {
    if (!ready())
      return;
    QDialog dialog(this);
    dialog.setWindowTitle("Compare patterns");
    dialog.resize(740, 540);
    auto layout = new QVBoxLayout(&dialog);
    auto list = new PatternGrid;
    list->setItemDelegate(new PatternTile(list));
    layout->addWidget(list, 1);
    auto fav = QSettings().value("favorites").toStringList();
    auto center = c->pixel(c->rect().center()).toPoint();
    auto src = c->f.adjusted;
    QSize sample = src.size().boundedTo(QSize(348, 110));
    QRect area(QPoint(clamp(center.x() - sample.width() / 2, 0,
                            src.width() - sample.width()),
                      clamp(center.y() - sample.height() / 2, 0,
                            src.height() - sample.height())),
               sample);
    auto patch = src.copy(area);
    for (bool first : {true, false})
      for (int i = 0; i < methods.size(); i++) {
        auto s = methods[i];
        if (fav.contains(s) != first)
          continue;
        auto p = d.p;
        p["Method"] = i;
        if (i >= 15 && i <= 21 && i != method->currentIndex()) {
          p["Size"] = 8;
          p["Angle"] = i == 20 ? 45 : 0;
        }
        auto item = new QListWidgetItem(s, list);
        item->setData(Qt::UserRole, i);
        item->setData(Qt::UserRole + 1, first);
        item->setData(Qt::UserRole + 2, colorize(dither(patch, p), p));
        item->setToolTip(
            s + " — Click the star or press Space to toggle favorite.");
      }
    auto bar = new QHBoxLayout;
    layout->addLayout(bar);
    auto cancel = button(bar, "Cancel", [&dialog] { dialog.reject(); });
    cancel->setAutoDefault(false);
    auto filter = new QCheckBox("Show favorites");
    bar->addWidget(filter);
    bar->addStretch();
    auto select = button(bar, "Select", [&dialog] { dialog.accept(); });
    select->setDefault(true);
    auto refilter = [list, filter, select] {
      int first = -1;
      for (int i = 0; i < list->count(); ++i) {
        bool hide = filter->isChecked() &&
                    !list->item(i)->data(Qt::UserRole + 1).toBool();
        list->setRowHidden(i, hide);
        if (!hide && first < 0)
          first = i;
      }
      list->setCurrentRow(first);
      select->setEnabled(first >= 0);
      list->scrollToTop();
      list->viewport()->update();
    };
    list->favorite = [list, filter, refilter, &fav](QListWidgetItem *item) {
      if (item->isHidden())
        return;
      auto name = item->text();
      if (!fav.removeAll(name))
        fav << name;
      QSettings().setValue("favorites", fav);
      item->setData(Qt::UserRole + 1, fav.contains(name));
      if (filter->isChecked())
        refilter();
    };
    connect(filter, &QCheckBox::toggled, &dialog, refilter);
    connect(list, &QListWidget::itemActivated, &dialog, &QDialog::accept);
    refilter();
    list->setFocus();
    if (dialog.exec() && list->currentItem())
      method->setCurrentIndex(list->currentItem()->data(Qt::UserRole).toInt());
  }
  static QList<Studio *> windows() {
    QList<Studio *> result;
    for (auto widget : QApplication::topLevelWidgets())
      if (auto w = dynamic_cast<Studio *>(widget); w && w->isVisible())
        result << w;
    return result;
  }
  static Studio *newWindow() {
    auto w = new Studio;
    w->setAttribute(Qt::WA_DeleteOnClose);
    return w;
  }
  QString documentName() const {
    return d.src.isNull()
               ? "Untitled"
               : QFileInfo(project.isEmpty() ? path : project).fileName();
  }
  void focusWindow() {
    if (isMinimized())
      showNormal();
    raise();
    activateWindow();
  }
  static Studio *projectWindow(const QString &file) {
    for (auto w : windows())
      if (!w->project.isEmpty() && QFileInfo(w->project) == QFileInfo(file))
        return w;
    return nullptr;
  }
  void openDocuments(QStringList files = {}) {
    if (files.isEmpty())
      files = QFileDialog::getOpenFileNames(
          this, "Open images or projects", {},
          "Images & projects (*.png *.jpg *.jpeg *.bmp *.webp *.dstudio);;All "
          "files (*)");
    for (const auto &file : files) {
      if (file.isEmpty())
        continue;
      if (auto existing = projectWindow(file)) {
        existing->focusWindow();
        continue;
      }
      auto target = d.src.isNull() ? this : newWindow();
      target->load(file);
      if (target == this)
        continue;
      if (target->d.src.isNull()) {
        target->deleteLater();
        continue;
      }
      target->resize(size());
      target->show();
    }
  }
  void closeEvent(QCloseEvent *e) override {
    if (!dirty) {
      e->accept();
      return;
    }
    auto answer = QMessageBox::question(
        this, "Unsaved edits",
        tr("Save changes to “%1” before closing?").arg(documentName()),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
        QMessageBox::Save);
    if (answer == QMessageBox::Save)
      save();
    if (answer == QMessageBox::Discard || !dirty)
      e->accept();
    else
      e->ignore();
  }
  void rememberProject(QString name) {
    if (qApp->arguments().contains("--test"))
      return;
    name = QFileInfo(name).absoluteFilePath();
    QSettings settings;
    auto paths = settings.value("recentProjects").toStringList();
    paths.removeAll(name);
    paths.prepend(name);
    settings.setValue("recentProjects", paths.mid(0, 10));
  }
  void recentProjects(const QStringList &paths) {
    QDialog dialog(this);
    dialog.setWindowTitle("Recent Projects");
    auto layout = new QVBoxLayout(&dialog);
    auto list = new QListWidget;
    layout->addWidget(list);
    list->setIconSize({96, 72});
    list->setTextElideMode(Qt::ElideMiddle);
    for (const auto &name : paths) {
      QFile input(name);
      if (!input.open(QIODevice::ReadOnly))
        continue;
      auto image = Preview::read(input);
      if (image.isNull())
        continue;
      QFileInfo info(name);
      auto item = new QListWidgetItem(
          QIcon(QPixmap::fromImage(image)),
          info.fileName() + "\n" + info.absolutePath(), list);
      item->setToolTip(name);
      item->setData(Qt::UserRole, name);
      item->setSizeHint({320, 80});
    }
    auto buttons =
        new QDialogButtonBox(QDialogButtonBox::Open | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    auto clear = buttons->addButton("Clear List", QDialogButtonBox::ResetRole);
    connect(clear, &QPushButton::clicked, &dialog, [&] {
      QSettings().remove("recentProjects");
      dialog.reject();
    });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(list, &QListWidget::itemActivated, &dialog, &QDialog::accept);
    if (list->count())
      list->setCurrentRow(0);
    else {
      buttons->button(QDialogButtonBox::Open)->setEnabled(false);
      delete layout->replaceWidget(list,
                                   new QLabel("No recent projects available."));
      list->hide();
    }
    dialog.resize(530, list->count() ? 460 : 120);
    if (dialog.exec() && list->currentItem())
      openDocuments({list->currentItem()->data(Qt::UserRole).toString()});
  }
  bool writeProject(QString name) {
    QSaveFile file(name);
    if (!file.open(QIODevice::WriteOnly))
      return false;
    auto result =
        busy || timer.isActive() || running != serial || c->f.result.isNull()
            ? ::render(d).result
            : c->f.result;
    if (!Preview::write(file, result))
      return false;
    QDataStream s(&file);
    s.setVersion(QDataStream::Qt_6_0);
    s << d.src << d.crop << d.size << d.turn << d.flipX << d.flipY << d.p
      << d.mask[0] << d.mask[1] << d.enabled[0] << d.enabled[1] << d.signature
      << d.tools[0] << d.tools[1];
    return s.status() == QDataStream::Ok && file.commit();
  }
  void save(bool as = false) {
    if (d.src.isNull())
      return;
    QString file = as ? QString() : project;
    if (file.isEmpty())
      file = QFileDialog::getSaveFileName(
          this, "Save editable project",
          QFileInfo(path).absolutePath() + "/" +
              QFileInfo(path).completeBaseName() + ".dstudio",
          "DitherStudio (*.dstudio)");
    if (file.isEmpty())
      return;
    if (!file.endsWith(".dstudio"))
      file += ".dstudio";
    if (auto owner = projectWindow(file); owner && owner != this) {
      error("That project is open in another window. Choose a different "
            "filename.");
      return;
    }
    if (!writeProject(file)) {
      error("Could not write project.");
      return;
    }
    rememberProject(file);
    project = file;
    dirty = false;
    setWindowModified(false);
    setWindowTitle(QFileInfo(file).fileName() + "[*] — DitherStudio");
  }
  void load(const QString &file) {
    Doc a;
    bool native = file.endsWith(".dstudio");
    if (native) {
      QFile in(file);
      if (!in.open(QIODevice::ReadOnly)) {
        error(in.errorString());
        return;
      }
      QDataStream s(&in);
      s.setVersion(QDataStream::Qt_6_0);
      if (Preview::read(in).isNull()) {
        error("Unsupported project format or invalid project preview.");
        return;
      }
      s >> a.src >> a.crop >> a.size >> a.turn >> a.flipX >> a.flipY >> a.p >>
          a.mask[0] >> a.mask[1] >> a.enabled[0] >> a.enabled[1] >> a.signature;
      {
        s >> a.tools[0] >> a.tools[1];
        for (auto &ids : a.tools)
          if (!ids.isNull())
            ids = ids.convertToFormat(QImage::Format_Grayscale8);
      }

      if (s.status() != QDataStream::Ok || a.p.keys() != defaults().keys() ||
          !a.src.rect().contains(a.crop) || a.size.isEmpty() ||
          unsigned(a.p["Method"].toInt()) >= methods.size()) {
        error("Invalid project.");
        return;
      }
      for (auto &m : a.mask)
        if (!m.isNull())
          m = m.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    } else {
      QImageReader reader(file);
      reader.setAutoTransform(true);
      QImage im = reader.read();
      if (im.isNull() && file.endsWith(".webp", Qt::CaseInsensitive)) {
        QFile in(file);
        if (!in.open(QIODevice::ReadOnly)) {
          error(in.errorString());
          return;
        }
        auto bytes = in.readAll();
        int w, h;
        auto data = WebPDecodeRGBA((uchar *)bytes.data(), bytes.size(), &w, &h);
        if (data) {
          im = QImage(data, w, h, QImage::Format_RGBA8888).copy();
          WebPFree(data);
        }
      }
      if (im.isNull()) {
        error(reader.errorString());
        return;
      }
      if (im.colorSpace().isValid())
        im.convertToColorSpace(QColorSpace::SRgb);
      a.src = QImage(im.size(), QImage::Format_RGB32);
      a.src.fill(Qt::white);
      QPainter(&a.src).drawImage(0, 0, im);
      a.crop = a.src.rect();
      a.size = a.src.size();
      a.p = defaults();
    }
    if (a.src.isNull() || 1LL * a.size.width() * a.size.height() > 64000000 ||
        max(a.size.width(), a.size.height()) > 32000) {
      error("Image exceeds the output size limit.");
      return;
    }
    path = file;
    if (native)
      rememberProject(file);
    project = native ? file : QString();
    d = a;
    undo.clear();
    redo.clear();
    dirty = false;
    c->f = {};
    setWindowModified(false);
    setWindowTitle(QFileInfo(file).fileName() + "[*] — DitherStudio");
    panel->setEnabled(true);
    geometry();
    populate();
    changed(false);
  }
  bool output(QString file, int format) {
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly))
      return false;
    auto a = c->f.result;
    if (format == 2) {
      auto rgb = a.convertToFormat(QImage::Format_RGBA8888);
      uint8_t *data = nullptr;
      auto n = WebPEncodeLosslessRGBA(rgb.constBits(), rgb.width(),
                                      rgb.height(), rgb.bytesPerLine(), &data);
      bool ok = n && out.write((char *)data, n) == qint64(n);
      WebPFree(data);
      if (!ok)
        return false;
    } else {
      if (format == 1) {
        QImage mono(a.size(), QImage::Format_Mono);
        mono.setColorTable(a.colorTable());
        mono.fill(0);
        for (int y = 0; y < a.height(); y++) {
          auto src = a.constScanLine(y);
          auto dst = mono.scanLine(y);
          for (int x = 0; x < a.width(); x++)
            dst[x / 8] |= src[x] << (7 - x % 8);
        }
        a = mono;
      }
      if (!a.save(&out, "PNG"))
        return false;
    }
    return out.commit();
  }
  void exportImage() {
    if (!ready())
      return;
    QStringList filters = {"1-bit PNG (*.png)", "Indexed PNG (*.png)",
                           "Lossless WebP (*.webp)"};
    QString chosen = filters.first();
    auto file = QFileDialog::getSaveFileName(
        this, "Export image",
        QFileInfo(path).absolutePath() + "/" +
            QFileInfo(path).completeBaseName() + "-dither",
        filters.join(";;"), &chosen);
    if (file.isEmpty())
      return;
    int i = filters.indexOf(chosen);
    QString ext = i == 2 ? ".webp" : ".png";
    if (!file.endsWith(ext, Qt::CaseInsensitive))
      file += ext;
    if (!output(file, i == 0 ? 1 : i == 1 ? 0 : 2))
      error("Export failed.");
    else
      statusBar()->showMessage(
          "Exported " + file + "   ·   " +
              QLocale().formattedDataSize(QFileInfo(file).size()),
          8000);
  }
  void preset(bool save) {
    if (d.src.isNull())
      return;
    QSettings s;
    s.beginGroup("presets");
    bool ok;
    auto name = save ? QInputDialog::getText(this, "Save preset", "Name",
                                             QLineEdit::Normal, {}, &ok)
                     : QInputDialog::getItem(this, "Apply preset", "Preset",
                                             s.childKeys(), 0, false, &ok);
    if (!ok || name.trimmed().isEmpty())
      return;
    if (save)
      s.setValue(name, d.p);
    else {
      saveState();
      d.p = s.value(name).toMap();
      upgradePixelation(d.p);
      populate();
      changed();
    }
  }
  QAction *panelsAction = nullptr, *editsAction = nullptr;
  QList<QAction *> optionalTools;
  void resizeEvent(QResizeEvent *ev) override {
    QMainWindow::resizeEvent(ev);
    if (optionGroups && (ev->oldSize().width() < 870) != (width() < 870))
      showRange();
    if ((ev->oldSize().width() < 830) != (width() < 830))
      updateBrushColor();
    if (optionalTools.isEmpty())
      return;
    // Remove whole toolbar controls in priority order. Menu actions stay live.
    int available = width() - 34, needed = 0;
    for (auto a : top->actions()) {
      auto w = top->widgetForAction(a);
      if (w)
        needed += w->sizeHint().width() + 4;
    }
    for (auto a : optionalTools) {
      bool hide = needed > available;
      a->setVisible(!hide);
      if (hide)
        needed -= top->widgetForAction(a)->sizeHint().width() + 4;
    }
  }
  bool eventFilter(QObject *obj, QEvent *e) override {
    if (obj == this && e->type() == QEvent::WindowDeactivate &&
        (c->peek || c->sampling)) {
      c->peek = c->sampling = false;
      c->update();
    }
    if (e->type() != QEvent::KeyPress && e->type() != QEvent::KeyRelease)
      return false;
    auto widget = qobject_cast<QWidget *>(obj);
    if (!widget || widget->window() != this ||
        QApplication::activeModalWidget() || QApplication::activePopupWidget())
      return false;
    auto k = static_cast<QKeyEvent *>(e);
    if (k->key() == Qt::Key_Alt && (c->tool == 2 || c->tool == 5) &&
        !k->isAutoRepeat()) {
      c->sampling = e->type() == QEvent::KeyPress;
      c->sampleOffset = {};
      if (!c->drag && c->underMouse())
        c->setCursor(!c->sampling && c->onDivider(c->mouse) ? Qt::SplitHCursor
                     : !c->sampling && c->tool == 5 && c->anchored
                         ? Qt::BlankCursor
                         : Qt::CrossCursor);
      c->update();
    }
    if (e->type() == QEvent::KeyPress && c->tool == 2 && c->sampling &&
        !c->drag && !c->picking && k->modifiers() == Qt::AltModifier &&
        (c->underMouse() || widget == c) && c->nudgeSample(k->key()))
      return true;
    if (k->key() == Qt::Key_Space && c->peek) {
      if (e->type() == QEvent::KeyRelease && !k->isAutoRepeat()) {
        c->peek = false;
        c->update();
      }
      return true;
    }
    if (e->type() != QEvent::KeyPress ||
        (d.src.isNull() && k->key() != Qt::Key_F))
      return false;
    if (widget == method && k->modifiers() == Qt::NoModifier &&
        (k->key() == Qt::Key_Up || k->key() == Qt::Key_Down)) {
      int step = k->key() == Qt::Key_Up ? -1 : 1;
      method->setCurrentIndex(
          qBound(0, method->currentIndex() + step, method->count() - 1));
      return true;
    }
    if (k->modifiers() == Qt::ShiftModifier &&
        (k->key() == Qt::Key_Up || k->key() == Qt::Key_Down)) {
      int sign = k->key() == Qt::Key_Up ? 1 : -1;
      auto spin = qobject_cast<QSpinBox *>(widget);
      if (!spin)
        spin = qobject_cast<QSpinBox *>(widget->parentWidget());
      if (spin) {
        spin->stepBy(sign * (spin->maximum() - spin->minimum() < 10 ? 2 : 10));
        return true;
      }
      if (auto slider = dynamic_cast<Slider *>(widget)) {
        slider->setValue(
            slider->value() +
            sign * (slider->maximum() - slider->minimum() < 10 ? 2 : 10));
        return true;
      }
    }
    // An editor may ignore a shortcut key and let the same event bubble to its
    // parent.
    auto focus = QApplication::focusWidget();
    if (focus && widget->isAncestorOf(focus))
      widget = focus;
    if (qobject_cast<QLineEdit *>(widget) ||
        qobject_cast<QAbstractSpinBox *>(widget) ||
        qobject_cast<QTextEdit *>(widget) ||
        qobject_cast<QPlainTextEdit *>(widget))
      return false;
    if (c->tool == Canvas::MatchTone && k->modifiers() == Qt::ShiftModifier) {
      // Qt may report the shifted symbol instead of the physical bracket.
      bool left =
          k->key() == Qt::Key_BracketLeft || k->key() == Qt::Key_BraceLeft;
      bool right =
          k->key() == Qt::Key_BracketRight || k->key() == Qt::Key_BraceRight;
      if (left || right) {
        toleranceActions.at(left ? 0 : 1)->trigger();
        return true;
      }
    }
    if (k->modifiers() != Qt::NoModifier)
      return false;
    if (k->key() == Qt::Key_P) {
      if (!k->isAutoRepeat())
        browse();
      return true;
    }
    if (k->key() == Qt::Key_M) {
      if (!k->isAutoRepeat())
        editsAction->trigger();
      return true;
    }
    if (k->key() == Qt::Key_F) {
      if (!k->isAutoRepeat()) {
        panelsAction->trigger();
      }
      return true;
    }
    if (k->key() == Qt::Key_Space) {
      if (!k->isAutoRepeat()) {
        c->peek = true;
        c->update();
      }
      return true;
    }
    if (c->tool != Canvas::Bucket &&
        (k->key() == Qt::Key_BracketLeft || k->key() == Qt::Key_BracketRight)) {
      auto brush = rows["Brush"]->findChild<QSpinBox *>();
      brush->stepBy(k->key() == Qt::Key_BracketLeft ? -1 : 1);
      c->update();
      return true;
    }
    return false;
  }
  ~Studio() override { qApp->removeEventFilter(this); }
  Studio() {
    resize(1180, 800);
    setWindowTitle("DitherStudio");
    d.p = defaults();
    auto split = new QSplitter;
    split->addWidget(c);
    split->addWidget(panel);
    split->setStretchFactor(0, 1);
    split->setSizes({870, 300});
    setCentralWidget(split);
    controls();
    for (auto combo : panel->findChildren<QComboBox *>()) {
      auto list = new QListView;
      list->setMouseTracking(true);
      list->setStyleSheet(
          "QListView::item { padding: 3px 5px; }"
          "QListView::item:hover, QListView::item:selected {"
          "background:palette(highlight); color:palette(highlighted-text); }");
      list->setItemDelegate(new QStyledItemDelegate(list));
      combo->setView(list);
    }
    populate();
    panel->setEnabled(false);
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, this, [this] { launch(); });
    connect(&worker, &QFutureWatcher<Frame>::finished, this, [this] {
      busy = false;
      previous = active;
      cache = worker.result();
      if (serial != running) {
        if (rows["Tones"]->findChild<QSlider *>()->isSliderDown() &&
            active.src.cacheKey() == d.src.cacheKey() &&
            active.size == d.size) {
          c->f = cache;
          c->update();
        } else if (c->drag && c->tool >= 2 &&
                   active.src.cacheKey() == d.src.cacheKey() &&
                   active.key() == d.key()) {
          c->f = cache;
          c->update();
        }
        launch();
        return;
      }
      c->f = cache;
      if (legend->isVisible())
        legend->refresh(c->f);
      hist->update();
      c->update();
      refresh();
    });
    c->brushPicked = [this] { updateBrushColor(); };
    c->snapshot = [this] { saveState(); };
    c->change = [this] { changed(); };
    c->status = [this] { refresh(); };
    c->cropNow = [this] { crop(); };
    c->openPaths = [this](QStringList files) { openDocuments(files); };
    addToolBar(top);
    setupOptions();
    addToolBar(Qt::LeftToolBarArea, left);
    top->setMovable(false);
    left->setMovable(false);
    top->setObjectName("commands");
    top->setStyleSheet("QToolBar#commands {padding:2px;spacing:1px;} "
                       "QToolButton {padding:4px 6px;font-size:13px;}");
    top->setFont(QApplication::font());
    left->setFixedWidth(42);
    auto file = menuBar()->addMenu("&File");
    auto edit = menuBar()->addMenu("&Edit");
    auto viewMenu = menuBar()->addMenu("&View");
    auto toolsMenu = menuBar()->addMenu("&Tools");
    auto command = [this](QMenu *menu, QString name, QKeySequence key,
                          function<void()> fn) {
      auto a = menu->addAction(name);
      a->setShortcut(key);
      connect(a, &QAction::triggered, this, fn);
      return a;
    };
    auto toolbar = [this](QAction *a, QString label) {
      auto button = new QToolButton;
      button->setDefaultAction(a);
      button->setText(label);
      button->setFont(QApplication::font());
      button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
      return top->addWidget(button);
    };
    command(file, "New Window", QKeySequence::New, [] { newWindow()->show(); });
    command(file, "Open…", QKeySequence::Open, [this] { openDocuments(); });
    command(file, "Recent Projects…", QKeySequence(), [this] {
      recentProjects(QSettings().value("recentProjects").toStringList());
    });
    command(file, "Close Window", QKeySequence::Close, [this] { close(); });
    command(file, "Save", QKeySequence::Save, [this] { save(); });
    command(file, "Save project as…", QKeySequence::SaveAs,
            [this] { save(true); });
    command(edit, "Undo", QKeySequence::Undo, [this] { history(false); });
    command(edit, "Redo", QKeySequence::Redo, [this] { history(true); });
    auto modeGroup = new QActionGroup(this);
    auto modes = new QWidget;
    auto segments = new QHBoxLayout(modes);
    segments->setContentsMargins(4, 0, 4, 0);
    segments->setSpacing(1);
    modes->setStyleSheet(R"(
      QPushButton { background:#383838; color:#ddd; border:0; border-radius:0; padding:4px 7px; }
      QPushButton[first="true"] { border-top-left-radius:5px; border-bottom-left-radius:5px; }
      QPushButton[last="true"] { border-top-right-radius:5px; border-bottom-right-radius:5px; }
      QPushButton:hover { background:#484848; }
      QPushButton:checked { background:#345978; color:white; }
      QPushButton:focus { border:1px solid #69a9e8; padding:3px 6px; }
    )");
    const QStringList labels{"Original", "Adjusted", "Dithered", "Split view"};
    for (int i = 0; i < labels.size(); ++i) {
      auto button = new QPushButton(labels[i]);
      button->setCheckable(true);
      button->setProperty("first", i == 0);
      button->setProperty("last", i == labels.size() - 1);
      views->addButton(button, i);
      button->setChecked(i == c->view);
      segments->addWidget(button);
      auto modeAction = viewMenu->addAction(
          i == 1 ? "Adjusted (hold Space to preview)" : labels[i]);
      modeGroup->addAction(modeAction);
      modeAction->setCheckable(true);
      modeAction->setChecked(i == c->view);
      connect(modeAction, &QAction::triggered, button, &QPushButton::click);
      connect(button, &QPushButton::toggled, modeAction, &QAction::setChecked);
    }
    modes->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    top->addWidget(modes);
    connect(views, &QButtonGroup::idClicked, this, [this](int i) {
      c->view = i;
      c->update();
    });
    viewMenu->addSeparator();
    panelsAction = command(viewMenu, "Hide controls (F)", {}, [this] {
      const bool show = panel->isHidden();
      c->setFocus();
      panel->setVisible(show);
      left->setVisible(show);
      top->setVisible(show);
      options->setVisible(show && c->tool >= 2);
      statusBar()->setVisible(show);

      panelsAction->setText(show ? "Hide controls (F)" : "Show controls (F)");
    });
    editsAction = viewMenu->addAction("Show edits (M)");
    editsAction->setCheckable(true);
    legendAction = viewMenu->addAction("Show legend");
    legendAction->setCheckable(true);
    connect(legendAction, &QAction::toggled, this, [this](bool show) {
      legend->refresh(c->f);
      legend->setVisible(show);
      if (show)
        legend->raise();
    });
    connect(legend->closeButton, &QToolButton::clicked, this,
            [this] { legendAction->setChecked(false); });
    auto toggle = new EditSwitch("Show edits");
    toggle->setObjectName("editSwitch");
    toggle->setToolTip("Highlight manual edits (M)");
    connect(toggle, &QCheckBox::toggled, editsAction, &QAction::setChecked);
    connect(editsAction, &QAction::toggled, toggle, &QCheckBox::setChecked);
    connect(editsAction, &QAction::toggled, this, [this](bool checked) {
      c->marks = checked;
      c->update();
    });
    auto editsButton = top->addWidget(toggle);
    auto spot = new EditSwitch("Near B/W");
    spot->setObjectName("toneWarning");
    spot->setToolTip(
        "Highlight near-black and near-white pixels in orange. Preview only.");
    auto warning = viewMenu->addAction("Show near-black and near-white");
    warning->setCheckable(true);
    connect(spot, &QCheckBox::toggled, warning, &QAction::setChecked);
    connect(warning, &QAction::toggled, spot, &QCheckBox::setChecked);
    connect(warning, &QAction::toggled, this, [this](bool on) {
      c->spots = on;
      c->update();
    });
    auto spotButton = top->addWidget(spot);
    viewMenu->addSeparator();
    command(viewMenu, "Fit", QKeySequence("Ctrl+0"), [this] {
      c->fit = true;
      c->scaleFit();
    });
    auto actualButton = toolbar(
        command(viewMenu, "100%", QKeySequence("Ctrl+1"),
                [this] {
                  c->setZoom(1 / c->devicePixelRatioF(), c->rect().center());
                }),
        "Zoom");
    top->widgetForAction(actualButton)->setToolTip("Zoom to 100%");
    command(viewMenu, "Compare patterns… (P)", {}, [this] { browse(); });
    command(viewMenu, "Zoom in", QKeySequence::ZoomIn,
            [this] { c->setZoom(c->zoom * 2, c->rect().center()); });
    command(viewMenu, "Zoom out", QKeySequence::ZoomOut,
            [this] { c->setZoom(c->zoom * .5, c->rect().center()); });
    auto spacer = new QWidget;
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    top->addWidget(spacer);
    auto menu = edit->addMenu("Presets");
    menu->addAction("Save preset…", this, [this] { preset(true); });
    menu->addAction("Apply preset…", this, [this] { preset(false); });

    auto b = new QToolButton;
    b->setText("Presets");
    b->setMenu(menu);
    b->setPopupMode(QToolButton::InstantPopup);
    b->setFont(QApplication::font());
    b->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    auto presetsButton = top->addWidget(b);
    auto reset = command(edit, "Reset All", {}, [this] {
      if (d.src.isNull())
        return;
      saveState();
      d.p = defaults();
      d.crop = d.src.rect();
      d.size = d.src.size();
      d.turn = 0;
      d.flipX = d.flipY = false;
      c->picking = 0;
      geometry();
      populate();
      changed();
    });
    reset->setObjectName("resetAll");
    reset->setToolTip("Reset image dimensions, orientation, adjustments, "
                      "dithering and colors. Keep manual corrections.");
    auto resetButton = toolbar(reset, "Reset All");
    toolbar(command(file, "Export…", QKeySequence("Ctrl+E"),
                    [this] { exportImage(); }),
            "Export…");
    optionalTools = {actualButton, resetButton, presetsButton, spotButton,
                     editsButton};
    file->addSeparator();
    command(file, "Quit", QKeySequence::Quit, [] {
      QApplication::closeAllWindows();
    })->setMenuRole(QAction::QuitRole);
    edit->addSeparator();
    command(edit, "Apply crop", QKeySequence("Return"), [this] {
      if (c->selection.isValid())
        crop();
    });
    command(edit, "Cancel selection", QKeySequence("Esc"), [this] {
      c->clearCrop();
      c->picking = 0;
      c->unsetCursor();
      c->update();
    });
    auto tools = new QActionGroup(this);
    int i = 0;
    QStringList names = {
        "Pan",
        "Crop · drag and press Return",
        "Brush · hold Option or Alt to magnify, then click to sample",
        {},
        {}, // Keep tool numbers stable for edits in saved projects.
        "Clone · click a source, then copy its detail",
        "Smooth · reduce texture before dithering",
        "Restore corrections",
        "Match Tone · paint similar grays with the first sampled tone",
        "Paint Bucket · flatten connected grays to the clicked tone"};
    while (i < names.size()) {
      if (names[i].isEmpty()) {
        ++i;
        continue;
      }
      auto a = left->addAction(toolIcon(i), names[i]);
      a->setToolTip(names[i]);
      a->setCheckable(true);
      tools->addAction(a);
      toolsMenu->addAction(a);
      if (!i)
        a->setChecked(true);
      connect(a, &QAction::triggered, this,
              [this, i, name = names[i].section(" ·", 0, 0)] {
                selectTool(i, name);
                statusBar()->clearMessage();
                if (i == Canvas::Bucket)
                  statusBar()->showMessage(
                      "Click to flatten connected tones to the clicked gray.",
                      6000);
                if (i == Canvas::MatchTone)
                  statusBar()->showMessage(
                      "Start on the gray you want to keep. Drag over nearby "
                      "tones to flatten them.",
                      6000);
                if (i == 2 || i == 5)
                  statusBar()->showMessage(
                      i == 2 ? "Hold Option or Alt to magnify. Use arrows for "
                               "one-pixel steps. Click to sample."
                             : "Pick a source, then paint to copy its texture. "
                               "Alt-click to reset.",
                      6000);
                c->anchored = false;
                c->clearCrop();
                c->setCursor(i ? Qt::CrossCursor : Qt::OpenHandCursor);
                c->update();
                c->setFocus();
                if (i >= 2) {
                  auto box = stage->parentWidget();
                  auto index = side->indexOf(box);
                  static_cast<QToolButton *>(side->itemAt(index - 1)->widget())
                      ->setChecked(true);
                  QTimer::singleShot(
                      0, this, [this] { panel->ensureWidgetVisible(stage); });
                }
              });
      i++;
    }
    toolsMenu->addSeparator();
    for (int step : {-1, 1})
      command(toolsMenu, step < 0 ? "Smaller brush ([)" : "Larger brush (])",
              {}, [this, step] {
                if (c->tool == Canvas::Bucket)
                  return;
                rows["Brush"]->findChild<QSpinBox *>()->stepBy(step);
                c->update();
              });
    for (int step : {-1, 1}) {
      auto action =
          command(toolsMenu,
                  step < 0 ? "Decrease Match Tone tolerance (Shift+[)"
                           : "Increase Match Tone tolerance (Shift+])",
                  {}, [this, step] {
                    rows["Tolerance"]->findChild<QSpinBox *>()->stepBy(step);
                  });
      action->setEnabled(false);
      toleranceActions.append(action);
    }
    auto windowMenu = menuBar()->addMenu("&Window");
    connect(windowMenu, &QMenu::aboutToShow, this, [this, windowMenu] {
      windowMenu->clear();
      auto docs = windows();
      std::sort(docs.begin(), docs.end(), [](auto a, auto b) {
        return a->documentName().localeAwareCompare(b->documentName()) < 0;
      });
      for (auto w : docs) {
        auto name = w->documentName().replace("&", "&&");
        auto action = windowMenu->addAction((w->dirty ? "• " : "") + name);
        action->setCheckable(true);
        action->setChecked(w == this);
        action->setToolTip(w->project.isEmpty() ? w->path : w->project);
        connect(action, &QAction::triggered, w, &Studio::focusWindow);
      }
    });
    auto help = menuBar()->addMenu("&Help");
    command(help, "About DitherStudio", {}, [this] {
      QMessageBox::about(
          this, "About DitherStudio",
          tr("<b>DitherStudio %1</b><br>Created by "
             "pixelkarma<br><a "
             "href=\"https://pixelkarma.com\">pixelkarma.com</a><br>The "
             "Unlicense · Public domain<br>Uses Qt under LGPL v3")
              .arg(QCoreApplication::applicationVersion()));
    })->setMenuRole(QAction::AboutRole);
    auto disclosure = [this, help, command](QString title, QString resource) {
      command(help, title, {}, [this, title, resource] {
        QFile file(resource);
        if (!file.open(QIODevice::ReadOnly)) {
          error(file.errorString());
          return;
        }
        QDialog dialog(this);
        dialog.setWindowTitle(title);
        auto layout = new QVBoxLayout(&dialog);
        auto text = new QTextBrowser;
        text->setPlainText(QString::fromUtf8(file.readAll()));
        layout->addWidget(text);
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Close);
        connect(buttons, &QDialogButtonBox::rejected, &dialog,
                &QDialog::reject);
        layout->addWidget(buttons);
        dialog.resize(570, 430);
        dialog.exec();
      });
    };
    disclosure("Privacy", ":/PRIVACY.txt");
    disclosure("The Unlicense", ":/LICENSE");
    command(help, "Third-party notices", {}, [this] {
#ifdef Q_OS_MACOS
      auto path =
          QCoreApplication::applicationDirPath() + "/../Resources/notices";
#else
      auto path=QCoreApplication::applicationDirPath()+"/../share/DitherStudio/notices";
#endif
      if (!QDir(path).exists())
        path = QCoreApplication::applicationDirPath() + "/../notices";
      if (!QDir(path).exists() ||
          !QDesktopServices::openUrl(
              QUrl::fromLocalFile(QDir(path).absolutePath())))
        error("Unable to open the notices folder.");
    });
    command(help, "Visit pixelkarma.com", {},
            [] { QDesktopServices::openUrl(QUrl("https://pixelkarma.com")); });
    command(help, "Keyboard shortcuts", {}, [this] {
      QMessageBox::information(
          this, "Keyboard shortcuts",
          "F   Show or hide controls\nM   Highlight manual edits\nP   Compare "
          "patterns\nHold Space   "
          "Preview adjusted grayscale\n[ / ]   Smaller / larger brush\nShift + "
          "↑ / ↓   Larger adjustment steps\nHold Option / Alt with Brush   "
          "Magnify, "
          "use arrows to fine-tune, click to sample\nTab / Shift + Tab   Next "
          "/ "
          "previous control\nReturn   Apply crop\nEscape   Cancel "
          "selection\n\nFile, Edit and View list additional shortcuts.");
    });
    qApp->installEventFilter(this);
    statusBar()->addWidget(info, 1);
    statusBar()->addPermanentWidget(notice);
  }
};
bool checkClonePreview() {
  Canvas canvas;
  auto &doc = canvas.d;
  doc.p = defaults();
  doc.size = QSize(64, 48);
  doc.src = QImage(doc.size, QImage::Format_RGB32);
  doc.crop = doc.src.rect();
  for (int y = 0; y < 48; ++y)
    for (int x = 0; x < 64; ++x) {
      int g = (x * 17 + y * 23) % 256;
      doc.src.setPixel(x, y, qRgb(g, g, g));
    }
  canvas.tool = 5;
  canvas.anchored = true;
  canvas.snapshot = canvas.change = [] {};
  for (bool constrained : {false, true}) {
    canvas.contiguous = constrained;
    for (auto shape : {Canvas::Square, Canvas::Triangle, Canvas::Circle})
      for (int stage : {0, 1})
        for (int size : {1, 9, 16})
          for (int opacity : {33, 100}) {
            canvas.f = ::render(doc);
            canvas.stage = stage;
            canvas.shape = shape;
            canvas.diameter = size;
            canvas.opacity = opacity;
            canvas.anchor = QPointF(2.9, 3.8);
            canvas.mouse = canvas.origin() + QPointF(60.1, 22.2);
            auto key = canvas.cloneKey();
            auto stamp = Canvas::cloneStamp(canvas.sampleImage(), key.point,
                                            key.offset, size, shape);
            if (stamp.dest.isEmpty() ||
                stamp.patch.pixelColor(key.point - stamp.dest.topLeft()) !=
                    canvas.sampleImage().pixelColor(2, 3))
              return false;
            auto before = doc.mask[stage].cacheKey();
            auto preview = stage && !constrained
                               ? Canvas::ClonePreview{}
                               : Canvas::predictClone(doc, canvas.f, key);
            if (before != doc.mask[stage].cacheKey())
              return false;
            QMouseEvent press(QEvent::MouseButtonPress, canvas.mouse,
                              canvas.mouse, Qt::LeftButton, Qt::LeftButton,
                              Qt::NoModifier);
            QApplication::sendEvent(&canvas, &press);
            if (constrained &&
                preview.clip !=
                    Canvas::localClip(canvas.strokeArea, stamp.dest))
              return false;
            canvas.drag = false;
            auto actual = ::render(doc);
            if (!stage &&
                (actual.adjusted.copy(stamp.dest) != preview.adjusted ||
                 actual.result.copy(stamp.dest) != preview.result))
              return false;
            if (stage && actual.result.pixelColor(key.point) !=
                             canvas.f.result.pixelColor(2, 3))
              return false;
          }
  }
  canvas.contiguous = false;
  canvas.stage = 1;
  canvas.f.result.fill(1);
  canvas.f.result.setColorTable({qRgb(0, 0, 0), qRgba(255, 255, 255, 0)});
  QImage screen(doc.size, QImage::Format_RGB32);
  screen.fill(Qt::black);
  QPainter painter(&screen);
  canvas.drawClonePreview(painter, 2);
  painter.end();
  if (screen.pixelColor(60, 22) == QColor(Qt::black) ||
      screen.pixelColor(10, 10) != QColor(Qt::black))
    return false;
  return true;
}
bool checkBrushOpacity() {
  Canvas canvas;
  canvas.snapshot = canvas.change = [] {};
  canvas.d.size = QSize(64, 64);
  canvas.d.src = QImage(canvas.d.size, QImage::Format_RGB32);
  canvas.d.src.fill(Qt::gray);
  canvas.d.crop = canvas.d.src.rect();
  canvas.f.adjusted = QImage(canvas.d.size, QImage::Format_Grayscale8);
  canvas.f.adjusted.fill(120);
  canvas.f.adjusted.scanLine(32)[32] = 140;
  canvas.opacity = 30;
  canvas.diameter = 9;
  canvas.anchored = true;
  canvas.anchor = {8.5, 32.5};
  auto move = [&](QEvent::Type type, int x) {
    auto point = canvas.origin() + QPointF(x + .5, 32.5);
    QMouseEvent event(type, point, point, Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    QApplication::sendEvent(&canvas, &event);
  };
  for (int tool = 2; tool <= Canvas::MatchTone; ++tool) {
    canvas.tool = tool <= 4 ? 2 : tool;
    canvas.brushGray = tool == 3 ? 0 : tool == 4 ? 128 : 255;
    canvas.d.mask[0] =
        QImage(canvas.d.size, QImage::Format_ARGB32_Premultiplied);
    canvas.d.mask[0].fill(tool == 7 ? qRgb(0, 0, 0) : 0);
    const auto alpha = [&] { return qAlpha(canvas.d.mask[0].pixel(32, 32)); };
    for (int pass = 0; pass < 2; ++pass) {
      move(QEvent::MouseButtonPress, 32);
      const auto center = canvas.d.mask[0].pixel(32, 32);
      const int expected = pass ? 130 : 76;
      if (abs(alpha() - (tool == 7 ? 255 - expected : expected)) > 2) {
        qWarning() << "Unexpected opacity" << tool << pass << alpha();
        return false;
      }
      move(QEvent::MouseMove, 46);
      move(QEvent::MouseMove, 32);
      auto once = canvas.d.mask[0];
      move(QEvent::MouseMove, 46);
      move(QEvent::MouseButtonRelease, 32);
      if (canvas.d.mask[0].pixel(32, 32) != center ||
          once != canvas.d.mask[0]) {
        qWarning() << "Stacked opacity in tool" << tool << "pass" << pass
                   << alpha();
        return false;
      }
    }
  }
  // Same gray on both sides of a one-pixel grid line. Keep the starting
  // region fixed even after the pointer crosses into the other cell.
  canvas.f.adjusted.fill(120);
  canvas.f.result = QImage(canvas.d.size, QImage::Format_Indexed8);
  canvas.f.result.setColorTable({qRgb(0, 0, 0), qRgb(255, 255, 255)});
  canvas.f.result.fill(1);
  for (int y = 0; y < 64; y++) {
    canvas.f.adjusted.scanLine(y)[34] = 0;
    canvas.f.result.scanLine(y)[34] = 0;
  }
  canvas.f.adjusted.scanLine(32)[33] = 136;
  canvas.f.adjusted.scanLine(31)[33] = 137;
  canvas.contiguous = true;
  canvas.opacity = 100;
  canvas.tolerance = 16;
  for (int stage : {0, 1})
    for (int tool : {2, 5, 6, 7, Canvas::MatchTone, Canvas::Bucket}) {
      if (stage && (tool == 6 || tool >= Canvas::MatchTone))
        continue;
      canvas.tool = tool;
      canvas.stage = stage;
      auto &mask = canvas.d.mask[stage];
      mask = QImage(canvas.d.size, QImage::Format_ARGB32_Premultiplied);
      mask.fill(tool == 7 ? qRgb(0, 0, 0) : 0);
      canvas.d.tools[stage] = {};
      move(QEvent::MouseButtonPress, 32);
      move(QEvent::MouseMove, 44);
      move(QEvent::MouseButtonRelease, 44);
      auto changed = [&](int x, int y) {
        return (qAlpha(mask.pixel(x, y)) != 0) != (tool == 7);
      };
      if (!changed(32, 32) || !changed(33, 32) || changed(34, 32) ||
          changed(35, 32) || changed(44, 32) || (!stage && changed(33, 31)) ||
          canvas.d.tools[stage].constScanLine(32)[44]) {
        qWarning() << "Stroke region mismatch" << stage << tool;
        return false;
      }
      if (tool == Canvas::Bucket &&
          (!changed(0, 0) || qRed(mask.pixel(33, 32)) != 120 ||
           canvas.d.tools[0].constScanLine(0)[0] != 8))
        return false;
    }
  QImage corners(2, 2, QImage::Format_Grayscale8);
  corners.fill(0);
  corners.scanLine(0)[0] = corners.scanLine(1)[1] = 255;
  return !Canvas::connectedArea(corners, {0, 0}, 50).constScanLine(1)[1];
}
int smoke(Studio &w) {
  if (!checkClonePreview())
    return 78;
  if (!checkBrushOpacity())
    return 71;
  if (!QFile::exists(":/PRIVACY.txt") || !QFile::exists(":/LICENSE"))
    return 39;
  if (qApp->windowIcon().pixmap(64).isNull() ||
      qApp->desktopFileName() != "com.pixelkarma.ditherstudio" ||
      qApp->organizationName() != "pixelkarma")
    return 38;
  QTemporaryDir dir;
  auto base = dir.path() + "/test";
  QImage im(128, 64, QImage::Format_RGB32);
  for (int y = 0; y < 64; y++)
    for (int x = 0; x < 128; x++)
      im.setPixel(x, y, qRgb(x * 2, y * 4, x));
  if (!im.save(base + ".png"))
    return 1;
  w.show();
  for (int width : {704, 600, 1180}) {
    w.resize(width, 700);
    QApplication::processEvents();
    for (auto a : w.top->actions()) {
      auto button = qobject_cast<QToolButton *>(w.top->widgetForAction(a));
      if (a->isVisible() && button &&
          (!button->isVisible() ||
           button->width() < button->sizeHint().width()))
        return 31;
    }
    if (!w.views->button(3)->isVisible())
      return 32;
  }
  if (w.views->checkedId() != 2)
    return 14;
  for (int id : {0, 1, 3, 3, 2}) {
    w.views->button(id)->click();
    if (w.views->checkedId() != id || w.c->view != id)
      return 15;
  }
  w.load(base + ".png");
  auto wait = [&] {
    while (w.busy || w.timer.isActive())
      QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  };
  wait();
  auto c = w.c;
  auto key = [](QWidget *t, int code,
                Qt::KeyboardModifiers mods = Qt::NoModifier,
                QEvent::Type type = QEvent::KeyPress) {
    QKeyEvent ev(type, code, mods);
    QApplication::sendEvent(t, &ev);
  };
  w.legendAction->trigger();
  if (!c->isAncestorOf(w.legend) || !w.legend->isVisible())
    return 52;
  w.legend->closeButton->click();
  if (w.legendAction->isChecked() || w.legend->isVisible())
    return 53;
  auto tabs = w.findChild<QTabWidget *>("toneTabs");
  if (!tabs || tabs->currentIndex() != 0 || w.stage->count() != 2)
    return 54;
  tabs->setCurrentIndex(1);
  w.values["Shadows"]->setValue(8);
  tabs->setCurrentIndex(0);
  if (w.d.p["Shadows"].toInt() != 8)
    return 55;
  w.values["Shadows"]->setValue(0);
  if (w.method->currentText() != "Floyd–Steinberg" ||
      tabs->isAncestorOf(w.checks["Median"]) ||
      tabs->isAncestorOf(w.values["Edge"]))
    return 57;
  w.selectTool(5, "Clone");
  c->anchored = true;
  c->setAttribute(Qt::WA_UnderMouse, true);
  c->mouse = c->origin() + QPointF(10, 10) * c->zoom;
  if (!c->canPreviewClone())
    return 79;
  key(c, Qt::Key_Alt, Qt::AltModifier);
  if (!c->sampling || c->canPreviewClone())
    return 80;
  key(c, Qt::Key_Alt, Qt::NoModifier, QEvent::KeyRelease);
  if (!c->canPreviewClone())
    return 81;
  w.shapeButton->menu()->actions()[1]->trigger();
  if (c->shape != Canvas::Square || c->cloneKey().shape != Canvas::Square)
    return 82;
  w.selectTool(2, "Brush");
  if (c->shape != Canvas::Circle)
    return 83;
  w.selectTool(5, "Clone");
  if (c->shape != Canvas::Square)
    return 84;
  w.setShape(Canvas::Circle);
  c->anchored = false;
  w.selectTool(0, "Pan");
  auto black = w.values["Black"];
  key(black, Qt::Key_Up, Qt::ShiftModifier);
  if (black->value() != 10)
    return 16;
  key(black, Qt::Key_Down, Qt::ShiftModifier);
  if (black->value() != 0)
    return 17;
  black->setFocus();
  key(black, Qt::Key_F);
  if (w.panel->isHidden())
    return 27;
  key(black, Qt::Key_Tab);
  if (w.panel->isHidden() || QApplication::focusWidget() == black)
    return 28;
  c->setFocus();
  key(c, Qt::Key_F);
  if (!w.panel->isHidden())
    return 29;
  key(c, Qt::Key_F);
  if (w.panel->isHidden())
    return 30;
  black->setFocus();
  key(black, Qt::Key_Space);
  if (c->peek)
    return 25;
  QDialog dialog(&w);
  key(&dialog, Qt::Key_Space);
  if (c->peek)
    return 26;
  auto graph = w.hist;
  for (auto spin : {graph->black, graph->gamma, graph->white}) {
    int before = spin->value();
    auto point = QPointF(qRound(graph->location(spin)),
                         spin == graph->gamma ? 6 : graph->height() - 6);
    auto send = [&](QEvent::Type type, QPointF pos) {
      QMouseEvent e(type, pos, pos,
                    type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                    type == QEvent::MouseButtonRelease ? Qt::NoButton
                                                       : Qt::LeftButton,
                    Qt::NoModifier);
      QApplication::sendEvent(graph, &e);
    };
    send(QEvent::MouseButtonPress, point);
    point.rx() += spin == graph->black ? 20 : -20;
    send(QEvent::MouseMove, point);
    int dragged = spin->value();
    if (spin == graph->white ? dragged >= before : dragged <= before)
      return 96;
    send(QEvent::MouseButtonRelease, point);
    if (QApplication::focusWidget() != spin)
      return 97;
    key(spin, Qt::Key_Up);
    if (spin->value() != dragged + 1)
      return 98;
    spin->setValue(before);
  }
  for (int i : {1, 2}) {
    auto name = i == 1 ? "Pick black" : "Pick white";
    for (auto button : w.panel->findChildren<QToolButton *>())
      if (button->accessibleName() == name)
        button->click();
    if (c->picking != i)
      return 99;
    c->picking = 0;
  }
  int originalMethod = w.method->currentIndex();
  w.method->showPopup();
  QApplication::processEvents();
  auto view = w.method->view();
  view->setCurrentIndex(w.method->model()->index(1, 0));
  key(view, Qt::Key_Return);
  QApplication::processEvents();
  if (w.focusWidget() != w.method)
    return 103;
  // The offscreen plugin deactivates the window when a popup closes.
  w.activateWindow();
  QApplication::processEvents();
  if (!w.method->hasFocus() || w.method->currentIndex() != 1)
    return 100;
  key(QApplication::focusWidget(), Qt::Key_Down);
  if (w.d.p["Method"].toInt() != 2)
    return 101;
  key(QApplication::focusWidget(), Qt::Key_Up);
  if (w.d.p["Method"].toInt() != 1)
    return 102;
  w.method->setCurrentIndex(originalMethod);
  wait();
  graph->setFocus();
  key(graph, Qt::Key_Space);
  if (!c->peek)
    return 18;
  key(c, Qt::Key_Space, Qt::NoModifier, QEvent::KeyRelease);
  if (c->peek)
    return 19;
  key(c, Qt::Key_BracketLeft);
  if (c->diameter != 23)
    return 20;
  key(c, Qt::Key_BracketRight);
  if (c->diameter != 24)
    return 21;
  w.views->button(3)->click();
  auto r = c->visibleImage();
  auto pt = r.center();
  auto pointer = [&](QEvent::Type type, QPointF pos) {
    QMouseEvent ev(type, pos, pos, Qt::LeftButton, Qt::LeftButton,
                   Qt::NoModifier);
    QApplication::sendEvent(c, &ev);
  };
  pointer(QEvent::MouseButtonPress, pt);
  pointer(QEvent::MouseMove, pt + QPointF(r.width() / 4, 0));
  pointer(QEvent::MouseButtonRelease, pt + QPointF(r.width() / 4, 0));
  if (abs(c->splitRatio - .75) > .001 || c->drag || c->splitting)
    return 22;
  w.views->button(2)->click();
  double z = c->zoom;
  QWheelEvent wheel(pt, pt, {12, -9}, {}, Qt::NoButton, Qt::NoModifier,
                    Qt::ScrollUpdate, false);
  QApplication::sendEvent(c, &wheel);
  if (c->offset != QPointF(12, -9) || c->zoom != z)
    return 23;
  auto before = c->pixel(pt);
  QNativeGestureEvent pinch(Qt::ZoomNativeGesture,
                            QPointingDevice::primaryPointingDevice(), 2, pt, pt,
                            pt, .2, {});
  QApplication::sendEvent(c, &pinch);
  if (c->zoom <= z || QLineF(before, c->pixel(pt)).length() > .001)
    return 24;
  c->fit = true;
  c->scaleFit();
  wait();
  bool compared = false;
  QTimer::singleShot(0, &w, [&] {
    if (auto dialog =
            qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
      auto grid = dialog->findChild<QListWidget *>();
      compared = grid && grid->currentRow() == 0 && grid->item(0)->isSelected();
      if (compared) {
        auto columns = [grid] {
          grid->doItemsLayout();
          grid->scrollToTop();
          int top = grid->visualItemRect(grid->item(0)).top();
          int n = 0;
          while (n < grid->count() &&
                 grid->visualItemRect(grid->item(n)).top() == top)
            ++n;
          return n;
        };
        dialog->resize(500, 500);
        QApplication::processEvents();
        int small = columns();
        dialog->resize(1140, 550);
        QApplication::processEvents();
        compared = small >= 2 && columns() > small &&
                   grid->visualItemRect(grid->item(columns() - 1)).right() >
                       grid->viewport()->width() - 10;
        if (!compared)
          qWarning() << "Compare grid" << small << columns()
                     << grid->viewport()->size()
                     << grid->visualItemRect(grid->item(0));
        auto filter = dialog->findChild<QCheckBox *>();
        filter->click();
        for (int i = 0; i < grid->count(); ++i)
          compared &= grid->isRowHidden(i) !=
                      grid->item(i)->data(Qt::UserRole + 1).toBool();
        filter->click();
        compared &= grid->currentRow() == 0;
      }
      dialog->reject();
    }
  });
  c->setFocus();
  key(c, Qt::Key_P);
  QApplication::processEvents();
  if (!compared) {
    qWarning() << "Compare patterns layout or selection failed";
    return 45;
  }
  c->tool = 1;
  auto applyCrop = w.findChild<QPushButton *>("applyCrop");
  if (!applyCrop || applyCrop->isEnabled())
    return 46;
  pointer(QEvent::MouseButtonPress, pt);
  pointer(QEvent::MouseMove, pt + QPointF(60, 60));
  pointer(QEvent::MouseButtonRelease, pt + QPointF(60, 60));
  if (!applyCrop->isEnabled())
    return 47;
  applyCrop->click();
  wait();
  if (applyCrop->isEnabled() || w.d.size == im.size())
    return 48;
  w.history(false);
  wait();
  c->selection = QRect(12, 10, 60, 40);
  auto moveGrip = [&](int grip, QPoint diff) {
    auto from = c->grip(grip), to = from + QPointF(diff) * c->zoom;
    pointer(QEvent::MouseButtonPress, from);
    pointer(QEvent::MouseMove, to);
    pointer(QEvent::MouseButtonRelease, to);
  };
  moveGrip(0, {2, 3});
  moveGrip(5, {4, 0});
  moveGrip(4, {1, 2});
  if (c->selection != QRect(15, 15, 62, 37))
    return 33;
  c->aspect = 1;
  moveGrip(8, {-12, -5});
  if (c->selection.width() != c->selection.height())
    return 34;
  c->aspect = 0;
  c->clearCrop();
  c->tool = 2;
  pointer(QEvent::MouseButtonPress, pt);
  w.timer.stop();
  w.launch();
  pointer(QEvent::MouseMove, pt + QPointF(30, 0));
  wait();
  if (!c->drag || c->f.adjusted.constScanLine(32)[64] != 255)
    return 35;
  pointer(QEvent::MouseButtonRelease, pt + QPointF(30, 0));
  w.history(false);
  wait();
  w.left->actions().at(6)->trigger();
  QApplication::processEvents();
  if (!w.options->isVisible() || !w.rows["Tolerance"]->isVisible() ||
      w.stage->isEnabled())
    return 58;
  w.resize(600, 700);
  QApplication::processEvents();
  if (!w.toolName->font().bold() ||
      w.rows["Brush"]->x() - w.toolName->geometry().right() < 9)
    return 72;
  for (auto name : {"Brush", "Opacity", "Tolerance"}) {
    auto row = w.rows[name];
    if (!row->isVisible() ||
        row->mapTo(&w, row->rect().topRight()).x() >= w.width())
      return 66;
  }
  w.resize(1180, 700);
  QApplication::processEvents();
  w.left->actions().last()->trigger();
  if (c->tool != Canvas::Bucket || w.connected->isVisible() ||
      w.shapeButton->isVisible() || w.rows["Brush"]->isVisible() ||
      w.rows["Opacity"]->isVisible() || !w.rows["Tolerance"]->isVisible() ||
      w.stage->isEnabled())
    return 94;
  w.left->actions().at(2)->trigger();
  w.connected->click();
  if (!c->contiguous || !w.rows["Tolerance"]->isVisible())
    return 95;
  w.connected->click();
  w.left->actions().at(6)->trigger();
  int sizeBefore = c->diameter;
  key(c, Qt::Key_BraceRight, Qt::ShiftModifier);
  if (c->tolerance != 17 || c->diameter != sizeBefore)
    return 104;
  key(c, Qt::Key_BracketLeft, Qt::ShiftModifier);
  if (c->tolerance != 16 || c->diameter != sizeBefore)
    return 105;
  auto originalTones = c->f.adjusted;
  auto atPixel = [c](int x) {
    return c->origin() + QPointF(x + .5, 32.5) * c->zoom;
  };
  pointer(QEvent::MouseButtonPress, atPixel(12));
  pointer(QEvent::MouseMove, atPixel(110));
  pointer(QEvent::MouseButtonRelease, atPixel(110));
  wait();
  int tone = originalTones.constScanLine(32)[12];
  for (int x = 12; x <= 110; ++x) {
    int v = originalTones.constScanLine(32)[x];
    if (c->f.adjusted.constScanLine(32)[x] != (abs(v - tone) <= 16 ? tone : v))
      return 59;
  }
  if (c->f.overlay.pixelColor(15, 32).rgb() != editColors[7].rgb())
    return 60;
  w.history(false);
  wait();
  if (c->f.adjusted != originalTones)
    return 61;
  w.rows["Tolerance"]->findChild<QSpinBox *>()->setValue(255);
  if (c->tolerance != 50 ||
      w.rows["Tolerance"]->findChild<QSlider *>()->maximum() != 50)
    return 70;
  w.rows["Opacity"]->findChild<QSpinBox *>()->setValue(50);
  pointer(QEvent::MouseButtonPress, atPixel(110));
  pointer(QEvent::MouseMove, atPixel(12));
  pointer(QEvent::MouseButtonRelease, atPixel(12));
  wait();
  if (abs(c->f.adjusted.constScanLine(32)[12] -
          (tone + originalTones.constScanLine(32)[110]) / 2) > 1)
    return 62;
  w.history(false);
  wait();
  w.left->actions().at(2)->trigger();
  if (c->opacity != 100 || w.rows["Tolerance"]->isVisible())
    return 63;
  QApplication::processEvents();
  if (w.left->actions().size() != 8 || w.toolName->text() != "Brush" ||
      !w.bucket->isVisible() || !w.graySlider->isVisible())
    return 73;
  w.graySlider->setValue(90);
  if (c->brushValue() != 90)
    return 74;
  w.setBrushGray(QColor(70, 120, 240));
  w.setBrushGray({});
  if (w.graySlider->value() != qGray(70, 120, 240))
    return 75;
  auto sample = [&](int x) {
    auto revision = w.serial;
    auto depth = w.undo.size();
    auto mask = c->d.mask[c->stage];
    auto pos = atPixel(x);
    key(c, Qt::Key_Alt, Qt::AltModifier);
    QMouseEvent click(QEvent::MouseButtonPress, pos, pos, Qt::LeftButton,
                      Qt::LeftButton, Qt::AltModifier);
    QApplication::sendEvent(c, &click);
    bool picked = c->sampling && !c->drag && c->brushPixel() == QPoint(x, 32);
    QImage preview(c->size(), QImage::Format_RGB32);
    preview.fill(Qt::black);
    QPainter painter(&preview);
    c->drawLoupe(painter);
    painter.end();
    bool outlined = false;
    for (int y = 0; y < preview.height() && !outlined; ++y)
      for (int i = 0; i < preview.width(); ++i)
        if (preview.pixel(i, y) == qRgb(95, 198, 255)) {
          outlined = true;
          break;
        }
    pointer(QEvent::MouseButtonRelease, pos);
    key(c, Qt::Key_Alt, Qt::NoModifier, QEvent::KeyRelease);
    return picked && outlined && !c->sampling && revision == w.serial &&
           depth == w.undo.size() && c->d.mask[c->stage] == mask;
  };
  if (!sample(17) ||
      w.graySlider->value() != c->f.adjusted.constScanLine(32)[17])
    return 76;
  c->setZoom(.25, c->rect().center());
  auto location = atPixel(16);
  pointer(QEvent::MouseMove, location);
  key(c, Qt::Key_Alt, Qt::AltModifier);
  key(c, Qt::Key_Right, Qt::AltModifier);
  if (c->brushPixel() != QPoint(17, 32))
    return 83;
  QMouseEvent pick(QEvent::MouseButtonPress, location, location, Qt::LeftButton,
                   Qt::LeftButton, Qt::AltModifier);
  QApplication::sendEvent(c, &pick);
  pointer(QEvent::MouseButtonRelease, location);
  key(c, Qt::Key_Alt, Qt::NoModifier, QEvent::KeyRelease);
  if (c->brushValue() != c->f.adjusted.constScanLine(32)[17] ||
      c->brushPixel() != QPoint(16, 32))
    return 84;
  c->fit = true;
  c->scaleFit();
  int chosen = c->brushValue();
  w.stage->setCurrentIndex(1);
  if (!sample(0) || !sample(127) || w.bucket->isVisible() ||
      w.rows["Opacity"]->isVisible() || !w.tones[1]->isVisible() ||
      w.tones[2]->isVisible() ||
      !w.tones[c->f.result.pixelIndex(127, 32)]->isChecked())
    return 77;
  w.stage->setCurrentIndex(0);
  if (c->brushValue() != chosen || !w.rows["Opacity"]->isVisible())
    return 78;
  w.resize(600, 700);
  for (int count : {2, 4, 8, 16, 17, 256}) {
    w.values["Tones"]->setValue(count);
    wait();
    QApplication::processEvents();
    for (auto name : {"Brush", "Color", "Opacity"}) {
      auto row = w.rows[name];
      if (!row->isVisible() ||
          row->mapTo(&w, row->rect().topRight()).x() >= w.width())
        return 79;
    }
    if (w.bucket->isVisible() != (count > 16) ||
        w.graySlider->isVisible() != (count > 16))
      return 80;
    for (int i = 0; i < w.tones.size(); ++i)
      if (w.tones[i]->isVisible() != (count <= 16 && i < count))
        return 81;
    if (count == 16) {
      w.tones[6]->click();
      if (!w.tones[6]->isChecked() || c->brushValue() != 102)
        return 82;
    }
  }
  w.graySlider->setValue(255);
  w.resize(1180, 700);
  w.left->actions().at(6)->trigger();
  if (c->opacity != 50)
    return 64;
  w.left->actions().at(0)->trigger();
  if (w.options->isVisible())
    return 65;
  c->smoothSource = QImage(24, 24, QImage::Format_Grayscale8);
  c->smoothSource.fill(0);
  for (int y = 0; y < 24; ++y)
    memset(c->smoothSource.scanLine(y) + 12, 255, 12);
  c->smoothSource.scanLine(12)[10] = 20;
  auto patch = c->smoothPatch(c->smoothSource.rect(), {12, 12});
  if (qAlpha(patch.pixel(12, 12)) || !qAlpha(patch.pixel(10, 12)) ||
      qRed(patch.pixel(10, 12)) >= 20)
    return 36;
  for (int i = 0; i < methods.size(); i++) {
    w.method->setCurrentIndex(i);
    wait();
    auto a = c->f.result;
    if (a.size() != im.size() || a.colorCount() != 2)
      return 2;
    for (int y = 0; y < 64; y++)
      for (int x = 0; x < 128; x++)
        if (c->f.bits.constScanLine(y)[x] % 255)
          return 3;
  }
  auto normal = c->f.adjusted;
  auto toneSlider = w.rows["Tones"]->findChild<QSlider *>();
  auto initialBits = c->f.bits;
  toneSlider->setSliderDown(true);
  toneSlider->setValue(4);
  wait();
  if (c->f.adjusted == normal || c->f.bits == initialBits ||
      c->f.result.colorCount() != 2)
    return 68;
  toneSlider->setValue(256);
  wait();
  toneSlider->setSliderDown(false);
  if (c->f.adjusted != normal || c->f.bits != initialBits)
    return 69;
  auto original = c->f.original;
  w.values["PixelationPercent"]->setValue(50);
  wait();
  auto expectedHalf =
      normal.scaled(96, 48, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
          .scaled(normal.size(), Qt::IgnoreAspectRatio, Qt::FastTransformation)
          .convertToFormat(QImage::Format_Grayscale8);
  if (c->f.adjusted != expectedHalf)
    return 67;
  w.values["PixelationPercent"]->setValue(100);
  wait();
  if (c->f.original != original || normal == c->f.adjusted ||
      c->f.adjusted.size() != im.size() || c->f.result.size() != im.size() ||
      c->f.bits != dither(c->f.adjusted, w.d.p))
    return 49;
  for (int y = 0; y < im.height(); y++)
    for (int x = 0; x < im.width(); x++)
      if (c->f.adjusted.pixel(x, y) !=
          c->f.adjusted.pixel(x - x % 2, y - y % 2))
        return 50;
  w.values["PixelationPercent"]->setValue(0);
  wait();
  if (c->f.adjusted != normal)
    return 51;
  c->diameter = 1;
  c->tool = 2;
  c->dab({4, 4});
  w.stage->setCurrentIndex(1);
  c->tool = 2;
  c->brushBit = 0;
  c->dab({120, 50});
  w.set("Black", 83);
  w.set("Method", 1);
  wait();
  if (c->f.adjusted.constScanLine(4)[4] != 255 ||
      c->f.result.pixelIndex(120, 50) || !c->f.marked[1])
    return 4;
  c->selection = QRect(2, 2, 124, 60);
  w.crop();
  wait();
  if (c->f.adjusted.constScanLine(2)[2] != 255 ||
      c->f.result.pixelIndex(118, 48))
    return 10;
  w.history(false);
  wait();
  if (c->f.result.size() != im.size())
    return 11;
  w.saveState();
  w.d.size *= 2;
  w.changed();
  wait();
  if (c->f.adjusted.constScanLine(8)[8] != 255 ||
      c->f.result.pixelIndex(240, 100))
    return 13;
  w.history(false);
  wait();
  c->tool = 7;
  c->dab({120, 50});
  w.changed();
  wait();
  if (c->f.marked[1] ||
      c->f.result.pixelIndex(120, 50) != c->f.bits.constScanLine(50)[120] / 255)
    return 12;
  c->tool = 2;
  c->dab({120, 50});
  w.changed();
  wait();
  auto spot = w.top->findChild<QCheckBox *>("toneWarning");
  auto resultKey = c->f.result.cacheKey();
  auto revision = w.serial;
  spot->click();
  if (!c->spots || c->f.result.cacheKey() != resultKey || w.serial != revision)
    return 56;
  spot->click();
  auto toggle = w.top->findChild<QCheckBox *>("editSwitch");
  if (!toggle)
    return 40;
  toggle->click();
  if (!c->marks || !w.editsAction->isChecked())
    return 41;
  w.editsAction->trigger();
  if (c->marks || toggle->isChecked())
    return 42;
  auto prior = w.d.p;
  w.findChild<QAction *>("resetAll")->trigger();
  wait();
  if (w.d.p != defaults() || !c->f.marked[0] || !c->f.marked[1] ||
      w.info->text().contains('%'))
    return 43;
  w.history(false);
  wait();
  if (w.d.p != prior)
    return 44;
  if (!w.writeProject(base + ".dstudio"))
    return 5;
  auto expected = c->f.result;
  QFile saved(base + ".dstudio");
  if (!saved.open(QIODevice::ReadOnly) ||
      Preview::read(saved).convertToFormat(QImage::Format_ARGB32) !=
          Preview::thumbnail(expected).convertToFormat(QImage::Format_ARGB32))
    return 90;
  saved.close();
  bool recentVisible = false;
  QTimer::singleShot(0, &w, [&] {
    auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog)
      return;
    auto list = dialog->findChild<QListWidget *>();
    recentVisible =
        list && list->count() == 1 && list->currentItem() &&
        !list->currentItem()->icon().isNull() &&
        list->currentItem()->data(Qt::UserRole).toString() == saved.fileName();
    dialog->reject();
  });
  w.recentProjects({base + ".missing", saved.fileName()});
  if (!recentVisible)
    return 93;
  QImage large(2048, 1024, QImage::Format_RGB32);
  large.fill(Qt::black);
  QBuffer bytes;
  bytes.open(QIODevice::ReadWrite);
  if (!Preview::write(bytes, large) || !bytes.seek(0) ||
      Preview::read(bytes).size() != QSize(512, 256))
    return 91;
  bytes.buffer().truncate(16);
  if (!bytes.seek(0) || !Preview::read(bytes).isNull())
    return 92;
  w.dirty = false;
  w.load(base + ".dstudio");
  wait();
  if (c->f.overlay.pixelColor(4, 4).rgb() != editColors[2].rgb() ||
      c->f.overlay.pixelColor(120, 50).rgb() != editColors[2].rgb())
    return 37;
  if (expected != c->f.result)
    return 6;
  for (int i = 0; i < 3; i++) {
    auto file = base + QString::number(i) + (i == 2 ? ".webp" : ".png");
    if (!w.output(file, i))
      return 7;
    if (i < 2 && QImage(file).convertToFormat(QImage::Format_RGB32) !=
                     expected.convertToFormat(QImage::Format_RGB32))
      return 8;
    if (i == 2) {
      w.load(file);
      wait();
      if (w.d.src != expected.convertToFormat(QImage::Format_RGB32))
        return 9;
    }
  }
  // Opening additional documents must not replace dirty work or share history.
  w.set("Black", 47);
  wait();
  auto frame = w.c->f.result;
  auto historySize = w.undo.size();
  w.openDocuments({base + ".png", base + ".dstudio"});
  if (Studio::windows().size() != 3)
    return 71;
  auto projectWin = Studio::projectWindow(base + ".dstudio");
  if (!projectWin || projectWin == &w)
    return 72;
  w.openDocuments({base + ".dstudio"});
  if (Studio::windows().size() != 3)
    return 73;
  projectWin->set("Black", 65);
  if (!w.dirty || w.undo.size() != historySize ||
      w.d.p["Black"].toInt() != 47 || w.c->f.result != frame)
    return 74;
  auto reply = [](QMessageBox::StandardButton answer) {
    QTimer::singleShot(0, [answer] {
      if (auto box =
              qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
        box->button(answer)->click();
    });
  };
  reply(QMessageBox::Cancel);
  if (projectWin->close() || !projectWin->dirty)
    return 75;
  reply(QMessageBox::Save);
  if (!projectWin->close() || projectWin->dirty)
    return 76;
  for (auto doc : Studio::windows())
    if (doc != &w)
      doc->close();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  if (Studio::windows().size() != 1 || !w.isVisible())
    return 77;
  return 0;
}
class StudioApplication : public QApplication {
public:
  using QApplication::QApplication;
  bool event(QEvent *e) override {
    if (e->type() == QEvent::FileOpen) {
      auto file = static_cast<QFileOpenEvent *>(e)->file();
      if (file.isEmpty())
        return false;
      QTimer::singleShot(0, this, [file] {
        auto docs = Studio::windows();
        auto target = docs.isEmpty() ? Studio::newWindow() : docs.first();
        for (auto doc : docs)
          if (doc->d.src.isNull()) {
            target = doc;
            break;
          }
        target->openDocuments({file});
        if (!target->isVisible())
          target->show();
      });
      return true;
    }
    return QApplication::event(e);
  }
};
int main(int argc, char **argv) {
  StudioApplication app(argc, argv);
  app.setOrganizationName("pixelkarma");
  app.setOrganizationDomain("pixelkarma.com");
  app.setApplicationVersion(DITHER_VERSION);
  app.setDesktopFileName("com.pixelkarma.ditherstudio");
  app.setWindowIcon(QIcon(":/assets/DitherStudio.png"));
  app.setApplicationName("DitherStudio");
  if (!app.arguments().contains("--test")) {
    QSettings current;
    if (!current.contains("migratedLegacySettings")) {
      QSettings legacy("DitherStudio", "DitherStudio");
      for (const auto &key : legacy.allKeys())
        if ((key == "favorites" || key.startsWith("presets/")) &&
            !current.contains(key))
          current.setValue(key, legacy.value(key));
      current.setValue("migratedLegacySettings", true);
    }
  }
  app.setStyle("Fusion");
  QPalette p;
  p.setColor(QPalette::Window, QColor("#2b2b2b"));
  p.setColor(QPalette::Base, QColor("#1d1d1d"));
  p.setColor(QPalette::Button, QColor("#363636"));
  p.setColor(QPalette::Highlight, QColor("#69a9e8"));
  p.setColor(QPalette::HighlightedText, Qt::black);
  for (auto role :
       {QPalette::Text, QPalette::ButtonText, QPalette::WindowText}) {
    p.setColor(role, QColor("#e2e2e2"));
    p.setColor(QPalette::Disabled, role, QColor("#888888"));
  }
  app.setPalette(p);
  app.setStyleSheet(R"(
 QToolBar{background:#232323;border:0;padding:4px;spacing:2px}
 QToolButton,QPushButton{border:0;border-radius:3px;padding:6px 9px}
 QPushButton{background:#404040}
 QToolButton:hover,QPushButton:hover{background:#484848}
 QToolButton:checked{background:#344e67;color:#9bcfff}
 QToolBar:vertical QToolButton{min-width:20px;min-height:24px}
 QSlider::groove:horizontal{height:3px;background:#555}
 QSlider::sub-page:horizontal{background:#69a9e8}
 QSlider::handle:horizontal{background:#ddd;width:11px;margin:-4px 0;border-radius:5px}
 QSpinBox{padding:3px;background:#1d1d1d;border:1px solid #434343;border-radius:3px}
 QSplitter::handle{background:#202020}
 QStatusBar{background:#232323;color:#aaa}
 )");
  if (app.arguments().contains("--test")) {
    Studio w;
    return smoke(w);
  }
  auto w = Studio::newWindow();
  w->show();
  if (app.arguments().size() > 1)
    w->openDocuments(app.arguments().mid(1));
  return app.exec();
}
