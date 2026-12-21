#pragma once
#include "engine.h"
#include <QtWidgets>

class CanvasLegend : public QWidget {
  QPoint grabOffset;
  QLabel *labels[9];
  void keepInside() {
    move(qBound(0, x(), qMax(0, parentWidget()->width() - width())),
         qBound(0, y(), qMax(0, parentWidget()->height() - height())));
  }

public:
  QToolButton *closeButton = new QToolButton;
  explicit CanvasLegend(QWidget *canvas) : QWidget(canvas) {
    hide();
    setCursor(Qt::SizeAllCursor);
    setStyleSheet("QLabel,QToolButton{color:white;background:transparent;} "
                  "QToolButton:hover{background:rgba(255,255,255,45);}");
    auto grid = new QGridLayout(this);
    grid->setContentsMargins(12, 7, 10, 12);
    grid->setVerticalSpacing(5);
    grid->addWidget(new QLabel("<b>Edit legend</b>"), 0, 0, 1, 2);
    closeButton->setText("×");
    closeButton->setAccessibleName("Close legend");
    closeButton->setCursor(Qt::PointingHandCursor);
    closeButton->setFixedSize(24, 24);
    grid->addWidget(closeButton, 0, 2);
    QStringList names = {"Earlier edits · before",
                         "Earlier edits · after",
                         "Brush",
                         {},
                         {}, // Old brush and sample IDs are displayed as Brush.
                         "Clone",
                         "Smooth",
                         "Match Tone","Paint Bucket"};
    for (int i = 0; i < names.size(); i++) {
      if (names[i].isEmpty())
        continue;
      auto label = labels[i] = new QLabel(names[i]);
      QPixmap dot(12, 12);
      dot.fill(editColors[i]);
      auto swatch = new QLabel;
      swatch->setPixmap(dot);
      grid->addWidget(swatch, i + 1, 0);
      grid->addWidget(label, i + 1, 1, 1, 2);
    }
    canvas->installEventFilter(this);
    move(14, 14);
  }
  void refresh(const Frame &f) {
    for (int i = 0; i < 2; i++) {
      labels[i]->setVisible(f.legacy[i]);
      static_cast<QGridLayout *>(layout())
          ->itemAtPosition(i + 1, 0)
          ->widget()
          ->setVisible(f.legacy[i]);
    }
    adjustSize();
    keepInside();
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 204));
    p.drawRoundedRect(rect(), 6, 6);
  }
  bool eventFilter(QObject *obj, QEvent *e) override {
    if (e->type() == QEvent::Resize)
      keepInside();
    return QWidget::eventFilter(obj, e);
  }
  void mousePressEvent(QMouseEvent *e) override {
    grabOffset = e->position().toPoint();
    e->accept();
  }
  void mouseMoveEvent(QMouseEvent *e) override {
    if (e->buttons() & Qt::LeftButton) {
      move(pos() + e->position().toPoint() - grabOffset);
      keepInside();
    }
  }
  void mouseDoubleClickEvent(QMouseEvent *e) override { e->accept(); }
  void wheelEvent(QWheelEvent *e) override { e->accept(); }
};

// Both tabs edit the same spin boxes, including their undo and preset behavior.
class ToneRange : public QWidget {
  QSpinBox *low, *high, *active = nullptr;
  bool clipping;
  int value(QSpinBox *s) const {
    return clipping && s == high ? 255 - s->value() : s->value();
  }
  int location(QSpinBox *s) const {
    return 7 + qRound(value(s) * (width() - 14) / 255.);
  }
  void drag(double x) {
    int v = qBound(0, qRound((x - 7) * 255 / (width() - 14)), 255);
    active->setValue(clipping && active == high ? 255 - v : v);
  }

public:
  ToneRange(QSpinBox *a, QSpinBox *b, bool clip)
      : low(a), high(b), clipping(clip) {
    setFixedHeight(36);
    setCursor(Qt::SizeHorCursor);
    setToolTip(clip ? "Drag inward to turn near-black and near-white pixels "
                      "solid. Double-click to reset."
                    : "Drag to set the darkest and lightest output grays. "
                      "Double-click to reset.");
    for (auto s : {low, high})
      connect(s, &QSpinBox::valueChanged, this, [this] { update(); });
  }
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    QLinearGradient gradient(7, 0, width() - 7, 0);
    gradient.setColorAt(0, Qt::black);
    gradient.setColorAt(1, Qt::white);
    p.fillRect(7, 3, width() - 14, 19, gradient);
    if (clipping) {
      p.fillRect(7, 3, location(low) - 7, 19, Qt::black);
      p.fillRect(location(high), 3, width() - 7 - location(high), 19,
                 Qt::white);
    }
    p.setRenderHint(QPainter::Antialiasing);
    for (auto s : {low, high}) {
      int x = location(s);
      p.setPen(QPen(palette().highlight(), 2));
      p.drawLine(x, 3, x, 22);
      p.setBrush(s == low ? Qt::black : Qt::white);
      p.drawPolygon(QPolygon{
          {x, 21}, {x - 5, 27}, {x - 5, 33}, {x + 5, 33}, {x + 5, 27}});
    }
  }
  void mousePressEvent(QMouseEvent *e) override {
    double x = e->position().x();
    active = qAbs(x - location(low)) <= qAbs(x - location(high)) ? low : high;
    drag(x);
  }
  void mouseMoveEvent(QMouseEvent *e) override {
    if (active)
      drag(e->position().x());
  }
  void mouseReleaseEvent(QMouseEvent *) override { active = nullptr; }
  void mouseDoubleClickEvent(QMouseEvent *) override {
    low->setValue(0);
    high->setValue(clipping ? 0 : 255);
  }
};

// Reflow on both grow and shrink, including scrollbar visibility changes.
class PatternGrid : public QListWidget {
public:
  std::function<void(QListWidgetItem *)> favorite;
  PatternGrid() {
    setViewMode(QListView::IconMode);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setMovement(QListView::Static);
    setResizeMode(QListView::Adjust);
    setWrapping(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setMouseTracking(true);
    // Recompute tile widths after resizing, including on Qt 6.10.
    setUniformItemSizes(false);
    setIconSize({150, 110});
  }

protected:
  void resizeEvent(QResizeEvent *e) override {
    QListWidget::resizeEvent(e);
    int width = viewport()->width();
    int columns = qMax(1, width / 174);
    QSize cell(qMax(1, (width - 2) / columns), 148);
    if (cell != gridSize())
      setGridSize(cell);
    doItemsLayout();
  }
  void mousePressEvent(QMouseEvent *e) override {
    auto item = itemAt(e->pos());
    if (item && e->button() == Qt::LeftButton &&
        e->pos().x() < visualItemRect(item).left() + 30 &&
        e->pos().y() >= visualItemRect(item).bottom() - 29) {
      favorite(item);
      e->accept();
      return;
    }
    QListWidget::mousePressEvent(e);
  }
  void keyPressEvent(QKeyEvent *e) override {
    if (e->key() == Qt::Key_Space && currentItem()) {
      favorite(currentItem());
      return;
    }
    QListWidget::keyPressEvent(e);
  }
  void paintEvent(QPaintEvent *e) override {
    QListWidget::paintEvent(e);
    if (currentRow() < 0) {
      QPainter p(viewport());
      p.setPen(palette().text().color());
      p.drawText(viewport()->rect(), Qt::AlignCenter | Qt::TextWordWrap,
                 "No favorites yet. Turn off Show favorites and click a star.");
    }
  }
};
class PatternTile : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;
  QSize sizeHint(const QStyleOptionViewItem &o,
                 const QModelIndex &) const override {
    return static_cast<const QListView *>(o.widget)->gridSize();
  }
  void paint(QPainter *p, const QStyleOptionViewItem &o,
             const QModelIndex &i) const override {
    p->save();
    auto r = o.rect.adjusted(3, 3, -3, -3);
    bool selected = o.state & QStyle::State_Selected;
    p->fillRect(r, selected ? o.palette.highlight() : o.palette.button());
    auto image = i.data(Qt::UserRole + 2).value<QImage>();
    auto preview = r.adjusted(4, 4, -4, -28);
    QSize visible = image.size().boundedTo(preview.size());
    QRect target(QPoint(), visible), source(QPoint(), visible);
    target.moveCenter(preview.center());
    source.moveCenter(image.rect().center());
    p->drawImage(target, image, source);
    p->setPen((selected ? o.palette.highlightedText() : o.palette.buttonText())
                  .color());
    auto caption = QRect(r.left(), r.bottom() - 26, r.width(), 26);
    p->drawText(caption.adjusted(27, 0, -3, 0),
                Qt::AlignVCenter | Qt::AlignLeft,
                o.fontMetrics.elidedText(i.data().toString(), Qt::ElideRight,
                                         r.width() - 31));
    auto font = o.font;
    font.setPixelSize(18);
    p->setFont(font);
    caption.setWidth(26);
    p->drawText(caption, Qt::AlignCenter,
                i.data(Qt::UserRole + 1).toBool() ? "★" : "☆");
    p->restore();
  }
};
