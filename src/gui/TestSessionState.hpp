#pragma once

// What the guided test session has seen so far, kept in QSettings under testSession/: the build being tested and
// each step done (by the app noticing it, or ticked by hand). A newer exported build starts the steps over.

#include <QSettings>
#include <QString>

namespace gui::test_session {

inline QString key(const char* step) { return QString("testSession/") + step; }
inline bool done(const char* step) { return QSettings().value(key(step), false).toBool(); }
inline void mark(const char* step, bool on = true) { QSettings().setValue(key(step), on); }
// A step that only counts once the one before it has happened (played after Apply, summary after playing).
inline void markAfter(const char* step, const char* before)
{
    if (done(before))
        mark(step);
}
// The build being tested: a different one forgets the steps done for the last.
inline void useBuild(qint64 build)
{
    QSettings s;
    if (s.value("testSession/build", 0).toLongLong() == build)
        return;
    s.remove("testSession");
    s.setValue("testSession/build", build);
}

} // namespace gui::test_session
