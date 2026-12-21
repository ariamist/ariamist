# Ariamist

[中文](#中文) · [English](#english) · [项目主页 / Website](https://ariamist.github.io/ariamist/) · [GitHub Actions](https://github.com/ariamist/ariamist/actions/workflows/linux.yml)

## 中文

Ariamist 是一款跨平台 AI 助手，使用 C++23、[HuxerUI](https://github.com/HuxerUI/HuxerUI) 和 [AgentKit](https://github.com/HuxerUI/Lib-AgentKit) 构建。你可以切换模型、继续上次的对话，让多个智能体分工，并在桌面端审阅和批准文件修改。

### 快速开始

以 Linux 为例，先安装 Git、HuxerUI CLI、CMake、支持 C++23 的编译器和[系统依赖](docs/build.md#prerequisites)。首次构建需要联网。

```bash
git clone https://github.com/ariamist/ariamist.git
cd ariamist
huxerui doctor linux
huxerui build linux
huxerui run linux
```

首次启动默认使用**本地回声**，无需密钥。发送一句话即可验证收发。要使用 AI 模型，打开 **设置 → 添加模型**，连接兼容 OpenAI Chat Completions 的服务。

[使用指南](docs/usage.md) · [构建与测试](docs/build.md) · [平台支持](docs/release-matrix.md) · [桌面更新](docs/updates.md) · [开发计划](docs/development-plan.md)

## English

Ariamist is a cross-platform AI assistant built with C++23, [HuxerUI](https://github.com/HuxerUI/HuxerUI) and [AgentKit](https://github.com/HuxerUI/Lib-AgentKit). Switch models, resume conversations, delegate tasks to other agents and review file changes before approving them on desktop.

### Quick start

On Linux, install Git, the HuxerUI CLI, CMake, a C++23 compiler and the [system dependencies](docs/build.md#prerequisites). The first build requires internet access.

```bash
git clone https://github.com/ariamist/ariamist.git
cd ariamist
huxerui doctor linux
huxerui build linux
huxerui run linux
```

Send a message to **Echo (local)** to test the app without a key. To start an AI conversation, open **Settings → Add model** and connect an OpenAI-compatible Chat Completions service.

[User guide](docs/usage.md) · [Build and test](docs/build.md) · [Platform support (中文)](docs/release-matrix.md) · [Desktop updates](docs/updates.md) · [Roadmap (中文)](docs/development-plan.md)
