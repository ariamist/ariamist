# Ariamist 开发规范

阅读、修改或评审代码前先读本文件。Ariamist 是基于 HuxerUI 和 Lib-AgentKit 的跨平台 AI Agent 应用，目标平台为 Linux、Windows、macOS、Web、Android 和 iOS。

## 工作入口

- 开始前运行 `git status --short`，保留用户改动和未跟踪文件。未经要求不提交、不打标签、不推送，不执行丢失工作区内容的操作。
- 快速开始见 `README.md`，构建与测试见 `docs/build.md`，阶段目标见 `docs/development-plan.md`。只改当前任务相关内容，行为或构建变化时更新文档。
- 构建依赖见 `CMakeLists.txt`、`HuxerUIProject.cmake`、`cmake/Dependencies.cmake`。应用与界面见 `src/application.cpp`、`src/app.cpp` 和 `src/ui/`，运行时装配见 `src/agent/`，项目树与迁移见 `src/projects/` 和 `src/agent/projects.cpp`，工作区权限、分层规范与工具见 `src/workspace/`，MCP 连接见 `src/mcp/` 和 `platform/linux/mcp.cpp`，桌面更新见 `src/updates/`，离线发布工具见 `tools/release/`，模型配置与持久化见 `src/config/`、`src/storage/`，平台入口和打包配置见 `platform/<os>/`。
- **修改 UI 前必须阅读 HuxerUI 的 UI 技能**（`.agents/skills/huxerui-app-development/SKILL.md` 和 `references/ui-patterns.md`）。**涉及生命周期、状态或重组时必须另外阅读该技能的生命周期指南**（`references/fundamentals.md` 的组合、状态、Lifecycle 与任务章节，以及本次构建解析的 HuxerUI 源码中 `skills/huxerui-app-development/references/performance-and-recomposition.md`）。API 以本次构建解析版本的公开接口为准。

## C++23 与模块

- **应用代码最低使用 C++23**，包括 UI、平台壳和测试。用目标级 `target_compile_features(... PRIVATE cxx_std_23)` 声明最低要求，避免全局修改第三方依赖的编译选项。模块不可用时仍保持 C++23。
- **优先使用 C++ 命名模块**。新业务按职责组织，例如 `ariamist.agent`、`ariamist.config`、`ariamist.storage`。模块名与 `src/` 下目录对应，接口单元用 `.cppm`，调用方用 `import`。
- 只导出调用方需要的类型和函数。实现细节留在模块内部，按需要拆分实现单元或分区。保持依赖单向，业务模块不依赖 UI，不为每个类单独建模块。
- 模块接口在 CMake 中用 `target_sources(... PRIVATE FILE_SET CXX_MODULES FILES ...)` 显式登记。确保导入方参与依赖扫描，不把接口单元重复加入普通源文件或 HuxerUI 代码生成列表。
- 依赖提供兼容模块时优先导入。只有头文件时，在全局模块片段中包含公开头文件，再按需导出符号。仅当编译器、标准库和构建系统均支持时使用 `import std;`。
- 工具链无法扫描模块时，用 `ARIAMIST_USE_MODULES=OFF` 走兼容路径。两种入口共享同一份声明和实现，条件编译限制在接口边界。不要复制业务逻辑或提交编译器生成的模块缓存。
- **UI 能模块化时也优先模块化**。若 HuxerUI 代码生成或平台工具链不支持，保留普通 `.cpp` 和必要的头文件，仍优先导入业务模块。不要为了使用模块绕过代码生成。

## 架构与依赖

- **库和 UI 控件按以下顺序选用**，避免重复造轮子。优先查 HuxerUI 内置能力和 [HuxerUI 组织](https://github.com/HuxerUI)维护的 `Lib-*`（如 `Lib-AudioCapture` 录音、`Lib-Speech` 语音转文字、`Lib-Git`、`Lib-PluginKit`），再到 GitHub 搜索其他开源实现；优先复用、组合或适配兼容方案，都不满足时才自行实现。
- 使用 CMake 单一构建系统。HuxerUI 和社区库默认跟随各自上游默认分支的最新提交。配置时通过 HTTPS 解析 HEAD，记录到构建目录的 `ariamist-dependencies.txt`。社区库用 `huxerui_use_library` 引入本次解析的完整提交，不在源码中固定旧版本。本地联调仅用 `-DARIAMIST_AGENTKIT_PATH=<path>`，不提交本机路径。
- 优先复用 HuxerUI 和 AgentKit 的公开能力，不引用上游私有 `src/` 头文件。会话、Run、审批和工具调度由 AgentKit 管理，应用负责配置、存储、平台适配与界面。
- 共享代码放在 `src/`。系统 API 留在平台适配层，通过能力开关隔离桌面文件工具、命令执行和 MCP stdio，避免 Web 和移动端误用。
- 维护[阶段 5](docs/development-plan.md#阶段-5项目分组与多目录工作区)时，分组只负责组织项目。目录关联与会话授权分开管理，按目标路径解析的用户项目规范不得扩大权限或绕过审批。
- 有外部副作用的工具默认使用 `AccessDecision::RequireConfirmation`。拒绝审批不得产生副作用。密钥与普通配置分离，不硬编码，不写入日志、测试夹具或版本库。

## UI 与异步任务

- 使用 Huxer Design 基础样式，跟随系统明暗主题。桌面保留自定义标题栏和系统托盘，无托盘时允许系统正常最小化。
- 工作台布局约定见 `docs/ui-layout.md`：`main` 仅指大卡片中间的主内容区（标题置于 `main` 内部顶部），**不包含**左侧会话列表/设置导航（在卡片外）和右侧工具栏（与 `main` 共用大卡片、以竖线分割）；其他页面同样区分左侧导航与 `main`。`main` 顶部标题栏与右侧栏标签栏共用固定高度 `ariamist::kHeaderHeight`，保证底部横线严格对齐；大卡片外层不加圆角 `ClipChildren()`。
- `App()` 根函数不标注 `[[huxerui::composable]]`。使用组合钩子或需要独立重组作用域的组件，仅在经过代码生成的函数定义上标注。
- 遵循 `UseState`、`UseTaskScope` 和 `Lifecycle` 的生命周期。运行时使用应用级任务作用域，页面任务随页面取消。I/O 使用 `Task` / `Async`，阻塞操作移出 UI 线程。
- 保持 `Column { ... }.With(...)` 的链式排版和两空格缩进。布局和事件修饰符挂在实际视图上，勿直接挂到 `ProvideEnvironment` 或主题边界上。

## 验证与交付

修改代码或构建配置后，在当前 Linux 主机至少运行：

```bash
huxerui build linux
git diff --check
```

- 离线测试按 `docs/build.md` 启用 `ARIAMIST_BUILD_TESTS=ON` 运行 CTest，不使用真实凭据。
- 模块接口或构建逻辑变化时，验证模块与头文件兼容路径，结束后恢复原构建选项。未跟踪新文件不受 `git diff --check` 覆盖。
- 涉及 GUI 时运行 `huxerui run linux`，检查首屏和受影响交互。报告验证、失败原因和未验证平台，不把编译通过当作运行验证。
- 本文件是仓库协作规则的唯一来源，`CLAUDE.md` 通过 `@AGENTS.md` 引用。结构或规范变化时同步维护，保持在 150 行、6,000 字符以内。
