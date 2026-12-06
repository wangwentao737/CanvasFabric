#pragma once

#include <QFuture>
#include <QString>

#include <optional>
#include <utility>

namespace canvasfabric {

class BoardCanvas;

QString projectRecoveryDirectory();

class ProjectRecovery {
public:
    void setFolder(QString path) { folder_ = std::move(path); }
    const QString &folder() const { return folder_; }
    bool isSnapshot(const QString &path) const;
    bool restore(BoardCanvas &canvas, bool annotation);
    bool synchronize(BoardCanvas &canvas, bool wait = false);
    bool remove();

private:
    bool collectWrite(bool wait);

    QString folder_;
    QFuture<bool> write_;
    quint64 writingRevision_ = 0;
    std::optional<quint64> savedRevision_;
};

} // namespace canvasfabric
