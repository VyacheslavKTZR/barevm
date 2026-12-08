#include "createdialog.h"

#include "icons.h"

#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QUuid>

namespace {

QString sanitizeFileName(const QString &name)
{
    QString out;
    for (const QChar ch : name) {
        if (ch.isLetterOrNumber() || ch == QLatin1Char('-') || ch == QLatin1Char('_'))
            out += ch;
        else if (ch.isSpace())
            out += QLatin1Char('_');
    }
    return out.isEmpty() ? QStringLiteral("vm") : out;
}

const char *kTitleStyle = "color:#0a5dc2; font-size:17px; font-weight:600;";

} // namespace

CreateVmDialog::CreateVmDialog(const QString &disksDir, QWidget *parent)
    : QDialog(parent)
    , m_disksDir(disksDir)
    , m_id(QUuid::createUuid().toString(QUuid::WithoutBraces).left(8))
    , m_folder(disksDir)
{
    setWindowTitle(tr("Create Virtual Machine"));
    setModal(true);
    resize(640, 560);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(18, 12, 18, 12);

    auto *header = new QHBoxLayout;
    m_back = new QPushButton(QStringLiteral("←"), this);
    m_back->setFlat(true);
    m_back->setFixedSize(30, 28);
    m_back->setFont(QFont(QString(), 15));
    m_back->setVisible(false);
    connect(m_back, &QPushButton::clicked, this, &CreateVmDialog::backClicked);
    auto *caption = new QLabel(tr("Create a virtual machine"), this);
    caption->setStyleSheet(QStringLiteral("color:#57606a;"));
    header->addWidget(m_back);
    header->addWidget(caption);
    header->addStretch();
    root->addLayout(header);

    m_stack = new QStackedWidget(this);

    m_pageOs = new QWidget(m_stack);
    m_osLayout = new QVBoxLayout(m_pageOs);
    m_osLayout->setContentsMargins(0, 10, 0, 0);

    auto *title = new QLabel(tr("Specify name and OS type"), m_pageOs);
    title->setStyleSheet(QString::fromUtf8(kTitleStyle));
    auto *desc = new QLabel(
        tr("Please specify the name and location of the new virtual machine "
           "and choose the type of operating system you are going to install "
           "on it. The name you provide will be used to identify this "
           "machine."), m_pageOs);
    desc->setWordWrap(true);
    desc->setStyleSheet(QStringLiteral("color:#3c434a;"));
    m_osLayout->addWidget(title);
    m_osLayout->addWidget(desc);

    m_name = new QLineEdit(m_pageOs);
    m_folderEdit = new QLineEdit(m_folder, m_pageOs);
    auto *folderBtn = new QPushButton(tr("Browse…"), m_pageOs);
    connect(folderBtn, &QPushButton::clicked, this, &CreateVmDialog::browseFolder);
    auto *folderRow = new QHBoxLayout;
    folderRow->setContentsMargins(0, 0, 0, 0);
    folderRow->addWidget(m_folderEdit, 1);
    folderRow->addWidget(folderBtn);

    m_type = new QComboBox(m_pageOs);
    m_type->addItem(tr("Microsoft Windows"), QStringLiteral("windows"));
    m_type->addItem(tr("Linux"), QStringLiteral("linux"));
    m_type->addItem(tr("BSD"), QStringLiteral("bsd"));
    m_type->addItem(tr("Other"), QStringLiteral("other"));
    m_type->setCurrentIndex(1);

    m_version = new QComboBox(m_pageOs);
    m_version->setIconSize(QSize(24, 24));
    m_versionIcon = new QLabel(m_pageOs);
    m_versionIcon->setFixedSize(52, 52);
    m_versionIcon->setAlignment(Qt::AlignCenter);

    auto *verRow = new QHBoxLayout;
    verRow->setContentsMargins(0, 0, 0, 0);
    verRow->addWidget(m_version, 1);
    verRow->addWidget(m_versionIcon, 0, Qt::AlignVCenter);

    auto *form = new QFormLayout;
    form->setHorizontalSpacing(12);
    form->addRow(tr("Name:"), m_name);
    form->addRow(tr("Machine folder:"), folderRow);
    form->addRow(tr("Type:"), m_type);
    form->addRow(tr("Version:"), verRow);
    m_osLayout->addLayout(form);
    m_osLayout->addStretch(1);
    m_stack->addWidget(m_pageOs);

    m_pageHw = new QWidget(m_stack);
    m_hwLayout = new QVBoxLayout(m_pageHw);
    m_hwLayout->setContentsMargins(0, 10, 0, 0);
    auto *title2 = new QLabel(tr("Hardware"), m_pageHw);
    title2->setStyleSheet(QString::fromUtf8(kTitleStyle));
    m_hwLayout->addWidget(title2);

    m_hwBlock = buildHardwareBlock();
    m_hwLayout->addWidget(m_hwBlock);
    m_hwLayout->addStretch(1);
    m_stack->addWidget(m_pageHw);

    root->addWidget(m_stack, 1);

    auto *btnRow = new QHBoxLayout;
    m_expertBtn = new QPushButton(tr("Expert mode"), this);
    m_next = new QPushButton(tr("Next"), this);
    m_next->setDefault(true);
    auto *cancel = new QPushButton(tr("Cancel"), this);
    btnRow->addWidget(m_expertBtn);
    btnRow->addStretch();
    btnRow->addWidget(m_next);
    btnRow->addWidget(cancel);
    root->addLayout(btnRow);

    connect(m_next, &QPushButton::clicked, this, &CreateVmDialog::nextClicked);
    connect(m_expertBtn, &QPushButton::clicked, this, &CreateVmDialog::expertClicked);
    connect(cancel, &QPushButton::clicked, this, &CreateVmDialog::reject);
    connect(m_type, &QComboBox::currentIndexChanged, this,
            &CreateVmDialog::typeChanged);
    connect(m_version, &QComboBox::currentIndexChanged, this,
            &CreateVmDialog::versionChanged);

    fillVersions(m_type->currentData().toString());
    updateVersionIcon();
    m_name->setFocus();
}

QWidget *CreateVmDialog::buildHardwareBlock()
{
    auto *w = new QWidget;

    m_memory = new QSpinBox(w);
    m_memory->setRange(128, 1048576);
    m_memory->setSingleStep(128);
    m_memory->setValue(2048);
    m_memory->setSuffix(tr(" MB"));

    m_cpus = new QSpinBox(w);
    m_cpus->setRange(1, 64);
    m_cpus->setValue(2);
    m_cpus->setSuffix(tr(" pcs"));

    m_diskSize = new QSpinBox(w);
    m_diskSize->setRange(1, 4096);
    m_diskSize->setValue(20);
    m_diskSize->setSuffix(tr(" GB"));

    m_iso = new QLineEdit(w);
    m_iso->setPlaceholderText(tr("Optional: installation disk image"));
    auto *isoBtn = new QPushButton(tr("Browse…"), w);
    connect(isoBtn, &QPushButton::clicked, this, &CreateVmDialog::browseIso);
    auto *isoRow = new QHBoxLayout;
    isoRow->setContentsMargins(0, 0, 0, 0);
    isoRow->addWidget(m_iso, 1);
    isoRow->addWidget(isoBtn);

    auto *form = new QFormLayout(w);
    form->setHorizontalSpacing(12);
    form->addRow(tr("Memory:"), m_memory);
    form->addRow(tr("Processors:"), m_cpus);
    form->addRow(tr("Disk size:"), m_diskSize);
    form->addRow(tr("Installation image:"), isoRow);
    return w;
}

void CreateVmDialog::fillVersions(const QString &family, const QString &keepLabel)
{
    m_version->blockSignals(true);
    m_version->clear();
    for (const auto &o : Icons::osChoices()) {
        if (o.family != family)
            continue;
        m_version->addItem(Icons::osIcon(o.iconId.isEmpty() ? o.family : o.iconId, 24),
                           o.label,
                           o.family + QLatin1Char('|') + o.label + QLatin1Char('|')
                               + o.iconId);
    }
    int idx = m_version->findText(keepLabel);
    m_version->setCurrentIndex(idx >= 0 ? idx : 0);
    m_version->blockSignals(false);
}

void CreateVmDialog::updateVersionIcon()
{
    const QStringList p = m_version->currentData().toString().split(QLatin1Char('|'));
    const QString iconId = p.value(2);
    const QString family = p.value(0);
    m_versionIcon->setPixmap(
        Icons::osIcon(iconId.isEmpty() ? family : iconId, 48).pixmap(48, 48));
}

void CreateVmDialog::typeChanged(int)
{
    fillVersions(m_type->currentData().toString());
    updateVersionIcon();
}

void CreateVmDialog::versionChanged(int)
{
    updateVersionIcon();
}

void CreateVmDialog::browseIso()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Choose a disk image"), QString(),
        tr("Disk images (*.iso *.img *.qcow2);;All files (*)"));
    if (!path.isEmpty())
        m_iso->setText(path);
}

void CreateVmDialog::browseFolder()
{
    const QString dir = QFileDialog::getExistingDirectory(
        this, tr("Choose the machine folder"), m_folderEdit->text());
    if (!dir.isEmpty())
        m_folderEdit->setText(dir);
}

bool CreateVmDialog::validate()
{
    if (m_name->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, tr("Create machine"),
                             tr("Please specify the virtual machine name."));
        m_name->setFocus();
        return false;
    }
    const QString iso = m_iso->text().trimmed();
    if (!iso.isEmpty() && !QFileInfo::exists(iso)) {
        QMessageBox::warning(this, tr("Create machine"),
                             tr("Image file not found:\n%1").arg(iso));
        return false;
    }
    return true;
}

void CreateVmDialog::nextClicked()
{
    if (m_stack->currentIndex() == 0) {
        if (!validate())
            return;
        m_stack->setCurrentIndex(1);
        m_back->setVisible(true);
        m_next->setText(tr("Create"));
    } else {
        accept();
    }
}

void CreateVmDialog::backClicked()
{
    m_stack->setCurrentIndex(0);
    m_back->setVisible(false);
    m_next->setText(tr("Next"));
}

void CreateVmDialog::expertClicked()
{
    m_expert = !m_expert;
    if (m_expert) {
        // hardware moves to the first page
        m_hwLayout->removeWidget(m_hwBlock);
        m_osLayout->insertWidget(3, m_hwBlock);
        m_expertBtn->setText(tr("Basic mode"));
        m_stack->setCurrentIndex(0);
        m_back->setVisible(false);
        m_next->setText(tr("Create"));
    } else {
        m_osLayout->removeWidget(m_hwBlock);
        m_hwLayout->insertWidget(1, m_hwBlock);
        m_expertBtn->setText(tr("Expert mode"));
        m_stack->setCurrentIndex(0);
        m_back->setVisible(false);
        m_next->setText(tr("Next"));
    }
}

void CreateVmDialog::accept()
{
    if (!validate())
        return;

    const QStringList p = m_version->currentData().toString().split(QLatin1Char('|'));
    QString folder = m_folderEdit->text().trimmed();
    if (folder.isEmpty())
        folder = m_disksDir;
    QDir().mkpath(folder);

    m_result = VmConfig();
    m_result.id = m_id;
    m_result.name = m_name->text().trimmed();
    m_result.osKey = p.value(0);
    m_result.osLabel = p.value(1);
    m_result.osIcon = p.value(2);
    m_result.machineDir = folder;
    m_result.memoryMb = m_memory->value();
    m_result.cpus = m_cpus->value();
    m_result.diskGb = m_diskSize->value();
    m_result.isoPath = m_iso->text().trimmed();
    m_result.diskPath = folder + QLatin1Char('/') + sanitizeFileName(m_result.name)
                        + QLatin1Char('-') + m_id + QStringLiteral(".qcow2");
    m_result.createdAt = QDateTime::currentDateTime().toString(Qt::ISODate);

    QDialog::accept();
}

VmConfig CreateVmDialog::config() const
{
    return m_result;
}
