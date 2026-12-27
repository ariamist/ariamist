# 模型供应商预设

## 参考版本

核对了 [ZCode 4.2.1](https://zcode.z.ai/cn/changelog) Linux 安装包的 `resources/config/provider/zcode-builtin.json`（revision 53），以及 [CC Switch 4.0.63](https://github.com/farion1231/cc-switch/releases/tag/v4.0.63) 发布源码。以下为本次适配时的快照，供应商接口和用户套餐可能变化。

| 参考项 | ZCode | CC Switch |
| --- | --- | --- |
| 组织方式 | 37 个 API 模板和 10 条内置供应商规则，区分账号、地区、套餐与协议 | 按客户端提供[多套模板](https://github.com/farion1231/cc-switch/tree/v4.0.63/src/config)，直连模式按应用切换当前供应商，另有路由和聚合模式 |
| 预设字段 | 模板 ID、本地化名称、鉴权类型、密钥管理入口、接口类型、地址、内置模型 ID、图标。模型规则另存上下文、输入输出能力与推理属性 | [ZCode 模板](https://github.com/farion1231/cc-switch/blob/v4.0.63/src/config/zcodeProviderPresets.ts)含名称、站点、密钥入口、接口类型、地址、模型、启用状态、分类、可替换参数、主题与图标等 |
| 供应商范围 | 智谱与 Z.ai、Kimi、MiniMax、DeepSeek、千问、小米、腾讯、火山、阶跃、OpenAI、Anthropic、xAI、Google、硅基流动、OpenRouter、OpenCode Go 和 Zen | 按目标客户端扩展官方接口、编程套餐、云平台和第三方聚合服务。例如 ZCode 模板还列出 ModelGo、DeepRouter、OpenModel、OpenKodo、OpenDesign 等 |
| 额度 | 账号、套餐与资源包有不同入口 | 区分[按量余额](https://github.com/farion1231/cc-switch/blob/v4.0.63/src-tauri/src/services/balance.rs)和[周期额度](https://github.com/farion1231/cc-switch/blob/v4.0.63/src-tauri/src/services/coding_plan.rs)，按服务识别字段、鉴权方式与时间窗口 |

## Ariamist 的取舍

桌面端在设置页内编辑。一个供应商保存一份连接和密钥，模型按 ID 分行。默认模型决定新会话的默认供应商，已有会话保持原选项。预设不会自动创建账号、调用接口或改变默认项。

42 项内置预设按地区、套餐或协议拆分，另保留自定义入口。选择预设会填入协议、Chat 方言和地址，部分提供可点击的模型 ID 建议。名称、密钥、上下文和输出上限、图片输入、模型与额度查询接口都可在表单中设置。思考档位从模型列表读取，可逐模型增补或取消。图标按预设地址从[本地资源](provider-icons.md)加载，自定义地址使用通用图标。

| 类别 | 包含的预设 |
| --- | --- |
| 通用模型接口 | OpenAI、DeepSeek、Anthropic Claude、Gemini 原生与 Chat、xAI、Mistral、Groq |
| 地区和编程套餐 | GLM 与 Z.ai 标准及 Coding Plan、Kimi 与 Kimi Code 国内及国际、MiniMax 国内及国际和 M-Plan、Qwen 国内及国际和 Coding Plan、Token Plan、MiMo 标准与 Token Plan、TokenHub 国内及国际、火山方舟标准与 Coding Plan、Agent Plan、StepFun 标准与 Step Plan |
| 聚合与托管 | OpenRouter、SiliconFlow 国内及国际、OpenCode Go 和 Zen、Together AI、Fireworks AI、ModelScope |
| 本机 | Ollama、LM Studio |

额度查询由用户发起。DeepSeek、硅基流动、Kimi、智谱、阶跃、小米和 OpenRouter 等使用已知余额路径。GLM Coding Plan、MiniMax、Kimi Code 和 OpenCode Go 支持按响应展示剩余额度，分别标记 5 小时、周、月和月编程额度。未知窗口或响应缺字段时不显示推算值。自定义接口仍限同源、禁重定向，支持 GET、空 JSON 的 POST 及数值字段路径。没有接入第三方登录、代理路由、任意查询脚本或第三方推广配置。

预设用于快速填表，具体模型权限和可用额度以实际账号为准。离线回归覆盖模拟响应和用户界面，不使用生产密钥。
