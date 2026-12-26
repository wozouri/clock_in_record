#include <QCoreApplication>
#include "BackupStore.h"
#include "SyncStore.h"
#include "SyncEvents.h"
#include "MacPublisher.h"
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSettings>

#include <drogon/drogon.h>
#include <trantor/utils/Logger.h>
#include <trantor/net/EventLoop.h>

#include <cstdio>
#include <mutex>

#ifdef Q_OS_WIN
#include <Windows.h>
#endif

namespace {

constexpr wchar_t kDefaultServiceName[] = L"AttendanceUpdateService";
constexpr wchar_t kServiceDisplayName[] = L"工时簿更新服务";
constexpr wchar_t kServiceDescription[] = L"为工时簿提供本地更新分发和数据库备份服务。";
constexpr int kDailyDownloadLimit = 50;

#ifdef Q_OS_WIN
SERVICE_STATUS_HANDLE g_serviceStatusHandle = nullptr;
SERVICE_STATUS g_serviceStatus{};
std::wstring g_serviceName = kDefaultServiceName;

void updateServiceStatus(DWORD currentState, DWORD exitCode = NO_ERROR, DWORD waitHint = 0);
#endif

QString exeDirPath()
{
    return QCoreApplication::applicationDirPath();
}

QString logFilePath()
{
    return QDir(exeDirPath()).filePath(QStringLiteral("logs/updateservice.log"));
}

void writeLog(const QString& message)
{
    const QString line = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd hh:mm:ss.zzz"))
        + QLatin1Char(' ') + message;
    QFile logFile(logFilePath());
    QDir().mkpath(QFileInfo(logFilePath()).absolutePath());
    if (logFile.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        logFile.write((line + QLatin1Char('\n')).toUtf8());
    }
    std::fprintf(stderr, "%s\n", line.toLocal8Bit().constData());
}

struct ServiceConfig {
    QString host;
    quint16 port = 47980;
    QString root;
    QString backupRoot;
    QString syncRoot, certificate, privateKey;
    quint16 tlsPort = 0;
    bool allowSyncHttp = true;
    bool syncEvents = true;
};

QString resolveUpdateRoot()
{
    QSettings settings(QDir(exeDirPath()).filePath(QStringLiteral("updateservice.ini")),
        QSettings::IniFormat);
    const QString configured = settings.value(QStringLiteral("service/root")).toString().trimmed();
    return configured.isEmpty() ? QDir(exeDirPath()).filePath(QStringLiteral("updates"))
                               : QDir::fromNativeSeparators(configured);
}

ServiceConfig loadConfig()
{
    ServiceConfig config;
    QSettings settings(QDir(exeDirPath()).filePath(QStringLiteral("updateservice.ini")),
        QSettings::IniFormat);
    config.host = settings.value(QStringLiteral("service/host"), QStringLiteral("127.0.0.1"))
                      .toString()
                      .trimmed();
    config.port = static_cast<quint16>(
        settings.value(QStringLiteral("service/port"), 47980).toUInt());
    config.root = resolveUpdateRoot();
    config.backupRoot = settings.value(QStringLiteral("service/backupRoot"),
        QDir(exeDirPath()).filePath(QStringLiteral("backups"))).toString().trimmed();
    if (config.backupRoot.isEmpty()) {
        config.backupRoot = QDir(exeDirPath()).filePath(QStringLiteral("backups"));
    }
    config.syncRoot = settings.value("sync/root", QDir(exeDirPath()).filePath("sync")).toString().trimmed();
    config.tlsPort = settings.value("sync/tlsPort", 0).toUInt();
    config.certificate = settings.value("sync/certificate").toString();
    config.privateKey = settings.value("sync/privateKey").toString();
    config.syncEvents = settings.value("sync/events", true).toBool();
    config.allowSyncHttp = settings.value("sync/allowHttp", true).toBool();
    return config;
}

bool isSafeArtifactName(const QString& name)
{
    if (name.isEmpty()) {
        return false;
    }
    for (const QChar character : name) {
        if (!character.isLetterOrNumber() && character != QLatin1Char('.')
            && character != QLatin1Char('-') && character != QLatin1Char('_')) {
            return false;
        }
    }
    return true;
}

bool isReleaseVersion(const QString& version)
{
    static const QRegularExpression expression(
        QStringLiteral("^v(\\d{4})\\.(\\d{2})\\.(\\d{2})$"));
    const QRegularExpressionMatch match = expression.match(version);
    return match.hasMatch()
        && QDate(match.captured(1).toInt(), match.captured(2).toInt(), match.captured(3).toInt())
               .isValid();
}

class DailyDownloadQuota {
public:
    void setStoragePath(const QString& storagePath)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_storagePath = storagePath;
        QSettings settings(m_storagePath, QSettings::IniFormat);
        m_day = settings.value(QStringLiteral("downloads/date")).toString();
        m_count = qMax(0, settings.value(QStringLiteral("downloads/count"), 0).toInt());
        resetIfNeeded();
    }

    bool tryConsume()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        resetIfNeeded();
        if (m_count >= kDailyDownloadLimit) {
            return false;
        }
        ++m_count;
        QSettings settings(m_storagePath, QSettings::IniFormat);
        settings.setValue(QStringLiteral("downloads/date"), m_day);
        settings.setValue(QStringLiteral("downloads/count"), m_count);
        settings.sync();
        return true;
    }

private:
    void resetIfNeeded()
    {
        const QString today = QDate::currentDate().toString(Qt::ISODate);
        if (m_day != today) {
            m_day = today;
            m_count = 0;
        }
    }

    std::mutex m_mutex;
    QString m_storagePath;
    QString m_day;
    int m_count = 0;
};

class UpdateHttpService {
public:
    bool configure()
    {
        m_config = loadConfig();
        if (m_config.host.isEmpty() || m_config.port == 0) {
            writeLog(QStringLiteral("invalid listen configuration"));
            return false;
        }

        QDir().mkpath(m_config.root);
        QDir().mkpath(QDir(m_config.root).filePath(QStringLiteral("packages")));
        QDir().mkpath(QDir(m_config.root).filePath(QStringLiteral("installers")));
        if (!QDir().mkpath(QFileInfo(logFilePath()).absolutePath())) {
            writeLog(QStringLiteral("unable to create service log directory"));
            return false;
        }
        m_downloadQuota.setStoragePath(
            QDir(m_config.root).filePath(QStringLiteral("download-quota.ini")));

        using namespace drogon;
        m_backups.setRoot(m_config.backupRoot);
        m_backups.prune();
        app().setClientMaxBodySize(BackupStore::maxBackupBytes);
        app().setLogPath(QDir(exeDirPath()).filePath(QStringLiteral("logs")).toStdString());
        app().setLogLevel(trantor::Logger::kInfo);
        app().setThreadNum(1);
        registerMacPublisher(m_config.root, QDir(exeDirPath()).filePath("publisher.pem"));
        app().registerHandler("/health", [this](const HttpRequestPtr& request,
                                           std::function<void(const HttpResponsePtr&)>&& callback) {
            Q_UNUSED(request);
            callback(textResponse(k200OK, QStringLiteral("ok"), QStringLiteral("text/plain")));
        }, {Get});
        app().registerHandler("/", [this](const HttpRequestPtr& request,
                                     std::function<void(const HttpResponsePtr&)>&& callback) {
            callback(downloadPageResponse(QString::fromStdString(request->getHeader("user-agent"))));
        }, {Get});
        app().registerHandler("/index.html", [this](const HttpRequestPtr& request,
                                               std::function<void(const HttpResponsePtr&)>&& callback) {
            callback(downloadPageResponse(QString::fromStdString(request->getHeader("user-agent"))));
        }, {Get});
        app().registerHandler("/assets/logo.svg", [this](const HttpRequestPtr& request,
                                                   std::function<void(const HttpResponsePtr&)>&& callback) {
            Q_UNUSED(request);
            callback(resourceResponse(QStringLiteral(":/download/logo.svg"),
                QStringLiteral("image/svg+xml")));
        }, {Get});
        app().registerHandler("/api/client/release", [this](const HttpRequestPtr& request,
                                                       std::function<void(const HttpResponsePtr&)>&& callback) {
            const auto target = request->getParameter("target");
            if (!target.empty() && target != "windows-x86_64" && target != "macos-arm64") {
                callback(textResponse(k400BadRequest, QStringLiteral(R"({"available":false})"), "application/json"));
                return;
            }
            const bool mac = target == "macos-arm64";
            auto response = mac ? macReleaseResponse() :
                fileBodyResponse(QDir(m_config.root).filePath("manifest.json"), "application/json; charset=utf-8");
            response->addHeader("Cache-Control", "no-store");
            callback(response);
        }, {Get});
        app().registerHandler("/packages/{1}", [this](const HttpRequestPtr& request,
                                                 std::function<void(const HttpResponsePtr&)>&& callback,
                                                 const std::string& name) {
            serveArtifact(request, std::move(callback), QStringLiteral("packages"),
                QString::fromStdString(name));
        }, {Get});
        app().registerHandler("/installers/{1}", [this](const HttpRequestPtr& request,
                                                   std::function<void(const HttpResponsePtr&)>&& callback,
                                                   const std::string& name) {
            serveArtifact(request, std::move(callback), QStringLiteral("installers"),
                QString::fromStdString(name));
        }, {Get});
        app().registerHandler("/api/backups", [this](const HttpRequestPtr& request,
            std::function<void(const HttpResponsePtr&)>&& callback) {
            const QString device = QString::fromStdString(request->getHeader("x-backup-device"));
            const QString key = QString::fromStdString(request->getHeader("x-backup-key"));
            const auto body = request->getBody();
            const BackupResult result = request->method() == Put
                ? m_backups.upload(device, key, QByteArray(body.data(), int(body.size())))
                : m_backups.list(device, key);
            callback(backupResponse(result));
        }, {Get, Put});
        app().registerHandler("/api/backups/{1}", [this](const HttpRequestPtr& request,
            std::function<void(const HttpResponsePtr&)>&& callback, const std::string& date) {
            const BackupResult result = m_backups.download(
                QString::fromStdString(request->getHeader("x-backup-device")),
                QString::fromStdString(request->getHeader("x-backup-key")), QString::fromStdString(date));
            if (result.status != 200) {
                callback(backupResponse(result));
                return;
            }
            auto response = HttpResponse::newHttpResponse();
            response->setContentTypeCode(CT_APPLICATION_OCTET_STREAM);
            response->setBody(result.data.toStdString());
            response->addHeader("Content-Disposition", "attachment; filename=attendance-" + date + ".db");
            response->addHeader("Cache-Control", "no-store");
            callback(response);
        }, {Get});
        m_sync.setRoot(m_config.syncRoot);
        auto events = std::make_shared<SyncEvents>(m_sync, m_config.allowSyncHttp);
        app().setClientMaxWebSocketMessageSize(1024);
        if (m_config.syncEvents) app().registerController(events);
        app().registerHandler("/api/sync/v1", [this, events](const HttpRequestPtr& request,
            std::function<void(const HttpResponsePtr&)>&& callback) {
            SyncResult result{403, {{"error", "https_required"}}};
            if (request->isOnSecureConnection() || m_config.allowSyncHttp) {
                const auto bytes = request->getBody();
                const auto body = QJsonDocument::fromJson(QByteArray(bytes.data(), int(bytes.size())));
                const auto token = QString::fromStdString(request->getHeader("x-sync-token"));
                const auto input = body.object();
                result = m_sync.handle(QString::fromStdString(request->peerAddr().toIp()), input,
                                       token, QDateTime::currentSecsSinceEpoch());
                if (m_config.syncEvents && result.status == 200) {
                    const auto space = input["space"].toString();
                    if (input["op"] == "exchange") result.data["events"] = true;
                    if (result.committed) events->committed(space, token);
                    if (input["op"] == "leave") events->revoked(space, token);
                    if (input["op"] == "join") events->committed(result.data["space"].toString(), {});
                }
            }
            auto response = textResponse(static_cast<HttpStatusCode>(result.status),
                QString::fromUtf8(QJsonDocument(result.data).toJson(QJsonDocument::Compact)),
                QStringLiteral("application/json; charset=utf-8"));
            response->addHeader("Cache-Control", "no-store");
            callback(response);
        }, {Post});
        if (m_config.tlsPort) {
            if (m_config.tlsPort == m_config.port || !QFileInfo(m_config.certificate).isFile()
                || !QFileInfo(m_config.privateKey).isFile()) {
                writeLog(QStringLiteral("Invalid sync TLS certificate, key or port"));
                return false;
            }
            app().addListener(m_config.host.toStdString(), m_config.tlsPort, true,
                m_config.certificate.toStdString(), m_config.privateKey.toStdString());
        }
        app().addListener(m_config.host.toStdString(), m_config.port);
        app().registerBeginningAdvice([this] {
            drogon::app().getLoop()->runEvery(60.0, [this] { m_backups.prune(); });
            writeLog(QStringLiteral("Drogon listener started on http://%1:%2")
                         .arg(m_config.host)
                         .arg(m_config.port));
#ifdef Q_OS_WIN
            if (g_serviceStatusHandle != nullptr) {
                updateServiceStatus(SERVICE_RUNNING);
            }
#endif
        });

        writeLog(QStringLiteral("update service listening on http://%1:%2, root=%3")
                     .arg(m_config.host)
                     .arg(m_config.port)
                     .arg(QDir::toNativeSeparators(m_config.root)));
        return true;
    }

private:
    static drogon::HttpResponsePtr backupResponse(const BackupResult& result)
    {
        const QJsonObject body{{QStringLiteral("error"), result.error},
            {QStringLiteral("backups"), result.entries},
            {QStringLiteral("date"), QDate::currentDate().toString(Qt::ISODate)}};
        auto response = textResponse(static_cast<drogon::HttpStatusCode>(result.status),
            QString::fromUtf8(QJsonDocument(body).toJson(QJsonDocument::Compact)),
            QStringLiteral("application/json; charset=utf-8"));
        response->addHeader("Cache-Control", "no-store");
        return response;
    }
    static drogon::HttpResponsePtr textResponse(drogon::HttpStatusCode status, const QString& body,
        const QString& contentType)
    {
        auto response = drogon::HttpResponse::newHttpResponse();
        response->setStatusCode(status);
        response->setContentTypeCode(drogon::CT_CUSTOM);
        response->setContentTypeString(contentType.toStdString());
        response->setBody(body.toUtf8().toStdString());
        return response;
    }

    static drogon::HttpResponsePtr resourceResponse(const QString& filePath, const QString& contentType)
    {
        QFile file(filePath);
        if (!file.open(QIODevice::ReadOnly)) {
            return textResponse(drogon::k404NotFound, QStringLiteral("not found"),
                QStringLiteral("text/plain"));
        }
        return textResponse(drogon::k200OK, QString::fromUtf8(file.readAll()), contentType);
    }

    static drogon::HttpResponsePtr fileBodyResponse(const QString& filePath, const QString& contentType)
    {
        QFile file(filePath);
        if (!file.open(QIODevice::ReadOnly)) {
            return textResponse(drogon::k404NotFound, QStringLiteral("{\"available\": false}"),
                QStringLiteral("application/json; charset=utf-8"));
        }
        return textResponse(drogon::k200OK, QString::fromUtf8(file.readAll()), contentType);
    }

    QJsonObject release(bool mac) const
    {
        const QDir root(m_config.root);
        QFile file(root.filePath(mac ? "manifest-macos.json" : "manifest.json"));
        if (!file.open(QIODevice::ReadOnly)) return {};
        auto manifest = QJsonDocument::fromJson(file.readAll()).object();
        const auto validFile = [&](const QString& key, const QString& prefix, const QString& suffix) {
            const QString path = manifest.value(key).toString();
            const QString name = path.mid(prefix.size());
            const QFileInfo info(root.filePath(path.mid(1)));
            return path.startsWith(prefix) && isSafeArtifactName(name)
                && name.endsWith(suffix, Qt::CaseInsensitive) && info.isFile() && !info.isSymLink();
        };
        if (!manifest["available"].toBool() || !isReleaseVersion(manifest["version"].toString())
            || !validFile("downloadUrl", "/packages/", ".zip")) return {};
        if (mac) {
            static const QRegularExpression digest("^[a-fA-F0-9]{64}$");
            if (manifest["target"].toString() != "macos-arm64"
                || !digest.match(manifest["sha256"].toString()).hasMatch()
                || !validFile("installerUrl", "/installers/", ".dmg")) return {};
        } else if (!validFile("installerUrl", "/installers/", ".exe")) {
            manifest.remove("installerUrl");
        }
        return manifest;
    }

    drogon::HttpResponsePtr macReleaseResponse() const
    {
        auto manifest = release(true);
        if (manifest.isEmpty()) manifest = {{"available", false}, {"target", "macos-arm64"}};
        return textResponse(drogon::k200OK, QString::fromUtf8(QJsonDocument(manifest).toJson(QJsonDocument::Compact)),
                            "application/json; charset=utf-8");
    }

    drogon::HttpResponsePtr downloadPageResponse(const QString& agent) const
    {
        const bool onMac = agent.contains("Macintosh") && !agent.contains("Mobile");
        const bool onWindows = agent.contains("Windows NT");
        const auto option = [this, onMac, onWindows](bool mac) {
            const auto manifest = release(mac);
            const QString name = mac ? "macOS" : "Windows";
            const auto url = manifest.value("installerUrl").toString(manifest.value("downloadUrl").toString());
            const bool recommended = !url.isEmpty() && (mac ? onMac : onWindows);
            const auto action = url.isEmpty() ? QStringLiteral("<span class='unavailable'>暂无下载</span>")
                : QStringLiteral("<a class='download' href='%1' aria-label='下载 %2 客户端'>"
                                 "<svg aria-hidden='true'><use href='#arrow'/></svg>下载</a>")
                      .arg(url.toHtmlEscaped(), name);
            return QStringLiteral("<section class='%1'><svg class='platform' aria-hidden='true'><use href='#%2'/></svg>"
                                  "<div><h2>%3<span class='version'>%4</span></h2><p>%5</p></div>%6</section>")
                .arg(recommended ? "recommended" : "", mac ? "mac" : "windows", name,
                     manifest.value("version").toString(QStringLiteral("尚未发布")).toHtmlEscaped(),
                     mac ? QStringLiteral("macOS 26.0+ · Apple Silicon") : QStringLiteral("Windows 10 / 11 · x64"), action);
        };
        QFile page(":/download/download.html");
        if (!page.open(QIODevice::ReadOnly)) return textResponse(drogon::k500InternalServerError, "Missing page", "text/plain");
        auto response = textResponse(drogon::k200OK, QString::fromUtf8(page.readAll()).arg(option(onMac), option(!onMac)),
                                     "text/html; charset=utf-8");
        response->addHeader("Vary", "User-Agent");
        response->addHeader("Cache-Control", "no-store");
        return response;
    }

    void serveArtifact(const drogon::HttpRequestPtr& request,
        std::function<void(const drogon::HttpResponsePtr&)>&& callback, const QString& directory,
        const QString& name)
    {
        if (!isSafeArtifactName(name)) {
            callback(textResponse(drogon::k400BadRequest, QStringLiteral("invalid artifact"),
                QStringLiteral("text/plain")));
            return;
        }
        const QString path = QDir(m_config.root).filePath(directory + QLatin1Char('/') + name);
        if (!QFileInfo(path).isFile()) {
            callback(textResponse(drogon::k404NotFound, QStringLiteral("not found"),
                QStringLiteral("text/plain")));
            return;
        }
        if (!m_downloadQuota.tryConsume()) {
            callback(textResponse(drogon::k429TooManyRequests,
                QStringLiteral("今天的客户端下载次数已达上限，请明天再试。"),
                QStringLiteral("text/plain; charset=utf-8")));
            return;
        }
        writeLog(QStringLiteral("GET /%1/%2 -> 200").arg(directory, name));
        callback(drogon::HttpResponse::newFileResponse(path.toStdString(), name.toStdString(),
            drogon::CT_APPLICATION_OCTET_STREAM, "", request));
    }

    ServiceConfig m_config;
    DailyDownloadQuota m_downloadQuota;
    BackupStore m_backups;
    SyncStore m_sync;
};

bool configureAndRunConsole()
{
    UpdateHttpService server;
    if (!server.configure()) {
        return false;
    }
    try {
        drogon::app().run();
        return true;
    } catch (const std::exception& exception) {
        writeLog(QStringLiteral("http server failed: %1").arg(QString::fromLocal8Bit(exception.what())));
        return false;
    }
}

#ifdef Q_OS_WIN

void updateServiceStatus(DWORD currentState, DWORD exitCode, DWORD waitHint)
{
    if (g_serviceStatusHandle == nullptr) {
        return;
    }
    g_serviceStatus.dwCurrentState = currentState;
    g_serviceStatus.dwWin32ExitCode = exitCode;
    g_serviceStatus.dwWaitHint = waitHint;
    g_serviceStatus.dwCheckPoint =
        (currentState == SERVICE_RUNNING || currentState == SERVICE_STOPPED) ? 0 : 1;
    SetServiceStatus(g_serviceStatusHandle, &g_serviceStatus);
}

void WINAPI serviceControlHandler(DWORD control)
{
    if (control == SERVICE_CONTROL_STOP || control == SERVICE_CONTROL_SHUTDOWN) {
        updateServiceStatus(SERVICE_STOP_PENDING, NO_ERROR, 5000);
        drogon::app().quit();
    }
}

void WINAPI serviceMainThunk(DWORD, LPWSTR*)
{
    g_serviceStatusHandle = RegisterServiceCtrlHandlerW(g_serviceName.c_str(), serviceControlHandler);
    if (g_serviceStatusHandle == nullptr) {
        return;
    }
    g_serviceStatus.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_serviceStatus.dwControlsAccepted = 0;
    updateServiceStatus(SERVICE_START_PENDING, NO_ERROR, 5000);

    UpdateHttpService server;
    try {
        if (!server.configure()) {
            updateServiceStatus(SERVICE_STOPPED, ERROR_SERVICE_SPECIFIC_ERROR);
            return;
        }
        g_serviceStatus.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
        drogon::app().run();
        updateServiceStatus(SERVICE_STOPPED);
    } catch (const std::exception& exception) {
        writeLog(QStringLiteral("service failed: %1").arg(QString::fromLocal8Bit(exception.what())));
        updateServiceStatus(SERVICE_STOPPED, ERROR_EXCEPTION_IN_SERVICE);
    }
}

bool runAsWindowsService()
{
    SERVICE_TABLE_ENTRYW serviceTable[] = {
        {g_serviceName.data(), &serviceMainThunk},
        {nullptr, nullptr},
    };
    if (StartServiceCtrlDispatcherW(serviceTable)) {
        return true;
    }
    if (GetLastError() == ERROR_FAILED_SERVICE_CONTROLLER_CONNECT) {
        return configureAndRunConsole();
    }
    writeLog(QStringLiteral("StartServiceCtrlDispatcherW failed: %1").arg(GetLastError()));
    return false;
}

bool installService(QString& message)
{
    wchar_t exePath[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) == 0) {
        message = QStringLiteral("无法获取服务程序路径。");
        return false;
    }
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE);
    if (manager == nullptr) {
        message = QStringLiteral("打开服务管理器失败（需要管理员权限）。");
        return false;
    }
    const std::wstring quotedExePath = L"\"" + std::wstring(exePath) + L"\"";
    SC_HANDLE service = CreateServiceW(manager, g_serviceName.c_str(), kServiceDisplayName,
        SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
        quotedExePath.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr);
    if (service == nullptr) {
        const DWORD error = GetLastError();
        CloseServiceHandle(manager);
        message = error == ERROR_SERVICE_EXISTS ? QStringLiteral("服务已存在。")
                                                : QStringLiteral("创建服务失败（错误码 %1）。").arg(error);
        return false;
    }
    SERVICE_DESCRIPTIONW description{};
    description.lpDescription = const_cast<LPWSTR>(kServiceDescription);
    ChangeServiceConfig2W(service, SERVICE_CONFIG_DESCRIPTION, &description);
    CloseServiceHandle(service);
    CloseServiceHandle(manager);
    message = QStringLiteral("服务安装成功。");
    return true;
}

bool uninstallService(QString& message)
{
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (manager == nullptr) {
        message = QStringLiteral("打开服务管理器失败（需要管理员权限）。");
        return false;
    }
    SC_HANDLE service = OpenServiceW(manager, g_serviceName.c_str(), SERVICE_ALL_ACCESS);
    if (service == nullptr) {
        CloseServiceHandle(manager);
        message = QStringLiteral("服务不存在。");
        return false;
    }
    SERVICE_STATUS status{};
    ControlService(service, SERVICE_CONTROL_STOP, &status);
    const bool deleted = DeleteService(service);
    CloseServiceHandle(service);
    CloseServiceHandle(manager);
    message = deleted ? QStringLiteral("服务卸载成功。") : QStringLiteral("删除服务失败。");
    return deleted;
}

bool startServiceProcess(QString& message)
{
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SERVICE_ALL_ACCESS);
    if (manager == nullptr) {
        message = QStringLiteral("打开服务管理器失败（需要管理员权限）。");
        return false;
    }
    SC_HANDLE service = OpenServiceW(manager, g_serviceName.c_str(), SERVICE_START | SERVICE_QUERY_STATUS);
    if (service == nullptr) {
        CloseServiceHandle(manager);
        message = QStringLiteral("服务尚未安装。");
        return false;
    }
    const bool started = StartServiceW(service, 0, nullptr);
    CloseServiceHandle(service);
    CloseServiceHandle(manager);
    message = started ? QStringLiteral("服务已启动。") : QStringLiteral("启动服务失败。");
    return started;
}

#endif

int run(int argc, char* argv[])
{
    for (int i = 1; i < argc; ++i) {
        const QString arg = QString::fromLocal8Bit(argv[i]);
#ifdef Q_OS_WIN
        if (arg == QStringLiteral("--install")) {
            QString message;
            const bool installed = installService(message);
            std::printf("%s\n", message.toLocal8Bit().constData());
            return installed ? 0 : 1;
        }
        if (arg == QStringLiteral("--uninstall")) {
            QString message;
            const bool uninstalled = uninstallService(message);
            std::printf("%s\n", message.toLocal8Bit().constData());
            return uninstalled ? 0 : 1;
        }
        if (arg == QStringLiteral("--start")) {
            QString message;
            const bool started = startServiceProcess(message);
            std::printf("%s\n", message.toLocal8Bit().constData());
            return started ? 0 : 1;
        }
#endif
        if (arg == QStringLiteral("--console")) {
            return configureAndRunConsole() ? 0 : 1;
        }
        if (arg == QStringLiteral("--help") || arg == QStringLiteral("-h")) {
            std::printf("AttendanceUpdateService - 工时簿本地更新分发服务\n"
                        "用法:\n"
                        "  AttendanceUpdateService                以服务模式运行（非 SCM 环境自动回退控制台）\n"
                        "  AttendanceUpdateService --console      前台控制台模式\n"
#ifdef Q_OS_WIN
                        "  AttendanceUpdateService --install      安装 Windows 服务（需管理员权限）\n"
                        "  AttendanceUpdateService --uninstall    卸载 Windows 服务\n"
                        "  AttendanceUpdateService --start        启动服务\n"
#endif
                        "\n配置文件: updateservice.ini（服务程序目录下）\n"
                        "  [service]\n  host=127.0.0.1\n  port=47980\n"
                        "  root=更新文件根目录（默认 updates）\n"
                        "  backupRoot=备份文件根目录（默认 backups）\n");
            return 0;
        }
    }

#ifdef Q_OS_WIN
    return runAsWindowsService() ? 0 : 1;
#else
    return configureAndRunConsole() ? 0 : 1;
#endif
}

}  // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("AttendanceUpdateService"));
    return run(argc, argv);
}
