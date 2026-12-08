#include "mainwindow.h"

#include <QApplication>
#include <QColor>
#include <QFile>
#include <QIcon>
#include <QLibraryInfo>
#include <QPalette>
#include <QStyleFactory>
#include <QStyleHints>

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
    // On Wayland mouse/keyboard grabbing is not supported for plain Qt
    // widgets, while on X11 (XWayland under WSLg) it works. Prefer xcb by
    // default when it is installed and an X11 display is available.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")
        && !qEnvironmentVariableIsEmpty("DISPLAY")) {
        const QString xcbPlugin = QLibraryInfo::path(QLibraryInfo::PluginsPath)
                                  + QStringLiteral("/platforms/libqxcb.so");
        if (QFile::exists(xcbPlugin))
            qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("xcb"));
    }
#endif

    QApplication app(argc, argv);
    applyLightTheme(app);

    QCoreApplication::setApplicationName(QStringLiteral("BareVM"));
    QCoreApplication::setApplicationVersion(QStringLiteral("26.12-rc1"));
    app.setWindowIcon(QIcon(QStringLiteral(":/logo.svg")));

    MainWindow window;
    window.show();
    return app.exec();
}
