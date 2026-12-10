#include "qemurunner.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTcpServer>

#ifdef Q_OS_MACOS
#include <sys/sysctl.h>
#elif !defined(Q_OS_WIN)
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#ifdef Q_OS_LINUX
#include <linux/kvm.h>
#endif
#endif

namespace {

const char kQemuBinary[] = "qemu-system-x86_64";

// QEMU option values are comma-separated, so a comma inside a file path has
// to be doubled; Windows paths also need their backslashes normalized
// (QEMU accepts forward slashes on every host).
QString qemuOptionPath(const QString &path)
{
    QString p = QDir::fromNativeSeparators(path);
    p.replace(QLatin1Char(','), QStringLiteral(",,"));
    return p;
}

QString qemuPlainPath(const QString &path)
{
    return QDir::fromNativeSeparators(path);
}

// Directory layouts of QEMU's data files (firmware, etc.) around the binary.
// On Windows and macOS the firmware ships next to the QEMU installation
// rather than under /usr/share.
QStringList qemuDataDirs()
{
    QStringList dirs;
    const QString bin = QStandardPaths::findExecutable(QLatin1String(kQemuBinary));
    if (!bin.isEmpty()) {
        const QDir binDir = QFileInfo(bin).absoluteDir();
        dirs << binDir.filePath(QStringLiteral("../share/qemu"))
             << binDir.filePath(QStringLiteral("../share"))
             << binDir.filePath(QStringLiteral("share/qemu"))
             << binDir.filePath(QStringLiteral("share"));
    }
#ifdef Q_OS_WIN
    dirs << QStringLiteral("C:/Program Files/qemu/share/qemu")
         << QStringLiteral("C:/Program Files/qemu/share")
         << QStringLiteral("C:/Program Files/qemu");
#endif
#ifdef Q_OS_MACOS
    dirs << QStringLiteral("/opt/homebrew/share/qemu")
         << QStringLiteral("/usr/local/share/qemu");
#endif
    return dirs;
}

// Look up the OVMF (UEFI) firmware in the usual distribution paths and in
// QEMU's own install tree.
QString findOvmfCode()
{
    static const char *candidates[] = {
        "/usr/share/OVMF/OVMF_CODE_4M.fd",
        "/usr/share/OVMF/OVMF_CODE.fd",
        "/usr/share/edk2/x64/OVMF_CODE.fd",
        "/usr/share/edk2/ovmf/OVMF_CODE.fd",
        "/usr/share/qemu/ovmf-x86_64-code.bin",
        "/usr/share/edk2-ovmf/OVMF_CODE.fd",
    };
    for (const char *p : candidates) {
        if (QFileInfo::exists(QLatin1String(p)))
            return QString::fromLatin1(p);
    }
    static const char *names[] = {
        "OVMF_CODE_4M.fd",
        "OVMF_CODE.fd",
        "ovmf-x86_64-code.bin",
        "edk2-x86_64-code.fd",
    };
    for (const QString &dir : qemuDataDirs()) {
        for (const char *n : names) {
            const QString p = dir + QLatin1Char('/') + QLatin1String(n);
            if (QFileInfo::exists(p))
                return p;
        }
    }
    return {};
}

QString ovmfVarsFor(const QString &code)
{
    // QEMU's own EDK2 build uses edk2-x86_64-code.fd for the firmware and the
    // shared edk2-i386-vars.fd as the NVRAM template.
    if (code.endsWith(QLatin1String("edk2-x86_64-code.fd"))) {
        QString v = code;
        v.replace(QStringLiteral("x86_64-code"), QStringLiteral("i386-vars"));
        return QFileInfo::exists(v) ? v : QString();
    }
    QString v = code;
    v.replace(QStringLiteral("CODE_4M"), QStringLiteral("VARS_4M"));
    v.replace(QStringLiteral("CODE"), QStringLiteral("VARS"));
    v.replace(QStringLiteral("code"), QStringLiteral("vars"));
    return QFileInfo::exists(v) ? v : QString();
}

bool bridgeNetworkingSupported()
{
#ifdef Q_OS_LINUX
    return true;
#else
    return false;
#endif
}

bool qmpConnected(const QmpSocket &s)
{
#ifdef Q_OS_WIN
    return s.state() == QAbstractSocket::ConnectedState;
#else
    return s.state() == QLocalSocket::ConnectedState;
#endif
}

bool qmpUnconnected(const QmpSocket &s)
{
#ifdef Q_OS_WIN
    return s.state() == QAbstractSocket::UnconnectedState;
#else
    return s.state() == QLocalSocket::UnconnectedState;
#endif
}

} // namespace

QemuRunner::QemuRunner(const VmConfig &cfg, QObject *parent)
    : QObject(parent)
    , m_cfg(cfg)
{
    m_qmpRetryTimer.setSingleShot(true);
    connect(&m_qmpRetryTimer, &QTimer::timeout, this, &QemuRunner::tryConnectQmp);

    connect(&m_proc, &QProcess::started, this, &QemuRunner::onProcessStarted);
    connect(&m_proc, &QProcess::finished, this, &QemuRunner::onProcessFinished);
    connect(&m_proc, &QProcess::errorOccurred, this, &QemuRunner::onProcessError);
    connect(&m_proc, &QProcess::readyReadStandardError, this, &QemuRunner::onStderrReady);

    connect(&m_qmp, &QmpSocket::connected, this, &QemuRunner::onQmpConnected);
    connect(&m_qmp, &QmpSocket::readyRead, this, &QemuRunner::onQmpReadyRead);
    connect(&m_qmp, &QmpSocket::disconnected, this, &QemuRunner::onQmpDisconnected);
#ifdef Q_OS_WIN
    connect(&m_qmp, &QTcpSocket::errorOccurred, this, &QemuRunner::onQmpError);
#else
    connect(&m_qmp, &QLocalSocket::errorOccurred, this, &QemuRunner::onQmpError);
#endif
}

QemuRunner::~QemuRunner()
{
    // On destruction the process must be waited for (otherwise QProcess warns
    // and waits without a limit). kill() sends SIGKILL, so the wait
    // usually returns at once; we cap it so that the destructor does not
    // stall closing the window.
    if (m_proc.state() != QProcess::NotRunning) {
        m_expectStop = false;
        m_proc.kill();
        m_proc.waitForFinished(500);
    }
}

QString QemuRunner::qmpSocketPath() const
{
#ifdef Q_OS_WIN
    return {};   // QMP uses a loopback TCP port on Windows
#else
    return QDir::tempPath() + QStringLiteral("/barevm-") + m_cfg.id + QStringLiteral(".qmp");
#endif
}

quint16 QemuRunner::qmpTcpPort()
{
    if (m_qmpPort == 0) {
        QTcpServer probe;
        if (probe.listen(QHostAddress::LocalHost, 0)) {
            m_qmpPort = probe.serverPort();
            probe.close();
        } else {
            m_qmpPort = quint16(42000 + (qHash(m_cfg.id) % 2000));
        }
    }
    return m_qmpPort;
}

QString QemuRunner::hardwareAccelName()
{
    // Cached with a short TTL: state timers (every 400 ms) and the details
    // pane call this, and an open/ioctl/close per call is extra syscalls in
    // the GUI thread. The TTL lets a module loaded or a permission fixed after
    // startup be picked up without restarting the application.
    static QString cached;
    static qint64 checkedAt = 0;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (checkedAt != 0 && now - checkedAt < 5000)
        return cached;
    checkedAt = now;
    cached = [] () -> QString {
#if defined(Q_OS_LINUX)
        // Not only the /dev/kvm permissions matter: the KVM_GET_API_VERSION
        // ioctl fails if the module is not loaded or nested virtualization
        // is unavailable.
        const int fd = ::open("/dev/kvm", O_RDWR | O_CLOEXEC);
        if (fd < 0)
            return QString();
        const int api = ::ioctl(fd, KVM_GET_API_VERSION);
        ::close(fd);
        return api == KVM_API_VERSION ? QStringLiteral("kvm") : QString();
#elif defined(Q_OS_WIN)
        // QEMU uses the Windows Hypervisor Platform (WHPX) for hardware
        // acceleration. The API DLL is only present when the optional
        // "Windows Hypervisor Platform" feature is enabled.
        const QString systemRoot = qEnvironmentVariable(
            "SystemRoot", QStringLiteral("C:/Windows"));
        const bool whpx = QFileInfo::exists(systemRoot
                                            + QStringLiteral("/System32/WinHvPlatform.dll"));
        return whpx ? QStringLiteral("whpx") : QString();
#elif defined(Q_OS_MACOS)
        int hv = 0;
        size_t size = sizeof(hv);
        if (::sysctlbyname("kern.hv_support", &hv, &size, nullptr, 0) == 0 && hv == 1)
            return QStringLiteral("hvf");
        return QString();
#else
        return QString();
#endif
    }();
    return cached;
}

bool QemuRunner::hardwareAccelAvailable()
{
    return !hardwareAccelName().isEmpty();
}

QString QemuRunner::serialLogPath(const QString &vmId)
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                        + QStringLiteral("/serial");
    QDir().mkpath(dir);
    return dir + QLatin1Char('/') + vmId + QStringLiteral(".log");
}

// Per-machine NVRAM file: a copy of OVMF_VARS next to BareVM's data.
QString QemuRunner::efiVarsPath(const QString &vmId)
{
    const QString dir =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        + QStringLiteral("/efi");
    QDir().mkpath(dir);
    return dir + QLatin1Char('/') + vmId + QStringLiteral("_VARS.fd");
}

int QemuRunner::effectiveVncPort()
{
    if (m_vncPort > 0)
        return m_vncPort;
    const int base = m_cfg.vncPort > 0 ? m_cfg.vncPort : 5900;
    for (int i = 0; i < 100; ++i) {
        QTcpServer probe;
        if (probe.listen(QHostAddress::LocalHost, quint16(base + i))) {
            m_vncPort = base + i;
            return m_vncPort;
        }
    }
    m_vncPort = base;
    return m_vncPort;
}

QString QemuRunner::effectiveVga(const VmConfig &c)
{
    QString vga = c.vga;
    if (vga.isEmpty() || vga == QLatin1String("auto"))
        vga = isLegacyGuest(c) ? QStringLiteral("std") : QStringLiteral("virtio");
    return vga;
}

bool QemuRunner::deviceSupported(const QString &device)
{
    // "qemu-system-x86_64 -device help" lists the device models the installed
    // build knows. Queried once and cached — used to avoid launching with a
    // device this QEMU does not have (e.g. virtio-vga-gl on older builds),
    // which would otherwise abort the whole VM start.
    static const QString help = [] {
        const QString bin =
            QStandardPaths::findExecutable(QLatin1String(kQemuBinary));
        if (bin.isEmpty())
            return QString();
        QProcess p;
        p.start(bin, {QStringLiteral("-device"), QStringLiteral("help")});
        if (!p.waitForFinished(5000))
            return QString();
        return QString::fromLocal8Bit(p.readAllStandardOutput())
               + QString::fromLocal8Bit(p.readAllStandardError());
    }();
    return help.contains(device);
}

bool QemuRunner::opensOwnWindow(bool headless) const
{
    if (headless || m_cfg.displayMode == QLatin1String("qemu"))
        return false;
    // 3D is shown only in QEMU's window (a GL surface does not travel over VNC),
    // and only when the build actually provides virtio-vga-gl.
    const bool gl = m_cfg.gl3d && effectiveVga(m_cfg) == QLatin1String("virtio")
                    && deviceSupported(QStringLiteral("virtio-vga-gl"));
    return !gl;
}

// Legacy guests cannot use modern device models: no AHCI/SATA, no virtio,
// and a CPU that is too new can break them. Windows up to XP and all of the
// NT line, plus the "other" family (DOS, TempleOS…). Vista and later have
// AHCI and handle q35 fine.
bool QemuRunner::isLegacyGuest(const VmConfig &c)
{
    if (c.osKey == QLatin1String("windows")) {
        const QString id = c.osIcon.isEmpty() ? c.osLabel : c.osIcon;
        static const char *const kLegacy[] = {
            "3.x", "3.1", "3.5", "NT", "95", "98", "Me", "ME", "2000", "XP",
        };
        for (const char *p : kLegacy)
            if (id.contains(QLatin1String(p)))
                return true;
        return false;
    }
    return c.osKey == QLatin1String("other");
}

// Virtio drivers ship with Linux and the BSDs; Windows has none out of the
// box (virtio-win is a separate install), so it keeps e1000/IDE unless the
// user picks virtio explicitly.
bool QemuRunner::hasVirtioDrivers(const VmConfig &c)
{
    return c.osKey == QLatin1String("linux") || c.osKey == QLatin1String("bsd");
}

// TempleOS speaks to the PC speaker directly (PIT channel 2 + port 0x61).
// It has no driver for HDA/AC97/SB16, so a sound card is dead weight there.
bool QemuRunner::isTempleOS(const VmConfig &c)
{
    const QString id = c.osIcon.isEmpty() ? c.osLabel : c.osIcon;
    return id.contains(QLatin1String("TempleOS"));
}

// MS-DOS and FreeDOS — 16/32-bit, want a period-correct CPU and an SB16.
bool QemuRunner::isDos(const VmConfig &c)
{
    const QString id = c.osIcon.isEmpty() ? c.osLabel : c.osIcon;
    return id.contains(QLatin1String("DOS"), Qt::CaseInsensitive);
}

// Darwin/XNU boots only through UEFI — its loader is a PE/EFI application
// (xnu-loader → \EFI\BOOT\BOOTX64.EFI). SeaBIOS cannot hand control to it,
// so UEFI is a requirement here rather than a preference.
bool QemuRunner::needsUefi(const VmConfig &c)
{
    const QString id = c.osIcon.isEmpty() ? c.osLabel : c.osIcon;
    return id.contains(QLatin1String("XNU")) || id.contains(QLatin1String("Darwin"));
}

QString QemuRunner::resolveAudioDriver(const VmConfig &c)
{
    if (c.audioDriver != QLatin1String("auto"))
        return c.audioDriver;
#if defined(Q_OS_WIN)
    // DirectSound ships with Windows and works in every QEMU build there.
    return QStringLiteral("dsound");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("coreaudio");
#else
    const QString rt = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (!rt.isEmpty() && QFile::exists(rt + QStringLiteral("/pipewire-0")))
        return QStringLiteral("pipewire");
    if (!rt.isEmpty() && QFile::exists(rt + QStringLiteral("/pulse/native")))
        return QStringLiteral("pa");
    return QStringLiteral("none");
#endif
}

QString QemuRunner::resolveAudioController(const VmConfig &c)
{
    if (!c.audioController.isEmpty() && c.audioController != QLatin1String("auto"))
        return c.audioController;
    // TempleOS has no driver for any sound card — it drives the PC speaker
    // itself (PIT channel 2 + port 0x61), so a card would be dead weight.
    if (isTempleOS(c))
        return QStringLiteral("pcspk");

    // Windows XP ships an inbox AC'97 driver, but its Sound Blaster 16 support
    // is not plug-and-play: the card is not detected and the driver has to be
    // installed by hand (Control Panel → Add Hardware). So XP gets AC97 for
    // sound out of the box. Windows 9x/ME/2000, the NT line and DOS do
    // auto-detect an SB16, and that is what their games target.
    //
    // ES1370 is deliberately not used as the XP/2000 alternative: it crashes
    // those guests (QEMU issue #2243).
    const QString id = c.osIcon.isEmpty() ? c.osLabel : c.osIcon;
    if (id.contains(QLatin1String("XP")))
        return QStringLiteral("ac97");

    return isLegacyGuest(c) ? QStringLiteral("sb16") : QStringLiteral("ich9");
}

// CPU model per specific OS — this is keyed on which OS it is, not on the
// coarse family. The constraints here are hard, not stylistic:
//
// * Windows NT 3.x/4.0 crash on anything newer than a Pentium. The kernel
//   has a CPUID bug that caps the family at 7 and rejects a Pentium model
//   that was never released (KB Q238891); on a 64-bit capable CPU the setup
//   trashes video memory instead of installing. SP6 relaxes this, but BareVM
//   cannot know what service pack the image has.
// * TempleOS is 64-bit only and runs its own kernel in ring 0, so it needs a
//   64-bit model (host/max), never a 32-bit one like pentium3.
// * DOS and Windows 9x are 32-bit and run well on a period-correct model.
//
// An explicit cpuModel always wins — this only fills in "auto".
QString QemuRunner::resolveCpuModel(const VmConfig &c, bool hwAccel)
{
    if (!c.cpuModel.isEmpty() && c.cpuModel != QLatin1String("auto"))
        return c.cpuModel;

    const QString id = c.osIcon.isEmpty() ? c.osLabel : c.osIcon;

    // Windows NT 3.x/4.0 and Windows 3.x — pentium is the newest they survive.
    // NT's kernel has a CPUID bug capping the family at 7 (KB Q238891), and
    // Windows 3.x predates anything newer anyway.
    if (id.contains(QLatin1String("NT")) || id.contains(QLatin1String("Windows 3.")))
        return QStringLiteral("pentium");

    // TempleOS — 64-bit ring-0 kernel.
    if (isTempleOS(c))
        return hwAccel ? QStringLiteral("host") : QStringLiteral("max");

    // DOS and Windows 9x/ME — 32-bit, period-correct model.
    if (isDos(c) || id.contains(QLatin1String("Windows 9"))
        || id.contains(QLatin1String("Windows Me"))
        || id.contains(QLatin1String("Windows ME")))
        return QStringLiteral("pentium3");

    return hwAccel ? QStringLiteral("host") : QStringLiteral("max");
}

QStringList QemuRunner::buildArgs(bool headless)
{
    const VmConfig &c = m_cfg;
    // Hardware acceleration: KVM on Linux, WHPX on Windows, HVF on macOS;
    // otherwise QEMU's portable TCG emulation.
    const QString accel = (c.useKvm && hardwareAccelAvailable())
                              ? hardwareAccelName()
                              : QString();
    const bool hwAccel = !accel.isEmpty();
    QStringList a;

    a << QStringLiteral("-name") << c.name;
    a << QStringLiteral("-m") << QString::number(c.memoryMb);
    a << QStringLiteral("-smp") << QString::number(c.cpus);

    // Machine: pc (i440fx) — the classic one, needed by legacy OSes (TempleOS,
    // old Windows, FreeDOS); q35 (ICH9) — modern. Auto: q35 for anything that
    // is not a legacy guest, since Vista+/Linux/BSD handle AHCI and q35 fine.
    QString machine = c.machine;
    if (machine.isEmpty())
        machine = isLegacyGuest(c) ? QStringLiteral("pc") : QStringLiteral("q35");
    machine += hwAccel ? QStringLiteral(",accel=") + accel
                       : QStringLiteral(",accel=tcg");
    // The PC speaker is a machine property, not a device. QEMU resolves the
    // audiodev by id regardless of where -audiodev appears on the line.
    const QString audioCtl = resolveAudioController(c);
    if (audioCtl == QLatin1String("pcspk"))
        machine += QStringLiteral(",pcspk-audiodev=audio0");
    a << QStringLiteral("-machine") << machine;

    // CPU model: resolved per specific OS, or host under hardware
    // acceleration / max under TCG.
    QString cpu = resolveCpuModel(c, hwAccel);
    // "host" is only valid under hardware acceleration (KVM/WHPX/HVF); under
    // TCG QEMU aborts. This happens when the user picked "host" explicitly in
    // the settings while acceleration is unavailable.
    if (!hwAccel && cpu == QLatin1String("host")) {
        log(tr("The \"host\" CPU model requires hardware virtualization, which is "
               "unavailable — using \"max\" instead."));
        cpu = QStringLiteral("max");
    }
    // Hyper-V enlightenments for Windows guests under KVM. The QEMU docs
    // recommend enabling all of them except the debug/development ones
    // (hv-passthrough, hv-syndbg, hv-enforce-cpuid) and those that need
    // extra machinery this build does not have: hv-no-nonarch-coresharing
    // (needs vCPU pinning), hv-crash (needs a crash consumer), hv-evmcs
    // (Intel-only), hv-reenlightenment (migration). hv-spinlocks=0x1fff is
    // the usual value so a preempted vCPU does not spin forever. hv-reset is
    // left out as modern Hyper-V no longer exposes it.
    //
    // hv-stimer matters most: without it some Windows versions fall back to
    // HPET/RTC and burn CPU even when idle.
    //
    // Only for Vista and later: Windows 9x predates any hypervisor awareness
    // and XP has no SynIC/synthetic timer support, so pushing these CPUID
    // leaves at them would be guesswork rather than optimisation.
    // Only for host/auto — an explicit cpu model is the user's choice and
    // may be an emulated one.
    if (c.osKey == QLatin1String("windows") && !isLegacyGuest(c) && hwAccel
        && (cpu == QLatin1String("host") || cpu == QLatin1String("auto"))) {
        cpu += QStringLiteral(",hv_relaxed,hv_vapic,hv_spinlocks=0x1fff,"
                              "hv_vpindex,hv_time,hv_runtime,hv_synic,hv_stimer,"
                              "hv_stimer_direct,hv_frequencies,hv_tlbflush,"
                              "hv_tlbflush_ext,hv_tlbflush_direct,hv_ipi,"
                              "hv_xmm_input");
    }
    a << QStringLiteral("-cpu") << cpu;

    // Firmware: UEFI (OVMF) or SeaBIOS by default. Darwin/XNU cannot boot
    // under SeaBIOS at all — its loader is an EFI application — so UEFI is
    // forced there regardless of the flag.
    const bool uefi = c.uefi || needsUefi(c);
    if (uefi && !c.uefi)
        log(tr("UEFI is enabled automatically: %1 boots through EFI only.").arg(c.name));
    if (uefi) {
        const QString code = findOvmfCode();
        if (code.isEmpty()) {
            log(tr("OVMF not found (package ovmf) — falling back to SeaBIOS."));
        } else {
            const QString varsTemplate = ovmfVarsFor(code);
            const QString vars = efiVarsPath(m_cfg.id);
            if (!QFileInfo::exists(vars)) {
                if (varsTemplate.isEmpty()
                    || !QFile::copy(varsTemplate, vars)) {
                    log(tr("Could not prepare UEFI NVRAM — falling back to SeaBIOS."));
                }
            }
            if (QFileInfo::exists(vars)) {
                a << QStringLiteral("-drive")
                  << QStringLiteral("if=pflash,format=raw,readonly=on,file=%1")
                         .arg(qemuOptionPath(code));
                a << QStringLiteral("-drive")
                  << QStringLiteral("if=pflash,format=raw,file=%1")
                         .arg(qemuOptionPath(vars));
            } else {
                // No writable NVRAM template: run the firmware read-only
                // through -bios. UEFI boots, but settings are not persisted.
                log(tr("UEFI NVRAM is unavailable — booting the firmware read-only."));
                a << QStringLiteral("-bios") << qemuPlainPath(code);
            }
        }
    }

    if (!c.diskPath.isEmpty()) {
        QString drive = QStringLiteral("file=%1,format=qcow2").arg(qemuOptionPath(c.diskPath));
        // Disk controller: virtio-blk is the fastest and both Linux and the
        // BSDs ship a driver for it. Everything else gets plain IDE — legacy
        // OSes have no virtio-blk at all, and Windows only has it after a
        // separate virtio-win install.
        QString diskIf = c.diskIf;
        if (diskIf.isEmpty() || diskIf == QLatin1String("auto"))
            diskIf = hasVirtioDrivers(c) ? QStringLiteral("virtio")
                                         : QStringLiteral("ide");
        drive += QStringLiteral(",if=") + diskIf;
        if (c.diskCache != QLatin1String("default"))
            drive += QStringLiteral(",cache=") + c.diskCache;
        if (c.diskAio != QLatin1String("default")) {
            // native (O_DIRECT) and io_uring exist only on Linux.
            QString aio = c.diskAio;
#if !defined(Q_OS_LINUX)
            if (aio == QLatin1String("native") || aio == QLatin1String("io_uring"))
                aio = QStringLiteral("threads");
#endif
            drive += QStringLiteral(",aio=") + aio;
        }
        if (c.diskDiscard)
            drive += QStringLiteral(",discard=on");
        a << QStringLiteral("-drive") << drive;
    }
    if (!c.isoPath.isEmpty())
        a << QStringLiteral("-cdrom") << qemuPlainPath(c.isoPath);
    else {
        // An empty drive, so an image can be inserted on the fly
        // (the "Optical drive" panel in the VM window)
        a << QStringLiteral("-drive") << QStringLiteral("if=none,id=cd0,media=cdrom");
        a << QStringLiteral("-device") << QStringLiteral("ide-cd,drive=cd0");
    }
    if (!c.floppyPath.isEmpty())
        a << QStringLiteral("-drive")
          << QStringLiteral("file=%1,if=floppy,format=raw").arg(qemuOptionPath(c.floppyPath));

    // If media that does not exist (no image) is chosen, drop it from the order
    QString order = VmConfig::normalizeBootOrder(c.bootOrder);
    if (c.isoPath.isEmpty())
        order.remove(QLatin1Char('d'));
    if (c.floppyPath.isEmpty())
        order.remove(QLatin1Char('a'));
    if (order.isEmpty())
        order = QStringLiteral("c");
    a << QStringLiteral("-boot") << QStringLiteral("order=%1").arg(order);

    // RTC clock: localtime for Windows by default, UTC otherwise
    QString rtc = c.rtcBase;
    if (rtc.isEmpty())
        rtc = (c.osKey == QLatin1String("windows")) ? QStringLiteral("localtime")
                                                    : QStringLiteral("utc");
    a << QStringLiteral("-rtc") << QStringLiteral("base=") + rtc;

    // Video: VirtIO/QXL support several monitors, VirtIO also does 3D (OpenGL).
    // Auto picks a plain std VGA for legacy guests — Win9x/DOS have no
    // virtio-gpu driver and would fall back to an unaccelerated frame anyway.
    const QString vga = effectiveVga(c);
    bool gl = c.gl3d && !headless && vga == QLatin1String("virtio");
    bool glUnsupported = false;
    if (gl && !deviceSupported(QStringLiteral("virtio-vga-gl"))) {
        // The build has no virtio-vga-gl (older QEMU / no virgl): fall back to
        // plain virtio-vga instead of aborting the whole VM start.
        gl = false;
        glUnsupported = true;
        log(tr("This QEMU build does not provide the virtio-vga-gl device — "
               "3D acceleration is unavailable, using plain VirtIO VGA."));
    }
    if (c.gl3d && !gl && !glUnsupported) {
        log(headless ? tr("3D acceleration is unavailable in headless mode — plain mode is used.")
                     : tr("3D acceleration is only supported with the VirtIO VGA controller."));
    }
    // Our own BareVM window: the screen comes over VNC into our window (except for 3D and "QEMU window" mode)
    const bool ownWindow = !headless && !gl
                           && c.displayMode != QLatin1String("qemu");
    if (gl && !headless && c.displayMode != QLatin1String("qemu"))
        log(tr("3D acceleration is shown in QEMU's window (our built-in window does not support it)."));
    if (vga == QLatin1String("virtio")) {
        QStringList props;
        if (c.heads > 1)
            props << QStringLiteral("max_outputs=%1").arg(c.heads);
        if (c.screenW > 0 && c.screenH > 0)
            props << QStringLiteral("xres=%1,yres=%2").arg(c.screenW).arg(c.screenH);
        QString dev = gl ? QStringLiteral("virtio-vga-gl") : QStringLiteral("virtio-vga");
        if (!props.isEmpty())
            dev += QLatin1Char(',') + props.join(QLatin1Char(','));
        a << QStringLiteral("-device") << dev;
    } else if (vga == QLatin1String("qxl") && c.heads > 1) {
        a << QStringLiteral("-device")
          << QStringLiteral("qxl-vga,max_outputs=%1").arg(c.heads);
    } else {
        a << QStringLiteral("-vga") << vga;
        if (c.heads > 1)
            log(tr("Multiple monitors are supported for VirtIO and QXL."));
    }

    // Video memory. The "Video memory" setting maps onto the vgamem_mb device
    // property, which only some controllers expose (QEMU's default is 16 MB).
    // The std/cirrus/vmware device is created by -vga, so the property is set
    // with -global; the value is clamped to what each model accepts. VirtIO VGA
    // manages its memory itself and has no such property.
    {
        QString driver;
        int cap = 0;
        if (vga == QLatin1String("std")) {
            driver = QStringLiteral("VGA");
            cap = 256;
        } else if (vga == QLatin1String("cirrus")) {
            driver = QStringLiteral("cirrus-vga");
            cap = 16;   // Cirrus has a hard 16 MB limit
        } else if (vga == QLatin1String("vmware")) {
            driver = QStringLiteral("vmware-svga");
            cap = 256;
        } else if (vga == QLatin1String("qxl")) {
            driver = QStringLiteral("qxl-vga");
            cap = 512;
        }
        if (!driver.isEmpty()) {
            const int vram = qBound(1, c.vramMb, cap);
            if (vram != c.vramMb)
                log(tr("Video memory is clamped to %1 MB for the %2 controller.")
                        .arg(vram).arg(driver));
            a << QStringLiteral("-global")
              << QStringLiteral("%1.vgamem_mb=%2").arg(driver).arg(vram);
        } else if (vga == QLatin1String("virtio") && c.vramMb != 128) {
            log(tr("Video memory is managed automatically with VirtIO VGA — "
                   "the \"Video memory\" setting is ignored."));
        }
    }

    // Remote display: when requested, listen on every interface instead of the
    // loopback, so the "Remote display server" setting actually allows remote
    // connections. There is no VNC password, so the user is warned.
    const QString vncBind =
        c.remoteDisplay ? QStringLiteral("0.0.0.0") : QStringLiteral("127.0.0.1");
    if (headless || ownWindow) {
        a << QStringLiteral("-display") << QStringLiteral("none");
        a << QStringLiteral("-vnc")
          << QStringLiteral("%1:%2").arg(vncBind).arg(effectiveVncPort() - 5900);
    } else {
        a << QStringLiteral("-display") << (gl ? QStringLiteral("gtk,gl=on")
                                               : QStringLiteral("gtk"));
        if (c.remoteDisplay)
            a << QStringLiteral("-vnc")
              << QStringLiteral("%1:%2").arg(vncBind).arg(effectiveVncPort() - 5900);
    }
    if (c.remoteDisplay)
        log(tr("VNC server on all interfaces, port %1, without a password — anyone "
               "who can reach this host can view the machine.")
                .arg(effectiveVncPort()));

    // Audio. The controller is resolved above (it is needed earlier for the
    // -machine line); here we just emit the matching sound card, or nothing
    // for the PC speaker.
    const QString audio = resolveAudioDriver(c);
    a << QStringLiteral("-audiodev") << audio + QStringLiteral(",id=audio0");
    if (audioCtl == QLatin1String("pcspk")) {
        // already on -machine; TempleOS needs no card
    } else if (audioCtl == QLatin1String("ac97")) {
        a << QStringLiteral("-device") << QStringLiteral("AC97,audiodev=audio0");
    } else if (audioCtl == QLatin1String("sb16")) {
        a << QStringLiteral("-device") << QStringLiteral("sb16,audiodev=audio0");
    } else if (audioCtl == QLatin1String("es1370")) {
        a << QStringLiteral("-device") << QStringLiteral("ES1370,audiodev=audio0");
    } else {
        a << QStringLiteral("-device") << QStringLiteral("ich9-intel-hda");
        a << QStringLiteral("-device") << QStringLiteral("hda-duplex,audiodev=audio0");
    }

    // Network: virtio-net is fastest and Linux/BSD have a driver in-tree.
    // Everything else keeps a model with an out-of-the-box driver — e1000 for
    // Windows (no virtio-win) and rtl8139 for legacy guests.
    QString dev;
    if (c.nicModel == QLatin1String("auto") || c.nicModel.isEmpty())
        dev = hasVirtioDrivers(c) ? QStringLiteral("virtio-net-pci")
                                  : (isLegacyGuest(c) ? QStringLiteral("rtl8139")
                                                      : QStringLiteral("e1000"));
    else
        dev = (c.nicModel == QLatin1String("virtio")) ? QStringLiteral("virtio-net-pci")
                                                      : c.nicModel;
    // QEMU's bridge helper (and br0) exists only on Linux; elsewhere the
    // machine falls back to user-mode networking.
    const bool bridgeMode = c.nicMode == QLatin1String("bridge");
#if !defined(Q_OS_LINUX)
    if (bridgeMode)
        log(tr("Bridged networking is not available on this platform — using NAT."));
#endif
    if (c.nicMode == QLatin1String("none")) {
        a << QStringLiteral("-nic") << QStringLiteral("none");
    } else if (bridgeMode && bridgeNetworkingSupported()) {
        a << QStringLiteral("-netdev") << QStringLiteral("bridge,id=net0,br=br0");
        QString device = dev + QStringLiteral(",netdev=net0");
        if (!c.macAddress.isEmpty())
            device += QStringLiteral(",mac=") + c.macAddress;
        a << QStringLiteral("-device") << device;
        if (!c.hostfwd.isEmpty())
            log(tr("Port forwarding only works in NAT mode."));
    } else {
        QString nic = QStringLiteral("user,model=%1").arg(dev);
        if (!c.macAddress.isEmpty())
            nic += QStringLiteral(",mac=") + c.macAddress;
        for (const QString &f : c.hostfwd) {
            const QString rule = f.trimmed();
            if (!rule.isEmpty())
                nic += QStringLiteral(",hostfwd=") + rule;
        }
        a << QStringLiteral("-nic") << nic;
    }

    // USB: the controller is needed both for filters and for the USB pointing
    // device. Auto falls back to PS/2 for legacy guests — Windows 9x and DOS
    // have no USB stack at all, so usb-tablet would leave them without a mouse.
    QString pointing = c.pointing;
    if (pointing.isEmpty() || pointing == QLatin1String("auto"))
        pointing = isLegacyGuest(c) ? QStringLiteral("ps2") : QStringLiteral("tablet");
    const bool wantTablet = pointing != QLatin1String("ps2");
    if (c.usbEnabled || wantTablet || !c.usbFilters.isEmpty()) {
        a << QStringLiteral("-device") << QStringLiteral("qemu-xhci");
        if (wantTablet)
            a << QStringLiteral("-device") << QStringLiteral("usb-tablet");
        for (const QString &filter : c.usbFilters) {
            const QStringList parts = filter.split(QLatin1Char('|'));
            if (parts.isEmpty() || parts.at(0).trimmed().isEmpty())
                continue;
            QString dev = QStringLiteral("usb-host,vendorid=0x%1").arg(parts.at(0).trimmed());
            if (parts.size() > 1 && !parts.at(1).trimmed().isEmpty())
                dev += QStringLiteral(",productid=0x%1").arg(parts.at(1).trimmed());
            a << QStringLiteral("-device") << dev;
        }
    }

#if defined(Q_OS_WIN)
    // virtfs/9p is implemented through the host's VirtFS backend, which QEMU
    // does not provide on Windows.
    if (!c.sharedFolders.isEmpty())
        log(tr("Shared folders (9p/virtfs) are not supported by QEMU on Windows."));
#else
    for (const QString &sf : c.sharedFolders) {
        const QStringList parts = sf.split(QLatin1Char('|'));
        if (parts.size() != 2 || parts.at(0).isEmpty() || parts.at(1).isEmpty())
            continue;
        a << QStringLiteral("-virtfs")
          << QStringLiteral("local,path=%1,mount_tag=%2,security_model=mapped-xattr")
                 .arg(qemuOptionPath(parts.at(0)), parts.at(1));
    }
#endif

    // Control: QMP over a unix socket on Unix, loopback TCP on Windows
    // (QEMU there has no unix-socket support). The stdio monitor is not needed.
#ifdef Q_OS_WIN
    a << QStringLiteral("-qmp")
      << QStringLiteral("tcp:127.0.0.1:%1,server=on,wait=off").arg(qmpTcpPort());
#else
    a << QStringLiteral("-qmp")
      << QStringLiteral("unix:%1,server=on,wait=off").arg(qmpSocketPath());
#endif
    a << QStringLiteral("-monitor") << QStringLiteral("none");

    // Serial console to a file — to see what happens during boot
    if (c.serialLog)
        a << QStringLiteral("-serial")
          << QStringLiteral("file:%1").arg(qemuOptionPath(serialLogPath(c.id)));

    // Restoring a saved state: an explicitly chosen snapshot takes
    // precedence over the automatic "saved" state.
    if (!c.loadSnapshot.isEmpty())
        a << QStringLiteral("-loadvm") << c.loadSnapshot;
    else if (c.hasSavedState && c.snapshotSeq > 0)
        a << QStringLiteral("-loadvm") << c.snapshotName();

    // Arbitrary arguments from "Advanced" always go last,
    // so they can override anything.
    const QStringList extra = QProcess::splitCommand(c.extraArgs);
    for (const QString &arg : extra) {
        if (!arg.isEmpty())
            a << arg;
    }

    return a;
}

QString QemuRunner::makeContext(const VmConfig &c)
{
    QString machine = c.machine;
    if (machine.isEmpty())
        machine = isLegacyGuest(c) ? QStringLiteral("pc") : QStringLiteral("q35");
    QString diskIf = c.diskIf;
    if (diskIf.isEmpty() || diskIf == QLatin1String("auto"))
        diskIf = hasVirtioDrivers(c) ? QStringLiteral("virtio") : QStringLiteral("ide");
    QString pointing = c.pointing;
    if (pointing.isEmpty() || pointing == QLatin1String("auto"))
        pointing = isLegacyGuest(c) ? QStringLiteral("ps2") : QStringLiteral("tablet");
    return QStringLiteral("machine=%1;mem=%2;cpus=%3;cpu=%4;vga=%5;heads=%6;usb=%7;nic=%8;audio=%9")
        .arg(machine)
        .arg(c.memoryMb)
        .arg(c.cpus)
        .arg(c.cpuModel)
        .arg(c.vga)
        .arg(c.heads)
        .arg(c.usbEnabled ? QStringLiteral("on") : QStringLiteral("off"))
        .arg(c.nicModel)
        .arg(resolveAudioController(c))
        + QStringLiteral(";accel=%1;pointing=%2;diskIf=%3")
              .arg((c.useKvm && hardwareAccelAvailable()) ? hardwareAccelName()
                                                          : QStringLiteral("tcg"))
              .arg(pointing)
              .arg(diskIf);
}

void QemuRunner::log(const QString &line)
{
    emit logMessage(line);
}

void QemuRunner::updateConfig(const VmConfig &cfg)
{
    if (m_state == VmState::Off || m_state == VmState::Saved || m_state == VmState::Error)
        m_cfg = cfg;
}

void QemuRunner::setState(VmState s)
{
    if (m_state == s)
        return;
    m_state = s;
    emit stateChanged(s);
}

bool QemuRunner::ensureDisk(bool *deferred)
{
    if (deferred)
        *deferred = false;
    if (m_cfg.diskPath.isEmpty()) {
        m_lastError = tr("The virtual machine disk path is not set.");
        return false;
    }
    if (QFileInfo::exists(m_cfg.diskPath))
        return true;

    const QString qemuImg = QStandardPaths::findExecutable(QStringLiteral("qemu-img"));
    if (qemuImg.isEmpty()) {
        m_lastError = tr("The qemu-img utility was not found in PATH.");
        return false;
    }
    log(tr("Creating disk %1 (%2 GB)...").arg(m_cfg.diskPath).arg(m_cfg.diskGb));
    QStringList args{QStringLiteral("create"), QStringLiteral("-f"), QStringLiteral("qcow2"),
                     m_cfg.diskPath, QStringLiteral("%1G").arg(m_cfg.diskGb)};
    // Asynchronously: qemu-img create blocks for hundreds of milliseconds and
    // this runs in the GUI thread when the machine starts.
    auto *p = new QProcess(this);
    p->setProcessChannelMode(QProcess::SeparateChannels);
    connect(p, &QProcess::finished, this,
            [this, p](int rc, QProcess::ExitStatus) {
                const QString err =
                    QString::fromUtf8(p->readAllStandardError()).trimmed();
                p->deleteLater();
                if (rc != 0 || !QFileInfo::exists(m_cfg.diskPath)) {
                    m_lastError = tr("Failed to create the disk: %1 (%2)")
                                      .arg(m_cfg.diskPath,
                                           err.isEmpty() ? tr("code %1").arg(rc) : err);
                    log(m_lastError);
                    if (m_state == VmState::Starting)
                        setState(VmState::Error);
                    emit startupFailed(m_lastError);
                    return;
                }
                log(tr("Disk created: %1").arg(m_cfg.diskPath));
                if (m_state == VmState::Starting)
                    launchQemu();
            });
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        p->deleteLater();
        m_lastError = tr("Failed to launch qemu-img to create the disk.");
        log(m_lastError);
        if (m_state == VmState::Starting)
            setState(VmState::Error);
        emit startupFailed(m_lastError);
    });
    p->start(qemuImg, args);
    if (deferred)
        *deferred = true;   // the disk is created in the background, start on finished
    return true;
}

void QemuRunner::removeStaleSocket()
{
    QFile::remove(qmpSocketPath());
}

void QemuRunner::start(bool headless)
{
    if (m_state != VmState::Off && m_state != VmState::Saved && m_state != VmState::Error) {
        log(tr("The machine is already running."));
        return;
    }
    m_lastError.clear();
    m_startupError.clear();
    m_vncPort = 0;   // pick a fresh VNC port for this run
    m_qmpPort = 0;   // and a fresh QMP port (Windows)
    // Reserve the port now: when the disk still has to be created, QEMU is
    // launched later from the qemu-img handler, but the screen window attaches
    // earlier and would otherwise connect to port 0.
    effectiveVncPort();
    bool diskPending = false;
    if (!ensureDisk(&diskPending)) {
        log(m_lastError);
        setState(VmState::Error);
        return;
    }

    m_headless = headless;
    m_quitAfterSave = false;
    m_expectStop = false;
    m_savePending = false;
    m_saveConfirmed = false;
    m_screenshotPending = false;
    m_negotiated = false;
    m_greetingSeen = false;
    m_qmpRetries = 0;
    m_portRetries = 0;
    m_pendingCmds.clear();
    m_qmpBuf.clear();
    removeStaleSocket();

    if (diskPending) {
        // The disk is created in the background: show "Starting..." and launch
        // QEMU from the qemu-img completion handler.
        setState(VmState::Starting);
        return;
    }
    launchQemu();
}

// The actual QEMU launch. Called either right from start(), or — if
// the disk was just created — from the qemu-img completion handler.
void QemuRunner::launchQemu()
{
    const QString bin = QStandardPaths::findExecutable(QLatin1String(kQemuBinary));
    if (bin.isEmpty()) {
        m_lastError = tr("qemu-system-x86_64 was not found. Install QEMU and make "
                         "sure it is in PATH.");
        log(m_lastError);
        setState(VmState::Error);
        return;
    }

    const QStringList args = buildArgs(m_headless);
    log(tr("Launch: %1 %2").arg(QLatin1String(kQemuBinary), args.join(QLatin1Char(' '))));

    m_proc.setProcessChannelMode(QProcess::SeparateChannels);
    m_proc.start(bin, args);
    setState(VmState::Starting);
}

void QemuRunner::onProcessStarted()
{
    log(tr("QEMU started, PID %1.").arg(m_proc.processId()));
    m_qmpRetryTimer.start(150);
}

void QemuRunner::onProcessError(QProcess::ProcessError error)
{
    if (error == QProcess::FailedToStart) {
        m_lastError = tr("Failed to start the QEMU process.");
        log(m_lastError);
        setState(VmState::Error);
    }
}

void QemuRunner::onStderrReady()
{
    const QByteArray data = m_proc.readAllStandardError();
    const QStringList lines = QString::fromUtf8(data).split(QLatin1Char('\n'),
                                                            Qt::SkipEmptyParts);
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty())
            continue;
        m_lastError = line;
        if (m_state == VmState::Starting) {
            if (!m_startupError.isEmpty())
                m_startupError += QLatin1Char('\n');
            m_startupError += line;
        }
        log(QStringLiteral("qemu: ") + line);
    }
}

void QemuRunner::onProcessFinished(int exitCode, QProcess::ExitStatus status)
{
    m_qmpRetryTimer.stop();
    if (!qmpUnconnected(m_qmp))
        m_qmp.abort();
    QFile::remove(qmpSocketPath());

    const bool savedOk = m_saveConfirmed;
    m_savePending = false;
    m_saveConfirmed = false;
    m_quitAfterSave = false;
    m_expectStop = false;
    m_negotiated = false;
    m_greetingSeen = false;
    m_pendingCmds.clear();
    m_qmpBuf.clear();

    log(status == QProcess::CrashExit
            ? tr("QEMU terminated by signal (code %1).").arg(exitCode)
            : tr("QEMU exited (code %1).").arg(exitCode));

#ifdef Q_OS_WIN
    // The Windows loader reports a missing or failing DLL as an NTSTATUS crash
    // code before main() runs, so QEMU writes nothing to stderr and the number
    // on its own says nothing to the user.
    const quint32 ntStatus = quint32(exitCode);
    if (ntStatus == 0xC0000135u || ntStatus == 0xC0000142u) {
        const QString hint =
            ntStatus == 0xC0000135u
                ? tr("QEMU could not load a required DLL (0xC0000135). The QEMU "
                     "installation is incomplete, or a DLL it needs is blocked; "
                     "run \"qemu-system-x86_64 --version\" in a console to see "
                     "which file is missing, then reinstall QEMU.")
                : tr("A DLL used by QEMU failed to initialize (0xC0000142). "
                     "This is usually an incomplete QEMU installation.");
        log(hint);
        if (!m_startupError.isEmpty())
            m_startupError += QLatin1Char('\n');
        m_startupError += hint;
    }
#endif

    // A port conflict during startup (someone grabbed the VNC or QMP port
    // between our availability probe and QEMU's bind). Pick a fresh port and
    // retry a few times; the VM window is told so it reconnects to the new one.
    const auto isPortConflict = [](const QString &err) {
        static const char *const kNeedles[] = {
            "address already in use", "available port", "failed to bind",
            "bind socket",
        };
        for (const char *n : kNeedles)
            if (err.contains(QLatin1String(n), Qt::CaseInsensitive))
                return true;
        return false;
    };
    if (!savedOk && m_state == VmState::Starting && exitCode != 0
        && m_portRetries < 5 && isPortConflict(m_startupError)) {
        ++m_portRetries;
        log(tr("A required port is already in use — retrying on a new one (%1/5).")
                .arg(m_portRetries));
        m_vncPort = 0;
        m_qmpPort = 0;
        m_startupError.clear();
        m_lastError.clear();
        const int newPort = effectiveVncPort();
        emit vncPortChanged(newPort);
        QTimer::singleShot(0, this, [this]() { launchQemu(); });
        return;
    }

    if (savedOk) {
        setState(VmState::Saved);
    } else if (m_state == VmState::Starting && exitCode != 0) {
        const QString reason =
            !m_startupError.isEmpty()
                ? m_startupError
                : (status == QProcess::CrashExit
                       ? tr("QEMU crashed (signal %1).").arg(exitCode)
                       : tr("QEMU exited with code %1.").arg(exitCode));
        setState(VmState::Error);
        emit startupFailed(reason);
    } else {
        setState(VmState::Off);
    }

    // We delete the old saved state only once QEMU no longer uses the image.
    if (!m_snapshotToDelete.isEmpty()) {
        deleteSnapshot(m_snapshotToDelete);
        m_snapshotToDelete.clear();
    }
}

void QemuRunner::deleteSnapshot(const QString &name)
{
    const QString qemuImg = QStandardPaths::findExecutable(QStringLiteral("qemu-img"));
    if (qemuImg.isEmpty() || m_cfg.diskPath.isEmpty())
        return;
    log(tr("Deleting saved state %1...").arg(name));
    // Asynchronously: qemu-img blocks for tens or hundreds of milliseconds.
    auto *p = new QProcess(this);
    p->setProcessChannelMode(QProcess::SeparateChannels);
    connect(p, &QProcess::finished, this, [this, p, name](int rc,
                                                          QProcess::ExitStatus) {
        const QString err = QString::fromUtf8(p->readAllStandardError()).trimmed();
        p->deleteLater();
        if (rc != 0)
            log(tr("qemu-img snapshot -d %1 exited with code %2%3")
                    .arg(name)
                    .arg(rc)
                    .arg(err.isEmpty() ? QString() : QStringLiteral(": ") + err));
    });
    connect(p, &QProcess::errorOccurred, this, [p](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            p->deleteLater();
    });
    p->start(qemuImg, {QStringLiteral("snapshot"), QStringLiteral("-d"), name,
                       m_cfg.diskPath});
}

void QemuRunner::pause()
{
    if (m_state != VmState::Running)
        return;
    sendCommand(QStringLiteral("stop"));
    setState(VmState::Paused);
}

void QemuRunner::resume()
{
    if (m_state != VmState::Paused)
        return;
    sendCommand(QStringLiteral("cont"));
    setState(VmState::Running);
}

void QemuRunner::togglePause()
{
    if (m_state == VmState::Running)
        pause();
    else if (m_state == VmState::Paused)
        resume();
}

void QemuRunner::reset()
{
    if (m_state == VmState::Running || m_state == VmState::Paused) {
        if (m_state == VmState::Paused)
            resume();
        log(tr("Resetting the machine..."));
        sendCommand(QStringLiteral("system_reset"));
        return;
    }
    // A powered-off machine: "reset" means deleting the saved state.
    if (m_cfg.hasSavedState)
        deleteSavedState();
}

void QemuRunner::powerOff()
{
    if (m_state != VmState::Running && m_state != VmState::Paused)
        return;
    log(tr("Requesting shutdown (ACPI powerdown)..."));
    if (m_state == VmState::Paused)
        resume();
    m_expectStop = true;
    sendCommand(QStringLiteral("system_powerdown"));
    setState(VmState::Stopping);
    QTimer::singleShot(6000, this, [this]() {
        if (m_expectStop && m_proc.state() == QProcess::Running) {
            log(tr("The guest OS did not power off — forcibly terminating QEMU."));
            forceKill();
        }
    });
}

void QemuRunner::saveState()
{
    if (m_state != VmState::Running && m_state != VmState::Paused)
        return;
    if (m_state == VmState::Paused)
        resume();

    const int nextSeq = m_cfg.snapshotSeq + 1;
    const QString prevSnapshot = m_cfg.hasSavedState ? m_cfg.snapshotName() : QString();

    m_savePending = true;
    m_quitAfterSave = true;
    m_expectStop = true;
    m_cfg.snapshotSeq = nextSeq;
    m_cfg.hasSavedState = true;

    QJsonObject args;
    args.insert(QStringLiteral("command-line"),
                QStringLiteral("savevm %1").arg(m_cfg.snapshotName()));
    sendCommand(QStringLiteral("human-monitor-command"), args);

    // The old snapshot is deleted after QEMU exits (see onProcessFinished).
    if (!prevSnapshot.isEmpty())
        m_snapshotToDelete = prevSnapshot;

    log(tr("Saving state: %1...").arg(m_cfg.snapshotName()));
}

void QemuRunner::deleteSavedState()
{
    if (m_state != VmState::Off && m_state != VmState::Saved)
        return;
    if (m_cfg.snapshotSeq > 0)
        deleteSnapshot(m_cfg.snapshotName());
    m_cfg.hasSavedState = false;
    m_cfg.snapshotSeq = 0;
    emit configUpdated(m_cfg);
    if (m_state == VmState::Saved)
        setState(VmState::Off);
    log(tr("Saved state deleted."));
}

void QemuRunner::restoreSnapshot(const QString &tag)
{
    if (m_state != VmState::Off && m_state != VmState::Saved && m_state != VmState::Error) {
        log(tr("Turn the machine off before restoring a snapshot."));
        return;
    }
    if (tag.isEmpty())
        return;
    if (tag == m_cfg.snapshotName() && m_cfg.hasSavedState) {
        log(tr("Snapshot \"%1\" will be loaded on the next start.").arg(tag));
        return;
    }
    m_cfg.loadSnapshot = tag;
    m_cfg.hasSavedState = false;   // after loading a snapshot the next start boots from disk
    emit configUpdated(m_cfg);
    log(tr("The next start will restore snapshot \"%1\".").arg(tag));
}

void QemuRunner::removeSnapshot(const QString &tag)
{
    if (m_state != VmState::Off && m_state != VmState::Saved && m_state != VmState::Error) {
        log(tr("Turn the machine off before deleting a snapshot."));
        return;
    }
    if (tag.isEmpty())
        return;
    deleteSnapshot(tag);
    if (tag == m_cfg.snapshotName()) {
        m_cfg.hasSavedState = false;
        m_cfg.snapshotSeq = 0;
    }
    if (m_cfg.loadSnapshot == tag)
        m_cfg.loadSnapshot.clear();
    emit configUpdated(m_cfg);
}

void QemuRunner::requestScreenshot()
{
    if (m_state != VmState::Running && m_state != VmState::Paused)
        return;
    if (!m_negotiated || m_screenshotPending)
        return;
    if (m_screenshotPath.isEmpty())
        m_screenshotPath = QDir::tempPath() + QStringLiteral("/barevm-") + m_cfg.id
                           + QStringLiteral(".ppm");
    m_screenshotPending = true;
    QJsonObject args;
    args.insert(QStringLiteral("filename"), m_screenshotPath);
    sendCommand(QStringLiteral("screendump"), args);
}

void QemuRunner::forceKill()
{
    if (m_proc.state() != QProcess::NotRunning) {
        m_expectStop = false;
        // kill() only, without waitForFinished: SIGKILL is immediate, while
        // the synchronous wait (up to 3 s per machine) used to stall
        // closing the main window with several running VMs.
        m_proc.kill();
    }
}

void QemuRunner::tryConnectQmp()
{
    if (m_state != VmState::Starting && m_state != VmState::Running
        && m_state != VmState::Paused)
        return;
    if (qmpConnected(m_qmp))
        return;
#ifdef Q_OS_WIN
    m_qmp.connectToHost(QHostAddress::LocalHost, qmpTcpPort());
#else
    m_qmp.connectToServer(qmpSocketPath());
#endif
}

void QemuRunner::onQmpError()
{
    if (m_state == VmState::Starting && m_qmpRetries < 50) {
        ++m_qmpRetries;
        m_qmpRetryTimer.start(200);
    }
}

void QemuRunner::onQmpConnected()
{
    log(tr("QMP control connected."));
    m_qmpBuf.clear();
    m_greetingSeen = false;
}

void QemuRunner::writeLine(const QByteArray &line)
{
    m_qmp.write(line + '\n');
    m_qmp.flush();
}

static QByteArray encodeCommand(const QString &exec, const QJsonObject &args)
{
    QJsonObject cmd;
    cmd.insert(QStringLiteral("execute"), exec);
    if (!args.isEmpty())
        cmd.insert(QStringLiteral("arguments"), args);
    return QJsonDocument(cmd).toJson(QJsonDocument::Compact);
}

void QemuRunner::sendCommand(const QString &exec, const QJsonObject &args,
                             const std::function<void(const QString &)> &done)
{
    m_pendingCmds.append(PendingCmd{exec, args, done});
    // Until the greeting and capabilities arrive, commands only accumulate.
    if (m_negotiated)
        writeLine(encodeCommand(exec, args));
}

void QemuRunner::hmp(const QString &command,
                     const std::function<void(const QString &)> &done)
{
    if (!m_negotiated) {
        if (done)
            done(QString());
        return;
    }
    QJsonObject args;
    args.insert(QStringLiteral("command-line"), command);
    sendCommand(QStringLiteral("human-monitor-command"), args, done);
}

void QemuRunner::onQmpReadyRead()
{
    m_qmpBuf += m_qmp.readAll();
    int idx;
    while ((idx = m_qmpBuf.indexOf('\n')) >= 0) {
        const QByteArray raw = m_qmpBuf.left(idx);
        m_qmpBuf.remove(0, idx + 1);
        const QByteArray line = raw.trimmed();
        if (line.isEmpty())
            continue;
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (!doc.isObject()) {
            log(QStringLiteral("qmp: ") + QString::fromUtf8(line));
            continue;
        }
        handleQmpObject(doc.object());
    }
}

void QemuRunner::handleQmpObject(const QJsonObject &o)
{
    if (o.contains(QStringLiteral("QMP"))) {
        // The server greeting — ask for capabilities.
        m_greetingSeen = true;
        QJsonObject caps;
        caps.insert(QStringLiteral("execute"), QStringLiteral("qmp_capabilities"));
        writeLine(QJsonDocument(caps).toJson(QJsonDocument::Compact));
        return;
    }
    if (o.contains(QStringLiteral("event")))
        return; // async events (STOP, RESUME, SHUTDOWN...) do not count as replies

    if (o.contains(QStringLiteral("error"))) {
        const QJsonObject err = o.value(QStringLiteral("error")).toObject();
        const QString desc = err.value(QStringLiteral("desc")).toString();
        log(tr("QMP error: %1").arg(desc));
        if (!m_pendingCmds.isEmpty()) {
            const PendingCmd failed = m_pendingCmds.takeFirst();
            if (failed.exec == QLatin1String("screendump"))
                m_screenshotPending = false;
            if (failed.done)
                failed.done(QString());
            if (failed.exec == QLatin1String("human-monitor-command")
                && m_savePending) {
                // Saving failed — roll the state back, the machine keeps running.
                m_savePending = false;
                m_quitAfterSave = false;
                m_expectStop = false;
                m_snapshotToDelete.clear();
                m_cfg.snapshotSeq = qMax(0, m_cfg.snapshotSeq - 1);
                m_cfg.hasSavedState = (m_cfg.snapshotSeq > 0);
                emit configUpdated(m_cfg);
                log(tr("Failed to save the machine state."));
            }
        }
        return;
    }
    if (o.contains(QStringLiteral("return"))) {
        if (!m_negotiated && m_greetingSeen) {
            // Reply to qmp_capabilities: flush the queue of accumulated commands.
            m_negotiated = true;
            m_qmpRetries = 0;
            const auto pending = m_pendingCmds;
            for (const auto &p : pending)
                writeLine(encodeCommand(p.exec, p.args));
            if (m_state == VmState::Starting)
                setState(VmState::Running);
            // One-shot snapshot load: clear the flag after startup,
            // so the next start boots from disk (as in VirtualBox).
            if (!m_cfg.loadSnapshot.isEmpty()) {
                m_cfg.loadSnapshot.clear();
                emit configUpdated(m_cfg);
            }
            return;
        }
        if (m_pendingCmds.isEmpty())
            return;
        const PendingCmd done = m_pendingCmds.takeFirst();
        if (done.done)
            done.done(o.value(QStringLiteral("return")).toString());
        const QString cmd = done.exec;
        if (cmd == QLatin1String("screendump")) {
            m_screenshotPending = false;
            emit screenshotReady(m_screenshotPath);
        } else if (cmd == QLatin1String("human-monitor-command") && m_quitAfterSave) {
            m_quitAfterSave = false;
            m_saveConfirmed = true;
            m_cfg.snapshotContext = makeContext(m_cfg);
            emit configUpdated(m_cfg);
            log(tr("State saved, stopping QEMU..."));
            sendCommand(QStringLiteral("quit"));
        }
    }
}

void QemuRunner::onQmpDisconnected()
{
    if ((m_state == VmState::Running || m_state == VmState::Paused)
        && m_proc.state() == QProcess::Running) {
        log(tr("QMP connection lost, retrying..."));
        m_negotiated = false;
        m_qmpBuf.clear();
        // The replies to whatever was still in flight are gone for good. Drop
        // the queue so it is not replayed (and executed a second time) after the
        // reconnect; roll back a pending "save state" as the failure path does.
        if (!m_pendingCmds.isEmpty()) {
            m_pendingCmds.clear();
            m_screenshotPending = false;
            if (m_savePending) {
                m_savePending = false;
                m_quitAfterSave = false;
                m_expectStop = false;
                m_snapshotToDelete.clear();
                m_cfg.snapshotSeq = qMax(0, m_cfg.snapshotSeq - 1);
                m_cfg.hasSavedState = (m_cfg.snapshotSeq > 0);
                emit configUpdated(m_cfg);
                log(tr("Failed to save the machine state."));
            }
        }
        m_qmpRetryTimer.start(500);
    }
}
