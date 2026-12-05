#pragma once
#include "ui_language.h"


#include <QComboBox>
#include <QDialog>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QLabel>
#include <QListView>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QRegion>
#include <QStyleOptionComboBox>
#include <QVBoxLayout>

namespace canvasfabric {

class CanvasComboBox final : public QComboBox {
public:
    explicit CanvasComboBox(QWidget *parent = nullptr) : QComboBox(parent)
    {
        setStyleSheet(QStringLiteral(
            "QComboBox::drop-down { subcontrol-origin: border; subcontrol-position: right; width: 27px; border: none; }"
            "QComboBox::down-arrow { image: none; }"));
        auto *list = new QListView(this);
        list->setObjectName(QStringLiteral("canvasChoices"));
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
        popup_->setAttribute(Qt::WA_TranslucentBackground);
        popup_->setStyleSheet(QStringLiteral(
            "QFrame#canvasChoicePopup { background: #f9fefb; border: 1px solid #a8c9be; border-radius: 15px; padding: 5px; }"
            "QListView#canvasChoices { background: transparent; color: #25403b; border: none; outline: none; }"
            "QListView#canvasChoices::item { min-height: 31px; padding: 4px 9px; margin: 1px 2px; "
                "border: 1px solid transparent; border-radius: 9px; }"
            "QListView#canvasChoices::item:hover, QListView#canvasChoices::item:selected { "
                "color: #185d4c; background: #d4ede2; border-color: #a8cdbf; }"));
        popup_->installEventFilter(this);
    }

    void showPopup() override
    {
        if (popup_)
            popup_->setWindowOpacity(0.72);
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
        const QPointF chevron[] = {middle + QPointF(-3.5, -1.5), middle + QPointF(0, 2), middle + QPointF(3.5, -1.5)};
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(isEnabled() ? QColor(42, 95, 81) : QColor(109, 126, 121), 1.6, Qt::SolidLine, Qt::RoundCap));
        painter.drawPolyline(chevron, 3);
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == popup_ && (event->type() == QEvent::Show || event->type() == QEvent::Resize)) {
            if (event->type() == QEvent::Show && popup_->graphicsEffect())
                popup_->setGraphicsEffect(nullptr);
            QPainterPath outline;
            outline.addRoundedRect(QRectF(popup_->rect()), 15, 15);
            popup_->setMask(QRegion(outline.toFillPolygon().toPolygon()));
        }
        return QComboBox::eventFilter(watched, event);
    }

private:
    QPointer<QWidget> popup_;
};

inline void styleCanvasDialog(QDialog &dialog, QSize size = {})
{
    dialog.setStyleSheet(QStringLiteral(
        "QDialog { background: #f1f7f4; color: #25403b; }"
        "QFrame#dialogCard { background: rgba(255,255,255,234); border: 1px solid #d1e4dc; border-radius: 17px; }"
        "QLabel { color: #25403b; }"
        "QLabel#dialogTitle { font-size: 20px; font-weight: 600; color: #193c34; }"
        "QLabel#dialogSection { font-weight: 600; color: #244c42; }"
        "QLabel#dialogHint { color: #506b63; }"
        "QPushButton, QToolButton { color: #25403b; background: #ffffff; border: 1px solid #c4dbd2; "
            "border-radius: 10px; }"
        "QPushButton { padding: 7px 13px; }"
        "QToolButton { padding: 4px; }"
        "QPushButton:hover, QToolButton:hover { background: #e9f5ef; border-color: #a1c9bb; }"
        "QPushButton:pressed, QToolButton:pressed { background: #d4ebe0; }"
        "QPushButton:default, QToolButton:checked { color: #185d4c; background: #d9eee4; border-color: #90bfb0; }"
        "QPushButton:disabled, QToolButton:disabled { color: #70817a; background: #ecf3ef; border-color: #d6e4de; }"
        "QToolButton#backgroundChoice { border-radius: 14px; padding: 7px; }"
        "QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox { color: #25403b; background: white; "
            "border: 1px solid #c4dbd2; border-radius: 10px; padding: 6px 8px; "
            "selection-background-color: #d4ebe0; selection-color: #1a5144; }"
        "QSpinBox QLineEdit, QDoubleSpinBox QLineEdit { border: none; background: transparent; padding: 0; }"
        "QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus { border-color: #69ad99; }"
        "QComboBox QAbstractItemView { background: white; color: #25403b; border-radius: 11px; selection-background-color: #d9eee3; }"
        "QTreeView, QListView { background: white; alternate-background-color: #f4f9f6; color: #25403b; "
            "border: 1px solid #d1e4dc; border-radius: 11px; selection-background-color: #d9eee3; selection-color: #1a5144; }"
        "QHeaderView::section { background: #eaf3ee; color: #48615b; border: 0; padding: 6px 8px; }"
        "QSlider::groove:horizontal { background: #d4e6dd; border-radius: 3px; height: 6px; }"
        "QSlider::sub-page:horizontal { background: #89bdad; border-radius: 3px; }"
        "QSlider::handle:horizontal { background: #ffffff; border: 1px solid #6aab98; border-radius: 8px; "
            "width: 16px; margin: -5px 0; }"));
    if (size.isValid())
        dialog.resize(size);
}

inline QVBoxLayout *canvasDialogLayout(QDialog &dialog, const QString &title, const QString &hint = {})
{
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(22, 18, 22, 18);
    layout->setSpacing(12);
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
                                const QString &filter, QFileDialog::AcceptMode mode, const QString &suffix = {})
{
    QFileDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.setAcceptMode(mode);
    dialog.setFileMode(mode == QFileDialog::AcceptSave ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
    dialog.setDefaultSuffix(suffix);
    dialog.setNameFilter(filter);
    if (!suggested.isEmpty()) {
        const QFileInfo file(suggested);
        if (file.isAbsolute())
            dialog.setDirectory(file.absolutePath());
        dialog.selectFile(file.fileName());
    }
    if (dialog.exec() != QDialog::Accepted)
        return {};
    return dialog.selectedFiles().value(0);
}

} // namespace canvasfabric
