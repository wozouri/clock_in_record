# Windows 服务接收 Mac 发布包

## Windows 一次性配置

1. 在仓库执行 `git pull --ff-only origin main`，按[构建说明](windows-lan-sync.md)更新服务。
   使用 vcpkg 中与 Drogon 同源的 OpenSSL Crypto 和运行库。停止旧服务，备份配置和数据，
   替换服务程序及依赖。无需重新发布 Windows 客户端。
2. 仅在确实授权这台 Mac 管理发布时，将仓库中的**公钥**复制到
   AttendanceUpdateService.exe 同一目录，命名为 publisher.pem。下面的 PowerShell
   在仓库根目录运行，按实际安装路径修改第一行。不要覆盖其他发布者已有的公钥。

```powershell
$dir = "D:\AttendanceUpdateService"
if (!(Test-Path "$dir\AttendanceUpdateService.exe")) { throw "请核对安装目录" }
if (Test-Path "$dir\publisher.pem") { throw "已有发布公钥，请先核对" }
Copy-Item .\docs\mac-publisher.pem "$dir\publisher.pem"
```

3. 限制该文件仅管理员可写，服务账号可读，更新根目录需服务账号可读写。
   旧配置如需允许局域网 HTTP 同步，在 updateservice.ini 的 [sync] 下设
   `allowHttp=true`。仅向可信局域网开放服务端口。HTTP 不加密传输内容。
4. 启动服务。运行 `curl.exe -i http://127.0.0.1:47980/api/admin/macos/challenge`，
   预期 200 和 64 位十六进制随机值。404 表示路由不存在，403 表示公钥未加载。
   移走公钥并重启服务即可撤销发布权限，不影响下载。

## Mac 管理

私钥单独保存在本机用户目录 `~/Library/Application Support/MyCompany/AttendancePublisher/publisher.key`，
不要放入仓库、分发目录或 Windows。私钥丢失时需生成新密钥并在 Windows 更换对应公钥。
脚本使用 Python 3 和 openssl。发布前按[版本管理规范](git-workflow.md)核对远端源码与标签。

```sh
server=http://192.168.3.35:47980
python3 scripts/publish_macos.py "$server" publish build/distribution
python3 scripts/publish_macos.py "$server" notes v2026.12.26 "新版说明"
```

发布先检查本地 SHA-256，再分块上传，服务端校验两份文件后原子切换清单。
同版本不同内容会被拒绝，建议用更高日期发布新包。上传中断可重新执行。
发布后会通过公开接口下载两份文件比对 SHA-256，占用两次下载额度。
只改说明请用 notes，重新发布会同步本地清单中的说明。

删除指定版本使用 `python3 scripts/publish_macos.py "$server" delete vYYYY.MM.DD --confirm`。
这会永久删除该版本的 ZIP、DMG 和暂存文件。若是当前版本，先撤下 Mac 清单，不会自动回滚。
如 Windows 文件占用导致删除失败，待下载结束后重试。Windows 清单和安装文件不参与此操作。

## 接口和验证

GET /api/admin/macos/challenge 发放 90 秒内一次有效的随机数。
POST /api/admin/macos 的请求体为单行 UTF-8 JSON、换行符和可选二进制分块。
X-Publisher-Signature 是对完整请求体的 ECDSA P-256 / SHA-256 签名，使用 Base64 编码。
JSON 包含 nonce、version 和 action。upload 另传 kind（zip 或 dmg）与字节 offset，
publish 传 manifest，notes 传 notes，delete 指定版本即可。文件名由服务端生成。
签名保护写入请求，HTTP 响应仍可能被篡改，非可信网络应启用 HTTPS。

隔离回归可运行 `python3 -B tests/mac_publisher.py build/mac/AttendanceUpdateService build/distribution`，
使用临时密钥和回环服务，不接触线上服务。
