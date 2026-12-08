#pragma once

#include "vmconfig.h"

#include <QTreeWidget>

// Right-hand pane with machine details (sections like in the VirtualBox manager).
class DetailsPane : public QTreeWidget {
    Q_OBJECT
public:
    explicit DetailsPane(QWidget *parent = nullptr);

    void setVm(const VmConfig *cfg, VmState state);

private:
    QTreeWidgetItem *addSection(const QString &key, const QString &title);
    void addRow(QTreeWidgetItem *section, const QString &key, const QString &value);
};
