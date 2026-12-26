#include "SyncReplica.h"
#include "SyncData.h"
#include "Data/AttendanceStorage.h"
#include <QSqlQuery>
#include <QSqlError>
#include <QUuid>

using SyncData::item;

qint64 SyncReplica::changeCount() const
{
    QSqlQuery query(db);
    return query.exec("SELECT total_changes()") && query.next() ? query.value(0).toLongLong() : -1;
}

bool SyncReplica::dirty() const
{
    return seen < 0 || changeCount() != seen;
}

bool SyncReplica::open(const QString& id)
{
    seen = -1;
    binding = id;
    state = {};
    QSqlQuery q(db);
    if (!q.exec("CREATE TABLE IF NOT EXISTS sync_v1 (binding TEXT PRIMARY KEY, state BLOB NOT NULL)"))
        return false;
    q.prepare("SELECT state FROM sync_v1 WHERE binding=?");
    q.addBindValue(id);
    if (!q.exec()) return false;
    if (!q.next()) return !q.lastError().isValid();
    state = QJsonDocument::fromJson(q.value(0).toByteArray()).object();
    return state["revision"].toInt(-1) >= 0 && state["base"].isObject() && state["conflicts"].isObject();
}

bool SyncReplica::commit(const QJsonObject& next, const QJsonObject& writes)
{
    if (!db.transaction()) return false;
    for (auto i = writes.begin(); i != writes.end(); ++i) {
        if (!SyncData::valid(i.key(), i.value()) || !AttendanceStorage::writeSyncRow(db, i.key(), i.value())) {
            db.rollback();
            return false;
        }
    }
    QSqlQuery q(db);
    q.prepare("INSERT OR REPLACE INTO sync_v1(binding,state) VALUES(?,?)");
    q.addBindValue(binding);
    q.addBindValue(QJsonDocument(next).toJson(QJsonDocument::Compact));
    if (!q.exec() || !db.commit()) {
        db.rollback();
        return false;
    }
    state = next;
    return true;
}

static QJsonObject differences(const QJsonObject& base, const QJsonObject& local,
                               const QJsonObject& conflicts)
{
    QJsonObject out;
    for (auto i = local.begin(); i != local.end(); ++i)
        if (!conflicts.contains(i.key()) && i.value() != base.value(i.key())) out[i.key()] = i.value();
    for (auto i = base.begin(); i != base.end(); ++i)
        if (!conflicts.contains(i.key()) && !local.contains(i.key())) out[i.key()] = QJsonValue::Null;
    return out;
}

bool SyncReplica::prepare(QJsonObject& request)
{
    const auto pending = state["pending"].toObject();
    if (!pending.isEmpty()) {
        request = pending;
        return true;
    }
    if (!dirty()) {
        request = {{"op", "exchange"}, {"since", state["revision"].toInt()}, {"changes", QJsonObject{}}};
        return true;
    }
    QJsonObject local;
    if (!AttendanceStorage::readSyncRows(db, local)) return false;
    const auto delta = differences(state["base"].toObject(), local, conflicts());
    for (auto i = delta.begin(); i != delta.end(); ++i)
        if (!SyncData::valid(i.key(), i.value())) return false;
    request = {{"op", "exchange"}, {"since", state["revision"].toInt()}, {"changes", delta}};
    if (!delta.isEmpty()) {
        request["batch"] = QUuid::createUuid().toString(QUuid::Id128);
        auto next = state;
        next["pending"] = request;
        next["revision"] = state["revision"].toInt();
        next["base"] = state["base"].toObject();
        next["conflicts"] = conflicts();
        if (!commit(next)) return false;
    }
    seen = changeCount();
    return true;
}

static void assign(QJsonObject& rows, const QString& key, const QJsonValue& value)
{
    if (value.isNull()) rows.remove(key);
    else rows[key] = value;
}

bool SyncReplica::receive(const QJsonObject& response, bool& changed, bool& retry)
{
    changed = retry = false;
    const int rev = response["revision"].toInt(-1);
    const int cursor = state["revision"].toInt();
    const bool accepted = response["accepted"].toBool();
    const auto sent = state["pending"].toObject()["changes"].toObject();
    const auto delta = response["changes"].toObject();
    if (rev < cursor || !response["changes"].isObject() || !response["accepted"].isBool()
        || (rev == cursor) != delta.isEmpty() || (accepted && sent.isEmpty())) return false;
    if (delta.isEmpty() && sent.isEmpty() && !dirty()) return true;

    QJsonObject local, writes;
    if (!AttendanceStorage::readSyncRows(db, local)) return false;
    auto base = state["base"].toObject();
    auto blocked = conflicts();
    if (accepted) {
        // A user may have edited again while this upload was in flight.
        for (auto i = sent.begin(); i != sent.end(); ++i) {
            if (!delta.contains(i.key())) return false;
            assign(base, i.key(), i.value());
        }
    }
    for (auto i = delta.begin(); i != delta.end(); ++i) {
        const auto key = i.key();
        const auto remote = i.value(), current = item(local, key);
        if (!SyncData::valid(key, remote)) return false;
        const auto merged = SyncData::merge(key, item(base, key), current, remote);
        const bool deletedElsewhere = !accepted && remote.isNull() && !base.contains(key) && !current.isNull();
        if (deletedElsewhere || merged.isUndefined() || (blocked.contains(key) && current != remote)) {
            blocked[key] = QJsonObject{{"local", current}, {"remote", remote}};
        } else {
            blocked.remove(key);
            if (current != merged) {
                writes[key] = merged;
                assign(local, key, merged);
            }
        }
        assign(base, key, remote);
    }
    for (const auto& key : blocked.keys()) {
        const auto current = item(local, key);
        if (current == item(base, key)) blocked.remove(key);
        else blocked[key] = QJsonObject{{"local", current}, {"remote", item(base, key)}};
    }
    const QJsonObject next{{"revision", rev}, {"base", base}, {"conflicts", blocked}};
    if ((next != state || !writes.isEmpty()) && !commit(next, writes)) return false;
    changed = !writes.isEmpty();
    retry = !differences(base, local, blocked).isEmpty();
    seen = retry ? -1 : changeCount();
    return true;
}

bool SyncReplica::resolve(const QString& key, bool useRemote)
{
    auto blocked = conflicts();
    if (!blocked.contains(key)) return false;
    QJsonObject local;
    const auto pair = blocked.take(key).toObject();
    if (!AttendanceStorage::readSyncRows(db, local) || item(local, key) != pair["local"]) return false;
    auto next = state;
    next["conflicts"] = blocked;
    QJsonObject writes;
    if (useRemote) writes[key] = pair["remote"];
    seen = -1;
    return commit(next, writes);
}
