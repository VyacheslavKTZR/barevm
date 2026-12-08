#include "detailspane.h"

#include "icons.h"
#include "qemurunner.h"

#include <QFileInfo>
#include <QFrame>
#include <QHash>
#include <QHeaderView>
#include <QLocale>

namespace {

QString formatSize(qint64 bytes)
{
    const QLocale loc;
    if (bytes >= 1024LL * 1024 * 1024)
        return loc.toString(bytes / 1024.0 / 1024.0 / 1024.0, 'f', 2) + QStringLiteral(" GB");
    if (bytes >= 1024LL * 1024)
        return loc.toString(bytes / 1024.0 / 1024.0, 'f', 1) + QStringLiteral(" MB");
    if (bytes >= 1024)
        return loc.toString(bytes / 1024.0, 'f', 1) + QStringLiteral(" KB");
    return QString::number(bytes) + QStringLiteral(" B");
}

QString vgaName(const QString &vga)
{
    if (vga == QLatin1String("virtio")) return QObject::tr("VirtIO VGA (virtio-vga)");
    if (vga == QLatin1String("std"))    return QObject::tr("VGA (standard)");
    if (vga == QLatin1String("qxl"))    return QObject::tr("QXL");
    if (vga == QLatin1String("vmware")) return QObject::tr("VMware SVGA");
    if (vga == QLatin1String("cirrus")) return QObject::tr("Cirrus GD5446");
    return vga;
}

QString audioDriverName(const QString &driver)
{
    if (driver == QLatin1String("pipewire")) return QObject::tr("PipeWire");
    if (driver == QLatin1String("pa"))       return QObject::tr("PulseAudio");
    if (driver == QLatin1String("alsa"))     return QObject::tr("ALSA");
    if (driver == QLatin1String("sdl"))      return QObject::tr("SDL");
    if (driver == QLatin1String("dbus"))     return QObject::tr("D-Bus");
    if (driver == QLatin1String("dsound"))   return QObject::tr("DirectSound");
    if (driver == QLatin1String("wasapi"))   return QObject::tr("WASAPI");
    if (driver == QLatin1String("coreaudio")) return QObject::tr("CoreAudio");
    if (driver == QLatin1String("none"))     return QObject::tr("Disabled");
    return driver;
}

QString audioControllerName(const QString &c)
{
    if (c == QLatin1String("pcspk"))   return QObject::tr("PC speaker");
    if (c == QLatin1String("ich9"))    return QObject::tr("ICH9 Intel HDA");
    if (c == QLatin1String("ac97"))    return QObject::tr("ICH AC97");
    if (c == QLatin1String("sb16"))    return QObject::tr("SB16");
    if (c == QLatin1String("es1370"))  return QObject::tr("ES1370");
    return c;
}

QString nicName(const QString &m)
{
    if (m == QLatin1String("e1000"))   return QObject::tr("Intel PRO/1000 T Server");
    if (m == QLatin1String("e1000e"))  return QObject::tr("Intel PRO/1000 MT Desktop (82540EM)");
    if (m == QLatin1String("rtl8139")) return QObject::tr("Realtek RTL8139");
    if (m == QLatin1String("virtio"))  return QObject::tr("VirtIO network (virtio-net)");
    if (m == QLatin1String("vmxnet3")) return QObject::tr("VMware vmxnet3");
    return m;
}

QString nicModeName(const QString &mode)
{
    if (mode == QLatin1String("nat"))    return QObject::tr("NAT");
    if (mode == QLatin1String("bridge")) return QObject::tr("Bridge (br0)");
    if (mode == QLatin1String("none"))   return QObject::tr("disabled");
    return mode;
}

QString cpuModelName(const QString &cpu)
{
    if (cpu == QLatin1String("host")) return QObject::tr("host (host capabilities)");
    if (cpu == QLatin1String("max"))  return QObject::tr("max (maximum for TCG)");
    return cpu;
}

} // namespace

DetailsPane::DetailsPane(QWidget *parent)
    : QTreeWidget(parent)
{
    setColumnCount(2);
    setHeaderHidden(true);
    setRootIsDecorated(true);
    setIndentation(16);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setSelectionBehavior(QAbstractItemView::SelectRows);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setFrameShape(QFrame::NoFrame);
    setStyleSheet(QStringLiteral(
        "QTreeWidget { border: none; background: #ffffff; font-size: 13px; }"
        "QTreeWidget::item { min-height: 22px; padding: 1px 2px; }"
        "QTreeWidget::item:selected { background: #2f86d6; color: #ffffff; }"
        "QTreeWidget::item:hover:!selected { background: #f2f6fa; }"));

    header()->setSectionResizeMode(0, QHeaderView::Interactive);
    header()->setSectionResizeMode(1, QHeaderView::Stretch);
    header()->resizeSection(0, 240);

    // Clicking a row selects the whole section (as in VirtualBox).
    connect(this, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *item, int) {
        if (item->parent())
            setCurrentItem(item->parent());
    });
}

QTreeWidgetItem *DetailsPane::addSection(const QString &key, const QString &title)
{
    auto *sec = new QTreeWidgetItem(this, QStringList{title, QString()});
    sec->setFirstColumnSpanned(true);
    sec->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    sec->setIcon(0, Icons::category(key));
    QFont f = sec->font(0);
    f.setBold(true);
    sec->setFont(0, f);
    return sec;
}

void DetailsPane::addRow(QTreeWidgetItem *section, const QString &key, const QString &value)
{
    if (key.isEmpty()) {
        // A keyless row ("None", description) spans the full width.
        auto *row = new QTreeWidgetItem(section, QStringList{value});
        row->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        row->setFirstColumnSpanned(true);
        row->setToolTip(0, value);
        return;
    }
    auto *row = new QTreeWidgetItem(section, QStringList{key, value});
    row->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    row->setToolTip(0, key);
    row->setToolTip(1, value);
}

void DetailsPane::setVm(const VmConfig *c, VmState state)
{
    clear();
    if (!c)
        return;

    auto *sec = addSection(QStringLiteral("general"), tr("General"));
    addRow(sec, tr("Name"), c->name);
    addRow(sec, tr("OS"), c->osLabel);
    if (c->serialLog)
        addRow(sec, tr("Serial console"), tr("Enabled (serial log)"));

    sec = addSection(QStringLiteral("system"), tr("System"));
    addRow(sec, tr("Memory"), tr("%1 MB").arg(c->memoryMb));
    addRow(sec, tr("Processors"), QString::number(c->cpus));
    {
        const QString letters = VmConfig::normalizeBootOrder(c->bootOrder);
        QStringList names;
        for (const QChar ch : letters) {
            if (ch == QLatin1Char('c'))
                names << tr("Hard disk");
            else if (ch == QLatin1Char('d'))
                names << tr("Optical drive");
            else if (ch == QLatin1Char('a'))
                names << tr("Floppy drive");
        }
        addRow(sec, tr("Boot order"),
               names.isEmpty() ? tr("Hard disk")
                               : names.join(QStringLiteral(", ")));
    }
    {
        QString machine = c->machine;
        if (machine.isEmpty())
            machine = QemuRunner::isLegacyGuest(*c) ? QStringLiteral("pc")
                                                    : QStringLiteral("q35");
        addRow(sec, tr("Motherboard"),
               machine == QLatin1String("q35") ? tr("Q35 (ICH9)") : tr("PC (i440fx)"));
    }
    addRow(sec, tr("Acceleration"),
           (c->useKvm && QemuRunner::hardwareAccelAvailable())
               ? QStringLiteral("%1 (hardware virtualization)")
                     .arg(QemuRunner::hardwareAccelName().toUpper())
               : tr("TCG (software emulation)"));
    if (!c->cpuModel.isEmpty() && c->cpuModel != QLatin1String("auto"))
        addRow(sec, tr("CPU model"), cpuModelName(c->cpuModel));
    if (c->uefi)
        addRow(sec, tr("Firmware"), tr("UEFI (OVMF)"));

    sec = addSection(QStringLiteral("display"), tr("Display"));
    addRow(sec, tr("Video memory"), tr("%1 MB").arg(c->vramMb));
    addRow(sec, tr("Graphics controller"), vgaName(c->vga));
    addRow(sec, tr("Remote display server"),
           c->remoteDisplay ? tr("Enabled (VNC, port %1)").arg(c->vncPort)
                            : tr("Disabled"));
    addRow(sec, tr("Recording"), c->videoCapture ? tr("Enabled") : tr("Disabled"));
    if (c->heads > 1)
        addRow(sec, tr("Monitors"), QString::number(c->heads));
    if (c->screenW > 0 && c->screenH > 0)
        addRow(sec, tr("Resolution"),
               QStringLiteral("%1x%2").arg(c->screenW).arg(c->screenH));
    if (c->gl3d)
        addRow(sec, tr("3D acceleration"), tr("Enabled (OpenGL)"));

    sec = addSection(QStringLiteral("storage"), tr("Storage"));
    // Same rule as QemuRunner::buildArgs(): auto means virtio where the guest
    // has a driver (Linux, BSD), plain IDE everywhere else.
    QString diskIf = c->diskIf;
    if (diskIf.isEmpty() || diskIf == QLatin1String("auto"))
        diskIf = QemuRunner::hasVirtioDrivers(*c) ? QStringLiteral("virtio")
                                                  : QStringLiteral("ide");
    addRow(sec, tr("Controller"),
           diskIf == QLatin1String("virtio") ? tr("VirtIO") : tr("IDE"));
    if (!c->diskPath.isEmpty()) {
        const QFileInfo fi(c->diskPath);
        addRow(sec, tr("Primary device 0"),
               QStringLiteral("%1 (qcow2, %2)").arg(fi.fileName()).arg(c->diskGb));
        const bool ioAdvanced = c->diskCache != QLatin1String("default")
                                || c->diskAio != QLatin1String("default")
                                || c->diskDiscard;
        if (ioAdvanced) {
            QStringList parts;
            if (c->diskCache != QLatin1String("default"))
                parts << QStringLiteral("cache=") + c->diskCache;
            if (c->diskAio != QLatin1String("default"))
                parts << QStringLiteral("aio=") + c->diskAio;
            if (c->diskDiscard)
                parts << QStringLiteral("discard=on");
            addRow(sec, tr("Input/output"), parts.join(QStringLiteral(", ")));
        }
    }
    if (!c->isoPath.isEmpty()) {
        // Cached by path: refreshDetails runs on every list click,
        // and stat on /mnt/c (WSL drvfs) costs ~3 ms.
        static QHash<QString, qint64> sizeCache;
        qint64 sz = 0;
        const auto it = sizeCache.constFind(c->isoPath);
        if (it != sizeCache.constEnd())
            sz = it.value();
        else {
            sz = QFileInfo(c->isoPath).size();
            if (sizeCache.size() > 32)
                sizeCache.clear();
            sizeCache.insert(c->isoPath, sz);
        }
        addRow(sec, tr("Optical drive"),
               QStringLiteral("%1 (%2)").arg(QFileInfo(c->isoPath).fileName(),
                                            formatSize(sz)));
    }
    if (!c->floppyPath.isEmpty()) {
        const QFileInfo fi(c->floppyPath);
        addRow(sec, tr("Floppy drive"),
               QStringLiteral("%1 (%2)").arg(fi.fileName(), formatSize(fi.size())));
    }

    sec = addSection(QStringLiteral("audio"), tr("Audio"));
    addRow(sec, tr("Audio driver"),
           audioDriverName(QemuRunner::resolveAudioDriver(*c)));
    addRow(sec, tr("Audio controller"),
           audioControllerName(QemuRunner::resolveAudioController(*c)));

    sec = addSection(QStringLiteral("network"), tr("Network"));
    {
        QString nic = c->nicModel;
        if (nic.isEmpty() || nic == QLatin1String("auto"))
            nic = QemuRunner::hasVirtioDrivers(*c)
                      ? QStringLiteral("virtio")
                      : (QemuRunner::isLegacyGuest(*c) ? QStringLiteral("rtl8139")
                                                       : QStringLiteral("e1000"));
        addRow(sec, tr("Adapter 1"),
               QStringLiteral("%1 (%2)").arg(nicName(nic), nicModeName(c->nicMode)));
    }
    if (!c->macAddress.isEmpty())
        addRow(sec, tr("MAC address"), c->macAddress);
    if (!c->hostfwd.isEmpty())
        addRow(sec, tr("Port forwarding"), c->hostfwd.join(QStringLiteral(", ")));

    sec = addSection(QStringLiteral("usb"), tr("USB"));
    addRow(sec, tr("USB controller"), c->usbEnabled ? tr("xHCI (USB 3.0)") : tr("Disabled"));
    {
        QStringList filters;
        for (const QString &f : c->usbFilters) {
            const QStringList parts = f.split(QLatin1Char('|'));
            QString text = parts.value(0);
            if (parts.size() > 1 && !parts.value(1).isEmpty())
                text += QLatin1Char(':') + parts.value(1);
            filters << text;
        }
        addRow(sec, tr("Device filters"),
               filters.isEmpty() ? tr("None") : filters.join(QStringLiteral(", ")));
    }

    sec = addSection(QStringLiteral("folders"), tr("Shared folders"));
    if (c->sharedFolders.isEmpty()) {
        addRow(sec, QString(), tr("None"));
    } else {
        int n = 1;
        for (const QString &sf : c->sharedFolders) {
            const QStringList parts = sf.split(QLatin1Char('|'));
            if (parts.size() == 2)
                addRow(sec, tr("Entry %1").arg(n++),
                       QStringLiteral("%1 → %2").arg(parts.at(0), parts.at(1)));
        }
    }

    sec = addSection(QStringLiteral("description"), tr("Description"));
    addRow(sec, QString(),
           c->description.isEmpty() ? tr("None") : c->description);

    expandAll();
    Q_UNUSED(state);
}
