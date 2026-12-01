#include "pch.h"
#include "P2dsNet.hpp"
#include "Console.hpp"
#include "P2dsCrash.hpp"

#include <winhttp.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <process.h>
#include <wchar.h>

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

struct ChatTask {
    char key[512];
    char model[128];
    bool thinking;       // 深度思考模式
    bool search;         // 搜索模式
    int  msgCount;
    char roles[128];     // 每条消息一个角色码: 's'/'u'/'a'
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
    bool noImages;   // true = 本次请求一张图都不挂(服务端拒图后的重发兜底)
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


// 在 hConn 上执行一次 POST: 返回 HTTP 状态码(-1 = 网络错误); 响应体 0 结尾写入 outBuf
// 计时(2026-11-18, 第九十轮): 三个可选出参给出分段耗时, 用来区分"握手慢 / 服务端慢 / 读包慢"
//   outSendMs  = 发请求前 -> 请求体发完(DNS + TCP + TLS 握手 + 上传都算在这段)
//   outFirstMs = 发完 -> 收到响应头(服务端思考/联网搜索; 非流式时通常占大头)
//   outBodyMs  = 收到响应头 -> 响应体读完
int PostJson(void* hConn, const wchar_t* path, const char* key, const char* body,
             char* outBuf, size_t outCap, size_t* outLen,
             int* outSendMs = nullptr, int* outFirstMs = nullptr, int* outBodyMs = nullptr) {
    if (outSendMs) *outSendMs = -1;
    if (outFirstMs) *outFirstMs = -1;
    if (outBodyMs) *outBodyMs = -1;
    const wchar_t* accept[] = { L"application/json", nullptr };
    void* hReq = g_Api.OpenRequest(hConn, L"POST", path, nullptr, nullptr,
                                   accept, WINHTTP_FLAG_SECURE);
    if (!hReq) return -1;
    InterlockedExchangePointer(&g_ChatActiveReq, hReq);   // 登记句柄(供主线程取消)
    char headerA[1200];
    snprintf(headerA, sizeof(headerA),
             "Content-Type: application/json\r\nAuthorization: Bearer %s\r\n", key);
    wchar_t header[1200] = {0};
    MultiByteToWideChar(CP_UTF8, 0, headerA, -1, header, 1200);
    g_Api.AddRequestHeaders(hReq, header, static_cast<unsigned long>(-1L),
                            WINHTTP_ADDREQ_FLAG_ADD);
    size_t bodyLen = strlen(body);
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
    unsigned long zeroWaits = 0;
    unsigned long maxZeroWait = 20;   // 首字节前: 最多 1 秒(20 x 50ms)
    for (;;) {
        if (contentLen > 0 && respLen >= contentLen) break;   // 精确读完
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
        if (chunk == 0) break;
        unsigned long read = 0;
        if (!g_Api.ReadData(hReq, outBuf + respLen, chunk, &read)) break;
        if (read == 0) break;
        respLen += read;
        if (respLen + 1 >= outCap) break;
    }
    outBuf[respLen] = 0;
    if (outLen) *outLen = respLen;
    if (outBodyMs) *outBodyMs = static_cast<int>(GetTickCount64() - tBody0);
    ChatReqDone(hReq);
    return static_cast<int>(status);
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

char* BuildChatBody(ChatTask* task, const char* extraForLastUser, bool withSearch) {
    size_t bodyNeed = 256;
    for (int i = 0; i < task->msgCount; ++i) {
        bodyNeed += 32 + strlen(TaskText(task, i)) * 2;
    }
    if (extraForLastUser) bodyNeed += strlen(extraForLastUser) * 2 + 64;
    if (withSearch) bodyNeed += 128;   // 联网工具声明(tools 数组)

    // v0.6.0 (2026-11-14, 多帧历史): 每条消息都可能带附图(最近几帧 + 当前帧). base64
    // 字符集只有 A-Za-z0-9+/= 与普通标点, **无需 JSON 转义**, 所以不经过 esc 缓冲
    // (截图 base64 可达数百 KB, 转义缓冲只有几十 KB), 直接写进 body. 某张读不出来就那条
    // 消息退回纯文本并告警, 绝不让整轮请求失败.
    char** b64s = static_cast<char**>(calloc(static_cast<size_t>(task->msgCount), sizeof(char*)));
    if (!b64s) return nullptr;
    if (!task->noImages) {
        for (int i = 0; i < task->msgCount; ++i) {
            const char* path = MessageImage(task, i);
            if (!path[0]) continue;
            size_t imgLen = 0;
            unsigned char* img = LoadImageFile(path, &imgLen);
            if (!img) {
                ConsoleMsg("P2DS: WARNING: cannot read image %s (text-only message)\n", path);
                continue;
            }
            const size_t cap = (imgLen + 2) / 3 * 4 + 1;
            char* enc = static_cast<char*>(malloc(cap));
            if (enc) {
                Base64Encode(img, imgLen, enc, cap);
                b64s[i] = enc;
                bodyNeed += strlen(enc) + 512;
            }
            free(img);
        }
    }

    char* body = static_cast<char*>(malloc(bodyNeed));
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
    off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                        "{\"model\":\"%s\"", task->model));
    off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                        ",\"thinking\":{\"type\":\"%s\"}",
                                        task->thinking ? "enabled" : "disabled"));
    if (!withSearch) {
        // 显式温度 0.7: 服务端默认 1.0 时模型易陷入重复输出循环(同一回答连说 3 遍,
        // 2026-08-20 实测; 参考 ds-chat 用 0.6). 声明联网工具后该参数被服务端忽略
        off += static_cast<size_t>(snprintf(body + off, bodyNeed - off, ",\"temperature\":0.7"));
    }
    off += static_cast<size_t>(snprintf(body + off, bodyNeed - off, ",\"messages\":["));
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
        if (b64s[i]) {
            // content 改成数组: [{type:text},{type:image_url}] —— Flash 自己看图,
            // 观察回环因此不再需要单独的识图请求(v0.6.0). 现在每条消息各挂各的图.
            const char* b64 = b64s[i];
            const size_t b64Len = strlen(b64);
            off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                                "%s{\"role\":\"%s\",\"content\":["
                                                "{\"type\":\"text\",\"text\":\"%s\"},"
                                                "{\"type\":\"image_url\",\"image_url\":"
                                                "{\"url\":\"data:%s;base64,",
                                                i ? "," : "", role, esc,
                                                ImageMimeFromPath(MessageImage(task, i))));
            if (off + b64Len + 64 < bodyNeed) {
                memcpy(body + off, b64, b64Len);
                off += b64Len;
            }
            off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                                "\",\"detail\":\"high\"}}]}"));
        } else {
            off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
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
        off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                            "],\"tools\":[{\"type\":\"deepseek_web_search\"},{\"type\":\"deepseek_read_url\"}]"));
    }
    // 2026-11-14 (v0.5.0): max_tokens 2048 -> 4096, 与 g_ChatReply 24576 配套.
    // messages 的收尾 ']' 只在非搜索分支里拼(搜索分支已在上面自己收尾)
    off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                        withSearch ? ",\"stream\":false,\"max_tokens\":4096}"
                                                   : "],\"stream\":false,\"max_tokens\":4096}"));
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
    while (s[r]) {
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
    ConsoleMsg("P2DS: WARNING: stripped %d bytes of tool-call markup from reply\n",
               static_cast<int>(removed));
    if (s[0]) return 1;
    snprintf(s, cap, "%s", kMarkupOnlyReply);
    ConsoleMsg("P2DS: WARNING: reply contained tool-call markup only - no answer text\n");
    return 2;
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
    g_Api.SetTimeouts(hSession, 10000, 10000, 10000, 30000);   // 生成较慢, 超时放宽

    void* hConn = g_Api.Connect(hSession, L"api.deepseek.com", 443, 0);
    if (!hConn) {
        ChatFail("Cannot connect to api.deepseek.com");
        g_Api.CloseHandleFn(hSession);
        free(task->images);
        free(task->texts);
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
    ConsoleMsg("P2DS: request model=%s thinking=%d search=%d msgs=%d images=%d\n",
               task->model, task->thinking ? 1 : 0, task->search ? 1 : 0, task->msgCount, nImg);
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
    char* resp = static_cast<char*>(malloc(kChatRespCap));
    size_t respLen = 0;
    int status = 0;
    int msSend = 0, msFirst = 0, msBody = 0;   // 第九十轮: PostJson 回填的分段耗时, 打印在"请求结束"那行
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
            char* body = BuildChatBody(task, nullptr, task->search);
            if (!body) {
                ChatFail("Out of memory building chat request");
                goto done;
            }
            status = PostJson(hConn, L"/chat/completions", task->key, body, resp,
                              kChatRespCap, &respLen, &msSend, &msFirst, &msBody);
            free(body);
            // v0.6.0: 挂图请求被服务端拒绝(400/413/422, 例如模型不支持图像或图太大)时,
            // 去掉图片**重建请求**再发一次 —— 自动游玩不能因为"这张图没挂上"整轮失败
            // 退出. (旧实现 free(body) 之后还拿同一个指针重发: 悬垂 + 二次 free)
            if (nImg > 0 && (status == 400 || status == 413 || status == 422)) {
                ConsoleMsg("P2DS: WARNING: image request rejected (HTTP %d), retrying without images\n",
                           status);
                task->noImages = true;
                body = BuildChatBody(task, nullptr, task->search);
                if (body) {
                    status = PostJson(hConn, L"/chat/completions", task->key, body, resp,
                                      kChatRespCap, &respLen, &msSend, &msFirst, &msBody);
                    free(body);
                }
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
            parsed = (status == 200) ? ParseChatReply(resp, respLen, task->search) : 0;
            if (status == 200 && parsed == 2) {
                ConsoleMsg("P2DS: reply was tool-call markup only - retrying once\n");
                body = BuildChatBody(task, nullptr, task->search);
                if (body) {
                    status = PostJson(hConn, L"/chat/completions", task->key, body, resp,
                                      kChatRespCap, &respLen, &msSend, &msFirst, &msBody);
                    free(body);
                    parsed = (status == 200) ? ParseChatReply(resp, respLen, task->search) : 0;
                }
            }
            break;
        }
        if (status == 200) {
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
    ConsoleMsg("P2DS: chat request finished (%lu ms total = send %d + first byte %d + body %d; "
               "resp %d B, state=%d)\n",
               GetTickCount() - tStart, msSend, msFirst, msBody,
               static_cast<int>(respLen), static_cast<int>(g_ChatState));
    free(resp);
    g_Api.CloseHandleFn(hConn);
    g_Api.CloseHandleFn(hSession);
    free(task->images);
    free(task->texts);
    free(task);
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
                      const char* imagePath) {
    if (messageCount <= 0 || messageCount > 120 || !messages) return false;
    if (InterlockedCompareExchange(&g_ChatState, 1, 0) != 0) return false;   // 已有请求在跑
    g_ChatReply[0] = 0;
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

const char* GetChatReply() {
    return g_ChatReply;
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
    bool allOk = true;
    if (g_Thread) {
        DWORD w = WaitForSingleObject(g_Thread, timeoutMs);
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: test thread did not exit in %lu ms\n", timeoutMs);
            allOk = false;
        }
        CloseHandle(g_Thread);
        g_Thread = nullptr;
    }
    if (g_ChatThread) {
        DWORD w = WaitForSingleObject(g_ChatThread, timeoutMs);
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: chat thread did not exit in %lu ms\n", timeoutMs);
            allOk = false;
        }
        CloseHandle(g_ChatThread);
        g_ChatThread = nullptr;
    }
    if (g_VisionThread) {
        DWORD w = WaitForSingleObject(g_VisionThread, timeoutMs);
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: vision thread did not exit in %lu ms\n", timeoutMs);
            allOk = false;
        }
        CloseHandle(g_VisionThread);
        g_VisionThread = nullptr;
    }
    if (g_FetchThread) {
        DWORD w = WaitForSingleObject(g_FetchThread, timeoutMs);
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: fetch thread did not exit in %lu ms\n", timeoutMs);
            allOk = false;
        }
        CloseHandle(g_FetchThread);
        g_FetchThread = nullptr;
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
    if (g_Thread) {
        DWORD w = WaitForSingleObject(g_Thread, 3000);   // 测试请求超时短(5s/8s), 取消后应秒退
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: test thread did not exit in 3s\n");
        }
        CloseHandle(g_Thread);
        g_Thread = nullptr;
    }
    InterlockedExchange(&g_State, 0);
    g_Message[0] = 0;

    if (g_ChatThread) {
        DWORD w = WaitForSingleObject(g_ChatThread, 30000);   // 生成回复可能较慢
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: chat thread did not exit in 30s\n");
        }
        CloseHandle(g_ChatThread);
        g_ChatThread = nullptr;
    }
    InterlockedExchange(&g_ChatState, 0);
    g_ChatReply[0] = 0;

    // 识图请求线程(2026-08-23): 同样先硬停再等退出
    CancelVisionRequest();
    if (g_VisionThread) {
        DWORD w = WaitForSingleObject(g_VisionThread, 30000);
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: vision thread did not exit in 30s\n");
        }
        CloseHandle(g_VisionThread);
        g_VisionThread = nullptr;
    }
    InterlockedExchange(&g_VisionState, 0);
    g_VisionReply[0] = 0;

    // 网页抓取线程(2026-11-14): 同样先硬停再等退出(抓网页最长 25 秒, 给它 30 秒)
    CancelFetchRequest();
    if (g_FetchThread) {
        DWORD w = WaitForSingleObject(g_FetchThread, 30000);
        if (w == WAIT_TIMEOUT) {
            ConsoleMsg("P2DS: WARNING: fetch thread did not exit in 30s\n");
        }
        CloseHandle(g_FetchThread);
        g_FetchThread = nullptr;
    }
    InterlockedExchange(&g_FetchState, 0);
    g_FetchTitle[0] = 0;
    g_FetchBody[0] = 0;
    g_FetchBodyLen = 0;
    g_FetchErr[0] = 0;
}

} // namespace p2dsnet
