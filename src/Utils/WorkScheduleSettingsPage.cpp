#include "WorkScheduleSettingsPage.h"
#include "AppTheme.h"
#include "TimeInputEdit.h"
#include <ElaScrollArea.h>
#include <QSignalBlocker>

#include <ElaGroupBox.h>
#include <ElaIcon.h>
#include <ElaLineEdit.h>
#include <ElaPushButton.h>
#include <ElaText.h>
#include <ElaToggleSwitch.h>
#include <ElaTheme.h>

#include <QGridLayout>
#include <QAbstractSpinBox>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QAbstractSocket>
#include <QHostAddress>
#include <QIntValidator>
#include <QLabel>
#include <QMessageBox>
#include <QStyle>
#include <QTimeEdit>
#include <QVBoxLayout>

namespace {
QLabel* createFieldLabel(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    AppTheme::bindStyleSheet(label, QStringLiteral("color: ${secondaryText}; background: transparent;"));
    return label;
}

QLabel* createSectionLabel(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    AppTheme::bindStyleSheet(label, QStringLiteral("color: ${text}; background: transparent; font-weight: 600;"));
    return label;
}

void configureActionButton(ElaPushButton* button, int width = 112) {
    button->setAutoWidth(false);
    button->setFixedSize(width, 36);
    button->setBorderRadius(6);
    button->setCursor(Qt::PointingHandCursor);
}
}

WorkScheduleSettingsPage::WorkScheduleSettingsPage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("workScheduleSettingsPage"));
    setMinimumSize(840, 560);
    AppTheme::bindStyleSheet(this, QStringLiteral(
        "QWidget#workScheduleSettingsPage { background: ${window}; }"
        "QTimeEdit { min-height: 32px; color: ${text}; background: ${surface};"
        " border: 1px solid ${border}; border-radius: 5px; padding: 0 9px; }"
        "QTimeEdit:hover { border-color: ${hoverBorder}; }"
        "QTimeEdit:focus { border: 1px solid ${selectionBorder}; }"
        "ElaLineEdit { color: ${text}; background: ${surface}; border: 1px solid ${border};"
        " border-radius: 5px; padding: 0 9px; }"
        "ElaLineEdit:hover { border-color: ${hoverBorder}; }"
        "ElaLineEdit:focus { border: 1px solid ${selectionBorder}; }"
        "QTimeEdit[hasPendingChange=\"true\"] { color: ${warning}; background: ${warningSurface};"
        " border: 1px solid ${warningBorder}; }"
        "QTimeEdit[hasPendingChange=\"true\"]:focus { border-color: ${warningBorder}; }"
        "ElaLineEdit[hasPendingChange=\"true\"] { color: ${warning}; background: ${warningSurface};"
        " border: 1px solid ${warningBorder}; }"
        "ElaLineEdit[hasPendingChange=\"true\"]:focus { border-color: ${warningBorder}; }"
        "QTimeEdit:disabled { color: ${disabledText}; background: ${disabledSurface}; border-color: ${border}; }"));

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(36, 28, 36, 28);
    mainLayout->setSpacing(18);

    auto* headerLayout = new QHBoxLayout();
    headerLayout->setSpacing(12);
    auto* titleLayout = new QVBoxLayout();
    titleLayout->setSpacing(4);
    auto* title = new ElaText(QStringLiteral("设置"), 23, this);
    AppTheme::bindStyleSheet(title, QStringLiteral("color: ${text}; background: transparent; font-weight: 600;"));
    auto* subtitle = new QLabel(QStringLiteral("工作制度与数据管理"), this);
    AppTheme::bindStyleSheet(subtitle, QStringLiteral("color: ${mutedText}; background: transparent;"));
    titleLayout->addWidget(title);
    titleLayout->addWidget(subtitle);
    headerLayout->addLayout(titleLayout);
    m_pendingChangesLabel = new QLabel(QStringLiteral("未保存修改"), this);
    AppTheme::bindStyleSheet(m_pendingChangesLabel,
        QStringLiteral("color: ${warning}; background: transparent; padding-left: 6px;"));
    m_pendingChangesLabel->hide();
    headerLayout->addWidget(m_pendingChangesLabel);
    headerLayout->addStretch();

    m_saveButton = new ElaPushButton(QStringLiteral("保存设置"), this);
    configureActionButton(m_saveButton);
    m_saveButton->setLightDefaultColor(QColor(QStringLiteral("#1769aa")));
    m_saveButton->setLightHoverColor(QColor(QStringLiteral("#0f5c9b")));
    m_saveButton->setLightTextColor(Qt::white);
    m_saveButton->setDarkDefaultColor(QColor(QStringLiteral("#327db8")));
    m_saveButton->setDarkHoverColor(QColor(QStringLiteral("#3f8dcc")));
    m_saveButton->setDarkTextColor(Qt::white);
    connect(m_saveButton, &ElaPushButton::clicked, this, &WorkScheduleSettingsPage::saveWorkSchedule);

    auto* aboutButton = new ElaPushButton(QStringLiteral("关于"), this);
    const auto updateAboutIcon = [aboutButton] {
        aboutButton->setIcon(ElaIcon::getInstance()->getElaIcon(ElaIconType::CircleInfo, 15,
            AppTheme::color(AppTheme::Color::SecondaryText)));
    };
    updateAboutIcon();
    connect(eTheme, &ElaTheme::themeModeChanged, aboutButton, updateAboutIcon);
    aboutButton->setIconSize(QSize(15, 15));
    configureActionButton(aboutButton, 86);
    AppTheme::bindStyleSheet(aboutButton, QStringLiteral(
        "QPushButton { color: ${secondaryText}; background: ${surface}; border: 1px solid ${border};"
        " border-radius: 5px; padding: 0 12px; }"
        "QPushButton:hover { color: ${accent}; background: ${hoverSurface}; border-color: ${hoverBorder}; }"));
    connect(aboutButton, &ElaPushButton::clicked, this, &WorkScheduleSettingsPage::aboutRequested);
    m_syncButton = new ElaPushButton(QStringLiteral("多设备同步"), this);
    m_syncButton->setObjectName("syncButton");
    configureActionButton(m_syncButton, 126);
    connect(m_syncButton, &ElaPushButton::clicked, this, &WorkScheduleSettingsPage::syncRequested);
    headerLayout->addWidget(m_syncButton);
    headerLayout->addWidget(aboutButton);
    headerLayout->addWidget(m_saveButton);
    mainLayout->addLayout(headerLayout);

    auto* settingsPanel = new QWidget(this);
    settingsPanel->setObjectName(QStringLiteral("settingsPanel"));
    settingsPanel->setStyleSheet(QStringLiteral("QWidget#settingsPanel { background: transparent; }"));
    auto* panelLayout = new QHBoxLayout(settingsPanel);
    panelLayout->setContentsMargins(0, 0, 0, 0);
    panelLayout->setSpacing(20);
    auto* scheduleLayout = new QVBoxLayout();
    auto* dataLayout = new QVBoxLayout();
    scheduleLayout->setSpacing(16);
    dataLayout->setSpacing(16);
    panelLayout->addLayout(scheduleLayout, 1);
    panelLayout->addLayout(dataLayout, 1);

    auto* appearanceGroup = new ElaGroupBox(QStringLiteral("外观"), settingsPanel);
    auto* appearanceLayout = new QGridLayout(appearanceGroup);
    appearanceLayout->setContentsMargins(20, 22, 20, 20);
    appearanceLayout->setHorizontalSpacing(12);
    appearanceLayout->setVerticalSpacing(10);
    auto* nightModeToggle = new ElaToggleSwitch(appearanceGroup);
    nightModeToggle->setObjectName(QStringLiteral("nightModeToggle"));
    nightModeToggle->setToolTip(QStringLiteral("立即切换主题，并在下次启动时保留"));
    nightModeToggle->setIsToggled(AppTheme::isNightMode());
    appearanceLayout->addWidget(createSectionLabel(QStringLiteral("夜间主题"), appearanceGroup), 0, 0);
    appearanceLayout->addWidget(nightModeToggle, 0, 1, Qt::AlignRight);
    auto* appearanceHint = createFieldLabel(QStringLiteral("立即生效，自动保存主题选择"), appearanceGroup);
    appearanceLayout->addWidget(appearanceHint, 1, 0, 1, 2);
    appearanceLayout->setColumnStretch(0, 1);
    dataLayout->addWidget(appearanceGroup);
    connect(nightModeToggle, &ElaToggleSwitch::toggled, this, &AppTheme::setNightMode);
    connect(eTheme, &ElaTheme::themeModeChanged, nightModeToggle, [nightModeToggle] {
        const QSignalBlocker blocker(nightModeToggle);
        nightModeToggle->setIsToggled(AppTheme::isNightMode());
    });

    auto* workGroup = new ElaGroupBox(QStringLiteral("标准工作时间"), settingsPanel);
    AppTheme::bindStyleSheet(workGroup, QStringLiteral(
        "ElaGroupBox { background: ${surface}; border: 1px solid ${border}; border-radius: 8px;"
        " margin-top: 10px; padding-top: 6px; }"
        "ElaGroupBox::title { subcontrol-origin: margin; left: 16px; padding: 0 5px; color: ${text}; font-weight: 600; }"));
    AppTheme::bindStyleSheet(appearanceGroup, workGroup);
    auto* workLayout = new QGridLayout(workGroup);
    workLayout->setContentsMargins(20, 22, 20, 20);
    workLayout->setHorizontalSpacing(12);
    workLayout->setVerticalSpacing(10);
    m_workStartTimeEdit = createTimeEdit();
    m_workEndTimeEdit = createTimeEdit();
    workLayout->addWidget(createFieldLabel(QStringLiteral("上班"), workGroup), 0, 0);
    workLayout->addWidget(m_workStartTimeEdit, 1, 0, Qt::AlignLeft);
    workLayout->addWidget(createFieldLabel(QStringLiteral("下班"), workGroup), 0, 1);
    workLayout->addWidget(m_workEndTimeEdit, 1, 1, Qt::AlignLeft);
    workLayout->setColumnStretch(0, 1);
    workLayout->setColumnStretch(1, 1);
    scheduleLayout->addWidget(workGroup);

    auto* breakGroup = new ElaGroupBox(QStringLiteral("休息时间"), settingsPanel);
    AppTheme::bindStyleSheet(breakGroup, workGroup);
    auto* breakLayout = new QGridLayout(breakGroup);
    breakLayout->setContentsMargins(20, 22, 20, 20);
    breakLayout->setHorizontalSpacing(10);
    breakLayout->setVerticalSpacing(12);

    m_lunchBreakEnabledCheckBox = new ElaToggleSwitch(breakGroup);
    m_lunchBreakEnabledCheckBox->setToolTip(QStringLiteral("启用午休"));
    m_lunchBreakStartEdit = createTimeEdit();
    m_lunchBreakEndEdit = createTimeEdit();
    breakLayout->addWidget(createSectionLabel(QStringLiteral("午休"), breakGroup), 0, 0, 1, 3);
    breakLayout->addWidget(m_lunchBreakEnabledCheckBox, 0, 3, Qt::AlignRight);
    breakLayout->addWidget(createFieldLabel(QStringLiteral("开始"), breakGroup), 1, 0);
    breakLayout->addWidget(m_lunchBreakStartEdit, 1, 1, Qt::AlignLeft);
    breakLayout->addWidget(createFieldLabel(QStringLiteral("结束"), breakGroup), 1, 2);
    breakLayout->addWidget(m_lunchBreakEndEdit, 1, 3, Qt::AlignLeft);

    m_dinnerBreakEnabledCheckBox = new ElaToggleSwitch(breakGroup);
    m_dinnerBreakEnabledCheckBox->setToolTip(QStringLiteral("启用晚餐休息"));
    m_dinnerBreakStartEdit = createTimeEdit();
    m_dinnerBreakEndEdit = createTimeEdit();
    breakLayout->addWidget(createSectionLabel(QStringLiteral("晚餐"), breakGroup), 2, 0, 1, 3);
    breakLayout->addWidget(m_dinnerBreakEnabledCheckBox, 2, 3, Qt::AlignRight);
    breakLayout->addWidget(createFieldLabel(QStringLiteral("开始"), breakGroup), 3, 0);
    breakLayout->addWidget(m_dinnerBreakStartEdit, 3, 1, Qt::AlignLeft);
    breakLayout->addWidget(createFieldLabel(QStringLiteral("结束"), breakGroup), 3, 2);
    breakLayout->addWidget(m_dinnerBreakEndEdit, 3, 3, Qt::AlignLeft);
    breakLayout->setColumnStretch(1, 1);
    breakLayout->setColumnStretch(3, 1);
    scheduleLayout->addWidget(breakGroup);

    auto* mealAllowanceGroup = new ElaGroupBox(QStringLiteral("餐补统计"), settingsPanel);
    AppTheme::bindStyleSheet(mealAllowanceGroup, workGroup);
    auto* mealAllowanceLayout = new QGridLayout(mealAllowanceGroup);
    mealAllowanceLayout->setContentsMargins(20, 22, 20, 20);
    mealAllowanceLayout->setHorizontalSpacing(12);
    mealAllowanceLayout->setVerticalSpacing(14);
    m_mealAllowanceTimeEdit = createTimeEdit();
    m_showMealAllowanceMarkerCheckBox = new ElaToggleSwitch(mealAllowanceGroup);
    m_showMealAllowanceMarkerCheckBox->setToolTip(QStringLiteral("在日历中显示餐补标志"));
    mealAllowanceLayout->addWidget(createFieldLabel(QStringLiteral("餐补起算"), mealAllowanceGroup), 0, 0);
    mealAllowanceLayout->addWidget(m_mealAllowanceTimeEdit, 0, 1, Qt::AlignLeft);
    mealAllowanceLayout->addWidget(createFieldLabel(QStringLiteral("在日历中显示餐补标志"), mealAllowanceGroup), 1, 0, 1, 2);
    mealAllowanceLayout->addWidget(m_showMealAllowanceMarkerCheckBox, 1, 2, Qt::AlignRight);
    mealAllowanceLayout->setColumnStretch(1, 1);
    scheduleLayout->addWidget(mealAllowanceGroup);
    scheduleLayout->addStretch();

#ifdef Q_OS_MACOS
    auto* updateGroup = new ElaGroupBox(QStringLiteral("备份服务"), settingsPanel);
#else
    auto* updateGroup = new ElaGroupBox(QStringLiteral("更新服务"), settingsPanel);
#endif
    AppTheme::bindStyleSheet(updateGroup, workGroup);
    auto* updateLayout = new QGridLayout(updateGroup);
    updateLayout->setContentsMargins(20, 22, 20, 20);
    updateLayout->setHorizontalSpacing(12);
    updateLayout->setVerticalSpacing(10);
    m_updateServerHostEdit = new ElaLineEdit(updateGroup);
    m_updateServerHostEdit->setPlaceholderText(QStringLiteral("例如 192.168.3.35"));
    m_updateServerHostEdit->setMinimumWidth(160);
    m_updateServerHostEdit->setFixedHeight(34);
    m_updateServerPortEdit = new ElaLineEdit(updateGroup);
    m_updateServerPortEdit->setValidator(new QIntValidator(1, 65535, m_updateServerPortEdit));
    m_updateServerPortEdit->setFixedWidth(100);
    m_updateServerPortEdit->setFixedHeight(34);
    updateLayout->addWidget(createFieldLabel(QStringLiteral("服务器 IP"), updateGroup), 0, 0);
    updateLayout->addWidget(m_updateServerHostEdit, 1, 0);
    updateLayout->addWidget(createFieldLabel(QStringLiteral("端口"), updateGroup), 0, 1);
    updateLayout->addWidget(m_updateServerPortEdit, 1, 1);
#ifdef Q_OS_MACOS
    auto* serviceHint = new QLabel(QStringLiteral("用于上传和下载本机备份"), updateGroup);
#else
    auto* serviceHint = new QLabel(QStringLiteral("检查更新和本机备份共用此地址"), updateGroup);
#endif
    serviceHint->setWordWrap(true);
    AppTheme::bindStyleSheet(serviceHint, QStringLiteral("color: ${mutedText}; background: transparent;"));
    updateLayout->addWidget(serviceHint, 2, 0, 1, 2);
    updateLayout->setColumnStretch(0, 1);
    dataLayout->addWidget(updateGroup);

    auto* backupGroup = new ElaGroupBox(QStringLiteral("本机备份"), settingsPanel);
    AppTheme::bindStyleSheet(backupGroup, workGroup);
    auto* backupLayout = new QGridLayout(backupGroup);
    backupLayout->setContentsMargins(20, 22, 20, 20);
    backupLayout->setHorizontalSpacing(12);
    backupLayout->setVerticalSpacing(14);
    m_backupToggle = new ElaToggleSwitch(backupGroup);
    m_backupToggle->setToolTip(QStringLiteral("自动备份开关立即生效"));
    m_backupNowButton = new ElaPushButton(QStringLiteral("立即备份"), backupGroup);
    configureActionButton(m_backupNowButton);
    m_backupNowButton->setEnabled(false);
    auto* downloadButton = new ElaPushButton(QStringLiteral("下载备份"), backupGroup);
    configureActionButton(downloadButton);
    downloadButton->setObjectName(QStringLiteral("downloadBackupButton"));
    backupLayout->addWidget(createFieldLabel(QStringLiteral("自动备份"), backupGroup), 0, 0);
    backupLayout->addWidget(m_backupToggle, 0, 1, Qt::AlignRight);
    auto* explanation = new QLabel(QStringLiteral(
        "每天 00:00 备份全部记录，保留当天及前两天。\n"
        "开启后立即备份；错过零点将在下次启动补备份。\n"
        "仅可下载本机的备份。"), backupGroup);
    explanation->setWordWrap(true);
    AppTheme::bindStyleSheet(explanation, QStringLiteral("color: ${mutedText}; background: transparent;"));
    backupLayout->addWidget(explanation, 1, 0, 1, 2);
    auto* backupActions = new QHBoxLayout();
    backupActions->setSpacing(12);
    backupActions->addWidget(m_backupNowButton);
    backupActions->addWidget(downloadButton);
    backupActions->addStretch();
    backupLayout->addLayout(backupActions, 2, 0, 1, 2);
    m_backupStatusLabel = new QLabel(QStringLiteral("尚未备份"), backupGroup);
    m_backupStatusLabel->setWordWrap(true);
    m_backupStatusLabel->setTextFormat(Qt::PlainText);
    AppTheme::bindStyleSheet(m_backupStatusLabel, QStringLiteral(
        "color: ${secondaryText}; background: ${subtleSurface}; border-radius: 5px; padding: 9px 10px;"));
    backupLayout->addWidget(m_backupStatusLabel, 3, 0, 1, 2);
    backupLayout->setColumnStretch(0, 1);
    dataLayout->addWidget(backupGroup);
    dataLayout->addStretch();
    connect(m_backupToggle, &ElaToggleSwitch::toggled, this, [this](bool enabled) {
        m_backupNowButton->setEnabled(enabled);
        emit backupEnabledChanged(enabled);
    });
    connect(m_backupNowButton, &ElaPushButton::clicked, this, &WorkScheduleSettingsPage::backupNowRequested);
    connect(downloadButton, &ElaPushButton::clicked, this, &WorkScheduleSettingsPage::backupDownloadRequested);

    auto* scrollArea = new ElaScrollArea(this);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setWidget(settingsPanel);
    mainLayout->addWidget(scrollArea, 1);

    m_lunchBreakChangeEffect = new QGraphicsDropShadowEffect(m_lunchBreakEnabledCheckBox);
    m_lunchBreakChangeEffect->setBlurRadius(10);
    m_lunchBreakChangeEffect->setOffset(0, 0);
    m_lunchBreakChangeEffect->setColor(QColor(QStringLiteral("#e6ad55")));
    m_lunchBreakChangeEffect->setEnabled(false);
    m_lunchBreakEnabledCheckBox->setGraphicsEffect(m_lunchBreakChangeEffect);

    m_dinnerBreakChangeEffect = new QGraphicsDropShadowEffect(m_dinnerBreakEnabledCheckBox);
    m_dinnerBreakChangeEffect->setBlurRadius(10);
    m_dinnerBreakChangeEffect->setOffset(0, 0);
    m_dinnerBreakChangeEffect->setColor(QColor(QStringLiteral("#e6ad55")));
    m_dinnerBreakChangeEffect->setEnabled(false);
    m_dinnerBreakEnabledCheckBox->setGraphicsEffect(m_dinnerBreakChangeEffect);

    m_mealAllowanceMarkerChangeEffect =
        new QGraphicsDropShadowEffect(m_showMealAllowanceMarkerCheckBox);
    m_mealAllowanceMarkerChangeEffect->setBlurRadius(10);
    m_mealAllowanceMarkerChangeEffect->setOffset(0, 0);
    m_mealAllowanceMarkerChangeEffect->setColor(QColor(QStringLiteral("#e6ad55")));
    m_mealAllowanceMarkerChangeEffect->setEnabled(false);
    m_showMealAllowanceMarkerCheckBox->setGraphicsEffect(m_mealAllowanceMarkerChangeEffect);

    connect(m_lunchBreakEnabledCheckBox, &ElaToggleSwitch::toggled,
        this, &WorkScheduleSettingsPage::updateLunchBreakState);
    connect(m_dinnerBreakEnabledCheckBox, &ElaToggleSwitch::toggled,
        this, &WorkScheduleSettingsPage::updateDinnerBreakState);
    const auto updateChanges = [this] { updateChangeState(); };
    connect(m_workStartTimeEdit, &QTimeEdit::timeChanged, this, updateChanges);
    connect(m_workEndTimeEdit, &QTimeEdit::timeChanged, this, updateChanges);
    connect(m_lunchBreakStartEdit, &QTimeEdit::timeChanged, this, updateChanges);
    connect(m_lunchBreakEndEdit, &QTimeEdit::timeChanged, this, updateChanges);
    connect(m_dinnerBreakStartEdit, &QTimeEdit::timeChanged, this, updateChanges);
    connect(m_dinnerBreakEndEdit, &QTimeEdit::timeChanged, this, updateChanges);
    connect(m_mealAllowanceTimeEdit, &QTimeEdit::timeChanged, this, updateChanges);
    connect(m_lunchBreakEnabledCheckBox, &ElaToggleSwitch::toggled, this, updateChanges);
    connect(m_dinnerBreakEnabledCheckBox, &ElaToggleSwitch::toggled, this, updateChanges);
    connect(m_showMealAllowanceMarkerCheckBox, &ElaToggleSwitch::toggled, this, updateChanges);
    connect(m_updateServerHostEdit, &ElaLineEdit::textChanged, this, updateChanges);
    connect(m_updateServerPortEdit, &ElaLineEdit::textChanged, this, updateChanges);
}

void WorkScheduleSettingsPage::setWorkSchedule(const WorkSchedule& schedule)
{
    m_savedSchedule = schedule;
    m_workStartTimeEdit->setTime(schedule.workStartTime);
    m_workEndTimeEdit->setTime(schedule.workEndTime);
    m_lunchBreakEnabledCheckBox->setIsToggled(schedule.lunchBreakEnabled);
    m_lunchBreakStartEdit->setTime(schedule.lunchBreakStart);
    m_lunchBreakEndEdit->setTime(schedule.lunchBreakEnd);
    m_dinnerBreakEnabledCheckBox->setIsToggled(schedule.dinnerBreakEnabled);
    m_dinnerBreakStartEdit->setTime(schedule.dinnerBreakStart);
    m_dinnerBreakEndEdit->setTime(schedule.dinnerBreakEnd);
    m_mealAllowanceTimeEdit->setTime(schedule.mealAllowanceTime);
    m_showMealAllowanceMarkerCheckBox->setIsToggled(schedule.showMealAllowanceMarker);
    updateLunchBreakState(schedule.lunchBreakEnabled);
    updateDinnerBreakState(schedule.dinnerBreakEnabled);
    updateChangeState();
}

void WorkScheduleSettingsPage::setUpdateServiceEndpoint(const QString& host, quint16 port)
{
    m_savedUpdateServerHost = host.trimmed();
    m_savedUpdateServerPort = port;
    m_updateServerHostEdit->setText(m_savedUpdateServerHost);
    m_updateServerPortEdit->setText(QString::number(m_savedUpdateServerPort));
    updateChangeState();
}

void WorkScheduleSettingsPage::updateLunchBreakState(bool enabled)
{
    m_lunchBreakStartEdit->setEnabled(enabled);
    m_lunchBreakEndEdit->setEnabled(enabled);
}

void WorkScheduleSettingsPage::setBackupEnabled(bool enabled)
{
    const QSignalBlocker blocker(m_backupToggle);
    m_backupToggle->setIsToggled(enabled);
    m_backupNowButton->setEnabled(enabled);
}

void WorkScheduleSettingsPage::setBackupStatus(const QString& text)
{
    m_backupStatusLabel->setText(text);
}

void WorkScheduleSettingsPage::updateDinnerBreakState(bool enabled)
{
    m_dinnerBreakStartEdit->setEnabled(enabled);
    m_dinnerBreakEndEdit->setEnabled(enabled);
}

void WorkScheduleSettingsPage::saveWorkSchedule()
{
    if (!hasValidTimeRange(m_workStartTimeEdit, m_workEndTimeEdit)
        || (m_lunchBreakEnabledCheckBox->getIsToggled()
            && !hasValidTimeRange(m_lunchBreakStartEdit, m_lunchBreakEndEdit))
        || (m_dinnerBreakEnabledCheckBox->getIsToggled()
            && !hasValidTimeRange(m_dinnerBreakStartEdit, m_dinnerBreakEndEdit))) {
        QMessageBox::warning(this, QStringLiteral("无法保存"),
            QStringLiteral("每个时间段的结束时间必须晚于开始时间。"));
        return;
    }

    QHostAddress serverAddress;
    const QString serverHost = m_updateServerHostEdit->text().trimmed();
    bool portValid = false;
    const uint portValue = m_updateServerPortEdit->text().toUInt(&portValid);
    if (!serverAddress.setAddress(serverHost)
        || serverAddress.protocol() != QAbstractSocket::IPv4Protocol
        || !portValid || portValue == 0 || portValue > 65535) {
        QMessageBox::warning(this, QStringLiteral("无法保存"),
#ifdef Q_OS_MACOS
            QStringLiteral("备份服务器需要填写有效的 IPv4 地址和端口。"));
#else
            QStringLiteral("更新服务器需要填写有效的 IPv4 地址和端口。"));
#endif
        return;
    }

    const WorkSchedule schedule = currentWorkSchedule();
    const QString normalizedServerHost = serverAddress.toString();
    const quint16 serverPort = static_cast<quint16>(portValue);
    emit workScheduleSaved(schedule);
    if (normalizedServerHost != m_savedUpdateServerHost || serverPort != m_savedUpdateServerPort) {
        emit updateServiceEndpointSaved(normalizedServerHost, serverPort);
    }
    m_savedSchedule = schedule;
    m_savedUpdateServerHost = normalizedServerHost;
    m_savedUpdateServerPort = serverPort;
    updateChangeState();
}

WorkSchedule WorkScheduleSettingsPage::currentWorkSchedule() const
{
    WorkSchedule schedule;
    schedule.workStartTime = m_workStartTimeEdit->time();
    schedule.workEndTime = m_workEndTimeEdit->time();
    schedule.lunchBreakEnabled = m_lunchBreakEnabledCheckBox->getIsToggled();
    schedule.lunchBreakStart = m_lunchBreakStartEdit->time();
    schedule.lunchBreakEnd = m_lunchBreakEndEdit->time();
    schedule.dinnerBreakEnabled = m_dinnerBreakEnabledCheckBox->getIsToggled();
    schedule.dinnerBreakStart = m_dinnerBreakStartEdit->time();
    schedule.dinnerBreakEnd = m_dinnerBreakEndEdit->time();
    schedule.mealAllowanceTime = m_mealAllowanceTimeEdit->time();
    schedule.showMealAllowanceMarker = m_showMealAllowanceMarkerCheckBox->getIsToggled();
    return schedule;
}

void WorkScheduleSettingsPage::updateChangeState()
{
    const WorkSchedule current = currentWorkSchedule();
    const bool hasChanges = current.workStartTime != m_savedSchedule.workStartTime
        || current.workEndTime != m_savedSchedule.workEndTime
        || current.lunchBreakEnabled != m_savedSchedule.lunchBreakEnabled
        || current.lunchBreakStart != m_savedSchedule.lunchBreakStart
        || current.lunchBreakEnd != m_savedSchedule.lunchBreakEnd
        || current.dinnerBreakEnabled != m_savedSchedule.dinnerBreakEnabled
        || current.dinnerBreakStart != m_savedSchedule.dinnerBreakStart
        || current.dinnerBreakEnd != m_savedSchedule.dinnerBreakEnd
        || current.mealAllowanceTime != m_savedSchedule.mealAllowanceTime
        || current.showMealAllowanceMarker != m_savedSchedule.showMealAllowanceMarker
        || m_updateServerHostEdit->text().trimmed() != m_savedUpdateServerHost
        || m_updateServerPortEdit->text().trimmed() != QString::number(m_savedUpdateServerPort);
    m_pendingChangesLabel->setVisible(hasChanges);
    m_saveButton->setEnabled(hasChanges);

    updateTimeEditChangeState(m_workStartTimeEdit, m_savedSchedule.workStartTime);
    updateTimeEditChangeState(m_workEndTimeEdit, m_savedSchedule.workEndTime);
    updateTimeEditChangeState(m_lunchBreakStartEdit, m_savedSchedule.lunchBreakStart);
    updateTimeEditChangeState(m_lunchBreakEndEdit, m_savedSchedule.lunchBreakEnd);
    updateTimeEditChangeState(m_dinnerBreakStartEdit, m_savedSchedule.dinnerBreakStart);
    updateTimeEditChangeState(m_dinnerBreakEndEdit, m_savedSchedule.dinnerBreakEnd);
    updateTimeEditChangeState(m_mealAllowanceTimeEdit, m_savedSchedule.mealAllowanceTime);
    updateLineEditChangeState(m_updateServerHostEdit, m_savedUpdateServerHost);
    updateLineEditChangeState(m_updateServerPortEdit, QString::number(m_savedUpdateServerPort));
    updateToggleChangeState(m_lunchBreakEnabledCheckBox, m_lunchBreakChangeEffect,
        current.lunchBreakEnabled != m_savedSchedule.lunchBreakEnabled,
        m_savedSchedule.lunchBreakEnabled, QStringLiteral("午休"));
    updateToggleChangeState(m_dinnerBreakEnabledCheckBox, m_dinnerBreakChangeEffect,
        current.dinnerBreakEnabled != m_savedSchedule.dinnerBreakEnabled,
        m_savedSchedule.dinnerBreakEnabled, QStringLiteral("晚餐休息"));
    updateToggleChangeState(m_showMealAllowanceMarkerCheckBox, m_mealAllowanceMarkerChangeEffect,
        current.showMealAllowanceMarker != m_savedSchedule.showMealAllowanceMarker,
        m_savedSchedule.showMealAllowanceMarker, QStringLiteral("餐补标志"));
}

void WorkScheduleSettingsPage::updateLineEditChangeState(ElaLineEdit* editor, const QString& originalValue)
{
    const bool changed = editor->text().trimmed() != originalValue;
    editor->setProperty("hasPendingChange", changed);
    editor->setToolTip(changed ? QStringLiteral("原设置：%1").arg(originalValue) : QString());
    editor->style()->unpolish(editor);
    editor->style()->polish(editor);
}

void WorkScheduleSettingsPage::updateTimeEditChangeState(QTimeEdit* editor, const QTime& originalTime)
{
    const bool changed = editor->time() != originalTime;
    editor->setProperty("hasPendingChange", changed);
    editor->setToolTip(changed
            ? QStringLiteral("原设置：%1").arg(originalTime.toString(QStringLiteral("HH:mm")))
            : QString());
    editor->style()->unpolish(editor);
    editor->style()->polish(editor);
}

void WorkScheduleSettingsPage::updateToggleChangeState(ElaToggleSwitch* toggle,
    QGraphicsDropShadowEffect* effect, bool changed, bool originalEnabled, const QString& label)
{
    effect->setEnabled(changed);
    toggle->setToolTip(changed
            ? QStringLiteral("%1已修改，原设置：%2").arg(label,
                  originalEnabled ? QStringLiteral("启用") : QStringLiteral("关闭"))
            : label);
}

QTimeEdit* WorkScheduleSettingsPage::createTimeEdit()
{
    auto* editor = new TimeInputEdit(this);
    editor->setDisplayFormat(QStringLiteral("HH:mm"));
    editor->setButtonSymbols(QAbstractSpinBox::NoButtons);
    editor->setMinimumWidth(104);
    editor->setMaximumWidth(160);
    editor->setFixedHeight(34);
    return editor;
}

bool WorkScheduleSettingsPage::hasValidTimeRange(const QTimeEdit* start, const QTimeEdit* end) const
{
    return start->time() < end->time();
}


bool WorkScheduleSettingsPage::hasPendingChanges() const
{
    return m_saveButton->isEnabled();
}

void WorkScheduleSettingsPage::setSyncStatus(const QString& text, bool conflict)
{
    m_syncButton->setText(conflict ? QStringLiteral("同步待处理") : QStringLiteral("多设备同步"));
    m_syncButton->setToolTip(text);
}
