#pragma once
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
inline QIcon toolIcon(int i, QColor paint = Qt::white) {
  QPixmap pix(48, 48);
  pix.fill(Qt::transparent);
  pix.setDevicePixelRatio(2);
  QPainter q(&pix);
  q.setRenderHint(QPainter::Antialiasing);
  QColor fg("#dedede");
  q.setPen(QPen(fg, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  switch (i) {
  case 0:
    q.translate(12, 12);
    for (int j = 0; j < 4; j++) {
      q.drawLine(0, 0, 0, -9);
      q.drawLine(0, -9, 3, -6);
      q.drawLine(0, -9, -3, -6);
      q.rotate(90);
    }
    break;
  case 1:
    q.drawPolyline(QPolygon{{5, 2}, {5, 19}, {22, 19}});
    q.drawPolyline(QPolygon{{2, 5}, {19, 5}, {19, 22}});
    break;
  case 2: {
    q.drawPolygon(QPolygonF{{8, 13}, {11, 16}, {21, 4}, {20, 3}});
    QPainterPath tip;
    tip.moveTo(2, 21);
    tip.cubicTo(6, 19, 3, 14, 8, 14);
    tip.lineTo(10, 16);
    tip.cubicTo(10, 20, 7, 21, 2, 21);
    q.fillPath(tip, fg);
    q.drawPath(tip);
    break;
  }
  case 9: {
    q.setBrush(paint);
    q.drawPolygon(QPolygon{{2, 12}, {11, 3}, {20, 12}, {11, 21}});
    q.setPen(QPen(qGray(paint.rgb()) > 128 ? QColor("#333333") : fg, 1.6));
    q.drawLine(4, 12, 18, 12);
    q.setPen(QPen(fg, 1.6));
    q.drawLine(5, 2, 11, 8);
    q.drawEllipse(18, 16, 4, 5);
    break;
  }
  case 5:
    q.drawRoundedRect(3, 14, 18, 5, 1, 1);
    q.drawLine(5, 22, 19, 22);
    q.drawPolyline(QPolygon{{9, 14},
                            {10, 10},
                            {8, 6},
                            {9, 3},
                            {15, 3},
                            {16, 6},
                            {14, 10},
                            {15, 14}});
    break;
  case 6: {
    QPainterPath p;
    p.moveTo(12, 2);
    p.cubicTo(-12, 29, 36, 29, 12, 2);
    q.drawPath(p);
    q.drawLine(8, 14, 10, 17);
    break;
  }
  case 8:
    for (int j = 0; j < 3; ++j) {
      q.setBrush(QColor(100 + 70 * j, 100 + 70 * j, 100 + 70 * j));
      q.drawRect(3 + j * 6, 3, 6, 7);
    }
    q.setBrush(fg);
    q.drawRect(3, 15, 18, 5);
    break;
  case 7:
    q.drawPolygon(QPolygon{{3, 14}, {14, 3}, {21, 10}, {10, 21}, {9, 21}});
    q.drawLine(8, 9, 15, 16);
    q.drawLine(9, 21, 21, 21);
    break;
  }
  return QIcon(pix);
}
