#pragma once

#include "vmconfig.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSlider;
class QSpinBox;
class QStackedWidget;
class QWidget;

// Virtual machine settings in the spirit of VirtualBox:
// a list of categories with icons on the left, a title and content on
// the right (the System category also has tabs), validation and OK/Cancel at the bottom.
class VmSettingsDialog : public QDialog {
    Q_OBJECT
public:
    explicit VmSettingsDialog(VmConfig cfg, QWidget *parent = nullptr);

    VmConfig config() const { return m_cfg; }

private slots:
    void selectCategory(int row);
    void advancedToggled(bool on);
    void browseIso();
    void browseFloppy();
    void addSharedFolder();
    void removeSharedFolder();
    void bootMove(int delta);
    void addHostfwdRule();
    void removeHostfwdRule();
    void memoryFromSlider(int value);
    void syncMemorySlider(int value);

private:
    void apply();
    void updateValidation();
    // Existence of the current ISO path, cached until the path changes.
    bool isoExists();
    QString bootOrderFromList() const;
    void bootListFromOrder(const QString &order);
    QWidget *buildSystemPage();
    QWidget *buildDisplayPage();
    QWidget *buildStoragePage();
    QWidget *buildAudioPage();
    QWidget *buildNetworkPage();
    QWidget *buildUsbPage();
    QWidget *buildFoldersPage();
    QWidget *buildExtraPage();
    void fillOsCombo();

    VmConfig m_cfg;

    QListWidget *m_categories = nullptr;
    QStackedWidget *m_pages = nullptr;
    QLabel *m_title = nullptr;
    QLabel *m_validation = nullptr;
    QDialogButtonBox *m_buttons = nullptr;
    QCheckBox *m_advanced = nullptr;
    QStringList m_categoryTitles;

    QLineEdit *m_name = nullptr;
    QComboBox *m_os = nullptr;
    QPlainTextEdit *m_description = nullptr;

    QSlider *m_memorySlider = nullptr;
    QSpinBox *m_memory = nullptr;
    QListWidget *m_bootList = nullptr;
    QComboBox *m_chipset = nullptr;
    QComboBox *m_pointing = nullptr;
    QCheckBox *m_uefi = nullptr;
    QCheckBox *m_utc = nullptr;
    QSpinBox *m_cpus = nullptr;
    QComboBox *m_cpuModel = nullptr;
    QCheckBox *m_useKvm = nullptr;
    QLabel *m_kvmInfo = nullptr;

    QComboBox *m_vga = nullptr;
    QSpinBox *m_vram = nullptr;
    QComboBox *m_displayMode = nullptr;
    QComboBox *m_resolution = nullptr;
    QSpinBox *m_heads = nullptr;
    QCheckBox *m_gl3d = nullptr;
    QCheckBox *m_remote = nullptr;
    QSpinBox *m_vncPort = nullptr;
    QCheckBox *m_capture = nullptr;

    QLabel *m_diskInfo = nullptr;
    QComboBox *m_diskIf = nullptr;
    QLineEdit *m_iso = nullptr;
    QLineEdit *m_floppy = nullptr;
    QComboBox *m_diskCache = nullptr;
    QComboBox *m_diskAio = nullptr;
    QCheckBox *m_diskDiscard = nullptr;
    // Cached result of the ISO existence check, valid only while the text
    // it was computed for is unchanged (validation runs on every key press).
    QString m_isoChecked;
    bool m_isoExists = false;

    QComboBox *m_audioDriver = nullptr;
    QComboBox *m_audioCtrl = nullptr;

    QComboBox *m_nicModel = nullptr;
    QComboBox *m_nicMode = nullptr;
    QLineEdit *m_mac = nullptr;
    QListWidget *m_hostfwd = nullptr;
    QLineEdit *m_hostfwdEdit = nullptr;

    QCheckBox *m_usb = nullptr;
    QListWidget *m_usbFilters = nullptr;
    QLineEdit *m_usbVendor = nullptr;
    QLineEdit *m_usbProduct = nullptr;

    QListWidget *m_folders = nullptr;

    QCheckBox *m_serialLog = nullptr;
    QPlainTextEdit *m_extraArgs = nullptr;

    int m_advancedRow = -1;   // the "Advanced" category row
};
