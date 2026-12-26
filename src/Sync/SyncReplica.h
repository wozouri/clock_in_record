#pragma once
#include <QSqlDatabase>
#include <QJsonObject>

// Only called on the SQLite connection's owning thread. A persistent baseline
// makes every local write path (including import, delete and undo) syncable.
class SyncReplica {
public:
    explicit SyncReplica(QSqlDatabase db) : db(db) {}
    bool open(const QString& binding);
    bool prepare(QJsonObject& request);
    bool receive(const QJsonObject& response, bool& changed, bool& retry);
    bool resolve(const QString& key, bool useRemote);
    QJsonObject conflicts() const { return state["conflicts"].toObject(); }
    bool dirty() const;
    int revision() const { return state["revision"].toInt(); }
private:
    bool commit(const QJsonObject& next, const QJsonObject& writes = {});
    qint64 changeCount() const;
    QSqlDatabase db;
    QString binding;
    QJsonObject state;
    qint64 seen = -1;
};
