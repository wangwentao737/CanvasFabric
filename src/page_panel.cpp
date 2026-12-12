#include "page_panel.h"

#include "board_canvas.h"
#include "dialog_style.h"
#include "ui_theme.h"

#include <QCache>
#include <QDialogButtonBox>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStyledItemDelegate>

namespace canvasfabric {
namespace {

class PageRows final : public QListWidget {
public:
    using QListWidget::QListWidget;
    std::function<void(int, int)> movePage;

protected:
    void startDrag(Qt::DropActions) override
    {
        const QPointer<PageRows> guard(this);
        auto *row = currentItem();
        if (!row || count() < 2)
            return;
        auto *drag = new QDrag(this);
        auto *mime = new QMimeData;
        mime->setData(QStringLiteral("application/x-canvasfabric-page-row"), QByteArray::number(currentRow()));
        drag->setMimeData(mime);
        drag->setPixmap(viewport()->grab(visualItemRect(row)));
        drag->exec(Qt::MoveAction);
        if (guard)
            clearIndicator();
    }

    void dragEnterEvent(QDragEnterEvent *event) override
    {
        if (event->source() == this)
            event->acceptProposedAction();
    }

    void dragMoveEvent(QDragMoveEvent *event) override
    {
        if (event->source() != this)
            return;
        const auto point = event->position().toPoint();
        auto *scroll = verticalScrollBar();
        if (point.y() < 20)
            scroll->setValue(scroll->value() - 14);
        else if (point.y() > viewport()->height() - 20)
            scroll->setValue(scroll->value() + 14);
        const int target = insertionAt(point);
        const auto boundary = target < count() ? visualItemRect(item(target)) : visualItemRect(item(count() - 1));
        indicator_ = target < count() ? boundary.top() : boundary.bottom();
        viewport()->update();
        event->acceptProposedAction();
    }

    void dragLeaveEvent(QDragLeaveEvent *event) override
    {
        clearIndicator();
        event->accept();
    }

    void dropEvent(QDropEvent *event) override
    {
        clearIndicator();
        if (event->source() != this || count() < 2)
            return;
        bool valid = false;
        const int from = event->mimeData()->data(QStringLiteral("application/x-canvasfabric-page-row")).toInt(&valid);
        int destination = insertionAt(event->position().toPoint());
        if (from < destination)
            --destination;
        if (valid && movePage)
            movePage(from, destination);
        event->acceptProposedAction();
    }

    void paintEvent(QPaintEvent *event) override
    {
        QListWidget::paintEvent(event);
        if (indicator_ < 0)
            return;
        QPainter painter(viewport());
        painter.setPen(QPen(theme::Jade, 2, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(9, indicator_, viewport()->width() - 9, indicator_);
    }

private:
    int insertionAt(QPoint point) const
    {
        const auto index = indexAt(point);
        if (!index.isValid())
            return point.y() < 0 ? 0 : count();
        return index.row() + (point.y() >= visualRect(index).center().y() ? 1 : 0);
    }

    void clearIndicator()
    {
        indicator_ = -1;
        viewport()->update();
    }

    int indicator_ = -1;
};

class PageCard final : public QStyledItemDelegate {
public:
    PageCard(BoardCanvas &board, QObject *parent) : QStyledItemDelegate(parent), board_(board) {}

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return {224, 70}; }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const auto &pages = board_.document().pages;
        if (index.row() < 0 || index.row() >= pages.size())
            return;
        const auto &page = pages.at(index.row());
        painter->save();
        painter->setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const auto row = option.rect.adjusted(2, 2, -2, -2);
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        const bool hovered = option.state.testFlag(QStyle::State_MouseOver);
        const bool focused = option.state.testFlag(QStyle::State_HasFocus);
        painter->setPen(focused ? theme::Jade : selected ? QColor(143, 190, 164) : Qt::transparent);
        painter->setBrush(selected ? theme::SelectedSurface : hovered ? QColor(239, 247, 242) : Qt::transparent);
        painter->drawRoundedRect(row, 10, 10);
        const QRectF thumb(row.left() + 7, row.top() + 7, 91, row.height() - 14);
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(236, 242, 239));
        painter->drawRoundedRect(thumb, 6, 6);
        const auto picture = thumbnail(page);
        const auto size = QSizeF(picture.size()).scaled(thumb.adjusted(4, 4, -4, -4).size(), Qt::KeepAspectRatio);
        const QRectF paper(thumb.center() - QPointF(size.width(), size.height()) / 2, size);
        painter->fillRect(paper.translated(1, 1), QColor(38, 71, 58, 38));
        painter->drawImage(paper, picture);
        const int x = qRound(thumb.right()) + 10;
        const int width = std::max(0, row.right() - x - (selected ? 28 : 6));
        if (selected)
            theme::drawCheck(*painter, QPointF(row.right() - 15, row.center().y()), theme::Jade);
        auto font = option.font;
        font.setWeight(QFont::DemiBold);
        painter->setFont(font);
        painter->setPen(theme::Ink);
        const auto number = uiText("第 %1 页").arg(index.row() + 1);
        const auto name = QFontMetrics(font).elidedText(page.name, Qt::ElideRight, width);
        if (name.isEmpty()) {
            painter->drawText(QRect(x, row.top(), width, row.height()), Qt::AlignVCenter, number);
        } else {
            painter->drawText(QRect(x, row.center().y() - 18, width, 20), Qt::AlignVCenter, name);
            font.setWeight(QFont::Normal);
            painter->setFont(font);
            painter->setPen(theme::Muted);
            painter->drawText(QRect(x, row.center().y() + 3, width, 18), Qt::AlignVCenter, number);
        }
        painter->restore();
    }

private:
    struct CachedPage {
        BoardPage source;
        QImage image;
    };

    QImage thumbnail(const BoardPage &page) const
    {
        if (const auto *cached = images_.object(page.id); cached && cached->source.size == page.size
            && cached->source.background == page.background && cached->source.objects.constData() == page.objects.constData())
            return cached->image;
        const auto bounds = pageBounds(page);
        const auto size = bounds.size().scaled(164, 96, Qt::KeepAspectRatio).toSize().expandedTo(QSize(1, 1));
        QImage image(size, QImage::Format_ARGB32_Premultiplied);
        image.fill(page.background);
        QPainter painter(&image);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        painter.scale(size.width() / bounds.width(), size.height() / bounds.height());
        painter.translate(-bounds.topLeft());
        paintObjects(painter, page.objects);
        painter.end();
        images_.insert(page.id, new CachedPage{page, image});
        return image;
    }

    BoardCanvas &board_;
    mutable QCache<QUuid, CachedPage> images_{36};
};

} // namespace

PagePanel::PagePanel(BoardCanvas &board, QWidget *parent) : QFrame(parent), board_(board)
{
    setObjectName(QStringLiteral("boardPagePanel"));
    setFont(theme::controlFont(font()));
    setAttribute(Qt::WA_StyledBackground);
    setAttribute(Qt::WA_NativeWindow);
    setStyleSheet(QStringLiteral(
        "QFrame#boardPagePanel { background: #fafdfb; border: 1px solid #b8cec2; border-radius: 16px; }"
        "QLabel { color: #53635d; }"
        "QLabel#pagePanelHeading { color: #1d332a; font-weight: 600; font-size: 13pt; }"
        "QListWidget { background: transparent; border: none; outline: none; }"
        "QPushButton { color: #253b32; background: #edf5f0; border: 1px solid #d8e7de; border-radius: 8px;"
            "min-height: 24px; padding: 2px 7px; }"
        "QPushButton:hover { background: #dbf0e6; border-color: #afd8c3; }"
        "QPushButton:focus { border-color: #358666; }"
        "QPushButton#pageAdd { color: #07563e; background: #def3e8; border-color: #a4d6bd; }"
        "QPushButton#pageAdd:hover { background: #c9eada; }"
        "QPushButton#pageAdd:focus { border-color: #338360; }"
        "QPushButton#pageDelete:enabled { background: #fff1f2; color: #973749; border-color: #efd4d8; }"
        "QPushButton#pageDelete:enabled:hover { background: #f9e2e6; }"
        "QPushButton#pageDelete:focus { border-color: #ac5666; }"
        "QPushButton:disabled { color: #76877f; background: #f2f6f4; }"
        "QPushButton#pagePanelClose { color: #53635d; background: transparent; border-color: transparent; font-size: 17px; }"
        "QPushButton#pagePanelClose:hover { background: #e5f2eb; }"
        "QPushButton#pagePanelClose:focus { border-color: #358666; }"));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(11, 9, 11, 10);
    root->setSpacing(6);
    auto *header = new QHBoxLayout;
    auto *heading = new QLabel(uiText("板页"));
    heading->setObjectName(QStringLiteral("pagePanelHeading"));
    header->addWidget(heading);
    count_ = new QLabel;
    header->addWidget(count_);
    header->addStretch();
    auto *close = new QPushButton(QStringLiteral("×"));
    close->setObjectName(QStringLiteral("pagePanelClose"));
    close->setAccessibleName(uiText("关闭"));
    header->addWidget(close);
    root->addLayout(header);

    auto *rows = new PageRows;
    rows->setObjectName(QStringLiteral("boardPageList"));
    rows->setAccessibleName(heading->text());
    rows->setToolTip(uiText("拖动板页排序，或按 Alt + ↑ / ↓ 移动当前页"));
    rows->setMouseTracking(true);
    rows->setUniformItemSizes(true);
    rows->setDragEnabled(true);
    rows->setAcceptDrops(true);
    rows->setDragDropMode(QAbstractItemView::DragDrop);
    rows->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    rows->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    rows->setItemDelegate(new PageCard(board_, rows));
    rows->movePage = [this](int from, int to) { board_.movePage(from, to); };
    list_ = rows;
    root->addWidget(list_, 1);

    auto *actions = new QHBoxLayout;
    actions->setSpacing(5);
    auto *add = new QPushButton(uiText("新增板页"));
    auto *duplicate = new QPushButton(uiText("复制"));
    duplicate->setObjectName(QStringLiteral("duplicateBoardPage"));
    duplicate->setToolTip(uiText("复制当前板页"));
    auto *rename = new QPushButton(uiText("重命名"));
    rename->setObjectName(QStringLiteral("renameBoardPage"));
    remove_ = new QPushButton(uiText("删除"));
    remove_->setToolTip(uiText("删除当前板页"));
    add->setObjectName(QStringLiteral("pageAdd"));
    remove_->setObjectName(QStringLiteral("pageDelete"));
    for (auto *button : {add, duplicate, rename, remove_})
        actions->addWidget(button);
    root->addLayout(actions);

    const auto dismiss = [this] { if (closePanel) closePanel(); };
    connect(close, &QPushButton::clicked, this, dismiss);
    auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, dismiss);
    for (const auto [key, direction] : {std::pair{Qt::Key_Up, -1}, std::pair{Qt::Key_Down, 1}}) {
        auto *move = new QShortcut(QKeySequence(Qt::ALT | key), list_);
        move->setContext(Qt::WidgetWithChildrenShortcut);
        connect(move, &QShortcut::activated, this, [this, direction] {
            const int row = list_->currentRow();
            board_.movePage(row, row + direction);
        });
    }
    connect(list_, &QListWidget::currentRowChanged, this, [this](int row) { board_.setPageIndex(row); });
    connect(add, &QPushButton::clicked, this, [this] { board_.appendPage(); });
    connect(duplicate, &QPushButton::clicked, this, [this] {
        QString error;
        if (!board_.duplicatePage(error) && !error.isEmpty())
            QMessageBox::warning(this, uiText("无法复制板页"), error);
    });
    connect(rename, &QPushButton::clicked, this, [this] { renameCurrentPage(); });
    connect(remove_, &QPushButton::clicked, this, [this] { board_.deletePage(); });
}

QSize PagePanel::sizeHint() const
{
    const int visibleRows = qBound(1, list_->count(), 5);
    const int rowHeight = list_->sizeHintForRow(0);
    const int controls = layout()->sizeHint().height() - list_->sizeHint().height();
    return QSize(minimumSizeHint().width(), controls + visibleRows * qMax(70, rowHeight) + 4);
}

void PagePanel::synchronize()
{
    const QSignalBlocker blockList(list_);
    const auto &pages = board_.document().pages;
    if (revision_ != board_.revision()) {
        revision_ = board_.revision();
        const int count = static_cast<int>(pages.size());
        while (list_->count() > count)
            delete list_->takeItem(list_->count() - 1);
        while (list_->count() < count)
            list_->addItem(QString{});
        for (int i = 0; i < count; ++i) {
            const auto &page = pages.at(i);
            const auto number = uiText("第 %1 页").arg(i + 1);
            const auto label = page.name.isEmpty() ? number : number + QStringLiteral(" · ") + page.name;
            auto *row = list_->item(i);
            if (row->text() != label) {
                row->setText(label);
                row->setToolTip(label);
            }
        }
        count_->setText(uiText("共 %1 页").arg(count));
        remove_->setEnabled(count > 1);
        list_->viewport()->update();
    }
    if (list_->currentRow() != board_.pageIndex())
        list_->setCurrentRow(board_.pageIndex());
}

void PagePanel::renameCurrentPage()
{
    const auto id = board_.page().id;
    QDialog dialog(this);
    dialog.setWindowTitle(uiText("重命名板页"));
    styleCanvasDialog(dialog, QSize(380, 147));
    auto *layout = canvasDialogLayout(dialog, dialog.windowTitle());
    auto *name = new QLineEdit(board_.page().name);
    name->setObjectName(QStringLiteral("boardPageName"));
    name->setAccessibleName(uiText("板页名称"));
    name->setPlaceholderText(uiText("第 %1 页").arg(board_.pageIndex() + 1));
    name->setMaxLength(MaximumBoardPageName);
    layout->addWidget(name);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Save)->setText(uiText("保存"));
    buttons->button(QDialogButtonBox::Cancel)->setText(uiText("取消"));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    name->setFocus();
    name->selectAll();
    if (dialog.exec() == QDialog::Accepted)
        board_.renamePage(id, name->text());
}

} // namespace canvasfabric
