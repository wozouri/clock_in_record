#include "AttendanceStorage.h"
#include "WorkScheduleCodec.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QSettings>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QVariant>

#include <algorithm>

namespace {

constexpr auto kTimeFormat = "hh:mm";
constexpr auto kConnectionName = "attendance-storage";
constexpr auto kSchemaVersion = 6;
constexpr auto kCompatibleSchemaVersion = 6;

QTime readTime(const QString& value, const QTime& fallback)
{
    const QTime time = QTime::fromString(value, kTimeFormat);
    return time.isValid() ? time : fallback;
}

void logQueryError(const QSqlQuery& query, const QString& operation)
{
    qWarning() << "Attendance storage" << operation << "failed:" << query.lastError().text();
}

QSqlDatabase openDatabase()
{
    QSqlDatabase database;
    if (QSqlDatabase::contains(kConnectionName)) {
        database = QSqlDatabase::database(kConnectionName);
    }
    else {
        database = QSqlDatabase::addDatabase("QSQLITE", kConnectionName);
        const QString dataPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        QDir().mkpath(dataPath);
        database.setDatabaseName(QDir(dataPath).filePath("attendance.db"));
    }

    if (!database.isOpen() && !database.open()) {
        qWarning() << "Unable to open attendance database:" << database.lastError().text();
    }
    return database;
}

QStringList legacyRecordedDates(const QSettings& settings)
{
    QSet<QString> dates;
    for (const QString& key : settings.allKeys()) {
        if (!key.endsWith("/arrival")) {
            continue;
        }

        const QString dateText = key.section('/', 0, 0);
        if (QDate::fromString(dateText, "yyyy-MM-dd").isValid()) {
            dates.insert(dateText);
        }
    }

    QStringList result = dates.values();
    std::sort(result.begin(), result.end());
    return result;
}

WorkSchedule readLegacySchedule(const QSettings& settings, const QString& key)
{
    WorkSchedule schedule;
    schedule.workStartTime = readTime(settings.value(key + "/workStart").toString(), schedule.workStartTime);
    schedule.workEndTime = readTime(settings.value(key + "/workEnd").toString(), schedule.workEndTime);
    schedule.lunchBreakStart = readTime(settings.value(key + "/lunchStart").toString(), schedule.lunchBreakStart);
    schedule.lunchBreakEnd = readTime(settings.value(key + "/lunchEnd").toString(), schedule.lunchBreakEnd);
    schedule.dinnerBreakStart = readTime(settings.value(key + "/dinnerStart").toString(), schedule.dinnerBreakStart);
    schedule.dinnerBreakEnd = readTime(settings.value(key + "/dinnerEnd").toString(), schedule.dinnerBreakEnd);
    return schedule;
}

AttendanceRecord readLegacyRecord(const QSettings& settings, const QString& dateText)
{
    AttendanceRecord record;
    record.needAverageCal = settings.value(dateText + "/needAverageCal", record.needAverageCal).toBool();
    record.arrivalTime = readTime(settings.value(dateText + "/arrival").toString(), record.arrivalTime);
    record.departureTime = readTime(settings.value(dateText + "/departure").toString(), record.departureTime);
    return record;
}

bool writeWorkSchedule(QSqlDatabase database, const WorkSchedule& schedule)
{
    QSqlQuery query(database);
    query.prepare(
        "INSERT OR REPLACE INTO work_schedule "
        "(id, work_start, work_end, lunch_break_enabled, lunch_start, lunch_end, "
        "dinner_break_enabled, dinner_start, dinner_end, meal_allowance_time, "
        "show_meal_allowance_marker) "
        "VALUES (1, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
    query.addBindValue(schedule.workStartTime.toString(kTimeFormat));
    query.addBindValue(schedule.workEndTime.toString(kTimeFormat));
    query.addBindValue(schedule.lunchBreakEnabled);
    query.addBindValue(schedule.lunchBreakStart.toString(kTimeFormat));
    query.addBindValue(schedule.lunchBreakEnd.toString(kTimeFormat));
    query.addBindValue(schedule.dinnerBreakEnabled);
    query.addBindValue(schedule.dinnerBreakStart.toString(kTimeFormat));
    query.addBindValue(schedule.dinnerBreakEnd.toString(kTimeFormat));
    query.addBindValue(schedule.mealAllowanceTime.toString(kTimeFormat));
    query.addBindValue(schedule.showMealAllowanceMarker);
    if (!query.exec()) {
        logQueryError(query, QStringLiteral("saving work schedule"));
        return false;
    }
    return true;
}

bool writeRecord(QSqlDatabase database, const QDate& date, const AttendanceRecord& record)
{
    QSqlQuery query(database);
    query.prepare(
        "INSERT INTO records "
        "(record_date, need_average_cal, arrival_time, departure_time, note, exclude_standard_overtime, custom_schedule) "
        "VALUES (?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(record_date) DO UPDATE SET "
        "need_average_cal = excluded.need_average_cal, arrival_time = excluded.arrival_time, "
        "departure_time = excluded.departure_time, note = excluded.note, "
        "exclude_standard_overtime = excluded.exclude_standard_overtime, custom_schedule = excluded.custom_schedule");
    query.addBindValue(date.toString("yyyy-MM-dd"));
    query.addBindValue(record.needAverageCal);
    query.addBindValue(record.arrivalTime.isValid() ? record.arrivalTime.toString(kTimeFormat) : QStringLiteral(""));
    query.addBindValue(record.departureTime.isValid() ? record.departureTime.toString(kTimeFormat) : QStringLiteral(""));
    query.addBindValue(record.note.isNull() ? QStringLiteral("") : record.note);
    query.addBindValue(record.excludeStandardOvertime);
    const QString customJson = recordScheduleJson(record);
    query.addBindValue(customJson.isNull() ? QStringLiteral("") : customJson);
    if (!query.exec()) {
        logQueryError(query, QStringLiteral("saving record"));
        return false;
    }
    return true;
}

bool initializeSchema(QSqlDatabase database)
{
    QSqlQuery query(database);
    if (!query.exec("CREATE TABLE IF NOT EXISTS schema_info (key TEXT PRIMARY KEY, value TEXT NOT NULL)")) {
        logQueryError(query, QStringLiteral("creating schema metadata"));
        return false;
    }
    if (!query.exec(
            "CREATE TABLE IF NOT EXISTS records ("
            "record_date TEXT PRIMARY KEY NOT NULL, "
            "need_average_cal INTEGER NOT NULL DEFAULT 1, "
            "arrival_time TEXT NOT NULL, "
            "departure_time TEXT NOT NULL, "
            "note TEXT NOT NULL DEFAULT '', "
            "exclude_standard_overtime INTEGER NOT NULL DEFAULT 1, "
            "custom_schedule TEXT NOT NULL DEFAULT '')")) {
        logQueryError(query, QStringLiteral("creating records table"));
        return false;
    }
    if (!query.exec(
            "CREATE TABLE IF NOT EXISTS work_schedule ("
            "id INTEGER PRIMARY KEY CHECK(id = 1), "
            "work_start TEXT NOT NULL, work_end TEXT NOT NULL, "
            "lunch_break_enabled INTEGER NOT NULL, lunch_start TEXT NOT NULL, lunch_end TEXT NOT NULL, "
            "dinner_break_enabled INTEGER NOT NULL, dinner_start TEXT NOT NULL, dinner_end TEXT NOT NULL, "
            "meal_allowance_time TEXT NOT NULL DEFAULT '21:00', "
            "show_meal_allowance_marker INTEGER NOT NULL DEFAULT 0)")) {
        logQueryError(query, QStringLiteral("creating work schedule table"));
        return false;
    }
    return true;
}

bool migrateLegacySettings(QSqlDatabase database)
{
    QSettings legacy;
    const QStringList dates = legacyRecordedDates(legacy);

    WorkSchedule schedule;
    if (legacy.contains("schedule/workStart")) {
        schedule.workStartTime = readTime(legacy.value("schedule/workStart").toString(), schedule.workStartTime);
        schedule.workEndTime = readTime(legacy.value("schedule/workEnd").toString(), schedule.workEndTime);
        schedule.lunchBreakEnabled = legacy.value("schedule/lunchBreakEnabled", schedule.lunchBreakEnabled).toBool();
        schedule.lunchBreakStart = readTime(legacy.value("schedule/lunchStart").toString(), schedule.lunchBreakStart);
        schedule.lunchBreakEnd = readTime(legacy.value("schedule/lunchEnd").toString(), schedule.lunchBreakEnd);
        schedule.dinnerBreakEnabled = legacy.value("schedule/dinnerBreakEnabled", schedule.dinnerBreakEnabled).toBool();
        schedule.dinnerBreakStart = readTime(legacy.value("schedule/dinnerStart").toString(), schedule.dinnerBreakStart);
        schedule.dinnerBreakEnd = readTime(legacy.value("schedule/dinnerEnd").toString(), schedule.dinnerBreakEnd);
    }
    else if (!dates.isEmpty()) {
        schedule = readLegacySchedule(legacy, dates.last());
    }

    if (!database.transaction()) {
        qWarning() << "Unable to begin attendance database migration:" << database.lastError().text();
        return false;
    }

    bool success = writeWorkSchedule(database, schedule);
    for (const QString& dateText : dates) {
        const QDate date = QDate::fromString(dateText, "yyyy-MM-dd");
        success = writeRecord(database, date, readLegacyRecord(legacy, dateText)) && success;
    }

    QSqlQuery versionQuery(database);
    versionQuery.prepare("INSERT INTO schema_info (key, value) VALUES ('schema_version', ?)");
    versionQuery.addBindValue(kSchemaVersion);
    success = versionQuery.exec() && success;
    if (!success) {
        if (!versionQuery.isActive()) {
            logQueryError(versionQuery, QStringLiteral("recording schema version"));
        }
        database.rollback();
        return false;
    }
    if (!database.commit()) {
        qWarning() << "Unable to commit attendance database migration:" << database.lastError().text();
        return false;
    }
    return true;
}

bool migrateSchema(QSqlDatabase database, int currentVersion)
{
    if (currentVersion > kCompatibleSchemaVersion) {
        qWarning() << "Attendance database schema is newer than this application:" << currentVersion;
        return false;
    }
    if (currentVersion >= kSchemaVersion) {
        return true;
    }
    if (!database.transaction()) {
        qWarning() << "Unable to begin attendance database schema migration:" << database.lastError().text();
        return false;
    }

    bool success = true;
    if (currentVersion < 2) {
        QSqlQuery query(database);
        success = query.exec("ALTER TABLE records ADD COLUMN note TEXT NOT NULL DEFAULT ''");
        if (!success) {
            logQueryError(query, QStringLiteral("adding record note column"));
        }
    }
    if (success && currentVersion < 3) {
        QSqlQuery query(database);
        success = query.exec(
            "ALTER TABLE work_schedule ADD COLUMN meal_allowance_time TEXT NOT NULL DEFAULT '21:00'");
        if (!success) {
            logQueryError(query, QStringLiteral("adding meal allowance time"));
        }
    }
    if (success && currentVersion < 4) {
        QSqlQuery query(database);
        success = query.exec(
            "ALTER TABLE work_schedule ADD COLUMN show_meal_allowance_marker "
            "INTEGER NOT NULL DEFAULT 0");
        if (!success) {
            logQueryError(query, QStringLiteral("adding meal allowance marker setting"));
        }
    }

    if (success && currentVersion < 5) {
        QSqlQuery query(database);
        success = query.exec("ALTER TABLE records ADD COLUMN exclude_standard_overtime INTEGER NOT NULL DEFAULT 1");
        if (!success) logQueryError(query, QStringLiteral("adding statistics flag"));
    }
    if (success && currentVersion < 6) {
        QSqlQuery query(database);
        success = query.exec("ALTER TABLE records ADD COLUMN custom_schedule TEXT NOT NULL DEFAULT ''");
        if (!success) logQueryError(query, QStringLiteral("adding custom schedule"));
    }
    QSqlQuery versionQuery(database);
    versionQuery.prepare("UPDATE schema_info SET value = ? WHERE key = 'schema_version'");
    versionQuery.addBindValue(kSchemaVersion);
    success = versionQuery.exec() && success;
    if (!success) {
        if (!versionQuery.isActive()) {
            logQueryError(versionQuery, QStringLiteral("updating schema version"));
        }
        database.rollback();
        return false;
    }
    if (!database.commit()) {
        qWarning() << "Unable to commit attendance database schema migration:" << database.lastError().text();
        return false;
    }
    return true;
}

bool ensureInitialized(QSqlDatabase database)
{
    static bool initialized = false;
    static bool initializationFailed = false;
    if (initialized) {
        return true;
    }
    if (initializationFailed || !database.isOpen() || !initializeSchema(database)) {
        initializationFailed = true;
        return false;
    }

    QSqlQuery versionQuery(database);
    if (!versionQuery.exec("SELECT value FROM schema_info WHERE key = 'schema_version'")) {
        logQueryError(versionQuery, QStringLiteral("reading schema version"));
        initializationFailed = true;
        return false;
    }
    if (!versionQuery.next()) {
        if (!migrateLegacySettings(database)) {
            initializationFailed = true;
            return false;
        }
    }
    else if (!migrateSchema(database, versionQuery.value(0).toInt())) {
        initializationFailed = true;
        return false;
    }

    initialized = true;
    return true;
}

QSqlDatabase storageDatabase()
{
    QSqlDatabase database = openDatabase();
    if (!ensureInitialized(database)) {
        return QSqlDatabase();
    }
    return database;
}

}

bool AttendanceStorage::initialize(QString& errorMessage)
{
    errorMessage.clear();
    const QSqlDatabase database = storageDatabase();
    if (database.isOpen()) {
        return true;
    }
    const QSqlDatabase opened = openDatabase();
    QSqlQuery query(opened);
    if (query.exec("SELECT value FROM schema_info WHERE key = 'schema_version'")
        && query.next() && query.value(0).toInt() > kCompatibleSchemaVersion) {
        errorMessage = QStringLiteral("数据库结构版本为 %1，当前程序最多支持版本 %2，请安装较新的客户端。原数据未被删除。")
            .arg(query.value(0).toInt()).arg(kCompatibleSchemaVersion);
    } else {
        errorMessage = QStringLiteral("无法打开或初始化考勤数据库，请检查文件权限及数据库完整性。原数据未被删除。");
    }
    errorMessage += QStringLiteral("\n\n数据库路径：%1").arg(QDir::toNativeSeparators(opened.databaseName()));
    return false;
}

static bool readSchedule(const QSqlDatabase& database, WorkSchedule& schedule)
{
    if (!database.isOpen()) {
        return false;
    }

    QSqlQuery query(database);
    if (!query.exec(
            "SELECT work_start, work_end, lunch_break_enabled, lunch_start, lunch_end, "
            "dinner_break_enabled, dinner_start, dinner_end, meal_allowance_time, "
            "show_meal_allowance_marker "
            "FROM work_schedule WHERE id = 1")) {
        logQueryError(query, QStringLiteral("loading work schedule"));
        return false;
    }
    if (!query.next()) {
        return false;
    }

    schedule.workStartTime = readTime(query.value(0).toString(), schedule.workStartTime);
    schedule.workEndTime = readTime(query.value(1).toString(), schedule.workEndTime);
    schedule.lunchBreakEnabled = query.value(2).toBool();
    schedule.lunchBreakStart = readTime(query.value(3).toString(), schedule.lunchBreakStart);
    schedule.lunchBreakEnd = readTime(query.value(4).toString(), schedule.lunchBreakEnd);
    schedule.dinnerBreakEnabled = query.value(5).toBool();
    schedule.dinnerBreakStart = readTime(query.value(6).toString(), schedule.dinnerBreakStart);
    schedule.dinnerBreakEnd = readTime(query.value(7).toString(), schedule.dinnerBreakEnd);
    schedule.mealAllowanceTime = readTime(query.value(8).toString(), schedule.mealAllowanceTime);
    schedule.showMealAllowanceMarker = query.value(9).toBool();
    return true;
}

WorkSchedule AttendanceStorage::loadWorkSchedule()
{
    WorkSchedule schedule;
    readSchedule(storageDatabase(), schedule);
    return schedule;
}

void AttendanceStorage::saveWorkSchedule(const WorkSchedule& schedule)
{
    const QSqlDatabase database = storageDatabase();
    if (database.isOpen()) {
        writeWorkSchedule(database, schedule);
    }
}

AttendanceRecord AttendanceStorage::loadRecord(const QDate& date)
{
    AttendanceRecord record;
    const QSqlDatabase database = storageDatabase();
    if (!database.isOpen()) {
        return record;
    }

    QSqlQuery query(database);
    query.prepare("SELECT need_average_cal, arrival_time, departure_time, note, exclude_standard_overtime, custom_schedule FROM records WHERE record_date = ?");
    query.addBindValue(dateKey(date));
    if (!query.exec()) {
        logQueryError(query, QStringLiteral("loading record"));
        return record;
    }
    if (!query.next()) {
        return record;
    }

    record.needAverageCal = query.value(0).toBool();
    record.arrivalTime = QTime::fromString(query.value(1).toString(), kTimeFormat);
    record.departureTime = QTime::fromString(query.value(2).toString(), kTimeFormat);
    record.note = query.value(3).toString();
    record.excludeStandardOvertime = query.value(4).toBool();
    record.customScheduleJson = query.value(5).toString();
    const auto custom = QJsonDocument::fromJson(record.customScheduleJson.toUtf8());
    record.hasCustomSchedule = custom.isObject() && !custom.object().isEmpty();
    if (record.hasCustomSchedule) record.customSchedule = scheduleFromJson(custom.object());
    return record;
}

void AttendanceStorage::saveRecord(const QDate& date, const AttendanceRecord& record)
{
    trySaveRecord(date, record);
}

bool AttendanceStorage::trySaveRecord(const QDate& date, const AttendanceRecord& record)
{
    const QSqlDatabase database = storageDatabase();
    return database.isOpen() && writeRecord(database, date, record);
}

void AttendanceStorage::deleteRecord(const QDate& date)
{
    const QSqlDatabase database = storageDatabase();
    if (!database.isOpen()) {
        return;
    }

    QSqlQuery query(database);
    query.prepare("DELETE FROM records WHERE record_date = ?");
    query.addBindValue(dateKey(date));
    if (!query.exec()) {
        logQueryError(query, QStringLiteral("deleting record"));
    }
}

bool AttendanceStorage::hasArrivalRecord(const QDate& date)
{
    const QSqlDatabase database = storageDatabase();
    if (!database.isOpen()) {
        return false;
    }

    QSqlQuery query(database);
    query.prepare("SELECT 1 FROM records WHERE record_date = ? LIMIT 1");
    query.addBindValue(dateKey(date));
    if (!query.exec()) {
        logQueryError(query, QStringLiteral("checking record"));
        return false;
    }
    return query.next();
}

QStringList AttendanceStorage::recordedDates()
{
    QStringList dates;
    const QSqlDatabase database = storageDatabase();
    if (!database.isOpen()) {
        return dates;
    }

    QSqlQuery query(database);
    if (!query.exec("SELECT record_date FROM records ORDER BY record_date")) {
        logQueryError(query, QStringLiteral("listing records"));
        return dates;
    }
    while (query.next()) {
        dates.append(query.value(0).toString());
    }
    return dates;
}

void AttendanceStorage::upsertCheckTimes(const QDate& date, const QString& checkIn, const QString& checkOut)
{
    AttendanceRecord record = loadRecord(date);
    if (!record.hasWorkTimes()) {
        record.arrivalTime = AttendanceRecord{}.arrivalTime;
        record.departureTime = AttendanceRecord{}.departureTime;
    }
    const QTime arrival = QTime::fromString(checkIn, kTimeFormat);
    const QTime departure = QTime::fromString(checkOut, kTimeFormat);
    if (arrival.isValid()) {
        record.arrivalTime = arrival;
    }
    if (departure.isValid()) {
        record.departureTime = departure;
    }
    saveRecord(date, record);
}

QString AttendanceStorage::dateKey(const QDate& date)
{
    return date.toString("yyyy-MM-dd");
}

QByteArray AttendanceStorage::createBackup(QString& errorMessage)
{
    errorMessage.clear();
    const QSqlDatabase database = storageDatabase();
    if (!database.isOpen()) {
        errorMessage = QStringLiteral("无法打开考勤数据库，备份已取消。");
        return {};
    }
    QTemporaryDir temporary;
    if (!temporary.isValid()) {
        errorMessage = QStringLiteral("无法创建备份临时目录。");
        return {};
    }
    const QString path = temporary.filePath(QStringLiteral("attendance.db"));
    QSqlQuery query(database);
    // SQLite 创建一致快照，包含全部表；不能直接复制可能正在写入的数据库文件。
    query.prepare(QStringLiteral("VACUUM INTO ?"));
    query.addBindValue(path);
    if (!query.exec()) {
        errorMessage = QStringLiteral("生成数据库备份失败：%1").arg(query.lastError().text());
        return {};
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        errorMessage = QStringLiteral("无法读取数据库备份。");
        return {};
    }
    const QByteArray data = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        errorMessage = QStringLiteral("读取数据库备份失败。");
        return {};
    }
    return data;
}

bool AttendanceStorage::readSyncRows(const QSqlDatabase& db, QJsonObject& rows)
{
    WorkSchedule schedule;
    if (!readSchedule(db, schedule)) return false;
    rows = {{"schedule", scheduleToJson(schedule)}};
    QSqlQuery query(db);
    if (!query.exec("SELECT record_date,arrival_time,departure_time,need_average_cal,"
                    "exclude_standard_overtime,note,custom_schedule FROM records")) return false;
    while (query.next()) {
        rows[query.value(0).toString()] = QJsonObject{
            {"arrival", query.value(1).toString()}, {"departure", query.value(2).toString()},
            {"average", query.value(3).toBool()}, {"exclude", query.value(4).toBool()},
            {"note", query.value(5).toString()}, {"custom", query.value(6).toString()}};
    }
    return !query.lastError().isValid();
}

bool AttendanceStorage::writeSyncRow(const QSqlDatabase& db, const QString& key, const QJsonValue& value)
{
    const auto row = value.toObject();
    if (key == "schedule") return writeWorkSchedule(db, scheduleFromJson(row));
    if (value.isNull()) {
        QSqlQuery query(db);
        query.prepare("DELETE FROM records WHERE record_date=?");
        query.addBindValue(key);
        return query.exec();
    }
    AttendanceRecord record;
    record.arrivalTime = QTime::fromString(row["arrival"].toString(), kTimeFormat);
    record.departureTime = QTime::fromString(row["departure"].toString(), kTimeFormat);
    record.needAverageCal = row["average"].toBool();
    record.excludeStandardOvertime = row["exclude"].toBool();
    record.note = row["note"].toString();
    record.customScheduleJson = row["custom"].toString();
    return writeRecord(db, QDate::fromString(key, Qt::ISODate), record);
}
