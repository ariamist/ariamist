# Ariamist 0.1.0 交付矩阵

本页记录本机测试与 GitHub Actions 构建结果。正式发布仍需原生平台验收、生产签名和升级验证。六端均使用 C++23。以各构建目录的 `ariamist-build.txt`、`ariamist-dependencies.txt` 为准，保留匹配的补丁和测试结果。在线配置会刷新默认分支，同版本号的不同构建可能解析到不同提交。

## 阶段 5 工作区验收

以下结果来自本地工作区，覆盖 HuxerUI `a6a739e4`、AlphaVideo `fcc525c1` 与 AgentKit `df67ebf0`。Media 在测试期间由 `154fd1c9` 更新至 `b01bebfe`。Linux 模块构建与动画复测使用后者，Linux 头文件、Web 和 Android 使用前者。之前的六端 CI 记录只代表当时提交。

| 范围 | 本次验证 | 可复查的证据 |
| --- | --- | --- |
| Linux 桌面 | Fedora 44，GCC 16.2。隔离 X11 窗口点击标题栏图标，观察透明粒子覆盖图标并自动消失。通过菜单建立分组、子项目和会话，拖动未分配会话到项目，用方向键和回车打开分组弹窗，检查 1080 × 760 与 480 × 600 下的侧栏 | [标题栏](../src/ui/shell.cpp)、[项目菜单](../src/ui/projects.cpp) |
| 5.0 迁移 | SQLite 原有会话 ID 和消息在首次树写入失败、重试和再次重启后保留。同一旧目录的两个会话共用一个项目，同名异地目录单列，归档、断开与未分配状态保留。两次重启的项目树一致。Web 同源升级后旧 Echo 对话仍可继续 | [restart](../tests/storage.py)、[workspace](../tests/workspace.py)、[浏览器测试](../tests/browser.cjs) |
| 5.1 侧栏 | 3 层分组、50 个项目、55 个会话。覆盖循环拒绝、排序、分组移除、折叠后按标题搜索第二页会话并核对 ID、会话 ID 去重和归属持久化。待审批会话移动被拒绝 | [pagination](../tests/app_test.cpp)、[projects](../tests/workspace.cpp) |
| 5.2–5.3 多目录 | 在普通聊天中添加两个目录，拒绝嵌套。先授权 app，再授权 kit。搜索只返回获准目录，双目录结果显示别名。不指定目标不能修改文件。拒绝 kit 的修改，批准 app 的修改并回滚。两份文件最终都恢复为 `color: green`，只有 app 产生两条回执。重启保留选择且不恢复授权。移到共享同一目录的另一个项目后再次核对权限。切换主目录只影响新建会话，移除当前目录后原会话等待重选 | [模拟服务和 SQLite 断言](../tests/workspace.py)、[宿主操作](../tests/workspace.cpp) |
| 5.4 规则 | 实际模型请求断言用户、项目、根、子目录的标记顺序与次数。工具切换到 kit 后下一轮不带 app 标记。修改规则使旧预览冲突且不落盘。检查缺失后新增、删除、撤权、16 KiB 边界、无效 UTF-8 和会话历史中无规则标记 | [directory_policy](../tests/directory_policy.cpp)、[projects](../tests/workspace.py) |
| Web | Emscripten 4.0.19 Release，Chromium 151。使用新旧 Wasm 同源部署、回退并重新部署，再创建嵌套项目和聊天，刷新后核对 IndexedDB 中的归属和消息。未注册桌面目录工具 | [browser.cjs](../tests/browser.cjs) |
| Android | API 35 x86_64 Pixel 5 模拟器，Release 临时签名副本。触屏菜单新建分组、项目、会话，强制停止后重启，确认树和选中会话恢复。另验证 Echo 及后台进程回收 | [Android 冒烟测试](../.github/scripts/smoke-android.py) |

还需在 Windows 和 macOS 原生运行多目录和规则场景，验证 iOS 的项目树与存储恢复，补做 Android ARM64 实机、其余桌面系统的拖放与完整键盘操作。Linux 已验证动画播放，其他平台只记录实际构建和交互覆盖。阶段 5 尚未六端签收。

## 验收结果

[GitHub Actions 构建记录](https://github.com/ariamist/ariamist/actions/runs/50761764917) 对应提交 `27bdb28`。六项 Release 任务均通过并上传产物，使用 HuxerUI `76b69e08`。各端 CMake 报告均为 `modules=ON`，Android 的两种架构分别核对。以下记录区分自动化覆盖范围和仍需人工验证的项目。

| 平台与范围 | 构建与产物 | 启动和交互 | 升级与待验证项 |
| --- | --- | --- | --- |
| Linux x86_64，Fedora 44 与 Ubuntu 24.04，GTK 4.14+ | Fedora GCC 16.2，Debug 模块与头文件、Release 模块通过。Clang 22 和 libc++ 的 Release 构建通过 36 项测试。Ubuntu Clang 20 和 libc++，Release 模块通过 36 项测试。已生成 AppImage、RPM 和 deb | 本机桌面已验收阶段 1–3 必选场景。在隔离 X11 桌面启动 AppImage 和解包的 RPM | 已验证 Ubuntu 与 Fedora 隔离环境安装、同版覆盖、跨包读取及模拟升级。AppImage 0.1.0 → 0.1.1 测试包已验证取消、回滚、重试与自动重启。待验证生产签名和正式渠道升级 |
| Web wasm32，Emscripten 4.0.19，Chromium 151 | Release 命名模块构建通过，生成静态文件和压缩包 | 从解包目录加载，Echo、多会话、模拟模型、取消、刷新恢复、密钥补录、MCP HTTP 工具发现通过 | 同源刷新保留历史。已测试存储拒绝、写入配额耗尽及恢复、第二标签页。已在 Chromium 用两个测试构建演练同源升级、回退和重新部署。待测其他浏览器 |
| Android 15，API 35，x86_64 模拟器 | SDK 36，NDK 29，JDK 17。两个架构均用 C++23 模块构建，生成含 x86_64 和 arm64-v8a 的未签名 Release APK，原生部分使用 RelWithDebInfo | 安装后 Echo、切换、键盘、旋转、后台恢复、冷启动、模拟流式取消和密钥补录通过 | 同版覆盖和测试包版本号递增安装均保留历史。已模拟后台进程回收。待测 ARM64 实机和生产签名升级 |
| Windows x64，目标 Windows 10/11 | MSVC 19.44、Ninja 已生成 WiX 安装包，通过 24 项 CTest | 原生目录测试覆盖中文及空格路径。托盘和系统凭据待测 | 已验证静默安装、重启恢复、修复和卸载。待验证跨版本升级、签名和取消 |
| macOS 12+，目标 arm64 | Clang 23 已构建应用和 DMG，通过 24 项 CTest | 已从 DMG 复制应用并验证启动和会话恢复。待测托盘、钥匙串、目录拒绝及重新授权 | 待验收签名、公证和升级 |
| iOS 15+，目标 arm64 | Clang 23 已构建 arm64 模拟器应用 | 已在模拟器安装、启动和重启，核对会话 ID。待测安全区、键盘、挂起恢复及钥匙串 | 签名设备包和实机升级待验证 |

[平台工作流](../.github/workflows/linux.yml) 为六端分别调用[单平台工作流](../.github/workflows/platform.yml)。标签发布时，各端通过自身检查后独立上传安装包，失败任务仅保留诊断产物。iOS 模拟器包仅供 CI 验证。六端检查命名模块开关，Apple 平台使用 LLVM 编译 C++ 核心。Linux 在 Ubuntu 24.04 使用 Clang 20 和 libc++ 构建一次，从同一个安装目录生成 deb 和 RPM，分别解包、检查依赖并验证重启恢复。Fedora 的模块构建和原生 RPM 安装测试保留在本地。

所有桌面任务运行目录和授权测试。依赖 Linux 子进程或回环服务的专项场景只在 Linux 执行。桌面 Release 任务检查初始会话和再次启动。Windows 任务从 WiX 安装程序静默安装、修复并卸载。macOS 任务挂载 DMG，将应用复制到含中文和空格的目录，卸载磁盘映像后从副本启动。

Web 任务从上传用的归档解包后执行 [Chromium 测试](../tests/browser.cjs)。Android 任务构建包含 ARM64 和 x86_64 的未签名 Release 包，用临时签名副本测试，并在新建的 API 35 模拟器上运行 [Echo 和后台进程回收检查](../.github/scripts/smoke-android.py)。iOS 任务将应用安装到临时模拟器并检查重新启动。

自动化启动检查不能代替手动交互验收。各平台验证范围以实际的[运行记录](https://github.com/ariamist/ariamist/actions/workflows/linux.yml)为准。

### Windows 适配层验证范围

Windows Server 2022 上的 MSVC 构建通过了原始目录和授权测试。此前在隔离环境中用 MinGW GCC 13 编译了 Windows 目录适配层、共用搜索和技能读取以及目录用例。测试运行器使用临时命令 ID 和 DesktopUpdater 的摘要实现。Wine 9 在目录内容变动后返回不同的创建时间，原用例在技能发现处按目录身份不符拒绝访问。仅在隔离测试副本中，写入样例和新建目录后分别重新选取目录，再运行通过。产品仍检查原始目录身份。原生 Windows 的系统凭据、权限对话框及进程取消仍需专项验证。macOS 的文件权限拒绝和再次授权也需原生验证。

## 安装与数据位置

| 平台 | 构建、安装与更新渠道 | 数据目录 |
| --- | --- | --- |
| Linux | `huxerui package linux --config release -f appimage`。同样使用 `-f rpm` 或 `-f deb` 在对应发行版打包。AppImage 自带运行依赖，添加执行权限后运行；系统包只含程序、`libhuxerui.so` 和资源，系统共享库与 GTK/WebKitGTK/GStreamer 等依赖由包管理器按 `Depends`/`Requires` 自动安装和升级 | `$XDG_DATA_HOME/ariamist`，默认 `~/.local/share/ariamist` |
| Windows | 在 MSVC 环境构建，使用 Windows 平台的 WiX 安装器。发行时签署可执行文件和安装包，保持升级标识 | `%LOCALAPPDATA%\ariamist\data` |
| macOS | 用 Xcode 工具链构建应用，签名、公证后通过 DMG 分发。保持相同 Bundle ID 和签名团队 | `~/Library/Application Support/org.ariamist.app` |
| Web | `huxerui build web --config release`。整组部署 HTML、JS、Wasm、data 和图标，访问 `ariamist.html`。保持 HTTPS 同源，开发可用回环 HTTP | 当前来源的 IndexedDB，挂载名 `/huxerui/org.ariamist.app`，数据文件 `ariamist.cbor` |
| Android | `huxerui build android --abi x86_64,arm64-v8a --config release`。最低 API 23，目标 API 36。选择匹配 ABI 的 APK。发行版需外部签名，升级保持应用 ID、签名并递增 versionCode | 应用私有 `files/`。凭据由 Android Keystore 和独立的 no-backup 存储管理 |
| iOS | `huxerui package ios --format simulator --config release`。实机需要有效签名、描述文件和设备或发行渠道 | 应用沙盒 `Library/Application Support/` |

原生端使用 `ariamist.sqlite3`，密钥单独保存在系统凭据服务中。不要把模型密钥写入构建参数、提示词、部署文件或测试数据。Web 只在当前页面保留密钥。浏览器必须允许 IndexedDB 和 Web Locks。第二个标签页会提示先关闭已打开的页面。浏览器保存完整快照，大型历史和附件需要足够的空间。模型与 MCP HTTP 服务还需允许当前来源、请求方法和自定义请求头。Web、Android、iOS 均不提供本地工作区、进程、stdio 或桌面更新。

## 可复现的本机检查

- Fedora 44 的 GCC 16.2 在 Debug 模块、Debug 头文件和 Release 模块配置下均通过 36 项 CTest。Linux 使用临时 XDG 目录和独立 D-Bus 会话。无 FUSE 的主机设置 `APPIMAGE_EXTRACT_AND_RUN=1` 打包及运行。用 AppImage 发送 Echo，切换中文与浅色外观，关闭后用 `rpm -K` 检查包摘要，并将 RPM 解到临时目录，启动其中的 `usr/lib/org.ariamist.app/bin/ariamist`。两次打开均保持同一会话、回复和外观。另在独立的 Fedora 用户命名空间内用临时文件系统、RPM 数据库副本和主机只读运行库安装 RPM。通过 `rpm -V`，发送 Echo 后执行同版覆盖安装，重启后仍然只有一条回复。未修改主机安装目录或软件包数据库。
- Fedora 44 使用 Clang 22.1 和 libc++ 构建 Release。RPM 通过摘要校验，解包后用 `ldd` 确认从应用目录加载 libc++ 和 libc++abi，首次启动和重启的 Echo 会话 ID 一致。
- Ubuntu 24.04.5 使用独立的用户空间和软件包数据库，复用本次构建解析的源码依赖。GCC 14.2 在 AgentKit 的协程内联请求头处崩溃，兼容补丁改用局部容器。导入多个模块时该编译器报告全局声明冲突，故采用 C++23 头文件路径。Release 通过 35 项 CTest。用 CPack 生成 deb，检查依赖、资源和动态库后通过 `dpkg -i` 安装。在隔离 X11 桌面发送 Echo，关闭后覆盖安装同一版，再次启动仍显示原会话和唯一一条回复。桌面适配后再次生成 deb，在前一构建上覆盖安装，并核对同一会话 ID 和两条预置回复。系统打包依赖 `file`、`dpkg-dev` 和 patchelf 0.19.0+，本次使用 HuxerUI 选择的 0.19.2。
- Chromium 从发布归档加载，先后建立两个会话。刷新后再次发送并检查 IndexedDB 保留两次 Echo。另用两个独立构建的 Release 包进行同源升级。将 0.1.0 升到测试版 0.1.1，回退到 0.1.0，再部署 0.1.1。每次完整替换静态目录并禁用 HTTP 缓存，核对浏览器收到的 Wasm 与目标文件一致。每次均能继续收发，IndexedDB 保留各轮 Echo 回复。两份构建使用相同的存储格式，未覆盖跨格式迁移或生产缓存刷新。测试第二个标签页、拒绝存储和 MCP 返回 307 时不访问跳转目标。另将 Chromium 测试来源的配额调到 1 字节，确认 IndexedDB 事务以 `QuotaExceededError` 中止。页面显示存储错误并保留未发送的输入。恢复配额后刷新，原对话仍在，失败消息未写入，下一条可以保存。手动用本机模拟模型验证连接、回复和取消，刷新后需重新输入密钥，浏览器存储未发现测试密钥。
- Android 使用独立 API 35 模拟器和无真实凭据的测试数据。安装后发送 Echo，新建并切换会话，旋转、回到前台、强制停止、冷启动和同版覆盖后，原回复均只出现一次。通过 `adb reverse` 连接本机模拟模型，Debug 只为 `127.0.0.1` 允许明文 HTTP。冷启动能读取已保存的测试凭据，停止流式回复后保留已有片段。让测试凭据不可用，首次请求提示补录。恢复凭据并重启后，只有点击重试才重新请求。普通数据文件和 no-backup 文件未发现明文测试密钥。
- 在 Android 15 模拟器中将当前 x86_64 调试包切到后台，用 `am kill` 回收进程。通过 `pidof` 确认进程消失，冷启动后 PID 改变，原对话仍只有一条 Echo 回复。再用临时 Gradle 初始化脚本把调试包 versionCode 从 1 提到 2、versionName 改为 0.1.1-test，使用相同调试签名执行 `adb install -r`。核对安装版本和原消息。此次仅改变包版本，未模拟真实业务数据迁移。项目及交付包版本仍为 0.1.0。
- Android ARM64 发布包已检查 ABI、应用 ID、版本、资源和清单。发布包关闭应用备份，不包含调试网络配置。发布产物未签名，不能直接安装。
- 每个原生平台发布前检查打包资源、运行库、应用 ID、架构和签名，并从最终安装产物重跑上述公共场景。Windows 和 macOS 还需验证生产签名、升级和系统授权。Android 和 iOS 的真实设备记录与模拟器分开保存。

## 恢复与回滚

1. 升级前结束所有活动和排队任务，保存草稿并退出。备份整个应用数据目录，保留原安装包和对应系统凭据。SQLite 有 WAL 或 SHM 时一起保留。Web 升级前先在隔离来源用测试数据演练，回退时恢复完整静态包，避免混用旧 JS 与新 Wasm。
2. 桌面自管理版本按照 [签名说明](updates.md) 设置发布公钥。未配置公钥时只能检查版本。使用系统包管理器或移动商店安装的版本按原渠道更新。启动后核对版本、最近会话、模型选择、语言、外观和历史消息，确认没有自动重发。
3. 数据迁移失败时保持程序关闭，另存异常目录。旧版非空 v0 库迁移前会生成 `ariamist.sqlite3.v0-*.bak`。对备份副本运行 SQLite 的 `PRAGMA integrity_check`。用与备份匹配的程序版本在独立目录试开，再以完整备份恢复。单独恢复数据库时移开故障库的 WAL 和 SHM，避免与恢复的文件混用。不要直接修改用户库版本号，勿清空站点数据或卸载移动应用来尝试恢复。
4. [升级测试](../tests/storage.py) 在已知结构的临时库上制造版本冲突并从备份恢复。两次重启核对原会话、两轮回复、偏好和新增表。[更新助手测试](../tests/signed_updates.py) 使用临时签名密钥和可丢弃目标文件。先验证降级、错误签名、下载篡改和取消安装，再分别验证替换失败恢复原文件、替换成功后确认健康并清理备份。默认测试关闭自动拉起，由后续测试进程确认健康。另在独立 Xvfb 和 D-Bus 会话用 `--relaunch` 测试临时公钥构建的 0.1.0 AppImage。验证实际拉起中文界面、启动后清理备份和报告、关闭后保留同一会话 ID、两条 Echo 回复和语言偏好。测试源使用回环地址，原安装文件为占位内容，交付包未写入测试公钥。实际新版本若启动异常，保留现场和备份，按原渠道恢复兼容版本。
5. 在独立 X11 桌面和含中文及空格的临时安装目录里启动 0.1.0 Release AppImage。仅旧版测试副本使用本机模拟 GitHub 发布源。两份测试包共用一次性验签公钥，用 [发布工具](../tools/release/manifest.cpp) 为 0.1.1 准备签名内容并验证外部签名。发送 Echo 后切换中文与浅色，在设置页检查、下载并取消安装，核对旧包内容未变。再次确认安装，在旧进程退出前移走更新助手的临时文件，验证报告为 `rolled_back` 且恢复的文件与旧包逐字节相同。手动打开旧版后可见回滚提示。重试后新版自动启动并显示更新成功，安装文件与新包逐字节相同，备份与报告均已清理。升级前后及新版退出后对比数据库，最近会话 ID、含对应 Echo 回复的三条记录键、语言及外观一致。应用源码版本仍为 0.1.0。
