#pragma once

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
            "QFrame#canvasChoicePopup { background: #fbfdff; border: 1px solid #bdcfe4; border-radius: 15px; padding: 5px; }"
            "QListView#canvasChoices { background: transparent; color: #213d5b; border: none; outline: none; }"
            "QListView#canvasChoices::item { min-height: 31px; padding: 4px 9px; margin: 1px 2px; "
                "border: 1px solid transparent; border-radius: 9px; }"
            "QListView#canvasChoices::item:hover, QListView#canvasChoices::item:selected { "
                "color: #124d86; background: #dcecff; border-color: #c0d6ef; }"));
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
        painter.setPen(QPen(isEnabled() ? QColor(57, 90, 124) : QColor(124, 142, 161), 1.6, Qt::SolidLine, Qt::RoundCap));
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
        "QDialog { background: #f3f7fb; color: #243d58; }"
        "QFrame#dialogCard { background: rgba(255,255,255,234); border: 1px solid #d7e4f0; border-radius: 17px; }"
        "QLabel { color: #243d58; }"
        "QLabel#dialogTitle { font-size: 20px; font-weight: 600; color: #182f49; }"
        "QLabel#dialogSection { font-weight: 600; color: #1f3b58; }"
        "QLabel#dialogHint { color: #526b84; }"
        "QPushButton, QToolButton { color: #243d58; background: #ffffff; border: 1px solid #cbdced; "
            "border-radius: 10px; }"
        "QPushButton { padding: 7px 13px; }"
        "QToolButton { padding: 4px; }"
        "QFileDialog QToolButton { padding: 2px; border-radius: 7px; }"
        "QPushButton:hover, QToolButton:hover { background: #edf5ff; border-color: #a7c4e4; }"
        "QPushButton:pressed, QToolButton:pressed { background: #dbeaff; }"
        "QPushButton:default, QToolButton:checked { color: #154c83; background: #e1efff; border-color: #86acd5; }"
        "QPushButton:disabled, QToolButton:disabled { color: #748499; background: #eef3f8; border-color: #dae4ef; }"
        "QToolButton#backgroundChoice { border-radius: 14px; padding: 7px; }"
        "QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox { color: #243d58; background: white; "
            "border: 1px solid #cbdced; border-radius: 10px; padding: 6px 8px; "
            "selection-background-color: #dbeaff; selection-color: #183f67; }"
        "QSpinBox QLineEdit, QDoubleSpinBox QLineEdit { border: none; background: transparent; padding: 0; }"
        "QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus { border-color: #75a7d7; }"
        "QComboBox QAbstractItemView { background: white; color: #243d58; border-radius: 11px; selection-background-color: #deedff; }"
        "QTreeView, QListView { background: white; alternate-background-color: #f6f9fc; color: #243d58; "
            "border: 1px solid #d9e5f1; border-radius: 11px; selection-background-color: #deedff; selection-color: #183f67; }"
        "QHeaderView::section { background: #edf3f9; color: #3f5974; border: 0; padding: 6px 8px; }"
        "QSlider::groove:horizontal { background: #dce8f4; border-radius: 3px; height: 6px; }"
        "QSlider::sub-page:horizontal { background: #92bce8; border-radius: 3px; }"
        "QSlider::handle:horizontal { background: #ffffff; border: 1px solid #6c9ccc; border-radius: 8px; "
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
    dialog.setOption(QFileDialog::DontUseNativeDialog);
    dialog.setWindowTitle(title);
    dialog.setAcceptMode(mode);
    dialog.setFileMode(mode == QFileDialog::AcceptSave ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
    dialog.setDefaultSuffix(suffix);
    dialog.setNameFilter(filter);
    dialog.setViewMode(QFileDialog::Detail);
    dialog.setLabelText(QFileDialog::LookIn, QStringLiteral("位置"));
    dialog.setLabelText(QFileDialog::FileName, QStringLiteral("文件名"));
    dialog.setLabelText(QFileDialog::FileType, QStringLiteral("文件类型"));
    dialog.setLabelText(QFileDialog::Accept, mode == QFileDialog::AcceptSave ? QStringLiteral("保存") : QStringLiteral("打开"));
    dialog.setLabelText(QFileDialog::Reject, QStringLiteral("取消"));
    if (!suggested.isEmpty()) {
        const QFileInfo file(suggested);
        if (file.isAbsolute())
            dialog.setDirectory(file.absolutePath());
        dialog.selectFile(file.fileName());
    }
    styleCanvasDialog(dialog, QSize(760, 500));
    if (dialog.exec() != QDialog::Accepted)
        return {};
    return dialog.selectedFiles().value(0);
}

} // namespace canvasfabric
