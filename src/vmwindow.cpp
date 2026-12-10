#include "vmwindow.h"

#include "about.h"
#include "icons.h"
#include "vncview.h"

#include <QActionGroup>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <cstdio>
#include <functional>

namespace {

struct ScaleItem {
    const char *label;
    VncView::Scale scale;
};

const ScaleItem kScales[] = {
    {"Auto", VncView::Scale::Auto},
    {"50%", VncView::Scale::Percent50},
    {"75%", VncView::Scale::Percent75},
    {"100%", VncView::Scale::Percent100},
    {"125%", VncView::Scale::Percent125},
    {"150%", VncView::Scale::Percent150},
    {"200%", VncView::Scale::Percent200},
    {"250%", VncView::Scale::Percent250},
};

const struct {
    const char *label;
    const char *data;
} kResolutions[] = {
    {"Auto", "0x0"},
    {"1024×768", "1024x768"},
    {"1280×800", "1280x800"},
    {"1366×768", "1366x768"},
    {"1600×900", "1600x900"},
    {"1920×1080", "1920x1080"},
};

// Quote a string for the QEMU human monitor (HMP), which splits its input on
// whitespace: a path with spaces or quotes must be wrapped and escaped.
QString hmpQuote(const QString &s)
{
    QString out = s;
    out.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    out.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QLatin1Char('"') + out + QLatin1Char('"');
}

} // namespace

VmWindow::VmWindow(QemuRunner *runner, const VmConfig &cfg, QWidget *parent)
    : QMainWindow(parent)
    , m_runner(runner)
    , m_cfg(cfg)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowIcon(Icons::logo());
    setWindowTitle(tr("%1 — Pronin VM BareVM").arg(m_cfg.name));
    resize(960, 640);

    m_view = new VncView(this);
    buildBottomPanel();

    auto *central = new QWidget(this);
    auto *lay = new QVBoxLayout(central);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    lay->addWidget(m_view, 1);
    lay->addWidget(m_panel, 0);
    setCentralWidget(central);

    buildMenus();
    buildToolBar();

    connect(m_view, &VncView::frameUpdated, this, [this]() { ++m_frames; });
    connect(m_view, &VncView::serverDisconnected, this, [this]() {
        m_fpsLabel->setText(tr("no connection"));
    });
    connect(m_view, &VncView::logMessage, this,
            [this](const QString &line) { emit logMessage(line); });
    // A startup port conflict makes the runner pick a different VNC port and
    // restart QEMU; follow it with the viewer.
    connect(m_runner, &QemuRunner::vncPortChanged, this, [this](int port) {
        emit logMessage(tr("VNC port changed to %1 — reconnecting…").arg(port));
        m_view->connectToServer(QStringLiteral("127.0.0.1"), quint16(port));
    });

    m_stateTimer = new QTimer(this);
    m_stateTimer->setInterval(400);
    connect(m_stateTimer, &QTimer::timeout, this, &VmWindow::syncState);
    m_stateTimer->start();

    // "Transparency" healing: periodic forced screen repaints,
    // so the compositor receives damage even while the guest idles.
    // It only runs for the first seconds after the window is shown/activated —
    // constant repainting is unnecessary and loads the WSLg compositor.
    m_healTimer = new QTimer(this);
    m_healTimer->setInterval(1000);
    connect(m_healTimer, &QTimer::timeout, this, [this]() {
        if (QDateTime::currentMSecsSinceEpoch() > m_healUntil) {
            m_healTimer->stop();
            return;
        }
        if (m_view && isVisible())
            m_view->repaint();
    });

    m_diskTimer = new QTimer(this);
    m_diskTimer->setInterval(3000);
    connect(m_diskTimer, &QTimer::timeout, this, &VmWindow::refreshDiskInfo);

    syncState();
}

void VmWindow::attach()
{
#ifdef Q_OS_LINUX
    // Wayland offers no way for a plain widget to grab input, so the mouse
    // cannot be captured and a relative (PS/2) pointer will drift. BareVM
    // normally forces XWayland (see main.cpp); this only triggers when the
    // user overrode the backend or the xcb plugin is unavailable.
    if (QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) {
        emit logMessage(tr("Running on Wayland: input capture is unavailable. "
                           "Start Pronin VM BareVM under X11/XWayland "
                           "(unset QT_QPA_PLATFORM) to grab the mouse and keyboard."));
    }
#endif

    const quint16 port = quint16(m_runner->vncPort());
    emit logMessage(tr("VM window \"%1\": connecting to the VNC screen (port %2)…")
                        .arg(m_cfg.name)
                        .arg(port));
    m_view->connectToServer(QStringLiteral("127.0.0.1"), port);
    QTimer::singleShot(800, this, &VmWindow::refreshDiskInfo);
    // Poll as well: an image can be inserted/ejected externally (from another
    // window), so the panel must notice it. Previously the timer was created
    // but never started — the panel lagged behind.
    if (!m_diskTimer->isActive())
        m_diskTimer->start();
}

void VmWindow::setConfig(const VmConfig &cfg)
{
    m_cfg = cfg;
    setWindowTitle(tr("%1 — Pronin VM BareVM").arg(m_cfg.name));
    // Reflect the resolution field without re-emitting a change.
    if (m_resCombo) {
        const QString cur =
            QStringLiteral("%1x%2").arg(m_cfg.screenW).arg(m_cfg.screenH);
        int idx = m_cfg.screenW == 0 ? 0 : m_resCombo->findData(cur);
        if (idx < 0)
            idx = 0;
        const QSignalBlocker block(m_resCombo);
        m_resCombo->setCurrentIndex(idx);
    }
}

void VmWindow::prepareShutdown()
{
    m_shuttingDown = true;
    close();
}

void VmWindow::scheduleHealRepaints()
{
    if (!m_view)
        return;
    for (int delay : {0, 80, 250, 600, 1200})
        QTimer::singleShot(delay, m_view, [v = m_view]() { v->repaint(); });
    m_healUntil = QDateTime::currentMSecsSinceEpoch() + 6000;
    if (!m_healTimer->isActive())
        m_healTimer->start();
}

void VmWindow::showEvent(QShowEvent *event)
{
    QMainWindow::showEvent(event);
    scheduleHealRepaints();
}

void VmWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    // On window activation — only a forced repaint (healing the
    // "transparency" artifact of the WSLg compositor).
    //
    // There used to be an unconditional setInputGrab(true) here whenever
    // inputGrabConfirmed was set. The VNC widget's grabKeyboard()/grabMouse()
    // captured the WHOLE window's input: menus (File/Machine/…) would not open,
    // toolbar buttons would not press, the window could not be dragged, and the
    // closing dialog got neither the mouse nor the keyboard — hence the
    // multi-second "hang" on close. The grab is enabled only explicitly:
    // by clicking the screen or the "Devices → Grab Input" menu item.
    // On Alt+Tab it is simply released, as documented in the README.
    if (event->type() == QEvent::ActivationChange)
        scheduleHealRepaints();
}

void VmWindow::closeEvent(QCloseEvent *event)
{
    // Application shutdown: do not prompt (MainWindow kills the machines).
    if (m_shuttingDown) {
        if (m_stateTimer)
            m_stateTimer->stop();
        if (m_diskTimer)
            m_diskTimer->stop();
        if (m_healTimer)
            m_healTimer->stop();
        if (m_view)
            m_view->disconnectFromServer();
        QMainWindow::closeEvent(event);
        return;
    }

    const VmState st = m_runner->state();
    if (st == VmState::Running || st == VmState::Paused) {
        // The dialog must receive input: the VNC widget's grabKeyboard()/grabMouse()
        // would otherwise capture it entirely and the dialog buttons
        // would not react (it looks like a "hung" window close).
        const bool grabWasOn = m_view && m_view->inputGrabbed();
        if (grabWasOn)
            m_view->setInputGrab(false);
        // The machine is running — ask what to do (as in VirtualBox)
        QMessageBox box(this);
        box.setWindowTitle(tr("Close VM window"));
        box.setIcon(QMessageBox::Question);
        box.setText(tr("Machine \"%1\" is still running. What do you want to do?")
                        .arg(m_cfg.name));
        box.setInformativeText(
            tr("\"ACPI Shutdown\" — politely shut down the guest (ACPI).\n"
               "\"Force\" — stop QEMU immediately.\n"
               "\"Keep running\" — close only the window; you can reopen the "
               "screen later with the \"Start\" button."));
        auto *acpiBtn = box.addButton(tr("ACPI Shutdown"),
                                      QMessageBox::AcceptRole);
        auto *killBtn = box.addButton(tr("Force Power Off"),
                                      QMessageBox::DestructiveRole);
        auto *rebootBtn = box.addButton(tr("Reset"),
                                        QMessageBox::ActionRole);
        auto *keepBtn = box.addButton(tr("Keep Running"),
                                      QMessageBox::RejectRole);
        Q_UNUSED(keepBtn);   // the branches below close the window, the machine keeps running
        box.addButton(QMessageBox::Cancel);
        box.exec();

        const auto *clicked = qobject_cast<QPushButton *>(box.clickedButton());
        if (!clicked || clicked == box.button(QMessageBox::Cancel)) {
            if (grabWasOn)
                m_view->setInputGrab(true);   // restore the grab, the window stays open
            event->ignore();
            return;
        }
        if (clicked == acpiBtn) {
            m_runner->powerOff();
            if (grabWasOn)
                m_view->setInputGrab(true);
            event->ignore();   // the window closes itself once the machine stops
            return;
        }
        if (clicked == killBtn) {
            m_runner->forceKill();
            event->ignore();
            return;
        }
        if (clicked == rebootBtn) {
            m_runner->reset();
            if (grabWasOn)
                m_view->setInputGrab(true);
            event->ignore();   // the window stays, the machine reboots
            return;
        }
        // keepBtn: close the window, the machine keeps running
    }

    m_stateTimer->stop();
    m_diskTimer->stop();
    m_healTimer->stop();
    m_view->disconnectFromServer();
    QMainWindow::closeEvent(event);
}

void VmWindow::buildMenus()
{
    QMenu *mFile = menuBar()->addMenu(tr("File"));
    QAction *aSettings = mFile->addAction(Icons::settings(), tr("Machine Settings…"));
    aSettings->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    connect(aSettings, &QAction::triggered, this,
            [this]() { emit requestSettings(m_cfg.id); });

    QAction *aCmd = mFile->addAction(tr("Show QEMU Command…"));
    connect(aCmd, &QAction::triggered, this,
            [this]() { emit requestCommand(m_cfg.id); });

    QAction *aLog = mFile->addAction(tr("Pronin VM BareVM Log…"));
    connect(aLog, &QAction::triggered, this, [this]() { emit requestLog(); });

    mFile->addSeparator();
    QAction *aClose = mFile->addAction(tr("Close Window"));
    aClose->setShortcut(QKeySequence::Close);
    connect(aClose, &QAction::triggered, this, &VmWindow::close);

    QMenu *mMachine = menuBar()->addMenu(tr("Machine"));
    m_actPause = new QAction(Icons::pause(), tr("Pause"), this);
    connect(m_actPause, &QAction::triggered, this, &VmWindow::onPauseResume);
    m_actReset = new QAction(Icons::reset(), tr("Reset"), this);
    connect(m_actReset, &QAction::triggered, this, &VmWindow::onReset);
    m_actSave = new QAction(Icons::saveState(), tr("Save State"), this);
    connect(m_actSave, &QAction::triggered, this, &VmWindow::onSaveState);
    m_actStop = new QAction(Icons::stop(), tr("Power Off"), this);
    connect(m_actStop, &QAction::triggered, this, &VmWindow::onStop);
    mMachine->addAction(m_actPause);
    mMachine->addAction(m_actReset);
    mMachine->addAction(m_actSave);
    mMachine->addAction(m_actStop);

    QMenu *mView = menuBar()->addMenu(tr("View"));
    auto *scaleGroup = new QActionGroup(this);
    scaleGroup->setExclusive(true);
    for (const auto &s : kScales) {
        QAction *a = mView->addAction(QString::fromUtf8(s.label));
        a->setCheckable(true);
        a->setData(int(s.scale));
        scaleGroup->addAction(a);
        if (s.scale == m_view->scale())
            a->setChecked(true);
        connect(a, &QAction::triggered, this, [this, s]() {
            m_view->setScale(s.scale);
            const int idx = m_scaleCombo->findData(int(s.scale));
            if (idx >= 0 && m_scaleCombo->currentIndex() != idx)
                m_scaleCombo->setCurrentIndex(idx);
        });
    }
    mView->addSeparator();
    m_actFull = mView->addAction(tr("Full Screen"));
    m_actFull->setCheckable(true);
    m_actFull->setShortcut(QKeySequence(Qt::Key_F11));
    connect(m_actFull, &QAction::toggled, this, [this](bool on) {
        if (on)
            showFullScreen();
        else
            showNormal();
    });

    QMenu *mDev = menuBar()->addMenu(tr("Devices"));
    m_actGrab = new QAction(tr("Grab Input (mouse and keyboard)"), this);
    m_actGrab->setCheckable(true);
    connect(m_actGrab, &QAction::toggled, this,
            [this](bool on) { m_view->setInputGrab(on); });
    connect(m_view, &VncView::inputGrabChanged, this, [this](bool grabbed) {
        if (m_actGrab->isChecked() != grabbed)
            m_actGrab->setChecked(grabbed);   // setInputGrab inside is a no-op
    });
    mDev->addAction(m_actGrab);
    mDev->addSeparator();

    QAction *aEject = mDev->addAction(tr("Eject Optical Disk"));
    connect(aEject, &QAction::triggered, this, &VmWindow::onEjectIso);
    QAction *aInsert = mDev->addAction(tr("Choose Optical Disk Image…"));
    connect(aInsert, &QAction::triggered, this, &VmWindow::onInsertIso);
    mDev->addSeparator();
    QAction *aCad = mDev->addAction(tr("Send Ctrl+Alt+Del"));
    connect(aCad, &QAction::triggered, this, &VmWindow::onCtrlAltDel);
    QAction *aShot = mDev->addAction(tr("Save Screen Snapshot…"));
    connect(aShot, &QAction::triggered, this, &VmWindow::onSaveScreenshot);

    QMenu *mHelp = menuBar()->addMenu(tr("Help"));
    mHelp->addAction(aLog);
    QAction *aAbout = mHelp->addAction(tr("About"));
    connect(aAbout, &QAction::triggered, this, [this]() { aboutBareVM(this); });
}

void VmWindow::buildToolBar()
{
    QToolBar *tb = addToolBar(tr("Controls"));
    tb->setMovable(false);
    tb->setFloatable(false);
    tb->setIconSize(QSize(20, 20));
    tb->setToolButtonStyle(Qt::ToolButtonIconOnly);
    tb->addAction(m_actPause);
    tb->addAction(m_actReset);
    tb->addAction(m_actSave);
    tb->addAction(m_actStop);
    tb->addSeparator();

    auto *cadBtn = new QToolButton(tb);
    cadBtn->setText(tr("Ctrl+Alt+Del"));
    cadBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    connect(cadBtn, &QToolButton::clicked, this, &VmWindow::onCtrlAltDel);
    tb->addWidget(cadBtn);

    auto *spacer = new QWidget(tb);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    tb->addWidget(spacer);

    m_stateLabel = new QLabel(tb);
    m_stateLabel->setText(tr("Starting…"));
    tb->addWidget(m_stateLabel);
}

void VmWindow::buildBottomPanel()
{
    auto *panel = new QWidget(this);
    panel->setObjectName(QStringLiteral("vmPanel"));
    panel->setStyleSheet(QStringLiteral(
        "QWidget#vmPanel { background: #f6f8fa; border-top: 1px solid #d0d7de; }"
        "QWidget#vmPanel QLabel { background: transparent; }"));

    auto *lay = new QHBoxLayout(panel);
    lay->setContentsMargins(8, 4, 8, 4);
    lay->setSpacing(6);

    lay->addWidget(new QLabel(tr("Resolution:"), panel));
    m_resCombo = new QComboBox(panel);
    m_resCombo->setObjectName(QStringLiteral("resCombo"));
    for (const auto &r : kResolutions)
        m_resCombo->addItem(QString::fromUtf8(r.label), QString::fromUtf8(r.data));
    {
        const QString cur = QStringLiteral("%1x%2").arg(m_cfg.screenW).arg(m_cfg.screenH);
        int idx = m_resCombo->findData(cur);
        if (m_cfg.screenW == 0)
            idx = 0;
        m_resCombo->setCurrentIndex(idx < 0 ? 0 : idx);
    }
    m_resCombo->setToolTip(
        tr("Guest screen resolution. Applied on the next machine start."));
    connect(m_resCombo, &QComboBox::currentIndexChanged, this,
            &VmWindow::onResolutionChanged);
    lay->addWidget(m_resCombo);

    lay->addWidget(new QLabel(tr("Scale:"), panel));
    m_scaleCombo = new QComboBox(panel);
    m_scaleCombo->setObjectName(QStringLiteral("scaleCombo"));
    for (const auto &s : kScales)
        m_scaleCombo->addItem(QString::fromUtf8(s.label), int(s.scale));
    m_scaleCombo->setCurrentIndex(0);
    m_scaleCombo->setToolTip(tr("Screen display scale (applies immediately)."));
    connect(m_scaleCombo, &QComboBox::currentIndexChanged, this,
            &VmWindow::onScaleChanged);
    lay->addWidget(m_scaleCombo);

    auto *sep1 = new QFrame(panel);
    sep1->setFrameShape(QFrame::VLine);
    sep1->setFrameShadow(QFrame::Sunken);
    lay->addWidget(sep1);

    lay->addWidget(new QLabel(tr("Optical drive:"), panel));
    m_isoLabel = new QLabel(tr("…"), panel);
    m_isoLabel->setObjectName(QStringLiteral("isoLabel"));
    m_isoLabel->setMinimumWidth(140);
    m_isoLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    lay->addWidget(m_isoLabel, 1);

    m_ejectBtn = new QPushButton(tr("Eject"), panel);
    m_ejectBtn->setObjectName(QStringLiteral("ejectBtn"));
    connect(m_ejectBtn, &QPushButton::clicked, this, &VmWindow::onEjectIso);
    lay->addWidget(m_ejectBtn);

    m_insertBtn = new QPushButton(tr("Insert…"), panel);
    m_insertBtn->setObjectName(QStringLiteral("insertBtn"));
    connect(m_insertBtn, &QPushButton::clicked, this, &VmWindow::onInsertIso);
    lay->addWidget(m_insertBtn);

    auto *sep2 = new QFrame(panel);
    sep2->setFrameShape(QFrame::VLine);
    sep2->setFrameShadow(QFrame::Sunken);
    lay->addWidget(sep2);

    m_fpsLabel = new QLabel(QStringLiteral("—"), panel);
    lay->addWidget(m_fpsLabel);

    m_panel = panel;
}

void VmWindow::syncState()
{
    const VmState st = m_runner->state();
    if (st == VmState::Off || st == VmState::Saved || st == VmState::Error) {
        close();
        return;
    }

    const bool active = st == VmState::Running || st == VmState::Paused;
    m_actPause->setEnabled(active);
    const bool paused = st == VmState::Paused;
    m_actPause->setText(paused ? tr("Resume") : tr("Pause"));
    m_actPause->setIcon(paused ? Icons::start() : Icons::pause());
    m_actSave->setEnabled(active);
    m_actReset->setEnabled(active);
    m_actStop->setEnabled(active || st == VmState::Stopping);

    m_stateLabel->setPixmap(Icons::vmState(st).pixmap(16, 16));
    m_stateLabel->setText(QStringLiteral(" ") + vmStateName(st));
    setWindowTitle(tr("%1 [%2] — Pronin VM BareVM").arg(m_cfg.name, vmStateName(st)));

    m_fps = int(m_frames / 0.4 + 0.5);
    m_frames = 0;
    const QSize fb = m_view->framebufferSize();
    m_fpsLabel->setText(tr("%1×%2   %3 fps   %4")
                            .arg(fb.width())
                            .arg(fb.height())
                            .arg(m_fps)
                            .arg((m_cfg.useKvm && QemuRunner::hardwareAccelAvailable())
                                     ? QemuRunner::hardwareAccelName().toUpper()
                                     : QStringLiteral("TCG"))
                        + (m_view->inputGrabbed()
                               ? tr("   |   input: grabbed (Right Ctrl to release)")
                               : QString()));
}

void VmWindow::refreshActions()
{
    syncState();
}

void VmWindow::onPauseResume()
{
    m_runner->togglePause();
    syncState();
}

void VmWindow::onReset()
{
    m_runner->reset();
    syncState();
}

void VmWindow::onSaveState()
{
    m_runner->saveState();   // the window closes when the state becomes Saved
}

void VmWindow::onStop()
{
    m_runner->powerOff();
    syncState();
}

void VmWindow::onResolutionChanged(int index)
{
    const QStringList p = m_resCombo->itemData(index).toString().split(QLatin1Char('x'));
    m_cfg.screenW = p.value(0).toInt();
    m_cfg.screenH = p.value(1).toInt();
    emit configChanged(m_cfg);
    emit logMessage(tr("Screen resolution \"%1\" set — it will be applied on the next machine restart.")
                        .arg(m_resCombo->itemText(index)));
}

void VmWindow::onScaleChanged(int index)
{
    m_view->setScale(static_cast<VncView::Scale>(m_scaleCombo->itemData(index).toInt()));
}

void VmWindow::onCtrlAltDel()
{
    m_view->setFocus(Qt::OtherFocusReason);
    m_view->sendCtrlAltDel();
}

void VmWindow::onSaveScreenshot()
{
    const QImage fb = m_view->framebuffer();
    if (fb.isNull()) {
        QMessageBox::information(this, tr("Screen Snapshot"),
                                 tr("The machine screen is not connected yet."));
        return;
    }
    const QString path = QFileDialog::getSaveFileName(
        this, tr("Save Screen Snapshot"),
        QDir::homePath() + QLatin1Char('/') + m_cfg.name + QStringLiteral("-screen.png"),
        tr("PNG images (*.png)"));
    if (path.isEmpty())
        return;
    if (fb.save(path))
        emit logMessage(tr("Screen snapshot saved: %1").arg(path));
    else
        QMessageBox::warning(this, tr("Screen Snapshot"), tr("Failed to save the file."));
}

void VmWindow::refreshDiskInfo()
{
    if (m_runner->state() != VmState::Running && m_runner->state() != VmState::Paused)
        return;

    m_runner->hmp(QStringLiteral("info block"), [this](const QString &out) {
        if (out.isEmpty())
            return;

        QString dev;
        QString path;
        bool inserted = false;
        const QStringList lines = out.split(QLatin1Char('\n'));
        for (const QString &raw : lines) {
            if (raw.startsWith(QLatin1Char(' ')) || raw.startsWith(QLatin1Char('\t')))
                continue;
            const int colon = raw.indexOf(QLatin1Char(':'));
            if (colon <= 0)
                continue;
            const QString name = raw.left(colon).trimmed()
                                     .section(QLatin1Char(' '), 0, 0);
            if (!name.contains(QLatin1String("cd"), Qt::CaseInsensitive))
                continue;
            const QString value = raw.mid(colon + 1).trimmed();
            dev = name;
            if (value.contains(QLatin1Char('['))) {
                inserted = false;
            } else {
                inserted = true;
                path = value.section(QStringLiteral(" ("), 0, 0);
            }
            break;
        }
        if (dev.isEmpty()) {
            m_isoLabel->setText(tr("no drive"));
            m_ejectBtn->setEnabled(false);
            m_insertBtn->setEnabled(false);
            return;
        }

        m_cdDevice = dev;
        m_isoLabel->setText(inserted ? QFileInfo(path).fileName() : tr("no image"));
        m_isoLabel->setToolTip(inserted ? path : tr("No image inserted"));
        m_ejectBtn->setEnabled(inserted);
        m_insertBtn->setEnabled(true);

        const QString want = inserted ? path : QString();
        if (m_cfg.isoPath != want) {
            m_cfg.isoPath = want;
            emit configChanged(m_cfg);
        }
    });
}

void VmWindow::onEjectIso()
{
    if (m_cdDevice.isEmpty()) {
        refreshDiskInfo();
        return;
    }
    emit logMessage(tr("Ejecting optical disk %1…").arg(m_cdDevice));
    m_runner->hmp(QStringLiteral("eject %1").arg(hmpQuote(m_cdDevice)));
    QTimer::singleShot(400, this, &VmWindow::refreshDiskInfo);
}

void VmWindow::onInsertIso()
{
    if (m_cdDevice.isEmpty()) {
        refreshDiskInfo();
        return;
    }
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Choose an optical disk image"), QString(),
        tr("Disk images (*.iso *.img);;All files (*)"));
    if (path.isEmpty())
        return;

    emit logMessage(tr("Inserting image %1 into drive %2…").arg(path, m_cdDevice));
    m_runner->hmp(QStringLiteral("change %1 %2").arg(hmpQuote(m_cdDevice), hmpQuote(path)));
    QTimer::singleShot(400, this, &VmWindow::refreshDiskInfo);
}
