<div align="center">

<img src="p2ds/assets/icon_128.png" width="112" alt="p2ds icon">

# Portal 2 × DeepSeek（p2ds）

**把 DeepSeek 大模型接进《传送门 2》——在游戏里对话、看图、读网页，甚至把它自己解谜。**

[![Version](https://img.shields.io/badge/version-v1.0.0--archive-blue)](https://github.com/313299525/Portal-2-Deepseek/releases)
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
- **界面配色可换**(v0.6.0): 设置页新增一行 **UI Color** 色相滑块(0..359, **默认 230 = 原来的蓝**), 拖一下整套界面一起换色 —— 顶部栏 / 设置弹窗 / 聊天卡片 / 自动游玩 HUD / 语音悬浮框同色; 拖动时实时预览, 松手才写进 `settings.cfg`(`p2ds_uicolor`); 下面还有一行 **Tone**(浓淡 0..100, **默认 50 = 现状**, 0 = 完全去彩的灰白界面, 100 = 最浓最深, 写 `p2ds_uitone`), 右侧 **Default** 按钮一键回蓝(230 + 50)。
- **深度思考（Deep Think）**：默认开启，AI 先推理再回答，适合问机制、问解法。
- **联网搜索（Search）**：走官方服务端工具 `deepseek_web_search`，命中的网页以 `[来源]` 列在回答末尾（最多 6 条）；**这些来源行不会被朗读出来**。开思考 = 官方「深度思考搜索」（多轮检索、会打开网页），关思考 = 普通联网搜索。
- **回答有格式纪律**：这是一块游戏内的聊天窗，不是文档——提示词要求它不写 `###` 标题、不加粗、不用 emoji、不堆项目符号，事实性问题一句话答完。

### 看图

- **识图**：截图直接发给支持看图的 **Flash** 模型，AI「看到」画面再回答。截图方式：输入框旁的 **Snap** 按钮、控制台 `p2ds_screenshot`、或 `p2ds_snap`（截图+发送一步完成）。
- **AI 自己要看图**：发 `<<SEE:文件名>>` 就能看 `screenshots\` 里的任意一张图（v0.6.0 起是**单跳**：那张图直接作为附图挂到下一轮，不再经识图模型转述成文字）；当前模型若是 **Pro (No Vision)**，插件会拒绝并提示你切回 Flash。
- **插话也带图**：自动游玩中按 Esc 暂停打字插话，那条消息会自动附上最近一张截图，问"你刚才为什么不往背后看"时它没法拿"看不了"搪塞。

### 让 AI 玩

- **自动游玩（autoplay）**：`p2ds_autoplay 1` 之后，AI 接管视角与操作：截图观察 → 规划路线 → 转身、走路、跳、蹲、按 E、放传送门、拿方块、放方块；卡住会自己后退重看。期间想插话就按 Esc 暂停、在输入框打一句回车（回车 = **插话**，它会先用 2~4 句说明刚才在做什么、为什么，然后继续玩，不会中断循环）；`p2ds_autoplay 0` 或 `p2ds_stop` 随时退出。
- **单跳看图（v0.6.0）**：自动观察拍到的截图**直接作为附图**挂进决策请求，模型一次就能看到原画面再给下一步动作 —— 不再先把图交给识图模型转述成文字再发一遍。每步耗时从 8~12 秒降到 3~5 秒。
- **进度看得见（v0.6.0）**：自动游玩时屏幕顶部一行 `AUTO PLAY   batch N   |   阶段`，阶段在 `thinking 2.3s` / `acting (3 keys held)` / `capturing screen` / `watching` / `waiting for you` 之间切换，右侧显示最近一批的原始动作。
- **记得上一眼看过什么（v0.6.0）**：最近几轮（`p2ds_frames`，默认 4）的截图会跟着各自那一轮一起发出去，AI 不再"每轮第一次睁眼"；每轮观察开头插件会报三个原始数值 —— 当前坐标、当前朝向 yaw、上一批实际位移(一步没走会被点名"基本没动 = 被挡住/没走成"); 房间归属与"该往哪走"不再由插件猜, 全部写在你自己的关卡描述里。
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
| `<<R:available_maps.txt>>` | 真实存在的地图名清单（启动时自动扫描，含 dlc1/2/3） | `<<R:available_maps.txt>>` |

### 读网页

- AI 输出 `<<FETCH:网址>>`，插件调官方 `POST /v1/tools/fetch` 把网页正文（Markdown）抓回来交给它，然后它继续回答；你也可以控制台直接 `p2ds_fetch <网址>`。
- 正文最多 24 KB（超出截断）；文章、文档、wiki、GitHub 页面能读，**谷歌/百度首页、搜索结果页、要登录的、纯 JS 渲染的页面读不到**（服务端只返回正文 Markdown）。
- 每成功一次算一次计费（5 元/1000 次），开关 `p2ds_fetch`。

### 换关 / 地图名

- 插件每次启动都会扫 `portal2\maps` 与 `portal2_dlc1/dlc2/dlc3\maps` 里的真实地图名, 去重写进 `p2ds_content\files\available_maps.txt`(控制台 `P2DS: maps: N name(s) scanned (portal2 + dlc1..3)`); 每关第一次提问时还会在消息末尾附一行 `[可用地图名 N 个]`。
- 所以「关卡描述清单里没有」不再等于「这张图不存在」—— `bgmap` 就在 dlc3 里、没有关卡描述。切图照旧: `<<C:changelevel 地图名>>`。
- 标记写歪也能执行: `<</C:changelevel bgmap>>`(多一个斜杠)现在同样会被执行; 认不出的标记行不再当正文显示给你看(控制台留一条 `P2DS: WARNING: unknown marker line (not executed)`)。
- 服务端偶发 `internal_error`(HTTP 200 但响应里没有 `choices`)现在会自动退避 1 秒 / 2 秒各重试一次, 不再让你白问一遍; 重试期间按 Stop 立刻收手。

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
- 本关**第一次**提问时自动把这段要点附在问题尾部，省掉 AI 先读关卡文件的一轮往返（同一关只附一次，`p2ds_levelbrief` 可关）；**v0.6.0 起附的是整份描述**（最多 16 KB，不再是前 3 行），所以把目标、房间坐标、机关规则写进 `level_description\<地图>.txt` 它就能直接看见。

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
- **UI Color**: 设置页第二根滑条, 换个颜色就换个心情(默认 230 = 蓝; 改坏了在控制台敲 `p2ds_uicolor 230` 就回来)。下面 **Tone** 是浓淡(默认 50; **0 = 灰白界面**, 100 = 最深最浓), 想变灰就把它拉到 0; 右侧 **Default** 一下把两根一起复位; 也能直接说颜色词: `p2ds_color skyblue` / `p2ds_color navy 80` / `p2ds_color tone 0`。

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

`p2ds_autoplay 1` 开始，`p2ds_autoplay 0` 结束。开启时：强制 Flash 模型 + 独立会话（`conv_autoplay_*`）+ 每轮结束自动截图回环（按 Esc 暂停后可以直接打字插话，回车即插话，不会退出自动游玩）。

---

## 命令与变量速查

### 控制台命令

| 命令 | 说明 |
| --- | --- |
| `p2ds_openui` | 打开 / 关闭设置弹窗 |
| `p2ds_welcome [reset]` | 再显示一次欢迎卡片(新版首次载入会自动显示一次, 任意键或 5 秒后消失); `reset` = 连「这个版本已经看过」的记录一起清掉, 下次载入重新出现 |
| `p2ds_ui_status` | 打印诊断：模型、音量、ASR、搜索参数、缓存命中、绘制统计等。`p2ds_ui_status 0` / `1` = 摘掉 / 装回插件装在引擎上的三处钩子(面板遍历 / 引擎 Paint / 输入)，用来判断某个渲染故障是不是插件造成的(`0` 期间插件界面与精灵全部停止绘制)；`p2ds_ui_status 2` = 钩子照挂但一笔不画(分辨"钩子本身"和"钩子里的绘制") |
| `p2ds_history` | 打印对话记忆（时间 / 关卡 / 提问 / 回复） |
| `p2ds_chat_clear` | 清空上下文，开新会话 |
| `p2ds_screenshot [名字]` | 截图到 `p2ds_content\screenshots\` |
| `p2ds_snap` | 截图并直接发给 AI（仅 Flash） |
| `p2ds_color <0..359 / 颜色单词> [0..100]` | 直接改界面配色(与设置页两根滑条同一套值): 越界数字 / 认不出的词 / 不在 0..100 的浓淡**直接忽视**(不改也不夹), 色相小数四舍五入到整度; 颜色词 **75 个**(纯色环 24 个 + 浅色 skyblue lightblue babyblue lavender mint peach coral lemon cream + 深色 navy cobalt denim forest olive gold brown burgundy maroon charcoal + 无彩 gray grey silver white charcoal black + 只改浓淡 pale muted vivid deep dark), 词自带浓淡, 命令行给的浓淡优先; `default` 回默认蓝 + 浓淡 50; `p2ds_color tone 30` 只改浓淡; 无参数打印当前 hue/tone 与完整词表 |
| `p2ds_sprite <子命令>`(另有二十多条等价的 `p2ds_sprite_*` 顶层命令, 输入 `p2ds_sprite_list` 全列) | 世界坐标精灵(立牌姿态, 会被墙、道具、实体挡住)。常用: `1`/`0`(与 `p2ds_sprite_on` / `_off` 等价, 状态写进 settings.cfg, 设置页也有开关) · `2`(屏幕 UI 模式: 不读相机、不做投影, 当 UI 图片画在所有面板上面, **主菜单里也看得见**; 左键拖着走是弹簧跟手, 甩快了会飞出去、撞屏幕边反弹、落地压一下, 轻点只弹一下; 命中区只认纹理的不透明部分, 所以它压在面板上时透明边下面的按钮照样能点; 坐标不落盘) · `say [秒] <文本>`(头顶气泡, 默认 6 秒 / 1..60, 无文本 = 关掉; 两种模式都能用, 不落盘) · `pin [场景名]`(把此刻坐标记成这张图的「进图摆一次」, 写进 `p2ds_content\scenes\<地图>.p2sc`) · `mat <路径>` · `height <单位>` · `fov <角度>` · `eye <单位>` · `stance <upright|camera>` · `occ <0|1>` / `occ glass <0|1>`(玻璃、水、栅栏这类透明面是否穿过, 默认穿过) / `occ surface`(诊断: 射线命中过哪些表面) · `follow <0..3>`(跟随: 关 / 正前方 / 同伴 / 看不见才追) · `horror <0|1>` 与 `horror_watson`(看不见就瞬移到你背后, 后者是福尔摩斯华生 bug 的复刻) · `nearmin <0..512>`(**近距离限制**, 默认 24: 精灵表面离眼睛不足这个距离时, 只把"画在哪里"往后推, 真实坐标与跟随/路线都不动; 贴到脸上时视角一动它会扭曲, 这条就是治这个; `0` = 关) · `alpha <0..100>`(世界里的立牌不透明度, 默认 **80%**; 屏幕 UI 模式 `2` 固定不透明 —— 半透明时逐带贴图的接缝会露出分割线) · `fade <start> [end] [floor%]`(**越近越淡**, 默认 180 → 72 单位渐变, 最淡保留 30%; 用的是推过之后的绘制距离, 所以贴脸时停在最淡那一档而不是淡到看不见; 不带 `<start>` 只打印, `0` = 关) · `zoom <0|1>`(跟随引擎缩放状态; 当前读不到引擎 fov, 见 docs/待办与搁置.md) · `status` / `diag` / `list`。第百二十五轮把大部分调参命令删掉、数值固化在代码里(第百六十六轮按玩家要求加回 `alpha` / `fade` 两条): 每帧采样 · 24 条遮挡带 · 画面变化驱动且至少每 100 ms 重算 · 遮挡到实体(其他玩家不挡) · 跟随 200 单位 · 恐怖跟随 320 单位 / 0.7 s |
| `p2ds_path_record [名字]` / `p2ds_path_play [名字]`(全部动作另有整条命令: `_record_start` / `_record_stop` / `_add` / `_del` / `_time` / `_save` / `_load` / `_files` / `_delete` / `_export` / `_use` / `_clear` / `_list` / `_stop` / `_mode` / `_speed`; 两段式 `p2ds_path <动词>` 同样有效 —— 引擎的 TAB 补全只认整条命令名) | 给世界精灵排一条路线(独立命令, 不挂在 `p2ds_sprite` 下面)。**日常只要两条**: `p2ds_path_record 名字` → 你自己走一遍 → **再敲一次同一条命令**就结束并自动存成那个名字(每 50 ms 采一次, 距上一点 <1 单位丢弃 = 站着不动不记点, 最多 512 点 = 25.6 秒; 实际落点在你显卡那一帧上, 60 fps 时是 50~66 ms 一档, 所以录出来的时间常见 0.06 / 0.07) · `p2ds_path_play 名字` 一步到位: 先读 `p2ds_content\paths\<名字>.p2dp`(找不到再找内置路线), 然后开始走。细调仍然全在: `add [x y z] [秒]` 手加一点(不填坐标 = 你脚下, 会向下打射线贴地) · `time <序号> <秒>` 改某一段的时长 · `save [名字]` / `load <名字>` / `files` / `delete <名字>` 管理 `p2ds_content\paths\<名字>.p2dp` —— **第百三十三轮起是二进制**(每点 9 字节: 3 个 1/4 单位 int16 相对坐标 + uint16 毫秒 + 1 字节标志, 文件头 22 字节, 512 点约 4.6 KB, 同样的 txt 约 15 KB; 老 `.txt` 仍然能读, 只是不再写) · `export [名字]` 把当前路线写成一个 C++ 数组(`.inc`), 贴进 `P2dsUi_14_Sprite.inc` 的 `g_BakedPaths[]` 重编译就成了**内置路线**, 之后 `use <名字>` 直接调, 不需要任何文件 · `list` / `del <序号>` / `clear` 管理 · `stop` 停下(留在原地, 点位保留) · `mode once|loop|ping-pong`(**默认 once**: 走到最后一点就停住留在那儿, 想循环得自己选) · `speed <单位每秒>` 只是兜底(默认 120, 8..400, 点上有时间就不看它)。**每个点存"到下一个点走多少秒"**: 录制时写进去的是你真实走这一段花的时间(所以走快的段就快, 走慢的段就慢, 站着不动那段不会被记成点), 缺省或无效时是 0.05 秒, 并沿用前一个点的值。走路径时**路径独占位置**(`play` 会把 follow / horror 关掉); **穿传送门录到的那一段是瞬移**: 判据是**段时长 = 0**(`p2ds_path time <序号> 0` 也能手标), 播放时先等一拍(0.05 s)再落点、不滑过去; 录制端负责决定哪一段是 0 —— 用上一段速度 + 允许的加速度(2500 u/s²)算出这一拍最多能走多远, xyz 三个轴分别比, 任何一个超了才写 0, 否则写真实时间, 录的是脚下地面所以跳/蹲不影响高度; 路线在内存里, 换图即清空(存过文件就能 `load` 回来); 卡片没有碰撞, 走进墙里会被遮挡挡掉一段 |
| `p2ds_input_isdown [0\|1]` | **诊断命令, 不是修复的一部分**: 鼠标漏进引擎已经修在窗口消息层(见 `p2ds\src\ui\P2dsUi_12_ChatInput.inc` 的 `GameWndProc`, 吞按下/抬起/按住期间的 `WM_MOUSEMOVE`), 这条命令只用来验"这个 build 的 `IInputSystem` 虚表动过没有"。不带参数 = 报状态(`isbuttondown hook=%d blocked=%u`, 正常应一直是 `0 0`); `probe` = 只读报告 + 码位名字表(**不调用任何猜测的槽位**); `patch` = 打补丁再立刻还原(实测 66 项, 复制/还原没问题); `1` 默认拒绝安装, 只有 `1 force` 能覆盖 —— **force 实测会崩**: 装上后引擎第一次调用进程就没了, 2026-11-30 已封死 |
| `p2ds_scene_*`(16 条: `_list` `_add` `_zone` `_when` `_do` `_set` `_on` `_off` `_del` `_test` `_save` `_load` `_panel` `_ui` `_pin` `_zones`) | **情境系统(第百五十一/一百五十三轮)**: 一张地图最多 16 个「情境」, 每个 = 一组条件 → 一串动作。条件: `zone`(立方体进出) / `map` / `timer after|every <秒>` / `look <lo> <hi>` 或 `look sprite` / `speed above|below|still <值>`, 组合方式 `all` 或 `any`; 动作: `cmd <命令行>` / `sprite 1|0|tex <名字>` / `warp player|x y z`。**条件是电平**: 组合从假变真那一拍触发一次, 再受 `refire`(冷却毫秒, 默认 5000)与 `max`(次数)限流; 动作级 `delay=<秒>` 与 `fires=<次数>`。典型四步: `p2ds_scene_add 客厅` → 站一角 `p2ds_scene_zone 客厅 A` → 站对角 `p2ds_scene_zone 客厅 B` → `p2ds_scene_when 客厅 zone` → `p2ds_scene_do 客厅 cmd p2ds_path_play 路线`, 之后走出走进盒子精灵就自己走(`_test` 不看条件直接跑一遍)。一图一份 `p2ds_content\scenes\<地图>.p2sc`(进图自动读; **改动只进内存**, 只有 `_save` 写盘; 旧版 `.bin` 还读得到, 下次存盘自动迁移; 不跨版本兼容)。**面板**: `p2ds_scene_panel [0|1]`(别名 `p2ds_scene_ui`) 或菜单栏 `Scene` 按钮(只在主菜单/暂停可见) —— 左侧情境列表、右侧条件与动作、底部四排按钮(新建/删除/开关/试跑/存盘/读盘、记角点 A/B、加五种条件、加三种动作、关闭)与一行文本输入(只收 ASCII, 中文名请用命令行敲); 第一排末尾的 **Pin** 按钮 = `p2ds_scene_pin`(把精灵此刻坐标记进这张图, 立刻写盘)。求值只在服务器帧, 暂停整轮冻结; 精灵关着时 `sprite`/`warp` 跳过并记原因。`ai`/`hud`/`walkto` 三种动作还没接。**每张图记住精灵摆位**: `p2ds_scene_pin [名字]`(默认名 `sprite`, 与 `p2ds_sprite pin` 同一件事) 把精灵此刻的坐标压成一条 `when map` + `do warp … fires=1` 的情境并立刻写盘 —— 之后每次进这张图, 精灵自动回到那个位置一次(同一张图读档、从菜单再进来都算)。**看得见盒子**: `p2ds_scene_zones [0|1]` 在世界里画出每个区域盒子的 12 条边(进区青 / 出区橙 / 两者白; 关掉的情境淡一半), 两个角点各一个小十字, 名字后面带 `已触发/上限`; 站在盒子里时整块变亮; **默认关**(开发者工具), 只有敲 `p2ds_scene_zones 1` 才画, 情境面板打开也不再自动出现; 暂停菜单盖上来时只收名字、框留着 |
| `p2ds_crosshair <子命令>` | **准星体系(第百六十四轮)**: 三种模式 —— `mode none`(**默认**, 插件一笔都不画, 引擎自己的准星原样留着)、`mode drawn`(自绘)、`mode texture`(用你自己的一张 `.vmt` 代替, 放在 `<游戏目录>\p2ds_content\materials\`(**插件自己的目录, 优先**)、或 `portal2_dlc3\materials\` / `portal2\materials\` 下(dlc1/2 也会找), 装之前会先在盘上确认存在。**装载由插件自己解码 vtf 上传**, 不经过引擎的材质搜索路径)。自绘: `style 0..3` 十字/点/十字+圆环/圆环, `len` / `gap` / `width` / `dot` / `alpha` / `outline` / `color 0..5`; 贴图: `tex <file.vmt>` + `texsize`(默认 64 像素; 选模式/换贴图会自动打开开关, 这两个值也存进 cfg); 另有 `on` / `off` / `reload` / `reset` / `save`。不带参打印当前全部参数。存档在 `p2ds_content\crosshair.cfg` |
| `p2ds_ent label [0\|1]` | 客户端版 `ent_text`: 每 200 ms 挑一次准星指着的实体, 在它头顶贴两行(客户端类名 / 坐标 + 朝向角)。引擎自带的 `ent_text` 是服务端命令, 打的是 Flags/Effects/LOS 这些客户端收不到的字段, 所以这里只画客户端确实有的 |
| `p2ds_ent [spec] [all]` | **实体数据探针(第百七十八轮, 只读)**: 把一个实体当前的样子打到控制台 —— 世界坐标、朝向角、`m_vecVelocity`、`m_fFlags`/`m_iEFlags`、`m_CollisionGroup`、`m_nSolidType`/`m_usSolidFlags`(只要这个 build 把 `m_Collision` 传给了客户端)、包围盒 `m_vecMins`/`m_vecMaxs`、`m_nModelIndex`、`m_iTeamNum`/`m_nSkin`/`m_iHealth`、`m_hOwnerEntity`/`m_hMoveParent`、`m_iName`。选法: 不带参 = 你自己 / `<下标>` / `near[:半径]` / `aim`(准星 120 px 内) / 类名子串(如 `floor_button`); `list [过滤]` = 这张图活着的类名; 加 `all` = 把整棵网络表逐字段列出(最多 300 行)。输出分成「本类自己声明的字段 / 碰撞 / flags」三段, 只在真有数据时出现, 缺的字段在末尾汇总一行 `not networked in this build: ...`, 不会崩; `overlay [spec]` = 只读探针, 打 `m_iOverlayID` 与引擎虚表候选槽位, `overlay clear [spec] <slot>` = 手工清掉引擎里那条绑定; `overlay guard [0|1]` = **自动修补(默认开)**: 钩住 `IClientNetworkable::Release`, 删 accessor 时自己先清绑定, 不用再手工敲 `clear`(第一版曾因复制的虚表少了 RTTI 那一格进图几秒就崩, 第二版连表头一起复制, 玩家 m05288 验过); 想退回旧行为敲 `p2ds_ent overlay guard 0`, 它会把还活着的实例虚表立刻还原 |
| `p2ds_crosshair_panel [0\|1]` / `p2ds_crosshair_ui [0\|1]` | 打开准星编辑面板(主菜单/暂停可见): 10 行控件 + 2 倍预览, `Reset` / `Save` / `X` 关闭; 与路线编辑器、情境面板互斥 |
| `p2ds_path_ui [0\|1]` / `p2ds_path_panel [0\|1]` | **开发者专用**(两个名字同一功能): 打开路线编辑器。左列是磁盘上的路线文件(选一个 → Load / Del), 右列是当前路线的点(选中 → Del pt / t ±0.05), 按钮 Rec / Play / Stop / Add(在你脚下加一点) / Clear / Mode / Export / Close, 标题栏右上角 **X** 关闭, **拖标题栏可以搬动面板**(位置记到本次运行结束, 默认居中), 底部是保存名字(点一下就能打字, 回车确认)。只在主菜单/暂停里出现, 但**重开暂停会自己回来**不需要重新敲命令; 我们自己打开设置弹窗时它会自动让位; 它只吃落在面板里的点击, **面板外的菜单栏/聊天/设置照常能点**; 所有动作都走和命令行同一份实现, 没有它也能用 `p2ds_path_*`; 菜单栏上 **Settings 左边多了一个 `Path Editor` 按钮**, 与这条命令同一个开关;**按下去菜单栏连同设置弹窗一起收起**(屏幕立刻换画面 —— 玩家 m08229 反馈不收起来就像按坏了), 关掉面板后菜单栏自己还回来 |
| `p2ds_path_mark [n] [0\|1]` / `p2ds_path_go` | **路线停靠点(第百三十八轮)**: 精灵走到标了停靠的点就停下等指令(不交出位置控制权, 所以它停在原地而不是飘回你身边); `p2ds_path_mark` 不给参数 = 给刚记下的最后一点打「停靠」, `p2ds_path_mark <第几点从 0 数> [0\|1]` 精确改; `p2ds_path_go` 让停在停靠点的精灵继续走。停靠点写进路线文件, 编辑器里也能按 `Stop pt: ON\|off` 与 `Go` 按钮操作(停靠点行显示 `[stop]` 且标黄) |
| `p2ds_precache <模型或材质名> [...]` | 让引擎当场预缓存一个模型/材质, 打印它返回的索引(`>=0` = 引擎接受了这个名字)以及调用前后的 `IsModelPrecached`(第七十九轮; 2026-11-29 从 `p2ds_precache_model` 改名) |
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
| `p2ds_fetch` | `1` | 允许 AI 用 `<<FETCH:>>` 抓网页（第百二十轮起是命令形式 `p2ds_fetch 1\|0`，不再是 ConVar；值仍写 settings.cfg） | ✅ |
| `p2ds_frames` | `4` | 每轮额外附带的最近截图张数（0-8，0 = 只带当前帧） | ✅ |
| `p2ds_uicolor` | `230` | 界面配色色相 0-359(0 红 / 60 黄 / 120 绿 / 180 青 / 230 蓝 = 默认 / 270 紫) | OK |
| `p2ds_uitone` | `50` | 界面配色浓淡 0-100(**默认 50 = 现在的样子**: 0 = 完全去彩的灰白界面 / 25 = 很淡 / 100 = 最浓最深); 越界的值直接忽视、不夹边界 | OK |
| `p2ds_unlockplayers` | `0` | **开发者指令**: `0` = 关(逐字节还原, 默认) / `1` = 把引擎人数上限抬到 **33**(引擎玩家数组本身就是 0..32 共 33 个槽位)。**不写 settings.cfg**(每次启动都是 0)、**不写 maxplayers**(服务器/map 开几个人就几个人, 多出的槽位不会自动生成玩家)。单人图一旦 >1 人, 引擎按多人规则跑(不能暂停, 单人脚本走多人分支)。需要启动参数 `-allowspectators`(后置事件已加) | ❌ |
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
A：游玩中游戏占着 WASD，输入框只在按 Esc 暂停后出现；想插话就暂停后打字回车（回车是插话，不是退出自动游玩）。要彻底退出用 `p2ds_autoplay 0` 或点 **Clear**；还不行就 `p2ds_exit` 后重新 `plugin_load p2ds`。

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
A：它内置了自查规则（贴墙会后退、转向、重新观察），而且**连续 2~4 轮一步没动时插件会强制脱困** —— 丢掉模型那一批动作，自己执行 `后退 900ms → 左转 90 度 → 前进 700ms`（控制台 `P2DS: autoplay: forced escape ...`），再把新坐标回传给模型；连 5 轮不动就停下报告等你。仍卡住可以 `p2ds_stop` 打断，手动走两步再说「继续」。

**Q：屏幕顶部那行 `AUTO PLAY  batch 7  |  thinking 2.3s` 是什么？**
A：v0.6.0 加的自动游玩进度条。`batch N` 是已经执行完的动作批数，竖线后面是当前阶段：`thinking`（模型在想，带已等秒数）、`acting (N keys held)`（正在按键）、`capturing screen`（截图）、`watching`（等画面静止）、`waiting for you`（开发者回合制在等你回车）。第二行是最近一批的原始动作。它只在自动游玩循环里出现，截图给模型看时会自动隐藏，不会污染画面。

**Q：不满意 AI 的语气和长度？**
A：提示词是纯文本：改 `p2ds_content\system_prompt.txt`（或仓库里的 `p2ds/assets/prompt/system_prompt.txt`），或设置页点 **Update Prompts** 用内嵌版覆盖。仓库侧说明见 `p2ds/assets/prompt/README.md`（两个提示词 + `ref\` 下的参考资料；参考资料运行时释放到 `p2ds_content\files\`，AI 按需读）。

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
3. 生成后事件会把 `p2ds.dll` 复制到工程里写死的游戏目录（`p2ds/p2ds.vcxproj` 的 PostBuildEvent，**换机器要改路径**），随后自动用 `-hijack -console -netconport 10000 +plugin_load p2ds` 启动游戏，方便边编译边测（`-netconport 10000` 会开一个远程控制台端口，外部工具可以不经游戏窗口直接发控制台命令；不想开就删掉这个参数）；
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
├─ docs/deepseek-api/       # 用到的 DeepSeek 接口摘录与抓取脚本
├─ README.md                # 本文件
└─ LICENSE                  # MIT
```

## 文档索引

| 文档 | 内容 |
| --- | --- |
| [docs/deepseek-api/](docs/deepseek-api/) | 用到的 DeepSeek 接口摘录与实测结论（官方文档镜像不入库，用里面的脚本现场抓） |
| [Releases](https://github.com/313299525/Portal-2-Deepseek/releases) | 每个版本的新增 / 修复 / 已知问题与下载 |

开发过程的内部文档（交接记录、踩坑、逐轮变更历史）不在本仓库，随源码维护在作者本地。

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
| **v1.0.0-archive（最终存档版·未完成）（当前）** | 2026-12-07 | 开发暂停时的最后一份源码快照：土豆传送枪嘴部光（AI 说话时亮/闪，只做亮度，颜色与手感未定稿）、材质只读探针 `p2ds_potato_mat`、修复 `P2dsNet.hpp/.cpp` 双 BOM 编译事故；未完成与未验证清单见仓库根 `通知.txt`。汇总 v1.0.0-initial 之后的全部改动 |
| **v1.0.0-initial**（初期体验版） | 2026-12-04 | 流式输出（正文逐字上屏 + 右上角独立思考窗口）；autoplay：静止 1 秒即回传、动作结束先等你一步、观察上下文加 `[手上]`、上下文按模式分档（普通 80 轮 / autoplay 48 轮）与更短的换关笔记、换关时上一关请求整体作废并强制压缩记忆；记忆：Files API `file_id` 挂图 + 模型自选 KEEP 重要截图 + 空间资源回收（用不上的截图连服务端副本一起删）；回血 / 摔落伤害做成插件变量；崩溃取证（堆体检默认开、报告写到 `crash\heap_last.txt`、`p2ds_heapcheck 2` 自检）；服务端安全层回答剥除；界面中文化第一批（autoplay 状态条 / 忙碌条 / 卡片按钮 / 输入框提示，`p2ds_lang` 默认 1 = 中文）。汇总第百五十九~两百零九轮 |
| **v0.8.0-beta** | 2026-12-01 | 情境系统：用「条件 → 动作」让精灵 / 命令 / AI 按位置·地图·时间·朝向自动触发 —— 15 条 `p2ds_scene_*` 命令 + 自带编辑器面板 + 每张图一份 `.p2sc` 存档（在每张图里 `p2ds_sprite pin` 记一次坐标，精灵就会自己在原地等着）。精灵新增**屏幕 UI 模式** `p2ds_sprite 2`（主菜单也看得见、左键可拖）+ 手感包（弹簧跟手 / 甩飞 / 落地压扁）+ 头顶说话气泡 `p2ds_sprite say` + 命中区只认不透明像素 + 换图不再自动贴脸。界面：欢迎卡片与控制台欢迎块、聊天卡片可拖 + 滚动条可拖 + 吞点击、scene 面板与路线编辑器统一版面。沙盒：shell 黑名单按词边界扩到 42 条、中文输出不再变问号、关机/睡眠/`quit` 普通模式先警告一拍再放行。 |
| v0.7.0-beta | 2026-11-16 | 工程结构：`P2dsUI.cpp`(11215 行) 拆成骨架 + 当时的 23 个片段(include 片段法, 逐字节等价)。汇总第六十~七十七轮: 崩溃黑匣子 v2 + 引擎命令改由服务器帧排队执行(第二次 map 必崩的根因) + 自动游玩第二三期 + 界面配色可换/浓淡可调 + 分辨率版面统一几何 + `p2ds_unlockplayers`(默认 0) + 世界精灵 `p2ds_sprite` |
| v0.6.0-beta | 2026-11-14 | Autoplay 优化第一期：自动观察改单跳看图（截图直接当附图，每步 8~12 秒 → 3~5 秒）+ 自动游玩进度 HUD |
| v0.5.0-beta | 2026-11-14 | 语音输入 ASR（按住说话 / 悬浮框 / 设置页绑键）+ 语音朗读 TTS + 关卡要点 + 回复提速 + 联网搜索改官方工具格式 + AI 读网页 `<<FETCH:>>` + 模型合并为 Flash / Pro (No Vision) + 回答更短更有格式纪律 |
| v0.4.0-beta | 2026-11-14 | 语音朗读（TTS）、适配官方新模型（`deepseek-flash` / `deepseek-v4-pro`）、联网搜索工具名更新、Responses API 参数校正 |
| v0.3.0-beta | 2026-08-24 | 截图命令、识图模式、Snap、自动游玩观察循环、UI 稳定性 |
| v0.2.0-beta | 2026-08-23 | 输入框原生化 + 中文输入法、绘制闪烁修复、合作模式适配 |
| v0.1.0-beta | 2026-08-22 | 首个公开 Beta |

## 许可

代码以 **MIT** 许可发布，见 [LICENSE](LICENSE)。

**虚拟形象素材不属于 MIT。** `p2ds_content\avatar\` 下的动画来自 [dsh-pet](https://github.com/PC2005-cloud/dsh-pet)，形象是社区二创的 DeepSeek「大肥鱼」（鲸鱼娘），**不是 DeepSeek 官方形象**，适用 **CC BY-NC-SA 4.0**（署名 · 非商业 · 相同方式共享）：

- 不得商用（收费、内购、赞助解锁、捆绑销售都不行）；
- 必须保留署名：上游 <https://github.com/PC2005-cloud/dsh-pet>；原型「溟月」出自 B 站 @上善无形，DeepSeek 版（女仆鲸鱼娘）设计出自 B 站 @ZipZipPipe；
- 改过的形象必须以同样的 CC BY-NC-SA 4.0 发布。

完整条款与上游声明见 [dsh-pet 仓库](https://github.com/PC2005-cloud/dsh-pet)；我们这边的义务由打包工具写进 `avatar\` 下自动生成的 `CREDITS.txt`，随素材一起分发。

《传送门 2》与 Source 引擎及其素材版权归 Valve 所有；本插件不包含任何游戏资源，只通过引擎公开接口工作。DeepSeek API 的使用同样受 [DeepSeek 服务条款](https://platform.deepseek.com) 约束。

## 致谢

- **DeepSeek** —— 提供对话、识图、语音识别、语音合成与联网检索能力；
- **[dsh-pet](https://github.com/PC2005-cloud/dsh-pet)** —— 屏幕精灵的物理手感、交互判定与气泡排版的参考来源；虚拟形象（大肥鱼 / 鲸鱼娘）的动画素材也来自这里（CC BY-NC-SA 4.0，非商用）；
- **B 站 @上善无形** —— 「溟月」原型作者；**B 站 @ZipZipPipe** —— DeepSeek 版（女仆鲸鱼娘）形象设计；
- **Valve / Portal 2** —— 一个足够老、足够好、接口足够开放的引擎；
- 以及每一个在实机里帮我找出「0.9 秒就停」「中文变乱码」「进关刷屏」的人。

## 免责声明

本项目仅供学习交流与单人娱乐。请勿用于多人作弊、破坏他人游戏体验，或违反 DeepSeek 服务条款与当地法律的用途。使用产生的 API 费用由使用者自行承担。
