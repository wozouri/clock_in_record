#ifndef ATTENDANCESTORAGE_H
#define ATTENDANCESTORAGE_H

#include "Types/AttendanceTypes.h"
#include <QDate>
#include <QJsonObject>
class QSqlDatabase;
#include <QByteArray>
#include <QStringList>

// Centralizes SQLite access for attendance data.
class AttendanceStorage {
public:
    static bool initialize(QString& errorMessage);
    static WorkSchedule loadWorkSchedule();
    static void saveWorkSchedule(const WorkSchedule& schedule);

    static AttendanceRecord loadRecord(const QDate& date);
    static void saveRecord(const QDate& date, const AttendanceRecord& record);
    static bool trySaveRecord(const QDate& date, const AttendanceRecord& record);
    static void deleteRecord(const QDate& date);

    // Tests for a saved date, including dates with only a note.
    static bool hasArrivalRecord(const QDate& date);
    static QStringList recordedDates();
    static QByteArray createBackup(QString& errorMessage);

    // Synchronization uses the caller's SQLite transaction, including its cursor.
    static bool readSyncRows(const QSqlDatabase& db, QJsonObject& rows);
    static bool writeSyncRow(const QSqlDatabase& db, const QString& key, const QJsonValue& value);

    static void upsertCheckTimes(const QDate& date, const QString& checkIn, const QString& checkOut);

private:
    static QString dateKey(const QDate& date);
};

#endif // ATTENDANCESTORAGE_H
