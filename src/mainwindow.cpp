#include "mainwindow.h"

#include "about.h"
#include "createdialog.h"
#include "detailspane.h"
#include "icons.h"
#include "previewwidget.h"
#include "qemurunner.h"
#include "settingsdialog.h"
#include "vmcatalog.h"
#include "vmlistwidget.h"
#include "vmwindow.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDateTime>
#include <QElapsedTimer>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFile>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSplitter>
#include <QStatusBar>
#include <QStandardPaths>
#include <QTextCursor>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <utility>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setWindowIcon(Icons::logo());
    setWindowTitle(tr("Pronin VM BareVM"));
    resize(1060, 760);

    m_catalog = new VmCatalog(this);
    m_catalog->load();
    connect(m_catalog, &VmCatalog::changed, this, &MainWindow::rebuildList);

    buildMenusAndToolbar();
    buildUi();
    buildStatusBar();

    m_previewTimer = new QTimer(this);
    connect(m_previewTimer, &QTimer::timeout, this, [this]() {
        VmConfig *c = currentVm();
        if (!c)
            return;
        QemuRunner *r = m_runners.value(c->id, nullptr);
        if (r && (r->state() == VmState::Running || r->state() == VmState::Paused))
            r->requestScreenshot();
    });
    m_previewTimer->start(1500);

    rebuildList();

    const QString accel = QemuRunner::hardwareAccelName();
    if (!accel.isEmpty()) {
        appendLog(tr("Hardware virtualization available: %1.").arg(accel.toUpper()));
    } else {
#if defined(Q_OS_WIN)
        appendLog(tr("Hardware virtualization is unavailable — falling back to TCG "
                     "software emulation. Enable the \"Windows Hypervisor Platform\" "
                     "feature for WHPX acceleration."));
#elif defined(Q_OS_MACOS)
        appendLog(tr("Hardware virtualization is unavailable — falling back to TCG "
                     "software emulation."));
#else
        appendLog(tr("/dev/kvm is unavailable — falling back to TCG software emulation. "
                     "If your CPU supports virtualization: "
                     "sudo usermod -aG kvm $USER (then log in again)."));
#endif
    }
    appendLog(tr("Qt platform: %1").arg(QGuiApplication::platformName()));
    appendLog(tr("QEMU: %1")
                  .arg(QStandardPaths::findExecutable(QStringLiteral("qemu-system-x86_64"))
                           .isEmpty()
                       ? tr("not found in PATH")
                       : QStandardPaths::findExecutable(QStringLiteral("qemu-system-x86_64"))));

    // Run after the window is visible, so the warning is not shown before the
    // main window itself.
    QTimer::singleShot(0, this, [this]() { checkQemuPresence(true); });
}

void MainWindow::checkQemuPresence(bool notify)
{
    const QString qemu =
        QStandardPaths::findExecutable(QStringLiteral("qemu-system-x86_64"));
    const bool present = !qemu.isEmpty();
    const bool wasMissing = m_qemuMissing;
    m_qemuMissing = !present;

    if (m_qemuWarning)
        m_qemuWarning->setVisible(!present);
    if (m_qemuRetryBtn)
        m_qemuRetryBtn->setVisible(!present);

    // "Start" stays disabled while QEMU is missing, so refresh its state.
    refreshActions();

    if (present) {
        // Report success only after a failed check, not on every start.
        if (notify && wasMissing) {
            appendLog(tr("QEMU found: %1").arg(qemu));
            QMessageBox::information(
                this, tr("QEMU"),
                tr("QEMU was found:\n%1\n\nPronin VM BareVM can run virtual machines.").arg(qemu));
        }
        return;
    }

    if (!notify)
        return;

#if defined(Q_OS_WIN)
    const QString installHint =
        tr("Install QEMU for Windows (qemu-system-x86_64.exe and qemu-img.exe) "
           "and add its folder to PATH, for example from MSYS2 "
           "(mingw-w64-x86_64-qemu) or qemu.weilnetz.de.");
#elif defined(Q_OS_MACOS)
    const QString installHint =
        tr("Install it with Homebrew:\n\n    brew install qemu");
#else
    const QString installHint =
        tr("Install it with your package manager:\n\n"
           "    sudo apt install qemu-system-x86 qemu-utils\n\n"
           "or the equivalent for your distribution.");
#endif

    appendLog(tr("QEMU is not installed — Pronin VM BareVM cannot run machines without it."));
    QMessageBox::warning(
        this, tr("QEMU is required"),
        tr("Pronin VM BareVM is only a graphical front end for QEMU: QEMU "
           "performs the actual emulation, so no machine can start without it.\n\n"
           "qemu-system-x86_64 was not found in PATH.\n\n%1\n\n"
           "After installing, press \"Check again\" in the status bar.")
            .arg(installHint));
}

MainWindow::~MainWindow()
{
    // A snapshot query (qemu-img snapshot -l) may still be running when the
    // window is destroyed; QProcess would otherwise warn and wait for it.
    if (m_snapProc) {
        m_snapProc->disconnect(this);
        m_snapProc->kill();
        m_snapProc->waitForFinished(500);
    }
    for (QemuRunner *r : std::as_const(m_runners))
        r->forceKill();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    // Close the machine windows without the per-window "still running?" prompt
    // (the dialog would otherwise block quitting once per running machine).
    for (QPointer<VmWindow> &w : m_vmWindows) {
        if (w)
            w->prepareShutdown();
    }
    for (QemuRunner *r : std::as_const(m_runners))
        r->forceKill();
    event->accept();
}

void MainWindow::buildMenusAndToolbar()
{
    m_actCreate = new QAction(Icons::create(), tr("Create Machine"), this);
    m_actCreate->setShortcut(QKeySequence::New);
    connect(m_actCreate, &QAction::triggered, this, &MainWindow::createVm);

    m_actSettings = new QAction(Icons::settings(), tr("Machine Settings..."), this);
    m_actSettings->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    connect(m_actSettings, &QAction::triggered, this, &MainWindow::configureVm);

    m_actReset = new QAction(Icons::reset(), tr("Reset"), this);
    connect(m_actReset, &QAction::triggered, this, &MainWindow::resetVm);

    m_actStart = new QAction(Icons::start(), tr("Start"), this);
    m_actStart->setShortcut(QKeySequence(Qt::Key_F5));
    connect(m_actStart, &QAction::triggered, this, [this]() { startVm(false); });

    m_actStartHeadless = new QAction(Icons::start(), tr("Start Headless (VNC)"), this);
    m_actStartHeadless->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F5));
    connect(m_actStartHeadless, &QAction::triggered, this,
            [this]() { startVm(true); });

    m_actPause = new QAction(Icons::pause(), tr("Pause"), this);
    m_actPause->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P));
    connect(m_actPause, &QAction::triggered, this, &MainWindow::togglePause);

    m_actSaveState = new QAction(Icons::saveState(), tr("Save State"), this);
    m_actSaveState->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_S));
    connect(m_actSaveState, &QAction::triggered, this, &MainWindow::saveVm);

    m_actStop = new QAction(Icons::stop(), tr("Power Off"), this);
    connect(m_actStop, &QAction::triggered, this, &MainWindow::shutdownVm);

    m_actDelete = new QAction(tr("Delete Machine..."), this);
    m_actDelete->setShortcut(QKeySequence::Delete);
    connect(m_actDelete, &QAction::triggered, this, &MainWindow::deleteVm);

    m_actLog = new QAction(tr("Pronin VM BareVM Log..."), this);
    connect(m_actLog, &QAction::triggered, this, &MainWindow::showLogDialog);

    m_actShowCmd = new QAction(tr("Show QEMU Command..."), this);
    connect(m_actShowCmd, &QAction::triggered, this, &MainWindow::showCommand);

    m_actSerial = new QAction(tr("Serial Console..."), this);
    connect(m_actSerial, &QAction::triggered, this, &MainWindow::showSerialConsole);

    QMenu *mFile = menuBar()->addMenu(tr("File"));
    mFile->addAction(m_actCreate);
    mFile->addAction(m_actSettings);
    mFile->addSeparator();
    QAction *quit = mFile->addAction(tr("Exit"));
    quit->setShortcut(QKeySequence::Quit);
    connect(quit, &QAction::triggered, this, &QWidget::close);

    QMenu *mMachine = menuBar()->addMenu(tr("Machine"));
    mMachine->addAction(m_actStart);
    mMachine->addAction(m_actStartHeadless);
    mMachine->addAction(m_actPause);
    mMachine->addAction(m_actSaveState);
    mMachine->addAction(m_actReset);
    mMachine->addAction(m_actStop);
    mMachine->addSeparator();
    mMachine->addAction(m_actDelete);
    mMachine->addSeparator();
    mMachine->addAction(m_actShowCmd);
    mMachine->addAction(m_actSerial);

    QMenu *mHelp = menuBar()->addMenu(tr("Help"));
    mHelp->addAction(m_actLog);
    QAction *about = mHelp->addAction(tr("About"));
    connect(about, &QAction::triggered, this, &MainWindow::showAbout);

    QToolBar *tb = addToolBar(tr("Toolbar"));
    tb->setMovable(false);
    tb->setFloatable(false);
    tb->setIconSize(QSize(24, 24));
    tb->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    tb->addAction(m_actCreate);
    tb->addAction(m_actSettings);
    tb->addAction(m_actReset);
    tb->addSeparator();

    auto *startBtn = new QToolButton(tb);
    startBtn->setDefaultAction(m_actStart);
    startBtn->setPopupMode(QToolButton::MenuButtonPopup);
    startBtn->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    auto *startMenu = new QMenu(startBtn);
    startMenu->addAction(m_actStart);
    startMenu->addAction(m_actStartHeadless);
    startBtn->setMenu(startMenu);
    tb->addWidget(startBtn);
}

void MainWindow::buildUi()
{
    auto *central = new QWidget(this);
    auto *hbox = new QHBoxLayout(central);
    hbox->setContentsMargins(0, 0, 0, 0);
    hbox->setSpacing(0);

    auto *left = new QWidget(central);
    left->setFixedWidth(252);
    left->setStyleSheet(QStringLiteral(
        "QWidget { background: #ffffff; border-right: 1px solid #d0d7de; }"));
    auto *vbox = new QVBoxLayout(left);
    vbox->setContentsMargins(8, 8, 8, 8);
    vbox->setSpacing(6);

    auto *toolsBtn = new QPushButton(tr("Tools"), left);
    toolsBtn->setIcon(Icons::tools());
    toolsBtn->setIconSize(QSize(26, 26));
    toolsBtn->setCursor(Qt::PointingHandCursor);
    toolsBtn->setStyleSheet(QStringLiteral(
        "QPushButton { text-align: left; padding: 8px 10px; font-size: 14px;"
        " font-weight: 600; border: 1px solid #d0d7de; border-radius: 6px;"
        " background: #f6f8fa; }"
        "QPushButton:hover { background: #eaeff4; }"
        "QPushButton::menu-indicator { subcontrol-origin: padding;"
        " subcontrol-position: right center; }"));

    auto *toolsMenu = new QMenu(toolsBtn);
    toolsMenu->addAction(m_actCreate);
    toolsMenu->addAction(m_actSettings);
    toolsMenu->addAction(m_actLog);
    toolsMenu->addAction(m_actShowCmd);
    toolsMenu->addAction(m_actSerial);
    toolsMenu->addSeparator();
    QAction *about = toolsMenu->addAction(tr("About"));
    connect(about, &QAction::triggered, this, &MainWindow::showAbout);
    toolsBtn->setMenu(toolsMenu);
    connect(toolsBtn, &QPushButton::clicked, this, [this, toolsBtn]() {
        toolsBtn->menu()->exec(toolsBtn->mapToGlobal(QPoint(0, toolsBtn->height())));
    });

    m_list = new VmListWidget(left);
    m_list->setObjectName(QStringLiteral("vmList"));
    vbox->addWidget(toolsBtn);
    vbox->addWidget(m_list, 1);

    m_details = new DetailsPane;

    auto *rightCol = new QWidget;
    auto *rv = new QVBoxLayout(rightCol);
    rv->setContentsMargins(8, 8, 8, 8);

    auto *previewGroup = new QGroupBox(tr("Preview"), rightCol);
    auto *pgv = new QVBoxLayout(previewGroup);
    m_preview = new PreviewWidget(previewGroup);
    pgv->addWidget(m_preview);
    rv->addWidget(previewGroup);

    auto *snapGroup = new QGroupBox(tr("Snapshots"), rightCol);
    auto *sgv = new QVBoxLayout(snapGroup);
    m_snapList = new QListWidget(snapGroup);
    m_snapList->setObjectName(QStringLiteral("snapList"));
    m_snapList->setMinimumHeight(80);
    m_snapList->setStyleSheet(QStringLiteral(
        "QListWidget { border: 1px solid #d0d7de; border-radius: 4px; }"
        "QListWidget::item { padding: 3px 4px; }"));
    m_snapCreateBtn = new QPushButton(tr("Create"), snapGroup);
    m_snapCreateBtn->setObjectName(QStringLiteral("snapCreate"));
    m_snapRestoreBtn = new QPushButton(tr("Restore"), snapGroup);
    m_snapRestoreBtn->setObjectName(QStringLiteral("snapRestore"));
    m_snapDeleteBtn = new QPushButton(tr("Delete"), snapGroup);
    m_snapDeleteBtn->setObjectName(QStringLiteral("snapDelete"));
    auto *snapBtns = new QHBoxLayout;
    snapBtns->setContentsMargins(0, 0, 0, 0);
    snapBtns->addWidget(m_snapCreateBtn);
    snapBtns->addWidget(m_snapRestoreBtn);
    snapBtns->addWidget(m_snapDeleteBtn);
    sgv->addWidget(m_snapList, 1);
    sgv->addLayout(snapBtns);
    rv->addWidget(snapGroup, 1);

    connect(m_snapCreateBtn, &QPushButton::clicked, this, &MainWindow::saveVm);
    connect(m_snapRestoreBtn, &QPushButton::clicked, this,
            &MainWindow::restoreSelectedSnapshot);
    connect(m_snapDeleteBtn, &QPushButton::clicked, this,
            &MainWindow::deleteSelectedSnapshot);
    connect(m_snapList, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem *) { restoreSelectedSnapshot(); });
    connect(m_snapList, &QListWidget::currentRowChanged, this,
            [this](int) { updateSnapButtons(); });

    auto *splitter = new QSplitter(Qt::Horizontal, central);
    splitter->setChildrenCollapsible(false);
    splitter->addWidget(m_details);
    splitter->addWidget(rightCol);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 0);
    splitter->setSizes({720, 330});

    hbox->addWidget(left);
    hbox->addWidget(splitter, 1);
    setCentralWidget(central);

    connect(m_list, &QListWidget::currentRowChanged, this, [this](int) { refreshAll(); });
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *) {
        VmConfig *c = currentVm();
        if (!c)
            return;
        const VmState st = stateOf(*c);
        if (st == VmState::Off || st == VmState::Saved)
            startVm(false);
    });
}

void MainWindow::buildStatusBar()
{
    m_statusLabel = new QLabel(this);
    m_statusLabel->setTextFormat(Qt::PlainText);
    m_statusLabel->setContentsMargins(6, 0, 6, 0);
    statusBar()->addWidget(m_statusLabel, 1);

    // Persistent reminder that QEMU is a hard requirement, visible for as
    // long as the executable cannot be found.
    m_qemuWarning = new QLabel(this);
    m_qemuWarning->setTextFormat(Qt::PlainText);
    m_qemuWarning->setText(tr("QEMU not found — required to run machines"));
    m_qemuWarning->setToolTip(
        tr("Pronin VM BareVM is a front end for QEMU. Install QEMU and make "
           "sure qemu-system-x86_64 is in PATH."));
    m_qemuWarning->setStyleSheet(
        QStringLiteral("color:#b35900; font-weight:600; padding:0 6px;"));
    m_qemuWarning->setVisible(false);
    statusBar()->addPermanentWidget(m_qemuWarning);

    m_qemuRetryBtn = new QPushButton(tr("Check again"), this);
    m_qemuRetryBtn->setFlat(true);
    m_qemuRetryBtn->setVisible(false);
    connect(m_qemuRetryBtn, &QPushButton::clicked, this,
            [this]() { checkQemuPresence(true); });
    statusBar()->addPermanentWidget(m_qemuRetryBtn);
}

VmConfig *MainWindow::currentVm()
{
    QListWidgetItem *item = m_list ? m_list->currentItem() : nullptr;
    if (!item)
        return nullptr;
    return m_catalog->find(item->data(Qt::UserRole).toString());
}

QString MainWindow::currentId() const
{
    QListWidgetItem *item = m_list ? m_list->currentItem() : nullptr;
    return item ? item->data(Qt::UserRole).toString() : QString();
}

VmState MainWindow::stateOf(const VmConfig &cfg) const
{
    QemuRunner *r = m_runners.value(cfg.id, nullptr);
    if (r)
        return r->state();
    return cfg.hasSavedState ? VmState::Saved : VmState::Off;
}

QemuRunner *MainWindow::runnerFor(const QString &id)
{
    if (m_runners.contains(id))
        return m_runners.value(id);
    VmConfig *c = m_catalog->find(id);
    if (!c)
        return nullptr;

    auto *r = new QemuRunner(*c, this);
    m_runners.insert(id, r);
    connect(r, &QemuRunner::stateChanged, this, [this, id](VmState s) {
        refreshAll();
        if (s == VmState::Off || s == VmState::Saved || s == VmState::Error) {
            if (QPointer<VmWindow> w = m_vmWindows.value(id))
                w->close();
        }
    });
    connect(r, &QemuRunner::logMessage, this, &MainWindow::appendLog);
    connect(r, &QemuRunner::startupFailed, this, [this, id](const QString &reason) {
        VmConfig *c = m_catalog->find(id);
        QString text = tr("QEMU exited while starting machine \"%1\":\n\n%2")
                           .arg(c ? c->name : id, reason);
        const QString tag = c ? pendingLoadTag(*c) : QString();
        if (!tag.isEmpty()) {
            text += tr("\n\nHint: state \"%1\" was being loaded at startup. "
                       "If the settings (memory, board, devices) changed after it "
                       "was created, delete the snapshot in the \"Snapshots\" "
                       "panel or restore the settings.").arg(tag);
        }
        text += tr("\n\nSee the log for details (Help -> Pronin VM BareVM Log).");
        QMessageBox::warning(this, tr("Failed to start the machine"), text);
    });
    connect(r, &QemuRunner::configUpdated, this,
            [this](const VmConfig &cfg) { m_catalog->update(cfg); });
    connect(r, &QemuRunner::screenshotReady, this,
            [this, id](const QString &path) { onScreenshot(id, path); });
    return r;
}

void MainWindow::rebuildList()
{
    const QString selected = currentId();

    m_list->blockSignals(true);
    m_list->clear();
    for (const VmConfig &c : std::as_const(m_catalog->vms())) {
        auto *item = new QListWidgetItem(m_list);
        item->setText(c.name);
        item->setData(Qt::UserRole, c.id);
        item->setData(Qt::UserRole + 1, static_cast<int>(stateOf(c)));
        item->setData(Qt::UserRole + 2, c.osKey);
        item->setData(Qt::UserRole + 3, c.osIcon);
        item->setToolTip(c.osLabel);
    }
    m_list->blockSignals(false);

    int row = -1;
    if (!selected.isEmpty()) {
        for (int i = 0; i < m_list->count(); ++i) {
            if (m_list->item(i)->data(Qt::UserRole).toString() == selected) {
                row = i;
                break;
            }
        }
    }
    if (row < 0 && m_list->count() > 0)
        row = 0;
    if (row >= 0)
        m_list->setCurrentRow(row);

    refreshAll();
}

void MainWindow::refreshAll()
{
    // Update row states without rebuilding the list
    for (int i = 0; i < m_list->count(); ++i) {
        QListWidgetItem *item = m_list->item(i);
        VmConfig *c = m_catalog->find(item->data(Qt::UserRole).toString());
        if (c)
            item->setData(Qt::UserRole + 1, static_cast<int>(stateOf(*c)));
    }
    refreshDetails();
    refreshPreview();
    refreshActions();
    refreshSnapshots();
}

void MainWindow::refreshDetails()
{
    VmConfig *c = currentVm();
    m_details->setVm(c, c ? stateOf(*c) : VmState::Off);
}

void MainWindow::refreshPreview()
{
    VmConfig *c = currentVm();
    m_preview->setVm(c, c ? stateOf(*c) : VmState::Off);
}

void MainWindow::refreshActions()
{
    VmConfig *c = currentVm();
    const bool selected = c != nullptr;
    const VmState st = selected ? stateOf(*c) : VmState::Off;
    const bool idle = !selected || st == VmState::Off || st == VmState::Saved
                      || st == VmState::Error;
    const bool active = selected && (st == VmState::Running || st == VmState::Paused);

    // Without QEMU nothing can be started: keep the action disabled and
    // explain why (hovering the greyed-out button shows this tooltip).
    const bool qemuReady = !m_qemuMissing;
    m_actStart->setEnabled(selected && idle && qemuReady);
    m_actStartHeadless->setEnabled(selected && idle && qemuReady);
    const QString startTip =
        qemuReady ? QString()
                  : tr("QEMU was not found — it is required to start a machine. "
                       "Install QEMU, then press \"Check again\" in the status bar.");
    m_actStart->setToolTip(startTip);
    m_actStartHeadless->setToolTip(startTip);
    m_actSettings->setEnabled(selected && idle);
    m_actDelete->setEnabled(selected && idle);

    m_actPause->setEnabled(active);
    m_actPause->setText(st == VmState::Paused ? tr("Resume") : tr("Pause"));
    m_actSaveState->setEnabled(active);
    m_actStop->setEnabled(selected
                           && (st == VmState::Running || st == VmState::Paused
                               || st == VmState::Stopping));
    m_actReset->setEnabled(selected
                            && (active || st == VmState::Saved
                                || (st == VmState::Off && c && c->hasSavedState)));
    m_actShowCmd->setEnabled(selected);
    m_actSerial->setEnabled(selected && c && c->serialLog);
    updateSnapButtons();
}

QString MainWindow::pendingLoadTag(const VmConfig &cfg)
{
    if (!cfg.loadSnapshot.isEmpty())
        return cfg.loadSnapshot;
    if (cfg.hasSavedState && cfg.snapshotSeq > 0)
        return cfg.snapshotName();
    return {};
}

namespace {

// What changed since the snapshot — for a clear warning
QStringList contextDiff(const QString &saved, const QString &current)
{
    auto parse = [](const QString &s) {
        QHash<QString, QString> m;
        const QStringList parts = s.split(QLatin1Char(';'));
        for (const QString &p : parts) {
            const int eq = p.indexOf(QLatin1Char('='));
            if (eq > 0)
                m.insert(p.left(eq), p.mid(eq + 1));
        }
        return m;
    };
    const auto a = parse(saved);
    const auto b = parse(current);

    static const struct {
        const char *key;
        const char *ru;
    } names[] = {
        {"machine", "Motherboard"},
        {"mem",     "Memory"},
        {"cpus",    "Processors"},
        {"cpu",     "CPU model"},
        {"vga",     "Graphics controller"},
        {"heads",   "Monitors"},
        {"usb",     "USB controller"},
        {"nic",     "Network adapter"},
        {"audio",   "Audio controller"},
        {"diskIf",  "Disk controller"},
        {"accel",   "Acceleration (KVM/TCG)"},
        {"pointing","Pointing device"},
    };

    QStringList out;
    for (const auto &n : names) {
        const QString key = QLatin1String(n.key);
        if (a.value(key) != b.value(key))
            out << QString::fromUtf8(n.ru);
    }
    return out;
}

// Filesystem-safe name for the per-machine screenshot folder.
QString captureDirName(const QString &vmName)
{
    QString name = vmName;
    name.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9А-Яа-яЁё_-]")),
                 QStringLiteral("_"));
    return name.isEmpty() ? QStringLiteral("vm") : name;
}

} // namespace

bool MainWindow::confirmSnapshotLoad(VmConfig *cfg, const QString &tag)
{
    if (!cfg || cfg->snapshotContext.isEmpty() || tag != cfg->snapshotName())
        return true;   // context unknown — let QEMU answer at load time

    const QString now = QemuRunner::makeContext(*cfg);
    if (now == cfg->snapshotContext)
        return true;

    const QStringList changed = contextDiff(cfg->snapshotContext, now);
    const QString changedText = changed.isEmpty()
                                    ? tr("several configuration parameters")
                                    : QStringLiteral(" • %1")
                                          .arg(changed.join(QStringLiteral("\n • ")));
    const auto answer = QMessageBox::warning(
        this, tr("Restore State"),
        tr("Machine settings changed since the state was saved:\n\n%1\n\n"
           "Loading the state may fail with a QEMU error. Continue?")
            .arg(changedText),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    return answer == QMessageBox::Yes;
}

void MainWindow::refreshSnapshots()
{
    VmConfig *c = currentVm();
    const QString id = c ? c->id : QString();

    if (id.isEmpty() || c->diskPath.isEmpty()) {
        m_snapList->clear();
        m_snapFilledFor.clear();
        updateSnapButtons();
        return;
    }
    // Do not show another machine's snapshots when switching machines
    if (m_snapFilledFor != id) {
        m_snapList->clear();
        m_snapFilledFor = id;
        updateSnapButtons();
    }

    // A machine whose disk is still being created has no snapshots, and
    // qemu-img would only answer "Could not open" — skip it instead.
    if (!QFileInfo::exists(c->diskPath)) {
        m_snapList->clear();
        updateSnapButtons();
        return;
    }

    // We look up qemu-img once: findExecutable scans PATH, and under WSL
    // it contains dozens of entries via /mnt/c (drvfs is slow).
    static QString qemuImgPath;
    if (qemuImgPath.isEmpty()) {
        qemuImgPath = QStandardPaths::findExecutable(QStringLiteral("qemu-img"));
        if (qemuImgPath.isEmpty()) {
            fillSnapshots(QString(), QStringLiteral("qemu-img not found"));
            return;
        }
    }
    const QString &qemuImg = qemuImgPath;

    // Asynchronously: reading the image takes ~100 ms and the UI must not block.
    // The generation guards against races; we kill the previous process so
    // qemu-img instances do not pile up on frequent list clicks.
    const int generation = ++m_snapGen;
    const QString disk = c->diskPath;
    if (m_snapRetryFor != id) {
        m_snapRetry = 0;
        m_snapRetryFor = id;
    }
    if (m_snapProc) {
        m_snapProc->disconnect(this);
        m_snapProc->kill();
        // Reap it before the deferred delete, otherwise the QProcess is
        // destroyed while still "running" and Qt prints a warning.
        m_snapProc->waitForFinished(500);
        m_snapProc->deleteLater();
        m_snapProc = nullptr;
    }
    if (qEnvironmentVariableIsSet("BAREVM_DEBUG_SNAP"))
        std::fprintf(stderr, "[snap %s] refresh gen=%d id=%s\n",
                     qPrintable(QTime::currentTime().toString(QStringLiteral("HH:mm:ss.zzz"))),
                     generation, qPrintable(id));
    auto *proc = new QProcess(this);
    m_snapProc = proc;
    proc->start(qemuImg, {QStringLiteral("snapshot"), QStringLiteral("-l"), disk});
    connect(proc, &QProcess::finished, this,
            [this, proc, generation, id](int code, QProcess::ExitStatus) {
                const QString out = QString::fromUtf8(proc->readAllStandardOutput());
                const QString err =
                    QString::fromUtf8(proc->readAllStandardError()).trimmed();
                if (m_snapProc == proc)
                    m_snapProc = nullptr;
                proc->deleteLater();
                if (qEnvironmentVariableIsSet("BAREVM_DEBUG_SNAP"))
                    std::fprintf(stderr,
                                 "[snap %s] finished gen=%d cur=%d code=%d\n",
                                 qPrintable(QTime::currentTime().toString(
                                     QStringLiteral("HH:mm:ss.zzz"))),
                                 generation, m_snapGen, code);
                if (generation != m_snapGen || id != currentId())
                    return;   // the selection already changed
                if (code != 0) {
                    // A common cause is the image lock: qemu-img snapshot -d
                    // still holds a write lock. Retry a few times, then give up.
                    if (m_snapRetry < 3 && err.contains(QLatin1String("lock"))) {
                        ++m_snapRetry;
                        QTimer::singleShot(300, this, &MainWindow::refreshSnapshots);
                        return;
                    }
                    fillSnapshots(QString(),
                                  err.isEmpty()
                                      ? tr("qemu-img exited with code %1").arg(code)
                                      : err);
                } else {
                    m_snapRetry = 0;
                    fillSnapshots(out, QString());
                }
            });
    connect(proc, &QProcess::errorOccurred, this,
            [this, proc, generation, id](QProcess::ProcessError e) {
                if (e != QProcess::FailedToStart)
                    return;   // otherwise finished will report it
                if (m_snapProc == proc)
                    m_snapProc = nullptr;
                proc->deleteLater();
                if (generation != m_snapGen || id != currentId())
                    return;
                fillSnapshots(QString(), QStringLiteral("qemu-img failed to start"));
            });
}

void MainWindow::fillSnapshots(const QString &output, const QString &error)
{
    if (qEnvironmentVariableIsSet("BAREVM_DEBUG_SNAP"))
        std::fprintf(stderr,
                     "[snap %s] fill: out=%d err='%s'\n",
                     qPrintable(QTime::currentTime().toString(
                         QStringLiteral("HH:mm:ss.zzz"))),
                     int(output.size()), qPrintable(error));
    m_snapList->clear();
    VmConfig *c = currentVm();
    if (!c) {
        updateSnapButtons();
        return;
    }
    // Empty output with an error means trouble; empty output without one is
    // simply "no snapshots" (qemu-img stays quiet on an empty list).
    if (!error.isEmpty()) {
        appendLog(QStringLiteral("qemu-img: ") + error);
        auto *item = new QListWidgetItem(
            tr("Snapshot list unavailable (machine running?)"), m_snapList);
        item->setFlags(Qt::NoItemFlags);
        updateSnapButtons();
        return;
    }

    const QString want = pendingLoadTag(*c);
    const QStringList lines = output.split(QLatin1Char('\n'));
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QStringLiteral("Snapshot list"))
            || line.startsWith(QStringLiteral("ID"))
            || line.startsWith(QStringLiteral("--")))
            continue;
        // Format: "ID TAG VM_SIZE(2 tokens) DATE TIME ..."
        static const QRegularExpression snapRe(
            QStringLiteral("^(\\d+)\\s+(\\S+)\\s+(\\S+\\s+\\S+)\\s+(\\S+)\\s+(\\S+)"));
        const auto m = snapRe.match(line);
        if (!m.hasMatch())
            continue;
        const QString tag = m.captured(2);
        QString text = QStringLiteral("%1 — %2, %3 %4")
                           .arg(tag, m.captured(3), m.captured(4), m.captured(5));
        if (tag == want)
            text += tr("   ← will load at next start");
        auto *item = new QListWidgetItem(text, m_snapList);
        item->setData(Qt::UserRole, tag);
        item->setToolTip(tag);
    }

    if (m_snapList->count() == 0) {
        auto *item = new QListWidgetItem(tr("No snapshots"), m_snapList);
        item->setFlags(Qt::NoItemFlags);
    } else {
        int select = 0;
        if (!want.isEmpty()) {
            for (int i = 0; i < m_snapList->count(); ++i) {
                if (m_snapList->item(i)->data(Qt::UserRole).toString() == want) {
                    select = i;
                    break;
                }
            }
        }
        m_snapList->setCurrentRow(select);
    }
    updateSnapButtons();
}

void MainWindow::updateSnapButtons()
{
    VmConfig *c = currentVm();
    const VmState st = c ? stateOf(*c) : VmState::Off;
    const bool idle = c && (st == VmState::Off || st == VmState::Saved
                            || st == VmState::Error);
    const bool active = c && (st == VmState::Running || st == VmState::Paused);

    QListWidgetItem *sel = m_snapList ? m_snapList->currentItem() : nullptr;
    const bool selReal = sel && (sel->flags() & Qt::ItemIsSelectable);

    m_snapCreateBtn->setEnabled(active);
    m_snapRestoreBtn->setEnabled(idle && selReal);
    m_snapDeleteBtn->setEnabled(idle && selReal);
}

void MainWindow::restoreSelectedSnapshot()
{
    QListWidgetItem *sel = m_snapList ? m_snapList->currentItem() : nullptr;
    VmConfig *c = currentVm();
    if (!sel || !c || !(sel->flags() & Qt::ItemIsSelectable))
        return;
    const QString tag = sel->data(Qt::UserRole).toString();
    if (tag.isEmpty())
        return;
    if (!confirmSnapshotLoad(c, tag))
        return;

    if (QemuRunner *r = runnerFor(c->id)) {
        r->restoreSnapshot(tag);
        refreshAll();
    }
}

void MainWindow::deleteSelectedSnapshot()
{
    QListWidgetItem *sel = m_snapList ? m_snapList->currentItem() : nullptr;
    VmConfig *c = currentVm();
    if (!sel || !c || !(sel->flags() & Qt::ItemIsSelectable))
        return;
    const QString tag = sel->data(Qt::UserRole).toString();
    if (tag.isEmpty())
        return;

    const auto answer = QMessageBox::question(
        this, tr("Delete Snapshot"),
        tr("Delete snapshot \"%1\"? Its data will be lost irrecoverably.").arg(tag),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;

    if (QemuRunner *r = runnerFor(c->id)) {
        r->removeSnapshot(tag);
        refreshAll();
    }
}

void MainWindow::appendLog(const QString &line)
{
    const QString text = QStringLiteral("%1  %2")
                             .arg(QDateTime::currentDateTime().toString(
                                      QStringLiteral("HH:mm:ss")),
                                  line);
    m_log.append(text);
    if (m_log.size() > 2000)
        m_log.removeFirst();
    if (m_statusLabel)
        m_statusLabel->setText(line);

    // Mirror to a file so QEMU errors are visible without the "Log" dialog.
    // Keep the file open: an open/close per line (and QEMU emits stderr
    // in bursts) is extra syscalls in the GUI thread.
    if (!m_logFile.isOpen()) {
        m_logFile.setFileName(m_catalog->dataDir() + QStringLiteral("/barevm.log"));
        if (!m_logFile.open(QIODevice::Append | QIODevice::Text))
            return;
    }
    if (m_logFile.write(text.toUtf8() + '\n') < 0) {
        // The file vanished or the disk filled up: close it so the next line
        // tries to open it again instead of failing silently forever.
        m_logFile.close();
    }
}

void MainWindow::onScreenshot(const QString &vmId, const QString &path)
{
    const QImage img(path);
    if (img.isNull())
        return;

    VmConfig *c = m_catalog->find(vmId);
    QemuRunner *r = m_runners.value(vmId, nullptr);
    if (c && r && r->config().videoCapture && r->state() == VmState::Running) {
        const QString dir =
            m_catalog->capturesDir() + QLatin1Char('/') + captureDirName(c->name);
        QDir().mkpath(dir);
        img.save(dir + QLatin1Char('/')
                     + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))
                     + QStringLiteral(".png"));
    }

    if (vmId == currentId())
        m_preview->setScreenImage(img);
}

void MainWindow::createVm()
{
    CreateVmDialog dlg(m_catalog->disksDir(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;

    VmConfig cfg = dlg.config();

    const QString qemuImg = QStandardPaths::findExecutable(QStringLiteral("qemu-img"));
    if (!qemuImg.isEmpty()) {
        // Asynchronously: qemu-img create blocks the GUI for hundreds of ms.
        auto *p = new QProcess(this);
        p->setProcessChannelMode(QProcess::SeparateChannels);
        connect(p, &QProcess::finished, this, [this, p, cfg](int rc,
                                                             QProcess::ExitStatus) {
            const QString err =
                QString::fromUtf8(p->readAllStandardError()).trimmed();
            p->deleteLater();
            if (rc != 0)
                QMessageBox::warning(this, tr("Create Machine"),
                                     tr("Failed to create the disk file:\n%1\n%2")
                                         .arg(cfg.diskPath,
                                              err.isEmpty()
                                                  ? tr("code %1").arg(rc)
                                                  : err));
        });
        connect(p, &QProcess::errorOccurred, this,
                [this, p](QProcess::ProcessError e) {
                    if (e != QProcess::FailedToStart)
                        return;
                    p->deleteLater();
                    QMessageBox::warning(
                        this, tr("Create Machine"),
                        tr("qemu-img failed to start: the disk will be created "
                           "on the machine's first start."));
                });
        p->start(qemuImg, {QStringLiteral("create"), QStringLiteral("-f"),
                           QStringLiteral("qcow2"), cfg.diskPath,
                           QStringLiteral("%1G").arg(cfg.diskGb)});
    } else {
        QMessageBox::warning(this, tr("Create Machine"),
                             tr("qemu-img not found: the disk will be created "
                                "on the machine's first start."));
    }

    m_catalog->append(cfg);

    for (int i = 0; i < m_list->count(); ++i) {
        if (m_list->item(i)->data(Qt::UserRole).toString() == cfg.id) {
            m_list->setCurrentRow(i);
            break;
        }
    }
    appendLog(tr("Machine \"%1\" created.").arg(cfg.name));
}

void MainWindow::configureVm()
{
    VmConfig *c = currentVm();
    if (!c)
        return;

    VmSettingsDialog dlg(*c, this);
    if (dlg.exec() != QDialog::Accepted)
        return;

    const VmConfig updated = dlg.config();
    m_catalog->update(updated);
    if (QemuRunner *r = m_runners.value(updated.id, nullptr))
        r->updateConfig(updated);
    // Keep an open machine window in sync so it does not later overwrite the
    // catalog with its stale copy (e.g. from refreshDiskInfo).
    if (QPointer<VmWindow> w = m_vmWindows.value(updated.id))
        w->setConfig(updated);
    refreshAll();
    appendLog(tr("Settings of machine \"%1\" saved.").arg(updated.name));
}

void MainWindow::deleteVm()
{
    VmConfig *c = currentVm();
    if (!c)
        return;

    const VmState st = stateOf(*c);
    if (st != VmState::Off && st != VmState::Saved && st != VmState::Error) {
        QMessageBox::warning(this, tr("Delete Machine"),
                             tr("Power the machine off before deleting it."));
        return;
    }

    const auto answer = QMessageBox::question(
        this, tr("Delete Machine"),
        tr("Delete machine \"%1\"?\n\nThe disk file will be deleted irrecoverably.")
            .arg(c->name),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;

    const QString id = c->id;
    const QString disk = c->diskPath;
    const QString name = c->name;

    if (QemuRunner *r = m_runners.take(id)) {
        r->forceKill();
        r->deleteLater();
    }
    if (!disk.isEmpty() && QFileInfo::exists(disk))
        QFile::remove(disk);

    // Remove the auxiliary per-machine files as well, so nothing is orphaned.
    QFile::remove(QemuRunner::efiVarsPath(id));
    QFile::remove(QemuRunner::serialLogPath(id));
    QDir(m_catalog->capturesDir() + QLatin1Char('/') + captureDirName(name))
        .removeRecursively();

    m_catalog->remove(id);
    appendLog(tr("Machine \"%1\" deleted.").arg(name));
}

void MainWindow::startVm(bool headless)
{
    // The Start button is disabled without QEMU, but a double-click on the
    // machine list still gets here — explain the requirement instead.
    if (QStandardPaths::findExecutable(QStringLiteral("qemu-system-x86_64")).isEmpty()) {
        checkQemuPresence(true);
        return;
    }
    if (m_qemuMissing)
        checkQemuPresence(false);   // QEMU was installed meanwhile: clear the banner

    VmConfig *c = currentVm();
    if (!c)
        return;
    const QString tag = pendingLoadTag(*c);
    if (!tag.isEmpty() && !confirmSnapshotLoad(c, tag))
        return;
    if (QemuRunner *r = runnerFor(c->id)) {
        r->start(headless);
        if (r->opensOwnWindow(headless))
            openVmWindow(c->id, r);
    }
}

void MainWindow::selectVm(const QString &vmId)
{
    for (int i = 0; i < m_list->count(); ++i) {
        if (m_list->item(i)->data(Qt::UserRole).toString() == vmId) {
            m_list->setCurrentRow(i);
            return;
        }
    }
}

void MainWindow::openVmWindow(const QString &vmId, QemuRunner *runner)
{
    QPointer<VmWindow> &slot = m_vmWindows[vmId];
    if (slot) {
        slot->raise();
        slot->activateWindow();
        return;
    }

    VmConfig *c = m_catalog->find(vmId);
    if (!c)
        return;

    auto *win = new VmWindow(runner, *c);
    slot = win;

    connect(win, &VmWindow::configChanged, this, [this, vmId](VmConfig cfg) {
        m_catalog->update(cfg);
        if (QemuRunner *r = m_runners.value(vmId))
            r->updateConfig(cfg);
    });
    connect(win, &VmWindow::requestSettings, this, [this](const QString &id) {
        selectVm(id);
        configureVm();
    });
    connect(win, &VmWindow::requestCommand, this, [this](const QString &id) {
        selectVm(id);
        showCommand();
    });
    connect(win, &VmWindow::requestLog, this, &MainWindow::showLogDialog);
    connect(win, &VmWindow::logMessage, this, &MainWindow::appendLog);

    win->show();
    win->attach();
}

void MainWindow::togglePause()
{
    VmConfig *c = currentVm();
    if (!c)
        return;
    if (QemuRunner *r = m_runners.value(c->id, nullptr)) {
        r->togglePause();
        refreshAll();
    }
}

void MainWindow::resetVm()
{
    VmConfig *c = currentVm();
    if (!c)
        return;
    QemuRunner *r = runnerFor(c->id);
    if (!r)
        return;
    r->reset();
    refreshAll();
}

void MainWindow::shutdownVm()
{
    VmConfig *c = currentVm();
    if (!c)
        return;
    if (QemuRunner *r = m_runners.value(c->id, nullptr)) {
        r->powerOff();
        refreshAll();
    }
}

void MainWindow::saveVm()
{
    VmConfig *c = currentVm();
    if (!c)
        return;
    if (QemuRunner *r = m_runners.value(c->id, nullptr)) {
        r->saveState();
        refreshAll();
    }
}

void MainWindow::showLogDialog()
{
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Pronin VM BareVM Log"));
    dlg.resize(780, 480);

    auto *ed = new QPlainTextEdit(&dlg);
    ed->setReadOnly(true);
    QFont mono = ed->font();
    mono.setFamily(QStringLiteral("Monospace"));
    ed->setFont(mono);
    ed->setPlainText(m_log.join(QLatin1Char('\n')));
    ed->moveCursor(QTextCursor::End);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    auto *lay = new QVBoxLayout(&dlg);
    lay->addWidget(ed, 1);
    lay->addWidget(buttons);
    dlg.exec();
}

void MainWindow::showCommand()
{
    VmConfig *c = currentVm();
    if (!c)
        return;

    // Build the command the same way as at startup (real runner → same VNC port)
    QemuRunner *runner = runnerFor(c->id);
    if (!runner)
        return;
    const QString cmd = QStringLiteral("qemu-system-x86_64 ")
                        + runner->buildArgs(false).join(QLatin1Char(' '));

    QDialog dlg(this);
    dlg.setWindowTitle(tr("QEMU Command — %1").arg(c->name));
    dlg.resize(780, 400);

    auto *ed = new QPlainTextEdit(&dlg);
    ed->setReadOnly(true);
    QFont mono = ed->font();
    mono.setFamily(QStringLiteral("Monospace"));
    ed->setFont(mono);
    ed->setPlainText(cmd);
    ed->moveCursor(QTextCursor::Start);

    auto *copyBtn = new QPushButton(tr("Copy"), &dlg);
    connect(copyBtn, &QPushButton::clicked, this, [cmd]() {
        QApplication::clipboard()->setText(cmd);
    });

    auto *buttons = new QDialogButtonBox(&dlg);
    buttons->addButton(copyBtn, QDialogButtonBox::ActionRole);
    buttons->addButton(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    auto *lay = new QVBoxLayout(&dlg);
    lay->addWidget(ed, 1);
    lay->addWidget(buttons);
    dlg.exec();
}

void MainWindow::showSerialConsole()
{
    VmConfig *c = currentVm();
    if (!c || !c->serialLog)
        return;
    const QString path = QemuRunner::serialLogPath(c->id);

    QDialog dlg(this);
    dlg.setWindowTitle(tr("Serial Console — %1").arg(c->name));
    dlg.resize(840, 520);

    auto *ed = new QPlainTextEdit(&dlg);
    ed->setReadOnly(true);
    QFont mono = ed->font();
    mono.setFamily(QStringLiteral("Monospace"));
    ed->setFont(mono);
    ed->setPlaceholderText(
        tr("Log is empty: the guest has not written to the serial port yet.\n"
           "Hint: for Linux add console=ttyS0 to the kernel parameters to\n"
           "see boot messages here."));

    auto reload = [ed, path]() {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            return;   // no file yet — keep the hint
        const QString text = QString::fromUtf8(f.readAll());
        if (text != ed->toPlainText()) {
            ed->setPlainText(text);
            ed->moveCursor(QTextCursor::End);
        }
    };
    reload();

    auto *timer = new QTimer(&dlg);
    connect(timer, &QTimer::timeout, &dlg, reload);
    timer->start(1000);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    auto *lay = new QVBoxLayout(&dlg);
    lay->addWidget(ed, 1);
    lay->addWidget(buttons);
    dlg.exec();
}

void MainWindow::showAbout()
{
    aboutBareVM(this);
}
