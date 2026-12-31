#pragma once

#include "core/Settings.h"
#include "render/TextureCache.h"
#include "theme/ThemeEngine.h"

#include <QComboBox>
#include <QCheckBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QListWidget>
#include <QSlider>
#include <QSpinBox>
#include <QTableWidget>

namespace pureclone {

class KeymapDialog : public QDialog {
    Q_OBJECT
public:
    KeymapDialog(SettingsManager& settings,
                 ThemeEngine& themeEngine,
                 const CacheStats& cacheStats,
                 QWidget* parent = nullptr);

private:
    void populateThemeInspector();
    void populateKeymapTable(const QString& filter = {});

    SettingsManager& settings_;
    ThemeEngine& themeEngine_;

    QComboBox* themeSourceCombo_ = nullptr;
    QLabel* activeThemeLabel_ = nullptr;
    QWidget* swatchStrip_ = nullptr;
    QListWidget* watchedList_ = nullptr;
    QTableWidget* keyTable_ = nullptr;
};

} // namespace pureclone
