#include "NoteEditorOverlay.h"

#include <QKeyEvent>
#include <algorithm>

namespace pureclone {

NoteEditorOverlay::NoteEditorOverlay(QWidget* parent) : QPlainTextEdit(parent) {
    hide();
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
}

void NoteEditorOverlay::beginEditing(ItemId noteId,
                                     const QString& initialText,
                                     const QRect& screenRect,
                                     double fontSizePt,
                                     const ThemePalette& theme,
                                     bool useThemeColors,
                                     const QColor& customBg,
                                     const QColor& customText) {
    noteId_ = noteId;
    closing_ = false;

    const QColor bg = (useThemeColors || !customBg.isValid()) ? theme.noteBg : customBg;
    const QColor fg = (useThemeColors || !customText.isValid()) ? theme.noteText : customText;

    QFont f = font();
    f.setPointSizeF(std::clamp(fontSizePt, 9.0, 48.0));
    setFont(f);

    setStyleSheet(QStringLiteral(
        "QPlainTextEdit {"
        "  background-color: %1;"
        "  color: %2;"
        "  border: 2px solid %3;"
        "  border-radius: 10px;"
        "  padding: 10px;"
        "  selection-background-color: %3;"
        "  selection-color: %4;"
        "}"
    ).arg(bg.name(QColor::HexArgb),
          fg.name(QColor::HexArgb),
          theme.accent.name(QColor::HexArgb),
          theme.accentText.name(QColor::HexArgb)));

    const QRect clamped(
        std::max(8, screenRect.x()),
        std::max(8, screenRect.y()),
        std::max(180, screenRect.width()),
        std::max(72, screenRect.height()));
    setGeometry(clamped);
    setPlainText(initialText);
    moveCursor(QTextCursor::End);
    show();
    raise();
    setFocus(Qt::OtherFocusReason);
}

void NoteEditorOverlay::finishEditing(bool commit) {
    if (closing_ || noteId_ == kInvalidItemId) return;
    closing_ = true;
    const ItemId id = noteId_;
    const QString txt = toPlainText();
    noteId_ = kInvalidItemId;
    hide();
    if (commit) {
        emit editingCommitted(id, txt);
    } else {
        emit editingCancelled();
    }
}

void NoteEditorOverlay::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        finishEditing(true);
        return;
    }
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
        (event->modifiers() & Qt::ControlModifier)) {
        finishEditing(true);
        return;
    }
    QPlainTextEdit::keyPressEvent(event);
}

void NoteEditorOverlay::focusOutEvent(QFocusEvent* event) {
    QPlainTextEdit::focusOutEvent(event);
    if (!closing_ && isVisible()) {
        finishEditing(true);
    }
}

} // namespace pureclone
