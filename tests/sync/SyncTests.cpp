#include <QStandardPaths>
#include "SyncStore.h"
#include "Sync/SyncClient.h"
#include "Sync/SyncData.h"
#include "Data/AttendanceStorage.h"
#include <QTemporaryDir>
#include <QProcess>
#include <QSslConfiguration>
#include <QSslCertificate>
#include <QSqlQuery>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QWebSocket>
#include <QSignalSpy>

class SyncTests : public QObject {
    Q_OBJECT
    QTemporaryDir dir;
    QSqlDatabase a, b;
    const QString day = "2026-12-01";
    QJsonObject record{{"arrival", "09:00"}, {"departure", "18:00"}, {"average", true},
        {"exclude", true}, {"custom", ""}, {"note", "备注"}};
    QJsonValue row(const QSqlDatabase& db, const QString& key)
    {
        QJsonObject rows;
        if (!AttendanceStorage::readSyncRows(db, rows)) return QJsonValue::Undefined;
        return SyncData::item(rows, key);
    }
private slots:
    void initTestCase()
    {
        QVERIFY(dir.isValid());
        QStandardPaths::setTestModeEnabled(true);
        a = QSqlDatabase::addDatabase("QSQLITE", "attendance-storage");
        a.setDatabaseName(dir.filePath("a.db"));
        QVERIFY(a.open());
        QString error;
        QVERIFY(AttendanceStorage::initialize(error));
        QVERIFY(QSqlQuery(a).exec("DELETE FROM records"));
        const auto copy = AttendanceStorage::createBackup(error);
        QFile f(dir.filePath("b.db"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(copy), qint64(copy.size()));
        f.close();
        b = QSqlDatabase::addDatabase("QSQLITE", "other");
        b.setDatabaseName(f.fileName());
        QVERIFY(b.open());
    }

    void pairing()
    {
        SyncStore store;
        store.setRoot(dir.filePath("store"));
        const auto owner = store.handle("a", {{"op","create"}}, {}, 1).data;
        const auto token = owner["token"].toString();
        const QJsonObject request{{"op","invite"}, {"space",owner["space"]}};
        QCOMPARE(store.handle("a", request, "wrong", 1).status, 403);
        QJsonValue code = store.handle("a", request, token, 10).data["code"];
        QCOMPARE(code.toString().size(), 6);
        QJsonObject join{{"op","join"}, {"code",code}};
        QCOMPARE(store.handle("b", join, {}, 310).status, 403);
        join["code"] = store.handle("a", request, token, 311).data["code"];
        const auto guest = store.handle("b", join, {}, 312);
        QCOMPARE(guest.status, 200);
        QVERIFY(guest.data["token"].toString() != token);
        QCOMPARE(store.handle("b", join, {}, 313).status, 403);
        for (int i=0; i<8; ++i) QCOMPARE(store.handle("c", join, {}, 314).status, 403);
        QCOMPARE(store.handle("c", join, {}, 315).status, 429);
        QCOMPARE(store.handle("c", join, {}, 620).status, 403);
        QJsonObject bad{{"op","exchange"}, {"space",owner["space"]}, {"since",0},
            {"batch",QString(32,'a')}, {"changes",QJsonObject{{day,record},{"bad",record}}}};
        QCOMPARE(store.handle("a",bad,token,620).status,400);
        bad["changes"] = QJsonObject{};
        QCOMPARE(store.handle("a",bad,token,620).data["revision"].toInt(-1),0);
    }

    void retryAndRollback()
    {
        SyncStore server;
        server.setRoot(dir.filePath("retry"));
        const auto auth = server.handle("owner", {{"op","create"}}, {}, 10).data;
        auto exchange = [&](QJsonObject req) {
            req["space"] = auth["space"];
            return server.handle("owner", req, auth["token"].toString(), 11).data;
        };
        SyncReplica first(a);
        QVERIFY(first.open("test"));
        QVERIFY(AttendanceStorage::writeSyncRow(a, day, record));
        QJsonObject req;
        QVERIFY(first.prepare(req));
        QVERIFY(exchange(req)["accepted"].toBool());
        // Lost reply, local change, restart, idempotent resend.
        auto edited = record;
        edited["note"] = "新备注";
        QVERIFY(AttendanceStorage::writeSyncRow(a, day, edited));
        SyncReplica restarted(a);
        QVERIFY(restarted.open("test"));
        QJsonObject again;
        QVERIFY(restarted.prepare(again));
        QCOMPARE(again, req);
        bool changed, retry;
        auto reply = exchange(again);
        QCOMPARE(reply["revision"].toInt(), 1);
        QVERIFY(restarted.receive(reply, changed, retry));
        QVERIFY(!changed && retry);
        QVERIFY(restarted.prepare(req));
        QCOMPARE(req["changes"].toObject()[day].toObject(), edited);
        QVERIFY(restarted.receive(exchange(req), changed, retry));
        QVERIFY(!retry);
        QVERIFY(restarted.prepare(req));
        QVERIFY(exchange(req)["changes"].toObject().isEmpty());
        QVERIFY(QSqlQuery(a).exec("CREATE TRIGGER reject_sync BEFORE INSERT ON sync_v1 BEGIN SELECT RAISE(ABORT,'test'); END"));
        QJsonObject remote{{"revision",3},{"changes",QJsonObject{{day,QJsonValue::Null}}},{"accepted",false}};
        QVERIFY(!restarted.receive(remote,changed,retry));
        QCOMPARE(row(a,day).toObject(),edited);
        QVERIFY(QSqlQuery(a).exec("DROP TRIGGER reject_sync"));
        QVERIFY(restarted.receive(remote,changed,retry));
        QVERIFY(row(a,day).isNull());
    }

    void twoDevices()
    {
        const auto exe = qEnvironmentVariable("ATTENDANCE_BACKUP_TEST_SERVICE");
        if (exe.isEmpty()) QSKIP("Configure BUILD_UPDATE_SERVICE=ON to exercise HTTP");
        QTemporaryDir serverDir, left, right;
        const QString bin = serverDir.filePath("AttendanceUpdateService.exe");
        QVERIFY(QFile::copy(exe, bin));
        QTcpServer portFinder;
        QVERIFY(portFinder.listen(QHostAddress::LocalHost));
        const auto port = portFinder.serverPort();
        const QString tlsDir = qEnvironmentVariable("ATTENDANCE_TEST_TLS");
        QTcpServer tlsPortFinder;
        if (!tlsDir.isEmpty()) QVERIFY(tlsPortFinder.listen(QHostAddress::LocalHost));
        const auto tlsPort = tlsPortFinder.serverPort();
        tlsPortFinder.close();
        portFinder.close();
        QFile ini(serverDir.filePath("updateservice.ini"));
        QVERIFY(ini.open(QIODevice::WriteOnly));
        ini.write("[service]\nhost=127.0.0.1\nport=" + QByteArray::number(port) + "\n[sync]\n");
        if (!tlsDir.isEmpty()) {
            ini.write("allowHttp=false\n");
            const auto prefix = tlsDir.toUtf8() + "/";
            ini.write("tlsPort=" + QByteArray::number(tlsPort) + "\ncertificate=" + prefix
                + "server.crt\nprivateKey=" + prefix + "server.key\n");
            auto config = QSslConfiguration::defaultConfiguration();
            const auto ca = QSslCertificate::fromPath(tlsDir + "/ca.crt");
            QVERIFY(!ca.isEmpty());
            config.setCaCertificates(ca);
            QSslConfiguration::setDefaultConfiguration(config);
        }
        ini.close();
        QProcess server;
        server.setWorkingDirectory(serverDir.path());
        server.start(bin, {"--console"});
        QVERIFY(server.waitForStarted());
        QTcpSocket probe;
        for (int tries = 0; tries < 100; ++tries) {
            probe.connectToHost(QHostAddress::LocalHost, port);
            if (probe.waitForConnected(100)) break;
            QTest::qWait(30);
        }
        QVERIFY2(probe.state() == QAbstractSocket::ConnectedState, server.readAllStandardError().constData());
        probe.close();
        QUrl endpoint(QString("http://127.0.0.1:%1").arg(port));
        if (!tlsDir.isEmpty()) {
            SyncClient denied(left.path(), a);
            denied.pair(endpoint);
            QTRY_VERIFY(!denied.busy());
            QVERIFY(!denied.linked() && denied.status().contains("HTTPS"));
            endpoint = QUrl(QString("https://127.0.0.1:%1").arg(tlsPort));
        }
        QVERIFY(AttendanceStorage::writeSyncRow(a, day, record));
        auto other = record;
        other["note"] = "另一端";
        other["custom"] = "{\"workStart\":\"08:00\"}";
        const QString day2 = "2026-12-02";
        QVERIFY(AttendanceStorage::writeSyncRow(b,day2,other));
        QVERIFY(AttendanceStorage::writeSyncRow(b,day,other));
        SyncClient one(left.path(), a), two(right.path(), b);
        one.pair(endpoint);
        QTRY_VERIFY(!one.busy());
        QVERIFY2(one.linked(), qPrintable(one.status()));
        QFile credentials(left.filePath("sync.json"));
        QVERIFY(credentials.open(QIODevice::ReadOnly));
        const auto config = QJsonDocument::fromJson(credentials.readAll()).object();
        credentials.close();
        auto checkDenied = [&](QUrl url, const QByteArray& secret) {
            url.setScheme(url.scheme() == "https" ? "wss" : "ws");
            url.setPath("/api/sync/v1/events");
            QNetworkRequest req(url);
            req.setRawHeader("X-Sync-Space", config["space"].toString().toLatin1());
            req.setRawHeader("X-Sync-Token", secret);
            QWebSocket socket;
            socket.setProxy(QNetworkProxy::NoProxy);
            QSignalSpy received(&socket, &QWebSocket::textMessageReceived);
            QSignalSpy closed(&socket, &QWebSocket::disconnected);
            socket.open(req);
            QTRY_VERIFY_WITH_TIMEOUT(!closed.isEmpty(), 3000);
            QCOMPARE(socket.closeCode(), QWebSocketProtocol::CloseCodePolicyViolated);
            QCOMPARE(received.size(), 0);
        };
        checkDenied(endpoint, QByteArray(64, '0'));
        if (!tlsDir.isEmpty())
            checkDenied(QUrl(QString("http://127.0.0.1:%1").arg(port)), config["token"].toString().toLatin1());
        QString pin;
        connect(&one, &SyncClient::invitation, this, [&](QString code) { pin = code; });
        one.invite();
        QTRY_VERIFY(!pin.isEmpty());
        two.pair(endpoint, pin);
        QTRY_VERIFY(!two.busy());
        QVERIFY2(two.conflicts().contains(day), qPrintable(two.status()));
        QCOMPARE(row(b,day).toObject(),other);
        two.resolve(day, true);
        QTRY_VERIFY(!two.busy());
        QCOMPARE(row(b,day).toObject(),record);
        one.sync();
        QTRY_VERIFY(!one.busy());
        QCOMPARE(row(a,day2).toObject(),other);

        QTRY_COMPARE_WITH_TIMEOUT(one.onlineDevices(), 2, 3000);
        QTRY_COMPARE_WITH_TIMEOUT(two.onlineDevices(), 2, 3000);
        QVERIFY(one.realtime() && two.realtime());
        const QString pushed = "2026-12-04";
        QVERIFY(AttendanceStorage::writeSyncRow(a, pushed, record));
        QTRY_COMPARE_WITH_TIMEOUT(row(b, pushed).toObject(), record, 3000);
        bool editing = true;
        one.editing = [&editing] { return editing; };
        QVERIFY(AttendanceStorage::writeSyncRow(b, pushed, other));
        QTest::qWait(1200);
        QCOMPARE(row(a, pushed).toObject(), record);
        editing = false;
        QTRY_COMPARE_WITH_TIMEOUT(row(a, pushed).toObject(), other, 3000);
        one.editing = {};
        two.pause(true);
        QVERIFY(!two.realtime());
        QTRY_COMPARE_WITH_TIMEOUT(one.onlineDevices(), 1, 3000);
        auto morning = record, evening = record;
        morning["arrival"] = "08:45";
        evening["departure"] = "22:00";
        QVERIFY(AttendanceStorage::writeSyncRow(a,day,morning));
        QVERIFY(AttendanceStorage::writeSyncRow(b,day,evening));
        one.sync();
        QTRY_VERIFY(!one.busy());
        two.pause(false);
        QTRY_VERIFY(!two.busy());
        two.sync();
        QTRY_VERIFY(!two.busy());
        one.sync();
        QTRY_VERIFY(!one.busy());
        morning["departure"] = "22:00";
        QCOMPARE(row(a,day).toObject(),morning);
        QCOMPARE(row(b,day).toObject(),morning);

        one.pause(true);
        other["departure"] = "21:30";
        QVERIFY(AttendanceStorage::writeSyncRow(b,day,record));
        QVERIFY(AttendanceStorage::writeSyncRow(a,day,other));
        two.sync();
        QTRY_VERIFY(!two.busy());
        one.pause(false);
        QTRY_VERIFY(!one.busy());
        QVERIFY(one.conflicts().contains(day));
        one.resolve(day,false);
        QTRY_VERIFY(!one.busy());
        two.sync();
        QTRY_VERIFY(!two.busy());
        QCOMPARE(row(b,day).toObject(),other);
        QTRY_VERIFY(!one.busy() && !two.busy());
        two.pause(true);
        QVERIFY(two.paused());
        QVERIFY(AttendanceStorage::writeSyncRow(a,day,QJsonValue::Null));
        QVERIFY(AttendanceStorage::writeSyncRow(b,day,record));
        WorkSchedule schedule;
        schedule.workStartTime = QTime(8,10);
        AttendanceStorage::saveWorkSchedule(schedule);
        one.sync();
        QTRY_VERIFY(!one.busy());
        two.pause(false);
        QTRY_VERIFY(!two.busy());
        QVERIFY2(two.conflicts().contains(day), qPrintable(one.status()+" / "+two.status()));
        QCOMPARE(row(b,"schedule").toObject(),scheduleToJson(schedule));
        two.resolve(day,true);
        QTRY_VERIFY(!two.busy());
        QVERIFY(row(b,day).isNull());
        // A real outage must leave local writes intact. Restart the server and
        // recreate the second client from its on-disk credentials and cursor.
        server.kill();
        QVERIFY(server.waitForFinished());
        const QString offlineDay = "2026-12-03";
        QJsonObject note = record;
        note["arrival"] = "";
        note["departure"] = "";
        QVERIFY(AttendanceStorage::writeSyncRow(a,offlineDay,note));
        one.sync();
        QTRY_VERIFY(!one.busy());
        QVERIFY(one.status().startsWith(QStringLiteral("连接失败")));
        QCOMPARE(row(a,offlineDay).toObject(),note);
        two.pause(true);
        server.start(bin, {"--console"});
        QVERIFY(server.waitForStarted());
        QTRY_VERIFY_WITH_TIMEOUT(one.status().startsWith(QStringLiteral("已同步")), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(one.realtime(), 5000);
        {
            SyncClient resumed(right.path(),b);
            QVERIFY(resumed.linked() && resumed.paused());
            resumed.pause(false);
            QTRY_VERIFY(!resumed.busy());
            QCOMPARE(row(b,offlineDay).toObject(),note);
            resumed.leave();
            QTRY_VERIFY(!resumed.busy());
            QVERIFY(!resumed.linked());
        }
        one.sync();
        QTRY_VERIFY(!one.busy());
        QVERIFY(one.status().contains(QStringLiteral("1 台设备")));
        two.pause(false);
        QTRY_VERIFY(!two.busy());
        QVERIFY(two.status().contains(QStringLiteral("凭证无效")));
        two.forget();
        QTRY_VERIFY(!two.busy());
        QVERIFY(!two.linked());
        server.kill();
        QVERIFY(server.waitForFinished());
        QTRY_VERIFY(!one.realtime());
        // Simulate a legacy service that does not advertise WebSocket support.
        QVERIFY(ini.open(QIODevice::Append));
        ini.write("events=false\n");
        ini.close();
        server.start(bin, {"--console"});
        QVERIFY(server.waitForStarted());
        int requests = 0;
        auto countRequests = connect(&one, &SyncClient::updated, this, [&] {
            if (one.busy()) ++requests;
        });
        QTRY_VERIFY_WITH_TIMEOUT(requests >= 1 && !one.busy()
            && one.status().startsWith(QStringLiteral("已同步")), 15000);
        QVERIFY(!one.realtime());
        requests = 0;
        QElapsedTimer elapsed;
        elapsed.start();
        QTRY_VERIFY_WITH_TIMEOUT(requests >= 1 && !one.busy(), 13000);
        QVERIFY(elapsed.elapsed() >= 8500);
        disconnect(countRequests);
        QVERIFY(!one.realtime());
        server.kill();
        server.waitForFinished();
    }
};
QTEST_GUILESS_MAIN(SyncTests)
#include "SyncTests.moc"
