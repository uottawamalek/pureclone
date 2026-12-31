#pragma once

#include "core/Types.h"

#include <QDialog>
#include <QLineEdit>
#include <QListWidget>

#include <functional>
#include <vector>

namespace pureclone {

struct PaletteEntry {
    QString title;
    QString category;
    QString shortcut;
    std::function<void()> callback;
};

class CommandPalette : public QDialog {
    Q_OBJECT
public:
    explicit CommandPalette(QWidget* parent = nullptr);

    void setTheme(const ThemePalette& theme);
    void openWithEntries(std::vector<PaletteEntry> entries, const QRect& hostGeometry);

    // Fuzzy subsequence score (higher is better; <0 means no match)
    static int fuzzyScore(const QString& query, const QString& candidate);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void rebuildFiltered(const QString& query);
    void executeSelected();

    QLineEdit* input_ = nullptr;
    QListWidget* list_ = nullptr;
    ThemePalette theme_;
    std::vector<PaletteEntry> allEntries_;
    std::vector<size_t> filteredIndices_;
};

} // namespace pureclone
