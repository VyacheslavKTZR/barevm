#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

// Virtual machine configuration. Serialized to JSON (BareVM directory).
struct VmConfig {
    QString id;
    QString name;
    QString osKey = QStringLiteral("linux");   // linux | windows | bsd | other
    QString osLabel = QStringLiteral("Linux (64-bit)");
    QString osIcon;                            // icon id from src/icons ("" = family)
    QString machineDir;

    int memoryMb = 2048;
    int cpus = 2;
    // Boot order in QEMU letters: "c"=hard disk, "d"=optical,
    // "a"=floppy; composite orders like "dc" are supported.
    // Legacy values (disk/cdrom/floppy) are normalized on read.
    QString bootOrder = QStringLiteral("c");
    QString machine;                             // "" (auto) | pc | q35

    QString diskPath;
    int diskGb = 20;
    QString diskIf = QStringLiteral("auto");  // auto | ide | virtio (disk controller)
    QString isoPath;
    QString floppyPath;

    QString vga = QStringLiteral("auto");          // auto | virtio | std | qxl | vmware | cirrus
    int vramMb = 128;
    bool remoteDisplay = false;
    int vncPort = 5900;
    bool videoCapture = false;

    QString audioDriver = QStringLiteral("auto"); // auto | none | pipewire | pa | alsa | sdl
    QString audioController = QStringLiteral("ich9"); // ich9 | ac97 | sb16 | es1370

    QString nicModel = QStringLiteral("auto");   // auto | e1000 | e1000e | rtl8139 | virtio | vmxnet3
    QString nicMode = QStringLiteral("nat");     // nat | bridge | none

    bool usbEnabled = true;

    QStringList sharedFolders;        // entries of the form "path|tag"
    QString description;

    bool hasSavedState = false;
    int snapshotSeq = 0;
    QString createdAt;

    // --- Advanced options (defaults are QEMU's own values) ---
    QString cpuModel = QStringLiteral("auto");      // auto | host | max | qemu64 | kvm64 | qemu32
    bool uefi = false;
    QString rtcBase;                                // "" (auto) | utc | localtime
    QString diskCache = QStringLiteral("default");  // default | none | writethrough | writeback | unsafe
    QString diskAio = QStringLiteral("default");    // default | threads | native | io_uring
    bool diskDiscard = false;
    QString macAddress;                             // "" = auto
    QStringList hostfwd;                            // port forwarding, QEMU syntax: tcp::2222-:22
    QString extraArgs;
    QString displayMode = QStringLiteral("barevm"); // barevm (our window) | qemu (QEMU's window)
    bool useKvm = true;                             // hardware virtualization (if available)
    QString pointing = QStringLiteral("auto");       // auto (by OS) | tablet (USB) | ps2

    QString loadSnapshot;                           // snapshot to load at boot (one-shot)
    QString snapshotContext;                        // settings the snapshot was taken with
    QStringList usbFilters;                         // USB filters: "046d|0825" (vendor|product, hex)
    int heads = 1;
    int screenW = 0;                                // 0 = auto
    int screenH = 0;
    bool gl3d = false;                              // 3D (OpenGL), VirtIO + window only
    bool serialLog = false;

    QString snapshotName() const { return QStringLiteral("barevm-%1").arg(snapshotSeq); }

    // Boot order as QEMU letters (c/d/a); understands legacy values
    static QString normalizeBootOrder(const QString &raw);

    QJsonObject toJson() const;
    static VmConfig fromJson(const QJsonObject &o);
};

enum class VmState { Off, Starting, Running, Paused, Saved, Stopping, Error };

QString vmStateName(VmState s);
