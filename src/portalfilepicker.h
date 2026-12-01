#pragma once

#include <QVariantMap>

#include "filepicker.h"

class QDBusPendingCallWatcher;

// Portal file chooser, copied from Omacut (MIT, David Heinemeier Hansson).
// It closes a request the portal never answers and ignores a reply that
// arrives for a dialog the user already replaced, so a stuck chooser cannot
// wedge the next one.
class PortalFilePicker : public FilePicker {
    Q_OBJECT

public:
    explicit PortalFilePicker(QObject *parent = nullptr);
    ~PortalFilePicker() override;

    void saveResult(const QUrl &suggested, const QString &title) override;

private slots:
    void handleResponse(uint response, const QVariantMap &results);

private:
    void requestSave(const QString &title, const QVariantMap &options);
    bool connectToRequestPath(const QString &path);
    void clearPending();
    void closePendingRequest();

    QString m_pendingPath;
    bool m_pending = false;
    int m_pendingGeneration = 0;
    QDBusPendingCallWatcher *m_pendingWatcher = nullptr;
};
