#include "vmconfig.h"

#include <QObject>

QString VmConfig::normalizeBootOrder(const QString &raw)
{
    if (raw == QLatin1String("disk"))
        return QStringLiteral("c");
    if (raw == QLatin1String("cdrom"))
        return QStringLiteral("d");
    if (raw == QLatin1String("floppy"))
        return QStringLiteral("a");
    QString out;
    for (const QChar ch : raw) {
        if (ch == QLatin1Char('c') || ch == QLatin1Char('d')
            || ch == QLatin1Char('a') || ch == QLatin1Char('n'))
            out += ch;
    }
    return out.isEmpty() ? QStringLiteral("c") : out;
}

QJsonObject VmConfig::toJson() const
{
    QJsonObject o;
    o.insert(QStringLiteral("id"), id);
    o.insert(QStringLiteral("name"), name);
    o.insert(QStringLiteral("osKey"), osKey);
    o.insert(QStringLiteral("osLabel"), osLabel);
    o.insert(QStringLiteral("osIcon"), osIcon);
    o.insert(QStringLiteral("memoryMb"), memoryMb);
    o.insert(QStringLiteral("cpus"), cpus);
    o.insert(QStringLiteral("bootOrder"), bootOrder);
    o.insert(QStringLiteral("machine"), machine);
    o.insert(QStringLiteral("machineDir"), machineDir);
    o.insert(QStringLiteral("useKvm"), useKvm);
    o.insert(QStringLiteral("pointing"), pointing);
    o.insert(QStringLiteral("diskPath"), diskPath);
    o.insert(QStringLiteral("diskGb"), diskGb);
    o.insert(QStringLiteral("diskIf"), diskIf);
    o.insert(QStringLiteral("isoPath"), isoPath);
    o.insert(QStringLiteral("floppyPath"), floppyPath);
    o.insert(QStringLiteral("vga"), vga);
    o.insert(QStringLiteral("vramMb"), vramMb);
    o.insert(QStringLiteral("remoteDisplay"), remoteDisplay);
    o.insert(QStringLiteral("vncPort"), vncPort);
    o.insert(QStringLiteral("videoCapture"), videoCapture);
    o.insert(QStringLiteral("audioDriver"), audioDriver);
    o.insert(QStringLiteral("audioController"), audioController);
    o.insert(QStringLiteral("nicModel"), nicModel);
    o.insert(QStringLiteral("nicMode"), nicMode);
    o.insert(QStringLiteral("usbEnabled"), usbEnabled);
    o.insert(QStringLiteral("sharedFolders"), QJsonArray::fromStringList(sharedFolders));
    o.insert(QStringLiteral("description"), description);
    o.insert(QStringLiteral("hasSavedState"), hasSavedState);
    o.insert(QStringLiteral("snapshotSeq"), snapshotSeq);
    o.insert(QStringLiteral("createdAt"), createdAt);
    o.insert(QStringLiteral("cpuModel"), cpuModel);
    o.insert(QStringLiteral("uefi"), uefi);
    o.insert(QStringLiteral("rtcBase"), rtcBase);
    o.insert(QStringLiteral("diskCache"), diskCache);
    o.insert(QStringLiteral("diskAio"), diskAio);
    o.insert(QStringLiteral("diskDiscard"), diskDiscard);
    o.insert(QStringLiteral("macAddress"), macAddress);
    o.insert(QStringLiteral("hostfwd"), QJsonArray::fromStringList(hostfwd));
    o.insert(QStringLiteral("extraArgs"), extraArgs);
    o.insert(QStringLiteral("displayMode"), displayMode);
    o.insert(QStringLiteral("loadSnapshot"), loadSnapshot);
    o.insert(QStringLiteral("snapshotContext"), snapshotContext);
    o.insert(QStringLiteral("usbFilters"), QJsonArray::fromStringList(usbFilters));
    o.insert(QStringLiteral("heads"), heads);
    o.insert(QStringLiteral("screenW"), screenW);
    o.insert(QStringLiteral("screenH"), screenH);
    o.insert(QStringLiteral("gl3d"), gl3d);
    o.insert(QStringLiteral("serialLog"), serialLog);
    return o;
}

VmConfig VmConfig::fromJson(const QJsonObject &o)
{
    VmConfig c;
    c.id = o.value(QStringLiteral("id")).toString();
    c.name = o.value(QStringLiteral("name")).toString();
    c.osKey = o.value(QStringLiteral("osKey")).toString(c.osKey);
    c.osLabel = o.value(QStringLiteral("osLabel")).toString(c.osLabel);
    c.osIcon = o.value(QStringLiteral("osIcon")).toString();
    // Values come from a hand-editable JSON file, so clamp them to what the
    // rest of the code (and QEMU) expects.
    c.memoryMb = qBound(128, o.value(QStringLiteral("memoryMb")).toInt(c.memoryMb),
                        1048576);
    c.cpus = qBound(1, o.value(QStringLiteral("cpus")).toInt(c.cpus), 64);
    // Normalize on read: legacy values (disk/cdrom/floppy) are converted to
    // QEMU's letters here, so the rest of the code always sees c/d/a/n.
    c.bootOrder = normalizeBootOrder(
        o.value(QStringLiteral("bootOrder")).toString(c.bootOrder));
    c.machine = o.value(QStringLiteral("machine")).toString();
    c.machineDir = o.value(QStringLiteral("machineDir")).toString();
    c.useKvm = o.value(QStringLiteral("useKvm")).toBool(true);
    c.pointing = o.value(QStringLiteral("pointing")).toString(c.pointing);
    c.diskPath = o.value(QStringLiteral("diskPath")).toString();
    c.diskGb = qBound(1, o.value(QStringLiteral("diskGb")).toInt(c.diskGb), 4096);
    c.diskIf = o.value(QStringLiteral("diskIf")).toString(c.diskIf);
    c.isoPath = o.value(QStringLiteral("isoPath")).toString();
    c.floppyPath = o.value(QStringLiteral("floppyPath")).toString();
    c.vga = o.value(QStringLiteral("vga")).toString(c.vga);
    c.vramMb = qBound(16, o.value(QStringLiteral("vramMb")).toInt(c.vramMb), 4096);
    c.remoteDisplay = o.value(QStringLiteral("remoteDisplay")).toBool(c.remoteDisplay);
    c.vncPort = qBound(5900, o.value(QStringLiteral("vncPort")).toInt(c.vncPort), 65535);
    c.videoCapture = o.value(QStringLiteral("videoCapture")).toBool(c.videoCapture);
    c.audioDriver = o.value(QStringLiteral("audioDriver")).toString(c.audioDriver);
    c.audioController = o.value(QStringLiteral("audioController")).toString(c.audioController);
    c.nicModel = o.value(QStringLiteral("nicModel")).toString(c.nicModel);
    c.nicMode = o.value(QStringLiteral("nicMode")).toString(c.nicMode);
    c.usbEnabled = o.value(QStringLiteral("usbEnabled")).toBool(c.usbEnabled);
    const QJsonArray sf = o.value(QStringLiteral("sharedFolders")).toArray();
    for (const QJsonValue &v : sf)
        c.sharedFolders.append(v.toString());
    c.description = o.value(QStringLiteral("description")).toString();
    c.hasSavedState = o.value(QStringLiteral("hasSavedState")).toBool(false);
    c.snapshotSeq = qMax(0, o.value(QStringLiteral("snapshotSeq")).toInt(0));
    c.createdAt = o.value(QStringLiteral("createdAt")).toString();
    c.cpuModel = o.value(QStringLiteral("cpuModel")).toString(c.cpuModel);
    c.uefi = o.value(QStringLiteral("uefi")).toBool(false);
    c.rtcBase = o.value(QStringLiteral("rtcBase")).toString();
    c.diskCache = o.value(QStringLiteral("diskCache")).toString(c.diskCache);
    c.diskAio = o.value(QStringLiteral("diskAio")).toString(c.diskAio);
    c.diskDiscard = o.value(QStringLiteral("diskDiscard")).toBool(false);
    c.macAddress = o.value(QStringLiteral("macAddress")).toString();
    const QJsonArray fwd = o.value(QStringLiteral("hostfwd")).toArray();
    for (const QJsonValue &v : fwd)
        c.hostfwd.append(v.toString());
    c.extraArgs = o.value(QStringLiteral("extraArgs")).toString();
    c.displayMode = o.value(QStringLiteral("displayMode")).toString(c.displayMode);
    c.loadSnapshot = o.value(QStringLiteral("loadSnapshot")).toString();
    c.snapshotContext = o.value(QStringLiteral("snapshotContext")).toString();
    const QJsonArray uf = o.value(QStringLiteral("usbFilters")).toArray();
    for (const QJsonValue &v : uf)
        c.usbFilters.append(v.toString());
    c.heads = qBound(1, o.value(QStringLiteral("heads")).toInt(1), 4);
    c.screenW = o.value(QStringLiteral("screenW")).toInt(0);
    c.screenH = o.value(QStringLiteral("screenH")).toInt(0);
    c.gl3d = o.value(QStringLiteral("gl3d")).toBool(false);
    c.serialLog = o.value(QStringLiteral("serialLog")).toBool(false);
    return c;
}

QString vmStateName(VmState s)
{
    switch (s) {
    case VmState::Off:      return QObject::tr("Powered off");
    case VmState::Starting: return QObject::tr("Starting...");
    case VmState::Running:  return QObject::tr("Running");
    case VmState::Paused:   return QObject::tr("Paused");
    case VmState::Saved:    return QObject::tr("Saved");
    case VmState::Stopping: return QObject::tr("Stopping...");
    case VmState::Error:    return QObject::tr("Error");
    }
    return {};
}
