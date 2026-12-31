#include "KeymapDialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLineEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace pureclone {

KeymapDialog::KeymapDialog(SettingsManager& settings,
                           ThemeEngine& themeEngine,
                           const CacheStats& cacheStats,
                           QWidget* parent)
    : QDialog(parent), settings_(settings), themeEngine_(themeEngine) {
    setWindowTitle(QStringLiteral("PureClone Preferences"));
    resize(620, 480);

    auto* root = new QVBoxLayout(this);
    auto* tabs = new QTabWidget(this);
    root->addWidget(tabs, 1);

    // --- Tab 1: General & Performance ---
    auto* genTab = new QWidget(this);
    auto* genForm = new QFormLayout(genTab);
    genForm->setSpacing(10);

    auto* vramSpin = new QSpinBox(genTab);
    vramSpin->setRange(128, 4096);
    vramSpin->setSingleStep(128);
    vramSpin->setSuffix(QStringLiteral(" MB"));
    vramSpin->setValue(settings_.data().vramBudgetMB);
    connect(vramSpin, &QSpinBox::valueChanged, this, [this](int v) {
        settings_.data().vramBudgetMB = v;
        settings_.save();
        emit settings_.settingsChanged();
    });
    genForm->addRow(QStringLiteral("GPU Texture VRAM Budget:"), vramSpin);

    const double fullMB = double(cacheStats.fullVramBytes) / (1024.0 * 1024.0);
    const double proxyMB = double(cacheStats.proxyVramBytes) / (1024.0 * 1024.0);
    auto* statsLbl = new QLabel(
        QStringLiteral("%1 MB full (%2 textures) + %3 MB proxies (%4 resident)")
            .arg(fullMB, 0, 'f', 1)
            .arg(cacheStats.residentFullCount)
            .arg(proxyMB, 0, 'f', 1)
            .arg(cacheStats.residentProxyCount),
        genTab);
    genForm->addRow(QStringLiteral("Live GPU Cache:"), statsLbl);

    auto addCheck = [&](const QString& label, bool& field) {
        auto* cb = new QCheckBox(label, genTab);
        cb->setChecked(field);
        connect(cb, &QCheckBox::toggled, this, [this, &field](bool on) {
            field = on;
            settings_.save();
            emit settings_.settingsChanged();
        });
        genForm->addRow(QString(), cb);
    };
    addCheck(QStringLiteral("Show sleek on-canvas transform handles"), settings_.data().showTransformHandles);
    addCheck(QStringLiteral("Show auto-fading corner HUD pills"), settings_.data().showHudPills);
    addCheck(QStringLiteral("Embed dropped images inside .pclone boards by default"), settings_.data().embedImagesByDefault);
    addCheck(QStringLiteral("Restore last opened board on startup"), settings_.data().restoreLastBoard);
    addCheck(QStringLiteral("Enable background crash-recovery auto-save"), settings_.data().autoSaveEnabled);
    addCheck(QStringLiteral("Smooth damped camera animations (Space focus / Fit)"), settings_.data().smoothAnimations);

    auto* panSpin = new QDoubleSpinBox(genTab);
    panSpin->setRange(0.25, 3.0);
    panSpin->setSingleStep(0.1);
    panSpin->setValue(settings_.data().touchpadPanSpeed);
    connect(panSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        settings_.data().touchpadPanSpeed = v;
        settings_.save();
        emit settings_.settingsChanged();
    });
    genForm->addRow(QStringLiteral("Touchpad Pan Speed:"), panSpin);

    auto* zoomSpin = new QDoubleSpinBox(genTab);
    zoomSpin->setRange(0.25, 3.0);
    zoomSpin->setSingleStep(0.1);
    zoomSpin->setValue(settings_.data().zoomSensitivity);
    connect(zoomSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        settings_.data().zoomSensitivity = v;
        settings_.save();
        emit settings_.settingsChanged();
    });
    genForm->addRow(QStringLiteral("Zoom Sensitivity:"), zoomSpin);

    tabs->addTab(genTab, QStringLiteral("Performance && Ergonomics"));

    // --- Tab 2: Universal Theme Inspector ---
    auto* themeTab = new QWidget(this);
    auto* tLayout = new QVBoxLayout(themeTab);

    auto* topRow = new QHBoxLayout();
    topRow->addWidget(new QLabel(QStringLiteral("Theme Source:"), themeTab));
    themeSourceCombo_ = new QComboBox(themeTab);
    themeSourceCombo_->addItems({
        QStringLiteral("Auto (Smart qt6ct / Kvantum / GTK / Portal)"),
        QStringLiteral("Qt6ct Palette"),
        QStringLiteral("Kvantum Theme"),
        QStringLiteral("GTK / Lemma CSS"),
        QStringLiteral("Qt System Palette"),
    });
    themeSourceCombo_->setCurrentIndex(static_cast<int>(settings_.data().themeSource));
    connect(themeSourceCombo_, &QComboBox::currentIndexChanged, this, [this](int idx) {
        const auto pref = static_cast<ThemeSourcePref>(idx);
        settings_.data().themeSource = pref;
        settings_.save();
        themeEngine_.setSourcePreference(pref);
    });
    topRow->addWidget(themeSourceCombo_, 1);

    auto* reloadBtn = new QPushButton(QStringLiteral("Reload Now"), themeTab);
    connect(reloadBtn, &QPushButton::clicked, &themeEngine_, &ThemeEngine::reloadNow);
    topRow->addWidget(reloadBtn);
    tLayout->addLayout(topRow);

    activeThemeLabel_ = new QLabel(themeTab);
    tLayout->addWidget(activeThemeLabel_);

    swatchStrip_ = new QWidget(themeTab);
    swatchStrip_->setMinimumHeight(44);
    new QHBoxLayout(swatchStrip_);
    tLayout->addWidget(swatchStrip_);

    tLayout->addWidget(new QLabel(QStringLiteral("Watched Live Theme Paths (atomic-replace & symlink safe):"), themeTab));
    watchedList_ = new QListWidget(themeTab);
    tLayout->addWidget(watchedList_, 1);

    connect(&themeEngine_, &ThemeEngine::themeChanged, this, [this](const ThemePalette&) {
        populateThemeInspector();
    });
    populateThemeInspector();

    tabs->addTab(themeTab, QStringLiteral("Live Theme Inspector"));

    // --- Tab 3: Customizable Keybindings ---
    auto* keyTab = new QWidget(this);
    auto* kLayout = new QVBoxLayout(keyTab);

    auto* kTop = new QHBoxLayout();
    auto* searchEdit = new QLineEdit(keyTab);
    searchEdit->setPlaceholderText(QStringLiteral("Filter actions..."));
    connect(searchEdit, &QLineEdit::textChanged, this, &KeymapDialog::populateKeymapTable);
    kTop->addWidget(searchEdit, 1);

    auto* resetBtn = new QPushButton(QStringLiteral("Reset Defaults"), keyTab);
    connect(resetBtn, &QPushButton::clicked, this, [this, searchEdit]() {
        settings_.resetDefaultKeymap();
        settings_.save();
        populateKeymapTable(searchEdit->text());
    });
    kTop->addWidget(resetBtn);
    kLayout->addLayout(kTop);

    keyTable_ = new QTableWidget(keyTab);
    keyTable_->setColumnCount(2);
    keyTable_->setHorizontalHeaderLabels({QStringLiteral("Action"), QStringLiteral("Shortcut")});
    keyTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    keyTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    keyTable_->verticalHeader()->setVisible(false);
    kLayout->addWidget(keyTable_, 1);
    populateKeymapTable();

    tabs->addTab(keyTab, QStringLiteral("Keybindings"));

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::accept);
    root->addWidget(buttons);
}

void KeymapDialog::populateThemeInspector() {
    const auto& tp = themeEngine_.palette();
    activeThemeLabel_->setText(
        QStringLiteral("Active Theme: <b>%1</b> (%2 mode)  ·  TIP: `pureclone --reload-theme` or `SIGUSR1` also reloads live")
            .arg(themeEngine_.activeSourceDescription(), tp.isDark ? QStringLiteral("Dark") : QStringLiteral("Light")));

    auto* lay = qobject_cast<QHBoxLayout*>(swatchStrip_->layout());
    if (lay) {
        while (auto* item = lay->takeAt(0)) {
            delete item->widget();
            delete item;
        }
        const std::vector<std::pair<QString, QColor>> swatches{
            {QStringLiteral("Canvas"), tp.canvasBg},
            {QStringLiteral("Surface"), tp.surfaceBg},
            {QStringLiteral("Alt"), tp.surfaceAltBg},
            {QStringLiteral("Accent"), tp.accent},
            {QStringLiteral("Note"), tp.noteBg},
            {QStringLiteral("Text"), tp.textPrimary},
            {QStringLiteral("Border"), tp.surfaceBorder},
        };
        for (const auto& [name, col] : swatches) {
            auto* lbl = new QLabel(QStringLiteral("%1\n%2").arg(name, col.name()), swatchStrip_);
            lbl->setAlignment(Qt::AlignCenter);
            const QColor fg = (col.lightness() < 128) ? QColor(245, 245, 248) : QColor(20, 20, 24);
            lbl->setStyleSheet(QStringLiteral(
                "QLabel { background:%1; color:%2; border-radius:6px; padding:4px; font-size:10px; }")
                .arg(col.name(), fg.name()));
            lay->addWidget(lbl);
        }
    }

    watchedList_->clear();
    watchedList_->addItems(themeEngine_.watchedPaths());
}

void KeymapDialog::populateKeymapTable(const QString& filter) {
    std::vector<std::pair<QString, QString>> rows;
    for (const auto& [k, v] : settings_.data().keymap) {
        if (filter.isEmpty() || k.contains(filter, Qt::CaseInsensitive) ||
            v.contains(filter, Qt::CaseInsensitive)) {
            rows.emplace_back(k, v);
        }
    }
    std::sort(rows.begin(), rows.end());

    keyTable_->setRowCount(static_cast<int>(rows.size()));
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        auto* actItem = new QTableWidgetItem(rows[i].first);
        actItem->setFlags(actItem->flags() & ~Qt::ItemIsEditable);
        keyTable_->setItem(i, 0, actItem);

        auto* edit = new QKeySequenceEdit(QKeySequence(rows[i].second), keyTable_);
        const QString actionId = rows[i].first;
        connect(edit, &QKeySequenceEdit::keySequenceChanged, this, [this, actionId](const QKeySequence& seq) {
            settings_.setShortcut(actionId, seq.toString(QKeySequence::PortableText));
            settings_.save();
        });
        keyTable_->setCellWidget(i, 1, edit);
    }
}

} // namespace pureclone
