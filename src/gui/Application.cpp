#include "Application.hpp"

#include <spdlog/spdlog.h>

#include <QDialog>
#include <QEvent>
#include <QMessageBox>
#include <QPointer>
#include <QScreen>
#include <QThread>

#include <algorithm>
#include <exception>

namespace gui {

QSize largestWindow(QSize freeArea)
{
    return {freeArea.width(), std::max(freeArea.height() - 40, 0)}; // the title bar
}

bool fitToSize(QWidget* window, QSize largest)
{
    if (window->minimumWidth() > largest.width() || window->minimumHeight() > largest.height())
        window->setMinimumSize(window->minimumSize().boundedTo(largest));
    if (window->width() <= largest.width() && window->height() <= largest.height())
        return false;
    window->resize(window->size().boundedTo(largest));
    return true;
}

bool fitToScreen(QWidget* window)
{
    const QScreen* screen = window->screen();
    return screen && fitToSize(window, largestWindow(screen->availableGeometry().size()));
}

void showUnexpectedError(const QString& what)
{
    static QPointer<QMessageBox> open;
    if (open)
        return;
    open = new QMessageBox(QMessageBox::Warning, "Something went wrong",
                           "That did not finish because of an unexpected error:\n\n" + what +
                               "\n\nYou can carry on. If it happens again, please report it with a support bundle "
                               "(Diagnostics → Support Bundle), which holds the log.",
                           QMessageBox::Ok, QApplication::activeModalWidget() ? QApplication::activeModalWidget()
                                                                              : QApplication::activeWindow());
    open->setObjectName("unexpectedError");
    open->setAttribute(Qt::WA_DeleteOnClose);
    open->setWindowModality(Qt::ApplicationModal);
    open->show();
}

Application::Application(int& argc, char** argv) : QApplication(argc, argv) {}

bool Application::notify(QObject* receiver, QEvent* event)
{
    if (event->type() == QEvent::Show && !event->spontaneous()) // widgets: always the main thread
        if (auto* dialog = qobject_cast<QDialog*>(receiver); dialog && dialog->isWindow())
            fitToScreen(dialog);
    QString what;
    try {
        return QApplication::notify(receiver, event);
    } catch (const std::exception& e) {
        what = QString::fromUtf8(e.what());
    } catch (...) {
        what = "unknown error";
    }
    spdlog::error("Unexpected error: {}", what.toStdString());
    if (QThread::currentThread() == thread()) // windows belong to the main thread; from another it is only logged
        showUnexpectedError(what);
    return true;
}

} // namespace gui
