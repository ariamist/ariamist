# Ariamist UI 布局与区域约定

本文档定义桌面端工作台的区域命名、卡片边界与顶部横线对齐规则。后续新增或调整页面时，统一按这套约定区分**左侧栏**、**`main` 主内容区**和**右侧栏**。

## 整体结构

桌面端窗口由以下部分构成：

1. **窗口标题栏（`WorkspaceTitleBar`）**：位于最顶部，只放品牌图标、左侧栏开关、右侧栏开关、中间拖动区与系统窗口按钮，不放会话标题或页面主标题。
2. **左侧栏（卡片外部）**：位于窗口左侧、主大卡片之外，直接使用窗口背景 `surface_container_low`，不加外边框。
3. **主大卡片（`main` + 右侧栏）**：使用单一 `1px` `outline` 边框与 `extra_large`（`14px`）圆角包裹 `main` 和可选的右侧栏，两者之间用 `Divider(Axis::Vertical)` 分割；外层右侧与底部留 `8px` 边距，隐藏左侧栏时左侧也留 `8px` 边距。

```text
┌─ WorkspaceTitleBar（品牌 / 侧栏开关 / 拖动区 / 右侧栏开关 / 窗口按钮） ─┐
│  左侧栏 (248px)   ┌────────── 主大卡片（1px 边框，14px 圆角） ──────────┐ │
│  Sidebar /        │  main（Grow）                 │  右侧栏 (320px，可选)│ │
│  SettingsNav      │  ┌ 顶部标题栏 (44px) ───────┐ │  ┌ 标签栏 (44px) ──┐ │ │
│  (在卡片外部，    │  ├──────────────────────────┤ │  ├─────────────────┤ │ │
│   不含在 main 内) │  │  页面内容（线条风）       │ │  │  工具面板内容    │ │ │
│                   │  │  （聊天 / 设置 / ...）    │ │  │  (旁聊/终端/...) │ │ │
│                   │  └──────────────────────────┘ │  └─────────────────┘ │ │
│                   └─────────────────────────────────────────────────────┘ │
└───────────────────────────────────────────────────────────────────────────┘
```

## 区域定义

| 术语 | 具体范围 | 对应实现 |
| --- | --- | --- |
| **左侧栏**（Left Sidebar / Left Nav） | 左侧 `248px` 导航栏，位于主大卡片**外部**。聊天页为会话/项目树与底部入口，设置页为设置分组导航。**不属于 `main` 区域**。 | `Sidebar()`（[workspace.cpp](../src/ui/workspace.cpp)）、`SettingsNav()`（[settings.cpp](../src/ui/settings.cpp)） |
| **`main` 区域**（主内容区） | **仅指主大卡片中间的主工作区这一块**，不包含左侧会话列表/设置导航，也不包含右侧工具栏。使用 `surface` 底色和线条风排版，标题直接写在 `main` 内部顶部。 | `main_pane`（[app.cpp](../src/app.cpp)）、`MainTitleHeader()`（[shell.cpp](../src/ui/shell.cpp)）、`SettingsPage()`（[settings.cpp](../src/ui/settings.cpp)） |
| **右侧栏**（Right Sidebar） | 位于主大卡片右侧（与 `main` 共用一张大卡片、通过 `Divider(Axis::Vertical)` 分割）的 `320px` 可折叠工具面板，承载旁聊、上下文、终端、浏览器、文件预览等标签页。**不属于 `main` 区域**。 | `RightSidebarHeader()` / `RightSidebarBody()`（[workspace.cpp](../src/ui/workspace.cpp)） |

> 以后讨论或修改“main 区域”“main 的样式/标题/布局”时，均严格指主大卡片里的 `main_pane`；其他页面（如设置页、后续新增工作台页）同样遵循**左侧导航（卡片外）与 `main` 主内容区（卡片内）分离**的结构。

## 顶部横线与高度规则

- `main` 顶部标题栏（聊天页 `MainTitleHeader()`）与右侧栏顶部标签栏（`RightSidebarHeader()`）必须共用常量 `ariamist::kHeaderHeight`（`44.0F`，定义于 [design.h](../src/ui/design.h)），并使用固定 `Frame{.height = kHeaderHeight}` 而非 `min_height`，避免不同字体行高（尤其 CJK）或标签高度导致横线错位。
- 设置页（`SettingsPage()`）顶部标题栏同样沿用 `kHeaderHeight`，但不显示标题下方横线；左侧 `SettingsNav()` 的“返回对话”下方也不加横线。
- `main` 与右侧栏顶部栏均从大卡片内 `y = 0` 处开始，垂直内边距为 `0.0F`，子元素通过 `CrossAlign(CrossAxisAlignment::Center)` 垂直居中，使 `main-header-divider` 与 `right-header-divider` 严格对齐在同一水平线上。
- 聊天页左侧栏底部只保留「设置」，上方不加分隔线。列表下方还有内容时，底部最多 20px 渐隐至侧栏背景，滚动到底时完整显示末行。角色管理入口位于「设置 → 模型 → 角色预设」。
- 左侧栏位于大卡片外部，是独立的多行导航区（筛选切换 + 搜索 + 列表 + 底部入口），不要求与 `main` 顶部横线对齐。

## 裁剪与原生视图边界

- 主大卡片外层**不加**圆角 `ClipChildren()`，避免右侧栏内的 `WebView`、`Terminal` 等 `PlatformView` 在圆角路径裁剪下抛异常。
- 桌面端右侧栏将 `RightSidebarHeader()` 放在顶部 `y = 0` 处（不含 `PlatformView`），仅对下方 `RightSidebarBody()` 施加右侧与底部 `right_inset`（`radius * 0.3`）并做矩形 `ClipChildren()`，既保证顶部横线精确对齐，也避免原生视图越出右下圆角。

## 紧凑视口（Compact）

窄屏 / 移动端不渲染外层大卡片边框和多栏并排布局，`Sidebar`、`main`、`RightSidebar` 按状态各自全屏显示；`main` 仍保留内部顶部标题栏与 `Divider()`。

## 窄屏与手机

- 窄屏使用单栏布局，Android 和 iOS 的中等宽度也使用单栏，覆盖手机横屏。聊天、会话列表和工具面板共用一个显示位置，与桌面侧栏的显示偏好分开。
- 聊天内容区从左边缘向右滑打开会话列表，从右边缘向左滑打开工具面板。从对侧边缘向内滑返回聊天。标题栏按钮可直接切换或收起面板。设置页不接管边缘手势。
- 手势从边缘 36 个逻辑像素内开始，水平位移至少 52 个逻辑像素才切换。保留纵向滚动、中间区域的原有交互和会话草稿。
