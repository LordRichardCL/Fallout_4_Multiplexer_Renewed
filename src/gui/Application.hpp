#pragma once

#include <QApplication>
#include <QSize>

class QWidget;

namespace gui {

// The largest a window can be on a screen with this free area (without the taskbar), title bar included.
QSize largestWindow(QSize freeArea);
// Makes a window no larger than its screen, its minimum size too: on a laptop at 150% scaling (1280 x 720) a
// window made for more would keep its bottom buttons below the edge. True when it had to be made smaller.
bool fitToScreen(QWidget* window);
bool fitToSize(QWidget* window, QSize largest);

// QApplication with two safety nets: an exception that reaches the event loop is logged and shown instead of
// closing the app without a word, and every dialog fits the screen it opens on.
class Application : public QApplication {
public:
    Application(int& argc, char** argv);
    bool notify(QObject* receiver, QEvent* event) override;
};

// What an unexpected error shows (one window at a time; more of them are only logged).
void showUnexpectedError(const QString& what);

} // namespace gui
