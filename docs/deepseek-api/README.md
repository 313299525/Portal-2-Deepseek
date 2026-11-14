# DeepSeek 官方 API 文档（本地镜像）

下载时间：2026-11-14
下载来源：https://api-docs.deepseek.com（官方站点每个页面都提供原始 Markdown，URL 末尾加 `.md` 即为该页原始文本，本站所有文件都是官方原文，未做任何改写）
本次关注重点：**2026-11-13 更新的语音能力 —— 语音识别（ASR）与语音合成（TTS）**；另外这次更新同时也是**模型换代**（旧 `deepseek-v4-flash`/vision-exp 下线 → `deepseek-flash`），p2ds 已于 2026-11-14 适配（**v0.4.0-beta**，开始编辑 2026-11-14 12:16，见下方「模型换代」小节）。

> 提示：这里是"原始资料库"，供以后查证参数与限制用。要更新内容请运行同目录的 `fetch-docs.ps1`（见文末），不要手改这些 .md。

## 目录结构

```
docs/deepseek-api/
├── README.md               ← 本文件：索引 + ASR/TTS 速查 + 接入要点
├── fetch-docs.ps1          ← 重新下载全部文档（中英双语，按站点路径落盘）
├── zh-cn/                  ← 中文版原文
│   ├── news/news261113.md              《DeepSeek 发布全家桶应用 API》(2026-11-13 官方新闻)
│   ├── guides/build_a_chatbot.md       用 V4.1-Flash 搭 Chatbot 的完整示例
│   ├── guides/asr.md                   ★ 语音识别指南（限制/错误/计费/限速）
│   ├── guides/tts.md                   ★ 语音合成指南（整段 + WebSocket 流式）
│   ├── api/asr.md                      ★ ASR 接口参考（OpenAPI 结构定义）
│   ├── api/tts.md                      ★ TTS 接口参考（OpenAPI 结构定义）
│   ├── quick_start/pricing.md          价格（含"语音价格"一节）
│   └── updates.md                      更新日志（2026-11-13 条目在此）
└── en/                     ← 英文版原文，路径与 zh-cn 完全一致
```

带 ★ 的四个文件是语音功能直接相关的必读件；新闻页和 updates.md 说明了这次更新的整体背景。

## 2026-11-13 这次更新讲了什么（和本项目相关的部分）

- V4.1-Flash（模型名 `deepseek-flash`）在 Messages / Responses / Chat Completions 里支持联网搜索（`deepseek_web_search`）、文件输入（PDF / Office / 图片）、阅读链接（`deepseek_read_url`）、模型安全（风控）四类内置能力。
- **语音能力以独立接口的形式开放**，不依附于对话接口：ASR 走 `POST /v1/tools/asr`，TTS 走 `POST /v1/tools/tts`（另有 WebSocket 流式）。也就是说 p2ds 这类第三方客户端可以直接调这两个接口，不需要经过 chat/completions。
- 官方示例代码：https://github.com/deepseek-ai/chat-demo ，在线 Demo：https://cdn.deepseek.com/chat-demo

### 同一次更新里的**模型换代**（p2ds 已按此适配，2026-11-14）

| 旧名（已下线） | 新名（现行） | 说明 |
| --- | --- | --- |
| `deepseek-v4-flash` | **`deepseek-flash`** | 默认模型，1M 上下文，**本身支持图像输入**，不再有独立的视觉模型 |
| `deepseek-v4-flash-vision-exp` | 无（并入 `deepseek-flash`） | 插件里的 Vision 只剩"模式"语义：同一模型 + `conv_vision_*` 独立历史 + Snap/<<SEE:>>；**v0.5.0 起连"Vision"这一项也没了**，设置页只剩 Flash / Pro (No Vision)，看图就是 Flash 自带 |
| `deepseek-v4-pro` | `deepseek-v4-pro` | 保留，能力更强但**不接受图像输入** |

- 联网工具改名：`web_search` → **`deepseek_web_search`**（聊天 / Responses 两条路线都用这个名）。
- `/responses` 的参数校正：思考开关用 `"reasoning":{"effort":"high"|"none"}`（旧 `thinking.type` 被忽略），输出上限用 `max_output_tokens`，`temperature` 也被忽略（别发）。
- 内置能力（V4.1-Flash 起）：联网搜索 `deepseek_web_search`、文件输入（PDF / Office / 图片）、读链接 `deepseek_read_url`、模型安全（风控）。
- 网页抓取已接入（2026-11-14）：插件调 `POST https://api.deepseek.com/v1/tools/fetch`，请求体 `{"url":"..."}`，响应 `{"title","content"}`（content 为 Markdown 正文）；url 必须含 host 的 http/https，长度 ≤ 8192，不能带用户名密码；计费 5 元/1000 次成功请求，QPS 25。聊天请求里同时声明了 `deepseek_read_url`（服务端只读最后一条用户消息里的链接）。
- p2ds 侧的落地：内部逻辑名只剩 `flash/pro`（**2026-11-14 v0.5.0 起 Vision 并入 Flash**，设置页两选一 Flash / Pro (No Vision)，旧值 `vision`/`3` 归一化成 Flash），发请求前由 `p2ds/src/P2dsUI.cpp` 的 `ApiModelName()` 兜底映射；版本号升 **v0.4.0-beta**（起草时曾记作 0.3.1-beta，发布前按用户要求统一到 0.4 版本线）；详见 `项目总结.md` 轮次索引第 34、35 轮 → `docs/历史变更记录.md`。

**给下一个 AI 的提醒**：这份镜像里 `updates.md`、`guides/build_a_chatbot.md`、`guides/vision.md`、`guides/responses_api.md` 是最值得逐段读的四篇；ASR/TTS 四篇只看 ★ 的即可，其余内容是重复的 OpenAPI 结构。

## ASR（语音识别）速查

原文：`zh-cn/guides/asr.md`、`zh-cn/api/asr.md`

| 项目 | 值 |
| --- | --- |
| 接口 | `POST https://api.deepseek.com/v1/tools/asr` |
| 鉴权 | `Authorization: Bearer <API_KEY>` |
| 请求体 | `multipart/form-data`，只有一个字段 `file`（音频二进制，必填） |
| 格式 | 16 位 PCM **WAV**（8000 / 16000 / 22050 / 24000 / 32000 / 44100 / 48000 Hz）或 **Ogg Opus**；格式按文件内容判断，不看扩展名 |
| 声道 | 单声道或双声道；**双声道只识别左声道** |
| 上限 | 文件 ≤ **8 MiB**；上传须在 **10 分钟**内完成；音频时长 ≤ **120 秒** |
| 语种 | 无参数，自动识别（zh / yue / en / ja / ko / de / fr / es / pt / it / ru / ar / hi / id / vi / th / tr / ms / fil / pl / hu 共 21 种） |
| 响应 | `{ "request_id": "...", "text": "今天上海的天气怎么样？", "duration_ms": 3200 }` |
| 错误码 | 400 格式不对或缺 file；408 上传超时；413 超 8 MiB；429 并发超限；503 繁忙；504 识别超时 |
| 计费 | 0.78 元 / 小时音频（限时 5 折 0.39 元），按秒向上取整 |
| 限速 | 每账号最多 50 个并发请求 |

要点：**整段上传、非流式**，没有"边说边出字"的接口；一句话想实时识别只能客户端自己切段（每段 ≤120 秒）反复请求。响应里 `duration_ms` 就是这次计费用的音频时长，可以拿来估算成本。

## TTS（语音合成）速查

原文：`zh-cn/guides/tts.md`、`zh-cn/api/tts.md`

### 整段合成（HTTP）

| 项目 | 值 |
| --- | --- |
| 接口 | `POST https://api.deepseek.com/v1/tools/tts` |
| 请求体 | `application/json`：`text`（必填）、`voice_id`、`format`、`filter_markdown` |
| text | 不能为空；最多 10,000 个**计费字符**；请求体 ≤ 64 KiB |
| voice_id | `stella`（海星，女声，默认）/ `tide`（暗潮，男声） |
| format | `wav`（默认，`audio/wav`）/ `pcm`（24 kHz、16 位有符号、单声道裸 PCM，`audio/pcm`） |
| filter_markdown | 默认 `true`，朗读前自动去掉 Markdown 标记 |
| 语种 | 无参数，按文本自动识别（zh / yue / en / ja / ko / ms / ar / id / th / vi） |
| 输出 | 响应体**边合成边流式返回**音频，单次请求最多 30 分钟音频 |
| 错误码 | 400 无可朗读文本或内容审核 `Content Exists Risk`；429 并发超限；503 繁忙；504 合成超时 |
| 计费 | 3 元 / 万字符（限时 5 折 1.5 元）；**一个汉字算 2 字符**，英文字母/数字/空格算 1 |
| 限制 | 不支持调速；中途断开视为失败，且不支持中断后续传 |

### WebSocket 流式合成（边生成边播）

- 地址：`wss://api.deepseek.com/v1/tools/tts`，可选查询参数 `voice_id`、`format`（默认 `pcm`，也可 `opus`）、`filter_markdown`。
- 鉴权两种：请求头 `Authorization: Bearer <KEY>`，或子协议 `Sec-WebSocket-Protocol: tts, bearer.<KEY>`。
- 文本分片发：`{"event":"text","text":"..."}` … 最后发 `{"event":"finish_text"}`。
- 音频以**二进制帧**回来；`pcm` 是 24 kHz/16 bit/单声道，`opus` 是不带容器的裸 Opus 包（不能直接存成 .ogg，需要自己封装或解码）。
- 结束时服务端发文本帧 `{"event":"finish","code":"success|invalid_input|content_filter|input_timeout|service_error","message":"..."}`。
- 限制：60 秒没收到文字就结束会话；单会话最长 30 分钟；单会话文字 ≤ 10,000 计费字符 / 64 KiB；服务端每 25 秒 ping 一次。
- 适用场景：模型还在生成回答时，把已生成的句子先送去合成，做到"边想边说"。

## 与本项目（p2ds / Portal 2 游戏内 AI 助手）的接入要点

接入状态（2026-11-14, v0.5.0-beta，语音输入/朗读/联网搜索三条都已按官方格式落地）：

- **TTS 已落地** —— 新模块 `p2ds/src/P2dsVoice.cpp`（864 行）+ `p2ds/src/P2dsVoice.hpp`，走整段 HTTP 接口 + `format=pcm`，边收边用 waveOut 播放（8 个 100 ms 缓冲轮转，`#pragma comment(lib, "winmm.lib")`）；设置页新增 **Speak Reply 开关（默认关）/ Volume 0-100（默认 100）/ Voice Stella·Tide 切换**，三项写 `settings.cfg`（`p2ds_tts` / `p2ds_tts_volume` / `p2ds_tts_voice`）；只念正文句子（`<<` 动作行、`#`/`|`/代码块/`---` 全部跳过），单次截断到 1000 计费字符。
- **ASR 已落地** —— 新模块 `p2ds/src/P2dsAsr.cpp`（844 行）+ `p2ds/src/P2dsAsr.hpp`：`waveInOpen` 16 kHz/16 bit/单声道 + 8×100 ms 缓冲录音，内存里拼 44 字节 WAV 头与 multipart 体，**全程不落盘**，`POST /v1/tools/asr` 后解析 `{"text","duration_ms"}`（含 `\uXXXX` 代理对）。玩家命令 `+p2ds_voice` / `-p2ds_voice`（按住说话、松手识别，刻意避开官方 `+voicerecord` 以免撞名），识别完默认**直接当提问发送**，`p2ds_asr_send 0` 改为只填输入框；单次时长由 `p2ds_asr_max_sec` 控制（默认 60，钳 1..120，上限受接口 120 秒/8 MiB 限制）；总开关 `p2ds_asr`。
- **联网搜索已改成官方 Chat Completions 联网工具** —— 2026-11-14：`p2ds/src/P2dsNet.cpp` 里旧的 `/responses` + 自写 SSE 路线（`BuildResponsesBody` / `PostResponsesSearch` / `ExtractOutputText` / `CollectSearchSources`）已整块删除。现在搜索 = 普通对话请求里多声明一个服务端工具：`"tools":[{"type":"deepseek_web_search"}]`，检索与上下文拼接全在服务端；来源从 `server_tool_calls[].calls[].sources[]` 与 `annotations[].url_citation` 结构化解析，回答末尾附 `[来源]` 前 6 条，控制台打 `P2DS: search sources: N` / `P2DS: search usage: search=.. fetch=.. image=..`。**开思考 = 官方深度思考搜索，关思考 = 普通联网搜索**；声明联网工具后 `temperature` 会被忽略，所以插件联网时干脆不发。计费 5 元/1000 次成功请求（无结果不计）。
- 网络层范式（两者共用）：`src/P2dsNet.cpp` 里用 `LoadLibrary` + 函数指针动态加载 **WinHTTP**（`WinHttpOpen/Connect/OpenRequest/SendRequest/ReceiveResponse/QueryDataAvailable/ReadData` 等，见 `src/P2dsNet.cpp:23-38`），`P2dsVoice.cpp` 复制了同一张函数指针表、同样不链接 winhttp.lib。ASR 接入可以照抄 TTS 的线程 + 请求骨架：
- **已知怪癖(2026-11-14 实测)**: `deepseek-flash` 偶尔会把 DSML 形式的工具调用标记(`<|DSML| invoke ...>`, 竖线可能是全角的 U+FF5C)当**正文**吐出来, 即使请求里没有任何 `tools` 声明。服务端不拦, 只能客户端防 —— p2ds 的做法见 `p2ds/src/P2dsNet.cpp` 的 `SanitizeReplyText()`(出口净化 + 整条只有标记时重发一次), 自己另写调用时也要在正文出口处过滤。

1. **上传（ASR）**（**已实现，见 `p2ds/src/P2dsAsr.cpp`**）：`multipart/form-data` 需要自己拼 body —— 边界串 + `Content-Disposition: form-data; name="file"; filename="speech.wav"` + `Content-Type: audio/wav` + 二进制音频 + 结尾 `--boundary--`，并显式设置 `Content-Type: multipart/form-data; boundary=...`。WinHTTP 的 `WinHttpSendRequest` 支持一次性传大 buffer（8 MiB 内无压力），不必分块。
2. **麦克风采集**（**已实现**：`waveInOpen` + `CALLBACK_EVENT` + 8×100 ms 缓冲，比 WASAPI 少一堆代码，16 kHz 够用）：Windows 上 16 kHz / 16 bit / 单声道 WAV 是 ASR 最省事的选择（采样率在允许列表内、文件也最小）。WASAPI 共享模式采集后自己写 RIFF 头即可；不要用双声道（只听左声道，白费一半带宽）。
3. **播放（TTS）**（**已实现，见 `p2ds/src/P2dsVoice.cpp`**）：`format=pcm` 拿 24 kHz/16 bit/单声道裸流，最适合"边收边播"（每次 `WinHttpReadData` 得到一块就直接喂给 `waveOutWrite` / WASAPI 渲染缓冲）；`wav` 则要等整个文件下完再交给 PlaySound，延迟明显。Portal 2 里若要"AI 说话"，还得注意游戏内语音相关的混音/字幕呈现位置。
> **坑（2026-11-14 实机踩过）**：TTS 的 `pcm` 响应体是 **chunked**，没有 `Content-Length` 可用来判尾，只能靠"读不到数据"判断结束。要点两条：① 任何 `WinHttpReadData` 调用都必须保证请求长度 > 0 —— `ReadData(h, p, 0, &got)` 会返回 TRUE + 0 字节，看起来和"响应体结束"一模一样，据此收尾会把剩余音频整段丢掉（p2ds 就是这样出现过"念半句就停"）；② 判尾用**探测读**：空闲约 400 ms 后做一次同步 `ReadData`，返回 TRUE + 0 字节才是官方"响应体已完整"的信号，返回 `ERROR_WINHTTP_TIMEOUT` 只当"暂时没数据"继续等。

4. **分段**：ASR 单请求 ≤120 秒、8 MiB，长语音必须自己切片；TTS 单请求 ≤10,000 计费字符，长回答要按句子切并排队播放。
5. **成本粗算**：TTS 一个汉字 2 字符，10,000 字符 ≈ 5,000 汉字 ≈ 1.5 元（限时价），一段 100 字的回答约 0.03 元；ASR 一小时音频 0.39 元（限时价）。

## 如何更新这些文档

在 PowerShell 里跑同目录脚本即可（会把中英文各 8 个页面重新拉一遍，覆盖旧文件）：

```powershell
powershell -ExecutionPolicy Bypass -File .\fetch-docs.ps1
```

想加新页面：把站点路径追加到脚本里的 `$pages` 数组。全部页面清单可以从 https://api-docs.deepseek.com/sitemap.xml 查（脚本也会顺手把 sitemap 存成 `_sitemap.xml`）。

**已经踩过的坑（别重复）**：

1. 中文页是 `https://api-docs.deepseek.com/zh-cn/<路径>.md`，英文页是 `https://api-docs.deepseek.com/<路径>.md` —— **英文是该站默认语言，没有 `/en/` 前缀**。写成 `/en/guides/asr.md` 会拿到 HTTP 200 + 前端 404 外壳 HTML（约 50 KB，一堆 `<!doctype html>`），看起来"下载成功"其实不是文档；`fetch-docs.ps1` 现在会把这种 HTML 结果判为失败并删掉。
2. PowerShell 里 `[System.IO.File]::WriteAllBytes(路径, $response.Content)` 是错的（$response.Content 是字符串，会被按字符转字节，中文直接炸）。用 `Invoke-WebRequest -OutFile` 落盘才是原始字节。

## 官方原文链接

- 新闻：https://api-docs.deepseek.com/zh-cn/news/news261113/
- ASR 指南：https://api-docs.deepseek.com/zh-cn/guides/asr
- TTS 指南：https://api-docs.deepseek.com/zh-cn/guides/tts
- 价格：https://api-docs.deepseek.com/zh-cn/quick_start/pricing
- 更新日志：https://api-docs.deepseek.com/zh-cn/updates
