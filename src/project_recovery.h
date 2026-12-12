#pragma once

#include "board_document.h"

#include <QFuture>
#include <QDateTime>
#include <QString>

#include <optional>
#include <utility>

namespace canvasfabric {

class BoardCanvas;

QString projectRecoveryDirectory();

class ProjectRecovery {
public:
    ProjectFormat format = ProjectFormat::Compatible;
    void setFolder(QString path) { folder_ = std::move(path); }
    const QString &folder() const { return folder_; }
    bool isSnapshot(const QString &path) const;
    bool restore(BoardCanvas &canvas, bool annotation);
    bool synchronize(BoardCanvas &canvas, bool wait = false, bool retry = false);
    bool poll();
    bool writing() const { return write_.isValid(); }
    const QString &lastError() const { return error_; }
    const QDateTime &lastSuccess() const { return lastSuccess_; }
    std::optional<quint64> savedRevision() const { return savedRevision_; }
    bool remove();

private:
    bool collectWrite(bool wait);

    QString folder_;
    QFuture<QString> write_;
    QString error_;
    QDateTime lastSuccess_;
    QDateTime nextRetry_;
    quint64 writingRevision_ = 0;
    std::optional<quint64> savedRevision_;
};

} // namespace canvasfabric
