#include "pch.h"
#include "P2dsNet.hpp"
#include "Console.hpp"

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

void Fail(const char* msg) {
    snprintf(g_Message, sizeof(g_Message), "%s", msg);
    InterlockedExchange(&g_State, 3);
}

unsigned __stdcall TestThread(void* param) {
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

    // Authorization: Bearer <key>(key 为 UTF-8, 转宽字符后加入请求头)
    char headerA[700];
    snprintf(headerA, sizeof(headerA), "Authorization: Bearer %s\r\n", key);
    wchar_t header[700] = {0};
    MultiByteToWideChar(CP_UTF8, 0, headerA, -1, header, 700);
    g_Api.AddRequestHeaders(hReq, header, static_cast<unsigned long>(-1L),
                            WINHTTP_ADDREQ_FLAG_ADD);

    if (!g_Api.SendRequest(hReq, nullptr, 0, nullptr, 0, 0, nullptr)) {
        Fail("Request failed (network error)");
    } else if (!g_Api.ReceiveResponse(hReq, nullptr)) {
        Fail("No response from server");
    } else {
        unsigned long status = 0;
        unsigned long size = sizeof(status);
        unsigned long index = 0;
        g_Api.QueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, &index);
        if (status == 200) {
            snprintf(g_Message, sizeof(g_Message), "Connection OK (HTTP 200)");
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

    g_Api.CloseHandleFn(hReq);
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
char          g_ChatReply[2048] = {0};
HANDLE        g_ChatThread = nullptr;

// 进行中的对话请求句柄(取消用, 2026-08-22): 工作线程创建请求后写入, 关闭前"取出";
// 主线程 CancelChatRequest 同样取出并关闭——InterlockedExchangePointer 保证
// 句柄只有一个关闭者(谁取出谁负责关闭), 绝不双关
static volatile PVOID g_ChatActiveReq = nullptr;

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
};

// 取第 idx 条消息的文本(texts 里顺序存放)
const char* TaskText(const ChatTask* t, int idx) {
    const char* p = t->texts;
    for (int i = 0; i < idx; ++i) p += strlen(p) + 1;
    return p;
}

// 取搜索用查询: 最后一条 user 消息去掉元数据前缀 "[时间 | level=关卡] ".
// (2026-08-20 实测教训: 前缀混进搜索词会让搜索搜不准/搜不到; 官方 DeepSeek
// 搜索好正是因为它用的是纯净问题)
const char* CleanSearchQuery(ChatTask* task) {
    int lastUser = -1;
    for (int i = 0; i < task->msgCount; ++i) {
        if (task->roles[i] == 'u') lastUser = i;
    }
    if (lastUser < 0) return "";
    const char* q = TaskText(task, lastUser);
    if (q[0] == '[') {
        const char* mark = strstr(q, "| level=");
        const char* close = mark ? strchr(mark, ']') : nullptr;
        if (close) {
            const char* q2 = close + 1;
            if (*q2 == ' ') ++q2;
            return q2;
        }
    }
    return q;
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

// 从 Responses API 响应里收集 output_text 段(非流式): 逐个找 "output_text" 类型
// 附近的 "text":"..." 并拼接(引用标注等 annotation 也会带 text, 但首段是正文)
bool ExtractOutputText(const char* json, char* out, size_t cap) {
    size_t j = 0;
    const char* p = json;
    while ((p = strstr(p, "\"output_text\"")) != nullptr) {
        const char* t = strstr(p + 13, "\"text\"");
        if (!t || t > p + 600) { ++p; continue; }
        t += 6;
        while (*t == ' ' || *t == ':') ++t;
        if (*t != '"') { ++p; continue; }
        ++t;
        while (*t && *t != '"' && j + 1 < cap) {
            if (*t == '\\') {
                ++t;
                if (!*t) break;
                char e = *t;
                if (e == 'n') out[j++] = '\n';
                else if (e == 'r' || e == 't') out[j++] = ' ';
                else if (e == 'u') { out[j++] = '?'; if (t[1] && t[2] && t[3] && t[4]) t += 4; }
                else out[j++] = e;
                ++t;
            } else {
                out[j++] = *t++;
            }
        }
        p = t;
    }
    out[j] = 0;
    return j > 0;
}

// 搜索结果(来自 Responses API 的 web_search_call)
struct SearchSource {
    char url[512];
    char title[256];
    char snippet[512];
};

// 在 Responses API 响应里收集搜索结果: url 以 http 开头, 就近(1.5KB 内)取
// title 与 content/snippet/description, 按 url 去重
int CollectSearchSources(const char* json, SearchSource* out, int maxSrc) {
    int n = 0;
    const char* p = json;
    while (n < maxSrc && p && (p = strstr(p, "\"url\"")) != nullptr) {
        p += 5;
        while (*p == ' ' || *p == ':') ++p;
        if (*p != '"') { ++p; continue; }
        ++p;
        char url[512];
        size_t len = ExtractJsonString(p, url, sizeof(url));
        if (len == 0 || strncmp(url, "http", 4) != 0) { p += len; continue; }
        bool dup = false;
        for (int i = 0; i < n; ++i) {
            if (strcmp(out[i].url, url) == 0) { dup = true; break; }
        }
        if (dup) { p += len; continue; }
        snprintf(out[n].url, sizeof(out[n].url), "%s", url);
        out[n].title[0] = 0;
        out[n].snippet[0] = 0;
        const char* win = p + len;
        const char* winEnd = win + 1500;
        const char* tt = strstr(win, "\"title\"");
        if (tt && tt < winEnd) {
            const char* t2 = tt + 7;
            while (*t2 == ' ' || *t2 == ':') ++t2;
            if (*t2 == '"') ExtractJsonString(t2 + 1, out[n].title, sizeof(out[n].title));
        }
        const char* ss = nullptr;
        const char* c1 = strstr(win, "\"content\"");
        const char* c2 = strstr(win, "\"snippet\"");
        const char* c3 = strstr(win, "\"description\"");
        if (c1 && c1 < winEnd) ss = c1;
        if (c2 && c2 < winEnd && (!ss || c2 < ss)) ss = c2;
        if (c3 && c3 < winEnd && (!ss || c3 < ss)) ss = c3;
        if (ss) {
            const char* s2 = ss;
            while (*s2 && *s2 != ':') ++s2;
            if (*s2 == ':') ++s2;
            while (*s2 == ' ') ++s2;
            if (*s2 == '"') ExtractJsonString(s2 + 1, out[n].snippet, sizeof(out[n].snippet));
        }
        ++n;
        p = win;
    }
    // 兜底通道: 字段名可能不是 "url"(如 link/source 等), 直接扫任何 http 开头的
    // 字符串(2026-08-20 实测: 服务端返回 79KB 响应却找不到 "url" 字段, 0 来源)
    if (n == 0) {
        p = json;
        while (n < maxSrc && (p = strstr(p, "\"http")) != nullptr) {
            const char* s = p + 1;
            if (strncmp(s, "http://", 7) == 0 || strncmp(s, "https://", 8) == 0) {
                char url[512];
                size_t len = ExtractJsonString(s, url, sizeof(url));
                if (len > 0) {
                    snprintf(out[n].url, sizeof(out[n].url), "%s", url);
                    out[n].title[0] = 0;
                    out[n].snippet[0] = 0;
                    ++n;
                }
                p = s + len;
            } else {
                ++p;
            }
        }
    }
    return n;
}

// 0 来源诊断: 把搜索原始响应写到 p2ds_content\search_debug.txt(控制台只截前
// 400 字节看不清, 写文件才能看服务端到底回了什么)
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
        ConsoleMsg("P2DS: search raw response saved to %s\n", path);
    }
}

// 组装搜索资料注入块(参考 ds-chat 项目: 中文提示 + 带编号来源)
void BuildSearchBlock(const SearchSource* srcs, int n, char* dst, size_t cap) {
    size_t j = 0;
    j += static_cast<size_t>(snprintf(dst + j, cap - j,
        "以下是实时联网搜索到的资料(带编号):\n"
        "请优先依据这些资料回答用户的问题, 并在引用处标注来源编号(如 [1][2]); "
        "若资料不足以回答, 请结合自身知识补充说明。\n"));
    for (int i = 0; i < n; ++i) {
        const char* title = srcs[i].title[0] ? srcs[i].title : srcs[i].url;
        j += static_cast<size_t>(snprintf(dst + j, cap - j, "[%d] %s\n", i + 1, title));
        if (srcs[i].url[0]) {
            j += static_cast<size_t>(snprintf(dst + j, cap - j, "    来源: %s\n", srcs[i].url));
        }
        if (srcs[i].snippet[0]) {
            j += static_cast<size_t>(snprintf(dst + j, cap - j, "    摘要: %s\n", srcs[i].snippet));
        }
    }
}

// 在 hConn 上执行一次 POST: 返回 HTTP 状态码(-1 = 网络错误); 响应体 0 结尾写入 outBuf
int PostJson(void* hConn, const wchar_t* path, const char* key, const char* body,
             char* outBuf, size_t outCap, size_t* outLen) {    const wchar_t* accept[] = { L"application/json", nullptr };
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
    int sendOk = g_Api.SendRequest(hReq, nullptr, 0, const_cast<char*>(body),
                                   static_cast<unsigned long>(bodyLen),
                                   static_cast<unsigned long>(bodyLen), nullptr);
    if (!sendOk) {
        ChatReqDone(hReq);
        return -1;
    }
    if (!g_Api.ReceiveResponse(hReq, nullptr)) {
        ChatReqDone(hReq);
        return -1;
    }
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
    ChatReqDone(hReq);
    return static_cast<int>(status);
}

// 流式(SSE)执行 /responses: 逐行解析 data 载荷拼接进 outBuf(0 结尾).
// earlyAbort=false 时读到 response.completed/[DONE]/超时为止(搜索+回答单次调用的
// 完整流); earlyAbort=true 时拿到来源后遇思考/正文事件即中断(旧两步法用, 已弃).
int PostResponsesSearch(void* hConn, const char* key, const char* body,
                        bool earlyAbort, char* outBuf, size_t outCap, size_t* outLen) {
    const wchar_t* accept[] = { L"text/event-stream", nullptr };
    void* hReq = g_Api.OpenRequest(hConn, L"POST", L"/responses", nullptr, nullptr,
                                   accept, WINHTTP_FLAG_SECURE);
    if (!hReq) return -1;
    InterlockedExchangePointer(&g_ChatActiveReq, hReq);   // 登记句柄(供主线程取消)
    char headerA[1300];
    snprintf(headerA, sizeof(headerA),
             "Content-Type: application/json\r\nAccept: text/event-stream\r\n"
             "Authorization: Bearer %s\r\n", key);
    wchar_t header[1300] = {0};
    MultiByteToWideChar(CP_UTF8, 0, headerA, -1, header, 1300);
    g_Api.AddRequestHeaders(hReq, header, static_cast<unsigned long>(-1L),
                            WINHTTP_ADDREQ_FLAG_ADD);
    size_t bodyLen = strlen(body);
    if (!g_Api.SendRequest(hReq, nullptr, 0, const_cast<char*>(body),
                           static_cast<unsigned long>(bodyLen),
                           static_cast<unsigned long>(bodyLen), nullptr)) {
        ChatReqDone(hReq);
        return -1;
    }
    if (!g_Api.ReceiveResponse(hReq, nullptr)) {
        ChatReqDone(hReq);
        return -1;
    }
    unsigned long status = 0;
    unsigned long size = sizeof(status);
    unsigned long index = 0;
    g_Api.QueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                       WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, &index);

    // 流式读: 逐行解析 SSE; data 载荷直接拼进 outBuf.
    // 零数据宽限同 PostJson: 首字节前最多 1 秒, 收到数据后 200ms 即视为结束
    size_t respLen = 0;
    char line[4096];
    size_t lineLen = 0;
    bool stop = false;
    bool sawSources = false;
    unsigned long zeroWaits = 0;
    unsigned long maxZeroWait = 20;
    for (;;) {
        unsigned long avail = 0;
        if (!g_Api.QueryDataAvailable(hReq, &avail)) break;
        if (avail == 0) {
            if (stop) break;
            if (++zeroWaits > maxZeroWait) break;
            Sleep(50);
            continue;
        }
        zeroWaits = 0;
        maxZeroWait = 4;
        char chunk[4096];
        unsigned long want = (avail > sizeof(chunk)) ? sizeof(chunk) : avail;
        unsigned long read = 0;
        if (!g_Api.ReadData(hReq, chunk, want, &read)) break;
        if (read == 0) break;
        for (unsigned long i = 0; i < read && !stop; ++i) {
            char c = chunk[i];
            if (c == '\n') {
                line[lineLen] = 0;
                lineLen = 0;
                const char* d = line;
                if (strncmp(d, "data: ", 6) == 0) d += 6;
                else if (strncmp(d, "data:", 5) == 0) d += 5;
                else continue;
                if (strcmp(d, "[DONE]") == 0) { stop = true; continue; }
                // 拼接载荷(不加分隔符, strstr 跨对象扫描无碍)
                size_t dl = strlen(d);
                if (dl > 0 && respLen + dl + 1 < outCap) {
                    memcpy(outBuf + respLen, d, dl);
                    respLen += dl;
                }
                if (earlyAbort && !sawSources) {
                    SearchSource tmp[1];
                    sawSources = (CollectSearchSources(outBuf, tmp, 1) > 0);
                }
                if (earlyAbort && sawSources &&
                    (strstr(d, "reasoning") || strstr(d, "output_text"))) {
                    stop = true;
                }
                if (strstr(d, "response.completed")) {
                    stop = true;
                }
            } else if (lineLen + 1 < sizeof(line)) {
                line[lineLen++] = c;
            }
        }
    }
    outBuf[respLen] = 0;
    if (outLen) *outLen = respLen;
    ChatReqDone(hReq);
    return static_cast<int>(status);
}

// 构建 chat/completions 请求体(思考显式 enabled/disabled; 不再带 enable_search——
// 搜索走 Responses API). extraForLastUser 非空时拼在最后一条 user 消息内容后.
char* BuildChatBody(ChatTask* task, const char* extraForLastUser) {
    size_t bodyNeed = 256;
    for (int i = 0; i < task->msgCount; ++i) {
        bodyNeed += 32 + strlen(TaskText(task, i)) * 2;
    }
    if (extraForLastUser) bodyNeed += strlen(extraForLastUser) * 2 + 64;
    char* body = static_cast<char*>(malloc(bodyNeed));
    if (!body) return nullptr;
    char esc[32768];
    size_t off = 0;
    off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                        "{\"model\":\"%s\"", task->model));
    off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                        ",\"thinking\":{\"type\":\"%s\"}",
                                        task->thinking ? "enabled" : "disabled"));
    // 显式温度 0.7: 服务端默认 1.0 时模型易陷入重复输出循环(同一回答连说 3 遍,
    // 2026-08-20 实测; 参考 ds-chat 用 0.6)
    off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                        ",\"temperature\":0.7"));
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
                free(body);
                return nullptr;
            }
            snprintf(combined, need, "%s\n\n%s", text, extraForLastUser);
            JsonEscapeInto(combined, esc, sizeof(esc));
            free(combined);
        } else {
            JsonEscapeInto(text, esc, sizeof(esc));
        }
        off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                            "%s{\"role\":\"%s\",\"content\":\"%s\"}",
                                            i ? "," : "", role, esc));
    }
    off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                        "],\"stream\":false,\"max_tokens\":2048}"));
    return body;
}

// 构建 responses 请求体(原生 web_search 工具; queryOnly = 只发最后一条 user 消息,
// 用于"只抓来源不生成回答"的搜索阶段; streaming = 流式 SSE)
char* BuildResponsesBody(ChatTask* task, bool includeThinking, int maxTokens,
                         bool queryOnly, bool streaming) {
    int lastUser = -1;
    for (int i = 0; i < task->msgCount; ++i) {
        if (task->roles[i] == 'u') lastUser = i;
    }
    size_t bodyNeed = 256;
    if (queryOnly) {
        if (lastUser >= 0) bodyNeed += 32 + strlen(TaskText(task, lastUser)) * 2;
    } else {
        for (int i = 0; i < task->msgCount; ++i) {
            bodyNeed += 32 + strlen(TaskText(task, i)) * 2;
        }
    }
    char* body = static_cast<char*>(malloc(bodyNeed));
    if (!body) return nullptr;
    char esc[32768];
    size_t off = 0;
    off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                        "{\"model\":\"%s\",\"input\":[", task->model));
    if (queryOnly) {
        if (lastUser >= 0) {
            // 搜索词必须纯净: 去掉 "[时间 | level=关卡] " 元数据前缀
            JsonEscapeInto(CleanSearchQuery(task), esc, sizeof(esc));
            off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                                "{\"role\":\"user\",\"content\":\"%s\"}", esc));
        }
    } else {
        for (int i = 0; i < task->msgCount; ++i) {
            const char* role = (task->roles[i] == 'a') ? "assistant"
                             : (task->roles[i] == 's') ? "system" : "user";
            JsonEscapeInto(TaskText(task, i), esc, sizeof(esc));
            off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                                "%s{\"role\":\"%s\",\"content\":\"%s\"}",
                                                i ? "," : "", role, esc));
        }
    }
    off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                        "],\"stream\":%s,\"tools\":[{\"type\":\"web_search\"}]",
                                        streaming ? "true" : "false"));
    // 显式温度 0.7(同上, 防重复输出循环)
    off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                        ",\"temperature\":0.7"));
    if (includeThinking) {
        off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                            ",\"thinking\":{\"type\":\"enabled\"}"));
    }
    off += static_cast<size_t>(snprintf(body + off, bodyNeed - off,
                                        ",\"max_tokens\":%d}", maxTokens));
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

// 从 chat/completions 响应提取回复(content 优先, 空则回退 reasoning_content);
// 失败打印原始响应开头便于定位
bool ParseChatReply(const char* resp, size_t respLen) {
    bool got = ExtractField(resp, "content", g_ChatReply, sizeof(g_ChatReply))
               && g_ChatReply[0];
    if (got) {
        TruncateInvalidUtf8(g_ChatReply);
        CollapseWholeRepeat(g_ChatReply);
        CollapseRepeatedParagraphs(g_ChatReply);
        // 思考开关诊断: 服务端若真的返回了思考内容, 说明思考没有被关掉;
        // 没有 reasoning_content 则思考确实关闭, 用户感知的"停顿"只是普通延迟
        char reas[1024];
        if (ExtractField(resp, "reasoning_content", reas, sizeof(reas)) && reas[0]) {
            ConsoleMsg("P2DS: reply has reasoning_content (%d chars) - server still thinks!\n",
                       static_cast<int>(strlen(reas)));
        } else {
            ConsoleMsg("P2DS: reply has no reasoning_content (thinking really off)\n");
        }
        return true;
    }
    got = ExtractField(resp, "reasoning_content", g_ChatReply,
                       sizeof(g_ChatReply)) && g_ChatReply[0];
    if (got) {
        TruncateInvalidUtf8(g_ChatReply);
        CollapseWholeRepeat(g_ChatReply);
        CollapseRepeatedParagraphs(g_ChatReply);
        ConsoleMsg("P2DS: WARNING: content empty, using reasoning_content as reply\n");
        return true;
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
    return false;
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
    ChatTask* task = static_cast<ChatTask*>(param);

    if (!LoadWinHttp()) {
        ChatFail("WinHTTP unavailable (winhttp.dll failed to load)");
        free(task->texts);
        free(task);
        return 0;
    }

    void* hSession = g_Api.Open(L"P2DS/1.0", 0, nullptr, nullptr, 0);
    if (!hSession) {
        ChatFail("Failed to init HTTP session");
        free(task->texts);
        free(task);
        return 0;
    }
    g_Api.SetTimeouts(hSession, 10000, 10000, 10000, 30000);   // 生成较慢, 超时放宽

    void* hConn = g_Api.Connect(hSession, L"api.deepseek.com", 443, 0);
    if (!hConn) {
        ChatFail("Cannot connect to api.deepseek.com");
        g_Api.CloseHandleFn(hSession);
        free(task->texts);
        free(task);
        return 0;
    }

    // 两条路线(2026-08-20 终局, 参考 ds-chat 并实测修正):
    //   搜索开 -> 单次 /responses 流式调用(web_search 工具 + thinking 显式 enabled/disabled),
    //             直接采用它的回答. 实测该 API 不把搜索来源返回给客户端(result 字段/
    //             链接/标注全无, 结果只喂给模型内部)——"抓来源注入"的两步法行不通,
    //             强行两步只会让第二次调用凭空瞎答(错误信息).
    //   搜索关 -> /chat/completions + thinking enabled/disabled.
    ConsoleMsg("P2DS: request model=%s thinking=%d search=%d msgs=%d\n",
               task->model, task->thinking ? 1 : 0, task->search ? 1 : 0, task->msgCount);
    unsigned long tStart = GetTickCount();
    char resp[131072];
    size_t respLen = 0;
    int status = 0;

    if (task->search) {
        ConsoleMsg("P2DS: search query: %.200s\n", CleanSearchQuery(task));
        char* body = BuildResponsesBody(task, task->thinking, 2048, false, true);
        if (!body) {
            ChatFail("Out of memory building responses request");
            goto done;
        }
        status = PostResponsesSearch(hConn, task->key, body, false, resp, sizeof(resp), &respLen);
        free(body);
        if (status == 200) {
            if (ExtractOutputText(resp, g_ChatReply, sizeof(g_ChatReply)) && g_ChatReply[0]) {
                TruncateInvalidUtf8(g_ChatReply);
                CollapseWholeRepeat(g_ChatReply);
                CollapseRepeatedParagraphs(g_ChatReply);
                if (!task->thinking && strstr(resp, "reasoning_text.delta")) {
                    ConsoleMsg("P2DS: responses still reasoned (thinking=disabled ignored by server)\n");
                }
                StripMarkdownLight(g_ChatReply);
                InterlockedExchange(&g_ChatState, 2);
            } else {
                DumpSearchDebug(resp, respLen);
                ConsoleMsg("P2DS: WARNING: empty responses reply (%d bytes)\n",
                           static_cast<int>(respLen));
                ChatFail("Empty or unparsable reply");
            }
        } else {
            ChatFailHttp(status);
        }
    } else {
        char* body = BuildChatBody(task, nullptr);
        if (!body) {
            ChatFail("Out of memory building chat request");
            goto done;
        }
        status = PostJson(hConn, L"/chat/completions", task->key, body, resp, sizeof(resp), &respLen);
        free(body);
        if (status == 200) {
            if (ParseChatReply(resp, respLen)) {
                InterlockedExchange(&g_ChatState, 2);
            } else {
                ChatFail("Empty or unparsable reply (see console for raw response)");
            }
        } else {
            ChatFailHttp(status);
        }
    }

done:
    ConsoleMsg("P2DS: chat request finished (%lu ms total, state=%d)\n",
               GetTickCount() - tStart, static_cast<int>(g_ChatState));
    g_Api.CloseHandleFn(hConn);
    g_Api.CloseHandleFn(hSession);
    free(task->texts);
    free(task);
    return 0;
}


// ============================================================================
// 识图请求(2026-08-23, <<SEE:>> 用): 读本地截图 -> base64 -> 视觉模型
// (deepseek-v4-flash-vision-exp) -> 返回文字描述. 与对话请求完全独立:
// 独立状态机/线程/取消句柄, 可与对话并行.
// ============================================================================
volatile LONG g_VisionState = 0;      // 0=空闲 1=请求中 2=成功 3=失败
char          g_VisionReply[8192] = {0};
HANDLE        g_VisionThread = nullptr;
static volatile PVOID g_VisionActiveReq = nullptr;   // 取消用(与对话同款单关闭者语义)

const size_t kMaxVisionImage = 8 * 1024 * 1024;   // 单张截图上限 8MB(超出拒绝, 防 base64 爆炸)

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
    ConsoleMsg("P2DS: vision request finished (HTTP %d, %d bytes)\n",
               status, static_cast<int>(respLen));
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
             (model && model[0]) ? model : "deepseek-v4-flash-vision-exp");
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
                      const ChatMessage* messages, int messageCount) {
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
    snprintf(task->model, sizeof(task->model), "%s",
             (model && model[0]) ? model : "deepseek-chat");
    task->thinking = thinking;
    task->search = search;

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

    g_ChatThread = reinterpret_cast<HANDLE>(
        _beginthreadex(nullptr, 0, &ChatThread, task, 0, nullptr));
    if (!g_ChatThread) {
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
    void* h = InterlockedExchangePointer(&g_ChatActiveReq, nullptr);
    if (h && g_Api.CloseHandleFn) {
        g_Api.CloseHandleFn(h);
    }
}

void Shutdown() {
    // 卸载前先硬停止进行中的对话请求(2026-08-22): 关闭请求句柄使阻塞中的
    // WinHTTP 调用立即失败返回, 工作线程快速结束——否则 WaitForSingleObject
    // 可能等不满 30 秒超时, DLL 卸载时线程仍在执行本模块代码会崩溃
    CancelChatRequest();
    if (g_Thread) {
        WaitForSingleObject(g_Thread, 10000);
        CloseHandle(g_Thread);
        g_Thread = nullptr;
    }
    InterlockedExchange(&g_State, 0);
    g_Message[0] = 0;

    if (g_ChatThread) {
        WaitForSingleObject(g_ChatThread, 30000);   // 生成回复可能较慢
        CloseHandle(g_ChatThread);
        g_ChatThread = nullptr;
    }
    InterlockedExchange(&g_ChatState, 0);
    g_ChatReply[0] = 0;

    // 识图请求线程(2026-08-23): 同样先硬停再等退出
    CancelVisionRequest();
    if (g_VisionThread) {
        WaitForSingleObject(g_VisionThread, 30000);
        CloseHandle(g_VisionThread);
        g_VisionThread = nullptr;
    }
    InterlockedExchange(&g_VisionState, 0);
    g_VisionReply[0] = 0;
}

} // namespace p2dsnet
