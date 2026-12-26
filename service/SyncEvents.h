#pragma once

#include "SyncStore.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonDocument>
#include <QSet>
#include <drogon/WebSocketController.h>
#include <map>

// HTTP commits and WebSocket callbacks run on the service's single Drogon IO thread.
class SyncEvents final : public drogon::WebSocketController<SyncEvents, false> {
    using Connection = drogon::WebSocketConnectionPtr;
    struct Subscriber { QString space; QByteArray device; };
    std::map<Connection, Subscriber> subscribers;
    SyncStore& store;
    const bool allowHttp;

    static QByteArray identity(const QString& token)
    {
        return QCryptographicHash::hash(token.toLatin1(), QCryptographicHash::Sha256);
    }

    void broadcast(const QString& space, const QJsonObject& event, const QByteArray& except = {})
    {
        const auto data = QJsonDocument(event).toJson(QJsonDocument::Compact).toStdString();
        for (const auto& [socket, peer] : subscribers)
            if (peer.space == space && peer.device != except) socket->send(data);
    }

    void presence(const QString& space)
    {
        QSet<QByteArray> online;
        for (const auto& entry : subscribers)
            if (entry.second.space == space) online.insert(entry.second.device);
        broadcast(space, {{"event", "presence"}, {"online", online.size()}});
    }

public:
    SyncEvents(SyncStore& store, bool allowHttp) : store(store), allowHttp(allowHttp) {}

    WS_PATH_LIST_BEGIN
    WS_PATH_ADD("/api/sync/v1/events", drogon::Get);
    WS_PATH_LIST_END

    void handleNewConnection(const drogon::HttpRequestPtr& request, const Connection& socket) override
    {
        const auto space = QString::fromStdString(request->getHeader("x-sync-space"));
        const auto token = QString::fromStdString(request->getHeader("x-sync-token"));
        if (!allowHttp && !request->isOnSecureConnection()) {
            socket->shutdown(drogon::CloseCode::kViolation, "https_required");
            return;
        }
        const auto auth = store.handle({}, {{"op", "subscribe"}, {"space", space}}, token,
                                       QDateTime::currentSecsSinceEpoch());
        if (auth.status != 200) {
            socket->shutdown(drogon::CloseCode::kViolation, "denied");
            return;
        }
        subscribers.emplace(socket, Subscriber{space, identity(token)});
        const QJsonObject ready{{"event", "ready"}, {"revision", auth.data["revision"]}};
        socket->send(QJsonDocument(ready).toJson(QJsonDocument::Compact).toStdString());
        presence(space);
    }

    void handleConnectionClosed(const Connection& socket) override
    {
        auto it = subscribers.find(socket);
        if (it == subscribers.end()) return;
        const auto space = it->second.space;
        subscribers.erase(it);
        presence(space);
    }

    void handleNewMessage(const Connection& socket, std::string&&,
                          const drogon::WebSocketMessageType& type) override
    {
        if (type == drogon::WebSocketMessageType::Text || type == drogon::WebSocketMessageType::Binary)
            socket->shutdown();
    }

    void committed(const QString& space, const QString& token)
    {
        broadcast(space, {{"event", "changed"}}, identity(token));
    }

    void revoked(const QString& space, const QString& token)
    {
        const auto device = identity(token);
        for (auto it = subscribers.begin(); it != subscribers.end();) {
            if (it->second.space == space && it->second.device == device) {
                auto socket = it->first;
                it = subscribers.erase(it);
                socket->shutdown();
            } else ++it;
        }
        presence(space);
        committed(space, token);
    }
};
