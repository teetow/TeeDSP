#include "TrayController.h"
#include "VisualizerWindow.h"

#include <QAction>
#include <QApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QIcon>
#include <QMainWindow>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QStyle>
#include <QSystemTrayIcon>

namespace ui {

namespace {
QIcon resolveBaseTrayIcon(QMainWindow *window)
{
    if (window && !window->windowIcon().isNull()) return window->windowIcon();
    if (!QApplication::windowIcon().isNull()) return QApplication::windowIcon();
    return QApplication::style()->standardIcon(QStyle::SP_ComputerIcon);
}

QPixmap toGrayscale(const QPixmap &src)
{
    if (src.isNull()) return src;
    QImage img = src.toImage().convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < img.height(); ++y) {
        QRgb *row = reinterpret_cast<QRgb *>(img.scanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            const int a = qAlpha(row[x]);
            const int gray = qGray(row[x]);
            row[x] = qRgba(gray, gray, gray, a);
        }
    }
    return QPixmap::fromImage(img);
}

QIcon trayIconForState(const QIcon &baseIcon, bool running)
{
    QIcon out;
    for (const int size : {16, 24, 32}) {
        QPixmap pm = baseIcon.pixmap(size, size);
        if (pm.isNull()) {
            pm = QPixmap(size, size);
            pm.fill(Qt::transparent);
        }

        out.addPixmap(running ? pm : toGrayscale(pm));
    }
    return out;
}
} // namespace

TrayController::TrayController(QMainWindow *window, VisualizerWindow &visualizer)
    : QObject(window)
    , m_window(window)
{
    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        // No tray — degrade gracefully; the rest of the app still works.
        return;
    }

    m_tray = new QSystemTrayIcon(this);
    const QIcon baseIcon = resolveBaseTrayIcon(m_window);
    m_runningIcon = trayIconForState(baseIcon, true);
    m_stoppedIcon = trayIconForState(baseIcon, false);
    m_tray->setIcon(m_stoppedIcon);
    m_statusText = QStringLiteral("TeeDSP");
    m_tray->setToolTip(m_statusText);
    m_runningKnown = true;

    m_menu = new QMenu(window);

    m_showAction = m_menu->addAction(QStringLiteral("&Show TeeDSP"));
    connect(m_showAction, &QAction::triggered, this, &TrayController::onShowToggle);

    m_menu->addSeparator();

    visualizer.addToMenu(m_menu);
    m_menu->addSeparator();

    m_bypassAction = m_menu->addAction(QStringLiteral("&Bypass DSP"));
    m_bypassAction->setCheckable(true);
    connect(m_bypassAction, &QAction::toggled, this, &TrayController::onBypass);

    m_startWithWindowsAction = m_menu->addAction(QStringLiteral("Start &with Windows"));
    m_startWithWindowsAction->setCheckable(true);
    connect(m_startWithWindowsAction, &QAction::toggled, this, &TrayController::onStartWithWindows);

    m_menu->addSeparator();

    m_quitAction = m_menu->addAction(QStringLiteral("&Quit TeeDSP"));
    connect(m_quitAction, &QAction::triggered, this, &TrayController::onQuit);

    m_menu->addSeparator();

    // Use the executable's mtime so the timestamp reflects the actual binary
    // we're running, not just when this .cpp last compiled.
    const QFileInfo appBinary(QCoreApplication::applicationFilePath());
    const QString buildStamp = appBinary.lastModified().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
    QAction *buildInfo = m_menu->addAction(QStringLiteral("Build %1").arg(buildStamp));
    buildInfo->setEnabled(false);

    m_tray->setContextMenu(m_menu);
    connect(m_tray, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason r) { onActivated(static_cast<int>(r)); });

    m_tray->show();
}

void TrayController::setStatusText(const QString &text)
{
    if (m_statusText == text) return;
    m_statusText = text;
    if (m_tray) m_tray->setToolTip(m_statusText);
}

void TrayController::setRunning(bool running)
{
    if (m_runningKnown && m_running == running) return;
    m_running = running;
    m_runningKnown = true;
    if (m_tray) m_tray->setIcon(running ? m_runningIcon : m_stoppedIcon);
}

void TrayController::setBypass(bool bypass)
{
    if (m_bypassAction) {
        QSignalBlocker block(m_bypassAction);
        m_bypassAction->setChecked(bypass);
    }
}

void TrayController::setStartWithWindows(bool on)
{
    if (m_startWithWindowsAction) {
        QSignalBlocker block(m_startWithWindowsAction);
        m_startWithWindowsAction->setChecked(on);
    }
}

void TrayController::onActivated(int reason)
{
    if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
        onShowToggle();
    }
}

void TrayController::onShowToggle()
{
    if (!m_window) return;
    if (m_window->isVisible() && !m_window->isMinimized()) {
        m_window->hide();
    } else {
        m_window->showNormal();
        m_window->raise();
        m_window->activateWindow();
    }
}

void TrayController::onBypass(bool b)               { emit bypassToggled(b); }
void TrayController::onStartWithWindows(bool b)     { emit startWithWindowsToggled(b); }
void TrayController::onQuit()                       { emit quitRequested(); }

} // namespace ui
