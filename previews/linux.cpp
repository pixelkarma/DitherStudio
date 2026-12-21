#include "preview.h"
#include <QCoreApplication>
int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  auto args = app.arguments();
  if (args.size() != 4)
    return 1;
  QFile file(args[1]);
  if (!file.open(QIODevice::ReadOnly))
    return 1;
  auto image = Preview::read(file);
  if (image.isNull())
    return 1;
  return Preview::thumbnail(image, qBound(1, args[3].toInt(), 512))
                 .save(args[2], "PNG")
             ? 0
             : 1;
}
