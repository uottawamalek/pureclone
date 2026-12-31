#include "UndoStack.h"

namespace pureclone {

UndoStack::UndoStack(QObject* parent) : QObject(parent) {}

void UndoStack::push(std::unique_ptr<UndoCommand> cmd, bool executeRedo) {
    if (!cmd) {
        return;
    }
    if (executeRedo) {
        cmd->redo();
    }

    if (index_ < static_cast<int>(commands_.size())) {
        commands_.erase(commands_.begin() + index_, commands_.end());
        if (cleanIndex_ > index_) {
            cleanIndex_ = -1;
        }
    }

    if (index_ > 0 && cmd->mergeId() >= 0) {
        UndoCommand* prev = commands_[index_ - 1].get();
        if (prev->mergeId() == cmd->mergeId() && prev->mergeWith(cmd.get())) {
            emit stackChanged();
            return;
        }
    }

    commands_.push_back(std::move(cmd));
    index_ = static_cast<int>(commands_.size());

    if (static_cast<int>(commands_.size()) > kMaxCommands) {
        const int excess = static_cast<int>(commands_.size()) - kMaxCommands;
        commands_.erase(commands_.begin(), commands_.begin() + excess);
        index_ -= excess;
        if (cleanIndex_ >= 0) {
            cleanIndex_ -= excess;
            if (cleanIndex_ < 0) {
                cleanIndex_ = -1;
            }
        }
    }

    emit stackChanged();
}

void UndoStack::undo() {
    if (!canUndo()) {
        return;
    }
    --index_;
    commands_[index_]->undo();
    emit stackChanged();
}

void UndoStack::redo() {
    if (!canRedo()) {
        return;
    }
    commands_[index_]->redo();
    ++index_;
    emit stackChanged();
}

void UndoStack::clear() {
    commands_.clear();
    index_ = 0;
    cleanIndex_ = 0;
    emit stackChanged();
}

void UndoStack::markClean() {
    cleanIndex_ = index_;
    emit stackChanged();
}

QString UndoStack::undoText() const {
    return canUndo() ? commands_[index_ - 1]->label() : QString();
}

QString UndoStack::redoText() const {
    return canRedo() ? commands_[index_]->label() : QString();
}

} // namespace pureclone
