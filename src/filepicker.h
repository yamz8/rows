#pragma once

#include <QObject>
#include <QUrl>

// Open and save go through the desktop portal. Tests inject a fake so the
// window never waits on a dialog that is not there.
class FilePicker : public QObject {
    Q_OBJECT

public:
    explicit FilePicker(QObject *parent = nullptr) : QObject(parent) {}
    ~FilePicker() override = default;

    // suggested is a file:// URL. title is already translated by the caller,
    // so this class does not call tr() and a language switch can pass new words.
    virtual void saveResult(const QUrl &suggested, const QString &title) = 0;

    // English source text. The caller translates it when it is shown.
    static constexpr const char *unavailable = "The XDG desktop portal file chooser is not available.";
    static constexpr const char *listenFailed = "Could not listen for the portal file picker response.";
    static constexpr const char *callFailed = "The portal file picker failed: %1";

signals:
    void saveSelected(const QUrl &url);
    void failed(const QString &reason, const QString &detail);
    // The user dismissed the dialog. Not a failure: nothing was chosen.
    void cancelled();
};
