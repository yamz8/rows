#include "backend.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QXmlStreamReader>

namespace {

constexpr int kMaxOut = 1024 * 1024;
constexpr int kMaxErr = 64 * 1024;
constexpr int kMaxRows = 2000;

QVector<Database> defaultDatabases() {
    // Ports, users, and passwords are the ones omarchy-install-docker-dbs
    // publishes for local development. They are not the user's secrets.
    Database mysql;
    mysql.id = QStringLiteral("mysql");
    mysql.name = QStringLiteral("MySQL");
    mysql.port = 3306;
    mysql.user = QStringLiteral("root");
    mysql.clients = {QStringLiteral("mysql"), QStringLiteral("mariadb")};
    mysql.package = QStringLiteral("mariadb-clients");
    mysql.example = QStringLiteral("SELECT 1");
    mysql.mysql = true;

    Database postgres;
    postgres.id = QStringLiteral("postgres");
    postgres.name = QStringLiteral("PostgreSQL");
    postgres.port = 5432;
    postgres.user = QStringLiteral("postgres");
    postgres.database = QStringLiteral("postgres");
    postgres.clients = {QStringLiteral("psql")};
    postgres.package = QStringLiteral("postgresql-libs");
    postgres.example = QStringLiteral("SELECT 1");

    Database redis;
    redis.id = QStringLiteral("redis");
    redis.name = QStringLiteral("Redis");
    redis.port = 6379;
    redis.clients = {QStringLiteral("redis-cli")};
    // Arch's valkey package ships redis-cli, speaking the same protocol.
    redis.package = QStringLiteral("valkey");
    redis.example = QStringLiteral("PING");

    Database mongodb;
    mongodb.id = QStringLiteral("mongodb");
    mongodb.name = QStringLiteral("MongoDB");
    mongodb.port = 27017;
    mongodb.user = QStringLiteral("admin");
    mongodb.password = QStringLiteral("admin123");
    mongodb.database = QStringLiteral("admin");
    mongodb.clients = {QStringLiteral("mongosh")};
    mongodb.package = QStringLiteral("mongosh-bin");
    mongodb.aur = true;
    mongodb.example = QStringLiteral("db.runCommand({ ping: 1 })");

    Database mariadb;
    mariadb.id = QStringLiteral("mariadb");
    mariadb.name = QStringLiteral("MariaDB");
    mariadb.port = 3306;
    mariadb.user = QStringLiteral("root");
    mariadb.clients = {QStringLiteral("mariadb"), QStringLiteral("mysql")};
    mariadb.package = QStringLiteral("mariadb-clients");
    mariadb.example = QStringLiteral("SELECT 1");
    mariadb.mysql = true;

    Database mssql;
    mssql.id = QStringLiteral("mssql");
    mssql.name = QStringLiteral("MSSQL");
    mssql.port = 1433;
    mssql.user = QStringLiteral("sa");
    mssql.password = QStringLiteral("@dmin123");
    mssql.database = QStringLiteral("master");
    mssql.clients = {QStringLiteral("sqlcmd")};
    mssql.package = QStringLiteral("mssql-tools");
    mssql.aur = true;
    mssql.example = QStringLiteral("SELECT 1");

    return {mysql, postgres, redis, mongodb, mariadb, mssql};
}

// The server version in a MySQL protocol handshake, or empty when the bytes
// are not one yet. MariaDB's version string contains "MariaDB"; MySQL's does not.
QString mysqlGreeting(const QByteArray &buf) {
    if (buf.size() < 6)
        return {};
    if (static_cast<unsigned char>(buf[4]) != 0x0a)
        return {};
    const int end = buf.indexOf('\0', 5);
    if (end < 0)
        return {};
    return QString::fromUtf8(buf.mid(5, end - 5));
}

bool commandTag(const QString &text) {
    const QString line = text.trimmed();
    if (line.isEmpty() || line.contains(QLatin1Char('\n')) || line.contains(QLatin1Char(',')))
        return false;
    static const QRegularExpression tag(
        QStringLiteral("^(INSERT|UPDATE|DELETE|SELECT|CREATE|DROP|ALTER|SET|BEGIN|COMMIT|ROLLBACK|TRUNCATE|"
                       "COMMENT|GRANT|REVOKE|COPY|DO|CALL|ANALYZE|VACUUM|EXPLAIN|START|SAVEPOINT|RELEASE|"
                       "PREPARE|DEALLOCATE|DISCARD|LOCK|LISTEN|UNLISTEN|NOTIFY|LOAD|REASSIGN|REFRESH|"
                       "REINDEX|RESET|CLUSTER|CHECKPOINT|SHOW)\\b"));
    return tag.match(line).hasMatch();
}

// A QStringList buried in a QVariant does not arrive in QML as a list.
QVariant rowVariant(const QStringList &cells) {
    QVariantList list;
    for (const QString &cell : cells)
        list << cell;
    return list;
}

QList<QStringList> splitCsv(const QString &text) {
    QList<QStringList> rows;
    QStringList row;
    QString field;
    bool quotes = false;
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (quotes) {
            if (c == QLatin1Char('"')) {
                if (i + 1 < text.size() && text.at(i + 1) == QLatin1Char('"')) {
                    field += QLatin1Char('"');
                    ++i;
                } else {
                    quotes = false;
                }
            } else {
                field += c;
            }
        } else if (c == QLatin1Char('"')) {
            quotes = true;
        } else if (c == QLatin1Char(',')) {
            row << field;
            field.clear();
        } else if (c == QLatin1Char('\n')) {
            row << field;
            field.clear();
            rows << row;
            row.clear();
        } else if (c != QLatin1Char('\r')) {
            field += c;
        }
    }
    if (!field.isEmpty() || !row.isEmpty()) {
        row << field;
        rows << row;
    }
    while (!rows.isEmpty() && rows.last().size() == 1 && rows.last().first().isEmpty())
        rows.removeLast();
    return rows;
}

} // namespace

Backend::Backend(QObject *parent) : QAbstractListModel(parent) {
    setup(defaultDatabases(), {}, qEnvironmentVariableIsSet("ROWS_DEMO"));
}

Backend::Backend(const QVector<Database> &databases, const QString &clientDirectory, QObject *parent)
    : QAbstractListModel(parent) {
    setup(databases, clientDirectory, false);
}

void Backend::setup(const QVector<Database> &databases, const QString &clientDirectory, bool demo) {
    m_clientDirectory = clientDirectory;
    m_demo = demo;
    for (const Database &database : databases) {
        Slot slot;
        slot.spec = database;
        m_slots.append(slot);
    }
    for (int i = 0; i < m_slots.size(); ++i)
        rebuild(i);

    m_limit.setSingleShot(true);
    m_limit.setInterval(30000);
    connect(&m_limit, &QTimer::timeout, this, [this] {
        m_stop = Stop::TimedOut;
        if (m_process)
            m_process->kill();
    });
    if (auto *app = QCoreApplication::instance())
        connect(app, &QCoreApplication::aboutToQuit, this, &Backend::cancel);

    // A query is not work that has to finish after the window closes: leaving
    // the client running would outlive the question the user asked.
    if (m_demo)
        showDemo();
    else
        refresh();
}

Backend::~Backend() {
    ++m_generation;
    m_limit.stop();
    if (m_process && m_process->state() != QProcess::NotRunning) {
        m_process->kill();
        m_process->waitForFinished(200);
    }
    if (m_catalog && m_catalog->state() != QProcess::NotRunning) {
        m_catalog->kill();
        m_catalog->waitForFinished(200);
    }
    for (Slot &slot : m_slots)
        stopProbe(slot);
}

int Backend::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : m_slots.size();
}

QVariant Backend::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_slots.size())
        return {};
    const Slot &slot = m_slots.at(index.row());
    switch (role) {
    case EngineIdRole:
        return slot.spec.id;
    case NameRole:
        return slot.spec.name;
    case PortRole:
        return slot.spec.port;
    case StatusRole:
        switch (slot.availability) {
        case Availability::Checking:
            return QStringLiteral("checking");
        case Availability::Missing:
            return QStringLiteral("missing");
        case Availability::Down:
            return QStringLiteral("down");
        case Availability::Other:
            return QStringLiteral("other");
        case Availability::Ready:
            return QStringLiteral("ready");
        }
        break;
    case ShortRole:
        return slot.shortText;
    case DetailRole:
        return slot.detail;
    case ReadyRole:
        return slot.ready;
    case ExampleRole:
        return slot.spec.example;
    default:
        break;
    }
    return {};
}

QHash<int, QByteArray> Backend::roleNames() const {
    return {{EngineIdRole, "engineId"}, {NameRole, "name"},         {PortRole, "port"},
            {StatusRole, "status"},     {ShortRole, "shortStatus"}, {DetailRole, "detail"},
            {ReadyRole, "ready"},       {ExampleRole, "example"}};
}

void Backend::setSelected(int index) {
    if (index < 0 || index >= m_slots.size() || index == m_selected)
        return;
    m_selected = index;
    emit selectedChanged();
    emit selectionInfoChanged();
    loadCatalog();
}

const Backend::Slot &Backend::current() const {
    return m_slots.at(qBound(0, m_selected, m_slots.size() - 1));
}

QString Backend::selectedId() const {
    return m_slots.isEmpty() ? QString() : current().spec.id;
}

QString Backend::selectedName() const {
    return m_slots.isEmpty() ? QString() : current().spec.name;
}

QString Backend::selectedDetail() const {
    return m_slots.isEmpty() ? QString() : current().detail;
}

QString Backend::selectedStatus() const {
    return data(index(m_selected), StatusRole).toString();
}

bool Backend::selectedReady() const {
    return !m_slots.isEmpty() && current().ready;
}

QString Backend::selectedExample() const {
    return m_slots.isEmpty() ? QString() : current().spec.example;
}

QString Backend::selectedShort() const {
    return m_slots.isEmpty() ? QString() : current().shortText;
}

int Backend::selectedPort() const {
    return m_slots.isEmpty() ? 0 : current().spec.port;
}

QString Backend::selectedUser() const {
    return m_slots.isEmpty() ? QString() : current().spec.user;
}

QString Backend::selectedKind() const {
    const QString id = selectedId();
    if (id == QLatin1String("redis"))
        return QStringLiteral("keys");
    if (id == QLatin1String("mongodb"))
        return QStringLiteral("collections");
    return QStringLiteral("tables");
}

QString Backend::previewQuery(const QString &name) const {
    QString safe = name;
    safe.remove(QLatin1Char('"'));
    safe.remove(QLatin1Char('`'));
    safe.remove(QLatin1Char('['));
    safe.remove(QLatin1Char(']'));
    safe.remove(QLatin1Char(';'));
    safe = safe.trimmed();
    if (safe.isEmpty())
        return {};
    const QString id = selectedId();
    if (id == QLatin1String("mysql") || id == QLatin1String("mariadb"))
        return QStringLiteral("SELECT * FROM `%1` LIMIT 100").arg(safe);
    if (id == QLatin1String("mssql"))
        return QStringLiteral("SELECT TOP 100 * FROM [%1]").arg(safe);
    if (id == QLatin1String("redis"))
        return QStringLiteral("GET %1").arg(safe);
    if (id == QLatin1String("mongodb"))
        return QStringLiteral("db.getCollection(\"%1\").find().limit(100)").arg(safe);
    return QStringLiteral("SELECT * FROM \"%1\" LIMIT 100").arg(safe);
}

void Backend::refresh() {
    if (m_demo)
        return;
    ++m_generation;
    ++m_catalogGeneration;
    m_tables.clear();
    m_tablesLoaded = false;
    emit tablesChanged();
    for (int i = 0; i < m_slots.size(); ++i) {
        m_slots[i].availability = Availability::Checking;
        m_slots[i].ready = false;
        rebuild(i);
        notifyRow(i);
        probe(i);
    }
}

void Backend::stopProbe(Slot &slot) {
    if (slot.timer) {
        slot.timer->disconnect();
        slot.timer->stop();
        slot.timer->deleteLater();
        slot.timer = nullptr;
    }
    if (slot.socket) {
        slot.socket->disconnect();
        slot.socket->abort();
        slot.socket->deleteLater();
        slot.socket = nullptr;
    }
}

void Backend::probe(int index) {
    Slot &slot = m_slots[index];
    stopProbe(slot);
    slot.buffer.clear();
    slot.sawOpen = false;
    slot.probeDone = false;
    slot.clientPath = findClient(slot.spec);
    const int generation = m_generation;

    slot.socket = new QTcpSocket(this);
    slot.timer = new QTimer(this);
    slot.timer->setSingleShot(true);
    connect(slot.socket, &QTcpSocket::connected, this, [this, index, generation] {
        if (generation != m_generation || m_slots[index].probeDone)
            return;
        m_slots[index].sawOpen = true;
        m_slots[index].timer->start(250);
    });
    connect(slot.socket, &QTcpSocket::readyRead, this, [this, index, generation] {
        if (generation != m_generation || m_slots[index].probeDone)
            return;
        m_slots[index].buffer += m_slots[index].socket->readAll();
        const QString version = mysqlGreeting(m_slots[index].buffer);
        if (!version.isEmpty())
            finishProbe(index, generation, true, version);
    });
    connect(slot.socket, &QAbstractSocket::errorOccurred, this, [this, index, generation](QAbstractSocket::SocketError) {
        if (generation != m_generation || m_slots[index].probeDone)
            return;
        finishProbe(index, generation, m_slots[index].sawOpen, mysqlGreeting(m_slots[index].buffer));
    });
    connect(slot.timer, &QTimer::timeout, this, [this, index, generation] {
        if (generation != m_generation || m_slots[index].probeDone)
            return;
        finishProbe(index, generation, m_slots[index].sawOpen, mysqlGreeting(m_slots[index].buffer));
    });
    slot.timer->start(400);
    slot.socket->connectToHost(slot.spec.host, static_cast<quint16>(slot.spec.port));
}

void Backend::finishProbe(int index, int generation, bool open, const QString &version) {
    if (generation != m_generation || index < 0 || index >= m_slots.size() || m_slots[index].probeDone)
        return;
    Slot &slot = m_slots[index];
    slot.probeDone = true;
    if (slot.timer)
        slot.timer->stop();
    if (slot.socket) {
        slot.socket->disconnect();
        slot.socket->abort();
    }
    applyProbe(index, open, version);
}

void Backend::applyProbe(int index, bool open, const QString &version) {
    Slot &slot = m_slots[index];
    if (slot.clientPath.isEmpty())
        slot.availability = Availability::Missing;
    else if (!open)
        slot.availability = Availability::Down;
    else if (slot.spec.mysql && !version.isEmpty()) {
        const bool maria = version.contains(QStringLiteral("mariadb"), Qt::CaseInsensitive);
        slot.availability = (maria == (slot.spec.id == QLatin1String("mariadb"))) ? Availability::Ready
                                                                                  : Availability::Other;
    } else {
        slot.availability = Availability::Ready;
    }
    rebuild(index);
    notifyRow(index);
    if (index == m_selected)
        loadCatalog();
}

void Backend::rebuild(int index) {
    Slot &slot = m_slots[index];
    const Database &database = slot.spec;
    switch (slot.availability) {
    case Availability::Checking:
        slot.shortText = tr("Checking");
        slot.detail = tr("Checking...");
        slot.ready = false;
        break;
    case Availability::Missing:
        slot.shortText = tr("No client");
        slot.detail = database.aur
                          ? tr("%1 is not installed. Install it with omarchy pkg aur add %2.")
                                .arg(database.clients.first(), database.package)
                          : tr("%1 is not installed. Install it with omarchy pkg add %2.")
                                .arg(database.clients.first(), database.package);
        slot.ready = false;
        break;
    case Availability::Down:
        slot.shortText = tr("Not running");
        slot.detail = tr("Not running. Start it from Install > Development > Docker DB.");
        slot.ready = false;
        break;
    case Availability::Other: {
        const QString other = database.id == QLatin1String("mysql") ? QStringLiteral("MariaDB")
                                                                    : QStringLiteral("MySQL");
        slot.shortText = tr("Wrong engine");
        slot.detail = tr("Port %1 is answering as %2, not %3.")
                          .arg(QString::number(database.port), other, database.name);
        slot.ready = false;
        break;
    }
    case Availability::Ready:
        slot.shortText = tr("Ready");
        slot.detail = tr("Ready on 127.0.0.1:%1").arg(database.port);
        slot.ready = true;
        break;
    }
}

void Backend::notifyRow(int index) {
    const QModelIndex row = this->index(index);
    emit dataChanged(row, row);
    if (index == m_selected)
        emit selectionInfoChanged();
}

QString Backend::findClient(const Database &database) const {
    for (const QString &name : database.clients) {
        const QString found = m_clientDirectory.isEmpty()
                                  ? QStandardPaths::findExecutable(name)
                                  : QStandardPaths::findExecutable(name, {m_clientDirectory});
        if (!found.isEmpty())
            return found;
    }
    // mssql-tools often lands in /opt rather than on PATH. A test's client
    // directory is the only place that test may run a program from.
    if (m_clientDirectory.isEmpty() && database.id == QLatin1String("mssql")) {
        for (const QString &path : {QStringLiteral("/opt/mssql-tools18/bin/sqlcmd"),
                                    QStringLiteral("/opt/mssql-tools/bin/sqlcmd")})
            if (QFileInfo(path).isExecutable())
                return path;
    }
    return {};
}

void Backend::retranslate() {
    for (int i = 0; i < m_slots.size(); ++i)
        rebuild(i);
    if (!m_slots.isEmpty())
        emit dataChanged(index(0), index(m_slots.size() - 1));
    emit selectionInfoChanged();
    if (m_notice == Notice::None || m_notice == Notice::Client)
        return;
    const QString next = noticeText();
    if (next == m_error)
        return;
    m_error = next;
    emit resultChanged();
}

QString Backend::noticeText() const {
    switch (m_notice) {
    case Notice::Empty:
        return tr("The query is empty.");
    case Notice::Cancelled:
        return tr("Cancelled.");
    case Notice::Timeout:
        return tr("The query took too long.");
    case Notice::FailedStart:
        return tr("%1 could not be started.").arg(m_failedName);
    case Notice::Failed:
        return tr("%1 failed.").arg(m_failedName);
    case Notice::Status:
        return m_noticeIndex >= 0 && m_noticeIndex < m_slots.size() ? m_slots.at(m_noticeIndex).detail : m_clientText;
    case Notice::Client:
        return m_clientText;
    case Notice::None:
        break;
    }
    return {};
}

void Backend::setNotice(Notice notice, const QString &text) {
    m_notice = notice;
    m_clientText = text;
    m_noticeIndex = m_selected;
    m_error = noticeText();
    m_columns.clear();
    m_rows.clear();
    m_resultText.clear();
    m_done = false;
    emit resultChanged();
}

void Backend::run(const QString &query) {
    if (m_running || m_demo || m_slots.isEmpty())
        return;
    const QString text = query.trimmed();
    m_resultId = current().spec.id;
    m_truncated = false;
    m_done = false;
    m_columns.clear();
    m_rows.clear();
    m_resultText.clear();
    if (text.isEmpty()) {
        setNotice(Notice::Empty);
        return;
    }
    if (current().clientPath.isEmpty() || !current().ready) {
        setNotice(Notice::Status, current().detail);
        return;
    }
    m_error.clear();
    m_notice = Notice::None;
    emit resultChanged();
    startQuery(current(), text);
}

void Backend::startQuery(const Slot &slot, const QString &query) {
    const Database &database = slot.spec;
    QStringList args;
    QByteArray input;
    auto env = QProcessEnvironment::systemEnvironment();
    // A client started in the user's home writes its history there. The scratch
    // directory is empty and thrown away with the process.
    env.insert(QStringLiteral("HOME"), m_scratch.path());
    if (database.id == QLatin1String("postgres")) {
        m_format = Format::Csv;
        args = {QStringLiteral("-X"),
                QStringLiteral("-h"),
                database.host,
                QStringLiteral("-p"),
                QString::number(database.port),
                QStringLiteral("-U"),
                database.user,
                QStringLiteral("-d"),
                database.database,
                QStringLiteral("-w"),
                QStringLiteral("-v"),
                QStringLiteral("ON_ERROR_STOP=1"),
                QStringLiteral("--csv"),
                QStringLiteral("-c"),
                query};
        env.insert(QStringLiteral("PGCONNECT_TIMEOUT"), QStringLiteral("5"));
        env.insert(QStringLiteral("PSQL_HISTORY"), QStringLiteral("/dev/null"));
    } else if (database.id == QLatin1String("mysql") || database.id == QLatin1String("mariadb")) {
        m_format = Format::Xml;
        // The installer allows an empty root password, so the client must not
        // prompt, and the password is not put on the command line.
        args = {QStringLiteral("--protocol=TCP"),
                QStringLiteral("-h"),
                database.host,
                QStringLiteral("-P"),
                QString::number(database.port),
                QStringLiteral("-u"),
                database.user,
                QStringLiteral("--skip-password"),
                QStringLiteral("--connect-timeout=5"),
                QStringLiteral("--xml"),
                QStringLiteral("--batch"),
                QStringLiteral("--default-character-set=utf8mb4"),
                QStringLiteral("-e"),
                query};
        env.insert(QStringLiteral("MYSQL_HISTFILE"), QStringLiteral("/dev/null"));
    } else if (database.id == QLatin1String("redis")) {
        m_format = Format::Text;
        args = {QStringLiteral("-h"), database.host, QStringLiteral("-p"), QString::number(database.port),
                QStringLiteral("--raw"), QStringLiteral("--no-auth-warning")};
        input = query.toUtf8();
        if (!input.endsWith('\n'))
            input.append('\n');
        env.insert(QStringLiteral("REDISCLI_HISTFILE"), QStringLiteral("/dev/null"));
    } else if (database.id == QLatin1String("mongodb")) {
        m_format = Format::Text;
        // mongosh has no password environment variable. This is the installer's
        // published development password, and the command is not logged.
        args = {QStringLiteral("--host"),
                database.host,
                QStringLiteral("--port"),
                QString::number(database.port),
                QStringLiteral("--username"),
                database.user,
                QStringLiteral("--password"),
                database.password,
                QStringLiteral("--authenticationDatabase"),
                database.database,
                QStringLiteral("--quiet"),
                QStringLiteral("--norc"),
                QStringLiteral("--eval"),
                query};
    } else if (database.id == QLatin1String("mssql")) {
        m_format = Format::Text;
        args = {QStringLiteral("-S"),
                database.host + QLatin1Char(',') + QString::number(database.port),
                QStringLiteral("-U"),
                database.user,
                QStringLiteral("-C"),
                QStringLiteral("-d"),
                database.database,
                QStringLiteral("-b"),
                QStringLiteral("-W"),
                QStringLiteral("-Q"),
                query};
        env.insert(QStringLiteral("SQLCMDPASSWORD"), database.password);
    } else {
        setNotice(Notice::Failed, database.clients.value(0));
        return;
    }

    m_stdout.clear();
    m_stderr.clear();
    m_stop = Stop::None;
    m_truncated = false;
    m_failedName = database.clients.first();
    m_process = new QProcess(this);
    m_process->setProgram(slot.clientPath);
    m_process->setArguments(args);
    m_process->setProcessEnvironment(env);
    m_process->setWorkingDirectory(m_scratch.path());
    m_process->setProcessChannelMode(QProcess::SeparateChannels);
    connect(m_process, &QProcess::readyReadStandardOutput, this, &Backend::readOutput);
    connect(m_process, &QProcess::readyReadStandardError, this, &Backend::readErrors);
    connect(m_process, &QProcess::started, this, [this, input] {
        if (!m_process || input.isEmpty())
            return;
        m_process->write(input);
        m_process->closeWriteChannel();
    });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finishQuery(-1, QProcess::CrashExit);
    });
    connect(m_process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus status) { finishQuery(code, status); });
    m_queryOpen = true;
    m_running = true;
    emit runningChanged();
    m_limit.start();
    m_process->start();
}

void Backend::readOutput() {
    if (!m_process || m_stop == Stop::Truncated)
        return;
    m_stdout += m_process->readAllStandardOutput();
    if (m_stdout.size() <= kMaxOut)
        return;
    m_stdout.truncate(kMaxOut);
    m_truncated = true;
    m_stop = Stop::Truncated;
    m_process->kill();
}

void Backend::readErrors() {
    if (!m_process)
        return;
    m_stderr += m_process->readAllStandardError();
    if (m_stderr.size() > kMaxErr)
        m_stderr.truncate(kMaxErr);
}

void Backend::finishQuery(int code, QProcess::ExitStatus status) {
    if (!m_queryOpen)
        return;
    m_queryOpen = false;
    m_limit.stop();
    if (m_process) {
        m_stdout += m_process->readAllStandardOutput();
        m_stderr += m_process->readAllStandardError();
        if (m_stdout.size() > kMaxOut) {
            m_stdout.truncate(kMaxOut);
            m_truncated = true;
        }
    }
    m_running = false;
    const QString out = QString::fromUtf8(m_stdout);
    const QString err = QString::fromUtf8(m_stderr).trimmed();
    const bool failed = code != 0 || status != QProcess::NormalExit;
    // A result we cut short on purpose is still a result. A kill's exit code
    // would otherwise hide the rows already read.
    if (m_stop == Stop::Cancelled) {
        setNotice(Notice::Cancelled);
    } else if (m_stop == Stop::TimedOut) {
        setNotice(Notice::Timeout);
    } else if (failed && m_stop != Stop::Truncated && m_stdout.isEmpty() && code == -1) {
        setNotice(Notice::FailedStart);
    } else if (failed && m_stop != Stop::Truncated) {
        setNotice(Notice::Client, err.isEmpty() ? out.trimmed() : err);
        if (m_error.isEmpty())
            setNotice(Notice::Failed);
    } else if (m_format == Format::Csv) {
        m_error.clear();
        m_notice = Notice::None;
        takeCsv(out);
        emit resultChanged();
    } else if (m_format == Format::Xml) {
        m_error.clear();
        m_notice = Notice::None;
        takeXml(out);
        emit resultChanged();
    } else {
        m_error.clear();
        m_notice = Notice::None;
        takeText(out);
        if (m_resultText.trimmed().isEmpty() && !err.isEmpty())
            setNotice(Notice::Client, err);
        else
            emit resultChanged();
    }
    emit runningChanged();
    if (m_process) {
        m_process->deleteLater();
        m_process = nullptr;
    }
}

void Backend::takeCsv(const QString &text) {
    if (commandTag(text)) {
        m_resultText = text.trimmed();
        return;
    }
    const QList<QStringList> parsed = splitCsv(text);
    if (parsed.isEmpty()) {
        m_done = text.trimmed().isEmpty();
        m_resultText = text;
        return;
    }
    for (int i = 1; i < parsed.size(); ++i) {
        if (parsed.at(i).size() != parsed.first().size()) {
            m_resultText = text;
            return;
        }
    }
    m_columns = parsed.first();
    for (int i = 1; i < parsed.size() && m_rows.size() < kMaxRows; ++i)
        m_rows << rowVariant(parsed.at(i));
    if (parsed.size() - 1 > kMaxRows)
        m_truncated = true;
}

void Backend::takeXml(const QString &text) {
    QXmlStreamReader xml(text);
    QStringList columns;
    QStringList row;
    bool inRow = false;
    bool saw = false;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement() && xml.name() == u"row") {
            inRow = true;
            row.clear();
        } else if (xml.isEndElement() && xml.name() == u"row") {
            if (inRow) {
                if (m_rows.size() < kMaxRows)
                    m_rows << rowVariant(row);
                else
                    m_truncated = true;
                saw = true;
            }
            inRow = false;
        } else if (inRow && xml.isStartElement() && xml.name() == u"field") {
            const QString name = xml.attributes().value(QStringLiteral("name")).toString();
            if (columns.size() == row.size())
                columns << name;
            row << xml.readElementText(QXmlStreamReader::SkipChildElements);
            saw = true;
        }
    }
    if (!saw || xml.hasError()) {
        m_done = text.trimmed().isEmpty() && !xml.hasError();
        m_resultText = text;
        m_columns.clear();
        m_rows.clear();
        return;
    }
    m_columns = columns;
}

void Backend::takeText(const QString &text) {
    m_resultText = text;
    m_done = text.trimmed().isEmpty();
}

void Backend::cancel() {
    if (!m_process || !m_running)
        return;
    m_stop = Stop::Cancelled;
    m_process->kill();
}

void Backend::loadCatalog() {
    ++m_catalogGeneration;
    if (m_catalog) {
        m_catalog->disconnect();
        m_catalog->kill();
        m_catalog->deleteLater();
        m_catalog = nullptr;
    }
    m_tables.clear();
    m_tablesLoaded = false;
    if (m_demo || m_slots.isEmpty() || !current().ready || current().clientPath.isEmpty()) {
        m_tablesLoaded = !m_demo && (m_slots.isEmpty() || !current().ready);
        emit tablesChanged();
        return;
    }

    const Database &database = current().spec;
    const int generation = m_catalogGeneration;
    QStringList args;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("HOME"), m_scratch.path());
    if (database.id == QLatin1String("postgres")) {
        args = {QStringLiteral("-X"),
                QStringLiteral("-h"),
                database.host,
                QStringLiteral("-p"),
                QString::number(database.port),
                QStringLiteral("-U"),
                database.user,
                QStringLiteral("-d"),
                database.database,
                QStringLiteral("-w"),
                QStringLiteral("-t"),
                QStringLiteral("-A"),
                QStringLiteral("-c"),
                QStringLiteral("SELECT c.relname FROM pg_catalog.pg_class c "
                               "JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace "
                               "WHERE c.relkind = 'r' AND n.nspname = 'public' ORDER BY 1")};
        env.insert(QStringLiteral("PGCONNECT_TIMEOUT"), QStringLiteral("5"));
        env.insert(QStringLiteral("PSQL_HISTORY"), QStringLiteral("/dev/null"));
    } else if (database.id == QLatin1String("mysql") || database.id == QLatin1String("mariadb")) {
        args = {QStringLiteral("--protocol=TCP"),
                QStringLiteral("-h"),
                database.host,
                QStringLiteral("-P"),
                QString::number(database.port),
                QStringLiteral("-u"),
                database.user,
                QStringLiteral("--skip-password"),
                QStringLiteral("--connect-timeout=5"),
                QStringLiteral("-N"),
                QStringLiteral("-B"),
                QStringLiteral("-e"),
                QStringLiteral("SELECT table_name FROM information_schema.tables "
                               "WHERE table_schema NOT IN ('mysql','information_schema','performance_schema','sys') "
                               "ORDER BY 1")};
    } else if (database.id == QLatin1String("redis")) {
        args = {QStringLiteral("-h"), database.host, QStringLiteral("-p"), QString::number(database.port),
                QStringLiteral("--scan"), QStringLiteral("--pattern"), QStringLiteral("*")};
    } else if (database.id == QLatin1String("mongodb")) {
        args = {QStringLiteral("--host"),
                database.host,
                QStringLiteral("--port"),
                QString::number(database.port),
                QStringLiteral("--username"),
                database.user,
                QStringLiteral("--password"),
                database.password,
                QStringLiteral("--authenticationDatabase"),
                database.database,
                QStringLiteral("--quiet"),
                QStringLiteral("--norc"),
                QStringLiteral("--eval"),
                QStringLiteral("db.getCollectionNames().forEach(function (n) { print(n) })")};
    } else if (database.id == QLatin1String("mssql")) {
        args = {QStringLiteral("-S"),
                database.host + QLatin1Char(',') + QString::number(database.port),
                QStringLiteral("-U"),
                database.user,
                QStringLiteral("-C"),
                QStringLiteral("-d"),
                database.database,
                QStringLiteral("-h-1"),
                QStringLiteral("-W"),
                QStringLiteral("-Q"),
                QStringLiteral("SET NOCOUNT ON; SELECT name FROM sys.tables ORDER BY name")};
        env.insert(QStringLiteral("SQLCMDPASSWORD"), database.password);
    } else {
        m_tablesLoaded = true;
        emit tablesChanged();
        return;
    }

    m_catalogOut.clear();
    m_catalog = new QProcess(this);
    m_catalog->setProgram(current().clientPath);
    m_catalog->setArguments(args);
    m_catalog->setProcessEnvironment(env);
    m_catalog->setWorkingDirectory(m_scratch.path());
    connect(m_catalog, &QProcess::readyReadStandardOutput, this, [this] {
        if (!m_catalog)
            return;
        m_catalogOut += m_catalog->readAllStandardOutput();
        if (m_catalogOut.size() > 64 * 1024) {
            m_catalogOut.truncate(64 * 1024);
            m_catalog->kill();
        }
    });
    connect(m_catalog, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, generation](int code, QProcess::ExitStatus status) { finishCatalog(generation, code, status); });
    m_catalog->start();
}

void Backend::finishCatalog(int generation, int code, QProcess::ExitStatus status) {
    if (generation != m_catalogGeneration)
        return;
    if (m_catalog)
        m_catalogOut += m_catalog->readAllStandardOutput();
    QStringList names;
    if (code == 0 && status == QProcess::NormalExit) {
        for (const QString &line : QString::fromUtf8(m_catalogOut).split(QLatin1Char('\n'))) {
            const QString name = line.trimmed();
            if (name.isEmpty() || names.contains(name) || names.size() >= 200)
                continue;
            names << name;
        }
    }
    m_tables = names;
    m_tablesLoaded = true;
    emit tablesChanged();
    if (m_catalog) {
        m_catalog->deleteLater();
        m_catalog = nullptr;
    }
}

void Backend::showDemo() {
    // Made-up films, so a screenshot of the app working carries none of the
    // user's own databases. Refresh is ignored while this is showing.
    for (int i = 0; i < m_slots.size(); ++i) {
        m_slots[i].availability = Availability::Ready;
        m_slots[i].clientPath = m_slots[i].spec.clients.value(0);
        rebuild(i);
    }
    m_selected = 1;
    m_resultId = QStringLiteral("postgres");
    m_columns = {QStringLiteral("title"), QStringLiteral("year"), QStringLiteral("director")};
    m_rows = {rowVariant({QStringLiteral("The Third Man"), QStringLiteral("1949"), QStringLiteral("Carol Reed")}),
              rowVariant({QStringLiteral("Rashomon"), QStringLiteral("1950"), QStringLiteral("Akira Kurosawa")}),
              rowVariant({QStringLiteral("PlayTime"), QStringLiteral("1967"), QStringLiteral("Jacques Tati")})};
    m_draft = QStringLiteral("SELECT title, year, director FROM films");
    m_tables = {QStringLiteral("films")};
    m_tablesLoaded = true;
    emit resultChanged();
    emit tablesChanged();
}
