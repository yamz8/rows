#pragma once

#include <QAbstractListModel>
#include <QProcess>
#include <QTemporaryDir>
#include <QTcpSocket>
#include <QTimer>
#include <QVariantList>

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

    Q_INVOKABLE int count() const { return m_slots.size(); }
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void run(const QString &query);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void retranslate();

signals:
    void selectedChanged();
    void selectionInfoChanged();
    void runningChanged();
    void resultChanged();
    void tablesChanged();

private:
    enum class Availability { Checking, Missing, Down, Other, Ready };
    enum class Stop { None, Truncated, TimedOut, Cancelled };
    enum class Format { Text, Csv, Xml };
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
    void startQuery(const Slot &slot, const QString &query);
    void readOutput();
    void readErrors();
    void finishQuery(int code, QProcess::ExitStatus status);
    void setNotice(Notice notice, const QString &text = {});
    QString noticeText() const;
    void takeCsv(const QString &text);
    void takeXml(const QString &text);
    void takeText(const QString &text);
    void showDemo();
    void loadCatalog();
    void finishCatalog(int generation, int code, QProcess::ExitStatus status);
    const Slot &current() const;

    QVector<Slot> m_slots;
    QString m_clientDirectory;
    QTemporaryDir m_scratch;
    bool m_demo = false;
    int m_selected = 0;
    int m_generation = 0;
    QString m_draft;

    bool m_running = false;
    bool m_queryOpen = false;
    QProcess *m_process = nullptr;
    QProcess *m_catalog = nullptr;
    int m_catalogGeneration = 0;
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
};
