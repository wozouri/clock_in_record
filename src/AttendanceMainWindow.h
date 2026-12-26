#ifndef ATTENDANCEMAINWINDOW_H
#define ATTENDANCEMAINWINDOW_H

#include "Types/AttendanceTypes.h"
#include "Update/UpdateChecker.h"
#include <ElaWindow.h>
#include <QLabel>
#include <QDate>
#include <QList>
#include <QMouseEvent>

class CustomCalendarWidget;
class WorkScheduleSettingsPage;
struct MonthlyAttendanceSnapshot;
class QAction;
class QDialog;
class QLabel;
class QPushButton;
class ElaContentDialog;
class ElaIconButton;
class ElaTeachingTip;
class ElaToolButton;
class QPropertyAnimation;
class QResizeEvent;
class QSpacerItem;
class QStackedWidget;
class UpdateChecker;
class AttendanceUpdateBar;
class BackupClient;

// 主窗口
class AttendanceMainWindow : public ElaWindow {
    Q_OBJECT
    friend class LegacyUiTests;

public:
    explicit AttendanceMainWindow(QWidget* parent = nullptr);

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void moveEvent(QMoveEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    Q_TAKEOVER_NATIVEEVENT_H

private slots:
    void onDateDoubleClicked(const QDate& date);
    void onQuickEditRequested(const QDate& date, bool focusDeparture);
    void onQuickEditSaveRequested(const QDate& date, const QTime& arrival, const QTime& departure);
    void onToggleWorkdayStatsRequested(const QDate& date);
    void onMonthChanged();
    void onDeleteRequested(const QList<QDate>& dates);
    void onDeleteSelectionRequested();

    void onImportJsonClicked();
    void onExportJsonClicked();
    void onWorkScheduleChanged(const WorkSchedule& schedule);
    void onSelectionChanged();
    void onCopySelectedClicked();
    void onCopyRequested(const QDate& date);
    void onApplyCopiedClicked();
    void onSelectAllCurrentMonthRequested();
    void onShowCurrentMonthRequested();

    void onCheckForUpdatesClicked();
    void onUpdateCheckFinished(const UpdateReleaseInfo& info, bool userInitiated);
    void onUpdateDownloadProgress(int percent);
    void onUpdateApplyReady(const QString& version);
    void onUpdateFailed(const QString& message);

private:
    struct AttendanceRecordState {
        bool exists = false;
        AttendanceRecord record;
    };

    struct AttendanceChange {
        QDate date;
        AttendanceRecordState before;
        AttendanceRecordState after;
    };

    struct AttendanceHistoryEntry {
        QString actionText;
        QList<AttendanceChange> changes;
        bool hasScheduleChange = false;
        WorkSchedule beforeSchedule;
        WorkSchedule afterSchedule;
    };

    void setupUI();
    void updateScreenLayout();
    void updateNavigationBarAppearance();
    void refreshMonthlyView();
    void updateBatchActionState();
    void updateContextTips(const QList<QDate>& dates);
    void refreshContextTipPositions();
    void showStatusMessage(const QString& message, int timeoutMs = 1200);
    AttendanceRecordState captureRecordState(const QDate& date) const;
    bool saveEditedRecord(const QDate& date, const AttendanceRecordState& before,
        const AttendanceRecord& record, const QString& successMessage);
    void applyRecordState(const QDate& date, const AttendanceRecordState& state);
    void pushHistoryEntry(const QString& actionText, const QList<AttendanceChange>& changes,
        const WorkSchedule* beforeSchedule = nullptr, const WorkSchedule* afterSchedule = nullptr);
    bool applyHistoryEntry(const AttendanceHistoryEntry& entry, bool useAfterState);
    void updateUndoRedoActionState();

    void deleteAttendanceRecord(const QDate& date);
    void deleteAttendanceRecords(const QList<QDate>& dates);
    void updateCalendarAppearance(const MonthlyAttendanceSnapshot& snapshot);
    void updateMonthlyStatistics(const MonthlyAttendanceSnapshot& snapshot);
    void scheduleStatsLabelPresentationUpdate();
    void updateStatsLabelPresentation();
    void copyRecord(const QDate& sourceDate);

    void processImportFile(const QString& filePath);
    void processExportFile(const QString& filePath);

    void setupUpdateUi();
    void setupBackupUi();
    void setupSettingsPageTransition();
    void updateSettingsOverlayGeometry();
    void onCentralPageChanged(int index);
    void startSettingsPageTransition(bool entering, QWidget* backdropPage);
    void cancelSettingsPageTransition();
    void finishSettingsPageTransition();
    void showAboutDialog();
    void showUpdateConfirmDialog();
    void startUpdateDownload();
    void closeUpdateProgressDialog();

    CustomCalendarWidget* m_calendar = nullptr;
    WorkScheduleSettingsPage* m_workScheduleSettingsPage = nullptr;
    QLabel* m_statsLabel = nullptr;
    QSpacerItem* m_toolbarStretch = nullptr;
    QPushButton* m_copySelectedButton = nullptr;
    QPushButton* m_applyCopiedButton = nullptr;
    QPushButton* m_deleteSelectedButton = nullptr;
    QPushButton* m_selectMonthButton = nullptr;
    QPushButton* m_showCurrentMonthButton = nullptr;
    ElaTeachingTip* m_copyContextTip = nullptr;
    ElaTeachingTip* m_applyContextTip = nullptr;
    ElaTeachingTip* m_statsContextTip = nullptr;
    bool m_isCalendarPointerInside = false;
    bool m_contextTipRefreshPending = false;
    bool m_statsLabelRefreshPending = false;
    QString m_monthlyStatsText;
    QString m_statsLabelFullText;
    QString m_statsLabelCompactText;
    QList<QDate> m_renderedCalendarDates;
    QAction* m_undoAction = nullptr;
    QAction* m_redoAction = nullptr;
    AttendanceRecord m_copiedRecord;
    QDate m_copiedFromDate;
    bool m_hasCopiedRecord = false;
    QList<AttendanceHistoryEntry> m_undoStack;
    QList<AttendanceHistoryEntry> m_redoStack;

#ifdef Q_OS_MACOS
    QAction* m_macUpdateAction = nullptr;
    QAction* m_macInstallAction = nullptr;
#endif
    UpdateChecker* m_updateChecker = nullptr;
    BackupClient* m_backupClient = nullptr;
    QWidget* m_updateToolsHost = nullptr;
    ElaToolButton* m_updateCheckButton = nullptr;
    ElaIconButton* m_updateIndicatorButton = nullptr;
    ElaIconButton* m_routeBackButton = nullptr;
    ElaIconButton* m_routeForwardButton = nullptr;
    QStackedWidget* m_centralStack = nullptr;
    QWidget* m_currentCentralPage = nullptr;
    QWidget* m_settingsRoutePage = nullptr;
    QWidget* m_settingsTransitionBackdrop = nullptr;
    QWidget* m_settingsOverlay = nullptr;
    QWidget* m_settingsTransitionBlocker = nullptr;
    QPropertyAnimation* m_settingsPageAnimation = nullptr;
    bool m_isSettingsPageTransitioning = false;
    bool m_isSettingsPageEntering = false;
    QDialog* m_updateProgressDialog = nullptr;
    QWidget* m_updateOverlay = nullptr;
    AttendanceUpdateBar* m_updateProgressBar = nullptr;
    QLabel* m_updateStatusLabel = nullptr;
    UpdateReleaseInfo m_availableUpdate;
    bool m_hasAvailableUpdate = false;
};

#endif // ATTENDANCEMAINWINDOW_H
