#include "AttendanceMainWindow.h"
#include "Data/AttendanceStorage.h"
#include "Data/AttendanceStatsService.h"
#include "Data/WorkScheduleCodec.h"
#include "Utils/TimeSettingDialog.h"
#include "Utils/CustomCalendarWidget.h"
#include "Utils/WorkScheduleSettingsPage.h"
#include "Utils/TimeInputEdit.h"
#include "Utils/AppTheme.h"
#include <ElaTheme.h>
#include <ElaApplication.h>
#include <ElaPushButton.h>
#include <ElaToolButton.h>
#include <ElaScrollArea.h>
#include <ElaToggleSwitch.h>
#include <ElaPlainTextEdit.h>
#include <QFile>
#include <QAbstractButton>
#include <QMessageBox>
#include <QImage>
#include <QInputMethodEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPropertyAnimation>
#include <QScrollBar>
#include <QScreen>
#include <QLabel>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QFontDatabase>
#include <QTest>
#include <QTimeEdit>
#include <QTimer>
#include "Utils/AppFont.h"
#include <QFontInfo>
#include <QFontMetrics>
#include "Utils/ScreenLayout.h"
#include <QWindow>
#include <QWheelEvent>
#include <QClipboard>
#include <QFocusEvent>
#include <QSettings>
#include <QLineEdit>
#include <ElaIconButton.h>
#include <ElaContentDialog.h>
#include <ElaMessageBar.h>
#include <QTcpServer>
#include <QTcpSocket>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextBrowser>
#ifdef Q_OS_WIN
#include <Windows.h>
#endif

class LegacyUiTests : public QObject {
    Q_OBJECT
    AttendanceMainWindow* m_window = nullptr;
    QVariant m_originalTheme;
    QVariant m_originalQuickEdit;
private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName("AttendanceRegressionTests");
        QCoreApplication::setApplicationName("LegacyUiTests");
        QCoreApplication::setApplicationVersion(QStringLiteral("v2026.01.01"));
        QStandardPaths::setTestModeEnabled(true);
        UpdateChecker::saveUpdateServiceEndpoint("127.0.0.1", 9);
        auto db = QSqlDatabase::addDatabase("QSQLITE", "attendance-storage");
        db.setDatabaseName(":memory:");
        QVERIFY(db.open());
        QString error;
        QVERIFY2(AttendanceStorage::initialize(error), qPrintable(error));
        eApp->init();
        m_originalTheme = QSettings().value(QStringLiteral("appearance/theme"));
        QSettings().remove(QStringLiteral("appearance/theme"));
        m_originalQuickEdit = QSettings().value(QStringLiteral("calendar/quickEdit"));
        QSettings().remove(QStringLiteral("calendar/quickEdit"));
        AppTheme::initialize();
        initializeAppFont();
        m_window = new AttendanceMainWindow;
        m_window->show();
        QTest::qWait(100);
    }
    void bundledFontSupportsCalendarMarkers() {
        const QFont font = QApplication::font();
#ifdef Q_OS_MACOS
        QCOMPARE(font.family(), QFontDatabase::systemFont(QFontDatabase::GeneralFont).family());
#else
        QVERIFY(QFontInfo(font).family().contains(QStringLiteral("HarmonyOS")));
#endif
        const QFontMetrics metrics(font);
        QVERIFY(metrics.inFont(QChar(0x9910))); // 餐
        QVERIFY(metrics.inFont(QChar(0x4f5c))); // 作
        QFont bold = font;
        bold.setBold(true);
        QVERIFY(QFontInfo(bold).bold());
        QFont marker = font;
        marker.setPixelSize(11);
        const QFontMetrics markerMetrics(marker);
        for (const auto& label : {QStringLiteral("餐"), QStringLiteral("作")}) {
            const QRect ink = markerMetrics.tightBoundingRect(label);
            QVERIFY(ink.width() <= 16 && ink.height() <= 14);
        }
    }
    void init() {
        AppTheme::setNightMode(false);
        QSqlQuery query(QSqlDatabase::database("attendance-storage"));
        QVERIFY(query.exec("DELETE FROM records"));
        AttendanceStorage::saveWorkSchedule(WorkSchedule{});
        m_window->m_undoStack.clear();
        m_window->m_redoStack.clear();
    }
    void syncDialogRequiresCompleteCode() {
        auto* button = m_window->m_workScheduleSettingsPage->findChild<QPushButton*>("syncButton");
        QVERIFY(button && button->isEnabled());
        bool checked = false;
        QTimer::singleShot(60, m_window, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            QTimer::singleShot(0, dialog, &QDialog::reject);
            QCOMPARE(dialog->objectName(), QStringLiteral("syncDialog"));
            auto* server = dialog->findChild<QLineEdit*>("syncServer");
            auto* code = dialog->findChild<QLineEdit*>("syncCode");
            auto* join = dialog->findChild<QPushButton*>("primary");
            QVERIFY(server);
            QCOMPARE(server->text(), QStringLiteral("http://127.0.0.1:9"));
            QVERIFY(code && join && !join->isEnabled());
            code->setText("01234");
            QVERIFY(!join->isEnabled());
            code->setText("012345");
            QVERIFY(join->isEnabled());
            checked = true;
        });
        button->click();
        QVERIFY(checked);
    }
    void nightThemeSwitchPersistsAndRefreshesWidgets() {
        WorkScheduleSettingsPage page;
        page.setWorkSchedule(WorkSchedule{});
        page.setUpdateServiceEndpoint(QStringLiteral("127.0.0.1"), 47980);
        page.resize(1060, 720);
        page.show();
        auto* toggle = page.findChild<ElaToggleSwitch*>(QStringLiteral("nightModeToggle"));
        QVERIFY(toggle);
        QVERIFY(!toggle->getIsToggled());
        int scheduleSaved = 0;
        connect(&page, &WorkScheduleSettingsPage::workScheduleSaved, &page, [&] { ++scheduleSaved; });
        auto* editor = page.findChild<QTimeEdit*>();
        QVERIFY(editor);
        editor->setTime(QTime(8, 37)); // Unsaved edits must survive an appearance change.
        QTest::mouseClick(toggle, Qt::LeftButton);
        QVERIFY(AppTheme::isNightMode());
        QCOMPARE(QSettings().value(QStringLiteral("appearance/theme")).toString(), QStringLiteral("dark"));
        QCOMPARE(editor->time(), QTime(8, 37));
        QCOMPARE(scheduleSaved, 0);
        QVERIFY(page.styleSheet().contains(QStringLiteral("#202020")));
        QVERIFY(m_window->findChild<QWidget*>(QStringLiteral("attendanceToolbar"))
            ->styleSheet().contains(QStringLiteral("#282828")));
        const auto capture = qEnvironmentVariable("ATTENDANCE_THEME_CAPTURE");
        QTest::qWait(100);
        if (!capture.isEmpty()) {
            page.grab().save(capture + "-settings.png");
            m_window->grab().save(capture + "-main.png");
        }

        // Reload the saved preference after resetting Ela, as on a new startup.
        eTheme->setThemeMode(ElaThemeType::Light);
        QVERIFY(!toggle->getIsToggled());
        AppTheme::initialize();
        QVERIFY(AppTheme::isNightMode());
        QVERIFY(toggle->getIsToggled());
        WorkScheduleSettingsPage reopened;
        QVERIFY(reopened.findChild<ElaToggleSwitch*>(QStringLiteral("nightModeToggle"))->getIsToggled());
        QTest::mouseClick(toggle, Qt::LeftButton);
        QVERIFY(!AppTheme::isNightMode());
        QCOMPARE(QSettings().value(QStringLiteral("appearance/theme")).toString(), QStringLiteral("light"));
        QVERIFY(page.styleSheet().contains(QStringLiteral("#f7f9fc")));
        QCOMPARE(editor->time(), QTime(8, 37));
    }
    void titleBarThemeToggleStaysInSync() {
#ifdef Q_OS_MACOS
        QVERIFY(!m_window->windowFlags().testFlag(Qt::FramelessWindowHint));
        QCOMPARE(m_window->getAppBarHeight(), 0);
        QVERIFY(!m_window->m_updateCheckButton);
        auto* night = m_window->findChild<QAction*>(QStringLiteral("nightThemeAction"));
        auto* toggle = m_window->m_workScheduleSettingsPage
            ->findChild<ElaToggleSwitch*>(QStringLiteral("nightModeToggle"));
        QVERIFY(night && toggle);
        night->trigger();
        QVERIFY(AppTheme::isNightMode() && toggle->getIsToggled());
        toggle->setIsToggled(false);
        QVERIFY(!night->isChecked() && !AppTheme::isNightMode());
#else
        auto* button = m_window->findChild<ElaToolButton*>(QStringLiteral("titleBarThemeToggle"));
        auto* settingsToggle = m_window->m_workScheduleSettingsPage
            ->findChild<ElaToggleSwitch*>(QStringLiteral("nightModeToggle"));
        QVERIFY(button && settingsToggle);
        QVERIFY(button->isVisible());
        QVERIFY(m_window->m_updateToolsHost->rect().contains(button->geometry()));
        QVERIFY(button->geometry().right() < m_window->m_updateCheckButton->geometry().left());
        QCOMPARE(button->toolTip(), QStringLiteral("切换到夜间主题"));

        QTest::mouseClick(button, Qt::LeftButton);
        QVERIFY(AppTheme::isNightMode());
        QVERIFY(settingsToggle->getIsToggled());
        QCOMPARE(QSettings().value(QStringLiteral("appearance/theme")).toString(), QStringLiteral("dark"));
        QCOMPARE(button->accessibleName(), QStringLiteral("切换到日间主题"));
        const auto capture = qEnvironmentVariable("ATTENDANCE_TITLEBAR_THEME_CAPTURE");
        if (!capture.isEmpty())
            m_window->grab(QRect(0, 0, m_window->width(), 48)).save(capture + "-dark.png");

        settingsToggle->setIsToggled(false);
        QVERIFY(!AppTheme::isNightMode());
        QCOMPARE(button->toolTip(), QStringLiteral("切换到夜间主题"));
        QCOMPARE(QSettings().value(QStringLiteral("appearance/theme")).toString(), QStringLiteral("light"));
        if (!capture.isEmpty())
            m_window->grab(QRect(0, 0, m_window->width(), 48)).save(capture + "-light.png");

        button->setFocus();
        QTest::keyClick(button, Qt::Key_Space);
        QVERIFY(AppTheme::isNightMode());
        QVERIFY(settingsToggle->getIsToggled());
        QTest::mouseClick(button, Qt::LeftButton);
        QVERIFY(!AppTheme::isNightMode());
        QVERIFY(!settingsToggle->getIsToggled());
        QVERIFY(m_window->m_updateCheckButton->isEnabled());
#endif
    }
    void nightThemeCalendarAndEditorRemainReadable() {
        AppTheme::setNightMode(true);
        const QDate today(2026, 11, 16);
        CustomCalendarWidget calendar(nullptr, [today] { return today; });
        calendar.resize(1008, 680);
        calendar.setGridVisible(true);
        const QVariantMap data{{"arrivalTime", "09:00"}, {"departureTime", "21:00"},
            {"hasNote", true}, {"note", "夜间备注"}, {"hasCustomSchedule", true}, {"hasMealAllowance", true}};
        calendar.setCustomData(today, data);
        calendar.setCustomData(today.addDays(1), data);
        QTextCharFormat alternate;
        alternate.setBackground(QColor("#acfdea"));
        calendar.setDateTextFormat(today.addDays(1), alternate);
        calendar.setSelectedDates({today});
        calendar.show();
        const auto capture = qEnvironmentVariable("ATTENDANCE_THEME_CAPTURE");
        const QImage month = calendar.grab().toImage();
        const qreal dpr = month.devicePixelRatio();
        const auto pixel = [dpr](const QImage& image, const QPoint& p) {
            return image.pixelColor(qRound(p.x() * dpr), qRound(p.y() * dpr));
        };
        QCOMPARE(pixel(month, QPoint(2, 2)), QColor("#282828"));
        const int index = calendar.firstVisibleDate().daysTo(today);
        const QRect cell = calendar.cellRect(index / 7, index % 7);
        QCOMPARE(pixel(month, cell.topLeft() + QPoint(12, cell.height() / 2)), QColor("#294735"));
        const QRect nextCell = calendar.cellRect((index + 1) / 7, (index + 1) % 7);
        QCOMPARE(pixel(month, nextCell.topLeft() + QPoint(12, nextCell.height() / 2)), QColor("#344b6b"));
        if (!capture.isEmpty()) month.save(capture + "-calendar.png");
        calendar.setYearOverviewVisible(true);
        const QImage year = calendar.grab().toImage();
        QCOMPARE(pixel(year, calendar.monthPreviewRect(11).topLeft() + QPoint(10, 30)), QColor("#282828"));
        if (!capture.isEmpty()) year.save(capture + "-year.png");

        TimeSettingDialog dialog(today, WorkSchedule{}, m_window);
        dialog.show();
        QTest::qWait(100);
        QVERIFY(dialog.styleSheet().contains(QStringLiteral("#202020")));
        const QColor ink = dialog.m_arrivalTimeEdit->palette().color(QPalette::Text);
        const QColor paper = dialog.m_arrivalTimeEdit->palette().color(QPalette::Base);
        QVERIFY(ink.lightness() > 180);
        QVERIFY(paper.lightness() < 80);
        const QImage editorImage = dialog.m_arrivalTimeEdit->grab().toImage();
        QVERIFY(editorImage.pixelColor(editorImage.width() - 8, editorImage.height() / 2).lightness() < 80);
        dialog.m_arrivalTimeEdit->setTime(QTime(8, 45));
        QCOMPARE(dialog.m_arrivalTimeEdit->time(), QTime(8, 45));
        if (!capture.isEmpty()) dialog.grab().save(capture + "-editor.png");
        AppTheme::setNightMode(false);
        QVERIFY(dialog.m_arrivalTimeEdit->styleSheet().contains(QStringLiteral("#ffffff")));
        calendar.setYearOverviewVisible(false);
        QCOMPARE(pixel(calendar.grab().toImage(), QPoint(2, 2)), QColor("#ffffff"));
        QCOMPARE(dialog.m_arrivalTimeEdit->time(), QTime(8, 45));
        QCOMPARE(calendar.selectedDates(), QList<QDate>{today});
    }
    void updateDialogKeepsLongNotesScrollable_data() {
        QTest::addColumn<QString>("notes");
        QTest::newRow("long-notes") << QStringLiteral("更新说明：支持仅备注日期、整段时间输入及回车确认。\n").repeated(80);
        QTest::newRow("empty-notes") << QString();
        QTest::newRow("short-notes") << QStringLiteral("显示优化：更新日志支持自动换行与滚动。");
        QTest::newRow("release-notes") << QStringLiteral(
            "空白日期也能记备注：在日期编辑中关闭“记录上下班时间”，即可只保存备注。日历保留备注提示，支持复制、导入导出及撤销，不计入工作天数、工时和餐补统计。\n"
            "时间调整支持循环：选中小时或分钟后，可用键盘上下键或鼠标滚轮循环调整。分钟支持 00 ↔ 59，小时支持 00 ↔ 23；调整分钟时小时保持不变。\n"
            "全选后可直接输入完整时间：支持输入或 Ctrl+V 粘贴 08:59、8:59、0859，自动规范显示为 08:59。859、8:5 等简写可按回车或离开输入框确认；焦点在时间框内时，回车只确认时间，不触发弹窗保存或关闭。非法输入不会覆盖原时间，按 Esc 可取消尚未确认的输入。");
    }
    void updateDialogKeepsLongNotesScrollable() {
        QFETCH(QString, notes);
        m_window->m_hasAvailableUpdate = true;
        m_window->m_availableUpdate.version = QStringLiteral("v2026.11.04");
        m_window->m_availableUpdate.notes = notes;
        bool inspected = false;
        // 在 exec 的事件循环中检查实际弹窗，并始终安排关闭，避免失败时挂住测试。
        QTimer::singleShot(200, m_window, [this, notes, &inspected] {
            auto* dialog = m_window->findChild<ElaContentDialog*>("updateConfirmDialog");
            if (!dialog) return;
            QTimer::singleShot(0, dialog, [dialog] { dialog->close(); });
            auto* editor = dialog->findChild<QTextBrowser*>("updateReleaseNotes");
            QVERIFY(editor);
            QVERIFY(editor->isReadOnly());
            QVERIFY(editor->isVisible());
            QCOMPARE(editor->frameShape(), QFrame::NoFrame);
            QCOMPARE(editor->lineWrapMode(), QTextEdit::WidgetWidth);
            if (!notes.isEmpty()) {
                QCOMPARE(editor->toPlainText(), notes.trimmed());
            } else {
                QVERIFY(!editor->toPlainText().isEmpty());
            }
            if (qstrcmp(QTest::currentDataTag(), "long-notes") == 0) {
                QVERIFY(editor->viewport()->height() >= 120);
                QVERIFY(editor->verticalScrollBar()->maximum() > 0);
                editor->verticalScrollBar()->setValue(editor->verticalScrollBar()->maximum());
                QVERIFY(editor->cursorForPosition(QPoint(2, 2)).blockNumber() > 0);
            } else {
                QCOMPARE(editor->verticalScrollBar()->maximum(), 0);
                QVERIFY(editor->height() <= 300);
                if (qstrcmp(QTest::currentDataTag(), "release-notes") != 0)
                    QVERIFY(editor->height() <= 64);
            }
            int actionCount = 0;
            const QRect editorRect(editor->mapTo(dialog, QPoint()), editor->size());
            for (auto* button : dialog->findChildren<QAbstractButton*>()) {
                if (!button->isVisible() || (button->text() != QStringLiteral("取消")
                        && button->text() != QStringLiteral("更新并重启"))) continue;
                ++actionCount;
                const QRect buttonRect(button->mapTo(dialog, QPoint()), button->size());
                QVERIFY(dialog->rect().contains(buttonRect));
                QVERIFY(!editorRect.intersects(buttonRect));
                QVERIFY(buttonRect.top() > editorRect.bottom());
            }
            QCOMPARE(actionCount, 2);
            const auto capture = qEnvironmentVariable("ATTENDANCE_UPDATE_CAPTURE");
            if (!capture.isEmpty())
                dialog->grab().save(capture + "-" + QTest::currentDataTag() + ".png");
            inspected = true;
        });
        m_window->showUpdateConfirmDialog();
        QVERIFY(inspected);
        m_window->m_hasAvailableUpdate = false;
    }
    void startupChecksForUpdatesAndNotifies_data() {
        QTest::addColumn<QString>("version");
        QTest::addColumn<bool>("newer");
        QTest::addColumn<int>("status");
        QTest::newRow("new-version") << QStringLiteral("v2099.01.01") << true << 200;
        QTest::newRow("current-version") << QCoreApplication::applicationVersion() << false << 200;
        QTest::newRow("service-error") << QString() << false << 503;
#ifdef Q_OS_MACOS
        QTest::newRow("legacy-windows-manifest") << QStringLiteral("v2027.01.01") << false << 200;
#endif
    }
    void startupChecksForUpdatesAndNotifies() {
        bool dedicatedRun = false;
        for (const auto& argument : QCoreApplication::arguments()) {
            if (argument.startsWith(QStringLiteral("startupChecksForUpdatesAndNotifies")))
                dedicatedRun = true;
        }
        if (!dedicatedRun)
            QSKIP("Startup window lifecycle is tested in a separate process by update_ui");
        QFETCH(QString, version);
        QFETCH(bool, newer);
        QFETCH(int, status);
        const bool legacy = qstrcmp(QTest::currentDataTag(), "legacy-windows-manifest") == 0;
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int requests = 0;
        QByteArray request;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto* socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                QByteArray received = socket->property("request").toByteArray() + socket->readAll();
                socket->setProperty("request", received);
                if (!received.contains("\r\n\r\n")) return;
                ++requests;
                request = received;
                const QByteArray body = QJsonDocument(QJsonObject{
                    {"target", legacy ? "" : "macos-arm64"}, {"available", true}, {"version", version}, {"notes", QStringLiteral("启动检测")},
                    {"downloadUrl", "/packages/test.zip"}, {"sha256", QString(64, 'a')}
                }).toJson(QJsonDocument::Compact);
                socket->write("HTTP/1.1 " + QByteArray::number(status)
                    + " Test\r\nContent-Type: application/json\r\nContent-Length: "
                    + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        });
        AttendanceMainWindow window;
        window.m_updateChecker->setServiceBaseUrl(
            QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())));
        bool finished = false;
        bool manual = true;
        connect(window.m_updateChecker, &UpdateChecker::checkFinished, &window,
            [&](const UpdateReleaseInfo&, bool userInitiated) {
                manual = userInitiated;
                finished = true;
            });
        window.show();
        QTRY_VERIFY_WITH_TIMEOUT(finished, 6000);
        QCOMPARE(requests, 1);
#ifdef Q_OS_MACOS
        QVERIFY(request.startsWith("GET /api/client/release?target=macos-arm64 "));
        QCOMPARE(window.m_macInstallAction->isVisible(), newer);
        QVERIFY(window.m_macUpdateAction->isEnabled());
#else
        QVERIFY(request.startsWith("GET /api/client/release?target=windows-x86_64 "));
        QCOMPARE(window.m_updateIndicatorButton->isVisible(), newer);
#endif
        QVERIFY(!manual);
        QCOMPARE(window.m_hasAvailableUpdate, newer);
        QCOMPARE(window.findChildren<ElaMessageBar*>().size(), newer ? 1 : 0);
        QVERIFY(!window.findChild<ElaContentDialog*>());
        if (newer) {
            window.onUpdateCheckFinished(window.m_availableUpdate, false);
            QCOMPARE(window.findChildren<ElaMessageBar*>().size(), 1);
        }
    }
    void timeEditorsWrapSelectedSectionWithKeyboardAndWheel() {
        TimeSettingDialog dialog(QDate(2026,10,10), WorkSchedule{});
        dialog.m_customScheduleToggle->setIsToggled(true);
        WorkScheduleSettingsPage settings;
        settings.setWorkSchedule(WorkSchedule{});
        const auto recordEditors = dialog.findChildren<QTimeEdit*>();
        const auto scheduleEditors = settings.findChildren<QTimeEdit*>();
        QCOMPARE(recordEditors.size(), 9);
        QCOMPARE(scheduleEditors.size(), 7);
        for (auto* editor : recordEditors + scheduleEditors) {
            QVERIFY(editor->isEnabled());
            editor->setTime(QTime(9,0));
            editor->setCurrentSection(QDateTimeEdit::MinuteSection);
            QTest::keyClick(editor, Qt::Key_Down);
            QCOMPARE(editor->time(), QTime(9,59));
            QTest::keyClick(editor, Qt::Key_Up);
            QCOMPARE(editor->time(), QTime(9,0));

            editor->setTime(QTime(0,30));
            editor->setCurrentSection(QDateTimeEdit::HourSection);
            QTest::keyClick(editor, Qt::Key_Down);
            QCOMPARE(editor->time(), QTime(23,30));
            QTest::keyClick(editor, Qt::Key_Up);
            QCOMPARE(editor->time(), QTime(0,30));

            editor->setTime(QTime(0,0));
            editor->setCurrentSection(QDateTimeEdit::MinuteSection);
            const QPointF position(editor->rect().center());
            const QPointF globalPosition(editor->mapToGlobal(position.toPoint()));
            QWheelEvent down(position, globalPosition, QPoint(), QPoint(0,-120),
                Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(editor, &down);
            QCOMPARE(editor->time(), QTime(0,59));
            QWheelEvent up(position, globalPosition, QPoint(), QPoint(0,120),
                Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(editor, &up);
            QCOMPARE(editor->time(), QTime(0,0));
        }
    }
    void selectedWholeTimeAcceptsFormats_data() {
        QTest::addColumn<QString>("input");
        QTest::addColumn<QTime>("expected");
        QTest::addColumn<bool>("paste");
        for (bool paste : {false, true}) {
            for (const auto& input : {QStringLiteral("08:59"), QStringLiteral("8:59"),
                     QStringLiteral("0859"), QStringLiteral("859"), QStringLiteral("8:5")}) {
                QTest::newRow(qPrintable(input + (paste ? "-paste" : "-typed")))
                    << input << (input == "8:5" ? QTime(8,5) : QTime(8,59)) << paste;
            }
        }
        QTest::newRow("midnight") << QStringLiteral("0000") << QTime(0,0) << false;
        QTest::newRow("last-minute") << QStringLiteral("2359") << QTime(23,59) << false;
        QTest::newRow("full-width-colon") << QStringLiteral(" 8：59 ") << QTime(8,59) << true;
    }
    void selectedWholeTimeAcceptsFormats() {
        QFETCH(QString, input);
        QFETCH(QTime, expected);
        QFETCH(bool, paste);
        // CTest runs these cases again with an isolated offscreen clipboard.
        if (paste && QGuiApplication::platformName() != "offscreen")
            QSKIP("Paste is tested by time_input_whole_edit without changing the desktop clipboard");
        TimeInputEdit editor;
        editor.setDisplayFormat("HH:mm");
        editor.setTime(QTime(17,42));
        editor.selectAll();
        if (paste) {
            QApplication::clipboard()->setText(input);
            QTest::keyClick(&editor, Qt::Key_V, Qt::ControlModifier);
            QCOMPARE(editor.time(), expected);
        } else {
            QTest::keyClicks(&editor, input);
            // Three digits and a one-digit minute remain editable until confirmed.
            if (input == "859" || input == "8:5") {
                QCOMPARE(editor.time(), QTime(17,42));
                QTest::keyClick(&editor, Qt::Key_Return);
            }
            QCOMPARE(editor.time(), expected);
        }
        QCOMPARE(editor.text(), expected.toString("HH:mm"));
    }
    void invalidWholeTimeCanBeCorrectedOrCancelled() {
        TimeInputEdit editor;
        editor.setDisplayFormat("HH:mm");
        editor.setTime(QTime(8,59));
        QSignalSpy changes(&editor, &QTimeEdit::timeChanged);
        for (const auto& input : {QStringLiteral("24:00"), QStringLiteral("12:60"), QStringLiteral("9999")}) {
            editor.selectAll();
            QTest::keyClicks(&editor, input);
            QCOMPARE(editor.time(), QTime(8,59));
            QFocusEvent leave(QEvent::FocusOut);
            QApplication::sendEvent(&editor, &leave);
            QCOMPARE(editor.text(), QStringLiteral("08:59"));
        }
        QCOMPARE(changes.count(), 0);
        editor.selectAll();
        QTest::keyClicks(&editor, "12:");
        QTest::keyClick(&editor, Qt::Key_Escape);
        QCOMPARE(editor.time(), QTime(8,59));
        QCOMPARE(editor.text(), QStringLiteral("08:59"));
        editor.selectAll();
        QTest::keyClicks(&editor, "123");
        QFocusEvent leave(QEvent::FocusOut);
        QApplication::sendEvent(&editor, &leave);
        QCOMPARE(editor.time(), QTime(1,23));
        QCOMPARE(changes.count(), 1);
        editor.selectAll();
        QTest::keyClicks(&editor, "12:60");
        QTest::keyClick(&editor, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClicks(&editor, "12:59");
        QCOMPARE(editor.time(), QTime(12,59));
    }
    void allTimeEditorsAcceptWholeTimeAndKeepSectionEditing() {
        TimeSettingDialog dialog(QDate(2026,10,10), WorkSchedule{});
        dialog.m_customScheduleToggle->setIsToggled(true);
        WorkScheduleSettingsPage settings;
        settings.setWorkSchedule(WorkSchedule{});
        const auto editors = dialog.findChildren<QTimeEdit*>() + settings.findChildren<QTimeEdit*>();
        QCOMPARE(editors.size(), 16);
        for (auto* editor : editors) {
            editor->setTime(QTime(17,42));
            QSignalSpy changes(editor, &QTimeEdit::timeChanged);
            QTest::keyClick(editor, Qt::Key_A, Qt::ControlModifier);
            QTest::keyClicks(editor, "0859");
            QCOMPARE(editor->time(), QTime(8,59));
            QCOMPARE(changes.count(), 1);
            editor->setSelectedSection(QDateTimeEdit::MinuteSection);
            QTest::keyClicks(editor, "30");
            QCOMPARE(editor->time(), QTime(8,30));
        }
        QCOMPARE(dialog.getRecord().arrivalTime, QTime(8,30));
        QCOMPARE(dialog.getRecord().departureTime, QTime(8,30));
    }
    void enterInTimeEditorDoesNotSubmitDialog_data() {
        QTest::addColumn<int>("key");
        QTest::addColumn<QString>("input");
        QTest::addColumn<QTime>("expected");
        for (const int key : {int(Qt::Key_Return), int(Qt::Key_Enter)}) {
            const QString prefix = key == Qt::Key_Return ? "return-" : "keypad-enter-";
            QTest::newRow(qPrintable(prefix + "abbreviation"))
                << key << QStringLiteral("859") << QTime(8,59);
            QTest::newRow(qPrintable(prefix + "complete"))
                << key << QStringLiteral("0859") << QTime(8,59);
            QTest::newRow(qPrintable(prefix + "invalid"))
                << key << QStringLiteral("25:99") << QTime(9,0);
        }
    }
    void enterInTimeEditorDoesNotSubmitDialog() {
        QFETCH(int, key);
        QFETCH(QString, input);
        QFETCH(QTime, expected);
        TimeSettingDialog dialog(QDate(2026,11,4), WorkSchedule{}, m_window);
        ElaPushButton* save = nullptr;
        for (auto* button : dialog.findChildren<ElaPushButton*>()) {
            if (button->text() == QStringLiteral("保存")) save = button;
        }
        QVERIFY(save);
        save->setDefault(true);
        QSignalSpy saveClicks(save, &ElaPushButton::clicked);
        QSignalSpy finished(&dialog, &QDialog::finished);
        dialog.show();
        dialog.activateWindow();
        auto* editor = dialog.m_arrivalTimeEdit;
        editor->setFocus();
        // Test dialog event propagation without depending on desktop focus.
        QTRY_COMPARE(dialog.focusWidget(), editor);
        editor->selectAll();
        QTest::keyClicks(editor, input);
        QTest::keyClick(editor, Qt::Key(key));
        QCOMPARE(editor->time(), expected);
        QCOMPARE(editor->text(), expected.toString("HH:mm"));
        QCOMPARE(saveClicks.count(), 0);
        QCOMPARE(finished.count(), 0);
        QVERIFY(dialog.isVisible());
        // Further Enter presses in the editor must also stay inside the dialog.
        QTest::keyClick(editor, Qt::Key(key));
        QCOMPARE(saveClicks.count(), 0);
        QCOMPARE(finished.count(), 0);
        QTest::mouseClick(save, Qt::LeftButton);
        QCOMPARE(saveClicks.count(), 1);
        QCOMPARE(finished.count(), 1);
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
    }
    void geometryFitsNonPrimaryWorkAreas_data() {
        QTest::addColumn<QRect>("available");
        QTest::addColumn<QRect>("desired");
        QTest::newRow("left-monitor") << QRect(-1920,0,1920,1040) << QRect(-2100,900,1182,800);
        QTest::newRow("above-monitor") << QRect(0,-1440,2560,1400) << QRect(2200,-1600,1182,800);
        QTest::newRow("scaled-monitor-offset") << QRect(2560,180,1280,680) << QRect(3000,400,1182,800);
        QTest::newRow("disconnected-monitor") << QRect(0,0,1920,1040) << QRect(-1600,50,1182,800);
        QTest::newRow("fits-already") << QRect(-1920,0,1920,1040) << QRect(-1700,50,1182,800);
    }
    void geometryFitsNonPrimaryWorkAreas() {
        QFETCH(QRect, available);
        QFETCH(QRect, desired);
        const QRect result = ScreenLayout::fittedGeometry(desired,available,12);
        QVERIFY(available.adjusted(12,12,-12,-12).contains(result));
        QCOMPARE(result.size(),desired.size().boundedTo(available.size()-QSize(24,24)));
        if (available.adjusted(12,12,-12,-12).contains(desired)) QCOMPARE(result,desired);
        const QRect anchor(available.right()-24,available.bottom()-28,20,20);
        const QRect popup = ScreenLayout::popupGeometry(anchor,QSize(164,128),available);
        QVERIFY(available.contains(popup));
        QVERIFY(popup.bottom() < anchor.top());
    }
    void windowsFollowActualMonitors() {
        auto& window = *m_window;
        window.showNormal();
        const QRect original = window.geometry();
        auto* originalScreen = window.screen();
        TimeSettingDialog dialog(QDate(2026,10,10),WorkSchedule{},&window);
        auto* editor = dialog.findChild<QTimeEdit*>("arrivalTimeEditor");
        editor->setTime(QTime(8,47));
        int index = 0;
        for (auto* screen : QGuiApplication::screens()) {
            qInfo() << "Monitor" << screen->name() << screen->geometry()
                    << "work area" << screen->availableGeometry() << "DPR" << screen->devicePixelRatio();
            const QRect available = screen->availableGeometry();
            window.showNormal();
            window.windowHandle()->setScreen(screen);
            QTest::qWait(120);
            window.setGeometry(QRect(available.topLeft()+QPoint(12,12),QSize(1182,800)));
            QTest::qWait(250);
            QTRY_COMPARE(window.screen(),screen);
            QTRY_VERIFY(available.contains(window.geometry()));
            QCOMPARE(window.devicePixelRatioF(),screen->devicePixelRatio());
            QVERIFY(window.minimumHeight() <= available.height());
#ifdef Q_OS_MACOS
            extern bool toggleNativeZoom(QWidget*);
            const QRect beforeZoom = window.geometry();
            QVERIFY(toggleNativeZoom(&window));
            QTRY_VERIFY(window.width() >= available.width() - 1
                && window.height() >= available.height() - 1);
            QCOMPARE(window.screen(), screen);
            QVERIFY(toggleNativeZoom(&window));
            QTRY_COMPARE(window.geometry(), beforeZoom);
#else
            window.showMaximized();
            QTest::qWait(200);
            QCOMPARE(window.screen(),screen);
#ifdef Q_OS_WIN
            const auto handle = reinterpret_cast<HWND>(window.winId());
            MONITORINFO info{};
            info.cbSize = sizeof(info);
            QVERIFY(GetMonitorInfoW(MonitorFromWindow(handle,MONITOR_DEFAULTTONEAREST),&info));
            RECT actual{};
            QVERIFY(GetClientRect(handle,&actual));
            POINT origin{};
            QVERIFY(ClientToScreen(handle,&origin));
            OffsetRect(&actual,origin.x,origin.y);
            qInfo() << "Maximized native geometry" << actual.left << actual.top << actual.right << actual.bottom
                    << "work area" << info.rcWork.left << info.rcWork.top << info.rcWork.right << info.rcWork.bottom
                    << "Qt" << window.geometry() << "DPR" << window.devicePixelRatioF();
            // Frameless Ela windows must use this monitor's taskbar-free work area.
            QCOMPARE(actual.left,info.rcWork.left);
            QCOMPARE(actual.top,info.rcWork.top);
            QCOMPARE(actual.right,info.rcWork.right);
            QCOMPARE(actual.bottom,info.rcWork.bottom);
#endif
            QTRY_COMPARE(window.geometry(),available);
#endif
            if (!dialog.isVisible()) dialog.show();
            else {
                dialog.windowHandle()->setScreen(screen);
                QTest::qWait(120);
                dialog.move(available.topLeft()+QPoint(24,24));
            }
            QTest::qWait(200);
            QTRY_COMPARE(dialog.screen(),screen);
            qInfo() << "Settled editor" << dialog.geometry() << "bounds" << available.adjusted(12,12,-12,-12);
            QTRY_VERIFY(available.adjusted(12,12,-12,-12).contains(dialog.geometry()));
            QCOMPARE(editor->time(),QTime(8,47));
            dialog.m_customScheduleToggle->setIsToggled(true);
            QTest::qWait(220);
            QVERIFY(available.adjusted(12,12,-12,-12).contains(dialog.geometry()));
            QTest::mouseClick(dialog.m_noteEmojiButton,Qt::LeftButton);
            QTest::qWait(100);
            bool pickerFound = false;
            for (auto* widget : QApplication::topLevelWidgets()) {
                if (widget->objectName() != "noteEmojiPicker" || !widget->isVisible()) continue;
                pickerFound = true;
                QCOMPARE(widget->screen(),screen);
                QVERIFY(available.contains(widget->geometry()));
                widget->close();
            }
            QVERIFY(pickerFound);
            const auto capture = qEnvironmentVariable("ATTENDANCE_MULTISCREEN_CAPTURE");
            if (!capture.isEmpty()) {
                window.grab().save(capture+QString("-monitor%1-main.png").arg(index));
                dialog.grab().save(capture+QString("-monitor%1-dialog.png").arg(index));
            }
            dialog.m_customScheduleToggle->setIsToggled(false);
            QTest::qWait(220);
            QVERIFY(available.adjusted(12,12,-12,-12).contains(dialog.geometry()));
            ++index;
        }
        dialog.close();
        window.showNormal();
        window.windowHandle()->setScreen(originalScreen);
        window.setGeometry(original);
        QTest::qWait(150);
    }
    void movingBetweenMonitorsPreservesLogicalSize() {
        auto& window = *m_window;
        window.showNormal();
        const QRect original = window.geometry();
        window.resize(1182,800);
        TimeSettingDialog dialog(QDate(2026,10,10),WorkSchedule{},&window);
        dialog.show();
        QTest::qWait(150);
        for (auto* screen : QGuiApplication::screens()) {
            const QRect available = screen->availableGeometry();
            window.move(available.topLeft()+QPoint(24,24));
            QTest::qWait(250);
            QTRY_COMPARE(window.screen(),screen);
            QTRY_COMPARE(window.size(),QSize(1182,800).boundedTo(available.size()-QSize(16,16)));
            QVERIFY(available.contains(window.geometry()));
            dialog.move(available.topLeft()+QPoint(48,48));
            QTest::qWait(200);
            QTRY_COMPARE(dialog.screen(),screen);
            QCOMPARE(dialog.width(),520);
            QTRY_COMPARE(dialog.size(),dialog.contentGeometry(available).size());
            QVERIFY(available.adjusted(12,12,-12,-12).contains(dialog.geometry()));
        }
        dialog.close();
        window.setGeometry(original);
        QTest::qWait(150);
    }
    void allThreeTargetsAppearInMonthlyTip() {
        auto& window = *m_window;
        MonthlyAttendanceSnapshot snapshot;
        snapshot.workDays = 18;
        snapshot.totalOvertimeMinutes = 2665;
        window.updateMonthlyStatistics(snapshot);
        QVERIFY(window.m_monthlyStatsText.contains(QStringLiteral("距离日均2.0小时: 已超出 8小时25分钟")));
        QVERIFY(window.m_monthlyStatsText.contains(QStringLiteral("距离日均2.5小时: 还差 35分钟")));
        QVERIFY(window.m_monthlyStatsText.contains(QStringLiteral("距离日均3.0小时: 还差 9小时35分钟")));
    }
    void dialogLoadsAndEditsLegacyFields() {
        const QDate date(2026,10,3);
        AttendanceRecord record;
        record.needAverageCal = false;
        record.excludeStandardOvertime = false;
        record.hasCustomSchedule = true;
        record.customSchedule.workStartTime = QTime(8,30);
        record.customSchedule.workEndTime = QTime(17,30);
        AttendanceStorage::saveRecord(date, record);
        TimeSettingDialog dialog(date, WorkSchedule{});
        dialog.setAttribute(Qt::WA_DontShowOnScreen);
        dialog.show();
        auto* custom = dialog.findChild<ElaToggleSwitch*>("customScheduleToggle");
        auto* exclusion = dialog.findChild<ElaToggleSwitch*>("excludeStandardOvertimeToggle");
        auto* workday = dialog.findChild<ElaToggleSwitch*>("includeWorkdayToggle");
        QVERIFY(custom && exclusion && workday);
        QVERIFY(custom->getIsToggled());
        QVERIFY(!exclusion->getIsToggled());
        QVERIFY(exclusion->isEnabled());
        QVERIFY(dialog.findChild<ElaPushButton*>("deleteRecordButton")->isVisible());
        auto* start = dialog.findChild<QTimeEdit*>("customScheduleTime0");
        QCOMPARE(start->time(), QTime(8,30));
        start->setTime(QTime(8,45));
        QCOMPARE(dialog.getRecord().customSchedule.workStartTime, QTime(8,45));
        workday->setIsToggled(true);
        QVERIFY(!exclusion->isEnabled());
        const auto capture = qEnvironmentVariable("ATTENDANCE_DIALOG_CAPTURE");
        if (!capture.isEmpty()) dialog.grab().save(capture);
    }
    void blankDateCanSaveNoteAndUndoRedo() {
        auto& window = *m_window;
        const QDate date(2026,10,3);
        window.m_calendar->setCurrentPage(2026,10);
        const QString note = QStringLiteral("休息日，只记备注 🙂");
        bool edited = false;
        QTimer editTimer;
        editTimer.setInterval(50);
        connect(&editTimer, &QTimer::timeout, &editTimer, [&] {
            // 原生窗口初始化可能处理定时器事件；等目标窗口显示后再操作，
            // 避免单次回调过早触发或命中其他窗口，导致 exec 永久等待。
            auto* dialog = window.findChild<TimeSettingDialog*>();
            if (!dialog || !dialog->isVisible()) return;
            editTimer.stop();
            QTimer::singleShot(2000, dialog, &QDialog::reject);
            QVERIFY(dialog->m_recordTimeToggle->getIsToggled());
            dialog->m_arrivalTimeEdit->setTime(QTime(20,0));
            dialog->m_departureTimeEdit->setTime(QTime(10,0));
            dialog->m_customScheduleToggle->setIsToggled(true);
            dialog->m_scheduleTimes[0]->setTime(QTime(20,0));
            dialog->m_scheduleTimes[1]->setTime(QTime(10,0));
            dialog->m_recordTimeToggle->setIsToggled(false);
            QVERIFY(!dialog->m_arrivalTimeEdit->isEnabled());
            QVERIFY(!dialog->m_customScheduleToggle->isEnabled());
            QVERIFY(dialog->m_noteEdit->isEnabled());
            dialog->m_noteEdit->setPlainText(note);
            edited = true;
            dialog->saveAndClose();
        });
        QTimer::singleShot(5000, &editTimer, [&] {
            if (auto* dialog = window.findChild<TimeSettingDialog*>()) dialog->reject();
        });
        editTimer.start();
        window.onDateDoubleClicked(date);
        QVERIFY(edited);
        const auto saved = AttendanceStorage::loadRecord(date);
        QVERIFY(!saved.hasWorkTimes());
        QVERIFY(!saved.hasCustomSchedule);
        QCOMPARE(saved.note, note);
        QCOMPARE(window.m_undoStack.size(), 1);
        auto* calendar = window.m_calendar;
        QVERIFY(calendar->m_data.value(date).value("hasNote").toBool());
        QVERIFY(!calendar->m_data.value(date).value("hasWorkTimes").toBool());
        QCOMPARE(calendar->m_data.value(date).value("note").toString(), note);
        QVERIFY(!calendar->m_dayBackgrounds.contains(date));
        calendar->clearSelection();
        QTest::qWait(50);
        const int offset = calendar->firstVisibleDate().daysTo(date);
        const QRect cell = calendar->cellRect(offset / 7, offset % 7);
        QTest::mouseMove(calendar, cell.center());
        calendar->updateHoveredDate(cell.center());
        auto* tip = calendar->findChild<QWidget*>("calendarNoteTip");
        QVERIFY(tip);
        QTRY_VERIFY(tip->isVisible());
        QCOMPARE(tip->findChild<QLabel*>()->text(), note);
        const auto capture = qEnvironmentVariable("ATTENDANCE_NOTE_ONLY_CAPTURE");
        if (!capture.isEmpty()) window.grab().save(capture + "-calendar.png");
        const auto history = window.m_undoStack.last();
        QVERIFY(window.applyHistoryEntry(history, false));
        QVERIFY(!AttendanceStorage::hasArrivalRecord(date));
        QVERIFY(window.applyHistoryEntry(history, true));
        QVERIFY(!AttendanceStorage::loadRecord(date).hasWorkTimes());
        QCOMPARE(AttendanceStorage::loadRecord(date).note, note);
        TimeSettingDialog reopened(date, WorkSchedule{}, &window);
        reopened.setAttribute(Qt::WA_DontShowOnScreen);
        reopened.show();
        QVERIFY(!reopened.m_recordTimeToggle->getIsToggled());
        QCOMPARE(reopened.m_noteEdit->toPlainText(), note);
        QVERIFY(reopened.findChild<ElaPushButton*>("deleteRecordButton")->isVisible());
        if (!capture.isEmpty()) reopened.grab().save(capture + "-editor.png");
        reopened.m_recordTimeToggle->setIsToggled(true);
        QVERIFY(reopened.m_arrivalTimeEdit->isEnabled());
        QVERIFY(reopened.getRecord().hasWorkTimes());
        QCOMPARE(reopened.getRecord().note, note);
    }
    void noteOnlyCopyAndDeleteRemainUndoable() {
        auto& window = *m_window;
        const QDate date(2026,10,3);
        AttendanceRecord note;
        note.arrivalTime = QTime();
        note.departureTime = QTime();
        note.note = QStringLiteral("备注复制");
        AttendanceStorage::saveRecord(date, note);
        window.m_calendar->setCurrentPage(2026,10);
        window.m_calendar->setYearOverviewVisible(false);
        window.copyRecord(date);
        window.m_calendar->setSelectedDates({date.addDays(1)});
        window.onApplyCopiedClicked();
        const auto copied = AttendanceStorage::loadRecord(date.addDays(1));
        QVERIFY(!copied.hasWorkTimes());
        QCOMPARE(copied.note, note.note);
        const auto copyHistory = window.m_undoStack.last();
        QVERIFY(window.applyHistoryEntry(copyHistory, false));
        QVERIFY(!AttendanceStorage::hasArrivalRecord(date.addDays(1)));
        QVERIFY(window.applyHistoryEntry(copyHistory, true));
        QTimer::singleShot(150, [] {
            for (auto* widget : QApplication::topLevelWidgets()) {
                if (auto* box = qobject_cast<QMessageBox*>(widget)) box->button(QMessageBox::Yes)->click();
            }
        });
        window.deleteAttendanceRecords({date});
        QVERIFY(!AttendanceStorage::hasArrivalRecord(date));
        QVERIFY(window.applyHistoryEntry(window.m_undoStack.last(), false));
        QVERIFY(!AttendanceStorage::loadRecord(date).hasWorkTimes());
        QCOMPARE(AttendanceStorage::loadRecord(date).note, note.note);
    }
    void editorInitiallyCentersOnParent_data() {
        QTest::addColumn<int>("parentPosition");
        QTest::addColumn<bool>("expanded");
        for (int position = 0; position < 3; ++position) {
            for (bool expanded : {false,true}) {
                QTest::newRow(qPrintable(QString("position%1-expanded%2").arg(position).arg(expanded)))
                    << position << expanded;
            }
        }
    }
    void editorInitiallyCentersOnParent() {
        QFETCH(int, parentPosition);
        QFETCH(bool, expanded);
        auto& window = *m_window;
        window.showNormal();
        window.resize(1182,800);
        const QRect originalGeometry = window.geometry();
        const auto available = window.screen()->availableGeometry();
        window.move(available.topLeft() + QPoint(100,100));
        if (parentPosition == 1) window.showMaximized();
        if (parentPosition == 2) window.move(available.bottomRight() - QPoint(280,180));
        QTest::qWait(250);
        const QDate date(2026,10,10);
        AttendanceRecord record;
        record.hasCustomSchedule = expanded;
        AttendanceStorage::saveRecord(date,record);
        TimeSettingDialog dialog(date,WorkSchedule{},&window);
        dialog.setAttribute(Qt::WA_DontShowOnScreen);
        // A stale position before show must not override centering on the owner.
        dialog.move(available.topLeft());
        dialog.show();
        QTest::qWait(150);
        const auto* screen = ScreenLayout::screenForWidget(&window);
        const QRect bounds = screen->availableGeometry().adjusted(12,12,-12,-12);
        QRect expected(QPoint(0,0),dialog.size());
        expected.moveCenter(window.frameGeometry().center());
        expected.moveLeft(qBound(bounds.left(),expected.left(),bounds.right()-expected.width()+1));
        expected.moveTop(qBound(bounds.top(),expected.top(),bounds.bottom()-expected.height()+1));
        QTRY_COMPARE(dialog.size(),expected.size());
        QTRY_VERIFY((dialog.pos()-expected.topLeft()).manhattanLength() <= 2);
        QVERIFY(bounds.contains(dialog.geometry()));
        const auto capture = qEnvironmentVariable("ATTENDANCE_EDITOR_POSITION_CAPTURE");
        if (!capture.isEmpty()) dialog.grab().save(capture + "-" + QTest::currentDataTag() + ".png");
        const QPoint anchor = dialog.pos();
        dialog.m_customScheduleToggle->setIsToggled(!expanded);
        QTest::qWait(20);
        QTRY_COMPARE(dialog.m_resizeAnimation->state(),QAbstractAnimation::Stopped);
        QVERIFY(bounds.contains(dialog.geometry()));
        if (anchor.y() + dialog.height() <= bounds.bottom() + 1) QCOMPARE(dialog.pos(),anchor);
        dialog.close();
        window.showNormal();
        window.setGeometry(originalGeometry);
    }
    void unparentedEditorCentersOnScreen() {
        TimeSettingDialog dialog(QDate(2026,10,10),WorkSchedule{});
        dialog.setAttribute(Qt::WA_DontShowOnScreen);
        dialog.show();
        QTest::qWait(30);
        const auto available = dialog.screen()->availableGeometry();
        QVERIFY(qAbs(dialog.geometry().center().x() - available.center().x()) <= 1);
        QVERIFY(qAbs(dialog.geometry().center().y() - available.center().y()) <= 1);
    }
    void calendarEditOpensModalCenteredOnMainWindow() {
        auto& window = *m_window;
        const QDate date(2026,10,10);
        AttendanceRecord record;
        record.arrivalTime = QTime(8,49);
        record.departureTime = QTime(21,11);
        AttendanceStorage::saveRecord(date,record);
        bool opened = false;
        QRect actual;
        QRect expected;
        QTimer::singleShot(250,[&] {
            for (auto* widget : QApplication::topLevelWidgets()) {
                auto* dialog = qobject_cast<TimeSettingDialog*>(widget);
                if (!dialog || !dialog->isVisible()) continue;
                opened = true;
                actual = dialog->geometry();
                auto* screen = ScreenLayout::screenForWidget(&window);
                const QRect bounds = screen->availableGeometry().adjusted(12,12,-12,-12);
                expected = QRect(QPoint(0,0),dialog->size());
                expected.moveCenter(window.frameGeometry().center());
                expected.moveLeft(qBound(bounds.left(),expected.left(),bounds.right()-expected.width()+1));
                expected.moveTop(qBound(bounds.top(),expected.top(),bounds.bottom()-expected.height()+1));
                dialog->reject();
                break;
            }
        });
        window.onDateDoubleClicked(date);
        QVERIFY(opened);
        QCOMPARE(actual.size(),expected.size());
        qInfo() << "Modal geometry" << actual << "expected" << expected;
        // Native pixel rounding at fractional DPI can move a logical origin by 1px.
        QVERIFY((actual.topLeft()-expected.topLeft()).manhattanLength() <= 2);
    }
    void customScheduleResizesAndRetainsValues() {
        const QDate date(2026,10,10);
        AttendanceRecord record;
        record.arrivalTime = QTime(8,48);
        record.departureTime = QTime(21,11);
        AttendanceStorage::saveRecord(date, record);
        TimeSettingDialog dialog(date, WorkSchedule{});
        dialog.setAttribute(Qt::WA_DontShowOnScreen);
        dialog.show();
        QTest::qWait(30);
        const auto available = QGuiApplication::primaryScreen()->availableGeometry();
        dialog.move(available.topLeft() + QPoint(30,20));
        const auto collapsedSize = dialog.size();
        const int collapsedContentHeight = dialog.m_content->height();
        const auto anchor = dialog.pos();
        const auto capture = qEnvironmentVariable("ATTENDANCE_DIALOG_LAYOUT_CAPTURE");
        if (!capture.isEmpty()) dialog.grab().save(capture + "-collapsed.png");
        QVERIFY(!dialog.m_customScheduleBody->isVisible());
        dialog.m_customScheduleToggle->setIsToggled(true);
        QTest::qWait(20);
        QTRY_COMPARE(dialog.m_resizeAnimation->state(), QAbstractAnimation::Stopped);
        QVERIFY(dialog.m_customScheduleBody->isVisible());
        QCOMPARE(dialog.width(), collapsedSize.width());
        QVERIFY(dialog.m_content->height() > collapsedContentHeight + 100);
        QCOMPARE(dialog.size(), dialog.contentGeometry(available).size());
        if (anchor.y() + dialog.height() <= available.bottom() - 12) QCOMPARE(dialog.pos(), anchor);
        if (!capture.isEmpty()) dialog.grab().save(capture + "-expanded.png");
        const auto expandedSize = dialog.size();
        dialog.m_scheduleTimes[0]->setTime(QTime(8,30));
        dialog.m_customLunchToggle->setIsToggled(false);
        QVERIFY(!dialog.m_scheduleTimes[2]->isEnabled());
        QVERIFY(!dialog.m_scheduleTimes[3]->isEnabled());
        dialog.m_customLunchToggle->setIsToggled(true);
        QVERIFY(dialog.m_scheduleTimes[2]->isEnabled());
        dialog.m_customScheduleToggle->setIsToggled(false);
        QTest::qWait(20);
        QTRY_COMPARE(dialog.m_resizeAnimation->state(), QAbstractAnimation::Stopped);
        QCOMPARE(dialog.size(), collapsedSize);
        QVERIFY(!dialog.getRecord().hasCustomSchedule);
        if (dialog.m_scrollArea->viewport()->height() >= collapsedContentHeight)
            QCOMPARE(dialog.m_scrollArea->verticalScrollBar()->maximum(), 0);
        // 快速反复开关也应收敛到同一个尺寸，不能累积留白或丢弃未保存输入。
        dialog.m_customScheduleToggle->setIsToggled(true);
        QTest::qWait(30);
        dialog.m_customScheduleToggle->setIsToggled(false);
        QTest::qWait(30);
        dialog.m_customScheduleToggle->setIsToggled(true);
        QTest::qWait(20);
        QTRY_COMPARE(dialog.m_resizeAnimation->state(), QAbstractAnimation::Stopped);
        QCOMPARE(dialog.size(), expandedSize);
        QCOMPARE(dialog.getRecord().customSchedule.workStartTime, QTime(8,30));
        const auto beforeTimeChange = dialog.size();
        dialog.m_arrivalTimeEdit->setTime(QTime(10,0));
        dialog.m_departureTimeEdit->setTime(QTime(17,0));
        QCOMPARE(dialog.size(), beforeTimeChange);
        // 模拟较矮的工作区：限制窗口高度，内容使用 Ela 滚动，底部按钮仍可访问。
        const QRect smallWorkArea(available.topLeft(), QSize(800,600));
        dialog.setGeometry(dialog.contentGeometry(smallWorkArea));
        QTest::qWait(30);
        QVERIFY(smallWorkArea.contains(dialog.geometry()));
        QVERIFY(dialog.m_scrollArea->verticalScrollBar()->maximum() > 0);
        QVERIFY(dialog.rect().contains(dialog.m_actions->geometry()));
        QCOMPARE(dialog.m_scrollArea->horizontalScrollBar()->maximum(), 0);
        if (!capture.isEmpty()) dialog.grab().save(capture + "-small-screen.png");
    }
    void deletingFromDialogCanBeUndoneWithAllFields() {
        const QDate date(2026,10,3);
        AttendanceRecord record;
        record.hasCustomSchedule = true;
        record.customSchedule.workStartTime = QTime(8,30);
        record.needAverageCal = false;
        record.excludeStandardOvertime = false;
        AttendanceStorage::saveRecord(date, record);
        auto& window = *m_window;
        window.show();
        QTest::qWait(50);
        QTimer::singleShot(150, [&] {
            TimeSettingDialog* dialog = nullptr;
            for (auto* widget : QApplication::topLevelWidgets()) {
                if (auto* candidate = qobject_cast<TimeSettingDialog*>(widget)) dialog = candidate;
            }
            QVERIFY(dialog);
            QTimer::singleShot(150, [] {
                for (auto* widget : QApplication::topLevelWidgets()) {
                    if (auto* box = qobject_cast<QMessageBox*>(widget)) box->button(QMessageBox::Yes)->click();
                }
            });
            dialog->findChild<ElaPushButton*>("deleteRecordButton")->click();
        });
        window.onDateDoubleClicked(date);
        QVERIFY(!AttendanceStorage::hasArrivalRecord(date));
        QCOMPARE(window.m_undoStack.size(), 1);
        QVERIFY(window.applyHistoryEntry(window.m_undoStack.last(), false));
        const auto restored = AttendanceStorage::loadRecord(date);
        QVERIFY(restored.hasCustomSchedule);
        QVERIFY(!restored.excludeStandardOvertime);
        QVERIFY(workSchedulesEqual(restored.customSchedule, record.customSchedule));
    }
    void importPreviewAndUndoRestoreRecordsAndGlobalSchedule() {
        QTemporaryDir directory;
        QFile file(directory.filePath("import.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("[{\"date\":\"2026-10-3\",\"check_in\":\"08:30\",\"check_out\":\"19:00\",\"workStart\":\"08:30\",\"workEnd\":\"17:30\",\"needAverageCal\":false,\"excludeStandardOvertime\":false},{\"date\":\"2026-10-4\",\"check_in\":\"09:00\",\"check_out\":\"18:00\"}]");
        file.close();
        AttendanceRecord original;
        original.note = QStringLiteral("导入前已有记录");
        original.hasCustomSchedule = true;
        original.customSchedule.workStartTime = QTime(8,15);
        AttendanceStorage::saveRecord(QDate(2026,10,3), original);
        auto& window = *m_window;
        window.show();
        QTest::qWait(50);
        const auto before = AttendanceStorage::loadWorkSchedule();
        QString previewText;
        QTimer::singleShot(150, [&] {
            for (auto* widget : QApplication::topLevelWidgets()) {
                if (auto* box = qobject_cast<QMessageBox*>(widget)) {
                    previewText = box->text();
                    box->button(QMessageBox::No)->click();
                }
            }
        });
        window.processImportFile(file.fileName());
        QVERIFY(previewText.contains(QStringLiteral("共 2 条记录（2026-10-03 ~ 2026-10-04）")));
        QVERIFY(previewText.contains(QStringLiteral("其中 1 个日期已有记录")));
        QVERIFY(previewText.contains(QStringLiteral("工作制度设置")));
        QCOMPARE(AttendanceStorage::loadRecord(QDate(2026,10,3)).note, original.note);
        QVERIFY(!AttendanceStorage::hasArrivalRecord(QDate(2026,10,4)));
        QVERIFY(window.m_undoStack.isEmpty());
        QTimer::singleShot(150, [] {
            for (auto* widget : QApplication::topLevelWidgets()) {
                if (auto* box = qobject_cast<QMessageBox*>(widget)) box->button(QMessageBox::Yes)->click();
            }
        });
        window.processImportFile(file.fileName());
        QVERIFY(AttendanceStorage::hasArrivalRecord(QDate(2026,10,3)));
        QCOMPARE(window.m_undoStack.size(), 1);
        const auto history = window.m_undoStack.last();
        QVERIFY(history.hasScheduleChange);
        QCOMPARE(AttendanceStorage::loadWorkSchedule().workStartTime, QTime(8,30));
        QVERIFY(window.applyHistoryEntry(history, false));
        const auto undone = AttendanceStorage::loadRecord(QDate(2026,10,3));
        QCOMPARE(undone.note, original.note);
        QVERIFY(workSchedulesEqual(undone.customSchedule, original.customSchedule));
        QVERIFY(!AttendanceStorage::hasArrivalRecord(QDate(2026,10,4)));
        QVERIFY(workSchedulesEqual(AttendanceStorage::loadWorkSchedule(), before));
        QVERIFY(window.applyHistoryEntry(history, true));
        const auto restored = AttendanceStorage::loadRecord(QDate(2026,10,3));
        QVERIFY(!restored.needAverageCal && !restored.excludeStandardOvertime);
    }
    void keyboardEditingEmitsSelectedDate() {
        CustomCalendarWidget calendar;
        const QDate date(2026,10,3);
        calendar.setCurrentPage(2026,10);
        calendar.setSelectedDates({date});
        QSignalSpy spy(&calendar, &CustomCalendarWidget::dateDoubleClicked);
        QTest::keyClick(&calendar, Qt::Key_Return);
        QTest::keyClick(&calendar, Qt::Key_F2);
        QCOMPARE(spy.size(), 2);
        QCOMPARE(spy.first().first().toDate(), date);
        calendar.setYearOverviewVisible(true);
        QTest::keyClick(&calendar, Qt::Key_F2);
        QCOMPARE(spy.size(), 2);
    }
    void quickEditSavesOnlyTimesAndCanBeUndone() {
        auto& window = *m_window;
        auto* calendar = window.m_calendar;
        auto* mode = window.findChild<QPushButton*>(QStringLiteral("quickEditButton"));
        QVERIFY(mode);
        QVERIFY(!mode->isChecked());
        QTest::mouseClick(mode, Qt::LeftButton);
        QVERIFY(QSettings().value(QStringLiteral("calendar/quickEdit")).toBool());
        calendar->setCurrentPage(2026, 10);
        AttendanceRecord original;
        original.note = QStringLiteral("保留备注");
        original.needAverageCal = false;
        original.excludeStandardOvertime = false;
        original.hasCustomSchedule = true;
        original.customSchedule.workStartTime = QTime(8, 30);
        const QDate date(2026, 10, 9);
        QVERIFY(AttendanceStorage::trySaveRecord(date, original));
        window.refreshMonthlyView();
        QApplication::setActiveWindow(&window);
        calendar->setFocus();

        QTest::mouseDClick(calendar, Qt::LeftButton, Qt::NoModifier, calendar->departureTimeRect(date).center());
        auto* arrival = calendar->findChild<QLineEdit*>(QStringLiteral("quickArrivalTime"));
        auto* departure = calendar->findChild<QLineEdit*>(QStringLiteral("quickDepartureTime"));
        QVERIFY(arrival && departure);
        QVERIFY(arrival->isVisible());
        QVERIFY(departure->isVisible());
        QVERIFY(QApplication::activeModalWidget() == nullptr);
        QCOMPARE(arrival->text(), QStringLiteral("09:00"));
        QCOMPARE(departure->selectedText(), QStringLiteral("18:00"));
        QTest::keyClicks(departure, "1845");
        QTest::keyClick(departure, Qt::Key_Tab);
        QCOMPARE(arrival->selectedText(), QStringLiteral("09:00"));
        QTest::keyClick(arrival, Qt::Key_Return);
        QVERIFY(!arrival->isVisible());
        const auto saved = AttendanceStorage::loadRecord(date);
        QCOMPARE(saved.arrivalTime, original.arrivalTime);
        QCOMPARE(saved.departureTime, QTime(18, 45));
        QCOMPARE(saved.note, original.note);
        QCOMPARE(saved.needAverageCal, original.needAverageCal);
        QCOMPARE(saved.excludeStandardOvertime, original.excludeStandardOvertime);
        QVERIFY(saved.hasCustomSchedule);
        QVERIFY(workSchedulesEqual(saved.customSchedule, original.customSchedule));
        QCOMPARE(window.m_undoStack.size(), 1);
        QCOMPARE(QApplication::activeWindow(), &window);
        QCOMPARE(QApplication::focusWidget(), calendar);
        QTest::keyClick(calendar, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(AttendanceStorage::loadRecord(date).departureTime, original.departureTime);
        QTest::mouseClick(mode, Qt::LeftButton);
        QVERIFY(!QSettings().value(QStringLiteral("calendar/quickEdit")).toBool());
    }
    void quickEditNavigatesDatesAfterSaving() {
        auto* calendar = m_window->m_calendar;
        auto* mode = m_window->findChild<QPushButton*>(QStringLiteral("quickEditButton"));
        auto* arrival = calendar->findChild<QLineEdit*>(QStringLiteral("quickArrivalTime"));
        QVERIFY(mode && arrival);
        mode->setChecked(true);
        calendar->setCurrentPage(2026, 10);
        const QDate lastDay(2026, 10, 31);
        const QDate firstDay = lastDay.addDays(1);
        calendar->setSelectedDates({lastDay});
        calendar->setFocus();
        QTest::keyClick(calendar, Qt::Key_Return);
        QCOMPARE(m_window->focusWidget(), arrival);
        QTest::keyClick(arrival, Qt::Key_Left);
        QVERIFY(!arrival->hasSelectedText());
        QTest::keyClick(arrival, Qt::Key_Down);
        QCOMPARE(calendar->selectedDates(), QList<QDate>{lastDay});

        QTest::keyClick(arrival, Qt::Key_Return);
        QCOMPARE(m_window->focusWidget(), calendar);
        QVERIFY(AttendanceStorage::hasArrivalRecord(lastDay));
        QTest::keyClick(calendar, Qt::Key_Right);
        QCOMPARE(calendar->monthShown(), 11);
        QCOMPARE(calendar->selectedDates(), QList<QDate>{firstDay});
        QTest::keyClick(calendar, Qt::Key_Up);
        QCOMPARE(calendar->selectedDates(), QList<QDate>{firstDay.addDays(-7)});
        QTest::keyClick(calendar, Qt::Key_Down);
        QCOMPARE(calendar->selectedDates(), QList<QDate>{firstDay});
        QTest::keyClick(calendar, Qt::Key_Left);
        QCOMPARE(calendar->selectedDates(), QList<QDate>{lastDay});
        QTest::keyClick(calendar, Qt::Key_Right);
        QTest::keyClick(calendar, Qt::Key_Return);
        QCOMPARE(m_window->focusWidget(), arrival);
        QCOMPARE(calendar->selectedDates(), QList<QDate>{firstDay});
        QTest::keyClick(arrival, Qt::Key_Return);
        QVERIFY(AttendanceStorage::hasArrivalRecord(firstDay));
        mode->setChecked(false);
    }
    void quickEditKeepsCalendarPositionAfterStatusMessage() {
        auto& window = *m_window;
        auto* calendar = window.m_calendar;
        auto* mode = window.findChild<QPushButton*>(QStringLiteral("quickEditButton"));
        QVERIFY(mode);
        mode->setChecked(true);
        const QDate today = QDate::currentDate();
        const QDate date(today.year(), today.month(), 6);
        QVERIFY(AttendanceStorage::trySaveRecord(date, AttendanceRecord{}));
        calendar->setCurrentPage(date.year(), date.month());
        window.refreshMonthlyView();
        calendar->setSelectedDates({date});
        QApplication::setActiveWindow(&window);
        calendar->setFocus();

        const auto previousBars = window.findChildren<ElaMessageBar*>();
        window.onDeleteSelectionRequested();
        QVERIFY(!AttendanceStorage::hasArrivalRecord(date));
        QVERIFY(calendar->selectedDates().isEmpty());
        QCOMPARE(window.focusWidget(), calendar);
        QCOMPARE(QApplication::activeWindow(), &window);
        ElaMessageBar* notice = nullptr;
        for (auto* bar : window.findChildren<ElaMessageBar*>()) {
            if (!previousBars.contains(bar)) {
                notice = bar;
                break;
            }
        }
        QVERIFY(notice && notice->isVisible());
        QVERIFY(notice->testAttribute(Qt::WA_ShowWithoutActivating));
        QVERIFY(notice->windowFlags().testFlag(Qt::WindowDoesNotAcceptFocus));

        mode->setFocus(Qt::TabFocusReason);
        calendar->setFocus(Qt::TabFocusReason);
        QCOMPARE(calendar->selectedDates(), QList<QDate>{date});
        calendar->clearSelection();
        QTest::keyClick(calendar, Qt::Key_Right);
        QCOMPARE(calendar->selectedDates(), QList<QDate>{date.addDays(1)});
        mode->setChecked(false);
    }
    void quickEditRejectsNonDigits() {
        auto* calendar = m_window->m_calendar;
        auto* mode = m_window->findChild<QPushButton*>(QStringLiteral("quickEditButton"));
        auto* arrival = calendar->findChild<QLineEdit*>(QStringLiteral("quickArrivalTime"));
        QVERIFY(mode && arrival);
        mode->setChecked(true);
        const QDate date(2026, 10, 8);
        calendar->setCurrentPage(date.year(), date.month());
        calendar->setSelectedDates({date});
        QTest::keyClick(calendar, Qt::Key_Return);
        QCOMPARE(arrival->selectedText(), QStringLiteral("09:00"));
        QTest::keyClicks(arrival, "sad@-");
        QCOMPARE(arrival->text(), QStringLiteral("09:00"));
        QInputMethodEvent input;
        input.setCommitString(QStringLiteral("中文"));
        QCoreApplication::sendEvent(arrival, &input);
        QCOMPARE(arrival->text(), QStringLiteral("09:00"));

        arrival->selectAll();
        arrival->insert(QStringLiteral("09:30"));
        QCOMPARE(arrival->text(), QStringLiteral("09:30"));
        arrival->selectAll();
        QTest::keyClicks(arrival, "09:a30");
        QCOMPARE(arrival->text(), QStringLiteral("09:30"));
        QTest::keyClick(arrival, Qt::Key_Return);
        QCOMPARE(AttendanceStorage::loadRecord(date).arrivalTime, QTime(9, 30));
        mode->setChecked(false);
    }
    void quickEditSavesOvernightTimes() {
        auto* calendar = m_window->m_calendar;
        auto* mode = m_window->findChild<QPushButton*>(QStringLiteral("quickEditButton"));
        auto* arrival = calendar->findChild<QLineEdit*>(QStringLiteral("quickArrivalTime"));
        auto* departure = calendar->findChild<QLineEdit*>(QStringLiteral("quickDepartureTime"));
        QVERIFY(mode && arrival && departure);
        mode->setChecked(true);
        const QDate date(2026, 10, 31);
        calendar->setCurrentPage(date.year(), date.month());
        calendar->setSelectedDates({date});
        QTest::keyClick(calendar, Qt::Key_Return);
        QTest::keyClicks(arrival, "8:00");
        QTest::keyClick(arrival, Qt::Key_Tab);
        QTest::keyClicks(departure, "3:00");
        QVERIFY(calendar->m_quickNextDayHint->isVisible());
        QTest::keyClick(departure, Qt::Key_Return);
        const auto record = AttendanceStorage::loadRecord(date);
        QCOMPARE(record.arrivalTime, QTime(8, 0));
        QCOMPARE(record.departureTime, QTime(3, 0));
        QVERIFY(record.endsNextDay());
        QVERIFY(!AttendanceStorage::hasArrivalRecord(date.addDays(1)));
        QCOMPARE(calendar->m_data.value(date).value(QStringLiteral("departureTime")).toString(),
            QStringLiteral("次日 03:00"));

        QTest::keyClick(calendar, Qt::Key_Return);
        QTest::keyClick(arrival, Qt::Key_Tab);
        QTest::keyClicks(departure, "0:00");
        QTest::keyClick(departure, Qt::Key_Return);
        QCOMPARE(AttendanceStorage::loadRecord(date).departureTime, QTime(0, 0));

        TimeSettingDialog dialog(date, WorkSchedule{}, m_window);
        QCOMPARE(dialog.m_departureTimeEdit->time(), QTime(0, 0));
        QCOMPARE(dialog.m_departureTimeLabel->text(), QStringLiteral("离岗时间（次日）"));
        QSignalSpy accepted(&dialog, &QDialog::accepted);
        dialog.saveAndClose();
        QCOMPARE(accepted.size(), 1);
        mode->setChecked(false);
    }
    void quickEditTogglesWorkdayStats() {
#ifdef Q_OS_MACOS
        constexpr auto key = Qt::Key_K;
        const auto modifiers = Qt::ControlModifier | Qt::ShiftModifier;
#else
        constexpr auto key = Qt::Key_Space;
        const auto modifiers = Qt::ControlModifier;
#endif
        auto& window = *m_window;
        auto* calendar = window.m_calendar;
        auto* mode = window.findChild<QPushButton*>(QStringLiteral("quickEditButton"));
        auto* arrival = calendar->findChild<QLineEdit*>(QStringLiteral("quickArrivalTime"));
        QVERIFY(mode && arrival);
        const QDate date(2026, 10, 8);
        AttendanceRecord original;
        original.departureTime = QTime(0, 0);
        original.note = QStringLiteral("保留备注");
        QVERIFY(AttendanceStorage::trySaveRecord(date, original));
        calendar->setCurrentPage(date.year(), date.month());
        window.refreshMonthlyView();
        calendar->setSelectedDates({date});
        QApplication::setActiveWindow(&window);
        calendar->setFocus();
        QTest::keyClick(calendar, key, modifiers);
        QVERIFY(AttendanceStorage::loadRecord(date).needAverageCal);

        mode->setChecked(true);
        QTest::keyClick(calendar, key, modifiers);
        const auto excluded = AttendanceStorage::loadRecord(date);
        QVERIFY(!excluded.needAverageCal);
        QCOMPARE(excluded.departureTime, original.departureTime);
        QCOMPARE(excluded.note, original.note);
        QCOMPARE(AttendanceStatsService::buildMonthlySnapshot(2026, 10).workDays, 0);

        QKeySequence menuShortcut;
        QTimer menuProbe;
        connect(&menuProbe, &QTimer::timeout, calendar, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) return;
            menuProbe.stop();
            for (auto* action : menu->actions()) {
                if (action->text() == QStringLiteral("计入工作日")) {
                    menuShortcut = action->shortcut();
                    menu->setActiveAction(action);
                    QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(action).center());
                    break;
                }
            }
            menu->close();
        });
        menuProbe.start(20);
        const QPoint day = calendar->cellRectForDate(date).center();
        calendar->showContextMenu(day, calendar->mapToGlobal(day));
        QCOMPARE(menuShortcut, QKeySequence(int(modifiers) | key));
        QVERIFY(AttendanceStorage::loadRecord(date).needAverageCal);

        window.m_undoAction->trigger();
        QVERIFY(!AttendanceStorage::loadRecord(date).needAverageCal);
        QApplication::setActiveWindow(&window);
        calendar->setSelectedDates({date});
        calendar->setFocus();
        QTest::keyClick(calendar, Qt::Key_Return);
        QVERIFY(arrival->isVisible());
        QTest::keyClicks(arrival, "0845");
        QTest::keyClick(arrival, key, modifiers);
        QVERIFY(AttendanceStorage::loadRecord(date).needAverageCal);
        QVERIFY(arrival->isVisible());
        QCOMPARE(arrival->text(), QStringLiteral("0845"));
        QTest::keyClick(arrival, Qt::Key_Escape);
        QCOMPARE(AttendanceStorage::loadRecord(date).arrivalTime, original.arrivalTime);
        mode->setChecked(false);
    }
    void quickEditNewRecordValidationAndCancel() {
        auto& window = *m_window;
        auto* calendar = window.m_calendar;
        auto* mode = window.findChild<QPushButton*>(QStringLiteral("quickEditButton"));
        QVERIFY(mode);
        mode->setChecked(true);
        calendar->setCurrentPage(2026, 10);
        WorkSchedule schedule;
        schedule.workStartTime = QTime(8, 45);
        schedule.workEndTime = QTime(17, 30);
        AttendanceStorage::saveWorkSchedule(schedule);
        const QDate date(2026, 10, 8);
        const QPoint day = calendar->cellRectForDate(date).topLeft() + QPoint(18, 18);
        auto* arrival = calendar->findChild<QLineEdit*>(QStringLiteral("quickArrivalTime"));
        auto* departure = calendar->findChild<QLineEdit*>(QStringLiteral("quickDepartureTime"));
        QVERIFY(arrival && departure);
        QTest::mouseDClick(calendar, Qt::LeftButton, Qt::NoModifier, day);
        QCOMPARE(arrival->selectedText(), QStringLiteral("08:45"));
        QCOMPARE(departure->text(), QStringLiteral("17:30"));
        QTest::keyClicks(arrival, "9900");
        QTest::keyClick(arrival, Qt::Key_Return);
        QVERIFY(calendar->m_quickEditError->isVisible());
        QCOMPARE(arrival->selectedText(), QStringLiteral("9900"));
        QTest::keyClicks(arrival, "1730");
        QTest::keyClick(arrival, Qt::Key_Return);
        QVERIFY(calendar->m_quickEditError->isVisible());
        QCOMPARE(arrival->text(), QStringLiteral("1730"));
        QVERIFY(!AttendanceStorage::hasArrivalRecord(date));
        QTest::keyClick(arrival, Qt::Key_Escape);
        QVERIFY(!arrival->isVisible());
        QVERIFY(!AttendanceStorage::hasArrivalRecord(date));
        QVERIFY(window.m_undoStack.isEmpty());

        QTest::mouseDClick(calendar, Qt::LeftButton, Qt::NoModifier, day);
        QSqlQuery query(QSqlDatabase::database("attendance-storage"));
        QVERIFY(query.exec("PRAGMA query_only=ON"));
        QTest::keyClick(arrival, Qt::Key_Return);
        QVERIFY(query.exec("PRAGMA query_only=OFF"));
        QVERIFY(arrival->isVisible());
        QVERIFY(calendar->m_quickEditError->isVisible());
        QVERIFY(window.m_undoStack.isEmpty());

        QTest::keyClick(arrival, Qt::Key_Return);
        QVERIFY(!arrival->isVisible());
        QVERIFY(AttendanceStorage::hasArrivalRecord(date));
        const auto saved = AttendanceStorage::loadRecord(date);
        QCOMPARE(saved.arrivalTime, schedule.workStartTime);
        QCOMPARE(saved.departureTime, schedule.workEndTime);
        QCOMPARE(window.m_undoStack.size(), 1);
        mode->setChecked(false);
    }
    void quickEditHighlightsOnlyMonthView() {
        CustomCalendarWidget calendar(nullptr, [] { return QDate(2026, 10, 1); });
        calendar.resize(720, 480);
        calendar.show();
        const QPoint header(2, 2);
        const QPoint body(2, calendar.weekHeaderRect().bottom() + 5);
        const QDate emptyDate(2026, 10, 8);
        const QRect departure = calendar.departureTimeRect(emptyDate);
        const QPoint field(departure.left() + 4, departure.center().y());

        for (const bool nightMode : {false, true}) {
            AppTheme::setNightMode(nightMode);
            const QColor surface = AppTheme::color(AppTheme::Color::Surface);
            const QColor accentSurface = AppTheme::color(AppTheme::Color::AccentSurface);
            const auto pixel = [&calendar](const QPoint& point) {
                const auto image = calendar.grab().toImage();
                return image.pixelColor(point * image.devicePixelRatio());
            };
            QCOMPARE(pixel(header), surface);
            calendar.setQuickEditEnabled(true);
            QCOMPARE(pixel(header), AppTheme::color(AppTheme::Color::AccentHover));
            QCOMPARE(pixel(body), accentSurface);
            QCOMPARE(pixel(field), accentSurface);

            calendar.updateHoveredDate(departure.center());
            QCOMPARE(pixel(field), surface);

            calendar.setYearOverviewVisible(true);
            QCOMPARE(pixel(header), surface);
            QCOMPARE(pixel(body), surface);
            calendar.setYearOverviewVisible(false);
            QCOMPARE(pixel(body), accentSurface);
            calendar.setQuickEditEnabled(false);
            QCOMPARE(pixel(header), surface);
            QCOMPARE(pixel(body), surface);
        }
    }
    void quickEditToolbarSwitchShowsState() {
        auto* mode = m_window->findChild<QPushButton*>(QStringLiteral("quickEditButton"));
        QVERIFY(mode);
        QVERIFY(mode->isCheckable());
        mode->setChecked(false);
        const auto thumbPixel = [mode](int x) {
            const auto image = mode->icon().pixmap(mode->iconSize()).toImage();
            return image.pixelColor(x * image.width() / mode->iconSize().width(), image.height() / 2);
        };
        for (const bool nightMode : {false, true}) {
            AppTheme::setNightMode(nightMode);
            QCOMPARE(thumbPixel(13), QColor(Qt::white));
            QCOMPARE(thumbPixel(27), AppTheme::color(AppTheme::Color::Border));
            mode->setFocus();
            QTest::keyClick(mode, Qt::Key_Space);
            QVERIFY(mode->isChecked());
            QCOMPARE(thumbPixel(13), AppTheme::color(AppTheme::Color::Today));
            QCOMPARE(thumbPixel(27), QColor(Qt::white));
            mode->setAttribute(Qt::WA_UnderMouse, false);
            const auto image = mode->grab().toImage();
            const auto pixel = [&image](int x) {
                return image.pixelColor(qRound(x * image.devicePixelRatio()), image.height() / 2);
            };
            QCOMPARE(pixel(5).alpha(), 0);
            QCOMPARE(pixel(mode->width() - 31), AppTheme::color(AppTheme::Color::Today));
            QTest::keyClick(mode, Qt::Key_Space);
            QVERIFY(!mode->isChecked());
        }
    }
    void calendarFitsWindowSizes_data() {
        QTest::addColumn<QSize>("windowSize");
        QTest::newRow("minimum") << QSize(1120,720);
        QTest::newRow("default") << QSize(1182,800);
        QTest::newRow("wide") << QSize(1920,720);
        QTest::newRow("tall") << QSize(1182,1040);
        QTest::newRow("large") << QSize(1920,1040);
    }
    void calendarFitsWindowSizes() {
        QFETCH(QSize, windowSize);
        auto& window = *m_window;
        window.showNormal();
        window.resize(windowSize);
        auto* calendar = window.m_calendar;
        calendar->setCurrentPage(2026,10);
        auto schedule = AttendanceStorage::loadWorkSchedule();
        schedule.showMealAllowanceMarker = true;
        AttendanceStorage::saveWorkSchedule(schedule);
        for (int day = 8; day <= 31; ++day) {
            const QDate date(2026,10,day);
            if (date.dayOfWeek() == Qt::Sunday || date == QDate(2026,10,17) || date == QDate(2026,10,24)) continue;
            AttendanceRecord record;
            record.arrivalTime = QTime(8,48);
            record.departureTime = QTime(day % 7 == 0 ? 18 : 21,11);
            record.needAverageCal = date.dayOfWeek() != Qt::Saturday;
            record.hasCustomSchedule = day == 13;
            record.note = day == 9 ? QStringLiteral("测试备注") : QStringLiteral("");
            AttendanceStorage::saveRecord(date,record);
        }
        window.refreshMonthlyView();
        QTest::qWait(150);
        QWidget* workspace = calendar->parentWidget();
        QVERIFY(workspace->rect().contains(calendar->geometry()));
        QVERIFY(calendar->width() <= 1400 && calendar->height() <= 800);
        QVERIFY(qAbs(calendar->geometry().center().x() - workspace->rect().center().x()) <= 1);
        QVERIFY(qAbs(calendar->geometry().center().y() - workspace->rect().center().y()) <= 1);
        QVERIFY(calendar->cellRect(0,0).height() >= 74);
        auto* toolbar = window.findChild<QWidget*>("attendanceToolbar");
        QVERIFY(toolbar);
        for (auto* button : toolbar->findChildren<QPushButton*>()) {
            if (button->isVisible()) QVERIFY(toolbar->rect().contains(button->geometry()));
        }
        QVERIFY(window.m_statsLabel->width() >= window.m_statsLabel->fontMetrics()
            .horizontalAdvance(window.m_statsLabel->text()) + 26);
        const QDate selected(2026,10,9);
        const int index = calendar->firstVisibleDate().daysTo(selected);
        const QRect cell = calendar->cellRect(index / 7,index % 7);
        QCOMPARE(calendar->dateAt(cell.center()), selected);
        QTest::mouseClick(calendar,Qt::LeftButton,Qt::NoModifier,cell.center());
        QCOMPARE(calendar->selectedDates(), QList<QDate>{selected});
        // Resize must preserve hit testing for both the month and year views.
        calendar->setYearOverviewVisible(true);
        QTest::mouseClick(calendar,Qt::LeftButton,Qt::NoModifier,calendar->monthPreviewRect(10).center());
        QVERIFY(!calendar->isYearOverviewVisible());
        QCOMPARE(calendar->monthShown(),10);
        calendar->clearSelection();
        const auto capture = qEnvironmentVariable("ATTENDANCE_WINDOW_LAYOUT_CAPTURE");
        if (!capture.isEmpty()) window.grab().save(capture + "-" + QTest::currentDataTag() + ".png");
        const QDate otherMonth = QDate::currentDate().addMonths(1);
        calendar->setCurrentPage(otherMonth.year(), otherMonth.month());
        MonthlyAttendanceSnapshot snapshot;
        snapshot.workDays = 18;
        snapshot.totalOvertimeMinutes = 2665;
        snapshot.mealAllowanceCount = 15;
        window.updateMonthlyStatistics(snapshot);
        QTest::qWait(30);
        QVERIFY(window.m_showCurrentMonthButton->isVisible());
        for (auto* button : toolbar->findChildren<QPushButton*>()) {
            if (button->isVisible()) QVERIFY(toolbar->rect().contains(button->geometry()));
        }
        QVERIFY(window.m_statsLabel->width() >= window.m_statsLabel->fontMetrics()
            .horizontalAdvance(window.m_statsLabel->text()) + 26);
        calendar->setCurrentPage(2026,10);
        window.resize(1182,800);
    }
    void maximizedCalendarStaysWithinContentLimits() {
        auto& window = *m_window;
        window.showMaximized();
        QTRY_VERIFY(window.isMaximized());
        QTest::qWait(100);
        auto* calendar = window.m_calendar;
        QVERIFY(calendar->width() <= 1400 && calendar->height() <= 800);
        QVERIFY(calendar->parentWidget()->rect().contains(calendar->geometry()));
        const auto capture = qEnvironmentVariable("ATTENDANCE_WINDOW_LAYOUT_CAPTURE");
        if (!capture.isEmpty()) window.grab().save(capture + "-maximized.png");
        window.showNormal();
        window.resize(1182,800);
    }
    void todayDateHasSolidBlueCircle_data() {
        QTest::addColumn<QDate>("today");
        QTest::addColumn<int>("state");
        QTest::addColumn<QSize>("calendarSize");
        for (const int day : {1, 10, 31}) {
            for (int state = 0; state < 4; ++state) {
                for (const QSize size : {QSize(1008, 680), QSize(1008, 600), QSize(616, 440), QSize(1400,800)}) {
                    QTest::newRow(qPrintable(QString("day%1-state%2-height%3").arg(day).arg(state).arg(size.height())))
                        << QDate(2026,10,day) << state << size;
                }
            }
        }
    }
    void todayDateHasSolidBlueCircle() {
        QFETCH(QDate, today);
        QFETCH(int, state);
        QFETCH(QSize, calendarSize);
        CustomCalendarWidget calendar(nullptr, [today] { return today; });
        calendar.setAttribute(Qt::WA_DontShowOnScreen);
        calendar.resize(calendarSize);
        if (state > 0) {
            calendar.setCustomData(today, {{"arrivalTime", "09:00"}, {"departureTime", "21:00"},
                {"hasNote", true}, {"note", "note"}, {"hasCustomSchedule", true}, {"hasMealAllowance", true}});
            QTextCharFormat format;
            format.setBackground(QColor(144, 238, 144));
            calendar.setDateTextFormat(today, format);
        }
        if (state == 2) calendar.setSelectedDates({today});
        calendar.show();
        const int index = calendar.firstVisibleDate().daysTo(today);
        const QRect cell = calendar.cellRect(index / 7, index % 7);
        if (state == 3) {
            QMouseEvent hover(QEvent::MouseMove, cell.center(), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(&calendar, &hover);
            QCOMPARE(calendar.m_hoveredDate, today);
        }
        const QImage image = calendar.grab().toImage();
        if (today.day() == 10 && state == 1) {
            const auto capture = qEnvironmentVariable("ATTENDANCE_CALENDAR_CAPTURE");
            if (!capture.isEmpty()) {
                const auto scale = image.devicePixelRatio();
                image.copy(QRect(qRound(cell.left() * scale), qRound(cell.top() * scale),
                    qRound(cell.width() * scale), qRound(cell.height() * scale))).save(
                        capture + QString("-h%1.png").arg(calendarSize.height()));
                image.save(capture + QString("-calendar-h%1.png").arg(calendarSize.height()));
            }
        }
        const auto bluePixels = [&image](const QRect& area) {
            int count = 0;
            const qreal scale = image.devicePixelRatio();
            for (int y = qRound(area.top() * scale); y < qRound((area.bottom() + 1) * scale); ++y) {
                for (int x = qRound(area.left() * scale); x < qRound((area.right() + 1) * scale); ++x) {
                    if (image.pixelColor(x,y).rgb() == QColor("#1769aa").rgb()) ++count;
                }
            }
            return count;
        };
        const QRect dateArea(cell.left() + 4, cell.top() + 4, 44, 44);
        QVERIFY2(bluePixels(dateArea) >= 100, "Today's date must have a filled blue circular background");
        const auto pixel = [&image](QPoint position) {
            const auto scale = image.devicePixelRatio();
            return image.pixelColor(qRound(position.x() * scale), qRound(position.y() * scale));
        };
        const auto colorBounds = [&pixel, &cell](const QColor& color, const QRect& area) {
            QRect bounds;
            for (int y = area.top(); y <= area.bottom(); ++y) {
                for (int x = area.left(); x <= area.right(); ++x) {
                    const QColor rendered = pixel(cell.topLeft() + QPoint(x,y));
                    if (rendered.rgb() == color.rgb()) {
                        bounds = bounds.united(QRect(x,y,1,1));
                    }
                }
            }
            return bounds;
        };
        const QRect circle = colorBounds(QColor("#1769aa"), QRect(4,4,44,44));
        QVERIFY2(circle.left() >= 10 && circle.top() >= 10, "Date circle needs breathing room inside the card border");
        // Fractional DPI sampling and white number strokes can hide a rim pixel.
        QVERIFY2(qAbs(circle.width() - circle.height()) <= 2,
            qPrintable(QString("Rendered circle bounds: %1 x %2").arg(circle.width()).arg(circle.height())));
        QVERIFY(circle.width() >= 18 && circle.width() <= 28);
        QCOMPARE(pixel(cell.topLeft() + QPoint(circle.center().x(), circle.top() + 1)).rgb(), QColor("#1769aa").rgb());
        QVERIFY(pixel(cell.topLeft() + circle.topLeft()).rgb() != QColor("#1769aa").rgb());
        int whiteTextPixels = 0;
        const qreal scale = image.devicePixelRatio();
        const QRect numberArea = circle.adjusted(3,3,-3,-3).translated(cell.topLeft());
        const QPointF center = cell.topLeft() + circle.center();
        const qreal radius = circle.width() / 2.0 - 2;
        // Sample physical pixels so fractional scaling cannot skip a thin stem.
        for (int y = qRound(numberArea.top() * scale); y < qRound((numberArea.bottom() + 1) * scale); ++y) {
            for (int x = qRound(numberArea.left() * scale); x < qRound((numberArea.right() + 1) * scale); ++x) {
                const qreal dx = (x + 0.5) / scale - center.x();
                const qreal dy = (y + 0.5) / scale - center.y();
                if (dx * dx + dy * dy > radius * radius) continue;
                const QColor ink = image.pixelColor(x,y);
                if (ink.red() >= 245 && ink.green() >= 245 && ink.blue() >= 245) ++whiteTextPixels;
            }
        }
        QVERIFY2(whiteTextPixels >= 3, "Today's number must remain white over its blue circle");
        if (state > 0) {
            const QRect footer(0, cell.height() / 2, cell.width(), cell.height() - cell.height() / 2);
            const QRect meal = colorBounds(QColor("#fff0dc"), footer);
            const QRect schedule = colorBounds(QColor("#eee8f7"), footer);
            const QRect note = colorBounds(QColor("#c98a30"), QRect(cell.width() / 2, 0,
                cell.width() - cell.width() / 2, cell.height() / 2));
            QVERIFY(!meal.isEmpty() && !schedule.isEmpty() && !note.isEmpty());
            int mealInkPixels = 0;
            for (int y = meal.top(); y <= meal.bottom(); ++y) {
                for (int x = meal.left(); x <= meal.right(); ++x) {
                    const QColor ink = pixel(cell.topLeft() + QPoint(x,y));
                    if (ink.red() < 215 && ink.green() < 160 && ink.blue() < 110) ++mealInkPixels;
                }
            }
            QVERIFY2(mealInkPixels >= 12, "Meal marker must render readable Chinese strokes inside its badge");
            // ClearType changes individual text pixel colors. Find the two ink
            // rows instead of relying on exact foreground RGB values.
            QList<QRect> timeLines;
            for (int y = 8; y < cell.height() - 8; ++y) {
                QRect rowInk;
                for (int x = 8; x < cell.width() - 8; ++x) {
                    const QPoint point(x,y);
                    if (circle.adjusted(-2,-2,2,2).contains(point)
                        || meal.adjusted(-2,-2,2,2).contains(point)
                        || schedule.adjusted(-2,-2,2,2).contains(point)
                        || note.adjusted(-2,-2,2,2).contains(point)) continue;
                    const QColor ink = pixel(cell.topLeft() + point);
                    if (ink.red() < 160 && ink.green() < 180 && ink.blue() < 180) {
                        rowInk = rowInk.united(QRect(point,QSize(1,1)));
                    }
                }
                if (!rowInk.isEmpty()) {
                    if (timeLines.isEmpty() || rowInk.top() > timeLines.last().bottom() + 2)
                        timeLines.append(rowInk);
                    else timeLines.last() = timeLines.last().united(rowInk);
                }
            }
            QCOMPARE(timeLines.size(), 2);
            const QRect arrival = timeLines[0];
            const QRect departure = timeLines[1];
            QVERIFY(arrival.width() >= 18 && departure.width() >= 18);
            QVERIFY(arrival.bottom() < departure.top());
            QVERIFY(!circle.intersects(arrival) && !circle.intersects(departure));
            QVERIFY(departure.bottom() < meal.top() && departure.bottom() < schedule.top());
            QVERIFY(!note.intersects(arrival) && !note.intersects(departure));
            QVERIFY(meal.left() >= 10 && cell.height() - meal.bottom() >= 10);
            QVERIFY(cell.width() - schedule.right() >= 10 && cell.height() - schedule.bottom() >= 10);
        }
        const int nextIndex = index + 1;
        const QRect nextCell = calendar.cellRect(nextIndex / 7, nextIndex % 7);
        QCOMPARE(bluePixels(QRect(nextCell.left() + 4, nextCell.top() + 4, 44, 44)), 0);
    }
    void cleanupTestCase() {
        m_window->close();
        QTest::qWait(300);
        delete m_window;
        m_window = nullptr;
        AppTheme::setNightMode(false);
        if (m_originalTheme.isValid())
            QSettings().setValue(QStringLiteral("appearance/theme"), m_originalTheme);
        else
            QSettings().remove(QStringLiteral("appearance/theme"));
        if (m_originalQuickEdit.isValid())
            QSettings().setValue(QStringLiteral("calendar/quickEdit"), m_originalQuickEdit);
        else
            QSettings().remove(QStringLiteral("calendar/quickEdit"));
    }
};
int main(int argc, char** argv)
{
    ScreenLayout::enableHighDpiSupport();
    QApplication app(argc, argv);
    LegacyUiTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "LegacyUiTests.moc"
