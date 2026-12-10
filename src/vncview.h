#pragma once

#include <QElapsedTimer>
#include <QEnterEvent>
#include <QImage>
#include <QPoint>
#include <QSet>
#include <QTcpSocket>
#include <QTimer>
#include <QWidget>

// Virtual machine screen: a VNC (RFB) client drawing QEMU frames in our widget.
// Raw encoding (which QEMU enables too) and guest desktop resizing
// (DesktopSize) are supported.
class VncView : public QWidget {
    Q_OBJECT
public:
    enum class Scale {
        Auto,
        Percent50,
        Percent75,
        Percent100,
        Percent125,
        Percent150,
        Percent200,
        Percent250,
    };

    explicit VncView(QWidget *parent = nullptr);
    ~VncView() override;

    void connectToServer(const QString &host, quint16 port);
    void disconnectFromServer();
    bool isConnected() const;

    QSize framebufferSize() const { return m_fb.size(); }
    QImage framebuffer() const { return m_fb; }

    void setScale(Scale s);
    Scale scale() const { return m_scale; }

    void sendCtrlAltDel();

    // Input grab: mouse and keyboard go to the guest while the window is active.
    // Release with Right Ctrl or the "Devices → Grab Input" menu.
    bool inputGrabbed() const { return m_inputGrab; }
    void setInputGrab(bool on);

signals:
    void serverConnected(int width, int height);
    void serverDisconnected();
    void frameUpdated();
    void inputGrabChanged(bool grabbed);
    void logMessage(const QString &line);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    enum class Stage { Idle, Version, Security, SecurityResult, ClientInit, ServerInit, Active };

    void confirmInputGrab();
    void enforceCapture();
    bool isReleaseKey(const QKeyEvent *event) const;

    void onSocketConnected();
    void onReadyRead();
    void onSocketError();
    void processBuffer();
    void requestNextFrame();
    void compactBuffer();
    void sendClientInit();
    void send(const QByteArray &data);
    void sendPixelFormat();
    void sendEncodings();
    void sendFbRequest(bool incremental);
    void sendPointer(int mask, int x, int y);
    void sendPointerRel(int mask, int dx, int dy);
    void sendKey(bool down, quint32 keysym);
    void updateCursorVisibility();
    QPoint toImage(const QPoint &widgetPos) const;
    QPoint toImageClamped(const QPoint &widgetPos) const;
    QPoint inputPosition(const QPoint &widgetPos) const;
    QPoint currentImagePos(const QPoint &widgetPos) const;
    QRect targetRect() const;
    static quint32 keysymFor(const QKeyEvent *event);

    QTcpSocket m_sock;
    QByteArray m_buf;
    qsizetype m_bufOff = 0;
    QTimer m_fbTimer;
    QElapsedTimer m_frameClock;
    Stage m_stage = Stage::Idle;
    int m_rfbMinor = 8;
    QImage m_fb;
    Scale m_scale = Scale::Auto;
    int m_btnMask = 0;
    int m_retry = 0;
    QString m_host;
    quint16 m_port = 0;
    QSet<quint32> m_pressedKeys;
    bool m_inputGrab = false;
    // Guest pointer type, learned from QEMU's PointerTypeChange pseudo-encoding:
    // absolute (usb-tablet) vs relative (PS/2). QEMU defaults to absolute.
    bool m_pointerAbsolute = true;
    bool m_hasLastPos = false;
    QPoint m_lastLocalPos;
    // While grabbed: recentring-warp mode (pointer kept at the centre so it
    // cannot leave the screen), and the accumulated virtual position in widget
    // coordinates used in that mode.
    bool m_captureWarp = false;
    QPoint m_virtPos;
    QTimer m_captureTimer;   // keeps the pointer inside the screen while grabbed
    // Guest hardware cursor (AlphaCursor/RichCursor pseudo-encoding) — drawn by
    // us instead of the host cursor, e.g. for a modern OS with usb-tablet.
    QImage m_cursor;
    QPoint m_cursorHot;
    bool m_cursorValid = false;
    bool m_pointerInside = false;
    QPoint m_localPointer;
};
