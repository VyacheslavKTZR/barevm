#pragma once

#include "qemurunner.h"
#include "vmconfig.h"

#include <QMainWindow>

class QComboBox;
class QLabel;
class QPushButton;
class QTimer;
class VncView;

// VM window: the screen is drawn by our VNC widget,
// menus and a toolbar on top, resolution/scale/disk controls at the bottom.
class VmWindow : public QMainWindow {
    Q_OBJECT
public:
    VmWindow(QemuRunner *runner, const VmConfig &cfg, QWidget *parent = nullptr);

    void attach();

    // Keep the window's copy of the configuration in sync after the settings
    // dialog changed it (e.g. opened from this window while the machine runs).
    void setConfig(const VmConfig &cfg);
    // Close without the "machine is still running" prompt (application exit).
    void prepareShutdown();

signals:
    void configChanged(VmConfig cfg);
    void requestSettings(const QString &vmId);
    void requestCommand(const QString &vmId);
    void requestLog();
    void logMessage(const QString &line);

protected:
    void closeEvent(QCloseEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    // Forced repaint series: under WSLg the first frame may be lost before
    // the window surfaces, and while the guest idles (0 fps) no damage is
    // sent, leaving pixels of whatever window was beneath us.
    void scheduleHealRepaints();

private slots:
    void syncState();
    void onPauseResume();
    void onReset();
    void onSaveState();
    void onStop();
    void onResolutionChanged(int index);
    void onScaleChanged(int index);
    void onEjectIso();
    void onInsertIso();
    void onCtrlAltDel();
    void onSaveScreenshot();
    void refreshDiskInfo();

private:
    void buildMenus();
    void buildToolBar();
    void buildBottomPanel();
    void refreshActions();

    QemuRunner *m_runner = nullptr;
    VmConfig m_cfg;
    VncView *m_view = nullptr;
    QTimer *m_stateTimer = nullptr;
    QTimer *m_diskTimer = nullptr;

    QLabel *m_stateLabel = nullptr;
    QLabel *m_fpsLabel = nullptr;
    QLabel *m_isoLabel = nullptr;
    QWidget *m_panel = nullptr;
    QTimer *m_healTimer = nullptr;
    qint64 m_healUntil = 0;   // until when to keep healing with repaints
    QComboBox *m_resCombo = nullptr;
    QComboBox *m_scaleCombo = nullptr;
    QPushButton *m_ejectBtn = nullptr;
    QPushButton *m_insertBtn = nullptr;

    QAction *m_actPause = nullptr;
    QAction *m_actReset = nullptr;
    QAction *m_actSave = nullptr;
    QAction *m_actStop = nullptr;
    QAction *m_actFull = nullptr;
    QAction *m_actGrab = nullptr;

    QString m_cdDevice;      // "ide1-cd0" — learned from info block
    int m_frames = 0;
    int m_fps = 0;
    bool m_shuttingDown = false;   // closing because the app is quitting
};
