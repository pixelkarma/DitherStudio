#pragma once
#include "engine.h"
#include <QtWidgets>

class NewDocumentDialog : public QDialog {
  QSettings &settings;
  QListWidget *presets = new QListWidget;
  QSpinBox *w = new QSpinBox, *h = new QSpinBox;
  QPushButton *add = new QPushButton("＋ Add Size");
  QPushButton *remove = new QPushButton("−");
  QPushButton *create = new QPushButton("Create");
  QLabel *warning = new QLabel("Maximum size is 64 megapixels.");
  int builtins = 0;

  static bool valid(QSize size) {
    return !size.isEmpty() && size.width() <= 32000 && size.height() <= 32000 &&
           qint64(size.width()) * size.height() <= 64000000;
  }
  void append(QSize size) {
    auto item = new QListWidgetItem(
        QString("%1 × %2").arg(size.width()).arg(size.height()), presets);
    item->setData(Qt::UserRole, size);
  }
  void saveSizes() {
    QVariantList sizes;
    for (int i = builtins; i < presets->count(); ++i)
      sizes << presets->item(i)->data(Qt::UserRole);
    settings.setValue("canvasSizes", sizes);
  }
  void sync() {
    auto size = dimensions();
    int match = -1;
    for (int i = 0; i < presets->count(); ++i)
      if (presets->item(i)->data(Qt::UserRole).toSize() == size) {
        match = i;
        break;
      }
    QSignalBlocker block(presets);
    presets->setCurrentRow(match);
    add->setEnabled(valid(size) && match < 0);
    remove->setEnabled(match >= builtins);
    create->setEnabled(valid(size));
    warning->setVisible(!valid(size));
  }
  void setDimensions(QSize size) {
    QSignalBlocker block(w);
    QSignalBlocker blockHeight(h);
    w->setValue(size.width());
    h->setValue(size.height());
    sync();
  }

public:
  QSize dimensions() const { return {w->value(), h->value()}; }
  NewDocumentDialog(QWidget *parent, QSettings &store)
      : QDialog(parent), settings(store) {
    setWindowTitle("New Document");
    auto layout = new QHBoxLayout(this);
    layout->setSpacing(20);
    auto left = new QVBoxLayout;
    layout->addLayout(left);
    left->addWidget(new QLabel("Presets"));
    presets->setFixedWidth(164);
    presets->setStyleSheet("QListWidget::item {padding: 5px 8px;}");
    left->addWidget(presets);
    for (QSize size : {QSize(256, 256), QSize(512, 512), QSize(1024, 1024),
                       QSize(2048, 2048), QSize(1280, 720), QSize(1920, 1080),
                       QSize(1080, 1920), QSize(3840, 2160)})
      append(size);
    builtins = presets->count();
    for (const auto &entry : settings.value("canvasSizes").toList())
      if (valid(entry.toSize()))
        append(entry.toSize());
    auto edit = new QHBoxLayout;
    left->addLayout(edit);
    remove->setToolTip("Remove saved size");
    remove->setAccessibleName("Remove saved size");
    remove->setFixedWidth(32);
    edit->addWidget(add);
    edit->addWidget(remove);
    auto right = new QVBoxLayout;
    layout->addLayout(right);
    auto form = new QFormLayout;
    right->addLayout(form);
    form->addRow("&Width", w);
    form->addRow("&Height", h);
    for (auto field : {w, h}) {
      field->setRange(1, 32000);
      field->setSuffix(" px");
      field->setMinimumWidth(145);
      connect(field, &QSpinBox::valueChanged, this, [this] { sync(); });
    }
    right->addWidget(warning);
    auto image = QApplication::clipboard()->image();
    if (!image.isNull()) {
      image.setDevicePixelRatio(1);
      auto use = new QPushButton("Use Clipboard Dimensions");
      use->setIcon(QPixmap::fromImage(image.scaled(
          60, 48, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
      use->setIconSize({60, 48});
      use->setEnabled(valid(image.size()));
      use->setToolTip(QString("%1 × %2 px").arg(image.width()).arg(image.height()));
      connect(use, &QPushButton::clicked, this,
              [this, size = image.size()] { setDimensions(size); });
      right->addWidget(use);
    }
    right->addStretch();
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    buttons->addButton(create, QDialogButtonBox::AcceptRole);
    right->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(presets, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem *item) {
              if (item)
                setDimensions(item->data(Qt::UserRole).toSize());
            });
    connect(add, &QPushButton::clicked, this, [this] {
      append(dimensions());
      saveSizes();
      sync();
      presets->scrollToBottom();
    });
    connect(remove, &QPushButton::clicked, this, [this] {
      QSignalBlocker block(presets);
      delete presets->takeItem(presets->currentRow());
      saveSizes();
      sync();
    });
    for (auto button : findChildren<QPushButton *>())
      button->setAutoDefault(false);
    create->setDefault(true);
    setDimensions({1024, 1024});
    w->setFocus();
    w->selectAll();
  }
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
