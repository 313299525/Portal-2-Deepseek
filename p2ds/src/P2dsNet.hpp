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

// 对话请求中的一条消息(按数组顺序发送; 惯例: 系统提示词 -> 历史轮次 -> 当前提问)
struct ChatMessage {
    const char* role;   // "system" / "user" / "assistant"
    const char* text;   // UTF-8, 会被拷贝
};

// 启动一次对话请求. 所有参数都会被拷贝. 三条路线(参考 ds-chat 项目实现原理):
//   thinking - 深度思考: 开 -> "thinking":{"type":"enabled"}; 关 -> 显式 "disabled"
//   search   - 联网搜索: 走 Responses API(/responses + tools:[web_search]);
//              搜索+思考一次完成; 搜索+不思考用两步法(先只抓来源注入最后一条
//              用户消息, 再走 chat/completions 且 thinking=disabled, 绕开
//              "Responses API 强制思考")
// 返回 false 表示已有请求在跑.
bool StartChatRequest(const char* key, const char* model,
                      bool thinking, bool search,
                      const ChatMessage* messages, int messageCount);

// 轮询对话请求状态: 0=空闲 1=请求中 2=成功 3=失败.
int PollChatState();

// 强制取消进行中的对话请求(关闭 WinHTTP 请求句柄, 工作线程以失败结束;
// Clear 按钮"立即停止 AI 输出"用, 2026-08-22). 空闲时调用为无害空操作.
void CancelChatRequest();

// 对话回复文本(state=2 时有效; state=3 时为错误说明).
const char* GetChatReply();

// ---- 识图请求(2026-08-23, <<SEE:>> 用): 本地截图 -> base64 -> 视觉模型 -> 描述 ----
// 独立状态机/线程/取消句柄, 可与对话请求并行(模型选了 Vision 时主对话就是视觉模型,
// 文本模式下 <<SEE:>> 也会临时调视觉模型, 拿回文字描述入史).
bool StartVisionRequest(const char* key, const char* model, const char* imagePath,
                        const char* prompt);
// 轮询识图状态: 0=空闲 1=请求中 2=成功 3=失败(终态读取后自动复位).
int PollVisionState();
// 识图结果(state=2 时是描述文本; state=3 时是错误说明).
const char* GetVisionReply();
// 强制取消进行中的识图请求(关闭 WinHTTP 请求句柄, 工作线程以失败结束).
void CancelVisionRequest();

// 等待工作线程结束(卸载时调用).
void Shutdown();

} // namespace p2dsnet
