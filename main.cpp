#include "controls.h"
#include "engine.h"
#include "icons.h"
#include "previews/preview.h"
#include <QtConcurrent>
#include <QtWidgets>
#include <webp/decode.h>
#include <webp/encode.h>
using namespace std;
void upgradeSettings(Map &p) {
  // Preserve the old inversion setting with the existing output endpoints.
  if (p.take("Invert").toBool())
    for (auto key : {"Low", "High"})
      p[key] = 255 - p.value(key).toInt();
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
struct Canvas : QWidget {
  Doc d;
  Frame f;
  double zoom = 1;
  bool fit = true, drag = false, pan = false, peek = false;
  QPointF offset, start, last, mouse, anchor, delta;
  QRect selection;
  int view = 2, tool = 0, diameter = 24, opacity = 100;
  static constexpr int Pencil = 2, Paintbrush = 3, Eraser = 7;
  bool eraseAll = false;
  int feather = 60;
  bool paintsColor() const { return tool == Pencil || tool == Paintbrush || tool == Bucket; }
  int brushGray = 0, backgroundGray = 255;
  int &paintColor(bool background) {
    return background ? backgroundGray : brushGray;
  }
  int brushSteps() const {
    return clamp(d.p.value("Tones", 256).toInt(), 2, 256);
  }
  int brushValue(bool background = false) const {
    int gray = background ? backgroundGray : brushGray;
    int steps = brushSteps() - 1;
    return qRound(qRound(gray * steps / 255.) * 255. / steps);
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
    if (!f.adjusted.rect().contains(hit))
      return false;
    if (f.adjusted.rect().contains(hit + step)) {
      sampleOffset += step;
      update();
    }
    return true;
  }
  // Zoom and sampling share the same pixels, independent of overlays and
  // display scaling.
  void drawLoupe(QPainter &p) const {
    const auto &image = f.adjusted;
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
    QString label = QString("Gray %1").arg(image.constScanLine(hit.y())[hit.x()]);
    p.drawText(QRect(grid + QPoint(0, side), QSize(side, 24)), Qt::AlignCenter,
               label);
    p.restore();
  }
  bool anchored = false;
  QRect initialCrop;
  int handle = -1;
  static constexpr int rotationHandle = 9;
  double angle = 0, initialAngle = 0;
  QTransform cropRotation() const {
    if (!angle)
      return {};
    const QRectF box(selection);
    const auto center = box.center();
    QTransform rotation;
    rotation.rotate(angle);
    // In image coordinates the rotated crop must fit on both axes.
    const auto bounds = rotation.inverted().mapRect(box).size();
    const double scale = max({1., bounds.width() / d.size.width(),
                              bounds.height() / d.size.height()});
    auto pivot = [scale](double pos, double span, double extent) {
      double margin = min(span / scale, extent) / 2;
      return clamp(pos, margin, extent - margin);
    };
    double x = pivot(center.x(), bounds.width(), d.size.width());
    double y = pivot(center.y(), bounds.height(), d.size.height());
    return QTransform::fromTranslate(-x, -y) * rotation *
           QTransform::fromScale(scale, scale) *
           QTransform::fromTranslate(center.x(), center.y());
  }
  static constexpr int Marquee = 10, Transform = 11, Move = 12;
  QPoint moveOffset, renderedOffset;
  Frame moveFrame;
  QFutureWatcher<Frame> moveWorker;
  bool moveBusy = false;
  int moveGeneration = 0;
  // Keep at most one composite in flight. Skip intermediate pointer positions.
  void previewMove() {
    if (moveBusy || moveOffset.isNull() || renderedOffset == moveOffset)
      return;
    auto region = marquee.isEmpty() ? QPainterPath() : selectedPixels();
    if (!marquee.isEmpty() && region.isEmpty())
      return;
    moveBusy = true;
    auto offset = moveOffset;
    connect(&moveWorker, &QFutureWatcher<Frame>::finished, this,
            [this, offset, generation = moveGeneration] {
      moveBusy = false;
      auto frame = moveWorker.future().takeResult();
      if (generation == moveGeneration && !moveOffset.isNull()) {
        moveFrame = std::move(frame);
        renderedOffset = offset;
        update();
      }
      previewMove();
    }, Qt::SingleShotConnection);
    moveWorker.setFuture(QtConcurrent::run([doc = d, region, offset]() mutable {
      doc.ensureLayers();
      auto shift = QTransform::fromTranslate(offset.x(), offset.y());
      if (!doc.layers[doc.selected].transformContent(doc.transform(), shift, region))
        return Frame{};
      return ::render(doc);
    }));
  }
  function<bool(QPoint)> commitMove;
  void cancelMove() {
    if (tool == Move && drag && !pan) {
      drag = false;
      ++moveGeneration;
      moveOffset = renderedOffset = {};
      moveFrame = {};
      update();
    }
  }
  bool painting() const { return tool >= Pencil && tool <= Bucket; }
  void updateToolCursor() {
    if (sampling || picking)
      setCursor(Qt::CrossCursor);
    else if (onDivider(mouse))
      setCursor(Qt::SplitHCursor);
    else if (painting() && tool != Bucket && !d.src.isNull() && (tool != 5 || anchored))
      setCursor(Qt::BlankCursor);
    else
      setCursor(tool == Move ? Qt::SizeAllCursor : tool ? Qt::CrossCursor : Qt::OpenHandCursor);
  }
  QRect marquee, transformStart;
  double marqueeAngle = 0;
  struct Placement {
    QRect rect;
    double degrees = 0;
  };
  QList<Placement> localUndo, localRedo;
  void transformHistory(bool forward) {
    auto &from = forward ? localRedo : localUndo;
    auto &to = forward ? localUndo : localRedo;
    if (from.isEmpty())
      return;
    drag = false;
    to.append(Placement{selection, angle});
    auto state = from.takeLast();
    selection = state.rect;
    angle = state.degrees;
    update();
  }
  void clearMarquee() {
    marquee = {};
    marqueeAngle = 0;
    if (tool == Marquee) {
      selection = {};
      angle = 0;
    }
  }
  static QTransform rotationAround(QRect rect, double degrees) {
    auto center = QRectF(rect).center();
    QTransform t;
    t.translate(center.x(), center.y());
    t.rotate(degrees);
    t.translate(-center.x(), -center.y());
    return t;
  }
  QTransform boxRotation() const {
    return tool == Transform || tool == Marquee
               ? rotationAround(selection, angle) : QTransform();
  }
  QPainterPath marqueePath() const {
    QPainterPath path;
    path.addRect(QRectF(marquee));
    return rotationAround(marquee, marqueeAngle).map(path);
  }
  QPainterPath selectedPixels() const {
    QPainterPath canvas;
    canvas.addRect(QRectF(QPointF(), d.size));
    return marquee.isEmpty() ? canvas : canvas.intersected(marqueePath());
  }
  QTransform movement() const {
    if (transformStart.isEmpty() ||
        (selection == transformStart && angle == marqueeAngle))
      return {};
    // The initial marquee rotation describes the selection, not a pixel edit.
    return rotationAround(transformStart, -marqueeAngle) *
           QTransform::fromTranslate(-transformStart.x(), -transformStart.y()) *
           QTransform::fromScale(double(selection.width()) / transformStart.width(),
                                 double(selection.height()) / transformStart.height()) *
           QTransform::fromTranslate(selection.x(), selection.y()) * boxRotation();
  }
  bool beginTransform() {
    if (d.src.isNull())
      return false;
    auto layer = d.layers.isEmpty() ? d.baseLayer() : d.layers.at(d.selected);
    if (!layer.visible || !layer.opacity)
      return false;
    auto content = layer.bounds(d.transform());
    if (content.isEmpty() ||
        (!marquee.isEmpty() && !selectedPixels().intersects(QRectF(content))))
      return false;
    transformStart = selection = marquee.isEmpty() ? content : marquee;
    angle = marqueeAngle;
    picking = 0;
    return true;
  }
  void previewTransform(QPainter &p, QRectF box, const QTransform &matrix) const {
    p.save();
    p.setClipRect(box);
    p.fillRect(box, Qt::white);
    auto view = d.transform();
    for (int i = 0; i < max(1, int(d.layers.size())); ++i) {
      auto layer = d.layers.isEmpty() ? d.baseLayer() : d.layers.at(i);
      if (!layer.visible || !layer.opacity)
        continue;
      auto draw = [&](QPainter &q) {
        if (i != d.selected) {
          layer.draw(q, view, true);
          return;
        }
        if (!marquee.isEmpty()) {
          q.save();
          QPainterPath canvas;
          canvas.addRect(box);
          q.setClipPath(canvas.subtracted(selectedPixels()), Qt::IntersectClip);
          layer.draw(q, view, true);
          q.restore();
        }
        q.save();
        q.setTransform(matrix, true);
        if (!marquee.isEmpty())
          q.setClipPath(selectedPixels(), Qt::IntersectClip);
        layer.draw(q, view, true);
        q.restore();
      };
      p.setOpacity(layer.opacity / 100.);
      if (layer.opacity == 100 && layer.tone.target == ToneAlpha::Off) {
        draw(p);
      } else {
        // Isolate the layer at viewport resolution so overlapping image and
        // paint pixels receive the same opacity as the committed composite.
        QImage buffer(size(), QImage::Format_ARGB32_Premultiplied);
        buffer.fill(0);
        QPainter group(&buffer);
        group.setTransform(p.transform());
        draw(group);
        group.end();
        layer.tone.apply(buffer);
        p.save();
        p.resetTransform();
        p.drawImage(0, 0, buffer);
        p.restore();
      }
    }
    p.restore();
  }
  void adjustTransform(bool proportional) {
    if (handle == rotationHandle) {
      adjustCrop();
      return;
    }
    auto delta = (mouse - start) / zoom;
    if (handle == 4) {
      selection = initialCrop.translated(delta.toPoint());
      return;
    }
    int sx = handle % 3 - 1, sy = handle / 3 - 1;
    QTransform rotation;
    rotation.rotate(angle);
    delta = rotation.inverted().map(delta);
    double w = initialCrop.width(), h = initialCrop.height();
    double nw = clamp(w + sx * delta.x(), 1., 32000.);
    double nh = clamp(h + sy * delta.y(), 1., 32000.);
    if (proportional) {
      double scale = abs(nw / w - 1) > abs(nh / h - 1) ? nw / w : nh / h;
      scale = min(scale, 32000. / max(w, h));
      nw = max(1., round(w * scale));
      nh = max(1., round(h * scale));
    }
    auto center = QRectF(initialCrop).center() +
                  rotation.map(QPointF(sx * (nw - w), sy * (nh - h)) / 2);
    selection = QRect(qRound(center.x() - nw / 2), qRound(center.y() - nh / 2),
                      qRound(nw), qRound(nh));
  }
  // The nine positions form a 3x3 grid. The center moves the selection.
  QPointF grip(int i) const {
    if (i == rotationHandle) {
      QTransform direction;
      if (tool == Transform || tool == Marquee)
        direction.rotate(angle);
      return grip(1) + direction.map(QPointF(0, -16));
    }
    auto point = QPointF(selection.topLeft()) +
                 QPointF(selection.width() * (i % 3) * .5,
                         selection.height() * (i / 3) * .5);
    return origin() + zoom * boxRotation().map(point);
  }
  int gripAt(QPointF pos) const {
    if ((tool != 1 && tool != Transform && tool != Marquee) || selection.isEmpty())
      return -1;
    if (QLineF(pos, grip(rotationHandle)).length() <= 8)
      return rotationHandle;
    if (tool >= Marquee && QLineF(pos, grip(4)).length() <
        min(5., min(selection.width(), selection.height()) * zoom * .3))
      return 4;
    int best = -1;
    double distance = tool >= Marquee ? 10 : 9;
    for (int i = 0; i < 9; i++)
      if (i != 4) {
        double d = QLineF(pos, grip(i)).length();
        if (d < distance) {
          best = i;
          distance = d;
        }
      }
    return best >= 0 ? best : QRectF(selection).contains(boxRotation().inverted().map(pixel(pos))) ? 4 : -1;
  }
  void adjustCrop() {
    if (handle == rotationHandle) {
      auto center = grip(4);
      angle = remainder(initialAngle + QLineF(center, start).angle() -
                            QLineF(center, mouse).angle(), 360.);
      return;
    }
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
    selection =
        QRect(qRound(ax + (sx - 1) * w * .5), qRound(ay + (sy - 1) * h * .5),
              max(1, qRound(w)), max(1, qRound(h)))
            .intersected(QRect({}, d.size));
  }
  int picking = 0;
  function<void(int, int)> pick;
  function<void()> change, snapshot, status, cropNow;
  void beginCrop() {
    selection = QRect({}, d.size);
    picking = 0;
    fit = true;
    scaleFit();
  }
  void clearCrop() {
    localUndo.clear();
    localRedo.clear();
    if (selection.isValid())
      drag = false;
    angle = 0;
    selection = {};
  }
  function<void(QStringList)> openPaths;
  Canvas() {
    previewTimer.setSingleShot(true);
    connect(&previewTimer, &QTimer::timeout, this, &Canvas::startTipPreview);
    connect(&previewWorker, &QFutureWatcher<TipPreview>::finished, this,
            [this] {
              previewBusy = false;
              preview = previewWorker.result();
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
    return tool != Transform && tool != Marquee && view == 3 && !peek && !picking && !r.isEmpty() &&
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
                 "Drop an image here");
      return;
    }
    q.translate(origin());
    q.scale(zoom, zoom);
    QRectF box(QPointF(), d.size);
    q.save();
    if (tool == 1 && angle) {
      q.setClipRect(box);
      q.setTransform(cropRotation(), true);
    }
    q.setRenderHint(QPainter::SmoothPixmapTransform, zoom < 1 || (tool == 1 && angle));
    const auto &display = tool == Move && !moveOffset.isNull() && !moveFrame.result.isNull()
                              ? moveFrame : f;
    if (display.result.hasAlphaChannel())
      drawChecker(q, box);
    int mode = peek ? 1 : view;
    q.drawImage(box, mode == 0   ? display.original
                     : mode == 1 ? display.adjusted
                                 : display.result);
    if (mode == 3 && tool != Transform) {
      q.save();
      auto split = QRectF(0, 0, (divider() - origin().x()) / zoom, box.height());
      q.setTransform(cropRotation().inverted(), true);
      q.setClipRect(split, Qt::IntersectClip);
      q.setTransform(cropRotation(), true);
      q.drawImage(box, display.adjusted);
      q.restore();
    }
    q.setRenderHint(QPainter::SmoothPixmapTransform, false);
    q.restore();
    if (tool == Transform && !selection.isEmpty())
      previewTransform(q, box, movement());
    const QColor red("#ff3333");
    if (!marquee.isEmpty() && (painting() || tool == 0 || tool == Move)) {
      q.setPen(QPen(red, 2 / zoom));
      q.drawPath(marqueePath().translated(moveOffset));
    }
    if (!selection.isEmpty()) {
      auto outline = boxRotation().map(QPolygonF(QRectF(selection)));
      if (tool == 1) {
        QPainterPath path;
        path.addRect(box);
        path.addRect(selection);
        q.fillPath(path, QColor(0, 0, 0, 150));
        q.setPen(QPen(Qt::black, 0));
        q.drawPolygon(outline);
        q.setPen(QPen(Qt::white, 0, Qt::DashLine));
      } else {
        q.setPen(QPen(red, 2 / zoom));
      }
      q.drawPolygon(outline);
      q.save();
      q.resetTransform();
      const double half = tool == 1 ? 4 : 6;
      q.setPen(tool == 1 ? QColor("#232323") : red);
      q.setBrush(tool == 1 ? QColor(Qt::white) : red);
      for (int i = 0; i < 9; i++)
        if (i != 4)
          q.drawRect(QRectF(grip(i) - QPointF(half, half), QSizeF(2 * half, 2 * half)));
      q.setRenderHint(QPainter::Antialiasing);
      auto knob = grip(rotationHandle);
      q.setPen(QPen(tool == 1 ? QColor(Qt::white) : red, 2));
      q.drawLine(grip(1), knob);
      q.setBrush(QColor("#232323"));
      q.drawEllipse(knob, 6, 6);
      q.restore();
    }
    if (mode == 3 && tool != Transform && tool != Marquee && !visibleImage().isEmpty()) {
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
    if (canPreviewTip())
      drawTipPreview(q, mode);
    if (tool == 5 && anchored && !sampling) {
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
    if (paintsColor() && sampling && !drag && !picking && underMouse()) {
      drawLoupe(q);
      return;
    }
    if (painting() && tool != Bucket && !picking && underMouse() && !splitting &&
        (sampling || !onDivider(mouse))) {
      q.setRenderHint(QPainter::Antialiasing);
      for (auto color : {Qt::black, Qt::white}) {
        q.setPen(QPen(color, (color == Qt::black ? 3. : 1.) / zoom));
        auto center =
            tool == 5 && anchored && !sampling
                ? QRectF(cloneTarget(pixelPoint(pixel(mouse)), diameter))
                      .center()
                : tipCenter(pixel(mouse));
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
  struct PreviewKey {
    QPoint point, offset;
    int size = 0, opacity = 0;
    Shape shape = Circle;
    int threshold = -1;
    qint64 adjusted = 0, result = 0, mask = 0;
    int tool = 0;
    bool allLayers = false;
    QPointF center;
    int feather = 0, gray = 0, layer = 0;
    QPainterPath selection;
    bool operator==(const PreviewKey &) const = default;
  };
  struct TipPreview {
    PreviewKey key;
    QImage adjusted, result;
    QRegion clip;
    QImage original;
  };
  TipPreview preview;
  QTimer previewTimer;
  QFutureWatcher<TipPreview> previewWorker;
  bool previewBusy = false;
  QPointF tipCenter(QPointF at) const {
    if ((tool == Paintbrush || tool == Eraser) &&
        (diameter == 1 || (feather && diameter <= 3)))
      return QPointF(pixelPoint(at)) + QPointF(.5, .5);
    return at;
  }
  PreviewKey previewKey() const { return tipKey(pixel(mouse)); }
  PreviewKey tipKey(QPointF at) const {
    auto point = pixelPoint(at);
    return {point,
            pixelPoint(anchor) - point,
            diameter,
            opacity,
            shape,
            contiguous ? tolerance : -1,
            f.adjusted.cacheKey(),
            f.result.cacheKey(),
            d.layers.isEmpty() ? 0 : d.layers.at(d.selected).paint.cacheKey(),
            tool, tool == Eraser && eraseAll,
            tool == 5 ? QPointF(point) + QPointF(.5, .5) : tipCenter(at),
            feather, tool == Eraser ? 0 : brushValue(), d.selected,
            marquee.isEmpty() ? QPainterPath() : selectedPixels()};
  }
  bool canPreviewTip() const {
    return (tool == Eraser || (tool == Paintbrush && opacity) || (tool == 5 && anchored)) &&
           !sampling && underMouse() && !drag &&
           ((tool == Eraser && eraseAll) || d.layers.isEmpty() || (d.layers.at(d.selected).visible &&
                                           d.layers.at(d.selected).opacity)) &&
           (marquee.isEmpty() || marqueePath().contains(
               QPointF(pixelPoint(pixel(mouse))) + QPointF(.5, .5))) &&
           !splitting && !picking && !onDivider(mouse) &&
           f.adjusted.size() == d.size &&
           f.adjusted.rect().contains(pixelPoint(pixel(mouse)));
  }
  static void hardTip(QPainter &p, Shape shape, QPointF center, int size, QColor color) {
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    if (size == 1)
      p.drawRect(QRect(pixelPoint(center), QSize(1, 1)));
    else
      drawShape(p, shape, center, size);
  }
  static Stamp previewStamp(const QImage &source, const PreviewKey &key) {
    if (key.tool == 5)
      return cloneStamp(source, key.point, key.offset, key.size, key.shape);
    auto area = QRectF(key.center - QPointF(key.size, key.size) * .5,
                       QSizeF(key.size, key.size)).toAlignedRect().intersected(source.rect());
    if (area.isEmpty())
      return {};
    if (key.feather && key.size > 1)
      return {area, tipPatch(area, key.center, key.gray, key.size, key.shape, key.feather)};
    QImage patch(area.size(), QImage::Format_ARGB32_Premultiplied);
    patch.fill(0);
    QPainter p(&patch);
    p.translate(-area.topLeft());
    p.setRenderHint(QPainter::Antialiasing, key.size > 1);
    hardTip(p, key.shape, key.center, key.size, QColor(key.gray, key.gray, key.gray));
    p.end();
    return {area, patch};
  }
  // Re-render a hypothetical single dab on a private document. Diffusion
  // depends on pixels outside the brush, so cropping before rendering is wrong.
  static TipPreview predictTip(Doc doc, Frame frame, PreviewKey key) {
    auto src = doc;
    auto stamp = previewStamp(frame.adjusted, key);
    if (stamp.dest.isEmpty())
      return {};
    QRegion clip;
    if (key.threshold >= 0) {
      clip = localClip(
          connectedArea(frame.adjusted,
                        key.point, key.threshold),
          stamp.dest);
    }
    QImage base, strength;
    if (key.tool == Eraser) {
      QMap<int, EraseStroke> strokes;
      eraseLayers(doc, key, clip, strokes);
    } else {
      paintLayer(doc, key.tool, key.size, false, base, strength,
              key.center,
              [&](QPainter &p, QPoint) {
                if (key.selection.isEmpty())
                  p.setClipRect(QRect({}, doc.size));
                else
                  p.setClipPath(key.selection);
                if (key.threshold >= 0)
                  p.setClipRegion(clip, Qt::IntersectClip);
                p.setOpacity(key.opacity / 100.);
                p.setRenderHint(QPainter::Antialiasing, key.size > 1);
                if (key.tool == Paintbrush && (!key.feather || key.size == 1)) {
                  hardTip(p, key.shape, key.center, key.size, QColor(key.gray, key.gray, key.gray));
                } else
                  p.drawImage(stamp.dest.topLeft(), stamp.patch);
              });
    }
    auto after = ::render(doc, src, frame);
    return {key, after.adjusted.copy(stamp.dest), after.result.copy(stamp.dest),
            clip, key.tool == Eraser ? after.original.copy(stamp.dest) : QImage()};
  }
  void startTipPreview() {
    if (!canPreviewTip() || previewBusy ||
        preview.key == previewKey())
      return;
    previewBusy = true;
    previewWorker.setFuture(
        QtConcurrent::run(&Canvas::predictTip, d, f, previewKey()));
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
  void drawTipPreview(QPainter &p, int mode) {
    auto key = previewKey();
    if (!marquee.isEmpty() && key.selection.isEmpty())
      return;
    if ((contiguous || tool == Eraser) && preview.key != key) {
      if (!previewBusy && !previewTimer.isActive())
        previewTimer.start(tool == Eraser ? 16 : 32);
      return;
    }
    auto stamp = previewStamp(f.adjusted, key);
    if (stamp.dest.isEmpty())
      return;
    p.save();
    p.setClipRect(QRect({}, d.size));
    if (!key.selection.isEmpty())
      p.setClipPath(key.selection, Qt::IntersectClip);
    if (contiguous)
      p.setClipRegion(preview.clip, Qt::IntersectClip);
    bool ready = preview.key == key && !preview.result.isNull();
    if (f.result.hasAlphaChannel() && ready) {
      // Restore the backing checker only inside the actual stamp footprint.
      QRegion footprint;
      auto center = QRectF(cloneTarget(key.point, key.size)).center() - stamp.dest.topLeft();
      for (int y = 0; y < stamp.patch.height(); ++y) {
        auto row = reinterpret_cast<const QRgb *>(stamp.patch.constScanLine(y));
        int start = -1;
        for (int x = 0; x <= stamp.patch.width(); ++x) {
          if (x < stamp.patch.width() &&
              (key.tool != 5 ? qAlpha(row[x]) != 0
                         : distanceToEdge(key.shape, x + .5 - center.x(),
                                          y + .5 - center.y()) <= key.size * .5)) {
            if (start < 0)
              start = x;
          } else if (start >= 0) {
            footprint += QRect(stamp.dest.x() + start, stamp.dest.y() + y, x - start, 1);
            start = -1;
          }
        }
      }
      p.setClipRegion(footprint, Qt::IntersectClip);
      drawChecker(p, stamp.dest);
    }
    if (ready) {
      bool adjusted = mode == 0 || mode == 1;
      auto image = (mode == 0 && tool == Eraser ? preview.original
                     : adjusted ? preview.adjusted : preview.result)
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
      double layerOpacity = d.layers.isEmpty() ? 1. : d.layers.at(d.selected).opacity / 100.;
      p.setOpacity(opacity / 100. * layerOpacity);
      if (!previewBusy && !previewTimer.isActive())
        previewTimer.start(32);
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
  bool contiguous = false, fillContiguous = true;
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
    return flood(src, seed, threshold, [](QRect) {});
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
  static QImage tipPatch(QRect area, QPointF center, int gray, int diameter,
                         Shape shape, int feather, const QImage &toneSource = {},
                         int tolerance = 0) {
    QImage patch(area.size(), QImage::Format_ARGB32_Premultiplied);
    const double radius = diameter * .5;
    const double fade = max(1., radius * feather / 100.);
    for (int y = area.top(); y <= area.bottom(); ++y) {
      const auto src = toneSource.isNull() ? nullptr : toneSource.constScanLine(y);
      auto row = reinterpret_cast<QRgb *>(patch.scanLine(y - area.top()));
      for (int x = area.left(); x <= area.right(); ++x) {
        double distance = distanceToEdge(shape, x + .5 - center.x(),
                                         y + .5 - center.y());
        int alpha = 255;
        if ((src && abs(src[x] - gray) > tolerance) ||
            (diameter > 1 && distance > radius))
          alpha = 0;
        else if (feather && diameter > 1) {
          double t = clamp((radius - distance) / fade, 0., 1.);
          alpha = qRound(255 * t * t * (3 - 2 * t));
        }
        row[x - area.left()] = qPremultiply(qRgba(gray, gray, gray, alpha));
      }
    }
    return patch;
  }
  struct EraseStroke {
    QImage base, coverage;
  };
  QMap<int, EraseStroke> erasing;
  static void eraseLayers(Doc &d, const PreviewKey &key, const QRegion &clip,
                          QMap<int, EraseStroke> &erasing) {
    if (key.threshold >= 0 && clip.isEmpty())
      return;
    d.ensureLayers();
    auto view = d.transform();
    auto center = key.center;
    int diameter = key.size, feather = key.feather;
    auto shape = key.shape;
    auto area = QRectF(center - QPointF(diameter, diameter) * .5,
                       QSizeF(diameter, diameter)).toAlignedRect().intersected(QRect({}, d.size));
    QImage patch;
    if (feather && diameter > 1)
      patch = tipPatch(area, center, 0, diameter, shape, feather);
    auto draw = [&](QPainter &p, QPoint) {
      if (key.selection.isEmpty())
        p.setClipRect(QRect({}, d.size));
      else
        p.setClipPath(key.selection);
      if (!clip.isEmpty())
        p.setClipRegion(clip, Qt::IntersectClip);
      p.setOpacity(key.opacity / 100.);
      p.setRenderHint(QPainter::Antialiasing, diameter > 1);
      if (patch.isNull())
        hardTip(p, shape, center, diameter, Qt::black);
      else
        p.drawImage(area.topLeft(), patch);
    };
    // Image and paint can have different scales, rotations and offsets.
    auto erase = [&](int id, QImage &pixels, QTransform position) {
      if (pixels.isNull())
        return;
      auto &stroke = erasing[id];
      blendDab(pixels, (position * view).inverted(), Eraser, diameter, true,
               stroke.base, stroke.coverage, center, draw);
    };
    for (int i = 0; i < d.layers.size(); ++i) {
      if (!key.allLayers && i != d.selected)
        continue;
      auto &layer = d.layers[i];
      erase(i * 2, layer.image, layer.position);
      erase(i * 2 + 1, layer.paint, layer.paintPosition);
    }
  }
  void dab(QPointF at) {
    if (tool == Eraser) {
      auto key = tipKey(at);
      if (!QRect({}, d.size).contains(key.point) || (!marquee.isEmpty() && key.selection.isEmpty()))
        return;
      if (!drag)
        erasing.clear();
      auto clip = strokeArea.isNull() ? QRegion() :
          localClip(strokeArea, cloneTarget(key.point, diameter).adjusted(-2, -2, 2, 2));
      eraseLayers(d, key, clip, erasing);
      return;
    }
    int v = paintsColor() ? brushValue() : 0;
    paintLayer(d, tool, diameter, drag, strokeBase, coverage, at,
              [&](QPainter &q, QPoint point) {
                drawDab(q, at, point, v);
              });
  }
  template <typename Paint>
  static void paintLayer(Doc &d, int tool, int diameter, bool drag,
                        QImage &strokeBase, QImage &coverage, QPointF at,
                        Paint paint) {
    auto point = pixelPoint(at);
    if (!QRect({}, d.size).contains(point))
      return;
    d.ensureLayers();
    auto &layer = d.layers[d.selected];
    auto t = d.transform();
    if ((!drag || coverage.isNull()) && !layer.preparePaint(t, d.size))
      return;
    auto &m = layer.paint;
    auto mapping = (layer.paintPosition * t).inverted();
    if (tool == Bucket) {
      QPainter q(&m);
      q.setTransform(mapping);
      paint(q, point);
      return;
    }

    blendDab(m, mapping, tool, diameter, drag, strokeBase, coverage, at, paint);
  }
  template <typename Paint>
  static void blendDab(QImage &m, const QTransform &mapping, int tool, int diameter,
                       bool drag, QImage &strokeBase, QImage &coverage, QPointF at,
                       Paint paint) {
    auto point = pixelPoint(at);
    const double extent = diameter * .5 + 2;
    auto bounds = mapping
                      .mapRect(QRectF(at.x() - extent, at.y() - extent,
                                      2 * extent, 2 * extent))
                      .toAlignedRect()
                      .intersected(m.rect());
    if (bounds.isEmpty())
      return;
    if (tool == Eraser && m.format() != QImage::Format_ARGB32_Premultiplied)
      m = m.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    // Measure coverage in mask coordinates, including scaled or rotated crops.
    // Keep the strongest dab at each pixel, always blended over the mask as it
    // was at mouse-down. A soft edge can still be filled by the brush centre.
    if (!drag || coverage.size() != m.size()) {
      strokeBase = m;
      coverage = QImage(m.size(), QImage::Format_Grayscale8);
      coverage.fill(0);
    }
    QImage ink(bounds.size(), QImage::Format_ARGB32_Premultiplied);
    ink.fill(0);
    {
      QPainter q(&ink);
      q.setTransform(mapping *
                     QTransform::fromTranslate(-bounds.x(), -bounds.y()));
      paint(q, point);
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
        int retained = 255 - a;
        auto scale = [retained](int v) { return (v * retained + 127) / 255; };
        int alpha = scale(qAlpha(original[x]));
        if (tool == Eraser) {
          result[x] = qRgba(scale(qRed(original[x])), scale(qGreen(original[x])),
                            scale(qBlue(original[x])), alpha);
          continue;
        }
        int gray = qRed(dab[x]) + scale(qRed(original[x]));
        alpha += a;
        result[x] = qRgba(gray, gray, gray, alpha);
      }
    }
  }
  void drawDab(QPainter &q, QPointF at, QPoint point, int v) {
    if (marquee.isEmpty())
      q.setClipRect(QRect({}, d.size));
    else
      q.setClipPath(selectedPixels());
    q.setPen(Qt::NoPen);
    QColor color(v, v, v);
    q.setOpacity(opacity / 100.);
    q.setRenderHint(QPainter::Antialiasing, diameter > 1);
    if (tool == Bucket) {
      q.setOpacity(1);
      q.setRenderHint(QPainter::Antialiasing, false);
      auto fill = [&](QRect span) {
        q.fillRect(span, color);
      };
      if (fillContiguous) {
        flood(f.adjusted, point, tolerance, fill);
      } else {
        const int seed = f.adjusted.constScanLine(point.y())[point.x()];
        for (int y = 0; y < f.adjusted.height(); ++y) {
          const auto row = f.adjusted.constScanLine(y);
          int start = -1;
          for (int x = 0; x <= f.adjusted.width(); ++x) {
            if (x < f.adjusted.width() && abs(row[x] - seed) <= tolerance) {
              if (start < 0)
                start = x;
            } else if (start >= 0) {
              fill(QRect(start, y, x - start, 1));
              start = -1;
            }
          }
        }
      }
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
    if (tool == MatchTone || (tool == Paintbrush && feather && diameter > 1)) {
      if (tool == MatchTone && (toneSource.isNull() || !opacity))
        return;
      if (feather && diameter <= 3)
        at = QPointF(point) + QPointF(.5, .5);
      auto area = diameter == 1
                      ? QRect(point, QSize(1, 1))
                      : QRectF(at - QPointF(diameter * .5, diameter * .5),
                               QSizeF(diameter, diameter))
                            .toAlignedRect()
                            .intersected(QRect({}, d.size));
      if (area.isEmpty())
        return;
      auto patch = tipPatch(area, at, tool == MatchTone ? baseTone : v,
                            diameter, shape, feather,
                            tool == MatchTone ? toneSource : QImage(), tolerance);
      q.drawImage(area.topLeft(), patch);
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
      return;
    }
    if (tool == 5) {
      auto stamp =
          cloneStamp(cloneSource, point, delta.toPoint(), diameter, shape);
      if (stamp.dest.isEmpty())
        return;
      q.drawImage(stamp.dest.topLeft(), stamp.patch);
      return;
    }
    hardTip(q, shape, at, diameter, color);
  }
  static bool controlClick(const QMouseEvent *e) {
    // Qt maps the physical Control key on macOS to Meta.
#ifdef Q_OS_MAC
    if (e->modifiers().testFlag(Qt::MetaModifier))
      return true;
#endif
    return e->modifiers().testFlag(Qt::ControlModifier);
  }
  void mousePressEvent(QMouseEvent *e) override {
    if (controlClick(e))
      return;
#ifdef Q_OS_MAC
    // A macOS Control-click may arrive as a right press with no modifiers.
    if (paintsColor() && e->button() == Qt::RightButton)
      return;
#endif
    if (d.src.isNull())
      return;
    if (!sampling || mouse != e->position())
      sampleOffset = {};
    start = last = mouse = e->position();
    if (paintsColor() && !picking && e->button() != Qt::MiddleButton &&
        (e->modifiers().testFlag(Qt::AltModifier) || e->button() == Qt::RightButton)) {
      drag = false;
      const auto hit = brushPixel();
      const auto &image = f.adjusted;
      if (image.size() == d.size && image.rect().contains(hit)) {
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
    initialAngle = angle;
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
      updateToolCursor();
      return;
    }
    pan = tool == 0 || e->button() == Qt::MiddleButton;
    drag = true;
    if (pan || tool == 1 || tool == Transform)
      return;
    if (tool == Move) {
      const auto layer = d.layers.isEmpty() ? d.baseLayer() : d.layers.at(d.selected);
      moveOffset = {};
      drag = e->button() == Qt::LeftButton && QRect({}, d.size).contains(hit) &&
             layer.visible && layer.opacity && (!layer.image.isNull() || !layer.paint.isNull()) &&
             (marquee.isEmpty() || marqueePath().contains(QPointF(hit) + QPointF(.5, .5)));
      return;
    }
    if (tool == Marquee) {
      if (handle < 0)
        clearMarquee();
      update();
      return;
    }
    if ((!d.layers.isEmpty() && !d.layers.at(d.selected).visible &&
         !(tool == Eraser && eraseAll)) ||
        (!marquee.isEmpty() && !e->modifiers().testFlag(Qt::AltModifier) &&
         !marqueePath().contains(QPointF(hit) + QPointF(.5, .5)))) {
      drag = false;
      return;
    }
    if (f.adjusted.size() != d.size || !f.adjusted.rect().contains(hit)) {
      drag = false;
      return;
    }
    if ((e->modifiers() & Qt::AltModifier) || e->button() == Qt::RightButton ||
        (tool == 5 && !anchored)) {
      anchor = pos;
      anchored = true;
      updateToolCursor();
      update();
      drag = false;
      status();
      return;
    }
    coverage = strokeBase = {};
    erasing.clear();
    strokeArea = {};
    if (contiguous && tool != Bucket) {
      strokeArea = connectedArea(f.adjusted, hit, tolerance);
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
    if (tool == 5)
      cloneSource = f.adjusted;
    snapshot();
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
        (paintsColor() || tool == 5) && e->modifiers().testFlag(Qt::AltModifier);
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
        Qt::SizeBDiagCursor, Qt::SizeVerCursor, Qt::SizeFDiagCursor,
        Qt::PointingHandCursor};
    int hover = gripAt(mouse);
    if (!drag && hover >= 0 && (hover != 4 || !onDivider(mouse))) {
      if (tool >= Marquee && hover != 4 && hover != rotationHandle) {
        static const Qt::CursorShape directions[] = {
            Qt::SizeHorCursor, Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor};
        static constexpr int axes[] = {1, 2, 3, 0, 0, 0, 3, 2, 1};
        setCursor(directions[(axes[hover] + qRound(angle / 45.) + 4) % 4]);
      } else {
        setCursor(cursors[hover]);
      }
    } else if (!drag)
      updateToolCursor();
    if (drag) {
      if (pan)
        panBy(mouse - last);
      else if (tool == Move) {
        moveOffset = ((mouse - start) / zoom).toPoint();
        previewMove();
      } else if (tool == Marquee) {
        if (handle < 0)
          selection = QRect(pixelPoint(pixel(start)), pixelPoint(pixel(mouse)))
                          .normalized().intersected(QRect({}, d.size));
        else
          adjustTransform(e->modifiers().testFlag(Qt::ShiftModifier));
        marquee = selection;
        marqueeAngle = angle;
      } else if (tool == Transform) {
        if (handle >= 0)
          adjustTransform(e->modifiers().testFlag(Qt::ShiftModifier));
      } else if (tool == 1) {
        if (handle >= 0)
          adjustCrop();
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
    if (tool == Move && drag && !pan) {
      auto offset = moveOffset;
      auto lastPreview = std::move(moveFrame);
      cancelMove();
      if (!offset.isNull() && commitMove(offset) && !lastPreview.result.isNull())
        f = std::move(lastPreview);
    }
    if (tool == Transform && drag && !pan && handle >= 0 &&
        (initialCrop != selection || initialAngle != angle)) {
      localUndo.append(Placement{initialCrop, initialAngle});
      localRedo.clear();
    }
    toneSource = strokeArea = {};
    coverage = strokeBase = {};
    erasing.clear();
    drag = splitting = false;
    updateToolCursor();
    update();
  }
  void mouseDoubleClickEvent(QMouseEvent *e) override {
    if (!controlClick(e) && tool == 1 && selection.isValid() && gripAt(mouse) == 4)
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
  QLabel *info = new QLabel;
  QComboBox *method = new QComboBox, *channel = new QComboBox;
  QWidget *options = new QWidget;
  QWidget *modes = new QWidget;
  static constexpr int controlHeight = 36;
  QScrollArea *toolScroll = new QScrollArea;
  QToolButton *previousOptions = new QToolButton, *nextOptions = new QToolButton;
  struct BrushSettings {
    int size = 24, opacity = 100, feather = 0;
  };
  QMap<int, BrushSettings> brushSettings{{Canvas::Paintbrush, {24, 100, 60}}};
  struct GrayPicker : QSlider {
    GrayPicker() : QSlider(Qt::Horizontal) {}
    void pick(QMouseEvent *e) {
      setValue(QStyle::sliderValueFromPosition(minimum(), maximum(),
               qRound(e->position().x()) - 5, width() - 10));
    }
    void mousePressEvent(QMouseEvent *e) override {
      if (e->button() == Qt::LeftButton) {
        setSliderDown(true);
        pick(e);
      }
    }
    void mouseMoveEvent(QMouseEvent *e) override {
      if (isSliderDown())
        pick(e);
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
      if (isSliderDown()) {
        pick(e);
        setSliderDown(false);
      }
    }
  };
  QSlider *graySlider = new GrayPicker;
  QToolButton *currentColor = new QToolButton, *backColor = new QToolButton;
  QMenu *picker = nullptr;
  bool editingBackground = false;
  void changeColors(bool reset) {
    auto &front = c->paintColor(false);
    auto &back = c->paintColor(true);
    if (reset) {
      front = 0;
      back = 255;
    } else {
      swap(front, back);
    }
    updateBrushColor();
  }
  QWidget *paletteStrip = new QWidget;
  QGridLayout *colors = new QGridLayout(paletteStrip);
  QList<QToolButton *> tones;
  static QIcon colorIcon(QColor color) {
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
    return QIcon(swatch);
  }
  void updateBrushColor() {
    c->update();
    if (!picker)
      return;
    for (bool background : {false, true}) {
      int value = c->brushValue(background);
      QString tone = QString("Gray %1").arg(value);
      auto swatch = background ? backColor : currentColor;
      swatch->setIcon(colorIcon(QColor(value, value, value)));
      swatch->setToolTip((background ? "Background · " : "Foreground · ") + tone);
    }
    const int count = c->brushSteps();
    const int gray = c->brushValue(editingBackground);
    const bool palette = count <= 16;
    graySlider->setVisible(!palette);
    paletteStrip->setVisible(palette);
    if (!palette) {
      QSignalBlocker blocker(graySlider);
      graySlider->setRange(0, count - 1);
      graySlider->setValue(qRound(gray * (count - 1) / 255.));
      return;
    }
    const int columns = min(count, 8);
    for (int i = 0; i < tones.size(); ++i) {
      auto cell = tones[i];
      cell->setVisible(i < count);
      if (i >= count)
        continue;
      int value = qRound(i * 255. / (count - 1));
      const QString name = QString("Gray %1").arg(value);
      QColor color(value, value, value);
      cell->setIcon(colorIcon(color));
      cell->setFixedSize(26, 26);
      cell->setIconSize(cell->size() - QSize(4, 4));
      cell->setChecked(gray == value);
      cell->setToolTip(name);
      cell->setAccessibleName(name);
      colors->addWidget(cell, i / columns, i % columns);
    }
  }
  void setupColors() {
    auto pair = new QWidget;
    pair->setFixedSize(34, 38);
    left->addWidget(pair);
    picker = new QMenu(this);
    auto row = new QWidget;
    auto line = new QHBoxLayout(row);
    line->setContentsMargins(7, 6, 7, 6);
    auto choices = new QWidgetAction(picker);
    choices->setDefaultWidget(row);
    picker->addAction(choices);
    for (bool background : {true, false}) {
      auto button = background ? backColor : currentColor;
      button->setParent(pair);
      button->setAccessibleName(background ? "Background color" : "Foreground color");
      button->setGeometry(background ? 13 : 0, background ? 15 : 2, 21, 21);
      button->setIconSize({18, 18});
      button->setStyleSheet("QToolButton{min-width:0;min-height:0;padding:0;"
                            "border:1px solid #999;background:#222;}"
                            "QToolButton:hover{border-color:#69a9e8;}");
      connect(button, &QToolButton::clicked, this, [this, pair, background] {
        editingBackground = background;
        updateBrushColor();
        picker->popup(pair->mapToGlobal(QPoint(pair->width() + 5, 0)));
      });
    }
    for (bool reset : {false, true}) {
      auto button = new QToolButton(pair);
      button->setGeometry(reset ? 0 : 21, reset ? 23 : 2, 13, 13);
      button->setToolTip(reset ? "Default colors (D)" : "Swap colors (X)");
      button->setAccessibleName(button->toolTip());
      button->setStyleSheet("QToolButton{min-width:0;min-height:0;padding:0;"
                            "border:0;}QToolButton:hover{background:#555;}");
      QPixmap icon(26, 26);
      icon.fill(Qt::transparent);
      icon.setDevicePixelRatio(2);
      QPainter p(&icon);
      p.setPen(QPen(Qt::white, 1.2));
      if (reset) {
        p.fillRect(5, 5, 7, 7, Qt::white);
        p.setBrush(Qt::black);
        p.drawRect(1, 1, 6, 6);
      } else {
        p.setRenderHint(QPainter::Antialiasing);
        p.drawPolyline(QPolygon{{1, 4}, {9, 4}, {9, 12}});
        p.drawPolyline(QPolygon{{4, 1}, {1, 4}, {4, 7}});
        p.drawPolyline(QPolygon{{6, 9}, {9, 12}, {12, 9}});
      }
      p.end();
      button->setIcon(icon);
      button->setIconSize({13, 13});
      connect(button, &QToolButton::clicked, this, [this, reset] {
        changeColors(reset);
        c->setFocus();
      });
    }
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
        c->paintColor(editingBackground) = qRound(i * 255. / (c->brushSteps() - 1));
        updateBrushColor();
        picker->close();
      });
    }
    graySlider->setAccessibleName("Gray");
    graySlider->setFixedWidth(210);
    graySlider->setStyleSheet(
        "QSlider::groove:horizontal{height:10px;border-radius:3px;"
        "background:qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 black,stop:1 "
        "white);}"
        "QSlider::sub-page:horizontal{background:transparent;}"
        "QSlider::handle:horizontal{width:6px;background:white;border:2px "
        "solid #5799e0;margin:-4px 0;}");
    connect(graySlider, &QSlider::valueChanged, this, [this](int value) {
      c->paintColor(editingBackground) = qRound(value * 255. / (c->brushSteps() - 1));
      updateBrushColor();
    });
    connect(graySlider, &QSlider::sliderReleased, picker, &QMenu::close);
    line->addWidget(graySlider);
    updateBrushColor();
  }
  QToolButton *shapeButton = new QToolButton;
  QMap<int, Canvas::Shape> shapes;
  void setShape(Canvas::Shape shape) {
    c->shape = shape;
    auto action = shapeButton->menu()->actions().at(shape);
    action->setChecked(true);
    shapeButton->setIcon(action->icon());
    shapeButton->setToolTip("Shape · " + action->text());
    c->update();
  }
  QCheckBox *allLayers = new QCheckBox("All Layers");
  QCheckBox *connected = new QCheckBox("Contiguous");
  QHBoxLayout *optionGroups = nullptr;
  void showRange() {
    bool bucket = c->tool == Canvas::Bucket;
    bool eraser = c->tool == Canvas::Eraser;
    allLayers->setVisible(eraser);
    bool soft = eraser || c->tool == Canvas::Paintbrush || c->tool == Canvas::MatchTone;
    rows["Feather"]->setVisible(soft);
    QSignalBlocker blocker(connected);
    connected->setChecked(bucket ? c->fillContiguous : c->contiguous);
    rows["Tolerance"]->setVisible(bucket || c->tool == Canvas::MatchTone ||
                                  c->contiguous);
    rows["Opacity"]->setVisible(!bucket);
    rows["TipSize"]->setVisible(!bucket);
    shapeButton->setVisible(!bucket);
    auto margins = top->layout()->contentsMargins();
    int available = width() - margins.left() - margins.right() - modes->sizeHint().width() - 4;
    bool overflow = optionGroups->minimumSize().width() > available;
    previousOptions->setVisible(overflow);
    nextOptions->setVisible(overflow);
  }
  void setupOptions() {
    options->setStyleSheet("QFrame#brushOption {background:#303030; border:1px "
                           "solid #414141; border-radius:6px;}"
                           "QFrame#brushOption QLabel {font-size:12px;}");
    auto bar = new QHBoxLayout(options);
    bar->setContentsMargins(0, 0, 0, 0);
    bar->setSpacing(2);
    bar->addWidget(previousOptions);
    bar->addWidget(toolScroll, 1);
    bar->addWidget(nextOptions);
    toolScroll->setFrameShape(QFrame::NoFrame);
    toolScroll->setWidgetResizable(true);
    toolScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    toolScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    toolScroll->setFixedHeight(controlHeight);
    toolScroll->viewport()->setAutoFillBackground(false);
    auto strip = new QWidget;
    toolScroll->setWidget(strip);
    strip->setAutoFillBackground(false);
    auto scroll = toolScroll->horizontalScrollBar();
    for (auto button : {previousOptions, nextOptions}) {
      bool back = button == previousOptions;
      button->setArrowType(back ? Qt::LeftArrow : Qt::RightArrow);
      button->setAccessibleName(back ? "Previous tool options" : "Next tool options");
      button->setFixedSize(20, controlHeight);
      button->setAutoRepeat(true);
      button->setStyleSheet("padding:0;");
      connect(button, &QToolButton::clicked, this, [scroll, back] {
        scroll->triggerAction(back ? QAbstractSlider::SliderPageStepSub
                                   : QAbstractSlider::SliderPageStepAdd);
      });
    }
    auto updateArrows = [this, scroll] {
      previousOptions->setEnabled(scroll->value() > scroll->minimum());
      nextOptions->setEnabled(scroll->value() < scroll->maximum());
    };
    connect(scroll, &QScrollBar::valueChanged, this, updateArrows);
    connect(scroll, &QScrollBar::rangeChanged, this, updateArrows);
    updateArrows();
    auto layout = new QHBoxLayout(strip);
    optionGroups = layout;
    layout->setContentsMargins(6, 0, 6, 0);
    layout->setSpacing(5);
    layout->setSizeConstraint(QLayout::SetMinimumSize);
    auto shapesMenu = new QMenu(shapeButton);
    shapeButton->setAccessibleName("Shape");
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
    auto option = [this, layout](QString key, QString label, int minimum,
                                  int maximum, int *target) {
      auto row = new QFrame;
      row->setObjectName("brushOption");
      row->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
      row->setFixedHeight(controlHeight);
      auto line = new QHBoxLayout(row);
      line->setContentsMargins(4, 2, 3, 2);
      line->setSpacing(4);
      auto slider = new Slider(*target);
      slider->setRange(minimum, maximum);
      slider->setValue(*target);
      slider->setMaximumWidth(80);
      slider->setMinimumWidth(56);
      slider->setFixedHeight(14);
      auto number = new QSpinBox;
      number->setRange(minimum, maximum);
      number->setValue(*target);
      bool percent = key == "Opacity" || key == "Feather";
      number->setFixedWidth(percent ? 58 : 50);
      number->setKeyboardTracking(false);
      if (percent)
        number->setSuffix("%");
      number->setAccessibleName(label);
      slider->setAccessibleName(label);
      auto track = new QVBoxLayout;
      track->setSpacing(0);
      auto caption = new QLabel(label);
      caption->setBuddy(number);
      track->addWidget(caption);
      track->addWidget(slider);
      line->addLayout(track, 1);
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
    option("TipSize", "Size", 1, 250, &c->diameter);
    option("Opacity", "Opacity", 1, 100, &c->opacity);
    rows["Opacity"]->setToolTip("Opacity applies once per stroke. Lift and "
                                "paint again to build up the effect.");
    connected->setToolTip("Limit each stroke to matching pixels connected to "
                          "its starting point.");
    option("Feather", "Feather", 0, 100, &c->feather);
    layout->addWidget(allLayers);
    connect(allLayers, &QCheckBox::toggled, this, [this](bool checked) {
      c->eraseAll = checked;
      c->update();
    });
    layout->addWidget(connected);
    connect(connected, &QCheckBox::toggled, this, [this](bool checked) {
      if (c->tool == Canvas::Bucket)
        c->fillContiguous = checked;
      else
        c->contiguous = checked;
      showRange();
      c->update();
    });
    option("Tolerance", "Tolerance", 0, 50, &c->tolerance);
    rows["Tolerance"]->setToolTip(
        "Maximum difference from the first gray, in levels from 0 to 50. A "
        "new stroke samples a new gray.");
    layout->addStretch();
    options->hide();
  }
  QList<QAction *> toleranceActions;
  void selectTool(int i) {
    for (auto action : toleranceActions)
      action->setEnabled(i == Canvas::MatchTone);
    if (c->painting()) {
      brushSettings[c->tool] = {c->diameter, c->opacity, c->feather};
      shapes[c->tool] = c->shape;
    }
    setShape(shapes.value(i, Canvas::Circle));
    c->cancelMove();
    c->tool = i;
    c->sampling = false;
    updateBrushColor();
    auto settings = brushSettings.value(i);
    rows["TipSize"]->findChild<QSpinBox *>()->setValue(settings.size);
    rows["Opacity"]->findChild<QSpinBox *>()->setValue(settings.opacity);
    rows["Feather"]->findChild<QSpinBox *>()->setValue(settings.feather);
    showRange();
    toolScroll->horizontalScrollBar()->setValue(0);
    options->setVisible(c->painting() && !top->isHidden());
  }
  QButtonGroup *views = new QButtonGroup(this);
  QSpinBox *W = new QSpinBox, *H = new QSpinBox;
  QToolButton *lock = new QToolButton;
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
  struct HistoryEntry {
    Doc document;
    // Only a pixel transform changes the marquee as part of an edit.
    Canvas::Placement before, after;
  };
  QList<HistoryEntry> undo, redo;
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
    undo.append(HistoryEntry{d, {}, {}});
    redo.clear();
    while (undo.size() > 32)
      undo.removeFirst();
    QSet<qint64> seen;
    qsizetype bytes = 0;
    for (int i = undo.size() - 1; i >= 0; --i) {
      for (auto &layer : undo.at(i).document.layers)
        for (const auto &image : {layer.image, layer.paint})
          if (!seen.contains(image.cacheKey())) {
            seen.insert(image.cacheKey());
            bytes += image.sizeInBytes();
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
    c->cancelMove();
    if (c->tool == Canvas::Transform) {
      c->transformHistory(forward);
      return;
    }
    auto &from = forward ? redo : undo;
    auto &to = forward ? undo : redo;
    if (from.empty())
      return;
    auto entry = from.takeLast();
    bool resetView = c->tool == 1 || d.size != entry.document.size ||
                     d.transform() != entry.document.transform();
    swap(d, entry.document);
    auto placement = forward ? entry.after : entry.before;
    to.append(std::move(entry));
    if (resetView)
      geometry();
    if (!placement.rect.isEmpty())
      restoreMarquee(placement);
    lastSetting.clear();
    populate();
    changed();
  }
  void geometry() {
    c->fit = true;
    c->anchored = false;
    c->clearMarquee();
    if (c->tool == 1 || c->tool >= Canvas::Marquee)
      left->actions().first()->trigger();
    else
      c->clearCrop();
    c->scaleFit();
  }
  void populate() {
    sync = true;
    refreshLayers();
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
  QListWidget *layerList = new QListWidget;
  QSlider *layerOpacity = new QSlider(Qt::Horizontal);
  QSpinBox *layerPercent = new QSpinBox;
  QPushButton *removeLayer = nullptr;
  bool reordering = false;

  void finishLayerInteraction() {
    c->cancelMove();
    if (c->tool == Canvas::Transform)
      left->actions().first()->trigger();
    c->anchored = false;
    c->preview = {};
    lastSetting.clear();
  }
  void refreshThumbnails() {
    if (layerList->parentWidget()->isHidden() || d.src.isNull())
      return;
    QSignalBlocker block(layerList);
    auto size = d.size.scaled(44, 34, Qt::KeepAspectRatio).expandedTo({1, 1});
    auto view = d.transform() * QTransform::fromScale(double(size.width()) / d.size.width(),
                                                      double(size.height()) / d.size.height());
    for (int row = 0; row < layerList->count(); ++row) {
      int i = layerList->count() - 1 - row;
      auto layer = d.layers.isEmpty() ? d.baseLayer() : d.layers.at(i);
      QPixmap thumb(size);
      thumb.fill(Qt::transparent);
      QPainter p(&thumb);
      Canvas::drawChecker(p, QRectF(thumb.rect()));
      if (layer.tone.target == ToneAlpha::Off) {
        layer.draw(p, view, true);
      } else {
        QImage image(size, QImage::Format_ARGB32_Premultiplied);
        image.fill(0);
        QPainter group(&image);
        layer.draw(group, view, true);
        group.end();
        layer.tone.apply(image);
        p.drawImage(0, 0, image);
        p.fillRect(0, 0, 14, 14, Qt::black);
        p.setPen(Qt::white);
        p.drawText(QRect(0, 0, 14, 14), Qt::AlignCenter, "α");
      }
      p.end();
      layerList->item(row)->setIcon(QIcon(thumb));
    }
  }
  void syncLayerOpacity() {
    QSignalBlocker sliderBlock(layerOpacity), spinBlock(layerPercent);
    int value = d.layers.isEmpty() ? 100 : d.layers.at(d.selected).opacity;
    layerOpacity->setValue(value);
    layerPercent->setValue(value);
  }
  void refreshLayers() {
    if (!removeLayer)
      return;
    QSignalBlocker block(layerList);
    layerList->clear();
    if (d.src.isNull())
      return;
    int count = max(1, int(d.layers.size()));
    for (int i = count - 1; i >= 0; --i) {
      auto layer = d.layers.isEmpty() ? d.baseLayer() : d.layers.at(i);
      auto item = new QListWidgetItem(layer.name, layerList);
      item->setFlags((item->flags() | Qt::ItemIsEditable | Qt::ItemIsUserCheckable)
                     & ~Qt::ItemIsDropEnabled);
      item->setCheckState(layer.visible ? Qt::Checked : Qt::Unchecked);
      if (layer.tone.target != ToneAlpha::Off)
        item->setToolTip(layer.tone.target == ToneAlpha::White ? "Remove White" : "Remove Black");
      item->setSizeHint({0, 40});
    }
    layerList->setCurrentRow(count - 1 - d.selected);
    removeLayer->setEnabled(count > 1);
    syncLayerOpacity();
    refreshThumbnails();
  }
  void addLayer(Layer layer) {
    finishLayerInteraction();
    saveState();
    d.ensureLayers();
    d.layers.insert(++d.selected, layer);
    refreshLayers();
    changed();
  }
  QMap<int, QAction *> toolActions;
  QAction *marqueeAction = nullptr, *transformAction = nullptr;
  QUuid clipboardOrigin;
  static constexpr auto layerOriginType = "application/x-ditherstudio-selection";
  void copyLayerSelection(bool cut) {
    if (d.src.isNull() || c->marquee.isEmpty() || c->tool == Canvas::Transform)
      return;
    const auto region = c->selectedPixels();
    const auto bounds = region.boundingRect().toAlignedRect().intersected(QRect({}, d.size));
    if (bounds.isEmpty())
      return;
    auto layer = d.layers.isEmpty() ? d.baseLayer() : d.layers.at(d.selected);
    if (!layer.visible)
      return;
    QImage pixels(bounds.size(), QImage::Format_ARGB32_Premultiplied);
    if (pixels.isNull())
      return;
    pixels.fill(0);
    {
      QPainter p(&pixels);
      p.translate(-bounds.topLeft());
      p.setClipPath(region);
      layer.draw(p, d.transform(), true);
    }
    layer.tone.apply(pixels);
    QByteArray placement;
    QDataStream stream(&placement, QIODevice::WriteOnly);
    stream << clipboardOrigin << bounds.topLeft();
    auto data = new QMimeData;
    data->setImageData(pixels);
    data->setData(layerOriginType, placement);
    QApplication::clipboard()->setMimeData(data);
    if (!cut)
      return;
    layer.eraseRegion(d.transform(), region);
    saveState();
    d.ensureLayers();
    d.layers[d.selected] = layer;
    refreshLayers();
    changed();
    c->setFocus();
  }
  void pasteImage(bool newDocument) {
    auto clipboard = QApplication::clipboard();
    auto image = clipboard->image();
    if (image.isNull())
      return;
    image.setDevicePixelRatio(1);
    if (newDocument || d.src.isNull()) {
      openDocument({}, image);
      return;
    }
    QPoint origin((d.size.width() - image.width()) / 2,
                  (d.size.height() - image.height()) / 2);
    if (auto data = clipboard->mimeData(); data && data->hasFormat(layerOriginType)) {
      QDataStream stream(data->data(layerOriginType));
      QUuid document;
      QPoint point;
      stream >> document >> point;
      if (stream.status() == QDataStream::Ok && document == clipboardOrigin)
        origin = point;
    }
    placeImage(image, "Pasted Layer", origin);
    c->setFocus();
  }
  bool placeImage(QImage image, const QString &name, QPoint origin) {
    if (image.isNull())
      return false;
    if (!validSurface(image.size())) {
      error("Image exceeds the layer size limit.");
      return false;
    }
    if (image.colorSpace().isValid())
      image.convertToColorSpace(QColorSpace::SRgb);
    Layer layer;
    layer.name = name;
    layer.image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    layer.position.translate(origin.x(), origin.y());
    layer.position *= d.transform().inverted();
    c->clearMarquee();
    addLayer(layer);
    return true;
  }
  void importLayer(const QString &file) {
    if (file.isEmpty())
      return;
    auto image = readImage(file);
    if (!placeImage(image, QFileInfo(file).completeBaseName(),
                    {(d.size.width() - image.width()) / 2,
                     (d.size.height() - image.height()) / 2}))
      return;
    transformAction->trigger();
    // Keep the handles reachable on oversize imports by zooming the view only.
    if (c->tool == Canvas::Transform) {
      auto bounds = c->selection.united(QRect({}, d.size));
      double fitZoom = min((c->width() - 56.) / bounds.width(),
                           (c->height() - 56.) / bounds.height());
      if (c->zoom > fitZoom || !c->offset.isNull()) {
        c->offset = {};
        c->setZoom(min(c->zoom, fitZoom), QPointF(c->width(), c->height()) / 2);
      }
    }
  }
  QMenu *layerMenu = new QMenu("&Layer", this);
  void editTone(ToneAlpha::Target target) {
    if (d.src.isNull())
      return;
    finishLayerInteraction();
    const Doc before = d;
    d.ensureLayers();
    const auto original = d.layers.at(d.selected).tone;
    auto effect = original;
    effect.target = target;
    if (target == ToneAlpha::Off) {
      effect = {};
    } else {
      QDialog dialog(this);
      dialog.setWindowTitle(target == ToneAlpha::White ? "Remove White" : "Remove Black");
      auto layout = new QVBoxLayout(&dialog);
      auto preview = new QLabel;
      preview->setAlignment(Qt::AlignCenter);
      layout->addWidget(preview);
      auto form = new QFormLayout;
      layout->addLayout(form);
      auto mode = new QComboBox;
      mode->addItems({"Gradual", "Hard Cut"});
      mode->setCurrentIndex(effect.hard);
      form->addRow("Mode", mode);
      auto range = new QHBoxLayout;
      auto slider = new QSlider(Qt::Horizontal);
      auto number = new QSpinBox;
      slider->setRange(0, 255);
      number->setRange(0, 255);
      slider->setValue(effect.threshold);
      number->setValue(effect.threshold);
      range->addWidget(slider);
      range->addWidget(number);
      form->addRow("Threshold", range);
      auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
      layout->addWidget(buttons);
      connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
      connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
      connect(slider, &QSlider::valueChanged, number, &QSpinBox::setValue);
      connect(number, &QSpinBox::valueChanged, slider, &QSlider::setValue);

      // Isolate the active layer so white on white is still visible in the dialog.
      QSize box(300, 148);
      auto size = d.size.scaled(box, Qt::KeepAspectRatio).expandedTo({1, 1});
      QImage sample(size, QImage::Format_ARGB32_Premultiplied);
      sample.fill(0);
      QPainter painter(&sample);
      auto view = d.transform() * QTransform::fromScale(double(size.width()) / d.size.width(),
                                                      double(size.height()) / d.size.height());
      d.layers.at(d.selected).draw(painter, view, true);
      painter.end();
      auto updatePreview = [&] {
        effect.hard = mode->currentIndex() == 1;
        effect.threshold = number->value();
        auto image = sample;
        effect.apply(image);
        QPixmap tile(box);
        tile.fill(Qt::transparent);
        QPainter p(&tile);
        QRect rect(QPoint(), size);
        rect.moveCenter(tile.rect().center());
        Canvas::drawChecker(p, rect);
        p.drawImage(rect.topLeft(), image);
        p.end();
        preview->setPixmap(tile);
        d.layers[d.selected].tone = effect;
        changed(false);
      };
      connect(mode, &QComboBox::currentIndexChanged, &dialog, updatePreview);
      connect(number, &QSpinBox::valueChanged, &dialog, updatePreview);
      updatePreview();
      if (!dialog.exec())
        effect = original;
    }
    d = before;
    if (effect != original) {
      saveState();
      d.ensureLayers();
      d.layers[d.selected].tone = effect;
      refreshLayers();
    }
    changed(effect != original);
    c->setFocus();
  }
  bool gaussianDialog(Layer &layer, const QPainterPath &region) {
    QDialog dialog(this);
    dialog.setWindowTitle("Gaussian Blur");
    auto layout = new QVBoxLayout(&dialog);
    auto row = new QHBoxLayout;
    auto slider = new QSlider(Qt::Horizontal);
    auto number = new QSpinBox;
    slider->setMinimumWidth(180);
    slider->setRange(1, 50);
    number->setRange(slider->minimum(), slider->maximum());
    number->setSuffix(" px");
    slider->setValue(3);
    number->setValue(slider->value());
    slider->setAccessibleName("Radius");
    number->setAccessibleName("Radius");
    row->addWidget(new QLabel("Radius"));
    row->addWidget(slider);
    row->addWidget(number);
    layout->addLayout(row);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(slider, &QSlider::valueChanged, number, &QSpinBox::setValue);
    connect(number, &QSpinBox::valueChanged, slider, &QSlider::setValue);

    const Doc before = d;
    const auto view = d.transform();
    QFutureWatcher<Layer> job;
    QTimer debounce;
    debounce.setSingleShot(true);
    debounce.setInterval(40);
    int runningRadius = 0, shownRadius = 0;
    bool accepting = false;
    auto start = [&] {
      if (runningRadius || shownRadius == slider->value())
        return;
      runningRadius = slider->value();
      job.setFuture(QtConcurrent::run([source = layer, view, region, radius = runningRadius]() mutable {
        if (!source.filter(Filter::GaussianBlur, view, region, radius))
          return Layer{};
        return source;
      }));
    };
    connect(&job, &QFutureWatcher<Layer>::finished, &dialog, [&] {
      const int radius = runningRadius;
      runningRadius = 0;
      if (radius != slider->value()) {
        start();
        return;
      }
      auto result = job.result();
      if (result.image.isNull() && result.paint.isNull()) {
        dialog.reject();
        return;
      }
      d.ensureLayers();
      d.layers[d.selected] = result;
      shownRadius = radius;
      if (accepting)
        dialog.accept();
      else
        changed(false);
    });
    connect(&debounce, &QTimer::timeout, &dialog, start);
    connect(slider, &QSlider::valueChanged, &dialog, [&] { debounce.start(); });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
      if (shownRadius == slider->value()) {
        dialog.accept();
        return;
      }
      accepting = true;
      slider->setEnabled(false);
      number->setEnabled(false);
      buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
      start();
    });
    dialog.adjustSize();
    dialog.move(mapToGlobal(QPoint(width() - dialog.width() - 12, top->height() + 16)));
    debounce.start();
    bool accepted = dialog.exec() == QDialog::Accepted;
    if (accepted)
      layer = d.layers.at(d.selected);
    d = before;
    if (!accepted && shownRadius)
      changed(false);
    return accepted;
  }
  void applyFilter(Filter effect) {
    if (d.src.isNull() || c->tool == Canvas::Transform)
      return;
    auto layer = d.layers.isEmpty() ? d.baseLayer() : d.layers.at(d.selected);
    auto region = c->marquee.isEmpty() ? QPainterPath() : c->selectedPixels();
    if (!layer.visible || (!c->marquee.isEmpty() && region.isEmpty()))
      return;
    if (effect == Filter::GaussianBlur) {
      if (!gaussianDialog(layer, region))
        return;
    } else if (!layer.filter(effect, d.transform(), region))
      return;
    finishLayerInteraction();
    saveState();
    d.ensureLayers();
    d.layers[d.selected] = layer;
    changed();
    c->setFocus();
  }
  enum class Orientation { Clockwise, Counterclockwise, HalfTurn, Horizontal, Vertical };
  void orient(bool layerOnly, Orientation op) {
    if (d.src.isNull())
      return;
    int turns = op == Orientation::Clockwise ? 1 : op == Orientation::Counterclockwise ? 3
              : op == Orientation::HalfTurn ? 2 : 0;
    if (layerOnly) {
      auto layer = d.layers.isEmpty() ? d.baseLayer() : d.layers.at(d.selected);
      auto bounds = layer.bounds(d.transform());
      if (bounds.isEmpty())
        return;
      auto center = QRectF(bounds).center();
      QTransform matrix;
      matrix.translate(center.x(), center.y());
      if (turns)
        matrix.rotate(90 * turns);
      else
        matrix.scale(op == Orientation::Horizontal ? -1 : 1,
                     op == Orientation::Vertical ? -1 : 1);
      matrix.translate(-center.x(), -center.y());
      // Opposite-parity dimensions need a half-pixel adjustment after a quarter turn.
      if ((turns % 2) && ((bounds.width() + bounds.height()) % 2)) {
        double snap = bounds.width() % 2 ? .5 : -.5;
        matrix *= QTransform::fromTranslate(snap, -snap);
      }
      layer.transformContent(d.transform(), matrix, {});
      finishLayerInteraction();
      saveState();
      d.ensureLayers();
      d.layers[d.selected] = layer;
      refreshLayers();
    } else {
      saveState();
      if (turns) {
        d.turn = (d.turn + turns) % 4;
        if (turns % 2)
          d.size.transpose();
      } else {
        // Flip in screen coordinates even after a quarter turn.
        bool &axis = (op == Orientation::Vertical) != bool(d.turn % 2) ? d.flipY : d.flipX;
        axis = !axis;
      }
      geometry();
      populate();
    }
    changed();
    c->setFocus();
  }
  void orientationMenu(QMenu *menu, bool layerOnly) {
    QString target = layerOnly ? "Layer" : "Image";
    auto rotation = menu->addMenu("Rotate " + target);
    auto action = [this, layerOnly](QMenu *parent, QString title, Orientation op) {
      parent->addAction(title, this, [this, layerOnly, op] { orient(layerOnly, op); });
    };
    action(rotation, "90° Clockwise", Orientation::Clockwise);
    action(rotation, "90° Counterclockwise", Orientation::Counterclockwise);
    action(rotation, "180°", Orientation::HalfTurn);
    action(menu, "Flip " + target + " Horizontal", Orientation::Horizontal);
    action(menu, "Flip " + target + " Vertical", Orientation::Vertical);
  }
  void setupLayers() {
    group("Layers", false);
    auto header = static_cast<QToolButton *>(side->itemAt(side->count() - 2)->widget());
    connect(header, &QToolButton::toggled, this, [this](bool open) {
      if (open)
        refreshThumbnails();
    });
    auto opacity = line();
    opacity->addWidget(new QLabel("Opacity"));
    layerOpacity->setRange(0, 100);
    layerOpacity->setAccessibleName("Layer opacity");
    layerPercent->setRange(0, 100);
    layerPercent->setSuffix("%");
    layerPercent->setKeyboardTracking(false);
    opacity->addWidget(layerOpacity, 1);
    opacity->addWidget(layerPercent);
    layerList->setAccessibleName("Layers");
    layerList->setFixedHeight(164);
    layerList->setIconSize({44, 34});
    layerList->setDragDropMode(QAbstractItemView::InternalMove);
    layerList->setDefaultDropAction(Qt::MoveAction);
    layerList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    section->addWidget(layerList);
    auto actions = line();
    actions->setSpacing(3);
    auto add = button(actions, "+", [this] {
      Layer layer;
      layer.name = QString("Layer %1").arg(layerList->count() + 1);
      addLayer(layer);
    });
    add->setToolTip("Add layer");
    auto importButton = button(actions, "Import", [this] {
      importLayer(QFileDialog::getOpenFileName(this, "Import image as layer", {},
          "Images (*.png *.jpg *.jpeg *.bmp *.webp);;All files (*)"));
    });
    auto duplicate = button(actions, "Duplicate", [this] {
      auto layer = d.layers.isEmpty() ? d.baseLayer() : d.layers.at(d.selected);
      layer.name += " copy";
      addLayer(layer);
    });
    removeLayer = button(actions, "−", [this] {
      if (d.layers.size() <= 1)
        return;
      // On macOS clicking a button can leave Undo routed to the last editor.
      c->setFocus(Qt::OtherFocusReason);
      finishLayerInteraction();
      saveState();
      d.layers.removeAt(d.selected);
      d.selected = min(d.selected, int(d.layers.size()) - 1);
      refreshLayers();
      changed();
    });
    removeLayer->setToolTip("Delete layer");
    layerMenu->addAction("New Layer", add, &QPushButton::click);
    layerMenu->addAction("Import Image…", importButton, &QPushButton::click);
    layerMenu->addAction("Duplicate Layer", duplicate, &QPushButton::click);
    auto remove = layerMenu->addAction("Delete Layer", removeLayer, &QPushButton::click);
    layerMenu->addSeparator();
    orientationMenu(layerMenu, true);
    layerMenu->addSeparator();
    layerMenu->addAction("Remove White…", this, [this] { editTone(ToneAlpha::White); });
    layerMenu->addAction("Remove Black…", this, [this] { editTone(ToneAlpha::Black); });
    auto reset = layerMenu->addAction("Reset Tone to Alpha", this,
                                      [this] { editTone(ToneAlpha::Off); });
    auto syncMenu = [this, remove, reset] {
      for (auto action : layerMenu->actions())
        action->setEnabled(!d.src.isNull());
      remove->setEnabled(d.layers.size() > 1);
      reset->setEnabled(!d.layers.isEmpty() && d.layers.at(d.selected).tone.target != ToneAlpha::Off);
    };
    connect(layerMenu, &QMenu::aboutToShow, this, syncMenu);
    layerList->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(layerList, &QListWidget::customContextMenuRequested, this,
            [this, syncMenu](QPoint point) {
      auto item = layerList->itemAt(point);
      if (!item)
        return;
      layerList->setCurrentItem(item);
      syncMenu();
      QMenu menu(this);
      menu.addActions(layerMenu->actions());
      menu.exec(layerList->viewport()->mapToGlobal(point));
    });
    connect(layerPercent, &QSpinBox::valueChanged, layerOpacity, &QSlider::setValue);
    connect(layerOpacity, &QSlider::valueChanged, this, [this](int value) {
      if (c->tool == Canvas::Transform)
        finishLayerInteraction();
      saveState("Layer opacity");
      d.ensureLayers();
      d.layers[d.selected].opacity = value;
      syncLayerOpacity();
      changed();
    });
    connect(layerList, &QListWidget::currentRowChanged, this, [this](int row) {
      if (row < 0 || reordering)
        return;
      finishLayerInteraction();
      d.selected = layerList->count() - 1 - row;
      syncLayerOpacity();
      c->update();
    });
    connect(layerList, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
      if (reordering)
        return;
      int i = layerList->count() - 1 - layerList->row(item);
      auto layer = d.layers.isEmpty() ? d.baseLayer() : d.layers.at(i);
      QString name = item->text().trimmed();
      if (name.isEmpty())
        name = layer.name;
      bool visible = item->checkState() == Qt::Checked;
      QSignalBlocker block(layerList);
      item->setText(name);
      if (name == layer.name && visible == layer.visible)
        return;
      finishLayerInteraction();
      saveState();
      d.ensureLayers();
      d.layers[i].name = name;
      d.layers[i].visible = visible;
      changed();
    });
    connect(layerList->model(), &QAbstractItemModel::rowsAboutToBeMoved, this,
            [this] { reordering = true; });
    connect(layerList->model(), &QAbstractItemModel::rowsMoved, this,
            [this](const QModelIndex &, int start, int, const QModelIndex &, int dest) {
      finishLayerInteraction();
      saveState();
      int last = layerList->count() - 1;
      d.selected = last - (dest > start ? dest - 1 : dest);
      d.layers.move(last - start, d.selected);
      reordering = false;
      syncLayerOpacity();
      changed();
    });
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
    l->setSpacing(4);
    lock->setCheckable(true);
    lock->setChecked(true);
    lock->setAccessibleName("Lock aspect ratio");
    lock->setToolTip("Lock aspect ratio");
    lock->setFixedSize(24, 28);
    lock->setStyleSheet("QToolButton { padding:0; }");
    lock->setIcon(ratioLockIcon());
    lock->setIconSize({18, 18});
    for (auto n : {W, H}) {
      n->setRange(1, 32000);
      n->setAccessibleName(n == W ? "Width in pixels" : "Height in pixels");
      n->setSuffix(" px");
      n->setMinimumWidth(64);
      n->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
      l->addWidget(n, 1);
      if (n == W)
        l->addWidget(lock);
      connect(n, &QSpinBox::valueChanged, this, [this, n] {
        if (sync || !lock->isChecked() || d.size.isEmpty())
          return;
        QSignalBlocker block(n == W ? H : W);
        double ratio = double(d.size.width()) / d.size.height();
        if (n == W)
          H->setValue(round(W->value() / ratio));
        else
          W->setValue(round(H->value() * ratio));
      });
    }
    connect(lock, &QToolButton::toggled, this, [this](bool locked) {
      if (locked && !d.size.isEmpty()) {
        QSignalBlocker block(H);
        H->setValue(qRound(double(W->value()) * d.size.height() / d.size.width()));
      }
    });
    button(l, "Resize", [this] {
      if (d.size == QSize(W->value(), H->value()))
        return;
      if (1LL * W->value() * H->value() > 64000000) {
        error("Maximum output is 64 megapixels.");
        return;
      }
      saveState();
      d.size = {W->value(), H->value()};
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
    auto colors = new QGridLayout;
    colors->setVerticalSpacing(3);
    section->addLayout(colors);
    auto addField = [colors](int column, QString title, QWidget *field) {
      auto label = new QLabel(title);
      label->setBuddy(field);
      field->setAccessibleName(title);
      field->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
      field->setFixedHeight(28);
      colors->setColumnStretch(column, 1);
      colors->addWidget(label, 0, column);
      colors->addWidget(field, 1, column);
    };
    auto grays = new QSpinBox;
    grays->setRange(2, 256);
    grays->setKeyboardTracking(false);
    values["Tones"] = grays;
    addField(0, "Grays", grays);
    connect(grays, &QSpinBox::valueChanged, this, [this](int n) { set("Tones", n); });
    for (QString key : {"Ink", "Paper"}) {
      auto swatch = new QPushButton;
      swatches[key] = swatch;
      addField(key == "Ink" ? 1 : 2, key, swatch);
      connect(swatch, &QPushButton::clicked, this, [this, key] {
        auto color = QColorDialog::getColor(d.p[key].value<QColor>(), this, key,
                                            QColorDialog::ShowAlphaChannel);
        if (color.isValid() && color != d.p[key].value<QColor>()) {
          saveState();
          d.p[key] = color;
          populate();
          changed();
        }
      });
    }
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
    group("Tone && Texture", false);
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
    auto texture = new QWidget;
    tabs->addTab(texture, "Texture");
    section = new QVBoxLayout(texture);
    section->setContentsMargins(4, 6, 4, 6);
    section->setSpacing(5);
    slider("Smooth", 0, 5);
    slider("Edge", 0, 5, nullptr, "Edge aware");
    check("Median", "Despeckle");
    section->addStretch();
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
    auto patternRow = line();
    patternRow->addWidget(method, 1);
    auto compare = button(patternRow, "•••", [this] { browse(); });
    compare->setObjectName("comparePatterns");
    compare->setAccessibleName("Compare patterns");
    compare->setToolTip("Compare patterns (P)");
    compare->setFixedSize(32, method->sizeHint().height());
    compare->setStyleSheet("padding:0;");
    connect(method, &QComboBox::currentIndexChanged, this,
            [this](int i) { set("Method", i); });
    slider("Size", 1, 48);
    slider("Angle", -90, 90);
    slider("Strength", 0, 100, nullptr, "Strength %");
    slider("Threshold", 1, 255);
    check("Serpentine", "Serpentine scan");
    setupLayers();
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
  void restoreMarquee(Canvas::Placement placement) {
    c->marquee = placement.rect;
    c->marqueeAngle = placement.degrees;
    if (c->tool == Canvas::Move)
      c->update();
    else
      marqueeAction->trigger();
  }
  bool commitPlacement(const QTransform &matrix, Canvas::Placement destination) {
    if (matrix.isIdentity())
      return true;
    auto layer = d.layers.isEmpty() ? d.baseLayer() : d.layers.at(d.selected);
    auto region = c->marquee.isEmpty() ? QPainterPath() : c->selectedPixels();
    if (!c->marquee.isEmpty() && region.isEmpty())
      return false;
    if (!layer.transformContent(d.transform(), matrix, region)) {
      error("Transformed selection exceeds the image size limit.");
      return false;
    }
    saveState();
    if (!c->marquee.isEmpty()) {
      undo.last().before = {c->marquee, c->marqueeAngle};
      undo.last().after = destination;
    }
    d.ensureLayers();
    d.layers[d.selected] = layer;
    refreshLayers();
    changed();
    return true;
  }
  void applyTransform() {
    if (c->selection.isEmpty())
      return;
    const bool partial = !c->marquee.isEmpty();
    const Canvas::Placement destination{c->selection, c->angle};
    if (!commitPlacement(c->movement(), destination))
      return;
    if (partial)
      restoreMarquee(destination);
    else
      left->actions().first()->trigger();
  }
  void crop() {
    if (!c->selection.isValid() || c->tool == Canvas::Marquee)
      return;
    const auto r = c->selection;
    if (!c->angle && r == QRect({}, d.size)) {
      left->actions().first()->trigger();
      return;
    }
    saveState();
    if (c->angle || !d.cropTransform.isIdentity()) {
      // Compose with the previous crop so each render samples the original once.
      auto placement = d.transform() * c->cropRotation() *
                       QTransform::fromTranslate(-r.x(), -r.y());
      d.size = r.size();
      d.cropTransform = {};
      d.cropTransform = placement * d.transform().inverted();
    } else {
      d.crop = d.transform().inverted().mapRect(QRectF(r)).toAlignedRect()
                   .intersected(d.crop);
      d.size = r.size();
    }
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
  bool fromClipboard = false;
  QString documentName() const {
    if (d.src.isNull())
      return "Untitled";
    if (project.isEmpty() && path.isEmpty())
      return fromClipboard ? "Clipboard" : "Untitled";
    return QFileInfo(project.isEmpty() ? path : project).fileName();
  }
  QString suggestedBase() const {
    if (path.isEmpty() && project.isEmpty())
      return QDir::home().filePath(documentName());
    QFileInfo info(path.isEmpty() ? project : path);
    return info.absolutePath() + "/" + info.completeBaseName();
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
  void newDocument() {
    QSettings settings;
    NewDocumentDialog dialog(this, settings);
    if (dialog.exec() == QDialog::Accepted)
      openDocument({}, {}, dialog.dimensions());
  }
  void openDocuments(QStringList files = {}) {
    if (files.isEmpty()) {
      files = QFileDialog::getOpenFileNames(
          this, "Open images or projects", {},
          "Images & projects (*.png *.jpg *.jpeg *.bmp *.webp *.dstudio);;All "
          "files (*)");
    }
    for (const auto &file : files) {
      if (file.isEmpty())
        continue;
      if (auto existing = projectWindow(file)) {
        existing->focusWindow();
        continue;
      }
      openDocument(file);
    }
  }
  void openDocument(const QString &file, const QImage &image = {},
                    QSize blankSize = {}) {
    auto target = d.src.isNull() ? this : newWindow();
    if (!blankSize.isEmpty()) {
      Doc blank;
      blank.src = QImage(blankSize, QImage::Format_RGB32);
      blank.src.fill(Qt::white);
      blank.crop = blank.src.rect();
      blank.size = blankSize;
      blank.p = defaults();
      Layer first;
      first.name = "Layer 1";
      blank.layers.append(first);
      target->installDocument(blank, {}, false);
      if (!target->d.src.isNull()) {
        target->c->brushGray = 0;
        target->toolActions.value(Canvas::Paintbrush)->trigger();
      }
    } else if (!image.isNull()) {
      target->loadImage(image, {});
    } else {
      target->load(file);
    }
    if (target == this)
      return;
    if (target->d.src.isNull()) {
      target->deleteLater();
      return;
    }
    target->resize(size());
    target->show();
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
  static constexpr quint32 layersV1 = 0x4c595231, layersV2 = 0x4c595232;
  QImage currentResult() const {
    return busy || timer.isActive() || running != serial || c->f.result.isNull()
               ? ::render(d).result : c->f.result;
  }
  bool writeProject(QString name) {
    QSaveFile file(name);
    if (!file.open(QIODevice::WriteOnly))
      return false;
    if (!Preview::write(file, currentResult()))
      return false;
    QDataStream s(&file);
    s.setVersion(QDataStream::Qt_6_0);
    s << d.src << d.crop << d.size << d.turn << d.flipX << d.flipY << d.p
      << QImage() << QImage() << true << true << QString()
      << QImage() << QImage(); // Reserved slots in the DST2 header.
    if (!d.cropTransform.isIdentity() || !d.layers.isEmpty())
      s << d.cropTransform;
    if (!d.layers.isEmpty()) {
      s << layersV2 << qint32(d.selected) << qint32(d.layers.size());
      for (auto &layer : d.layers) {
        bool original = layer.image.cacheKey() == d.src.cacheKey();
        s << layer.name << layer.visible << layer.opacity << layer.position
          << layer.paintPosition << original;
        if (!original)
          s << layer.image;
        s << layer.paint << quint8(layer.tone.target)
          << layer.tone.threshold << layer.tone.hard;
      }
    }
    return s.status() == QDataStream::Ok && file.commit();
  }
  void save(bool as = false) {
    if (d.src.isNull())
      return;
    QString file = as ? QString() : project;
    if (file.isEmpty())
      file = QFileDialog::getSaveFileName(
          this, "Save editable project",
          suggestedBase() + ".dstudio",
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
      QImage legacyPaint, legacyFinal;
      bool paintVisible = true, finalVisible = true;
      QString unused;
      s >> a.src >> a.crop >> a.size >> a.turn >> a.flipX >> a.flipY >> a.p >>
          legacyPaint >> legacyFinal >> paintVisible >> finalVisible >> unused;
      {
        QImage reserved;
        s >> reserved >> reserved;
        reserved = {};
        if (!s.atEnd())
          s >> a.cropTransform;
        if (!s.atEnd()) {
          quint32 marker;
          qint32 count;
          s >> marker >> a.selected >> count;
          if (s.status() != QDataStream::Ok || (marker != layersV1 && marker != layersV2) ||
              a.selected < 0 || a.selected >= count) {
            error("Invalid layer data.");
            return;
          }
          for (int i = 0; i < count; ++i) {
            Layer layer;
            bool original = false;
            s >> layer.name >> layer.visible >> layer.opacity >> layer.position
              >> layer.paintPosition >> original;
            if (original)
              layer.image = a.src;
            else
              s >> layer.image;
            s >> layer.paint;
            if (marker == layersV1) {
              QImage discarded;
              s >> discarded;
            } else {
              quint8 target = 0;
              s >> target >> layer.tone.threshold >> layer.tone.hard;
              if (target > ToneAlpha::Black) {
                error("Invalid layer effect.");
                return;
              }
              layer.tone.target = ToneAlpha::Target(target);
            }
            if (s.status() != QDataStream::Ok || layer.opacity < 0 ||
                layer.opacity > 100 || !layer.position.isAffine() ||
                !layer.position.isInvertible() || !layer.paintPosition.isAffine() ||
                !layer.paintPosition.isInvertible()) {
              error("Invalid layer data.");
              return;
            }
            if (!original && !layer.image.isNull())
              layer.image = layer.image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            if (!layer.paint.isNull())
              layer.paint = layer.paint.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            a.layers.append(layer);
          }
        }
      }

      upgradeSettings(a.p);
      if (s.status() != QDataStream::Ok || a.p.keys() != defaults().keys() ||
          !a.cropTransform.isAffine() || !a.cropTransform.isInvertible() ||
          !a.src.rect().contains(a.crop) || a.size.isEmpty() ||
          unsigned(a.p["Method"].toInt()) >= methods.size()) {
        error("Invalid project.");
        return;
      }
      // Preserve older projects' separate edits as ordinary layers.
      a.ensureLayers();
      auto importPaint = [&](QImage pixels, QString name, bool visible) {
        if (pixels.isNull())
          return;
        Layer layer;
        layer.name = name;
        layer.visible = visible;
        layer.paint = pixels.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        layer.paintPosition = QTransform::fromScale(double(a.src.width()) / pixels.width(),
                                                    double(a.src.height()) / pixels.height());
        a.layers.append(layer);
      };
      if (!paintVisible) {
        for (int i = a.layers.size() - 1; i >= 0; --i) {
          auto &layer = a.layers[i];
          if (layer.paint.isNull())
            continue;
          Layer hidden;
          hidden.visible = false;
          hidden.name = layer.name + " paint";
          hidden.opacity = layer.opacity;
          hidden.paintPosition = layer.paintPosition;
          hidden.paint.swap(layer.paint);
          a.layers.insert(i + 1, hidden);
          if (a.selected > i)
            ++a.selected;
        }
      }
      importPaint(legacyPaint, "Paint", paintVisible);
      importPaint(legacyFinal, "Final edits", finalVisible);
    } else {
      auto im = readImage(file);
      if (im.isNull())
        return;
      loadImage(im, file);
      return;
    }
    installDocument(a, file, true);
  }
  QImage readImage(const QString &file) {
    QImageReader reader(file);
    reader.setAutoTransform(true);
    QImage im = reader.read();
    if (im.isNull() && file.endsWith(".webp", Qt::CaseInsensitive)) {
      QFile in(file);
      if (!in.open(QIODevice::ReadOnly)) {
        error(in.errorString());
        return {};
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
      return {};
    }
    return im;
  }
  void loadImage(QImage im, const QString &file) {
    Doc a;
    if (im.colorSpace().isValid())
      im.convertToColorSpace(QColorSpace::SRgb);
    a.src = QImage(im.size(), QImage::Format_RGB32);
    a.src.fill(Qt::white);
    QPainter(&a.src).drawImage(0, 0, im);
    a.crop = a.src.rect();
    a.size = a.src.size();
    a.p = defaults();
    a.ensureLayers();
    installDocument(a, file, false, file.isEmpty());
  }
  void installDocument(const Doc &a, const QString &file, bool native,
                       bool clipboard = false) {
    if (a.src.isNull() || 1LL * a.size.width() * a.size.height() > 64000000 ||
        max(a.size.width(), a.size.height()) > 32000) {
      error("Image exceeds the output size limit.");
      return;
    }
    path = file;
    clipboardOrigin = QUuid::createUuid();
    fromClipboard = clipboard;
    if (native)
      rememberProject(file);
    project = native ? file : QString();
    d = a;
    undo.clear();
    redo.clear();
    dirty = false;
    c->f = {};
    setWindowModified(false);
    setWindowTitle(documentName() + "[*] — DitherStudio");
    panel->setEnabled(true);
    geometry();
    populate();
    changed(fromClipboard);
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
        suggestedBase() + "-dither",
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
      upgradeSettings(d.p);
      populate();
      changed();
    }
  }
  QAction *panelsAction = nullptr;
  void resizeEvent(QResizeEvent *ev) override {
    QMainWindow::resizeEvent(ev);
    if (optionGroups && rows.contains("Feather"))
      showRange();
  }
  bool eventFilter(QObject *obj, QEvent *e) override {
    if (e->type() == QEvent::Wheel &&
        (qobject_cast<QSlider *>(obj) || qobject_cast<QAbstractSpinBox *>(obj) ||
         qobject_cast<QComboBox *>(obj))) {
      e->ignore(); // Let the surrounding scroll area handle the wheel.
      return true;
    }
    if (obj == this && e->type() == QEvent::WindowDeactivate &&
        (c->peek || c->sampling)) {
      c->peek = c->sampling = false;
      c->updateToolCursor();
      c->update();
    }
    if (e->type() != QEvent::KeyPress && e->type() != QEvent::KeyRelease)
      return false;
    auto widget = qobject_cast<QWidget *>(obj);
    if (!widget || widget->window() != this ||
        QApplication::activeModalWidget() || QApplication::activePopupWidget())
      return false;
    auto k = static_cast<QKeyEvent *>(e);
    if (k->key() == Qt::Key_Alt && (c->paintsColor() || c->tool == 5) &&
        !k->isAutoRepeat()) {
      c->sampling = e->type() == QEvent::KeyPress;
      c->sampleOffset = {};
      if (!c->drag && c->underMouse())
        c->updateToolCursor();
      c->update();
    }
    if (e->type() == QEvent::KeyPress && c->paintsColor() && c->sampling &&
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
    if (k->key() == Qt::Key_X || k->key() == Qt::Key_D) {
      if (!k->isAutoRepeat())
        changeColors(k->key() == Qt::Key_D);
      return true;
    }
    if (k->key() == Qt::Key_P) {
      if (!k->isAutoRepeat())
        browse();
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
      auto brush = rows["TipSize"]->findChild<QSpinBox *>();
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
        if (c->drag && c->painting() &&
                   active.src.cacheKey() == d.src.cacheKey() &&
                   active.key() == d.key()) {
          c->f = cache;
          c->update();
        }
        launch();
        return;
      }
      c->f = cache;
      refreshThumbnails();
      hist->update();
      c->update();
      refresh();
    });
    c->brushPicked = [this] { updateBrushColor(); };
    c->commitMove = [this](QPoint offset) {
      Canvas::Placement destination{c->marquee.translated(offset), c->marqueeAngle};
      if (!commitPlacement(QTransform::fromTranslate(offset.x(), offset.y()), destination))
        return false;
      if (!c->marquee.isEmpty())
        restoreMarquee(destination);
      return true;
    };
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
    left->setStyleSheet("QToolButton {padding:4px 5px;}");
    auto file = menuBar()->addMenu("&File");
    auto edit = menuBar()->addMenu("&Edit");
    auto imageMenu = menuBar()->addMenu("&Image");
    orientationMenu(imageMenu, false);
    connect(imageMenu, &QMenu::aboutToShow, this, [this, imageMenu] {
      for (auto action : imageMenu->actions())
        action->setEnabled(!d.src.isNull());
    });
    menuBar()->addMenu(layerMenu);
    auto filters = menuBar()->addMenu("&Filter");
    filters->addAction("Invert", QKeySequence("Ctrl+I"), this,
                       [this] { applyFilter(Filter::Invert); });
    filters->addAction("Blur", this, [this] { applyFilter(Filter::Blur); });
    filters->addAction("Gaussian Blur…", this, [this] { applyFilter(Filter::GaussianBlur); });
    filters->addAction("Sharpen", this, [this] { applyFilter(Filter::Sharpen); });
    connect(filters, &QMenu::aboutToShow, this, [this, filters] {
      bool available = !d.src.isNull() && c->tool != Canvas::Transform &&
                       (d.layers.isEmpty() || d.layers.at(d.selected).visible);
      for (auto action : filters->actions())
        action->setEnabled(available);
    });
    // Menu state must not leave the Invert shortcut disabled after a tool change.
    connect(filters, &QMenu::aboutToHide, this, [filters] {
      for (auto action : filters->actions())
        action->setEnabled(true);
    });
    auto viewMenu = menuBar()->addMenu("&View");
    auto toolsMenu = menuBar()->addMenu("&Tools");
    auto command = [this](QMenu *menu, QString name, QKeySequence key,
                          function<void()> fn) {
      auto a = menu->addAction(name);
      a->setShortcut(key);
      connect(a, &QAction::triggered, this, fn);
      return a;
    };
    command(file, "New…", QKeySequence::New, [this] { newDocument(); });
    command(file, "Open…", QKeySequence::Open, [this] { openDocuments(); });
    command(file, "Recent Projects…", QKeySequence(), [this] {
      recentProjects(QSettings().value("recentProjects").toStringList());
    });
    command(file, "Close Window", QKeySequence::Close, [this] { close(); });
    command(file, "Save", QKeySequence::Save, [this] { save(); });
    command(file, "Save project as…", QKeySequence::SaveAs,
            [this] { save(true); });
    command(edit, "Undo", QKeySequence::Undo, [this] { history(false); });
    auto redoKeys = QKeySequence::keyBindings(QKeySequence::Redo);
    const QKeySequence shiftRedo("Ctrl+Shift+Z");
    if (!redoKeys.contains(shiftRedo))
      redoKeys.append(shiftRedo);
    command(edit, "Redo", {}, [this] { history(true); })->setShortcuts(redoKeys);
    edit->addSeparator();
    command(edit, "Cut", QKeySequence::Cut, [this] { copyLayerSelection(true); });
    command(edit, "Copy", QKeySequence::Copy, [this] { copyLayerSelection(false); });
    command(edit, "Copy Merged", QKeySequence("Ctrl+Shift+C"), [this] {
      if (!d.src.isNull())
        QApplication::clipboard()->setImage(currentResult());
    });
    command(edit, "Paste as New Layer", QKeySequence::Paste,
            [this] { pasteImage(false); });
    command(edit, "Paste as New Document", QKeySequence("Ctrl+Shift+V"),
            [this] { pasteImage(true); });
    auto modeGroup = new QActionGroup(this);
    auto segments = new QHBoxLayout(modes);
    segments->setContentsMargins(4, 0, 4, 0);
    segments->setSpacing(1);
    modes->setStyleSheet(R"(
      QPushButton { background:#383838; color:#ddd; border:0; border-radius:0; padding:4px 6px; }
      QPushButton[first="true"] { border-top-left-radius:5px; border-bottom-left-radius:5px; }
      QPushButton[last="true"] { border-top-right-radius:5px; border-bottom-right-radius:5px; }
      QPushButton:hover { background:#484848; }
      QPushButton:checked { background:#345978; color:white; }
      QPushButton:focus { border:1px solid #69a9e8; padding:3px 5px; }
    )");
    const QStringList labels{"Original", "Adjusted", "Dithered", "Split view"};
    for (int i = 0; i < labels.size(); ++i) {
      auto button = new QPushButton(labels[i]);
      button->setFixedHeight(controlHeight);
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
    auto strip = new QWidget;
    strip->setMinimumWidth(1);
    strip->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    strip->setFixedHeight(controlHeight);
    auto commandRow = new QHBoxLayout(strip);
    commandRow->setContentsMargins(0, 0, 0, 0);
    commandRow->setSpacing(4);
    commandRow->addWidget(modes, 0, Qt::AlignLeft | Qt::AlignVCenter);
    commandRow->addWidget(options, 1);
    top->addWidget(strip);
    top->ensurePolished();
    auto margins = top->layout()->contentsMargins();
    top->setFixedHeight(controlHeight + margins.top() + margins.bottom());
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
      options->setVisible(show && c->painting());
      statusBar()->setVisible(show);

      panelsAction->setText(show ? "Hide controls (F)" : "Show controls (F)");
    });
    viewMenu->addSeparator();
    command(viewMenu, "Fit", QKeySequence("Ctrl+0"), [this] {
      c->fit = true;
      c->scaleFit();
    });
    command(viewMenu, "100%", QKeySequence("Ctrl+1"), [this] {
      c->setZoom(1 / c->devicePixelRatioF(), c->rect().center());
    });
    command(viewMenu, "Compare patterns… (P)", {}, [this] { browse(); });
    command(viewMenu, "Zoom in", QKeySequence::ZoomIn,
            [this] { c->setZoom(c->zoom * 2, c->rect().center()); });
    command(viewMenu, "Zoom out", QKeySequence::ZoomOut,
            [this] { c->setZoom(c->zoom * .5, c->rect().center()); });
    edit->addSeparator();
    auto menu = edit->addMenu("Presets");
    menu->addAction("Save preset…", this, [this] { preset(true); });
    menu->addAction("Apply preset…", this, [this] { preset(false); });

    auto reset = command(edit, "Reset All", {}, [this] {
      if (d.src.isNull())
        return;
      saveState();
      d.p = defaults();
      d.cropTransform = {};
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
                      "dithering and colors. Keep layers intact.");
    command(file, "Export…", QKeySequence("Ctrl+E"), [this] { exportImage(); });
    file->addSeparator();
    command(file, "Quit", QKeySequence::Quit, [] {
      QApplication::closeAllWindows();
    })->setMenuRole(QAction::QuitRole);
    edit->addSeparator();
    command(edit, "Apply crop or transform", {}, [this] {
      if (c->tool == Canvas::Transform)
        applyTransform();
      else if (c->tool == 1)
        crop();
    })
        ->setShortcuts({QKeySequence(Qt::Key_Return), QKeySequence(Qt::Key_Enter)});
    command(edit, "Cancel selection", QKeySequence("Esc"), [this] {
      if (c->tool == Canvas::Move) {
        if (c->drag)
          c->cancelMove();
        else
          c->clearMarquee();
        c->update();
        return;
      }
      if (c->tool == Canvas::Transform && !c->marquee.isEmpty()) {
        marqueeAction->trigger();
        return;
      }
      if (c->tool == Canvas::Marquee)
        c->clearMarquee();
      if (c->tool == 1 || c->tool >= Canvas::Marquee) {
        left->actions().first()->trigger();
        return;
      }
      c->clearMarquee();
      c->picking = 0;
      c->updateToolCursor();
      c->update();
    });
    auto tools = new QActionGroup(this);
    const QList<QPair<int, QString>> orderedTools = {
        {0, "Pan"}, {Canvas::Move, "Move"}, {Canvas::Marquee, "Rectangular Marquee"},
        {1, "Crop"}, {Canvas::Transform, "Transform"}, {Canvas::Pencil, "Pencil"},
        {Canvas::Paintbrush, "Paintbrush"},
        {5, "Clone · click a source, then copy its detail"},
        {6, "Smooth · reduce texture before dithering"},
        {Canvas::Eraser, "Eraser"},
        {Canvas::MatchTone, "Match Tone · paint similar grays with the first sampled tone"},
        {Canvas::Bucket, "Paint Bucket"}};
    for (const auto &[i, title] : orderedTools) {
      auto a = left->addAction(toolIcon(i), title);
      toolActions[i] = a;
      if (i == Canvas::Move)
        a->setShortcut(QKeySequence("V"));
      if (i == Canvas::Eraser)
        a->setShortcut(QKeySequence("E"));
      if (i == Canvas::Marquee)
        marqueeAction = a;
      if (i == Canvas::Transform) {
        transformAction = a;
        a->setShortcut(QKeySequence("Ctrl+T"));
      }
      a->setToolTip(title);
      a->setCheckable(true);
      tools->addAction(a);
      toolsMenu->addAction(a);
      if (!i)
        a->setChecked(true);
      connect(a, &QAction::triggered, this,
              [this, i] {
                selectTool(i);
                statusBar()->clearMessage();
                if (i == Canvas::MatchTone)
                  statusBar()->showMessage(
                      "Start on the gray you want to keep. Drag over nearby "
                      "tones to flatten them.",
                      6000);
                if (c->paintsColor() || i == 5)
                  statusBar()->showMessage(
                      c->paintsColor() ? "Hold Option or Alt to magnify. Use arrows for "
                               "one-pixel steps. Click to sample."
                             : "Pick a source, then paint to copy its texture. "
                               "Alt-click to reset.",
                      6000);
                c->anchored = false;
                c->clearCrop();
                if (i == 1)
                  c->beginCrop();
                if (i == Canvas::Marquee) {
                  c->selection = c->marquee;
                  c->angle = c->marqueeAngle;
                  c->picking = 0;
                }
                if (i == Canvas::Transform && !c->beginTransform()) {
                  left->actions().first()->trigger();
                  statusBar()->showMessage("No visible content to transform.", 3000);
                  return;
                }
                if (i == Canvas::Move)
                  c->picking = 0;
                c->updateToolCursor();
                c->update();
                c->setFocus();
              });
    }
    command(edit, "Deselect", QKeySequence("Ctrl+D"), [this] {
      c->cancelMove();
      if (c->tool == Canvas::Transform)
        left->actions().first()->trigger();
      c->clearMarquee();
      c->update();
    });
    setupColors();
    toolsMenu->addSeparator();
    command(toolsMenu, "Swap foreground and background (X)", {},
            [this] { changeColors(false); });
    command(toolsMenu, "Default colors (D)", {}, [this] { changeColors(true); });
    toolsMenu->addSeparator();
    for (int step : {-1, 1})
      command(toolsMenu, step < 0 ? "Smaller brush ([)" : "Larger brush (])",
              {}, [this, step] {
                if (c->tool == Canvas::Bucket)
                  return;
                rows["TipSize"]->findChild<QSpinBox *>()->stepBy(step);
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
          "patterns\nX   Swap foreground and background\nD   Default colors\nHold Space   "
          "Preview adjusted grayscale\n[ / ]   Smaller / larger brush\nShift + "
          "↑ / ↓   Larger adjustment steps\nHold Option / Alt with Pencil or Paintbrush   "
          "Magnify, "
          "use arrows to fine-tune, click to sample\nTab / Shift + Tab   Next "
          "/ "
          "previous control\nCtrl/Cmd+T   Transform\nShift + resize   Keep proportions"
          "\nCtrl/Cmd+D   Deselect\nReturn   Apply crop or transform\nEscape   Cancel "
          "selection\n\nFile, Edit and View list additional shortcuts.");
    });
    qApp->installEventFilter(this);
    statusBar()->addWidget(info, 1);
  }
};
bool checkTipPreview() {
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
  doc.ensureLayers();
  canvas.tool = 5;
  canvas.anchored = true;
  canvas.snapshot = canvas.change = [] {};
  for (bool constrained : {false, true}) {
    canvas.contiguous = constrained;
    for (auto shape : {Canvas::Square, Canvas::Triangle, Canvas::Circle})
      for (int size : {1, 9, 16})
        for (int opacity : {33, 100}) {
          canvas.f = ::render(doc);
          canvas.shape = shape;
          canvas.diameter = size;
          canvas.opacity = opacity;
          canvas.anchor = QPointF(2.9, 3.8);
          canvas.mouse = canvas.origin() + QPointF(60.1, 22.2);
          auto key = canvas.previewKey();
          auto stamp = Canvas::cloneStamp(canvas.f.adjusted, key.point,
                                          key.offset, size, shape);
          if (stamp.dest.isEmpty() ||
              stamp.patch.pixelColor(key.point - stamp.dest.topLeft()) !=
                  canvas.f.adjusted.pixelColor(2, 3))
            return false;
          auto before = doc.layers.first().paint.cacheKey();
          auto preview = Canvas::predictTip(doc, canvas.f, key);
          if (before != doc.layers.first().paint.cacheKey())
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
          if (actual.adjusted.copy(stamp.dest) != preview.adjusted ||
               actual.result.copy(stamp.dest) != preview.result)
            return false;
        }
  }
  canvas.contiguous = false;
  canvas.strokeArea = {};
  doc.layers.clear();
  doc.src.fill(Qt::white);
  canvas.tool = Canvas::Paintbrush;
  canvas.brushGray = 42;
  canvas.opacity = 65;
  canvas.mouse = canvas.origin() + QPointF(30.2, 23.8);
  canvas.marquee = QRect(25, 17, 10, 12);
  canvas.marqueeAngle = 30;
  doc.ensureLayers();
  auto original = doc;
  for (auto shape : {Canvas::Square, Canvas::Triangle, Canvas::Circle})
    for (int feather : {0, 80})
      for (int size : {1, 3, 16}) {
        doc = original;
        canvas.f = ::render(doc);
        canvas.shape = shape;
        canvas.feather = feather;
        canvas.diameter = size;
        auto key = canvas.previewKey();
        auto bounds = Canvas::previewStamp(canvas.f.adjusted, key).dest;
        auto predicted = Canvas::predictTip(doc, canvas.f, key);
        if (bounds.isEmpty() || doc.layers.first().paint != original.layers.first().paint)
          return false;
        canvas.dab(canvas.pixel(canvas.mouse));
        auto actual = ::render(doc);
        if (predicted.adjusted != actual.adjusted.copy(bounds) ||
            predicted.result != actual.result.copy(bounds))
          return false;
      }
  canvas.tool = Canvas::Eraser;
  canvas.diameter = 15;
  canvas.opacity = 75;
  canvas.shape = Canvas::Circle;
  original.layers.first().image.fill(Qt::black);
  Layer upper;
  upper.image = QImage(32, 32, QImage::Format_ARGB32_Premultiplied);
  upper.image.fill(Qt::gray);
  upper.position.translate(16, 8);
  original.layers.append(upper);
  original.selected = 1;
  for (bool all : {false, true})
    for (int feather : {0, 70}) {
      doc = original;
      canvas.eraseAll = all;
      canvas.feather = feather;
      canvas.f = ::render(doc);
      auto key = canvas.previewKey();
      auto bounds = Canvas::previewStamp(canvas.f.adjusted, key).dest;
      auto predicted = Canvas::predictTip(doc, canvas.f, key);
      if (doc.layers.last().image != upper.image)
        return false;
      canvas.dab(canvas.pixel(canvas.mouse));
      auto actual = ::render(doc);
      if (predicted.adjusted != actual.adjusted.copy(bounds) ||
          predicted.original != actual.original.copy(bounds) ||
          predicted.result != actual.result.copy(bounds) ||
          (actual.adjusted.constScanLine(23)[30] > 128) != all)
        return false;
    }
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
  canvas.d.ensureLayers();
  for (int tool = 2; tool <= Canvas::MatchTone; ++tool) {
    canvas.tool = tool == 4 ? Canvas::Pencil : tool;
    canvas.brushGray = tool == 3 ? 0 : tool == 4 ? 128 : 255;
    canvas.d.layers.first().paint =
        QImage(canvas.d.size, QImage::Format_ARGB32_Premultiplied);
    canvas.d.layers.first().paint.fill(tool == 7 ? qRgb(0, 0, 0) : 0);
    if (tool == Canvas::Eraser)
      canvas.feather = 0;
    auto &paint = canvas.d.layers.first().paint;
    const auto alpha = [&] { return qAlpha(paint.pixel(32, 32)); };
    for (int pass = 0; pass < 2; ++pass) {
      move(QEvent::MouseButtonPress, 32);
      const auto center = paint.pixel(32, 32);
      const int expected = pass ? 130 : 76;
      if (abs(alpha() - (tool == 7 ? 255 - expected : expected)) > 2) {
        qWarning() << "Unexpected opacity" << tool << pass << alpha();
        return false;
      }
      move(QEvent::MouseMove, 46);
      move(QEvent::MouseMove, 32);
      auto once = paint;
      move(QEvent::MouseMove, 46);
      move(QEvent::MouseButtonRelease, 32);
      if (paint.pixel(32, 32) != center ||
          once != paint) {
        qWarning() << "Stacked opacity in tool" << tool << "pass" << pass
                   << alpha();
        return false;
      }
    }
  }
  canvas.tool = Canvas::Paintbrush;
  canvas.brushGray = 143;
  canvas.opacity = 100;
  canvas.feather = 100;
  canvas.diameter = 21;
  for (auto shape : {Canvas::Circle, Canvas::Square, Canvas::Triangle}) {
    canvas.shape = shape;
    canvas.d.layers.first().paint.fill(0);
    move(QEvent::MouseButtonPress, 32);
    move(QEvent::MouseButtonRelease, 32);
    auto &mask = canvas.d.layers.first().paint;
    int middle = qAlpha(mask.pixel(32, 37));
    if (qRed(mask.pixel(32, 32)) != 143 || middle < 125 || middle > 145 ||
        qAlpha(mask.pixel(32, 42)) >= middle || qAlpha(mask.pixel(32, 43)))
      return false;
  }
  canvas.tool = Canvas::MatchTone;
  canvas.f.adjusted.scanLine(37)[32] = 130;
  for (auto shape : {Canvas::Circle, Canvas::Square, Canvas::Triangle}) {
    canvas.shape = shape;
    for (int feather : {0, 100}) {
      canvas.feather = feather;
      auto &mask = canvas.d.layers.first().paint;
      mask.fill(0);
      move(QEvent::MouseButtonPress, 32);
      move(QEvent::MouseButtonRelease, 32);
      int edge = qAlpha(mask.pixel(32, 37));
      if (qRed(mask.pixel(32, 32)) != 140 || qAlpha(mask.pixel(32, 33)) ||
          (feather ? edge < 125 || edge > 145 : edge != 255))
        return false;
    }
  }
  canvas.shape = Canvas::Circle;
  canvas.diameter = 9;
  // Same gray on both sides of a one-pixel grid line. Keep the starting
  // region fixed even after the pointer crosses into the other cell.
  canvas.f.adjusted.fill(120);
  for (int y = 0; y < 64; y++) {
    canvas.f.adjusted.scanLine(y)[34] = 0;
  }
  canvas.f.adjusted.scanLine(32)[33] = 136;
  canvas.f.adjusted.scanLine(31)[33] = 137;
  canvas.contiguous = true;
  canvas.opacity = 100;
  canvas.tolerance = 16;
  for (int tool : {2, 3, 5, 6, 7, Canvas::MatchTone, Canvas::Bucket}) {
    canvas.tool = tool;
    if (tool == Canvas::Eraser)
      canvas.feather = 0;
    auto &mask = canvas.d.layers.first().paint;
    mask = QImage(canvas.d.size, QImage::Format_ARGB32_Premultiplied);
    mask.fill(tool == 7 ? qRgb(0, 0, 0) : 0);
    move(QEvent::MouseButtonPress, 32);
    move(QEvent::MouseMove, 44);
    move(QEvent::MouseButtonRelease, 44);
    auto changed = [&](int x, int y) {
      return (qAlpha(mask.pixel(x, y)) != 0) != (tool == 7);
    };
    if (!changed(32, 32) || !changed(33, 32) || changed(34, 32) ||
        changed(35, 32) || changed(44, 32) || (changed(33, 31))) {
      qWarning() << "Stroke region mismatch" << tool;
      return false;
    }
    if (tool == Canvas::Bucket &&
        (!changed(0, 0) || qRed(mask.pixel(33, 32)) != canvas.brushValue()))
      return false;
  }
  canvas.tool = Canvas::Bucket;
  canvas.fillContiguous = false;
  canvas.brushGray = 77;
  canvas.d.layers.first().paint.fill(0);
  move(QEvent::MouseButtonPress, 32);
  move(QEvent::MouseButtonRelease, 32);
  auto &fillMask = canvas.d.layers.first().paint;
  if (qRed(fillMask.pixel(44, 32)) != 77 || qAlpha(fillMask.pixel(34, 32)) ||
      qAlpha(fillMask.pixel(33, 31)) || qRed(fillMask.pixel(33, 32)) != 77)
    return false;
  QImage corners(2, 2, QImage::Format_Grayscale8);
  corners.fill(0);
  corners.scanLine(0)[0] = corners.scanLine(1)[1] = 255;
  return !Canvas::connectedArea(corners, {0, 0}, 50).constScanLine(1)[1];
}
bool checkToneAlpha() {
  QImage ramp(256, 1, QImage::Format_ARGB32_Premultiplied);
  for (int i = 0; i < 256; ++i)
    ramp.setPixel(i, 0, qRgb(i, i, i));
  for (auto target : {ToneAlpha::White, ToneAlpha::Black}) {
    auto pixels = ramp;
    ToneAlpha{target}.apply(pixels);
    for (int i = 0; i < 256; ++i) {
      QRgb expected = target == ToneAlpha::White ? qRgba(0, 0, 0, 255 - i)
                                                  : qRgba(i, i, i, i);
      if (pixels.pixel(i, 0) != expected)
        return false;
    }
    pixels = ramp;
    ToneAlpha{target, 30, true}.apply(pixels);
    for (int i = 0; i < 256; ++i) {
      bool clear = target == ToneAlpha::White ? i >= 225 : i <= 30;
      if (pixels.pixel(i, 0) != (clear ? 0 : ramp.pixel(i, 0)))
        return false;
    }
    pixels.fill(qRgba(64, 64, 64, 128));
    ToneAlpha{target}.apply(pixels);
    if (qAlpha(pixels.pixel(0, 0)) != 64)
      return false;
    ToneAlpha{target, 255}.apply(pixels);
    if (pixels.pixel(0, 0))
      return false;
  }
  return true;
}
int smoke(Studio &w) {
  {
    Canvas empty;
    bool opened = false;
    empty.openPaths = [&](QStringList) { opened = true; };
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(10, 10), QPointF(10, 10),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&empty, &press);
    if (opened || empty.drag)
      return 218;
  }
  if (!checkToneAlpha())
    return 180;
  if (!checkTipPreview())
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
    if (w.top->actions().size() != 1 ||
        w.modes->mapTo(&w, w.modes->rect().topRight()).x() >= w.width())
      return 31;
    if (!w.views->button(3)->isVisible())
      return 32;
  }
  const int toolbarHeight = w.top->height();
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
  auto tabs = w.findChild<QTabWidget *>("toneTabs");
  if (!tabs || tabs->currentIndex() != 0 ||
      tabs->count() != 3 || tabs->tabText(2) != "Texture" ||
      w.side->itemAt(w.side->count() - 2)->widget() != w.layerList->parentWidget())
    return 54;
  auto imagePanel = w.side->itemAt(1)->widget();
  if (!imagePanel->isAncestorOf(w.values["Tones"]) ||
      !imagePanel->isAncestorOf(w.swatches["Ink"]) ||
      !imagePanel->isAncestorOf(w.swatches["Paper"]) ||
      w.values["Tones"]->accessibleName() != "Grays")
    return 202;
  auto imageHeader = static_cast<QToolButton *>(w.side->itemAt(0)->widget());
  imageHeader->click();
  QApplication::processEvents();
  if (!w.lock->isChecked() || w.lock->icon().isNull() ||
      w.W->x() >= w.lock->x() || w.lock->x() >= w.H->x())
    return 205;
  w.W->setValue(256);
  if (w.H->value() != 128)
    return 206;
  w.lock->click();
  w.W->setValue(128);
  if (w.H->value() != 128)
    return 207;
  w.lock->click();
  if (w.H->value() != 64)
    return 217;
  imageHeader->click();
  tabs->setCurrentIndex(1);
  w.values["Shadows"]->setValue(8);
  tabs->setCurrentIndex(0);
  if (w.d.p["Shadows"].toInt() != 8)
    return 55;
  w.values["Shadows"]->setValue(0);
  if (w.method->currentText() != "Floyd–Steinberg" ||
      !tabs->widget(2)->isAncestorOf(w.checks["Median"]) ||
      !tabs->widget(2)->isAncestorOf(w.values["Smooth"]) ||
      !tabs->widget(2)->isAncestorOf(w.values["Edge"]))
    return 57;
  w.selectTool(5);
  c->anchored = true;
  c->setAttribute(Qt::WA_UnderMouse, true);
  c->mouse = c->origin() + QPointF(10, 10) * c->zoom;
  if (!c->canPreviewTip())
    return 79;
  key(c, Qt::Key_Alt, Qt::AltModifier);
  if (!c->sampling || c->canPreviewTip())
    return 80;
  key(c, Qt::Key_Alt, Qt::NoModifier, QEvent::KeyRelease);
  if (!c->canPreviewTip())
    return 81;
  w.shapeButton->menu()->actions()[1]->trigger();
  if (c->shape != Canvas::Square || c->previewKey().shape != Canvas::Square)
    return 82;
  w.selectTool(Canvas::Pencil);
  if (c->shape != Canvas::Circle)
    return 83;
  w.selectTool(5);
  if (c->shape != Canvas::Square)
    return 84;
  w.setShape(Canvas::Circle);
  c->anchored = false;
  w.selectTool(0);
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
  auto compareButton = w.findChild<QPushButton *>("comparePatterns");
  if (!compareButton || compareButton->x() <= w.method->geometry().right() ||
      abs(compareButton->geometry().center().y() - w.method->geometry().center().y()) > 1)
    return 222;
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
  bool opened = false;
  QTimer::singleShot(0, &w, [&] {
    if (auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
      opened = dialog->windowTitle() == "Compare patterns";
      dialog->reject();
    }
  });
  compareButton->click();
  if (!opened)
    return 223;
  w.activateWindow();
  QApplication::processEvents();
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
  w.activateWindow();
  QApplication::processEvents();
  auto cropTool = w.toolActions.value(1);
  cropTool->trigger();
  if (c->selection != im.rect())
    return 46;
  auto knob = c->grip(Canvas::rotationHandle);
  auto rotated = knob + QPointF(90, 0);
  pointer(QEvent::MouseButtonPress, knob);
  pointer(QEvent::MouseMove, rotated);
  pointer(QEvent::MouseButtonRelease, rotated);
  if (!c->angle || c->selection != im.rect())
    return 47;
  key(c, Qt::Key_Escape);
  if (c->tool || c->angle || c->selection.isValid())
    return 91;
  cropTool->trigger();
  auto from = c->grip(0), to = from + QPointF(6, 4) * c->zoom;
  pointer(QEvent::MouseButtonPress, from);
  pointer(QEvent::MouseMove, to);
  pointer(QEvent::MouseButtonRelease, to);
  key(c, Qt::Key_Return);
  wait();
  if (w.d.size != QSize(122, 60) || c->tool)
    return 48;
  w.history(false);
  wait();
  cropTool->trigger();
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
  // Even a crop against an edge must have source pixels at every corner.
  for (auto rect : {im.rect(), QRect(0, 2, 5, 62), QRect(56, 0, 72, 17)}) {
    c->selection = rect;
    for (int degrees = -180; degrees <= 180; degrees += 3) {
      c->angle = degrees;
      auto bounds = c->cropRotation().inverted().mapRect(QRectF(rect));
      if (!QRectF(im.rect()).adjusted(-1e-6, -1e-6, 1e-6, 1e-6).contains(bounds))
        return 94;
    }
  }
  c->selection = im.rect();
  c->angle = 33;
  auto expectedPlacement = c->cropRotation();
  key(c, Qt::Key_Return);
  wait();
  Doc solid = w.d;
  solid.src.fill(Qt::white);
  solid.layers.first().image = solid.src;
  auto rotatedImage = ::render(solid).original;
  for (int y = 0; y < rotatedImage.height(); ++y)
    for (int x = 0; x < rotatedImage.width(); ++x)
      if (qRed(rotatedImage.pixel(x, y)) < 254)
        return 95;
  if (w.d.transform() != expectedPlacement || c->tool ||
      !w.writeProject(base + "-rotation.dstudio"))
    return 92;
  {
    Studio restored;
    restored.load(base + "-rotation.dstudio");
    if (restored.d.transform() != w.d.transform())
      return 93;
  }
  w.history(false);
  wait();
  c->tool = 2;
  c->brushGray = 255;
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
  w.toolActions.value(Canvas::MatchTone)->trigger();
  QApplication::processEvents();
  if (!w.options->isVisible() || !w.rows["Tolerance"]->isVisible())
    return 58;
  w.resize(600, 700);
  QApplication::processEvents();
  if (w.top->height() != toolbarHeight || !w.nextOptions->isVisible() ||
      w.rows["TipSize"]->x() <= w.shapeButton->geometry().right())
    return 72;
  auto feather = w.rows["Feather"]->findChild<QSpinBox *>();
  if (c->feather != 0)
    return 99;
  feather->setValue(43);
  w.toolActions.value(Canvas::Paintbrush)->trigger();
  if (c->feather != 60)
    return 100;
  w.toolActions.value(Canvas::MatchTone)->trigger();
  if (c->feather != 43)
    return 101;
  feather->setValue(0);
  QApplication::processEvents();
  auto reachable = [&w](QWidget *row) {
    w.toolScroll->ensureWidgetVisible(row, 0, 0);
    auto viewport = w.toolScroll->viewport();
    return row->isVisible() && viewport->rect().contains(
        QRect(row->mapTo(viewport, QPoint()), row->size()));
  };
  for (auto name : {"TipSize", "Opacity", "Feather", "Tolerance"})
    if (!reachable(w.rows[name]))
      return 66;
  w.resize(1180, 700);
  QApplication::processEvents();
  w.toolActions.value(Canvas::Bucket)->trigger();
  if (c->tool != Canvas::Bucket || !w.connected->isVisible() ||
      !w.connected->isChecked() || !w.currentColor->isVisible() ||
      w.shapeButton->isVisible() || w.rows["TipSize"]->isVisible() ||
      w.rows["Opacity"]->isVisible() || !w.rows["Tolerance"]->isVisible())
    return 94;
  w.toolActions.value(Canvas::Pencil)->trigger();
  w.connected->click();
  if (!c->contiguous || !w.rows["Tolerance"]->isVisible())
    return 95;
  w.connected->click();
  w.toolActions.value(Canvas::MatchTone)->trigger();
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
  w.toolActions.value(Canvas::Pencil)->trigger();
  if (c->opacity != 100 || w.rows["Tolerance"]->isVisible())
    return 63;
  QApplication::processEvents();
  if (w.left->actions().mid(0, 5) != QList<QAction *>{w.toolActions.value(0),
        w.toolActions.value(Canvas::Move), w.marqueeAction, w.toolActions.value(1),
        w.transformAction} || c->cursor().shape() != Qt::BlankCursor)
    return 198;
  if (w.left->actions().size() != 13 || c->tool != Canvas::Pencil ||
      !w.currentColor->isVisible() || !w.backColor->isVisible() ||
      w.graySlider->isVisible())
    return 73;
  const auto colorRevision = w.serial;
  const auto colorHistory = w.undo.size();
  key(c, Qt::Key_D);
  w.backColor->click();
  w.graySlider->setValue(170);
  w.picker->close();
  if (c->brushValue() != 0 || c->brushValue(true) != 170)
    return 115;
  key(c, Qt::Key_X);
  if (c->brushValue() != 170 || c->brushValue(true) != 0)
    return 116;
  key(c, Qt::Key_D);
  if (c->brushValue() != 0 || c->brushValue(true) != 255 ||
      w.serial != colorRevision || w.undo.size() != colorHistory)
    return 117;
  w.currentColor->click();
  w.graySlider->setValue(90);
  if (c->brushValue() != 90)
    return 74;
  for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
    QMouseEvent click(type, QPointF(105, 5), QPointF(105, 5), Qt::LeftButton,
                      Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(w.graySlider, &click);
  }
  if (abs(c->brushValue() - 128) > 1 || w.picker->isVisible())
    return 75;
  for (auto modifier : {Qt::ControlModifier, Qt::MetaModifier}) {
#ifndef Q_OS_MAC
    if (modifier == Qt::MetaModifier)
      continue;
#endif
    auto pos = atPixel(90);
    int priorColor = c->brushValue();
    auto previousSerial = w.serial;
    for (auto button : {Qt::LeftButton, Qt::RightButton}) {
      QMouseEvent press(QEvent::MouseButtonPress, pos, pos, button, button, modifier);
      QApplication::sendEvent(c, &press);
      if (c->drag || w.serial != previousSerial || c->brushValue() != priorColor)
        return 154;
    }
  }
  auto sample = [&](int x) {
    auto revision = w.serial;
    auto depth = w.undo.size();
    auto mask = c->d.layers.at(c->d.selected).paint;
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
           depth == w.undo.size() && c->d.layers.at(c->d.selected).paint == mask;
  };
  w.toolActions.value(Canvas::Bucket)->trigger();
  if (!sample(23) || c->brushValue() != c->f.adjusted.constScanLine(32)[23] ||
      w.currentColor->icon().pixmap(18, 18).toImage().pixelColor(9, 9).red() !=
          c->brushValue())
    return 106;
  w.connected->click();
  if (c->fillContiguous)
    return 107;
  w.toolActions.value(Canvas::Pencil)->trigger();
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
  w.resize(600, 700);
  for (int count : {2, 4, 8, 16, 17, 256}) {
    w.values["Tones"]->setValue(count);
    wait();
    QApplication::processEvents();
    for (auto name : {"TipSize", "Opacity"}) {
      auto row = w.rows[name];
      if (!reachable(row))
        return 79;
    }
    w.currentColor->click();
    if (!w.currentColor->isVisible() ||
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
    w.picker->close();
  }
  w.toolActions.value(Canvas::Paintbrush)->trigger();
  w.connected->click();
  w.values["Tones"]->setValue(16);
  wait();
  if (c->tool != Canvas::Paintbrush)
    return 96;
  auto scroll = w.toolScroll->horizontalScrollBar();
  if (scroll->maximum() <= 0 || !w.nextOptions->isEnabled())
    return 97;
  for (int i = 0; i < 6 && w.nextOptions->isEnabled(); ++i)
    w.nextOptions->click();
  auto tolerance = w.rows["Tolerance"];
  if (scroll->value() != scroll->maximum() || !w.previousOptions->isEnabled() ||
      tolerance->mapTo(&w, tolerance->rect().topRight()).x() >= w.width())
    return 200;
  w.previousOptions->click();
  if (scroll->value() == scroll->maximum())
    return 201;
  w.connected->click();
  w.values["Tones"]->setValue(256);
  w.toolActions.value(Canvas::Pencil)->trigger();
  if (w.rows["Feather"]->isVisible())
    return 98;
  w.graySlider->setValue(255);
  w.resize(1180, 700);
  w.toolActions.value(Canvas::MatchTone)->trigger();
  if (c->opacity != 50)
    return 64;
  w.toolActions.value(0)->trigger();
  if (w.options->isVisible() || w.top->height() != toolbarHeight)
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
  auto lowSlider = w.rows["Low"]->findChild<QSlider *>();
  auto scrollControl = [](QWidget *control, int delta) {
    QPointF center = control->rect().center();
    QWheelEvent scroll(center, control->mapToGlobal(center), {}, {0, delta},
                       Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(control, &scroll);
  };
  auto tonesInput = w.values["Tones"];
  const int tonesBefore = tonesInput->value();
  const int grayBefore = w.graySlider->value();
  const int methodBefore = w.method->currentIndex();
  int sliderBefore = lowSlider->value();
  scrollControl(lowSlider, sliderBefore ? -120 : 120);
  scrollControl(w.graySlider, grayBefore ? -120 : 120);
  scrollControl(tonesInput, -120);
  scrollControl(w.method, methodBefore ? 120 : -120);
  if (tonesInput->value() != tonesBefore || lowSlider->value() != sliderBefore ||
      w.graySlider->value() != grayBefore || w.method->currentIndex() != methodBefore)
    return 108;
  auto initialBits = c->f.bits;
  tonesInput->setValue(4);
  wait();
  if (c->f.adjusted == normal || c->f.bits == initialBits ||
      c->f.result.colorCount() != 2)
    return 68;
  tonesInput->setValue(256);
  wait();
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
  c->brushGray = 255;
  c->opacity = 100;
  c->dab({4, 4});
  c->brushGray = 0;
  c->dab({120, 50});
  w.set("Black", 83);
  w.set("Method", 1);
  wait();
  if (c->f.adjusted.constScanLine(4)[4] != 255 ||
      c->f.result.pixelIndex(120, 50))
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
  if (qAlpha(w.d.layers.at(w.d.selected).paint.pixel(120, 50)))
    return 12;
  c->tool = 2;
  c->dab({120, 50});
  w.changed();
  wait();
  auto prior = w.d.p;
  w.findChild<QAction *>("resetAll")->trigger();
  wait();
  if (w.d.p != defaults() ||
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
  if (QApplication::platformName() == "offscreen") {
    QApplication::clipboard()->clear();
    for (int pass = 0; pass < 2; ++pass) {
      QSettings settings(base + ".ini", QSettings::IniFormat);
      NewDocumentDialog dialog(&w, settings);
      auto presets = dialog.findChild<QListWidget *>();
      auto fields = dialog.findChildren<QSpinBox *>();
      auto button = [&](QString name) -> QPushButton * {
        for (auto b : dialog.findChildren<QPushButton *>())
          if (b->text() == name)
            return b;
        return nullptr;
      };
      if (button("Use Clipboard Dimensions") || fields.size() != 2 ||
          dialog.dimensions() != QSize(1024, 1024) || button("−")->isEnabled())
        return 110;
      if (!pass) {
        for (auto field : fields)
          field->setValue(32000);
        if (button("Create")->isEnabled() || button("＋ Add Size")->isEnabled())
          return 111;
        fields.first()->setValue(345);
        fields.last()->setValue(678);
        button("＋ Add Size")->click();
        if (button("＋ Add Size")->isEnabled())
          return 112;
      } else {
        presets->setCurrentRow(presets->count() - 1);
        if (dialog.dimensions() != QSize(345, 678))
          return 113;
        button("−")->click();
        if (!button("＋ Add Size")->isEnabled() || button("−")->isEnabled())
          return 114;
      }
    }
    auto source = im.scaled(640, 320);
    QApplication::clipboard()->setImage(source);
    w.activateWindow();
    QApplication::processEvents();
    QTimer::singleShot(0, [] {
      auto dialog = QApplication::activeModalWidget();
      if (!dialog)
        return;
      for (auto button : dialog->findChildren<QPushButton *>())
        if (button->text() == "Use Clipboard Dimensions")
          button->click();
      for (auto button : dialog->findChildren<QPushButton *>())
        if (button->text() == "Create") {
          button->click();
          return;
        }
      dialog->close();
    });
    key(w.c, Qt::Key_N, Qt::ControlModifier);
    auto blanks = Studio::windows();
    blanks.removeAll(&w);
    if (blanks.size() != 1 || blanks.first()->d.size != source.size() ||
        blanks.first()->d.src.pixel(0, 0) != qRgb(255, 255, 255) ||
        blanks.first()->dirty || blanks.first()->c->brushValue() != 0 ||
        blanks.first()->c->tool != Canvas::Paintbrush)
      return 109;
    blanks.first()->close();
    w.activateWindow();
    QApplication::processEvents();
    key(w.c, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
    auto docs = Studio::windows();
    docs.removeAll(&w);
    if (docs.size() != 1 || docs.first()->d.src != source ||
        !docs.first()->dirty || !w.dirty || w.undo.size() != historySize)
      return 90;
    reply(QMessageBox::Discard);
    docs.first()->close();

    w.load(base + ".png");
    w.activateWindow();
    Layer patch;
    patch.image = QImage(16, 16, QImage::Format_ARGB32_Premultiplied);
    patch.image.fill(QColor(80, 80, 80, 128));
    patch.position.translate(20, 10);
    patch.paint = QImage(im.size(), QImage::Format_ARGB32_Premultiplied);
    patch.paint.fill(0);
    patch.paint.setPixel(28, 18, qRgb(0, 0, 0));
    w.addLayer(patch);
    wait();
    w.restoreMarquee({QRect(24, 14, 8, 8), 45});
    c->setFocus();
    QApplication::processEvents();
    auto before = w.undo.size();
    key(c, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    if (QApplication::clipboard()->image() != c->f.result || w.undo.size() != before)
      return 199;
    key(c, Qt::Key_C, Qt::ControlModifier);
    auto copied = QApplication::clipboard()->image();
    if (copied.size() != QSize(12, 12) || qAlpha(copied.pixel(0, 0)) ||
        copied.pixel(6, 6) != qRgb(0, 0, 0) || qAlpha(copied.pixel(5, 5)) != 128 ||
        w.undo.size() != before)
      return 160;
    key(c, Qt::Key_X, Qt::ControlModifier);
    wait();
    if (qAlpha(w.d.layers.at(1).image.pixel(8, 8)) ||
        qAlpha(w.d.layers.at(1).paint.pixel(28, 18)) ||
        !qAlpha(w.d.layers.at(1).image.pixel(2, 2)) || w.d.layers.first().image != im)
      return 161;
    key(c, Qt::Key_V, Qt::ControlModifier);
    wait();
    if (w.d.selected != 2 || w.d.layers.last().image != copied ||
        w.d.layers.last().position.map(QPoint()) != QPoint(22, 12))
      return 162;
    w.history(false);
    w.history(false);
    wait();
    if (w.d.layers.size() != 2 || w.d.layers.last().paint != patch.paint ||
        w.d.layers.last().image != patch.image)
      return 163;

    w.restoreMarquee({QRect(24, 14, 8, 8), 45});
    c->setFocus();
    key(c, Qt::Key_E);
    if (c->tool != Canvas::Eraser || !w.allLayers->isVisible() ||
        w.allLayers->isChecked() || !w.rows["Feather"]->isVisible())
      return 171;
    w.resize(1024, 700);
    QApplication::processEvents();
    if (w.top->height() != toolbarHeight || w.nextOptions->isVisible() ||
        w.views->button(0)->height() != w.rows["Opacity"]->height() ||
        w.connected->mapTo(&w, w.connected->rect().topRight()).x() >= w.width() ||
        w.connected->mapTo(&w, w.connected->rect().center()).y() !=
            w.views->button(0)->mapTo(&w, w.views->button(0)->rect().center()).y())
      return 176;
    for (auto name : {"TipSize", "Opacity", "Feather"}) {
      auto row = w.rows[name];
      auto slider = row->findChild<QSlider *>();
      auto label = row->findChild<QLabel *>();
      auto number = row->findChild<QSpinBox *>();
      if (row->width() > 155 || row->height() > 36 ||
          label->geometry().bottom() >= slider->y() ||
          slider->geometry().right() >= number->x())
        return 177;
    }
    c->contiguous = false;
    c->diameter = 18;
    c->feather = 0;
    c->opacity = 100;
    auto erase = [&] {
      auto point = c->origin() + c->zoom * QPointF(28.5, 18.5);
      pointer(QEvent::MouseButtonPress, point);
      pointer(QEvent::MouseMove, point + QPointF(c->zoom, 0));
      pointer(QEvent::MouseButtonRelease, point);
      wait();
    };
    erase();
    if (qAlpha(w.d.layers.at(1).image.pixel(8, 8)) ||
        qAlpha(w.d.layers.at(1).paint.pixel(28, 18)) ||
        w.d.layers.first().image != im || w.undo.size() != before + 1)
      return 172;
    w.history(false);
    wait();
    w.allLayers->click();
    erase();
    if (qAlpha(w.d.layers.first().image.pixel(28, 18)) ||
        qAlpha(w.d.layers.last().image.pixel(8, 8)) ||
        qAlpha(w.d.layers.last().paint.pixel(28, 18)) ||
        w.d.layers.first().image.pixel(22, 12) != im.pixel(22, 12) ||
        w.d.layers.last().image.pixel(2, 2) != patch.image.pixel(2, 2) ||
        w.undo.size() != before + 1 || w.d.src != im)
      return 173;
    w.history(false);
    wait();
    if (w.d.layers.first().image != im || w.d.layers.last().paint != patch.paint ||
        w.d.layers.last().image != patch.image)
      return 174;
    w.allLayers->click();
    c->setFocus();
    QApplication::clipboard()->setImage(source);
    key(c, Qt::Key_V, Qt::ControlModifier);
    wait();
    if (w.d.selected != 2 || w.d.layers.last().image.size() != source.size() ||
        w.d.layers.last().position.map(QPoint()) != QPoint(-256, -128))
      return 164;
  }
  // Exercise the actual tools on a transparent layer over a photograph.
  w.load(base + ".png");
  w.activateWindow();
  for (auto button : w.panel->findChildren<QToolButton *>())
    if (button->text() == "Layers")
      button->setChecked(true);
  w.panel->ensureWidgetVisible(w.layerList);
  Layer ink;
  ink.name = "Ink";
  w.addLayer(ink);
  wait();
  if (w.layerList->count() != 2 || w.layerList->item(0)->icon().isNull() ||
      w.d.selected != 1 || w.d.layers.first().image != im)
    return 120;
  auto dragBetween = [&](QPointF a, QPointF b) {
    pointer(QEvent::MouseButtonPress, a);
    pointer(QEvent::MouseMove, b);
    pointer(QEvent::MouseButtonRelease, b);
  };
  auto canvasPoint = [&](int x, int y) {
    return c->origin() + c->zoom * QPointF(x + .5, y + .5);
  };
  w.toolActions.value(Canvas::Marquee)->trigger();
  dragBetween(canvasPoint(8, 8), canvasPoint(23, 23));
  if (c->marquee != QRect(8, 8, 16, 16))
    return 121;
  auto beforeSelection = w.serial;
  auto beforeHistory = w.undo.size();
  dragBetween(c->grip(4), c->grip(4) + QPointF(25, 4) * c->zoom);
  if (c->marquee != QRect(33, 12, 16, 16))
    return 141;
  dragBetween(c->grip(5), c->grip(5) + QPointF(8, 0) * c->zoom);
  dragBetween(c->grip(8), c->grip(8) + QPointF(4, 2) * c->zoom);
  if (c->marquee != QRect(33, 12, 28, 18))
    return 142;
  auto pivot = c->grip(4);
  auto rotationStart = c->grip(Canvas::rotationHandle);
  dragBetween(rotationStart, pivot + QPointF(pivot.y() - rotationStart.y(), 0));
  if (abs(c->marqueeAngle - 90) > .01 || w.serial != beforeSelection ||
      w.undo.size() != beforeHistory || !c->selectedPixels().contains({47, 8}) ||
      c->selectedPixels().contains({34, 18}))
    return 143;
  w.toolActions.value(Canvas::Pencil)->trigger();
  c->diameter = 60;
  c->brushGray = 0;
  c->contiguous = false;
  dragBetween(canvasPoint(47, 20), canvasPoint(47, 21));
  wait();
  auto rotatedPaint = w.d.layers.at(1).paint;
  if (!qAlpha(rotatedPaint.pixel(47, 8)) || qAlpha(rotatedPaint.pixel(34, 18)))
    return 146;
  key(c, Qt::Key_V);
  auto moveDepth = w.undo.size();
  auto sourceBox = c->marquee;
  if (c->tool != Canvas::Move || !c->selection.isEmpty())
    return 190;
  dragBetween(canvasPoint(5, 5), canvasPoint(12, 12));
  pointer(QEvent::MouseButtonPress, canvasPoint(47, 20));
  pointer(QEvent::MouseMove, canvasPoint(87, 20));
  QElapsedTimer previewWait;
  previewWait.start();
  while (c->moveBusy && previewWait.elapsed() < 3000)
    QApplication::processEvents();
  auto moving = w.d;
  moving.layers[moving.selected].transformContent(moving.transform(),
      QTransform::fromTranslate(40, 0), c->selectedPixels());
  auto expectedMove = ::render(moving);
  if (c->moveFrame.result != expectedMove.result || c->moveFrame.adjusted != expectedMove.adjusted ||
      c->moveOffset != QPoint(40, 0) || w.undo.size() != moveDepth)
    return 191;
  key(c, Qt::Key_Escape);
  pointer(QEvent::MouseButtonRelease, canvasPoint(87, 20));
  if (c->marquee != sourceBox || !c->moveOffset.isNull() || w.undo.size() != moveDepth)
    return 192;
  dragBetween(canvasPoint(47, 20), canvasPoint(87, 20));
  wait();
  auto translated = w.d.layers.last().paint;
  if (c->tool != Canvas::Move || c->marquee != sourceBox.translated(40, 0) ||
      abs(c->marqueeAngle - 90) > .01 || w.undo.size() != moveDepth + 1 ||
      qAlpha(translated.pixel(47, 8)) || !qAlpha(translated.pixel(87, 8)) ||
      w.d.layers.first().image != im)
    return 193;
  w.history(false);
  if (c->tool != Canvas::Move || c->marquee != sourceBox ||
      w.d.layers.last().paint != rotatedPaint)
    return 194;
  w.history(true);
  if (c->marquee != sourceBox.translated(40, 0) || w.d.layers.last().paint != translated)
    return 195;
  w.history(false);
  wait();
  key(c, Qt::Key_T, Qt::ControlModifier);
  if (c->tool != Canvas::Transform || !c->movement().isIdentity())
    return 144;
  key(c, Qt::Key_Escape);
  if (abs(c->marqueeAngle - 90) > .01)
    return 145;
  key(c, Qt::Key_T, Qt::ControlModifier);
  dragBetween(c->grip(4), c->grip(4) + QPointF(40, 0) * c->zoom);
  key(c, Qt::Key_Return);
  wait();
  auto movedPaint = w.d.layers.at(1).paint;
  if (qAlpha(movedPaint.pixel(47, 8)) || !qAlpha(movedPaint.pixel(87, 8)) ||
      qAlpha(movedPaint.pixel(74, 18)) || c->tool != Canvas::Marquee ||
      abs(c->marqueeAngle - 90) > .01 || !c->selectedPixels().contains({87, 8}) ||
      c->selectedPixels().contains({47, 8}))
    return 147;
  w.history(false);
  w.history(false);
  wait();
  w.toolActions.value(Canvas::Marquee)->trigger();
  dragBetween(canvasPoint(40, 30), canvasPoint(60, 40));
  dragBetween(canvasPoint(8, 8), canvasPoint(23, 23));
  if (c->marquee != QRect(8, 8, 16, 16) || c->marqueeAngle != 0)
    return 148;
  w.toolActions.value(Canvas::Pencil)->trigger();
  c->brushGray = 0;
  c->diameter = 60;
  c->opacity = 100;
  c->contiguous = false;
  dragBetween(canvasPoint(16, 16), canvasPoint(18, 16));
  wait();
  auto alphaAt = [&](int x, int y) {
    return qAlpha(w.d.layers.at(1).paint.pixel(x, y));
  };
  if (!alphaAt(10, 10) || alphaAt(24, 16) ||
      c->f.adjusted.constScanLine(16)[16] != 0)
    return 122;
  w.toolActions.value(Canvas::Marquee)->trigger();
  key(c, Qt::Key_D, Qt::ControlModifier);
  dragBetween(canvasPoint(8, 8), canvasPoint(15, 23));
  key(c, Qt::Key_T, Qt::ControlModifier);
  if (c->tool != Canvas::Transform || c->selection != c->marquee)
    return 123;
  auto localStart = c->selection;
  auto undoDepth = w.undo.size();
  auto redoDepth = w.redo.size();
  auto revisionStart = w.serial;
  key(c, Qt::Key_Z, Qt::ControlModifier);
  if (c->tool != Canvas::Transform || w.undo.size() != undoDepth)
    return 149;
  dragBetween(c->grip(4), c->grip(4) + QPointF(4, 0) * c->zoom);
  auto localMoved = c->selection;
  dragBetween(c->grip(8), c->grip(8) + QPointF(7, 8) * c->zoom);
  auto localScaled = c->selection;
  dragBetween(c->grip(Canvas::rotationHandle),
              c->grip(Canvas::rotationHandle) + QPointF(35, 0));
  auto localAngle = c->angle;
  key(c, Qt::Key_Z, Qt::ControlModifier);
  if (!localAngle || c->angle || c->selection != localScaled)
    return 150;
  w.history(false);
  if (c->selection != localMoved)
    return 151;
  w.history(false);
  if (c->selection != localStart)
    return 152;
  w.history(true);
  w.history(true);
  w.history(true);
  if (c->selection != localScaled || c->angle != localAngle ||
      w.undo.size() != undoDepth || w.redo.size() != redoDepth || w.serial != revisionStart)
    return 153;
  w.history(false);
  w.history(false);
  w.history(false);
  dragBetween(c->grip(4), c->grip(4) + QPointF(30, 0) * c->zoom);
  key(c, Qt::Key_Return);
  wait();
  if (alphaAt(10, 10) || !alphaAt(40, 10) || !alphaAt(18, 10) ||
      c->marquee != localStart.translated(30, 0) || c->tool != Canvas::Marquee ||
      c->selection != c->marquee)
    return 124;
  w.history(false);
  wait();
  if (!alphaAt(10, 10) || alphaAt(40, 10) || c->marquee != localStart)
    return 125;
  w.history(true);
  wait();
  if (c->marquee != localStart.translated(30, 0))
    return 159;
  key(c, Qt::Key_T, Qt::ControlModifier);
  if (c->selection != localStart.translated(30, 0) || !c->movement().isIdentity())
    return 160;
  key(c, Qt::Key_Return);
  key(c, Qt::Key_D, Qt::ControlModifier);
  auto pixels = w.d.layers.at(1).paint.cacheKey();
  key(c, Qt::Key_T, Qt::ControlModifier);
  auto boxBefore = c->selection;
  auto knobStart = c->grip(Canvas::rotationHandle);
  dragBetween(knobStart, knobStart + QPointF(50, 0));
  if (c->angle == 0 || boxBefore != QRect(16, 8, 30, 16))
    return 126;
  key(c, Qt::Key_Escape);
  if (c->tool || !w.d.layers.at(1).paintPosition.isIdentity())
    return 127;
  key(c, Qt::Key_T, Qt::ControlModifier);
  dragBetween(c->grip(8), c->grip(8) + QPointF(6, 4) * c->zoom);
  dragBetween(c->grip(4), c->grip(4) + QPointF(-20, 0) * c->zoom);
  key(c, Qt::Key_Return);
  wait();
  if (w.d.layers.at(1).paint.cacheKey() != pixels ||
      w.d.layers.at(1).paintPosition.isIdentity())
    return 128;
  w.layerList->item(0)->setText("Marks");
  w.layerOpacity->setValue(45);
  wait();
  auto composite = c->f.adjusted;
  w.layerList->item(0)->setCheckState(Qt::Unchecked);
  wait();
  if (c->f.adjusted == composite || c->f.adjusted != ::render(w.d).adjusted)
    return 129;
  w.layerList->item(0)->setCheckState(Qt::Checked);
  w.importLayer(base + ".png");
  wait();
  if (w.d.layers.size() != 3 || w.d.selected != 2 || c->f.adjusted == composite)
    return 130;
  if (!w.layerList->model()->moveRow({}, 0, {}, 2))
    return 131;
  wait();
  if (w.d.layers.last().name != "Marks" || c->f.adjusted != composite)
    return 132;
  w.layerList->setCurrentRow(0);
  w.panel->ensureWidgetVisible(w.layerList);
  QApplication::processEvents();
  auto originalLayer = w.d.layers.at(1);
  auto scaled = QTransform::fromScale(.25, .25);
  QPainterPath smallRegion;
  smallRegion.addRect(0, 0, 5, 5);
  if (!originalLayer.transformContent(scaled, QTransform::fromTranslate(6, 0),
                                      smallRegion) ||
      originalLayer.image.size() != im.size() ||
      originalLayer.image.pixel(90, 43) != im.pixel(90, 43) ||
      qAlpha(originalLayer.image.pixel(4, 4)) ||
      originalLayer.image.pixel(28, 4) != im.pixel(4, 4))
    return 136;
  if (!w.writeProject(base + "-layers.dstudio"))
    return 133;
  auto layeredResult = c->f.result;
  w.layerPercent->setFocus();
  w.removeLayer->click();
  if (w.d.layers.size() != 2)
    return 134;
  wait();
  key(QApplication::focusWidget(), Qt::Key_Z, Qt::ControlModifier);
  wait();
  if (w.d.layers.size() != 3 || w.layerList->count() != 3 ||
      w.d.selected != 2 || w.layerList->currentRow() != 0 ||
      w.d.layers.last().name != "Marks" || c->f.result != layeredResult) {
    qWarning() << "Layer undo" << w.d.layers.size() << w.layerList->count()
               << w.d.selected << w.layerList->currentRow() << QApplication::focusWidget();
    return 158;
  }
  key(QApplication::focusWidget(), Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
  wait();
  if (w.layerList->count() != 2 || w.d.layers.size() != 2)
    return 161;
  w.layerList->setFocus();
  w.removeLayer->click();
  if (w.d.layers.size() != 1 || w.removeLayer->isEnabled())
    return 162;
  key(QApplication::focusWidget(), Qt::Key_Z, Qt::ControlModifier);
  wait();
  if (w.d.layers.size() != 2 || !w.removeLayer->isEnabled() ||
      w.layerList->count() != 2)
    return 163;
  w.load(base + "-layers.dstudio");
  wait();
  if (w.d.layers.size() != 3 || w.d.selected != 2 ||
      w.d.layers.last().opacity != 45 || w.d.layers.last().name != "Marks" ||
      c->f.result != layeredResult || c->f.adjusted != composite)
    return 135;
  for (auto button : w.layerList->parentWidget()->findChildren<QPushButton *>())
    if (button->text() == "Duplicate")
      button->click();
  if (w.d.layers.size() != 4 || w.d.selected != 3)
    return 137;
  w.toolActions.value(Canvas::Transform)->trigger();
  c->initialCrop = c->selection;
  c->handle = 8;
  c->start = c->grip(8);
  c->mouse = c->start + QPointF(36, 0) * c->zoom;
  c->adjustTransform(true);
  if (c->selection.size() != QSize(72, 40))
    return 138;
  c->angle = 30;
  auto unchanged = w.d.layers.at(2).paintPosition;
  w.applyTransform();
  wait();
  if (w.d.layers.at(2).paintPosition != unchanged ||
      w.d.layers.at(3).paintPosition == unchanged)
    return 139;
  w.history(false);
  wait();
  if (w.d.layers.at(3).paintPosition != unchanged)
    return 140;
  auto big = im.scaled(384, 128);
  if (!big.save(base + "-big.png"))
    return 155;
  w.importLayer(base + "-big.png");
  wait();
  auto placement = w.d.layers.last().position * w.d.transform();
  if (c->tool != Canvas::Transform || c->selection != QRect(-128, -32, 384, 128) ||
      placement != QTransform::fromTranslate(-128, -32) ||
      !c->localUndo.isEmpty() || !c->localRedo.isEmpty())
    return 156;
  key(c, Qt::Key_Escape);
  if (w.d.layers.last().image.size() != big.size())
    return 157;
  w.activateWindow();
  c->setFocus();
  QApplication::processEvents();
  key(c, Qt::Key_1, Qt::ControlModifier);
  if (c->fit || c->zoom != 1 / c->devicePixelRatioF())
    return 181;
  key(c, Qt::Key_V);
  auto raw = w.d.layers.last().image;
  auto depth = w.undo.size();
  dragBetween(canvasPoint(20, 20), canvasPoint(20, 20));
  dragBetween(canvasPoint(20, 20), canvasPoint(31, 13));
  wait();
  if (c->tool != Canvas::Move || !c->selection.isEmpty() || w.undo.size() != depth + 1 ||
      w.d.layers.last().image.cacheKey() != raw.cacheKey() ||
      w.d.layers.last().position * w.d.transform() != placement * QTransform::fromTranslate(11, -7))
    return 196;
  w.history(false);
  wait();
  if (w.d.layers.last().position * w.d.transform() != placement)
    return 197;
  auto initial = c->f.adjusted;
  auto setTone = [&](bool accept) {
    QTimer::singleShot(0, [accept] {
      auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog)
        return;
      dialog->findChild<QComboBox *>()->setCurrentIndex(1);
      dialog->findChild<QSlider *>()->setValue(92);
      dialog->done(accept ? QDialog::Accepted : QDialog::Rejected);
    });
    w.editTone(ToneAlpha::Black);
    wait();
  };
  setTone(false);
  if (w.undo.size() != depth || w.d.layers.last().tone.target != ToneAlpha::Off ||
      c->f.adjusted != initial)
    return 182;
  setTone(true);
  ToneAlpha expectedTone{ToneAlpha::Black, 92, true};
  auto filtered = c->f.adjusted;
  if (w.d.layers.last().tone != expectedTone || w.d.layers.last().image != raw ||
      filtered == initial || w.undo.size() != depth + 1 ||
      !w.writeProject(base + "-alpha.dstudio"))
    return 183;
  w.history(false);
  wait();
  if (c->f.adjusted != initial || w.d.layers.last().tone.target != ToneAlpha::Off)
    return 184;
  w.load(base + "-alpha.dstudio");
  wait();
  if (w.d.layers.last().tone != expectedTone || c->f.adjusted != filtered)
    return 185;
  w.editTone(ToneAlpha::Off);
  wait();
  if (c->f.adjusted != initial)
    return 186;
  w.load(base + ".png");
  wait();
  w.orient(false, Studio::Orientation::Clockwise);
  wait();
  if (w.d.size != im.size().transposed() || c->f.original.pixel(63, 0) != im.pixel(0, 0))
    return 208;
  w.orient(false, Studio::Orientation::Horizontal);
  wait();
  if (c->f.original.pixel(0, 0) != im.pixel(0, 0))
    return 209;
  w.history(false);
  w.history(false);
  wait();
  Layer tile;
  tile.image = QImage(7, 6, QImage::Format_ARGB32_Premultiplied);
  tile.image.fill(Qt::white);
  tile.image.setPixel(3, 3, qRgb(0, 0, 0));
  tile.position.translate(16, 9);
  w.addLayer(tile);
  w.orient(true, Studio::Orientation::Clockwise);
  if (w.d.size != im.size() || w.d.layers.last().bounds(w.d.transform()).size() != QSize(6, 7))
    return 210;
  w.orient(true, Studio::Orientation::Counterclockwise);
  if (w.d.layers.last().position != tile.position)
    return 211;
  w.orient(true, Studio::Orientation::Vertical);
  wait();
  if (c->f.original.pixel(19, 11) != qRgb(0, 0, 0) || w.d.layers.first().image != im)
    return 212;
  w.restoreMarquee({QRect(18, 10, 3, 3), 45});
  c->setFocus();
  w.activateWindow();
  QApplication::processEvents();
  key(c, Qt::Key_I, Qt::ControlModifier);
  wait();
  if (w.d.layers.last().image.pixel(3, 3) != qRgb(255, 255, 255) ||
      w.d.layers.last().image.pixel(0, 0) != qRgb(255, 255, 255) ||
      w.d.layers.first().image != im || c->marquee.isEmpty())
    return 213;
  w.history(false);
  w.restoreMarquee({QRect(19, 11, 1, 1), 0});
  wait();
  const auto blurDepth = w.undo.size();
  auto testBlur = [&](bool accept) {
    QTimer poll;
    QElapsedTimer elapsed;
    elapsed.start();
    bool previewed = false;
    QObject::connect(&poll, &QTimer::timeout, &w, [&] {
      auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog)
        return;
      if (elapsed.elapsed() > 3000) {
        dialog->reject();
        return;
      }
      if (previewed || c->f.original.pixel(19, 11) == qRgb(0, 0, 0))
        return;
      previewed = true;
      auto slider = dialog->findChild<QSlider *>();
      slider->setValue(2);
      auto buttons = dialog->findChild<QDialogButtonBox *>();
      buttons->button(accept ? QDialogButtonBox::Ok : QDialogButtonBox::Cancel)->click();
    });
    poll.start(10);
    w.applyFilter(Filter::GaussianBlur);
    poll.stop();
    wait();
    return previewed;
  };
  if (!testBlur(false) || w.d.layers.last().image != tile.image ||
      w.undo.size() != blurDepth || c->f.original.pixel(19, 11) != qRgb(0, 0, 0))
    return 219;
  // Radius 2 uses sigma 1. The center of a black impulse on white becomes 214.
  if (!testBlur(true) || qRed(w.d.layers.last().image.pixel(3, 3)) != 214 ||
      w.d.layers.last().image.pixel(4, 3) != qRgb(255, 255, 255) ||
      w.d.layers.first().image != im || w.undo.size() != blurDepth + 1)
    return 220;
  w.history(false);
  wait();
  if (w.d.layers.last().image != tile.image)
    return 221;
  w.applyFilter(Filter::Blur);
  wait();
  if (qRed(w.d.layers.last().image.pixel(3, 3)) != 191 ||
      qRed(w.d.layers.last().image.pixel(4, 3)) != 255)
    return 214;
  w.applyFilter(Filter::Sharpen);
  if (qRed(w.d.layers.last().image.pixel(3, 3)) >= 191)
    return 215;
  c->clearMarquee();
  w.applyFilter(Filter::Invert);
  wait();
  if (w.d.layers.last().image.pixel(0, 0) != qRgb(0, 0, 0) ||
      w.d.layers.first().image != im)
    return 216;
  {
    QFile legacy(base + "-legacy.dstudio");
    if (!legacy.open(QIODevice::WriteOnly) || !Preview::write(legacy, im))
      return 224;
    QDataStream out(&legacy);
    out.setVersion(QDataStream::Qt_6_0);
    QImage edits(im.size(), QImage::Format_ARGB32_Premultiplied);
    edits.fill(Qt::transparent);
    edits.setPixel(0, 0, qRgb(255, 255, 255));
    out << im << im.rect() << im.size() << 0 << false << false << defaults()
        << edits << edits << false << true << QString() << QImage() << QImage();
    legacy.close();
    w.load(legacy.fileName());
    wait();
    if (w.d.layers.size() != 3 || w.d.layers[1].visible || !w.d.layers.last().visible ||
        w.d.layers.last().paint != edits || c->f.adjusted.constScanLine(0)[0] != 255)
      return 225;
  }
  for (int width : {600, 1024, 1280}) {
    w.resize(width, 700);
    for (auto action : w.toolActions) {
      action->trigger();
      QApplication::processEvents();
      if (w.top->height() != toolbarHeight || w.views->button(0)->height() != Studio::controlHeight)
        return 203;
      if (c->painting() && (w.toolScroll->horizontalScrollBar()->maximum() > 0) !=
                               w.nextOptions->isVisible())
        return 204;
    }
  }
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
