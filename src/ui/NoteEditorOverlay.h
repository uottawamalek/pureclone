#pragma once

#include "core/Types.h"

#include <QPlainTextEdit>

namespace pureclone {

class NoteEditorOverlay : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit NoteEditorOverlay(QWidget* parent = nullptr);

    void beginEditing(ItemId noteId,
                      const QString& initialText,
                      const QRect& screenRect,
                      double fontSizePt,
                      const ThemePalette& theme,
                      bool useThemeColors,
                      const QColor& customBg,
                      const QColor& customText);

    void finishEditing(bool commit = true);
    [[nodiscard]] ItemId editingNoteId() const { return noteId_; }
    [[nodiscard]] bool isEditing() const { return noteId_ != kInvalidItemId && isVisible(); }

signals:
    void editingCommitted(pureclone::ItemId noteId, const QString& newText);
    void editingCancelled();

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

private:
    ItemId noteId_ = kInvalidItemId;
    bool closing_ = false;
};

} // namespace pureclone
