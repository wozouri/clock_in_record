#include "SyncClient.h"
#include <QCryptographicHash>
#include <QDir>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSaveFile>
#include <QDateTime>
#include <QWebSocket>

namespace {
bool validServer(const QUrl& url)
{
    return url.isValid() && !url.host().isEmpty() && url.userInfo().isEmpty()
        && (url.scheme() == "https" || url.scheme() == "http")
        && (url.path().isEmpty() || url.path() == "/") && !url.hasQuery() && !url.hasFragment()
        && url.port() != 0;
}
}

SyncClient::SyncClient(const QString& directory, QSqlDatabase db, QObject* parent)
    : QObject(parent), path(QDir(directory).filePath("sync.json")), replica(db)
{
    network.setProxy(QNetworkProxy::NoProxy);
    QFile f(path);
    if (f.exists()) {
        if (f.open(QIODevice::ReadOnly)) {
            const auto config = QJsonDocument::fromJson(f.readAll()).object();
            url = QUrl(config["url"].toString());
            space = config["space"].toString();
            token = config["token"].toString();
            stopped = config["paused"].toBool();
        }
        ready = bind();
        if (!ready) {
            stopped = true;
            report(tr("同步配置或数据库异常，请检查 sync.json"));
        } else if (stopped) report(tr("已暂停同步"));
    }
    connect(&timer, &QTimer::timeout, this, &SyncClient::tick);
    timer.start(500);
    QTimer::singleShot(0, this, &SyncClient::sync);
}

SyncClient::~SyncClient()
{
    closeEvents();
}

void SyncClient::closeEvents()
{
    if (events) {
        events->disconnect(this);
        events->abort();
        events->deleteLater();
        events = nullptr;
    }
    subscribed = false;
    online = 0;
}

void SyncClient::retryEvents()
{
    closeEvents();
    nextAttempt = QDateTime::currentSecsSinceEpoch() + retrySeconds;
    retrySeconds = qMin(30, retrySeconds * 2);
    emit updated();
}

void SyncClient::openEvents()
{
    if (!ready || stopped || !supportsEvents || events) return;
    const auto now = QDateTime::currentSecsSinceEpoch();
    if (now < nextAttempt) return;
    lastPong = lastPing = now;
    events = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    events->setProxy(QNetworkProxy::NoProxy);
    events->setMaxAllowedIncomingMessageSize(1024);
    events->setMaxAllowedIncomingFrameSize(1024);
    connect(events, &QWebSocket::disconnected, this, &SyncClient::retryEvents);
    connect(events, &QWebSocket::pong, this, [this] {
        lastPong = QDateTime::currentSecsSinceEpoch();
    });
    connect(events, &QWebSocket::textMessageReceived, this, [this](const QString& text) {
        const auto event = QJsonDocument::fromJson(text.toUtf8()).object();
        if (event["event"] == "ready") {
            subscribed = true;
            online = 1;
            retrySeconds = 1;
            // Catch changes committed between the last HTTP response and subscription.
            if (waiting || replica.dirty() || event["revision"].toInt(-1) != replica.revision())
                pending = true;
            emit updated();
        } else if (subscribed && event["event"] == "changed") {
            pending = true;
            if (!running && (!editing || !editing())) sync();
        } else if (subscribed && event["event"] == "presence") {
            online = event["online"].toInt();
            emit updated();
        }
    });
    auto endpoint = url.resolved(QUrl("/api/sync/v1/events"));
    endpoint.setScheme(url.scheme() == "https" ? "wss" : "ws");
    QNetworkRequest request(endpoint);
    request.setRawHeader("X-Sync-Space", space.toLatin1());
    request.setRawHeader("X-Sync-Token", token.toLatin1());
    events->open(request);
}

void SyncClient::tick()
{
    if (!ready || stopped) return;
    const auto now = QDateTime::currentSecsSinceEpoch();
    if (lastTick && (now - lastTick > 10 || now < lastTick)) {
        // Sleep or clock change: discard a potentially half-open connection.
        closeEvents();
        nextAttempt = 0;
        pending = true;
    }
    lastTick = now;
    if (events && now - lastPong >= (subscribed ? 45 : 10)) retryEvents();
    if (subscribed && now - lastPing >= 15) {
        lastPing = now;
        events->ping();
    }
    openEvents();
    if (running) return;
    // A notification received during editing or another exchange stays pending.
    if (pending && editing && editing()) return;
    const int pollTicks = subscribed && !waiting ? 600 : 20;
    if (pending || ++ticks >= pollTicks || (!waiting && replica.dirty())) sync();
}

bool SyncClient::bind()
{
    if (!validServer(url) || !QRegularExpression("\\A[a-f0-9]{32}\\z").match(space).hasMatch()
        || !QRegularExpression("\\A[a-f0-9]{64}\\z").match(token).hasMatch()) return false;
    const auto id = QCryptographicHash::hash((space + token).toLatin1(), QCryptographicHash::Sha256);
    return replica.open(QString::fromLatin1(id.toHex()));
}

bool SyncClient::persist()
{
    QSaveFile file(path);
    const auto data = QJsonDocument(QJsonObject{{"url", url.toString()}, {"space", space},
        {"token", token}, {"paused", stopped}}).toJson(QJsonDocument::Compact);
    if (!file.open(QIODevice::WriteOnly)) return false;
#ifdef Q_OS_UNIX
    if (!file.setPermissions(QFile::ReadOwner | QFile::WriteOwner)) return false;
#endif
    return file.write(data) == data.size() && file.commit();
}

void SyncClient::report(const QString& text)
{
    message = text;
    emit updated();
}

void SyncClient::pause(bool value)
{
    if (!ready || running) return;
    stopped = value;
    if (!persist()) {
        stopped = !value;
        return report(tr("无法保存暂停状态"));
    }
    if (stopped) {
        closeEvents();
        report(tr("已暂停同步"));
    } else sync();
}

void SyncClient::leave()
{
    if (ready && !running) post({{"op", "leave"}});
    else if (!running) forget();
}

void SyncClient::forget()
{
    if (running) return;
    if (QFile::exists(path) && !QFile::remove(path)) return report(tr("无法移除同步配置"));
    closeEvents();
    supportsEvents = pending = waiting = false;
    nextAttempt = lastTick = 0;
    retrySeconds = 1;
    ready = stopped = false;
    space.clear();
    token.clear();
    url = QUrl();
    report(tr("已移除本机关联，考勤数据已保留"));
}

void SyncClient::pair(QUrl server, QString code)
{
    if (running || linked()) return;
    if (!validServer(server)) return report(tr("请输入完整的服务器地址，例如 http://host:47980"));
    if (!code.isEmpty() && !QRegularExpression("\\A[0-9]{6}\\z").match(code).hasMatch())
        return report(tr("请输入六位配对码"));
    url = server;
    post({{"op", code.isEmpty() ? "create" : "join"}, {"code", code}});
}

void SyncClient::invite()
{
    if (ready && !running && !stopped) post({{"op", "invite"}});
}

void SyncClient::sync()
{
    if (!ready || stopped || running) return;
    ticks = 0;
    if (editing && editing()) {
        pending = waiting = true;
        return report(tr("正在编辑，保存或关闭编辑窗口后继续同步"));
    }
    QJsonObject request;
    pending = false;
    waiting = true;
    if (!replica.prepare(request)) return report(tr("读取本机考勤失败，请检查记录及数据库"));
    post(request);
}

void SyncClient::post(QJsonObject request)
{
    const auto op = request["op"].toString();
    if (linked()) request["space"] = space;
    QNetworkRequest req(url.resolved(QUrl("/api/sync/v1")));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    if (linked()) req.setRawHeader("X-Sync-Token", token.toLatin1());
    running = true;
    auto* reply = network.post(req, QJsonDocument(request).toJson(QJsonDocument::Compact));
    QTimer::singleShot(10000, reply, [reply] { if (reply->isRunning()) reply->abort(); });
    connect(reply, &QNetworkReply::finished, this, [this, op, reply] {
        reply->deleteLater();
        running = false;
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto result = QJsonDocument::fromJson(reply->readAll()).object();
        if (status != 200 || reply->error() != QNetworkReply::NoError || result.isEmpty()) {
            if (status == 403) {
                supportsEvents = false;
                closeEvents();
            }
            if (result["error"] == "https_required") return report(tr("服务器要求 HTTPS，请检查同步地址"));
            if (status == 403) return report(op == "join" ? tr("配对码无效或已过期") : tr("设备凭证无效，请检查同步服务"));
            if (status == 429) return report(tr("尝试过多，请在 5 分钟后重试"));
            if (status == 409) return report(tr("服务器版本回退，已阻止覆盖，请检查服务端数据"));
            if (status == 404) return report(tr("未找到同步接口，请确认服务版本和地址"));
            if (status) return report(tr("同步请求失败（HTTP %1），本机数据已保留").arg(status));
            return report(tr("连接失败：%1").arg(reply->errorString()));
        }
        finish(op, result);
    });
    emit updated();
}

void SyncClient::finish(const QString& op, const QJsonObject& result)
{
    if (op == "leave") {
        if (result["removed"].toBool()) forget();
        else report(tr("服务器没有确认移除设备"));
        return;
    }
    if (op == "create" || op == "join") {
        space = result["space"].toString();
        token = result["token"].toString();
        stopped = false;
        ready = bind() && persist();
        if (!ready) return report(tr("无法保存设备关联，请检查本机目录权限或服务器响应"));
        report(tr("已关联，正在合并历史记录"));
        sync();
        return;
    }
    if (op == "invite") {
        report(tr("已生成一次性配对码"));
        emit invitation(result["code"].toString());
        return;
    }
    if (editing && editing()) {
        pending = true;
        return report(tr("编辑结束后将重新同步"));
    }
    bool changed, retry;
    if (result["space"].toString() != space || !replica.receive(result, changed, retry))
        return report(tr("同步响应或写入异常，本机数据已保留"));
    if (changed) emit applied();
    waiting = false;
    supportsEvents = result["events"].toBool();
    if (supportsEvents) openEvents();
    else closeEvents();
    if (!conflicts().isEmpty()) report(tr("有 %1 项冲突待处理，其他记录正常同步").arg(conflicts().size()));
    else if (retry) report(tr("正在合并更改…"));
    else report(tr("已同步 · %1 台设备 · %2").arg(result["count"].toInt()).arg(QTime::currentTime().toString("hh:mm:ss")));
}

void SyncClient::resolve(const QString& key, bool useRemote)
{
    if (!ready || running || stopped) return;
    if (!replica.resolve(key, useRemote)) return report(tr("记录已变化，请重新同步后再选择"));
    if (useRemote) emit applied();
    sync();
}
