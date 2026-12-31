#include "CommandPalette.h"

#include <QKeyEvent>
#include <QVBoxLayout>

#include <algorithm>

namespace pureclone {

CommandPalette::CommandPalette(QWidget* parent)
    : QDialog(parent, Qt::Popup | Qt::FramelessWindowHint) {
    setModal(false);
    setAttribute(Qt::WA_TranslucentBackground, false);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(6);

    input_ = new QLineEdit(this);
    input_->setPlaceholderText(QStringLiteral("Type a command, note, image, or recent board..."));
    input_->installEventFilter(this);

    list_ = new QListWidget(this);
    list_->setUniformItemSizes(true);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setFocusPolicy(Qt::NoFocus);

    layout->addWidget(input_);
    layout->addWidget(list_, 1);

    connect(input_, &QLineEdit::textChanged, this, &CommandPalette::rebuildFiltered);
    connect(list_, &QListWidget::itemActivated, this, [this](QListWidgetItem*) { executeSelected(); });
    connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem*) { executeSelected(); });
}

void CommandPalette::setTheme(const ThemePalette& theme) {
    theme_ = theme;
    setStyleSheet(QStringLiteral(
        "QDialog {"
        "  background-color: %1;"
        "  border: 1px solid %2;"
        "  border-radius: 10px;"
        "}"
        "QLineEdit {"
        "  background-color: %3;"
        "  color: %4;"
        "  border: 1px solid %2;"
        "  border-radius: 7px;"
        "  padding: 9px 12px;"
        "  font-size: 13px;"
        "}"
        "QLineEdit:focus { border-color: %5; }"
        "QListWidget {"
        "  background-color: transparent;"
        "  color: %4;"
        "  border: none;"
        "  outline: none;"
        "  font-size: 12px;"
        "}"
        "QListWidget::item {"
        "  padding: 7px 10px;"
        "  border-radius: 6px;"
        "}"
        "QListWidget::item:selected {"
        "  background-color: %5;"
        "  color: %6;"
        "}"
    ).arg(theme.surfaceBg.name(QColor::HexArgb),
          theme.surfaceBorder.name(QColor::HexArgb),
          theme.surfaceAltBg.name(QColor::HexArgb),
          theme.textPrimary.name(QColor::HexArgb),
          theme.accent.name(QColor::HexArgb),
          theme.accentText.name(QColor::HexArgb)));
}

int CommandPalette::fuzzyScore(const QString& query, const QString& candidate) {
    if (query.isEmpty()) return 1;
    const QString q = query.toLower();
    const QString c = candidate.toLower();

    // Direct substring boost
    const qsizetype sub = c.indexOf(q);
    if (sub >= 0) {
        return 1000 - static_cast<int>(sub) * 4 - static_cast<int>(c.size() - q.size());
    }

    int score = 0;
    qsizetype qi = 0;
    qsizetype lastMatch = -1;
    for (qsizetype ci = 0; ci < c.size() && qi < q.size(); ++ci) {
        if (c[ci] == q[qi]) {
            score += 12;
            if (ci == 0 || c[ci - 1] == ' ' || c[ci - 1] == ':' || c[ci - 1] == '/') {
                score += 20; // Word boundary bonus
            }
            if (lastMatch >= 0 && ci == lastMatch + 1) {
                score += 15; // Consecutive bonus
            }
            lastMatch = ci;
            ++qi;
        }
    }
    if (qi < q.size()) return -1;
    return score - static_cast<int>(c.size());
}

void CommandPalette::openWithEntries(std::vector<PaletteEntry> entries, const QRect& hostGeometry) {
    allEntries_ = std::move(entries);
    input_->clear();
    rebuildFiltered({});

    const int w = std::clamp(hostGeometry.width() / 2, 420, 620);
    const int h = std::clamp(hostGeometry.height() * 55 / 100, 300, 460);
    const int x = hostGeometry.x() + (hostGeometry.width() - w) / 2;
    const int y = hostGeometry.y() + std::max(36, hostGeometry.height() / 8);
    setGeometry(x, y, w, h);
    show();
    raise();
    activateWindow();
    input_->setFocus(Qt::PopupFocusReason);
}

void CommandPalette::rebuildFiltered(const QString& query) {
    struct Scored {
        size_t idx;
        int score;
    };
    std::vector<Scored> matches;
    matches.reserve(allEntries_.size());

    for (size_t i = 0; i < allEntries_.size(); ++i) {
        const QString combined = allEntries_[i].category + QLatin1Char(' ') + allEntries_[i].title;
        const int s = fuzzyScore(query.trimmed(), combined);
        if (s >= 0) {
            matches.push_back({i, s});
        }
    }
    if (!query.trimmed().isEmpty()) {
        std::stable_sort(matches.begin(), matches.end(), [](const Scored& a, const Scored& b) {
            return a.score > b.score;
        });
    }

    list_->clear();
    filteredIndices_.clear();
    const size_t limit = std::min<size_t>(matches.size(), 60);
    filteredIndices_.reserve(limit);
    for (size_t i = 0; i < limit; ++i) {
        const auto& e = allEntries_[matches[i].idx];
        filteredIndices_.push_back(matches[i].idx);

        QString text = e.category.isEmpty()
            ? e.title
            : QStringLiteral("[%1]  %2").arg(e.category, e.title);
        if (!e.shortcut.isEmpty()) {
            text += QStringLiteral("    (%1)").arg(e.shortcut);
        }
        list_->addItem(text);
    }
    if (list_->count() > 0) {
        list_->setCurrentRow(0);
    }
}

void CommandPalette::executeSelected() {
    const int row = list_->currentRow();
    if (row < 0 || row >= static_cast<int>(filteredIndices_.size())) {
        hide();
        return;
    }
    auto cb = allEntries_[filteredIndices_[row]].callback;
    hide();
    if (cb) cb();
}

bool CommandPalette::eventFilter(QObject* watched, QEvent* event) {
    if (watched == input_ && event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (ke->key() == Qt::Key_Escape) {
            hide();
            return true;
        }
        if (ke->key() == Qt::Key_Down) {
            if (list_->count() > 0) {
                list_->setCurrentRow((list_->currentRow() + 1) % list_->count());
            }
            return true;
        }
        if (ke->key() == Qt::Key_Up) {
            if (list_->count() > 0) {
                const int prev = list_->currentRow() - 1;
                list_->setCurrentRow(prev < 0 ? list_->count() - 1 : prev);
            }
            return true;
        }
        if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
            executeSelected();
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

} // namespace pureclone
