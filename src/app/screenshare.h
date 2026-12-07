#pragma once

#include <QAbstractListModel>
#include <QObject>
#include <QWebEngineDesktopMediaRequest>

// Bridges Qt's desktop-media request to QML. The request is a value type a
// page hands over when it asks to share; its select methods take a
// QModelIndex, which a QML delegate cannot build, so this turns a row into
// one. It also owns the request until the user chooses.
class ScreenShare : public QObject {
    Q_OBJECT
    Q_PROPERTY(QAbstractListModel *screens READ screens NOTIFY changed)
    Q_PROPERTY(QAbstractListModel *windows READ windows NOTIFY changed)

public:
    explicit ScreenShare(QObject *parent = nullptr);

    QAbstractListModel *screens() const;
    QAbstractListModel *windows() const;

    Q_INVOKABLE void begin(const QWebEngineDesktopMediaRequest &request);
    Q_INVOKABLE void selectScreen(int row);
    Q_INVOKABLE void selectWindow(int row);
    Q_INVOKABLE void cancel();

signals:
    void changed();

private:
    void reset();

    QWebEngineDesktopMediaRequest m_request;
    bool m_active = false;
};
