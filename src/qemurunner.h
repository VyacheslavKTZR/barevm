#pragma once

#include "vmconfig.h"

#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QStringList>
#include <QTimer>

#include <functional>

// QMP talks over a unix socket on Linux/macOS and over a loopback TCP port on
// Windows (QEMU there has no unix-socket support). Both classes expose the
// same connect/read/write API used by QemuRunner.
#ifdef Q_OS_WIN
#include <QTcpSocket>
using QmpSocket = QTcpSocket;
#else
#include <QLocalSocket>
using QmpSocket = QLocalSocket;
#endif

// Starting and controlling one virtual machine via QEMU + QMP.
class QemuRunner : public QObject {
    Q_OBJECT
public:
    explicit QemuRunner(const VmConfig &cfg, QObject *parent = nullptr);
    ~QemuRunner() override;

    const VmConfig &config() const { return m_cfg; }
    void updateConfig(const VmConfig &cfg);   // only while the machine is off
    VmState state() const { return m_state; }
    // QEMU monitor command (HMP); done is called with the reply text
    void hmp(const QString &command,
             const std::function<void(const QString &)> &done = {});
    QString lastError() const { return m_lastError; }
    QString qmpSocketPath() const;   // unix socket path (empty on Windows)
    QStringList buildArgs(bool headless);
    int vncPort() const { return m_vncPort; }          // actual VNC port
    // Whether we open our own screen window (instead of QEMU's)
    bool opensOwnWindow(bool headless) const;

    // Hardware virtualization: KVM on Linux, WHPX on Windows, HVF on macOS.
    static bool hardwareAccelAvailable();
    static QString hardwareAccelName();   // "kvm" | "whpx" | "hvf" | "" (TCG only)
    static bool isLegacyGuest(const VmConfig &c);   // Windows <= XP, DOS, TempleOS
    static bool hasVirtioDrivers(const VmConfig &c); // Linux and BSD ship virtio
    static bool isTempleOS(const VmConfig &c);       // PC speaker is its only sound
    static bool isDos(const VmConfig &c);
    static bool needsUefi(const VmConfig &c);        // Darwin/XNU boots via UEFI only
    static QString resolveAudioController(const VmConfig &c);
    static QString resolveCpuModel(const VmConfig &c, bool hwAccel);
    static QString resolveAudioDriver(const VmConfig &c);
    // Settings that affect saved-state compatibility
    static QString makeContext(const VmConfig &c);
    static QString serialLogPath(const QString &vmId);
    static QString efiVarsPath(const QString &vmId);   // per-machine UEFI NVRAM file
    static QString effectiveVga(const VmConfig &c);      // resolves "auto"
    static bool deviceSupported(const QString &device);  // QEMU -device help lookup

public slots:
    void start(bool headless);
    void pause();
    void resume();
    void togglePause();
    void reset();
    void powerOff();
    void saveState();
    void deleteSavedState();   // delete the saved state (machine is off)
    void restoreSnapshot(const QString &tag);
    void removeSnapshot(const QString &tag);
    void requestScreenshot();
    void forceKill();

signals:
    void stateChanged(VmState state);
    void logMessage(const QString &line);
    void screenshotReady(const QString &filePath);
    void configUpdated(VmConfig cfg);   // saved states etc. changed
    void startupFailed(const QString &reason);  // QEMU died during startup
    void vncPortChanged(int port);   // a port conflict forced a retry on a new port

private slots:
    void onProcessStarted();
    void onProcessFinished(int exitCode, QProcess::ExitStatus status);
    void onProcessError(QProcess::ProcessError error);
    void onStderrReady();
    void onQmpConnected();
    void onQmpReadyRead();
    void onQmpDisconnected();
    void onQmpError();
    void tryConnectQmp();

private:
    struct PendingCmd {
        QString exec;
        QJsonObject args;
        std::function<void(const QString &)> done;
    };

    void setState(VmState s);
    int effectiveVncPort();      // free VNC port (skipping taken ones)
    quint16 qmpTcpPort();        // free loopback port for QMP (Windows)
    void sendCommand(const QString &exec, const QJsonObject &args = QJsonObject(),
                     const std::function<void(const QString &)> &done = {});
    void writeLine(const QByteArray &line);
    void handleQmpObject(const QJsonObject &o);
    bool ensureDisk(bool *deferred = nullptr);
    void launchQemu();          // launch qemu-system-x86_64 (asynchronously)
    void removeStaleSocket();
    void deleteSnapshot(const QString &name);
    void log(const QString &line);

    VmConfig m_cfg;
    QProcess m_proc;
    QmpSocket m_qmp;
    QTimer m_qmpRetryTimer;

    VmState m_state = VmState::Off;
    QByteArray m_qmpBuf;
    bool m_negotiated = false;
    bool m_greetingSeen = false;
    bool m_headless = false;
    bool m_quitAfterSave = false;
    bool m_saveConfirmed = false;
    bool m_expectStop = false;
    bool m_screenshotPending = false;
    bool m_savePending = false;
    int m_qmpRetries = 0;
    int m_portRetries = 0;    // VNC/QMP bind conflicts retried at startup
    QString m_lastError;
    QString m_startupError;   // stderr accumulated before full startup
    int m_vncPort = 0;        // actual VNC port of the current run
    quint16 m_qmpPort = 0;    // QMP TCP port of the current run (Windows)
    QString m_screenshotPath;
    QString m_snapshotToDelete;   // old snapshot deleted after QEMU exits
    QList<PendingCmd> m_pendingCmds;
};
