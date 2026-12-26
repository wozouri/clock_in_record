#pragma once
#include <QHash>
#include <QJsonObject>
#include <QMutex>

struct SyncResult {
    int status;
    QJsonObject data;
    bool committed = false;
};

class SyncStore {
public:
    void setRoot(const QString& path) { root = path; }
    SyncResult handle(const QString& peer, const QJsonObject& request, const QString& token,
                      qint64 now);
private:
    struct Invitation { QString space; qint64 expires; };
    struct Limit { qint64 until = 0; int attempts = 0; };
    QMutex lock;
    QString root;
    QHash<QString, Invitation> codes;
    QHash<QString, Limit> limits;
};
