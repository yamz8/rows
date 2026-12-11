#include "backend.h"

#include "portalfilepicker.h"
#include "resultwriter.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QXmlStreamReader>

#include <limits>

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

// A value inside a SQL string. MySQL still treats backslash as an escape in
// literals, so a filter or table name must not be able to end the string.
QString sqlString(const QString &engine, const QString &value) {
    QString out;
    out += QLatin1Char('\'');
    for (const QChar c : value) {
        if (c == QLatin1Char('\''))
            out += QStringLiteral("''");
        else if (c == QLatin1Char('\\') && (engine == QLatin1String("mysql") || engine == QLatin1String("mariadb")))
            out += QStringLiteral("\\\\");
        else
            out += c;
    }
    out += QLatin1Char('\'');
    return out;
}

// Quotes an identifier so a table or column name is one token. Stripping the
// punctuation, as previewQuery does, would turn the name into different SQL.
QString quoteIdent(const QString &engine, const QString &name) {
    if (engine == QLatin1String("mysql") || engine == QLatin1String("mariadb")) {
        QString escaped = name;
        escaped.replace(QLatin1Char('`'), QStringLiteral("``"));
        return QLatin1Char('`') + escaped + QLatin1Char('`');
    }
    if (engine == QLatin1String("mssql")) {
        QString escaped = name;
        escaped.replace(QLatin1Char(']'), QStringLiteral("]]"));
        return QLatin1Char('[') + escaped + QLatin1Char(']');
    }
    QString escaped = name;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

// LIKE wildcards and the escape character itself, then quotes. The leading and
// trailing percent signs are the ones we add, not the user's.
QString likeLiteral(const QString &engine, const QString &filter) {
    QString body;
    for (const QChar c : filter) {
        if (c == QLatin1Char('!') || c == QLatin1Char('%') || c == QLatin1Char('_'))
            body += QLatin1Char('!');
        if (c == QLatin1Char('\''))
            body += QStringLiteral("''");
        else if (c == QLatin1Char('\\') && (engine == QLatin1String("mysql") || engine == QLatin1String("mariadb")))
            body += QStringLiteral("\\\\");
        else
            body += c;
    }
    return QStringLiteral("'%") + body + QStringLiteral("%'");
}

bool textish(const QString &type) {
    const QString t = type.trimmed().toLower();
    if (t.isEmpty())
        return false;
    if (t == QLatin1String("name") || t == QLatin1String("citext") || t == QLatin1String("enum")
        || t == QLatin1String("set") || t == QLatin1String("string") || t == QLatin1String("uuid")
        || t == QLatin1String("json") || t == QLatin1String("jsonb") || t == QLatin1String("xml"))
        return true;
    return t.contains(QLatin1String("char")) || t.contains(QLatin1String("text")) || t.contains(QLatin1String("clob"))
           || t.contains(QLatin1String("json")) || t.contains(QLatin1String("xml"));
}

bool truthy(const QString &value) {
    const QString t = value.trimmed();
    return t.compare(QLatin1String("yes"), Qt::CaseInsensitive) == 0 || t == QLatin1String("1")
           || t.compare(QLatin1String("t"), Qt::CaseInsensitive) == 0
           || t.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0;
}

// Side queries print one row per line with this between fields, so a value that
// contains a comma or a quote still splits the same way on every client.
constexpr auto kFieldSep = "<|>";

QList<QStringList> splitSep(const QString &text) {
    QList<QStringList> rows;
    for (QString line : text.split(QLatin1Char('\n'))) {
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);
        line = line.trimmed();
        if (line.isEmpty() || !line.contains(QLatin1String(kFieldSep)))
            continue;
        if (line.startsWith(QLatin1Char('(')) && line.contains(QLatin1String("rows affected")))
            continue;
        QStringList fields = line.split(QLatin1String(kFieldSep));
        for (QString &field : fields)
            field = field.trimmed();
        rows << fields;
    }
    return rows;
}

QString joinedFields(const QString &engine, const QStringList &parts) {
    if (engine == QLatin1String("postgres")) {
        QStringList bits;
        for (int i = 0; i < parts.size(); ++i) {
            if (i)
                bits << QStringLiteral("'") + QLatin1String(kFieldSep) + QLatin1Char('\'');
            bits << parts.at(i);
        }
        return bits.join(QStringLiteral(" || "));
    }
    QStringList bits;
    for (int i = 0; i < parts.size(); ++i) {
        if (i)
            bits << QStringLiteral("'") + QLatin1String(kFieldSep) + QLatin1Char('\'');
        bits << parts.at(i);
    }
    return QStringLiteral("CONCAT(") + bits.join(QStringLiteral(", ")) + QLatin1Char(')');
}

int parseCount(const QString &text) {
    for (QString line : text.split(QLatin1Char('\n'))) {
        line = line.trimmed();
        if (line.isEmpty())
            continue;
        bool ok = false;
        const qlonglong value = line.toLongLong(&ok);
        if (!ok || value < 0)
            continue;
        return value > std::numeric_limits<int>::max() ? std::numeric_limits<int>::max() : static_cast<int>(value);
    }
    return -1;
}

bool dashLine(const QStringList &fields) {
    if (fields.isEmpty())
        return false;
    for (const QString &field : fields) {
        if (field.isEmpty())
            return false;
        for (const QChar c : field)
            if (c != QLatin1Char('-') && c != QLatin1Char(' '))
                return false;
    }
    return true;
}

QString csvField(const QString &value) {
    if (!value.contains(QLatin1Char(',')) && !value.contains(QLatin1Char('"')) && !value.contains(QLatin1Char('\n'))
        && !value.contains(QLatin1Char('\r')))
        return value;
    QString escaped = value;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

bool dollarTag(const QString &tag) {
    if (tag.size() < 2 || tag.front() != QLatin1Char('$') || tag.back() != QLatin1Char('$'))
        return false;
    if (tag.size() == 2)
        return true;
    if (!tag.at(1).isLetter() && tag.at(1) != QLatin1Char('_'))
        return false;
    for (int i = 2; i < tag.size() - 1; ++i)
        if (!tag.at(i).isLetterOrNumber() && tag.at(i) != QLatin1Char('_'))
            return false;
    return true;
}

// The statement EXPLAIN will see. Anything after the first semicolon would be
// a second command, and the client would run it.
QString firstStatement(const QString &query) {
    const QString text = query.trimmed();
    bool inSingle = false;
    bool inDouble = false;
    bool inBacktick = false;
    QString dollar;
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (!dollar.isEmpty()) {
            if (text.mid(i, dollar.size()) == dollar) {
                i += dollar.size() - 1;
                dollar.clear();
            }
            continue;
        }
        if (inSingle) {
            if (c == QLatin1Char('\'') && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('\''))
                ++i;
            else if (c == QLatin1Char('\''))
                inSingle = false;
            continue;
        }
        if (inDouble) {
            if (c == QLatin1Char('"') && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('"'))
                ++i;
            else if (c == QLatin1Char('"'))
                inDouble = false;
            continue;
        }
        if (inBacktick) {
            if (c == QLatin1Char('`') && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('`'))
                ++i;
            else if (c == QLatin1Char('`'))
                inBacktick = false;
            continue;
        }
        if (c == QLatin1Char('-') && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('-')) {
            const int nl = text.indexOf(QLatin1Char('\n'), i);
            if (nl < 0)
                return text.trimmed();
            i = nl;
            continue;
        }
        if (c == QLatin1Char('/') && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('*')) {
            const int end = text.indexOf(QStringLiteral("*/"), i + 2);
            if (end < 0)
                return text.trimmed();
            i = end + 1;
            continue;
        }
        if (c == QLatin1Char('\'')) {
            inSingle = true;
            continue;
        }
        if (c == QLatin1Char('"')) {
            inDouble = true;
            continue;
        }
        if (c == QLatin1Char('`')) {
            inBacktick = true;
            continue;
        }
        if (c == QLatin1Char('$')) {
            const int next = text.indexOf(QLatin1Char('$'), i + 1);
            if (next > i) {
                const QString tag = text.mid(i, next - i + 1);
                if (dollarTag(tag)) {
                    dollar = tag;
                    i = next;
                    continue;
                }
            }
        }
        if (c == QLatin1Char(';'))
            return text.left(i).trimmed();
    }
    return text.trimmed();
}

QVariantList groupIndexes(const QList<QStringList> &rows) {
    QVariantList indexes;
    for (const QStringList &row : rows) {
        if (row.size() < 3 || row.at(0).isEmpty())
            continue;
        const QString name = row.at(0);
        const bool unique = truthy(row.at(1));
        const QString column = row.at(2);
        if (!indexes.isEmpty()) {
            QVariantMap last = indexes.last().toMap();
            if (last.value(QStringLiteral("name")).toString() == name) {
                QVariantList columns = last.value(QStringLiteral("columns")).toList();
                columns << column;
                last.insert(QStringLiteral("columns"), columns);
                indexes.last() = last;
                continue;
            }
        }
        QVariantMap index;
        index.insert(QStringLiteral("name"), name);
        index.insert(QStringLiteral("unique"), unique);
        index.insert(QStringLiteral("columns"), QVariantList{column});
        indexes << index;
    }
    return indexes;
}

bool explainEngine(const QString &id) {
    return id == QLatin1String("postgres") || id == QLatin1String("mysql") || id == QLatin1String("mariadb");
}

bool sqlEngine(const QString &id) {
    return explainEngine(id) || id == QLatin1String("mssql");
}

QString schemaNotIn() {
    return QStringLiteral("('mysql','information_schema','performance_schema','sys')");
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
    return rows;
}

QString ended(const QString &body) {
    if (body.isEmpty() || body.endsWith(QLatin1Char('\n')))
        return body;
    return body + QLatin1Char('\n');
}

// A table name is a suggestion, not a path. Quotes, slashes and spaces cannot
// walk the save dialog out of the home directory.
QString saveFileName(const QString &table, bool json) {
    QString base = table;
    base.remove(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]")));
    while (base.startsWith(QLatin1Char('.')))
        base.remove(0, 1);
    if (base.isEmpty())
        base = QStringLiteral("result");
    return base + (json ? QStringLiteral(".json") : QStringLiteral(".csv"));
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
    // The SQL depends on the open table and, once types arrive, on the filter.
    connect(this, &Backend::browseChanged, this, [this] { publishTableQuery(); });
    connect(this, &Backend::schemaChanged, this, [this] { publishTableQuery(); });

    // A query is not work that has to finish after the window closes: leaving
    // the client running would outlive the question the user asked.
    if (m_demo)
        showDemo();
    else
        refresh();
}

Backend::~Backend() {
    // Bump every generation before waiting, so a finished signal delivered
    // while we kill a client cannot touch members that are about to go.
    // Replaced queries are no longer in the slots above, but they are still
    // children; destroying a QProcess that has not been reaped warns and can
    // leave the client running after the window is gone.
    ++m_generation;
    ++m_catalogGeneration;
    ++m_queryGeneration;
    ++m_countGeneration;
    ++m_schemaGeneration;
    ++m_explainGeneration;
    m_limit.stop();
    const auto processes = findChildren<QProcess *>(QString(), Qt::FindDirectChildrenOnly);
    for (QProcess *process : processes)
        process->disconnect(this);
    for (QProcess *process : processes)
        if (process->state() != QProcess::NotRunning)
            process->kill();
    for (QProcess *process : processes)
        if (process->state() != QProcess::NotRunning)
            process->waitForFinished(200);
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
    // Whoever asks, the window or a key, it is the user's choice from here on,
    // and a database that comes up later must not take the selection away.
    m_userPicked = true;
    select(index);
}

void Backend::select(int index) {
    if (index < 0 || index >= m_slots.size() || index == m_selected)
        return;
    m_selected = index;
    clearExplain();
    emit selectedChanged();
    emit selectionInfoChanged();
    // The open table belonged to the previous engine. Leaving its name would
    // make the next page change send that engine's SQL to this one.
    resetBrowse();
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
    m_quiet = false;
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

void Backend::recheck() {
    // Coming back to the window asks again without blanking what is on screen:
    // a status or a table list only changes if the answer did.
    if (m_demo)
        return;
    ++m_generation;
    m_quiet = true;
    for (int i = 0; i < m_slots.size(); ++i)
        probe(i);
}

void Backend::clearExplain() {
    ++m_explainGeneration;
    stopProcess(m_explainProc);
    if (m_explainText.isEmpty() && !m_explaining && !m_explainUnavailable)
        return;
    m_explainText.clear();
    m_explaining = false;
    m_explainUnavailable = false;
    emit explainChanged();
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
    const Availability before = slot.availability;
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
    const bool same = m_quiet && before == slot.availability;
    if (!same) {
        rebuild(index);
        notifyRow(index);
    }
    if (index == m_selected)
        loadCatalog(same);
    pickReady();
}

void Backend::pickReady() {
    // Opening on a database that is not running, with one that is two rows
    // down, makes the first thing the user reads an error. Until they choose,
    // the selection goes to the first one that answered.
    if (m_userPicked || m_slots.isEmpty() || current().ready)
        return;
    for (const Slot &slot : m_slots)
        if (!slot.probeDone)
            return;
    for (int i = 0; i < m_slots.size(); ++i) {
        if (m_slots.at(i).ready) {
            select(i);
            return;
        }
    }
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
    if (m_explainUnavailable) {
        const QString next = tr("Explain is only available for SQL.");
        if (next != m_explainText) {
            m_explainText = next;
            emit explainChanged();
        }
    }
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
    // A query the user wrote is not the open table. Leaving the table open
    // would keep its name, its count and its pager over rows that are not its.
    if (!m_openTableName.isEmpty() && text != tableQuery().trimmed())
        resetBrowse();
    clearExplain();
    emit resultChanged();
    m_lastQuery = text;
    startQuery(current(), text);
    m_typed = m_process != nullptr;
}

void retire(QProcess *process);

void Backend::startQuery(const Slot &slot, const QString &query, bool grid) {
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
        // A browse needs a separator the parser can trust. run() stays on the
        // client's own text layout, which the existing tests look at.
        m_format = grid ? Format::Delimited : Format::Text;
        args = {QStringLiteral("-S"),
                database.host + QLatin1Char(',') + QString::number(database.port),
                QStringLiteral("-U"),
                database.user,
                QStringLiteral("-C"),
                QStringLiteral("-d"),
                database.database,
                QStringLiteral("-b"),
                QStringLiteral("-W")};
        if (grid)
            args << QStringLiteral("-s") << QString(QChar(0x1f));
        args << QStringLiteral("-Q") << query;
        env.insert(QStringLiteral("SQLCMDPASSWORD"), database.password);
    } else {
        setNotice(Notice::Failed, database.clients.value(0));
        return;
    }

    // A page change replaces the query in flight. The old client's exit must
    // not land in the grid, and we do not wait for it on this thread.
    const int generation = ++m_queryGeneration;
    m_typed = false;
    if (m_process) {
        retire(m_process);
        m_process = nullptr;
    }
    m_queryOpen = false;
    m_limit.stop();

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
    connect(m_process, &QProcess::readyReadStandardOutput, this, [this, generation] {
        if (generation != m_queryGeneration)
            return;
        readOutput();
    });
    connect(m_process, &QProcess::readyReadStandardError, this, [this, generation] {
        if (generation != m_queryGeneration)
            return;
        readErrors();
    });
    connect(m_process, &QProcess::started, this, [this, generation, input] {
        if (generation != m_queryGeneration || !m_process || input.isEmpty())
            return;
        m_process->write(input);
        m_process->closeWriteChannel();
    });
    connect(m_process, &QProcess::errorOccurred, this, [this, generation](QProcess::ProcessError error) {
        if (generation != m_queryGeneration)
            return;
        if (error == QProcess::FailedToStart)
            finishQuery(-1, QProcess::CrashExit);
    });
    connect(m_process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, generation](int code, QProcess::ExitStatus status) {
                if (generation != m_queryGeneration)
                    return;
                finishQuery(code, status);
            });
    m_queryOpen = true;
    const bool wasRunning = m_running;
    m_running = true;
    if (!wasRunning)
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
        // Replace, don't append: a later page must not keep the previous page's rows.
        m_columns.clear();
        m_rows.clear();
        m_resultText.clear();
        takeCsv(out);
        emit resultChanged();
    } else if (m_format == Format::Xml) {
        m_error.clear();
        m_notice = Notice::None;
        m_columns.clear();
        m_rows.clear();
        m_resultText.clear();
        takeXml(out);
        emit resultChanged();
    } else if (m_format == Format::Delimited) {
        m_error.clear();
        m_notice = Notice::None;
        m_columns.clear();
        m_rows.clear();
        m_resultText.clear();
        takeDelimited(out);
        emit resultChanged();
    } else {
        m_error.clear();
        m_notice = Notice::None;
        m_columns.clear();
        m_rows.clear();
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
    // A statement of the user's that returned no rows is the kind that makes
    // or drops a table, and the list beside it should say so without being asked.
    if (m_typed && m_error.isEmpty() && m_columns.isEmpty() && sqlEngine(selectedId()))
        loadCatalog(true);
    m_typed = false;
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

void Backend::takeDelimited(const QString &text) {
    const QChar sep(0x1f);
    if (!text.contains(sep)) {
        m_resultText = text;
        m_done = text.trimmed().isEmpty();
        return;
    }
    QList<QStringList> parsed;
    for (QString line : text.split(QLatin1Char('\n'))) {
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty())
            continue;
        if (trimmed.startsWith(QLatin1Char('(')) && trimmed.contains(QLatin1String("rows affected")))
            continue;
        QStringList fields = line.split(sep);
        for (QString &field : fields)
            field = field.trimmed();
        parsed << fields;
    }
    if (parsed.isEmpty()) {
        m_resultText = text;
        m_done = true;
        return;
    }
    int start = 1;
    if (parsed.size() >= 2 && dashLine(parsed.at(1)))
        start = 2;
    m_columns = parsed.first();
    for (int i = start; i < parsed.size() && m_rows.size() < kMaxRows; ++i)
        m_rows << rowVariant(parsed.at(i));
    if (parsed.size() - start > kMaxRows)
        m_truncated = true;
}

void Backend::cancel() {
    if (!m_process || !m_running)
        return;
    m_stop = Stop::Cancelled;
    m_process->kill();
}

void Backend::loadCatalog(bool keep) {
    ++m_catalogGeneration;
    stopProcess(m_catalog);
    // keep: the same database is still up, so its list stays on screen until
    // the new one arrives, rather than blinking empty on every focus change.
    keep = keep && m_tablesLoaded;
    if (!keep) {
        m_tables.clear();
        m_tablesLoaded = false;
    }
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
    const bool changed = !m_tablesLoaded || m_tables != names;
    m_tables = names;
    m_tablesLoaded = true;
    if (changed)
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
    m_userPicked = true;
    m_resultId = QStringLiteral("postgres");
    m_columns = {QStringLiteral("id"), QStringLiteral("title"), QStringLiteral("year"), QStringLiteral("director"),
                 QStringLiteral("minutes")};
    m_rows = {rowVariant({QStringLiteral("1"), QStringLiteral("The Third Man"), QStringLiteral("1949"), QStringLiteral("Carol Reed"), QStringLiteral("104")}),
              rowVariant({QStringLiteral("2"), QStringLiteral("Rashomon"), QStringLiteral("1950"), QStringLiteral("Akira Kurosawa"), QStringLiteral("88")}),
              rowVariant({QStringLiteral("3"), QStringLiteral("Tokyo Story"), QStringLiteral("1953"), QStringLiteral("Yasujirō Ozu"), QStringLiteral("136")}),
              rowVariant({QStringLiteral("4"), QStringLiteral("Rear Window"), QStringLiteral("1954"), QStringLiteral("Alfred Hitchcock"), QStringLiteral("112")}),
              rowVariant({QStringLiteral("5"), QStringLiteral("Pather Panchali"), QStringLiteral("1955"), QStringLiteral("Satyajit Ray"), QStringLiteral("125")}),
              rowVariant({QStringLiteral("6"), QStringLiteral("The Seventh Seal"), QStringLiteral("1957"), QStringLiteral("Ingmar Bergman"), QStringLiteral("96")}),
              rowVariant({QStringLiteral("7"), QStringLiteral("The 400 Blows"), QStringLiteral("1959"), QStringLiteral("François Truffaut"), QStringLiteral("99")}),
              rowVariant({QStringLiteral("8"), QStringLiteral("La Dolce Vita"), QStringLiteral("1960"), QStringLiteral("Federico Fellini"), QStringLiteral("174")}),
              rowVariant({QStringLiteral("9"), QStringLiteral("Cléo from 5 to 7"), QStringLiteral("1962"), QStringLiteral("Agnès Varda"), QStringLiteral("90")}),
              rowVariant({QStringLiteral("10"), QStringLiteral("PlayTime"), QStringLiteral("1967"), QStringLiteral("Jacques Tati"), QStringLiteral("124")}),
              rowVariant({QStringLiteral("11"), QStringLiteral("Stalker"), QStringLiteral("1979"), QStringLiteral("Andrei Tarkovsky"), QStringLiteral("162")}),
              rowVariant({QStringLiteral("12"), QStringLiteral("Babette's Feast"), QStringLiteral("1987"), QStringLiteral("Gabriel Axel"), QStringLiteral("103")})};
    // The picture is of a table being browsed, so it has what a browse has:
    // the table's name, its column types, an index, and a count.
    m_openTableName = QStringLiteral("films");
    m_totalRows = m_rows.size();
    const auto column = [](const char *name, const char *type) {
        return QVariantMap{{QStringLiteral("name"), QString::fromLatin1(name)},
                           {QStringLiteral("type"), QString::fromLatin1(type)},
                           {QStringLiteral("nullable"), false}};
    };
    m_schemaColumns = {column("id", "integer"), column("title", "text"), column("year", "integer"),
                       column("director", "text"), column("minutes", "integer")};
    m_schemaIndexes = {QVariantMap{{QStringLiteral("name"), QStringLiteral("films_pkey")},
                                   {QStringLiteral("unique"), true},
                                   {QStringLiteral("columns"), QVariantList{QStringLiteral("id")}}}};
    m_tables = {QStringLiteral("actors"), QStringLiteral("directors"), QStringLiteral("films"),
                QStringLiteral("screenings")};
    m_tablesLoaded = true;
    m_publishedTableQuery = tableQuery();
    emit resultChanged();
    emit tablesChanged();
}

void Backend::resetBrowse() {
    ++m_countGeneration;
    ++m_schemaGeneration;
    stopProcess(m_countProc);
    stopProcess(m_columnsProc);
    stopProcess(m_indexesProc);
    stopProcess(m_keysProc);
    const bool browse = !m_openTableName.isEmpty() || m_page != 0 || m_totalRows != -1 || !m_filter.isEmpty()
                        || !m_sortColumns.isEmpty();
    m_openTableName.clear();
    m_page = 0;
    m_totalRows = -1;
    m_filter.clear();
    m_sortColumns.clear();
    m_sortAscending.clear();
    if (browse)
        emit browseChanged();
    const bool schema = !m_schemaColumns.isEmpty() || !m_schemaIndexes.isEmpty() || !m_schemaKeys.isEmpty();
    m_schemaColumns.clear();
    m_schemaIndexes.clear();
    m_schemaKeys.clear();
    if (schema)
        emit schemaChanged();
}

void Backend::openTable(const QString &name) {
    if (name.isEmpty() || m_slots.isEmpty())
        return;
    // Demo data is a picture of a result, not a database. Naming the table is
    // enough; a client here would be the machine's own.
    if (m_demo) {
        if (m_openTableName != name) {
            m_openTableName = name;
            emit browseChanged();
        }
        return;
    }
    clearExplain();
    m_openTableName = name;
    m_page = 0;
    m_totalRows = -1;
    m_filter.clear();
    m_sortColumns.clear();
    m_sortAscending.clear();
    const bool hadSchema = !m_schemaColumns.isEmpty() || !m_schemaIndexes.isEmpty() || !m_schemaKeys.isEmpty();
    m_schemaColumns.clear();
    m_schemaIndexes.clear();
    m_schemaKeys.clear();
    m_columns.clear();
    m_rows.clear();
    m_resultText.clear();
    m_error.clear();
    m_notice = Notice::None;
    m_done = false;
    m_truncated = false;
    m_resultId = selectedId();
    emit browseChanged();
    emit resultChanged();
    if (hadSchema)
        emit schemaChanged();
    if (!current().ready || current().clientPath.isEmpty()) {
        ++m_schemaGeneration;
        ++m_countGeneration;
        stopProcess(m_countProc);
        stopProcess(m_columnsProc);
        stopProcess(m_indexesProc);
        stopProcess(m_keysProc);
        setNotice(Notice::Status, current().detail);
        return;
    }
    const QString id = selectedId();
    if (id == QLatin1String("redis") || id == QLatin1String("mongodb")) {
        ++m_schemaGeneration;
        ++m_countGeneration;
        stopProcess(m_countProc);
        stopProcess(m_columnsProc);
        stopProcess(m_indexesProc);
        stopProcess(m_keysProc);
        const QString query = previewQuery(name);
        if (query.isEmpty())
            return;
        m_lastQuery = query;
        startQuery(current(), query);
        return;
    }
    reloadBrowse(true);
    startSchema();
}

void Backend::setPage(int page) {
    if (page < 0)
        page = 0;
    if (m_totalRows >= 0) {
        const int last = m_totalRows == 0 ? 0 : (m_totalRows - 1) / kPageSize;
        if (page > last)
            page = last;
    }
    if (page == m_page)
        return;
    m_page = page;
    emit browseChanged();
    reloadBrowse(false);
}

bool Backend::browsing() const {
    return !m_openTableName.isEmpty() && !m_slots.isEmpty() && sqlEngine(selectedId());
}

void Backend::setFilter(const QString &filter) {
    // Filtering and sorting are SQL the app writes for an open table. Over a
    // typed query, or a Redis key, there is nothing for them to rewrite.
    if (filter == m_filter || (!browsing() && !filter.isEmpty()))
        return;
    m_filter = filter;
    m_page = 0;
    emit browseChanged();
    reloadBrowse(true);
}

void Backend::toggleSort(const QString &column, bool add) {
    if (column.isEmpty() || !browsing())
        return;
    const int existing = m_sortColumns.indexOf(column);
    if (!add) {
        if (m_sortColumns.size() == 1 && existing == 0)
            m_sortAscending[0] = !m_sortAscending.at(0).toBool();
        else {
            m_sortColumns = {column};
            m_sortAscending = {true};
        }
    } else if (existing >= 0) {
        m_sortAscending[existing] = !m_sortAscending.at(existing).toBool();
    } else {
        m_sortColumns << column;
        m_sortAscending << true;
    }
    emit browseChanged();
    reloadBrowse(false);
}

void Backend::reloadBrowse(bool recount) {
    if (m_demo || m_slots.isEmpty() || m_openTableName.isEmpty())
        return;
    if (!current().ready || current().clientPath.isEmpty())
        return;
    const QString id = selectedId();
    m_resultId = id;
    if (id == QLatin1String("redis") || id == QLatin1String("mongodb")) {
        const QString query = previewQuery(m_openTableName);
        if (query.isEmpty())
            return;
        m_lastQuery = query;
        startQuery(current(), query);
        return;
    }
    if (!sqlEngine(id))
        return;
    const bool hadError = !m_error.isEmpty() || m_notice != Notice::None;
    m_error.clear();
    m_notice = Notice::None;
    if (hadError)
        emit resultChanged();
    const QString sql = browseSql();
    m_lastQuery = sql;
    startQuery(current(), sql, true);
    if (recount)
        startCount();
}

QString Backend::tableLiteral() const {
    return sqlString(selectedId(), m_openTableName);
}

QString Backend::filterClause() const {
    // Until the column types arrive, a WHERE built from the result grid would
    // be a guess, and a guess that quotes nothing is an injection. Wait.
    if (m_filter.isEmpty() || m_schemaColumns.isEmpty())
        return {};
    const QString engine = selectedId();
    const QString op = engine == QLatin1String("postgres") ? QStringLiteral("ILIKE") : QStringLiteral("LIKE");
    const QString pattern = likeLiteral(engine, m_filter);
    QStringList parts;
    for (const QVariant &columnVar : m_schemaColumns) {
        const QVariantMap column = columnVar.toMap();
        if (!textish(column.value(QStringLiteral("type")).toString()))
            continue;
        const QString type = column.value(QStringLiteral("type")).toString().trimmed().toLower();
        QString operand = quoteIdent(engine, column.value(QStringLiteral("name")).toString());
        // jsonb, uuid and xml read as text but have no LIKE of their own, and
        // one such column would fail the whole WHERE. They are compared as text.
        const bool plain = type.contains(QLatin1String("char")) || type.contains(QLatin1String("text"))
                           || type == QLatin1String("name");
        if (!plain && engine == QLatin1String("postgres"))
            operand = QStringLiteral("CAST(") + operand + QStringLiteral(" AS text)");
        else if (!plain && engine == QLatin1String("mssql"))
            operand = QStringLiteral("CAST(") + operand + QStringLiteral(" AS nvarchar(max))");
        parts << operand + QLatin1Char(' ') + op + QLatin1Char(' ') + pattern + QStringLiteral(" ESCAPE '!'");
    }
    if (parts.isEmpty())
        return {};
    return QStringLiteral(" WHERE (") + parts.join(QStringLiteral(" OR ")) + QLatin1Char(')');
}

QString Backend::orderClause() const {
    const QString engine = selectedId();
    QStringList parts;
    for (int i = 0; i < m_sortColumns.size(); ++i) {
        const bool asc = i >= m_sortAscending.size() || m_sortAscending.at(i).toBool();
        parts << quoteIdent(engine, m_sortColumns.at(i)) + (asc ? QStringLiteral(" ASC") : QStringLiteral(" DESC"));
    }
    if (parts.isEmpty()) {
        // OFFSET/FETCH is a syntax error without ORDER BY. This one does not
        // pretend the user sorted by a column.
        if (engine == QLatin1String("mssql"))
            return QStringLiteral(" ORDER BY (SELECT NULL)");
        return {};
    }
    return QStringLiteral(" ORDER BY ") + parts.join(QStringLiteral(", "));
}

QString Backend::limitClause() const {
    const int offset = m_page * kPageSize;
    if (selectedId() == QLatin1String("mssql"))
        return QStringLiteral(" OFFSET %1 ROWS FETCH NEXT %2 ROWS ONLY").arg(offset).arg(kPageSize);
    return QStringLiteral(" LIMIT %1 OFFSET %2").arg(kPageSize).arg(offset);
}

QString Backend::browseSql() const {
    return QStringLiteral("SELECT * FROM ") + quoteIdent(selectedId(), m_openTableName) + filterClause() + orderClause()
           + limitClause();
}

QString Backend::tableQuery() const {
    if (m_openTableName.isEmpty() || m_slots.isEmpty())
        return {};
    const QString id = selectedId();
    // Redis and MongoDB are not tables. Show the command that was actually sent.
    if (id == QLatin1String("redis") || id == QLatin1String("mongodb"))
        return previewQuery(m_openTableName);
    if (!sqlEngine(id))
        return {};
    return browseSql();
}

void Backend::publishTableQuery() {
    const QString next = tableQuery();
    if (next == m_publishedTableQuery)
        return;
    m_publishedTableQuery = next;
    emit tableQueryChanged();
}

QString Backend::countSql() const {
    return QStringLiteral("SELECT COUNT(*) FROM ") + quoteIdent(selectedId(), m_openTableName) + filterClause();
}

QString Backend::columnsSql() const {
    const QString engine = selectedId();
    const QString lit = tableLiteral();
    const QString fields = joinedFields(engine, {QStringLiteral("column_name"), QStringLiteral("data_type"),
                                                  QStringLiteral("is_nullable")});
    if (engine == QLatin1String("postgres"))
        return QStringLiteral("SELECT ") + fields
               + QStringLiteral(" FROM information_schema.columns WHERE table_schema = 'public' AND table_name = ")
               + lit + QStringLiteral(" ORDER BY ordinal_position");
    if (engine == QLatin1String("mssql"))
        return QStringLiteral("SELECT ")
               + joinedFields(engine, {QStringLiteral("COLUMN_NAME"), QStringLiteral("DATA_TYPE"),
                                        QStringLiteral("IS_NULLABLE")})
               + QStringLiteral(" FROM INFORMATION_SCHEMA.COLUMNS WHERE TABLE_NAME = ") + lit
               + QStringLiteral(" ORDER BY ORDINAL_POSITION");
    return QStringLiteral("SELECT ") + fields + QStringLiteral(" FROM information_schema.columns WHERE table_name = ")
           + lit + QStringLiteral(" AND table_schema = (SELECT MIN(table_schema) FROM information_schema.tables "
                                  "WHERE table_name = ")
           + lit + QStringLiteral(" AND table_schema NOT IN ") + schemaNotIn() + QStringLiteral(") ORDER BY ordinal_position");
}

QString Backend::indexesSql() const {
    const QString engine = selectedId();
    const QString lit = tableLiteral();
    if (engine == QLatin1String("postgres"))
        return QStringLiteral("SELECT ")
               + joinedFields(engine, {QStringLiteral("i.relname"),
                                        QStringLiteral("CASE WHEN ix.indisunique THEN '1' ELSE '0' END"),
                                        QStringLiteral("a.attname")})
               + QStringLiteral(" FROM pg_catalog.pg_index ix "
                                "JOIN pg_catalog.pg_class t ON t.oid = ix.indrelid "
                                "JOIN pg_catalog.pg_class i ON i.oid = ix.indexrelid "
                                "JOIN pg_catalog.pg_namespace n ON n.oid = t.relnamespace "
                                "JOIN pg_catalog.pg_attribute a ON a.attrelid = t.oid AND a.attnum = ANY (ix.indkey) "
                                "WHERE n.nspname = 'public' AND a.attnum > 0 AND t.relname = ")
               + lit + QStringLiteral(" ORDER BY i.relname, array_position(ix.indkey, a.attnum)");
    if (engine == QLatin1String("mssql"))
        return QStringLiteral("SELECT ")
               + joinedFields(engine, {QStringLiteral("i.name"),
                                        QStringLiteral("CASE WHEN i.is_unique = 1 THEN '1' ELSE '0' END"),
                                        QStringLiteral("c.name")})
               + QStringLiteral(" FROM sys.indexes i "
                                "JOIN sys.index_columns ic ON i.object_id = ic.object_id AND i.index_id = ic.index_id "
                                "JOIN sys.columns c ON ic.object_id = c.object_id AND ic.column_id = c.column_id "
                                "JOIN sys.tables t ON i.object_id = t.object_id "
                                "WHERE i.name IS NOT NULL AND ic.is_included_column = 0 AND t.name = ")
               + lit + QStringLiteral(" ORDER BY i.name, ic.key_ordinal");
    return QStringLiteral("SELECT ")
           + joinedFields(engine, {QStringLiteral("index_name"), QStringLiteral("IF(non_unique = 0, '1', '0')"),
                                   QStringLiteral("column_name")})
           + QStringLiteral(" FROM information_schema.statistics WHERE table_name = ") + lit
           + QStringLiteral(" AND table_schema = (SELECT MIN(table_schema) FROM information_schema.tables "
                            "WHERE table_name = ")
           + lit + QStringLiteral(" AND table_schema NOT IN ") + schemaNotIn()
           + QStringLiteral(") ORDER BY index_name, seq_in_index");
}

QString Backend::keysSql() const {
    const QString engine = selectedId();
    const QString lit = tableLiteral();
    if (engine == QLatin1String("postgres"))
        return QStringLiteral("SELECT ")
               + joinedFields(engine, {QStringLiteral("a.attname"), QStringLiteral("cf.relname"),
                                        QStringLiteral("af.attname")})
               + QStringLiteral(" FROM pg_catalog.pg_constraint con "
                                "JOIN pg_catalog.pg_class c ON c.oid = con.conrelid "
                                "JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace "
                                "JOIN pg_catalog.pg_class cf ON cf.oid = con.confrelid "
                                "JOIN LATERAL unnest(con.conkey, con.confkey) WITH ORDINALITY AS cols(attnum, fattnum, ord) "
                                "ON true "
                                "JOIN pg_catalog.pg_attribute a ON a.attrelid = c.oid AND a.attnum = cols.attnum "
                                "JOIN pg_catalog.pg_attribute af ON af.attrelid = cf.oid AND af.attnum = cols.fattnum "
                                "WHERE con.contype = 'f' AND n.nspname = 'public' AND c.relname = ")
               + lit + QStringLiteral(" ORDER BY con.conname, cols.ord");
    if (engine == QLatin1String("mssql"))
        return QStringLiteral("SELECT ")
               + joinedFields(engine, {QStringLiteral("COL_NAME(fc.parent_object_id, fc.parent_column_id)"),
                                        QStringLiteral("OBJECT_NAME(fc.referenced_object_id)"),
                                        QStringLiteral("COL_NAME(fc.referenced_object_id, fc.referenced_column_id)")})
               + QStringLiteral(" FROM sys.foreign_key_columns fc "
                                "JOIN sys.tables t ON t.object_id = fc.parent_object_id WHERE t.name = ")
               + lit + QStringLiteral(" ORDER BY fc.constraint_object_id, fc.constraint_column_id");
    return QStringLiteral("SELECT ")
           + joinedFields(engine, {QStringLiteral("column_name"), QStringLiteral("referenced_table_name"),
                                   QStringLiteral("referenced_column_name")})
           + QStringLiteral(" FROM information_schema.key_column_usage WHERE referenced_table_name IS NOT NULL "
                            "AND table_name = ")
           + lit
           + QStringLiteral(" AND table_schema = (SELECT MIN(table_schema) FROM information_schema.tables "
                            "WHERE table_name = ")
           + lit + QStringLiteral(" AND table_schema NOT IN ") + schemaNotIn()
           + QStringLiteral(") ORDER BY constraint_name, ordinal_position");
}

void Backend::startCount() {
    const int generation = ++m_countGeneration;
    startSide(m_countProc, countSql(), [this, generation](const QString &text, bool ok) {
        if (generation != m_countGeneration || !ok)
            return;
        applyCount(text);
    });
}

void Backend::startSchema() {
    const int generation = ++m_schemaGeneration;
    stopProcess(m_columnsProc);
    stopProcess(m_indexesProc);
    stopProcess(m_keysProc);
    if (!sqlEngine(selectedId()) || selectedId() == QLatin1String("redis") || selectedId() == QLatin1String("mongodb"))
        return;
    startSide(m_columnsProc, columnsSql(), [this, generation](const QString &text, bool ok) {
        if (generation != m_schemaGeneration || !ok)
            return;
        applySchemaColumns(text);
    });
    startSide(m_indexesProc, indexesSql(), [this, generation](const QString &text, bool ok) {
        if (generation != m_schemaGeneration || !ok)
            return;
        applySchemaIndexes(text);
    });
    startSide(m_keysProc, keysSql(), [this, generation](const QString &text, bool ok) {
        if (generation != m_schemaGeneration || !ok)
            return;
        applySchemaKeys(text);
    });
}

void Backend::applyCount(const QString &text) {
    const int total = parseCount(text);
    if (total < 0)
        return;
    const int last = total == 0 ? 0 : (total - 1) / kPageSize;
    const bool pageChanged = m_page > last;
    const bool totalChanged = m_totalRows != total;
    m_totalRows = total;
    if (pageChanged)
        m_page = last;
    if (pageChanged || totalChanged)
        emit browseChanged();
    if (pageChanged)
        reloadBrowse(false);
}

void Backend::applySchemaColumns(const QString &text) {
    QVariantList columns;
    for (const QStringList &fields : splitSep(text)) {
        if (fields.size() < 3 || fields.at(0).isEmpty())
            continue;
        QVariantMap column;
        column.insert(QStringLiteral("name"), fields.at(0));
        column.insert(QStringLiteral("type"), fields.at(1));
        column.insert(QStringLiteral("nullable"), truthy(fields.at(2)));
        columns << column;
    }
    m_schemaColumns = columns;
    emit schemaChanged();
    // The first page went out with no WHERE, because the types were not known
    // yet. Now they are, and a filter waiting on them has to be applied.
    if (!m_filter.isEmpty() && !filterClause().isEmpty() && m_stop != Stop::Cancelled)
        reloadBrowse(true);
}

void Backend::applySchemaIndexes(const QString &text) {
    m_schemaIndexes = groupIndexes(splitSep(text));
    emit schemaChanged();
}

void Backend::applySchemaKeys(const QString &text) {
    QVariantList keys;
    for (const QStringList &fields : splitSep(text)) {
        if (fields.size() < 3 || fields.at(0).isEmpty())
            continue;
        QVariantMap key;
        key.insert(QStringLiteral("column"), fields.at(0));
        key.insert(QStringLiteral("refTable"), fields.at(1));
        key.insert(QStringLiteral("refColumn"), fields.at(2));
        keys << key;
    }
    m_schemaKeys = keys;
    emit schemaChanged();
}

bool Backend::plainCommand(const Slot &slot, const QString &query, QStringList *args, QProcessEnvironment *env) const {
    const Database &database = slot.spec;
    *env = QProcessEnvironment::systemEnvironment();
    env->insert(QStringLiteral("HOME"), m_scratch.path());
    if (database.id == QLatin1String("postgres")) {
        *args = {QStringLiteral("-X"),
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
                 QStringLiteral("-v"),
                 QStringLiteral("ON_ERROR_STOP=1"),
                 QStringLiteral("-c"),
                 query};
        env->insert(QStringLiteral("PGCONNECT_TIMEOUT"), QStringLiteral("5"));
        env->insert(QStringLiteral("PSQL_HISTORY"), QStringLiteral("/dev/null"));
        return true;
    }
    if (database.id == QLatin1String("mysql") || database.id == QLatin1String("mariadb")) {
        *args = {QStringLiteral("--protocol=TCP"),
                 QStringLiteral("-h"),
                 database.host,
                 QStringLiteral("-P"),
                 QString::number(database.port),
                 QStringLiteral("-u"),
                 database.user,
                 QStringLiteral("--skip-password"),
                 QStringLiteral("--connect-timeout=5"),
                 QStringLiteral("--default-character-set=utf8mb4"),
                 QStringLiteral("-N"),
                 QStringLiteral("-B"),
                 QStringLiteral("-e"),
                 query};
        env->insert(QStringLiteral("MYSQL_HISTFILE"), QStringLiteral("/dev/null"));
        return true;
    }
    if (database.id == QLatin1String("mssql")) {
        *args = {QStringLiteral("-S"),
                 database.host + QLatin1Char(',') + QString::number(database.port),
                 QStringLiteral("-U"),
                 database.user,
                 QStringLiteral("-C"),
                 QStringLiteral("-d"),
                 database.database,
                 QStringLiteral("-b"),
                 QStringLiteral("-W"),
                 QStringLiteral("-h-1"),
                 QStringLiteral("-Q"),
                 query};
        env->insert(QStringLiteral("SQLCMDPASSWORD"), database.password);
        return true;
    }
    return false;
}

bool Backend::explainCommand(const Slot &slot, const QString &query, QStringList *args, QProcessEnvironment *env) const {
    const Database &database = slot.spec;
    *env = QProcessEnvironment::systemEnvironment();
    env->insert(QStringLiteral("HOME"), m_scratch.path());
    if (database.id == QLatin1String("postgres")) {
        *args = {QStringLiteral("-X"),
                 QStringLiteral("-h"),
                 database.host,
                 QStringLiteral("-p"),
                 QString::number(database.port),
                 QStringLiteral("-U"),
                 database.user,
                 QStringLiteral("-d"),
                 database.database,
                 QStringLiteral("-w"),
                 // The plan alone: psql's aligned table adds a heading and a
                 // rule as wide as the longest line, which wraps into noise.
                 QStringLiteral("-t"),
                 QStringLiteral("-A"),
                 QStringLiteral("-c"),
                 query};
        env->insert(QStringLiteral("PGCONNECT_TIMEOUT"), QStringLiteral("5"));
        env->insert(QStringLiteral("PSQL_HISTORY"), QStringLiteral("/dev/null"));
        return true;
    }
    if (database.id == QLatin1String("mysql") || database.id == QLatin1String("mariadb")) {
        *args = {QStringLiteral("--protocol=TCP"),
                 QStringLiteral("-h"),
                 database.host,
                 QStringLiteral("-P"),
                 QString::number(database.port),
                 QStringLiteral("-u"),
                 database.user,
                 QStringLiteral("--skip-password"),
                 QStringLiteral("--connect-timeout=5"),
                 QStringLiteral("--batch"),
                 QStringLiteral("--default-character-set=utf8mb4"),
                 QStringLiteral("-e"),
                 query};
        env->insert(QStringLiteral("MYSQL_HISTFILE"), QStringLiteral("/dev/null"));
        return true;
    }
    return false;
}

// Drop a client without destroying the QProcess until it has exited. deleteLater
// while it is still running is what prints "Destroyed while process is still running".
void retire(QProcess *process) {
    if (!process)
        return;
    process->disconnect();
    if (process->state() == QProcess::NotRunning) {
        process->deleteLater();
        return;
    }
    QObject::connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), process,
                     &QObject::deleteLater);
    process->kill();
}

void Backend::stopProcess(QProcess *&process) {
    if (!process)
        return;
    retire(process);
    process = nullptr;
}

void Backend::forget(QProcess *process) {
    if (m_countProc == process)
        m_countProc = nullptr;
    if (m_columnsProc == process)
        m_columnsProc = nullptr;
    if (m_indexesProc == process)
        m_indexesProc = nullptr;
    if (m_keysProc == process)
        m_keysProc = nullptr;
    if (m_explainProc == process)
        m_explainProc = nullptr;
}

void Backend::startSide(QProcess *&slot, const QString &query, const std::function<void(const QString &, bool)> &done) {
    stopProcess(slot);
    if (m_demo || m_slots.isEmpty() || query.isEmpty() || current().clientPath.isEmpty())
        return;
    QStringList args;
    QProcessEnvironment env;
    if (!plainCommand(current(), query, &args, &env))
        return;
    auto *process = new QProcess(this);
    slot = process;
    process->setProgram(current().clientPath);
    process->setArguments(args);
    process->setProcessEnvironment(env);
    process->setWorkingDirectory(m_scratch.path());
    process->setProcessChannelMode(QProcess::SeparateChannels);
    // Count and schema must not share the query process: its exit fills the grid.
    connect(process, &QProcess::readyReadStandardOutput, process, [process] {
        QByteArray out = process->property("out").toByteArray();
        out += process->readAllStandardOutput();
        if (out.size() > kMaxOut) {
            out.truncate(kMaxOut);
            process->setProperty("timedOut", true);
            process->kill();
        }
        process->setProperty("out", out);
    });
    auto *timer = new QTimer(process);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, process, [process] {
        process->setProperty("timedOut", true);
        process->kill();
    });
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, done](int code, QProcess::ExitStatus status) {
                QByteArray out = process->property("out").toByteArray();
                out += process->readAllStandardOutput();
                const bool ok = code == 0 && status == QProcess::NormalExit && !process->property("timedOut").toBool();
                done(QString::fromUtf8(out), ok);
                forget(process);
                process->deleteLater();
            });
    connect(process, &QProcess::errorOccurred, this, [this, process, done](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        done({}, false);
        forget(process);
        process->deleteLater();
    });
    timer->start(30000);
    process->start();
}

void Backend::explain(const QString &query) {
    if (m_slots.isEmpty())
        return;
    const QString id = selectedId();
    if (!explainEngine(id)) {
        ++m_explainGeneration;
        stopProcess(m_explainProc);
        m_explaining = false;
        m_explainUnavailable = true;
        m_explainText = tr("Explain is only available for SQL.");
        emit explainChanged();
        return;
    }
    m_explainUnavailable = false;
    const QString source = query.trimmed().isEmpty() ? m_lastQuery : query.trimmed();
    // Demo, and an explain with nothing to explain, must not start a client.
    if (m_demo || source.trimmed().isEmpty()) {
        ++m_explainGeneration;
        stopProcess(m_explainProc);
        if (m_explaining) {
            m_explaining = false;
            emit explainChanged();
        }
        return;
    }
    const QString statement = firstStatement(source);
    if (statement.isEmpty()) {
        m_explaining = false;
        emit explainChanged();
        return;
    }
    // EXPLAIN, not EXPLAIN ANALYZE: analyze would run the statement.
    startExplain(QStringLiteral("EXPLAIN ") + statement);
}

void Backend::startExplain(const QString &query) {
    ++m_explainGeneration;
    stopProcess(m_explainProc);
    const int generation = m_explainGeneration;
    if (m_slots.isEmpty() || !current().ready || current().clientPath.isEmpty()) {
        m_explaining = false;
        m_explainText = m_slots.isEmpty() ? QString() : current().detail;
        emit explainChanged();
        return;
    }
    QStringList args;
    QProcessEnvironment env;
    if (!explainCommand(current(), query, &args, &env)) {
        m_explaining = false;
        emit explainChanged();
        return;
    }
    auto *process = new QProcess(this);
    m_explainProc = process;
    process->setProgram(current().clientPath);
    process->setArguments(args);
    process->setProcessEnvironment(env);
    process->setWorkingDirectory(m_scratch.path());
    process->setProcessChannelMode(QProcess::SeparateChannels);
    connect(process, &QProcess::readyReadStandardOutput, process, [process] {
        QByteArray out = process->property("out").toByteArray();
        out += process->readAllStandardOutput();
        if (out.size() > kMaxOut) {
            out.truncate(kMaxOut);
            process->kill();
        }
        process->setProperty("out", out);
    });
    connect(process, &QProcess::readyReadStandardError, process, [process] {
        QByteArray err = process->property("err").toByteArray();
        err += process->readAllStandardError();
        if (err.size() > kMaxErr)
            err.truncate(kMaxErr);
        process->setProperty("err", err);
    });
    auto *timer = new QTimer(process);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, process, [process] {
        process->setProperty("timedOut", true);
        process->kill();
    });
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, generation](int code, QProcess::ExitStatus status) {
                if (generation != m_explainGeneration)
                    return;
                QByteArray out = process->property("out").toByteArray();
                QByteArray err = process->property("err").toByteArray();
                out += process->readAllStandardOutput();
                err += process->readAllStandardError();
                m_explaining = false;
                if (process->property("timedOut").toBool())
                    m_explainText = tr("The query took too long.");
                else if (code != 0 || status != QProcess::NormalExit)
                    m_explainText = QString::fromUtf8(err).trimmed().isEmpty() ? QString::fromUtf8(out).trimmed()
                                                                                : QString::fromUtf8(err).trimmed();
                else
                    m_explainText = QString::fromUtf8(out).trimmed();
                emit explainChanged();
                forget(process);
                process->deleteLater();
            });
    connect(process, &QProcess::errorOccurred, this, [this, process, generation](QProcess::ProcessError error) {
        if (generation != m_explainGeneration || error != QProcess::FailedToStart)
            return;
        m_explaining = false;
        m_explainText = process->errorString();
        emit explainChanged();
        forget(process);
        process->deleteLater();
    });
    m_explaining = true;
    m_explainText.clear();
    emit explainChanged();
    timer->start(30000);
    process->start();
}

bool Backend::cell(int row, int column, QString *text) const {
    if (row < 0 || column < 0 || row >= m_rows.size())
        return false;
    const QVariantList cells = m_rows.at(row).toList();
    if (column >= cells.size() && column >= m_columns.size())
        return false;
    if (text)
        *text = column < cells.size() ? cells.at(column).toString() : QString();
    return true;
}

void Backend::setClipboard(const QString &text) const {
    if (QClipboard *clipboard = QGuiApplication::clipboard())
        clipboard->setText(text);
}

void Backend::copyCell(int row, int column) {
    QString text;
    if (!cell(row, column, &text))
        return;
    setClipboard(text);
}

void Backend::copyRow(int row) {
    if (row < 0 || row >= m_rows.size())
        return;
    const QVariantList cells = m_rows.at(row).toList();
    QStringList fields;
    const int width = qMax(m_columns.size(), cells.size());
    for (int i = 0; i < width; ++i)
        fields << csvField(i < cells.size() ? cells.at(i).toString() : QString());
    setClipboard(fields.join(QLatin1Char(',')));
}

void Backend::copyResult(const QString &format) {
    if (format == QLatin1String("csv"))
        setClipboard(resultCsv());
    else if (format == QLatin1String("json"))
        setClipboard(resultJson());
}

void Backend::setFilePicker(FilePicker *picker) {
    if (m_picker == picker)
        return;
    if (m_picker)
        m_picker->disconnect(this);
    m_picker = picker;
    if (!m_picker)
        return;
    connect(m_picker, &QObject::destroyed, this, [this] { m_picker = nullptr; });
    connect(m_picker, &FilePicker::saveSelected, this, [this](const QUrl &url) {
        // The portal already asked. Writing still has to fail closed: a folder
        // that cannot hold a temp file must not empty the destination.
        const QString path = url.toLocalFile();
        if (!url.isLocalFile() || path.isEmpty()) {
            emit saveFailed();
            return;
        }
        const QString suffix = QFileInfo(path).suffix();
        const QString body = suffix.compare(QLatin1String("json"), Qt::CaseInsensitive) == 0 ? m_saveJson
                             : suffix.compare(QLatin1String("csv"), Qt::CaseInsensitive) == 0 ? m_saveCsv
                             : m_saveFormat == QLatin1String("json")                           ? m_saveJson
                                                                                               : m_saveCsv;
        QString ignored;
        if (!body.isEmpty() && writeResultFile(path, body.toUtf8(), &ignored))
            emit saved();
        else
            emit saveFailed();
    });
    connect(m_picker, &FilePicker::failed, this, [this](const QString &, const QString &) { emit saveFailed(); });
    connect(m_picker, &FilePicker::cancelled, this, [] {});
}

void Backend::saveResult(const QString &format, const QString &title) {
    const bool asJson = format.compare(QLatin1String("json"), Qt::CaseInsensitive) == 0;
    const bool asCsv = format.compare(QLatin1String("csv"), Qt::CaseInsensitive) == 0;
    if ((!asJson && !asCsv) || (m_columns.isEmpty() && m_rows.isEmpty())) {
        emit saveFailed();
        return;
    }
    m_saveFormat = asJson ? QStringLiteral("json") : QStringLiteral("csv");
    m_saveCsv = ended(resultCsv());
    m_saveJson = ended(resultJson());
    if ((asJson ? m_saveJson : m_saveCsv).isEmpty()) {
        emit saveFailed();
        return;
    }
    if (!m_picker)
        setFilePicker(new PortalFilePicker(this));
    if (!m_picker)
        return;
    m_picker->saveResult(QUrl::fromLocalFile(QDir::homePath() + QLatin1Char('/') + saveFileName(m_openTableName, asJson)),
                         title);
}

QString Backend::resultCsv() const {
    if (m_columns.isEmpty() && m_rows.isEmpty())
        return {};
    QStringList lines;
    if (!m_columns.isEmpty()) {
        QStringList header;
        for (const QString &column : m_columns)
            header << csvField(column);
        lines << header.join(QLatin1Char(','));
    }
    for (const QVariant &rowVar : m_rows) {
        const QVariantList cells = rowVar.toList();
        QStringList fields;
        const int width = qMax(m_columns.size(), cells.size());
        for (int i = 0; i < width; ++i)
            fields << csvField(i < cells.size() ? cells.at(i).toString() : QString());
        lines << fields.join(QLatin1Char(','));
    }
    return lines.join(QLatin1Char('\n'));
}

QString Backend::resultJson() const {
    QJsonArray array;
    for (const QVariant &rowVar : m_rows) {
        const QVariantList cells = rowVar.toList();
        QJsonObject object;
        for (int i = 0; i < m_columns.size(); ++i)
            object.insert(m_columns.at(i), i < cells.size() ? cells.at(i).toString() : QString());
        array.append(object);
    }
    return QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
}
