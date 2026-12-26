#include "MacPublisher.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <drogon/drogon.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <memory>
#include <mutex>

namespace {
using namespace drogon;

HttpResponsePtr reply(int code, const QString& message)
{
    auto response = HttpResponse::newHttpResponse();
    response->setStatusCode(static_cast<HttpStatusCode>(code));
    response->addHeader("Cache-Control", "no-store");
    response->setContentTypeCode(CT_TEXT_PLAIN);
    response->setBody(message.toStdString());
    return response;
}

QString checksum(const QString& path)
{
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file)) return {};
    return QString::fromLatin1(hash.result().toHex());
}

class Publisher {
public:
    Publisher(const QString& root, const QString& keyPath) : dir(root)
    {
        QFile file(keyPath);
        if (!file.open(QIODevice::ReadOnly)) return;
        const auto pem = file.readAll();
        std::unique_ptr<BIO, decltype(&BIO_free)> bio(
            BIO_new_mem_buf(pem.constData(), pem.size()), BIO_free);
        if (bio) key.reset(PEM_read_bio_PUBKEY(bio.get(), nullptr, nullptr, nullptr));
    }

    HttpResponsePtr challenge()
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!key) return reply(403, "publisher_disabled");
        const auto now = QDateTime::currentSecsSinceEpoch();
        for (auto it = expires.begin(); it != expires.end();) {
            if (it.value() <= now) it = expires.erase(it);
            else ++it;
        }
        if (expires.size() >= 256) return reply(429, "busy");
        unsigned char bytes[32];
        if (RAND_bytes(bytes, sizeof bytes) != 1) return reply(500, "rng_error");
        auto nonce = QByteArray(reinterpret_cast<char*>(bytes), sizeof bytes).toHex();
        expires.insert(nonce, now + 90);
        return reply(200, QString::fromLatin1(nonce));
    }

    HttpResponsePtr handle(const HttpRequestPtr& request)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!key) return reply(403, "publisher_disabled");
        const auto body = request->getBody();
        const auto signature = QByteArray::fromBase64(
            QByteArray::fromStdString(request->getHeader("x-publisher-signature")));
        const auto first = body.find('\n');
        if (first == body.npos || first > 16384) return reply(400, "invalid_header");
        const auto meta = QJsonDocument::fromJson(QByteArray(body.data(), int(first))).object();
        const auto nonce = meta["nonce"].toString().toLatin1();
        std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
        if (expires.value(nonce) <= QDateTime::currentSecsSinceEpoch() || !ctx
            || EVP_DigestVerifyInit(ctx.get(), nullptr, EVP_sha256(), nullptr, key.get()) != 1
            || EVP_DigestVerifyUpdate(ctx.get(), body.data(), body.size()) != 1
            || EVP_DigestVerifyFinal(ctx.get(), reinterpret_cast<const unsigned char*>(signature.constData()),
                                    signature.size()) != 1)
            return reply(403, "invalid_or_expired_signature");
        expires.remove(nonce);
        const auto version = meta["version"].toString();
        const auto date = QDate::fromString(version.mid(1), "yyyy.MM.dd");
        if (!date.isValid() || version != "v" + date.toString("yyyy.MM.dd"))
            return reply(400, "invalid_version");

        const auto base = "AttendanceApp-" + version + "-macos-arm64";
        const auto zip = "packages/" + base + ".zip";
        const auto dmg = "installers/" + base + ".dmg";
        const auto action = meta["action"].toString();
        if (action == "upload") {
            const auto kind = meta["kind"].toString();
            if (kind != "zip" && kind != "dmg") return reply(400, "invalid_kind");
            const auto chunk = body.substr(first + 1);
            const int offset = meta["offset"].toInt(-1);
            if (offset < 0 || !chunk.size() || offset + chunk.size() > 512u * 1024 * 1024)
                return reply(400, "invalid_chunk");
            QFile file(dir.filePath("." + base + "." + kind + ".part"));
            if (QFileInfo(file).isSymLink()) return reply(409, "invalid_path");
            if (!file.open(QIODevice::WriteOnly | (offset ? QIODevice::Append : QIODevice::Truncate)))
                return reply(500, "open_failed");
            if (file.size() != offset) return reply(409, "wrong_offset");
            if (file.write(chunk.data(), chunk.size()) != qint64(chunk.size()) || !file.flush())
                return reply(500, "write_failed");
            return reply(200, "ok");
        }

        const auto path = dir.filePath("manifest-macos.json");
        QFile current(path);
        QJsonObject old;
        if (current.exists()) {
            if (!current.open(QIODevice::ReadOnly)) return reply(500, "manifest_unreadable");
            old = QJsonDocument::fromJson(current.readAll()).object();
            current.close();
            if (old.isEmpty()) return reply(409, "invalid_current_manifest");
        }
        if (action == "delete") {
            if (old["version"].toString() == version && !current.remove())
                return reply(500, "unpublish_failed");
            for (const auto& name : {zip, dmg, "." + base + ".zip.part", "." + base + ".dmg.part"})
                if (dir.exists(name) && !dir.remove(name)) return reply(500, "delete_failed");
            return reply(200, "ok");
        }

        QJsonObject manifest;
        if (action == "notes") {
            if (old["version"].toString() != version) return reply(409, "version_changed");
            manifest = old;
            manifest["notes"] = meta["notes"].toString();
        } else if (action == "publish") {
            manifest = meta["manifest"].toObject();
            if (manifest["version"].toString() != version || !manifest["available"].toBool()
                || manifest["target"].toString() != "macos-arm64"
                || manifest["downloadUrl"].toString() != "/" + zip
                || manifest["installerUrl"].toString() != "/" + dmg)
                return reply(400, "invalid_manifest");
            if (old["version"].toString() > version) return reply(409, "older_version");
            // Validate both before exposing either. Retrying after a rename failure is safe.
            for (const auto& name : {zip, dmg}) {
                const auto dest = dir.filePath(name);
                const auto part = dir.filePath("." + name.section('/', -1) + ".part");
                const auto expected = manifest[name == zip ? "sha256" : "installerSha256"].toString();
                if (QFileInfo(dest).isSymLink() || QFileInfo(part).isSymLink() || expected.size() != 64
                    || checksum(QFile::exists(dest) ? dest : part) != expected)
                    return reply(409, "checksum_or_version_conflict");
            }
            for (const auto& name : {zip, dmg}) {
                const auto part = "." + name.section('/', -1) + ".part";
                if (dir.exists(name)) dir.remove(part);
                else if (!dir.rename(part, name)) return reply(500, "rename_failed");
            }
        } else return reply(400, "invalid_action");

        QSaveFile output(path);
        const auto data = QJsonDocument(manifest).toJson();
        if (!output.open(QIODevice::WriteOnly) || output.write(data) != data.size() || !output.commit())
            return reply(500, "manifest_write_failed");
        return reply(200, "ok");
    }

private:
    QDir dir;
    std::mutex mutex;
    QHash<QByteArray, qint64> expires;
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key{nullptr, EVP_PKEY_free};
};
}

void registerMacPublisher(const QString& root, const QString& publicKeyPath)
{
    auto publisher = std::make_shared<Publisher>(root, publicKeyPath);
    app().registerHandler("/api/admin/macos/challenge", [publisher](const HttpRequestPtr&,
        std::function<void(const HttpResponsePtr&)>&& callback) {
        callback(publisher->challenge());
    }, {Get});
    app().registerHandler("/api/admin/macos", [publisher](const HttpRequestPtr& request,
        std::function<void(const HttpResponsePtr&)>&& callback) {
        callback(publisher->handle(request));
    }, {Post});
}
