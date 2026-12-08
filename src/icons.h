#pragma once

#include "vmconfig.h"

#include <QIcon>
#include <QPixmap>
#include <QString>

// BareVM icon set. Everything is drawn as SVG and rendered through QtSvg.
namespace Icons {

QIcon fromSvg(const QString &svg);          // 16/24/32/48 px
QPixmap render(const QString &svg, int size);

QIcon logo();
QIcon create();
QIcon settings();
QIcon reset();
QIcon start();
QIcon pause();
QIcon stop();
QIcon saveState();
QIcon tools();

QIcon vmState(VmState s);                   // 16 px: machine state in the list

// Category/section icon: an SVG from src/icons/other/settings/ first,
// otherwise a drawn section.
QIcon category(const QString &key);

// OS icon: an SVG from src/icons/<id>.svg first, otherwise a drawn
// family (linux | windows | bsd | other).
QIcon osIcon(const QString &keyOrId, int size = 32);
QIcon section(const QString &key);

// OS list for dialogs: label, family and icon id.
struct OsChoice {
    QString label;
    QString family;
    QString iconId;
};
QList<OsChoice> osChoices();

} // namespace Icons
