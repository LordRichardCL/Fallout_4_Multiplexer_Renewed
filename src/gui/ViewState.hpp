#pragma once

// What a page showed when the app closed: its search boxes, filter lists, check boxes, tabs and the row
// selected in each table. Saved per page (QSettings "view/<page>/..."), restored the first time the page is
// shown after the app reopens, once its data is loaded. A row is found again by what it shows (its first two
// columns), never by its position, so a changed table selects nothing rather than the wrong row.

#include <QString>

class QWidget;

namespace gui::view_state {

// The pages whose view is kept: the ones that browse results (never Settings or Compilation, whose fields are
// settings of their own).
bool kept(const QString& pageName);

void save(QWidget* page, const QString& pageName);
// Search text, filters, check boxes and tabs (before the selection: they decide which rows are listed).
void restoreInputs(QWidget* page, const QString& pageName);
// The selected row of each table, found by its first two columns, scrolled into view.
void restoreSelection(QWidget* page, const QString& pageName);

} // namespace gui::view_state
