#include "SyncDialog.h"
#include "SyncClient.h"
#include "Update/UpdateChecker.h"
#include "Utils/AppTheme.h"
#include <QDialog>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QVBoxLayout>

namespace {
QString describe(const QJsonValue& value)
{
    if (value.isNull()) return QStringLiteral("已删除");
    const auto obj = value.toObject();
    const auto flag = [&](const char* name) { return obj[name].toBool() ? QStringLiteral("是") : QStringLiteral("否"); };
    if (obj.contains("workStart")) {
        return QStringLiteral("工作 %1 – %2\n午休 %3\n晚休 %4\n餐补起算 %5\n显示餐补标志：%6")
            .arg(obj["workStart"].toString(), obj["workEnd"].toString(),
                obj["lunchBreakEnabled"].toBool() ? obj["lunchStart"].toString() + " – " + obj["lunchEnd"].toString() : QStringLiteral("关闭"),
                obj["dinnerBreakEnabled"].toBool() ? obj["dinnerStart"].toString() + " – " + obj["dinnerEnd"].toString() : QStringLiteral("关闭"),
                obj["mealAllowanceTime"].toString(), flag("showMealAllowanceMarker"));
    }
    const auto custom = obj["custom"].toString();
    return QStringLiteral("%1\n计入工作日：%2\n标准时段不计加班：%3\n单日作息：%4\n备注：%5")
        .arg(obj["arrival"].toString().isEmpty() ? QStringLiteral("仅备注")
                : obj["arrival"].toString() + " – " + obj["departure"].toString(),
            flag("average"), flag("exclude"), custom.isEmpty() ? QStringLiteral("默认") : custom, obj["note"].toString());
}
}

void showSyncDialog(QWidget* parent, SyncClient* client)
{
    QDialog dialog(parent);
    dialog.setObjectName("syncDialog");
    dialog.setWindowTitle(QStringLiteral("多设备同步"));
    dialog.setMinimumWidth(548);
    AppTheme::bindStyleSheet(&dialog, QStringLiteral(
        "QDialog#syncDialog { background: ${window}; } QLabel { color: ${text}; }"
        "QLineEdit,QPlainTextEdit { color: ${text}; background: ${surface}; padding: 7px;"
        "border: 1px solid ${border}; border-radius: 5px; }"
        "QPushButton { color: ${text}; background: ${surface}; border: 1px solid ${border};"
        "border-radius: 5px; padding: 7px 12px; } QPushButton:hover { background: ${hoverSurface}; }"
        "QPushButton:disabled { color: ${disabledText}; }"
        "QPushButton#primary { color: white; background: ${accent}; }"));
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(24, 22, 24, 22);
    layout->setSpacing(12);
    auto label = [&](const QString& text) {
        auto* l = new QLabel(text);
        l->setTextFormat(Qt::PlainText);
        l->setWordWrap(true);
        layout->addWidget(l);
        return l;
    };
    auto row = [&] {
        auto* line = new QHBoxLayout;
        layout->addLayout(line);
        return line;
    };
    auto button = [](QHBoxLayout* line, const QString& text) {
        auto* b = new QPushButton(text);
        b->setAutoDefault(false);
        line->addWidget(b);
        return b;
    };
    auto* title = label(QStringLiteral("同步考勤和工作制度"));
    title->setStyleSheet("font-size:18px; font-weight:600;");
    label(QStringLiteral("各设备保留本地数据。首次配对会合并历史记录，冲突由你选择。请先备份重要数据。"));
    auto* address = new QLineEdit;
    address->setObjectName("syncServer");
    address->setText(client->linked() ? client->endpoint().toString()
        : UpdateChecker::updateServiceBaseUrl());
    address->setPlaceholderText(QStringLiteral("同步服务器地址"));
    layout->addWidget(address);
    auto* pairing = row();
    auto* create = button(pairing, QStringLiteral("创建同步空间"));
    pairing->addStretch();
    auto* code = new QLineEdit;
    code->setObjectName("syncCode");
    code->setPlaceholderText(QStringLiteral("6 位配对码"));
    code->setFixedWidth(120);
    code->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9]{0,6}"), code));
    pairing->addWidget(code);
    auto* join = button(pairing, QStringLiteral("加入空间"));
    join->setObjectName("primary");
    join->setAccessibleName(QStringLiteral("加入空间"));
    auto* actions = row();
    auto* sync = button(actions, QStringLiteral("立即同步"));
    sync->setObjectName("primary");
    auto* invite = button(actions, QStringLiteral("添加设备"));
    auto* pause = button(actions, QStringLiteral("暂停同步"));
    actions->addStretch();
    auto* forget = button(actions, QStringLiteral("移除关联"));
    auto* status = label({});
    auto* channel = label({});
    auto* pin = label({});
    pin->setTextInteractionFlags(Qt::TextSelectableByMouse);
    pin->setStyleSheet("font-size:16px; font-weight:600;");
    pin->hide();
    QTimer expiration;
    expiration.setSingleShot(true);
    QObject::connect(&expiration, &QTimer::timeout, pin, &QLabel::hide);
    QObject::connect(client, &SyncClient::invitation, &dialog, [&](const QString& number) {
        pin->setText(QStringLiteral("配对码  %1    ·    5 分钟内有效，仅限一次").arg(number));
        pin->show();
        expiration.start(300000);
    });
    auto* conflict = label({});
    auto* previews = row();
    auto* local = new QPlainTextEdit;
    auto* other = new QPlainTextEdit;
    for (auto* box : {local, other}) {
        box->setReadOnly(true);
        box->setFixedHeight(155);
        previews->addWidget(box);
    }
    auto* choices = row();
    auto* keep = button(choices, QStringLiteral("保留本机整条记录"));
    auto* take = button(choices, QStringLiteral("采用另一端整条记录"));
    auto* footer = row();
    footer->addStretch();
    auto* close = button(footer, QStringLiteral("关闭"));
    QString key;
    auto refresh = [&] {
        const bool linked = client->linked(), busy = client->busy();
        address->setReadOnly(linked || busy);
        for (auto* b : {create, join}) b->setVisible(!linked);
        code->setVisible(!linked);
        code->setEnabled(!busy);
        create->setEnabled(!busy);
        join->setEnabled(!busy && code->hasAcceptableInput() && code->text().size() == 6);
        for (auto* b : {sync, invite, pause, forget}) {
            b->setVisible(linked);
            b->setEnabled(!busy && (!client->paused() || b == pause || b == forget));
        }
        if (!linked) pin->hide();
        pause->setText(client->paused() ? QStringLiteral("继续同步") : QStringLiteral("暂停同步"));
        status->setText(busy ? QStringLiteral("正在连接…") : client->status());
        channel->setVisible(linked && !client->paused());
        channel->setText(client->realtime()
            ? QStringLiteral("实时同步 · %1 台设备在线（含本机）").arg(client->onlineDevices())
            : QStringLiteral("定时同步 · 每 10 秒检查一次"));
        const auto conflicts = client->conflicts();
        const bool show = linked && !conflicts.isEmpty();
        conflict->setVisible(show);
        for (auto* box : {local, other}) box->setVisible(show);
        for (auto* b : {keep, take}) {
            b->setVisible(show);
            b->setEnabled(!busy && !client->paused());
        }
        if (show) {
            key = conflicts.keys().first();
            const auto pair = conflicts[key].toObject();
            conflict->setText(QStringLiteral("%1 存在冲突，选择后将同步到所有设备。")
                .arg(key == "schedule" ? QStringLiteral("工作制度") : key));
            const auto left = describe(pair["local"]), right = describe(pair["remote"]);
            if (local->toPlainText() != left) local->setPlainText(left);
            if (other->toPlainText() != right) other->setPlainText(right);
        }
    };
    auto pair = [&](bool joining) {
        const QUrl server(address->text().trimmed(), QUrl::StrictMode);
        if (server.scheme() == "http" && QMessageBox::warning(&dialog, QStringLiteral("未加密连接"),
            QStringLiteral("HTTP 会明文传输考勤、配对码和设备凭证。仅在可信的隔离局域网中使用。继续吗？"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
        if (joining && code->text().size() != 6) return;
        client->pair(server, joining ? code->text() : QString());
    };
    QObject::connect(create, &QPushButton::clicked, &dialog, [&] { pair(false); });
    QObject::connect(join, &QPushButton::clicked, &dialog, [&] { pair(true); });
    QObject::connect(code, &QLineEdit::textChanged, &dialog, refresh);
    QObject::connect(client, &SyncClient::updated, &dialog, refresh);
    QObject::connect(invite, &QPushButton::clicked, client, &SyncClient::invite);
    QObject::connect(sync, &QPushButton::clicked, client, &SyncClient::sync);
    QObject::connect(pause, &QPushButton::clicked, &dialog, [client] { client->pause(!client->paused()); });
    QObject::connect(forget, &QPushButton::clicked, &dialog, [&] {
        QMessageBox confirm(QMessageBox::Warning, QStringLiteral("移除本机关联"),
            QStringLiteral("本机和服务器均保留数据。若这是最后一台设备，请先配对另一台，否则将无法再加入原空间。"
                           "仅清除本机配置不会撤销服务器凭证。"), QMessageBox::Cancel, &dialog);
        auto* revoke = confirm.addButton(QStringLiteral("撤销凭证并移除"), QMessageBox::DestructiveRole);
        auto* offline = confirm.addButton(QStringLiteral("仅清除本机配置"), QMessageBox::ActionRole);
        confirm.setDefaultButton(QMessageBox::Cancel);
        confirm.exec();
        if (confirm.clickedButton() == revoke) client->leave();
        else if (confirm.clickedButton() == offline) client->forget();
    });
    QObject::connect(keep, &QPushButton::clicked, &dialog, [&] { client->resolve(key, false); });
    QObject::connect(take, &QPushButton::clicked, &dialog, [&] { client->resolve(key, true); });
    QObject::connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
    refresh();
    dialog.exec();
}
