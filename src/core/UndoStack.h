#pragma once

#include <QObject>
#include <QString>

#include <functional>
#include <memory>
#include <vector>

namespace pureclone {

class UndoCommand {
public:
    virtual ~UndoCommand() = default;
    virtual void redo() = 0;
    virtual void undo() = 0;
    [[nodiscard]] virtual QString label() const = 0;
    [[nodiscard]] virtual int mergeId() const { return -1; }
    virtual bool mergeWith(const UndoCommand* /*other*/) { return false; }
};

class LambdaCommand final : public UndoCommand {
public:
    LambdaCommand(QString label, std::function<void()> redoFn, std::function<void()> undoFn)
        : label_(std::move(label)), redo_(std::move(redoFn)), undo_(std::move(undoFn)) {}

    void redo() override { if (redo_) redo_(); }
    void undo() override { if (undo_) undo_(); }
    [[nodiscard]] QString label() const override { return label_; }

private:
    QString label_;
    std::function<void()> redo_;
    std::function<void()> undo_;
};

class UndoStack : public QObject {
    Q_OBJECT
public:
    explicit UndoStack(QObject* parent = nullptr);

    void push(std::unique_ptr<UndoCommand> cmd, bool executeRedo = true);
    void undo();
    void redo();
    void clear();

    void markClean();
    [[nodiscard]] bool isClean() const { return index_ == cleanIndex_; }
    [[nodiscard]] bool canUndo() const { return index_ > 0; }
    [[nodiscard]] bool canRedo() const { return index_ < static_cast<int>(commands_.size()); }
    [[nodiscard]] QString undoText() const;
    [[nodiscard]] QString redoText() const;
    [[nodiscard]] int count() const { return static_cast<int>(commands_.size()); }

signals:
    void stackChanged();

private:
    std::vector<std::unique_ptr<UndoCommand>> commands_;
    int index_ = 0;
    int cleanIndex_ = 0;
    static constexpr int kMaxCommands = 200;
};

} // namespace pureclone
