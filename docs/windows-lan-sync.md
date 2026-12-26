# Windows 交接与局域网同步验收

这轮改动包含 Windows 和 Mac 共用的客户端，以及现有 AttendanceUpdateService 的新接口。
同步默认关闭。只升级客户端不会启用同步，旧客户端的更新和按设备备份仍使用原接口。
实时通知需要更新 Windows 服务端和客户端。先更新服务端，再更新客户端，无需重新配对或迁移数据。
Qt 安装需包含 WebSockets 模块，Windows 发布目录须带上同版本 Qt5WebSockets.dll。
服务端使用 Drogon 自带的 WebSocket 支持，沿用原端口。

## 1. Windows 拉取和构建

在 Visual Studio x64 开发者 PowerShell 中进入仓库。先检查工作区，保留本机未提交的修改。
如果本地 main 有独立提交，先检查分歧，不要强制重置。

```powershell
git status -sb
git switch main
git pull --ff-only origin main
git log -2 --oneline
cmake --preset local-x64-release -DBUILD_UPDATE_SERVICE=ON -DBUILD_TESTING=ON
cmake --build --preset local-x64-release
ctest --preset local-x64-release --output-on-failure
```

首次配置参考 [build.md](../build.md)。本机预设需要 Qt 5.15.2 MSVC x64、Ninja 和安装
Drogon 的 vcpkg。Windows 继续使用仓库中的 Ela SDK。构建目录为
`out/build/local-x64-release`。首次测试先用开发版，暂不替换生产安装目录。

- 确认生成 AttendanceApp.exe、AttendanceUpdateService.exe、sync_tests.exe。
  同步测试会在临时目录启动回环服务，模拟两份 SQLite 数据库。打包脚本也已纳入这组测试。
- 确认服务端 Drogon/Trantor 具备 TLS 支持。用实际客户端验证 Qt 网络库能完成 HTTPS 握手。
  Qt 5.15.2 的 OpenSSL 后端通常需要匹配的 1.1 系列运行库，不能用服务端 OpenSSL 3 DLL 替代。
  在没有开发机 PATH 的干净 Windows 环境复测安装目录，按实际 Qt 后端检查和随包部署依赖。
- 如要让 sync_tests 额外测试 HTTPS，可在运行 CTest 前设置环境变量
  `ATTENDANCE_TEST_TLS` 指向临时测试目录，内含 ca.crt、server.crt 和 server.key。
  测试证书应包含 IP SAN 127.0.0.1。测试 CA 只在测试进程内生效。不要使用生产私钥。

## 2. 配置服务端

先备份现有程序目录、updateservice.ini、备份和数据目录。首次测试可用独立目录的服务副本，
只运行一个写入同一同步目录的进程。配置文件放在 AttendanceUpdateService.exe 旁边。
新版默认允许 HTTP，客户端首次配对沿用更新服务地址和端口，已保存的同步地址不变。
旧安装器保留原配置，已有 `[sync]` 下的 `allowHttp=false` 会继续生效。需要 HTTP 时改为
`allowHttp=true` 并重启服务。v2026.12.26 首发旧包请手填 `http://服务器IP:47980`。
HTTP 会明文传输凭证、配对码和考勤，请用防火墙限制为可信局域网。

如需强制 HTTPS，可参考以下配置，保留原 [service] 段和备份路径。

```ini
[service]
host=0.0.0.0
port=47980

[sync]
allowHttp=false
tlsPort=47981
certificate=D:/AttendanceTLS/server.crt
privateKey=D:/AttendanceTLS/server.key
root=D:/AttendanceSync
```

- 使用受两端信任的 PEM 证书链及匹配的私钥。证书 SAN 应包含实际填写的 DNS 名称或 IP。
  私钥限制为服务账号可读。同步目录需服务账号可读写，并限制其他用户访问。
  默认目录为程序旁的 sync，数据是明文 JSON，每个空间一个文件，单空间上限 20 MiB。
  不要放到更新下载目录、共享盘或 Web 根目录。
- 原 HTTP 端口保留更新和备份。新增 HTTPS 监听端口复用服务路由。
  只允许可信局域网访问，不要映射到公网。可访问同步接口的人能创建空间。
  现有备份接口仍使用原 HTTP 连接，启用 HTTPS 同步不会改变旧备份的传输方式。
- 先用 `./AttendanceUpdateService.exe --console` 验证配置。若生产服务已占用端口，
  测试副本应使用不同端口和独立的数据目录。停止测试进程后再部署正式服务。
  正式替换前停止 Windows 服务，保留原配置，更新程序和依赖后再启动。
- 用 `curl.exe https://实际主机名:47981/health` 确认返回 ok，不要关闭证书校验。
  同步接口使用 POST /api/sync/v1。默认未启用 TLS 监听。

## 3. 两端配对

1. 首次合并前，关闭程序并分别备份两端的 attendance.db 和配置。Windows 位于
   `%APPDATA%\MyCompany\AttendanceApp`，Mac 位于
   `~/Library/Application Support/MyCompany/AttendanceApp`。
2. 建议在已有完整数据的电脑上打开「设置 → 多设备同步」，核对同步地址，
   点击「创建同步空间」，等到显示已同步。
3. 点击「添加设备」。配对码为 6 位数字，5 分钟有效，成功后立即失效。
   重新生成会替换同一空间的旧码，服务重启也会清空配对码。
   同一来源 IP 的创建和加入各限 5 分钟 8 次尝试。
4. 另一端使用同一地址，输入配对码并点击「加入空间」。不要两端都创建空间。
   配对完成后核对设备数，检查「同步待处理」。选择任一版本会采用该日期的整条记录或整套工作制度。
5. 同步地址与更新、备份地址分开保存。已关联时锁定地址，避免误把设备凭证发往另一台服务器。
   可暂停、恢复或撤销本机凭证。移除最后一台设备前先配对另一台。
   「仅清除本机配置」不会撤销服务器凭证。不要把 sync.json 复制到其他设备。

## 4. 实时通知和双机验收

- [sync] 下的 `events` 缺省为 true，无需改旧配置。若要临时关闭，配置
  `events=false` 后重启服务。使用反向代理时给 `/api/sync/v1/events` 转发 WebSocket Upgrade。
- 客户端从成功的同步响应获知服务能力，按地址自动选用 WS 或 WSS。
  设备凭证仅在握手请求头中传递，WS 和 HTTP 同样是明文。启用 `allowHttp=false` 后仅接受 WSS。
  服务端在数据落盘后通知同空间其他设备。通知仅包含事件、版本或在线数，拉取和冲突处理沿用 HTTP 接口。
- 「多设备同步」中实时在线数含本机，按已连接的设备凭证去重。旧版客户端只轮询，不计入实时在线数。
  通知断线时继续约每 10 秒拉取，重连退避最长 30 秒。客户端每 15 秒发心跳，45 秒未收到响应重连。
  唤醒后检查连接并补同步。旧服务端未声明支持通知时，不会发起 WebSocket 握手。


用测试日期操作，两端各交换一次角色。

| 场景 | 预期 |
| --- | --- |
| 两台新版客户端均已连接 | 两端均显示 2 台设备在线，互改日期无需手动刷新 |
| 关闭实时通知并重启服务 | 显示定时同步，仍可自动收发 |
| 各有不同历史日期，另有同一天不同记录 | 不同日期合并，同日差异提示选择 |
| 先同步同一条记录，暂停一端，再分别改到岗和离岗 | 恢复后两个字段都保留 |
| 改同一字段为不同值，或一端删除、另一端修改 | 提示冲突，其他日期仍可同步 |
| 仅备注、跨夜、统计开关、单日作息、全局餐补规则 | 两端一致，统计随之刷新 |
| 断网修改、退出并重启、重新联网 | 本机记录保留，恢复后自动补传 |
| 编辑弹窗或设置尚未保存时对端写入 | 延迟应用，保存或关闭后继续 |
| 暂停、继续、撤销本机凭证 | 暂停期间不收发，撤销后原凭证被拒绝 |
| 夜间主题、快速编辑开关、备份 | 保持各设备独立 |

## 行为边界和恢复

- 正常运行时约每 0.5 秒检查本地写入，实时连接正常时空闲约每 5 分钟拉取一次增量。失败后定时重试。
  本地数据库附加 sync_v1 表，保存共同基线、未确认批次和冲突，设备密钥单独保存在 sync.json。
  备份仍是整个数据库，包含同步元数据。服务器保存最新记录和删除标记，不维护历史版本。
- 只有存在共同基线的记录才自动合并不同字段。单日自定义作息视为一个字段。
  首次关联时，新端默认工作制度会沿用已有空间的制度。没有共同基线的同日不同记录需要人工选择。
  远端数据实际写入后会清空本机撤销和重做历史，防止旧操作覆盖其他设备的修改。
- 服务端回退到低于本机游标的版本时会拒绝写入。先暂停所有设备并备份，再核对恢复点。
  恢复旧数据库前退出客户端，先隔离 sync.json，确认本机数据后再重新配对。
  不要用同一个设备凭证同时启动两份数据库，不要让多个服务实例共写一个目录。
- Mac 已验证本机双数据库、HTTP、HTTPS、断网恢复和原生界面。Windows 构建、
  实际跨系统联机、安装包依赖和生产证书仍需在现场验证。
