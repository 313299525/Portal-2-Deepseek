#pragma once

// ============================================================================
// P2dsNet -- DeepSeek API 访问(WinHTTP, 独立工作线程执行): 连接测试 + 对话请求
//
// 用法:
//   1. UI 点击 Test 按钮时调用 StartConnectionTest(key), key 会被拷贝;
//   2. 绘制循环里轮询 PollTestState(): 0=空闲 1=测试中 2=成功 3=失败;
//   3. 状态到达 2/3 后 GetTestMessage() 返回结果说明(英文, 游戏字体无中文字形);
//   4. 浮层输入框提问时调用 StartChatRequest(key, model, thinking, search, messages, count),
//      GameFrame 每帧轮询 PollChatState(), 成功后 GetChatReply() 取回复文本;
//   5. 插件卸载时调用 Shutdown() 等待工作线程退出, 防止 DLL 卸载后线程仍在执行.
// ============================================================================

namespace p2dsnet {

// 启动一次连接测试(GET https://api.deepseek.com/models). 返回 false 表示已有测试在跑.
bool StartConnectionTest(const char* key);

// 轮询测试状态: 0=空闲 1=测试中 2=成功 3=失败.
int PollTestState();

// 结果说明(state 为 2/3 时有效, 英文).
const char* GetTestMessage();

// 强制取消进行中的连接测试请求(2026-08-24, p2ds_exit 预取消/Shutdown 用;
// 与 CancelChatRequest 同款"谁取出谁关闭"互斥). 空闲时调用为无害空操作.
void CancelTestRequest();

// 等待全部工作线程退出(2026-08-24, p2ds_exit 用): 调用方应先取消全部请求再
// 等待, 保证 FreeLibrary 时没有任何本模块线程在跑. 每个线程最多等 timeoutMs;
// 超时打 WARNING 并返回 false(此时不应继续卸载).
bool WaitAllThreads(DWORD timeoutMs);

// 对话请求中的一条消息(按数组顺序发送; 惯例: 系统提示词 -> 历史轮次 -> 当前提问)
struct ChatMessage {
    const char* role;   // "system" / "user" / "assistant"
    const char* text;   // UTF-8, 会被拷贝
    // v0.6.0 (2026-11-14, 多帧历史): 可选附图(本地图片路径, 会被拷贝). 非空时这条消息的
    // content 变成 [{"type":"text"},{"type":"image_url"}] 数组, 模型自己看图.
    // 只给 user 消息用(官方: assistant 消息带图会 400). nullptr/"" = 纯文本.
    const char* image;
};

// 启动一次对话请求. 所有参数都会被拷贝. 单条路线(2026-11-14 按官方文档改为
// chat/completions, 旧的 /responses + 自写 SSE 路线已删除):
//   thinking - 深度思考: 开 = "reasoning_effort":"low"(2026-12-05 玩家 m09391 改: 普通轮只给
//              最浅一档, 思考与正文共用 max_tokens, 深档会把正文挤空); 关 = "thinking":{"type":"disabled"}
//   search   - 联网搜索: 在同一个 chat/completions 请求里声明
//              "tools":[{"type":"deepseek_web_search"}], 由服务端自己检索/开网页;
//              真正读过的网页从响应里 server_tool_calls[].calls[].sources[] 与
//              annotations[].url_citation 精确取(见 P2dsNet.cpp 的 CollectChatSources),
//              回答末尾自动附 [来源] 列表, 控制台打 P2DS: search sources: N.
//              开思考 = 官方"深度思考搜索"(多轮检索), 关思考 = 普通联网搜索
//   imagePath - 可选图片路径(v0.6.0, autoplay 单跳看图): 非空时把这张图以
//              image_url(data URL) 挂在**最后一条 user 消息**上, 模型自己看图后
//              直接决策——省掉旧流程"截图 -> 单独识图 API -> 文字描述 -> 决策"
//              的第二次网络往返。图片读不出来/服务端拒绝(400/413/422)时自动退回
//              纯文本重发一次, 不会让整轮失败。不支持看图的模型(Pro)不要传。
// 返回 false 表示已有请求在跑.
bool StartChatRequest(const char* key, const char* model,
                      bool thinking, bool search,
                      const ChatMessage* messages, int messageCount,
                      const char* imagePath = nullptr,
                      // 第百九十二轮: 记忆整理轮传 true —— 强制深度思考并用 reasoning_effort=max
// (普通轮不走这里: 它按 thinking 开关发 reasoning_effort=low, 见上面的注释)
                      bool forceDeepThink = false);

// 轮询对话请求状态: 0=空闲 1=请求中 2=成功 3=失败.
int PollChatState();

// 只读查询(第两百零八轮, 不消费终态):
//   ChatRequestPending: 现在能不能发新一轮(0 才可发; 2/3 说明结果还没被取走)
//   PeekChatState:      看一眼状态, 不把它复位 —— 绘制钩子用它在消费回复之前判断
bool ChatRequestPending();
int  PeekChatState();

// 强制取消进行中的对话请求(关闭 WinHTTP 请求句柄, 工作线程以失败结束;
// Clear 按钮"立即停止 AI 输出"用, 2026-08-22). 空闲时调用为无害空操作.
void CancelChatRequest();

// 对话回复文本(state=2 时有效; state=3 时为错误说明).
const char* GetChatReply();

// 本轮回复是否被输出上限截断(finish_reason=length, 第两百一十七轮): 读一次即清零.
// UI 在显示完这条回复之后调一次, 真有截断就在卡片上补一行说明 —— 否则玩家只看到
// 一句话说到一半, 既不知道自己把 max_tokens 设小了, 也不知道可以续问.
bool TakeChatReplyTruncated();

// ===== Files API(2026-12-03, 第百九十轮): 截图上传一次拿 file_id, 之后每轮只传 id =====
// 为什么要这个: 多帧历史每轮都把最近 N 张截图整张 base64 重发(4 张约 1.06 MB),
// 换成 id 后每轮只上传"本轮这一张新截图". 上传带 expires_after(1 小时), 服务端自动回收.
// 任何一步失败(上传失败 / 服务端不认 id)都退回内联 base64, 不会让整轮请求失败.
// p2ds_fileid 变更时由 P2dsUI 调 SetFileIdUploadEnabled; 默认开.
void SetFileIdUploadEnabled(bool on);
bool FileIdUploadEnabled();

// ===== 流式输出(2026-12-03, 第百九十九轮) =====
// 已收到的正文 / 思考(逐 delta 追加; 返回拷贝的字节数, 0 = 还没到). 请求结束后
// 仍用 GetChatReply() 取清洗过的完整回复(流式正文就是在那上面累积的).
int CopyChatStream(char* out, int cap);
int CopyChatReasoning(char* out, int cap);
// 正文已收到的字节数(>0 表示思考结束、正文开始)
int ChatStreamLength();
// 本次请求是否流式且仍在跑(UI 只在此时画"思考窗口"与卡片下方的流式正文)
bool ChatStreamLive();
// p2ds_stream: 关掉 = 一律非流式
void SetStreamEnabled(bool on);
bool StreamEnabled();

// 本进程累计: 上传次数 / 复用次数(状态行显示用)
void FileIdStats(int* uploads, int* reuses);

// ===== 空间资源回收(第两百零七轮, 玩家 m06075): 删掉已经用不上的截图 =====
// 玩家原话:「回收autoplay自己创建的截图 如果压缩对话时某些截图用不上了 直接删掉 不要占用
// 空间 同时释放FileAPI的截图内容」. 数据层(ChatHistory)只报告"这张图离开了视野", 这里负责
// 删服务端副本(DELETE /files/:id)+ 删本地文件, 全程在独立线程上做, 不占游戏帧.
// 入队一条待删的截图; key = 删除请求要用的 API key(空 = 只删本地文件).
void QueueScreenshotReclaim(const char* path, const char* key);
// p2ds_reclaim: false = 一条都不删(队列照收照丢, 文件全部留下)
void SetScreenshotReclaimEnabled(bool on);
bool ScreenshotReclaimEnabled();
// 本进程累计: 已释放 / 失败(服务端那份没删掉, 交给它自己的 TTL)
void ScreenshotReclaimStats(int* done, int* fail);

// ---- 识图请求(2026-08-23, <<SEE:>> 用): 本地截图 -> base64 -> 模型识图 -> 描述 ----
// 独立状态机/线程/取消句柄, 可与对话请求并行. 2026-11-14: 官方不再有独立视觉模型,
// deepseek-flash(V4.1) 内置图像理解, 调用方传 P2DS_API_VISION; 识图模式(Vision)
// 现在是"看图 + 独立会话历史"的模式概念, 不再换模型.
bool StartVisionRequest(const char* key, const char* model, const char* imagePath,
                        const char* prompt);
// 轮询识图状态: 0=空闲 1=请求中 2=成功 3=失败(终态读取后自动复位).
int PollVisionState();
// 识图结果(state=2 时是描述文本; state=3 时是错误说明).
const char* GetVisionReply();
// 强制取消进行中的识图请求(关闭 WinHTTP 请求句柄, 工作线程以失败结束).
void CancelVisionRequest();

// ---- 网页抓取(2026-11-14, AI 的 <<FETCH:url>> 与控制台 p2ds_fetch 用) ----
// 走官方原始接口 POST /v1/tools/fetch {"url"} -> {title, content(Markdown)};
// 抓取在服务端完成, 插件只负责把正文塞进上下文. 独立状态机/线程/取消句柄.
bool StartFetchRequest(const char* key, const char* url);
// 轮询抓取状态: 0=空闲 1=请求中 2=成功 3=失败(终态读取后自动复位).
int PollFetchState();
// 成功时的页面标题 / 正文(Markdown, 已截断到 24 KB; state=2 时有效).
const char* GetFetchTitle();
const char* GetFetchBody();
// 失败原因(state=3 时有效).
const char* GetFetchError();
// 强制取消进行中的抓取请求.
void CancelFetchRequest();

// 等待工作线程结束(卸载时调用).
void Shutdown();

} // namespace p2dsnet
