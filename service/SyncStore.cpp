#include "SyncStore.h"
#include "Sync/SyncData.h"
#include <QCryptographicHash>
#include <QDir>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>

namespace {
QString randomHex(int count)
{
    QByteArray bytes(count, 0);
    for (auto& b : bytes) b = char(QRandomGenerator::system()->bounded(256));
    return QString::fromLatin1(bytes.toHex());
}
QString deviceId(const QString& token)
{
    return QString::fromLatin1(QCryptographicHash::hash(token.toLatin1(), QCryptographicHash::Sha256).toHex());
}
SyncResult error(int status, const char* reason)
{
    return {status, {{"error", QString::fromLatin1(reason)}}};
}
}

SyncResult SyncStore::handle(const QString& peer, const QJsonObject& request, const QString& token,
                             qint64 now)
{
    QMutexLocker guard(&lock);
    const auto op = request["op"].toString();
    const bool create = op == "create", join = op == "join";
    for (auto i = codes.begin(); i != codes.end();)
        i = i->expires <= now ? codes.erase(i) : ++i;
    if (create || join) {
        for (auto i = limits.begin(); i != limits.end();)
            i = i->until <= now ? limits.erase(i) : ++i;
        auto& limit = limits[peer + op];
        if (!limit.until) limit.until = now + 300;
        if (++limit.attempts > 8) return error(429, "rate_limit");
    }
    const auto code = request["code"].toString();
    if (join && !codes.contains(code)) return error(403, "invalid_code");
    const QString space = create ? randomHex(16) : join ? codes.value(code).space : request["space"].toString();
    static const QRegularExpression idPattern("\\A[0-9a-f]{32}\\z");
    if (!idPattern.match(space).hasMatch()) return error(403, "denied");
    if (root.isEmpty() || !QDir().mkpath(root)) return error(500, "storage");
    const auto path = QDir(root).filePath(space + ".json");
    QJsonObject state;
    if (!create) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) return error(403, "denied");
        state = QJsonDocument::fromJson(f.readAll()).object();
        if (!state["devices"].isObject() || !state["rows"].isObject() || state["revision"].toInt(-1) < 0)
            return error(500, "corrupt");
    } else {
        state = {{"revision", 0}, {"rows", QJsonObject{}}, {"devices", QJsonObject{}}};
    }
    auto devices = state["devices"].toObject();
    const auto device = deviceId(token);
    if (!create && !join && (token.size() != 64 || !devices.contains(device))) return error(403, "denied");
    if (op == "subscribe") return {200, {{"revision", state["revision"]}}};
    auto save = [&] {
        state["devices"] = devices;
        const auto data = QJsonDocument(state).toJson(QJsonDocument::Compact);
        if (data.size() > 20 * 1024 * 1024) return false;
        QSaveFile f(path);
        return f.open(QIODevice::WriteOnly) && f.write(data) == data.size() && f.commit();
    };
    if (create || join) {
        const auto secret = randomHex(32);
        devices[deviceId(secret)] = QString();
        if (!save()) return error(500, "storage");
        if (join) codes.remove(code);
        return {200, {{"space", space}, {"token", secret}, {"count", devices.size()}}};
    }
    if (op == "invite" || op == "leave") {
        for (auto i = codes.begin(); i != codes.end();)
            i = i->space == space ? codes.erase(i) : ++i;
        if (op == "leave") {
            devices.remove(device);
            if (!save()) return error(500, "storage");
            return {200, {{"removed", true}}};
        }
        QString pin;
        do {
            pin = QString::number(QRandomGenerator::system()->bounded(1000000)).rightJustified(6, '0');
        } while (codes.contains(pin));
        codes.insert(pin, {space, now + 300});
        return {200, {{"code", pin}, {"count", devices.size()}}};
    }
    if (op != "exchange" || !request["changes"].isObject()) return error(400, "bad_request");
    const int since = request["since"].toInt(-1);
    int revision = state["revision"].toInt();
    if (since < 0 || since > revision) return error(409, "revision");
    const auto changes = request["changes"].toObject();
    const auto batch = request["batch"].toString();
    auto rows = state["rows"].toObject();
    // A single writer commits the entire batch or returns the intervening changes.
    // Remember the last accepted batch so a lost reply can be retried after restart.
    const bool committed = !changes.isEmpty() && since == revision;
    if (committed) {
        if (!idPattern.match(batch).hasMatch() || devices.value(device).toString() == batch)
            return error(400, "bad_batch");
        ++revision;
        for (auto i = changes.begin(); i != changes.end(); ++i) {
            if (!SyncData::valid(i.key(), i.value())) return error(400, "invalid_record");
            rows[i.key()] = QJsonObject{{"rev", revision}, {"value", i.value()}};
        }
        state["revision"] = revision;
        state["rows"] = rows;
        devices[device] = batch;
        if (!save()) return error(507, "storage");
    }
    QJsonObject delta;
    if (revision != since) {
        for (auto i = rows.begin(); i != rows.end(); ++i) {
            const auto row = i.value().toObject();
            if (row["rev"].toInt() > since) delta[i.key()] = row["value"];
        }
    }
    return {200, {{"space", space}, {"revision", revision}, {"changes", delta},
        {"count", devices.size()}, {"accepted", !changes.isEmpty() && !batch.isEmpty()
            && devices.value(device).toString() == batch}}, committed};
}
