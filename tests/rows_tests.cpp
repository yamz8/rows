#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QSignalSpy>
#include <QUrl>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"
#include "filepicker.h"
#include "resultwriter.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
bool shows(QQuickItem *from, const QString &text) {
    if (from->property("text").toString() == text)
        return true;
    for (auto *child : from->childItems())
        if (shows(child, text))
            return true;
    return false;
}

QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QString script(const QString &directory, const QString &name, const QString &body) {
    const QString path = directory + "/" + name;
    write(path, QString("#!/bin/sh\n" + body).toUtf8());
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return path;
}

QByteArray mysqlPacket(const QByteArray &version) {
    QByteArray payload;
    payload.append(char(0x0a));
    payload.append(version);
    payload.append('\0');
    QByteArray packet;
    packet.append(char(payload.size() & 0xff));
    packet.append(char((payload.size() >> 8) & 0xff));
    packet.append('\0');
    packet.append('\0');
    packet.append(payload);
    return packet;
}

Database database(const QString &id, int port, const QStringList &clients, const QString &package, bool aur = false) {
    Database item;
    item.id = id;
    item.name = id == "postgres" ? "PostgreSQL" : id == "mysql" ? "MySQL" : id == "mariadb" ? "MariaDB" : id == "redis" ? "Redis" : id;
    item.port = port;
    item.user = id == "mssql" ? "sa" : id == "mongodb" ? "admin" : id == "postgres" ? "postgres" : "root";
    item.password = id == "mssql" ? "@dmin123" : id == "mongodb" ? "admin123" : QString();
    item.database = id == "mssql" ? "master" : id == "mongodb" ? "admin" : id == "postgres" ? "postgres" : QString();
    item.clients = clients;
    item.package = package;
    item.aur = aur;
    item.example = "SELECT 1";
    item.mysql = id == "mysql" || id == "mariadb";
    return item;
}

QString role(const Backend &backend, int row, int which) {
    return backend.data(backend.index(row), which).toString();
}

struct Invocation {
    QString program;
    QStringList args;
    QString query;
};

// One client invocation, argv split on NULs the way runParsesCsvWithoutAShell records it.
QList<Invocation> invocations(const QString &path) {
    QList<Invocation> all;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return all;
    for (const QByteArray &record : file.readAll().split('\n')) {
        if (record.isEmpty())
            continue;
        QStringList args;
        for (const QByteArray &part : record.split('\0'))
            if (!part.isEmpty())
                args << QString::fromUtf8(part);
        if (args.isEmpty())
            continue;
        Invocation invocation;
        invocation.program = args.takeFirst();
        invocation.args = args;
        for (int i = 0; i < args.size(); ++i) {
            const QString &arg = args.at(i);
            if ((arg == "-c" || arg == "-e" || arg == "-Q" || arg == "--eval") && i + 1 < args.size())
                invocation.query = args.at(i + 1);
        }
        all << invocation;
    }
    return all;
}

QString waitForQuery(const QString &log, const QString &expected) {
    const bool found = QTest::qWaitFor(
        [&] {
            for (const Invocation &invocation : invocations(log))
                if (invocation.query == expected)
                    return true;
            return false;
        },
        5000);
    if (found)
        return {};
    QStringList got;
    for (const Invocation &invocation : invocations(log))
        if (!invocation.query.isEmpty())
            got << invocation.query;
    return QString("missing:\n%1\n\ngot:\n%2").arg(expected, got.join("\n---\n"));
}

QString shellOrPassword(const QString &log) {
    QFile file(log);
    if (!file.open(QIODevice::ReadOnly))
        return QString("no log");
    const QString text = QString::fromUtf8(file.readAll());
    if (text.contains("sh -c") || text.contains("@dmin123"))
        return text;
    for (const Invocation &invocation : invocations(log)) {
        const QString base = QFileInfo(invocation.program).fileName();
        if (base == "sh" || base == "bash" || base == "dash")
            return invocation.program;
    }
    return {};
}

QString loggingClient(const QString &directory, const QString &name, const QString &log, const QString &body) {
    // Several clients append at once. Without a lock, one record is split
    // across another and the query the test is waiting for never parses.
    return script(directory, name,
                  "exec 9>>'" + log + ".lock'\nflock 9\nprintf '%s\\0' \"$0\" \"$@\" >> '" + log
                      + "'\nprintf '\\n' >> '" + log + "'\nflock -u 9\n" + body);
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

// The desktop dialog, without the desktop. A forgotten chosen path fails
// instead of writing into the home directory the real dialog would suggest.
class FakePicker : public FilePicker {
public:
    explicit FakePicker(QObject *parent = nullptr) : FilePicker(parent) {}

    void saveResult(const QUrl &suggestedUrl, const QString &dialogTitle) override {
        suggested = suggestedUrl;
        title = dialogTitle;
        ++opens;
        if (fail) {
            emit failed(QString::fromUtf8(unavailable), QString());
            return;
        }
        if (cancel) {
            emit cancelled();
            return;
        }
        if (!chosen.isValid()) {
            emit failed(QStringLiteral("test"), QString());
            return;
        }
        emit saveSelected(chosen);
    }

    QUrl suggested;
    QUrl chosen;
    QString title;
    int opens = 0;
    bool fail = false;
    bool cancel = false;
};

} // namespace

class RowsTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void listsTheSixDockerDatabases() {
        Backend backend;
        QCOMPARE(backend.count(), 6);
        QCOMPARE(role(backend, 0, Backend::EngineIdRole), QString("mysql"));
        QCOMPARE(role(backend, 1, Backend::EngineIdRole), QString("postgres"));
        QCOMPARE(role(backend, 2, Backend::EngineIdRole), QString("redis"));
        QCOMPARE(role(backend, 3, Backend::EngineIdRole), QString("mongodb"));
        QCOMPARE(role(backend, 4, Backend::EngineIdRole), QString("mariadb"));
        QCOMPARE(role(backend, 5, Backend::EngineIdRole), QString("mssql"));
        QCOMPARE(backend.data(backend.index(0), Backend::PortRole).toInt(), 3306);
        QCOMPARE(backend.data(backend.index(1), Backend::PortRole).toInt(), 5432);
        QCOMPARE(backend.data(backend.index(2), Backend::PortRole).toInt(), 6379);
        QCOMPARE(backend.data(backend.index(3), Backend::PortRole).toInt(), 27017);
        QCOMPARE(backend.data(backend.index(5), Backend::PortRole).toInt(), 1433);
    }

    void missingClientNamesThePackage() {
        QTemporaryDir dir;
        Backend backend({database("redis", 1, {"redis-cli"}, "valkey")}, dir.path());
        QTRY_COMPARE(role(backend, 0, Backend::StatusRole), QString("missing"));
        QCOMPARE(role(backend, 0, Backend::DetailRole),
                 QString("redis-cli is not installed. Install it with omarchy pkg add valkey."));

        Backend mongo({database("mongodb", 1, {"mongosh"}, "mongosh-bin", true)}, dir.path());
        QTRY_COMPARE(role(mongo, 0, Backend::DetailRole),
                     QString("mongosh is not installed. Install it with omarchy pkg aur add mongosh-bin."));
    }

    void closedPortIsNotRunning() {
        QTemporaryDir dir;
        script(dir.path(), "psql", "exit 0\n");
        Backend backend({database("postgres", 1, {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_COMPARE(role(backend, 0, Backend::StatusRole), QString("down"));
        QVERIFY(role(backend, 0, Backend::DetailRole).contains("Docker DB"));
    }

    void openPortIsReady() {
        QTemporaryDir dir;
        script(dir.path(), "psql", "exit 0\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_COMPARE(role(backend, 0, Backend::StatusRole), QString("ready"));
        QVERIFY(backend.selectedReady());
    }

    void handshakeSeparatesMysqlFromMariaDb() {
        QTemporaryDir dir;
        script(dir.path(), "mysql", "exit 0\n");
        script(dir.path(), "mariadb", "exit 0\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const QByteArray packet = mysqlPacket("11.8.2-MariaDB");
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (server.hasPendingConnections()) {
                QTcpSocket *socket = server.nextPendingConnection();
                socket->write(packet);
                socket->flush();
            }
        });
        const int port = server.serverPort();
        Backend backend({database("mysql", port, {"mysql"}, "mariadb-clients"),
                         database("mariadb", port, {"mariadb"}, "mariadb-clients")},
                        dir.path());
        QTRY_COMPARE(role(backend, 1, Backend::StatusRole), QString("ready"));
        QTRY_COMPARE(role(backend, 0, Backend::StatusRole), QString("other"));
        QVERIFY(role(backend, 0, Backend::DetailRole).contains("MariaDB"));
        // Nobody chose MySQL, so the window opens on the one that answered.
        QTRY_COMPARE(backend.selected(), 1);
        QVERIFY(backend.selectedReady());
        // Once the user picks, a recheck leaves the choice alone.
        backend.setSelected(0);
        backend.recheck();
        QTRY_COMPARE(role(backend, 0, Backend::StatusRole), QString("other"));
        QTest::qWait(600);
        QCOMPARE(backend.selected(), 0);
    }

    void runParsesCsvWithoutAShell() {
        QTemporaryDir dir;
        const QString argv = dir.filePath("argv");
        script(dir.path(), "psql",
               "printf '%s\\0' \"$0\" \"$@\" > '" + argv + "'\nprintf 'title,year\\n\"The Third Man\",1949\\n'\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        backend.run("SELECT title, year FROM films");
        QTRY_COMPARE(backend.columns(), QStringList({"title", "year"}));
        QCOMPARE(backend.rows().size(), 1);
        QCOMPARE(backend.rows().at(0).toStringList(), QStringList({"The Third Man", "1949"}));
        QFile file(argv);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QStringList args = QString::fromUtf8(file.readAll()).split(QChar('\0'), Qt::SkipEmptyParts);
        QVERIFY(args.first().endsWith("/psql"));
        QCOMPARE(args.count("SELECT title, year FROM films"), 1);
        QVERIFY(!args.join(' ').contains("sh -c"));
    }

    void mysqlXmlBecomesRowsAndSkipsThePassword() {
        QTemporaryDir dir;
        const QString argv = dir.filePath("argv");
        script(dir.path(), "mysql",
               "printf '%s\\0' \"$@\" > '" + argv
                   + "'\nprintf '%s\\n' '<?xml version=\"1.0\"?>' '<resultset>' '<row>' "
                     "'<field name=\"n\">1</field>' '<field name=\"note\">hello</field>' '</row>' '</resultset>'\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("mysql", server.serverPort(), {"mysql"}, "mariadb-clients")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        backend.run("SELECT 1");
        QTRY_COMPARE(backend.columns(), QStringList({"n", "note"}));
        QCOMPARE(backend.rows().at(0).toStringList(), QStringList({"1", "hello"}));
        QFile file(argv);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QStringList args = QString::fromUtf8(file.readAll()).split(QChar('\0'), Qt::SkipEmptyParts);
        QVERIFY(args.contains("--skip-password"));
        QVERIFY(args.contains("--xml"));
        QVERIFY(!args.contains("--password"));
    }

    void redisResultIsTheTextItPrinted() {
        QTemporaryDir dir;
        const QString stdin = dir.filePath("stdin");
        script(dir.path(), "redis-cli", "cat > '" + stdin + "'\nprintf 'PONG\\n'\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("redis", server.serverPort(), {"redis-cli"}, "valkey")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        backend.run("PING");
        QTRY_COMPARE(backend.resultText(), QString("PONG\n"));
        QVERIFY(backend.columns().isEmpty());
        QFile in(stdin);
        QVERIFY(in.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(in.readAll()), QString("PING\n"));
    }

    void clientErrorIsShown() {
        QTemporaryDir dir;
        script(dir.path(), "psql", "echo 'could not connect' >&2\nexit 1\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        backend.run("SELECT 1");
        QTRY_VERIFY(backend.error().contains("could not connect"));
        QVERIFY(backend.columns().isEmpty());
        QVERIFY(!backend.running());
    }

    void sqlcmdPasswordStaysOffTheCommandLine() {
        QTemporaryDir dir;
        const QString argv = dir.filePath("argv");
        const QString password = dir.filePath("password");
        script(dir.path(), "sqlcmd",
               "printf '%s' \"$SQLCMDPASSWORD\" > '" + password + "'\nprintf '%s\\0' \"$@\" > '" + argv
                   + "'\nprintf 'ok\\n'\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("mssql", server.serverPort(), {"sqlcmd"}, "mssql-tools", true)}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        backend.run("SELECT 1");
        QTRY_COMPARE(backend.resultText(), QString("ok\n"));
        QFile args(argv);
        QVERIFY(args.open(QIODevice::ReadOnly));
        const QStringList recorded = QString::fromUtf8(args.readAll()).split(QChar('\0'), Qt::SkipEmptyParts);
        QVERIFY(!recorded.contains("-P"));
        QVERIFY(!recorded.contains("@dmin123"));
        QFile secret(password);
        QVERIFY(secret.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(secret.readAll()), QString("@dmin123"));
    }

    void longResultIsCutOff() {
        QTemporaryDir dir;
        script(dir.path(), "psql", "dd if=/dev/zero bs=1024 count=2048 2>/dev/null | tr '\\0' 'a'\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        backend.run("SELECT 1");
        QTRY_VERIFY_WITH_TIMEOUT(backend.truncated(), 5000);
        QTRY_VERIFY(!backend.running());
    }

    void cancelStopsTheClient() {
        QTemporaryDir dir;
        const QString started = dir.filePath("started");
        script(dir.path(), "psql", "echo started > '" + started + "'\nsleep 30\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        backend.run("SELECT 1");
        QTRY_VERIFY(QFileInfo::exists(started));
        QVERIFY(backend.running());
        backend.cancel();
        QTRY_VERIFY(!backend.running());
        QCOMPARE(backend.error(), QString("Cancelled."));
    }

    void doesNotCallDocker() {
        QTemporaryDir dir;
        const QString mark = dir.filePath("docker-ran");
        script(dir.path(), "docker", "touch '" + mark + "'\n");
        script(dir.path(), "psql", "printf 'a\\n1\\n'\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        backend.run("SELECT 1");
        QTRY_VERIFY(!backend.running());
        QVERIFY(!QFileInfo::exists(mark));
    }

    void listsTablesAndPreviewsThem() {
        QTemporaryDir dir;
        script(dir.path(), "psql", "printf 'films\\nactors\\n'\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        QTRY_COMPARE(backend.tables(), QStringList({"films", "actors"}));
        QCOMPARE(backend.previewQuery("films"), QString("SELECT * FROM \"films\" LIMIT 100"));
        QCOMPARE(backend.previewQuery("fi;lms"), QString("SELECT * FROM \"films\" LIMIT 100"));
    }

    void tableQueryIsWhatTheTableLoaded() {
        // The box shows this string. It has to be the quoted browse query, not
        // previewQuery(), which would strip the quote and make the DROP runnable.
        QTemporaryDir dir;
        script(dir.path(), "psql", "printf 'title\\n'\n");
        script(dir.path(), "redis-cli", "printf 'PONG\\n'\n");
        QTcpServer postgres;
        QVERIFY(postgres.listen(QHostAddress::LocalHost));
        const QString name = QStringLiteral("films\"; DROP TABLE films;--");
        const QString quoted = QStringLiteral("SELECT * FROM \"films\"\"; DROP TABLE films;--\" LIMIT 100 OFFSET 0");
        Backend backend({database("postgres", postgres.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        QCOMPARE(backend.tableQuery(), QString());
        backend.openTable(name);
        QCOMPARE(backend.tableQuery(), quoted);
        backend.setPage(1);
        QCOMPARE(backend.tableQuery(), QStringLiteral("SELECT * FROM \"films\"\"; DROP TABLE films;--\" LIMIT 100 OFFSET 100"));
        backend.toggleSort("year", false);
        QCOMPARE(backend.tableQuery(),
                 QStringLiteral("SELECT * FROM \"films\"\"; DROP TABLE films;--\" ORDER BY \"year\" ASC LIMIT 100 OFFSET 100"));

        QTcpServer redis;
        QVERIFY(redis.listen(QHostAddress::LocalHost));
        Backend keys({database("redis", redis.serverPort(), {"redis-cli"}, "valkey")}, dir.path());
        QTRY_VERIFY(keys.selectedReady());
        keys.openTable("films");
        QCOMPARE(keys.tableQuery(), QString("GET films"));
    }

    void emptyQueryIsRefused() {
        QTemporaryDir dir;
        // The catalog listing may start the client. An empty query must not.
        script(dir.path(), "psql", "case \"$*\" in *'SELECT 1'*) echo ran > '" + dir.filePath("ran") + "';; esac\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        backend.run("   ");
        QCOMPARE(backend.error(), QString("The query is empty."));
        QVERIFY(!QFileInfo::exists(dir.filePath("ran")));
    }

    void statusFollowsTheLanguage() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("empty"));
        QVERIFY(write(dir.filePath("da.json"),
                      R"({"%1 is not installed. Install it with omarchy pkg add %2.": "%1 er ikke installeret. Installer det med omarchy pkg add %2."})"));
        Translator translator(dir.filePath("language"), dir.path());
        QCoreApplication::installTranslator(&translator);
        Backend backend({database("postgres", 1, {"psql"}, "postgresql-libs")}, dir.filePath("empty"));
        QObject::connect(&translator, &Translator::changed, &backend, &Backend::retranslate);
        QTRY_COMPARE(role(backend, 0, Backend::StatusRole), QString("missing"));
        QVERIFY(write(dir.filePath("language"), "da\n"));
        QTRY_COMPARE(role(backend, 0, Backend::DetailRole),
                     QString("psql er ikke installeret. Installer det med omarchy pkg add postgresql-libs."));
        QCoreApplication::removeTranslator(&translator);
    }

    void themeFollowsTextSize() {
        QTemporaryDir dir;
        const QString shell = dir.filePath("shell.toml");
        QVERIFY(write(shell, "[font]\nbase-size = 18\n"));
        Theme theme(dir.path(), nullptr, {}, {}, shell);
        QCOMPARE(theme.textSize(), 18);
        QVERIFY(write(shell, "[font]\nbase-size = 16 # desktop\n"));
        QTRY_COMPARE(theme.textSize(), 16);
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowShowsTheDatabasesAndRunsAQuery() {
        // A temp language and theme, so the test never depends on the desktop's,
        // and a client that is a script, so the window never talks to a real database.
        QTemporaryDir dir;
        script(dir.path(), "psql", "printf 'title,year\\nRashomon,1950\\n'\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs"),
                         database("redis", 1, {"redis-cli"}, "valkey")},
                        dir.path());
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        QTRY_VERIFY(item(window->contentItem(), "engine-postgres"));
        QVERIFY(item(window->contentItem(), "engine-redis"));
        auto *title = item(window->contentItem(), "title");
        QVERIFY(title);
        QCOMPARE(title->property("text").toString(), QString("PostgreSQL"));
        QTRY_VERIFY(backend.selectedReady());

        auto *query = item(window->contentItem(), "query");
        QVERIFY(query);
        query->forceActiveFocus();
        for (const char key : QByteArray("SELECT title, year FROM films"))
            QTest::keyClick(window, key);
        QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
        QTRY_COMPARE(backend.rows().size(), 1);
        QTRY_VERIFY(shows(window->contentItem(), "Rashomon"));
        QTRY_VERIFY(!backend.running());

        // The caption reads on the accent: black on the fallback yellow.
        auto *button = item(window->contentItem(), "runButton");
        QVERIFY(button);
        QCOMPARE(button->property("contentItem").value<QQuickItem *>()->property("color").value<QColor>(),
                 theme.accentForeground());

        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        QTest::keyClick(window, Qt::Key_F1);
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QTest::keyClick(window, Qt::Key_Down, Qt::ControlModifier);
        QTRY_COMPARE(title->property("text").toString(), QString("Redis"));

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void emptyBoxShowsTheTableQuery() {
        QTemporaryDir dir;
        script(dir.path(), "psql", "printf 'title\\nRashomon\\n'\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *query = item(window->contentItem(), "query");
        QVERIFY(query);
        QTRY_VERIFY(backend.selectedReady());
        QCOMPARE(query->property("text").toString(), QString());

        const QString films = QStringLiteral("SELECT * FROM \"films\" LIMIT 100 OFFSET 0");
        backend.openTable("films");
        QCOMPARE(backend.tableQuery(), films);
        QCOMPARE(query->property("text").toString(), films);

        query->setProperty("text", QString("SELECT 1"));
        backend.openTable("actors");
        QCOMPARE(backend.tableQuery(), QString("SELECT * FROM \"actors\" LIMIT 100 OFFSET 0"));
        QCOMPARE(query->property("text").toString(), QString("SELECT 1"));

        query->setProperty("text", QString());
        backend.setPage(1);
        QCOMPARE(query->property("text").toString(), QString("SELECT * FROM \"actors\" LIMIT 100 OFFSET 100"));
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void quotedIdentifierCannotRunSql() {
        // films"; DROP TABLE films;-- has to be one quoted identifier. A shell,
        // or a second statement, would make the DROP executable.
        QTemporaryDir dir;
        const QString name = QStringLiteral("films\"; DROP TABLE films;--");

        const QString pgLog = dir.filePath("pg.log");
        loggingClient(dir.path(), "psql", pgLog, "printf 'title\\n'\n");
        QTcpServer postgres;
        QVERIFY(postgres.listen(QHostAddress::LocalHost));
        Backend pg({database("postgres", postgres.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_VERIFY(pg.selectedReady());
        pg.openTable(name);
        const QString pgSql = QStringLiteral("SELECT * FROM \"films\"\"; DROP TABLE films;--\" LIMIT 100 OFFSET 0");
        QVERIFY2(waitForQuery(pgLog, pgSql).isEmpty(), qPrintable(waitForQuery(pgLog, pgSql)));
        QVERIFY2(shellOrPassword(pgLog).isEmpty(), qPrintable(shellOrPassword(pgLog)));

        const QString quotedName = QStringLiteral("films'; DROP TABLE films;--");
        pg.openTable(quotedName);
        const QString quotedSql = QStringLiteral("SELECT * FROM \"films'; DROP TABLE films;--\" LIMIT 100 OFFSET 0");
        QVERIFY2(waitForQuery(pgLog, quotedSql).isEmpty(), qPrintable(waitForQuery(pgLog, quotedSql)));
        bool literal = false;
        const bool sawLiteral = QTest::qWaitFor(
            [&] {
                for (const Invocation &invocation : invocations(pgLog))
                    if (invocation.query.contains("table_name = 'films''; DROP TABLE films;--'"))
                        literal = true;
                return literal;
            },
            5000);
        QVERIFY2(sawLiteral, "schema query did not keep the table name inside a string literal");

        const QString myLog = dir.filePath("my.log");
        loggingClient(dir.path(), "mysql", myLog, "printf 'ok\\n'\n");
        QTcpServer mysql;
        QVERIFY(mysql.listen(QHostAddress::LocalHost));
        Backend my({database("mysql", mysql.serverPort(), {"mysql"}, "mariadb-clients")}, dir.path());
        QTRY_VERIFY(my.selectedReady());
        my.openTable(QStringLiteral("films`; DROP TABLE films;--"));
        const QString mySql = QStringLiteral("SELECT * FROM `films``; DROP TABLE films;--` LIMIT 100 OFFSET 0");
        QVERIFY2(waitForQuery(myLog, mySql).isEmpty(), qPrintable(waitForQuery(myLog, mySql)));
        QVERIFY2(shellOrPassword(myLog).isEmpty(), qPrintable(shellOrPassword(myLog)));

        const QString maLog = dir.filePath("ma.log");
        loggingClient(dir.path(), "mariadb", maLog, "printf 'ok\\n'\n");
        QTcpServer maria;
        QVERIFY(maria.listen(QHostAddress::LocalHost));
        Backend ma({database("mariadb", maria.serverPort(), {"mariadb"}, "mariadb-clients")}, dir.path());
        QTRY_VERIFY(ma.selectedReady());
        ma.openTable(QStringLiteral("films`; DROP TABLE films;--"));
        QVERIFY2(waitForQuery(maLog, mySql).isEmpty(), qPrintable(waitForQuery(maLog, mySql)));

        const QString msLog = dir.filePath("ms.log");
        loggingClient(dir.path(), "sqlcmd", msLog, "printf 'ok\\n'\n");
        QTcpServer mssql;
        QVERIFY(mssql.listen(QHostAddress::LocalHost));
        Backend ms({database("mssql", mssql.serverPort(), {"sqlcmd"}, "mssql-tools", true)}, dir.path());
        QTRY_VERIFY(ms.selectedReady());
        ms.openTable(name);
        const QString msSql = QStringLiteral(
            "SELECT * FROM [films\"; DROP TABLE films;--] ORDER BY (SELECT NULL) OFFSET 0 ROWS FETCH NEXT 100 ROWS ONLY");
        QVERIFY2(waitForQuery(msLog, msSql).isEmpty(), qPrintable(waitForQuery(msLog, msSql)));
        QVERIFY2(shellOrPassword(msLog).isEmpty(), qPrintable(shellOrPassword(msLog)));
        ms.openTable(QStringLiteral("a]b"));
        const QString bracket = QStringLiteral(
            "SELECT * FROM [a]]b] ORDER BY (SELECT NULL) OFFSET 0 ROWS FETCH NEXT 100 ROWS ONLY");
        QVERIFY2(waitForQuery(msLog, bracket).isEmpty(), qPrintable(waitForQuery(msLog, bracket)));
    }

    void sortIsQuotedInOrder() {
        QTemporaryDir dir;
        const QString log = dir.filePath("log");
        loggingClient(dir.path(), "psql", log, "printf 'title,year\\nRashomon,1950\\n'\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        backend.openTable("films");
        backend.toggleSort("title", false);
        QCOMPARE(backend.sortColumns(), QStringList({"title"}));
        QCOMPARE(backend.sortAscending().at(0).toBool(), true);
        backend.toggleSort("title", false);
        QCOMPARE(backend.sortAscending().at(0).toBool(), false);
        backend.toggleSort("year", true);
        QCOMPARE(backend.sortColumns(), QStringList({"title", "year"}));
        QCOMPARE(backend.sortAscending().at(0).toBool(), false);
        QCOMPARE(backend.sortAscending().at(1).toBool(), true);
        backend.toggleSort("title", true);
        QCOMPARE(backend.sortAscending().at(0).toBool(), true);
        backend.toggleSort(QStringLiteral("year\"; DROP"), true);
        QCOMPARE(backend.sortColumns(), QStringList({"title", "year", "year\"; DROP"}));
        const QString expected = QStringLiteral(
            "SELECT * FROM \"films\" ORDER BY \"title\" ASC, \"year\" ASC, \"year\"\"; DROP\" ASC LIMIT 100 OFFSET 0");
        QVERIFY2(waitForQuery(log, expected).isEmpty(), qPrintable(waitForQuery(log, expected)));
        QVERIFY2(shellOrPassword(log).isEmpty(), qPrintable(shellOrPassword(log)));
    }

    void filterWaitsForSchemaAndEscapes() {
        QTemporaryDir dir;
        const QString log = dir.filePath("log");
        loggingClient(dir.path(), "psql", log,
                      "query=\nprev=\n"
                      "for arg in \"$@\"; do\n"
                      "  if [ \"$prev\" = \"-c\" ]; then query=$arg; fi\n"
                      "  prev=$arg\n"
                      "done\n"
                      "case \"$query\" in\n"
                      "  *information_schema.columns*)\n"
                      "    sleep 0.3\n"
                      "    printf 'title<|>text<|>YES\\ndirector<|>text<|>NO\\nyear<|>integer<|>NO\\nextra<|>jsonb<|>YES\\n' ;;\n"
                      "  *pg_catalog.pg_index*)\n"
                      "    printf 'films_pkey<|>1<|>title\\nfilms_year<|>0<|>year\\nfilms_year<|>0<|>director\\n' ;;\n"
                      "  *pg_catalog.pg_constraint*)\n"
                      "    printf 'director_id<|>directors<|>id\\n' ;;\n"
                      "  *'COUNT(*)'*)\n"
                      "    printf '250\\n' ;;\n"
                      "  *pg_catalog.pg_class*)\n"
                      "    printf 'films\\n' ;;\n"
                      "  *)\n"
                      "    printf 'title,year\\nRashomon,1950\\n' ;;\n"
                      "esac\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        // The filter is typed before the column types have arrived.
        backend.openTable("films");
        backend.setFilter(QStringLiteral("100%_!'"));
        const QString plain = QStringLiteral("SELECT * FROM \"films\" LIMIT 100 OFFSET 0");
        const QString filtered = QStringLiteral(
            "SELECT * FROM \"films\" WHERE (\"title\" ILIKE '%100!%!_!!''%' ESCAPE '!' OR \"director\" ILIKE "
            "'%100!%!_!!''%' ESCAPE '!' OR CAST(\"extra\" AS text) ILIKE '%100!%!_!!''%' ESCAPE '!') "
            "LIMIT 100 OFFSET 0");
        QVERIFY2(waitForQuery(log, plain).isEmpty(), qPrintable(waitForQuery(log, plain)));
        QVERIFY2(waitForQuery(log, filtered).isEmpty(), qPrintable(waitForQuery(log, filtered)));
        QTRY_COMPARE(backend.columns(), QStringList({"title", "year"}));
        QTRY_COMPARE(backend.schemaColumns().size(), 4);
        QCOMPARE(backend.schemaColumns().at(0).toMap().value("name").toString(), QString("title"));
        QCOMPARE(backend.schemaColumns().at(0).toMap().value("type").toString(), QString("text"));
        QCOMPARE(backend.schemaColumns().at(0).toMap().value("nullable").toBool(), true);
        QCOMPARE(backend.schemaColumns().at(1).toMap().value("nullable").toBool(), false);
        QCOMPARE(backend.schemaColumns().at(2).toMap().value("type").toString(), QString("integer"));
        QTRY_COMPARE(backend.schemaIndexes().size(), 2);
        QCOMPARE(backend.schemaIndexes().at(0).toMap().value("name").toString(), QString("films_pkey"));
        QCOMPARE(backend.schemaIndexes().at(0).toMap().value("unique").toBool(), true);
        QCOMPARE(backend.schemaIndexes().at(1).toMap().value("columns").toList(),
                 QVariantList({QString("year"), QString("director")}));
        QTRY_COMPARE(backend.schemaKeys().size(), 1);
        QCOMPARE(backend.schemaKeys().at(0).toMap().value("column").toString(), QString("director_id"));
        QCOMPARE(backend.schemaKeys().at(0).toMap().value("refTable").toString(), QString("directors"));
        QCOMPARE(backend.schemaKeys().at(0).toMap().value("refColumn").toString(), QString("id"));
        QCOMPARE(backend.columns(), QStringList({"title", "year"}));
        QCOMPARE(backend.rows().at(0).toStringList(), QStringList({"Rashomon", "1950"}));
        QVERIFY2(shellOrPassword(log).isEmpty(), qPrintable(shellOrPassword(log)));

        const QString myLog = dir.filePath("mysql.log");
        loggingClient(dir.path(), "mysql", myLog,
                      "query=\nprev=\n"
                      "for arg in \"$@\"; do\n"
                      "  if [ \"$prev\" = \"-e\" ]; then query=$arg; fi\n"
                      "  prev=$arg\n"
                      "done\n"
                      "case \"$query\" in\n"
                      "  *information_schema.columns*)\n"
                      "    printf 'title<|>varchar<|>YES\\n' ;;\n"
                      "  *'COUNT(*)'*)\n"
                      "    printf '4\\n' ;;\n"
                      "  *)\n"
                      "    printf 'ok\\n' ;;\n"
                      "esac\n");
        QTcpServer mysql;
        QVERIFY(mysql.listen(QHostAddress::LocalHost));
        Backend my({database("mysql", mysql.serverPort(), {"mysql"}, "mariadb-clients")}, dir.path());
        QTRY_VERIFY(my.selectedReady());
        my.openTable("films");
        my.setFilter(QStringLiteral("100%_!'"));
        const QString mysqlFiltered = QStringLiteral(
            "SELECT * FROM `films` WHERE (`title` LIKE '%100!%!_!!''%' ESCAPE '!') LIMIT 100 OFFSET 0");
        QVERIFY2(waitForQuery(myLog, mysqlFiltered).isEmpty(), qPrintable(waitForQuery(myLog, mysqlFiltered)));
        QVERIFY(!mysqlFiltered.contains("ILIKE"));
    }

    void pageClampsWhenTheCountIsKnown() {
        QTemporaryDir dir;
        const QString log = dir.filePath("log");
        loggingClient(dir.path(), "psql", log,
                      "case \"$*\" in\n"
                      "  *'COUNT(*)'*) printf '250\\n' ;;\n"
                      "  *) printf 'title\\nRashomon\\n' ;;\n"
                      "esac\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        QCOMPARE(backend.pageSize(), 100);
        QCOMPARE(backend.totalRows(), -1);
        backend.openTable("films");
        backend.setPage(-5);
        QCOMPARE(backend.page(), 0);
        QTRY_COMPARE(backend.totalRows(), 250);
        backend.setPage(9);
        QCOMPARE(backend.page(), 2);
        const QString offset = QStringLiteral("SELECT * FROM \"films\" LIMIT 100 OFFSET 200");
        QVERIFY2(waitForQuery(log, offset).isEmpty(), qPrintable(waitForQuery(log, offset)));
        backend.setPage(1);
        QCOMPARE(backend.page(), 1);
        backend.setFilter("reed");
        QCOMPARE(backend.page(), 0);
        QCOMPARE(backend.filter(), QString("reed"));
    }

    void explainDoesNotRunTheStatement() {
        QTemporaryDir dir;
        const QString log = dir.filePath("log");
        loggingClient(dir.path(), "psql", log,
                      "query=\nprev=\n"
                      "for arg in \"$@\"; do\n"
                      "  if [ \"$prev\" = \"-c\" ]; then query=$arg; fi\n"
                      "  prev=$arg\n"
                      "done\n"
                      "case \"$query\" in\n"
                      "  EXPLAIN*)\n"
                      "    sleep 1\n"
                      "    printf 'Seq Scan on films\\n' ;;\n"
                      "  *)\n"
                      "    printf 'title,year\\nRashomon,1950\\n' ;;\n"
                      "esac\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        backend.run("SELECT 1; DROP TABLE films");
        QTRY_COMPARE(backend.columns(), QStringList({"title", "year"}));
        const QVariantList rows = backend.rows();
        backend.explain();
        QTRY_VERIFY(backend.explaining());
        QTRY_VERIFY_WITH_TIMEOUT(!backend.explaining(), 5000);
        QCOMPARE(backend.columns(), QStringList({"title", "year"}));
        QCOMPARE(backend.rows(), rows);
        QVERIFY(backend.explainText().contains("Seq Scan"));
        QString explainQuery;
        for (const Invocation &invocation : invocations(log))
            if (invocation.query.startsWith("EXPLAIN"))
                explainQuery = invocation.query;
        QCOMPARE(explainQuery, QString("EXPLAIN SELECT 1"));
        QVERIFY(!explainQuery.contains("ANALYZE"));
        QVERIFY(!explainQuery.contains("DROP"));
        QVERIFY2(shellOrPassword(log).isEmpty(), qPrintable(shellOrPassword(log)));
    }

    void explainIsOnlyForSql() {
        QTemporaryDir dir;
        const QString log = dir.filePath("log");
        loggingClient(dir.path(), "redis-cli", log, "printf 'ok\\n'\n");
        QTcpServer redis;
        QVERIFY(redis.listen(QHostAddress::LocalHost));
        Backend backend({database("redis", redis.serverPort(), {"redis-cli"}, "valkey")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        QTRY_VERIFY(backend.tablesLoaded());
        const int before = invocations(log).size();
        backend.explain();
        QCOMPARE(backend.explainText(), QString("Explain is only available for SQL."));
        QVERIFY(!backend.explaining());
        QTest::qWait(200);
        QCOMPARE(invocations(log).size(), before);

        loggingClient(dir.path(), "sqlcmd", log, "printf 'ok\\n'\n");
        QTcpServer mssql;
        QVERIFY(mssql.listen(QHostAddress::LocalHost));
        Backend ms({database("mssql", mssql.serverPort(), {"sqlcmd"}, "mssql-tools", true)}, dir.path());
        QTRY_VERIFY(ms.selectedReady());
        QTRY_VERIFY(ms.tablesLoaded());
        ms.run("SELECT 1; DROP TABLE films");
        QTRY_VERIFY(!ms.running());
        const int mssqlBefore = invocations(log).size();
        ms.explain();
        QCOMPARE(ms.explainText(), QString("Explain is only available for SQL."));
        QTest::qWait(200);
        QCOMPARE(invocations(log).size(), mssqlBefore);
        QVERIFY(!ms.resultText().isEmpty() || !ms.error().isEmpty() || ms.columns().isEmpty());
    }

    void copyQuotesCsvAndBuildsJson() {
        QTemporaryDir dir;
        script(dir.path(), "psql",
               "printf '%s\\n' 'name,note' '\"say \"\"hi\"\", pal\",plain'\n"
               "printf '\"line\\nbreak\",x\\n'\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        backend.run("SELECT 1");
        QTRY_COMPARE(backend.columns(), QStringList({"name", "note"}));
        QCOMPARE(backend.rows().at(0).toStringList(), QStringList({"say \"hi\", pal", "plain"}));
        QCOMPARE(backend.rows().at(1).toStringList(), QStringList({"line\nbreak", "x"}));
        const QString csv = QStringLiteral("name,note\n\"say \"\"hi\"\", pal\",plain\n\"line\nbreak\",x");
        QCOMPARE(backend.resultCsv(), csv);
        const QJsonArray json = QJsonDocument::fromJson(backend.resultJson().toUtf8()).array();
        QCOMPARE(json.size(), 2);
        QCOMPARE(json.at(0).toObject().value("name").toString(), QString("say \"hi\", pal"));
        QCOMPARE(json.at(0).toObject().value("note").toString(), QString("plain"));
        QCOMPARE(json.at(1).toObject().value("name").toString(), QString("line\nbreak"));
        QCOMPARE(json.at(1).toObject().value("note").toString(), QString("x"));

        QClipboard *clipboard = QGuiApplication::clipboard();
        QVERIFY(clipboard);
        clipboard->setText("sentinel");
        backend.copyCell(-1, 0);
        backend.copyRow(-1);
        backend.copyCell(0, 9);
        backend.copyResult("xml");
        QCOMPARE(clipboard->text(), QString("sentinel"));
        backend.copyCell(0, 0);
        QCOMPARE(clipboard->text(), QString("say \"hi\", pal"));
        backend.copyRow(1);
        QCOMPARE(clipboard->text(), QString("\"line\nbreak\",x"));
        backend.copyResult("csv");
        QCOMPARE(clipboard->text(), csv);
        backend.copyResult("json");
        QCOMPARE(clipboard->text(), backend.resultJson());
    }

    void saveAsksThenWritesWithoutTruncating() {
        QTemporaryDir files;
        QVERIFY(files.isValid());
        const QString kept = files.filePath("kept.csv");
        QVERIFY(write(kept, "keep\n"));
        QString error;
        QVERIFY(QFile::setPermissions(files.path(), QFileDevice::ReadOwner | QFileDevice::ExeOwner));
        QVERIFY(!writeResultFile(kept, "new\n", &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(QFile::setPermissions(files.path(),
                                      QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        {
            QFile file(kept);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), QByteArray("keep\n"));
        }
        QVERIFY(writeResultFile(kept, "new\n", &error));
        {
            QFile file(kept);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), QByteArray("new\n"));
        }

        QTemporaryDir dir;
        script(dir.path(), "psql", "printf '%s\\n' 'name,note' 'plain,ok'\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        FakePicker picker;
        backend.setFilePicker(&picker);
        QSignalSpy saved(&backend, &Backend::saved);
        QSignalSpy failed(&backend, &Backend::saveFailed);
        QTRY_VERIFY(backend.selectedReady());

        backend.saveResult("csv", "Save CSV");
        QCOMPARE(picker.opens, 0);
        QCOMPARE(failed.count(), 1);
        backend.saveResult("xml", "nope");
        QCOMPARE(picker.opens, 0);
        QCOMPARE(failed.count(), 2);

        backend.run("SELECT 1");
        QTRY_COMPARE(backend.columns(), QStringList({"name", "note"}));
        const QString csvBody = backend.resultCsv() + QLatin1Char('\n');
        const QString jsonBody = backend.resultJson() + QLatin1Char('\n');

        picker.cancel = true;
        backend.saveResult("csv", "Save CSV");
        QCOMPARE(picker.opens, 1);
        QCOMPARE(picker.title, QString("Save CSV"));
        QCOMPARE(QFileInfo(picker.suggested.toLocalFile()).fileName(), QString("result.csv"));
        QCOMPARE(QFileInfo(picker.suggested.toLocalFile()).absolutePath(), QDir::homePath());
        QCOMPARE(saved.count(), 0);
        QCOMPARE(failed.count(), 2);

        picker.cancel = false;
        picker.fail = true;
        backend.saveResult("json", "Save JSON");
        QCOMPARE(picker.opens, 2);
        QCOMPARE(QFileInfo(picker.suggested.toLocalFile()).fileName(), QString("result.json"));
        QCOMPARE(failed.count(), 3);
        QCOMPARE(saved.count(), 0);

        picker.fail = false;
        const QString csvPath = files.filePath("out.csv");
        picker.chosen = QUrl::fromLocalFile(csvPath);
        backend.saveResult("csv", "Save CSV");
        QCOMPARE(saved.count(), 1);
        {
            QFile file(csvPath);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(QString::fromUtf8(file.readAll()), csvBody);
        }

        // The button asked for CSV. The name they confirmed says JSON, so the
        // file is the JSON snapshot, not whatever the table shows now.
        const QString jsonPath = files.filePath("out.json");
        picker.chosen = QUrl::fromLocalFile(jsonPath);
        backend.saveResult("csv", "Save CSV");
        QCOMPARE(saved.count(), 2);
        {
            QFile file(jsonPath);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(QString::fromUtf8(file.readAll()), jsonBody);
        }

        picker.chosen = QUrl("http://example.com/films.csv");
        backend.saveResult("csv", "Save CSV");
        QCOMPARE(saved.count(), 2);
        QCOMPARE(failed.count(), 4);

        const QString locked = files.filePath("locked.csv");
        QVERIFY(write(locked, "keep\n"));
        QVERIFY(QFile::setPermissions(files.path(), QFileDevice::ReadOwner | QFileDevice::ExeOwner));
        picker.chosen = QUrl::fromLocalFile(locked);
        backend.saveResult("csv", "Save CSV");
        QVERIFY(QFile::setPermissions(files.path(),
                                      QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        QCOMPARE(failed.count(), 5);
        QCOMPARE(saved.count(), 2);
        {
            QFile file(locked);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), QByteArray("keep\n"));
        }

        backend.openTable("films\"; DROP TABLE films;--");
        QTRY_VERIFY(!backend.columns().isEmpty());
        picker.cancel = true;
        backend.saveResult("csv", "Save CSV");
        QCOMPARE(QFileInfo(picker.suggested.toLocalFile()).fileName(), QString("filmsDROPTABLEfilms--.csv"));
        QCOMPARE(QFileInfo(picker.suggested.toLocalFile()).absolutePath(), QDir::homePath());
        QVERIFY(!picker.suggested.toLocalFile().contains("DROP TABLE"));

        backend.openTable("../secret");
        QTRY_VERIFY(backend.openTableName() == QString("../secret") && !backend.columns().isEmpty());
        backend.saveResult("json", "Save JSON");
        QCOMPARE(QFileInfo(picker.suggested.toLocalFile()).fileName(), QString("secret.json"));
        QCOMPARE(QFileInfo(picker.suggested.toLocalFile()).absolutePath(), QDir::homePath());
    }

    void mssqlBrowseParsesDelimitedRows() {
        QTemporaryDir dir;
        const QString sep(QChar(0x1f));
        script(dir.path(), "sqlcmd",
               "printf 'title" + sep + "year\\n-----" + sep + "----\\nRashomon" + sep + "1950\\n'\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("mssql", server.serverPort(), {"sqlcmd"}, "mssql-tools", true)}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        backend.openTable("films");
        QTRY_COMPARE(backend.columns(), QStringList({"title", "year"}));
        QCOMPARE(backend.rows().at(0).toStringList(), QStringList({"Rashomon", "1950"}));
        QVERIFY(backend.schemaColumns().isEmpty());
    }

    void redisOpenTableGetsTheKey() {
        QTemporaryDir dir;
        const QString stdin = dir.filePath("stdin");
        // --scan is the catalog. It must not wait on stdin, or the listing never finishes.
        script(dir.path(), "redis-cli",
               "case \"$*\" in\n"
               "  *--scan*) printf 'films\\n' ;;\n"
               "  *) cat > '" + stdin + "'\nprintf 'value\\n' ;;\n"
               "esac\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("redis", server.serverPort(), {"redis-cli"}, "valkey")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        QTRY_VERIFY(backend.tablesLoaded());
        backend.openTable("films");
        QTRY_COMPARE(backend.resultText(), QString("value\n"));
        QCOMPARE(backend.openTableName(), QString("films"));
        QVERIFY(backend.schemaColumns().isEmpty());
        QVERIFY(backend.schemaIndexes().isEmpty());
        QVERIFY(backend.schemaKeys().isEmpty());
        QFile in(stdin);
        QVERIFY(in.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(in.readAll()), QString("GET films\n"));
    }

    void typedQueryIsNotTheOpenTable() {
        QTemporaryDir dir;
        script(dir.path(), "psql",
               "case \"$*\" in\n"
               "  *EXPLAIN*) printf 'Seq Scan on films\\n' ;;\n"
               "  *) printf 'title\\nRashomon\\n' ;;\n"
               "esac\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());

        // With no table open there is no query for a sort or a filter to rewrite.
        backend.toggleSort("title", false);
        backend.setFilter("rash");
        QVERIFY(backend.sortColumns().isEmpty());
        QCOMPARE(backend.filter(), QString());

        backend.openTable("films");
        QTRY_VERIFY(!backend.running());
        backend.toggleSort("title", false);
        QCOMPARE(backend.sortColumns(), QStringList({"title"}));
        QTRY_VERIFY(!backend.running());

        // Running the table's own query again keeps it open.
        backend.run(backend.tableQuery());
        QCOMPARE(backend.openTableName(), QString("films"));
        QTRY_VERIFY(!backend.running());

        backend.explain("SELECT 1");
        QTRY_VERIFY(backend.explainText().contains("Seq Scan"));

        // The user's own query closes the table, with its sort and its pager,
        // and the plan of the query before it goes too.
        backend.run("SELECT title FROM films WHERE year < 1960");
        QCOMPARE(backend.openTableName(), QString());
        QCOMPARE(backend.tableQuery(), QString());
        QVERIFY(backend.sortColumns().isEmpty());
        QCOMPARE(backend.explainText(), QString());
        QTRY_COMPARE(backend.rows().size(), 1);
    }

    void recheckKeepsWhatIsOnScreen() {
        QTemporaryDir dir;
        script(dir.path(), "psql", "printf 'films\\n'\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        QTRY_VERIFY(backend.selectedReady());
        QTRY_COMPARE(backend.tables(), QStringList({"films"}));

        // Coming back to the window asks again, and nothing blinks: the
        // database stays ready and its tables stay listed while it does.
        QSignalSpy info(&backend, &Backend::selectionInfoChanged);
        QSignalSpy tables(&backend, &Backend::tablesChanged);
        backend.recheck();
        QVERIFY(backend.selectedReady());
        QCOMPARE(backend.tables(), QStringList({"films"}));
        QTest::qWait(700);
        QVERIFY(backend.selectedReady());
        QCOMPARE(info.count(), 0);
        QCOMPARE(tables.count(), 0);

        // And it still notices a database that has stopped.
        server.close();
        backend.recheck();
        QTRY_VERIFY(!backend.selectedReady());
        QTRY_VERIFY(backend.tables().isEmpty());
    }

    void mouseSortsPicksAndScrollsAWideTable() {
        // Fourteen long columns: wider than any window, so the grid must scroll.
        QStringList names;
        QStringList schema;
        for (int i = 1; i <= 14; ++i) {
            names << QString("c%1").arg(i, 2, 10, QChar('0'));
            schema << names.last() + "<|>text<|>NO";
        }
        QStringList csv{names.join(',')};
        for (int r = 1; r <= 3; ++r) {
            QStringList cells;
            for (int i = 1; i <= 14; ++i)
                cells << QString("row %1 value number %2 padded").arg(r).arg(i);
            csv << cells.join(',');
        }
        QTemporaryDir dir;
        script(dir.path(), "psql",
               "case \"$*\" in\n"
               "  *information_schema.columns*) printf '" + schema.join("\\n") + "\\n' ;;\n"
               "  *pg_catalog.pg_index*|*pg_catalog.pg_constraint*) ;;\n"
               "  *'COUNT(*)'*) printf '3\\n' ;;\n"
               "  *pg_catalog.pg_class*) printf 'wide\\n' ;;\n"
               "  *) printf '" + csv.join("\\n") + "\\n' ;;\n"
               "esac\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend({database("postgres", server.serverPort(), {"psql"}, "postgresql-libs")}, dir.path());
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QTRY_COMPARE(backend.tables(), QStringList({"wide"}));
        const auto click = [&](QQuickItem *target, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
            const QPointF middle = target->mapToScene(QPointF(qMin(target->width() / 2, 40.0), target->height() / 2));
            QTest::mouseClick(window, Qt::LeftButton, modifiers, middle.toPoint());
        };

        // A click on its name in the side list opens the table.
        QQuickItem *tables = item(window->contentItem(), "tables");
        QVERIFY(tables);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, tables->mapToScene(QPointF(30, 12)).toPoint());
        QTRY_COMPARE(backend.openTableName(), QString("wide"));
        QTRY_COMPARE(backend.rows().size(), 3);
        QTRY_COMPARE(backend.schemaColumns().size(), 14);
        QTRY_VERIFY(!backend.running());

        // The grid is wider than what shows it, and scrolling brings the last
        // column, which started off the edge, into view.
        QQuickItem *grid = item(window->contentItem(), "grid");
        QVERIFY(grid);
        QTRY_VERIFY(grid->property("contentWidth").toReal() > grid->width() * 2);
        QQuickItem *last = item(window->contentItem(), "column-c14");
        QVERIFY(last);
        QTRY_VERIFY(last->mapToItem(grid, QPointF(0, 0)).x() > grid->width());
        grid->setProperty("contentX", grid->property("contentWidth").toReal() - grid->width());
        QTRY_VERIFY(last->mapToItem(grid, QPointF(last->width(), 0)).x() <= grid->width() + 1);
        grid->setProperty("contentX", 0);

        // A click on a column sorts by it, a second turns it around, and
        // Shift adds a column to the sort.
        QQuickItem *first = item(window->contentItem(), "column-c01");
        QVERIFY(first);
        click(first);
        QTRY_COMPARE(backend.sortColumns(), QStringList({"c01"}));
        QCOMPARE(backend.sortAscending().value(0).toBool(), true);
        QVERIFY(backend.tableQuery().contains("ORDER BY \"c01\" ASC"));
        QTRY_VERIFY(!backend.running());
        first = item(window->contentItem(), "column-c01");
        click(first);
        QTRY_COMPARE(backend.sortAscending().value(0).toBool(), false);
        QTRY_VERIFY(!backend.running());
        click(item(window->contentItem(), "column-c02"), Qt::ShiftModifier);
        QTRY_COMPARE(backend.sortColumns(), QStringList({"c01", "c02"}));
        QVERIFY(backend.tableQuery().contains("ORDER BY \"c01\" DESC, \"c02\" ASC"));
        QTRY_VERIFY(!backend.running());
        QTRY_COMPARE(backend.rows().size(), 3);

        // A click on a row opens it field by field, and Ctrl+Shift+C copies it.
        QQuickItem *inspector = item(window->contentItem(), "inspector");
        QVERIFY(inspector);
        QVERIFY(!inspector->isVisible());
        QTRY_VERIFY(item(window->contentItem(), "row-1"));
        click(item(window->contentItem(), "row-1"));
        QTRY_COMPARE(window->property("pickedRow").toInt(), 1);
        QTRY_VERIFY(inspector->isVisible());
        QVERIFY(shows(inspector, "row 2 value number 14 padded"));
        QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(QGuiApplication::clipboard()->text().startsWith("row 2 value number 1 padded,"));
        click(item(window->contentItem(), "row-1"));
        QTRY_VERIFY(!inspector->isVisible());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void demoOpenTableDoesNotStartAClient() {
        struct Guard {
            Guard() { qputenv("ROWS_DEMO", "1"); }
            ~Guard() { qunsetenv("ROWS_DEMO"); }
        } guard;
        Backend backend;
        QCOMPARE(backend.rows().size(), 12);
        QCOMPARE(backend.columns(), QStringList({"id", "title", "year", "director", "minutes"}));
        backend.openTable(QStringLiteral("films\"; DROP TABLE films;--"));
        QCOMPARE(backend.openTableName(), QString("films\"; DROP TABLE films;--"));
        QCOMPARE(backend.rows().size(), 12);
        backend.setFilter("reed");
        backend.setPage(4);
        backend.toggleSort("title", false);
        backend.explain();
        QTest::qWait(250);
        QCOMPARE(backend.rows().size(), 12);
        QCOMPARE(backend.columns(), QStringList({"id", "title", "year", "director", "minutes"}));
        QVERIFY(!backend.running());
        QVERIFY(!backend.explaining());
        QCOMPARE(backend.error(), QString());
        backend.copyCell(0, 1);
        QCOMPARE(QGuiApplication::clipboard()->text(), QString("The Third Man"));
    }
};

QTEST_MAIN(RowsTests)
#include "rows_tests.moc"
