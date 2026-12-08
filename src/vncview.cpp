#include "vncview.h"

#include <QCheckBox>
#include <QElapsedTimer>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QTimer>
#include <QWheelEvent>

#include <cstring>

namespace {

// Protocol debugging: BAREVM_VNC_DEBUG=1
bool vncDebug()
{
    static const bool on = !qEnvironmentVariableIsEmpty("BAREVM_VNC_DEBUG");
    return on;
}

// X11 keysym codes (what RFB actually carries)
enum : quint32 {
    XK_BackSpace = 0xff08,
    XK_Tab = 0xff09,
    XK_Return = 0xff0d,
    XK_Escape = 0xff1b,
    XK_Home = 0xff50,
    XK_Left = 0xff51,
    XK_Up = 0xff52,
    XK_Right = 0xff53,
    XK_Down = 0xff54,
    XK_Page_Up = 0xff55,
    XK_Page_Down = 0xff56,
    XK_End = 0xff57,
    XK_Insert = 0xff63,
    XK_Delete = 0xffff,
    XK_Pause = 0xff13,
    XK_Scroll_Lock = 0xff14,
    XK_Print = 0xff61,
    XK_Num_Lock = 0xff7f,
    XK_Shift_L = 0xffe1,
    XK_Shift_R = 0xffe2,
    XK_Control_L = 0xffe3,
    XK_Control_R = 0xffe4,
    XK_Caps_Lock = 0xffe5,
    XK_Meta_L = 0xffe7,
    XK_Alt_L = 0xffe9,
    XK_Alt_R = 0xffea,
    XK_Super_L = 0xffeb,
    XK_Super_R = 0xffec,
    XK_Menu = 0xff67,
    XK_F1 = 0xffbe,
};

quint16 be16(const char *p)
{
    return quint16((quint8(p[0]) << 8) | quint8(p[1]));
}

qint32 be32s(const char *p)
{
    return qint32((quint32(quint8(p[0])) << 24) | (quint32(quint8(p[1])) << 16)
                  | (quint32(quint8(p[2])) << 8) | quint32(quint8(p[3])));
}

} // namespace

VncView::VncView(QWidget *parent)
    : QWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setMinimumSize(320, 200);
    setAutoFillBackground(false);
    // The window paints every pixel itself — Qt must not leave "transparent"
    // areas in the back buffer (otherwise the WSLg compositor shows through).
    setAttribute(Qt::WA_OpaquePaintEvent, true);

    // Frame request throttling: without it the client immediately asks for
    // the next frame, QEMU floods the raw stream at full speed and the GUI
    // thread (shared by all windows) can no longer process events —
    // lists and window closing lag by seconds.
    m_fbTimer.setSingleShot(true);
    connect(&m_fbTimer, &QTimer::timeout, this, [this]() {
        if (m_stage != Stage::Active)
            return;
        m_frameClock.restart();
        sendFbRequest(true);
    });

    connect(&m_sock, &QTcpSocket::connected, this, &VncView::onSocketConnected);
    connect(&m_sock, &QTcpSocket::readyRead, this, &VncView::onReadyRead);
    connect(&m_sock, &QTcpSocket::errorOccurred, this, &VncView::onSocketError);
    connect(&m_sock, &QTcpSocket::disconnected, this, [this]() {
        if (m_stage == Stage::Active) {
            m_stage = Stage::Idle;
            emit serverDisconnected();
        }
    });
}

void VncView::connectToServer(const QString &host, quint16 port)
{
    m_host = host;
    m_port = port;
    m_retry = 0;
    m_stage = Stage::Idle;
    m_buf.clear();
    m_bufOff = 0;
    m_frameClock.invalidate();
    m_fbTimer.stop();
    m_sock.abort();
    if (vncDebug())
        std::fprintf(stderr, "[vnc] connect %s:%u\n", qPrintable(host), port);
    m_sock.connectToHost(host, port);
}

void VncView::disconnectFromServer()
{
    m_retry = 999;   // no more retries
    m_stage = Stage::Idle;
    m_fbTimer.stop();
    m_sock.abort();
}

bool VncView::isConnected() const
{
    return m_stage == Stage::Active;
}

void VncView::setScale(Scale s)
{
    m_scale = s;
    update();
}

void VncView::onSocketConnected()
{
    if (vncDebug())
        std::fprintf(stderr, "[vnc] socket connected, waiting for RFB version\n");
    m_stage = Stage::Version;
    m_buf.clear();
    m_bufOff = 0;
}

void VncView::onSocketError()
{
    if (vncDebug())
        std::fprintf(stderr, "[vnc] socket error: %s (stage=%d, retry=%d)\n",
                     qPrintable(m_sock.errorString()), int(m_stage), m_retry);
    if (m_stage == Stage::Idle && m_retry < 50) {
        // QEMU has not brought up the VNC server yet — try again
        ++m_retry;
        QTimer::singleShot(200, this, [this]() {
            if (m_stage == Stage::Idle && m_sock.state() == QAbstractSocket::UnconnectedState)
                m_sock.connectToHost(m_host, m_port);
        });
        return;
    }
    if (m_stage != Stage::Idle) {
        m_stage = Stage::Idle;
        emit serverDisconnected();
    }
}

void VncView::onReadyRead()
{
    const QByteArray data = m_sock.readAll();
    if (vncDebug())
        std::fprintf(stderr, "[vnc] +%d bytes (stage=%d, total %d)\n",
                     int(data.size()), int(m_stage), int(m_buf.size() + data.size()));
    m_buf += data;
    processBuffer();
}

// Drop the consumed part of the buffer from memory. We only do this once
// enough garbage piled up — otherwise it is a memmove per frame.
void VncView::compactBuffer()
{
    if (m_bufOff == 0)
        return;
    if (m_bufOff == m_buf.size()) {
        m_buf.clear();
        m_bufOff = 0;
        return;
    }
    if (m_bufOff >= 65536) {
        m_buf.remove(0, m_bufOff);
        m_bufOff = 0;
    }
}

// Request the next frame, rate-limited (see the constructor).
void VncView::requestNextFrame()
{
    constexpr int kMinIntervalMs = 16;   // ~60 fps is plenty
    if (!m_frameClock.isValid()) {
        m_frameClock.start();
        sendFbRequest(true);
        return;
    }
    const qint64 elapsed = m_frameClock.elapsed();
    if (elapsed >= kMinIntervalMs) {
        m_frameClock.restart();
        sendFbRequest(true);
    } else if (!m_fbTimer.isActive()) {
        m_fbTimer.start(int(kMinIntervalMs - elapsed));
    }
}

void VncView::send(const QByteArray &data)
{
    if (m_sock.state() == QAbstractSocket::ConnectedState)
        m_sock.write(data);
}

void VncView::processBuffer()
{
    switch (m_stage) {
    case Stage::Idle:
        return;

    case Stage::Version: {
        const int nl = m_buf.indexOf('\n');
        if (nl < 0)
            return;
        const QByteArray line = m_buf.left(nl + 1);
        m_buf.remove(0, nl + 1);
        // RFB 003.008.000
        const QList<QByteArray> parts = line.simplified().split('.');
        if (parts.size() >= 2)
            m_rfbMinor = QString::fromLatin1(parts.at(1)).toInt();
        send(line);   // echo the same version back
        m_stage = Stage::Security;
        if (vncDebug())
            std::fprintf(stderr, "[vnc] RFB version minor=%d\n", m_rfbMinor);
        break;
    }

    case Stage::Security: {
        if (m_rfbMinor >= 7) {
            if (m_buf.size() < 1)
                return;
            const quint8 count = quint8(m_buf.at(0));
            if (count == 0 || m_buf.size() < 1 + count) {
                if (count == 0) {
                    m_sock.abort();
                    return;
                }
                return;
            }
            bool haveNone = false;
            for (int i = 0; i < count; ++i)
                if (quint8(m_buf.at(1 + i)) == 1)
                    haveNone = true;
            m_buf.remove(0, 1 + count);
            if (!haveNone) {
                // With no password the server must offer NoSecurity
                m_sock.abort();
                return;
            }
            send(QByteArray(1, char(1)));
            m_stage = (m_rfbMinor >= 8) ? Stage::SecurityResult : Stage::ClientInit;
            if (vncDebug())
                std::fprintf(stderr, "[vnc] security: NoSecurity chosen\n");
        } else {
            if (m_buf.size() < 4)
                return;
            const quint32 type = quint32(be32s(m_buf.constData()));
            m_buf.remove(0, 4);
            if (type != 1) {   // 3.3: the server already chose; 1 = None
                m_sock.abort();
                return;
            }
            sendClientInit();
        }
        break;
    }

    case Stage::SecurityResult: {
        if (m_buf.size() < 4)
            return;
        const quint32 status = quint32(be32s(m_buf.constData()));
        m_buf.remove(0, 4);
        if (status != 0) {
            m_sock.abort();
            return;
        }
        sendClientInit();
        if (vncDebug())
            std::fprintf(stderr, "[vnc] SecurityResult=0, sending ClientInit\n");
        break;
    }

    case Stage::ClientInit:
        break;

    case Stage::ServerInit: {
        // Standard RFB: width(2) height(2) nameLength(4) name.
        // QEMU additionally inserts its own 16 bytes of pixel format between
        // height and nameLength (see ui/vnc.c: protocol_client_init →
        // pixel_format_message) — both variants are supported.
        if (m_buf.size() < 8)
            return;
        const quint16 w = be16(m_buf.constData());
        const quint16 h = be16(m_buf.constData() + 2);
        quint32 nameLen = quint32(be32s(m_buf.constData() + 4));
        int nameAt = 8;
        if (nameLen > 1024) {
            // Looks like a QEMU extension: 16 bytes of format, then nameLength
            if (m_buf.size() < 24)
                return;
            nameLen = quint32(be32s(m_buf.constData() + 20));
            nameAt = 24;
        }
        if (vncDebug()) {
            std::fprintf(stderr,
                         "[vnc] ServerInit: size=%d w=%d h=%d nameLen=%u nameAt=%d\n",
                         int(m_buf.size()), w, h, nameLen, nameAt);
        }
        if (nameLen > 4096) {
            if (vncDebug())
                std::fprintf(stderr, "[vnc] abort: suspicious nameLen\n");
            m_sock.abort();
            return;
        }
        if (m_buf.size() < nameAt + int(nameLen))
            return;
        m_buf.remove(0, nameAt + int(nameLen));
        if (w == 0 || h == 0) {
            m_sock.abort();
            return;
        }
        m_fb = QImage(w, h, QImage::Format_RGB32);
        m_fb.fill(Qt::black);
        sendPixelFormat();
        sendEncodings();
        sendFbRequest(false);
        m_stage = Stage::Active;
        if (vncDebug())
            std::fprintf(stderr, "[vnc] ServerInit: %dx%d, connected\n", w, h);
        emit serverConnected(w, h);
        update();
        break;
    }

    case Stage::Active: {
        // m_bufOff is the offset of already processed data: remove(0, pos) on
        // a buffer of several MB (a 1024×768 raw frame ≈ 3 MB) is a memmove
        // per frame. We read through an offset and compact rarely.
        const auto avail = [this] { return m_buf.size() - m_bufOff; };
        const auto base = [this] { return m_buf.constData() + m_bufOff; };
        while (true) {
            if (avail() < 1)
                return;
            const quint8 type = quint8(base()[0]);

            if (type == 0) {                       // FramebufferUpdate
                // type(1) + pad(1) + count(2) = 4 bytes
                if (avail() < 4)
                    return;
                const quint16 count = be16(base() + 2);
                qsizetype pos = 4;
                bool complete = true;
                for (int i = 0; i < count; ++i) {
                    if (avail() < pos + 12) {
                        complete = false;
                        break;
                    }
                    const quint16 x = be16(base() + pos);
                    const quint16 y = be16(base() + pos + 2);
                    const quint16 w = be16(base() + pos + 4);
                    const quint16 h = be16(base() + pos + 6);
                    const qint32 enc = be32s(base() + pos + 8);
                    pos += 12;

                    if (enc == 0) {                // raw
                        const qsizetype need = qsizetype(w) * h * 4;
                        if (avail() < pos + need) {
                            complete = false;
                            break;
                        }
                        if (!m_fb.isNull() && x + w <= m_fb.width()
                            && y + h <= m_fb.height()) {
                            // QEMU writes alpha 0 in convertible mode —
                            // we set 255 so that no pixel is ever
                            // "transparent" in any rendering engine.
                            const auto *src =
                                reinterpret_cast<const QRgb *>(base() + pos);
                            for (int row = 0; row < h; ++row) {
                                auto *dst = reinterpret_cast<QRgb *>(
                                    m_fb.scanLine(y + row) + qsizetype(x) * 4);
                                const QRgb *s = src + qsizetype(row) * w;
                                for (int i = 0; i < w; ++i)
                                    dst[i] = s[i] | 0xff000000u;
                            }
                        }
                        pos += need;
                    } else if (enc == -225 || enc == -223) {
                        // DesktopSize (-225) / DesktopResize (-223, QEMU)
                        if (m_fb.size() != QSize(w, h)) {
                            m_fb = QImage(w, h, QImage::Format_RGB32);
                            m_fb.fill(Qt::black);
                            emit serverConnected(w, h);
                        }
                    } else {
                        // An encoding we did not ask for — bail out
                        m_sock.abort();
                        return;
                    }
                }
                if (!complete)
                    return;                        // wait for the rest of the data
                m_bufOff += pos;
                compactBuffer();
                // We do not ask for the next frame right away but rate-limit
                // it — otherwise QEMU floods the raw stream faster than the
                // GUI thread can paint and service events (see requestNextFrame).
                requestNextFrame();
                emit frameUpdated();
                repaint();   // synchronous repaint: keeps stale pixels of the
                             // window underneath from leaking through (compositing
                             // artifacts); the rate is capped by request throttling
            } else if (type == 2) {                 // Bell
                if (avail() < 2)
                    return;
                m_bufOff += 2;
            } else if (type == 3) {                 // ServerCutText
                if (avail() < 8)
                    return;
                const quint32 len = quint32(be32s(base() + 4));
                if (avail() < 8 + qsizetype(len))
                    return;
                m_bufOff += 8 + qsizetype(len);
            } else if (type == 1) {                 // SetColourMapEntries
                if (avail() < 6)
                    return;
                const quint16 n = be16(base() + 4);
                if (avail() < 6 + qsizetype(n) * 6)
                    return;
                m_bufOff += 6 + qsizetype(n) * 6;
            } else {
                if (vncDebug())
                    std::fprintf(stderr, "[vnc] unknown message type %u\n", type);
                m_sock.abort();                     // unknown type
                return;
            }
            compactBuffer();
        }
    }
    }
}

void VncView::sendClientInit()
{
    send(QByteArray(1, char(1)));   // shared session
    m_stage = Stage::ServerInit;
}

void VncView::sendPixelFormat()
{
    QByteArray b;
    b.reserve(20);
    b.append(char(0));             // SetPixelFormat = 0
    b.append(QByteArray(3, char(0)));
    b.append(char(32));            // bits per pixel
    b.append(char(24));            // depth
    b.append(char(0));             // little endian
    b.append(char(1));             // true colour
    b.append(char(0)); b.append(char(0xff));   // red max 255 (big endian!)
    b.append(char(0)); b.append(char(0xff));   // green max
    b.append(char(0)); b.append(char(0xff));   // blue max
    b.append(char(16));            // red shift
    b.append(char(8));             // green shift
    b.append(char(0));             // blue shift
    b.append(QByteArray(3, char(0)));
    send(b);
}

void VncView::sendEncodings()
{
    QByteArray b;
    b.reserve(4 + 3 * 4);
    b.append(char(2));              // SetEncodings = 2
    b.append(char(0));
    b.append(char(0)); b.append(char(3));   // count = 3 (big endian)
    b.append(char(0)); b.append(char(0)); b.append(char(0)); b.append(char(0)); // raw
    // DesktopSize = -225 (RFB standard)
    b.append(char(0xff)); b.append(char(0xff)); b.append(char(0xff)); b.append(char(0x1f));
    // DesktopResize = -223 (what QEMU calls it, see ui/vnc.h)
    b.append(char(0xff)); b.append(char(0xff)); b.append(char(0xff)); b.append(char(0x21));
    send(b);
}

void VncView::sendFbRequest(bool incremental)
{
    if (m_fb.isNull())
        return;
    QByteArray b;
    b.reserve(10);
    b.append(char(3));
    b.append(char(incremental ? 1 : 0));
    b.append(char(0)); b.append(char(0));
    b.append(char(0)); b.append(char(0));
    b.append(char(m_fb.width() >> 8)); b.append(char(m_fb.width() & 0xff));
    b.append(char(m_fb.height() >> 8)); b.append(char(m_fb.height() & 0xff));
    send(b);
}

void VncView::sendPointer(int mask, int x, int y)
{
    if (m_fb.isNull())
        return;
    x = qBound(0, x, m_fb.width() - 1);
    y = qBound(0, y, m_fb.height() - 1);
    QByteArray b;
    b.reserve(6);
    b.append(char(5));             // PointerEvent = 5
    b.append(char(mask));
    b.append(char(x >> 8)); b.append(char(x & 0xff));
    b.append(char(y >> 8)); b.append(char(y & 0xff));
    send(b);
}

void VncView::sendKey(bool down, quint32 keysym)
{
    if (keysym == 0)
        return;
    if (!qEnvironmentVariableIsEmpty("BAREVM_VNC_DEBUG"))
        std::fprintf(stderr, "[vnc] key %s keysym=0x%x\n", down ? "down" : "up",
                     keysym);
    QByteArray b;
    b.reserve(8);
    b.append(char(4));             // KeyEvent = 4
    b.append(char(down ? 1 : 0));
    b.append(QByteArray(2, char(0)));
    b.append(char((keysym >> 24) & 0xff));
    b.append(char((keysym >> 16) & 0xff));
    b.append(char((keysym >> 8) & 0xff));
    b.append(char(keysym & 0xff));
    send(b);
}

void VncView::sendCtrlAltDel()
{
    sendKey(true, XK_Control_L);
    sendKey(true, XK_Alt_L);
    sendKey(true, XK_Delete);
    sendKey(false, XK_Delete);
    sendKey(false, XK_Alt_L);
    sendKey(false, XK_Control_L);
}

void VncView::setInputGrab(bool on)
{
    if (m_inputGrab == on)
        return;
    m_inputGrab = on;
    if (on) {
        grabMouse();
        grabKeyboard();
        activateWindow();
        setFocus(Qt::OtherFocusReason);
        setCursor(Qt::BlankCursor);   // the guest draws its own cursor on screen
        // A dialog may have stolen the focus — take it back a frame later
        QTimer::singleShot(50, this, [this]() {
            if (m_inputGrab) {
                activateWindow();
                setFocus(Qt::OtherFocusReason);
            }
        });
    } else {
        releaseMouse();
        releaseKeyboard();
        unsetCursor();
    }
    emit inputGrabChanged(on);
}

bool VncView::isReleaseKey(const QKeyEvent *event) const
{
    if (event->key() != Qt::Key_Control)
        return false;
    // Right Ctrl: evdev code 97 (Wayland) or X11 code 105 (XWayland/X11)
    const quint32 scan = event->nativeScanCode();
    return scan == 97 || scan == 105;
}

void VncView::confirmInputGrab()
{
    // While our own dialog is open the grab is not needed, or it would steal it
    if (m_inputGrab)
        setInputGrab(false);

    QSettings s(QStringLiteral("BareVM"), QStringLiteral("BareVM"));
    if (s.value(QStringLiteral("inputGrabConfirmed"), false).toBool()) {
        setInputGrab(true);
        return;
    }

    QMessageBox mb(this);
    mb.setWindowTitle(tr("Input grab"));
    mb.setIcon(QMessageBox::Information);
    mb.setText(tr(
        "The machine window will grab the mouse and keyboard: key presses and "
        "cursor movement will go to the guest while the window is active.\n\n"
        "Release the input with the Right Ctrl key or the "
        "\"Devices → Grab Input\" menu item.\n"
        "Switch to another window as usual (Alt+Tab) — "
        "the grab is released automatically."));
    auto *cb = new QCheckBox(tr("Do not warn me again"), &mb);
    mb.setCheckBox(cb);
    mb.setStandardButtons(QMessageBox::Ok | QMessageBox::Cancel);
    mb.button(QMessageBox::Ok)->setText(tr("Grab"));
    mb.button(QMessageBox::Cancel)->setText(tr("Cancel"));

    if (mb.exec() == QMessageBox::Ok) {
        if (cb->isChecked())
            s.setValue(QStringLiteral("inputGrabConfirmed"), true);
        setInputGrab(true);
    }
}

QRect VncView::targetRect() const
{
    if (m_fb.isNull())
        return {};
    QSize s = m_fb.size();
    switch (m_scale) {
    case Scale::Auto:
        s = s.scaled(size(), Qt::KeepAspectRatio);
        break;
    case Scale::Percent50:  s = m_fb.size() / 2; break;
    case Scale::Percent75:  s = m_fb.size() * 3 / 4; break;
    case Scale::Percent100: break;
    case Scale::Percent125: s = m_fb.size() * 5 / 4; break;
    case Scale::Percent150: s = m_fb.size() * 3 / 2; break;
    case Scale::Percent200: s = m_fb.size() * 2; break;
    case Scale::Percent250: s = m_fb.size() * 5 / 2; break;
    }
    return QRect((width() - s.width()) / 2, (height() - s.height()) / 2,
                 s.width(), s.height());
}

QPoint VncView::toImage(const QPoint &widgetPos) const
{
    const QRect r = targetRect();
    if (m_fb.isNull() || r.isEmpty() || !r.contains(widgetPos))
        return {-1, -1};
    const qreal sx = qreal(m_fb.width()) / r.width();
    const qreal sy = qreal(m_fb.height()) / r.height();
    return QPoint(int((widgetPos.x() - r.x()) * sx),
                  int((widgetPos.y() - r.y()) * sy));
}

void VncView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(QStringLiteral("#0e1012")));

    if (m_fb.isNull()) {
        p.setPen(QColor(QStringLiteral("#8b949e")));
        p.drawText(rect(), Qt::AlignCenter,
                   m_sock.state() == QAbstractSocket::ConnectingState
                       ? tr("Connecting to the machine screen…")
                       : tr("No connection to the machine screen"));
        return;
    }

    const QRect r = targetRect();
    const bool smooth = (m_scale == Scale::Auto);
    p.setRenderHint(QPainter::SmoothPixmapTransform, smooth);
    p.drawImage(r, m_fb);
    p.setRenderHint(QPainter::SmoothPixmapTransform, false);
}

void VncView::resizeEvent(QResizeEvent *)
{
    update();
}

void VncView::mouseMoveEvent(QMouseEvent *event)
{
    const QPoint img = toImage(event->position().toPoint());
    if (img.x() < 0)
        return;
    int mask = 0;
    if (event->buttons() & Qt::LeftButton) mask |= 1;
    if (event->buttons() & Qt::MiddleButton) mask |= 2;
    if (event->buttons() & Qt::RightButton) mask |= 4;
    m_btnMask = mask;
    sendPointer(mask, img.x(), img.y());
    setCursor(Qt::ArrowCursor);
}

void VncView::mousePressEvent(QMouseEvent *event)
{
    setFocus(Qt::MouseFocusReason);
    if (!m_inputGrab)
        confirmInputGrab();   // first click: dialog (if not confirmed yet)
    const QPoint img = toImage(event->position().toPoint());
    if (img.x() < 0)
        return;
    int mask = m_btnMask;
    if (event->button() == Qt::LeftButton) mask |= 1;
    else if (event->button() == Qt::MiddleButton) mask |= 2;
    else if (event->button() == Qt::RightButton) mask |= 4;
    else if (event->button() == Qt::XButton1) mask |= 8;
    else if (event->button() == Qt::XButton2) mask |= 16;
    m_btnMask = mask;
    sendPointer(mask, img.x(), img.y());
}

void VncView::mouseReleaseEvent(QMouseEvent *event)
{
    const QPoint img = toImage(event->position().toPoint());
    int mask = m_btnMask;
    if (event->button() == Qt::LeftButton) mask &= ~1;
    else if (event->button() == Qt::MiddleButton) mask &= ~2;
    else if (event->button() == Qt::RightButton) mask &= ~4;
    else if (event->button() == Qt::XButton1) mask &= ~8;
    else if (event->button() == Qt::XButton2) mask &= ~16;
    m_btnMask = mask;
    if (img.x() >= 0)
        sendPointer(mask, img.x(), img.y());
    else
        sendPointer(mask, m_fb.width() / 2, m_fb.height() / 2);
}

void VncView::wheelEvent(QWheelEvent *event)
{
    const QPoint img = toImage(event->position().toPoint());
    if (img.x() < 0)
        return;
    const int bit = event->angleDelta().y() > 0 ? 8 : 16;
    sendPointer(m_btnMask | bit, img.x(), img.y());
    sendPointer(m_btnMask, img.x(), img.y());
    event->accept();
}

quint32 VncView::keysymFor(const QKeyEvent *event)
{
    const QString t = event->text();
    if (!t.isEmpty()) {
        const ushort u = t.at(0).unicode();
        if (u >= 0x20 && u <= 0xff)
            return u;                       // ASCII and Latin-1
        if (u > 0xff)
            return u;                       // everything else as-is
    }
    switch (event->key()) {
    case Qt::Key_Return:
    case Qt::Key_Enter:      return XK_Return;
    case Qt::Key_Backspace:  return XK_BackSpace;
    case Qt::Key_Tab:        return XK_Tab;
    case Qt::Key_Escape:     return XK_Escape;
    case Qt::Key_Delete:     return XK_Delete;
    case Qt::Key_Home:       return XK_Home;
    case Qt::Key_End:        return XK_End;
    case Qt::Key_Left:       return XK_Left;
    case Qt::Key_Up:         return XK_Up;
    case Qt::Key_Right:      return XK_Right;
    case Qt::Key_Down:       return XK_Down;
    case Qt::Key_PageUp:     return XK_Page_Up;
    case Qt::Key_PageDown:   return XK_Page_Down;
    case Qt::Key_Insert:     return XK_Insert;
    case Qt::Key_Shift:      return XK_Shift_L;
    case Qt::Key_Control:    return XK_Control_L;
    case Qt::Key_Alt:        return XK_Alt_L;
    case Qt::Key_Meta:       return XK_Meta_L;
    case Qt::Key_Super_L:    return XK_Super_L;
    case Qt::Key_Super_R:    return XK_Super_R;
    case Qt::Key_Menu:       return XK_Menu;
    case Qt::Key_CapsLock:   return XK_Caps_Lock;
    case Qt::Key_NumLock:    return XK_Num_Lock;
    case Qt::Key_ScrollLock: return XK_Scroll_Lock;
    case Qt::Key_Print:      return XK_Print;
    case Qt::Key_Pause:      return XK_Pause;
    default:
        if (event->key() >= Qt::Key_F1 && event->key() <= Qt::Key_F12)
            return XK_F1 + quint32(event->key() - Qt::Key_F1);
        return 0;
    }
}

void VncView::keyPressEvent(QKeyEvent *event)
{
    // Right Ctrl releases the grab and never reaches the guest
    if (m_inputGrab && isReleaseKey(event)) {
        setInputGrab(false);
        event->accept();
        return;
    }
    const quint32 sym = keysymFor(event);
    if (sym) {
        m_pressedKeys.insert(sym);
        sendKey(true, sym);
    }
    event->accept();
}

void VncView::keyReleaseEvent(QKeyEvent *event)
{
    const quint32 sym = keysymFor(event);
    if (sym) {
        m_pressedKeys.remove(sym);
        sendKey(false, sym);
    }
    event->accept();
}

void VncView::focusOutEvent(QFocusEvent *)
{
    // Do not leave keys "held down" in the guest
    for (quint32 sym : std::as_const(m_pressedKeys))
        sendKey(false, sym);
    m_pressedKeys.clear();
    // Losing focus (Alt+Tab etc.) releases the grab
    if (m_inputGrab)
        setInputGrab(false);
}
