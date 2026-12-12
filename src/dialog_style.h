#pragma once
#include "ui_language.h"
#include "ui_theme.h"


#include <QComboBox>
#include <QDialog>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QLabel>
#include <QListView>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QRegion>
#include <QStyleFactory>
#include <QStyleOptionComboBox>
#include <QVBoxLayout>

namespace canvasfabric {

class CanvasComboBox final : public QComboBox {
    class Choices final : public QListView {
    public:
        explicit Choices(QWidget *parent) : QListView(parent)
        {
            viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
        }

    protected:
        void paintEvent(QPaintEvent *event) override
        {
            {
                QPainter painter(viewport());
                painter.fillRect(event->rect(), QColor(251, 253, 252));
            }
            QListView::paintEvent(event);
        }
    };

public:
    explicit CanvasComboBox(QWidget *parent = nullptr) : QComboBox(parent)
    {
        setStyleSheet(QStringLiteral(
            "QComboBox::drop-down { subcontrol-origin: border; subcontrol-position: right; width: 27px; border: none; }"
            "QComboBox::down-arrow { image: none; }"));
        auto *list = new Choices(this);
        list->setObjectName(QStringLiteral("canvasChoices"));
        list->setFont(theme::controlFont(font()));
        list->setIconSize(QSize(18, 18));
        list->setMouseTracking(true);
        setView(list);
        setIconSize(QSize(16, 16));

        popup_ = list->window();
        if (popup_ == window()) {
            popup_.clear();
            return;
        }
        popup_->setObjectName(QStringLiteral("canvasChoicePopup"));
        // The Windows 11 style enables window translucency when it polishes combo popups.
        if (auto *style = QStyleFactory::create(QStringLiteral("Fusion"))) {
            style->setParent(popup_);
            popup_->setStyle(style);
        }
        popup_->setAttribute(Qt::WA_StyledBackground);
        popup_->setStyleSheet(QStringLiteral(
            "QFrame#canvasChoicePopup { background: #fafdfb; border: 1px solid #b8cec2; border-radius: 12px; padding: 5px; }"
            "QListView#canvasChoices { background: #fafdfb; color: #253b32; border: none; outline: none; }"
            "QListView#canvasChoices::item { min-height: 32px; padding: 4px 11px; margin: 1px 2px; "
                "border: 1px solid transparent; border-radius: 9px; }"
            "QListView#canvasChoices::item:hover, QListView#canvasChoices::item:selected { "
                "color: #07573e; background: #dbf0e6; border-color: #afd8c3; }"));
        popup_->installEventFilter(this);
    }

    void showPopup() override
    {
        if (popup_) {
            popup_->ensurePolished();
            popup_->setAttribute(Qt::WA_TranslucentBackground, false);
            popup_->setAttribute(Qt::WA_NoSystemBackground, false);
            popup_->setGraphicsEffect(nullptr);
            popup_->setWindowOpacity(1);
        }
        QComboBox::showPopup();
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QComboBox::paintEvent(event);
        QStyleOptionComboBox option;
        initStyleOption(&option);
        const auto arrow = style()->subControlRect(QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxArrow, this);
        const QPointF middle = arrow.center();
        QPainter painter(this);
        theme::drawDropChevron(painter, middle, isEnabled() ? theme::Ink : theme::Muted);
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == popup_ && (event->type() == QEvent::Show || event->type() == QEvent::Resize)) {
            QPainterPath outline;
            outline.addRoundedRect(QRectF(popup_->rect()), 12, 12);
            popup_->setMask(QRegion(outline.toFillPolygon().toPolygon()));
        }
        return QComboBox::eventFilter(watched, event);
    }

private:
    QPointer<QWidget> popup_;
};

inline void styleCanvasDialog(QDialog &dialog, QSize size = {})
{
    dialog.setFont(theme::controlFont(dialog.font()));
    dialog.setStyleSheet(QStringLiteral(
        "QDialog { background: #f5f8f6; color: #253b32; }"
        "QFrame#dialogCard { background: #ffffff; border: 1px solid #d8e7de; border-radius: 16px; }"
        "QLabel { color: #253b32; }"
        "QLabel#dialogTitle { font-size: 17pt; font-weight: 600; color: #253b32; }"
        "QLabel#dialogSection { font-weight: 600; color: #254137; }"
        "QLabel#dialogHint { color: #4b6256; }"
        "QLabel#pdfExportEstimatedSize { color: #07573e; font-weight: 600; }"
        "QCheckBox { color: #203b30; spacing: 7px; }"
        "QProgressBar { background: #deebe3; border: none; border-radius: 6px; min-height: 12px; }"
        "QProgressBar::chunk { background: #16835d; border-radius: 6px; }"
        "QPushButton, QToolButton { color: #24362f; background: #ffffff; border: 1px solid #cbdcd2; border-radius: 9px; }"
        "QPushButton { min-height: 19px; padding: 6px 13px; }"
        "QToolButton { padding: 4px; }"
        "QPushButton:hover, QToolButton:hover { background: #eef5f1; border-color: #afd8c3; }"
        "QPushButton:focus, QToolButton:focus { border-color: #358666; }"
        "QPushButton:pressed, QToolButton:pressed { background: #deeee6; }"
        "QPushButton:default { color: #07563e; background: #d8f2e5; border-color: #9ed2b9; font-weight: 600; }"
        "QPushButton:default:hover { background: #c7ecd8; }"
        "QPushButton:default:focus { border-color: #338360; }"
        "QPushButton:default:pressed { background: #b3e7cf; }"
        "QToolButton:checked { color: #07573e; background: #dbf0e6; border-color: #afd8c3; }"
        "QPushButton:disabled, QToolButton:disabled { color: #61736a; background: #eaf0ed; border-color: #d7e1dc; }"
        "QToolButton#backgroundChoice { border-radius: 12px; padding: 7px; }"
        "QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox { color: #25403b; background: white; "
            "border: 1px solid #cbdcd2; border-radius: 9px; padding: 6px 8px; "
            "selection-background-color: #dbf0e6; selection-color: #07573e; }"
        "QComboBox QLineEdit, QSpinBox QLineEdit, QDoubleSpinBox QLineEdit { border: none; background: transparent; padding: 0; }"
        "QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus { border-color: #358666; }"
        "QComboBox QAbstractItemView { background: white; color: #25403b; border-radius: 11px; selection-background-color: #d9eee3; }"
        "QTreeView, QListView { background: white; alternate-background-color: #f4f9f6; color: #25403b; "
            "border: 1px solid #d1e4dc; border-radius: 11px; selection-background-color: #d9eee3; selection-color: #1a5144; }"
        "QHeaderView::section { background: #eaf3ee; color: #48615b; border: 0; padding: 6px 8px; }"
        "QSlider::groove:horizontal { background: #dce7e1; border-radius: 3px; height: 6px; }"
        "QSlider::sub-page:horizontal { background: #5fa68d; border-radius: 3px; }"
        "QSlider::handle:horizontal { background: #ffffff; border: 1px solid #4e957d; border-radius: 8px; "
            "width: 16px; margin: -5px 0; }"));
    if (size.isValid())
        dialog.resize(size);
}

inline QVBoxLayout *canvasDialogLayout(QDialog &dialog, const QString &title, const QString &hint = {})
{
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(24, 20, 24, 20);
    layout->setSpacing(13);
    auto *heading = new QLabel(title, &dialog);
    heading->setObjectName(QStringLiteral("dialogTitle"));
    layout->addWidget(heading);
    if (!hint.isEmpty()) {
        auto *description = new QLabel(hint, &dialog);
        description->setObjectName(QStringLiteral("dialogHint"));
        description->setWordWrap(true);
        layout->addWidget(description);
    }
    return layout;
}

inline QString chooseCanvasFile(QWidget *parent, const QString &title, const QString &suggested,
                                const QString &filter, QFileDialog::AcceptMode mode, const QString &suffix = {},
                                QString *selectedFilter = nullptr)
{
    QFileDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.setAcceptMode(mode);
    dialog.setFileMode(mode == QFileDialog::AcceptSave ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
    dialog.setDefaultSuffix(suffix);
    dialog.setNameFilter(filter);
    if (selectedFilter)
        dialog.selectNameFilter(*selectedFilter);
    if (!suggested.isEmpty()) {
        const QFileInfo file(suggested);
        if (file.isAbsolute())
            dialog.setDirectory(file.absolutePath());
        dialog.selectFile(file.fileName());
    }
    if (dialog.exec() != QDialog::Accepted)
        return {};
    if (selectedFilter)
        *selectedFilter = dialog.selectedNameFilter();
    return dialog.selectedFiles().value(0);
}

} // namespace canvasfabric
