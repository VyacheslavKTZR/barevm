#pragma once

#include "vmconfig.h"

#include <QListWidget>

// Virtual machine list on the left: a row with the OS icon, name and state.
class VmListWidget : public QListWidget {
    Q_OBJECT
public:
    explicit VmListWidget(QWidget *parent = nullptr);

private:
    class Delegate;
};
