#include "CustomCalendarWidget.h"
#include "AppTheme.h"
#include "TimeInputEdit.h"
#include <QKeyEvent>

#include "Data/AttendanceStorage.h"

#include <ElaTheme.h>
#include <ElaIcon.h>
#include <ElaMenu.h>

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QCursor>
#include <QEventLoop>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QRegularExpressionValidator>
#include <QScreen>
#include "ScreenLayout.h"
#include <QTimer>
#include <QTextDocument>
#include <QtMath>
#include <QWheelEvent>
#include <QWindow>
#include <algorithm>
#include <cmath>

namespace {
constexpr int kMonthHeaderHeight = 54;
constexpr int kWeekHeaderHeight = 30;
constexpr int kGridRows = 6;
constexpr int kGridColumns = 7;
constexpr int kHorizontalPadding = 6;
constexpr int kBottomPadding = 6;
#ifdef Q_OS_MACOS
// ⌘Space 由 Spotlight 占用。
const QKeySequence kToggleWorkdayStatsShortcut(Qt::CTRL | Qt::SHIFT | Qt::Key_K);
#else
const QKeySequence kToggleWorkdayStatsShortcut(Qt::CTRL | Qt::Key_Space);
#endif

const QStringList kWeekdayNames = {
    QStringLiteral("周一"), QStringLiteral("周二"), QStringLiteral("周三"),
    QStringLiteral("周四"), QStringLiteral("周五"), QStringLiteral("周六"),
    QStringLiteral("周日")
};

struct DayCellLayout {
    explicit DayCellLayout(const QRect& cell)
        : card(cell.adjusted(4, 4, -4, -4)),
          compact(card.height() < 64 || card.width() < 100),
          enlargement(qBound(0, (card.height() - 84) / 12, 2)),
          padding(card.height() < 84 ? 6 : 8 + enlargement),
          markerHeight(compact ? 16 : 18 + enlargement),
          timeFontSize(compact ? 10 : 12 + enlargement),
          footerY(card.bottom() + 1 - padding - markerHeight)
    {
        const int dateSize = compact ? 20 : 22 + enlargement * 2;
        date = QRect(card.left() + padding, card.top() + padding, dateSize, dateSize);
        const int gap = compact ? 0 : 2;
        const int lineHeight = timeFontSize + (compact ? 2 : 4);
        const int timeLeft = compact ? date.right() + 7 : card.left() + padding;
        const int timeRight = card.right() - padding - (compact ? 10 : 0);
        const int blockHeight = lineHeight * 2 + gap;
        const int timeTop = compact ? date.top()
            : qMin(card.top() + (card.height() - blockHeight) / 2, footerY - blockHeight - 2);
        arrival = QRect(timeLeft, timeTop, timeRight - timeLeft + 1, lineHeight);
        departure = arrival.translated(0, lineHeight + gap);
    }

    QRect card;
    bool compact;
    int enlargement;
    int padding;
    int markerHeight;
    int timeFontSize;
    int footerY;
    QRect date;
    QRect arrival;
    QRect departure;
};

class CalendarContextMenu final : public ElaMenu
{
public:
    using ElaMenu::ElaMenu;
    QAction* confirmedAction() const { return m_confirmedAction; }

protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton) {
            event->accept();
            return;
        }
        ElaMenu::mousePressEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton) {
            event->accept();
            hide();
            return;
        }
        m_confirmedAction = actionAt(event->pos());
        ElaMenu::mouseReleaseEvent(event);
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space) {
            m_confirmedAction = activeAction();
        }
        ElaMenu::keyPressEvent(event);
    }

private:
    QAction* m_confirmedAction = nullptr;
};

QColor softenedRecordColor(const QColor& color)
{
    if (AppTheme::isNightMode()) {
        return AppTheme::color(color.isValid() && color.blue() > color.red()
            ? AppTheme::Color::AlternateRecord : AppTheme::Color::Record);
    }
    if (!color.isValid()) {
        return AppTheme::color(AppTheme::Color::Record);
    }

    // Mix with white rather than increasing brightness: preserve the two record
    // categories while keeping the date and times visually stronger than the fill.
    return QColor((color.red() + 255) / 2, (color.green() + 255) / 2,
        (color.blue() + 255) / 2);
}
}

class CalendarNoteTip final : public QWidget
{
public:
    explicit CalendarNoteTip(QWidget* parent)
        : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                            | Qt::WindowDoesNotAcceptFocus)
        , m_content(new QLabel(this))
    {
        setObjectName(QStringLiteral("calendarNoteTip"));
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setStyleSheet(QStringLiteral("QWidget#calendarNoteTip { border: none; background: transparent; }"));
        m_content->setTextFormat(Qt::PlainText);
        m_content->setWordWrap(true);
        AppTheme::bindStyleSheet(m_content, QStringLiteral("color: ${secondaryText}; font-size: 12px;"));
        m_glowTimer.setInterval(42);
        connect(&m_glowTimer, &QTimer::timeout, this, [this] {
            m_glowPhase = (m_glowPhase + 1) % 96;
            update();
        });
        new WindowScreenTracker(this, [this] {
            updateGeometryForContent();
            reposition();
        });
    }

    void showForCell(QWidget* anchor, const QRect& cell, const QString& note)
    {
        m_anchor = anchor;
        m_cell = cell;
        m_note = note;
        trackWindow(anchor ? anchor->window() : nullptr);
        updateGeometryForContent();
        reposition();
        show();
        raise();
        if (!m_glowTimer.isActive()) {
            m_glowTimer.start();
        }
    }

    void hideTip()
    {
        hide();
        m_glowTimer.stop();
        m_glowPhase = 0;
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        Q_UNUSED(event)
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(rect(), Qt::transparent);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        constexpr double kTwoPi = 6.283185307179586;
        const double phase = static_cast<double>(m_glowPhase) * kTwoPi / 96.0;
        const int glowAlpha = 34 + qRound((std::sin(phase) + 1.0) * 18.0);
        painter.setPen(QPen(QColor(55, 131, 190, glowAlpha), 2));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(rect().adjusted(1, 1, -2, -2), 7, 7);
        painter.setPen(QPen(AppTheme::color(AppTheme::Color::HoverBorder)));
        painter.setBrush(AppTheme::color(AppTheme::Color::Surface));
        painter.drawRoundedRect(rect().adjusted(1, 1, -2, -2), 6, 6);
    }

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == m_trackedWindow && isVisible()
            && (event->type() == QEvent::Move || event->type() == QEvent::Resize
                || event->type() == QEvent::WindowStateChange)) {
            reposition();
        }
        return QWidget::eventFilter(watched, event);
    }

private:
    QScreen* currentScreen() const
    {
        if (!m_anchor) {
            return nullptr;
        }
        if (QScreen* screen = QApplication::screenAt(m_anchor->mapToGlobal(m_cell.center()))) {
            return screen;
        }
        return ScreenLayout::screenForWidget(m_anchor);
    }

    void trackWindow(QWidget* window)
    {
        if (m_trackedWindow == window) {
            return;
        }
        if (m_trackedWindow) {
            m_trackedWindow->removeEventFilter(this);
        }
        m_trackedWindow = window;
        if (m_trackedWindow) {
            m_trackedWindow->installEventFilter(this);
        }
    }

    void updateGeometryForContent()
    {
        const QRect available = currentScreen() ? currentScreen()->availableGeometry() : QRect(0, 0, 800, 600);
        const int horizontalMargin = 14;
        const int verticalMargin = 10;
        const int maxTextWidth = qMax(160, qMin(400, available.width() - 48));
        const int minimumTextWidth = qMin(180, maxTextWidth);
        QFontMetrics metrics(m_content->font());
        int naturalTextWidth = 0;
        for (const QString& line : m_note.split(QLatin1Char('\n'))) {
            naturalTextWidth = qMax(naturalTextWidth, metrics.horizontalAdvance(line));
        }
        const int textWidth = qBound(minimumTextWidth, naturalTextWidth + 2, maxTextWidth);
        m_content->setText(m_note);
        // setFixedHeight() constrains QLabel's subsequent heightForWidth() calls.
        // Reset it before measuring a shorter replacement note.
        m_content->setMinimumHeight(0);
        m_content->setMaximumHeight(QWIDGETSIZE_MAX);
        m_content->setFixedWidth(textWidth);

        QTextDocument textDocument;
        textDocument.setDocumentMargin(0);
        textDocument.setDefaultFont(m_content->font());
        textDocument.setPlainText(m_note);
        textDocument.setTextWidth(textWidth);
        const int maxTextHeight = qMax(metrics.lineSpacing(), available.height() - 48);
        const int textHeight = qMin(maxTextHeight,
            qMax(metrics.lineSpacing(), qCeil(textDocument.size().height())));
        m_content->setFixedHeight(textHeight);
        resize(textWidth + horizontalMargin * 2, textHeight + verticalMargin * 2);
        m_content->setGeometry(horizontalMargin, verticalMargin, textWidth, textHeight);
    }

    void reposition()
    {
        QScreen* screen = currentScreen();
        if (!screen || !m_anchor) {
            return;
        }
        const QRect available = screen->availableGeometry();
        if (windowHandle() && windowHandle()->screen() != screen) {
            windowHandle()->setScreen(screen);
            updateGeometryForContent();
        }
        const QRect cellGlobal(m_anchor->mapToGlobal(m_cell.topLeft()), m_cell.size());
        constexpr int kGap = 8;
        QPoint position(cellGlobal.center().x() - width() / 2, cellGlobal.top() - height() - kGap);
        if (position.y() < available.top() + kGap) {
            position.setY(cellGlobal.bottom() + kGap);
        }
        setGeometry(ScreenLayout::fittedGeometry(QRect(position, size()), available, kGap));
    }

    QLabel* m_content = nullptr;
    QPointer<QWidget> m_anchor;
    QPointer<QWidget> m_trackedWindow;
    QRect m_cell;
    QString m_note;
    QTimer m_glowTimer;
    int m_glowPhase = 0;
};

CustomCalendarWidget::CustomCalendarWidget(QWidget* parent, std::function<QDate()> todayProvider)
    : QWidget(parent)
    , m_todayProvider(todayProvider ? std::move(todayProvider) : [] { return QDate::currentDate(); })
    , m_pageDate(QDate(m_todayProvider().year(), m_todayProvider().month(), 1))
{
    connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { update(); });
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    m_noteTip = new CalendarNoteTip(this);
    setMinimumHeight(440);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setAttribute(Qt::WA_OpaquePaintEvent);

    m_toggleWorkdayStatsAction = new QAction(this);
    m_toggleWorkdayStatsAction->setShortcut(kToggleWorkdayStatsShortcut);
    m_toggleWorkdayStatsAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    m_toggleWorkdayStatsAction->setAutoRepeat(false);
    m_toggleWorkdayStatsAction->setEnabled(false);
    addAction(m_toggleWorkdayStatsAction);
    connect(m_toggleWorkdayStatsAction, &QAction::triggered, this, [this] {
        if (m_selectedDates.size() == 1 && canToggleWorkdayStats(m_selectedDates.first())) {
            emit toggleWorkdayStatsRequested(m_selectedDates.first());
        }
    });

    m_quickEditError = new QLabel(this);
    m_quickEditError->setAlignment(Qt::AlignCenter);
    m_quickEditError->setAttribute(Qt::WA_TransparentForMouseEvents);
    AppTheme::bindStyleSheet(m_quickEditError, QStringLiteral(
        "QLabel { color: ${danger}; background: ${dangerSurface}; border-radius: 3px; font-size: 10px; }"));
    m_quickEditError->hide();

    m_quickNextDayHint = new QLabel(QStringLiteral("次日离岗"), this);
    m_quickNextDayHint->setAlignment(Qt::AlignCenter);
    m_quickNextDayHint->setAttribute(Qt::WA_TransparentForMouseEvents);
    AppTheme::bindStyleSheet(m_quickNextDayHint, QStringLiteral(
        "QLabel { color: ${accent}; background: ${accentSurface}; border-radius: 3px; font-size: 10px; }"));
    m_quickNextDayHint->hide();

    m_quickArrival = new QLineEdit(this);
    m_quickDeparture = new QLineEdit(this);
    m_quickArrival->setObjectName(QStringLiteral("quickArrivalTime"));
    m_quickDeparture->setObjectName(QStringLiteral("quickDepartureTime"));
    m_quickArrival->setAccessibleName(QStringLiteral("到岗时间"));
    m_quickDeparture->setAccessibleName(QStringLiteral("离岗时间"));
    auto* timeValidator = new QRegularExpressionValidator(
        QRegularExpression(QStringLiteral("[0-9]{0,4}|[0-9]{0,2}[:：][0-9]{0,2}")), this);
    for (auto* editor : {m_quickArrival, m_quickDeparture}) {
        editor->setAlignment(Qt::AlignCenter);
        editor->setAttribute(Qt::WA_InputMethodEnabled, false);
        editor->setValidator(timeValidator);
        editor->setToolTip(QStringLiteral("%1（如 9:30 或 0930）\nTab 切换，Enter 保存，Esc 取消")
            .arg(editor->accessibleName()));
        editor->installEventFilter(this);
        editor->hide();
        AppTheme::bindStyleSheet(editor, QStringLiteral(
            "QLineEdit { color: ${text}; background: ${surface}; border: 1px solid ${border};"
            " border-radius: 3px; padding: 0; font-size: 12px; }"
            "QLineEdit:focus { border-color: ${selectionBorder}; }"));
        connect(editor, &QLineEdit::textChanged, this, &CustomCalendarWidget::updateQuickEditHint);
    }
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* next) {
        if (next && next != m_quickArrival && next != m_quickDeparture) {
            endQuickEdit();
        }
    });
}

void CustomCalendarWidget::setFirstDayOfWeek(Qt::DayOfWeek dayOfWeek)
{
    if (m_firstDayOfWeek == dayOfWeek) {
        return;
    }
    endQuickEdit();
    m_firstDayOfWeek = dayOfWeek;
    update();
}

void CustomCalendarWidget::setGridVisible(bool visible)
{
    if (m_gridVisible == visible) {
        return;
    }
    m_gridVisible = visible;
    update();
}

int CustomCalendarWidget::yearShown() const
{
    return m_pageDate.year();
}

int CustomCalendarWidget::monthShown() const
{
    return m_pageDate.month();
}

bool CustomCalendarWidget::isYearOverviewVisible() const
{
    return m_yearOverviewVisible;
}

void CustomCalendarWidget::setCurrentPage(int year, int month)
{
    const QDate requestedPage(year, month, 1);
    if (!requestedPage.isValid()) {
        return;
    }

    const bool leavingYearOverview = m_yearOverviewVisible;
    if (requestedPage == m_pageDate && !leavingYearOverview) {
        return;
    }

    endQuickEdit();
    m_yearOverviewVisible = false;
    m_pageDate = requestedPage;
    m_hoveredDate = QDate();
    m_noteTip->hideTip();
    update();
    if (leavingYearOverview) {
        emit yearOverviewVisibilityChanged(false);
    }
    emit currentPageChanged(year, month);
}

void CustomCalendarWidget::setYearOverviewVisible(bool visible)
{
    if (m_yearOverviewVisible == visible) {
        return;
    }

    endQuickEdit();
    m_yearOverviewVisible = visible;
    m_hoveredDate = QDate();
    m_noteTip->hideTip();
    if (visible) {
        refreshYearRecordDates();
    }
    update();
    emit yearOverviewVisibilityChanged(visible);
    if (!visible) {
        emit currentPageChanged(m_pageDate.year(), m_pageDate.month());
    }
}

void CustomCalendarWidget::setQuickEditEnabled(bool enabled)
{
    if (m_quickEditEnabled == enabled) {
        return;
    }
    m_quickEditEnabled = enabled;
    m_toggleWorkdayStatsAction->setEnabled(enabled);
    if (!enabled) {
        endQuickEdit();
    }
    update();
}

bool CustomCalendarWidget::isQuickEditing(const QDate& date) const
{
    return date.isValid() && date == m_quickEditDate;
}

void CustomCalendarWidget::beginQuickEdit(const QDate& date, const QTime& arrival,
    const QTime& departure, bool focusDeparture)
{
    if (m_yearOverviewVisible || !isCurrentPageDate(date)) {
        return;
    }
    m_quickEditDate = date;
    m_noteTip->hideTip();
    m_quickArrival->setText(arrival.toString(QStringLiteral("HH:mm")));
    m_quickDeparture->setText(departure.toString(QStringLiteral("HH:mm")));
    positionQuickEditor();
    updateQuickEditHint();
    m_quickArrival->show();
    m_quickDeparture->show();
    auto* editor = focusDeparture ? m_quickDeparture : m_quickArrival;
    editor->setFocus(Qt::MouseFocusReason);
    editor->selectAll();
    update(cellRectForDate(date));
}

void CustomCalendarWidget::endQuickEdit()
{
    if (!m_quickEditDate.isValid()) {
        return;
    }
    const QRect cell = cellRectForDate(m_quickEditDate);
    m_quickEditDate = QDate();
    const QWidget* focused = window()->focusWidget();
    if (focused == m_quickArrival || focused == m_quickDeparture) {
        setFocus(Qt::OtherFocusReason);
    }
    m_quickArrival->hide();
    m_quickDeparture->hide();
    m_quickEditError->hide();
    m_quickNextDayHint->hide();
    update(cell);
}

void CustomCalendarWidget::showQuickEditError(const QString& message)
{
    m_quickNextDayHint->hide();
    m_quickEditError->setText(message);
    m_quickEditError->show();
}

void CustomCalendarWidget::positionQuickEditor()
{
    const DayCellLayout layout(cellRectForDate(m_quickEditDate));
    const QRect inner = layout.card.adjusted(2, 1, -2, -1);
    const int fieldHeight = layout.compact ? 16 : 20;
    const int hintHeight = 13;
    const int top = qBound(inner.top(), layout.arrival.top(),
        inner.bottom() + 1 - hintHeight - fieldHeight * 2 - 1);
    const int right = qMin(inner.right(), layout.arrival.right());
    const int left = qMax(inner.left(), qMin(layout.arrival.left(), right - 43));
    m_quickArrival->setGeometry(left, top, right - left + 1, fieldHeight);
    m_quickDeparture->setGeometry(left, top + fieldHeight + 1, right - left + 1, fieldHeight);
    const QRect hintRect(inner.left(), inner.bottom() + 1 - hintHeight, inner.width(), hintHeight);
    m_quickEditError->setGeometry(hintRect);
    m_quickNextDayHint->setGeometry(hintRect);
}

void CustomCalendarWidget::updateQuickEditHint()
{
    m_quickEditError->hide();
    const QTime arrival = TimeInputEdit::parseWholeTime(m_quickArrival->text());
    const QTime departure = TimeInputEdit::parseWholeTime(m_quickDeparture->text());
    m_quickNextDayHint->setVisible(arrival.isValid() && departure.isValid() && departure < arrival);
}

void CustomCalendarWidget::submitQuickEdit()
{
    const QTime arrival = TimeInputEdit::parseWholeTime(m_quickArrival->text());
    const QTime departure = TimeInputEdit::parseWholeTime(m_quickDeparture->text());
    if (!arrival.isValid() || !departure.isValid()) {
        auto* invalid = arrival.isValid() ? m_quickDeparture : m_quickArrival;
        invalid->setFocus(Qt::OtherFocusReason);
        invalid->selectAll();
        showQuickEditError(QStringLiteral("时间格式错误"));
        return;
    }
    if (departure == arrival) {
        showQuickEditError(QStringLiteral("到离岗时间相同"));
        return;
    }
    emit quickEditSaveRequested(m_quickEditDate, arrival, departure);
}

void CustomCalendarWidget::setDateTextFormat(const QDate& date, const QTextCharFormat& format)
{
    const QColor background = format.background().color();
    if (background.isValid() && format.background().style() != Qt::NoBrush) {
        m_dayBackgrounds.insert(date, background);
    } else {
        m_dayBackgrounds.remove(date);
    }
    update();
}

void CustomCalendarWidget::setCustomData(const QDate& date, const QVariantMap& value)
{
    m_data.insert(date, value);
    if (date == m_hoveredDate) {
        refreshHoveredNoteTip();
    }
    update();
}

void CustomCalendarWidget::clearCustomData(const QDate& date)
{
    if (m_data.remove(date) > 0) {
        if (date == m_hoveredDate) {
            refreshHoveredNoteTip();
        }
        update();
    }
}

QList<QDate> CustomCalendarWidget::selectedDates() const
{
    QList<QDate> dates = m_selectedDates;
    std::sort(dates.begin(), dates.end());
    return dates;
}

void CustomCalendarWidget::setSelectedDates(const QList<QDate>& dates)
{
    QList<QDate> normalizedDates;
    for (const QDate& date : dates) {
        if (date.isValid() && !normalizedDates.contains(date)) {
            normalizedDates.append(date);
        }
    }
    std::sort(normalizedDates.begin(), normalizedDates.end());

    if (normalizedDates == selectedDates()) {
        return;
    }

    m_selectedDates = normalizedDates;
    setSelectionAnchor(m_selectedDates.isEmpty() ? QDate() : m_selectedDates.last());
    update();
    emit selectionChanged();
}

void CustomCalendarWidget::clearSelection()
{
    if (m_selectedDates.isEmpty()) {
        return;
    }
    m_selectedDates.clear();
    m_selectionAnchorDate = QDate();
    update();
    emit selectionChanged();
}

void CustomCalendarWidget::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event)

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool quickEditActive = m_quickEditEnabled && !m_yearOverviewVisible;
    painter.fillRect(rect(), AppTheme::color(quickEditActive
        ? AppTheme::Color::AccentSurface : AppTheme::Color::Surface));

    const QRect monthHeader(0, 0, width(), kMonthHeaderHeight);
    if (quickEditActive) {
        painter.fillRect(monthHeader, AppTheme::color(AppTheme::Color::AccentHover));
    }
    painter.setPen(AppTheme::color(quickEditActive ? AppTheme::Color::HoverBorder : AppTheme::Color::Border));
    painter.drawLine(monthHeader.bottomLeft(), monthHeader.bottomRight());

    const auto drawNavigationButton = [&painter](const QRect& buttonRect, bool pointsLeft, bool hovered) {
        painter.save();
        painter.setPen(QPen(hovered ? AppTheme::color(AppTheme::Color::HoverBorder)
                                    : AppTheme::color(AppTheme::Color::Border)));
        painter.setBrush(hovered ? AppTheme::color(AppTheme::Color::AccentHover)
                                 : AppTheme::color(AppTheme::Color::Window));
        painter.drawRoundedRect(buttonRect, 5, 5);
        painter.setPen(QPen(hovered ? AppTheme::color(AppTheme::Color::Accent)
                                    : AppTheme::color(AppTheme::Color::MutedText), 2,
            Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const QPoint center = buttonRect.center();
        const int horizontalOffset = 3;
        const int verticalOffset = 6;
        if (pointsLeft) {
            painter.drawLine(center + QPoint(horizontalOffset, -verticalOffset),
                center + QPoint(-horizontalOffset, 0));
            painter.drawLine(center + QPoint(-horizontalOffset, 0),
                center + QPoint(horizontalOffset, verticalOffset));
        } else {
            painter.drawLine(center + QPoint(-horizontalOffset, -verticalOffset),
                center + QPoint(horizontalOffset, 0));
            painter.drawLine(center + QPoint(horizontalOffset, 0),
                center + QPoint(-horizontalOffset, verticalOffset));
        }
        painter.restore();
    };
    drawNavigationButton(previousMonthButtonRect(), true, m_hoveredHeaderControl == 1);
    drawNavigationButton(nextMonthButtonRect(), false, m_hoveredHeaderControl == 2);

    if (quickEditActive) {
        painter.save();
        QFont hintFont = painter.font();
        hintFont.setPixelSize(12);
        painter.setFont(hintFont);
        painter.setPen(AppTheme::color(AppTheme::Color::Accent));
        const QRect previousButton = previousMonthButtonRect();
        const QString editHint = QStringLiteral("双击 / Enter 编辑 · 方向键换日期");
        const QString workdayHint = QStringLiteral("%1 切换工作日统计")
            .arg(kToggleWorkdayStatsShortcut.toString(QKeySequence::NativeText));
        const QRect hintRect(previousButton.right() + 12, previousButton.top(),
            qMax(painter.fontMetrics().horizontalAdvance(editHint),
                painter.fontMetrics().horizontalAdvance(workdayHint)),
            previousButton.height());
        painter.drawText(hintRect, Qt::AlignVCenter | Qt::AlignLeft, editHint + QLatin1Char('\n') + workdayHint);
        painter.restore();
    }

    painter.save();
    QFont titleFont = painter.font();
    titleFont.setPixelSize(width() >= 1280 && height() >= 740 ? 22 : 20);
    titleFont.setBold(true);
    painter.setFont(titleFont);
    painter.setPen(AppTheme::color(AppTheme::Color::Text));
    painter.drawText(monthHeader, Qt::AlignCenter, m_yearOverviewVisible
        ? QStringLiteral("%1 年").arg(m_pageDate.year())
        : QStringLiteral("%1 年 %2 月").arg(m_pageDate.year()).arg(m_pageDate.month()));
    painter.restore();

    painter.save();
    const QRect viewButton = yearOverviewButtonRect();
    painter.setPen(Qt::NoPen);
    painter.setBrush(AppTheme::color(AppTheme::Color::SubtleSurface));
    painter.drawRoundedRect(viewButton, 5, 5);
    painter.setPen(AppTheme::color(AppTheme::Color::Accent));
    QFont viewButtonFont = painter.font();
    viewButtonFont.setPixelSize(12);
    viewButtonFont.setBold(true);
    painter.setFont(viewButtonFont);
    painter.drawText(viewButton, Qt::AlignCenter,
        m_yearOverviewVisible ? QStringLiteral("月视图") : QStringLiteral("全年预览"));
    painter.restore();

    if (m_yearOverviewVisible) {
        paintYearOverview(painter);
        return;
    }

    const QRect weekdayHeader = weekHeaderRect();
    painter.fillRect(weekdayHeader, AppTheme::color(quickEditActive
        ? AppTheme::Color::AccentSurface : AppTheme::Color::Window));
    QFont weekdayFont = painter.font();
    weekdayFont.setPixelSize(width() >= 1280 && height() >= 740 ? 14 : 13);
    weekdayFont.setBold(true);
    painter.setFont(weekdayFont);
    for (int column = 0; column < kGridColumns; ++column) {
        const int weekday = (static_cast<int>(m_firstDayOfWeek) - 1 + column) % kGridColumns;
        const QRect weekdayRect(weekdayHeader.left() + column * weekdayHeader.width() / kGridColumns,
            weekdayHeader.top(), weekdayHeader.width() / kGridColumns, weekdayHeader.height());
        painter.setPen(weekday >= 5 ? AppTheme::color(AppTheme::Color::Danger)
                                    : AppTheme::color(AppTheme::Color::SecondaryText));
        painter.drawText(weekdayRect, Qt::AlignCenter, kWeekdayNames.at(weekday));
    }
    painter.setPen(AppTheme::color(AppTheme::Color::Border));
    painter.drawLine(weekdayHeader.bottomLeft(), weekdayHeader.bottomRight());

    const QDate firstDate = firstVisibleDate();
    const QDate today = m_todayProvider();
    for (int row = 0; row < kGridRows; ++row) {
        for (int column = 0; column < kGridColumns; ++column) {
            const QRect cell = cellRect(row, column);
            const QDate date = firstDate.addDays(row * kGridColumns + column);
            const bool isCurrentMonth = date.month() == m_pageDate.month()
                && date.year() == m_pageDate.year();
            const bool isWeekend = date.dayOfWeek() == Qt::Saturday || date.dayOfWeek() == Qt::Sunday;
            const bool selected = isDateSelected(date);
            const bool contextMenuTarget = m_contextMenuDates.contains(date);
            const bool hovered = m_hoveredDate == date;
            const QVariantMap dayData = m_data.value(date);
            const bool hasRecord = !dayData.isEmpty()
                && dayData.value(QStringLiteral("hasWorkTimes"), true).toBool();

            if (m_gridVisible) {
                painter.setPen(AppTheme::color(AppTheme::Color::Border));
                painter.setBrush(Qt::NoBrush);
                painter.drawRect(cell.adjusted(0, 0, -1, -1));
            }

            const DayCellLayout layout(cell);
            const QRect cardRect = layout.card;
            const bool compact = layout.compact;
            const int enlargement = layout.enlargement;
            const int padding = layout.padding;
            const int markerHeight = layout.markerHeight;
            const int markerWidth = 18 + enlargement * 2;
            const int markerFontSize = 11 + enlargement;
            const QRect dateRect = layout.date;
            const int footerY = layout.footerY;
            if (hasRecord) {
                painter.save();
                painter.setPen(Qt::NoPen);
                painter.setBrush(softenedRecordColor(m_dayBackgrounds.value(date)));
                painter.drawRoundedRect(cardRect, 8, 8);
                painter.restore();
            } else if (selected || (hovered && isCurrentMonth)) {
                painter.save();
                painter.setPen(Qt::NoPen);
                painter.setBrush(selected ? AppTheme::color(AppTheme::Color::Selection)
                                          : AppTheme::color(AppTheme::Color::HoverSurface));
                painter.drawRoundedRect(cardRect, 8, 8);
                painter.restore();
            }

            if (hovered && !selected && (hasRecord || (quickEditActive && isCurrentMonth))) {
                painter.setPen(QPen(AppTheme::color(AppTheme::Color::HoverBorder), 1));
                painter.setBrush(Qt::NoBrush);
                painter.drawRoundedRect(cardRect.adjusted(1, 1, -1, -1), 7, 7);
            }

            if (selected) {
                painter.save();
                painter.setPen(QPen(AppTheme::color(AppTheme::Color::SelectionBorder), 2));
                painter.setBrush(Qt::NoBrush);
                painter.drawRoundedRect(cardRect.adjusted(1, 1, -1, -1), 7, 7);
                painter.restore();
            }
            if (contextMenuTarget) {
                painter.save();
                painter.setPen(QPen(AppTheme::color(AppTheme::Color::Purple), 1,
                    Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter.setBrush(Qt::NoBrush);
                painter.drawRoundedRect(cardRect.adjusted(4, 4, -4, -4), 3, 3);
                painter.restore();
            } else if (!selected && date == today) {
                painter.save();
                painter.setPen(QPen(AppTheme::color(AppTheme::Color::SelectionBorder), 1));
                painter.setBrush(Qt::NoBrush);
                painter.drawRoundedRect(cardRect.adjusted(1, 1, -1, -1), 7, 7);
                painter.restore();
            }

            painter.save();
            QFont dayFont = painter.font();
            dayFont.setPixelSize(compact ? 12 : 13 + enlargement);
            dayFont.setBold(selected || date == today);
            painter.setFont(dayFont);
            QColor dayColor = AppTheme::color(AppTheme::Color::Text);
            if (!isCurrentMonth) {
                dayColor = AppTheme::color(AppTheme::Color::DisabledText);
            } else if (isWeekend) {
                dayColor = AppTheme::color(AppTheme::Color::Danger);
            }
            if (date == today) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(AppTheme::color(AppTheme::Color::Today));
                painter.drawEllipse(dateRect);
                painter.setPen(Qt::white);
                painter.drawText(dateRect, Qt::AlignCenter, QString::number(date.day()));
            } else {
                painter.setPen(dayColor);
                painter.drawText(dateRect, Qt::AlignCenter, QString::number(date.day()));
            }
            painter.restore();

            const bool showTimeTargets = quickEditActive && isCurrentMonth && hovered;
            if (date != m_quickEditDate && (hasRecord || showTimeTargets)) {
                painter.save();
                QFont timeFont = painter.font();
                timeFont.setPixelSize(layout.timeFontSize);
                timeFont.setBold(false);
                painter.setFont(timeFont);
                if (showTimeTargets) {
                    painter.setPen(AppTheme::color(AppTheme::Color::HoverBorder));
                    painter.setBrush(AppTheme::color(AppTheme::Color::Surface));
                    painter.drawRoundedRect(layout.arrival.adjusted(0, 0, -1, -1), 3, 3);
                    painter.drawRoundedRect(layout.departure.adjusted(0, 0, -1, -1), 3, 3);
                }
                if (hasRecord) {
                    painter.setPen(AppTheme::color(AppTheme::Color::ArrivalText));
                    painter.drawText(layout.arrival, Qt::AlignCenter,
                        dayData.value(QStringLiteral("arrivalTime")).toString());
                    painter.setPen(AppTheme::color(AppTheme::Color::SecondaryText));
                    painter.drawText(layout.departure, Qt::AlignCenter,
                        dayData.value(QStringLiteral("departureTime")).toString());
                } else {
                    painter.setPen(AppTheme::color(AppTheme::Color::MutedText));
                    painter.drawText(layout.arrival, Qt::AlignCenter, QStringLiteral("—"));
                    painter.drawText(layout.departure, Qt::AlignCenter, QStringLiteral("—"));
                }
                painter.restore();
            }

            if (dayData.value(QStringLiteral("hasNote")).toBool()) {
                painter.save();
                painter.setPen(Qt::NoPen);
                painter.setBrush(AppTheme::color(AppTheme::Color::Note));
                painter.drawEllipse(QPoint(cardRect.right() - padding - 3, dateRect.center().y()), 3, 3);
                painter.restore();
            }

            if (dayData.value(QStringLiteral("hasCustomSchedule")).toBool()) {
                painter.save();
                const QRect marker(cardRect.right() + 1 - padding - markerWidth, footerY, markerWidth, markerHeight);
                painter.setPen(Qt::NoPen);
                painter.setBrush(AppTheme::color(AppTheme::Color::PurpleSurface));
                painter.drawRoundedRect(marker, 4, 4);
                QFont font = painter.font();
                font.setPixelSize(markerFontSize);
                font.setStyleStrategy(QFont::StyleStrategy(QFont::PreferAntialias | QFont::NoSubpixelAntialias));
                painter.setFont(font);
                painter.setPen(AppTheme::color(AppTheme::Color::Purple));
                painter.drawText(marker, Qt::AlignCenter, QStringLiteral("作"));
                painter.restore();
            }
            if (dayData.value(QStringLiteral("hasMealAllowance")).toBool()) {
                painter.save();
                const QRect mealAllowanceRect(cardRect.left() + padding, footerY, markerWidth, markerHeight);
                painter.setPen(Qt::NoPen);
                painter.setBrush(AppTheme::color(AppTheme::Color::WarningSurface));
                painter.drawRoundedRect(mealAllowanceRect, 4, 4);
                QFont mealAllowanceFont = painter.font();
                mealAllowanceFont.setPixelSize(markerFontSize);
                mealAllowanceFont.setStyleStrategy(QFont::StyleStrategy(QFont::PreferAntialias | QFont::NoSubpixelAntialias));
                mealAllowanceFont.setBold(false);
                painter.setFont(mealAllowanceFont);
                painter.setPen(AppTheme::color(AppTheme::Color::Warning));
                painter.drawText(mealAllowanceRect, Qt::AlignCenter, QStringLiteral("餐"));
                painter.restore();
            }
        }
    }

    if (m_dragSelectionActive && !m_dragSelectionRect.isNull()) {
        painter.save();
        painter.setPen(QPen(AppTheme::color(AppTheme::Color::SelectionBorder), 1, Qt::DashLine));
        painter.setBrush(QColor(64, 145, 206, 32));
        painter.drawRect(m_dragSelectionRect.normalized());
        painter.restore();
    }
}

void CustomCalendarWidget::mousePressEvent(QMouseEvent* event)
{
    endQuickEdit();
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }

    if (m_yearOverviewVisible) {
        if (previousMonthButtonRect().contains(event->pos())) {
            m_pageDate = m_pageDate.addYears(-1);
            refreshYearRecordDates();
            update();
            return;
        }
        if (nextMonthButtonRect().contains(event->pos())) {
            m_pageDate = m_pageDate.addYears(1);
            refreshYearRecordDates();
            update();
            return;
        }
        if (yearOverviewButtonRect().contains(event->pos())) {
            setYearOverviewVisible(false);
            return;
        }
        for (int month = 1; month <= 12; ++month) {
            if (monthPreviewRect(month).contains(event->pos())) {
                setCurrentPage(m_pageDate.year(), month);
                return;
            }
        }
        return;
    }

    if (yearOverviewButtonRect().contains(event->pos())) {
        setYearOverviewVisible(true);
        return;
    }
    if (previousMonthButtonRect().contains(event->pos())) {
        const QDate previous = m_pageDate.addMonths(-1);
        setCurrentPage(previous.year(), previous.month());
        return;
    }
    if (nextMonthButtonRect().contains(event->pos())) {
        const QDate next = m_pageDate.addMonths(1);
        setCurrentPage(next.year(), next.month());
        return;
    }

    m_dragStartDate = dateAt(event->pos());
    m_dragStartPosition = event->pos();
    m_dragModifiers = event->modifiers();
    m_dragSelectionActive = false;
    m_dragSelectionRect = QRect();
    if (m_dragStartDate.isValid() && isCurrentPageDate(m_dragStartDate)) {
        event->accept();
        return;
    }
    m_dragStartDate = QDate();
    QWidget::mousePressEvent(event);
}

void CustomCalendarWidget::mouseMoveEvent(QMouseEvent* event)
{
    updateHoveredDate(event->pos());
    if (!m_dragStartDate.isValid() || !(event->buttons() & Qt::LeftButton)) {
        QWidget::mouseMoveEvent(event);
        return;
    }

    if (!m_dragSelectionActive
        && (event->pos() - m_dragStartPosition).manhattanLength() >= QApplication::startDragDistance()) {
        m_dragSelectionActive = true;
    }
    if (m_dragSelectionActive) {
        m_dragSelectionRect = QRect(m_dragStartPosition, event->pos()).normalized();
        update();
    }
    event->accept();
}

void CustomCalendarWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || !m_dragStartDate.isValid()) {
        QWidget::mouseReleaseEvent(event);
        return;
    }

    if (m_dragSelectionActive) {
        finishRubberBandSelection();
    } else {
        selectDateFromClick(m_dragStartDate, m_dragModifiers);
    }
    m_dragStartDate = QDate();
    m_dragSelectionActive = false;
    m_dragSelectionRect = QRect();
    update();
    event->accept();
}

void CustomCalendarWidget::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        const QDate date = dateAt(event->pos());
        if (date.isValid() && isCurrentPageDate(date)) {
            setSingleSelection(date);
            if (m_quickEditEnabled) {
                emit quickEditRequested(date, departureTimeRect(date).contains(event->pos()));
            } else {
                emit dateDoubleClicked(date);
            }
            event->accept();
            return;
        }
    }
    QWidget::mouseDoubleClickEvent(event);
}

void CustomCalendarWidget::wheelEvent(QWheelEvent* event)
{
    const QPoint delta = event->angleDelta();
    if (delta.y() == 0) {
        QWidget::wheelEvent(event);
        return;
    }

    if (m_yearOverviewVisible) {
        m_pageDate = m_pageDate.addYears(delta.y() > 0 ? -1 : 1);
        refreshYearRecordDates();
        update();
    } else {
        const QDate nextPage = m_pageDate.addMonths(delta.y() > 0 ? -1 : 1);
        setCurrentPage(nextPage.year(), nextPage.month());
    }
    event->accept();
}

void CustomCalendarWidget::contextMenuEvent(QContextMenuEvent* event)
{
    if (m_yearOverviewVisible) {
        event->ignore();
        return;
    }
    endQuickEdit();
    showContextMenu(event->pos(), event->globalPos());
    event->accept();
}

void CustomCalendarWidget::focusInEvent(QFocusEvent* event)
{
    QWidget::focusInEvent(event);
    const bool fromKeyboard = event->reason() == Qt::TabFocusReason || event->reason() == Qt::BacktabFocusReason;
    if (fromKeyboard && !m_yearOverviewVisible && m_selectedDates.isEmpty() && isCurrentPageDate(m_lastFocusedDate)) {
        setSingleSelection(m_lastFocusedDate);
    }
}

void CustomCalendarWidget::keyPressEvent(QKeyEvent* event)
{
    if (m_yearOverviewVisible || m_quickEditDate.isValid()) {
        QWidget::keyPressEvent(event);
        return;
    }
    const int key = event->key();
    if (m_selectedDates.size() == 1 && (key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_F2)) {
        if (m_quickEditEnabled && isCurrentPageDate(m_selectedDates.first())) {
            emit quickEditRequested(m_selectedDates.first(), false);
        } else {
            emit dateDoubleClicked(m_selectedDates.first());
        }
        event->accept();
        return;
    }

    if (event->modifiers() == Qt::NoModifier || event->modifiers() == Qt::KeypadModifier) {
        int days = 0;
        switch (key) {
        case Qt::Key_Left:  days = -1; break;
        case Qt::Key_Right: days =  1; break;
        case Qt::Key_Up:    days = -kGridColumns; break;
        case Qt::Key_Down:  days =  kGridColumns; break;
        default: break;
        }
        if (days != 0) {
            moveDateSelection(days);
            event->accept();
            return;
        }
    }
    QWidget::keyPressEvent(event);
}

void CustomCalendarWidget::enterEvent(QEvent* event)
{
    QWidget::enterEvent(event);
    emit pointerInsideChanged(true);
}

void CustomCalendarWidget::leaveEvent(QEvent* event)
{
    emit pointerInsideChanged(false);
    m_noteTip->hideTip();
    if (m_hoveredDate.isValid() || m_hoveredHeaderControl != 0) {
        m_hoveredDate = QDate();
        m_hoveredHeaderControl = 0;
        update();
    }
    QWidget::leaveEvent(event);
}

void CustomCalendarWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (m_quickEditDate.isValid()) {
        positionQuickEditor();
    }
}

void CustomCalendarWidget::hideEvent(QHideEvent* event)
{
    endQuickEdit();
    QWidget::hideEvent(event);
}

bool CustomCalendarWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (m_quickEditDate.isValid()
        && (watched == m_quickArrival || watched == m_quickDeparture)
        && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        const int key = keyEvent->key();
        const bool submit = key == Qt::Key_Return || key == Qt::Key_Enter;
        const bool cancel = key == Qt::Key_Escape;
        const bool switchField = key == Qt::Key_Tab || key == Qt::Key_Backtab;
        if (submit || cancel || switchField) {
            keyEvent->accept();
            if (event->type() == QEvent::KeyPress) {
                if (submit) {
                    submitQuickEdit();
                } else if (cancel) {
                    endQuickEdit();
                } else {
                    auto* target = watched == m_quickArrival ? m_quickDeparture : m_quickArrival;
                    target->setFocus(Qt::TabFocusReason);
                    target->selectAll();
                }
            }
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

QRect CustomCalendarWidget::previousMonthButtonRect() const
{
    return QRect(14, 12, 30, 30);
}

QRect CustomCalendarWidget::nextMonthButtonRect() const
{
    return QRect(width() - 44, 12, 30, 30);
}

QRect CustomCalendarWidget::yearOverviewButtonRect() const
{
    return QRect(width() - 120, 12, 66, 30);
}

QRect CustomCalendarWidget::weekHeaderRect() const
{
    return QRect(0, kMonthHeaderHeight, width(), kWeekHeaderHeight);
}

QRect CustomCalendarWidget::gridRect() const
{
    return QRect(kHorizontalPadding, kMonthHeaderHeight + kWeekHeaderHeight,
        qMax(0, width() - kHorizontalPadding * 2),
        qMax(0, height() - kMonthHeaderHeight - kWeekHeaderHeight - kBottomPadding));
}

QRect CustomCalendarWidget::cellRect(int row, int column) const
{
    const QRect grid = gridRect();
    const int left = grid.left() + column * grid.width() / kGridColumns;
    const int right = grid.left() + (column + 1) * grid.width() / kGridColumns;
    const int top = grid.top() + row * grid.height() / kGridRows;
    const int bottom = grid.top() + (row + 1) * grid.height() / kGridRows;
    return QRect(left, top, right - left, bottom - top);
}

QRect CustomCalendarWidget::cellRectForDate(const QDate& date) const
{
    const int index = firstVisibleDate().daysTo(date);
    return cellRect(index / kGridColumns, index % kGridColumns);
}

QRect CustomCalendarWidget::departureTimeRect(const QDate& date) const
{
    return DayCellLayout(cellRectForDate(date)).departure;
}

QRect CustomCalendarWidget::yearGridRect() const
{
    return QRect(12, kMonthHeaderHeight + 10, qMax(0, width() - 24),
        qMax(0, height() - kMonthHeaderHeight - 18));
}

QRect CustomCalendarWidget::monthPreviewRect(int month) const
{
    const QRect grid = yearGridRect();
    const int row = (month - 1) / 3;
    const int column = (month - 1) % 3;
    const int left = grid.left() + column * grid.width() / 3;
    const int right = grid.left() + (column + 1) * grid.width() / 3;
    const int top = grid.top() + row * grid.height() / 4;
    const int bottom = grid.top() + (row + 1) * grid.height() / 4;
    return QRect(left + 4, top + 4, right - left - 8, bottom - top - 8);
}

QDate CustomCalendarWidget::firstVisibleDate() const
{
    const int offset = (m_pageDate.dayOfWeek() - static_cast<int>(m_firstDayOfWeek) + kGridColumns)
        % kGridColumns;
    return m_pageDate.addDays(-offset);
}

QDate CustomCalendarWidget::dateAt(const QPoint& position) const
{
    const QRect grid = gridRect();
    if (!grid.contains(position) || grid.width() <= 0 || grid.height() <= 0) {
        return QDate();
    }
    const int column = qBound(0, (position.x() - grid.left()) * kGridColumns / grid.width(), kGridColumns - 1);
    const int row = qBound(0, (position.y() - grid.top()) * kGridRows / grid.height(), kGridRows - 1);
    return firstVisibleDate().addDays(row * kGridColumns + column);
}

QList<QDate> CustomCalendarWidget::datesInRect(const QRect& rect) const
{
    QList<QDate> dates;
    const QDate firstDate = firstVisibleDate();
    for (int row = 0; row < kGridRows; ++row) {
        for (int column = 0; column < kGridColumns; ++column) {
            const QDate date = firstDate.addDays(row * kGridColumns + column);
            if (rect.intersects(cellRect(row, column)) && isCurrentPageDate(date)) {
                dates.append(date);
            }
        }
    }
    return dates;
}

void CustomCalendarWidget::selectDateFromClick(const QDate& date, Qt::KeyboardModifiers modifiers)
{
    if ((modifiers & Qt::ShiftModifier) && m_selectionAnchorDate.isValid()) {
        selectDateRange(date, m_selectionAnchorDate, modifiers & Qt::ControlModifier);
    } else if (modifiers & Qt::ControlModifier) {
        toggleDateSelection(date);
    } else {
        setSingleSelection(date);
    }
}

void CustomCalendarWidget::moveDateSelection(int days)
{
    const QDate today = m_todayProvider();
    const QDate anchor = isCurrentPageDate(m_selectionAnchorDate) ? m_selectionAnchorDate : m_lastFocusedDate;
    const QDate target = isCurrentPageDate(anchor)
        ? anchor.addDays(days)
        : (isCurrentPageDate(today) ? today : m_pageDate);
    if (!target.isValid()) {
        return;
    }
    setCurrentPage(target.year(), target.month());
    setSingleSelection(target);
}

void CustomCalendarWidget::selectDateRange(const QDate& start, const QDate& end, bool additive)
{
    if (!start.isValid() || !end.isValid()) {
        return;
    }
    QList<QDate> dates = additive ? m_selectedDates : QList<QDate>();
    const QDate firstDate = start <= end ? start : end;
    const QDate lastDate = start <= end ? end : start;
    for (QDate date = firstDate; date <= lastDate; date = date.addDays(1)) {
        if (!dates.contains(date)) {
            dates.append(date);
        }
    }
    setSelectedDates(dates);
    setSelectionAnchor(end);
}

void CustomCalendarWidget::setSingleSelection(const QDate& date)
{
    if (m_selectedDates.size() == 1 && m_selectedDates.first() == date) {
        return;
    }
    m_selectedDates = { date };
    setSelectionAnchor(date);
    update();
    emit selectionChanged();
}

void CustomCalendarWidget::setSelectionAnchor(const QDate& date)
{
    m_selectionAnchorDate = date;
    if (date.isValid()) {
        m_lastFocusedDate = date;
    }
}

void CustomCalendarWidget::toggleDateSelection(const QDate& date)
{
    if (m_selectedDates.contains(date)) {
        m_selectedDates.removeAll(date);
    } else {
        m_selectedDates.append(date);
    }
    setSelectionAnchor(m_selectedDates.isEmpty() ? QDate() : m_selectedDates.last());
    update();
    emit selectionChanged();
}

void CustomCalendarWidget::finishRubberBandSelection()
{
    QList<QDate> dates = (m_dragModifiers & Qt::ControlModifier) ? m_selectedDates : QList<QDate>();
    for (const QDate& date : datesInRect(m_dragSelectionRect)) {
        if (!dates.contains(date)) {
            dates.append(date);
        }
    }
    setSelectedDates(dates);
}

void CustomCalendarWidget::showContextMenu(const QPoint& position, const QPoint& globalPosition)
{
    const QDate clickedDate = dateAt(position);
    if (!clickedDate.isValid()) {
        return;
    }

    const QList<QDate> targetDates = m_selectedDates.size() > 1 && m_selectedDates.contains(clickedDate)
        ? selectedDates()
        : QList<QDate>{ clickedDate };
    QList<QDate> deletableDates;
    for (const QDate& date : targetDates) {
        if (AttendanceStorage::hasArrivalRecord(date)) {
            deletableDates.append(date);
        }
    }
    // 只给已有记录标记删除范围；空白日期也能新建记录。
    m_contextMenuDates = deletableDates;
    repaint();
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);

    CalendarContextMenu contextMenu;
    contextMenu.setMenuItemHeight(34);
    QAction* copyAction = nullptr;
    QAction* editAction = nullptr;
    QAction* toggleWorkdayAction = nullptr;
    if (targetDates.size() == 1) {
        editAction = contextMenu.addElaIconAction(ElaIconType::Pen, QStringLiteral("详细编辑"));
        if (canToggleWorkdayStats(clickedDate)) {
            const bool included = m_data.value(clickedDate).value(QStringLiteral("needAverageCal")).toBool();
            toggleWorkdayAction = contextMenu.addElaIconAction(
                included ? ElaIconType::CalendarMinus : ElaIconType::CalendarCheck,
                included ? QStringLiteral("不计入工作日") : QStringLiteral("计入工作日"),
                kToggleWorkdayStatsShortcut);
            toggleWorkdayAction->setShortcutContext(Qt::WidgetShortcut);
            toggleWorkdayAction->setShortcutVisibleInContextMenu(true);
        }
        copyAction = contextMenu.addElaIconAction(ElaIconType::Clipboard, QStringLiteral("复制"));
        copyAction->setEnabled(!deletableDates.isEmpty());
        contextMenu.addSeparator();
    }
    QAction* deleteAction = contextMenu.addElaIconAction(ElaIconType::TrashCan,
        deletableDates.size() == 1
            ? QStringLiteral("删除 %1 的记录").arg(deletableDates.first().toString(QStringLiteral("yyyy-MM-dd")))
            : QStringLiteral("删除选中的 %1 条记录").arg(deletableDates.size()));
    deleteAction->setEnabled(!deletableDates.isEmpty());

    // ElaMenu may retain an active action when dismissed outside the menu.
    QAction* selectedAction = contextMenu.exec(globalPosition + QPoint(0, 6));
    m_contextMenuDates.clear();
    update();
    if (!selectedAction || selectedAction != contextMenu.confirmedAction() || !selectedAction->isEnabled()) {
        return;
    }
    if (selectedAction == editAction) {
        setSingleSelection(clickedDate);
        emit detailedEditRequested(clickedDate);
    } else if (selectedAction == toggleWorkdayAction) {
        setSingleSelection(clickedDate);
        setFocus(Qt::OtherFocusReason);
        emit toggleWorkdayStatsRequested(clickedDate);
    } else if (selectedAction == copyAction) {
        emit copyRequested(targetDates.first());
    } else if (selectedAction == deleteAction) {
        emit deleteRequested(deletableDates);
    }
}

bool CustomCalendarWidget::isDateSelected(const QDate& date) const
{
    return m_selectedDates.contains(date);
}

bool CustomCalendarWidget::isCurrentPageDate(const QDate& date) const
{
    return date.year() == m_pageDate.year() && date.month() == m_pageDate.month();
}

bool CustomCalendarWidget::canToggleWorkdayStats(const QDate& date) const
{
    return m_quickEditEnabled && !m_yearOverviewVisible && isCurrentPageDate(date)
        && m_data.value(date).value(QStringLiteral("hasWorkTimes")).toBool();
}

void CustomCalendarWidget::refreshYearRecordDates()
{
    m_yearRecordDates.clear();
    const QStringList dateKeys = AttendanceStorage::recordedDates();
    for (const QString& dateKey : dateKeys) {
        const QDate date = QDate::fromString(dateKey, QStringLiteral("yyyy-MM-dd"));
        if (date.isValid() && date.year() == m_pageDate.year()) {
            m_yearRecordDates.insert(date);
        }
    }
}

void CustomCalendarWidget::paintYearOverview(QPainter& painter)
{
    const QDate today = m_todayProvider();
    const int currentYear = m_pageDate.year();
    for (int month = 1; month <= 12; ++month) {
        const QRect monthRect = monthPreviewRect(month);
        const bool isActiveMonth = month == m_pageDate.month();
        painter.save();
        painter.setPen(QPen(isActiveMonth ? AppTheme::color(AppTheme::Color::SelectionBorder)
                                          : AppTheme::color(AppTheme::Color::Border)));
        painter.setBrush(AppTheme::color(AppTheme::Color::Surface));
        painter.drawRoundedRect(monthRect, 6, 6);

        const QRect titleRect(monthRect.left(), monthRect.top(), monthRect.width(), 24);
        painter.setPen(Qt::NoPen);
        painter.setBrush(isActiveMonth ? AppTheme::color(AppTheme::Color::AccentSurface)
                                       : AppTheme::color(AppTheme::Color::Window));
        painter.drawRoundedRect(titleRect.adjusted(1, 1, -1, 0), 5, 5);
        painter.setPen(isActiveMonth ? AppTheme::color(AppTheme::Color::Accent)
                                     : AppTheme::color(AppTheme::Color::Text));
        QFont titleFont = painter.font();
        titleFont.setPixelSize(12);
        titleFont.setBold(true);
        painter.setFont(titleFont);
        painter.drawText(titleRect, Qt::AlignCenter, QStringLiteral("%1 月").arg(month));

        const QRect miniGrid = monthRect.adjusted(6, 27, -6, -6);
        const QDate monthStart(currentYear, month, 1);
        const int offset = (monthStart.dayOfWeek() - static_cast<int>(m_firstDayOfWeek) + kGridColumns)
            % kGridColumns;
        const QDate firstDate = monthStart.addDays(-offset);
        const int miniFontSize = qBound(8, miniGrid.height() / 10, 12);
        QFont dayFont = painter.font();
        dayFont.setPixelSize(miniFontSize);
        painter.setFont(dayFont);

        for (int row = 0; row < kGridRows; ++row) {
            for (int column = 0; column < kGridColumns; ++column) {
                const int left = miniGrid.left() + column * miniGrid.width() / kGridColumns;
                const int right = miniGrid.left() + (column + 1) * miniGrid.width() / kGridColumns;
                const int top = miniGrid.top() + row * miniGrid.height() / kGridRows;
                const int bottom = miniGrid.top() + (row + 1) * miniGrid.height() / kGridRows;
                const QRect dayRect(left, top, right - left, bottom - top);
                const QDate date = firstDate.addDays(row * kGridColumns + column);
                if (date.month() != month) {
                    continue;
                }

                if (m_yearRecordDates.contains(date)) {
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(AppTheme::color(AppTheme::Color::Record));
                    painter.drawRoundedRect(dayRect.adjusted(1, 1, -1, -1), 2, 2);
                }
                if (date == today) {
                    painter.setPen(QPen(AppTheme::color(AppTheme::Color::SelectionBorder), 1));
                    painter.setBrush(Qt::NoBrush);
                    painter.drawRoundedRect(dayRect.adjusted(1, 1, -1, -1), 2, 2);
                }

                const bool isWeekend = date.dayOfWeek() == Qt::Saturday || date.dayOfWeek() == Qt::Sunday;
                painter.setPen(isWeekend ? AppTheme::color(AppTheme::Color::Danger)
                                         : AppTheme::color(AppTheme::Color::SecondaryText));
                painter.drawText(dayRect, Qt::AlignCenter, QString::number(date.day()));
            }
        }
        painter.restore();
    }
}

void CustomCalendarWidget::updateHoveredDate(const QPoint& position)
{
    int headerControl = 0;
    if (previousMonthButtonRect().contains(position)) {
        headerControl = 1;
    } else if (nextMonthButtonRect().contains(position)) {
        headerControl = 2;
    } else if (yearOverviewButtonRect().contains(position)) {
        headerControl = 3;
    }
    if (headerControl != 0) {
        const bool changed = m_hoveredHeaderControl != headerControl || m_hoveredDate.isValid();
        m_hoveredHeaderControl = headerControl;
        m_hoveredDate = QDate();
        setCursor(Qt::PointingHandCursor);
        m_noteTip->hideTip();
        if (changed) {
            update();
        }
        return;
    }
    if (m_hoveredHeaderControl != 0) {
        m_hoveredHeaderControl = 0;
        update();
    }

    if (m_yearOverviewVisible) {
        bool overMonth = false;
        for (int month = 1; month <= 12; ++month) {
            if (monthPreviewRect(month).contains(position)) {
                overMonth = true;
                break;
            }
        }
        setCursor(overMonth ? Qt::PointingHandCursor : Qt::ArrowCursor);
        m_noteTip->hideTip();
        return;
    }

    const QDate hoveredDate = dateAt(position);
    if (hoveredDate == m_hoveredDate) {
        return;
    }
    m_hoveredDate = hoveredDate;
    setCursor(hoveredDate.isValid() ? Qt::PointingHandCursor : Qt::ArrowCursor);
    refreshHoveredNoteTip();
    update();
}

void CustomCalendarWidget::refreshHoveredNoteTip()
{
    if (m_yearOverviewVisible || m_quickEditDate.isValid() || !m_hoveredDate.isValid()) {
        m_noteTip->hideTip();
        return;
    }

    const QString note = m_data.value(m_hoveredDate).value(QStringLiteral("note")).toString().trimmed();
    const int dayOffset = firstVisibleDate().daysTo(m_hoveredDate);
    if (note.isEmpty() || dayOffset < 0 || dayOffset >= kGridRows * kGridColumns) {
        m_noteTip->hideTip();
        return;
    }

    m_noteTip->showForCell(this, cellRect(dayOffset / kGridColumns, dayOffset % kGridColumns), note);
}
