#include "about.h"

#include <QCoreApplication>
#include <QIcon>
#include <QMessageBox>

void aboutBareVM(QWidget *parent)
{
    const QString version = QCoreApplication::applicationVersion();

    QMessageBox mb(parent);
    mb.setWindowTitle(QObject::tr("About Pronin VM BareVM"));
    mb.setIconPixmap(QIcon(QStringLiteral(":/logo.svg")).pixmap(72, 72));
    mb.setTextFormat(Qt::RichText);
    mb.setText(QStringLiteral(
                   "<h2 style='margin-top:0'>Pronin VM BareVM %1</h2>"
                   "<p style='margin:2px 0 0 0'>Virtual machine manager "
                   "built on QEMU.</p>"
                   "<hr>"
                   "<p style='color:#57606a'>"
                   "Version %1 Qt %2 Free & free with BSD-2-Clause</p>")
                   .arg(version, QLatin1String(QT_VERSION_STR)));
    mb.setStandardButtons(QMessageBox::Ok);
    mb.exec();
}
