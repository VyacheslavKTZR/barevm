#include "previewwidget.h"

#include <QPainter>
#include <QPainterPath>

PreviewWidget::PreviewWidget(QWidget *parent)
    : QWidget(parent)
{
    setMinimumSize(180, 130);
}

void PreviewWidget::setVm(const VmConfig *cfg, VmState state)
{
    if (cfg) {
        m_name = cfg->name;
        m_osLabel = cfg->osLabel;
    } else {
        m_name.clear();
        m_osLabel.clear();
    }
    m_state = state;
    m_image = QImage();
    update();
}

void PreviewWidget::setState(VmState state)
{
    m_state = state;
    if (state == VmState::Off || state == VmState::Saved || state == VmState::Error)
        m_image = QImage();
    update();
}

void PreviewWidget::setScreenImage(const QImage &image)
{
    if (image.isNull())
        return;
    m_image = image;
    update();
}

void PreviewWidget::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), QColor(QStringLiteral("#ffffff")));

    if (m_name.isEmpty()) {
        p.setPen(QColor(QStringLiteral("#8b949e")));
        p.drawText(rect(), Qt::AlignCenter, tr("No machine selected"));
        return;
    }

    // 16:10 monitor, as most guests use
    const qreal availW = width() - 16;
    const qreal availH = height() - 16;
    qreal w = availW;
    qreal h = w / 1.6;
    if (h > availH) {
        h = availH;
        w = h * 1.6;
    }
    const QRectF mon((width() - w) / 2, (height() - h) / 2, w, h);

    QLinearGradient bezelGrad(mon.topLeft(), mon.bottomLeft());
    bezelGrad.setColorAt(0, QColor(QStringLiteral("#f5f6f7")));
    bezelGrad.setColorAt(1, QColor(QStringLiteral("#d6dade")));
    p.setPen(QPen(QColor(QStringLiteral("#9aa2aa")), 1));
    p.setBrush(bezelGrad);
    p.drawRoundedRect(mon, 7, 7);

    const qreal frame = qMax(5.0, mon.width() * 0.035);
    const QRectF screen = mon.adjusted(frame, frame, -frame, -frame * 2.6);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(QStringLiteral("#0b0d10")));
    p.drawRoundedRect(screen, 3, 3);

    if (!m_image.isNull()) {
        QImage img = m_image;
        if (img.size() != screen.size().toSize())
            img = img.scaled(screen.size().toSize(), Qt::KeepAspectRatio,
                             Qt::SmoothTransformation);
        const QRectF target(screen.center().x() - img.width() / 2.0,
                            screen.center().y() - img.height() / 2.0,
                            img.width(), img.height());
        p.drawImage(target, img);
    } else {
        QFont f = font();
        f.setPointSizeF(qMax(9.0, screen.height() / 8.0));
        f.setBold(true);
        p.setFont(f);
        p.setPen(QColor(QStringLiteral("#f0f3f6")));
        QRectF nameRect = screen.adjusted(6, 0, -6, 0);
        p.drawText(nameRect, Qt::AlignCenter, m_name);
    }

    const QPointF led(screen.center().x(), mon.bottom() - frame * 1.3);
    QColor ledColor = QColor(QStringLiteral("#c4c9ce"));
    if (m_state == VmState::Running || m_state == VmState::Starting)
        ledColor = QColor(QStringLiteral("#2ea043"));
    else if (m_state == VmState::Paused)
        ledColor = QColor(QStringLiteral("#e8930c"));
    else if (m_state == VmState::Saved)
        ledColor = QColor(QStringLiteral("#2f7fd4"));
    else if (m_state == VmState::Error)
        ledColor = QColor(QStringLiteral("#d1242f"));
    p.setPen(Qt::NoPen);
    p.setBrush(ledColor);
    p.drawEllipse(led, 2.6, 2.6);
}
