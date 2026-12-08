#pragma once

#include "vmconfig.h"

#include <QImage>
#include <QWidget>

// "Preview" widget: a monitor showing the machine screen.
class PreviewWidget : public QWidget {
    Q_OBJECT
public:
    explicit PreviewWidget(QWidget *parent = nullptr);

    void setVm(const VmConfig *cfg, VmState state);
    void setState(VmState state);
    void setScreenImage(const QImage &image);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QString m_name;
    QString m_osLabel;
    VmState m_state = VmState::Off;
    QImage m_image;
};
