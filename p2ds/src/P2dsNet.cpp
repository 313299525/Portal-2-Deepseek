#include "pch.h"
#include "P2dsNet.hpp"
#include "Console.hpp"
#include "P2dsCrash.hpp"
#include "P2dsHeap.hpp"

#include <winhttp.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <process.h>
#include <wchar.h>
#include <ctime>

// ============================================================================
// P2dsNet 实现 -- 运行时 GetProcAddress 获取 WinHTTP(不链接 winhttp.lib),
// 工作线程同步请求, 主线程轮询状态, 避免网络 IO 卡死游戏帧循环.
// 测试内容: GET https://api.deepseek.com/models + Authorization: Bearer <key>.
// 200=成功; 401=密钥无效; 402=余额不足; 其他=失败(含网络错误).
// ============================================================================

namespace p2dsnet {
namespace {

typedef void* (WINAPI* FnWinHttpOpen)(const wchar_t*, unsigned long, const wchar_t*, const wchar_t*, unsigned long);
typedef void* (WINAPI* FnWinHttpConnect)(void*, const wchar_t*, unsigned short, unsigned long);
typedef void* (WINAPI* FnWinHttpOpenRequest)(void*, const wchar_t*, const wchar_t*, const wchar_t*, const wchar_t*, const wchar_t* const*, unsigned long);
typedef int   (WINAPI* FnWinHttpAddRequestHeaders)(void*, const wchar_t*, unsigned long, unsigned long);
typedef int   (WINAPI* FnWinHttpSendRequest)(void*, const wchar_t*, unsigned long, void*, unsigned long, unsigned long, unsigned long*);
typedef int   (WINAPI* FnWinHttpReceiveResponse)(void*, void*);
typedef int   (WINAPI* FnWinHttpQueryDataAvailable)(void*, unsigned long*);
typedef int   (WINAPI* FnWinHttpReadData)(void*, void*, unsigned long, unsigned long*);
typedef int   (WINAPI* FnWinHttpQueryHeaders)(void*, unsigned long, const wchar_t*, void*, unsigned long*, unsigned long*);
typedef int   (WINAPI* FnWinHttpSetTimeouts)(void*, int, int, int, int);
typedef int   (WINAPI* FnWinHttpCloseHandle)(void*);

struct WinHttpApi {
    FnWinHttpOpen              Open = nullptr;
    FnWinHttpConnect           Connect = nullptr;
    FnWinHttpOpenRequest       OpenRequest = nullptr;
    FnWinHttpAddRequestHeaders AddRequestHeaders = nullptr;
    FnWinHttpSendRequest       SendRequest = nullptr;
    FnWinHttpReceiveResponse   ReceiveResponse = nullptr;
    FnWinHttpQueryDataAvailable QueryDataAvailable = nullptr;
    FnWinHttpReadData          ReadData = nullptr;
    FnWinHttpQueryHeaders      QueryHeaders = nullptr;
    FnWinHttpSetTimeouts       SetTimeouts = nullptr;
    FnWinHttpCloseHandle       CloseHandleFn = nullptr;
    bool loaded = false;
};

WinHttpApi g_Api;

bool LoadWinHttp() {
    if (g_Api.loaded) return true;
    HMODULE h = LoadLibraryA("winhttp.dll");
    if (!h) return false;
    g_Api.Open              = reinterpret_cast<FnWinHttpOpen>(GetProcAddress(h, "WinHttpOpen"));
    g_Api.Connect           = reinterpret_cast<FnWinHttpConnect>(GetProcAddress(h, "WinHttpConnect"));
    g_Api.OpenRequest       = reinterpret_cast<FnWinHttpOpenRequest>(GetProcAddress(h, "WinHttpOpenRequest"));
    g_Api.AddRequestHeaders = reinterpret_cast<FnWinHttpAddRequestHeaders>(GetProcAddress(h, "WinHttpAddRequestHeaders"));
    g_Api.SendRequest       = reinterpret_cast<FnWinHttpSendRequest>(GetProcAddress(h, "WinHttpSendRequest"));
    g_Api.ReceiveResponse   = reinterpret_cast<FnWinHttpReceiveResponse>(GetProcAddress(h, "WinHttpReceiveResponse"));
    g_Api.QueryDataAvailable = reinterpret_cast<FnWinHttpQueryDataAvailable>(GetProcAddress(h, "WinHttpQueryDataAvailable"));
    g_Api.ReadData          = reinterpret_cast<FnWinHttpReadData>(GetProcAddress(h, "WinHttpReadData"));
    g_Api.QueryHeaders      = reinterpret_cast<FnWinHttpQueryHeaders>(GetProcAddress(h, "WinHttpQueryHeaders"));
    g_Api.SetTimeouts       = reinterpret_cast<FnWinHttpSetTimeouts>(GetProcAddress(h, "WinHttpSetTimeouts"));
    g_Api.CloseHandleFn     = reinterpret_cast<FnWinHttpCloseHandle>(GetProcAddress(h, "WinHttpCloseHandle"));
    g_Api.loaded = g_Api.Open && g_Api.Connect && g_Api.OpenRequest &&
                   g_Api.AddRequestHeaders && g_Api.SendRequest &&
                   g_Api.ReceiveResponse && g_Api.QueryDataAvailable &&
                   g_Api.ReadData && g_Api.QueryHeaders &&
                   g_Api.SetTimeouts && g_Api.CloseHandleFn;
    return g_Api.loaded;
}

// ---- 共享状态(主线程轮询, 工作线程只写; message 先写, state 后置) ----
volatile LONG g_State = 0;    // 0=空闲 1=测试中 2=成功 3=失败
char          g_Message[128] = {0};
HANDLE        g_Thread = nullptr;

// 进行中的连接测试请求句柄(取消用, 2026-08-24): 工作线程创建请求后登记,
// 退出前"取出"; 主线程 CancelTestRequest 同样取出并关闭——与 g_ChatActiveReq
// 同款 InterlockedExchangePointer 唯一关闭者语义, 绝不双关.
// 之前测试线程没有取消机制: p2ds_exit 卸载时 Shutdown 只能干等它
// (最多 10s 超时), 超时后线程未退出就 FreeLibrary 会崩溃——这是
// "p2ds_exit 后游戏卡住然后崩溃" 的根因之一(2026-08-24 用户实测).
static volatile PVOID g_TestActiveReq = nullptr;

void Fail(const char* msg) {
    snprintf(g_Message, sizeof(g_Message), "%s", msg);
    InterlockedExchange(&g_State, 3);
}

unsigned __stdcall TestThread(void* param) {
    p2dscrash::SetThreadTag("net-test");
    p2dscrash::SetStage("TestThread: key test request");
    char* key = static_cast<char*>(param);

    if (!LoadWinHttp()) {
        Fail("WinHTTP unavailable (winhttp.dll failed to load)");
        free(key);
        return 0;
    }

    void* hSession = g_Api.Open(L"P2DS/1.0", 0, nullptr, nullptr, 0);
    if (!hSession) {
        Fail("Failed to init HTTP session");
        free(key);
        return 0;
    }
    g_Api.SetTimeouts(hSession, 5000, 5000, 5000, 8000);

    void* hConn = g_Api.Connect(hSession, L"api.deepseek.com", 443, 0);
    if (!hConn) {
        Fail("Cannot connect to api.deepseek.com");
        g_Api.CloseHandleFn(hSession);
        free(key);
        return 0;
    }

    const wchar_t* accept[] = { L"application/json", nullptr };
    void* hReq = g_Api.OpenRequest(hConn, L"GET", L"/models", nullptr, nullptr,
                                   accept, WINHTTP_FLAG_SECURE);
    if (!hReq) {
        Fail("Failed to create request");
        g_Api.CloseHandleFn(hConn);
        g_Api.CloseHandleFn(hSession);
        free(key);
        return 0;
    }

    // 登记请求句柄供主线程取消(2026-08-24, 与对话请求同款协议)
    InterlockedExchangePointer(&g_TestActiveReq, hReq);

    // Authorization: Bearer <key>(key 为 UTF-8, 转宽字符后加入请求头)
    char headerA[700];
    snprintf(headerA, sizeof(headerA), "Authorization: Bearer %s\r\n", key);
    wchar_t header[700] = {0};
    MultiByteToWideChar(CP_UTF8, 0, headerA, -1, header, 700);
    g_Api.AddRequestHeaders(hReq, header, static_cast<unsigned long>(-1L),
                            WINHTTP_ADDREQ_FLAG_ADD);

    // 计时(第九十轮): GET /models 只发一次, 分"握手+上传"与"等响应头"两段, 直接反映链路质量
    const ULONGLONG tAll0 = GetTickCount64();
    const int sendOkTest = g_Api.SendRequest(hReq, nullptr, 0, nullptr, 0, 0, nullptr);
    const ULONGLONG tSent0 = GetTickCount64();
    if (!sendOkTest) {
        ConsoleMsg("P2DS: connection test timing: send failed after %lu ms (DNS/TCP/TLS/upload)\n",
                   static_cast<unsigned long>(tSent0 - tAll0));
        Fail("Request failed (network error)");
    } else if (!g_Api.ReceiveResponse(hReq, nullptr)) {
        ConsoleMsg("P2DS: connection test timing: sent in %lu ms, no response headers for %lu ms\n",
                   static_cast<unsigned long>(tSent0 - tAll0),
                   static_cast<unsigned long>(GetTickCount64() - tSent0));
        Fail("No response from server");
    } else {
        const unsigned long msSend = static_cast<unsigned long>(tSent0 - tAll0);
        const unsigned long msFirst = static_cast<unsigned long>(GetTickCount64() - tSent0);
        unsigned long status = 0;
        unsigned long size = sizeof(status);
        unsigned long index = 0;
        g_Api.QueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, &index);
        if (status == 200) {
            ConsoleMsg("P2DS: connection test timing: send %lu ms, first byte %lu ms, total %lu ms\n",
                       msSend, msFirst, msSend + msFirst);
            snprintf(g_Message, sizeof(g_Message), "Connection OK (HTTP 200, %lu ms)",
                     msSend + msFirst);
            InterlockedExchange(&g_State, 2);
        } else if (status == 401) {
            Fail("Invalid API key (HTTP 401)");
        } else if (status == 402) {
            Fail("Insufficient balance (HTTP 402)");
        } else {
            char msg[64];
            snprintf(msg, sizeof(msg), "Connection failed (HTTP %lu)", status);
            Fail(msg);
        }
    }

    // 请求句柄统一"取出再关": 若已被主线程 CancelTestRequest 取走, 这里不重复关闭
    void* mine = InterlockedExchangePointer(&g_TestActiveReq, nullptr);
    if (mine) {
        g_Api.CloseHandleFn(mine);
    }
    g_Api.CloseHandleFn(hConn);
    g_Api.CloseHandleFn(hSession);
    free(key);
    return 0;
}

// ============================================================================
// 对话请求(POST /chat/completions)
// ============================================================================

// ---- 对话共享状态 ----
volatile LONG g_ChatState = 0;     // 0=空闲 1=请求中 2=成功 3=失败
// 2026-11-14 (v0.5.0): 2048 -> 24576. 2048 字节对中文只有约 680 字, 回答稍长就被劈在
// 中间(浮层显示半句 + 历史里存半句, 下一轮模型接着半句往下说)
char          g_ChatReply[24576] = {0};
HANDLE        g_ChatThread = nullptr;

// ---- 流式输出(第百九十九轮, 2026-12-03, 玩家要求) ----
// 官方 chat/completions 的 SSE: 每个事件一行 "data: {json}", 最后是 "data: [DONE]",
// 服务端空闲时会插入以 ":" 开头的注释行(keep-alive, 不是 JSON, 必须跳过).
//   delta.content            = 正文增量  -> 直接追加进 g_ChatReply(主线程边流边显示)
//   delta.reasoning_content  = 思考增量  -> 单独缓冲, 只给"思考窗口"看, 不进历史/不落盘
// 已发布长度用 Interlocked 写: 主线程只读到这里, 尾部半句它看不到, 也不会撕裂前面的字节.
char          g_ChatReasoning[24 * 1024] = {0};
static volatile LONG g_ChatReplyLen     = 0;   // g_ChatReply 已发布字节数
static volatile LONG g_ChatReasoningLen = 0;   // g_ChatReasoning 已发布字节数
static volatile LONG g_ChatStreaming    = 0;   // 本次请求 1 = 流式(p2ds_stream)
// 第两百一十七轮: 本轮回复是否被输出上限截断(finish_reason=length). UI 读一次即清零.
static volatile LONG g_ReplyTruncated    = 0;
static volatile LONG g_StreamEnabled    = 1;   // p2ds_stream 开关(0 = 一律非流式)
static volatile LONG g_StreamRejects    = 0;   // 连续被服务端拒(400/422)的次数

// 追加到流式缓冲(worker 线程唯一写者). 满了就丢前一半再追加 —— 思考可以很长,
// 我们要的是最近的内容(思考窗口只显示尾部).
static void StreamAppend(char* buf, volatile LONG* len, size_t cap, const char* src, size_t n) {
    if (!buf || !len || !src || n == 0 || cap < 64) return;
    LONG cur = *len;
    if (cur < 0) cur = 0;
    if (static_cast<size_t>(cur) + 1 >= cap) {
        const size_t half = cap / 2;
        size_t keep = cap - 1 - half;
        memmove(buf, buf + half, keep);
        // 第两百零八轮: 丢掉的那一半可能落在汉字中间(留下的首字节是 0x80-0xBF 续字节),
        // 收尾的 TruncateInvalidUtf8 见到非法首字节会把整条回复清空 —— 前移到合法边界.
        while (keep > 0 && (static_cast<unsigned char>(buf[keep]) & 0xC0) == 0x80) --keep;
        cur = static_cast<LONG>(keep);
        buf[cur] = 0;
    }
    size_t room = cap - 1 - static_cast<size_t>(cur);
    if (n > room) {
        n = room;
        // 截断点同样不能落在多字节字符中间(src[n] 是没被复制的那一个字节)
        while (n > 0 && (static_cast<unsigned char>(src[n]) & 0xC0) == 0x80) --n;
    }
    memcpy(buf + cur, src, n);
    cur += static_cast<LONG>(n);
    buf[cur] = 0;
    InterlockedExchange(len, cur);
}

// 正文流式增量: 连续换行折叠成一个('\n\n' -> '\n'), 与 FinalizeStreamReply 里
// CollapseRepeatedParagraphs 的口径一致. 不折的话流式期间每个空行都占一行高度,
// 收尾时被那次折叠抹平 ⇒ 文字"塌"一次; 玩家 m04258/m04315 报的就是这个.
static void StreamAppendCollapsed(char* buf, volatile LONG* len, size_t cap, const char* src, size_t n) {
    if (!buf || !len || !src || n == 0 || cap < 64) return;
    char norm[8192];
    while (n > 0) {
        const size_t take = (n < sizeof(norm) - 1) ? n : sizeof(norm) - 1;
        size_t q = 0;
        LONG cur = *len;
        if (cur < 0) cur = 0;
        bool prevNL = (cur == 0) || (buf[cur - 1] == '\n');   // 开头不留空行
        for (size_t i = 0; i < take; ++i) {
            const char c = src[i];
            if (c == '\n') {
                if (prevNL) continue;
                prevNL = true;
            } else {
                prevNL = false;
            }
            norm[q++] = c;
        }
        if (q > 0) StreamAppend(buf, len, cap, norm, q);
        src += take;
        n -= take;
    }
}

// 进行中的对话请求句柄(取消用, 2026-08-22): 工作线程创建请求后写入, 关闭前"取出";
// 主线程 CancelChatRequest 同样取出并关闭——InterlockedExchangePointer 保证
// 句柄只有一个关闭者(谁取出谁负责关闭), 绝不双关
static volatile PVOID g_ChatActiveReq = nullptr;

// 取消序号(v0.6.0, 2026-11-14): CancelChatRequest 每次 +1. 工作线程开工时记下当时的
// 值, 服务端错误自动重试前比对 —— 玩家按了 Stop/Clear 就不再重发, 否则"重试 2 次"
// 会让 Stop 之后还在后台偷偷花钱.
static volatile LONG g_ChatCancelSeq = 0;

// 关闭请求句柄(唯一关闭者语义): 若句柄已被主线程取走取消, 这里不再重复关闭
static void ChatReqDone(void* hReq) {
    if (InterlockedExchangePointer(&g_ChatActiveReq, nullptr) == hReq) {
        g_Api.CloseHandleFn(hReq);
    }
}

// 单次请求最多几条消息(2026-12-03 第百八十九轮之二): 原来是硬编码 120, 与
// `roles[128]` 配套; 64 轮窗口 = 1 + 64*2 + 1 = 130 条, 一到 60 轮就撞上限,
// `StartChatRequest` 直接 return false(不打任何日志), 上层只看到"已有请求在跑"。
// 现在放宽到 256, 数组与判定用同一个常量, 不许再各写一个数。
// 第百九十五轮窗口 64 -> 80 后的实际上限: 1(系统) + 保留图 8x2(16) + 历史 80x2(160) + 1(本轮) = 178 条,
// 仍在 256 以内; 以后抬窗口/抬 P2DS_KEEP_MAX 要回来重算这一行。
#define P2DS_CHAT_MAX_MESSAGES 256

struct ChatTask {
    char key[512];
    char model[128];
    bool thinking;       // 深度思考模式
    bool search;         // 搜索模式
    int  msgCount;
    char roles[P2DS_CHAT_MAX_MESSAGES];   // 每条消息一个角色码: 's'/'u'/'a'
    char* texts;         // malloc 拼接: 各消息文本依次以 \0 结尾
    // v0.6.0 (2026-11-14, autoplay 单跳看图): 可选图片, 挂在**最后一条 user 消息**上.
    // 为什么: 旧观察回环是"截图 -> 单独调一次识图 API 拿文字描述 -> 再决策", 两次网络
    // 往返加起来每步 8~12 秒; flash 本身原生多模态(chat/completions 的 image_url),
    // 把图直接塞进决策请求就只剩一次往返.
    char imagePath[MAX_PATH];
    // v0.6.0 (2026-11-14, 多帧历史): 每条消息一条附图路径, 依次以 \0 结尾(与 texts 同构).
    // 空串 = 这条消息不带图. 为什么: 只挂"当前这一帧"时模型每轮都是第一次看见画面,
    // 走两步就把路忘了; 最近几帧一起挂上, 它才有"刚才在哪 / 现在在哪"的连续感.
    char* images;
    bool noImages;    // true = 本次请求一张图都不挂(服务端拒图后的重发兜底)
    bool forceInline; // true = 本次请求不用 file_id, 全部内联 base64(file_id 被拒后的重发兜底)
    int  fileIdUsed;  // 本次 BuildChatBody 用 file_id 引用的图片张数
    // 2026-12-03: 记忆整理轮强制深度思考 + reasoning_effort=max. 设置页的 thinking
    // 开关对这类轮次无效(整理记忆是离线活, 宁可慢也要想全), 所以单独一个标志而不是复用 thinking.
    bool forceDeepThink;
    // 第百九十九轮: 本次请求走流式(SSE). 服务端不认流式时 ChatThread 就地关掉它重发一次.
    bool stream;
};

// 取第 idx 条消息的文本(texts 里顺序存放)
const char* TaskText(const ChatTask* t, int idx) {
    const char* p = t->texts;
    for (int i = 0; i < idx; ++i) p += strlen(p) + 1;
    return p;
}

// 取第 idx 条消息的附图路径(空串 = 这条消息不带图; noImages 时全部按空处理)
const char* MessageImage(const ChatTask* t, int idx) {
    if (!t->images || t->noImages) return "";
    const char* p = t->images;
    for (int i = 0; i < idx; ++i) p += strlen(p) + 1;
    return p;
}

// 本次请求实际要挂的图片张数(日志与拒图兜底判断用)
int CountChatImages(const ChatTask* t) {
    int n = 0;
    for (int i = 0; i < t->msgCount; ++i) {
        if (MessageImage(t, i)[0]) ++n;
    }
    return n;
}

// 释放 BuildChatBody 编好的每张图 base64
void FreeChatImages(char** b64s, int count) {
    if (!b64s) return;
    for (int i = 0; i < count; ++i) free(b64s[i]);
    free(b64s);
}

void ChatFail(const char* msg) {
    snprintf(g_ChatReply, sizeof(g_ChatReply), "%s", msg);
    InterlockedExchange(&g_ChatState, 3);
}

// JSON 字符串转义(双引号/反斜杠/控制字符)
void JsonEscapeInto(const char* src, char* dst, size_t dstCap) {
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 3 < dstCap; ++i) {
        unsigned char ch = static_cast<unsigned char>(src[i]);
        if (ch == '"') { dst[j++] = '\\'; dst[j++] = '"'; }
        else if (ch == '\\') { dst[j++] = '\\'; dst[j++] = '\\'; }
        else if (ch == '\n') { dst[j++] = '\\'; dst[j++] = 'n'; }
        else if (ch == '\r') { dst[j++] = '\\'; dst[j++] = 'r'; }
        else if (ch == '\t') { dst[j++] = '\\'; dst[j++] = 't'; }
        else if (ch < 32) continue;
        else dst[j++] = static_cast<char>(ch);
    }
    dst[j] = 0;
}

// 从 OpenAI 兼容响应里提取第一个 "字段名":"..." 字符串值(带转义解析).
// 字段名不含引号; 值为 null 等非字符串时继续找下一处同名字段.
bool ExtractField(const char* json, const char* field, char* out, size_t cap) {
    char key[64];
    snprintf(key, sizeof(key), "\"%s\"", field);
    const char* p = json;
    while ((p = strstr(p, key)) != nullptr) {
        p += strlen(key);
        while (*p == ' ' || *p == ':') ++p;
        if (*p != '"') continue;   // null / 非字符串: 找下一处
        ++p;
        size_t j = 0;
        while (*p && *p != '"' && j + 1 < cap) {
            if (*p == '\\') {
                ++p;
                if (!*p) break;
                char e = *p;
                if (e == 'n') out[j++] = '\n';
                else if (e == 'r' || e == 't') out[j++] = ' ';
                else if (e == 'u') {
                    out[j++] = '?';   // \uXXXX 简化(中文回复一般是原始 UTF-8, 不走这里)
                    if (p[1] && p[2] && p[3] && p[4]) p += 4;
                } else out[j++] = e;
                ++p;
            } else {
                out[j++] = *p++;
            }
        }
        out[j] = 0;
        return true;
    }
    return false;
}

// ============================================================================
// 对话请求辅助: 字符串提取 / 搜索来源收集 / 请求体构建 / POST 执行
// ============================================================================

// 提取一个 JSON 字符串值(调用前 *p 指向开引号之后), 返回解析出的长度
size_t ExtractJsonString(const char* p, char* out, size_t cap) {
    size_t j = 0;
    while (*p && *p != '"' && j + 1 < cap) {
        if (*p == '\\') {
            ++p;
            if (!*p) break;
            char e = *p;
            if (e == 'n') out[j++] = '\n';
            else if (e == 'r' || e == 't') out[j++] = ' ';
            else if (e == 'u') { out[j++] = '?'; if (p[1] && p[2] && p[3] && p[4]) p += 4; }
            else out[j++] = e;
            ++p;
        } else {
            out[j++] = *p++;
        }
    }
    out[j] = 0;
    return j;
}


// ============================================================================
// 联网搜索来源收集(2026-11-14, 官方 chat/completions 格式)
//
// 官方(guides/web_tools.md): 在 chat/completions 请求里声明
//     "tools":[{"type":"deepseek_web_search"}]
// 服务端就会自己联网检索/开网页, 并在同一次响应里回传:
//     message.server_tool_calls[].calls[].sources[]  {"type":"url","url":..,"title":..,"snippet":..,"site_name":..}
//     message.annotations[].url_citation            {"url":..,"title":..}
// 旧实现走 /responses 的 SSE, 只能在拼接好的 JSON 文本里"就近找 url", 常常 0 来源;
// 这里改成按 "url" 键精确收集(正文里出现的链接不是键, 不会误收).
// ============================================================================
struct SearchSource {
    char url[512];
    char title[256];
    char site[96];
    char snippet[512];
};

// 来源条数上限 / 对话响应缓冲(联网搜索一次可能回 20 次工具调用 + 摘要, 128 KB 会截断)
const int kMaxSearchSources = 8;
const size_t kChatRespCap = 512u * 1024u;

// 在 [p, winEnd) 窗口里取 "key":"值"(key 自带引号); 找不到返回 false
bool ExtractStringInWindow(const char* p, const char* winEnd, const char* key,
                           char* out, size_t cap) {
    out[0] = 0;
    const char* k = strstr(p, key);
    if (!k || k >= winEnd) return false;
    const char* v = k + strlen(key);
    while (*v == ' ' || *v == ':') ++v;
    if (*v != '"') return false;
    return ExtractJsonString(v + 1, out, cap) > 0;
}

// 从 chat/completions 响应里收集联网搜索来源(按 url 去重, 顺序即服务端返回顺序)
int CollectChatSources(const char* json, SearchSource* out, int maxSrc) {
    if (!json || !out || maxSrc <= 0) return 0;
    int n = 0;
    const char* p = json;
    while (n < maxSrc && (p = strstr(p, "\"url\"")) != nullptr) {
        p += 5;
        while (*p == ' ' || *p == ':') ++p;
        if (*p != '"') { ++p; continue; }
        char url[512];
        const size_t len = ExtractJsonString(p + 1, url, sizeof(url));
        if (len == 0 ||
            (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0)) {
            ++p;
            continue;
        }
        bool dup = false;
        for (int i = 0; i < n; ++i) {
            if (strcmp(out[i].url, url) == 0) { dup = true; break; }
        }
        if (dup) { p += len + 1; continue; }
        snprintf(out[n].url, sizeof(out[n].url), "%s", url);
        out[n].title[0] = 0;
        out[n].site[0] = 0;
        out[n].snippet[0] = 0;
        const char* win = p + len + 1;
        const char* winEnd = win + 700;   // 一条来源对象通常 200-500 字节
        ExtractStringInWindow(win, winEnd, "\"title\"", out[n].title, sizeof(out[n].title));
        if (!ExtractStringInWindow(win, winEnd, "\"site_name\"",
                                   out[n].site, sizeof(out[n].site))) {
            ExtractStringInWindow(win, winEnd, "\"snippet\"",
                                  out[n].snippet, sizeof(out[n].snippet));
        }
        ++n;
        p = win;
    }
    return n;
}

// 把来源附到回复末尾(游戏内显示 + 进历史). 只附前 6 条, 每条两行(标题 / 链接);
// 朗读会跳过这些行(见 P2dsUI.cpp 的 BuildTtsText 对 http 链接与[来源]行的过滤).
void AppendSourcesToReply(const SearchSource* srcs, int n, char* reply, size_t cap) {
    if (!srcs || n <= 0 || !reply || cap < 256) return;
    const int shown = (n > 6) ? 6 : n;
    size_t j = strlen(reply);
    if (j + 200 >= cap) return;
    j += static_cast<size_t>(snprintf(reply + j, cap - j,
                                      "\n\n[来源] 联网搜索命中 %d 页, 前 %d 条:\n",
                                      n, shown));
    for (int i = 0; i < shown && j + 400 < cap; ++i) {
        const char* title = srcs[i].title[0] ? srcs[i].title : "(无标题)";
        if (srcs[i].site[0]) {
            j += static_cast<size_t>(snprintf(reply + j, cap - j, "%d. %s -- %s\n",
                                              i + 1, title, srcs[i].site));
        } else {
            j += static_cast<size_t>(snprintf(reply + j, cap - j, "%d. %s\n", i + 1, title));
        }
        j += static_cast<size_t>(snprintf(reply + j, cap - j, "   %s\n", srcs[i].url));
    }
}

// 搜索回复落地后统一处理: 打日志(控制台看全文) + 附到回复末尾
void ApplySearchSources(const char* resp, char* reply, size_t cap) {
    SearchSource srcs[kMaxSearchSources];
    const int n = CollectChatSources(resp, srcs, kMaxSearchSources);
    ConsoleMsg("P2DS: search sources: %d\n", n);
    for (int i = 0; i < n; ++i) {
        ConsoleMsg("  [%d] %s | %s\n", i + 1, srcs[i].url, srcs[i].title);
    }
    // 2026-11-18(第九十一轮, 用户要求): 不再把来源列表附进回复——玩家只要答案,
    // 每次联网都在聊天窗刷 6 条标题+链接太长. 来源仍打在控制台上面几行(排查够用);
    // 需要恢复时把下面这行取消注释即可, AppendSourcesToReply 保持原样.
    // AppendSourcesToReply(srcs, n, reply, cap);
    (void)reply;
    (void)cap;
}

// 解析失败诊断: 把原始响应写到 DLL 同目录 p2ds_content\search_debug.txt
// (控制台只截前 400 字节, 看服务端到底回了什么得看文件)
void DumpSearchDebug(const char* data, size_t len) {
    char exe[MAX_PATH] = {0};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    char* slash = strrchr(exe, '\\');
    if (slash) *(slash + 1) = 0;
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%sp2ds_content\\search_debug.txt", exe);
    FILE* f = fopen(path, "wb");
    if (f) {
        fwrite(data, 1, len, f);
        fclose(f);
        ConsoleMsg("P2DS: raw reply saved to %s\n", path);
    }
}


// ---- SSE 增量解析(第百九十九轮) ----
// 只按 '\n' 切"完整行": 半行留在缓冲里等下次读; 每处理完一行立刻把换行还原,
// 因为原始 SSE 正文还要留给 LogUsage / 搜索来源收集(它们在这段文本里找字段).
struct SseState {
    size_t scan;   // 已处理到的字节偏移
    bool   done;   // 见过 "data: [DONE]"
};

// 在一段 JSON / SSE 行里找 "finish_reason": "<value>"(容忍冒号两侧空白与多行). 返回值真假.
// 第两百一十七轮: 之前只认 content_filter(见 LogUsage), length 这种"回答被截断"没人管 ——
// 玩家看到的是一句话说到一半就没有了, 既不知道是自己设的 max_tokens 太小, 也不知道可以续问.
static bool FinishReasonIs(const char* json, const char* value) {
    if (!json || !value) return false;
    const size_t vl = strlen(value);
    const char* p = json;
    while ((p = strstr(p, "\"finish_reason\"")) != nullptr) {
        p += 15;                                  // 跳过 "finish_reason" 这 15 个字符
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
        if (*p != ':') continue;
        ++p;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
        if (*p != '"') continue;
        ++p;
        if (strncmp(p, value, vl) == 0) return true;
    }
    return false;
}

static void SseConsume(char* resp, size_t total, SseState* st) {
    if (!resp || !st) return;
    char tmp[8192];
    while (st->scan < total) {
        char* base = resp + st->scan;
        char* nl = static_cast<char*>(memchr(base, '\n', total - st->scan));
        if (!nl) break;                       // 半行: 等下次读
        const size_t lineLen = static_cast<size_t>(nl - base);
        st->scan += lineLen + 1;
        const char saved = *nl;
        *nl = 0;
        size_t use = lineLen;
        // 行尾的 \r 与空格只是为了让解析好读, 解析完必须原样写回: 这段原始 SSE 文本
        // 还要交给 LogUsage / 搜索来源收集, 而它们是用 strstr 扫整块的 —— 留下一个 0
        // 就等于让它们只看见第一行.
        char tail[8] = {0};
        size_t tailLen = 0;
        while (use > 0 && tailLen < sizeof(tail) &&
               (base[use - 1] == '\r' || base[use - 1] == ' ')) {
            tail[tailLen++] = base[use - 1];
            base[--use] = 0;
        }
        if (strncmp(base, "data:", 5) == 0) {
            const char* p = base + 5;
            while (*p == ' ') ++p;
            if (strcmp(p, "[DONE]") == 0) {
                st->done = true;
            } else if (*p == '{') {
                if (FinishReasonIs(p, "length")) InterlockedExchange(&g_ReplyTruncated, 1);
                // 注意: ExtractField 找的是 ""content""(带引号), "reasoning_content" 不会误命中
                if (ExtractField(p, "content", tmp, sizeof(tmp)) && tmp[0]) {
                    StreamAppendCollapsed(g_ChatReply, &g_ChatReplyLen, sizeof(g_ChatReply), tmp, strlen(tmp));
                }
                if (ExtractField(p, "reasoning_content", tmp, sizeof(tmp)) && tmp[0]) {
                    StreamAppend(g_ChatReasoning, &g_ChatReasoningLen, sizeof(g_ChatReasoning),
                                 tmp, strlen(tmp));
                }
            }
        }
        for (size_t k = 0; k < tailLen; ++k) base[use + k] = tail[tailLen - 1 - k];
        *nl = saved;   // 还原原始 SSE 文本(尾部的 \r/空格在上面已逐字节写回)
    }
}

// 在 hConn 上执行一次 POST: 返回 HTTP 状态码(-1 = 网络错误); 响应体 0 结尾写入 outBuf
// 计时(2026-11-18, 第九十轮): 三个可选出参给出分段耗时, 用来区分"握手慢 / 服务端慢 / 读包慢"
//   outSendMs  = 发请求前 -> 请求体发完(DNS + TCP + TLS 握手 + 上传都算在这段)
//   outFirstMs = 发完 -> 收到响应头(服务端思考/联网搜索; 非流式时通常占大头)
//   outBodyMs  = 收到响应头 -> 响应体读完
// 通用 POST: 显式 contentType + 长度(多段表单是二进制, 不能靠 strlen)
int PostRaw(void* hConn, const wchar_t* path, const char* key, const char* contentType,
            const char* body, size_t bodyLen,
            char* outBuf, size_t outCap, size_t* outLen,
            int* outSendMs, int* outFirstMs, int* outBodyMs,
            const wchar_t* acceptType = L"application/json",
            SseState* sse = nullptr) {
    if (outSendMs) *outSendMs = -1;
    if (outFirstMs) *outFirstMs = -1;
    if (outBodyMs) *outBodyMs = -1;
    const wchar_t* accept[] = { acceptType, nullptr };   // 流式要求 text/event-stream
    void* hReq = g_Api.OpenRequest(hConn, L"POST", path, nullptr, nullptr,
                                   accept, WINHTTP_FLAG_SECURE);
    if (!hReq) return -1;
    InterlockedExchangePointer(&g_ChatActiveReq, hReq);   // 登记句柄(供主线程取消)
    char headerA[1200];
    snprintf(headerA, sizeof(headerA),
             "Content-Type: %s\r\nAuthorization: Bearer %s\r\n", contentType, key);
    wchar_t header[1200] = {0};
    MultiByteToWideChar(CP_UTF8, 0, headerA, -1, header, 1200);
    g_Api.AddRequestHeaders(hReq, header, static_cast<unsigned long>(-1L),
                            WINHTTP_ADDREQ_FLAG_ADD);
    const ULONGLONG tSend0 = GetTickCount64();
    int sendOk = g_Api.SendRequest(hReq, nullptr, 0, const_cast<char*>(body),
                                   static_cast<unsigned long>(bodyLen),
                                   static_cast<unsigned long>(bodyLen), nullptr);
    if (outSendMs) *outSendMs = static_cast<int>(GetTickCount64() - tSend0);
    if (!sendOk) {
        ChatReqDone(hReq);
        return -1;
    }
    const ULONGLONG tFirst0 = GetTickCount64();
    if (!g_Api.ReceiveResponse(hReq, nullptr)) {
        if (outFirstMs) *outFirstMs = static_cast<int>(GetTickCount64() - tFirst0);
        ChatReqDone(hReq);
        return -1;
    }
    if (outFirstMs) *outFirstMs = static_cast<int>(GetTickCount64() - tFirst0);
    const ULONGLONG tBody0 = GetTickCount64();
    unsigned long status = 0;
    unsigned long size = sizeof(status);
    unsigned long index = 0;
    g_Api.QueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                       WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, &index);
    // 读响应体: 优先按 Content-Length 精确读完(响应被截断会产生非法 UTF-8
    // 尾部——菱形问号——并随历史发给服务端导致 HTTP 400, 2026-08-20 实测);
    // 无 Content-Length(分块传输)时: 首字节前最多等 1 秒, 收到数据后再遇
    // 零数据最多等 2 秒
    unsigned long contentLen = 0;
    {
        unsigned long hsize = sizeof(contentLen);
        if (!g_Api.QueryHeaders(hReq,
                                WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &contentLen, &hsize, &index)) {
            contentLen = 0;
        }
    }
    size_t respLen = 0;
    size_t totalRead = 0;   // 流式会压实缓冲, "精确读满"只能看累计字节数
    unsigned long zeroWaits = 0;
    unsigned long maxZeroWait = 20;   // 首字节前: 最多 1 秒(20 x 50ms)
    for (;;) {
        if (sse && sse->done) break;   // 见到 data: [DONE] 就收工(无 Content-Length 时没有别的终点)
        if (contentLen > 0 && totalRead >= contentLen) break;   // 精确读完
        unsigned long avail = 0;
        if (!g_Api.QueryDataAvailable(hReq, &avail)) break;
        if (avail == 0) {
            if (++zeroWaits > maxZeroWait) break;
            Sleep(50);
            continue;
        }
        zeroWaits = 0;
        maxZeroWait = 40;             // 无 Content-Length 时: 最多再等 2 秒
        unsigned long chunk = (avail > outCap - respLen - 1)
                              ? static_cast<unsigned long>(outCap - respLen - 1) : avail;
        if (chunk == 0 && sse && respLen > 0) {
            // 流式: 缓冲满了就压实(丢掉已处理完的前缀), 腾出空间继续读 —— 否则
            // 长回答(SSE 带 JSON 包装, 比正文大好几倍)会在半路被截断
            const size_t keep = respLen - sse->scan;
            memmove(outBuf, outBuf + sse->scan, keep);
            respLen = keep;
            sse->scan = 0;
            chunk = (avail > outCap - respLen - 1)
                    ? static_cast<unsigned long>(outCap - respLen - 1) : avail;
        }
        if (chunk == 0) break;
        unsigned long read = 0;
        if (!g_Api.ReadData(hReq, outBuf + respLen, chunk, &read)) break;
        if (read == 0) break;
        respLen += read;
        totalRead += read;
        if (sse) {
            SseConsume(outBuf, respLen, sse);
            // 平时的压实阈值: 只保留还没处理过的尾巴, 原始文本够 LogUsage/来源收集用
            const size_t kStreamKeep = 192u * 1024u;
            if (respLen > kStreamKeep) {
                const size_t keep = respLen - sse->scan;
                memmove(outBuf, outBuf + sse->scan, keep);
                respLen = keep;
                sse->scan = 0;
            }
        } else if (respLen + 1 >= outCap) {
            break;
        }
    }    outBuf[respLen] = 0;
    if (outLen) *outLen = respLen;
    if (outBodyMs) *outBodyMs = static_cast<int>(GetTickCount64() - tBody0);
    ChatReqDone(hReq);
    return static_cast<int>(status);
}

// 纯 JSON 版(长度 = strlen): 对话补全/测试连接等走这里
int PostJson(void* hConn, const wchar_t* path, const char* key, const char* body,
             char* outBuf, size_t outCap, size_t* outLen,
             int* outSendMs = nullptr, int* outFirstMs = nullptr, int* outBodyMs = nullptr) {
    return PostRaw(hConn, path, key, "application/json", body, strlen(body),
                   outBuf, outCap, outLen, outSendMs, outFirstMs, outBodyMs);
}


// 构建 chat/completions 请求体.
//   extraForLastUser  非空时拼在最后一条 user 消息内容后
//   withSearch        true = 声明官方服务端联网工具 deepseek_web_search(2026-11-14)
// 官方(guides/web_tools.md): 声明该工具后 temperature/top_p/seed 等采样参数会被服务端
// 忽略, 所以搜索时不发 temperature; max_tokens 照常生效(限制的是每一步的输出长度).
// v0.6.0: 请求挂图用的两个小工具(定义在文件后部的 Base64Encode 先声明)
void Base64Encode(const unsigned char* src, size_t len, char* dst, size_t cap);

// 单张聊天附图上限(与识图路径同量级; 官方单图 32MiB / 请求体 48MiB, 这里保守)
const size_t kMaxChatImage = 8 * 1024 * 1024;
// 第百九十轮: 官方(zh-cn/guides/vision.md#限制)请求体 48 MiB, 内联图片计入该上限.
// 8 MB 单图 x 9 张(base64 后约 96 MB)理论上能撑爆, 所以再卡一个内联总量, 留 8 MB 给文本/JSON.
const size_t kMaxInlineTotal = 40 * 1024 * 1024;

// 按扩展名给 MIME(截图始终是 jpg, 其余是兜底)
static const char* ImageMimeFromPath(const char* path) {
    const char* dot = strrchr(path ? path : "", '.');
    if (dot) {
        if (!_stricmp(dot, ".png"))  return "image/png";
        if (!_stricmp(dot, ".webp")) return "image/webp";
        if (!_stricmp(dot, ".gif"))  return "image/gif";
    }
    return "image/jpeg";
}

// 读整个文件进堆缓冲(线程内调用; 调用方 free). 失败返回 nullptr.
static unsigned char* LoadImageFile(const char* path, size_t* outLen) {
    if (outLen) *outLen = 0;
    FILE* f = fopen(path, "rb");
    if (!f) return nullptr;
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsize <= 0 || static_cast<size_t>(fsize) > kMaxChatImage) {
        fclose(f);
        return nullptr;
    }
    unsigned char* buf = static_cast<unsigned char*>(malloc(static_cast<size_t>(fsize)));
    if (!buf) {
        fclose(f);
        return nullptr;
    }
    const size_t got = fread(buf, 1, static_cast<size_t>(fsize), f);
    fclose(f);
    if (got != static_cast<size_t>(fsize)) {
        free(buf);
        return nullptr;
    }
    if (outLen) *outLen = got;
    return buf;
}

// ===== Files API(2026-12-03, 第百九十轮): 截图上传一次, 之后每轮只传 file_id =====
// 官方(zh-cn/guides/files_api.md): POST /files  multipart(purpose=user_data + file) ->
// {"id":"file-api-..."}; 对话里用 {"type":"file","file_id":"..."} 引用(与 image_url 互斥,
// 此时 detail 被忽略). 图片单张 64 MiB, 单请求最多 600 张.
// 为什么要这个: 多帧历史每轮把最近 N 张截图整张 base64 重发(4 张约 1.06 MB, 8 张约 1.9 MB),
// 换成 id 后每轮只上传"本轮这一张新截图", 其余是几十字节; 有它 frames 8 才不至于把自己拖慢.
// 回收: 上传时带 expires_after[seconds]=3600(官方允许 3600..2592000), 服务端一小时自动删除;
// 本地按 3000 秒当过期(过期就重传), 正常路径基本不会撞上"id 已被删掉"的 400.
#define P2DS_FILE_MAX_IDS      512
#define P2DS_FILE_ID_CAP        96
#define P2DS_FILE_TTL_SECONDS 7200                       // 服务端保留 2 小时(官方允许 3600..2592000)
#define P2DS_FILE_LOCAL_TTL   (P2DS_FILE_TTL_SECONDS - 600)   // 本地缓存提前 10 分钟作废, 别拿到刚过期的 id

struct FileIdEntry {
    char path[MAX_PATH];
    char id[P2DS_FILE_ID_CAP];
    LONG uploadedAt;     // epoch 秒(0 = 未知, 按过期处理)
};

static FileIdEntry g_FileIds[P2DS_FILE_MAX_IDS];
static int  g_FileIdCount  = 0;      // 已填槽位(写满后从头覆盖最老的)
static int  g_FileIdNext   = 0;
static bool g_FileIdLoaded = false;
static bool g_FileIdOn     = true;   // p2ds_fileid: 默认开; 任何一步失败都退回内联 base64
static int  g_FileIdUploads = 0;
static int  g_FileIdReuses  = 0;
static int  g_FileIdRejects = 0;     // 服务端连续不认 file_id 的次数(2 次自动关)

static LONG FileIdNow() {
    return static_cast<LONG>(time(nullptr));
}

// p2ds_content\file_ids.txt: 一行一条 "<file_id>\t<epoch>\t<本地路径>"
static void FileIdCachePath(char* out, size_t cap) {
    char exe[MAX_PATH] = {0};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    char* slash = strrchr(exe, '\\');
    if (slash) *(slash + 1) = 0;
    snprintf(out, cap, "%sp2ds_content\\file_ids.txt", exe);
}

// 缓存表由聊天线程(上传 / 查 id)与回收线程(删除后剪条目)共用: 内存表 + file_ids.txt 的
// 每一次读写都要拿这把锁. 锁只包住内存操作与整份重写, 绝不包住网络请求.
static SRWLOCK g_FileIdLock = SRWLOCK_INIT;

// 不带锁的加载(调用方已持锁)
static void FileIdCacheLoadLocked() {
    if (g_FileIdLoaded) return;
    g_FileIdLoaded = true;
    char cachePath[MAX_PATH];
    FileIdCachePath(cachePath, sizeof(cachePath));
    FILE* f = fopen(cachePath, "rb");
    if (!f) return;
    char line[MAX_PATH + P2DS_FILE_ID_CAP + 32];
    int loaded = 0;
    while (fgets(line, sizeof(line), f)) {
        char* nl = strpbrk(line, "\r\n");
        if (nl) *nl = 0;
        char* tab1 = strchr(line, '\t');
        if (!tab1) continue;
        *tab1 = 0;
        char* tab2 = strchr(tab1 + 1, '\t');
        if (!tab2) continue;
        *tab2 = 0;
        const char* id   = line;
        const char* num  = tab1 + 1;
        const char* path = tab2 + 1;
        if (strncmp(id, "file-", 5) != 0 || !path[0]) continue;
        const int slot = g_FileIdNext;
        snprintf(g_FileIds[slot].path, sizeof(g_FileIds[slot].path), "%s", path);
        snprintf(g_FileIds[slot].id, sizeof(g_FileIds[slot].id), "%s", id);
        g_FileIds[slot].uploadedAt = static_cast<LONG>(atol(num));
        g_FileIdNext = (slot + 1) % P2DS_FILE_MAX_IDS;
        if (g_FileIdCount < P2DS_FILE_MAX_IDS) ++g_FileIdCount;
        ++loaded;
    }
    fclose(f);
    if (loaded > 0) {
        ConsoleMsg("P2DS: file: loaded %d cached id(s) from %s\n", loaded, cachePath);
    }
}

// 查已有 id(过期/时间未知的按没有处理); 返回空串 = 需要上传
static const char* FileIdFind(const char* localPath) {
    if (!localPath || !localPath[0]) return "";
    AcquireSRWLockExclusive(&g_FileIdLock);
    FileIdCacheLoadLocked();
    const LONG now = FileIdNow();
    const char* hit = "";
    for (int i = 0; i < P2DS_FILE_MAX_IDS; ++i) {
        if (!g_FileIds[i].path[0]) continue;
        if (_stricmp(g_FileIds[i].path, localPath) != 0) continue;
        if (g_FileIds[i].uploadedAt <= 0 || now - g_FileIds[i].uploadedAt >= P2DS_FILE_LOCAL_TTL) break;
        hit = g_FileIds[i].id;
        break;
    }
    ReleaseSRWLockExclusive(&g_FileIdLock);
    // 返回的是表内指针: 调用方(搭建请求体)只在同一次对话请求里用它, 而回收线程在
    // g_ChatState == 1 时不动这张表, 所以这里不需要更长的生命周期.
    return hit;
}

static void FileIdRemember(const char* localPath, const char* id) {
    AcquireSRWLockExclusive(&g_FileIdLock);
    FileIdCacheLoadLocked();
    for (int i = 0; i < P2DS_FILE_MAX_IDS; ++i) {
        if (g_FileIds[i].path[0] && _stricmp(g_FileIds[i].path, localPath) == 0) {
            snprintf(g_FileIds[i].id, sizeof(g_FileIds[i].id), "%s", id);
            g_FileIds[i].uploadedAt = FileIdNow();
            ReleaseSRWLockExclusive(&g_FileIdLock);
            return;
        }
    }
    const int slot = g_FileIdNext;
    snprintf(g_FileIds[slot].path, sizeof(g_FileIds[slot].path), "%s", localPath);
    snprintf(g_FileIds[slot].id, sizeof(g_FileIds[slot].id), "%s", id);
    g_FileIds[slot].uploadedAt = FileIdNow();
    g_FileIdNext = (slot + 1) % P2DS_FILE_MAX_IDS;
    if (g_FileIdCount < P2DS_FILE_MAX_IDS) ++g_FileIdCount;
    ReleaseSRWLockExclusive(&g_FileIdLock);
}

// 服务端不认这个 id(图被删/过期): 本地条目作废, 下一轮重新上传
static void FileIdDrop(const char* localPath) {
    if (!localPath || !localPath[0]) return;
    AcquireSRWLockExclusive(&g_FileIdLock);
    for (int i = 0; i < P2DS_FILE_MAX_IDS; ++i) {
        if (g_FileIds[i].path[0] && _stricmp(g_FileIds[i].path, localPath) == 0) {
            g_FileIds[i].path[0] = 0;
            g_FileIds[i].id[0] = 0;
            g_FileIds[i].uploadedAt = 0;
        }
    }
    ReleaseSRWLockExclusive(&g_FileIdLock);
}

// 整份重写 file_ids.txt(回收删除一条后剪枝用). 历史实现是纯 append, 所以被删掉的图会
// 留下一条永远用不上的行; 这里按内存表重写, 顺带把过期的行也带走. 调用方已持锁.
static void FileIdCacheRewriteLocked() {
    char cachePath[MAX_PATH];
    FileIdCachePath(cachePath, sizeof(cachePath));
    FILE* f = fopen(cachePath, "wb");
    if (!f) return;
    for (int i = 0; i < P2DS_FILE_MAX_IDS; ++i) {
        if (!g_FileIds[i].path[0] || !g_FileIds[i].id[0]) continue;
        fprintf(f, "%s\t%ld\t%s\n", g_FileIds[i].id,
                static_cast<long>(g_FileIds[i].uploadedAt), g_FileIds[i].path);
    }
    fclose(f);
}

// 一张图已经从服务端删掉了: 内存条目作废, 并把台账重写一遍(下一轮不会拿死 id 去请求)
static void FileIdForget(const char* localPath) {
    if (!localPath || !localPath[0]) return;
    AcquireSRWLockExclusive(&g_FileIdLock);
    bool hit = false;
    for (int i = 0; i < P2DS_FILE_MAX_IDS; ++i) {
        if (g_FileIds[i].path[0] && _stricmp(g_FileIds[i].path, localPath) == 0) {
            g_FileIds[i].path[0] = 0;
            g_FileIds[i].id[0] = 0;
            g_FileIds[i].uploadedAt = 0;
            hit = true;
        }
    }
    if (hit) FileIdCacheRewriteLocked();
    ReleaseSRWLockExclusive(&g_FileIdLock);
}

static void FileIdCacheAppend(const char* localPath, const char* id) {
    char cachePath[MAX_PATH];
    FileIdCachePath(cachePath, sizeof(cachePath));
    AcquireSRWLockExclusive(&g_FileIdLock);
    FILE* f = fopen(cachePath, "ab");
    if (f) {
        fprintf(f, "%s\t%ld\t%s\n", id, static_cast<long>(FileIdNow()), localPath);
        fclose(f);
    }
    ReleaseSRWLockExclusive(&g_FileIdLock);
}

// 把一张本地图片传到 Files API. 成功写 outId 返回 true; 失败一律 false(调用方内联 base64)
static bool UploadImageToFiles(void* hConn, const char* key, const char* localPath,
                               char* outId, size_t outCap) {
    outId[0] = 0;
    size_t imgLen = 0;
    unsigned char* img = LoadImageFile(localPath, &imgLen);
    if (!img) return false;
    const char* base = strrchr(localPath, '\\');
    base = base ? base + 1 : localPath;
    const char* mime = ImageMimeFromPath(localPath);
    const char* bnd  = "----P2DSFileBoundary93ba71";
    char head[768];
    const int headLen = snprintf(head, sizeof(head),
        "--%s\r\nContent-Disposition: form-data; name=\"purpose\"\r\n\r\nuser_data\r\n"
        "--%s\r\nContent-Disposition: form-data; name=\"expires_after[anchor]\"\r\n\r\ncreated_at\r\n"
        "--%s\r\nContent-Disposition: form-data; name=\"expires_after[seconds]\"\r\n\r\n%d\r\n"
        "--%s\r\nContent-Disposition: form-data; name=\"file\"; filename=\"%s\"\r\n"
        "Content-Type: %s\r\n\r\n",
        bnd, bnd, bnd, P2DS_FILE_TTL_SECONDS, bnd, base, mime);
    char tail[128];
    const int tailLen = snprintf(tail, sizeof(tail), "\r\n--%s--\r\n", bnd);
    const size_t total = static_cast<size_t>(headLen) + imgLen + static_cast<size_t>(tailLen);
    char* body = static_cast<char*>(malloc(total));
    char* resp = static_cast<char*>(malloc(8192));
    bool ok = false;
    if (body && resp) {
        memcpy(body, head, static_cast<size_t>(headLen));
        memcpy(body + headLen, img, imgLen);
        memcpy(body + headLen + imgLen, tail, static_cast<size_t>(tailLen));
        char ctype[128];
        snprintf(ctype, sizeof(ctype), "multipart/form-data; boundary=%s", bnd);
        size_t respLen = 0;
        const int status = PostRaw(hConn, L"/files", key, ctype, body, total,
                                   resp, 8192, &respLen, nullptr, nullptr, nullptr);
        if (status == 200) {
            const char* p = strstr(resp, "\"id\"");
            if (p) {
                p = strchr(p, ':');
                if (p) {
                    ++p;
                    while (*p == ' ' || *p == '\"') ++p;
                    const char* e = p;
                    while (*e && *e != '\"' && static_cast<size_t>(e - p) + 1 < outCap) ++e;
                    if (e > p) {
                        memcpy(outId, p, static_cast<size_t>(e - p));
                        outId[e - p] = 0;
                        ok = (strncmp(outId, "file-", 5) == 0);
                    }
                }
            }
            if (!ok) ConsoleMsg("P2DS: WARNING: file upload returned no id: %.160s\n", resp);
        } else {
            ConsoleMsg("P2DS: WARNING: file upload failed (HTTP %d) for %s - inline base64\n",
                       status, base);
        }
    }
    free(resp);
    free(body);
    free(img);
    return ok;
}

// 取(必要时上传)一条本地图片的 file_id; 任何失败返回 ""(调用方退回内联 base64)
static const char* FileIdFor(void* hConn, const char* key, const char* localPath) {
    if (!g_FileIdOn || !hConn || !key || !key[0] || !localPath || !localPath[0]) return "";
    const char* hit = FileIdFind(localPath);
    if (hit[0]) {
        ++g_FileIdReuses;
        return hit;
    }
    char id[P2DS_FILE_ID_CAP] = {0};
    const ULONGLONG t0 = GetTickCount64();
    if (!UploadImageToFiles(hConn, key, localPath, id, sizeof(id))) return "";
    ++g_FileIdUploads;
    ConsoleMsg("P2DS: file: uploaded %s -> %s (%lu ms, ttl %ds)\n",
               localPath, id, static_cast<unsigned long>(GetTickCount64() - t0),
               P2DS_FILE_TTL_SECONDS);
    FileIdRemember(localPath, id);
    FileIdCacheAppend(localPath, id);
    return FileIdFind(localPath);
}

// ===== 空间资源回收(第两百零七轮, 玩家 m06075): 删掉已经用不上的截图 =====
// 玩家原话:「回收autoplay自己创建的截图 如果压缩对话时某些截图用不上了 直接删掉 不要占用
// 空间 同时释放FileAPI的截图内容」. 数据层(ChatHistory)只报告"这张图离开了视野", 这里负责
// 两件慢事: DELETE /files/:id 删掉服务端那份, 然后删本地文件并把 file_ids.txt 里那行剪掉.
// 为什么单开一个线程: 删除要走网络(通常几百毫秒), 不能挂在游戏帧或聊天线程上.
// 安全门: 有对话请求在飞(g_ChatState == 1)时一律不动 —— 那一轮可能正在读同一张图,
// 也可能正在上传/复用 id; 队列里有东西但暂时不能动就等 120 ms 再看.
#define P2DS_RECLAIM_MAX 128
struct ReclaimItem {
    char path[MAX_PATH];
    char key[128];      // 删除请求要带 API key, 入队时从 UI 侧拷一份
};
static ReclaimItem     g_ReclaimQueue[P2DS_RECLAIM_MAX];
static volatile LONG   g_ReclaimHead = 0;   // 生产者(UI 线程)写
static volatile LONG   g_ReclaimTail = 0;   // 消费者(回收线程)写
static HANDLE          g_ReclaimThread = nullptr;
static volatile LONG   g_ReclaimStop = 0;
static volatile LONG   g_ReclaimOn   = 1;   // p2ds_reclaim: 0 = 只丢内存, 什么都不删
static volatile LONG   g_ReclaimDone = 0;
static volatile LONG   g_ReclaimFail = 0;

// DELETE /files/{id}: 200 = 删了, 404 = 服务端早就没有了(同样算成功), 其它 = 失败.
// 不走 PostRaw: 那个函数会把句柄登记成"当前对话请求"(g_ChatActiveReq), 而取消对话
// (CancelChatRequest)不该碰到回收线程的句柄 —— 两条线各管各的.
static int DeleteRemoteFile(void* hConn, const char* key, const char* id) {
    if (!hConn || !id || !id[0]) return -1;
    wchar_t wid[P2DS_FILE_ID_CAP] = {0};
    if (MultiByteToWideChar(CP_UTF8, 0, id, -1, wid, P2DS_FILE_ID_CAP) <= 0) return -1;
    wchar_t path[P2DS_FILE_ID_CAP + 16] = {0};
    lstrcpynW(path, L"/files/", P2DS_FILE_ID_CAP + 16);
    lstrcatW(path, wid);
    const wchar_t* accept[] = { L"application/json", nullptr };
    void* hReq = g_Api.OpenRequest(hConn, L"DELETE", path, nullptr, nullptr,
                                   accept, WINHTTP_FLAG_SECURE);
    if (!hReq) return -1;
    char headerA[256];
    snprintf(headerA, sizeof(headerA), "Authorization: Bearer %s\r\n", key ? key : "");
    wchar_t header[256] = {0};
    MultiByteToWideChar(CP_UTF8, 0, headerA, -1, header, 256);
    g_Api.AddRequestHeaders(hReq, header, static_cast<unsigned long>(-1L), WINHTTP_ADDREQ_FLAG_ADD);
    if (!g_Api.SendRequest(hReq, nullptr, 0, nullptr, 0, 0, nullptr) ||
        !g_Api.ReceiveResponse(hReq, nullptr)) {
        g_Api.CloseHandleFn(hReq);
        return -1;
    }
    unsigned long status = 0;
    unsigned long size = sizeof(status);
    unsigned long index = 0;
    if (!g_Api.QueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, &index)) {
        status = 0;
    }
    // 把响应体排空: 不读就走, 关闭句柄时可能让服务端看到一次中断
    char sink[512];
    for (;;) {
        unsigned long avail = 0;
        if (!g_Api.QueryDataAvailable(hReq, &avail) || avail == 0) break;
        unsigned long got = 0;
        if (!g_Api.ReadData(hReq, sink, static_cast<unsigned long>(sizeof(sink)), &got) || got == 0) break;
    }
    g_Api.CloseHandleFn(hReq);
    return static_cast<int>(status);
}

// 回收线程: 取一条 -> 删服务端那份 -> 删本地文件 -> 剪掉台账里那一行
static unsigned __stdcall ReclaimThread(void* param) {
    (void)param;
    p2dscrash::SetThreadTag("net-reclaim");
    void* hSession = nullptr;
    void* hConn = nullptr;
    for (;;) {
        if (g_ReclaimStop) break;
        const LONG head = g_ReclaimHead;
        const LONG tail = g_ReclaimTail;
        if (head == tail) {   // 队列空了: 把连接收起来, 等下一批(不占着 TLS 连接)
            if (hConn) { g_Api.CloseHandleFn(hConn); hConn = nullptr; }
            if (hSession) { g_Api.CloseHandleFn(hSession); hSession = nullptr; }
            Sleep(120);
            continue;
        }
        if (g_ChatState == 1) {   // 有对话请求在飞: 它会读图/复用 id, 等它落地
            Sleep(120);
            continue;
        }
        if (g_ReclaimOn == 0) {   // p2ds_reclaim 0: 队列照收照丢, 但一个文件都不碰
            InterlockedExchange(&g_ReclaimTail, tail + 1);
            continue;
        }
        ReclaimItem item;
        memcpy(&item, &g_ReclaimQueue[tail % P2DS_RECLAIM_MAX], sizeof(item));
        InterlockedExchange(&g_ReclaimTail, tail + 1);
        if (!item.path[0]) continue;

        char id[P2DS_FILE_ID_CAP] = {0};
        const char* hit = FileIdFind(item.path);
        if (hit && hit[0]) snprintf(id, sizeof(id), "%s", hit);

        bool remoteOk = true;
        char remote[64] = "none";
        if (id[0]) {
            if (!hSession) {
                hSession = g_Api.Open(L"P2DS/1.0", 0, nullptr, nullptr, 0);
                if (hSession) {
                    g_Api.SetTimeouts(hSession, 5000, 5000, 5000, 10000);
                    hConn = g_Api.Connect(hSession, L"api.deepseek.com", 443, 0);
                }
            }
            if (!hConn) {
                remoteOk = false;
                snprintf(remote, sizeof(remote), "no connection");
            } else {
                const int st = DeleteRemoteFile(hConn, item.key, id);
                if (st == 200) snprintf(remote, sizeof(remote), "deleted");
                else if (st == 404) snprintf(remote, sizeof(remote), "already gone");
                else {
                    remoteOk = false;
                    snprintf(remote, sizeof(remote), "kept (HTTP %d)", st);
                }
            }
        }
        if (remoteOk) {
            FileIdForget(item.path);   // 台账同步剪掉, 下一轮不会拿一个已删的 id 去请求
            InterlockedIncrement(&g_ReclaimDone);
        } else {
            // 服务端那份没删掉也先记下来: 它带 expires_after, 两小时后自己消失
            InterlockedIncrement(&g_ReclaimFail);
        }
        const bool localGone = (DeleteFileA(item.path) != 0);
        const DWORD localErr = localGone ? 0 : GetLastError();
        const char* localNote = localGone ? "deleted"
                              : (localErr == ERROR_FILE_NOT_FOUND ? "already gone" : "failed");
        ConsoleMsg("P2DS: reclaim: %s (remote %s, local %s)\n",
                   item.path, remote, localNote);
    }
    if (hConn) g_Api.CloseHandleFn(hConn);
    if (hSession) g_Api.CloseHandleFn(hSession);
    ConsoleMsg("P2DS: reclaim: worker stopped (%ld released, %ld failed)\n",
               static_cast<long>(g_ReclaimDone), static_cast<long>(g_ReclaimFail));
    return 0;
}

char* BuildChatBody(ChatTask* task, const char* extraForLastUser, bool withSearch, void* hConn) {
    size_t bodyNeed = 256;
    for (int i = 0; i < task->msgCount; ++i) {
        bodyNeed += 32 + strlen(TaskText(task, i)) * 2;
    }
    if (extraForLastUser) bodyNeed += strlen(extraForLastUser) * 2 + 64;
    if (withSearch) bodyNeed += 128;   // 联网工具声明(tools 数组)
    if (task->forceDeepThink) bodyNeed += 64;   // reasoning_effort 字段
    if (task->stream) bodyNeed += 96;           // stream + stream_options

    // v0.6.0 (2026-11-14, 多帧历史): 每条消息都可能带附图(最近几帧 + 当前帧). base64
    // 字符集只有 A-Za-z0-9+/= 与普通标点, **无需 JSON 转义**, 所以不经过 esc 缓冲
    // (截图 base64 可达数百 KB, 转义缓冲只有几十 KB), 直接写进 body. 某张读不出来就那条
    // 消息退回纯文本并告警, 绝不让整轮请求失败.
    char** b64s = static_cast<char**>(calloc(static_cast<size_t>(task->msgCount), sizeof(char*)));
    if (!b64s) return nullptr;
    task->fileIdUsed = 0;
    size_t inlineTotal = 0;   // 已编码进请求体的 base64 字节数(卡官方 48 MiB 请求体上限)
    if (!task->noImages) {
        for (int i = 0; i < task->msgCount; ++i) {
            const char* path = MessageImage(task, i);
            if (!path[0]) continue;
            // 第百九十轮: 这条图已上传过(或刚上传成功) -> 不读文件不编码, 直接用 file_id 引用
            if (!task->forceInline && FileIdFor(hConn, task->key, path)[0]) {
                ++task->fileIdUsed;
                bodyNeed += 256;   // 文件引用块: 固定文本约 80 字节 + id(实际 41 字符) + 余量
                continue;
            }
            size_t imgLen = 0;
            unsigned char* img = LoadImageFile(path, &imgLen);
            if (!img) {
                ConsoleMsg("P2DS: WARNING: cannot read image %s (text-only message)\n", path);
                continue;
            }
            const size_t cap = (imgLen + 2) / 3 * 4 + 1;
            if (inlineTotal + cap > kMaxInlineTotal) {
                ConsoleMsg("P2DS: WARNING: inline image budget reached (%lu MB), %s dropped from this request\n",
                           static_cast<unsigned long>(inlineTotal / (1024 * 1024)), path);
                free(img);
                continue;
            }
            inlineTotal += cap;
            char* enc = static_cast<char*>(malloc(cap));
            if (enc) {
                Base64Encode(img, imgLen, enc, cap);
                b64s[i] = enc;
                bodyNeed += strlen(enc) + 512;
            }
            free(img);
        }
    }

    // 第两百零四轮: 真实缓冲比估算大 8 KB. 估算是"每条 32 + 2 倍正文", 一旦偏小,
    // 下面那些 snprintf(body + off, bodyCap - off, ...) 的 size 会先变成 0 (截断),
    // 再变成 size_t 下溢 = 近乎无穷 = 直接写到堆上. 留 8 KB 余量把这条路彻底堵死.
    const size_t bodyCap = bodyNeed + 8192;
    char* body = static_cast<char*>(malloc(bodyCap));
    if (!body) {
        FreeChatImages(b64s, task->msgCount);
        return nullptr;
    }
    // 2026-11-14 (v0.6.0 修): esc 原来是栈上固定 65536 字节. autoplay 提示词长到 64525 字节后,
    // 转义结果超过 64 KB 被静默截断, 劈开 UTF-8 序列 -> HTTP 400
    //   "messages[0].content: invalid unicode code point at line 1 column 65630"
    // 改成按最长的一条消息动态分配(转义最坏 2 倍, 与上面 bodyNeed 的估法一致).
    size_t escCap = 16;
    for (int i = 0; i < task->msgCount; ++i) {
        const size_t n = strlen(TaskText(task, i)) + 1;
        if (n > escCap) escCap = n;
    }
    if (extraForLastUser) escCap += strlen(extraForLastUser) + 8;
    escCap = (escCap + 8) * 2 + 16;
    char* esc = static_cast<char*>(malloc(escCap));
    if (!esc) {
        FreeChatImages(b64s, task->msgCount);
        free(body);
        return nullptr;
    }
    size_t off = 0;
    off += static_cast<size_t>(snprintf(body + off, bodyCap - off,
                                        "{\"model\":\"%s\"", task->model));
    if (task->forceDeepThink) {
        // 官方文档: 同时给 thinking 对象时以它为准, reasoning_effort 的强度带不上去;
        // 只给 reasoning_effort 时由它决定开关与强度(max = 最深的思考档).
        off += static_cast<size_t>(snprintf(body + off, bodyCap - off,
                                            ",\"reasoning_effort\":\"max\""));
    } else if (task->thinking) {
        // 2026-12-05 (玩家 m09391 "普通轮思考开关改low"): 普通轮不再发 thinking.enabled,
        // 改成 reasoning_effort=low —— 思考照开, 但只给最浅一档: 思考与正文共用 max_tokens,
        // 深度思考会把 4096 吃光(日志里 5 次 finish_reason=length / 6 次正文空只剩思考).
        off += static_cast<size_t>(snprintf(body + off, bodyCap - off,
                                            ",\"reasoning_effort\":\"low\""));
    } else {
        off += static_cast<size_t>(snprintf(body + off, bodyCap - off,
                                            ",\"thinking\":{\"type\":\"%s\"}",
                                            task->thinking ? "enabled" : "disabled"));
    }
    if (!withSearch) {
        // 显式温度 0.7: 服务端默认 1.0 时模型易陷入重复输出循环(同一回答连说 3 遍,
        // 2026-08-20 实测; 参考 ds-chat 用 0.6). 声明联网工具后该参数被服务端忽略
        off += static_cast<size_t>(snprintf(body + off, bodyCap - off, ",\"temperature\":0.7"));
    }
    off += static_cast<size_t>(snprintf(body + off, bodyCap - off, ",\"messages\":["));
    int lastUser = -1;
    for (int i = 0; i < task->msgCount; ++i) {
        if (task->roles[i] == 'u') lastUser = i;
    }
    for (int i = 0; i < task->msgCount; ++i) {
        const char* role = (task->roles[i] == 'a') ? "assistant"
                         : (task->roles[i] == 's') ? "system" : "user";
        const char* text = TaskText(task, i);
        if (i == lastUser && extraForLastUser) {
            size_t need = strlen(text) + strlen(extraForLastUser) + 8;
            char* combined = static_cast<char*>(malloc(need));
            if (!combined) {
                FreeChatImages(b64s, task->msgCount);
                free(esc);
                free(body);
                return nullptr;
            }
            snprintf(combined, need, "%s\n\n%s", text, extraForLastUser);
            JsonEscapeInto(combined, esc, escCap);
            free(combined);
        } else {
            JsonEscapeInto(text, esc, escCap);
        }
        const char* fid = (b64s[i] || task->forceInline) ? "" : FileIdFind(MessageImage(task, i));
        if (fid[0]) {
            // content 数组: [{type:text},{type:file,file_id}] —— 服务端按 id 取图, 不重传 base64
            off += static_cast<size_t>(snprintf(body + off, bodyCap - off,
                                                "%s{\"role\":\"%s\",\"content\":["
                                                "{\"type\":\"text\",\"text\":\"%s\"},"
                                                "{\"type\":\"file\",\"file_id\":\"%s\"}]}",
                                                i ? "," : "", role, esc, fid));
        } else if (b64s[i]) {
            // content 改成数组: [{type:text},{type:image_url}] —— Flash 自己看图,
            // 观察回环因此不再需要单独的识图请求(v0.6.0). 现在每条消息各挂各的图.
            const char* b64 = b64s[i];
            const size_t b64Len = strlen(b64);
            off += static_cast<size_t>(snprintf(body + off, bodyCap - off,
                                                "%s{\"role\":\"%s\",\"content\":["
                                                "{\"type\":\"text\",\"text\":\"%s\"},"
                                                "{\"type\":\"image_url\",\"image_url\":"
                                                "{\"url\":\"data:%s;base64,",
                                                i ? "," : "", role, esc,
                                                ImageMimeFromPath(MessageImage(task, i))));
            if (off + b64Len + 64 < bodyCap) {
                memcpy(body + off, b64, b64Len);
                off += b64Len;
            }
            off += static_cast<size_t>(snprintf(body + off, bodyCap - off,
                                                "\",\"detail\":\"high\"}}]}"));
        } else {
            off += static_cast<size_t>(snprintf(body + off, bodyCap - off,
                                                "%s{\"role\":\"%s\",\"content\":\"%s\"}",
                                                i ? "," : "", role, esc));
        }
    }
    FreeChatImages(b64s, task->msgCount);   // 已写进 body, 此处释放
    if (withSearch) {
        // 2026-11-14: 官方联网工具. 开思考时官方做"深度思考搜索"(模型会多轮检索/开网页);
        // 同时声明 deepseek_read_url: 玩家把链接打在聊天框里时, 服务端会抓那一页的正文
        // 再作答(官方只认最后一条用户消息里的链接; 别处链接要插件自己抓, 见 StartFetchRequest).
        // 关思考时是普通联网搜索(由模型自己决定搜不搜, 回答带 url_citation 引用).
        // 注意: 这一支自己把 messages 数组收尾(那个 ']'), 所以下面的公共尾部必须按
        // withSearch 分支拼接 —— 否则会多出一个 ']'(2026-11-14 真实事故: 开搜索必 400,
        // "Failed to parse the request body as JSON: expected , or } at column 36778").
        off += static_cast<size_t>(snprintf(body + off, bodyCap - off,
                                            "],\"tools\":[{\"type\":\"deepseek_web_search\"},{\"type\":\"deepseek_read_url\"}]"));
    }
    // 2026-11-14 (v0.5.0): max_tokens 2048 -> 4096, 与 g_ChatReply 24576 配套.
    // 2026-12-03: 记忆整理轮抬到 32768 —— 思考模式下 reasoning 与正文共用 max_tokens,
    // 4096 会被推理吃光导致正文为空(笔记直接丢). 普通轮保持 4096 省钱.
    const int maxTokens = task->forceDeepThink ? 32768 : 4096;
    // messages 的收尾 ']' 只在非搜索分支里拼(搜索分支已在上面自己收尾)
    // 第百九十九轮: 流式要用 stream_options.include_usage —— 否则最后一个 chunk 没有 usage,
    // 控制台的 token/缓存命中统计(LogUsage)在流式下就全空了.
    char tailFmt[192];
    snprintf(tailFmt, sizeof(tailFmt), "%s%s",
             withSearch ? "," : "],",   // 搜索分支已经自己收了 ' ] '
             task->stream ? "\"stream\":true,\"stream_options\":{\"include_usage\":true},\"max_tokens\":%d}"
                          : "\"stream\":false,\"max_tokens\":%d}");
    off += static_cast<size_t>(snprintf(body + off, bodyCap - off, tailFmt, maxTokens));
    free(esc);   // v0.6.0: 转义缓冲改成堆分配, 用完释放
    return body;
}
// HTTP 状态码 -> 失败文案
void ChatFailHttp(int status) {
    if (status == 401) {
        ChatFail("Invalid API key (HTTP 401)");
    } else if (status == 402) {
        ChatFail("Insufficient balance (HTTP 402)");
    } else if (status == 429) {
        ChatFail("Rate limited (HTTP 429)");
    } else {
        char msg[64];
        snprintf(msg, sizeof(msg), "Chat failed (HTTP %d)", status);
        ChatFail(msg);
    }
}

// 截断到最后一个合法 UTF-8 字符边界(响应/历史被截断时尾部会出现非法字节,
// 即用户看到的"菱形问号"; 非法 UTF-8 随历史发回服务端会 400, 2026-08-20)
void TruncateInvalidUtf8(char* s) {
    size_t i = 0;
    while (s[i]) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        int len;
        if (c < 0x80) len = 1;
        else if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        else { s[i] = 0; return; }   // 非法首字节
        for (int k = 1; k < len; ++k) {
            if (s[i + k] == 0 || (static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) {
                s[i] = 0;            // 多字节序列被截断
                return;
            }
        }
        i += len;
    }
}

// 若整个文本是同一段内容重复 k 次(如 X X X 或 X X), 只保留一份.
// (2026-08-20 实测: 模型偶发把同一回答重复 3 遍, 且会写进历史自我强化)
void CollapseWholeRepeat(char* s) {
    size_t n = strlen(s);
    for (int k = 3; k >= 2; --k) {
        if (n % k != 0 || n == 0) continue;
        size_t seg = n / k;
        bool ok = true;
        for (int i = 1; i < k && ok; ++i) {
            if (memcmp(s, s + seg * i, seg) != 0) ok = false;
        }
        if (ok) {
            s[seg] = 0;
            return;
        }
    }
}

// 折叠连续相同的段落(以换行分隔), 只保留第一段
void CollapseRepeatedParagraphs(char* s) {
    char prev[2048];
    prev[0] = 0;
    char* dst = s;
    char* src = s;
    bool first = true;
    while (*src) {
        char para[2048];
        size_t j = 0;
        while (src[j] && src[j] != '\n' && j + 1 < sizeof(para)) {
            para[j] = src[j];
            ++j;
        }
        para[j] = 0;
        bool same = (prev[0] != 0) && (strcmp(prev, para) == 0);
        if (!same) {
            if (!first) *dst++ = '\n';
            memcpy(dst, para, j);
            dst += j;
            snprintf(prev, sizeof(prev), "%s", para);
            first = false;
        }
        src += j;
        while (*src == '\n') ++src;
    }
    *dst = 0;
}

// 取 JSON 数字字段(找不到/不是数字返回 fallback). 只认紧跟在冒号后的十进制数,
// 够解析 usage 里的整数字段(负数/小数/字符串一律当找不到)
long JsonIntAfter(const char* from, const char* field, long fallback) {
    const char* p = strstr(from, field);
    if (!p) return fallback;
    p += strlen(field);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (*p != ':') return fallback;
    ++p;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (*p < '0' || *p > '9') return fallback;
    return strtol(p, nullptr, 10);
}

// 打印本轮 token 用量与**前缀缓存命中率**(2026-11-14, v0.5.0).
// 为什么值得打: 系统提示词有 30KB+, 命中缓存时按 1/10 计价; 命中率突然掉到 0
// 通常意味着提示词头部每轮都在变(时间戳/关卡串插进了 system 段), 症状是账单变贵
// 而回答质量无变化——只看回答永远发现不了
void LogUsage(const char* resp) {
    // 第两百零三轮: 服务端内容安全层拒答时正文是空的(或只剩审核结论) —— 这两种字段出现就打一行,
    // 否则"这一轮回复没内容"永远查不到原因(官方 guides/safety.md: 声明联网工具的请求也可能被拒答).
    if (strstr(resp, "\"content_filter\""))
        ConsoleMsg("P2DS: WARNING: finish_reason=content_filter - the server refused this reply\n");
    if (FinishReasonIs(resp, "length")) {
        InterlockedExchange(&g_ReplyTruncated, 1);
        ConsoleMsg("P2DS: WARNING: finish_reason=length - the reply hit the max output tokens\n");
    }
    if (strstr(resp, "\"refusal\""))
        ConsoleMsg("P2DS: WARNING: reply carries a refusal field (content moderation)\n");
    const char* u = strstr(resp, "\"usage\"");
    if (!u) return;
    const long in   = JsonIntAfter(u, "\"prompt_tokens\"", -1);
    const long out  = JsonIntAfter(u, "\"completion_tokens\"", -1);
    const long hit  = JsonIntAfter(u, "\"prompt_cache_hit_tokens\"", -1);
    const long miss = JsonIntAfter(u, "\"prompt_cache_miss_tokens\"", -1);
    if (in < 0 && out < 0 && hit < 0 && miss < 0) return;
    if (hit >= 0 || miss >= 0) {
        const long tot = (hit > 0 ? hit : 0) + (miss > 0 ? miss : 0);
        ConsoleMsg("P2DS: usage: in=%ld out=%ld cache hit=%ld miss=%ld (%ld%% hit)\n",
                   in, out, hit, miss, tot > 0 ? ((hit > 0 ? hit : 0) * 100 / tot) : 0);
    } else {
        ConsoleMsg("P2DS: usage: in=%ld out=%ld\n", in, out);
    }
    // 联网工具另计费(5 元/1000 次成功请求), usage.server_tool_use 里是本次调用次数,
    // 出现时追加一行, 方便核对账单(搜索结果为空的那次不收费)
    const long tSearch = JsonIntAfter(u, "\"tool_search\"", 0);
    const long tFetch  = JsonIntAfter(u, "\"tool_fetch\"", 0);
    const long tImage  = JsonIntAfter(u, "\"tool_image_search\"", 0);
    if (tSearch > 0 || tFetch > 0 || tImage > 0) {
        ConsoleMsg("P2DS: search usage: search=%ld fetch=%ld image=%ld\n",
                   tSearch, tFetch, tImage);
    }
    // 审核 token 也按输出计费, 单独列为 safety_tokens; 非 0 说明这一轮服务端真的审了
    const long safety = JsonIntAfter(u, "\"safety_tokens\"", -1);
    if (safety > 0) {
        ConsoleMsg("P2DS: safety: %ld tokens spent on the server-side safety review\n", safety);
    }
}

// ---- 回复净化: 剥掉模型泄漏的工具调用标记(2026-11-14, v0.5.0 第四十七轮) ----
// 症状: 偶发整条回复只有一段 DSML 工具调用标记(实测 deepseek-flash, chat/completions 路线),
//       形如 "<" + 两个全角竖线 + DSML + 两个全角竖线 + " calls>" ... 收尾; 分隔符是全角竖线
//       U+FF5C(也可能半角 '|'). 这些字节会显示在对话框里、写进历史, 还会被 TTS 一句句念出来
//       -- 等于这一轮回答是空的.
// 原因: 模型在别的 harness 里见过 bash/文件工具, 而这条路线的请求并没有声明任何工具,
//       它就自己"想象"出调用并原样输出; 只能在客户端拦.
// 做法: 起点 = '<' + 若干竖线(半角或全角)+ "DSML"(可带前导 '/'), 一直吞到配对的
//       "</...DSML... calls>" 结束标记之后; 找不到结束标记就吞到串尾.
const char* const kMarkupOnlyReply =
    "(这一轮只收到了工具调用标记, 没有回答内容 -- 已经拦下来了, 请再说一次或换个问法)";

// 竖线分隔符长度: 半角 '|' 占 1 字节, 全角竖线(U+FF5C) 占 3 字节(EF BD 9C)
int DsmlSepLen(const char* p) {
    if (p[0] == '|') return 1;
    if (static_cast<unsigned char>(p[0]) == 0xEF &&
        static_cast<unsigned char>(p[1]) == 0xBD &&
        static_cast<unsigned char>(p[2]) == 0x9C) return 3;
    return 0;
}

bool NoCaseStartsWith(const char* p, const char* lit) {
    for (; *lit; ++p, ++lit) {
        if (!*p) return false;
        char a = *p;
        if (a >= 'a' && a <= 'z') a = static_cast<char>(a - 'a' + 'A');
        if (a != *lit) return false;
    }
    return true;
}

// p 指向 '<': 判断是不是 "<[/]竖线+DSML" 形式的标记起点
bool IsDsmlMarkAt(const char* p) {
    if (p[0] != '<') return false;
    const char* q = p + 1;
    if (*q == '/') ++q;
    int seps = 0;
    for (int l = DsmlSepLen(q); l > 0; l = DsmlSepLen(q)) {
        q += l;
        ++seps;
    }
    return seps > 0 && NoCaseStartsWith(q, "DSML");
}

// s[start] 是 '<': 量出整块标记结束后的下标
size_t DsmlBlockEnd(const char* s, size_t start) {
    const size_t len = strlen(s);
    for (size_t i = start + 1; i + 1 < len; ++i) {
        if (s[i] != '<' || s[i + 1] != '/') continue;
        if (!IsDsmlMarkAt(s + i)) continue;
        const char* q = s + i + 2;                      // 跳过 "</"
        for (int l = DsmlSepLen(q); l > 0; l = DsmlSepLen(q)) q += l;
        q += 4;                                         // 跳过 "DSML"
        for (int l = DsmlSepLen(q); l > 0; l = DsmlSepLen(q)) q += l;
        while (*q == ' ') ++q;
        if (!NoCaseStartsWith(q, "calls")) continue;    // 不是收尾标记, 继续找
        while (*q && *q != '>') ++q;
        return (*q == '>') ? static_cast<size_t>(q - s) + 1 : static_cast<size_t>(q - s);
    }
    return len;                                         // 没有收尾标记: 吞到串尾
}

// ---- 安全审核标签(第两百零三轮, 2026-12-04) ----
// 症状: 偶发整条回复只有一段安全审核结论(实测 deepseek-flash + 联网工具, autoplay 第 42 轮):
//       "<ds_safety>[用户未成年]否 [分类]... [判定]... [规则]无</ds_safety>Safe"
//       它既不是回答也不是动作 —— 那一轮 autoplay 一步没动, 这段字还会进对话框与历史(模型下一轮会模仿).
// 原因: 服务端内容安全层偶尔把审核结论原样写进正文. 官方 guides/safety.md: 声明联网工具的请求即使不开
//       safety_check 也可能以拒答结束; 审核 token 记在 completion_tokens_details.safety_tokens 里.
// 做法: 与 DSML 标记同样处理 —— 整块剥掉; 剥完只剩 "Safe" 也算没有正文, 交给"只收到标记"的重发一次.
bool IsSafetyMarkAt(const char* p) {
    if (p[0] != '<') return false;
    const char* q = p + 1;
    if (*q == '/') ++q;
    return NoCaseStartsWith(q, "ds_safety");
}

// s[start] 是 '<': 量出 "</ds_safety>" 结束后的下标(大小写不敏感); 没有收尾就吞到串尾
size_t SafetyBlockEnd(const char* s, size_t start) {
    const size_t len = strlen(s);
    for (size_t i = start + 1; i + 1 < len; ++i) {
        if (s[i] != '<' || s[i + 1] != '/') continue;
        if (!IsSafetyMarkAt(s + i)) continue;
        const char* q = s + i + 2;
        while (*q && *q != '>') ++q;
        return (*q == '>') ? static_cast<size_t>(q - s) + 1 : static_cast<size_t>(q - s);
    }
    return len;
}

// 剥掉审核块之后只剩一个结论词("Safe" / "Safe." 之类)= 这一轮没有正文
bool IsVerdictWordOnly(const char* s) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
    if (!NoCaseStartsWith(s, "Safe")) return false;
    const char* p = s + 4;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' ||
           *p == '.' || *p == '!' || *p == ':' || *p == ',') ++p;
    return *p == 0;
}

// 去掉首尾空白(就地)
void TrimBlankEdges(char* s) {
    const size_t len = strlen(s);
    size_t b = 0;
    while (b < len && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    size_t e = len;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' ||
                     s[e - 1] == '\n')) --e;
    if (b > 0) memmove(s, s + b, e - b);
    s[e - b] = 0;
}

// 返回值: 0 = 干净(没动) / 1 = 剥掉了标记但还有正文 / 2 = 整条回复只有标记(已换成兜底文案)
int SanitizeReplyText(char* s, size_t cap) {
    size_t r = 0;
    size_t w = 0;
    size_t removed = 0;
    size_t removedSafety = 0;
    while (s[r]) {
        if (s[r] == '<' && IsSafetyMarkAt(s + r)) {
            const size_t e = SafetyBlockEnd(s, r);
            removedSafety += e - r;
            removed += e - r;
            r = e;
            continue;
        }
        if (s[r] == '<' && IsDsmlMarkAt(s + r)) {
            const size_t e = DsmlBlockEnd(s, r);
            removed += e - r;
            r = e;
            continue;
        }
        s[w++] = s[r++];
    }
    s[w] = 0;
    if (removed == 0) return 0;
    TrimBlankEdges(s);
    if (removedSafety > 0) {
        ConsoleMsg("P2DS: WARNING: stripped %d bytes of safety-review markup from reply\n",
                   static_cast<int>(removedSafety));
        if (IsVerdictWordOnly(s)) s[0] = 0;   // 只剩 "Safe" 这类结论词 = 没有正文
    }
    if (removed > removedSafety) {
        ConsoleMsg("P2DS: WARNING: stripped %d bytes of tool-call markup from reply\n",
                   static_cast<int>(removed - removedSafety));
    }
    if (s[0]) return 1;
    snprintf(s, cap, "%s", kMarkupOnlyReply);
    ConsoleMsg("P2DS: WARNING: reply contained markup only - no answer text\n");
    return 2;
}

// 流式轮收尾(第百九十九轮): 正文已经在 g_ChatReply 里(逐 delta 累积), 这里只做
// 与非流式 ParseChatReply 同款的清洗与兜底, 并从原始 SSE 文本里取 usage 与搜索来源
// (stream + include_usage 时最后一个 chunk 带 usage; annotations 也在这些 chunk 里).
// 返回值: 0 = 没收到内容 / 1 = 正常 / 2 = 只有工具调用标记(调用方重发一次)
int FinalizeStreamReply(const char* resp, size_t respLen, bool search, bool sawDone) {
    p2dscrash::SetStage("chat finalize: usage");
    // 第两百零八轮: 断流(没见到 [DONE])时内容是半句, 至少让它在控制台可见;
    // 内容照旧保留 —— 玩家宁可看到半句, 也不愿意这一轮整个消失.
    if (!sawDone) {
        ConsoleMsg("P2DS: WARNING: stream ended without [DONE] (partial reply kept: %d bytes)\n",
                   static_cast<int>(strlen(g_ChatReply)));
    }
    LogUsage(resp);
    if (g_ChatReasoning[0]) {
        ConsoleMsg("P2DS: [mind] reasoning (%d chars, streamed):\n%s\n--- end reasoning ---\n",
                   static_cast<int>(strlen(g_ChatReasoning)), g_ChatReasoning);
    }
    if (!g_ChatReply[0]) {
        if (!g_ChatReasoning[0]) {
            char preview[512];
            size_t pl = (respLen < 400) ? respLen : 400;
            while (pl > 0 && ((unsigned char)resp[pl] & 0xC0) == 0x80) --pl;
            memcpy(preview, resp, pl);
            preview[pl] = 0;
            for (char* q = preview; *q; ++q) {
                if (*q == '\n' || *q == '\r' || *q == '\t') *q = ' ';
            }
            ConsoleMsg("P2DS: WARNING: stream ended without any content (%d bytes): %s\n",
                       static_cast<int>(respLen), preview);
            return 0;
        }
        snprintf(g_ChatReply, sizeof(g_ChatReply), "%s", g_ChatReasoning);
        ConsoleMsg("P2DS: WARNING: content empty, using reasoning_content as reply\n");
    }
    p2dscrash::SetStage("chat finalize: cleanup %d B", static_cast<int>(strlen(g_ChatReply)));
    TruncateInvalidUtf8(g_ChatReply);
    CollapseWholeRepeat(g_ChatReply);
    CollapseRepeatedParagraphs(g_ChatReply);
    p2dscrash::SetStage("chat finalize: sanitize");
    const int markupOnly = SanitizeReplyText(g_ChatReply, sizeof(g_ChatReply));
    if (search && markupOnly != 2) ApplySearchSources(resp, g_ChatReply, sizeof(g_ChatReply));
    return (markupOnly == 2) ? 2 : 1;
}

// 从 chat/completions 响应提取回复(content 优先, 空则回退 reasoning_content);
// 失败打印原始响应开头便于定位
// 返回值: 0 = 解析失败 / 1 = 正常 / 2 = 整条回复只有工具调用标记(正文已换成兜底文案, 调用方可重发一次)
int ParseChatReply(const char* resp, size_t respLen, bool search) {
    LogUsage(resp);   // v0.5.0: 每轮打印 token 用量与缓存命中率
    bool got = ExtractField(resp, "content", g_ChatReply, sizeof(g_ChatReply))
               && g_ChatReply[0];
    if (got) {
        TruncateInvalidUtf8(g_ChatReply);
        CollapseWholeRepeat(g_ChatReply);
        CollapseRepeatedParagraphs(g_ChatReply);
        // 整条回复只有工具调用标记时, 这里把正文换成可读兜底文案并返回 2(调用方重发一次)
        const int markupOnly = SanitizeReplyText(g_ChatReply, sizeof(g_ChatReply));
        // 思考开关诊断: 服务端若真的返回了思考内容, 说明思考没有被关掉;
        // 没有 reasoning_content 则思考确实关闭, 用户感知的"停顿"只是普通延迟
        // 2026-11-14 临时排查(用户要求: 把"内心对白"打到控制台自己判断): 以前
        // 只打长度, 现在把推理原文**整段**打出来(堆 24KB, 不再用 1KB 栈缓冲);
        // 没有推理内容时一条都不打(thinking=0 不该刷屏). 排查完可降回只打长度
        {
            const size_t reasCap = 24u * 1024u;
            char* reas = static_cast<char*>(malloc(reasCap));
            if (reas) {
                reas[0] = 0;
                if (ExtractField(resp, "reasoning_content", reas, reasCap) && reas[0]) {
                    ConsoleMsg("P2DS: [mind] reasoning (%d chars, server still thinks):\n"
                               "%s\n--- end reasoning ---\n",
                               static_cast<int>(strlen(reas)), reas);
                }
                free(reas);
            }
        }
        // (2026-08-29: "no reasoning_content (thinking really off)" 成功路径不再打——
        // thinking=0 时每轮一条纯噪音; 只有"关不掉"才打, 见上)
        // 联网搜索: 来源从 server_tool_calls[] / annotations[] 取, 附在回答末尾
        if (search && markupOnly != 2) {
            ApplySearchSources(resp, g_ChatReply, sizeof(g_ChatReply));
        }
        return (markupOnly == 2) ? 2 : 1;
    }
    got = ExtractField(resp, "reasoning_content", g_ChatReply,
                       sizeof(g_ChatReply)) && g_ChatReply[0];
    if (got) {
        TruncateInvalidUtf8(g_ChatReply);
        CollapseWholeRepeat(g_ChatReply);
        CollapseRepeatedParagraphs(g_ChatReply);
        SanitizeReplyText(g_ChatReply, sizeof(g_ChatReply));
        ConsoleMsg("P2DS: WARNING: content empty, using reasoning_content as reply\n");
        if (search) {
            ApplySearchSources(resp, g_ChatReply, sizeof(g_ChatReply));
        }
        return 1;
    }
    char preview[512];
    size_t pl = (respLen < 400) ? respLen : 400;
    while (pl > 0 && ((unsigned char)resp[pl] & 0xC0) == 0x80) --pl;   // 别劈开多字节字符
    memcpy(preview, resp, pl);
    preview[pl] = 0;
    for (char* p = preview; *p; ++p) {
        if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
    }
    ConsoleMsg("P2DS: WARNING: unparsable chat reply (%d bytes): %s\n",
               static_cast<int>(respLen), preview);
    return 0;
}

// 服务端偶发错误: HTTP 200 但 body 是错误对象(没有 choices). 实测原文:
//   {"error":{"message":"The model failed to generate a complete response. Please retry.",
//             "type":"internal_error","code":"internal_error"}, "usage":{...}}
// 以前这种响应落到 ParseChatReply 失败 -> 整轮判失败(玩家白问一次, 得自己重发).
// 这里只做一次廉价的键检测: 有 choices 就当正常响应.
bool ReplyHasChoices(const char* resp, size_t len) {
    if (!resp || len < 8) return false;
    return strstr(resp, "\"choices\"") != nullptr;
}

// 取错误对象里的 message(只用于控制台诊断, 取不到给空串)
void ReplyErrorMessage(const char* resp, char* out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!resp) return;
    const char* k = strstr(resp, "\"message\"");
    if (!k) return;
    k += 9;
    while (*k == 0x3a || *k == 32 || *k == 9) ++k;      // 跳过冒号/空格/制表
    if (*k != 0x22) return;                              // 不是字符串值
    ++k;
    size_t j = 0;
    while (*k && *k != 0x22 && j + 1 < cap) {
        if (*k == 0x5c) ++k;      // 跳过 JSON 转义符本身
        if (!*k) break;
        out[j++] = *k++;
    }
    out[j] = 0;
}

// 去掉轻量 Markdown 标记(游戏内纯文本渲染, **/##/表格竖线等会原样显示很丑):
// 就地移除行首 # 系列与 ** 加粗标记
void StripMarkdownLight(char* s) {
    size_t r = 0, w = 0;
    bool lineStart = true;
    while (s[r]) {
        if (lineStart && s[r] == '#') {
            while (s[r] == '#') ++r;
            if (s[r] == ' ') ++r;
            lineStart = false;
            continue;
        }
        if (s[r] == '\n') {
            s[w++] = s[r++];
            lineStart = true;
            continue;
        }
        if (s[r] == '*' && s[r + 1] == '*') {
            r += 2;
            continue;
        }
        s[w++] = s[r++];
        lineStart = false;
    }
    s[w] = 0;
}

unsigned __stdcall ChatThread(void* param) {
    p2dscrash::SetThreadTag("net-chat");
    p2dscrash::SetStage("ChatThread: chat request");
    p2dscrash::Note("chat request start");
    ChatTask* task = static_cast<ChatTask*>(param);

    if (!LoadWinHttp()) {
        ChatFail("WinHTTP unavailable (winhttp.dll failed to load)");
        free(task->images);
        free(task->texts);
        free(task);
        return 0;
    }

    void* hSession = g_Api.Open(L"P2DS/1.0", 0, nullptr, nullptr, 0);
    if (!hSession) {
        ChatFail("Failed to init HTTP session");
        free(task->images);
        free(task->texts);
        free(task);
        return 0;
    }
    // 记忆整理轮(effort=max)可能几十秒才吐第一个字节, 接收超时放宽到 3 分钟
    g_Api.SetTimeouts(hSession, 10000, 10000, 10000, task->forceDeepThink ? 180000 : 30000);

    void* hConn = g_Api.Connect(hSession, L"api.deepseek.com", 443, 0);
    if (!hConn) {
        ChatFail("Cannot connect to api.deepseek.com");
        g_Api.CloseHandleFn(hSession);
        free(task->images);
        free(task->texts);
        free(task);   // 第两百零八轮: 这条早退少了 free, 断网时每轮泄漏约 1.2 KB
        return 0;
    }

    // 单条路线(2026-11-14, v0.5.0): 联网搜索不再单独走 Responses API.
    // 官方(guides/web_tools.md)允许在 chat/completions 请求里声明
    //     "tools":[{"type":"deepseek_web_search"}]
    // 于是搜索与普通对话共用 BuildChatBody / PostJson / ParseChatReply 一套流水线;
    // 真正读过的网页从 server_tool_calls[].calls[].sources[] 与 annotations[] 里精确取
    // (旧实现走 /responses 的 SSE, 只能在拼接好的文本里就近找 url, 常常 0 来源, 已删).
    // 思考开关仍是 thinking.type: 开思考 = 官方"深度思考搜索"(模型会多轮检索/开网页),
    // 关思考 = 普通联网搜索(模型自己决定搜不搜, 回答里带 url_citation 引用).
    const int nImg = CountChatImages(task);
    ConsoleMsg("P2DS: request model=%s thinking=%d search=%d msgs=%d images=%d fileid=%d effort=%s\n",
               task->model, (task->forceDeepThink || task->thinking) ? 1 : 0, task->search ? 1 : 0,
               task->msgCount, nImg,
               (g_FileIdOn && !task->noImages) ? 1 : 0,
               task->forceDeepThink ? "max" : (task->thinking ? "low" : "off"));
    for (int mi = 0; mi < task->msgCount; ++mi) {
        const char* im = MessageImage(task, mi);
        if (im[0]) {
            ConsoleMsg("P2DS: request image #%d attached: %s (single-hop vision, no extra API call)\n",
                       mi, im);
        }
    }
    if (task->search) {
        ConsoleMsg("P2DS: search on - tools:[deepseek_web_search, deepseek_read_url]%s\n",
                   task->thinking ? " + thinking (deep search)" : "");
    }
    unsigned long tStart = GetTickCount();
    // 响应缓冲放堆上: 联网搜索一次可能回 20 次工具调用 + 摘要, 128 KB 栈缓冲会把 JSON 截断
    // 第两百零四轮: 多要 64 字节当哨兵. 读响应 / 解析路径只要写出 kChatRespCap,
    // 这里会当场喊出来并指明偏了多少 —— 比等 ntdll 在别的线程上发现堆坏了早得多.
    char* resp = static_cast<char*>(malloc(kChatRespCap + 64));
    if (resp) memset(resp + kChatRespCap, 0xCD, 64);
    size_t respLen = 0;
    int status = 0;
    int msSend = 0, msFirst = 0, msBody = 0;   // 第九十轮: PostJson 回填的分段耗时, 打印在"请求结束"那行
    // 第百九十九轮(流式): 开关在建任务时就定死(p2ds_stream), 这一轮不再变.
    bool streamNow = task->stream;
    SseState sse = {0, false};
    InterlockedExchange(&g_ChatStreaming, streamNow ? 1 : 0);
    // 每次真正发请求前都清空流式缓冲 —— 重试(服务端错误 / 图被拒 / 流式被拒)会重发,
    // 不清就会把两次的正文拼在一起.
    auto resetStream = [&]() {
        g_ChatReply[0] = 0;
        InterlockedExchange(&g_ReplyTruncated, 0);
        g_ChatReasoning[0] = 0;
        InterlockedExchange(&g_ChatReplyLen, 0);
        InterlockedExchange(&g_ChatReasoningLen, 0);
        sse.scan = 0;
        sse.done = false;
        respLen = 0;
        if (resp) resp[0] = 0;
    };
    // 唯一的发请求出口: 非流式 = 老路径(Accept: application/json, 无 SSE 回调)
    auto postChat = [&](const char* reqBody) -> int {
        resetStream();
        p2dscrash::SetStage("ChatThread: send + read (stream=%d)", streamNow ? 1 : 0);
        const int st = PostRaw(hConn, L"/chat/completions", task->key, "application/json",
                               reqBody, strlen(reqBody), resp, kChatRespCap, &respLen,
                               &msSend, &msFirst, &msBody,
                               streamNow ? L"text/event-stream" : L"application/json",
                               streamNow ? &sse : nullptr);
        // 第两百零四轮: 哨兵被改写 = 读包/解析路径写出了响应缓冲, 当场点名(别等堆在别的线程上爆)
        for (size_t ci = 0; ci < 64; ++ci) {
            if (static_cast<unsigned char>(resp[kChatRespCap + ci]) != 0xCD) {
                ConsoleMsg("P2DS: HEAP GUARD: chat response buffer overrun at +%lu (cap %lu, read %lu, stream=%d)\n",
                           static_cast<unsigned long>(ci),
                           static_cast<unsigned long>(kChatRespCap),
                           static_cast<unsigned long>(respLen), streamNow ? 1 : 0);
                break;
            }
        }
        p2dscrash::SetStage("ChatThread: response read (%lu B, http %d)",
                            static_cast<unsigned long>(respLen), st);
        p2dsheap::CheckStage("chat response read");
        return st;
    };
    if (!resp) {
        ChatFail("Out of memory allocating response buffer");
        goto done;
    }
    {
        // v0.6.0 (2026-11-14): 服务端偶发 internal_error 时自动重发.
        // 实测(用户日志): HTTP 200 但 body 是错误对象, 没有 choices ——
        //   {"error":{"message":"The model failed to generate a complete response...",
        //             "code":"internal_error"}, ...}
        // 以前这种情况落到"解析失败"直接判整轮失败(玩家白问一次, 得自己重发);
        // 现在退避 1s / 2s 共重发 2 次; 玩家按 Stop/Clear(g_ChatCancelSeq 变了)就收手.
        const LONG cancelSeq = g_ChatCancelSeq;
        const int  kMaxServerRetries = 2;
        int attempt = 0;
        int parsed = 0;
        for (;;) {
            p2dscrash::SetStage("ChatThread: build body");
            char* body = BuildChatBody(task, nullptr, task->search, hConn);
            if (!body) {
                ChatFail("Out of memory building chat request");
                goto done;
            }
            status = postChat(body);
            // 第百九十四轮: 请求体释放前后各看一次堆(worker 线程自己 free, 出问题当场钉住)
            p2dsheap::CheckBlock(body, "chat body");
            free(body);
            p2dscrash::SetStage("ChatThread: request sent, body freed");
            p2dsheap::CheckStage("chat request");
            // 第百九十轮: 服务端不认 file_id(图已过期/被删)时, 先把这个请求用到的 id 全部作废,
            // 退回内联 base64 重发一次 —— 比"干脆一张图都不挂"划算得多. 连续两次不认就本进程关掉.
            if (nImg > 0 && status == 400 && task->fileIdUsed > 0 && !task->forceInline) {
                ConsoleMsg("P2DS: WARNING: file_id rejected (HTTP 400), retrying inline base64\n");
                for (int mi = 0; mi < task->msgCount; ++mi) FileIdDrop(MessageImage(task, mi));
                task->forceInline = true;
                if (++g_FileIdRejects >= 2) {
                    g_FileIdOn = false;
                    ConsoleMsg("P2DS: WARNING: file_id disabled for this session after 2 rejections\n");
                }
                body = BuildChatBody(task, nullptr, task->search, hConn);
                if (body) {
                    status = postChat(body);
                    free(body);
                }
            }
            // v0.6.0: 挂图请求被服务端拒绝(400/413/422, 例如模型不支持图像或图太大)时,
            // 去掉图片**重建请求**再发一次 —— 自动游玩不能因为"这张图没挂上"整轮失败
            // 退出. (旧实现 free(body) 之后还拿同一个指针重发: 悬垂 + 二次 free)
            if (nImg > 0 && (status == 400 || status == 413 || status == 422)) {
                ConsoleMsg("P2DS: WARNING: image request rejected (HTTP %d), retrying without images\n",
                           status);
                task->noImages = true;
                body = BuildChatBody(task, nullptr, task->search, hConn);
                if (body) {
                    status = postChat(body);
                    free(body);
                }
            }
            // 第百九十九轮: 服务端/网关不认流式(400/422 且一个 SSE 行都没收到)时退回非流式
            // 重发一次; 连续两次就本进程关掉流式 —— 宁可没有打字机, 也不能整轮失败.
            if (streamNow && (status == 400 || status == 422) && sse.scan == 0) {
                ConsoleMsg("P2DS: WARNING: stream rejected (HTTP %d), retrying without streaming\n",
                           status);
                streamNow = false;
                task->stream = false;
                InterlockedExchange(&g_ChatStreaming, 0);
                if (++g_StreamRejects >= 2) {
                    InterlockedExchange(&g_StreamEnabled, 0);
                    ConsoleMsg("P2DS: WARNING: streaming disabled for this session after 2 rejections\n");
                }
                continue;
            }
            // 服务端错误(HTTP 200 但没有 choices): 退避后重发, 最多 2 次
            if (status == 200 && !ReplyHasChoices(resp, respLen) && attempt < kMaxServerRetries) {
                char emsg[240];
                ReplyErrorMessage(resp, emsg, sizeof(emsg));
                ++attempt;
                const unsigned long waitMs = (attempt == 1) ? 1000u : 2000u;
                ConsoleMsg("P2DS: server error (no choices) - retry %d/%d in %lu ms: %s\n",
                           attempt, kMaxServerRetries, waitMs, emsg[0] ? emsg : "(no message)");
                if (g_ChatCancelSeq != cancelSeq) {
                    ChatFail("Cancelled by user during retry");
                    goto done;
                }
                Sleep(waitMs);
                if (g_ChatCancelSeq != cancelSeq) {
                    ChatFail("Cancelled by user during retry");
                    goto done;
                }
                continue;
            }
            // 2026-11-14: 整条回复只有工具调用标记(DSML)时重发一次(仅一次), 多半就正常了
            parsed = (status == 200)
                     ? (streamNow ? FinalizeStreamReply(resp, respLen, task->search, sse.done)
                                  : ParseChatReply(resp, respLen, task->search))
                     : 0;
            // 第百九十九轮: 服务端/网关若无视 Accept 直接回了整份 JSON(不是 SSE),
            // 流式解析什么都拿不到 —— 这时按非流式再解析一次, 别把一个好回复判成失败.
            if (parsed == 0 && status == 200 && streamNow) {
                parsed = ParseChatReply(resp, respLen, task->search);
            }
            // 第两百零四轮: 清洗/解析刚跑完就结一次账 —— 若是这段代码写坏的, 当场就能钉住
            p2dscrash::SetStage("ChatThread: reply parsed (%d)", parsed);
            p2dsheap::CheckStage("chat reply parsed");
            if (status == 200 && parsed == 2) {
                ConsoleMsg("P2DS: reply was tool-call markup only - retrying once\n");
                body = BuildChatBody(task, nullptr, task->search, hConn);
                if (body) {
                    status = postChat(body);
                    free(body);
                    parsed = (status == 200)
                     ? (streamNow ? FinalizeStreamReply(resp, respLen, task->search, sse.done)
                                  : ParseChatReply(resp, respLen, task->search))
                     : 0;
            // 第百九十九轮: 服务端/网关若无视 Accept 直接回了整份 JSON(不是 SSE),
            // 流式解析什么都拿不到 —— 这时按非流式再解析一次, 别把一个好回复判成失败.
            if (parsed == 0 && status == 200 && streamNow) {
                parsed = ParseChatReply(resp, respLen, task->search);
            }
                }
            }
            break;
        }
        if (status == 200) {
            g_FileIdRejects = 0;   // 成功一次就把"连续被拒"计数清零(否则两次偶发 400 会永久关掉 file_id)
            if (streamNow) g_StreamRejects = 0;   // 同上: 流式成功一次就清零
            if (parsed != 0) {
                InterlockedExchange(&g_ChatState, 2);
            } else {
                // 解析失败: 原始响应落盘(控制台只截前 400 字节, 看不出结构问题)
                DumpSearchDebug(resp, respLen);
                ChatFail("Empty or unparsable reply (see console for raw response)");
            }
        } else {
            ChatFailHttp(status);
            // 2026-08-29: HTTP 错误时打印响应体前 400 字节——服务端错误信息通常就在响应体里
            if (respLen > 0) {
                size_t pl = (respLen < 400) ? respLen : 400;
                ConsoleMsg("P2DS: http %d response preview: %.*s\n",
                           status, static_cast<int>(pl), resp);
            }
        }
    }

done:
    p2dscrash::SetStage("ChatThread: finishing");
    ConsoleMsg("P2DS: chat request finished (%lu ms total = send %d + first byte %d + body %d; "
               "resp %d B, state=%d)\n",
               GetTickCount() - tStart, msSend, msFirst, msBody,
               static_cast<int>(respLen), static_cast<int>(g_ChatState));
    // 第百九十四轮: 响应缓冲在 free 之前必须是好的(worker 先置 state=2 再 free, 主线程可能已重发)
    p2dsheap::CheckBlock(resp, "chat response");
    free(resp);
    p2dscrash::SetStage("ChatThread: response freed");
    p2dsheap::CheckStage("chat finish");
    g_Api.CloseHandleFn(hConn);
    g_Api.CloseHandleFn(hSession);
    p2dscrash::SetStage("ChatThread: free task");
    free(task->images);
    free(task->texts);
    free(task);
    p2dsheap::CheckStage("chat teardown");
    p2dscrash::SetStage("ChatThread: idle");
    return 0;
}


// ============================================================================
// 识图请求(2026-08-23, <<SEE:>> 用): 读本地截图 -> base64 -> 模型识图 -> 文字描述.
// 2026-11-14: 不再有独立的视觉模型——官方 deepseek-flash(V4.1) 内置图像理解,
// 调用方传 P2DS_API_VISION(= deepseek-flash); 旧的 deepseek-v4-flash-vision-exp
// 已下线(服务端会把该名字按 Flash 承接). 与对话请求完全独立:
// 独立状态机/线程/取消句柄, 可与对话并行.
// ============================================================================
volatile LONG g_VisionState = 0;      // 0=空闲 1=请求中 2=成功 3=失败
char          g_VisionReply[8192] = {0};
HANDLE        g_VisionThread = nullptr;
static volatile PVOID g_VisionActiveReq = nullptr;   // 取消用(与对话同款单关闭者语义)

// 单张截图上限 8MB(超出拒绝, 防 base64 爆炸; 官方单图上限 32MiB/请求体 48MiB,
// 现在按内容判断格式, jpeg/png/webp/gif 都行, 见 guides/vision.md)
const size_t kMaxVisionImage = 8 * 1024 * 1024;

struct VisionTask {
    char key[512];
    char model[128];
    char imagePath[MAX_PATH];
    char prompt[512];
};

void VisionFail(const char* msg) {
    snprintf(g_VisionReply, sizeof(g_VisionReply), "%s", msg);
    InterlockedExchange(&g_VisionState, 3);
}

static void VisionReqDone(void* hReq) {
    if (InterlockedExchangePointer(&g_VisionActiveReq, nullptr) == hReq) {
        g_Api.CloseHandleFn(hReq);
    }
}

// base64 编码(OpenAI 兼容 image_url 的 data URL 用; 自写, 无外部依赖)
void Base64Encode(const unsigned char* src, size_t len, char* dst, size_t cap) {
    static const char kTbl[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < len && o + 4 < cap; i += 3) {
        unsigned a = src[i];
        unsigned b = (i + 1 < len) ? src[i + 1] : 0;
        unsigned c = (i + 2 < len) ? src[i + 2] : 0;
        dst[o++] = kTbl[a >> 2];
        dst[o++] = kTbl[((a & 3) << 4) | (b >> 4)];
        dst[o++] = (i + 1 < len) ? kTbl[((b & 15) << 2) | (c >> 6)] : '=';
        dst[o++] = (i + 2 < len) ? kTbl[c & 63] : '=';
    }
    dst[o] = 0;
}

// POST 视觉请求(大 body: base64 图片; 独立取消句柄; 响应体短)
int VisionPost(void* hConn, const char* key, const char* body,
               char* outBuf, size_t outCap, size_t* outLen) {
    const wchar_t* accept[] = { L"application/json", nullptr };
    void* hReq = g_Api.OpenRequest(hConn, L"POST", L"/chat/completions", nullptr, nullptr,
                                   accept, WINHTTP_FLAG_SECURE);
    if (!hReq) return -1;
    InterlockedExchangePointer(&g_VisionActiveReq, hReq);   // 登记句柄(供主线程取消)
    char headerA[1300];
    snprintf(headerA, sizeof(headerA),
             "Content-Type: application/json\r\nAuthorization: Bearer %s\r\n", key);
    wchar_t header[1300] = {0};
    MultiByteToWideChar(CP_UTF8, 0, headerA, -1, header, 1300);
    g_Api.AddRequestHeaders(hReq, header, static_cast<unsigned long>(-1L),
                            WINHTTP_ADDREQ_FLAG_ADD);
    size_t bodyLen = strlen(body);
    int sendOk = g_Api.SendRequest(hReq, nullptr, 0, const_cast<char*>(body),
                                   static_cast<unsigned long>(bodyLen),
                                   static_cast<unsigned long>(bodyLen), nullptr);
    if (!sendOk) { VisionReqDone(hReq); return -1; }
    if (!g_Api.ReceiveResponse(hReq, nullptr)) { VisionReqDone(hReq); return -1; }
    unsigned long status = 0, size = sizeof(status), index = 0;
    g_Api.QueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                       WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, &index);
    // 读响应体: 首字节前最多等 1 秒, 收到数据后再遇零数据最多等 2 秒
    size_t respLen = 0;
    unsigned long zeroWaits = 0, maxZeroWait = 20;
    for (;;) {
        unsigned long avail = 0;
        if (!g_Api.QueryDataAvailable(hReq, &avail)) break;
        if (avail == 0) {
            if (++zeroWaits > maxZeroWait) break;
            Sleep(50);
            continue;
        }
        zeroWaits = 0;
        maxZeroWait = 40;
        unsigned long chunk = (avail > outCap - respLen - 1)
                              ? static_cast<unsigned long>(outCap - respLen - 1) : avail;
        if (chunk == 0) break;
        unsigned long read = 0;
        if (!g_Api.ReadData(hReq, outBuf + respLen, chunk, &read)) break;
        if (read == 0) break;
        respLen += read;
        if (respLen + 1 >= outCap) break;
    }
    outBuf[respLen] = 0;
    if (outLen) *outLen = respLen;
    VisionReqDone(hReq);
    return static_cast<int>(status);
}

unsigned __stdcall VisionThread(void* param) {
    p2dscrash::SetThreadTag("net-vision");
    p2dscrash::SetStage("VisionThread: describe image");
    VisionTask* task = static_cast<VisionTask*>(param);
    if (!LoadWinHttp()) {
        VisionFail("WinHTTP unavailable (winhttp.dll failed to load)");
        free(task);
        return 0;
    }

    // 读图片文件(线程内做 IO, 不卡主线程)
    FILE* f = fopen(task->imagePath, "rb");
    if (!f) {
        VisionFail("Image file not found");
        free(task);
        return 0;
    }
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsize <= 0 || static_cast<size_t>(fsize) > kMaxVisionImage) {
        fclose(f);
        VisionFail("Image too large or empty (limit 8MB)");
        free(task);
        return 0;
    }
    unsigned char* img = static_cast<unsigned char*>(malloc(static_cast<size_t>(fsize)));
    if (!img) {
        fclose(f);
        VisionFail("Out of memory reading image");
        free(task);
        return 0;
    }
    size_t got = fread(img, 1, static_cast<size_t>(fsize), f);
    fclose(f);
    if (got != static_cast<size_t>(fsize)) {
        free(img);
        VisionFail("Failed to read image file");
        free(task);
        return 0;
    }

    // base64(data URL 用; 容量 = 每 3 字节 -> 4 字符 + 1)
    size_t b64Cap = (got + 2) / 3 * 4 + 1;
    char* b64 = static_cast<char*>(malloc(b64Cap));
    if (!b64) {
        free(img);
        VisionFail("Out of memory encoding image");
        free(task);
        return 0;
    }
    Base64Encode(img, got, b64, b64Cap);
    free(img);

    // MIME 按扩展名(2026-08-23 用户询问 .png 后修正): jpg/jpeg -> image/jpeg,
    // png -> image/png; TGA 防御性拒绝(FileAgent 已先拦, 这里双保险)
    const char* dot = strrchr(task->imagePath, '.');
    const char* mime = "image/jpeg";
    if (dot && _stricmp(dot, ".png") == 0) {
        mime = "image/png";
    } else if (dot && _stricmp(dot, ".tga") == 0) {
        VisionFail("TGA screenshot unsupported by vision model (use jpeg)");
        free(b64);
        free(task);
        return 0;
    }

    // JSON 请求体: OpenAI 兼容 content 数组(文本提示 + 图片 data URL)
    char escPrompt[1024];
    JsonEscapeInto(task->prompt, escPrompt, sizeof(escPrompt));
    size_t need = 512 + strlen(escPrompt) + strlen(mime) + strlen(b64) + 256;
    char* body = static_cast<char*>(malloc(need));
    if (!body) {
        free(b64);
        VisionFail("Out of memory building vision request");
        free(task);
        return 0;
    }
    snprintf(body, need,
             "{\"model\":\"%s\",\"messages\":[{\"role\":\"user\",\"content\":"
             "[{\"type\":\"text\",\"text\":\"%s\"},"
             "{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:%s;base64,%s\"}}]}]}",
             task->model, escPrompt, mime, b64);
    free(b64);

    void* hSession = g_Api.Open(L"P2DS/1.0", 0, nullptr, nullptr, 0);
    if (!hSession) {
        VisionFail("Failed to init HTTP session");
        free(body);
        free(task);
        return 0;
    }
    g_Api.SetTimeouts(hSession, 10000, 10000, 10000, 30000);   // 视觉生成较慢, 放宽
    void* hConn = g_Api.Connect(hSession, L"api.deepseek.com", 443, 0);
    if (!hConn) {
        VisionFail("Cannot connect to api.deepseek.com");
        g_Api.CloseHandleFn(hSession);
        free(body);
        free(task);
        return 0;
    }

    char resp[65536];
    size_t respLen = 0;
    int status = VisionPost(hConn, task->key, body, resp, sizeof(resp), &respLen);
    free(body);
    if (status == 200) {
        // OpenAI 兼容: choices[0].message.content 里是描述文本
        if (ExtractField(resp, "content", g_VisionReply, sizeof(g_VisionReply)) &&
            g_VisionReply[0]) {
            TruncateInvalidUtf8(g_VisionReply);
            StripMarkdownLight(g_VisionReply);
            InterlockedExchange(&g_VisionState, 2);
        } else {
            VisionFail("Empty or unparsable vision reply");
        }
    } else if (status == 401) {
        VisionFail("Invalid API key (HTTP 401)");
    } else if (status == 402) {
        VisionFail("Insufficient balance (HTTP 402)");
    } else if (status < 0) {
        VisionFail("Vision request failed (network error)");
    } else {
        char msg[64];
        snprintf(msg, sizeof(msg), "Vision request failed (HTTP %lu)", status);
        VisionFail(msg);
    }
    if (status != 200) {   // 2026-08-29: 成功路径不再打(每轮一条噪音, vision result received 已够); 失败才打
        ConsoleMsg("P2DS: vision request finished (HTTP %d, %d bytes)\n",
                   status, static_cast<int>(respLen));
    }
    g_Api.CloseHandleFn(hConn);
    g_Api.CloseHandleFn(hSession);
    free(task);
    return 0;
}

// ============================================================================
// 网页抓取(fetch, 2026-11-14): 官方原始 JSON 接口(见 docs/deepseek-api/zh-cn/guides/search.md)
//   POST https://api.deepseek.com/v1/tools/fetch   {"url":"https://example.com/a"}
//   -> {"title":"Example article","content":"# Example article\n\nArticle content."}
// 为什么插件自己抓: 服务端工具 deepseek_read_url 只读"最后一条用户消息里的链接",
// 而模型本身也不会"打开网页"(它只收到抓回来的那段文本). 想让 AI 读玩家给的网址,
// 或者读搜索结果里某一页的正文, 只能由插件自己抓成 Markdown 再喂进上下文.
// 计费: 5 元/1000 次成功请求(失败不计费), 单域名 QPS 25; 抓不到时官方给 404 语义.
// ============================================================================
const size_t kMaxFetchBody = 24u * 1024u;   // 正文上限: 再长纯烧 token, 截断并标注
const size_t kFetchRespCap = 96u * 1024u;   // 响应缓冲(正文被 JSON 转义后会变长)

volatile LONG g_FetchState = 0;                  // 0=空闲 1=请求中 2=成功 3=失败
char          g_FetchTitle[512] = {0};           // 页面标题(可能为空串)
char          g_FetchBody[kMaxFetchBody] = {0};  // 正文(Markdown)
size_t        g_FetchBodyLen = 0;                // g_FetchBody 的有效长度(不含结尾 0)
char          g_FetchErr[256] = {0};             // 失败原因(一行, 给 AI 和玩家看)
HANDLE        g_FetchThread = nullptr;
static volatile PVOID g_FetchActiveReq = nullptr;   // 取消用(与对话同款单关闭者语义)

struct FetchTask {
    char key[512];
    char url[8192];
};

void FetchFail(const char* msg) {
    snprintf(g_FetchErr, sizeof(g_FetchErr), "%s", msg ? msg : "fetch failed");
    InterlockedExchange(&g_FetchState, 3);
}

static void FetchReqDone(void* hReq) {
    if (InterlockedExchangePointer(&g_FetchActiveReq, nullptr) == hReq) {
        g_Api.CloseHandleFn(hReq);
    }
}

// JSON 字符串解码(比 ExtractField/ExtractJsonString 严格: \uXXXX 转成真正的 UTF-8,
// 代理对也处理). 官方 fetch 返回的 content 里 \n / \t / \" 与中文原文混在一起,
// 照抄转义序列等于把反斜杠念给模型(2026-11-14 与 P2dsAsr.cpp 的乱码同源: 不能逐字节
// 当成 Unicode 码点处理).
size_t DecodeJsonString(const char* p, char* out, size_t cap) {
    size_t j = 0;
    while (*p && *p != '"' && j + 1 < cap) {
        if (*p != '\\') { out[j++] = *p++; continue; }
        ++p;
        if (!*p) break;
        const char e = *p;
        if (e == 'n') { out[j++] = '\n'; ++p; }
        else if (e == 'r') { out[j++] = '\r'; ++p; }
        else if (e == 't') { out[j++] = '\t'; ++p; }
        else if (e == 'b' || e == 'f') { ++p; }          // 退格/换页: 直接丢掉
        else if (e == 'u' && p[1] && p[2] && p[3] && p[4]) {
            unsigned cp = 0;
            for (int k = 1; k <= 4; ++k) {
                const char h = p[k];
                cp <<= 4;
                if (h >= '0' && h <= '9') cp |= static_cast<unsigned>(h - '0');
                else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned>(h - 'a' + 10);
                else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned>(h - 'A' + 10);
            }
            p += 5;
            if (cp >= 0xD800 && cp <= 0xDBFF && p[0] == '\\' && p[1] == 'u' &&
                p[2] && p[3] && p[4] && p[5]) {
                unsigned lo = 0;
                for (int k = 2; k <= 5; ++k) {
                    const char h = p[k];
                    lo <<= 4;
                    if (h >= '0' && h <= '9') lo |= static_cast<unsigned>(h - '0');
                    else if (h >= 'a' && h <= 'f') lo |= static_cast<unsigned>(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') lo |= static_cast<unsigned>(h - 'A' + 10);
                }
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                    p += 6;
                }
            }
            if (cp < 0x80) {
                if (j + 1 < cap) out[j++] = static_cast<char>(cp);
            } else if (cp < 0x800) {
                if (j + 2 < cap) {
                    out[j++] = static_cast<char>(0xC0 | (cp >> 6));
                    out[j++] = static_cast<char>(0x80 | (cp & 0x3F));
                }
            } else if (cp < 0x10000) {
                if (j + 3 < cap) {
                    out[j++] = static_cast<char>(0xE0 | (cp >> 12));
                    out[j++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                    out[j++] = static_cast<char>(0x80 | (cp & 0x3F));
                }
            } else if (j + 4 < cap) {
                out[j++] = static_cast<char>(0xF0 | (cp >> 18));
                out[j++] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
                out[j++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                out[j++] = static_cast<char>(0x80 | (cp & 0x3F));
            }
        } else { out[j++] = e; ++p; }        // \" \\ \/ 等
    }
    out[j] = 0;
    return j;
}

// 取顶层 "title" / "content" 字符串值(允许为空串; 找不到返回 false)
bool FetchExtractField(const char* json, const char* field, char* out, size_t cap) {
    char key[32];
    snprintf(key, sizeof(key), "\"%s\"", field);
    const char* p = strstr(json, key);
    while (p) {
        const char* v = p + strlen(key);
        while (*v == ' ' || *v == ':' || *v == '\t' || *v == '\n' || *v == '\r') ++v;
        if (*v == '"') {
            DecodeJsonString(v + 1, out, cap);
            return true;
        }
        p = strstr(p + strlen(key), key);
    }
    if (cap) out[0] = 0;
    return false;
}

// POST /v1/tools/fetch(独立取消句柄; 响应可能几十 KB, 不能走对话那条共享句柄的 PostJson)
int FetchPost(void* hConn, const char* key, const char* body,
              char* outBuf, size_t outCap, size_t* outLen) {
    const wchar_t* accept[] = { L"application/json", nullptr };
    void* hReq = g_Api.OpenRequest(hConn, L"POST", L"/v1/tools/fetch", nullptr, nullptr,
                                   accept, WINHTTP_FLAG_SECURE);
    if (!hReq) return -1;
    InterlockedExchangePointer(&g_FetchActiveReq, hReq);   // 登记句柄(供主线程取消)
    char headerA[1300];
    snprintf(headerA, sizeof(headerA),
             "Content-Type: application/json\r\nAuthorization: Bearer %s\r\n", key);
    wchar_t header[1300] = {0};
    MultiByteToWideChar(CP_UTF8, 0, headerA, -1, header, 1300);
    g_Api.AddRequestHeaders(hReq, header, static_cast<unsigned long>(-1L),
                            WINHTTP_ADDREQ_FLAG_ADD);
    size_t bodyLen = strlen(body);
    int sendOk = g_Api.SendRequest(hReq, nullptr, 0, const_cast<char*>(body),
                                   static_cast<unsigned long>(bodyLen),
                                   static_cast<unsigned long>(bodyLen), nullptr);
    if (!sendOk) { FetchReqDone(hReq); return -1; }
    if (!g_Api.ReceiveResponse(hReq, nullptr)) { FetchReqDone(hReq); return -1; }
    unsigned long status = 0, size = sizeof(status), index = 0;
    g_Api.QueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                       WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, &index);
    // 读响应体: 首字节前最多等 1 秒(抓网页比对话快得多), 收到数据后遇零数据再等 2 秒
    size_t respLen = 0;
    unsigned long zeroWaits = 0, maxZeroWait = 20;
    for (;;) {
        unsigned long avail = 0;
        if (!g_Api.QueryDataAvailable(hReq, &avail)) break;
        if (avail == 0) {
            if (++zeroWaits > maxZeroWait) break;
            Sleep(50);
            continue;
        }
        zeroWaits = 0;
        maxZeroWait = 40;
        unsigned long chunk = (avail > outCap - respLen - 1)
                              ? static_cast<unsigned long>(outCap - respLen - 1) : avail;
        if (chunk == 0) break;
        unsigned long read = 0;
        if (!g_Api.ReadData(hReq, outBuf + respLen, chunk, &read)) break;
        if (read == 0) break;
        respLen += read;
        if (respLen + 1 >= outCap) break;
    }
    outBuf[respLen] = 0;
    if (outLen) *outLen = respLen;
    FetchReqDone(hReq);
    return static_cast<int>(status);
}

unsigned __stdcall FetchThread(void* param) {
    p2dscrash::SetThreadTag("net-fetch");
    p2dscrash::SetStage("FetchThread: read url");
    FetchTask* task = static_cast<FetchTask*>(param);
    g_FetchTitle[0] = 0;
    g_FetchBody[0] = 0;
    g_FetchBodyLen = 0;
    g_FetchErr[0] = 0;
    if (!task) { FetchFail("Out of memory for fetch task"); return 0; }
    if (!LoadWinHttp()) {
        FetchFail("WinHTTP unavailable (winhttp.dll failed to load)");
        free(task);
        return 0;
    }
    if (strncmp(task->url, "http://", 7) != 0 && strncmp(task->url, "https://", 8) != 0) {
        FetchFail("URL must start with http:// or https://");
        free(task);
        return 0;
    }
    char escUrl[8300];
    JsonEscapeInto(task->url, escUrl, sizeof(escUrl));
    const size_t bodyNeed = strlen(escUrl) + 32;
    char* body = static_cast<char*>(malloc(bodyNeed));
    if (!body) {
        FetchFail("Out of memory building fetch request");
        free(task);
        return 0;
    }
    snprintf(body, bodyNeed, "{\"url\":\"%s\"}", escUrl);

    void* hSession = g_Api.Open(L"P2DS/1.0", 0, nullptr, nullptr, 0);
    if (!hSession) {
        FetchFail("Failed to init HTTP session");
        free(body);
        free(task);
        return 0;
    }
    g_Api.SetTimeouts(hSession, 10000, 10000, 15000, 25000);
    void* hConn = g_Api.Connect(hSession, L"api.deepseek.com", 443, 0);
    if (!hConn) {
        FetchFail("Cannot connect to api.deepseek.com");
        g_Api.CloseHandleFn(hSession);
        free(body);
        free(task);
        return 0;
    }

    char* resp = static_cast<char*>(malloc(kFetchRespCap));
    if (!resp) {
        FetchFail("Out of memory for fetch response");
        g_Api.CloseHandleFn(hConn);
        g_Api.CloseHandleFn(hSession);
        free(body);
        free(task);
        return 0;
    }
    size_t respLen = 0;
    const int status = FetchPost(hConn, task->key, body, resp, kFetchRespCap, &respLen);
    free(body);
    if (status == 200) {
        FetchExtractField(resp, "title", g_FetchTitle, sizeof(g_FetchTitle));
        g_FetchBodyLen = FetchExtractField(resp, "content", g_FetchBody, kMaxFetchBody);
        if (g_FetchBodyLen > 0) {
            TruncateInvalidUtf8(g_FetchBody);      // 截断可能劈开 UTF-8, 修尾
            g_FetchBodyLen = strlen(g_FetchBody);
        }
        if (g_FetchBodyLen == 0) {
            FetchFail("Page has no readable text (empty content)");
        } else {
            InterlockedExchange(&g_FetchState, 2);
            ConsoleMsg("P2DS: fetch ok (%d chars markdown, title=%s)\n",
                       static_cast<int>(g_FetchBodyLen),
                       g_FetchTitle[0] ? g_FetchTitle : "(none)");
        }
    } else if (status == 401) {
        FetchFail("Invalid API key (HTTP 401)");
    } else if (status == 402) {
        FetchFail("Insufficient balance (HTTP 402)");
    } else if (status == 403) {
        FetchFail("Fetch rejected by safety policy (HTTP 403)");
    } else if (status == 404) {
        FetchFail("No readable page (blocked / not found / no markdown text, HTTP 404)");
    } else if (status == 429) {
        FetchFail("Fetch rate limited (HTTP 429), try again later");
    } else if (status < 0) {
        FetchFail("Fetch request failed (network error)");
    } else {
        char msg[80];
        snprintf(msg, sizeof(msg), "Fetch request failed (HTTP %lu)", status);
        FetchFail(msg);
    }
    if (status != 200) {
        ConsoleMsg("P2DS: fetch failed (HTTP %d, %d bytes): %s)\n", status,
                   static_cast<int>(respLen), g_FetchErr);
    }
    free(resp);
    g_Api.CloseHandleFn(hConn);
    g_Api.CloseHandleFn(hSession);
    free(task);
    return 0;
}

} // namespace

// 第两百零八轮: 线程句柄退休. _beginthreadex 的句柄由调用方关, 以前每轮 Start*
// 直接覆盖变量 ⇒ autoplay 一小时泄漏数百个内核对象.
static void RetireHandle(HANDLE* h, const char* what) {
    if (!h || !*h) return;
    const DWORD w = WaitForSingleObject(*h, 200);
    CloseHandle(*h);
    *h = nullptr;
    if (w != WAIT_OBJECT_0) {
        ConsoleMsg("P2DS: WARNING: %s thread still running when a new one starts; old handle closed\n", what);
    }
}

// ---- 空间资源回收(第两百零七轮, 玩家 m06075) ----
// 把"这张图已经用不上了"交给回收线程(删服务端副本 + 删本地文件). 队列满时丢最旧的一条.
// key = 删除请求要用的 API key(UI 侧的 g_Key); 空 key 时只删本地文件.
void QueueScreenshotReclaim(const char* path, const char* key) {
    if (!path || !path[0] || g_ReclaimStop) return;
    const LONG head = g_ReclaimHead;
    if (head - g_ReclaimTail >= P2DS_RECLAIM_MAX) {   // 满了: 丢最旧的一条(漏删由 TTL 兜底)
        InterlockedExchange(&g_ReclaimTail, g_ReclaimTail + 1);
        InterlockedIncrement(&g_ReclaimFail);
    }
    ReclaimItem* it = &g_ReclaimQueue[head % P2DS_RECLAIM_MAX];
    snprintf(it->path, sizeof(it->path), "%s", path);
    snprintf(it->key, sizeof(it->key), "%s", (key && key[0]) ? key : "");
    InterlockedExchange(&g_ReclaimHead, head + 1);
    // 回收线程是常驻的 —— 只有它自己收手退出了(留下了句柄)才关掉, 否则会变成两条线程
    if (g_ReclaimThread && WaitForSingleObject(g_ReclaimThread, 0) == WAIT_OBJECT_0) {
        CloseHandle(g_ReclaimThread);
        g_ReclaimThread = nullptr;
    }
    if (!g_ReclaimThread) {
        if (!LoadWinHttp()) return;
        g_ReclaimThread = reinterpret_cast<HANDLE>(
            _beginthreadex(nullptr, 0, &ReclaimThread, nullptr, 0, nullptr));
        if (!g_ReclaimThread) ConsoleMsg("P2DS: WARNING: reclaim thread did not start\n");
        else ConsoleMsg("P2DS: reclaim: worker started\n");
    }
}

void SetScreenshotReclaimEnabled(bool on) {
    InterlockedExchange(&g_ReclaimOn, on ? 1 : 0);
}

bool ScreenshotReclaimEnabled() {
    return g_ReclaimOn != 0;
}

void ScreenshotReclaimStats(int* done, int* fail) {
    if (done) *done = static_cast<int>(g_ReclaimDone);
    if (fail) *fail = static_cast<int>(g_ReclaimFail);
}
bool StartVisionRequest(const char* key, const char* model, const char* imagePath,
                        const char* prompt) {
    if (!imagePath || !imagePath[0]) return false;
    if (InterlockedCompareExchange(&g_VisionState, 1, 0) != 0) return false;   // 已有识图请求
    g_VisionReply[0] = 0;
    VisionTask* task = static_cast<VisionTask*>(malloc(sizeof(VisionTask)));
    if (!task) {
        InterlockedExchange(&g_VisionState, 0);
        return false;
    }
    memset(task, 0, sizeof(VisionTask));
    snprintf(task->key, sizeof(task->key), "%s", key ? key : "");
    snprintf(task->model, sizeof(task->model), "%s",
             (model && model[0]) ? model : "deepseek-flash");
    snprintf(task->imagePath, sizeof(task->imagePath), "%s", imagePath);
    snprintf(task->prompt, sizeof(task->prompt), "%s",
             (prompt && prompt[0]) ? prompt : "描述这张图片的内容");
    RetireHandle(&g_VisionThread, "vision");
    g_VisionThread = reinterpret_cast<HANDLE>(
        _beginthreadex(nullptr, 0, &VisionThread, task, 0, nullptr));
    if (!g_VisionThread) {
        free(task);
        InterlockedExchange(&g_VisionState, 0);
        return false;
    }
    return true;
}

int PollVisionState() {
    int s = static_cast<int>(g_VisionState);
    if (s == 2 || s == 3) {
        InterlockedExchange(&g_VisionState, 0);   // 终态读取后自动复位, 允许再次发起
    }
    return s;
}

const char* GetVisionReply() {
    return g_VisionReply;
}

// 强制取消进行中的识图请求(与 CancelChatRequest 同款: 关请求句柄, 工作线程以失败结束)
void CancelVisionRequest() {
    void* h = InterlockedExchangePointer(&g_VisionActiveReq, nullptr);
    if (h && g_Api.CloseHandleFn) {
        g_Api.CloseHandleFn(h);
    }
}

bool StartFetchRequest(const char* key, const char* url) {
    if (!url || !url[0]) return false;
    if (InterlockedCompareExchange(&g_FetchState, 1, 0) != 0) return false;   // 已有抓取在跑
    FetchTask* task = static_cast<FetchTask*>(malloc(sizeof(FetchTask)));
    if (!task) {
        InterlockedExchange(&g_FetchState, 0);
        return false;
    }
    memset(task, 0, sizeof(FetchTask));
    snprintf(task->key, sizeof(task->key), "%s", key ? key : "");
    snprintf(task->url, sizeof(task->url), "%s", url);
    RetireHandle(&g_FetchThread, "fetch");
    g_FetchThread = reinterpret_cast<HANDLE>(
        _beginthreadex(nullptr, 0, &FetchThread, task, 0, nullptr));
    if (!g_FetchThread) {
        free(task);
        InterlockedExchange(&g_FetchState, 0);
        return false;
    }
    return true;
}

int PollFetchState() {
    const int s = static_cast<int>(g_FetchState);
    if (s == 2 || s == 3) {
        InterlockedExchange(&g_FetchState, 0);   // 终态读取后自动复位, 允许再次发起
    }
    return s;
}

const char* GetFetchTitle() { return g_FetchTitle; }
const char* GetFetchBody()  { return g_FetchBody; }
const char* GetFetchError() { return g_FetchErr; }

// 强制取消抓取请求(与 CancelVisionRequest 同款: 关请求句柄, 工作线程以失败结束)
void CancelFetchRequest() {
    void* h = InterlockedExchangePointer(&g_FetchActiveReq, nullptr);
    if (h && g_Api.CloseHandleFn) {
        g_Api.CloseHandleFn(h);
    }
}

bool StartConnectionTest(const char* key) {
    if (InterlockedCompareExchange(&g_State, 1, 0) != 0) return false;   // 已有测试在跑
    g_Message[0] = 0;
    char* copy = _strdup(key ? key : "");
    if (!copy) {
        InterlockedExchange(&g_State, 0);
        return false;
    }
    RetireHandle(&g_Thread, "test");
    g_Thread = reinterpret_cast<HANDLE>(
        _beginthreadex(nullptr, 0, &TestThread, copy, 0, nullptr));
    if (!g_Thread) {
        free(copy);
        InterlockedExchange(&g_State, 0);
        return false;
    }
    return true;
}

int PollTestState() {
    int s = static_cast<int>(g_State);
    if (s == 2 || s == 3) {
        InterlockedExchange(&g_State, 0);   // 终态读取后自动复位, 允许再次发起
    }
    return s;
}

const char* GetTestMessage() {
    return g_Message;
}

bool StartChatRequest(const char* key, const char* model,
                      bool thinking, bool search,
                      const ChatMessage* messages, int messageCount,
                      const char* imagePath, bool forceDeepThink) {
    if (messageCount <= 0 || messageCount > P2DS_CHAT_MAX_MESSAGES || !messages) {
        return false;
    }
    if (InterlockedCompareExchange(&g_ChatState, 1, 0) != 0) return false;   // 已有请求在跑
    g_ChatReply[0] = 0;
    InterlockedExchange(&g_ReplyTruncated, 0);   // 第两百一十七轮: 截断标志按请求计
    // 第百九十九轮: 流式缓冲每次请求从零开始(思考窗口读的就是它)
    g_ChatReasoning[0] = 0;
    InterlockedExchange(&g_ChatReplyLen, 0);
    InterlockedExchange(&g_ChatReasoningLen, 0);
    InterlockedExchange(&g_ChatStreaming, 0);
    ChatTask* task = static_cast<ChatTask*>(malloc(sizeof(ChatTask)));
    if (!task) {
        InterlockedExchange(&g_ChatState, 0);
        return false;
    }
    memset(task, 0, sizeof(ChatTask));
    snprintf(task->key, sizeof(task->key), "%s", key ? key : "");
    // 兜底模型名必须与当前阵容一致(2026-11-14): 旧名 deepseek-chat 已下线,
    // 现在默认走 deepseek-flash(V4.1 Flash, 支持图像输入). 调用方(P2dsUI 的
    // ApiModelName)总传合法名字, 这里只是防御性兜底.
    snprintf(task->model, sizeof(task->model), "%s",
             (model && model[0]) ? model : "deepseek-flash");
    task->thinking = thinking;
    task->forceDeepThink = forceDeepThink;
    task->stream = (g_StreamEnabled != 0);   // 第百九十九轮: 流式(服务端拒过就自动关)
    task->search = search;
    // v0.6.0 单跳看图: 记住要挂的图片路径(空串 = 纯文本请求). 真正读文件 +
    // base64 编码在工作线程的 BuildChatBody 里做, 这里只存路径, 不阻塞调用方.
    snprintf(task->imagePath, sizeof(task->imagePath), "%s",
             (imagePath && imagePath[0]) ? imagePath : "");

    // 消息文本拼接成一段连续缓冲(线程里再按 \0 切分)
    size_t total = 0;
    for (int i = 0; i < messageCount; ++i) {
        total += strlen(messages[i].text ? messages[i].text : "") + 1;
    }
    task->texts = static_cast<char*>(malloc(total ? total : 1));
    if (!task->texts) {
        free(task);
        InterlockedExchange(&g_ChatState, 0);
        return false;
    }
    char* dst = task->texts;
    for (int i = 0; i < messageCount; ++i) {
        const char* t = messages[i].text ? messages[i].text : "";
        const char* r = messages[i].role ? messages[i].role : "";
        task->roles[i] = (r[0] == 'a') ? 'a' : (r[0] == 's' ? 's' : 'u');
        size_t len = strlen(t);
        memcpy(dst, t, len + 1);
        dst += len + 1;
    }
    task->msgCount = messageCount;

    // v0.6.0 (2026-11-14, 多帧历史): 每条消息的附图路径也拼成一段连续缓冲(空串 = 不带图).
    // imagePath 参数是"当前这一帧", 覆盖到最后一条 user 消息上(旧调用点不用改);
    // 历史帧走 ChatMessage::image. 路径只拷字符串, 读文件/base64 全在工作线程里做.
    size_t imgTotal = 1;
    for (int i = 0; i < messageCount; ++i) {
        imgTotal += strlen(messages[i].image ? messages[i].image : "") + 1;
    }
    task->images = static_cast<char*>(malloc(imgTotal));
    if (!task->images) {
        free(task->texts);
        free(task);
        InterlockedExchange(&g_ChatState, 0);
        return false;
    }
    {
        int lastUserIdx = -1;
        for (int i = 0; i < messageCount; ++i) {
            if (task->roles[i] == 'u') lastUserIdx = i;
        }
        char* idst = task->images;
        for (int i = 0; i < messageCount; ++i) {
            const char* im = (i == lastUserIdx && imagePath && imagePath[0])
                             ? imagePath
                             : (messages[i].image ? messages[i].image : "");
            const size_t len = strlen(im);
            memcpy(idst, im, len + 1);
            idst += len + 1;
        }
    }

    RetireHandle(&g_ChatThread, "chat");
    g_ChatThread = reinterpret_cast<HANDLE>(
        _beginthreadex(nullptr, 0, &ChatThread, task, 0, nullptr));
    if (!g_ChatThread) {
        free(task->images);
        free(task->texts);
        free(task);
        InterlockedExchange(&g_ChatState, 0);
        return false;
    }
    return true;
}

int PollChatState() {
    int s = static_cast<int>(g_ChatState);
    if (s == 2 || s == 3) {
        InterlockedExchange(&g_ChatState, 0);   // 终态读取后自动复位, 允许再次发起
    }
    return s;
}

// 第两百零八轮: 只读查询(不消费终态).
// ChatRequestPending: UI 在 BeginTurn 之前问"现在能不能发" —— 以前先 BeginTurn 再发,
//   发不出去的那次会把正在飞的请求的待定轮次抹掉(PollChat 报 reply without pending turn).
// PeekChatState: 绘制钩子的轮询用它先看一眼回复里有没有 <<CMD:>>, 有就交给服务器帧那条路径.
bool ChatRequestPending() { return g_ChatState != 0; }

int PeekChatState() { return static_cast<int>(g_ChatState); }

const char* GetChatReply() {
    return g_ChatReply;
}

// 第两百一十七轮: 本轮回复是否达到输出上限(max_tokens)被截断 —— 读一次即清零.
// 非流式的整段 JSON 与流式的最后一帧都带 finish_reason, 两处都已置位(见 FinishReasonIs).
bool TakeChatReplyTruncated() {
    return InterlockedExchange(&g_ReplyTruncated, 0) != 0;
}

// ===== 流式输出(2026-12-03, 第百九十九轮) =====
// 主线程每帧读: 已经收到的正文 / 思考(不超过 cap-1; 0 = 还没到). 请求还在跑时它会
// 一直变长(逐 delta 追加), 请求结束后照旧用 GetChatReply() 取清洗过的完整回复.
static int CopyStreamBuf(const char* src, volatile LONG* len, char* out, int cap) {
    if (!out || cap <= 1) return 0;
    LONG n = *len;
    if (n < 0) n = 0;
    if (n > cap - 1) n = cap - 1;
    memcpy(out, src, static_cast<size_t>(n));
    out[n] = 0;
    return static_cast<int>(n);
}

int CopyChatStream(char* out, int cap) {
    return CopyStreamBuf(g_ChatReply, &g_ChatReplyLen, out, cap);
}

int CopyChatReasoning(char* out, int cap) {
    return CopyStreamBuf(g_ChatReasoning, &g_ChatReasoningLen, out, cap);
}

// 本次请求是不是流式, 且还在跑(UI 只在此时画流式面板)
// 正文已经收到的字节数(UI 用它判断"思考结束、开始出正文")
int ChatStreamLength() { return static_cast<int>(g_ChatReplyLen); }

bool ChatStreamLive() {
    return g_ChatStreaming != 0 && g_ChatState == 1;
}

// p2ds_stream: 关掉 = 一律非流式(与 2026-12-02 之前的行为完全一致)
void SetStreamEnabled(bool on) {
    InterlockedExchange(&g_StreamEnabled, on ? 1 : 0);
    if (!on) InterlockedExchange(&g_StreamRejects, 0);
}

bool StreamEnabled() {
    return g_StreamEnabled != 0;
}

// ===== Files API 开关与统计(2026-12-03, 第百九十轮) =====
// p2ds_fileid 变更时由 P2dsUI 调用; 关掉后所有附图一律内联 base64(旧行为).
void SetFileIdUploadEnabled(bool on) {
    g_FileIdOn = on;
}

bool FileIdUploadEnabled() {
    return g_FileIdOn;
}

// 本进程累计: 上传次数 / 复用次数(状态行显示用)
void FileIdStats(int* uploads, int* reuses) {
    if (uploads) *uploads = g_FileIdUploads;
    if (reuses) *reuses = g_FileIdReuses;
}

// 强制取消进行中的对话请求(2026-08-22, 用户要求 Clear 立即停止 AI 输出):
// 关闭正在使用的 WinHTTP 请求句柄——文档保证会中止阻塞中的操作
// (ReceiveResponse/QueryDataAvailable/ReadData 以失败返回), 工作线程随即以
// 失败状态结束; 句柄通过 InterlockedExchangePointer 取出, 与工作线程的
// ChatReqDone 互斥, 只有一个关闭者, 绝不双关
void CancelChatRequest() {
    InterlockedIncrement(&g_ChatCancelSeq);   // 让工作线程的自动重试立刻收手
    void* h = InterlockedExchangePointer(&g_ChatActiveReq, nullptr);
    if (h && g_Api.CloseHandleFn) {
        g_Api.CloseHandleFn(h);
    }
}

// 强制取消进行中的连接测试请求(2026-08-24, p2ds_exit 预取消/Shutdown 用).
// 空闲时(未登记句柄)为无害空操作.
void CancelTestRequest() {
    void* h = InterlockedExchangePointer(&g_TestActiveReq, nullptr);
    if (h && g_Api.CloseHandleFn) {
        g_Api.CloseHandleFn(h);
    }
}

// 等待全部工作线程退出(2026-08-24, p2ds_exit 用): 调用方应先取消全部请求
// 再等待, 保证 FreeLibrary 时没有任何本模块线程在跑. 每个线程最多等
// timeoutMs; 超时打 WARNING 并返回 false(此时继续卸载 = 线程访问已卸载代码 = 崩).
bool WaitAllThreads(DWORD timeoutMs) {
    // 回收线程是常驻的(队列空也不退出): 先让它收手, 否则它会一直活着
    InterlockedExchange(&g_ReclaimStop, 1);
    bool allOk = true;
    if (g_Thread) {
        DWORD w = WaitForSingleObject(g_Thread, timeoutMs);
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: test thread did not exit in %lu ms\n", timeoutMs);
            allOk = false;
        } else {
            // 第两百零八轮: 只有真退出了才关句柄 —— 超时也关掉的话, 下一次 p2ds_exit
            // 会看到空槽位直接放行, FreeLibrary 后线程仍在跑本模块代码.
            CloseHandle(g_Thread);
            g_Thread = nullptr;
        }
    }
    if (g_ChatThread) {
        DWORD w = WaitForSingleObject(g_ChatThread, timeoutMs);
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: chat thread did not exit in %lu ms\n", timeoutMs);
            allOk = false;
        } else {
            // 第两百零八轮: 只有真退出了才关句柄 —— 超时也关掉的话, 下一次 p2ds_exit
            // 会看到空槽位直接放行, FreeLibrary 后线程仍在跑本模块代码.
            CloseHandle(g_ChatThread);
            g_ChatThread = nullptr;
        }
    }
    if (g_VisionThread) {
        DWORD w = WaitForSingleObject(g_VisionThread, timeoutMs);
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: vision thread did not exit in %lu ms\n", timeoutMs);
            allOk = false;
        } else {
            // 第两百零八轮: 只有真退出了才关句柄 —— 超时也关掉的话, 下一次 p2ds_exit
            // 会看到空槽位直接放行, FreeLibrary 后线程仍在跑本模块代码.
            CloseHandle(g_VisionThread);
            g_VisionThread = nullptr;
        }
    }
    if (g_FetchThread) {
        DWORD w = WaitForSingleObject(g_FetchThread, timeoutMs);
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: fetch thread did not exit in %lu ms\n", timeoutMs);
            allOk = false;
        } else {
            // 第两百零八轮: 只有真退出了才关句柄 —— 超时也关掉的话, 下一次 p2ds_exit
            // 会看到空槽位直接放行, FreeLibrary 后线程仍在跑本模块代码.
            CloseHandle(g_FetchThread);
            g_FetchThread = nullptr;
        }
    }
    if (g_ReclaimThread) {
        DWORD w = WaitForSingleObject(g_ReclaimThread, timeoutMs);
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: reclaim thread did not exit in %lu ms\n", timeoutMs);
            allOk = false;
        } else {
            // 第两百零八轮: 只有真退出了才关句柄 —— 超时也关掉的话, 下一次 p2ds_exit
            // 会看到空槽位直接放行, FreeLibrary 后线程仍在跑本模块代码.
            CloseHandle(g_ReclaimThread);
            g_ReclaimThread = nullptr;
        }
    }
    return allOk;
}

void Shutdown() {
    // 卸载前先硬停止全部进行中的请求(对话 2026-08-22 / 测试 2026-08-24 /
    // 识图 2026-08-23): 关闭请求句柄使阻塞中的 WinHTTP 调用立即失败返回,
    // 工作线程快速结束——否则 WaitForSingleObject 会干等甚至超时,
    // 超时后线程未退出就 FreeLibrary, 线程仍在执行本模块代码 = 崩溃
    // (p2ds_exit 用户实测"卡住后崩溃"的根因, 2026-08-24).
    // p2ds_exit 的 CmdExit 已预取消一次, 这里再取消是双保险(幂等).
    CancelTestRequest();
    CancelChatRequest();
    InterlockedExchange(&g_ReclaimStop, 1);   // 回收线程: 让它把手上的这一条做完就走
    if (g_Thread) {
        DWORD w = WaitForSingleObject(g_Thread, 3000);   // 测试请求超时短(5s/8s), 取消后应秒退
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: test thread did not exit in 3s\n");
        } else {
            // 第两百零八轮: 只有真退出了才关句柄 —— 超时也关掉的话, 下一次 p2ds_exit
            // 会看到空槽位直接放行, FreeLibrary 后线程仍在跑本模块代码.
            CloseHandle(g_Thread);
            g_Thread = nullptr;
        }
    }
    InterlockedExchange(&g_State, 0);
    g_Message[0] = 0;

    if (g_ChatThread) {
        DWORD w = WaitForSingleObject(g_ChatThread, 30000);   // 生成回复可能较慢
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: chat thread did not exit in 30s\n");
        } else {
            // 第两百零八轮: 只有真退出了才关句柄 —— 超时也关掉的话, 下一次 p2ds_exit
            // 会看到空槽位直接放行, FreeLibrary 后线程仍在跑本模块代码.
            CloseHandle(g_ChatThread);
            g_ChatThread = nullptr;
        }
    }
    InterlockedExchange(&g_ChatState, 0);
    g_ChatReply[0] = 0;

    // 识图请求线程(2026-08-23): 同样先硬停再等退出
    CancelVisionRequest();
    if (g_VisionThread) {
        DWORD w = WaitForSingleObject(g_VisionThread, 30000);
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: vision thread did not exit in 30s\n");
        } else {
            // 第两百零八轮: 只有真退出了才关句柄 —— 超时也关掉的话, 下一次 p2ds_exit
            // 会看到空槽位直接放行, FreeLibrary 后线程仍在跑本模块代码.
            CloseHandle(g_VisionThread);
            g_VisionThread = nullptr;
        }
    }
    InterlockedExchange(&g_VisionState, 0);
    g_VisionReply[0] = 0;

    // 网页抓取线程(2026-11-14): 同样先硬停再等退出(抓网页最长 25 秒, 给它 30 秒)
    CancelFetchRequest();
    if (g_FetchThread) {
        DWORD w = WaitForSingleObject(g_FetchThread, 30000);
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: fetch thread did not exit in 30s\n");
        } else {
            // 第两百零八轮: 只有真退出了才关句柄 —— 超时也关掉的话, 下一次 p2ds_exit
            // 会看到空槽位直接放行, FreeLibrary 后线程仍在跑本模块代码.
            CloseHandle(g_FetchThread);
            g_FetchThread = nullptr;
        }
    }
    InterlockedExchange(&g_FetchState, 0);
    g_FetchTitle[0] = 0;
    g_FetchBody[0] = 0;
    g_FetchBodyLen = 0;
    g_FetchErr[0] = 0;

    // 回收线程(第两百零七轮): 它手上最多一条删除请求(连接/发送/接收各 5 秒超时),
    // 收尾给 12 秒 —— 等不到就告警(此时继续卸载等于让线程跑在已卸载的代码上).
    if (g_ReclaimThread) {
        DWORD w = WaitForSingleObject(g_ReclaimThread, 12000);
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: reclaim thread did not exit in 12s\n");
        } else {
            // 第两百零八轮: 只有真退出了才关句柄 —— 超时也关掉的话, 下一次 p2ds_exit
            // 会看到空槽位直接放行, FreeLibrary 后线程仍在跑本模块代码.
            CloseHandle(g_ReclaimThread);
            g_ReclaimThread = nullptr;
        }
    }
}

} // namespace p2dsnet
