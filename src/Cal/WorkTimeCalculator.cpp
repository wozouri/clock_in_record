#include "WorkTimeCalculator.h"

#include <algorithm>

namespace {

constexpr int kMsecsPerMinute = 60'000;
constexpr int kMsecsPerDay = 24 * 60 * kMsecsPerMinute;

int overlapMinutes(int rangeStart, int rangeEnd, int intervalStart, int intervalEnd)
{
    const int start = std::max(rangeStart, intervalStart);
    const int end = std::min(rangeEnd, intervalEnd);
    return std::max(0, end - start) / kMsecsPerMinute;
}

int breakMinutes(int start, int end, const WorkSchedule& schedule)
{
    int minutes = 0;
    if (schedule.lunchBreakEnabled && schedule.lunchBreakStart.isValid() && schedule.lunchBreakEnd.isValid()) {
        minutes += overlapMinutes(start, end,
            schedule.lunchBreakStart.msecsSinceStartOfDay(), schedule.lunchBreakEnd.msecsSinceStartOfDay());
    }
    if (schedule.dinnerBreakEnabled && schedule.dinnerBreakStart.isValid() && schedule.dinnerBreakEnd.isValid()) {
        minutes += overlapMinutes(start, end,
            schedule.dinnerBreakStart.msecsSinceStartOfDay(), schedule.dinnerBreakEnd.msecsSinceStartOfDay());
    }
    return minutes;
}

}

WorkTimeResult WorkTimeCalculator::calculateWorkTimeResult(
    const AttendanceRecord& record,
    const WorkSchedule& globalSchedule)
{
    const WorkSchedule& schedule = record.hasCustomSchedule ? record.customSchedule : globalSchedule;
    WorkTimeResult result;
    if (!record.hasWorkTimes() || record.arrivalTime == record.departureTime
        || !schedule.workStartTime.isValid() || !schedule.workEndTime.isValid()
        || schedule.workStartTime >= schedule.workEndTime) {
        return result;
    }

    const int arrival = record.arrivalTime.msecsSinceStartOfDay();
    const int departure = record.departureTime.msecsSinceStartOfDay()
        + (record.endsNextDay() ? kMsecsPerDay : 0);
    const int workStart = schedule.workStartTime.msecsSinceStartOfDay();
    const int workEnd = schedule.workEndTime.msecsSinceStartOfDay();

    result.lateMinutes = std::max(0, arrival - workStart) / kMsecsPerMinute;
    result.earlyLeaveMinutes = std::max(0, workEnd - departure) / kMsecsPerMinute;
    result.totalBreakMinutes = breakMinutes(arrival, departure, schedule);
    const int totalMinutesAtWork = (departure - arrival) / kMsecsPerMinute;
    result.actualWorkMinutes = std::max(0, totalMinutesAtWork - result.totalBreakMinutes);

    const int standardBreakMinutes = breakMinutes(workStart, workEnd, schedule);
    const int standardTotalMinutes = (workEnd - workStart) / kMsecsPerMinute;
    result.standardWorkMinutes = std::max(0, standardTotalMinutes - standardBreakMinutes);
    result.overtimeMinutes = result.actualWorkMinutes - result.standardWorkMinutes;
    if (!record.needAverageCal) {
        if (!record.excludeStandardOvertime) {
            result.overtimeMinutes = result.actualWorkMinutes;
        } else {
            const int insideStart = std::max(arrival, workStart);
            const int insideEnd = std::min(departure, workEnd);
            const int insideBreak = breakMinutes(insideStart, insideEnd, schedule);
            const int insideWork = overlapMinutes(arrival, departure, workStart, workEnd) - insideBreak;
            result.overtimeMinutes = std::max(0, result.actualWorkMinutes - insideWork);
        }
    }
    return result;
}
