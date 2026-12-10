#include "settingsdialog.h"

#include "icons.h"
#include "qemurunner.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabWidget>
#include <QVBoxLayout>

#include <utility>

namespace {

void fillCombo(QComboBox *box, const QList<QPair<QString, QString>> &items,
               const QString &current)
{
    for (const auto &it : items)
        box->addItem(it.first, it.second);
    const int idx = box->findData(current);
    box->setCurrentIndex(idx >= 0 ? idx : 0);
}

const char *kPageTitleStyle = "font-size:15px; font-weight:600;";

QFrame *hLine(QWidget *parent)
{
    auto *line = new QFrame(parent);
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Sunken);
    return line;
}

} // namespace

VmSettingsDialog::VmSettingsDialog(VmConfig cfg, QWidget *parent)
    : QDialog(parent)
    , m_cfg(std::move(cfg))
{
    setWindowTitle(tr("Settings — %1").arg(m_cfg.name));
    setModal(true);
    resize(880, 620);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);

    auto *main = new QHBoxLayout;
    main->setSpacing(0);

    m_categories = new QListWidget(this);
    m_categories->setFixedWidth(190);
    m_categories->setIconSize(QSize(22, 22));
    m_categories->setSpacing(2);
    m_categories->setFrameShape(QFrame::NoFrame);
    m_categories->setStyleSheet(QStringLiteral(
        "QListWidget { background: #f6f8fa; border: 1px solid #d0d7de;"
        " border-radius: 4px; }"
        "QListWidget::item { padding: 7px 8px; border-radius: 4px; }"
        "QListWidget::item:selected { background: #2f86d6; color: #ffffff; }"
        "QListWidget::item:hover:!selected { background: #e8eef5; }"));
    main->addWidget(m_categories);

    auto *right = new QWidget(this);
    auto *rv = new QVBoxLayout(right);
    rv->setContentsMargins(14, 0, 0, 0);
    rv->setSpacing(4);

    m_title = new QLabel(right);
    m_title->setStyleSheet(QString::fromUtf8(kPageTitleStyle));
    rv->addWidget(m_title);
    rv->addWidget(hLine(right));

    m_pages = new QStackedWidget(right);
    rv->addWidget(m_pages, 1);
    main->addWidget(right, 1);
    root->addLayout(main, 1);

    {
        auto *page = new QWidget;
        m_name = new QLineEdit(m_cfg.name, page);
        m_name->setObjectName(QStringLiteral("nameEdit"));
        m_os = new QComboBox(page);
        m_os->setObjectName(QStringLiteral("osCombo"));
        fillOsCombo();
        m_description = new QPlainTextEdit(page);
        m_description->setPlaceholderText(tr("Machine description (optional)"));
        m_description->setPlainText(m_cfg.description);

        auto *form = new QFormLayout;
        form->setHorizontalSpacing(12);
        form->addRow(tr("Name:"), m_name);
        form->addRow(tr("Operating system:"), m_os);

        auto *lay = new QVBoxLayout(page);
        lay->addLayout(form);
        lay->addWidget(new QLabel(tr("Description:"), page));
        lay->addWidget(m_description, 1);
        m_pages->addWidget(page);
    }

    m_pages->addWidget(buildSystemPage());
    m_pages->addWidget(buildDisplayPage());
    m_pages->addWidget(buildStoragePage());
    m_pages->addWidget(buildAudioPage());
    m_pages->addWidget(buildNetworkPage());
    m_pages->addWidget(buildUsbPage());
    m_pages->addWidget(buildFoldersPage());
    m_pages->addWidget(buildExtraPage());

    const QStringList titles = {tr("General"), tr("System"), tr("Display"),
                                tr("Storage"), tr("Audio"), tr("Network"),
                                tr("USB"), tr("Shared folders"), tr("Advanced")};
    const QStringList iconKeys = {QStringLiteral("general"), QStringLiteral("system"),
                                  QStringLiteral("display"), QStringLiteral("storage"),
                                  QStringLiteral("audio"), QStringLiteral("network"),
                                  QStringLiteral("usb"), QStringLiteral("folders"),
                                  QStringLiteral("extra")};
    m_categoryTitles = titles;
    m_advancedRow = titles.size() - 1;
    for (int i = 0; i < titles.size(); ++i) {
        if (i == m_advancedRow)
            continue;   // "Advanced" is added by the toggle
        new QListWidgetItem(Icons::category(iconKeys.at(i)), titles.at(i),
                            m_categories);
    }

    auto *bottom = new QHBoxLayout;
    m_advanced = new QCheckBox(tr("Show advanced options"), this);
    m_advanced->setObjectName(QStringLiteral("chkAdvanced"));
    {
        const QSettings s(QStringLiteral("BareVM"), QStringLiteral("BareVM"));
        m_advanced->setChecked(s.value(QStringLiteral("advancedMode"), false).toBool());
    }
    connect(m_advanced, &QCheckBox::toggled, this, [this](bool on) {
        advancedToggled(on);
        QSettings s(QStringLiteral("BareVM"), QStringLiteral("BareVM"));
        s.setValue(QStringLiteral("advancedMode"), on);
    });

    m_validation = new QLabel(this);
    m_validation->setStyleSheet(QStringLiteral("color:#cf222e;"));

    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                                     this);
    connect(m_buttons, &QDialogButtonBox::accepted, this, [this]() {
        apply();
        accept();
    });
    connect(m_buttons, &QDialogButtonBox::rejected, this, &VmSettingsDialog::reject);

    bottom->addWidget(m_advanced);
    bottom->addSpacing(16);
    bottom->addWidget(m_validation, 1);
    bottom->addWidget(m_buttons);
    root->addLayout(bottom);

    connect(m_categories, &QListWidget::currentRowChanged, this,
            &VmSettingsDialog::selectCategory);
    connect(m_name, &QLineEdit::textChanged, this, [this](const QString &) {
        updateValidation();
    });
    // The image path is validated too: without this, typing (or pasting) a
    // path never re-runs the check, so the OK button state goes stale.
    connect(m_iso, &QLineEdit::textChanged, this, [this](const QString &) {
        updateValidation();
    });

    m_categories->setCurrentRow(0);
    advancedToggled(m_advanced->isChecked());
    updateValidation();
}

void VmSettingsDialog::fillOsCombo()
{
    m_os->setIconSize(QSize(32, 32));
    const auto choices = Icons::osChoices();
    int selected = -1;

    // 1) exact match by icon id (most reliable for old configs)
    if (!m_cfg.osIcon.isEmpty()) {
        for (int i = 0; i < choices.size() && selected < 0; ++i) {
            const auto &o = choices.at(i);
            if (o.iconId == m_cfg.osIcon && o.family == m_cfg.osKey)
                selected = i;
        }
    }
    // 2) by label
    if (selected < 0) {
        for (int i = 0; i < choices.size() && selected < 0; ++i) {
            if (choices.at(i).label == m_cfg.osLabel)
                selected = i;
        }
    }

    for (int i = 0; i < choices.size(); ++i) {
        const auto &o = choices.at(i);
        m_os->addItem(Icons::osIcon(o.iconId.isEmpty() ? o.family : o.iconId, 32),
                      o.label,
                      o.family + QLatin1Char('|') + o.label + QLatin1Char('|')
                          + o.iconId);
    }

    // 3) by family; for "Other" pick the "Other" entry itself,
    //   not the first match (otherwise FreeBSD could land instead of TempleOS)
    if (selected < 0) {
        const QString wantLabel =
            (m_cfg.osKey == QLatin1String("other")) ? tr("Other") : QString();
        for (int i = 0; i < m_os->count(); ++i) {
            const QString data = m_os->itemData(i).toString();
            if (!data.startsWith(m_cfg.osKey + QLatin1Char('|')))
                continue;
            if (!wantLabel.isEmpty() && m_os->itemText(i) != wantLabel)
                continue;
            selected = i;
            break;
        }
    }
    m_os->setCurrentIndex(selected < 0 ? 0 : selected);
}

QWidget *VmSettingsDialog::buildSystemPage()
{
    auto *page = new QWidget;
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 6, 0, 0);

    auto *tabs = new QTabWidget(page);

    {
        auto *t = new QWidget(tabs);

        m_memory = new QSpinBox(t);
        m_memory->setRange(128, 1048576);
        m_memory->setSingleStep(128);
        m_memory->setValue(m_cfg.memoryMb);
        m_memory->setSuffix(tr(" MB"));

        m_memorySlider = new QSlider(Qt::Horizontal, t);
        m_memorySlider->setRange(128, 16384);
        m_memorySlider->setSingleStep(128);
        m_memorySlider->setPageStep(1024);
        m_memorySlider->setValue(qBound(128, m_cfg.memoryMb, 16384));
        connect(m_memorySlider, &QSlider::valueChanged, this,
                &VmSettingsDialog::memoryFromSlider);
        connect(m_memory, &QSpinBox::valueChanged, this,
                &VmSettingsDialog::syncMemorySlider);

        auto *scale = new QHBoxLayout;
        auto *minL = new QLabel(tr("128 MB"), t);
        auto *maxL = new QLabel(tr("16384 MB"), t);
        minL->setStyleSheet(QStringLiteral("color:#57606a;"));
        maxL->setStyleSheet(QStringLiteral("color:#57606a;"));
        scale->addWidget(minL);
        scale->addStretch();
        scale->addWidget(maxL);

        m_bootList = new QListWidget(t);
        m_bootList->setMinimumWidth(210);
        m_bootList->setMaximumWidth(260);
        const struct {
            const char *title;
            const char *letter;
        } boots[] = {{"Hard disk", "c"},
                     {"Optical drive", "d"},
                     {"Floppy drive", "a"}};
        for (const auto &b : boots) {
            auto *item = new QListWidgetItem(QString::fromUtf8(b.title), m_bootList);
            item->setData(Qt::UserRole, QString::fromLatin1(b.letter));
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable
                           | Qt::ItemIsUserCheckable);
        }
        bootListFromOrder(m_cfg.bootOrder);

        auto *upBtn = new QPushButton(QStringLiteral("▲"), t);
        auto *dnBtn = new QPushButton(QStringLiteral("▼"), t);
        upBtn->setFixedWidth(30);
        dnBtn->setFixedWidth(30);
        connect(upBtn, &QPushButton::clicked, this, [this]() { bootMove(-1); });
        connect(dnBtn, &QPushButton::clicked, this, [this]() { bootMove(+1); });
        auto *orderBtns = new QVBoxLayout;
        orderBtns->setSpacing(4);
        orderBtns->addWidget(upBtn);
        orderBtns->addWidget(dnBtn);
        orderBtns->addStretch();

        m_chipset = new QComboBox(t);
        fillCombo(m_chipset,
                  {{tr("Auto (by OS type)"), QString()},
                   {tr("PIIX3 (PC, i440fx)"), QStringLiteral("pc")},
                   {tr("ICH9 (Q35)"), QStringLiteral("q35")}},
                  m_cfg.machine);

        m_pointing = new QComboBox(t);
        fillCombo(m_pointing,
                  {{tr("Auto (by OS type)"), QStringLiteral("auto")},
                   {tr("USB Tablet (recommended)"), QStringLiteral("tablet")},
                   {tr("PS/2 (needed by DOS, TempleOS)"), QStringLiteral("ps2")}},
                  m_cfg.pointing);

        m_uefi = new QCheckBox(tr("Enable EFI (special OSes only)"), t);
        m_uefi->setChecked(m_cfg.uefi);

        m_utc = new QCheckBox(tr("UTC system clock"), t);
        m_utc->setChecked(m_cfg.rtcBase.isEmpty()
                              ? (m_cfg.osKey != QLatin1String("windows"))
                              : m_cfg.rtcBase != QLatin1String("localtime"));

        auto *form = new QFormLayout;
        form->setHorizontalSpacing(12);
        form->addRow(tr("Base memory:"), m_memory);
        form->addRow(QString(), m_memorySlider);
        form->addRow(QString(), scale);
        form->addRow(tr("Boot order:"),
                     [&] {
                         auto *row = new QHBoxLayout;
                         row->setContentsMargins(0, 0, 0, 0);
                         row->addWidget(m_bootList, 1);
                         row->addLayout(orderBtns);
                         return row;
                     }());
        form->addRow(tr("Chipset:"), m_chipset);
        form->addRow(tr("Pointing device:"), m_pointing);
        form->addRow(tr("Extended features:"), m_uefi);
        form->addRow(QString(), m_utc);

        auto *l = new QVBoxLayout(t);
        l->addLayout(form);
        l->addStretch();
        tabs->addTab(t, tr("Motherboard"));
    }

    {
        auto *t = new QWidget(tabs);
        m_cpus = new QSpinBox(t);
        m_cpus->setRange(1, 64);
        m_cpus->setValue(m_cfg.cpus);
        m_cpus->setSuffix(tr(" pcs"));

        m_cpuModel = new QComboBox(t);
        fillCombo(m_cpuModel,
                  {{tr("Auto (host under KVM, otherwise max)"), QStringLiteral("auto")},
                   {tr("host — full host CPU capabilities"), QStringLiteral("host")},
                   {tr("max — maximum for software emulation"), QStringLiteral("max")},
                   {QStringLiteral("qemu64"), QStringLiteral("qemu64")},
                   {QStringLiteral("kvm64"), QStringLiteral("kvm64")},
                   {QStringLiteral("qemu32"), QStringLiteral("qemu32")}},
                  m_cfg.cpuModel);

        auto *form = new QFormLayout;
        form->setHorizontalSpacing(12);
        form->addRow(tr("Processors:"), m_cpus);
        form->addRow(tr("CPU model:"), m_cpuModel);
        auto *l = new QVBoxLayout(t);
        l->addLayout(form);
        l->addStretch();
        tabs->addTab(t, tr("Processor"));
    }

    {
        auto *t = new QWidget(tabs);
        m_useKvm = new QCheckBox(tr("Hardware virtualization"), t);
        m_useKvm->setChecked(m_cfg.useKvm);
        m_kvmInfo = new QLabel(t);
        m_kvmInfo->setWordWrap(true);
        m_kvmInfo->setStyleSheet(QStringLiteral("color:#57606a;"));
        if (QemuRunner::hardwareAccelAvailable()) {
            m_kvmInfo->setText(
                tr("Hardware virtualization is available and will be used (%1).")
                    .arg(QemuRunner::hardwareAccelName().toUpper()));
        } else {
#if defined(Q_OS_WIN)
            m_kvmInfo->setText(
                tr("Hardware virtualization is unavailable: enable the "
                   "\"Windows Hypervisor Platform\" feature (WHPX) in Windows "
                   "features, otherwise software emulation (TCG, slower) is used."));
#elif defined(Q_OS_MACOS)
            m_kvmInfo->setText(
                tr("Hardware virtualization is unavailable: software emulation "
                   "(TCG, slower) will be used."));
#else
            m_kvmInfo->setText(
                tr("KVM unavailable: /dev/kvm cannot be opened — software emulation "
                   "(TCG, slower) will be used.\nIf your CPU supports "
                   "virtualization: sudo usermod -aG kvm $USER (then log in again)."));
#endif
        }
        auto *l = new QVBoxLayout(t);
        l->addWidget(m_useKvm);
        l->addWidget(m_kvmInfo);
        l->addStretch();
        tabs->addTab(t, tr("Acceleration"));
    }

    lay->addWidget(tabs);
    tabs->setTabIcon(0, Icons::category(QStringLiteral("system")));
    tabs->setTabIcon(1, Icons::category(QStringLiteral("proc")));
    tabs->setTabIcon(2, Icons::settings());
    return page;
}

QWidget *VmSettingsDialog::buildDisplayPage()
{
    auto *page = new QWidget;
    m_vga = new QComboBox(page);
    fillCombo(m_vga,
              {{tr("Auto (by OS type)"), QStringLiteral("auto")},
               {tr("VirtIO VGA (virtio-vga)"), QStringLiteral("virtio")},
               {tr("VGA (standard)"), QStringLiteral("std")},
               {tr("QXL"), QStringLiteral("qxl")},
               {tr("VMware SVGA"), QStringLiteral("vmware")},
               {tr("Cirrus GD5446"), QStringLiteral("cirrus")}},
              m_cfg.vga);

    m_vram = new QSpinBox(page);
    m_vram->setRange(16, 4096);
    m_vram->setSingleStep(16);
    m_vram->setValue(m_cfg.vramMb);
    m_vram->setSuffix(tr(" MB"));

    m_displayMode = new QComboBox(page);
    fillCombo(m_displayMode,
              {{tr("Built-in Pronin VM BareVM window (screen drawn by us)"),
                QStringLiteral("barevm")},
               {tr("QEMU window (needed for 3D acceleration)"), QStringLiteral("qemu")}},
              m_cfg.displayMode);

    m_resolution = new QComboBox(page);
    fillCombo(m_resolution,
              {{tr("Auto (as in QEMU)"), QString()},
               {QStringLiteral("1024x768"), QStringLiteral("1024x768")},
               {QStringLiteral("1280x800"), QStringLiteral("1280x800")},
               {QStringLiteral("1366x768"), QStringLiteral("1366x768")},
               {QStringLiteral("1600x900"), QStringLiteral("1600x900")},
               {QStringLiteral("1920x1080"), QStringLiteral("1920x1080")}},
              (m_cfg.screenW > 0 && m_cfg.screenH > 0)
                  ? QStringLiteral("%1x%2").arg(m_cfg.screenW).arg(m_cfg.screenH)
                  : QString());
    m_resolution->setToolTip(tr("Guest screen resolution — applied on the "
                                "next machine start."));

    m_heads = new QSpinBox(page);
    m_heads->setRange(1, 4);
    m_heads->setValue(qBound(1, m_cfg.heads, 4));
    m_heads->setSuffix(tr(" pcs"));

    m_gl3d = new QCheckBox(tr("3D acceleration (OpenGL, VirtIO VGA and QEMU window only)"),
                           page);
    m_gl3d->setChecked(m_cfg.gl3d);

    m_remote = new QCheckBox(tr("Remote display server (VNC)"), page);
    m_remote->setChecked(m_cfg.remoteDisplay);
    m_vncPort = new QSpinBox(page);
    m_vncPort->setRange(5900, 65535);
    m_vncPort->setValue(m_cfg.vncPort);
    m_vncPort->setEnabled(m_cfg.remoteDisplay);
    connect(m_remote, &QCheckBox::toggled, m_vncPort, &QWidget::setEnabled);

    m_capture = new QCheckBox(tr("Record session (screenshots)"), page);
    m_capture->setChecked(m_cfg.videoCapture);

    auto *form = new QFormLayout;
    form->setHorizontalSpacing(12);
    form->addRow(tr("Graphics controller:"), m_vga);
    form->addRow(tr("Video memory:"), m_vram);
    form->addRow(tr("Display window:"), m_displayMode);
    form->addRow(tr("Screen resolution:"), m_resolution);
    form->addRow(tr("Monitors:"), m_heads);
    form->addRow(QString(), m_gl3d);
    form->addRow(QString(), m_remote);
    form->addRow(tr("VNC port:"), m_vncPort);
    form->addRow(QString(), m_capture);

    auto *l = new QVBoxLayout(page);
    l->addLayout(form);
    l->addStretch();
    return page;
}

QWidget *VmSettingsDialog::buildStoragePage()
{
    auto *page = new QWidget;
    m_diskInfo = new QLabel(page);
    if (m_cfg.diskPath.isEmpty()) {
        m_diskInfo->setText(tr("Disk not created"));
    } else {
        const QFileInfo fi(m_cfg.diskPath);
        m_diskInfo->setText(
            QStringLiteral("%1 — %2 GB, qcow2").arg(fi.absoluteFilePath()).arg(m_cfg.diskGb));
    }
    m_diskInfo->setWordWrap(true);

    m_diskIf = new QComboBox(page);
    fillCombo(m_diskIf,
              {{tr("Auto (by OS type: Linux — VirtIO, others — IDE)"),
                QStringLiteral("auto")},
               {tr("IDE (universal, for legacy OSes)"), QStringLiteral("ide")},
               {tr("VirtIO (faster, needs guest drivers)"), QStringLiteral("virtio")}},
              m_cfg.diskIf.isEmpty() ? QStringLiteral("auto") : m_cfg.diskIf);
    m_diskIf->setToolTip(
        tr("If the guest does not see the disk, set IDE: many OSes "
           "(TempleOS, old systems) have no virtio-blk driver."));

    m_iso = new QLineEdit(m_cfg.isoPath, page);
    m_iso->setObjectName(QStringLiteral("isoEdit"));
    auto *isoBtn = new QPushButton(tr("Browse…"), page);
    connect(isoBtn, &QPushButton::clicked, this, &VmSettingsDialog::browseIso);
    auto *isoRow = new QHBoxLayout;
    isoRow->setContentsMargins(0, 0, 0, 0);
    isoRow->addWidget(m_iso, 1);
    isoRow->addWidget(isoBtn);

    m_floppy = new QLineEdit(m_cfg.floppyPath, page);
    auto *flpBtn = new QPushButton(tr("Browse…"), page);
    connect(flpBtn, &QPushButton::clicked, this, &VmSettingsDialog::browseFloppy);
    auto *flpRow = new QHBoxLayout;
    flpRow->setContentsMargins(0, 0, 0, 0);
    flpRow->addWidget(m_floppy, 1);
    flpRow->addWidget(flpBtn);

    m_diskCache = new QComboBox(page);
    fillCombo(m_diskCache,
              {{tr("Default (as in QEMU)"), QStringLiteral("default")},
               {tr("none — no caching"), QStringLiteral("none")},
               {tr("writethrough — write straight to disk"), QStringLiteral("writethrough")},
               {tr("writeback — write through cache"), QStringLiteral("writeback")}},
              m_cfg.diskCache);

    m_diskAio = new QComboBox(page);
    QList<QPair<QString, QString>> aioModes = {
        {tr("Default"), QStringLiteral("default")},
        {tr("threads — thread pool (recommended)"), QStringLiteral("threads")},
    };
#if defined(Q_OS_LINUX)
    // native (O_DIRECT) and io_uring are Linux-only host AIO backends.
    aioModes << qMakePair(tr("native — O_DIRECT"), QStringLiteral("native"))
             << qMakePair(QStringLiteral("io_uring"), QStringLiteral("io_uring"));
#endif
    fillCombo(m_diskAio, aioModes, m_cfg.diskAio);

    m_diskDiscard = new QCheckBox(
        tr("Pass TRIM/UNMAP to the guest (for SSDs and thin images)"), page);
    m_diskDiscard->setChecked(m_cfg.diskDiscard);

    auto *form = new QFormLayout;
    form->setHorizontalSpacing(12);
    form->addRow(tr("Hard disk:"), m_diskInfo);
    form->addRow(tr("Disk controller:"), m_diskIf);
    form->addRow(tr("Optical drive:"), isoRow);
    form->addRow(tr("Floppy drive:"), flpRow);

    auto *ioGroup = new QGroupBox(tr("Disk I/O"), page);
    auto *ioForm = new QFormLayout(ioGroup);
    ioForm->setHorizontalSpacing(12);
    ioForm->addRow(tr("Cache:"), m_diskCache);
    ioForm->addRow(tr("Host AIO:"), m_diskAio);
    ioForm->addRow(QString(), m_diskDiscard);

    auto *l = new QVBoxLayout(page);
    l->addLayout(form);
    l->addWidget(ioGroup);
    l->addStretch();
    return page;
}

QWidget *VmSettingsDialog::buildAudioPage()
{
    auto *page = new QWidget;
    m_audioDriver = new QComboBox(page);
    QList<QPair<QString, QString>> audioDrivers = {
        {tr("Auto (recommended)"), QStringLiteral("auto")},
    };
#if defined(Q_OS_WIN)
    audioDrivers << qMakePair(tr("DirectSound"), QStringLiteral("dsound"))
                 << qMakePair(tr("WASAPI"), QStringLiteral("wasapi"))
                 << qMakePair(QStringLiteral("SDL"), QStringLiteral("sdl"));
#elif defined(Q_OS_MACOS)
    audioDrivers << qMakePair(tr("CoreAudio"), QStringLiteral("coreaudio"))
                 << qMakePair(QStringLiteral("SDL"), QStringLiteral("sdl"));
#else
    audioDrivers << qMakePair(QStringLiteral("PipeWire"), QStringLiteral("pipewire"))
                 << qMakePair(QStringLiteral("PulseAudio"), QStringLiteral("pa"))
                 << qMakePair(QStringLiteral("ALSA"), QStringLiteral("alsa"))
                 << qMakePair(QStringLiteral("SDL"), QStringLiteral("sdl"));
#endif
    audioDrivers << qMakePair(tr("Disabled"), QStringLiteral("none"));
    fillCombo(m_audioDriver, audioDrivers, m_cfg.audioDriver);

    m_audioCtrl = new QComboBox(page);
    fillCombo(m_audioCtrl,
              {{tr("Auto (by OS type)"), QStringLiteral("auto")},
               {tr("PC speaker (TempleOS, DOS)"), QStringLiteral("pcspk")},
               {tr("ICH9 Intel HDA"), QStringLiteral("ich9")},
               {tr("ICH AC97"), QStringLiteral("ac97")},
               {tr("SB16"), QStringLiteral("sb16")},
               {tr("ES1370"), QStringLiteral("es1370")}},
              m_cfg.audioController);

    auto *form = new QFormLayout;
    form->setHorizontalSpacing(12);
    form->addRow(tr("Audio driver:"), m_audioDriver);
    form->addRow(tr("Audio controller:"), m_audioCtrl);

    auto *l = new QVBoxLayout(page);
    l->addLayout(form);
    l->addStretch();
    return page;
}

QWidget *VmSettingsDialog::buildNetworkPage()
{
    auto *page = new QWidget;
    m_nicModel = new QComboBox(page);
    fillCombo(m_nicModel,
              {{tr("Auto (by OS type)"), QStringLiteral("auto")},
               {tr("Intel PRO/1000 T Server"), QStringLiteral("e1000")},
               {tr("Intel PRO/1000 MT Desktop"), QStringLiteral("e1000e")},
               {tr("Realtek RTL8139"), QStringLiteral("rtl8139")},
               {tr("VirtIO network"), QStringLiteral("virtio")},
               {tr("VMware vmxnet3"), QStringLiteral("vmxnet3")}},
              m_cfg.nicModel);

    m_nicMode = new QComboBox(page);
    QList<QPair<QString, QString>> nicModes = {
        {tr("NAT"), QStringLiteral("nat")},
    };
#ifdef Q_OS_LINUX
    // QEMU's bridge helper (br0) is Linux-only.
    nicModes << qMakePair(tr("Bridge (br0)"), QStringLiteral("bridge"));
#endif
    nicModes << qMakePair(tr("Disabled"), QStringLiteral("none"));
    fillCombo(m_nicMode, nicModes, m_cfg.nicMode);

    m_mac = new QLineEdit(m_cfg.macAddress, page);
    m_mac->setPlaceholderText(tr("52:54:00:12:34:56 (leave empty for QEMU to assign)"));

    m_hostfwd = new QListWidget(page);
    for (const QString &rule : m_cfg.hostfwd) {
        auto *item = new QListWidgetItem(rule, m_hostfwd);
        item->setData(Qt::UserRole, rule);
    }
    m_hostfwdEdit = new QLineEdit(page);
    m_hostfwdEdit->setPlaceholderText(tr("tcp::2222-:22 — host 2222 → guest 22"));
    auto *addBtn = new QPushButton(tr("Add"), page);
    auto *delBtn = new QPushButton(tr("Remove"), page);
    connect(addBtn, &QPushButton::clicked, this, &VmSettingsDialog::addHostfwdRule);
    connect(delBtn, &QPushButton::clicked, this, &VmSettingsDialog::removeHostfwdRule);
    connect(m_hostfwdEdit, &QLineEdit::returnPressed, this,
            &VmSettingsDialog::addHostfwdRule);
    auto *ruleRow = new QHBoxLayout;
    ruleRow->setContentsMargins(0, 0, 0, 0);
    ruleRow->addWidget(m_hostfwdEdit, 1);
    ruleRow->addWidget(addBtn);
    ruleRow->addWidget(delBtn);

    auto *form = new QFormLayout;
    form->setHorizontalSpacing(12);
    form->addRow(tr("Adapter 1:"), m_nicModel);
    form->addRow(tr("Attachment:"), m_nicMode);
    form->addRow(tr("MAC address:"), m_mac);
    form->addRow(tr("Port forwarding:"), m_hostfwd);
    form->addRow(QString(), ruleRow);

    auto *note = new QLabel(
        tr("Forwarding works in NAT mode. QEMU syntax: "
           "[tcp|udp]:[host-address]:host-port-[guest-address]:guest-port."), page);
    note->setWordWrap(true);
    note->setStyleSheet(QStringLiteral("color:#57606a;"));

    auto *l = new QVBoxLayout(page);
    l->addLayout(form);
    l->addWidget(note);
    l->addStretch();
    return page;
}

QWidget *VmSettingsDialog::buildUsbPage()
{
    auto *page = new QWidget;
    m_usb = new QCheckBox(tr("Enable USB xHCI controller (USB 3.0)"), page);
    m_usb->setChecked(m_cfg.usbEnabled);

    m_usbFilters = new QListWidget(page);
    for (const QString &filter : m_cfg.usbFilters) {
        const QStringList parts = filter.split(QLatin1Char('|'));
        QString text = parts.value(0);
        if (parts.size() > 1 && !parts.value(1).isEmpty())
            text += QLatin1Char(':') + parts.value(1);
        auto *item = new QListWidgetItem(text, m_usbFilters);
        item->setData(Qt::UserRole, filter);
    }

    m_usbVendor = new QLineEdit(page);
    m_usbVendor->setMaxLength(4);
    m_usbVendor->setPlaceholderText(tr("VID (e.g. 046d)"));
    m_usbProduct = new QLineEdit(page);
    m_usbProduct->setMaxLength(4);
    m_usbProduct->setPlaceholderText(tr("PID (e.g. 0825)"));

    auto *addFilter = new QPushButton(tr("Add"), page);
    auto *delFilter = new QPushButton(tr("Remove"), page);
    connect(addFilter, &QPushButton::clicked, this, [this]() {
        const QString vid = m_usbVendor->text().trimmed();
        const QString pid = m_usbProduct->text().trimmed();
        const QRegularExpression hex4(QStringLiteral("^[0-9A-Fa-f]{4}$"));
        if (!hex4.match(vid).hasMatch()) {
            QMessageBox::warning(this, tr("USB filter"),
                                 tr("VID must be four hexadecimal digits (e.g. 046d)."));
            return;
        }
        if (!pid.isEmpty() && !hex4.match(pid).hasMatch()) {
            QMessageBox::warning(this, tr("USB filter"),
                                 tr("PID must be four hexadecimal digits (e.g. 0825)."));
            return;
        }
        const QString entry = vid.toLower() + QLatin1Char('|') + pid.toLower();
        QString text = vid.toLower();
        if (!pid.isEmpty())
            text += QLatin1Char(':') + pid.toLower();
        auto *item = new QListWidgetItem(text, m_usbFilters);
        item->setData(Qt::UserRole, entry);
        m_usbVendor->clear();
        m_usbProduct->clear();
        m_usbVendor->setFocus();
    });
    connect(delFilter, &QPushButton::clicked, this,
            [this]() { delete m_usbFilters->takeItem(m_usbFilters->currentRow()); });

    auto *filterRow = new QHBoxLayout;
    filterRow->setContentsMargins(0, 0, 0, 0);
    filterRow->addWidget(m_usbVendor);
    filterRow->addWidget(new QLabel(QStringLiteral(":"), page));
    filterRow->addWidget(m_usbProduct);
    filterRow->addWidget(addFilter);
    filterRow->addWidget(delFilter);

    auto *note = new QLabel(
        tr("Only devices with the given VID/PID are passed through "
           "(filtering happens in QEMU, as in VirtualBox)."), page);
    note->setWordWrap(true);
    note->setStyleSheet(QStringLiteral("color:#57606a;"));

    auto *form = new QFormLayout;
    form->setHorizontalSpacing(12);
    form->addRow(QString(), m_usb);
    form->addRow(tr("Device filters:"), m_usbFilters);
    form->addRow(QString(), filterRow);

    auto *l = new QVBoxLayout(page);
    l->addLayout(form);
    l->addWidget(note);
    l->addStretch();
    return page;
}

QWidget *VmSettingsDialog::buildFoldersPage()
{
    auto *page = new QWidget;
    m_folders = new QListWidget(page);
    for (const QString &sf : m_cfg.sharedFolders) {
        const QStringList parts = sf.split(QLatin1Char('|'));
        auto *item = new QListWidgetItem(
            parts.size() == 2 ? QStringLiteral("%1 → %2").arg(parts.at(0), parts.at(1))
                              : sf,
            m_folders);
        item->setData(Qt::UserRole, sf);
    }

    auto *addBtn = new QPushButton(tr("Add…"), page);
    auto *delBtn = new QPushButton(tr("Remove"), page);
    connect(addBtn, &QPushButton::clicked, this, &VmSettingsDialog::addSharedFolder);
    connect(delBtn, &QPushButton::clicked, this, &VmSettingsDialog::removeSharedFolder);

    auto *btns = new QVBoxLayout;
    btns->setContentsMargins(0, 0, 0, 0);
    btns->addWidget(addBtn);
    btns->addWidget(delBtn);
    btns->addStretch();

    auto *row = new QHBoxLayout;
    row->addWidget(m_folders, 1);
    row->addLayout(btns);

    auto *note = new QLabel(
        tr("The folder is mounted in the guest as a 9p filesystem with the tag from the list."), page);
    note->setWordWrap(true);
    note->setStyleSheet(QStringLiteral("color:#57606a;"));

    auto *l = new QVBoxLayout(page);
    l->addLayout(row);
    l->addWidget(note);
    return page;
}

QWidget *VmSettingsDialog::buildExtraPage()
{
    auto *page = new QWidget;
    m_serialLog = new QCheckBox(
        tr("Serial console to the log file (boot debugging)"), page);
    m_serialLog->setChecked(m_cfg.serialLog);

    m_extraArgs = new QPlainTextEdit(page);
    m_extraArgs->setPlainText(m_cfg.extraArgs);
    m_extraArgs->setPlaceholderText(
        tr("For example: -smp 4 -vnc :1 -device virtio-9p-pci"));
    QFont mono = m_extraArgs->font();
    mono.setFamily(QStringLiteral("Monospace"));
    m_extraArgs->setFont(mono);
    m_extraArgs->setMaximumHeight(140);

    auto *note = new QLabel(
        tr("The string is split like a command and appended to the QEMU command "
           "line — it can override any option. Check the result in the "
           "\"Show QEMU Command\" dialog."), page);
    note->setWordWrap(true);
    note->setStyleSheet(QStringLiteral("color:#57606a;"));

    auto *l = new QVBoxLayout(page);
    l->addWidget(m_serialLog);
    l->addWidget(m_extraArgs, 1);
    l->addWidget(note);
    return page;
}

void VmSettingsDialog::selectCategory(int row)
{
    if (row < 0 || row >= m_categoryTitles.size())
        return;
    m_title->setText(m_categoryTitles.at(row));
    m_pages->setCurrentIndex(row);
}

void VmSettingsDialog::advancedToggled(bool on)
{
    const bool present = m_categories->count() > m_advancedRow;
    if (on && !present) {
        new QListWidgetItem(Icons::category(QStringLiteral("extra")),
                            m_categoryTitles.value(m_advancedRow), m_categories);
    } else if (!on && present) {
        if (m_categories->currentRow() == m_advancedRow)
            m_categories->setCurrentRow(0);
        delete m_categories->takeItem(m_advancedRow);
    }
    if (!on && m_pages->currentIndex() > m_advancedRow)
        m_pages->setCurrentIndex(0);
    selectCategory(m_categories->currentRow());
}

void VmSettingsDialog::memoryFromSlider(int value)
{
    m_memory->blockSignals(true);
    m_memory->setValue(value);
    m_memory->blockSignals(false);
}

void VmSettingsDialog::syncMemorySlider(int value)
{
    m_memorySlider->blockSignals(true);
    m_memorySlider->setValue(qBound(128, value, 16384));
    m_memorySlider->blockSignals(false);
}

QString VmSettingsDialog::bootOrderFromList() const
{
    QString out;
    for (int i = 0; i < m_bootList->count(); ++i) {
        const auto *item = m_bootList->item(i);
        if (item->checkState() == Qt::Checked)
            out += item->data(Qt::UserRole).toString();
    }
    return out.isEmpty() ? QStringLiteral("c") : out;
}

void VmSettingsDialog::bootListFromOrder(const QString &order)
{
    const QString letters = VmConfig::normalizeBootOrder(order);
    for (int i = 0; i < m_bootList->count(); ++i) {
        auto *item = m_bootList->item(i);
        item->setCheckState(letters.contains(item->data(Qt::UserRole).toString())
                                ? Qt::Checked
                                : Qt::Unchecked);
    }
}

void VmSettingsDialog::bootMove(int delta)
{
    const int row = m_bootList->currentRow();
    if (row < 0)
        return;
    const int target = row + delta;
    if (target < 0 || target >= m_bootList->count())
        return;
    auto *item = m_bootList->takeItem(row);
    m_bootList->insertItem(target, item);
    m_bootList->setCurrentRow(target);
}

// Existence of the ISO path currently shown in the field. The result is cached
// for that exact text: validation runs on every key press, and a stat on
// /mnt/c (WSL drvfs) costs ~3 ms. The cache is keyed by the text itself, so it
// can never go stale — changing the path forces a fresh check.
bool VmSettingsDialog::isoExists()
{
    const QString path = m_iso->text().trimmed();
    if (path != m_isoChecked) {
        m_isoChecked = path;
        m_isoExists = QFileInfo::exists(path);
    }
    return m_isoExists;
}

void VmSettingsDialog::updateValidation()
{
    QString msg;
    if (m_name->text().trimmed().isEmpty()) {
        msg = tr("the machine name cannot be empty");
    } else if (!m_iso->text().trimmed().isEmpty() && !isoExists()) {
        msg = tr("image file not found: %1").arg(m_iso->text().trimmed());
    }

    if (msg.isEmpty()) {
        m_validation->clear();
    } else {
        m_validation->setText(tr("Invalid settings detected: %1").arg(msg));
    }
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(msg.isEmpty());
}

void VmSettingsDialog::browseIso()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Choose a disk image"), QString(),
        tr("Disk images (*.iso *.img *.qcow2);;All files (*)"));
    if (!path.isEmpty()) {
        m_iso->setText(path);
        updateValidation();
    }
}

void VmSettingsDialog::browseFloppy()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Choose a floppy image"), QString(),
        tr("Disk images (*.img *.ima);;All files (*)"));
    if (!path.isEmpty())
        m_floppy->setText(path);
}

void VmSettingsDialog::addSharedFolder()
{
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Choose a folder"));
    if (dir.isEmpty())
        return;

    QString tag = QFileInfo(dir).fileName();
    tag.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_]")), QStringLiteral("_"));
    if (tag.isEmpty())
        tag = QStringLiteral("share");

    QString unique = tag;
    int n = 1;
    auto exists = [this](const QString &t) {
        for (int i = 0; i < m_folders->count(); ++i) {
            if (m_folders->item(i)->data(Qt::UserRole).toString().endsWith(
                    QLatin1Char('|') + t))
                return true;
        }
        return false;
    };
    while (exists(unique))
        unique = tag + QString::number(++n);

    const QString entry = dir + QLatin1Char('|') + unique;
    auto *item = new QListWidgetItem(QStringLiteral("%1 → %2").arg(dir, unique), m_folders);
    item->setData(Qt::UserRole, entry);
}

void VmSettingsDialog::removeSharedFolder()
{
    delete m_folders->takeItem(m_folders->currentRow());
}

void VmSettingsDialog::addHostfwdRule()
{
    const QString rule = m_hostfwdEdit->text().trimmed();
    if (rule.isEmpty())
        return;
    if (!rule.contains(QLatin1Char('-'))) {
        QMessageBox::warning(this, tr("Port forwarding"),
                             tr("Expected format: tcp::2222-:22"));
        return;
    }
    auto *item = new QListWidgetItem(rule, m_hostfwd);
    item->setData(Qt::UserRole, rule);
    m_hostfwdEdit->clear();
}

void VmSettingsDialog::removeHostfwdRule()
{
    delete m_hostfwd->takeItem(m_hostfwd->currentRow());
}

void VmSettingsDialog::apply()
{
    const QString name = m_name->text().trimmed();
    if (!name.isEmpty())
        m_cfg.name = name;

    const QStringList osParts = m_os->currentData().toString().split(QLatin1Char('|'));
    if (osParts.size() >= 2) {
        m_cfg.osKey = osParts.at(0);
        m_cfg.osLabel = osParts.at(1);
        m_cfg.osIcon = osParts.value(2);
    }
    m_cfg.description = m_description->toPlainText();

    m_cfg.memoryMb = m_memory->value();
    m_cfg.cpus = m_cpus->value();
    m_cfg.bootOrder = bootOrderFromList();
    m_cfg.machine = m_chipset->currentData().toString();
    m_cfg.pointing = m_pointing->currentData().toString();
    m_cfg.uefi = m_uefi->isChecked();
    m_cfg.rtcBase = m_utc->isChecked() ? QStringLiteral("utc") : QStringLiteral("localtime");
    m_cfg.cpuModel = m_cpuModel->currentData().toString();
    m_cfg.useKvm = m_useKvm->isChecked();

    m_cfg.vga = m_vga->currentData().toString();
    m_cfg.vramMb = m_vram->value();
    m_cfg.displayMode = m_displayMode->currentData().toString();
    const QStringList res =
        m_resolution->currentData().toString().split(QLatin1Char('x'));
    m_cfg.screenW = res.size() == 2 ? res.at(0).toInt() : 0;
    m_cfg.screenH = res.size() == 2 ? res.at(1).toInt() : 0;
    m_cfg.heads = m_heads->value();
    m_cfg.gl3d = m_gl3d->isChecked();
    m_cfg.remoteDisplay = m_remote->isChecked();
    m_cfg.vncPort = m_vncPort->value();
    m_cfg.videoCapture = m_capture->isChecked();

    m_cfg.isoPath = m_iso->text().trimmed();
    m_cfg.floppyPath = m_floppy->text().trimmed();
    m_cfg.diskIf = m_diskIf->currentData().toString();
    m_cfg.diskCache = m_diskCache->currentData().toString();
    m_cfg.diskAio = m_diskAio->currentData().toString();
    m_cfg.diskDiscard = m_diskDiscard->isChecked();

    m_cfg.audioDriver = m_audioDriver->currentData().toString();
    m_cfg.audioController = m_audioCtrl->currentData().toString();
    m_cfg.nicModel = m_nicModel->currentData().toString();
    m_cfg.nicMode = m_nicMode->currentData().toString();
    m_cfg.macAddress = m_mac->text().trimmed();
    m_cfg.hostfwd.clear();
    for (int i = 0; i < m_hostfwd->count(); ++i)
        m_cfg.hostfwd.append(m_hostfwd->item(i)->data(Qt::UserRole).toString());
    m_cfg.usbEnabled = m_usb->isChecked();
    m_cfg.usbFilters.clear();
    for (int i = 0; i < m_usbFilters->count(); ++i)
        m_cfg.usbFilters.append(m_usbFilters->item(i)->data(Qt::UserRole).toString());

    m_cfg.sharedFolders.clear();
    for (int i = 0; i < m_folders->count(); ++i)
        m_cfg.sharedFolders.append(m_folders->item(i)->data(Qt::UserRole).toString());
    m_cfg.serialLog = m_serialLog->isChecked();
    m_cfg.extraArgs = m_extraArgs->toPlainText().trimmed();
}
