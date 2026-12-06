#include "pdf_import_dialog.h"

#include "dialog_style.h"
#include "pdf_import.h"
#include "ui_theme.h"

#include <QAbstractListModel>
#include <QCache>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QProgressBar>
#include <QPromise>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QtConcurrentRun>

#include <utility>

namespace canvasfabric {
namespace {

enum class ImportScope { Selected, All, Range };

struct ImportOutcome {
    PdfSelection content;
    QString error;
};

class PdfPages final : public QAbstractListModel {
public:
    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : count_; }

    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid() || (role != Qt::DisplayRole && role != Qt::AccessibleTextRole))
            return {};
        return uiText("第 %1 页").arg(index.row() + 1);
    }

    void setCount(int count)
    {
        beginResetModel();
        count_ = count;
        endResetModel();
    }

private:
    int count_ = 0;
};

class PdfPagePreview final : public QWidget {
public:
    using QWidget::QWidget;

    void showPage(const QImage &page, const QString &message = {})
    {
        page_ = page;
        message_ = message;
        setProperty("pageReady", !page.isNull());
        setAccessibleDescription(message);
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        theme::drawPreviewSurface(painter, rect());
        const auto area = QRectF(rect()).adjusted(18, 18, -18, -21);
        if (page_.isNull()) {
            painter.setPen(theme::Muted);
            painter.drawText(area, Qt::AlignCenter | Qt::TextWordWrap, message_);
            return;
        }
        const auto size = QSizeF(page_.size()).scaled(area.size(), Qt::KeepAspectRatio);
        const QRectF paper(area.center() - QPointF(size.width(), size.height()) / 2, size);
        theme::drawPreviewPaper(painter, paper);
        painter.drawImage(paper, page_);
    }

private:
    QImage page_;
    QString message_;
};

class PdfImportDialog final : public QDialog {
public:
    PdfImportDialog(QWidget *parent, QString path, std::optional<BoardDocument> project)
        : QDialog(parent), path_(std::move(path)), fileName_(QFileInfo(path_).fileName()),
          project_(std::move(project)), model_(this)
    {
        setObjectName(QStringLiteral("pdfImportDialog"));
        setWindowTitle(uiText("插入 PDF"));
        QSize initial(850, 585);
        if (const auto *display = screen())
            initial = initial.boundedTo(display->availableGeometry().size() - QSize(70, 85));
        styleCanvasDialog(*this, initial);
        setStyleSheet(styleSheet() + QStringLiteral(
            "QLabel#pdfBadge { background: #e1f1e9; color: #087654; border-radius: 7px; font-weight: 600; }"
            "QLabel#pdfFileName { font-weight: 600; }"
            "QListView#pdfPages { background: transparent; border: 0; outline: 0; }"
            "QListView#pdfPages::item { color: #324640; border: 1px solid transparent; border-radius: 8px; min-height: 30px; padding: 3px 10px; margin: 1px; }"
            "QListView#pdfPages::item:hover { background: #eff5f2; }"
            "QListView#pdfPages::item:selected { color: #07573e; background: #dfefe7; border-color: #bddcce; }"
            "QLabel#pdfError { color: #963944; }"
            "QProgressBar#pdfImportProgress { min-height: 16px; border-radius: 8px; border: 1px solid #c9dfd4;"
                "background: #edf5f1; }"
            "QProgressBar#pdfImportProgress::chunk { border-radius: 7px; background: #087654; }"));
        setMinimumSize(490, 385);
        auto *root = canvasDialogLayout(*this, windowTitle());

        auto *file = new QHBoxLayout;
        file->setSpacing(9);
        auto *badge = new QLabel(QStringLiteral("PDF"));
        badge->setObjectName(QStringLiteral("pdfBadge"));
        badge->setAlignment(Qt::AlignCenter);
        badge->setFixedSize(38, 24);
        file->addWidget(badge);
        name_ = new QLabel;
        name_->setObjectName(QStringLiteral("pdfFileName"));
        name_->setTextFormat(Qt::PlainText);
        name_->setToolTip(fileName_);
        name_->setAccessibleName(fileName_);
        name_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        file->addWidget(name_, 1);
        pageCount_ = new QLabel;
        pageCount_->setObjectName(QStringLiteral("dialogHint"));
        file->addWidget(pageCount_);
        root->addLayout(file);

        auto *scopeRow = new QWidget;
        auto *scopeLayout = new QHBoxLayout(scopeRow);
        scopeLayout->setContentsMargins(0, 0, 0, 0);
        scopeLayout->setSpacing(8);
        auto *scopeLabel = new QLabel(uiText("导入范围"));
        scopeLabel->setObjectName(QStringLiteral("dialogSection"));
        scopeLayout->addWidget(scopeLabel);
        scope_ = new CanvasComboBox;
        scope_->setObjectName(QStringLiteral("pdfImportScope"));
        scope_->setAccessibleName(scopeLabel->text());
        scope_->addItem(uiText("所选页"), static_cast<int>(ImportScope::Selected));
        scope_->addItem(uiText("全部页"), static_cast<int>(ImportScope::All));
        scope_->addItem(uiText("指定范围"), static_cast<int>(ImportScope::Range));
        scopeLayout->addWidget(scope_);
        bounds_ = new QWidget;
        auto *range = new QHBoxLayout(bounds_);
        range->setContentsMargins(3, 0, 0, 0);
        range->setSpacing(6);
        const auto addBound = [range](const QString &name, const QString &objectName) {
            auto *label = new QLabel(name);
            auto *field = new QSpinBox;
            field->setObjectName(objectName);
            field->setButtonSymbols(QAbstractSpinBox::NoButtons);
            field->setAlignment(Qt::AlignCenter);
            field->setMinimumWidth(48);
            field->setRange(1, 1);
            field->setAccessibleName(name);
            label->setBuddy(field);
            range->addWidget(label);
            range->addWidget(field);
            return field;
        };
        first_ = addBound(uiText("起始页"), QStringLiteral("pdfFirstPage"));
        last_ = addBound(uiText("结束页"), QStringLiteral("pdfLastPage"));
        scopeLayout->addWidget(bounds_);
        scopeLayout->addStretch(1);
        root->addWidget(scopeRow);
        scopeRow->setVisible(project_.has_value());

        auto *body = new QHBoxLayout;
        body->setSpacing(12);
        listCard_ = new QFrame;
        listCard_->setObjectName(QStringLiteral("dialogCard"));
        listCard_->setFixedWidth(150);
        auto *listLayout = new QVBoxLayout(listCard_);
        listLayout->setContentsMargins(8, 10, 8, 8);
        pages_ = new QListView;
        pages_->setObjectName(QStringLiteral("pdfPages"));
        pages_->setAccessibleName(uiText("PDF 页码"));
        pages_->setUniformItemSizes(true);
        pages_->setMouseTracking(true);
        pages_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        pages_->setModel(&model_);
        listLayout->addWidget(pages_);
        body->addWidget(listCard_);
        preview_ = new PdfPagePreview;
        preview_->setObjectName(QStringLiteral("pdfPagePreview"));
        preview_->setAccessibleName(uiText("PDF 页面预览"));
        preview_->setMinimumHeight(190);
        body->addWidget(preview_, 1);
        root->addLayout(body, 1);

        auto *progressRow = new QHBoxLayout;
        progressRow->setSpacing(9);
        progress_ = new QProgressBar;
        progress_->setObjectName(QStringLiteral("pdfImportProgress"));
        progress_->setTextVisible(false);
        progressLabel_ = new QLabel;
        progressLabel_->setObjectName(QStringLiteral("dialogHint"));
        progressRow->addWidget(progress_, 1);
        progressRow->addWidget(progressLabel_);
        root->addLayout(progressRow);
        progress_->hide();
        progressLabel_->hide();

        auto *footer = new QHBoxLayout;
        footer->setSpacing(7);
        const auto arrow = [footer](const QString &symbol, const QString &label) {
            auto *button = new QPushButton(symbol);
            button->setAutoDefault(false);
            button->setFixedWidth(34);
            button->setToolTip(label);
            button->setAccessibleName(label);
            footer->addWidget(button);
            return button;
        };
        previous_ = arrow(QStringLiteral("‹"), uiText("上一页"));
        page_ = new QSpinBox;
        page_->setObjectName(QStringLiteral("pdfPageNumber"));
        page_->setAccessibleName(uiText("PDF 页码"));
        page_->setAlignment(Qt::AlignCenter);
        page_->setKeyboardTracking(false);
        page_->setButtonSymbols(QAbstractSpinBox::NoButtons);
        page_->setRange(1, 1);
        page_->setMinimumWidth(55);
        footer->addWidget(page_);
        next_ = arrow(QStringLiteral("›"), uiText("下一页"));
        error_ = new QLabel;
        error_->setObjectName(QStringLiteral("pdfError"));
        error_->setWordWrap(true);
        footer->addWidget(error_, 1);
        cancel_ = new QPushButton(uiText("取消"));
        cancel_->setAutoDefault(false);
        footer->addWidget(cancel_);
        insert_ = new QPushButton(uiText("插入此页"));
        insert_->setObjectName(QStringLiteral("pdfInsertPage"));
        insert_->setDefault(true);
        footer->addWidget(insert_);
        root->addLayout(footer);

        connect(pages_->selectionModel(), &QItemSelectionModel::currentChanged, this,
                [this](const QModelIndex &current) { if (current.isValid()) selectPage(current.row()); });
        connect(page_, &QSpinBox::valueChanged, this, [this](int value) { selectPage(value - 1); });
        const auto scopeChanged = [this] {
            error_->clear();
            updateActions();
        };
        connect(scope_, &QComboBox::currentIndexChanged, this, scopeChanged);
        connect(first_, &QSpinBox::valueChanged, this, [this, scopeChanged](int value) {
            const QSignalBlocker blockLast(last_);
            last_->setMinimum(value);
            scopeChanged();
        });
        connect(last_, &QSpinBox::valueChanged, this, scopeChanged);
        connect(previous_, &QPushButton::clicked, this, [this] { selectPage(current_ - 1); });
        connect(next_, &QPushButton::clicked, this, [this] { selectPage(current_ + 1); });
        connect(cancel_, &QPushButton::clicked, this, &QDialog::reject);
        connect(insert_, &QPushButton::clicked, this, [this] { importPage(); });
        connect(&previewTask_, &QFutureWatcher<PdfImportResult>::finished, this, [this] { previewFinished(); });
        connect(&importTask_, &QFutureWatcher<ImportOutcome>::progressValueChanged, this, [this](int rendered) {
            if (progress_->isHidden())
                return;
            progress_->setValue(rendered);
            progressLabel_->setText(rendered >= batchCount_ ? uiText("正在检查工程容量…")
                : uiText("正在导入 %1 / %2 页").arg(rendered).arg(batchCount_));
        });
        connect(&importTask_, &QFutureWatcher<ImportOutcome>::finished, this, [this] {
            if (importTask_.isCanceled())
                return;
            auto outcome = importTask_.result();
            result_ = std::move(outcome.content);
            if (!result_.image.isNull() || !result_.pages.isEmpty()) {
                accept();
                return;
            }
            importing_ = false;
            error_->setText(outcome.error.isEmpty() ? uiText("无法渲染所选 PDF 页面。") : outcome.error);
            progress_->hide();
            progressLabel_->hide();
            updateActions();
        });
        updateActions();
        refreshPreview();
    }

    PdfSelection takeResult() { return std::move(result_); }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QDialog::resizeEvent(event);
        if (name_)
            name_->setText(name_->fontMetrics().elidedText(fileName_, Qt::ElideMiddle, name_->width()));
        if (listCard_)
            listCard_->setVisible(width() >= 630);
    }

    void done(int result) override
    {
        if (result != QDialog::Accepted) {
            previewTask_.cancel();
            importTask_.cancel();
        }
        QDialog::done(result);
    }

private:
    ImportScope scope() const { return static_cast<ImportScope>(scope_->currentData().toInt()); }

    int selectedCount() const
    {
        if (scope() == ImportScope::All)
            return model_.rowCount();
        if (scope() == ImportScope::Range)
            return last_->value() - first_->value() + 1;
        return 1;
    }

    void updateActions()
    {
        const bool ready = model_.rowCount() > 0 && !importing_;
        page_->setEnabled(ready);
        pages_->setEnabled(ready);
        previous_->setEnabled(ready && current_ > 0);
        next_->setEnabled(ready && current_ + 1 < model_.rowCount());
        scope_->setEnabled(ready);
        bounds_->setVisible(scope() == ImportScope::Range);
        bounds_->setEnabled(ready);
        insert_->setEnabled(ready);
        cancel_->setText(importing_ ? uiText("取消导入") : uiText("取消"));
        insert_->setText(importing_ ? uiText("正在插入…") : scope() == ImportScope::Selected ? uiText("插入此页")
            : uiText("导入 %1 页").arg(selectedCount()));
    }

    void selectPage(int index)
    {
        if (index < 0 || index >= model_.rowCount() || index == current_ || importing_)
            return;
        current_ = index;
        const QSignalBlocker blockPage(page_);
        const QSignalBlocker blockList(pages_->selectionModel());
        page_->setValue(index + 1);
        pages_->setCurrentIndex(model_.index(index));
        pages_->scrollTo(model_.index(index));
        error_->clear();
        updateActions();
        refreshPreview();
    }

    void refreshPreview()
    {
        if (const auto *cached = cache_.object(current_)) {
            preview_->showPage(*cached);
            return;
        }
        preview_->showPage({}, model_.rowCount() > 0 ? uiText("正在生成页面预览…") : uiText("正在读取 PDF…"));
        if (pendingPreview_ >= 0)
            return;
        pendingPreview_ = current_;
        previewTask_.setFuture(QtConcurrent::run([path = path_, page = pendingPreview_] {
            return readPdfPage(path, page, PdfRenderQuality::Preview);
        }));
    }

    void previewFinished()
    {
        const int page = std::exchange(pendingPreview_, -1);
        if (previewTask_.isCanceled())
            return;
        const auto result = previewTask_.result();
        if (model_.rowCount() == 0) {
            if (result.pageCount == 0) {
                preview_->showPage({}, uiText("无法读取 PDF。请检查文件是否有效，或先解锁受密码保护的文件。"));
                return;
            }
            const QSignalBlocker blockPage(page_);
            model_.setCount(result.pageCount);
            page_->setRange(1, result.pageCount);
            page_->setMinimumWidth(qMax(55, page_->fontMetrics().horizontalAdvance(QString::number(result.pageCount)) + 22));
            {
                const QSignalBlocker blockFirst(first_);
                const QSignalBlocker blockLast(last_);
                first_->setRange(1, result.pageCount);
                last_->setRange(1, result.pageCount);
                last_->setValue(result.pageCount);
            }
            pages_->setCurrentIndex(model_.index(0));
            pageCount_->setText(uiText("共 %1 页").arg(result.pageCount));
            updateActions();
        }
        if (!result.image.isNull())
            cache_.insert(page, new QImage(result.image));
        if (page == current_)
            preview_->showPage(result.image, result.image.isNull() ? uiText("无法显示预览") : QString{});
        else
            refreshPreview();
    }

    void importPage()
    {
        if (importing_ || model_.rowCount() == 0)
            return;
        importing_ = true;
        error_->clear();
        updateActions();
        if (scope() == ImportScope::Selected) {
            importTask_.setFuture(QtConcurrent::run([path = path_, page = current_] {
                return ImportOutcome{{readPdfPage(path, page).image, {}}, {}};
            }));
            return;
        }
        const int first = scope() == ImportScope::All ? 0 : first_->value() - 1;
        const int last = scope() == ImportScope::All ? model_.rowCount() - 1 : last_->value() - 1;
        batchCount_ = last - first + 1;
        progress_->setRange(0, batchCount_);
        progress_->setValue(0);
        progressLabel_->setText(uiText("正在导入 %1 / %2 页").arg(0).arg(batchCount_));
        progress_->show();
        progressLabel_->show();
        importTask_.setFuture(QtConcurrent::run([path = path_, first, last, project = *project_](QPromise<ImportOutcome> &promise) {
            promise.setProgressRange(0, last - first + 1);
            auto batch = readPdfPages(path, first, last, project, [&promise](int rendered) {
                promise.setProgressValue(rendered);
                return !promise.isCanceled();
            });
            if (!promise.isCanceled())
                promise.addResult(ImportOutcome{{{}, std::move(batch.pages)}, std::move(batch.error)});
        }));
    }

    QString path_;
    QString fileName_;
    std::optional<BoardDocument> project_;
    PdfPages model_;
    QLabel *name_ = nullptr;
    QLabel *pageCount_ = nullptr;
    QLabel *error_ = nullptr;
    QFrame *listCard_ = nullptr;
    QWidget *bounds_ = nullptr;
    QListView *pages_ = nullptr;
    PdfPagePreview *preview_ = nullptr;
    QSpinBox *page_ = nullptr;
    QSpinBox *first_ = nullptr;
    QSpinBox *last_ = nullptr;
    CanvasComboBox *scope_ = nullptr;
    QProgressBar *progress_ = nullptr;
    QLabel *progressLabel_ = nullptr;
    QPushButton *previous_ = nullptr;
    QPushButton *next_ = nullptr;
    QPushButton *insert_ = nullptr;
    QPushButton *cancel_ = nullptr;
    QFutureWatcher<PdfImportResult> previewTask_;
    QFutureWatcher<ImportOutcome> importTask_;
    QCache<int, QImage> cache_{6};
    PdfSelection result_;
    int current_ = 0;
    int pendingPreview_ = -1;
    int batchCount_ = 0;
    bool importing_ = false;
};

} // namespace

PdfSelection choosePdfPages(QWidget *parent, const QString &path, std::optional<BoardDocument> project)
{
    PdfImportDialog dialog(parent, path, std::move(project));
    return dialog.exec() == QDialog::Accepted ? dialog.takeResult() : PdfSelection{};
}

} // namespace canvasfabric
