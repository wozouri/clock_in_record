#include "AttendanceMainWindow.h"
#ifdef Q_OS_MACOS
#include "Utils/MacWindow.h"
#include <QMenuBar>
#include <QMenu>
#endif
#include "Utils/AppTheme.h"
#include "Utils/CustomCalendarWidget.h"
#include "Utils/CalendarWorkspace.h"
#include "Backup/BackupClient.h"
#include "Sync/SyncClient.h"
#include "Sync/SyncDialog.h"
#include <QInputDialog>
#include <QJsonObject>
#include <QStandardPaths>
#include <QDir>
#include "Utils/TimeSettingDialog.h"
#include "Utils/WorkScheduleSettingsPage.h"
#include "Data/AttendanceJsonService.h"
#include "Data/WorkScheduleCodec.h"
#include "Data/AttendanceStatsService.h"
#include "Data/AttendanceStorage.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QSplitter>
#include <QLocale>
#include <QTextCharFormat>
#include <QMessageBox>
#include <QPushButton>
#include <QFileDialog>
#include <QIcon>
#include <QApplication>
#include <QAction>
#include <QKeySequence>
#include <QSettings>
#include <QTimer>
#include <ElaContentDialog.h>
#include <QTextBrowser>
#include <QTextBlock>
#include <QTextCursor>
#include <QAbstractTextDocumentLayout>
#include <QtMath>
#include <ElaDialog.h>
#include <ElaIconButton.h>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPropertyAnimation>
#include <QResizeEvent>
#include <QStackedWidget>
#include <QVariantAnimation>
#include <QScreen>
#include "Utils/ScreenLayout.h"
#include <ElaToolButton.h>
#include <ElaIcon.h>
#include <ElaAppBar.h>
#include <ElaMessageBar.h>
#include <ElaNavigationBar.h>
#include <ElaPushButton.h>
#include <ElaTeachingTip.h>
#include <ElaTheme.h>
#include "Update/UpdateChecker.h"
#include <algorithm>
#include <memory>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
constexpr int kMinimumWindowWidth = 1120;
constexpr int kMinimumWindowHeight = 720;
constexpr QSize kQuickEditIconSize(36, 18);
constexpr bool kShowCopyRecordPreview = false;

class StatusMessageFocusFilter final : public QObject {
public:
    explicit StatusMessageFocusFilter(QWidget* owner) : QObject(owner) {
        qApp->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        // Ela shows the tool window inside its constructor.
        if (event->type() == QEvent::Polish) {
            auto* bar = qobject_cast<ElaMessageBar*>(watched);
            if (bar && bar->parentWidget() == parent()) {
                bar->setAttribute(Qt::WA_ShowWithoutActivating);
                bar->setWindowFlag(Qt::WindowDoesNotAcceptFocus);
            }
        }
        return false;
    }
};

QIcon quickEditSwitchIcon(bool enabled)
{
    QPixmap icon(kQuickEditIconSize * 2);
    icon.setDevicePixelRatio(2);
    icon.fill(Qt::transparent);
    QPainter painter(&icon);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(AppTheme::color(enabled ? AppTheme::Color::Today : AppTheme::Color::Border));
    painter.drawRoundedRect(QRectF(6, 2, 28, 14), 7, 7);
    painter.setBrush(Qt::white);
    painter.drawEllipse(QRectF(enabled ? 22 : 8, 4, 10, 10));
    painter.end();
    return QIcon(icon);
}

bool recordsEqual(const AttendanceRecord& lhs, const AttendanceRecord& rhs) {
    return lhs.needAverageCal == rhs.needAverageCal
        && lhs.arrivalTime == rhs.arrivalTime
        && lhs.departureTime == rhs.departureTime
        && lhs.note == rhs.note
        && lhs.excludeStandardOvertime == rhs.excludeStandardOvertime
        && lhs.hasCustomSchedule == rhs.hasCustomSchedule
        && (!lhs.hasCustomSchedule || workSchedulesEqual(lhs.customSchedule, rhs.customSchedule));
}

QString savedRecordMessage(const QDate& date) {
    return QStringLiteral("已保存 %1 的考勤记录").arg(date.toString(QStringLiteral("yyyy-MM-dd")));
}

QString recordSummaryHtml(const AttendanceRecord& record) {
    if (!record.hasWorkTimes()) return QStringLiteral("仅备注");
    const QString workdayMarker = record.needAverageCal
        ? QStringLiteral("<span style='font-size:16px; font-weight:600; color:#238653;'>&#10003;</span>")
        : QStringLiteral("<span style='font-size:16px; font-weight:600; color:#94a3b8;'>&#9675;</span>");
    return QString(
        "<span style='font-size:13px; font-weight:600; color:#1769aa;'>&#8595; %1</span>"
        "<span style='color:#9ab4ca;'>&nbsp;&nbsp;</span>"
        "<span style='font-size:13px; font-weight:600; color:#6a54a3;'>&#8593; %2</span>"
        "<span style='color:#9ab4ca;'>&nbsp;&nbsp;</span>%3")
        .arg(record.arrivalTime.toString("hh:mm"))
        .arg(record.departureDisplayText())
        .arg(workdayMarker);
}

QString recordTipSummary(const QDate& date, const AttendanceRecord& record) {
    if (!record.hasWorkTimes())
        return QStringLiteral("%1    仅备注").arg(date.toString(QStringLiteral("yyyy.M.d")));
    const QString workdayMarker = record.needAverageCal
        ? QStringLiteral("工作日")
        : QStringLiteral("非工作日");
    return QStringLiteral("%1    %2    %3    %4")
        .arg(date.toString(QStringLiteral("yyyy.M.d")),
             record.arrivalTime.toString(QStringLiteral("hh:mm")),
             record.departureDisplayText(),
             workdayMarker);
}

// 叠加在 ElaTeachingTip 上的呼吸灯描边层：蓝色圆角边框周期性明暗，让悬浮提示更醒目。
class TipGlowBorder final : public QWidget {
public:
    explicit TipGlowBorder(ElaTeachingTip* tip)
        : QWidget(tip), m_tip(tip) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setGeometry(tip->rect());
        tip->installEventFilter(this);
        raise();
        auto* breath = new QVariantAnimation(this);
        breath->setDuration(1600);
        breath->setLoopCount(-1);
        breath->setKeyValueAt(0.0, 0.0);
        breath->setKeyValueAt(0.5, 1.0);
        breath->setKeyValueAt(1.0, 0.0);
        connect(breath, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
            m_breath = value.toDouble();
            update();
        });
        breath->start();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == parentWidget() && event->type() == QEvent::Resize) {
            setGeometry(0, 0, parentWidget()->width(), parentWidget()->height());
        }
        return QWidget::eventFilter(watched, event);
    }

    void paintEvent(QPaintEvent*) override {
        // 与 ElaTeachingTip 绘制保持一致：本体 = 窗口内缩 8px 的 8px 圆角矩形，
        // 尾巴 = 从本体边缘中心伸出的 8px 三角。
        const QRect bodyRect = rect().adjusted(8, 8, -8, -8);
        const QColor glowColor(23, 105, 170);
        const double factor = 0.5 + 0.5 * m_breath;  // 呼吸系数 0.5..1.0

        const QPainterPath shape = silhouettePath(bodyRect);

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setBrush(Qt::NoBrush);
        // 三层外晕：宽度递减、浓度递增，叠出柔和光晕
        const struct HaloPass {
            double width;
            int alpha;
        } passes[] = {{7.0, 26}, {5.0, 48}, {3.0, 85}};
        for (const HaloPass& pass : passes) {
            QColor color = glowColor;
            color.setAlpha(int(pass.alpha * factor));
            painter.setPen(QPen(color, pass.width));
            painter.drawPath(shape);
        }
        // 主描边贴住本体轮廓
        QColor mainColor = glowColor;
        mainColor.setAlpha(int(200 * factor));
        painter.setPen(QPen(mainColor, 2));
        painter.drawPath(shape);
    }

private:
    QPainterPath silhouettePath(const QRect& bodyRect) const {
        QPainterPath path;
        path.addRoundedRect(bodyRect, 8, 8);
        const int tailSize = 8;
        QPainterPath tail;
        switch (resolveTail()) {
            case ElaTeachingTip::Bottom: {
                const int cx = width() / 2;
                const int by = bodyRect.bottom();
                tail.moveTo(cx - tailSize, by);
                tail.lineTo(cx, by + tailSize);
                tail.lineTo(cx + tailSize, by);
                tail.closeSubpath();
                break;
            }
            case ElaTeachingTip::Top: {
                const int cx = width() / 2;
                const int ty = bodyRect.top();
                tail.moveTo(cx - tailSize, ty);
                tail.lineTo(cx, ty - tailSize);
                tail.lineTo(cx + tailSize, ty);
                tail.closeSubpath();
                break;
            }
            case ElaTeachingTip::Left: {
                const int lx = bodyRect.left();
                const int cy = height() / 2;
                tail.moveTo(lx, cy - tailSize);
                tail.lineTo(lx - tailSize, cy);
                tail.lineTo(lx, cy + tailSize);
                tail.closeSubpath();
                break;
            }
            case ElaTeachingTip::Right: {
                const int rx = bodyRect.right();
                const int cy = height() / 2;
                tail.moveTo(rx, cy - tailSize);
                tail.lineTo(rx + tailSize, cy);
                tail.lineTo(rx, cy + tailSize);
                tail.closeSubpath();
                break;
            }
            default:
                break;
        }
        return tail.isEmpty() ? path : path.united(tail);
    }

    // 复刻 ElaTeachingTip 的 Auto 尾向解析，保证描边和提示自身尾巴同向。
    ElaTeachingTip::TailPosition resolveTail() const {
        if (m_tip->getTailPosition() != ElaTeachingTip::Auto) {
            return m_tip->getTailPosition();
        }
        QWidget* target = m_tip->getTarget();
        if (!target) {
            return ElaTeachingTip::Bottom;
        }
        const QPoint topLeft = target->mapToGlobal(QPoint(0, 0));
        QScreen* screen = QApplication::screenAt(topLeft);
        if (!screen) {
            return ElaTeachingTip::Bottom;
        }
        const QRect screenGeo = screen->availableGeometry();
        const QRect targetRect(topLeft, target->size());
        const QSize tipSize = size();
        const int margin = 12;
        const int spaceAbove = targetRect.top() - screenGeo.top() - margin - tipSize.height();
        const int spaceBelow = screenGeo.bottom() - targetRect.bottom() - margin - tipSize.height();
        const int spaceLeft = targetRect.left() - screenGeo.left() - margin - tipSize.width();
        const int spaceRight = screenGeo.right() - targetRect.right() - margin - tipSize.width();
        const int centerY = targetRect.center().y();
        const bool horizontalFits = (centerY - tipSize.height() / 2 >= screenGeo.top())
            && (centerY + tipSize.height() / 2 <= screenGeo.bottom());
        const int unavailable = -1000000000;
        struct Candidate {
            ElaTeachingTip::TailPosition position;
            int space;
        };
        const Candidate candidates[] = {
            {ElaTeachingTip::Bottom, spaceAbove},
            {ElaTeachingTip::Top, spaceBelow},
            {ElaTeachingTip::Right, horizontalFits ? spaceLeft : unavailable},
            {ElaTeachingTip::Left, horizontalFits ? spaceRight : unavailable},
        };
        const Candidate* best = &candidates[0];
        for (const Candidate& candidate : candidates) {
            if (candidate.space > best->space) {
                best = &candidate;
            }
        }
        return best->position;
    }

    ElaTeachingTip* m_tip = nullptr;
    double m_breath = 0.0;
};

void attachTipGlow(ElaTeachingTip* tip) {
    new TipGlowBorder(tip);
}

// 工具栏锚定的提示优先上/下展开（不遮挡同行按钮），仅按屏幕上下空间取舍；
// 实在放不下时由 ElaTeachingTip 自身的边界钳制兜底。
ElaTeachingTip::TailPosition preferredTipTail(ElaTeachingTip* tip) {
    QWidget* target = tip->getTarget();
    if (!target) {
        return ElaTeachingTip::Bottom;
    }
    const QPoint topLeft = target->mapToGlobal(QPoint(0, 0));
    QScreen* screen = QApplication::screenAt(topLeft);
    if (!screen) {
        return ElaTeachingTip::Bottom;
    }
    const QRect screenGeo = screen->availableGeometry();
    const QRect targetRect(topLeft, target->size());
    const int tipHeight = qMax(52, qMax(tip->height(), tip->sizeHint().height()));
    const int needed = tipHeight + 12;
    const int spaceAbove = targetRect.top() - screenGeo.top();
    const int spaceBelow = screenGeo.bottom() - targetRect.bottom();
    if (spaceAbove >= needed && spaceBelow < needed) {
        return ElaTeachingTip::Bottom;
    }
    if (spaceBelow >= needed && spaceAbove < needed) {
        return ElaTeachingTip::Top;
    }
    return spaceAbove >= spaceBelow ? ElaTeachingTip::Bottom : ElaTeachingTip::Top;
}

void scheduleContextTipShow(ElaTeachingTip* tip) {
    tip->setProperty("contextTipRequested", true);
    QTimer::singleShot(0, tip, [tip] {
        if (!tip->property("contextTipRequested").toBool()) {
            return;
        }
        tip->ensurePolished();
        tip->adjustSize();
        tip->setTailPosition(preferredTipTail(tip));
        tip->showTip();
    });
}

void hideContextTip(ElaTeachingTip* tip) {
    if (!tip) {
        return;
    }
    tip->setProperty("contextTipRequested", false);
    tip->closeTip();
}

}  // namespace

// 自绘下载进度条（参考 LUBAN ClientUpdateProgressBar）：8px 高，无文字，方形填充。
// 定义在全局命名空间，与 AttendanceMainWindow.h 中的前置声明匹配。
class AttendanceUpdateBar final : public QWidget {
public:
    explicit AttendanceUpdateBar(QWidget* parent = nullptr)
        : QWidget(parent) {
        setFixedHeight(8);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void setPercent(int percent) {
        const int boundedPercent = qBound(0, percent, 100);
        if (m_percent != boundedPercent) {
            m_percent = boundedPercent;
            update();
        }
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.fillRect(rect(), AppTheme::color(AppTheme::Color::Border));
        if (m_percent > 0) {
            const int filledWidth = qRound(width() * m_percent / 100.0);
            painter.fillRect(QRect(0, 0, filledWidth, height()),
                QColor(QStringLiteral("#2E6FD8")));
        }
    }

private:
    int m_percent = 0;
};

AttendanceMainWindow::AttendanceMainWindow(QWidget* parent) : ElaWindow(parent) {
    setWindowTitle(QStringLiteral("工时簿 %1").arg(QCoreApplication::applicationVersion()));
    setMinimumSize(1040, 680);
    resize(1182, 800);

    setAppBarHeight(48);
    setIsNavigationBarEnable(true);
    setNavigationBarWidth(260);
    setIsAllowPageOpenInNewWindow(false);
    setIsCentralStackedWidgetTransparent(true);
    setUserInfoCardVisible(false);
    setNavigationSearchVisible(false);
    if (auto* navigationBar = findChild<ElaNavigationBar*>()) {
        // 启动时直接显示图标栏，避免先展开再播放收起动画。
        navigationBar->setDisplayMode(ElaNavigationType::Compact, false);
    }
    setNavigationBarDisplayMode(ElaNavigationType::Compact);
#ifdef Q_OS_MACOS
    setWindowButtonFlags(ElaAppBarType::NoneButtonHint);
    configureMacWindow(this);
#else
    setWindowButtonFlags(ElaAppBarType::RouteBackButtonHint
        | ElaAppBarType::MinimizeButtonHint
        | ElaAppBarType::CloseButtonHint);

#endif
    setupUI();

    updateNavigationBarAppearance();

    m_updateChecker = new UpdateChecker(this);
    setupUpdateUi();
    setupBackupUi();
    auto* sync = new SyncClient(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation),
        QSqlDatabase::database("attendance-storage"), this);
    sync->editing = [this] {
        auto* modal = QApplication::activeModalWidget();
        return (modal && modal->objectName() != "syncDialog")
            || m_calendar->hasQuickEdit() || m_workScheduleSettingsPage->hasPendingChanges();
    };
    connect(m_workScheduleSettingsPage, &WorkScheduleSettingsPage::syncRequested, this, [this, sync] {
        if (m_workScheduleSettingsPage->hasPendingChanges()) {
            QMessageBox::information(this, QStringLiteral("多设备同步"), QStringLiteral("请先保存设置，再管理同步。"));
            return;
        }
        showSyncDialog(this, sync);
    });
    auto updateSyncStatus = [this, sync, notified = false]() mutable {
        const bool conflict = sync->linked() && !sync->conflicts().isEmpty();
        m_workScheduleSettingsPage->setSyncStatus(sync->status(), conflict);
        if (conflict && !notified && !QApplication::activeModalWidget())
            showStatusMessage(QStringLiteral("同步有冲突，请在设置中打开多设备同步处理"));
        notified = conflict;
    };
    updateSyncStatus();
    connect(sync, &SyncClient::updated, this, updateSyncStatus);
    connect(sync, &SyncClient::applied, this, [this] {
        // Restoring a pre-sync history entry could silently undo another device's work.
        m_undoStack.clear();
        m_redoStack.clear();
        updateUndoRedoActionState();
        m_workScheduleSettingsPage->setWorkSchedule(AttendanceStorage::loadWorkSchedule());
        refreshMonthlyView();
    });
    setupSettingsPageTransition();

    // ElaWindow completes its internal layout during setupUI; apply the usable size floor afterwards.
    setMinimumSize(kMinimumWindowWidth, kMinimumWindowHeight);
    resize(1182, 800);
    new WindowScreenTracker(this, [this] { updateScreenLayout(); }, true);
}

void AttendanceMainWindow::updateScreenLayout()
{
    auto* screen = ScreenLayout::screenForWidget(this);
    if (!screen) return;
    const QRect available = screen->availableGeometry();
    // Leave room for the native resize frame and fractional-DPI rounding when
    // fitting a normal window. Maximized client geometry uses the full work area.
    const QRect normalBounds = available.adjusted(8,8,-8,-8);
    // Retain the normal size floor on large monitors; permit a smaller layout
    // when the target monitor's logical work area is reduced by DPI scaling.
    if (auto* page = findChild<QWidget*>(QStringLiteral("attendanceCalendarPage"))) {
        page->setMinimumHeight(qMin(600, qMax(0, normalBounds.height() - getAppBarHeight())));
    }
    if (m_calendar) {
        m_calendar->setMinimumHeight(qMin(440, qMax(180, normalBounds.height() - getAppBarHeight() - 58 - 24)));
        if (auto* workspace = m_calendar->parentWidget())
            workspace->setMinimumHeight(m_calendar->minimumHeight() + 24);
        m_calendar->update();
    }
    setMinimumSize(qMin(kMinimumWindowWidth, normalBounds.width()),
        qMin(kMinimumWindowHeight, normalBounds.height()));
    if (!isMaximized() && !isFullScreen()) {
        const QRect target = ScreenLayout::fittedGeometry(geometry(), normalBounds);
        if (geometry() != target) setGeometry(target);
    }
    scheduleStatsLabelPresentationUpdate();
    updateSettingsOverlayGeometry();
    refreshContextTipPositions();
}

void AttendanceMainWindow::updateNavigationBarAppearance()
{
    if (auto* navigationBar = findChild<ElaNavigationBar*>()) {
        navigationBar->setIsTransparent(true);
        // 固定图标侧栏，不提供展开入口。
        const auto buttons = navigationBar->findChildren<ElaToolButton*>(
            QString(), Qt::FindDirectChildrenOnly);
        for (auto* button : buttons) {
            button->setEnabled(false);
            button->hide();
        }
        // 用户卡片、搜索和展开按钮均隐藏，清掉顶部布局留下的间距。
        auto* mainLayout = navigationBar->layout();
        for (auto* layout : navigationBar->findChildren<QLayout*>()) {
            if (layout != mainLayout) {
                layout->setContentsMargins(0, 0, 0, 0);
                layout->setSpacing(0);
            }
        }
        if (mainLayout) {
#ifdef Q_OS_MACOS
            mainLayout->setContentsMargins(0, 44, 5, 0);
#else
            mainLayout->setContentsMargins(0, 4, 5, 0);
#endif
            for (int i = 0; i < mainLayout->count(); ++i) {
                if (auto* spacer = mainLayout->itemAt(i)->spacerItem()) {
                    spacer->changeSize(0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
                }
            }
            mainLayout->invalidate();
        }
    }
}

void AttendanceMainWindow::mousePressEvent(QMouseEvent* event) {
    // 检查点击位置是否在日历区域外
    if (m_calendar) {
        QPoint calendarPos = m_calendar->mapFromGlobal(event->globalPos());
        QRect calendarRect = m_calendar->rect();

        // 如果点击在日历外，重置选择状态
        if (!calendarRect.contains(calendarPos)) {
            m_calendar->clearSelection();
        }
    }

    ElaWindow::mousePressEvent(event);
}

void AttendanceMainWindow::moveEvent(QMoveEvent* event) {
    ElaWindow::moveEvent(event);

    if (m_contextTipRefreshPending) {
        return;
    }
    m_contextTipRefreshPending = true;
    QTimer::singleShot(0, this, [this] {
        m_contextTipRefreshPending = false;
        refreshContextTipPositions();
    });
}

void AttendanceMainWindow::resizeEvent(QResizeEvent* event) {
    ElaWindow::resizeEvent(event);
    scheduleStatsLabelPresentationUpdate();
    updateSettingsOverlayGeometry();
}

void AttendanceMainWindow::updateSettingsOverlayGeometry() {
    if (!m_centralStack || !m_settingsOverlay) {
        return;
    }

    if (m_isSettingsPageTransitioning) {
        cancelSettingsPageTransition();
    }
    if (m_centralStack->currentWidget() == m_settingsRoutePage) {
        m_settingsOverlay->setGeometry(m_centralStack->geometry());
        m_workScheduleSettingsPage->setGeometry(m_settingsOverlay->rect());
        m_settingsOverlay->show();
        m_settingsOverlay->raise();
    }
}

#ifdef Q_OS_WIN
bool AttendanceMainWindow::nativeEvent(const QByteArray& eventType, void* message, long* result) {
    auto* nativeMessage = static_cast<MSG*>(message);
    const bool handled = ElaWindow::nativeEvent(eventType, message, result);
    if (nativeMessage && nativeMessage->message == WM_NCCALCSIZE && nativeMessage->wParam
        && nativeMessage->lParam && IsZoomed(nativeMessage->hwnd) && !isFullScreen()) {
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        const auto monitor = MonitorFromWindow(nativeMessage->hwnd, MONITOR_DEFAULTTONEAREST);
        if (monitor && GetMonitorInfoW(monitor, &info)) {
            // Ela's scaled frame calculation can shift the client area on a
            // monitor with different DPI. SessionHub uses the same native fix.
            auto* parameters = reinterpret_cast<NCCALCSIZE_PARAMS*>(nativeMessage->lParam);
            parameters->rgrc[0] = info.rcWork;
            if (result) *result = WVR_REDRAW;
            return true;
        }
    }
    if (nativeMessage && nativeMessage->message == WM_GETMINMAXINFO && nativeMessage->lParam) {
        auto* minMaxInfo = reinterpret_cast<MINMAXINFO*>(nativeMessage->lParam);
        minMaxInfo->ptMinTrackSize.x = qRound(minimumWidth() * devicePixelRatioF());
        minMaxInfo->ptMinTrackSize.y = qRound(minimumHeight() * devicePixelRatioF());
        // Win32 expects physical pixels relative to the target monitor, rather
        // than Qt's scaled virtual desktop coordinates (which may be negative).
        MONITORINFO monitorInfo{};
        monitorInfo.cbSize = sizeof(monitorInfo);
        const auto monitor = MonitorFromWindow(nativeMessage->hwnd, MONITOR_DEFAULTTONEAREST);
        if (monitor && GetMonitorInfoW(monitor, &monitorInfo)) {
            const auto& work = monitorInfo.rcWork;
            const auto& full = monitorInfo.rcMonitor;
            minMaxInfo->ptMaxPosition.x = work.left - full.left;
            minMaxInfo->ptMaxPosition.y = work.top - full.top;
            minMaxInfo->ptMaxSize.x = work.right - work.left;
            minMaxInfo->ptMaxSize.y = work.bottom - work.top;
            minMaxInfo->ptMinTrackSize.x = qMin(minMaxInfo->ptMinTrackSize.x, minMaxInfo->ptMaxSize.x);
            minMaxInfo->ptMinTrackSize.y = qMin(minMaxInfo->ptMinTrackSize.y, minMaxInfo->ptMaxSize.y);
        }
        if (result) *result = 0;
        return true;
    }
    return handled;
}
#endif

bool AttendanceMainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_centralStack
        && (event->type() == QEvent::Resize || event->type() == QEvent::Move)) {
        updateSettingsOverlayGeometry();
    }
    if (watched == m_statsLabel) {
        if (event->type() == QEvent::Resize) {
            scheduleStatsLabelPresentationUpdate();
        } else if (event->type() == QEvent::Enter) {
            if (!m_statsContextTip) {
                m_statsContextTip = new ElaTeachingTip(this);
                m_statsContextTip->setTailPosition(ElaTeachingTip::Auto);
                m_statsContextTip->setTarget(m_statsLabel);
                m_statsContextTip->setIsLightDismiss(false);
                m_statsContextTip->setCloseButtonVisible(false);
                attachTipGlow(m_statsContextTip);
            }
            m_statsContextTip->setTitle(QStringLiteral("月度统计"));
            m_statsContextTip->setContent(m_monthlyStatsText);
            m_statsContextTip->setTailPosition(preferredTipTail(m_statsContextTip));
            m_statsContextTip->showTip();
        } else if (event->type() == QEvent::Leave && m_statsContextTip) {
            m_statsContextTip->closeTip();
        }
    }
    return ElaWindow::eventFilter(watched, event);
}

void AttendanceMainWindow::onDateDoubleClicked(const QDate& date) {
    const AttendanceRecordState beforeState = captureRecordState(date);
    TimeSettingDialog dialog(date, AttendanceStorage::loadWorkSchedule(), this);
    if (dialog.exec() == QDialog::Accepted) {
        if (dialog.isDeleteRequested()) {
            deleteAttendanceRecords({date});
            return;
        }
        if (saveEditedRecord(date, beforeState, dialog.getRecord(), savedRecordMessage(date))) {
            refreshMonthlyView();
        } else {
            showStatusMessage(QStringLiteral("考勤记录保存失败"), 2000);
        }
    }
}

void AttendanceMainWindow::onQuickEditRequested(const QDate& date, bool focusDeparture) {
    const auto state = captureRecordState(date);
    if (state.exists && state.record.hasWorkTimes()) {
        m_calendar->beginQuickEdit(date, state.record.arrivalTime, state.record.departureTime, focusDeparture);
        return;
    }

    const WorkSchedule schedule = state.exists && state.record.hasCustomSchedule
        ? state.record.customSchedule : AttendanceStorage::loadWorkSchedule();
    m_calendar->beginQuickEdit(date, schedule.workStartTime, schedule.workEndTime, focusDeparture);
}

void AttendanceMainWindow::onQuickEditSaveRequested(const QDate& date, const QTime& arrival,
    const QTime& departure) {
    const auto before = captureRecordState(date);
    AttendanceRecord record = before.record;
    record.arrivalTime = arrival;
    record.departureTime = departure;
    if (!saveEditedRecord(date, before, record, savedRecordMessage(date))) {
        m_calendar->showQuickEditError(QStringLiteral("保存失败，请重试"));
        return;
    }
    m_calendar->endQuickEdit();
    refreshMonthlyView();
}

void AttendanceMainWindow::onToggleWorkdayStatsRequested(const QDate& date) {
    const auto before = captureRecordState(date);
    if (!before.exists || !before.record.hasWorkTimes()) {
        return;
    }
    AttendanceRecord record = before.record;
    record.needAverageCal = !record.needAverageCal;
    const bool editing = m_calendar->isQuickEditing(date);
    const QString dateText = date.toString(QStringLiteral("yyyy-MM-dd"));
    const QString message = record.needAverageCal
        ? QStringLiteral("%1 已计入工作日").arg(dateText)
        : QStringLiteral("%1 已从工作日统计中排除").arg(dateText);
    if (saveEditedRecord(date, before, record, editing ? QString() : message)) {
        refreshMonthlyView();
    } else if (editing) {
        m_calendar->showQuickEditError(QStringLiteral("状态保存失败"));
    } else {
        showStatusMessage(QStringLiteral("工作日统计状态保存失败"), 2000);
    }
}

void AttendanceMainWindow::onMonthChanged() {
    refreshMonthlyView();
}

void AttendanceMainWindow::onDeleteRequested(const QList<QDate>& dates) {
    if (m_calendar->isYearOverviewVisible()) {
        return;
    }
    deleteAttendanceRecords(dates);
}

void AttendanceMainWindow::onDeleteSelectionRequested() {
    if (m_calendar->isYearOverviewVisible()) {
        return;
    }
    deleteAttendanceRecords(m_calendar->selectedDates());
}

void AttendanceMainWindow::onImportJsonClicked() {
    QString fileName = QFileDialog::getOpenFileName(this,
        tr("导入 Lark-OCR-Sync 数据"),
        "",
        tr("JSON Files (*.json);;All Files (*)"));

    if (!fileName.isEmpty()) {
        processImportFile(fileName);
    }
}


void AttendanceMainWindow::onExportJsonClicked() {
    // 弹出保存文件对话框，默认文件名带上当前日期
    QString defaultName = QString("attendance_backup_%1.json")
        .arg(QDate::currentDate().toString("yyyyMMdd"));

    QString fileName = QFileDialog::getSaveFileName(this,
        tr("导出考勤数据"),
        defaultName,
        tr("JSON Files (*.json);;All Files (*)"));

    if (!fileName.isEmpty()) {
        processExportFile(fileName);
    }
}

void AttendanceMainWindow::onWorkScheduleChanged(const WorkSchedule& schedule)
{
    AttendanceStorage::saveWorkSchedule(schedule);
    refreshMonthlyView();
    showStatusMessage(QStringLiteral("工作制度已更新"));
}


void AttendanceMainWindow::processImportFile(const QString& filePath) {
    const auto preview = AttendanceJsonService::previewImport(filePath);
    if (!preview.success) {
        QMessageBox::warning(this, QStringLiteral("导入失败"), preview.errorMessage);
        return;
    }
    if (preview.dates.isEmpty()) {
        showStatusMessage(QStringLiteral("文件中没有可导入的考勤记录"));
        return;
    }
    auto importDates = preview.dates;
    std::sort(importDates.begin(), importDates.end());
    QString prompt = QStringLiteral("共 %1 条记录（%2 ~ %3）\n")
        .arg(importDates.size()).arg(importDates.first().toString("yyyy-MM-dd"))
        .arg(importDates.last().toString("yyyy-MM-dd"));
    if (preview.overwrittenCount > 0) prompt += QStringLiteral("其中 %1 个日期已有记录，导入后将被覆盖。\n").arg(preview.overwrittenCount);
    if (preview.hasWorkSchedule) prompt += QStringLiteral("文件包含工作制度设置，导入后将更新当前制度。\n");
    prompt += QStringLiteral("\n是否继续导入？");
    if (QMessageBox::question(this, QStringLiteral("导入考勤数据"), prompt,
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
    QMap<QDate, AttendanceRecordState> before;
    for (const QDate& date : preview.dates) before.insert(date, captureRecordState(date));
    const WorkSchedule beforeSchedule = AttendanceStorage::loadWorkSchedule();
    const AttendanceImportResult result = AttendanceJsonService::importFromLarkJson(filePath);
    if (!result.success) {
        QMessageBox::warning(this, "导入失败", result.errorMessage);
        return;
    }

    QList<AttendanceChange> changes;
    for (const QDate& date : preview.dates) {
        const auto after = captureRecordState(date);
        if (before[date].exists != after.exists || !recordsEqual(before[date].record, after.record))
            changes.append(AttendanceChange{date, before[date], after});
    }
    const WorkSchedule afterSchedule = AttendanceStorage::loadWorkSchedule();
    const bool scheduleChanged = !workSchedulesEqual(beforeSchedule, afterSchedule);
    pushHistoryEntry(QStringLiteral("导入考勤记录"), changes,
        scheduleChanged ? &beforeSchedule : nullptr, scheduleChanged ? &afterSchedule : nullptr);
    m_workScheduleSettingsPage->setWorkSchedule(afterSchedule);
    refreshMonthlyView();
    showStatusMessage(QString("已导入 %1 条考勤记录").arg(result.importedCount));
}

void AttendanceMainWindow::processExportFile(const QString& filePath) {
    const AttendanceExportResult result = AttendanceJsonService::exportToJson(filePath);
    if (!result.success) {
        QMessageBox::warning(this, "导出失败", result.errorMessage);
        return;
    }

    if (!result.hasData) {
        showStatusMessage(QString("当前没有任何考勤记录可导出"));
        return;
    }

    showStatusMessage(QString("已导出 %1 条记录到 %2").arg(result.exportedCount).arg(filePath), 2000);
}


void AttendanceMainWindow::setupUI() {
    auto* calendarPage = new QWidget();
    calendarPage->setObjectName(QStringLiteral("attendanceCalendarPage"));
    calendarPage->setMinimumSize(840, 600);
    AppTheme::bindStyleSheet(calendarPage, QStringLiteral(
        "QWidget#attendanceCalendarPage { background: ${window}; }"));
    auto* mainLayout = new QVBoxLayout(calendarPage);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    auto* toolbar = new QWidget(calendarPage);
    toolbar->setObjectName(QStringLiteral("attendanceToolbar"));
    toolbar->setFixedHeight(58);
    AppTheme::bindStyleSheet(toolbar, QStringLiteral(
        "QWidget#attendanceToolbar { background: ${surface}; border-bottom: 1px solid ${border}; }"));
    auto* toolbarLayout = new QHBoxLayout(toolbar);
#ifdef Q_OS_MACOS
    toolbarLayout->setContentsMargins(36, 10, 16, 10);
#else
    toolbarLayout->setContentsMargins(16, 10, 16, 10);
#endif
    toolbarLayout->setSpacing(8);

    const auto createToolbarButton = [this, toolbar](const QString& text, ElaIconType::IconName icon,
                                                    bool primary = false) {
        auto* button = new ElaPushButton(text, toolbar);
        const auto updateIcon = [button, icon, primary] {
            button->setIcon(ElaIcon::getInstance()->getElaIcon(icon, 15,
                primary ? QColor(Qt::white)
                    : AppTheme::color(AppTheme::Color::Text)));
        };
        updateIcon();
        QObject::connect(eTheme, &ElaTheme::themeModeChanged, button, updateIcon);
        button->setIconSize(QSize(15, 15));
        button->setFixedHeight(34);
        button->setCursor(Qt::PointingHandCursor);
        // 新版 ElaPushButton 在样式生效前后 sizeHint 会变化，布局可能缓存旧值；
        // 按图标+间距+文字+内边距显式给定最小宽度，避免个别按钮被压窄裁字。
        button->setMinimumWidth(button->iconSize().width() + 6
            + button->fontMetrics().horizontalAdvance(text) + 26);
        AppTheme::bindStyleSheet(button, QStringLiteral(
            "QPushButton { background: ${surface}; color: ${text}; border: 1px solid ${border};"
            " border-radius: 5px; padding: 0 13px; }"
            "QPushButton:hover:enabled { background: ${hoverSurface}; border-color: ${hoverBorder}; }"
            "QPushButton:disabled { color: ${disabledText}; background: ${disabledSurface}; border-color: ${border}; }"));
        return button;
    };

    auto* importBtn = createToolbarButton(QStringLiteral("导入"), ElaIconType::FileImport);
    connect(importBtn, &ElaPushButton::clicked, this, &AttendanceMainWindow::onImportJsonClicked);

    auto* exportBtn = createToolbarButton(QStringLiteral("导出"), ElaIconType::FileExport);
    connect(exportBtn, &ElaPushButton::clicked, this, &AttendanceMainWindow::onExportJsonClicked);

    auto* copyBtn = createToolbarButton(QStringLiteral("复制"), ElaIconType::Clipboard);
    m_copySelectedButton = copyBtn;
    connect(copyBtn, &ElaPushButton::clicked, this, &AttendanceMainWindow::onCopySelectedClicked);
    // 操作级撤销/重做（与 Ctrl+Z / Ctrl+Y 同一动作），与考勤操作按钮之间用分隔符隔开
    m_routeBackButton = new ElaIconButton(ElaIconType::ArrowRotateLeft, 15, 34, 34, toolbar);
    m_routeBackButton->setCursor(Qt::PointingHandCursor);
    m_routeBackButton->setToolTip(QStringLiteral("撤销 (%1)").arg(
        QKeySequence(QKeySequence::Undo).toString(QKeySequence::NativeText)));
    m_routeBackButton->setLightIconColor(QColor(QStringLiteral("#223550")));
    m_routeBackButton->setDarkIconColor(QColor(QStringLiteral("#dfe7ef")));
    m_routeBackButton->setEnabled(false);
    m_routeForwardButton = new ElaIconButton(ElaIconType::ArrowRotateRight, 15, 34, 34, toolbar);
    m_routeForwardButton->setCursor(Qt::PointingHandCursor);
    m_routeForwardButton->setToolTip(QStringLiteral("重做 (%1)").arg(
        QKeySequence(QKeySequence::Redo).toString(QKeySequence::NativeText)));
    m_routeForwardButton->setLightIconColor(QColor(QStringLiteral("#223550")));
    m_routeForwardButton->setDarkIconColor(QColor(QStringLiteral("#dfe7ef")));
    m_routeForwardButton->setEnabled(false);
    auto* routeSeparator = new QWidget(toolbar);
    routeSeparator->setFixedSize(1, 22);
    AppTheme::bindStyleSheet(routeSeparator, QStringLiteral("background: ${border};"));
    toolbarLayout->addWidget(m_routeBackButton);
    toolbarLayout->addWidget(m_routeForwardButton);
    toolbarLayout->addWidget(routeSeparator);
    toolbarLayout->addWidget(copyBtn);

    auto* applyBtn = createToolbarButton(QStringLiteral("粘贴"), ElaIconType::ClipboardCheck);
    m_applyCopiedButton = applyBtn;
    AppTheme::bindStyleSheet(applyBtn, QStringLiteral(
        "QPushButton { background: ${accentSurface}; color: ${accent}; border: 1px solid ${selectionBorder};"
        " border-radius: 5px; padding: 0 13px; }"
        "QPushButton:hover:enabled { background: ${accentHover}; border-color: ${selectionBorder}; }"
        "QPushButton:disabled { color: ${disabledText}; background: ${disabledSurface}; border-color: ${border}; }"));
    connect(applyBtn, &ElaPushButton::clicked, this, &AttendanceMainWindow::onApplyCopiedClicked);
    toolbarLayout->addWidget(applyBtn);

    auto* deleteBtn = createToolbarButton(QStringLiteral("删除"), ElaIconType::TrashCan);
    m_deleteSelectedButton = deleteBtn;
    AppTheme::bindStyleSheet(deleteBtn, QStringLiteral(
        "QPushButton { background: ${surface}; color: ${danger}; border: 1px solid ${dangerBorder};"
        " border-radius: 5px; padding: 0 13px; }"
        "QPushButton:hover:enabled { background: ${dangerSurface}; border-color: ${dangerBorder}; }"
        "QPushButton:disabled { color: ${disabledText}; background: ${disabledSurface}; border-color: ${border}; }"));
    connect(deleteBtn, &ElaPushButton::clicked, this, &AttendanceMainWindow::onDeleteSelectionRequested);
    toolbarLayout->addWidget(deleteBtn);

    auto* selectMonthBtn = createToolbarButton(QStringLiteral("全选"), ElaIconType::ListCheck);
    m_selectMonthButton = selectMonthBtn;
    connect(selectMonthBtn, &ElaPushButton::clicked,
        this, &AttendanceMainWindow::onSelectAllCurrentMonthRequested);
    toolbarLayout->addWidget(selectMonthBtn);

    m_statsLabel = new QLabel(toolbar);
    QFont statsFont = m_statsLabel->font();
    statsFont.setPixelSize(13);
    statsFont.setBold(true);
    m_statsLabel->setFont(statsFont);
    m_statsLabel->setFixedHeight(30);
    m_statsLabel->setCursor(Qt::WhatsThisCursor);
    AppTheme::bindStyleSheet(m_statsLabel, QStringLiteral(
        "QLabel { color: ${secondaryText}; background: ${subtleSurface}; border: 1px solid ${border};"
        " border-radius: 5px; padding: 0 12px; font-size: 13px; font-weight: 600; }"
        "QLabel:hover { background: ${hoverSurface}; border-color: ${hoverBorder}; }"));
    m_statsLabel->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
    m_statsLabelFullText = QStringLiteral("平均加班 -- | 餐补 0 次");
    m_statsLabelCompactText = QStringLiteral("-- | 0");
    m_statsLabel->setMinimumWidth(
        m_statsLabel->fontMetrics().horizontalAdvance(m_statsLabelCompactText) + 26);
    m_statsLabel->setText(m_statsLabelFullText);
    m_statsLabel->installEventFilter(this);
    toolbarLayout->addWidget(m_statsLabel);

    auto* currentMonthBtn = createToolbarButton(QStringLiteral("回到本月"), ElaIconType::CalendarDay, true);
    currentMonthBtn->setToolTip(QStringLiteral("切换到当前月份"));
    currentMonthBtn->setLightDefaultColor(QColor(QStringLiteral("#1769aa")));
    currentMonthBtn->setLightHoverColor(QColor(QStringLiteral("#0f5c9b")));
    currentMonthBtn->setLightPressColor(QColor(QStringLiteral("#0b4d82")));
    currentMonthBtn->setLightTextColor(Qt::white);
    currentMonthBtn->setDarkDefaultColor(QColor(QStringLiteral("#327db8")));
    currentMonthBtn->setDarkHoverColor(QColor(QStringLiteral("#3f8dcc")));
    currentMonthBtn->setDarkTextColor(Qt::white);
    currentMonthBtn->setVisible(false);
    m_showCurrentMonthButton = currentMonthBtn;
    connect(currentMonthBtn, &ElaPushButton::clicked,
        this, &AttendanceMainWindow::onShowCurrentMonthRequested);
    toolbarLayout->addWidget(currentMonthBtn);

    m_toolbarStretch = new QSpacerItem(0, 0, QSizePolicy::Expanding, QSizePolicy::Minimum);
    toolbarLayout->addItem(m_toolbarStretch);

    auto* separator = new QWidget(toolbar);
    separator->setFixedSize(1, 22);
    AppTheme::bindStyleSheet(separator, QStringLiteral("background: ${border};"));
    toolbarLayout->addWidget(separator);
    auto* quickEditBtn = new QPushButton(QStringLiteral("快速编辑"), toolbar);
    quickEditBtn->setObjectName(QStringLiteral("quickEditButton"));
    quickEditBtn->setCheckable(true);
    quickEditBtn->setFixedHeight(34);
    // QPushButton places its icon at the end in right-to-left layout.
    quickEditBtn->setLayoutDirection(Qt::RightToLeft);
    quickEditBtn->setIconSize(kQuickEditIconSize);
    quickEditBtn->setFocusPolicy(Qt::TabFocus);
    quickEditBtn->setCursor(Qt::PointingHandCursor);
    quickEditBtn->setToolTip(QStringLiteral("双击日期直接编辑到岗、离岗时间"));
    const QString quickEditSetting = QStringLiteral("calendar/quickEdit");
    quickEditBtn->setChecked(QSettings().value(quickEditSetting, false).toBool());
    quickEditBtn->setIcon(quickEditSwitchIcon(quickEditBtn->isChecked()));
    connect(quickEditBtn, &QPushButton::toggled, quickEditBtn, [quickEditBtn](bool enabled) {
        quickEditBtn->setIcon(quickEditSwitchIcon(enabled));
    });
    connect(eTheme, &ElaTheme::themeModeChanged, quickEditBtn, [quickEditBtn] {
        quickEditBtn->setIcon(quickEditSwitchIcon(quickEditBtn->isChecked()));
    });
    AppTheme::bindStyleSheet(quickEditBtn, QStringLiteral(
        "QPushButton { background: transparent; color: ${text}; border: 1px solid transparent;"
        " border-radius: 5px; padding: 0 8px; }"
        "QPushButton:hover { background: ${hoverSurface}; }"
        "QPushButton:pressed { background: ${subtleSurface}; }"
        "QPushButton:focus { border-color: ${hoverBorder}; }"));
    quickEditBtn->setMinimumWidth(quickEditBtn->sizeHint().width());
    toolbarLayout->addWidget(quickEditBtn);
    toolbarLayout->addWidget(importBtn);
    toolbarLayout->addWidget(exportBtn);
    mainLayout->addWidget(toolbar);

    // 使用自定义日历控件
    m_calendar = new CustomCalendarWidget();
    m_calendar->setLocale(QLocale::Chinese);
    m_calendar->setFirstDayOfWeek(Qt::Monday);
    m_calendar->setGridVisible(true);
    m_calendar->setQuickEditEnabled(quickEditBtn->isChecked());
    connect(quickEditBtn, &QPushButton::toggled, m_calendar, [this, quickEditSetting](bool enabled) {
        m_calendar->setQuickEditEnabled(enabled);
        QSettings().setValue(quickEditSetting, enabled);
    });
    auto* workspace = new CalendarWorkspace(m_calendar, calendarPage);
    mainLayout->addWidget(workspace, 1);

    QAction* copyAction = new QAction(this);
    copyAction->setShortcut(QKeySequence::Copy);
    copyAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(copyAction, &QAction::triggered, this, &AttendanceMainWindow::onCopySelectedClicked);
    addAction(copyAction);

    QAction* pasteAction = new QAction(this);
    pasteAction->setShortcut(QKeySequence::Paste);
    pasteAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(pasteAction, &QAction::triggered, this, &AttendanceMainWindow::onApplyCopiedClicked);
    addAction(pasteAction);

    QAction* selectAllAction = new QAction(this);
    selectAllAction->setShortcut(QKeySequence::SelectAll);
    selectAllAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(selectAllAction, &QAction::triggered, this, &AttendanceMainWindow::onSelectAllCurrentMonthRequested);
    addAction(selectAllAction);

    m_undoAction = new QAction(this);
    m_undoAction->setShortcut(QKeySequence::Undo);
    m_undoAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(m_undoAction, &QAction::triggered, this, [this]() {
        if (m_undoStack.isEmpty()) {
            showStatusMessage(QString("当前没有可撤销的操作"));
            return;
        }

        const AttendanceHistoryEntry entry = m_undoStack.takeLast();
        if (applyHistoryEntry(entry, false)) {
            m_redoStack.append(entry);
            showStatusMessage(QString("已撤销%1").arg(entry.actionText));
        }
        updateUndoRedoActionState();
    });
    addAction(m_undoAction);

    m_redoAction = new QAction(this);
    m_redoAction->setShortcut(QKeySequence::Redo);
    m_redoAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(m_redoAction, &QAction::triggered, this, [this]() {
        if (m_redoStack.isEmpty()) {
            showStatusMessage(QString("当前没有可重做的操作"));
            return;
        }

        const AttendanceHistoryEntry entry = m_redoStack.takeLast();
        if (applyHistoryEntry(entry, true)) {
            m_undoStack.append(entry);
            showStatusMessage(QString("已重做%1").arg(entry.actionText));
        }
        updateUndoRedoActionState();
    });
    addAction(m_redoAction);

    connect(m_routeBackButton, &ElaIconButton::clicked, m_undoAction, &QAction::trigger);
    connect(m_routeForwardButton, &ElaIconButton::clicked, m_redoAction, &QAction::trigger);

    QAction* deleteAction = new QAction(this);
#ifdef Q_OS_MACOS
    deleteAction->setShortcuts({QKeySequence(Qt::Key_Backspace), QKeySequence(Qt::Key_Delete)});
#else
    deleteAction->setShortcut(QKeySequence(Qt::Key_Delete));
#endif
    deleteAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(deleteAction, &QAction::triggered, this, &AttendanceMainWindow::onDeleteSelectionRequested);
    addAction(deleteAction);

    QAction* clearSelectionAction = new QAction(this);
    clearSelectionAction->setShortcut(QKeySequence(Qt::Key_Escape));
    clearSelectionAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(clearSelectionAction, &QAction::triggered, this, [this]() {
        m_calendar->clearSelection();
        showStatusMessage(QString("已清空当前选择"));
    });
    addAction(clearSelectionAction);

    m_workScheduleSettingsPage = new WorkScheduleSettingsPage();
    m_workScheduleSettingsPage->setWorkSchedule(AttendanceStorage::loadWorkSchedule());
    m_workScheduleSettingsPage->setUpdateServiceEndpoint(
        UpdateChecker::updateServiceHost(), UpdateChecker::updateServicePort());
    connect(m_workScheduleSettingsPage, &WorkScheduleSettingsPage::workScheduleSaved,
        this, &AttendanceMainWindow::onWorkScheduleChanged);
    connect(m_workScheduleSettingsPage, &WorkScheduleSettingsPage::updateServiceEndpointSaved,
        this, [this](const QString& host, quint16 port) {
            UpdateChecker::saveUpdateServiceEndpoint(host, port);
            if (m_updateChecker) {
                m_updateChecker->setServiceBaseUrl(QUrl(UpdateChecker::updateServiceBaseUrl()));
            }
            if (m_backupClient) {
                m_backupClient->setEndpoint(QUrl(UpdateChecker::updateServiceBaseUrl()));
            }
#ifdef Q_OS_MACOS
            showStatusMessage(QStringLiteral("已保存更新和备份服务器地址"));
#else
            showStatusMessage(QStringLiteral("更新服务器已更新"));
#endif
        });
    connect(m_workScheduleSettingsPage, &WorkScheduleSettingsPage::aboutRequested,
        this, &AttendanceMainWindow::showAboutDialog);

    addPageNode(QStringLiteral("日历记录"), calendarPage, ElaIconType::CalendarDays);
    QString settingsPageKey;
    m_settingsRoutePage = new QWidget();
    m_settingsRoutePage->setObjectName(QStringLiteral("workScheduleSettingsRoutePage"));
    addFooterNode(QStringLiteral("设置"), m_settingsRoutePage, settingsPageKey, 0,
        ElaIconType::Gear);

    const QString calendarKey = calendarPage->property("ElaPageKey").toString();
    navigation(calendarKey);
#ifdef Q_OS_MACOS
    auto* file = menuBar()->addMenu(QStringLiteral("文件"));
    auto* about = file->addAction(QStringLiteral("关于工时簿"), this, &AttendanceMainWindow::showAboutDialog);
    about->setMenuRole(QAction::AboutRole);
    auto* settings = file->addAction(QStringLiteral("设置…"), this, [this, settingsPageKey] {
        navigation(settingsPageKey);
    }, QKeySequence::Preferences);
    settings->setMenuRole(QAction::PreferencesRole);
    file->addAction(QStringLiteral("导入…"), importBtn, &QPushButton::click);
    file->addAction(QStringLiteral("导出…"), exportBtn, &QPushButton::click);
    file->addSeparator();
    file->addAction(QStringLiteral("关闭窗口"), this, &QWidget::close, QKeySequence::Close);

    auto* edit = menuBar()->addMenu(QStringLiteral("编辑"));
    const auto addEdit = [edit](QAction* action, const QString& title) {
        action->setText(title);
        edit->addAction(action);
    };
    addEdit(m_undoAction, QStringLiteral("撤销"));
    addEdit(m_redoAction, QStringLiteral("重做"));
    edit->addSeparator();
    addEdit(copyAction, QStringLiteral("复制"));
    addEdit(pasteAction, QStringLiteral("粘贴"));
    addEdit(deleteAction, QStringLiteral("删除"));
    addEdit(selectAllAction, QStringLiteral("全选"));

    auto* view = menuBar()->addMenu(QStringLiteral("显示"));
    view->addAction(QStringLiteral("日历记录"), this, [this, calendarKey] {
        navigation(calendarKey);
    }, QKeySequence(Qt::CTRL | Qt::Key_1));
    auto* night = view->addAction(QStringLiteral("夜间主题"));
    night->setObjectName(QStringLiteral("nightThemeAction"));
    night->setCheckable(true);
    night->setChecked(AppTheme::isNightMode());
    connect(night, &QAction::triggered, this, &AppTheme::setNightMode);
    connect(eTheme, &ElaTheme::themeModeChanged, night, [night] {
        night->setChecked(AppTheme::isNightMode());
    });
#endif

    // 连接信号
    connect(m_calendar, &CustomCalendarWidget::dateDoubleClicked, this, &AttendanceMainWindow::onDateDoubleClicked);
    connect(m_calendar, &CustomCalendarWidget::detailedEditRequested, this, &AttendanceMainWindow::onDateDoubleClicked);
    connect(m_calendar, &CustomCalendarWidget::quickEditRequested, this, &AttendanceMainWindow::onQuickEditRequested);
    connect(m_calendar, &CustomCalendarWidget::quickEditSaveRequested, this, &AttendanceMainWindow::onQuickEditSaveRequested);
    connect(m_calendar, &CustomCalendarWidget::toggleWorkdayStatsRequested,
        this, &AttendanceMainWindow::onToggleWorkdayStatsRequested);
    connect(m_calendar, &CustomCalendarWidget::selectionChanged, this, &AttendanceMainWindow::onSelectionChanged);
    connect(m_calendar, &CustomCalendarWidget::pointerInsideChanged, this, [this](bool inside) {
        m_isCalendarPointerInside = inside;
        updateContextTips(m_calendar->selectedDates());
    });
    connect(m_calendar, &CustomCalendarWidget::currentPageChanged,
        this, &AttendanceMainWindow::onMonthChanged);
    connect(m_calendar, &CustomCalendarWidget::yearOverviewVisibilityChanged,
        this, [this](bool visible) {
            m_statsLabel->setVisible(!visible);
            if (visible && m_statsContextTip) {
                m_statsContextTip->closeTip();
            }
            updateBatchActionState();
            updateUndoRedoActionState();
        });
    connect(m_calendar, &CustomCalendarWidget::deleteRequested,
        this, &AttendanceMainWindow::onDeleteRequested);
    connect(m_calendar, &CustomCalendarWidget::copyRequested,
        this, &AttendanceMainWindow::onCopyRequested);

    refreshMonthlyView();
    updateBatchActionState();
    updateUndoRedoActionState();
}

void AttendanceMainWindow::deleteAttendanceRecord(const QDate& date) {
    AttendanceStorage::deleteRecord(date);
    m_calendar->clearCustomData(date);
}

void AttendanceMainWindow::deleteAttendanceRecords(const QList<QDate>& dates) {
    QList<QDate> deletableDates;
    QList<AttendanceChange> changes;
    for (const QDate& date : dates) {
        if (AttendanceStorage::hasArrivalRecord(date) && !deletableDates.contains(date)) {
            deletableDates.append(date);

            AttendanceChange change;
            change.date = date;
            change.before = captureRecordState(date);
            change.after.exists = false;
            changes.append(change);
        }
    }

    std::sort(deletableDates.begin(), deletableDates.end());

    if (deletableDates.isEmpty()) {
        showStatusMessage(QString("当前没有可删除的考勤记录"));
        return;
    }

    if (deletableDates.size() > 1) {
        if (QMessageBox::question(this,
            QString("确认批量删除"),
            QString("确定要删除选中的 %1 条考勤记录吗？").arg(deletableDates.size()),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No) != QMessageBox::Yes) {
            return;
        }
    }

    for (const QDate& date : deletableDates) {
        deleteAttendanceRecord(date);
    }

    pushHistoryEntry(QString("删除记录"), changes);

    m_calendar->clearSelection();

    refreshMonthlyView();
    if (deletableDates.size() == 1) {
        showStatusMessage(QString("已删除 %1 的考勤记录").arg(deletableDates.first().toString("yyyy-MM-dd")));
    }
    else {
        showStatusMessage(QString("已删除 %1 个日期的考勤记录").arg(deletableDates.size()));
    }
}

void AttendanceMainWindow::refreshMonthlyView() {
    const MonthlyAttendanceSnapshot snapshot =
        AttendanceStatsService::buildMonthlySnapshot(m_calendar->yearShown(), m_calendar->monthShown());

    updateCalendarAppearance(snapshot);
    updateMonthlyStatistics(snapshot);
    updateBatchActionState();
}

void AttendanceMainWindow::onSelectionChanged() {
    updateBatchActionState();
}

void AttendanceMainWindow::onCopySelectedClicked() {
    if (m_calendar->isYearOverviewVisible()) {
        return;
    }

    const QList<QDate> dates = m_calendar->selectedDates();
    if (dates.size() != 1) {
        showStatusMessage(QString("请先单独选中一个日期再复制记录"));
        return;
    }

    const QDate sourceDate = dates.first();
    if (!AttendanceStorage::hasArrivalRecord(sourceDate)) {
        showStatusMessage(QString("%1 还没有已保存的考勤记录")
            .arg(sourceDate.toString("yyyy-MM-dd")));
        return;
    }

    copyRecord(sourceDate);
}

void AttendanceMainWindow::onCopyRequested(const QDate& date)
{
    if (m_calendar->isYearOverviewVisible()) {
        return;
    }
    copyRecord(date);
}

void AttendanceMainWindow::copyRecord(const QDate& sourceDate)
{
    if (!AttendanceStorage::hasArrivalRecord(sourceDate)) {
        return;
    }

    m_copiedRecord = AttendanceStorage::loadRecord(sourceDate);
    m_copiedFromDate = sourceDate;
    m_hasCopiedRecord = true;

    updateBatchActionState();
    showStatusMessage(QStringLiteral("已复制 %1 的记录").arg(sourceDate.toString(QStringLiteral("yyyy-MM-dd"))));
}

void AttendanceMainWindow::onApplyCopiedClicked() {
    if (m_calendar->isYearOverviewVisible()) {
        return;
    }

    if (!m_hasCopiedRecord) {
        showStatusMessage(QString("请先复制一个日期的记录"));
        return;
    }

    QList<QDate> targetDates;
    QList<QDate> existingRecordDates;
    QList<AttendanceChange> changes;
    const QList<QDate> selectedDates = m_calendar->selectedDates();
    for (const QDate& date : selectedDates) {
        if (date != m_copiedFromDate) {
            const AttendanceRecordState beforeState = captureRecordState(date);
            if (beforeState.exists && recordsEqual(beforeState.record, m_copiedRecord)) {
                continue;
            }

            targetDates.append(date);
            if (beforeState.exists) {
                existingRecordDates.append(date);
            }

            AttendanceChange change;
            change.date = date;
            change.before = beforeState;
            change.after.exists = true;
            change.after.record = m_copiedRecord;
            changes.append(change);
        }
    }

    if (targetDates.isEmpty()) {
        showStatusMessage(QString("请重新选择至少一个目标日期"));
        return;
    }

    if (!existingRecordDates.isEmpty()) {
        const int emptyDateCount = targetDates.size() - existingRecordDates.size();
        QString prompt;

        if (existingRecordDates.size() == 1 && emptyDateCount == 0) {
            prompt = QString("确定要用 %1 的记录覆盖 %2 吗？")
                .arg(m_copiedFromDate.toString("yyyy-MM-dd"))
                .arg(existingRecordDates.first().toString("yyyy-MM-dd"));
        }
        else if (emptyDateCount == 0) {
            prompt = QString("确定要用 %1 的记录覆盖选中的 %2 个已有记录日期吗？")
                .arg(m_copiedFromDate.toString("yyyy-MM-dd"))
                .arg(existingRecordDates.size());
        }
        else {
            prompt = QString("选中的 %1 个日期里，有 %2 个已有记录会被覆盖，另外 %3 个空白日期将直接写入。确定继续吗？")
                .arg(targetDates.size())
                .arg(existingRecordDates.size())
                .arg(emptyDateCount);
        }

        if (QMessageBox::question(this,
            QString("确认批量覆盖"),
            prompt,
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No) != QMessageBox::Yes) {
            return;
        }
    }

    for (const QDate& date : targetDates) {
        AttendanceStorage::saveRecord(date, m_copiedRecord);
    }

    pushHistoryEntry(QString("批量覆盖记录"), changes);

    refreshMonthlyView();
    showStatusMessage(QString("已将 %1 的记录应用到 %2 个日期")
        .arg(m_copiedFromDate.toString("yyyy-MM-dd"))
        .arg(targetDates.size()));
}

void AttendanceMainWindow::onSelectAllCurrentMonthRequested() {
    if (m_calendar->isYearOverviewVisible()) {
        return;
    }

    QList<QDate> monthDates;
    const QStringList recordedDateKeys = AttendanceStorage::recordedDates();
    for (const QString& dateKey : recordedDateKeys) {
        const QDate date = QDate::fromString(dateKey, "yyyy-MM-dd");
        if (date.isValid()
            && date.year() == m_calendar->yearShown()
            && date.month() == m_calendar->monthShown()) {
            monthDates.append(date);
        }
    }

    if (monthDates.isEmpty()) {
        showStatusMessage(QString("当前月份没有可选中的已记录日期"));
        return;
    }

    m_calendar->setSelectedDates(monthDates);
    showStatusMessage(QString("已选中当前月份的 %1 个记录日期").arg(monthDates.size()));
}

void AttendanceMainWindow::onShowCurrentMonthRequested()
{
    const QDate today = QDate::currentDate();
    m_calendar->setCurrentPage(today.year(), today.month());
}

void AttendanceMainWindow::showStatusMessage(const QString& message, int timeoutMs) {
    StatusMessageFocusFilter focusFilter(this);
    ElaMessageBar::information(ElaMessageBarType::BottomRight, QStringLiteral("考勤"),
        message, timeoutMs, this, 24);
}

AttendanceMainWindow::AttendanceRecordState AttendanceMainWindow::captureRecordState(const QDate& date) const {
    AttendanceRecordState state;
    state.exists = AttendanceStorage::hasArrivalRecord(date);
    if (state.exists) {
        state.record = AttendanceStorage::loadRecord(date);
    }
    return state;
}

bool AttendanceMainWindow::saveEditedRecord(const QDate& date, const AttendanceRecordState& before,
    const AttendanceRecord& record, const QString& successMessage) {
    if (before.exists && recordsEqual(before.record, record)) {
        return true;
    }
    if (!AttendanceStorage::trySaveRecord(date, record)) {
        return false;
    }

    const AttendanceRecordState after{true, record};
    pushHistoryEntry(QStringLiteral("编辑考勤记录"), {{date, before, after}});
    if (!successMessage.isEmpty()) {
        showStatusMessage(successMessage);
    }
    return true;
}

void AttendanceMainWindow::applyRecordState(const QDate& date, const AttendanceRecordState& state) {
    if (state.exists) {
        AttendanceStorage::saveRecord(date, state.record);
    }
    else {
        AttendanceStorage::deleteRecord(date);
        m_calendar->clearCustomData(date);
    }
}

void AttendanceMainWindow::pushHistoryEntry(const QString& actionText, const QList<AttendanceChange>& changes,
    const WorkSchedule* beforeSchedule, const WorkSchedule* afterSchedule) {
    if (changes.isEmpty() && !(beforeSchedule && afterSchedule)) {
        return;
    }

    AttendanceHistoryEntry entry;
    entry.actionText = actionText;
    entry.changes = changes;
    entry.hasScheduleChange = beforeSchedule && afterSchedule;
    if (entry.hasScheduleChange) {
        entry.beforeSchedule = *beforeSchedule;
        entry.afterSchedule = *afterSchedule;
    }
    m_undoStack.append(entry);
    m_redoStack.clear();
    updateUndoRedoActionState();
}

bool AttendanceMainWindow::applyHistoryEntry(const AttendanceHistoryEntry& entry, bool useAfterState) {
    if (entry.changes.isEmpty() && !entry.hasScheduleChange) {
        return false;
    }

    for (const AttendanceChange& change : entry.changes) {
        applyRecordState(change.date, useAfterState ? change.after : change.before);
    }

    if (entry.hasScheduleChange) {
        const auto& schedule = useAfterState ? entry.afterSchedule : entry.beforeSchedule;
        AttendanceStorage::saveWorkSchedule(schedule);
        m_workScheduleSettingsPage->setWorkSchedule(schedule);
    }
    m_calendar->clearSelection();
    refreshMonthlyView();
    return true;
}

void AttendanceMainWindow::updateUndoRedoActionState() {
    const bool isMonthView = !m_calendar || !m_calendar->isYearOverviewVisible();
    if (m_undoAction) {
        m_undoAction->setEnabled(isMonthView && !m_undoStack.isEmpty());
    }
    if (m_redoAction) {
        m_redoAction->setEnabled(isMonthView && !m_redoStack.isEmpty());
    }
    if (m_routeBackButton) {
        m_routeBackButton->setEnabled(isMonthView && !m_undoStack.isEmpty());
    }
    if (m_routeForwardButton) {
        m_routeForwardButton->setEnabled(isMonthView && !m_redoStack.isEmpty());
    }
}

void AttendanceMainWindow::updateBatchActionState() {
    const bool isMonthView = !m_calendar->isYearOverviewVisible();
    const QList<QDate> dates = m_calendar->selectedDates();
    const QDate today = QDate::currentDate();
    m_showCurrentMonthButton->setVisible(!isMonthView
        || m_calendar->yearShown() != today.year()
        || m_calendar->monthShown() != today.month());
    if (!isMonthView) {
        m_copySelectedButton->setEnabled(false);
        m_applyCopiedButton->setEnabled(false);
        m_deleteSelectedButton->setEnabled(false);
        m_selectMonthButton->setEnabled(false);
        m_copySelectedButton->setToolTip(QStringLiteral("全年预览中不可用"));
        m_applyCopiedButton->setToolTip(QStringLiteral("全年预览中不可用"));
        m_deleteSelectedButton->setToolTip(QStringLiteral("全年预览中不可用"));
        m_selectMonthButton->setToolTip(QStringLiteral("全年预览中不可用"));
        updateContextTips({});
        return;
    }

    const bool canCopy = dates.size() == 1 && AttendanceStorage::hasArrivalRecord(dates.first());
    bool canApply = false;
    int targetCount = 0;
    int deletableCount = 0;
    int monthRecordCount = 0;
    for (const QDate& date : dates) {
        if (AttendanceStorage::hasArrivalRecord(date)) {
            ++deletableCount;
        }
    }
    if (m_hasCopiedRecord) {
        for (const QDate& date : dates) {
            if (date != m_copiedFromDate) {
                canApply = true;
                ++targetCount;
            }
        }
    }

    for (const QString& dateKey : AttendanceStorage::recordedDates()) {
        const QDate date = QDate::fromString(dateKey, QStringLiteral("yyyy-MM-dd"));
        if (date.isValid() && date.year() == m_calendar->yearShown()
            && date.month() == m_calendar->monthShown()) {
            ++monthRecordCount;
        }
    }

    m_copySelectedButton->setEnabled(canCopy);
    m_applyCopiedButton->setEnabled(canApply);
    m_deleteSelectedButton->setEnabled(deletableCount > 0);
    m_selectMonthButton->setEnabled(monthRecordCount > 0);
    if (canCopy) {
        m_copySelectedButton->setToolTip(
            QStringLiteral("复制 %1 的记录").arg(dates.first().toString(QStringLiteral("yyyy年M月d日"))));
    }
    else {
        m_copySelectedButton->setToolTip(QStringLiteral("单选一条已有记录后可复制"));
    }

    if (canApply) {
        m_applyCopiedButton->setToolTip(
            QStringLiteral("粘贴到 %1 个已选日期").arg(targetCount));
    }
    else if (m_hasCopiedRecord) {
        m_applyCopiedButton->setToolTip(QStringLiteral("选择至少一个非来源日期后可粘贴"));
    }
    else {
        m_applyCopiedButton->setToolTip(QStringLiteral("请先复制一条记录"));
    }

    if (deletableCount > 0) {
        m_deleteSelectedButton->setToolTip(
            QStringLiteral("删除当前选择中的 %1 条记录").arg(deletableCount));
    }
    else {
        m_deleteSelectedButton->setToolTip(QStringLiteral("选择已有记录后可删除"));
    }

    m_selectMonthButton->setToolTip(monthRecordCount > 0
        ? QStringLiteral("选中本月的 %1 条记录").arg(monthRecordCount)
        : QStringLiteral("本月没有记录"));

    updateContextTips(dates);
}

void AttendanceMainWindow::updateContextTips(const QList<QDate>& dates) {
    const bool shouldShow = m_isCalendarPointerInside && !m_calendar->isYearOverviewVisible();

    // 相邻工具按钮无法同时承载两块持久提示，复制来源优先展示。
    if (kShowCopyRecordPreview && shouldShow && !m_hasCopiedRecord
        && dates.size() == 1 && AttendanceStorage::hasArrivalRecord(dates.first())) {
        const QDate date = dates.first();
        const AttendanceRecord record = AttendanceStorage::loadRecord(date);
        if (!m_copyContextTip) {
            m_copyContextTip = new ElaTeachingTip(this);
            m_copyContextTip->setTailPosition(ElaTeachingTip::Auto);
            m_copyContextTip->setTarget(m_copySelectedButton);
            m_copyContextTip->setIsLightDismiss(false);
            m_copyContextTip->setCloseButtonVisible(false);
            AppTheme::bindStyleSheet(m_copyContextTip, QStringLiteral(
                "ElaTeachingTip QLabel { color: ${text}; }"));
            attachTipGlow(m_copyContextTip);
        }
        m_copyContextTip->setTitle(recordTipSummary(date, record));
        m_copyContextTip->setContent(QString());
        scheduleContextTipShow(m_copyContextTip);
    } else if (m_copyContextTip) {
        hideContextTip(m_copyContextTip);
    }

    if (shouldShow && dates.size() == 1 && m_hasCopiedRecord) {
        if (!m_applyContextTip) {
            m_applyContextTip = new ElaTeachingTip(this);
            m_applyContextTip->setTailPosition(ElaTeachingTip::Auto);
            m_applyContextTip->setTarget(m_applyCopiedButton);
            m_applyContextTip->setIsLightDismiss(false);
            m_applyContextTip->setCloseButtonVisible(false);
            AppTheme::bindStyleSheet(m_applyContextTip, QStringLiteral(
                "ElaTeachingTip QLabel { color: ${text}; }"));
            attachTipGlow(m_applyContextTip);
        }
        m_applyContextTip->setTitle(recordTipSummary(m_copiedFromDate, m_copiedRecord));
        m_applyContextTip->setContent(QString());
        scheduleContextTipShow(m_applyContextTip);
    } else if (m_applyContextTip) {
        hideContextTip(m_applyContextTip);
    }
}

void AttendanceMainWindow::refreshContextTipPositions() {
    const auto refreshTip = [](ElaTeachingTip* tip) {
        if (!tip || !tip->isVisible()) {
            return;
        }
        tip->closeTip();
        tip->showTip();
    };
    refreshTip(m_copyContextTip);
    refreshTip(m_applyContextTip);
    refreshTip(m_statsContextTip);
}

void AttendanceMainWindow::updateCalendarAppearance(const MonthlyAttendanceSnapshot& snapshot) {
    // Date formats and custom cell text are cached by absolute date. Clear the
    // previously rendered month first so spill-over dates do not retain stale styling.
    for (const QDate& date : m_renderedCalendarDates) {
        m_calendar->setDateTextFormat(date, QTextCharFormat());
        m_calendar->clearCustomData(date);
    }
    m_renderedCalendarDates.clear();

    for (auto it = snapshot.dayViews.constBegin(); it != snapshot.dayViews.constEnd(); ++it) {
        const QDate date = it.key();
        const AttendanceDayView& dayView = it.value();
        m_renderedCalendarDates.append(date);

        if (dayView.hasWorkTimes) {
            // 有打卡记录，显示绿色背景
            QTextCharFormat format;
            QColor defaultCol(144, 238, 144); // 浅绿色
            if (!dayView.needAverageCal) {
                defaultCol = QColor("#acfdea");
            }
            format.setBackground(defaultCol);
            
            m_calendar->setDateTextFormat(date, format);
        }
        else {
            // 清除格式
            m_calendar->setDateTextFormat(date, QTextCharFormat());
            m_calendar->clearCustomData(date);
        }
    }
}

void AttendanceMainWindow::updateMonthlyStatistics(const MonthlyAttendanceSnapshot& snapshot) {
    for (auto it = snapshot.dayViews.constBegin(); it != snapshot.dayViews.constEnd(); ++it) {
        const QDate date = it.key();
        const AttendanceDayView& dayView = it.value();

        if (dayView.hasRecord) {
            QVariantMap info;
            info["hasWorkTimes"] = dayView.hasWorkTimes;
            info["needAverageCal"] = dayView.needAverageCal;
            info["arrivalTime"] = dayView.arrivalText;
            info["departureTime"] = dayView.departureText;
            info["hasMealAllowance"] = snapshot.showMealAllowanceMarker
                && dayView.hasMealAllowance;
            info["hasNote"] = dayView.hasNote;
            info["hasCustomSchedule"] = dayView.hasCustomSchedule;
            info["note"] = dayView.note;
            m_calendar->setCustomData(date, info);
        }
    }

    QString stats = QString("统计月份: %1年%2月\n")
        .arg(snapshot.year)
        .arg(snapshot.month);
    stats += QString("工作天数: %1天\n").arg(snapshot.workDays);
    stats += QString("餐补次数: %1次\n").arg(snapshot.mealAllowanceCount);
    stats += QString("总加班时间: %1小时%2分钟\n")
        .arg(snapshot.totalOvertimeMinutes / 60)
        .arg(snapshot.totalOvertimeMinutes % 60);
    stats += QString("总迟到时间: %1小时%2分钟\n")
        .arg(snapshot.totalLateMinutes / 60)
        .arg(snapshot.totalLateMinutes % 60);
    stats += QString("总早退时间: %1小时%2分钟\n")
        .arg(snapshot.totalEarlyLeaveMinutes / 60)
        .arg(snapshot.totalEarlyLeaveMinutes % 60);
    const QString averageOvertime = snapshot.workDays > 0
        ? QString::number(snapshot.totalOvertimeMinutes / (60.0 * snapshot.workDays), 'f', 3)
        : QStringLiteral("--");
    if (snapshot.workDays > 0) {
        stats += QString("平均加班时间: %1小时").arg(averageOvertime);
    }
    if (!stats.endsWith(QLatin1Char('\n'))) stats += QLatin1Char('\n');
    stats += AttendanceStatsService::describeOvertimeTargetGap(snapshot, 120);
    stats += QLatin1Char('\n')
        + AttendanceStatsService::describeOvertimeTargetGap(snapshot, 150);
    stats += QLatin1Char('\n')
        + AttendanceStatsService::describeOvertimeTargetGap(snapshot, 180);

    m_monthlyStatsText = stats;
    m_statsLabelFullText = QString("平均加班 %1 小时 | 餐补 %2 次")
        .arg(averageOvertime)
        .arg(snapshot.mealAllowanceCount);
    m_statsLabelCompactText = QString("%1 | %2")
        .arg(averageOvertime)
        .arg(snapshot.mealAllowanceCount);
    m_statsLabel->setMinimumWidth(
        m_statsLabel->fontMetrics().horizontalAdvance(m_statsLabelCompactText) + 34);
    m_statsLabel->setText(m_statsLabelFullText);
    scheduleStatsLabelPresentationUpdate();
}

void AttendanceMainWindow::scheduleStatsLabelPresentationUpdate()
{
    if (m_statsLabelRefreshPending) {
        return;
    }
    m_statsLabelRefreshPending = true;
    QTimer::singleShot(0, this, [this] {
        m_statsLabelRefreshPending = false;
        updateStatsLabelPresentation();
    });
}

void AttendanceMainWindow::updateStatsLabelPresentation()
{
    if (!m_statsLabel || m_statsLabelFullText.isEmpty()) {
        return;
    }

    const int fullWidth = m_statsLabel->fontMetrics().horizontalAdvance(m_statsLabelFullText) + 26;
    const bool usesCompactText = m_statsLabel->text() == m_statsLabelCompactText;
    if (!usesCompactText && m_statsLabel->width() < fullWidth) {
        m_statsLabel->setText(m_statsLabelCompactText);
        return;
    }

    if (usesCompactText && m_toolbarStretch
        && m_statsLabel->width() + m_toolbarStretch->geometry().width() >= fullWidth) {
        m_statsLabel->setText(m_statsLabelFullText);
    }
}

void AttendanceMainWindow::setupBackupUi()
{
    m_backupClient = new BackupClient(
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation), this);
    m_workScheduleSettingsPage->setBackupEnabled(m_backupClient->isEnabled());
    m_workScheduleSettingsPage->setBackupStatus(m_backupClient->statusText());
    connect(m_workScheduleSettingsPage, &WorkScheduleSettingsPage::backupEnabledChanged,
        m_backupClient, &BackupClient::setEnabled);
    connect(m_backupClient, &BackupClient::enabledChanged,
        m_workScheduleSettingsPage, &WorkScheduleSettingsPage::setBackupEnabled);
    connect(m_backupClient, &BackupClient::statusChanged,
        m_workScheduleSettingsPage, &WorkScheduleSettingsPage::setBackupStatus);
    connect(m_workScheduleSettingsPage, &WorkScheduleSettingsPage::backupNowRequested,
        m_backupClient, &BackupClient::backupNow);
    connect(m_workScheduleSettingsPage, &WorkScheduleSettingsPage::backupDownloadRequested,
        m_backupClient, &BackupClient::listBackups);
    connect(m_backupClient, &BackupClient::operationFailed, this, [this](const QString& message) {
        QMessageBox::warning(this, QStringLiteral("本机备份"), message);
    });
    connect(m_backupClient, &BackupClient::backupDownloaded, this, [this](const QString&) {
        showStatusMessage(QStringLiteral("备份已下载保存"));
    });
    connect(m_backupClient, &BackupClient::backupsListed, this, [this](const QJsonArray& entries) {
        QStringList days;
        for (const QJsonValue& value : entries) {
            const QString day = value.toObject().value(QStringLiteral("date")).toString();
            if (QDate::fromString(day, Qt::ISODate).isValid()) {
                days.append(day);
            }
        }
        if (days.isEmpty()) {
            QMessageBox::information(this, QStringLiteral("本机备份"), QStringLiteral("最近三天暂无本机备份。"));
            return;
        }
        bool accepted = false;
        const QString day = QInputDialog::getItem(this, QStringLiteral("下载本机备份"),
            QStringLiteral("选择备份日期（包含全部考勤数据）："), days, 0, false, &accepted);
        if (!accepted) {
            return;
        }
        const QString destination = QFileDialog::getSaveFileName(this, QStringLiteral("保存数据库备份"),
            QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation))
                .filePath(QStringLiteral("attendance-%1.db").arg(day)),
            QStringLiteral("SQLite 数据库 (*.db)"));
        if (!destination.isEmpty()) {
            m_backupClient->downloadBackup(day, destination);
        }
    });
}

void AttendanceMainWindow::setupUpdateUi() {
#ifdef Q_OS_MACOS
    auto* help = menuBar()->addMenu(QStringLiteral("帮助"));
    m_macUpdateAction = help->addAction(QStringLiteral("检查更新…"), this, &AttendanceMainWindow::onCheckForUpdatesClicked);
    m_macUpdateAction->setMenuRole(QAction::NoRole);
    m_macInstallAction = help->addAction(QStringLiteral("安装更新…"), this, &AttendanceMainWindow::showUpdateConfirmDialog);
    m_macInstallAction->setVisible(false);
#else
    m_updateToolsHost = new QWidget(this);
    m_updateToolsHost->setFixedHeight(48);
    auto* toolsLayout = new QHBoxLayout(m_updateToolsHost);
    toolsLayout->setContentsMargins(4, 0, 4, 0);
    toolsLayout->setSpacing(2);

    const auto makeAppBarButton = [this](ElaIconType::IconName icon) {
        auto* button = new ElaToolButton(m_updateToolsHost);
        button->setElaIcon(icon);
        button->setFixedSize(40, 48);
        button->setCursor(Qt::PointingHandCursor);
        return button;
    };
    m_updateCheckButton = makeAppBarButton(ElaIconType::ArrowsRotate);
    m_updateCheckButton->setToolTip(QStringLiteral("检查更新"));
    auto* themeToggleButton = makeAppBarButton(ElaIconType::Moon);
    themeToggleButton->setObjectName(QStringLiteral("titleBarThemeToggle"));
    themeToggleButton->setFocusPolicy(Qt::StrongFocus);
    const auto updateThemeToggle = [themeToggleButton] {
        const bool nightMode = AppTheme::isNightMode();
        themeToggleButton->setElaIcon(nightMode ? ElaIconType::SunBright : ElaIconType::Moon);
        const QString action = nightMode ? QStringLiteral("切换到日间主题")
                                         : QStringLiteral("切换到夜间主题");
        themeToggleButton->setToolTip(action);
        themeToggleButton->setAccessibleName(action);
    };
    updateThemeToggle();
    connect(eTheme, &ElaTheme::themeModeChanged, themeToggleButton, updateThemeToggle);
    connect(themeToggleButton, &ElaToolButton::clicked, this, [] {
        AppTheme::setNightMode(!AppTheme::isNightMode());
    });
    // 角标用 ElaIconButton 以支持醒目的独立配色；更新就绪时常亮绿色。
    m_updateIndicatorButton =
        new ElaIconButton(ElaIconType::CloudArrowDown, 18, 40, 48, m_updateToolsHost);
    m_updateIndicatorButton->setCursor(Qt::PointingHandCursor);
    m_updateIndicatorButton->setLightIconColor(QColor(QStringLiteral("#1AA229")));
    m_updateIndicatorButton->setLightHoverIconColor(QColor(QStringLiteral("#128020")));
    m_updateIndicatorButton->setDarkIconColor(QColor(QStringLiteral("#3DD05C")));
    m_updateIndicatorButton->setDarkHoverIconColor(QColor(QStringLiteral("#6BE384")));
    m_updateIndicatorButton->setVisible(false);
    toolsLayout->addWidget(themeToggleButton);
    toolsLayout->addWidget(m_updateCheckButton);
    toolsLayout->addWidget(m_updateIndicatorButton);
    setCustomWidget(ElaAppBarType::RightArea, m_updateToolsHost);
    // 在自定义区域前插入弹性空隙，使其紧贴最小化/关闭按钮。
    if (auto* hostAppBar = qobject_cast<ElaAppBar*>(m_updateToolsHost->parentWidget())) {
        if (auto* boxLayout = qobject_cast<QBoxLayout*>(hostAppBar->layout())) {
            const int hostIndex = boxLayout->indexOf(m_updateToolsHost);
            if (hostIndex >= 0) {
                boxLayout->insertStretch(hostIndex);
            }
        }
    }

    connect(m_updateCheckButton, &ElaToolButton::clicked,
        this, &AttendanceMainWindow::onCheckForUpdatesClicked);
    connect(m_updateIndicatorButton, &ElaIconButton::clicked,
        this, &AttendanceMainWindow::showUpdateConfirmDialog);
#endif
    connect(m_updateChecker, &UpdateChecker::checkFinished,
        this, &AttendanceMainWindow::onUpdateCheckFinished);
    connect(m_updateChecker, &UpdateChecker::downloadProgress,
        this, &AttendanceMainWindow::onUpdateDownloadProgress);
    connect(m_updateChecker, &UpdateChecker::applyReady,
        this, &AttendanceMainWindow::onUpdateApplyReady);
    connect(m_updateChecker, &UpdateChecker::failed,
        this, &AttendanceMainWindow::onUpdateFailed);

    // 重启后读取"待更新"标记，提示本次更新已完成。
#ifdef Q_OS_MACOS
    const QString pendingVersion = QCoreApplication::arguments().filter("--attendance-updated=").isEmpty()
        ? QString() : QCoreApplication::applicationVersion();
#else
    const QString pendingVersion = UpdateChecker::takePendingUpdateVersion();
#endif
    if (!pendingVersion.isEmpty()) {
        QTimer::singleShot(600, this, [this, pendingVersion] {
            ElaMessageBar::success(ElaMessageBarType::Top, QStringLiteral("更新"),
                QStringLiteral("已更新到版本 %1").arg(pendingVersion), 4000, this);
        });
    }
    // 启动后检查一次更新；有新版本显示提示，无更新或连接失败时保持安静。
    QTimer::singleShot(3000, this, [this] {
        if (!m_updateChecker->isDownloadInProgress()) {
            m_updateChecker->checkForUpdates(false);
        }
    });
}

void AttendanceMainWindow::setupSettingsPageTransition() {
    const auto stacks = findChildren<QStackedWidget*>();
    for (QStackedWidget* stack : stacks) {
        if (stack->objectName() == QLatin1String("ElaCentralStackedWidget")
            && m_settingsRoutePage
            && stack->indexOf(m_settingsRoutePage) >= 0) {
            m_centralStack = stack;
            break;
        }
    }
    if (!m_centralStack || !m_centralStack->parentWidget()) {
        return;
    }

    m_currentCentralPage = m_centralStack->currentWidget();
    QWidget* overlayParent = m_centralStack->parentWidget();
    m_settingsOverlay = new QWidget(overlayParent);
    m_settingsOverlay->setAttribute(Qt::WA_StyledBackground, true);
    AppTheme::bindStyleSheet(m_settingsOverlay, QStringLiteral("background: ${window};"));
    m_workScheduleSettingsPage->setParent(m_settingsOverlay);
    m_workScheduleSettingsPage->setGeometry(m_settingsOverlay->rect());
    m_settingsOverlay->hide();

    m_settingsTransitionBlocker = new QWidget(overlayParent);
    m_settingsTransitionBlocker->setAttribute(Qt::WA_StyledBackground, true);
    m_settingsTransitionBlocker->setStyleSheet(QStringLiteral("background: transparent;"));
    m_settingsTransitionBlocker->hide();

    m_settingsPageAnimation = new QPropertyAnimation(m_settingsOverlay, "pos", this);
    m_settingsPageAnimation->setDuration(240);
    m_settingsPageAnimation->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_settingsPageAnimation, &QPropertyAnimation::finished,
        this, &AttendanceMainWindow::finishSettingsPageTransition);
    connect(m_centralStack, &QStackedWidget::currentChanged,
        this, &AttendanceMainWindow::onCentralPageChanged);
    m_centralStack->installEventFilter(this);
}

void AttendanceMainWindow::onCentralPageChanged(int index) {
    QWidget* page = m_centralStack->widget(index);
    QWidget* previous = m_currentCentralPage;
    m_currentCentralPage = page;
    if (!m_settingsRoutePage || previous == page) {
        return;
    }

    if (m_isSettingsPageTransitioning) {
        cancelSettingsPageTransition();
        return;
    }

    if (page == m_settingsRoutePage) {
        startSettingsPageTransition(true, previous);
    }
    else if (previous == m_settingsRoutePage) {
        // 先让新页面完成首帧绘制，再将设置页盖回去做收起动画。
        // 否则设置页移开时会露出上一帧的残留内容。
        m_settingsOverlay->hide();
        page->setGeometry(m_centralStack->contentsRect());
        page->show();
        page->repaint();
        startSettingsPageTransition(false, page);
    }
}

void AttendanceMainWindow::startSettingsPageTransition(bool entering, QWidget* backdropPage) {
    if (!m_centralStack || !m_settingsOverlay || !m_settingsPageAnimation) {
        return;
    }

    cancelSettingsPageTransition();
    const QRect contentRect = m_centralStack->contentsRect();
    const QRect overlayRect = m_centralStack->geometry();
    m_settingsTransitionBackdrop = backdropPage;
    m_isSettingsPageTransitioning = true;
    m_isSettingsPageEntering = entering;

    if (entering) {
        m_settingsRoutePage->hide();
    }
    if (backdropPage) {
        backdropPage->setGeometry(contentRect);
        backdropPage->show();
        backdropPage->lower();
    }

    m_settingsTransitionBlocker->setGeometry(overlayRect);
    m_settingsTransitionBlocker->show();
    m_settingsTransitionBlocker->raise();

    m_settingsOverlay->setGeometry(overlayRect);
    m_settingsOverlay->show();
    m_settingsOverlay->raise();
    m_workScheduleSettingsPage->setGeometry(m_settingsOverlay->rect());
    m_workScheduleSettingsPage->show();

    const QPoint shownPosition = overlayRect.topLeft();
    const QPoint hiddenPosition(overlayRect.left(), overlayRect.bottom() + 1);
    m_settingsOverlay->move(entering ? hiddenPosition : shownPosition);
    const QEasingCurve easingCurve(entering ? QEasingCurve::OutCubic : QEasingCurve::InCubic);
    m_settingsPageAnimation->setEasingCurve(easingCurve);
    m_settingsPageAnimation->setStartValue(entering ? hiddenPosition : shownPosition);
    m_settingsPageAnimation->setEndValue(entering ? shownPosition : hiddenPosition);
    m_settingsPageAnimation->start();
}

void AttendanceMainWindow::cancelSettingsPageTransition() {
    if (m_settingsPageAnimation) {
        m_settingsPageAnimation->stop();
    }
    if (m_settingsTransitionBlocker) {
        m_settingsTransitionBlocker->hide();
    }
    if (m_settingsTransitionBackdrop
        && m_settingsTransitionBackdrop != m_centralStack->currentWidget()) {
        m_settingsTransitionBackdrop->hide();
    }
    if (m_centralStack->currentWidget() == m_settingsRoutePage) {
        m_settingsOverlay->setGeometry(m_centralStack->geometry());
        m_workScheduleSettingsPage->setGeometry(m_settingsOverlay->rect());
        m_settingsOverlay->show();
        m_settingsOverlay->raise();
    }
    else {
        m_settingsOverlay->hide();
    }
    m_settingsTransitionBackdrop = nullptr;
    m_isSettingsPageTransitioning = false;
}

void AttendanceMainWindow::finishSettingsPageTransition() {
    if (!m_isSettingsPageTransitioning) {
        return;
    }

    m_settingsTransitionBlocker->hide();
    if (m_isSettingsPageEntering) {
        if (m_settingsTransitionBackdrop) {
            m_settingsTransitionBackdrop->hide();
        }
        m_settingsOverlay->setGeometry(m_centralStack->geometry());
        m_settingsOverlay->show();
        m_settingsOverlay->raise();
        m_workScheduleSettingsPage->setGeometry(m_settingsOverlay->rect());
        m_workScheduleSettingsPage->show();
    }
    else {
        m_settingsOverlay->hide();
    }

    m_settingsTransitionBackdrop = nullptr;
    m_isSettingsPageTransitioning = false;
}

void AttendanceMainWindow::onCheckForUpdatesClicked() {
#ifdef Q_OS_MACOS
    if (m_updateChecker->isDownloadInProgress()) return;
    m_macUpdateAction->setEnabled(false);
#else
    if (!m_updateCheckButton || m_updateChecker->isDownloadInProgress()) {
        return;
    }
    m_updateCheckButton->setEnabled(false);
#endif
    m_updateChecker->checkForUpdates(true);
}

void AttendanceMainWindow::onUpdateCheckFinished(const UpdateReleaseInfo& info, bool userInitiated) {
#ifdef Q_OS_MACOS
    m_macUpdateAction->setEnabled(true);
#else
    m_updateCheckButton->setEnabled(true);
#endif
    const bool newlyAvailable = !m_hasAvailableUpdate || m_availableUpdate.version != info.version;
    m_availableUpdate = info;
    m_hasAvailableUpdate = info.available && info.isNewer;
#ifdef Q_OS_MACOS
    m_macInstallAction->setVisible(m_hasAvailableUpdate);
    if (m_hasAvailableUpdate) {
        m_macInstallAction->setText(QStringLiteral("安装更新 %1…").arg(info.version));
        if (userInitiated) {
            showUpdateConfirmDialog();
        } else if (newlyAvailable) {
            ElaMessageBar::success(ElaMessageBarType::Top, QStringLiteral("检查更新"),
                QStringLiteral("发现新版本 %1，可在“帮助”菜单中安装。").arg(info.version), 6000, this);
        }
    }
#else
    m_updateIndicatorButton->setVisible(m_hasAvailableUpdate);
    if (m_hasAvailableUpdate) {
        m_updateIndicatorButton->setToolTip(
            QStringLiteral("发现新版本 %1，点击更新").arg(info.version));
        if (userInitiated || newlyAvailable) {
            ElaMessageBar::success(ElaMessageBarType::Top, QStringLiteral("检查更新"),
                QStringLiteral("发现新版本 %1，请点击标题栏的下载图标。").arg(info.version),
                6000, this);
        }
    }
#endif
    else if (userInitiated) {
        if (!info.errorMessage.isEmpty()) {
            ElaMessageBar::warning(ElaMessageBarType::Top, QStringLiteral("检查更新"),
                info.errorMessage, 4000, this);
        }
        else {
            ElaMessageBar::information(ElaMessageBarType::Top, QStringLiteral("检查更新"),
                QStringLiteral("当前已是最新版本。"), 3000, this);
        }
    }
}

void AttendanceMainWindow::showAboutDialog()
{
    auto* dialog = new ElaDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QStringLiteral("关于 %1").arg(QApplication::applicationDisplayName()));
    dialog->setModal(true);
    dialog->setFixedSize(410, 440);
    dialog->setAppBarHeight(42);
    dialog->setWindowButtonFlags(ElaAppBarType::CloseButtonHint);
#ifdef Q_OS_MACOS
    configureMacDialog(dialog);
#endif
    AppTheme::bindStyleSheet(dialog, QStringLiteral("ElaDialog { background: ${surface}; }"));

    auto* contentLayout = new QVBoxLayout(dialog);
    contentLayout->setContentsMargins(20, 12, 20, 18);
    contentLayout->setSpacing(0);

    auto* logoLabel = new QLabel(dialog);
    logoLabel->setFixedSize(76, 76);
    logoLabel->setPixmap(QIcon(QStringLiteral(":/Icons/logo.ico")).pixmap(76, 76));
    contentLayout->addWidget(logoLabel, 0, Qt::AlignHCenter);
    contentLayout->addSpacing(32);

    auto* titleLabel = new QLabel(QStringLiteral("关于软件"), dialog);
    titleLabel->setAlignment(Qt::AlignCenter);
    titleLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    AppTheme::bindStyleSheet(titleLabel, QStringLiteral("color: ${text}; font-size: 20px; font-weight: 600;"));
    contentLayout->addWidget(titleLabel);
    contentLayout->addSpacing(16);

    auto* detailsLabel = new QLabel(
        QStringLiteral("名称：工时簿\n版本：%1\n数据存储：本地 SQLite 数据库\n数据迁移：支持 JSON 导入与导出\n\n"
                       "考勤记录保存在本机。开启自动备份后，完整数据库会上传至配置的局域网服务器，并保留最近三天。")
            .arg(QCoreApplication::applicationVersion()), dialog);
    detailsLabel->setWordWrap(true);
    detailsLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    AppTheme::bindStyleSheet(detailsLabel, QStringLiteral("color: ${secondaryText}; font-size: 13px; line-height: 1.55;"));
    contentLayout->addWidget(detailsLabel);
    contentLayout->addStretch();

    auto* confirmButton = new ElaPushButton(QStringLiteral("确定"), dialog);
    confirmButton->setFixedSize(84, 32);
    confirmButton->setCursor(Qt::PointingHandCursor);
    confirmButton->setLightDefaultColor(QColor(QStringLiteral("#1769aa")));
    confirmButton->setLightHoverColor(QColor(QStringLiteral("#0f5c9b")));
    confirmButton->setLightTextColor(Qt::white);
    confirmButton->setDarkDefaultColor(QColor(QStringLiteral("#327db8")));
    confirmButton->setDarkHoverColor(QColor(QStringLiteral("#3f8dcc")));
    confirmButton->setDarkTextColor(Qt::white);
    connect(confirmButton, &ElaPushButton::clicked, dialog, &QDialog::accept);
    contentLayout->addWidget(confirmButton, 0, Qt::AlignHCenter);
    dialog->exec();
}

void AttendanceMainWindow::showUpdateConfirmDialog() {
    if (!m_hasAvailableUpdate || m_updateChecker->isDownloadInProgress()) {
        return;
    }
#ifdef Q_OS_MACOS
    if (m_workScheduleSettingsPage->hasPendingChanges() || m_calendar->hasQuickEdit()) {
        showStatusMessage(QStringLiteral("请先完成当前编辑，再安装更新。"));
        return;
    }
#endif
    auto* dialog = new ElaContentDialog(this);
    dialog->setObjectName(QStringLiteral("updateConfirmDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    // 日志采用阅读式排版，短内容收紧高度，长内容在独立区域滚动。
    auto* content = new QWidget(dialog);
    content->setFixedWidth(qMin(600, width() - 80));
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(24, 24, 24, 18);
    layout->setSpacing(18);
    auto* titleRow = new QHBoxLayout;
    titleRow->setSpacing(12);
    auto* title = new QLabel(QStringLiteral("发现新版本"), content);
    QFont titleFont = title->font();
    titleFont.setPixelSize(21);
    titleFont.setBold(true);
    title->setFont(titleFont);
    AppTheme::bindStyleSheet(title, QStringLiteral("color: ${text};"));
    titleRow->addWidget(title);
    auto* version = new QLabel(m_availableUpdate.version, content);
    version->setTextFormat(Qt::PlainText);
    AppTheme::bindStyleSheet(version, QStringLiteral(
        "color: ${accent}; background: ${accentSurface}; border-radius: 5px;"
        "padding: 4px 9px; font-size: 12px;"));
    titleRow->addWidget(version, 0, Qt::AlignVCenter);
    titleRow->addStretch();
    layout->addLayout(titleRow);
    auto* notes = new QTextBrowser(content);
    notes->setObjectName(QStringLiteral("updateReleaseNotes"));
    notes->setFrameShape(QFrame::NoFrame);
    notes->setOpenLinks(false);
    AppTheme::bindStyleSheet(notes, QStringLiteral(
        "QTextBrowser { border: none; background: transparent; color: ${secondaryText}; }"));
    QFont notesFont = notes->font();
    notesFont.setPixelSize(13);
    notes->setFont(notesFont);
    notes->document()->setDocumentMargin(0);
    notes->setPlainText(m_availableUpdate.notes.isEmpty()
        ? QStringLiteral("此版本未提供更新日志。") : m_availableUpdate.notes.trimmed());
    notes->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    notes->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    for (auto block = notes->document()->begin(); block.isValid(); block = block.next()) {
        QTextCursor cursor(block);
        QTextBlockFormat paragraph;
        paragraph.setLineHeight(150, QTextBlockFormat::ProportionalHeight);
        paragraph.setBottomMargin(block.next().isValid() ? 14 : 0);
        cursor.setBlockFormat(paragraph);
        // 清单使用“标题：说明”时突出标题，原始日志内容保持可复制。
        const QString text = block.text();
        int separator = text.indexOf(QChar(0xff1a));
        if (separator < 0) separator = text.indexOf(QLatin1Char(':'));
        if (separator > 0 && separator <= 32) {
            cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor, separator + 1);
            QTextCharFormat heading;
            heading.setFontWeight(QFont::DemiBold);
            cursor.mergeCharFormat(heading);
        }
    }
    // 独立测量以避开显示前的视口尺寸，预留滚动条宽度避免临界换行被裁切。
    {
        const std::unique_ptr<QTextDocument> measurement(notes->document()->clone());
        measurement->documentLayout()->setPaintDevice(notes->viewport());
        measurement->setTextWidth(content->width() - 48 - 16);
        notes->setFixedHeight(qBound(48, qCeil(measurement->size().height()) + 8,
            qMin(300, height() - 240)));
    }
    layout->addWidget(notes);
    auto* hint = new QLabel(QStringLiteral("更新完成后程序将自动重启。"), content);
    AppTheme::bindStyleSheet(hint, QStringLiteral("color: ${mutedText}; font-size: 12px;"));
    hint->setWordWrap(true);
    layout->addWidget(hint);
    content->setFixedHeight(layout->sizeHint().height());
    dialog->setCentralWidget(content);
    dialog->setLeftButtonText(QStringLiteral("取消"));
    dialog->setMiddleButtonVisible(false);
    dialog->setRightButtonText(QStringLiteral("更新并重启"));
    connect(dialog, &ElaContentDialog::rightButtonClicked, this, [this, dialog] {
        dialog->close();
        startUpdateDownload();
    });
    dialog->exec();
}

void AttendanceMainWindow::startUpdateDownload() {
    // 无边框置顶下载弹窗，样式与 LUBAN 客户端更新一致。
    class DownloadDialog final : public QDialog {
    public:
        void reject() override {} // Use the explicit cancel button, never dismiss during installation.
    };
    auto* progressDialog = new DownloadDialog;
    progressDialog->setWindowTitle(QStringLiteral("客户端更新"));
    progressDialog->setWindowModality(Qt::ApplicationModal);
    progressDialog->setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint
        | Qt::WindowStaysOnTopHint);
    progressDialog->setFixedSize(440, 198);
    progressDialog->setObjectName(QStringLiteral("clientUpdateProgress"));
    progressDialog->setAttribute(Qt::WA_DeleteOnClose);
    AppTheme::bindStyleSheet(progressDialog, QStringLiteral(
        "QDialog#clientUpdateProgress { background: ${window}; border: 1px solid ${border}; }"
        "QLabel#updateTitle { color: ${text}; font-size: 17px; font-weight: 600; }"
        "QLabel#updateStatus { color: ${secondaryText}; font-size: 13px; }"
        "QPushButton { color: ${accent}; background: transparent; border: 1px solid ${border};"
        " padding: 6px 18px; }"
        "QPushButton:hover { background: ${accentSurface}; }"));

    auto* layout = new QVBoxLayout(progressDialog);
    layout->setContentsMargins(26, 24, 26, 20);
    layout->setSpacing(10);
    auto* titleLabel = new QLabel(QStringLiteral("客户端更新"), progressDialog);
    titleLabel->setObjectName(QStringLiteral("updateTitle"));
    auto* statusLabel = new QLabel(QStringLiteral("正在准备下载最新版本..."), progressDialog);
    statusLabel->setObjectName(QStringLiteral("updateStatus"));
    auto* progressBar = new AttendanceUpdateBar(progressDialog);
    auto* progressRow = new QHBoxLayout;
    progressRow->addWidget(progressBar, 1);
    auto* actionRow = new QHBoxLayout;
    actionRow->addStretch();
    auto* cancelButton = new QPushButton(QStringLiteral("取消下载"), progressDialog);
    cancelButton->setCursor(Qt::PointingHandCursor);
    actionRow->addWidget(cancelButton);
    layout->addWidget(titleLabel);
    layout->addWidget(statusLabel);
    layout->addLayout(progressRow);
    layout->addStretch();
    layout->addLayout(actionRow);

    m_updateProgressDialog = progressDialog;
    m_updateProgressBar = progressBar;
    m_updateStatusLabel = statusLabel;

    // 背景遮罩：半透明深色盖住主窗口，参考 LUBAN clientUpdateOverlay。
    m_updateOverlay = new QWidget(this);
    m_updateOverlay->setObjectName(QStringLiteral("clientUpdateOverlay"));
    m_updateOverlay->setAttribute(Qt::WA_StyledBackground);
    m_updateOverlay->setGeometry(rect());
    m_updateOverlay->setStyleSheet(QStringLiteral(
        "QWidget#clientUpdateOverlay { background: rgba(24, 39, 62, 72); }"));
    m_updateOverlay->show();
    m_updateOverlay->raise();

    connect(cancelButton, &QPushButton::clicked, this, [this] {
        m_updateChecker->cancelDownload();
    });
    progressDialog->show();
    // 弹窗居中到主窗口。
    progressDialog->move(geometry().center().x() - progressDialog->width() / 2,
        geometry().center().y() - progressDialog->height() / 2);
    progressDialog->raise();
    progressDialog->activateWindow();

    m_updateChecker->startDownload();
}

void AttendanceMainWindow::onUpdateDownloadProgress(int percent) {
    if (m_updateProgressBar != nullptr) {
        m_updateProgressBar->setPercent(percent);
    }
    if (m_updateStatusLabel != nullptr) {
        if (percent == 100) {
            m_updateStatusLabel->setText(QStringLiteral("正在验证应用签名与公证…"));
            if (auto* cancel = m_updateProgressDialog->findChild<QPushButton*>()) cancel->setEnabled(false);
        } else {
            m_updateStatusLabel->setText(QStringLiteral("正在下载客户端更新... %1%").arg(percent));
        }
    }
}

void AttendanceMainWindow::onUpdateApplyReady(const QString& version) {
    closeUpdateProgressDialog();
    ElaMessageBar::success(ElaMessageBarType::Top, QStringLiteral("更新"),
        QStringLiteral("版本 %1 已就绪，程序将自动重启。").arg(version), 3000, this);
    QTimer::singleShot(800, qApp, &QCoreApplication::quit);
}

void AttendanceMainWindow::onUpdateFailed(const QString& message) {
    closeUpdateProgressDialog();
    ElaMessageBar::warning(ElaMessageBarType::Top, QStringLiteral("更新"), message, 4000, this);
}

void AttendanceMainWindow::closeUpdateProgressDialog() {
    if (m_updateProgressDialog != nullptr) {
        m_updateProgressDialog->accept();
        m_updateProgressDialog->deleteLater();
        m_updateProgressDialog = nullptr;
        m_updateProgressBar = nullptr;
        m_updateStatusLabel = nullptr;
    }
    if (m_updateOverlay != nullptr) {
        m_updateOverlay->hide();
        m_updateOverlay->deleteLater();
        m_updateOverlay = nullptr;
    }
}

