#include "vmlistwidget.h"

#include "icons.h"

#include <QHoverEvent>
#include <QPainter>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>

namespace {

QColor stateTextColor(VmState s)
{
    switch (s) {
    case VmState::Running:
    case VmState::Starting:
        return QColor(QStringLiteral("#1a7f37"));
    case VmState::Paused:
        return QColor(QStringLiteral("#9a6700"));
    case VmState::Saved:
        return QColor(QStringLiteral("#1f6feb"));
    case VmState::Error:
        return QColor(QStringLiteral("#cf222e"));
    default:
        return QColor(QStringLiteral("#57606a"));
    }
}

} // namespace

class VmListWidget::Delegate : public QStyledItemDelegate {
public:
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        return QSize(0, 56);
    }

    void paint(QPainter *p, const QStyleOptionViewItem &opt,
               const QModelIndex &idx) const override
    {
        p->save();
        p->setRenderHint(QPainter::Antialiasing);

        const QRect r = opt.rect;
        const bool selected = opt.state & QStyle::State_Selected;
        const bool hovered = opt.state & QStyle::State_MouseOver;

        if (selected) {
            p->setPen(Qt::NoPen);
            p->setBrush(QColor(QStringLiteral("#2f86d6")));
            p->drawRoundedRect(r.adjusted(3, 3, -3, -3), 6, 6);
        } else if (hovered) {
            p->setPen(Qt::NoPen);
            p->setBrush(QColor(QStringLiteral("#eef3f8")));
            p->drawRoundedRect(r.adjusted(3, 3, -3, -3), 6, 6);
        }

        const VmState st = static_cast<VmState>(idx.data(Qt::UserRole + 1).toInt());
        const QString osKey = idx.data(Qt::UserRole + 2).toString();
        const QString iconId = idx.data(Qt::UserRole + 3).toString();
        const QString name = idx.data(Qt::DisplayRole).toString();
        const QString stateText = vmStateName(st);

        const int cy = r.center().y();
        Icons::osIcon(iconId.isEmpty() ? osKey : iconId, 32)
            .paint(p, QRect(r.left() + 10, cy - 16, 32, 32));

        QFont nameFont = opt.font;
        nameFont.setBold(true);
        p->setFont(nameFont);
        p->setPen(selected ? QColor(QStringLiteral("#ffffff")) : opt.palette.color(QPalette::WindowText));
        p->drawText(QRect(r.left() + 50, r.top() + 6, r.width() - 76, 24),
                    Qt::AlignVCenter | Qt::AlignLeft, name);

        const int stateTop = r.top() + 30;
        Icons::vmState(st).paint(p, QRect(r.left() + 50, stateTop, 16, 16));
        QFont stateFont = opt.font;
        stateFont.setPointSizeF(qMax(7.0, opt.font.pointSizeF() - 1.0));
        p->setFont(stateFont);
        p->setPen(selected ? QColor(QStringLiteral("#e7f0fb")) : stateTextColor(st));
        p->drawText(QRect(r.left() + 70, stateTop - 1, r.width() - 96, 18),
                    Qt::AlignVCenter | Qt::AlignLeft, stateText);

        if (selected) {
            p->setPen(QPen(QColor(QStringLiteral("#ffffff")), 1.8));
            const int hx = r.right() - 24;
            for (int i = 0; i < 3; ++i) {
                const int y = cy - 5 + i * 5;
                p->drawLine(QPoint(hx, y), QPoint(hx + 13, y));
            }
        }
        p->restore();
    }
};

VmListWidget::VmListWidget(QWidget *parent)
    : QListWidget(parent)
{
    setItemDelegate(new Delegate());
    setSelectionMode(QAbstractItemView::SingleSelection);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setUniformItemSizes(true);
    setMouseTracking(true);
    viewport()->setAttribute(Qt::WA_Hover, true);
    setStyleSheet(QStringLiteral(
        "QListWidget { border: none; background: transparent; outline: none; }"
        "QListWidget::item { padding: 2px; }"));
}
