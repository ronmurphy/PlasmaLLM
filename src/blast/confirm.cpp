// blast_radius checked by a language server: see confirm.h and
// docs/blast-radius.md, slice 2.

#include "confirm.h"

#include "manager.h"
#include "servers.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMetaObject>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <memory>

using namespace Qt::StringLiterals;

namespace Blast
{

namespace
{

// What a server's answer says about one finding.
enum class Verdict { Unclear, Confirmed, Wrong };

// One check under way: the report, and what each finding's answer said.
struct Pending {
    Report report;
    std::function<void(Report)> done;
    QString root; // the manager's, written out in full
    QHash<int, Verdict> verdicts; // by the finding's place in report.findings
    QHash<int, QString> servers; // which answered, by the same
    int waiting = 0;
    bool finished = false;
    QPointer<QTimer> timer;
    // Each file's lines as they are now, read once.
    QHash<QString, QStringList> lines;

    // Whether `path` (absolute) is inside the project.
    bool inside(const QString &path) const
    {
        return QFileInfo(path).canonicalFilePath().startsWith(QString(root + u'/'));
    }

    // Line `line` (1-based) of the file at `path` as it is now, or empty.
    QString lineOf(const QString &path, int line)
    {
        auto it = lines.find(path);
        if (it == lines.end()) {
            QFile file(path);
            QStringList read;
            if (QFileInfo(path).size() <= Lsp::Answers::MaxFileBytes && file.open(QIODevice::ReadOnly)) {
                read = Lsp::Answers::splitLines(QString::fromUtf8(file.readAll()));
            }
            it = lines.insert(path, read);
        }
        return line >= 1 && line <= it->size() ? it->at(line - 1) : QString();
    }

    // The same file, whichever way the two paths write it.
    static bool sameFile(const QString &a, const QString &b)
    {
        const QString realA = QFileInfo(a).canonicalFilePath();
        return !realA.isEmpty() && realA == QFileInfo(b).canonicalFilePath();
    }

    Verdict judge(const Finding &finding, Lsp::Manager::Status status, const QList<Lsp::Answers::Place> &places)
    {
        using Status = Lsp::Manager::Status;
        if (status != Status::Ok && status != Status::StillLoading) {
            return Verdict::Unclear;
        }
        if (finding.kind == Finding::Kind::StillUsed) {
            if (places.isEmpty()) {
                // Nothing found is a confirmation only from a server that
                // has read the whole project.
                return status == Status::Ok ? Verdict::Confirmed : Verdict::Unclear;
            }
            for (const Lsp::Answers::Place &place : places) {
                if (!inside(place.path)) {
                    return Verdict::Wrong; // the language's or a library's own
                }
                // Something of that name is there: the use itself, too, when
                // it's a definition the code map didn't read as one.
                if (Lsp::Answers::columnOf(lineOf(place.path, place.line), finding.name) > 0) {
                    return Verdict::Wrong;
                }
            }
            return Verdict::Unclear; // the server knows of a line that's gone
        }
        // A call that no longer fits.
        const QString defined = QDir(root).filePath(finding.definedIn);
        for (const Lsp::Answers::Place &place : places) {
            if (sameFile(place.path, defined) && place.line == finding.definedLine) {
                return Verdict::Confirmed;
            }
        }
        const bool allOutside = !places.isEmpty() && std::none_of(places.cbegin(), places.cend(), [this](const Lsp::Answers::Place &place) {
            return inside(place.path);
        });
        return allOutside && status == Status::Ok ? Verdict::Wrong : Verdict::Unclear;
    }

    // The report as the answers left it, to `done`: once.
    void finish()
    {
        if (finished) {
            return;
        }
        finished = true;
        if (timer) {
            timer->stop();
            timer->deleteLater();
        }
        QList<Finding> kept;
        for (qsizetype i = 0; i < report.findings.size(); ++i) {
            Finding finding = report.findings.at(i);
            const Verdict verdict = verdicts.value(int(i), Verdict::Unclear);
            if (verdict == Verdict::Wrong) {
                ++report.cleared;
                if (!report.clearedBy.contains(servers.value(int(i)))) {
                    report.clearedBy.append(servers.value(int(i)));
                }
                continue;
            }
            if (verdict == Verdict::Confirmed) {
                finding.how = servers.value(int(i));
            }
            kept.append(finding);
        }
        report.findings = kept;
        // Called last: it may let go of everything, this included.
        const std::function<void(Report)> tell = std::move(done);
        tell(report);
    }
};

// Whether the server for `rel` is running (or may be started), so a
// question goes to it; its name for the findings, or empty.
QString serverToAsk(Lsp::Manager *manager, const QString &rel, bool start)
{
    const QString id = manager->serverFor(rel);
    const Lsp::ServerKind *kind = Lsp::kindForPath(rel);
    if (id.isEmpty() || !kind) {
        return {};
    }
    if (!start) {
        const Lsp::Server *server = manager->server(id);
        if (!server || (server->state() != Lsp::Server::State::Ready && server->state() != Lsp::Server::State::Loading)) {
            return {};
        }
    }
    return kind->name;
}

} // namespace

void confirm(Report report, Lsp::Manager *manager, std::function<void(Report)> done, const ServerCheck &options)
{
    auto pending = std::make_shared<Pending>();
    pending->report = std::move(report);
    pending->done = std::move(done);
    const auto later = [pending]() {
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [pending]() {
                pending->finish();
            },
            Qt::QueuedConnection);
    };
    if (!manager || pending->report.findings.isEmpty() || options.maxQuestions <= 0) {
        later();
        return;
    }
    pending->root = manager->root();

    // What each question is about, picked first, so none is asked before
    // the servers have been told of the changes.
    QList<std::pair<int, QString>> asked; // the finding's place, the server's name
    for (qsizetype i = 0; i < pending->report.findings.size() && asked.size() < options.maxQuestions; ++i) {
        const Finding &finding = pending->report.findings.at(i);
        if ((finding.kind != Finding::Kind::StillUsed && finding.kind != Finding::Kind::Arguments) || finding.atRunTime) {
            continue; // a string or a scene: no server reads those for names
        }
        const QString server = serverToAsk(manager, finding.rel, options.startServers);
        if (!server.isEmpty()) {
            asked.append({int(i), server});
        }
    }
    if (asked.isEmpty()) {
        later();
        return;
    }
    for (const QString &rel : std::as_const(pending->report.changed)) {
        manager->fileChanged(rel);
    }

    pending->timer = new QTimer();
    pending->timer->setSingleShot(true);
    QObject::connect(pending->timer, &QTimer::timeout, pending->timer, [pending]() {
        pending->finish(); // what hasn't been answered stays "by name"
    });
    pending->timer->start(options.maxMs);

    pending->waiting = int(asked.size());
    for (const auto &[index, server] : std::as_const(asked)) {
        const Finding &finding = pending->report.findings.at(index);
        pending->servers.insert(index, server);
        manager->definitionPlaces(finding.rel, finding.line, finding.name, 0,
                                  [pending, index](Lsp::Manager::Status status, const QList<Lsp::Answers::Place> &places, const QString &) {
                                      if (pending->finished) {
                                          return;
                                      }
                                      pending->verdicts.insert(index, pending->judge(pending->report.findings.at(index), status, places));
                                      if (--pending->waiting == 0) {
                                          pending->finish();
                                      }
                                  });
    }
}

}
