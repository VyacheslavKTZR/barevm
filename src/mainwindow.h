#pragma once

#include "vmconfig.h"

#include <QHash>
#include <QFile>
#include <QMainWindow>
#include <QPointer>
#include <QStringList>

class DetailsPane;
class PreviewWidget;
class QemuRunner;
class QLabel;
class QAction;
class QListWidget;
class QPushButton;
class QTimer;
class QProcess;
class VmCatalog;
class VmListWidget;
class VmWindow;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    void buildUi();
    void buildMenusAndToolbar();
    void buildStatusBar();

    VmConfig *currentVm();
    QString currentId() const;
    QemuRunner *runnerFor(const QString &id);
    void openVmWindow(const QString &vmId, QemuRunner *runner);
    void selectVm(const QString &vmId);
    VmState stateOf(const VmConfig &cfg) const;

    void rebuildList();
    void refreshAll();
    void refreshDetails();
    void refreshPreview();
    void refreshActions();
    void refreshSnapshots();
    void fillSnapshots(const QString &output, const QString &error);
    void updateSnapButtons();
    void restoreSelectedSnapshot();
    void deleteSelectedSnapshot();
    static QString pendingLoadTag(const VmConfig &cfg);
    bool confirmSnapshotLoad(VmConfig *cfg, const QString &tag);

    void appendLog(const QString &line);
    void onScreenshot(const QString &vmId, const QString &path);
    // Warns that QEMU (the actual emulator) is missing. notify shows the
    // explanation dialog, and a success note after a previously failed check.
    void checkQemuPresence(bool notify);

    void createVm();
    void configureVm();
    void deleteVm();
    void startVm(bool headless);
    void togglePause();
    void resetVm();
    void shutdownVm();
    void saveVm();
    void showLogDialog();
    void showCommand();
    void showSerialConsole();
    void showAbout();

    VmCatalog *m_catalog = nullptr;
    VmListWidget *m_list = nullptr;
    DetailsPane *m_details = nullptr;
    PreviewWidget *m_preview = nullptr;
    QListWidget *m_snapList = nullptr;
    QPushButton *m_snapCreateBtn = nullptr;
    QPushButton *m_snapRestoreBtn = nullptr;
    QPushButton *m_snapDeleteBtn = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_qemuWarning = nullptr;
    QPushButton *m_qemuRetryBtn = nullptr;
    bool m_qemuMissing = false;
    QTimer *m_previewTimer = nullptr;

    QHash<QString, QemuRunner *> m_runners;
    QHash<QString, QPointer<VmWindow>> m_vmWindows;
    QStringList m_log;
    int m_snapGen = 0;            // qemu-img request generation (race guard)
    QString m_snapFilledFor;
    QFile m_logFile;
    QProcess *m_snapProc = nullptr;
    int m_snapRetry = 0;            // retries while the image is locked
    QString m_snapRetryFor;

    QAction *m_actCreate = nullptr;
    QAction *m_actSettings = nullptr;
    QAction *m_actStart = nullptr;
    QAction *m_actStartHeadless = nullptr;
    QAction *m_actPause = nullptr;
    QAction *m_actSaveState = nullptr;
    QAction *m_actReset = nullptr;
    QAction *m_actStop = nullptr;
    QAction *m_actDelete = nullptr;
    QAction *m_actLog = nullptr;
    QAction *m_actShowCmd = nullptr;
    QAction *m_actSerial = nullptr;
};
