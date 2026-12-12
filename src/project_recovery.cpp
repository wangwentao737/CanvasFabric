#include "project_recovery.h"
#include "board_canvas.h"
#include "ui_language.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QtConcurrentRun>

#include <windows.h>
#include <tlhelp32.h>

namespace canvasfabric {
namespace {

const QString ActiveFile = QStringLiteral("active.txt");
const QString SnapshotPrefix = QStringLiteral("backup-");
const QString SnapshotSuffix = QStringLiteral(".canvasfabric");
constexpr int MaximumRecoveryCopies = 10;

bool isSnapshotName(const QString &name)
{
    static const QRegularExpression pattern(QStringLiteral(
        "^backup-[0-9]{8}-[0-9]{6}-[0-9]{3}-[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\\.canvasfabric$"),
        QRegularExpression::CaseInsensitiveOption);
    return pattern.match(name).hasMatch();
}

QString launcherDirectory()
{
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return {};
    const auto closeSnapshot = qScopeGuard([snapshot] { CloseHandle(snapshot); });
    PROCESSENTRY32W process{};
    process.dwSize = sizeof(process);
    if (!Process32FirstW(snapshot, &process))
        return {};
    const auto current = GetCurrentProcessId();
    while (process.th32ProcessID != current) {
        if (!Process32NextW(snapshot, &process))
            return {};
    }
    const auto parent = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process.th32ParentProcessID);
    if (!parent)
        return {};
    const auto closeParent = qScopeGuard([parent] { CloseHandle(parent); });
    std::wstring name(32768, L'\0');
    DWORD length = static_cast<DWORD>(name.size());
    if (!QueryFullProcessImageNameW(parent, 0, name.data(), &length))
        return {};
    const QFileInfo launcher(QString::fromWCharArray(name.data(), length));
    return launcher.baseName().startsWith(u"CanvasFabric", Qt::CaseInsensitive) ? launcher.absolutePath() : QString{};
}

// Return an empty error only after both the file and its active index are durable.
QString writeSnapshot(const QDir &folder, const BoardDocument &document, ProjectFormat format)
{
    if (!QDir().mkpath(folder.absolutePath()))
        return uiText("无法创建恢复目录。");
    const auto stamp = QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
    const auto name = SnapshotPrefix + stamp + u'-' + QUuid::createUuid().toString(QUuid::WithoutBraces) + SnapshotSuffix;
    QString error;
    if (!saveBoard(folder.filePath(name), document, error, format))
        return error.isEmpty() ? uiText("无法写入恢复副本。") : error;
    QSaveFile marker(folder.filePath(ActiveFile));
    const auto contents = name.toUtf8();
    if (!marker.open(QIODevice::WriteOnly) || marker.write(contents) != contents.size() || !marker.commit()) {
        QFile::remove(folder.filePath(name));
        return marker.errorString().isEmpty() ? uiText("无法更新恢复索引。") : marker.errorString();
    }
    int kept = 1;
    for (const auto &entry : folder.entryList({SnapshotPrefix + u'*' + SnapshotSuffix}, QDir::Files, QDir::Time)) {
        if (entry != name && isSnapshotName(entry) && ++kept > MaximumRecoveryCopies)
            QFile::remove(folder.filePath(entry));
    }
    return {};
}

} // namespace

QString projectRecoveryDirectory()
{
    auto directory = QCoreApplication::applicationDirPath();
    const QDir temp(QDir::tempPath());
    if (directory.startsWith(temp.absolutePath() + u'/', Qt::CaseInsensitive)) {
        directory = temp.relativeFilePath(directory).startsWith(u"7zS", Qt::CaseInsensitive) ? launcherDirectory() : QString{};
    }
    const auto recovery = QStringLiteral("CanvasFabric-Recovery");
    if (!directory.isEmpty()) {
        const auto folder = QDir(directory).filePath(recovery);
        if (QDir().mkpath(folder)) {
            QTemporaryFile probe(QDir(folder).filePath(QStringLiteral(".recovery-XXXXXX")));
            if (probe.open())
                return folder;
        }
    }
    const auto fallback = QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(recovery);
    QDir().mkpath(fallback);
    return fallback;
}

bool ProjectRecovery::isSnapshot(const QString &path) const
{
    const QFileInfo file(path);
    return file.absolutePath().compare(QDir(folder_).absolutePath(), Qt::CaseInsensitive) == 0
        && isSnapshotName(file.fileName());
}

bool ProjectRecovery::restore(BoardCanvas &canvas, bool annotation)
{
    const QDir folder(folder_);
    QFile marker(folder.filePath(ActiveFile));
    if (!marker.open(QIODevice::ReadOnly) || marker.size() > 256)
        return false;
    const auto name = QString::fromUtf8(marker.readAll());
    if (name != QFileInfo(name).fileName())
        return false;
    const auto path = folder.filePath(name);
    if (!isSnapshot(path))
        return false;
    QString error;
    ProjectFormat loaded;
    auto document = openBoard(path, error, nullptr, &loaded);
    if (!document || (annotation && (document->pages.size() != 1 || document->pages.first().background.alpha() != 0)))
        return false;
    format = loaded;
    canvas.setDocument(std::move(*document), false);
    savedRevision_ = canvas.revision();
    lastSuccess_ = QFileInfo(path).lastModified();
    error_.clear();
    return true;
}

bool ProjectRecovery::collectWrite(bool wait)
{
    if (!write_.isValid())
        return true;
    if (!wait && !write_.isFinished())
        return false;
    error_ = write_.result();
    write_ = {};
    if (!error_.isEmpty()) {
        nextRetry_ = QDateTime::currentDateTime().addSecs(30);
        return false;
    }
    savedRevision_ = writingRevision_;
    lastSuccess_ = QDateTime::currentDateTime();
    nextRetry_ = {};
    return true;
}

bool ProjectRecovery::poll()
{
    if (!writing() || !write_.isFinished())
        return false;
    collectWrite(false);
    return true;
}

bool ProjectRecovery::synchronize(BoardCanvas &canvas, bool wait, bool retry)
{
    collectWrite(wait);
    if (writing())
        return false;
    if (!canvas.modified())
        return (!savedRevision_ && error_.isEmpty()) || remove();
    if (savedRevision_ == canvas.revision()) {
        error_.clear();
        return true;
    }
    if (!retry && !wait && !error_.isEmpty()
        && (QDateTime::currentDateTime() < nextRetry_
            || (error_ == uiText("工程超过 64 MiB。") && writingRevision_ == canvas.revision())))
        return false;
    writingRevision_ = canvas.revision();
    write_ = QtConcurrent::run([folder = QDir(folder_), document = canvas.document(), format = format] {
        return writeSnapshot(folder, document, format);
    });
    return wait && collectWrite(true);
}

bool ProjectRecovery::remove()
{
    collectWrite(true);
    const auto marker = QDir(folder_).filePath(ActiveFile);
    QFile index(marker);
    if (index.exists() && !index.remove()) {
        error_ = index.errorString();
        return false;
    }
    savedRevision_.reset();
    lastSuccess_ = {};
    nextRetry_ = {};
    error_.clear();
    return true;
}

} // namespace canvasfabric
