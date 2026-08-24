# Portal-2-Deepseek (p2ds)

《传送门 2》(Portal 2) 游戏内 AI 助手插件：把 DeepSeek 大模型接进游戏，
在游戏里直接对话、读写文件、执行控制台命令、截图与识图。

**当前版本**：v0.3.0-beta　|　**开发者**：我是个昵称-hello（UI/控制台用 ASCII 名 WoShiNiCheng-hello）

---

## 功能一览

- **游戏内 UI**（主菜单/暂停）：右下角圆形按钮、顶部菜单栏、设置弹窗
  （模型选择 Flash/Pro/Vision、API Key、连接测试、Deep Think / Search 开关、Update Prompts）
- **自绘聊天卡片**：中英文输入（原生 EDIT 控件 + IME 内联合成镜像渲染）、行级滚动、
  历史持久化、Clear 强制停止 AI 输出
- **DeepSeek 对话**：深度思考、联网搜索（Responses API）、会话文件自动恢复、上下文缓存友好
- **智能体工具**（透明工具循环，中间过程玩家不可见）：
  - `<<R:文件名>>` 读沙盒文件　`<<W:文件名>> ... <<E>>` 写沙盒文件
  - `<<RL:地图名>>` 读关卡描述（换图必读）
  - `<<C:命令文本>>` 执行游戏控制台命令（ExecuteClientCmd 通道）
  - `<<SEE:文件名>>` 看图（截图交给视觉模型，描述回传）
- **截图**：`p2ds_screenshot [名字]` —— 时间戳命名、自动防重名（`_1/_2`）、
  引擎 jpeg 异步写出后自动移动到 `p2ds_content\screenshots\`
- **识图模式**：设置页 Model 栏选 **Vision** → 请求模型 `deepseek-v4-flash-vision-exp`，
  会话历史独立存 `conversations\conv_vision_*.txt`（切换模型即切换历史）
- **Snap「截图并发送」**（仅看图模式，按钮或 `p2ds_snap` 命令）：一键截图 +
  系统标记提示词自动发送，AI 下一轮自动 `<<SEE:>>`；截图前自动关控制台/取消暂停、
  隐藏插件 UI、0.2 秒后发送（画面干净）
- **玩家元数据**：玩家名 + 坐标（RecvTable），随消息自动附带

## 环境要求

- Windows 10/11（**仅 Win32/x86**，Portal 2 是 32 位游戏）
- Visual Studio 2026（v145 工具集；换机器可改 v142/v143，不链接引擎库无 ABI 顾虑）
- 《传送门 2》（Steam）
- DeepSeek API Key（[platform.deepseek.com](https://platform.deepseek.com)）

## 编译

1. 打开 `p2ds/p2ds.slnx`；
2. 配置 **Release | Win32** → 生成；
3. 生成后事件会自动把 `p2ds.dll` 复制到游戏目录
   （路径写在 `p2ds.vcxproj` 的 PostBuildEvent，换机器记得改）。

## 安装与使用

1. 启动游戏 → 控制台 `plugin_load p2ds`；
2. 右下角圆形按钮打开弹窗 → Settings → 填 API Key → Save → Test；
3. 输入框提问即可；卸载：`plugin_print` 查编号 → `plugin_unload <编号>`。

## 控制台命令 / 变量

| 名称 | 类型 | 说明 |
| --- | --- | --- |
| `p2ds_openui` | 命令 | 切换弹窗 |
| `p2ds_ui_status` | 命令 | 全套诊断（绘制/接口/状态/命令） |
| `p2ds_chat_clear` | 命令 | 清空对话上下文（旧会话存档） |
| `p2ds_history` | 命令 | 打印对话记忆 |
| `p2ds_screenshot [名字]` | 命令 | 截图（无名字=时间戳，自动防重名） |
| `p2ds_snap` | 命令 | 看图模式：截图并自动发送（同 Snap 按钮） |
| `p2ds_model` | 变量 | `flash`/`1`、`pro`/`2`、`vision`/`3` |
| `p2ds_key` | 变量 | API Key（受保护，真实值只在 cfg） |
| `p2ds_thinking` | 变量 | 深度思考 0/1 |
| `p2ds_search` | 变量 | 联网搜索 0/1 |
| `p2ds_paintmode` | 变量 | 绘制路径逃生阀 0/1/2（诊断用） |

## 识图模式快速上手

1. 设置页 Model 选 **Vision**（模型 `deepseek-v4-flash-vision-exp`，历史独立）；
2. 截图：`p2ds_screenshot` 或点输入框右侧 **Snap**（或让 AI 自己 `<<C:p2ds_screenshot>>`）；
3. 看图：回复里写 `<<SEE:文件名>>`（支持 `.jpg/.jpeg/.png`，无扩展名自动补 `.jpg`）；
4. 玩家手动截图时，消息里会出现系统标记 `[系统截图: 文件名]`，AI 会按标记自动读取。

## 目录结构

```
Portal-2-Deepseek/
├── README.md                 # 本文档
├── 项目总结.md               # 开发交接文档（架构/索引/踩坑/版本记录，必读）
└── p2ds/
    ├── p2ds.slnx / p2ds.vcxproj   # VS 工程（仅 Win32）
    ├── gen_prompt.ps1 / gen_levels.ps1   # 构建期提示词/关卡描述内嵌生成
    ├── assets/                # system_prompt.txt 草稿、关卡描述草稿、图标
    └── src/                   # 插件源码（P2dsUI/P2dsNet/FileAgent/ChatHistory/PlayerMeta/Version...）
```

运行时数据在游戏目录 `Portal 2\p2ds_content\`：
`settings.cfg`、`conversations\`、`screenshots\`、`files\`、`level_description\`。

## 版本记录

- **v0.3.0-beta**（2026-08-24）：截图命令、识图模式（Vision 模型+独立历史）、
  `<<SEE:>>` 识图工具、Snap 截图并发送、输入框光标修复、提示词强化
- **v0.2.0-beta**（2026-08-23）：输入框原生化/IME、绘制闪烁根治、合作模式判定等
- **v0.1.0-beta**（2026-08-22）：首个公开 Beta

## Git

- 本地仓库：`D:/git/Portal-2-Deepseek`
- 远程仓库：<https://github.com/313299525/Portal-2-Deepseek>
- 首次推送（需 GitHub 凭据）：

```bash
cd D:/git/Portal-2-Deepseek
git push -u origin main
```
