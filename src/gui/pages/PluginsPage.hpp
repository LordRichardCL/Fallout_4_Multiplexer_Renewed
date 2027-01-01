#pragma once

#include "pages/Page.hpp"

#include <QSet>

class QCheckBox;
class QLineEdit;
class QTableView;
class QTextBrowser;
class QPushButton;

class QFrame;
class QCheckBox;
class QLabel;

namespace gui {

class FilterChips;
class SqlModel;

class PluginsPage : public Page {
    Q_OBJECT
public:
    explicit PluginsPage(AppController* app, QWidget* parent = nullptr);
    void refresh() override;
    // Blocking types and every plugin's header, record types and eligibility, as tab-separated text.
    QString exportText();
    // Shows the plugin (all plugins listed, the plugin selected with its details).
    void focusPlugin(const QString& name);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QStringList linkNames_; // every plugin name (HTML-escaped), longest first, for links in the details
    QString linked(const QString& escaped) const;
    QString redundantHtml(const QString& plugin = {}) const;
    QSet<int> hiddenColumns_{7, 9}; // plugin list columns hidden (right-click the header to change)
    struct SummaryCard {
        QFrame* frame = nullptr;
        QLabel* value = nullptr;
        QLabel* hint = nullptr;
        QLabel* esl = nullptr;
        QLabel* eslFlaggedEsp = nullptr;
        QLabel* esp = nullptr;
        QLabel* esm = nullptr;
        QLabel* mediumName = nullptr; // shown only when there are medium plugins (MediumMasters.dll)
        QLabel* medium = nullptr;
    };
    SummaryCard makeSummaryCard(const QString& title, const QString& chip, const QColor& accent, bool breakdown);
    void updateSummary();
    void reload();
    void showDetails(int row);
    void showBlocker(int row);
    void updateSwitchButtons();
    // Chooses among the redundant plugins to switch off, or the ones switched off to switch back on.
    void chooseSwitch(bool on);

    FilterChips* chips_;
    QWidget* summary_;
    SummaryCard total_, eligible_, ineligible_;
    QLineEdit* search_;
    QTableView* table_;
    SqlModel* model_;
    QTextBrowser* details_;
    QPushButton* exclude_;
    QPushButton* redirect_ = nullptr;
    QPushButton* keepOff_ = nullptr;
    QPushButton* switchOff_ = nullptr; // shown with the Redundant list
    QPushButton* switchOn_ = nullptr;
    QString selectedPlugin_;
    bool generatedMode_ = false;
    QCheckBox* showInactive_;
    bool blockersMode_ = false;
};

} // namespace gui
