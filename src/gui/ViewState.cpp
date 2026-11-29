#include "ViewState.hpp"

#include <QAbstractItemModel>
#include <QAbstractSpinBox>
#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QSettings>
#include <QTabWidget>

namespace gui::view_state {

namespace {

// The widgets of one kind on a page, each with a key that stays the same from one run to the next: its object
// name when it has one, else its kind and place among its kind (pages build their widgets in a fixed order).
template <class W>
QList<QPair<QString, W*>> keyed(QWidget* page, const char* kind)
{
    QList<QPair<QString, W*>> out;
    int n = 0;
    for (W* w : page->findChildren<W*>()) {
        // A combo box's own line edit and drop-down list, or a spin box's line edit, are part of it.
        bool part = false;
        for (QWidget* up = w->parentWidget(); up && up != page; up = up->parentWidget())
            part |= qobject_cast<QComboBox*>(up) || qobject_cast<QAbstractSpinBox*>(up);
        if (part)
            continue;
        const QString key = w->objectName().isEmpty() ? QString("%1%2").arg(kind).arg(n) : w->objectName();
        ++n;
        out.append({key, w});
    }
    return out;
}

QString rowKey(const QAbstractItemModel* m, int row)
{
    QString key = m->index(row, 0).data(Qt::DisplayRole).toString();
    if (m->columnCount() > 1)
        key += QChar(0x1F) + m->index(row, 1).data(Qt::DisplayRole).toString();
    return key;
}

} // namespace

bool kept(const QString& pageName)
{
    static const QStringList pages = {"Plugins", "Conflicts", "Dependencies", "Assets", "Validation", "Changes"};
    return pages.contains(pageName);
}

void save(QWidget* page, const QString& pageName)
{
    if (!page || !kept(pageName))
        return;
    QSettings s;
    s.remove("view/" + pageName);
    s.beginGroup("view/" + pageName);
    for (const auto& [key, w] : keyed<QLineEdit>(page, "text"))
        if (!w->isReadOnly())
            s.setValue(key, w->text());
    for (const auto& [key, w] : keyed<QComboBox>(page, "list"))
        s.setValue(key, w->currentText());
    for (const auto& [key, w] : keyed<QCheckBox>(page, "check"))
        s.setValue(key, w->isChecked());
    for (const auto& [key, w] : keyed<QTabWidget>(page, "tab"))
        s.setValue(key, w->currentIndex());
    for (const auto& [key, w] : keyed<QAbstractItemView>(page, "table")) {
        const QModelIndex current = w->currentIndex();
        if (current.isValid() && w->model())
            s.setValue(key, rowKey(w->model(), current.row()));
    }
    s.endGroup();
}

void restoreInputs(QWidget* page, const QString& pageName)
{
    if (!page || !kept(pageName))
        return;
    QSettings s;
    s.beginGroup("view/" + pageName);
    for (const auto& [key, w] : keyed<QTabWidget>(page, "tab"))
        if (s.contains(key)) {
            const int i = s.value(key).toInt();
            if (i >= 0 && i < w->count())
                w->setCurrentIndex(i);
        }
    for (const auto& [key, w] : keyed<QCheckBox>(page, "check"))
        if (s.contains(key))
            w->setChecked(s.value(key).toBool());
    for (const auto& [key, w] : keyed<QComboBox>(page, "list"))
        if (s.contains(key)) {
            const int i = w->findText(s.value(key).toString());
            if (i >= 0)
                w->setCurrentIndex(i);
        }
    for (const auto& [key, w] : keyed<QLineEdit>(page, "text"))
        if (s.contains(key) && !w->isReadOnly() && w->text() != s.value(key).toString())
            w->setText(s.value(key).toString());
    s.endGroup();
}

void restoreSelection(QWidget* page, const QString& pageName)
{
    if (!page || !kept(pageName))
        return;
    QSettings s;
    s.beginGroup("view/" + pageName);
    for (const auto& [key, w] : keyed<QAbstractItemView>(page, "table")) {
        auto* m = w->model();
        if (!m || !s.contains(key))
            continue;
        const QString wanted = s.value(key).toString();
        for (int row = 0; row < m->rowCount(); ++row)
            if (rowKey(m, row) == wanted) {
                const QModelIndex i = m->index(row, 0);
                w->setCurrentIndex(i);
                w->scrollTo(i, QAbstractItemView::PositionAtCenter);
                break;
            }
    }
    s.endGroup();
}

} // namespace gui::view_state
