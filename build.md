# 本地构建（Windows x64 Release）

优先使用 **x64 Release**，与仓库内 Windows x64 / Qt 5.15.2 / MSVC Release
预编译 Ela SDK 配套。预设仅提供 x64 Release，避免 Visual Studio 继续选中
未配置依赖的旧 Debug、x86 配置；需要其他架构或 Debug SDK 时先按
[Ela SDK 说明](third_party/ElaWidgetTools/README.md) 重建配套库。

## 依赖

- Visual Studio 的“使用 C++ 的桌面开发”组件及 Windows SDK。
- Qt 5.15.2 的 `msvc2019_64` 组件、CMake 3.21 或更新版本、Ninja。
- vcpkg 中的 `drogon:x64-windows`，缺少时执行
  `vcpkg install drogon:x64-windows`。

更新服务使用 Drogon，必须加载 vcpkg 工具链。只配置 Qt 路径时，
CMake 会在 `service/CMakeLists.txt` 报 `DrogonConfig.cmake` 找不到。

## 配置本机路径

将根目录的 `CMakeUserPresets.example.json` 复制为 `CMakeUserPresets.json`，
修改其中的 `QT_MSVC_ROOT` 和 `VCPKG_ROOT`：

```json
"environment": {
  "QT_MSVC_ROOT": "C:/Users/你的用户名/env/Qt/5.15.2/msvc2019_64",
  "VCPKG_ROOT": "C:/Users/你的用户名/env/vcpkg"
}
```

Qt 目录应包含 `bin`、`lib/cmake/Qt5` 和 `plugins`；vcpkg 目录应包含
`scripts/buildsystems/vcpkg.cmake` 以及已安装的依赖。
本机预设已加入 `.gitignore`，个人绝对路径不会提交到仓库。
也可以设置这两个环境变量后，直接使用共享的 `x64-release` 预设。
共享预设在缺少这些环境变量时不显示；本机预设读取自己的路径配置后才会显示，
避免误选未配置的预设。

## Visual Studio

使用“打开文件夹”打开项目根目录，选择 **本机 x64 Release**，
等待 CMake 生成完成后选择 `AttendanceApp.exe` 启动。

创建本机预设后，若配置列表尚未刷新，重新打开文件夹。
切换 Qt、工具链或架构时使用“删除缓存并重新配置”，避免旧缓存继续引用旧依赖。

## 命令行

在 Visual Studio 的 **x64 Native Tools** 开发者终端中进入项目根目录，
确保 CMake 和 Ninja 位于 `PATH`：

```bat
cmake --preset local-x64-release
cmake --build --preset local-x64-release --parallel 6
ctest --preset local-x64-release -R "^(theme_ui|monthly_overtime_targets)$"
```

构建和测试预设自动设置 Qt 运行库和插件路径。仅修改构建配置时按实际影响选择相关测试；
正式发布仍须执行发布脚本要求的完整检查，详见 [发布说明](readme.md#发布)。

客户端产物为 `out/build/local-x64-release/AttendanceApp.exe`，
更新服务为同目录下的 `AttendanceUpdateService.exe`。
从普通终端直接启动客户端时，需要将 Qt 的 `bin` 目录加入 `PATH`；
对外分发前使用发布脚本部署运行库。

# 本地构建（macOS Apple Silicon）

使用 Xcode Command Line Tools、CMake 3.21+、Ninja、Qt 5.15 和与 Workspace 配套的
AppFusion ElaWidgetTools 源码（需包含 macOS 兼容改动和 setNavigationSearchVisible）。
把 APPFUSION_ROOT 指向本地 AppFusion 仓库，确保 cmake、ninja 和 brew 在 PATH 中。

```sh
cmake -S . -B build/mac -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$(brew --prefix qt@5)" \
  -DELA_SOURCE_DIR="$APPFUSION_ROOT/third_party/ElaWidgetTools/ElaWidgetTools"
cmake --build build/mac
ctest --test-dir build/mac --output-on-failure
open build/mac/AttendanceApp.app
```

原生界面测试需要已登录的图形桌面。开发版静态链接 Ela，运行时仍需要本机 Qt。
默认关闭服务端构建。Mac 客户端只检查 macos-arm64 清单。

## Mac 正式发布

以仓库根目录为工作目录。先完成发布回归、提交、推送和注释标签核对，遵循 AGENTS.md。
macOS 26、arm64、Qt 5.15.19、Xcode Command Line Tools，PATH 中需有 qmake、cmake、ninja。
使用与本地开发构建相同的、已适配 macOS 的外部 Ela SDK。
原始 Windows SDK 无法替代该依赖。设置 APPFUSION_ROOT，使用全新的构建和输出目录。
本仓库不分发外部 SDK 的源码或补丁。

```bash
cmake -S . -B build/release-arm64 -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=26.0 \
  -DCMAKE_PREFIX_PATH="$(qmake -query QT_INSTALL_PREFIX)" -DELA_SOURCE_DIR="$APPFUSION_ROOT/third_party/ElaWidgetTools/ElaWidgetTools" \
  -DBUILD_UPDATE_SERVICE=OFF -DBUILD_TESTING=OFF
cmake --build build/release-arm64 --target AttendanceApp
export MAC_SIGN_IDENTITY='Developer ID Application: Shenzhen Luban System Technology Co., Ltd (DPG2R9596A)'
export MAC_NOTARY_PROFILE='luban-notary'
scripts/package-macos.sh build/release-arm64 build/distribution --release
```

本机试包省略 --release，仅做临时签名，不生成正式清单。首次发布参见
[Windows 分发步骤](docs/release-2026.12.26.md)。发布脚本不会上传 Windows 服务器。
