#pragma once

#include "vmconfig.h"

#include <QDialog>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QVBoxLayout;
class QWidget;

// Virtual machine creation wizard (in the spirit of VirtualBox):
// "name and OS type" page → "hardware" page;
// "Expert mode" merges both pages into one.
class CreateVmDialog : public QDialog {
    Q_OBJECT
public:
    explicit CreateVmDialog(const QString &disksDir, QWidget *parent = nullptr);

    VmConfig config() const;   // filled in after accept()

protected:
    void accept() override;

private slots:
    void browseIso();
    void browseFolder();
    void typeChanged(int index);
    void versionChanged(int index);
    void nextClicked();
    void backClicked();
    void expertClicked();

private:
    bool validate();
    void fillVersions(const QString &family, const QString &keepLabel = QString());
    void updateVersionIcon();
    QWidget *buildHardwareBlock();

    QString m_disksDir;
    QString m_id;
    QString m_folder;
    bool m_expert = false;
    VmConfig m_result;

    QStackedWidget *m_stack = nullptr;
    QWidget *m_pageOs = nullptr;
    QWidget *m_pageHw = nullptr;
    QVBoxLayout *m_osLayout = nullptr;    // hardware moves here in expert mode
    QVBoxLayout *m_hwLayout = nullptr;
    QWidget *m_hwBlock = nullptr;

    QLineEdit *m_name = nullptr;
    QLineEdit *m_folderEdit = nullptr;
    QComboBox *m_type = nullptr;
    QComboBox *m_version = nullptr;
    QLabel *m_versionIcon = nullptr;
    QSpinBox *m_memory = nullptr;
    QSpinBox *m_cpus = nullptr;
    QSpinBox *m_diskSize = nullptr;
    QLineEdit *m_iso = nullptr;

    QPushButton *m_back = nullptr;
    QPushButton *m_next = nullptr;
    QPushButton *m_expertBtn = nullptr;
};
