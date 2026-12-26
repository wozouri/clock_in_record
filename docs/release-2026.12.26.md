# 工时簿 v2026.12.26 · Mac 首发

分支 `main`，首发源码标签 `v2026.12.26`，同版本替换构建源码标签 `v2026.12.26-r1`。仅发布 Apple Silicon 客户端，最低 macOS 26.0。
Windows 客户端仍为 v2026.12.22。Windows 服务端源代码已支持双平台分发，部署由 Windows 端单独完成。

## 更新说明

- 新增局域网实时同步和在线设备数，断线后自动重连。旧服务端继续定时同步。首次配对默认沿用更新服务的 HTTP 地址，仅限可信局域网。
- 本次直接替换同版本安装包，已安装 v2026.12.26 的用户不会收到自动更新，请重新下载 DMG，退出应用后覆盖安装。

- 新增 Mac 原生窗口、系统菜单和 Command 快捷键，支持日历快速编辑、工时统计和 SQLite 本地存储。
- 支持与 Windows 设备配对，同步考勤、备注和工作制度。离线变更可补传，冲突可手动选择。
- 支持在“帮助”菜单检查 Mac 更新。安装前验证更新包、开发者签名与系统安全评估，启动失败时尝试回退。

## Windows 服务部署交接

更新到 main 最新服务后优先使用[签名发布接口](mac-publisher.md)，Windows 只需部署服务和公钥。
以下为旧服务手动部署备选步骤。

1. 在 Windows 拉取 main，使用 [构建和联调说明](windows-lan-sync.md) 编译并测试
   AttendanceUpdateService.exe。先备份、停止旧服务，再更新服务程序和依赖，保留原 ini、
   备份目录、同步目录与 Windows 下载文件。**这次不需要运行 Windows 发包脚本。**
2. 在受信任的 Windows 机器上接收 Mac 发布目录，按 SHA256SUMS 复核 ZIP 和 DMG。
   将以下路径合并到 `updateservice.ini` 中的 [service] root（默认程序目录下的 updates）。
   先放 ZIP、DMG，最后在同一文件系统上原子替换 manifest-macos.json。
   不覆盖 Windows 的 manifest.json，不把整个 updates 目录替换掉。

```text
updates/
  packages/AttendanceApp-v2026.12.26-macos-arm64.zip
  installers/AttendanceApp-v2026.12.26-macos-arm64.dmg
  manifest-macos.json
```

3. 启动服务，在 Windows PowerShell 验证。按实际部署修改主机和端口。

```powershell
$base = "http://127.0.0.1:47980"
$mac = Invoke-RestMethod "$base/api/client/release?target=macos-arm64"
$win = Invoke-RestMethod "$base/api/client/release?target=windows-x86_64"
$mac | Format-List target,version,downloadUrl,installerUrl
$win | Format-List version,downloadUrl,installerUrl
if ($mac.target -ne 'macos-arm64' -or $mac.version -ne 'v2026.12.26' -or !$mac.available) { throw 'Mac 清单未生效' }
foreach ($item in @(@($mac.downloadUrl,$mac.sha256),@($mac.installerUrl,$mac.installerSha256))) {
    $file = Join-Path $env:TEMP ([guid]::NewGuid().ToString())
    Invoke-WebRequest -UseBasicParsing -Uri ($base + $item[0]) -OutFile $file
    if ((Get-FileHash -Algorithm SHA256 $file).Hash -ne $item[1]) { throw "下载校验失败 $file" }
}
```

4. 浏览器打开服务首页，确认两个版本互不影响。浏览器按系统推荐，无法准确区分 Intel 和
   Apple Silicon，安装前请核对芯片。Mac 缺包或清单无效时该平台显示不可用。
   不带 target 的旧请求仍读取 Windows 清单。卸下 Mac 清单即可暂停分发，保留旧包供已开始下载的设备使用。
5. 第一次从 DMG 拖入“应用程序”，退出试编版后再打开正式应用。设置中的更新服务地址
   与本机备份共用，已配对的同步地址保持不变。旧试编版没有 Mac 更新入口，需要手动安装。
   同日同版本重打包不触发自动更新。之后升级需发布更高日期版本，ZIP 顶层保留 AttendanceApp.app。
   程序目录不可写时请手动安装，勿从只读 DMG 内更新。

## 签名与恢复

使用 Developer ID Application 签名并启用 Hardened Runtime。应用先公证并装订，
再生成更新 ZIP 和签名 DMG，DMG 单独公证和装订。HTTP 清单的 SHA-256 用于完整性校验，
信任依据包括 Apple 签名、指定 Team ID、包标识及签名内版本。应用与用户数据分开保存。
更新助手在同一目录暂存、原子交换应用包。新进程在启动确认前退出时尝试换回旧版。
无法自动回退时，退出应用，保留相邻的 .attendance-update-* 目录，重新安装已验证的 DMG，
无需删除数据库或设备凭证。
