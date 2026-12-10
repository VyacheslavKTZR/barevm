#include "icons.h"

#include <QFile>
#include <QHash>
#include <QPainter>
#include <QSvgRenderer>

#include <functional>

namespace {

QPixmap renderSvg(const QString &svg, int size)
{
    QSvgRenderer renderer(svg.toUtf8());
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    renderer.render(&p, QRectF(0, 0, size, size));
    return pm;
}

// Icon cache: an SVG is rendered once and then served from the cache.
// Without it every repaint of the list/panel would re-read and re-render the SVG.
QIcon cachedIcon(const QString &key, const std::function<QIcon()> &make)
{
    static QHash<QString, QIcon> cache;
    auto it = cache.constFind(key);
    if (it != cache.constEnd())
        return it.value();
    const QIcon ic = make();
    cache.insert(key, ic);
    return ic;
}

QIcon fromResource(const QString &path)
{
    return cachedIcon(QStringLiteral("res:") + path, [path]() -> QIcon {
        if (!QFile::exists(path))
            return {};
        QByteArray data;
        QFile f(path);
        if (f.open(QIODevice::ReadOnly))
            data = f.readAll();
        QIcon ic;
        for (int s : {16, 24, 32, 48})
            ic.addPixmap(renderSvg(QString::fromUtf8(data), s));
        return ic;
    });
}

const char kCreate[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">
<g fill="#2f7fd4">
<circle cx="12" cy="12" r="5.5"/>
<rect x="10.9" y="0.6" width="2.2" height="5.4" rx="1.1"/>
<rect x="10.9" y="0.6" width="2.2" height="5.4" rx="1.1" transform="rotate(45 12 12)"/>
<rect x="10.9" y="0.6" width="2.2" height="5.4" rx="1.1" transform="rotate(90 12 12)"/>
<rect x="10.9" y="0.6" width="2.2" height="5.4" rx="1.1" transform="rotate(135 12 12)"/>
<rect x="10.9" y="0.6" width="2.2" height="5.4" rx="1.1" transform="rotate(180 12 12)"/>
<rect x="10.9" y="0.6" width="2.2" height="5.4" rx="1.1" transform="rotate(225 12 12)"/>
<rect x="10.9" y="0.6" width="2.2" height="5.4" rx="1.1" transform="rotate(270 12 12)"/>
<rect x="10.9" y="0.6" width="2.2" height="5.4" rx="1.1" transform="rotate(315 12 12)"/>
</g></svg>)svg";

const char kSettings[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">
<g fill="#e8930c">
<rect x="10.8" y="0.8" width="2.4" height="5.6" rx="1.2"/>
<rect x="10.8" y="0.8" width="2.4" height="5.6" rx="1.2" transform="rotate(45 12 12)"/>
<rect x="10.8" y="0.8" width="2.4" height="5.6" rx="1.2" transform="rotate(90 12 12)"/>
<rect x="10.8" y="0.8" width="2.4" height="5.6" rx="1.2" transform="rotate(135 12 12)"/>
<rect x="10.8" y="0.8" width="2.4" height="5.6" rx="1.2" transform="rotate(180 12 12)"/>
<rect x="10.8" y="0.8" width="2.4" height="5.6" rx="1.2" transform="rotate(225 12 12)"/>
<rect x="10.8" y="0.8" width="2.4" height="5.6" rx="1.2" transform="rotate(270 12 12)"/>
<rect x="10.8" y="0.8" width="2.4" height="5.6" rx="1.2" transform="rotate(315 12 12)"/>
<path fill-rule="evenodd" d="M12 4.6a7.4 7.4 0 1 0 0 14.8 7.4 7.4 0 0 0 0-14.8zm0 3.2a4.2 4.2 0 1 1 0 8.4 4.2 4.2 0 0 1 0-8.4z"/>
</g></svg>)svg";

const char kReset[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">
<g fill="#7d8590">
<rect x="10.5" y="2.5" width="3" height="10" rx="1"/>
<path d="M5.5 12.5h13L12 21.5z"/>
</g></svg>)svg";

const char kStart[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">
<path fill="#3fb950" stroke="#1a7f37" stroke-width="1.4" stroke-linejoin="round"
      d="M6.5 3.8l12.4 8.2-12.4 8.2z"/>
</svg>)svg";

const char kPause[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">
<g fill="#586069">
<rect x="6" y="4.5" width="4" height="15" rx="1.4"/>
<rect x="14" y="4.5" width="4" height="15" rx="1.4"/>
</g></svg>)svg";

const char kStop[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">
<g fill="none" stroke="#d1242f" stroke-width="2.6" stroke-linecap="round">
<path d="M12 2.5v8"/>
<path d="M6.6 5.6a7.5 7.5 0 1 0 10.8 0"/>
</g></svg>)svg";

const char kSaveState[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">
<path fill="#2f7fd4" d="M3.5 3.5h14L20.5 6.5v14h-17z"/>
<rect x="7" y="3.5" width="10" height="6" fill="#ffffff"/>
<rect x="12.5" y="4.5" width="3" height="4" fill="#2f7fd4"/>
<rect x="6" y="13" width="12" height="7" fill="#dbeafe"/>
<rect x="7.5" y="14.5" width="9" height="1.6" fill="#2f7fd4"/>
</svg>)svg";

const char kTools[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">
<g fill="#8b949e" transform="rotate(-38 12 12)">
<rect x="10.8" y="8.5" width="2.6" height="12.5" rx="1.3"/>
<path d="M8.4 3.4a3.8 3.8 0 0 1 5.9 4.7l-3 2.4-3.2-2.9A3.8 3.8 0 0 1 8.4 3.4z"/>
</g>
<g fill="#4a90d9" transform="rotate(38 12 12)">
<rect x="11" y="11" width="2.3" height="9.5" rx="1.1"/>
<rect x="9.6" y="4.2" width="5" height="7" rx="1.8"/>
</g></svg>)svg";

const char kStateOff[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">
<g fill="none" stroke="#7d8590" stroke-width="1.9" stroke-linecap="round">
<path d="M8 1.8v5.4"/>
<path d="M4.5 4.4a5.2 5.2 0 1 0 7 0"/>
</g></svg>)svg";

const char kStateRunning[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">
<circle cx="8" cy="8" r="6.6" fill="#2ea043"/>
<path fill="#ffffff" d="M6.4 4.9l4.8 3.1-4.8 3.1z"/>
</svg>)svg";

const char kStatePaused[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">
<circle cx="8" cy="8" r="6.6" fill="#e8930c"/>
<g fill="#ffffff">
<rect x="5.4" y="4.8" width="2.1" height="6.4" rx="0.7"/>
<rect x="8.5" y="4.8" width="2.1" height="6.4" rx="0.7"/>
</g></svg>)svg";

const char kStateSaved[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">
<circle cx="8" cy="8" r="6.6" fill="#2f7fd4"/>
<rect x="4.6" y="4.4" width="6.8" height="7.2" rx="0.8" fill="#ffffff"/>
<rect x="7.4" y="4.4" width="2.4" height="3" fill="#2f7fd4"/>
<rect x="5.8" y="8.6" width="4.4" height="1.4" fill="#2f7fd4"/>
</svg>)svg";

const char kStateStopping[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">
<circle cx="8" cy="8" r="6.6" fill="#6e7781"/>
<rect x="5.4" y="5.4" width="5.2" height="5.2" rx="1" fill="#ffffff"/>
</svg>)svg";

const char kStateError[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">
<circle cx="8" cy="8" r="6.6" fill="#d1242f"/>
<rect x="7.1" y="3.8" width="1.8" height="5.4" rx="0.9" fill="#ffffff"/>
<circle cx="8" cy="11.4" r="1.1" fill="#ffffff"/>
</svg>)svg";

const char kOsLinux[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32">
<rect x="2" y="4" width="28" height="24" rx="4.5" fill="#2ea043"/>
<rect x="5" y="7.5" width="22" height="17" rx="2" fill="#0d2b15"/>
<polyline points="9,12.5 14,16.5 9,20.5" fill="none" stroke="#7ee787" stroke-width="2.4"
          stroke-linecap="round" stroke-linejoin="round"/>
<line x1="16" y1="21" x2="22.5" y2="21" stroke="#7ee787" stroke-width="2.4" stroke-linecap="round"/>
</svg>)svg";

const char kOsWindows[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32">
<rect x="2" y="4" width="28" height="24" rx="4.5" fill="#0078d7"/>
<g fill="#ffffff">
<rect x="7" y="9" width="8" height="7" rx="0.8"/>
<rect x="17" y="9" width="8" height="7" rx="0.8"/>
<rect x="7" y="18" width="8" height="6" rx="0.8"/>
<rect x="17" y="18" width="8" height="6" rx="0.8"/>
</g></svg>)svg";

const char kOsOther[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32">
<rect x="2" y="4" width="28" height="24" rx="4.5" fill="#6e7781"/>
<g fill="none" stroke="#ffffff" stroke-width="1.9" stroke-linecap="round">
<rect x="10" y="10" width="12" height="12" rx="1.5"/>
<path d="M14 6v4M18 6v4M14 22v4M18 22v4M6 14h4M6 18h4M22 14h4M22 18h4"/>
</g></svg>)svg";

const char kSecGeneral[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">
<circle cx="8" cy="8" r="6.7" fill="#2f7fd4"/>
<rect x="7.1" y="4.2" width="1.8" height="5.4" rx="0.9" fill="#ffffff"/>
<circle cx="8" cy="11.4" r="1.1" fill="#ffffff"/>
</svg>)svg";

const char kSecSystem[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">
<rect x="4.8" y="4.8" width="6.4" height="6.4" rx="1.2" fill="#586069"/>
<g stroke="#586069" stroke-width="1.3" stroke-linecap="round">
<path d="M7 2.2v2.6M9 2.2v2.6M7 11.2v2.6M9 11.2v2.6M2.2 7h2.6M2.2 9h2.6M11.2 7h2.6M11.2 9h2.6"/>
</g></svg>)svg";

const char kSecDisplay[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">
<rect x="1.5" y="2.5" width="13" height="9" rx="1.6" fill="#dbeafe" stroke="#2f7fd4" stroke-width="1.5"/>
<path d="M5.5 13.6h5" stroke="#2f7fd4" stroke-width="1.6" stroke-linecap="round"/>
</svg>)svg";

const char kSecStorage[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">
<rect x="1.5" y="4" width="13" height="8" rx="1.6" fill="#f6f8fa" stroke="#6e7781" stroke-width="1.5"/>
<circle cx="8" cy="8" r="2.5" fill="#6e7781"/>
</svg>)svg";

const char kSecAudio[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">
<path d="M2 6h2.6L7.6 3v10L4.6 10H2z" fill="#2f7fd4"/>
<g fill="none" stroke="#2f7fd4" stroke-width="1.4" stroke-linecap="round">
<path d="M10 5.6a3.9 3.9 0 0 1 0 4.8"/>
<path d="M11.9 3.8a6.6 6.6 0 0 1 0 8.4"/>
</g></svg>)svg";

const char kSecNetwork[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">
<circle cx="8" cy="8" r="6.4" fill="none" stroke="#2ea043" stroke-width="1.5"/>
<path d="M1.6 8h12.8M8 1.6c3.4 3.5 3.4 9.3 0 12.8M8 1.6c-3.4 3.5-3.4 9.3 0 12.8"
      fill="none" stroke="#2ea043" stroke-width="1.3"/>
</svg>)svg";

const char kSecUsb[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">
<g fill="none" stroke="#6e7781" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round">
<path d="M8 13.6V2.6"/>
<path d="M8 2.6L5.8 5.4M8 2.6l2.2 2.8"/>
<path d="M4.6 7.4v2.7a2.5 2.5 0 0 0 2.5 2.5"/>
<path d="M11.4 7.4v1.5"/>
</g>
<circle cx="8" cy="14.4" r="1.1" fill="#6e7781"/>
</svg>)svg";

const char kSecFolders[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">
<path d="M1.5 4.6A1.6 1.6 0 0 1 3.1 3h2.7L7.4 5h5.5a1.6 1.6 0 0 1 1.6 1.6v5.3A1.6 1.6 0 0 1 12.9 13.5H3.1a1.6 1.6 0 0 1-1.6-1.6z"
      fill="#d4a72c"/>
</svg>)svg";

const char kSecDescription[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">
<rect x="2.6" y="1.6" width="10.8" height="12.8" rx="1.6" fill="#ffffff" stroke="#586069" stroke-width="1.4"/>
<g stroke="#586069" stroke-width="1.4" stroke-linecap="round">
<path d="M5.2 5.2h5.6M5.2 8h5.6M5.2 10.8h3.6"/>
</g></svg>)svg";

} // namespace

namespace Icons {

QIcon fromSvg(const QString &svg)
{
    return cachedIcon(QStringLiteral("svg:") + svg, [&]() -> QIcon {
        QIcon ic;
        for (int s : {16, 24, 32, 48})
            ic.addPixmap(renderSvg(svg, s));
        return ic;
    });
}

QPixmap render(const QString &svg, int size)
{
    return renderSvg(svg, size);
}

QIcon logo()
{
    return QIcon(QStringLiteral(":/logo.svg"));
}

QIcon create()
{
    const QIcon ic =
        fromResource(QStringLiteral(":/icons/other/fucs/Create VM.svg"));
    return ic.isNull() ? fromSvg(QString::fromUtf8(kCreate)) : ic;
}

QIcon settings()
{
    const QIcon ic =
        fromResource(QStringLiteral(":/icons/other/fucs/Settings.svg"));
    return ic.isNull() ? fromSvg(QString::fromUtf8(kSettings)) : ic;
}

QIcon reset()
{
    const QIcon ic = fromResource(QStringLiteral(":/icons/other/fucs/Reset.svg"));
    return ic.isNull() ? fromSvg(QString::fromUtf8(kReset)) : ic;
}

QIcon start()
{
    const QIcon ic = fromResource(QStringLiteral(":/icons/other/fucs/Start.svg"));
    return ic.isNull() ? fromSvg(QString::fromUtf8(kStart)) : ic;
}
QIcon pause()    { return fromSvg(QString::fromUtf8(kPause)); }
QIcon stop()     { return fromSvg(QString::fromUtf8(kStop)); }
QIcon saveState(){ return fromSvg(QString::fromUtf8(kSaveState)); }
QIcon tools()
{
    const QIcon ic = fromResource(QStringLiteral(":/icons/other/fucs/Tools.svg"));
    return ic.isNull() ? fromSvg(QString::fromUtf8(kTools)) : ic;
}

QIcon category(const QString &key)
{
    return cachedIcon(QStringLiteral("cat:") + key, [&]() -> QIcon {
        static const struct {
            const char *key;
            const char *file;
        } map[] = {
            {"system", "BIOS ICON"},         {"display", "DISPLAY ICON"},
            {"storage", "STORAGE ICON"},     {"audio", "SOUND ICON"},
            {"network", "NETWORK ICON"},     {"usb", "USB ICON"},
            {"folders", "FOLDER ICON"},      {"extra", "ADDITIONALLY ICON"},
            {"proc", "PROC ICON"},
        };
        for (const auto &m : map) {
            if (key == QLatin1String(m.key)) {
                const QIcon ic =
                    fromResource(QStringLiteral(":/icons/other/settings/")
                                 + QString::fromLatin1(m.file) + QStringLiteral(".svg"));
                if (!ic.isNull())
                    return ic;
                break;
            }
        }
        return section(key);   // general, description and the fallback
    });
}

QIcon vmState(VmState s)
{
    const char *svg = kStateOff;
    switch (s) {
    case VmState::Off:      svg = kStateOff; break;
    case VmState::Starting: svg = kStateRunning; break;
    case VmState::Running:  svg = kStateRunning; break;
    case VmState::Paused:   svg = kStatePaused; break;
    case VmState::Saved:    svg = kStateSaved; break;
    case VmState::Stopping: svg = kStateStopping; break;
    case VmState::Error:    svg = kStateError; break;
    }
    return fromSvg(QString::fromUtf8(svg));
}

QIcon osIcon(const QString &keyOrId, int size)
{
    // The icon is cached by id only, so it must be size-independent: every
    // fallback renders the standard sizes rather than the one requested here.
    Q_UNUSED(size);
    return cachedIcon(QStringLiteral("os:") + keyOrId, [&]() -> QIcon {
        // 1. Icon from the user's set: src/icons/<id>.svg
        const QString res =
            QStringLiteral(":/icons/") + keyOrId + QStringLiteral(".svg");
        if (QFile::exists(res)) {
            return fromResource(res);
        }

        // 2. Unknown / "other" OS — question mark from resources.
        if (keyOrId != QLatin1String("linux") && keyOrId != QLatin1String("windows")) {
            const QIcon other = fromResource(QStringLiteral(":/icons/Unknown.svg"));
            if (!other.isNull())
                return other;
        }

        // 3. Drawn family (fallback for old configs, or if the resource is gone)
        const char *svg = kOsOther;
        if (keyOrId == QLatin1String("linux"))
            svg = kOsLinux;
        else if (keyOrId == QLatin1String("windows"))
            svg = kOsWindows;
        QIcon ic;
        for (int s : {16, 24, 32, 48})
            ic.addPixmap(renderSvg(QString::fromUtf8(svg), s));
        return ic;
    });
}

QList<OsChoice> osChoices()
{
    return {
        {QObject::tr("Linux (64-bit)"), QStringLiteral("linux"), QStringLiteral("Linux")},
        {QObject::tr("Ubuntu"), QStringLiteral("linux"), QStringLiteral("Ubuntu")},
        {QObject::tr("Debian"), QStringLiteral("linux"), QStringLiteral("Debian")},
        {QObject::tr("Fedora"), QStringLiteral("linux"), QStringLiteral("Fedora")},
        {QObject::tr("Red Hat Enterprise Linux"), QStringLiteral("linux"),
         QStringLiteral("Red Hat")},
        {QObject::tr("Arch Linux"), QStringLiteral("linux"), QStringLiteral("Arch")},
        {QObject::tr("Gentoo"), QStringLiteral("linux"), QStringLiteral("Gentoo")},
        {QObject::tr("FreeBSD"), QStringLiteral("bsd"), QStringLiteral("FreeBSD")},
        {QObject::tr("OpenBSD"), QStringLiteral("bsd"), QStringLiteral("OpenBSD")},
        {QObject::tr("NetBSD"), QStringLiteral("bsd"), QStringLiteral("NetBSD")},
        {QObject::tr("macOS (XNU)"), QStringLiteral("other"),
         QStringLiteral("XNU/Darwin")},
        {QObject::tr("Windows 3.x"), QStringLiteral("windows"),
         QStringLiteral("Windows 3.x")},
        {QObject::tr("Windows 95"), QStringLiteral("windows"),
         QStringLiteral("Windows 95")},
        {QObject::tr("Windows 98"), QStringLiteral("windows"),
         QStringLiteral("Windows 98")},
        {QObject::tr("Windows ME"), QStringLiteral("windows"),
         QStringLiteral("Windows Me")},
        {QObject::tr("Windows 2000"), QStringLiteral("windows"),
         QStringLiteral("Windows 2000")},
        {QObject::tr("Windows XP (32-bit)"), QStringLiteral("windows"),
         QStringLiteral("Windows XP")},
        {QObject::tr("Windows XP (64-bit)"), QStringLiteral("windows"),
         QStringLiteral("Windows XP")},
        {QObject::tr("Windows Vista"), QStringLiteral("windows"),
         QStringLiteral("Windows Vista")},
        {QObject::tr("Windows 7"), QStringLiteral("windows"),
         QStringLiteral("Windows 7")},
        {QObject::tr("Windows 8"), QStringLiteral("windows"),
         QStringLiteral("Windows 8")},
        {QObject::tr("Windows 8.1"), QStringLiteral("windows"),
         QStringLiteral("Windows 8.1")},
        {QObject::tr("Windows 10 (64-bit)"), QStringLiteral("windows"),
         QStringLiteral("Windows 10")},
        {QObject::tr("Windows 11 (64-bit)"), QStringLiteral("windows"),
         QStringLiteral("Windows 11")},
        {QObject::tr("TempleOS"), QStringLiteral("other"),
         QStringLiteral("TempleOS · 64")},
        {QObject::tr("MS-DOS"), QStringLiteral("other"), QStringLiteral("DOS")},
        {QObject::tr("FreeDOS"), QStringLiteral("other"), QStringLiteral("DOS")},
        {QObject::tr("Other"), QStringLiteral("other"), QString()},
    };
}

QIcon section(const QString &key)
{
    const char *svg = kSecGeneral;
    if (key == QLatin1String("general")) svg = kSecGeneral;
    else if (key == QLatin1String("system")) svg = kSecSystem;
    else if (key == QLatin1String("display")) svg = kSecDisplay;
    else if (key == QLatin1String("storage")) svg = kSecStorage;
    else if (key == QLatin1String("audio")) svg = kSecAudio;
    else if (key == QLatin1String("network")) svg = kSecNetwork;
    else if (key == QLatin1String("usb")) svg = kSecUsb;
    else if (key == QLatin1String("folders")) svg = kSecFolders;
    else if (key == QLatin1String("description")) svg = kSecDescription;
    return fromSvg(QString::fromUtf8(svg));
}

} // namespace Icons
