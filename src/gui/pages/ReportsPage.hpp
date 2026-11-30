#pragma once

#include "pages/Page.hpp"

#include <QByteArray>

#include <filesystem>

class QComboBox;
class QListWidget;
class QTextBrowser;
class QPushButton;

namespace gui {

class ReportsPage : public Page {
    Q_OBJECT
public:
    explicit ReportsPage(AppController* app, QWidget* parent = nullptr);
    void refresh() override;

private:
    void showReport();
    void exportReport(const QString& format);
    void exportAll();
    void fillSources();
    // The past build chosen in "Showing" (empty: this session's results).
    std::filesystem::path chosenBuild() const;
    void showSaved(int row);

    QComboBox* source_;
    QPushButton* openFull_;
    QPushButton* builds_;
    std::filesystem::path savedFor_; // the build whose saved report is in saved_
    QByteArray saved_;

    QListWidget* list_;
    QTextBrowser* preview_;
    QPushButton* html_;
    QPushButton* json_;
    QPushButton* txt_;
    QPushButton* pdf_;
    QPushButton* all_;
    QString currentHtml_;
};

} // namespace gui
