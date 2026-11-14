<div align="center">

<img src="p2ds/assets/icon_128.png" width="112" alt="p2ds icon">

# Portal 2 × DeepSeek（p2ds）

**把 DeepSeek 大模型接进《传送门 2》——在游戏里对话、看图、读网页，甚至把它自己解谜。**

[![Version](https://img.shields.io/badge/version-v0.5.0--beta-blue)](RELEASE_NOTES.md)
[![Platform](https://img.shields.io/badge/platform-Windows%20%7C%20Portal%202%20x86-lightgrey)]()
[![License](https://img.shields.io/badge/license-MIT-green)](LICENSE)
[![API](https://img.shields.io/badge/API-DeepSeek%20Platform-4B6BFB)](https://platform.deepseek.com)

[功能](#功能) · [安装](#安装) · [第一次使用](#第一次使用) · [模型](#模型选择) · [用法](#用法) · [命令速查](#命令与变量速查) · [常见问题](#常见问题) · [自行编译](#自行编译) · [文档](#文档索引)

</div>

> **English**: An in-game AI assistant for *Portal 2*, powered by DeepSeek. Chat with the model without leaving the game, send it screenshots, ask it to read a web page, or hand the game over to an autonomous agent that observes, plans and actually solves test chambers. Windows + 32-bit Portal 2 only. This documentation is written in Chinese.

---

## 这是什么

`p2ds` 是一个 Source 引擎插件（单个 `p2ds.dll`）。加载后：

- 主菜单 / 暂停界面右下角多一个圆形按钮，点开就是**原生输入框的对话窗口**（中文输入法可用，历史自动存档）；
- 每次提问都会自动带上你**当前地图、坐标、朝向**，AI 不必问你「你现在在哪」；
- 让它玩的时候，它自己截图观察、规划路线、按键盘解谜——**你可以完全不动手**。

插件不改游戏文件、不内置任何账号信息：API Key 存在你自己的 `p2ds_content\settings.cfg` 里，对话历史 / 截图 / 笔记也全部留在本机。

## 功能

### 对话与攻略

- **游戏内对话框**：主菜单、暂停界面、合作菜单都能打开；原生输入框 + 中文输入法，Enter 发送，↑/↓ 翻历史；对话记录自动存盘，重启游戏接着聊。
- **深度思考（Deep Think）**：默认开启，AI 先推理再回答，适合问机制、问解法。
- **联网搜索（Search）**：走官方服务端工具 `deepseek_web_search`，命中的网页以 `[来源]` 列在回答末尾（最多 6 条）；**这些来源行不会被朗读出来**。开思考 = 官方「深度思考搜索」（多轮检索、会打开网页），关思考 = 普通联网搜索。
- **回答有格式纪律**：这是一块游戏内的聊天窗，不是文档——提示词要求它不写 `###` 标题、不加粗、不用 emoji、不堆项目符号，事实性问题一句话答完。

### 看图

- **识图**：截图直接发给支持看图的 **Flash** 模型，AI「看到」画面再回答。截图方式：输入框旁的 **Snap** 按钮、控制台 `p2ds_screenshot`、或 `p2ds_snap`（截图+发送一步完成）。
- **AI 自己要看图**：自动游玩时它会在需要时发 `<<SEE:>>` 让插件截图给它；当前模型若是 **Pro (No Vision)**，插件会拒绝并提示你切回 Flash。

### 让 AI 玩

- **自动游玩（autoplay）**：`p2ds_autoplay 1` 之后，AI 接管视角与操作：截图观察 → 规划路线 → 转身、走路、跳、蹲、按 E、放传送门、拿方块、放方块；卡住会自己后退重看。期间输入框锁定（防止误触），`p2ds_autoplay 0` 或 `p2ds_stop` 随时退出。
- **开发者回合制（`p2ds_devmode 1`）**：关掉自动观察，变成「它说一步、你回车一步」，调试关卡行为时用。

### 智能体工具（不用你手动转达）

| 协议 | 作用 | 例子 |
| --- | --- | --- |
| `<<RL:地图名>>` | 读关卡描述（`p2ds_content\level_description\`，只读） | `<<RL:sp_a1_intro1>>` |
| `<<R:文件名>>` | 读 `p2ds_content\files\` 里的笔记 | `<<R:notes.md>>` |
| `<<W:文件名>>` … `<<E>>` | 写笔记（覆盖式，上限 8 KB） | `<<W:notes.md>>` + 正文 + `<<E>>` |
| `<<C:命令>>` | 执行一条游戏控制台命令 | `<<C:ent_fire prop_button Press>>` |
| `<<SEE:>>` | 请求看当前画面（仅 Flash） | — |
| `<<FETCH:网址>>` | 抓取网页正文再回答 | `<<FETCH:https://example.com/doc` |
| `<<A:动作>>` | 自动游玩的动作行（走/转/跳/按 E…） | `<<A:forward 1.5>>` |

### 读网页

- AI 输出 `<<FETCH:网址>>`，插件调官方 `POST /v1/tools/fetch` 把网页正文（Markdown）抓回来交给它，然后它继续回答；你也可以控制台直接 `p2ds_fetch <网址>`。
- 正文最多 24 KB（超出截断）；文章、文档、wiki、GitHub 页面能读，**谷歌/百度首页、搜索结果页、要登录的、纯 JS 渲染的页面读不到**（服务端只返回正文 Markdown）。
- 每成功一次算一次计费（5 元/1000 次），开关 `p2ds_fetch`。

### 语音朗读（TTS）

- 设置页 **Speak Reply** 打开后，回复用官方语音合成念出来；**Volume** 音量（默认 100%）、**Voice** 音色（Stella 女声 / Tide 男声，切换时会念一句试听）。
- 只念正文：`<<A:...>>` 动作行、代码块、表格、来源链接都不念。
- **会被立刻打断**：你按住说话键、清空/切换对话、点 **Stop**，朗读马上停。
- 花钱看得见：每条回复打 `P2DS: tts text: ... N charge units`，累计行 `P2DS: tts total: ... (about 0.045 yuan)`。单次上限 `p2ds_tts_max_chars`（默认 300 计费字符，汉字算 2）。

### 语音输入（ASR）

- **绑键**：设置页 **Voice Key** 那一行点一下 → 直接按你想用的键（插件自己判断键名，`mouse3` / `v` / `f5` 都行，ESC 取消）；框宽随文字自适应，旁边 **Clear** 清空绑定。也可控制台 `bind "v" "+p2ds_voice"`。
- **按住说、松手发**：录音 → 上传官方语音识别 → 约 1-3 秒后识别文本**自动当提问发送**（`p2ds_asr_send 0` 改成只填进输入框）。单次录音上限 `p2ds_asr_max_sec`（默认 60 秒，接口上限 120）。
- **屏幕下方悬浮框**：录音中滚秒数 → 识别中 → 结果（识别文本 + 音频时长 + 识别耗时）留屏 6 秒；失败也把原因摆出来。`p2ds_asrbox 0` 关掉。
- 命令名带 `p2ds_` 前缀，与官方 `+voicerecord`（游戏内语音聊天）互不干扰，也不改你的 `config.cfg`。

### 关卡要点

- 进入新地图时把这一关的**标题 / 目标 / 关键机制**（描述前 3 行）打进控制台：`P2DS: level <地图名>` + `  | ...`；
- 本关**第一次**提问时自动把这段要点附在问题尾部，省掉 AI 先读关卡文件的一轮往返（同一关只附一次，`p2ds_levelbrief` 可关）。

---

## 系统要求

| 项目 | 要求 |
| --- | --- |
| 操作系统 | Windows 10 / 11（64 位系统运行 32 位游戏，正常） |
| 游戏 | Steam 版《传送门 2》（本体就是 32 位工程）；合作模式可用，部分功能在合作下不稳 |
| 账号 | DeepSeek API Key（[platform.deepseek.com](https://platform.deepseek.com)，需有余额） |
| 运行库 | 不需要（静态 CRT，不依赖 VC++ 运行库） |
| 网络 | 能访问 `api.deepseek.com` |

> 不支持 64 位游戏、Linux/macOS，以及魔改了引擎的整合版。

## 安装

### 方式 A：下载现成的 DLL（推荐）

1. 到 [Releases](https://github.com/313299525/Portal-2-Deepseek/releases) 下载最新的 `p2ds.dll`；
2. 复制到游戏根目录，例如 `D:\SteamLibrary\steamapps\common\Portal 2\`；
3. 启动游戏 → 打开控制台（默认 `~`）→ 输入 `plugin_load p2ds`；
4. 主菜单右下角出现圆形按钮 = 加载成功。

### 方式 B：自己编译

见[自行编译](#自行编译)。

### 卸载

`plugin_print` 查到编号 → `plugin_unload <编号>`；想把钩子一起还原干净就用 `p2ds_exit`（等价 SAR 的 `sar_exit`）。

## 第一次使用

1. 点右下角圆形按钮 → **Settings**；
2. 填 **API Key**（控制台等价 `p2ds_key <你的key>`）；
3. 点 **Test** 测连接，再点 **Save**；
4. 关掉设置，在输入框里提问即可。

两个建议立刻做的设置：

- **Update Prompts**：把内嵌的角色提示词刷新到 `p2ds_content\system_prompt.txt`。初次载入会自动生成；如果你自己改过那个文件，插件**不会**覆盖它（这是特性，方便你自定义人格）。
- **Voice Key**：想用说话代替打字就先绑个键（见上文「语音输入」）。

## 模型选择

| 设置页 | `p2ds_model` | 实际模型 | 看图 | 会话历史文件 |
| --- | --- | --- | --- | --- |
| **Flash**（默认） | `flash` / `1` | `deepseek-flash`（V4.1，1M 上下文） | ✅ Snap / 自动截图 / `<<SEE:>>` | `conversations\conv_vision_*.txt` |
| **Pro (No Vision)** | `pro` / `2` | `deepseek-v4-pro`（更强，纯文本） | ❌ 会被拒绝并提示切回 Flash | `conversations\conv_*.txt` |

> 看图本来就是 Flash 自带的能力，所以**不再单独设一个 Vision 选项**。旧配置里的 `vision` / `3` / `deepseek-v4-flash-vision-exp` 读进来一律当 **Flash**。
> 自动游玩期间模型锁定 Flash（它需要看图）。

## 用法

### 对话

圆形按钮打开窗口 → 底部输入框打字 → Enter 发送。**Clear** 停止当前输出。

### 深度思考与联网搜索

设置页 **Deep Think** / **Search** 两个开关（连左边的文字一起点也能切换），对应 `p2ds_thinking` / `p2ds_search`。提问前控制台会打一行 `P2DS: ask search=%d (settings badge %s, cvar %s, thinking=%d)`，一眼看出到底发了什么。

### 让 AI 读一个网页

在对话里说「读一下这个链接 <网址>」，或自己发 `p2ds_fetch https://...`。成功后控制台：`P2DS: fetch ok (N chars markdown, title=...)`；失败：`P2DS: fetch failed (HTTP 404, ...)`。

### 截图

- `p2ds_screenshot [名字]`：存到 `p2ds_content\screenshots\`（不写名字用时间戳，重名自动 _1/_2）；
- `p2ds_snap`：截图并立刻发给 AI（等价输入框旁的 Snap 按钮）。

### 自动游玩

`p2ds_autoplay 1` 开始，`p2ds_autoplay 0` 结束。开启时：强制 Flash 模型 + 独立会话（`conv_autoplay_*`）+ 输入框锁定 + 每轮结束自动截图回环。

---

## 命令与变量速查

### 控制台命令

| 命令 | 说明 |
| --- | --- |
| `p2ds_openui` | 打开 / 关闭设置弹窗 |
| `p2ds_ui_status` | 打印诊断：模型、音量、ASR、搜索参数、缓存命中、绘制统计等 |
| `p2ds_history` | 打印对话记忆（时间 / 关卡 / 提问 / 回复） |
| `p2ds_chat_clear` | 清空上下文，开新会话 |
| `p2ds_screenshot [名字]` | 截图到 `p2ds_content\screenshots\` |
| `p2ds_snap` | 截图并直接发给 AI（仅 Flash） |
| `p2ds_fetch <网址>` | 让 AI 读一个网页（官方 `/v1/tools/fetch`） |
| `p2ds_stop` | 停止当前输出；自动游玩中同时退出自动游玩 |
| `p2ds_wait <秒> <指令>` | 延迟执行一条控制台命令，如 `p2ds_wait 3 changelevel 4` |
| `p2ds_hold <秒> <+/->指令` | 按住某个 +/- 状态若干秒，如 `p2ds_hold 1 +forward` |
| `+p2ds_voice` / `-p2ds_voice` | 按住说话 / 松手识别（自己 bind 或设置页绑） |
| `p2ds_exit` | 还原钩子并完全卸载插件 |

### 变量 / 开关

| 变量 | 默认 | 说明 | 写进 cfg |
| --- | --- | --- | --- |
| `p2ds_key` | 空 | DeepSeek API Key | ✅ |
| `p2ds_model` | `flash` | `flash`(1) / `pro`(2) | ✅ |
| `p2ds_thinking` | `1` | 深度思考 | ✅ |
| `p2ds_search` | `0` | 联网搜索（服务端工具） | ✅ |
| `p2ds_tts` | `0` | 朗读回复 | ✅ |
| `p2ds_tts_volume` | `100` | 朗读音量 0-100 | ✅ |
| `p2ds_tts_voice` | `stella` | 音色 `stella` 女 / `tide` 男 | ✅ |
| `p2ds_tts_max_chars` | `300` | 单次朗读计费字符上限（汉字算 2，50-4000） | ✅ |
| `p2ds_asr` | `1` | 语音输入总开关 | ✅ |
| `p2ds_asr_send` | `1` | 识别后直接发送（0 = 只填输入框） | ✅ |
| `p2ds_asr_max_sec` | `60` | 单次录音上限秒数（1-120） | ✅ |
| `p2ds_asrbox` | `1` | 语音悬浮框 | ✅ |
| `p2ds_voice_key` | 空 | 说话热键（插件自动 bind / unbind） | ✅ |
| `p2ds_levelbrief` | `1` | 进关首问自动附带关卡要点 | ✅ |
| `p2ds_fetch` | `1` | 允许 AI 用 `<<FETCH:>>` 抓网页 | ✅ |
| `p2ds_autoplay` | `0` | 自动游玩（进游戏一律从关开始） | ❌ |
| `p2ds_devmode` | `0` | 开发者回合制（调试用） | ❌ |
| `p2ds_paintmode` | `0` | 绘制路径逃生阀（诊断用） | ❌ |

---

## 数据目录

插件加载时会在游戏根目录建 `p2ds_content\`：

```
Portal 2\
├─ p2ds.dll
└─ p2ds_content\
   ├─ settings.cfg               # API Key 与所有开关（明文，别外发）
   ├─ system_prompt.txt          # 普通模式提示词（可自行改，插件不覆盖）
   ├─ system_prompt_autoplay.txt # 自动游玩提示词
   ├─ conversations\             # 对话历史 conv_*.txt / conv_vision_*.txt / conv_autoplay_*.txt
   ├─ screenshots\               # 截图与 p2ds_snap 的产物
   ├─ files\                     # AI 可读写的笔记沙盒
   └─ level_description\         # 关卡要点（载入时从 DLL 释放）
```

## 花费

| 动作 | 官方计费 | 备注 |
| --- | --- | --- |
| 对话 / 识图 | 按 token | 每条回复打印 `P2DS: usage: in=.. out=.. cache hit=..` |
| 深度思考 | 思考 token 也计费 | 便宜模型 + 开思考，常比贵模型 + 不开更划算 |
| 联网搜索 | 5 元 / 1000 次成功请求 | 空结果不计费 |
| 读网页 | 5 元 / 1000 次成功请求 | 与搜索同价 |
| 语音朗读 | 3 元 / 万计费字符（限时 1.5），**汉字算 2 字符** | 默认上限 300 ≈ 150 汉字 ≈ 35 秒 ≈ 0.045 元 |
| 语音输入 | 0.78 元 / 小时音频（限时 0.39），按秒向上取整 | 说 10 秒 ≈ 0.002 元 |

> 价格摘自 DeepSeek 官方文档（2026-11），以[官方价格页](https://platform.deepseek.com/api-docs/zh-cn/pricing)为准。**自动游玩最费**（持续截图 + 请求），想省额度就别开它或改用 Flash。

## 常见问题

**Q：AI 说看不到画面 / 回答不了截图问题？**
A：看设置页 Model 是不是 **Pro (No Vision)**——它不接受图像输入。切到 **Flash**（默认，自带看图）再截图提问。

**Q：让它读一个网址，它说读不了？**
A：先确认 `p2ds_fetch` 没关（默认 1）。还不行是页面本身读不到：谷歌/百度首页、搜索结果页、要登录的、纯 JS 渲染的都抓不到（服务端只回 Markdown 正文）。文章、官方文档、wiki、GitHub 正常。控制台 `P2DS: fetch ok` / `P2DS: fetch failed (HTTP ...)` 会说明哪一步失败。

**Q：输入框没反应 / 卡在自动游玩？**
A：自动游玩期间输入框锁定是设计。`p2ds_autoplay 0` 或点 **Clear** 结束；还不行就 `p2ds_exit` 后重新 `plugin_load p2ds`。

**Q：提示 API Key 无效 / 连接失败？**
A：设置页 **Test** 测一遍；确认能连 `api.deepseek.com`；余额不足也会失败。

**Q：回答里只有一坨 `<|DSML| ...>` 标记，或者是空的？**
A：那是模型把别家框架的工具调用格式当正文吐出来了（插件并没有声明任何工具）。插件会剥掉这坨标记（控制台 `P2DS: WARNING: stripped ...`），整条只剩标记时会自动重发一次；仍失败就明确回一句「这一轮只收到了工具调用标记」，再问一次即可。

**Q：开了朗读但没声音？**
A：先看控制台有没有 `P2DS: tts first audio after ...`——有这行说明合成成功、问题在声卡/输出端；没有就多为 Key 无效或额度不足（会打 `P2DS: WARNING: tts http 4xx`）。`p2ds_tts_volume 0` 也是静音，`p2ds_ui_status` 的 `tts:` 行可以核对状态。

**Q：说话识别出来的中文是乱码？**
A：v0.5.0 已修（解析 ASR 返回的原始 UTF-8 时曾按字节逐个重新编码，导致「你好」变 `ä½ å¥½`）。升级到最新 DLL 即可。

**Q：进关时控制台一直刷 `P2DS: level: no description for bgmap`？**
A：v0.5.0 已修（去重状态没在「没有描述」这条路径更新，导致每帧重复打）。升级即可。

**Q：自动玩的时候撞墙 / 原地打转？**
A：它内置了自查规则（贴墙会后退、转向、重新观察），仍卡住可以 `p2ds_stop` 打断，手动走两步再说「继续」。

**Q：不满意 AI 的语气和长度？**
A：提示词是纯文本：改 `p2ds_content\system_prompt.txt`（或仓库里的 `p2ds/assets/system_prompt.txt`），或设置页点 **Update Prompts** 用内嵌版覆盖。

**Q：支持合作模式（2P）吗？**
A：可以运行，对话会附带两人的坐标；自动游玩这类单人向功能在合作模式可能不稳。

**Q：会被 VAC 封号吗？**
A：插件走的是 Source 引擎公开的插件接口（`plugin_load`），不改游戏文件、不注入其它进程，单人/合作 PvE 使用。**不要用它进任何竞技性/反作弊环境**，也不要用 `<<C:>>` 执行破坏他人体验的命令。

**Q：能装到别的 Source 游戏吗？**
A：不能，代码里的接口、UI 钩子、关卡描述都是按 Portal 2 写的。

## 自行编译

| 项目 | 说明 |
| --- | --- |
| IDE | Visual Studio 2026（工程用 `v145` 工具集；换机器可改 v142/v143，插件不链接引擎库，没有 ABI 顾虑） |
| 配置 | **Release \| Win32** |
| 语言 | C++20（`stdcpp20`） |
| 依赖 | 无第三方库；Portal SDK 头文件已由插件自己在 `p2ds/src` 里声明，**不需要另外下载 SDK** |
| 额外库 | `winhttp.lib` / `winmm.lib`（Windows SDK 自带） |

步骤：

1. 打开 `p2ds/p2ds.slnx`；
2. 选 **Release \| Win32** → 生成；
3. 生成后事件会把 `p2ds.dll` 复制到工程里写死的游戏目录（`p2ds/p2ds.vcxproj` 的 PostBuildEvent，**换机器要改路径**），随后自动用 `-hijack -console +plugin_load p2ds` 启动游戏，方便边编译边测；
4. 如果编译时游戏还开着、DLL 被占用，日志会打 `[p2ds] DLL copy failed` 且**不会**启动游戏——关掉游戏重编即可；
5. 提示词与关卡描述是**构建时自动生成**的（`p2ds/gen_prompt.ps1` / `p2ds/gen_levels.ps1` → `P2dsPromptData.hpp` / `P2dsLevelData.hpp`），不要手改这两个 hpp。

## 项目结构

```
Portal-2-Deepseek/
├─ p2ds/                    # Visual Studio 工程
│  ├─ src/                  # 全部源码（UI / 网络 / 语音 / 历史 / 文件沙盒 / 版本）
│  ├─ assets/               # 系统提示词、图标、关卡描述、scheme 参考
│  ├─ gen_prompt.ps1        # 提示词 -> P2dsPromptData.hpp
│  └─ gen_levels.ps1        # 关卡描述 -> P2dsLevelData.hpp
├─ docs/                    # 开发文档
├─ README.md                # 本文件
├─ RELEASE_NOTES.md         # 发布说明（每版新增 / 修复 / 已知问题）
├─ 项目总结.md               # 开发交接：架构、踩坑、决策与轮次记录
├─ 版本更新指南.md           # 升版本号与发版流程
└─ GIT-上传说明.md           # 上传到 GitHub 的步骤
```

## 文档索引

| 文档 | 内容 |
| --- | --- |
| [RELEASE_NOTES.md](RELEASE_NOTES.md) | 每个版本的新增 / 修复 / 已知问题 / 命令速查 |
| [项目总结.md](项目总结.md) | 交接文档：模块划分、协议、踩过的坑、每轮改动记录 |
| [docs/历史变更记录.md](docs/历史变更记录.md) | 逐轮完整变更记录（现象 → 根因 → 修法 → 教训） |
| [docs/渲染与绘制踩坑.md](docs/渲染与绘制踩坑.md) | Source 引擎 VGUI 自绘的坑与解法 |
| [docs/对话历史与上下文.md](docs/对话历史与上下文.md) | 会话历史、上下文压缩与文件格式 |
| [docs/v0.5.0-开发计划.md](docs/v0.5.0-开发计划.md) | v0.5.0 的功能清单与完成状态 |
| [docs/deepseek-api/](docs/deepseek-api/) | 用到的 DeepSeek 接口摘录与实测结论 |
| [版本更新指南.md](版本更新指南.md) | 怎么升版本号、写发布说明、打 tag |
| [GIT-上传说明.md](GIT-上传说明.md) | 开发目录 → GitHub 仓库的同步步骤 |

## 隐私与安全

- **API Key** 明文保存在 `p2ds_content\settings.cfg`，不要把该文件发给任何人；
- 对话历史、截图、笔记只存在你本机游戏目录，插件不上传任何本地文件；
- 对话内容会发送到 DeepSeek 服务生成回答（与网页版一致）；开朗读后**被朗读的正文**还会发到语音合成接口，开语音输入后**录的那段音频**会发到语音识别接口；
- 抓网页时，插件把网址发给 DeepSeek 服务端由它抓取，你的本机不直连目标网站。

## 已知限制

- 仅 **Windows + 32 位 Portal 2**；
- 自动游玩在合作模式、以及部分机关复杂的关卡里表现不稳；
- 联网搜索的 `[来源]` 依赖服务端回传，偶尔为空（服务端不一定每次都回 `server_tool_calls`）；
- 读网页只拿得到 Markdown 正文，谷歌/搜索结果页/登录墙/纯 JS 站点无效，正文超 24 KB 会截断；
- 朗读与语音输入都按官方接口计费，默认朗读是**关**的；
- 运行时提示词文件存在时不会被覆盖（想用新版内嵌提示词请点 **Update Prompts**）。

## 版本

| 版本 | 日期 | 主要内容 |
| --- | --- | --- |
| **v0.5.0-beta**（当前） | 2026-11-14 | 语音输入 ASR（按住说话 / 悬浮框 / 设置页绑键）+ 语音朗读 TTS + 关卡要点 + 回复提速 + 联网搜索改官方工具格式 + AI 读网页 `<<FETCH:>>` + 模型合并为 Flash / Pro (No Vision) + 回答更短更有格式纪律 |
| v0.4.0-beta | 2026-11-14 | 语音朗读（TTS）、适配官方新模型（`deepseek-flash` / `deepseek-v4-pro`）、联网搜索工具名更新、Responses API 参数校正 |
| v0.3.0-beta | 2026-08-24 | 截图命令、识图模式、Snap、自动游玩观察循环、UI 稳定性 |
| v0.2.0-beta | 2026-08-23 | 输入框原生化 + 中文输入法、绘制闪烁修复、合作模式适配 |
| v0.1.0-beta | 2026-08-22 | 首个公开 Beta |

## 许可

代码以 **MIT** 许可发布，见 [LICENSE](LICENSE)。

《传送门 2》与 Source 引擎及其素材版权归 Valve 所有；本插件不包含任何游戏资源，只通过引擎公开接口工作。DeepSeek API 的使用同样受 [DeepSeek 服务条款](https://platform.deepseek.com) 约束。

## 致谢

- **DeepSeek** —— 提供对话、识图、语音识别、语音合成与联网检索能力；
- **Valve / Portal 2** —— 一个足够老、足够好、接口足够开放的引擎；
- 以及每一个在实机里帮我找出「0.9 秒就停」「中文变乱码」「进关刷屏」的人。

## 免责声明

本项目仅供学习交流与单人娱乐。请勿用于多人作弊、破坏他人游戏体验，或违反 DeepSeek 服务条款与当地法律的用途。使用产生的 API 费用由使用者自行承担。
