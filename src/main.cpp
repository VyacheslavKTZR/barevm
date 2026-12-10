#include "mainwindow.h"

#include <QApplication>
#include <QColor>
#include <QFile>
#include <QIcon>
#include <QLibraryInfo>
#include <QPalette>
#include <QStyleFactory>
#include <QStyleHints>

#ifdef Q_OS_LINUX
// Is the xcb (X11/XWayland) platform plugin actually installed? Forcing it
// when it is missing would make the application fail to start, so only switch
// to it when it can be loaded.
static bool hasXcbPlugin()
{
    const QString dir = QLibraryInfo::path(QLibraryInfo::PluginsPath)
                        + QStringLiteral("/platforms");
    if (QFile::exists(dir + QStringLiteral("/libqxcb.so")))
        return true;
    static const char *const kDirs[] = {
        "/usr/lib/qt6/plugins/platforms",
        "/usr/lib64/qt6/plugins/platforms",
        "/usr/lib/x86_64-linux-gnu/qt6/plugins/platforms",
        "/usr/lib/qt/plugins/platforms",
        "/usr/local/lib/qt6/plugins/platforms",
    };
    for (const char *d : kDirs) {
        if (QFile::exists(QLatin1String(d) + QStringLiteral("/libqxcb.so")))
            return true;
    }
    return false;
}
#endif

// The custom stylesheets assume light colors; the default Windows palette in
// dark mode would otherwise produce a mix of white panels and dark widgets.
static void applyLightTheme(QApplication &app)
{
    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    app.styleHints()->setColorScheme(Qt::ColorScheme::Light);
#endif

    const QColor text(QStringLiteral("#1f2328"));
    const QColor disabledText(QStringLiteral("#8c959f"));
    QPalette p;
    p.setColor(QPalette::Window, QColor(QStringLiteral("#f3f4f6")));
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, QColor(QStringLiteral("#ffffff")));
    p.setColor(QPalette::AlternateBase, QColor(QStringLiteral("#f6f8fa")));
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, QColor(QStringLiteral("#f6f8fa")));
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, QColor(QStringLiteral("#ffffff")));
    p.setColor(QPalette::ToolTipBase, QColor(QStringLiteral("#ffffff")));
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, QColor(QStringLiteral("#6e7781")));
    p.setColor(QPalette::Link, QColor(QStringLiteral("#0969da")));
    p.setColor(QPalette::Highlight, QColor(QStringLiteral("#2f7fd4")));
    p.setColor(QPalette::HighlightedText, QColor(QStringLiteral("#ffffff")));
    p.setColor(QPalette::Disabled, QPalette::WindowText, disabledText);
    p.setColor(QPalette::Disabled, QPalette::Text, disabledText);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, disabledText);
    p.setColor(QPalette::Disabled, QPalette::HighlightedText, disabledText);
    app.setPalette(p);
}

int main(int argc, char *argv[])
{
#ifdef Q_OS_LINUX
    // A plain Qt widget cannot grab the mouse or keyboard on Wayland, so a
    // guest screen cannot be driven there. X11/XWayland does support grabbing,
    // so prefer the xcb backend whenever an X11 display is available — even
    // when the session exports QT_QPA_PLATFORM=wayland (common on KDE/GNOME).
    // Set BAREVM_PLATFORM to force a different backend explicitly.
    if (!qEnvironmentVariableIsEmpty("BAREVM_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", qgetenv("BAREVM_PLATFORM"));
    } else {
        const QByteArray current = qgetenv("QT_QPA_PLATFORM");
        const bool maySwitch = current.isEmpty()
                               || current.startsWith(QByteArrayLiteral("wayland"));
        if (maySwitch && !qEnvironmentVariableIsEmpty("DISPLAY") && hasXcbPlugin())
            qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("xcb"));
    }
#endif

    QApplication app(argc, argv);
    applyLightTheme(app);

    // The internal application name stays "BareVM": it fixes the data
    // directory (QStandardPaths) and the QSettings keys, and must not change
    // between releases. The user-visible product name is set separately.
    QCoreApplication::setApplicationName(QStringLiteral("BareVM"));
#ifdef BAREVM_VERSION_STRING
    QCoreApplication::setApplicationVersion(
        QStringLiteral(BAREVM_VERSION_STRING));
#else
    QCoreApplication::setApplicationVersion(QStringLiteral("26.12-rc2"));
#endif
    QGuiApplication::setApplicationDisplayName(QStringLiteral("Pronin VM BareVM"));
    app.setWindowIcon(QIcon(QStringLiteral(":/logo.svg")));

    MainWindow window;
    window.show();
    return app.exec();
}
