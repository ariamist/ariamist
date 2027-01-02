# Ariamist

[中文](#中文) · [English](#english) · [项目主页 / Website](https://ariamist.github.io/ariamist/) · [GitHub Actions](https://github.com/ariamist/ariamist/actions/workflows/linux.yml)

## 中文

Ariamist 是一款跨平台 AI 助手，使用 C++23、[HuxerUI](https://github.com/HuxerUI/HuxerUI) 和 [AgentKit](https://github.com/HuxerUI/Lib-AgentKit) 构建。你可以切换模型、继续上次的对话，让多个智能体分工，并在桌面端审阅和批准文件修改。

### 能力概览

- **多模型与推理控制**：模型设置提供「供应商预设」目录，内置 OpenAI、DeepSeek、GLM（国内/国际）、Anthropic Claude、Google Gemini（原生/OpenAI 兼容）、Kimi（国内/国际）、OpenRouter、SiliconFlow、xAI、Mistral、Groq、本地 Ollama 等预设，选中即填充协议、Chat 方言和默认接口地址；预设只负责首次填充，协议、方言和接口地址之后都可随时修改，也可选「自定义」自由组合 5 个独立线路协议（OpenAI Chat Completions、OpenAI Responses、Anthropic Messages、Gemini GenerateContent、Gemini Interactions）与任意端点。同一供应商下的模型共用一份密钥。支持获取模型列表、查询余额和自定义查询接口，可设置推理强度与图片输入。
- **受审批的工作区工具**：逐目录、逐会话、逐模型授权。支持 `read`、`search`、`create`、`edit`、`revert_edit`、`run_command`（`mkdir`、`wc_lines`）和 `shell`。修改与命令默认逐次预览审批，可展开查看命令和输出。前台命令有超时限制，开发服务器等可在后台运行，从会话或终端面板停止。应用在本地保存执行回执与版本历史，支持提议修订或回滚。
- **多智能体与跨会话协作**：普通聊天可按需调用无工具的分析助手和审阅助手，在「＋ → 智能体任务」查看任务与结果。自定义角色可设置指令、指定模型、目录权限和限额。单层委派最多 2 个并发子任务；跨会话文本请求需明确收发授权、审阅回复和 1–10 分钟时限，不自动共享历史或权限。
- **工作台工具面板**：右侧标签页包含旁聊（划词追问）、上下文、本地终端、内嵌浏览器和文件浏览预览；支持图片附件、语音输入（平台可用时）、Git 分支显示与本地切换。
- **命令、规则与技能**：`/new`、`/compact`、`/goal`、`/settings` 斜杠命令，`@目录别名/路径` 多目录引用，按目标路径分层加载 `AGENTS.md` 及全局/项目指令，以及版本化工作区技能（只读说明与参考资料）。
- **MCP 与插件**：HTTP（HTTPS 或回环地址）与 Linux stdio MCP 服务，按工具白名单授权并逐次审批；桌面端支持本地插件包检查、按摘要安装、启停、卸载和 Prompt 扩展。
- **项目树与多目录工作区**：多级分组、项目与未分配会话，拖拽或菜单整理，多根目录别名与主目录，重启恢复选择但不保留目录授权。
- **平台边界**：本地目录/命令工具、插件与桌面更新面向桌面端（工具链以 Linux 实测最完整，stdio MCP 仅 Linux）；Web 与移动端不提供本地目录、命令、stdio MCP 或插件能力。完整说明与限制见[使用指南](docs/usage.md)。

### 快速开始

Linux x86_64 可以通过 [APT 或 DNF](https://ariamist.github.io/ariamist/#start) 安装。先[查看脚本](site/public/install.sh)，再运行以下命令。脚本会校验签名公钥、配置软件源并自动安装 Ariamist。

```sh
curl -fsSL https://ariamist.github.io/ariamist/install.sh | sudo sh
```

后续更新由系统包管理器处理。发行版需提供所需依赖。

安装后可在终端运行 `ariamist` 启动桌面应用。0.1.13 及更早版本可运行 `/usr/lib/org.ariamist.app/bin/ariamist`。

也可以从[官网](https://ariamist.github.io/ariamist/#download)下载 DEB 或已签名的 RPM，在下载目录执行 `sudo apt install ./ariamist-<版本号>-linux-x86_64.deb` 或 `sudo dnf install ./ariamist-<版本号>-linux-x86_64.rpm`，将 `<版本号>` 换成实际版本。首次安装会配置软件源和随包公钥，保留已有的自定义配置，无需再运行上面的脚本。若系统要求先信任签名公钥，请核对[公钥指纹](docs/build.md#linux-package-repositories)。

从源码构建时，先安装 Git、HuxerUI CLI、CMake、支持 C++23 的编译器和[系统依赖](docs/build.md#prerequisites)。首次构建需要联网。

```bash
git clone https://github.com/ariamist/ariamist.git
cd ariamist
huxerui doctor linux
huxerui build linux
huxerui run linux
```

桌面开发时，Linux 和 macOS 运行 `./run.sh`，Windows 在 PowerShell 中运行 `.\run.ps1`。默认构建并启动 Debug，支持多开。更多选项见[构建说明](docs/build.md#build-and-run)。

首次启动默认使用**本地回声**，无需密钥。发送一句话即可验证收发。要使用 AI 模型，打开 **设置 → 模型供应商 → 添加供应商**，填写接口地址和 API Key。可逐行添加模型或获取列表后勾选。选择供应商后直接编辑，配置会自动保存。模型行可单独测试连接和启停，展开后设置上下文、最大输出、图片输入与思考强度。接近输入预算时会自动压缩上下文。在聊天输入框选择模型和思考强度。新对话优先继承本项目最近手动选择的模型，再沿用全局最近选择。打开历史对话不会改变这两项记忆。

左侧栏的树形视图支持拖动会话排序，拖到项目名可加入项目，拖到「会话」可移出。

通过 **设置 → Ami** 管理 A2A 服务，在 **左侧栏 → Ami** 打开独立聊天页，发送消息、查看进度或取消任务。参见[接入文档和本机示例](docs/cloud-agent.md)。左侧栏布局全局记忆，右侧栏布局按会话保存。**设置 → 使用统计** 可查看本地会话和各模型的调用量及 Token。

通过 **设置 → 定时任务**，可让应用在运行时按计划向指定会话发送提示词，支持单次或按分钟间隔重复。

[使用指南](docs/usage.md) · [构建与测试](docs/build.md) · [平台支持](docs/release-matrix.md) · [桌面更新](docs/updates.md) · [开发计划](docs/development-plan.md)

## English

Ariamist is a cross-platform AI assistant built with C++23, [HuxerUI](https://github.com/HuxerUI/HuxerUI) and [AgentKit](https://github.com/HuxerUI/Lib-AgentKit). Switch models, resume conversations, delegate tasks to other agents and review file changes before approving them on desktop.

### Capabilities

- **Models and reasoning**: a searchable gallery for adding providers including OpenAI, DeepSeek, GLM (CN/global), Anthropic Claude, Google Gemini (native/OpenAI-compatible), Kimi (CN/global), OpenRouter, SiliconFlow, xAI, Mistral, Groq and local Ollama — picking a preset fills in its protocol, Chat dialect and base URL as defaults only. Protocol, dialect and base URL stay editable afterwards, and Custom lets you freely combine the five wire protocols (OpenAI Chat Completions, OpenAI Responses, Anthropic Messages, Gemini GenerateContent, Gemini Interactions) with any base URL. Each provider uses one key for multiple model IDs. Fetch models, check the balance, customize the lookup endpoints or adjust reasoning and image input.
- **Approval-gated workspace tools**: per-folder, per-chat and per-model grants for `read`, `search`, `create`, `edit`, `revert_edit`, `run_command` (`mkdir`, `wc_lines`) and `shell`. By default, you approve each edit and command. Expand a command to inspect its output. Foreground commands have timeouts. Run servers and watchers in the background and stop them from chat or the terminal panel. You can review receipts and file history locally and propose a rollback.
- **Multi-agent delegation and collaboration**: ordinary chats can delegate to tool-free Analyst and Reviewer subagents. Open **+ → Agent activity** for tasks and results. Custom roles support instructions, model, folder permissions and limits; one-level delegation with up to two concurrent children; cross-chat text requests with an allowlist, reviewed replies and 1–10 minute deadlines that never share history or permissions automatically.
- **Workbench panels**: tabbed right dock with side chat (selection follow-ups), context, local terminal, embedded browser and file browser/preview; image attachments, voice input (where available) and Git branch display/local branch switching.
- **Commands, rules and skills**: `/new`, `/compact`, `/goal` and `/settings` slash commands, `@alias/path` references across roots, layered `AGENTS.md` by target path plus global/project instructions, and versioned personal and workspace skills (instructions and references only).
- **MCP and plugins**: HTTP (HTTPS or loopback) and Linux stdio MCP with per-tool allowlists and per-call approvals; desktop plugins inspected and installed from local packages with digest approval, enable/disable/uninstall and a Prompt extension point.
- **Project tree and multi-root workspaces**: nested groups, projects and unassigned chats, drag-and-drop or menu organization, aliased multi-root folders and a primary root; selections persist across restarts while folder grants do not.
- **Platform boundaries**: local folder/shell tools, plugins and desktop updates target desktop (most thoroughly tested on Linux; stdio MCP is Linux-only). Web and mobile omit local folder/command tools, stdio MCP and plugins. See the [user guide](docs/usage.md) for details.

### Quick start

On x86_64 Linux, [review the setup script](site/public/install.sh), then run this command to verify the signing key, add the [APT or DNF repository](https://ariamist.github.io/ariamist/en.html#start) and install Ariamist.

```sh
curl -fsSL https://ariamist.github.io/ariamist/install.sh | sudo sh
```

Your package manager handles future updates. Your distribution must provide the required dependencies.

Run `ariamist` in a terminal to launch the desktop app. For version 0.1.13 and earlier, use `/usr/lib/org.ariamist.app/bin/ariamist`.

Alternatively, download the DEB or signed RPM from the [website](https://ariamist.github.io/ariamist/en.html#download). In the download directory, run `sudo apt install ./ariamist-<version>-linux-x86_64.deb` or `sudo dnf install ./ariamist-<version>-linux-x86_64.rpm` with the actual version. The first installation configures the repository and bundled public key, preserving custom settings. You can skip the setup script. If prompted to trust the signing key, check its [fingerprint](docs/build.md#linux-package-repositories).

To build from source on Linux, install Git, the HuxerUI CLI, CMake, a C++23 compiler and the [system dependencies](docs/build.md#prerequisites). The first build requires internet access.

```bash
git clone https://github.com/ariamist/ariamist.git
cd ariamist
huxerui doctor linux
huxerui build linux
huxerui run linux
```

For desktop development, use `./run.sh` on Linux and macOS or `.\run.ps1` in Windows PowerShell. Both default to Debug and allow multiple instances. See [build options](docs/build.md#build-and-run).

Send a message to **Echo (local)** to test the app without a key. To start an AI conversation, open **Settings → Model providers → Add provider**. Enter the API base and key, add model IDs individually or fetch and select them, then select the model in chat. New chats inherit the last explicit choice in their project, falling back to the last choice across projects. Expand a model row to enable or add reasoning levels.

[User guide](docs/usage.md) · [Build and test](docs/build.md) · [Platform support (中文)](docs/release-matrix.md) · [Desktop updates](docs/updates.md) · [Roadmap (中文)](docs/development-plan.md)
