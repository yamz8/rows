#pragma once

#include <QAbstractListModel>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QTcpSocket>
#include <QTimer>
#include <QVariantList>

#include <functional>

// One of the six databases `omarchy install docker dbs` can start. The names,
// ports, and development logins are that installer's, not something the user
// configured. Tests build their own and point them at a port they own.
struct Database {
    QString id;
    QString name;
    QString host = QStringLiteral("127.0.0.1");
    int port = 0;
    QString user;
    QString password;
    QString database;
    QStringList clients;
    QString package;
    bool aur = false;
    QString example;
    // MySQL and MariaDB share a port, so a greeting is what tells them apart.
    bool mysql = false;
};

// The window's state: which of the six databases is up, and the last query's
// rows. Clients run as their own processes. The Docker socket is never opened.
class FilePicker;

class Backend : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int selected READ selected WRITE setSelected NOTIFY selectedChanged)
    Q_PROPERTY(QString selectedId READ selectedId NOTIFY selectedChanged)
    Q_PROPERTY(QString selectedName READ selectedName NOTIFY selectedChanged)
    Q_PROPERTY(QString selectedDetail READ selectedDetail NOTIFY selectionInfoChanged)
    Q_PROPERTY(QString selectedStatus READ selectedStatus NOTIFY selectionInfoChanged)
    Q_PROPERTY(bool selectedReady READ selectedReady NOTIFY selectionInfoChanged)
    Q_PROPERTY(QString selectedExample READ selectedExample NOTIFY selectedChanged)
    Q_PROPERTY(QString selectedShort READ selectedShort NOTIFY selectionInfoChanged)
    Q_PROPERTY(int selectedPort READ selectedPort NOTIFY selectedChanged)
    Q_PROPERTY(QString selectedUser READ selectedUser NOTIFY selectedChanged)
    Q_PROPERTY(QString selectedKind READ selectedKind NOTIFY selectedChanged)
    Q_PROPERTY(QStringList tables READ tables NOTIFY tablesChanged)
    Q_PROPERTY(bool tablesLoaded READ tablesLoaded NOTIFY tablesChanged)
    Q_PROPERTY(QString draft READ draft CONSTANT)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(QString resultId READ resultId NOTIFY resultChanged)
    Q_PROPERTY(QStringList columns READ columns NOTIFY resultChanged)
    Q_PROPERTY(QVariantList rows READ rows NOTIFY resultChanged)
    Q_PROPERTY(QString resultText READ resultText NOTIFY resultChanged)
    Q_PROPERTY(QString error READ error NOTIFY resultChanged)
    Q_PROPERTY(bool truncated READ truncated NOTIFY resultChanged)
    Q_PROPERTY(bool done READ done NOTIFY resultChanged)
    // A table opened from the side list, paged on the server. page is 0-based.
    // totalRows stays -1 until a count query reports it. sortAscending matches
    // sortColumns one for one.
    Q_PROPERTY(QString openTableName READ openTableName NOTIFY browseChanged)
    // The query that loaded the open table, or empty when none is open. The
    // window shows it only while the user has not typed their own.
    Q_PROPERTY(QString tableQuery READ tableQuery NOTIFY tableQueryChanged)
    Q_PROPERTY(int page READ page NOTIFY browseChanged)
    Q_PROPERTY(int pageSize READ pageSize CONSTANT)
    Q_PROPERTY(int totalRows READ totalRows NOTIFY browseChanged)
    Q_PROPERTY(QString filter READ filter NOTIFY browseChanged)
    Q_PROPERTY(QStringList sortColumns READ sortColumns NOTIFY browseChanged)
    Q_PROPERTY(QVariantList sortAscending READ sortAscending NOTIFY browseChanged)
    Q_PROPERTY(QVariantList schemaColumns READ schemaColumns NOTIFY schemaChanged)
    Q_PROPERTY(QVariantList schemaIndexes READ schemaIndexes NOTIFY schemaChanged)
    Q_PROPERTY(QVariantList schemaKeys READ schemaKeys NOTIFY schemaChanged)
    Q_PROPERTY(QString explainText READ explainText NOTIFY explainChanged)
    Q_PROPERTY(bool explaining READ explaining NOTIFY explainChanged)

public:
    enum Role {
        EngineIdRole = Qt::UserRole + 1,
        NameRole,
        PortRole,
        StatusRole,
        ShortRole,
        DetailRole,
        ReadyRole,
        ExampleRole
    };

    explicit Backend(QObject *parent = nullptr);
    // clientDirectory, when set, is the only place a client is looked up, so a
    // test never runs the machine's own psql.
    Backend(const QVector<Database> &databases, const QString &clientDirectory, QObject *parent = nullptr);
    ~Backend() override;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    int selected() const { return m_selected; }
    void setSelected(int index);
    QString selectedId() const;
    QString selectedName() const;
    QString selectedDetail() const;
    QString selectedStatus() const;
    bool selectedReady() const;
    QString selectedExample() const;
    QString selectedShort() const;
    int selectedPort() const;
    QString selectedUser() const;
    QString selectedKind() const;
    QStringList tables() const { return m_tables; }
    bool tablesLoaded() const { return m_tablesLoaded; }
    QString draft() const { return m_draft; }

    // A table or key from the side list, quoted for that engine. Not a binding.
    Q_INVOKABLE QString previewQuery(const QString &name) const;

    bool running() const { return m_running; }
    QString resultId() const { return m_resultId; }
    QStringList columns() const { return m_columns; }
    QVariantList rows() const { return m_rows; }
    QString resultText() const { return m_resultText; }
    QString error() const { return m_error; }
    bool truncated() const { return m_truncated; }
    bool done() const { return m_done; }

    QString openTableName() const { return m_openTableName; }
    QString tableQuery() const;
    int page() const { return m_page; }
    int pageSize() const { return kPageSize; }
    int totalRows() const { return m_totalRows; }
    QString filter() const { return m_filter; }
    QStringList sortColumns() const { return m_sortColumns; }
    QVariantList sortAscending() const { return m_sortAscending; }
    QVariantList schemaColumns() const { return m_schemaColumns; }
    QVariantList schemaIndexes() const { return m_schemaIndexes; }
    QVariantList schemaKeys() const { return m_schemaKeys; }
    QString explainText() const { return m_explainText; }
    bool explaining() const { return m_explaining; }

    Q_INVOKABLE int count() const { return m_slots.size(); }
    Q_INVOKABLE void refresh();
    // refresh() without blanking the window first, for when it regains focus.
    Q_INVOKABLE void recheck();
    Q_INVOKABLE void clearExplain();
    Q_INVOKABLE void run(const QString &query);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void retranslate();
    Q_INVOKABLE void openTable(const QString &name);
    Q_INVOKABLE void setPage(int page);
    Q_INVOKABLE void setFilter(const QString &filter);
    Q_INVOKABLE void toggleSort(const QString &column, bool add);
    // An empty query explains the last one. The window passes the box, so Explain
    // matches the text on screen rather than a query the user already replaced.
    Q_INVOKABLE void explain(const QString &query = QString());
    Q_INVOKABLE void copyCell(int row, int column);
    Q_INVOKABLE void copyRow(int row);
    Q_INVOKABLE void copyResult(const QString &format);
    Q_INVOKABLE void saveResult(const QString &format, const QString &title);
    Q_INVOKABLE QString resultCsv() const;
    Q_INVOKABLE QString resultJson() const;

    // Tests inject a picker so saving never opens the desktop dialog.
    void setFilePicker(FilePicker *picker);

signals:
    void selectedChanged();
    void selectionInfoChanged();
    void runningChanged();
    void resultChanged();
    void tablesChanged();
    void browseChanged();
    void tableQueryChanged();
    void schemaChanged();
    void explainChanged();
    void saved();
    void saveFailed();

private:
    enum class Availability { Checking, Missing, Down, Other, Ready };
    enum class Stop { None, Truncated, TimedOut, Cancelled };
    enum class Format { Text, Csv, Xml, Delimited };
    static constexpr int kPageSize = 100;
    enum class Notice { None, Empty, Cancelled, Timeout, FailedStart, Failed, Status, Client };

    struct Slot {
        Database spec;
        Availability availability = Availability::Checking;
        QString shortText;
        QString detail;
        QString clientPath;
        QByteArray buffer;
        bool sawOpen = false;
        bool probeDone = false;
        bool ready = false;
        QTcpSocket *socket = nullptr;
        QTimer *timer = nullptr;
    };

    void setup(const QVector<Database> &databases, const QString &clientDirectory, bool demo);
    void probe(int index);
    void stopProbe(Slot &slot);
    void finishProbe(int index, int generation, bool open, const QString &version);
    void applyProbe(int index, bool open, const QString &version);
    void rebuild(int index);
    void notifyRow(int index);
    QString findClient(const Database &database) const;
    void startQuery(const Slot &slot, const QString &query, bool grid = false);
    void readOutput();
    void readErrors();
    void finishQuery(int code, QProcess::ExitStatus status);
    void setNotice(Notice notice, const QString &text = {});
    QString noticeText() const;
    void takeCsv(const QString &text);
    void takeXml(const QString &text);
    void takeText(const QString &text);
    void takeDelimited(const QString &text);
    void showDemo();
    void loadCatalog(bool keep = false);
    void select(int index);
    void pickReady();
    bool browsing() const;
    void finishCatalog(int generation, int code, QProcess::ExitStatus status);
    const Slot &current() const;
    void resetBrowse();
    void publishTableQuery();
    void reloadBrowse(bool recount);
    void startCount();
    void startSchema();
    void applyCount(const QString &text);
    void applySchemaColumns(const QString &text);
    void applySchemaIndexes(const QString &text);
    void applySchemaKeys(const QString &text);
    QString browseSql() const;
    QString countSql() const;
    QString columnsSql() const;
    QString indexesSql() const;
    QString keysSql() const;
    QString filterClause() const;
    QString orderClause() const;
    QString limitClause() const;
    QString tableLiteral() const;
    bool plainCommand(const Slot &slot, const QString &query, QStringList *args, QProcessEnvironment *env) const;
    bool explainCommand(const Slot &slot, const QString &query, QStringList *args, QProcessEnvironment *env) const;
    void startSide(QProcess *&slot, const QString &query, const std::function<void(const QString &, bool)> &done);
    void startExplain(const QString &query);
    void stopProcess(QProcess *&process);
    void forget(QProcess *process);
    void setClipboard(const QString &text) const;
    bool cell(int row, int column, QString *text) const;

    QVector<Slot> m_slots;
    QString m_clientDirectory;
    QTemporaryDir m_scratch;
    bool m_demo = false;
    int m_selected = 0;
    bool m_userPicked = false;
    bool m_quiet = false;
    int m_generation = 0;
    QString m_draft;

    bool m_running = false;
    bool m_queryOpen = false;
    // The query in flight is one the user ran, not a page of an open table.
    bool m_typed = false;
    QProcess *m_process = nullptr;
    QProcess *m_catalog = nullptr;
    QProcess *m_countProc = nullptr;
    QProcess *m_columnsProc = nullptr;
    QProcess *m_indexesProc = nullptr;
    QProcess *m_keysProc = nullptr;
    QProcess *m_explainProc = nullptr;
    int m_catalogGeneration = 0;
    int m_queryGeneration = 0;
    int m_countGeneration = 0;
    int m_schemaGeneration = 0;
    int m_explainGeneration = 0;
    QStringList m_tables;
    bool m_tablesLoaded = false;
    QByteArray m_catalogOut;
    QTimer m_limit;
    QByteArray m_stdout;
    QByteArray m_stderr;
    Format m_format = Format::Text;
    Stop m_stop = Stop::None;
    QString m_resultId;
    QStringList m_columns;
    QVariantList m_rows;
    QString m_resultText;
    QString m_error;
    QString m_clientText;
    QString m_failedName;
    int m_noticeIndex = -1;
    Notice m_notice = Notice::None;
    bool m_truncated = false;
    bool m_done = false;

    QString m_openTableName;
    QString m_publishedTableQuery;
    int m_page = 0;
    int m_totalRows = -1;
    QString m_filter;
    QStringList m_sortColumns;
    QVariantList m_sortAscending;
    QVariantList m_schemaColumns;
    QVariantList m_schemaIndexes;
    QVariantList m_schemaKeys;
    QString m_explainText;
    bool m_explaining = false;
    // The sentence for engines that cannot explain, so a language change can
    // replace it without starting a client.
    bool m_explainUnavailable = false;
    QString m_lastQuery;
    FilePicker *m_picker = nullptr;
    // Snapshotted when the dialog opens, so a later query cannot change the
    // file the user already asked to save. The suffix they confirm picks which.
    QString m_saveCsv;
    QString m_saveJson;
    QString m_saveFormat;
};
