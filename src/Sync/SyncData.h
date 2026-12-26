#pragma once
#include "Data/WorkScheduleCodec.h"
#include <QDate>
#include <QJsonValue>

namespace SyncData {
inline bool valid(const QString& key, const QJsonValue& data)
{
    const auto obj = data.toObject();
    if (key == "schedule")
        return isValidScheduleJson(obj) && isValidWorkSchedule(scheduleFromJson(obj))
            && scheduleToJson(scheduleFromJson(obj)) == obj;
    const auto date = QDate::fromString(key, Qt::ISODate);
    if (!date.isValid() || date.toString(Qt::ISODate) != key) return false;
    if (data.isNull()) return true; // Deletion, distinct from a missing delta.
    if (obj.size() != 6 || !obj["arrival"].isString() || !obj["departure"].isString()
        || !obj["average"].isBool() || !obj["exclude"].isBool()
        || !obj["note"].isString() || !obj["custom"].isString()) return false;
    const auto a = obj["arrival"].toString(), d = obj["departure"].toString();
    if (!a.isEmpty() || !d.isEmpty()) {
        for (const auto& t : {a, d}) {
            auto time = QTime::fromString(t, "hh:mm");
            if (!time.isValid() || time.toString("hh:mm") != t) return false;
        }
    }
    const auto custom = obj["custom"].toString();
    if (custom.isEmpty()) return true;
    const auto doc = QJsonDocument::fromJson(custom.toUtf8());
    return doc.isObject() && isValidScheduleJson(doc.object())
        && isValidWorkSchedule(scheduleFromJson(doc.object()));
}

inline QJsonValue item(const QJsonObject& values, const QString& key)
{
    return values.contains(key) ? values.value(key) : QJsonValue(QJsonValue::Null);
}

// Undefined means a choice is required. Never infer a common ancestor for two
// independently created records, even when some fields have their default value.
inline QJsonValue merge(const QString& key, QJsonValue base, QJsonValue local, QJsonValue remote)
{
    if (local == remote || local == base) return remote;
    if (remote == base) return local;
    if (base.isNull() && key == "schedule" && local == QJsonValue(scheduleToJson({}))) return remote;
    if (!base.isObject() || !local.isObject() || !remote.isObject()) return QJsonValue::Undefined;
    auto result = local.toObject();
    const auto origin = base.toObject(), other = remote.toObject();
    for (auto it = other.begin(); it != other.end(); ++it) {
        if (it.value() == origin.value(it.key()) || it.value() == result.value(it.key())) continue;
        if (result.value(it.key()) != origin.value(it.key())) return QJsonValue::Undefined;
        result[it.key()] = it.value();
    }
    return valid(key, result) ? QJsonValue(result) : QJsonValue(QJsonValue::Undefined);
}
}
