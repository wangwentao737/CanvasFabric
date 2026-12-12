#pragma once

#include <QFrame>

#include <functional>
#include <optional>

class QLabel;
class QListWidget;
class QPushButton;

namespace canvasfabric {

class BoardCanvas;

class PagePanel final : public QFrame {
public:
    explicit PagePanel(BoardCanvas &board, QWidget *parent = nullptr);
    QSize sizeHint() const override;
    void synchronize();
    std::function<void()> closePanel;

private:
    void renameCurrentPage();

    BoardCanvas &board_;
    QListWidget *list_ = nullptr;
    QLabel *count_ = nullptr;
    QPushButton *remove_ = nullptr;
    std::optional<quint64> revision_;
};

} // namespace canvasfabric
