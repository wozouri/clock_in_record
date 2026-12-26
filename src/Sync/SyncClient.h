#pragma once
#include "SyncReplica.h"
#include <QNetworkAccessManager>
#include <QTimer>
#include <QUrl>
#include <functional>

class SyncClient : public QObject {
    Q_OBJECT
public:
    SyncClient(const QString& directory, QSqlDatabase db, QObject* parent = nullptr);
    bool linked() const { return !space.isEmpty(); }
    bool paused() const { return stopped; }
    bool busy() const { return running; }
    QString status() const { return message; }
    QUrl endpoint() const { return url; }
    QJsonObject conflicts() const { return replica.conflicts(); }
    std::function<bool()> editing;
    void pair(QUrl server, QString code = {});
    void invite();
    void sync();
    void pause(bool value);
    void leave();
    void forget();
    void resolve(const QString& key, bool useRemote);
signals:
    void updated();
    void applied();
    void invitation(const QString& code);
private:
    void post(QJsonObject request);
    void report(const QString& text);
    void finish(const QString& op, const QJsonObject& result);
    bool persist();
    bool bind();
    QString path, space, token, message;
    QUrl url;
    bool running = false, stopped = false, ready = false, waiting = false;
    int ticks = 0;
    SyncReplica replica;
    QNetworkAccessManager network;
    QTimer timer;
};
