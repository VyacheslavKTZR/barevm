#include "vncview.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QCursor>
#include <QElapsedTimer>
#include <QFocusEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QTimer>
#include <QWheelEvent>

#include <cstdlib>
#include <cstring>

#if defined(Q_OS_LINUX) && defined(BAREVM_HAVE_XCB)
#include <QtGui/qguiapplication_platform.h>
#include <xcb/xcb.h>
#endif

namespace {

#if defined(Q_OS_LINUX) && defined(BAREVM_HAVE_XCB)
// Confines the pointer to an X11/XWayland window using an X11 pointer grab with
// confine_to. On real X11 this is native; under XWayland the compositor
// translates it (Mutter/KWin/wlroots and friends), so it works across DEs.
struct XcbPointerConfiner {
    xcb_connection_t *conn = nullptr;
    bool grabbed = false;

    bool available()
    {
        if (conn)
            return true;
        if (QGuiApplication::platformName() != QLatin1String("xcb"))
            return false;
        auto *x11 = qApp->nativeInterface<QNativeInterface::QX11Application>();
        conn = x11 ? x11->connection() : nullptr;
        return conn != nullptr;
    }

    bool grab(quintptr window)
    {
        if (!available() || window == 0)
            return false;
        const quint32 mask = XCB_EVENT_MASK_POINTER_MOTION
                             | XCB_EVENT_MASK_BUTTON_PRESS
                             | XCB_EVENT_MASK_BUTTON_RELEASE;
        xcb_grab_pointer_cookie_t cookie = xcb_grab_pointer(
            conn, 1, xcb_window_t(window), mask, XCB_GRAB_MODE_ASYNC,
            XCB_GRAB_MODE_ASYNC, xcb_window_t(window) /* confine_to */,
            XCB_NONE, XCB_CURRENT_TIME);
        xcb_grab_pointer_reply_t *reply =
            xcb_grab_pointer_reply(conn, cookie, nullptr);
        grabbed = reply && reply->status == XCB_GRAB_STATUS_SUCCESS;
        std::free(reply);
        return grabbed;
    }

    void release()
    {
        if (conn && grabbed)
            xcb_ungrab_pointer(conn, XCB_CURRENT_TIME);
        grabbed = false;
    }

    void warp(quintptr window, int x, int y)
    {
        if (conn && window != 0)
            xcb_warp_pointer(conn, XCB_NONE, xcb_window_t(window), 0, 0, 0, 0, x,
                             y);
    }
};

XcbPointerConfiner &pointerConfiner()
{
    static XcbPointerConfiner confiner;
    return confiner;
}
#endif


// Protocol debugging: BAREVM_VNC_DEBUG=1
bool vncDebug()
{
    static const bool on = !qEnvironmentVariableIsEmpty("BAREVM_VNC_DEBUG");
    return on;
}

// The app runs through XWayland on a Wayland session. X11 keyboard grabs are
// poorly emulated there — grabbing the keyboard can stop key events reaching the
// widget at all, which would make the Right Ctrl release key dead.
bool onWaylandSession()
{
    static const bool on = !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")
                           || !qEnvironmentVariableIsEmpty("WAYLAND_SOCKET");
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

// Cap on the framebuffer size we accept from the server: a bogus (or hostile)
// ServerInit / DesktopSize must not make us allocate gigabytes.
constexpr int kMaxFbDim = 16384;
constexpr qint64 kMaxFbBytes = 512LL * 1024 * 1024;

bool fbSizeOk(int w, int h)
{
    return w > 0 && h > 0 && w <= kMaxFbDim && h <= kMaxFbDim
           && qint64(w) * h * 4 <= kMaxFbBytes;
}

} // namespace

VncView::~VncView()
{
    if (auto *app = QCoreApplication::instance())
        app->removeEventFilter(this);
}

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

    // While the input is grabbed, pull the pointer back if it slipped out of
    // the screen area (e.g. onto the bottom panel), as long as warping works.
    m_captureTimer.setInterval(50);
    connect(&m_captureTimer, &QTimer::timeout, this, &VncView::enforceCapture);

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
    m_cursorValid = false;
    m_cursor = QImage();
    m_pointerAbsolute = true;
    m_hasLastPos = false;
    updateCursorVisibility();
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
        // Standard RFB ServerInit: width(2), height(2), pixel-format(16),
        // nameLength(4), name (see QEMU ui/vnc.c: protocol_client_init →
        // pixel_format_message). A few non-standard servers omit the 16-byte
        // pixel format, so their nameLength sits at offset 4. In a standard
        // message those four bytes are the start of the pixel format
        // (bits-per-pixel first), which always decodes to a huge number — that
        // is how the two layouts are told apart.
        if (m_buf.size() < 8)
            return;
        const quint16 w = be16(m_buf.constData());
        const quint16 h = be16(m_buf.constData() + 2);
        const quint32 at4 = quint32(be32s(m_buf.constData() + 4));
        quint32 nameLen = 0;
        int nameAt = 24;
        if (at4 <= 4096) {
            nameLen = at4;        // short layout: no pixel format
            nameAt = 8;
        } else {
            if (m_buf.size() < 24)
                return;           // standard layout: wait for the full header
            nameLen = quint32(be32s(m_buf.constData() + 20));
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
        if (!fbSizeOk(w, h)) {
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
                            //
                            // Copy through bytes: m_bufOff is not guaranteed to
                            // be 4-byte aligned (an odd-length ServerCutText
                            // makes it odd), so a reinterpret_cast'd QRgb*
                            // source could be misaligned.
                            const auto *src =
                                reinterpret_cast<const uchar *>(base() + pos);
                            for (int row = 0; row < h; ++row) {
                                auto *dst = reinterpret_cast<QRgb *>(
                                    m_fb.scanLine(y + row) + qsizetype(x) * 4);
                                std::memcpy(dst, src + qsizetype(row) * w * 4,
                                            size_t(w) * 4);
                                for (int i = 0; i < w; ++i)
                                    dst[i] |= 0xff000000u;
                            }
                        }
                        pos += need;
                    } else if (enc == -225 || enc == -223) {
                        // DesktopSize (-225) / DesktopResize (-223, QEMU)
                        if (fbSizeOk(w, h) && m_fb.size() != QSize(w, h)) {
                            m_fb = QImage(w, h, QImage::Format_RGB32);
                            m_fb.fill(Qt::black);
                            emit serverConnected(w, h);
                        }
                    } else if (enc == -257) {
                        // PointerTypeChange: x is 1 for an absolute pointer
                        // (usb-tablet), 0 for a relative one (PS/2). No pixel
                        // data follows.
                        m_pointerAbsolute = (x != 0);
                        m_hasLastPos = false;
                    } else if (enc == -314 || enc == -239) {
                        // Cursor pseudo-encoding. x,y = hotspot, w,h = size.
                        // AlphaCursor (-314): a Raw sub-encoding (4 bytes) then
                        //   w*h RGBA pixels.
                        // RichCursor (-239): w*h 32-bit pixels then a 1-bit mask.
                        const qsizetype pix = qsizetype(w) * h * 4;
                        const qsizetype maskRow = (w + 7) / 8;
                        const qsizetype need = (enc == -314)
                                                   ? 4 + pix
                                                   : pix + maskRow * h;
                        if (avail() < pos + need) {
                            complete = false;
                            break;
                        }
                        const auto *src =
                            reinterpret_cast<const uchar *>(base() + pos);
                        QImage cur(w, h, QImage::Format_ARGB32);
                        if (enc == -314) {
                            const uchar *px = src + 4;   // skip Raw sub-encoding
                            for (int row = 0; row < h; ++row) {
                                auto *d = reinterpret_cast<QRgb *>(cur.scanLine(row));
                                for (int col = 0; col < w; ++col) {
                                    const uchar *p = px + (qsizetype(row) * w + col) * 4;
                                    d[col] = (uint(p[3]) << 24) | (uint(p[2]) << 16)
                                             | (uint(p[1]) << 8) | uint(p[0]);
                                }
                            }
                        } else {
                            const uchar *mask = src + pix;
                            for (int row = 0; row < h; ++row) {
                                auto *d = reinterpret_cast<QRgb *>(cur.scanLine(row));
                                for (int col = 0; col < w; ++col) {
                                    const uchar *p = src + (qsizetype(row) * w + col) * 4;
                                    const bool on = mask[row * maskRow + col / 8]
                                                    & (0x80 >> (col % 8));
                                    d[col] = on ? (0xff000000u | (uint(p[2]) << 16)
                                                   | (uint(p[1]) << 8) | uint(p[0]))
                                                : 0u;
                                }
                            }
                        }
                        pos += need;
                        m_cursor = cur;
                        m_cursorHot = QPoint(x, y);
                        m_cursorValid = true;
                        updateCursorVisibility();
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
    b.reserve(4 + 6 * 4);
    b.append(char(2));              // SetEncodings = 2
    b.append(char(0));
    b.append(char(0)); b.append(char(6));   // count = 6 (big endian)
    b.append(char(0)); b.append(char(0)); b.append(char(0)); b.append(char(0)); // raw
    // DesktopSize = -225 (RFB standard)
    b.append(char(0xff)); b.append(char(0xff)); b.append(char(0xff)); b.append(char(0x1f));
    // DesktopResize = -223 (what QEMU calls it, see ui/vnc.h)
    b.append(char(0xff)); b.append(char(0xff)); b.append(char(0xff)); b.append(char(0x21));
    // PointerTypeChange = -257: QEMU then tells us whether the guest pointer is
    // absolute or relative, and expects relative deltas encoded as 0x7FFF+delta
    // (instead of deriving them from our absolute coordinates, which cannot
    // reach the screen edges). See QEMU ui/vnc.c pointer_event().
    b.append(char(0xff)); b.append(char(0xff)); b.append(char(0xfe)); b.append(char(0xff));
    // AlphaCursor = -314 / RichCursor = -239: receive the guest's hardware
    // cursor image so a modern OS (usb-tablet) shows its own cursor instead of
    // leaving us with only the host pointer.
    b.append(char(0xff)); b.append(char(0xff)); b.append(char(0xfe)); b.append(char(0xc6));
    b.append(char(0xff)); b.append(char(0xff)); b.append(char(0xff)); b.append(char(0x11));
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

void VncView::sendPointerRel(int mask, int dx, int dy)
{
    if (m_fb.isNull())
        return;
    // Relative motion is carried in the same PointerEvent, centred on 0x7FFF
    // (QEMU computes x - 0x7FFF). Used when the guest has a relative PS/2
    // pointer and we advertised the PointerTypeChange pseudo-encoding.
    const quint16 x = quint16(0x7fff + qBound(-0x7fff, dx, 0x7fff));
    const quint16 y = quint16(0x7fff + qBound(-0x7fff, dy, 0x7fff));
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
        // Bring the window up and give the widget focus *before* grabbing:
        // QWidget::grabKeyboard() is silently a no-op unless the window is
        // already active. Grabbing first (after the confirmation dialog had
        // taken the focus) is why the grab was lost a moment later.
        activateWindow();
        raise();
        setFocus(Qt::OtherFocusReason);

        const QRect area = targetRect().isEmpty() ? rect() : targetRect();
        const QPoint center = area.center();
        const QPoint targetGlobal = mapToGlobal(center);

        // Recentring warp: move the pointer and see whether it actually takes.
        // Where warping works we keep the pointer pinned to the centre, so it
        // can never leave the machine screen.
        const QPoint before = QCursor::pos();
        QCursor::setPos(targetGlobal);
        m_captureWarp = (QCursor::pos() - targetGlobal).manhattanLength() <= 2;

        // Always grab through Qt so that motion events keep reaching this widget
        // even when the pointer is over the window chrome (menu, bottom panel).
        grabMouse();
        // X11 keyboard grabs are poorly emulated under XWayland and can make key
        // events (including the Right Ctrl release) stop arriving altogether, so
        // on a Wayland session we rely on the normal widget focus instead.
        if (!onWaylandSession())
            grabKeyboard();
        // Catch the release key even if focus is on some other widget.
        if (auto *app = QCoreApplication::instance())
            app->installEventFilter(this);

        // Additionally ask X11/XWayland to confine the pointer. It is honoured
        // for the top-level window on most compositors (KWin included), and may
        // cover the child widget elsewhere; either way it is only a bonus on top
        // of the recentring warp.
        QString confine = QStringLiteral("none");
#if defined(Q_OS_LINUX) && defined(BAREVM_HAVE_XCB)
        if (pointerConfiner().grab(winId()))
            confine = QStringLiteral("widget");
        else if (window() && pointerConfiner().grab(window()->winId()))
            confine = QStringLiteral("window");
#endif

        if (m_captureWarp) {
            m_virtPos = mapFromGlobal(before);
            if (!area.contains(m_virtPos))
                m_virtPos = center;
            QCursor::setPos(targetGlobal);
        }
        emit logMessage(tr("Input captured (confinement: %1, pointer warping: %2).")
                            .arg(confine,
                                 m_captureWarp ? tr("yes") : tr("no")));
        m_captureTimer.start();
        // A dialog may still be closing — re-assert the focus a frame later.
        QTimer::singleShot(50, this, [this]() {
            if (m_inputGrab) {
                activateWindow();
                setFocus(Qt::OtherFocusReason);
            }
        });
    } else {
        m_captureTimer.stop();
        if (auto *app = QCoreApplication::instance())
            app->removeEventFilter(this);
#if defined(Q_OS_LINUX) && defined(BAREVM_HAVE_XCB)
        pointerConfiner().release();
#endif
        releaseMouse();
        releaseKeyboard();
        m_captureWarp = false;
    }
    m_hasLastPos = false;   // re-base relative tracking, avoid a jump
    updateCursorVisibility();
    emit inputGrabChanged(on);
}

// The host pointer is hidden only while the input is captured; as soon as it is
// released the normal cursor comes back, so releasing is visible.
void VncView::updateCursorVisibility()
{
    if (m_inputGrab)
        setCursor(Qt::BlankCursor);
    else
        unsetCursor();
}

// Runs a few times per second while grabbed: if the pointer has slipped out of
// the screen area (bottom panel, menu bar) and warping is available, put it
// back. This backs up the warp done on every mouse move.
void VncView::enforceCapture()
{
    if (!m_inputGrab)
        return;
    // Keep the window focused so the release key keeps arriving (keyboard
    // events need an active window; under XWayland activateWindow() is
    // sometimes initially ignored).
    if (window() && !window()->isActiveWindow()) {
        window()->activateWindow();
        window()->raise();
        setFocus(Qt::OtherFocusReason);
    }
    if (!m_captureWarp)
        return;
    const QRect area = targetRect().isEmpty() ? rect() : targetRect();
    if (area.contains(mapFromGlobal(QCursor::pos())))
        return;
    QCursor::setPos(mapToGlobal(area.center()));
}

// Application-level: release the grab on Right Ctrl even if the focus happens to
// be on another widget of the window while captured.
bool VncView::eventFilter(QObject *watched, QEvent *event)
{
    if (m_inputGrab && event->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(event);
        if (isReleaseKey(ke)) {
            setInputGrab(false);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

bool VncView::isReleaseKey(const QKeyEvent *event) const
{
    const quint32 scan = event->nativeScanCode();
#if defined(Q_OS_WIN)
    // Windows reports the same scan code (0x1D) for both Ctrl keys, so either
    // one releases the grab there.
    return scan == 0x1d;
#elif defined(Q_OS_MACOS)
    return scan == 0x3e;                       // kVK_RightControl
#else
    // Right Ctrl: evdev code 97 or X11 keycode 105 (XWayland/X11). The key()
    // value is not required — it can vary between platforms/plugins.
    return scan == 97 || scan == 105;
#endif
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
        "The machine window will capture the mouse and keyboard: the pointer is "
        "confined to the guest screen and hidden, so moving the mouse will not "
        "let it escape the window.\n\n"
        "Release the input with the Right Ctrl key or the "
        "\"Devices → Grab Input\" menu item — you can then move and resize "
        "the window as usual."));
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

// Same mapping, but clamped to the framebuffer instead of failing: while the
// input is grabbed the pointer may leave the widget, and the guest cursor
// should then rest on the nearest screen edge rather than freeze.
QPoint VncView::toImageClamped(const QPoint &widgetPos) const
{
    const QRect r = targetRect();
    if (m_fb.isNull() || r.isEmpty())
        return {-1, -1};
    const qreal sx = qreal(m_fb.width()) / r.width();
    const qreal sy = qreal(m_fb.height()) / r.height();
    return QPoint(qBound(0, int((widgetPos.x() - r.x()) * sx), m_fb.width() - 1),
                  qBound(0, int((widgetPos.y() - r.y()) * sy), m_fb.height() - 1));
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

    // Draw the guest's hardware cursor over the frame while captured (the host
    // pointer is hidden then — see updateCursorVisibility()). When not captured
    // the normal host cursor is shown instead, so releasing is visible.
    if (m_cursorValid && !m_cursor.isNull() && m_inputGrab
        && m_pointerAbsolute && !r.isEmpty() && m_fb.width() > 0) {
        const qreal s = qreal(r.width()) / m_fb.width();
        const QSize cs(qMax(1, int(m_cursor.width() * s)),
                       qMax(1, int(m_cursor.height() * s)));
        const QPoint tl = m_localPointer
                          - QPoint(int(m_cursorHot.x() * s), int(m_cursorHot.y() * s));
        p.drawImage(QRect(tl, cs), m_cursor);
    }
}

void VncView::resizeEvent(QResizeEvent *)
{
    update();
}

void VncView::enterEvent(QEnterEvent *event)
{
    QWidget::enterEvent(event);
    m_hasLastPos = false;   // do not turn the entry jump into a relative delta
    m_pointerInside = true;
    m_localPointer = event->position().toPoint();
    update();
}

void VncView::leaveEvent(QEvent *event)
{
    QWidget::leaveEvent(event);
    m_hasLastPos = false;
    m_pointerInside = false;
    update();
}

// Maps a local point to the framebuffer. While grabbed the pointer may wander
// outside the widget, so it is clamped; otherwise a point outside the image is
// ignored (returns -1).
QPoint VncView::inputPosition(const QPoint &widgetPos) const
{
    return m_inputGrab ? toImageClamped(widgetPos) : toImage(widgetPos);
}

// In recentring-warp capture the event position is always the centre, so the
// guest position must come from the accumulated virtual position instead.
QPoint VncView::currentImagePos(const QPoint &widgetPos) const
{
    if (m_inputGrab && m_captureWarp)
        return toImage(m_virtPos);
    return inputPosition(widgetPos);
}

void VncView::mouseMoveEvent(QMouseEvent *event)
{
    int mask = 0;
    if (event->buttons() & Qt::LeftButton) mask |= 1;
    if (event->buttons() & Qt::MiddleButton) mask |= 2;
    if (event->buttons() & Qt::RightButton) mask |= 4;
    m_btnMask = mask;

    m_pointerInside = true;
    const QPoint pos = event->position().toPoint();

    if (m_inputGrab && m_captureWarp) {
        const QRect area = targetRect().isEmpty() ? rect() : targetRect();
        const QPoint center = area.center();
        if (pos != center) {   // centre means the echo of our own warp
            const QPoint d = pos - center;   // motion since the last warp
            if (!m_pointerAbsolute) {
                QPoint df = d;
                if (!m_fb.isNull() && area.width() > 0 && area.height() > 0) {
                    df.setX(int(qint64(d.x()) * m_fb.width() / area.width()));
                    df.setY(int(qint64(d.y()) * m_fb.height() / area.height()));
                }
                sendPointerRel(mask, df.x(), df.y());
            } else {
                m_virtPos += d;
                m_virtPos.setX(qBound(area.left(), m_virtPos.x(), area.right()));
                m_virtPos.setY(qBound(area.top(), m_virtPos.y(), area.bottom()));
                const QPoint img = toImage(m_virtPos);
                if (img.x() >= 0)
                    sendPointer(mask, img.x(), img.y());
            }
            QCursor::setPos(mapToGlobal(center));   // confine the pointer
        }
        m_localPointer = m_virtPos;
        if (m_cursorValid && m_pointerAbsolute)
            update();
        return;
    }

    if (pos != m_localPointer) {
        m_localPointer = pos;
        if (m_cursorValid && m_pointerAbsolute)
            update();   // move the drawn guest cursor
    }

    if (!m_pointerAbsolute) {
        // Relative guest pointer: forward the movement since the last event,
        // scaled to framebuffer pixels. This is what lets the pointer reach the
        // whole screen — QEMU turns it into relative PS/2 motion directly.
        if (!m_hasLastPos) {
            m_lastLocalPos = pos;
            m_hasLastPos = true;
            return;
        }
        QPoint d = pos - m_lastLocalPos;
        m_lastLocalPos = pos;
        const QRect r = targetRect();
        if (!m_fb.isNull() && r.width() > 0 && r.height() > 0) {
            d.setX(int(qint64(d.x()) * m_fb.width() / r.width()));
            d.setY(int(qint64(d.y()) * m_fb.height() / r.height()));
        }
        sendPointerRel(mask, d.x(), d.y());
        return;
    }

    const QPoint img = inputPosition(pos);
    if (img.x() < 0)
        return;
    sendPointer(mask, img.x(), img.y());
}

void VncView::mousePressEvent(QMouseEvent *event)
{
    setFocus(Qt::MouseFocusReason);
    if (!m_inputGrab)
        confirmInputGrab();   // first click: dialog (if not confirmed yet)
    int mask = m_btnMask;
    if (event->button() == Qt::LeftButton) mask |= 1;
    else if (event->button() == Qt::MiddleButton) mask |= 2;
    else if (event->button() == Qt::RightButton) mask |= 4;
    else if (event->button() == Qt::XButton1) mask |= 8;
    else if (event->button() == Qt::XButton2) mask |= 16;
    m_btnMask = mask;
    if (!m_pointerAbsolute) {
        sendPointerRel(mask, 0, 0);   // button change only
        return;
    }
    const QPoint img = currentImagePos(event->position().toPoint());
    if (img.x() < 0)
        return;
    sendPointer(mask, img.x(), img.y());
}

void VncView::mouseReleaseEvent(QMouseEvent *event)
{
    int mask = m_btnMask;
    if (event->button() == Qt::LeftButton) mask &= ~1;
    else if (event->button() == Qt::MiddleButton) mask &= ~2;
    else if (event->button() == Qt::RightButton) mask &= ~4;
    else if (event->button() == Qt::XButton1) mask &= ~8;
    else if (event->button() == Qt::XButton2) mask &= ~16;
    m_btnMask = mask;
    if (!m_pointerAbsolute) {
        sendPointerRel(mask, 0, 0);
        return;
    }
    const QPoint img = currentImagePos(event->position().toPoint());
    if (img.x() >= 0)
        sendPointer(mask, img.x(), img.y());
    else if (m_fb.width() > 0 && m_fb.height() > 0)
        sendPointer(mask, m_fb.width() / 2, m_fb.height() / 2);
}

void VncView::wheelEvent(QWheelEvent *event)
{
    const int bit = event->angleDelta().y() > 0 ? 8 : 16;
    if (!m_pointerAbsolute) {
        sendPointerRel(m_btnMask | bit, 0, 0);
        sendPointerRel(m_btnMask, 0, 0);
        event->accept();
        return;
    }
    const QPoint img = currentImagePos(event->position().toPoint());
    if (img.x() < 0)
        return;
    sendPointer(m_btnMask | bit, img.x(), img.y());
    sendPointer(m_btnMask, img.x(), img.y());
    event->accept();
}

quint32 VncView::keysymFor(const QKeyEvent *event)
{
    const uint u = event->text().isEmpty() ? 0u : event->text().at(0).unicode();

    // With Ctrl held Qt reports the key as a C0 control character ("\x03" for
    // Ctrl+C). The guest still wants the keysym of the underlying key — Ctrl
    // travels as its own event — so recover it from key(), whose low byte is
    // the ASCII code. Without this, Ctrl+<key> was silently dropped.
    if (event->modifiers().testFlag(Qt::ControlModifier) && (u < 0x20 || u == 0x7f)) {
        const int k = event->key();
        if (k >= Qt::Key_Space && k <= Qt::Key_AsciiTilde)
            return quint32(k);
    }

    if (u >= 0x20 && u <= 0xff)
        return u;                           // ASCII and Latin-1 map 1:1 to keysyms
    if (u > 0xff)
        return 0x01000000u | u;             // X11 "Unicode" keysym (Cyrillic etc.)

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
    if (m_inputGrab && vncDebug() && event->key() == Qt::Key_Control)
        std::fprintf(stderr, "[vnc] Ctrl press: key=0x%x scan=%u vk=0x%x mods=0x%x\n",
                     event->key(), event->nativeScanCode(),
                     event->nativeVirtualKey(), int(event->modifiers()));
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

void VncView::focusOutEvent(QFocusEvent *event)
{
    QWidget::focusOutEvent(event);
    // Do not leave keys "held down" in the guest
    for (quint32 sym : std::as_const(m_pressedKeys))
        sendKey(false, sym);
    m_pressedKeys.clear();
    // The grab is deliberately NOT released here. Focus moving to a sibling
    // (a menu, a just-closed dialog) fires a focus-out right after the grab is
    // taken, which made the capture "last a second and snap back". VmWindow
    // releases it explicitly when the whole window loses activation
    // (see VmWindow::syncState) or when a dialog needs the input.
}
