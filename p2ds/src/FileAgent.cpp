#include "pch.h"
#include "FileAgent.hpp"
#include "Console.hpp"
#include "P2dsCrash.hpp"
#include "P2dsHeap.hpp"

#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>   // atoll / malloc(分页读取用)
#include <cstring>
#include <cwchar>

// ============================================================================
// FileAgent 实现 -- 见 FileAgent.hpp 的协议说明.
// 设计原则: 命令执行结果由调用方(P2dsUI)作为新用户轮次追加进对话历史,
// 因此文件操作天然成为历史的一部分(追加式, 前缀缓存稳定).
// ============================================================================

namespace p2dsagent {
namespace {

char g_FilesDir[MAX_PATH] = {0};   // p2ds_content\files\    (可读可写沙盒)
char g_LevelDir[MAX_PATH] = {0};   // p2ds_content\level_description\ (只读)
char g_ShotDir[MAX_PATH]  = {0};   // p2ds_content\screenshots\    (只读, <<SEE:>> 识图用)
const size_t kMaxFileSize = 16384;   // <<W:>> 单次写入上限(v0.6.0: 8192 -> 16384)
// 第百九十一轮(玩家 m01998「模型读取的任何文件必须完完整整」): 读文件不再 16 KB 静默截断.
// 128 KB 以内一次整份给出; 更大的按 32 KB 分段, 段尾写明还剩多少字节与下一条命令.
const size_t kMaxReadWhole = 131072;   // 一次能读完的文件上限(128 KB)
const size_t kReadPage     = 32768;    // 超过上限时每段 32 KB(边界落在 UTF-8 字符上)

// <<SEE:>> 挂起(2026-08-23): 网络识别是异步的, 这里只登记待读图片;
// P2dsUI 在 ProcessCommands 返回后取走(TakePendingSee), 启动视觉请求
char s_SeePendingPath[MAX_PATH] = {0};
char s_SeePendingName[80] = {0};

// 控制台命令执行(由 P2dsUI 注入): engineClient + 两条执行通道
//   g_ConsoleExecChecked   = IVEngineClient::ClientCmd(虚表 7, 带 FCVAR 检查)
//   g_ConsoleExecUnchecked = IVEngineClient::ExecuteClientCmd(虚表 104, 无 FCVAR
//                            检查, 与玩家控制台输入同路径, map/changelevel 可用)
void* g_EngineClient = nullptr;
FnConsoleExec g_ConsoleExecChecked = nullptr;
FnConsoleExec g_ConsoleExecUnchecked = nullptr;
// 第两百二十轮之二(玩家 m08742): 引擎原始命令缓冲写入, 见 FileAgent.hpp 的 typedef
FnEngineCbufAddText g_EngineCbufAddText = nullptr;
FnScreenshotNameProvider g_ShotNameProvider = nullptr;   // 截图实际文件名提供者(2026-08-23)
const size_t kMaxCmdLen = 512;     // 控制台命令文本长度上限

// ---- 第九十二轮(2026-11-18): <<CMD:>> Windows shell 命令(用户要求, 默认关闭) ----
// 与 <<C:>>(游戏控制台命令)严格分开: 这是真正的 cmd.exe, stdout/stderr 能收回来.
// 安全开关 p2ds_allowcmd 默认 0 = 关且**不持久化**(每次载入插件回到关); 只有玩家
// 自己在控制台能打开——普通模式下 AI 自己发 p2ds_allowcmd 命令会被 DoExec 拒掉.
const size_t kMaxShellLen  = 900;     // 命令文本上限(行缓冲 1024 减标记前缀)
const DWORD  kShellTimeout = 15000;   // 单条最长 15 秒, 超时 TerminateProcess
const size_t kShellOutCap  = 8192;    // 回给模型的输出上限, 超出截断
bool s_ShellAllowed = false;          // p2ds_allowcmd 的镜像
bool s_ShellDevMode = false;          // p2ds_devmode 的镜像(开发者模式不拦破坏性命令)
// 2026-11-30 玩家要求: 电源类(shutdown / SetSuspendState)与 quit/exit/restart
// 普通模式也能用, 但**本局第一次只警告不执行** —— 模型必须再发一次同样的命令
// 才算确认; 开发者模式不警告, 直接放行. 两个标志各自独立, 每局(每进程)各一次.
bool s_PowerWarned = false;           // 已为电源类命令警告过一次
bool s_QuitWarned  = false;           // 已为 quit/exit/restart 警告过一次

// 子串查找, 只折叠 ASCII 大小写(命令文本基本是 ASCII)
bool ContainsNoCase(const char* hay, const char* needle) {
    if (!hay || !needle || !needle[0]) return false;
    const size_t n = strlen(needle);
    for (const char* p = hay; *p; ++p) {
        size_t i = 0;
        while (i < n && p[i] &&
               tolower(static_cast<unsigned char>(p[i])) ==
               tolower(static_cast<unsigned char>(needle[i]))) {
            ++i;
        }
        if (i == n) return true;
    }
    return false;
}

// 普通模式下的破坏性命令拦截(2026-11-30 收紧词表与边界): 只挡最典型的不可逆
// 操作. 匹配规则是"词边界": 命中词前面必须是开头或空白 / 斜杠 / 管道 / 分号 /
// 引号 / 等号之类, 后面必须是结尾或同类分隔符 —— 这样 `del a.txt` / `rm -rf d`
// 都能拦, 而 `model.txt` 里的 del、`formatting` 里的 format 不会误伤.
// 这是保险丝不是沙盒 —— 绕过方式很多(脚本文件、cmd /c 嵌套、rename 后再删),
// 真正的边界是 p2ds_allowcmd 这个开关本身(用户确认: 普通模式严格拦, 开发者模式
// 不拦). 命中返回短语, 未命中返回 nullptr.
bool IsCmdBoundary(char c) {
    return c == 0 || c == ' ' || c == '\t' || c == '/' || c == '&' ||
           c == '|' || c == ';' || c == '"' || c == '(' || c == ')' || c == '.' ||
           c == '>' || c == '<' || c == '=' || c == ',' || c == ':' ||
           c == '*' || c == '?';
}

const char* DestructiveWord(const char* cmd, bool skipPowerWords) {
    static const char* kWords[] = {
        "format", "diskpart", "bcdedit", "vssadmin", "shutdown", "wevtutil",
        "cipher", "deltree", "del", "erase", "rd", "rmdir", "rm", "move",
        "mklink", "attrib", "ren", "rename",
        "reg delete", "reg add", "reg import", "regedit",
        "net user", "net localgroup", "net stop", "net share",
        "sc delete", "sc stop", "sc config", "sc create",
        "taskkill", "takeown", "icacls", "cacls", "subst",
        "powershell", "pwsh", "wmic", "schtasks", "netsh", "mshta", "rundll32",
    };
    char lower[1200];
    snprintf(lower, sizeof(lower), "%s", cmd ? cmd : "");
    for (char* q = lower; *q; ++q) {
        *q = static_cast<char>(tolower(static_cast<unsigned char>(*q)));
    }
    for (size_t i = 0; i < sizeof(kWords) / sizeof(kWords[0]); ++i) {
        const char* w = kWords[i];
        if (skipPowerWords && (strcmp(w, "shutdown") == 0 || strcmp(w, "rundll32") == 0)) {
            continue;                    // 电源类另走 IsPowerCmd 的"警告一轮"通道
        }
        const size_t n = strlen(w);
        const char* p = lower;
        while ((p = strstr(p, w)) != nullptr) {
            const bool leftOk = (p == lower) || IsCmdBoundary(p[-1]);
            const bool rightOk = IsCmdBoundary(p[n]);
            if (leftOk && rightOk) {
                return w;
            }
            ++p;
        }
    }
    return nullptr;
}


// 电源类命令: 任何 shutdown 写法(关机 /s、重启 /r、注销 /l、休眠 /h)或
// rundll32 powrprof.dll,SetSuspendState(睡眠). 只认这两个来源, 别的写法照旧按
// 破坏性词处理. 2026-11-30 玩家要求: 这类命令不开开发者模式也能用, 但本局第一次
// 只警告不执行, 模型再发一次才执行.
bool IsPowerCmd(const char* cmd) {
    char lower[1200];
    snprintf(lower, sizeof(lower), "%s", cmd ? cmd : "");
    for (char* q = lower; *q; ++q) {
        *q = static_cast<char>(tolower(static_cast<unsigned char>(*q)));
    }
    const char* w = "shutdown";
    const size_t n = strlen(w);
    const char* p = lower;
    while ((p = strstr(p, w)) != nullptr) {
        const bool leftOk = (p == lower) || IsCmdBoundary(p[-1]);
        const bool rightOk = IsCmdBoundary(p[n]);
        if (leftOk && rightOk) {
            return true;
        }
        ++p;
    }
    if (strstr(lower, "setsuspendstate") != nullptr &&
        strstr(lower, "rundll32") != nullptr) {
        return true;
    }
    return false;
}

// 游戏目录(portal2.exe 所在) = shell 命令的默认工作目录
void GetGameDir(char* outDir, size_t cap) {
    outDir[0] = 0;
    char exe[MAX_PATH] = {0};
    if (!GetModuleFileNameA(nullptr, exe, MAX_PATH)) return;
    char* slash = strrchr(exe, '\\');
    if (slash) *slash = 0;
    snprintf(outDir, cap, "%s", exe);
}

// CRLF->LF, 丢控制字符, 非法 UTF-8 字节换成 '?': 输出要进对话历史, 必须是合法
// UTF-8, 否则整条请求会被服务端 400(chcp 65001 也挡不住少数工具写 GBK)
void SanitizeShellText(char* s) {
    char* w = s;
    for (char* r = s; *r; ++r) {
        const unsigned char c = static_cast<unsigned char>(*r);
        if (c == '\r') continue;
        if (c < 0x20 && c != '\n' && c != '\t') continue;
        *w++ = *r;
    }
    *w = 0;

    char* w2 = s;
    const unsigned char* r = reinterpret_cast<const unsigned char*>(s);
    while (*r) {
        int extra = 0;
        if (*r < 0x80) extra = 0;
        else if ((*r & 0xE0) == 0xC0) extra = 1;
        else if ((*r & 0xF0) == 0xE0) extra = 2;
        else if ((*r & 0xF8) == 0xF0) extra = 3;
        else { *w2++ = '?'; ++r; continue; }
        bool ok = true;
        for (int i = 1; i <= extra; ++i) {
            if ((r[i] & 0xC0) != 0x80) { ok = false; break; }
        }
        if (!ok) { *w2++ = '?'; ++r; continue; }
        for (int i = 0; i <= extra; ++i) *w2++ = static_cast<char>(r[i]);
        r += extra + 1;
    }
    *w2 = 0;
}

// 上一条已执行的控制台命令(跨轮记忆): 模型看不到命令文字输出, 会倾向"重复执行
// 确认效果"(2026-08-22 用户实测: 一次任务连发三条命令/重复执行). 检测到与上一条
// 完全相同的命令时, 在结果反馈里追加警告, 打断这种循环. Init 时清空.
char s_LastExecCmd[kMaxCmdLen + 1] = {0};

// ---- 第七十一轮(2026-11-15): 控制台命令改由服务器帧执行 ----
// 实机证据(p2ds_content\crash\last_notes.txt):
//   [179943.718] t21336 paint  exec console: map bgmap
//   [179952.453] t21336 paint  exec console: map sp_a1_intro2
// 两条换关命令都是在**渲染 hook(EngineVGui::Paint)的调用栈里**直接执行掉的:
// IVEngineClient::ExecuteClientCmd 会在调用者线程就地 Cbuf_Execute, 于是换关的
// 拆卸/重建被塞进了绘制帧中间. 第一次侥幸过去, 第二次换关稳定崩溃(玩家实机).
// 现在 DoExec 只入队, 由 p2ds.cpp 的 GameFrame(服务器帧)取出执行; 另有一条兜底:
// 排队没人取(主菜单/暂停时服务器帧根本不走)时由渲染帧代为执行.
const int   kQueueSlots        = 8;
const DWORD kStaleMs           = 5000;     // 服务器帧还活着时, 给它这么久来取(超时才由渲染帧接管)
// 第两百二十轮之三(玩家 m08835「发命令要等上几秒」): 服务器帧心跳窗口.
// 服务器帧 300 毫秒内走过一次 = 还活着, 兜底路径继续等 kStaleMs; 已经停了(主菜单/暂停/加载)
// 就当场接管, 不再白等 5 秒 —— 实测那次 map 从入队到 LevelInit 用了约 5.4 秒, 全是这个等待.
const DWORD kServerAliveMs     = 300;
const DWORD kLevelChangeHoldMs = 30000;    // 换关保守等待, 超过就允许再发
struct CmdSlot {
    char  text[kMaxCmdLen + 1];
    DWORD tick;
    bool  used;
};
CmdSlot s_Queue[kQueueSlots];
SRWLOCK s_QueueLock = SRWLOCK_INIT;
bool    s_LevelPending = false;            // 有一条换关命令在飞
DWORD   s_LevelPendingTick = 0;
volatile LONG s_LastServerDrain = 0;       // 服务器帧最近一次来取命令的时刻(GetTickCount)

// 真正执行一条引擎命令(只能在引擎线程: 服务器帧, 或渲染帧兜底)
void ExecNow(const char* cmd) {
    if (!g_EngineClient || !g_ConsoleExecUnchecked) return;
    p2dscrash::SetStage("agent exec: %s", cmd);
    p2dscrash::Note("exec console: %s", cmd);
    ConsoleMsg("P2DS: agent exec on %s thread: %s\n",
               p2dscrash::ThreadTag(), cmd);
    g_ConsoleExecUnchecked(g_EngineClient, cmd);
    // 第百九十四轮: 引擎命令跑完就翻堆(崩前两发 agent exec 都落在 paint 线程)
    p2dsheap::CheckStage("console exec");
}

// 第两百二十轮(玩家 m08652): 把命令交给引擎自己的命令缓冲区.
// 与 ExecNow 的区别: ExecNow = ExecuteClientCmd, 会在**调用者线程就地 Cbuf_Execute**
// (从绘制钩子里调它就是第两百零八轮那次换关崩溃的成因); 这里只写缓冲, 由引擎在主循环
// 的帧边界自己执行 —— 主菜单/暂停时服务器帧不走也能生效.
bool ExecViaBuffer(const char* cmd) {
    if (!cmd || !cmd[0]) return false;
    // 第两百二十轮之二(玩家 m08742): 先走引擎原始命令缓冲. ClientCmd(虚表 7)会过
    // FCVAR_CLIENTCMD_CAN_EXECUTE 检查, map 直接被拒, 控制台原话:
    //   FCVAR_CLIENTCMD_CAN_EXECUTE prevented running command: map
    //   Unknown command "map"
    // Cbuf_AddText 只把文本写进 Cbuf, 由引擎帧循环在没有任何插件栈帧时执行 ——
    // 与 p2ds_exit 卸载走同一条已验证的通道(slot 0, 延迟 10 tick 约 0.15 秒).
    if (g_EngineCbufAddText) {
        p2dscrash::SetStage("agent cbuf: %s", cmd);
        p2dscrash::Note("push to engine cbuf: %s", cmd);
        ConsoleMsg("P2DS: agent handed to the engine command buffer: %s "
                   "(Cbuf_AddText slot 0, +10 ticks)\n", cmd);
        g_EngineCbufAddText(0, cmd, 10);
        p2dsheap::CheckStage("console cbuf");
        return true;
    }
    // 回退: 虚表 7 的 ClientCmd —— 只能跑带 FCVAR_CLIENTCMD_CAN_EXECUTE 的命令,
    // map/changelevel/load 会被引擎拒掉, 所以这条只当缓冲通道解析失败时用.
    if (!g_EngineClient || !g_ConsoleExecChecked) return false;
    p2dscrash::SetStage("agent cmd: %s", cmd);
    p2dscrash::Note("push to engine ClientCmd: %s", cmd);
    ConsoleMsg("P2DS: WARNING: no Cbuf_AddText channel - handing \"%s\" to ClientCmd "
               "(map/changelevel will be rejected by FCVAR_CLIENTCMD_CAN_EXECUTE)\n", cmd);
    g_ConsoleExecChecked(g_EngineClient, cmd);
    p2dsheap::CheckStage("console buffer");
    return true;
}

// 是不是换关类命令(map / changelevel / changelevel2)
bool IsLevelChangeCmd(const char* cmd) {
    const char* p = cmd;
    while (*p == 0x20 || *p == 0x09) ++p;
    // 第两百零二轮: load(读档)也会整张图换掉 —— 名单里原来没有它, 于是"上一次换关还没
    // 完成"的串行化对 load 完全不生效; 玩家 m05081 那次崩溃的日志里就有一条 paint 线程上的
    // load 516(超时兜底在绘制钩子里跑的).
    static const char* kNames[] = {"map", "load", "changelevel2", "changelevel"};
    for (size_t i = 0; i < sizeof(kNames) / sizeof(kNames[0]); ++i) {
        const size_t len = strlen(kNames[i]);
        if (strncmp(p, kNames[i], len) == 0 &&
            (p[len] == 0 || p[len] == 0x20 || p[len] == 0x09)) {
            return true;
        }
    }
    return false;
}

// 换关串行化: 上一次换关还没落地就不许再发(收到 LevelInit 才解锁, 30 秒兜底)
bool BeginLevelChange() {
    bool ok = false;
    AcquireSRWLockExclusive(&s_QueueLock);
    const DWORD now = GetTickCount();
    if (!s_LevelPending || (now - s_LevelPendingTick) >= kLevelChangeHoldMs) {
        s_LevelPending = true;
        s_LevelPendingTick = now;
        ok = true;
    }
    ReleaseSRWLockExclusive(&s_QueueLock);
    return ok;
}

// 换关落地(或放弃): 解锁下一次换关
void ClearLevelChange() {
    AcquireSRWLockExclusive(&s_QueueLock);
    s_LevelPending = false;
    ReleaseSRWLockExclusive(&s_QueueLock);
}

// 截断到最后一个合法 UTF-8 字符边界: 文件读满/结果拼满时截断点可能落在
// 多字节字符中间, 非法 UTF-8 若进入历史会随请求发回服务端导致 HTTP 400
// (2026-08-20 实测教训, 与 ChatHistory::TruncateInvalidUtf8 同款)
void TruncateInvalidUtf8(char* s) {
    size_t i = 0;
    while (s[i]) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        int len;
        if (c < 0x80) len = 1;
        else if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        else { s[i] = 0; return; }
        for (int k = 1; k < len; ++k) {
            if (s[i + k] == 0 || (static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) {
                s[i] = 0;
                return;
            }
        }
        i += len;
    }
}

// 文件名合法性: 非空、无路径分隔符/危险字符、无 ".."、长度 <= 64.
// 额外禁止控制台/脚本解析器的特殊字符: 单双引号、括号、分号、逗号、
// 尖括号、竖线等 —— 这些字符若进文件名, 命令文本经游戏控制台传参时会被
// 拆断/误解析(引号分组、分号分隔命令、逗号参数分隔), 导致工具调用失败.
bool ValidName(const char* name) {
    if (!name || !name[0]) return false;
    size_t len = strlen(name);
    if (len > 64) return false;
    if (strstr(name, "..")) return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(name[i]);
        if (c < 32) return false;
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '\'' || c == '(' || c == ')' || c == ';' ||
            c == ',' || c == '<' || c == '>' || c == '|') return false;
    }
    return true;
}

void MakePath(const char* name, char* out, size_t cap) {
    snprintf(out, cap, "%s\\%s", g_FilesDir, name);
}

void MakeLevelPath(const char* name, char* out, size_t cap) {
    snprintf(out, cap, "%s\\%s", g_LevelDir, name);
}

// 追加文本到 result(带长度保护)
void AppendResult(char* out, size_t cap, const char* fmt, ...) {
    size_t cur = strlen(out);
    if (cur + 1 >= cap) return;
    va_list args;
    va_start(args, fmt);
    cur += static_cast<size_t>(vsnprintf(out + cur, cap - cur, fmt, args));
    va_end(args);
}

// 把 "name#N" 拆成 name + 页号(N>=1). 没有后缀、或后缀不是纯数字时当普通文件名, page=1
// (文件名里 " #"+数字 的组合我们不生成, 所以这个分隔符不会和真实文件名撞车)
void SplitPageSuffix(const char* in, char* name, size_t nameCap, int* page) {
    *page = 1;
    snprintf(name, nameCap, "%s", in ? in : "");
    char* hash = strrchr(name, '#');
    if (!hash) return;
    const char* d = hash + 1;
    bool digits = (*d != 0);
    for (const char* p = d; *p && digits; ++p) {
        if (*p < '0' || *p > '9') digits = false;
    }
    const long long n = digits ? atoll(d) : 0;
    if (digits && n >= 1 && n <= 100000) {
        *page = static_cast<int>(n);
        *hash = 0;
    }
}

// 段边界: 原始偏移若落在 UTF-8 续字节(10xxxxxx)上就往后挪最多 3 字节,
// 这样每段都是合法 UTF-8, 相邻段之间不重叠也不丢字节
long long AlignPage(FILE* f, long long raw, long long size) {
    if (raw <= 0) return 0;
    if (raw >= size) return size;
    if (fseek(f, static_cast<long>(raw), SEEK_SET) != 0) return raw;
    for (int i = 0; i < 4 && raw + i < size; ++i) {
        unsigned char c = 0;
        if (fread(&c, 1, 1, f) != 1) return raw;
        if ((c & 0xC0) != 0x80) return raw + i;
    }
    return raw;
}

// 把 [from,to) 写进 result: 头部说清总量/段号, 尾部给出下一段的命令
void AppendPortion(char* result, size_t cap, FILE* f, const char* label,
                   const char* name, const char* marker,
                   long long size, long long from, long long to, int page, int pages) {
    if (size <= 0) {
        AppendResult(result, cap, "[%s %s 是空文件]\n", label, name);
        return;
    }
    if (pages <= 1) {
        AppendResult(result, cap, "[%s %s: 共 %lld 字节, 已全部给出]\n", label, name, size);
    } else {
        AppendResult(result, cap, "[%s %s: 共 %lld 字节, 本次第 %d/%d 段, 偏移 %lld..%lld]\n",
                     label, name, size, page, pages, from, to);
    }
    const long long n = to - from;
    // 一次回复里读多个文件时, 结果都挤在同一个缓冲里: 放不下就明说, 别让第二份被静默切掉
    const size_t used = strlen(result);
    if (used + static_cast<size_t>(n) + 512 > cap) {
        AppendResult(result, cap,
                     "[放不下: 这一段 %lld 字节, 缓冲只剩 %llu 字节. 别在一条回复里同时读多个文件, 单独再发一次这条命令]\n",
                     n, static_cast<unsigned long long>(cap > used ? cap - used : 0));
        return;
    }
    char* buf = static_cast<char*>(malloc(static_cast<size_t>(n) + 1));
    if (!buf) {
        AppendResult(result, cap, "[读取失败] 内存不足, 这一段 %lld 字节没读出来\n", n);
        return;
    }
    if (fseek(f, static_cast<long>(from), SEEK_SET) != 0) {
        free(buf);
        AppendResult(result, cap, "[读取失败] 定位到偏移 %lld 失败\n", from);
        return;
    }
    const size_t got = fread(buf, 1, static_cast<size_t>(n), f);
    buf[got] = 0;
    TruncateInvalidUtf8(buf);   // 文件本身可能不是合法 UTF-8, 别让整轮请求 400
    AppendResult(result, cap, "%s\n", buf);
    free(buf);
    if (to < size) {
        AppendResult(result, cap,
                     "[还没读完: 这一段到字节 %lld, 还剩 %lld 字节. 读下一段发 %s%s#%d>>]\n",
                     to, size - to, marker, name, page + 1);
    }
}
void DoRead(const char* name, char* result, size_t cap) {
    char base[80];
    int page = 1;
    SplitPageSuffix(name, base, sizeof(base), &page);
    if (!ValidName(base)) {
        AppendResult(result, cap, "[读取失败] 非法文件名: %s\n", name);
        return;
    }
    char path[MAX_PATH];
    MakePath(base, path, sizeof(path));
    FILE* f = fopen(path, "rb");
    if (!f) {
        AppendResult(result, cap, "[读取失败] 文件不存在: %s\n", base);
        return;
    }
    long long size = 0;
    if (fseek(f, 0, SEEK_END) == 0) size = _ftelli64(f);
    if (size < 0) size = 0;
    long long from = 0;
    long long to = size;
    int pages = 1;
    if (size > static_cast<long long>(kMaxReadWhole)) {
        pages = static_cast<int>((size + static_cast<long long>(kReadPage) - 1) /
                                 static_cast<long long>(kReadPage));
        if (page > pages) page = pages;
        from = AlignPage(f, static_cast<long long>(page - 1) * static_cast<long long>(kReadPage), size);
        to = (page >= pages)
                 ? size
                 : AlignPage(f, static_cast<long long>(page) * static_cast<long long>(kReadPage), size);
        if (to < from) to = size;
    } else {
        page = 1;   // 小文件忽略页号: 永远整份给出
    }
    AppendPortion(result, cap, f, "文件", base, "<<R:", size, from, to, page, pages);
    fclose(f);
    ConsoleMsg("P2DS: agent read %s (%lld of %lld bytes, page %d/%d)\n",
               base, to - from, size, page, pages);
}

// 只读关卡描述: 文件名与地图名一致(如 sp_a1_intro1.txt).
// 兼容: AI 可能漏写 .txt(如 <<RL:sp_a1_intro1>>), 无扩展名时自动补上再读取.
void DoReadLevel(const char* name, char* result, size_t cap) {
    char base[80];
    int page = 1;
    SplitPageSuffix(name, base, sizeof(base), &page);
    char fixed[80];
    if (base[0]) {
        size_t len = strlen(base);
        if (len >= 5 && _stricmp(base + len - 4, ".bsp") == 0) {
            // 2026-08-29: AI 可能直接拿元数据 level 当文件名(旧会话/旧日志里
            // level 曾带 .bsp 后缀), 剥掉再补 .txt——否则读 sp_a1_intro1.bsp.txt
            // 不存在. (g_CurLevelName 现在已统一剥 .bsp, 这是旧数据的双保险)
            snprintf(fixed, sizeof(fixed), "%.*s.txt", static_cast<int>(len - 4), base);
        } else if (len >= 4 && strcmp(base + len - 4, ".txt") == 0) {
            snprintf(fixed, sizeof(fixed), "%s", base);        // 已带 .txt, 直接读
        } else {
            snprintf(fixed, sizeof(fixed), "%s.txt", base);    // 缺扩展名, 补上
        }
    } else {
        fixed[0] = 0;
    }
    if (!ValidName(fixed)) {
        AppendResult(result, cap, "[读取失败] 非法文件名: %s\n", name);
        return;
    }
    char path[MAX_PATH];
    MakeLevelPath(fixed, path, sizeof(path));
    FILE* f = fopen(path, "rb");
    if (!f) {
        AppendResult(result, cap, "[读取失败] 关卡描述不存在: %s\n", name);
        return;
    }
    long long size = 0;
    if (fseek(f, 0, SEEK_END) == 0) size = _ftelli64(f);
    if (size < 0) size = 0;
    long long from = 0;
    long long to = size;
    int pages = 1;
    if (size > static_cast<long long>(kMaxReadWhole)) {
        pages = static_cast<int>((size + static_cast<long long>(kReadPage) - 1) /
                                 static_cast<long long>(kReadPage));
        if (page > pages) page = pages;
        from = AlignPage(f, static_cast<long long>(page - 1) * static_cast<long long>(kReadPage), size);
        to = (page >= pages)
                 ? size
                 : AlignPage(f, static_cast<long long>(page) * static_cast<long long>(kReadPage), size);
        if (to < from) to = size;
    } else {
        page = 1;   // 小文件忽略页号: 永远整份给出
    }
    AppendPortion(result, cap, f, "关卡", fixed, "<<RL:", size, from, to, page, pages);
    fclose(f);
    ConsoleMsg("P2DS: agent read level desc %s (%lld of %lld bytes, page %d/%d)\n",
               fixed, to - from, size, page, pages);
}

// 识图(<<SEE:>>, 2026-08-23): 校验文件名 -> 在 screenshots\ 下定位图片.
// 扩展名规则(2026-08-23 用户询问 .png 后修正):
//   - 名字里带扩展名(如 xx.png / xx.jpg / xx.jpeg)-> 按字面找, 支持手动放的 png;
//   - .tga 直接拒绝: 视觉模型不支持 TGA, 提示改用 jpeg 截图;
//   - 无扩展名 -> 自动补 .jpg 再试 .tga(与 p2ds_screenshot 输出一致).
// 定位后登记挂起(真正的视觉识别由 P2dsUI/P2dsNet 异步执行), 这里只返回占位结果;
// 描述回来后由 P2dsUI 追加进结果再继续追问.
// 注: 一条回复里多张 <<SEE:>> 时 v1 只读最后一张(简化, 见 TakePendingSee).
void DoSee(const char* name, char* result, size_t cap) {
    if (!ValidName(name)) {
        AppendResult(result, cap, "[识图失败] 非法文件名: %s\n", name);
        return;
    }
    const char* dot = strrchr(name, '.');
    bool isTga = dot && _stricmp(dot, ".tga") == 0;
    if (isTga) {
        // TGA 是游戏纹理格式, 视觉模型吃不了; 直接提示重截, 别浪费一次 API 调用
        AppendResult(result, cap,
                     "[识图失败] TGA 截图视觉模型不支持, 请用 p2ds_screenshot 重新截图(jpeg 格式)\n");
        return;
    }
    char path[MAX_PATH];
    char foundPath[MAX_PATH] = {0};
    if (dot) {
        // 带扩展名(任意, 常见 .jpg/.jpeg/.png): 按字面找
        snprintf(path, sizeof(path), "%s\\%s", g_ShotDir, name);
        FILE* probe = fopen(path, "rb");
        if (probe) {
            fclose(probe);
            snprintf(foundPath, sizeof(foundPath), "%s", path);
        }
    } else {
        // 无扩展名: 自动补(与 p2ds_screenshot 输出一致)
        static const char* kExts[] = {".jpg", ".tga"};
        for (int i = 0; i < 2; ++i) {
            snprintf(path, sizeof(path), "%s\\%s%s", g_ShotDir, name, kExts[i]);
            FILE* probe = fopen(path, "rb");
            if (probe) {
                fclose(probe);
                snprintf(foundPath, sizeof(foundPath), "%s", path);
                break;
            }
        }
    }
    if (!foundPath[0]) {
        AppendResult(result, cap,
                     "[识图失败] 截图不存在: %s(如果刚发过截图命令, 请等截图完成"
                     "(结果里带实际文件名)后再发 <<SEE:>>, 不要同一轮里截完就看)\n",
                     name);
        return;
    }
    // 显示名: 去掉扩展名(描述入史时更好读)
    char disp[80];
    snprintf(disp, sizeof(disp), "%s", name);
    if (dot) disp[dot - name] = 0;
    snprintf(s_SeePendingPath, sizeof(s_SeePendingPath), "%s", foundPath);
    snprintf(s_SeePendingName, sizeof(s_SeePendingName), "%s", disp);
    AppendResult(result, cap, "[截图中] 图片 %s 已交给视觉模型, 描述稍后返回\n", disp);
    ConsoleMsg("P2DS: agent see requested: %s\n", foundPath);
}

void DoWrite(const char* name, const char* content) {
    char path[MAX_PATH];
    MakePath(name, path, sizeof(path));
    FILE* f = fopen(path, "wb");
    if (!f) {
        ConsoleMsg("P2DS: agent write failed (%s)\n", name);
        return;
    }
    fwrite(content, 1, strlen(content), f);
    fclose(f);
    ConsoleMsg("P2DS: agent wrote %s (%d bytes)\n", name, static_cast<int>(strlen(content)));
}

// 拒绝明显的危险命令: 单独一个 quit/exit/restart(去首尾空白后精确匹配).
// 复合命令(如 "sv_cheats 1; noclip")与带参数命令不拦, 由系统提示词约束模型.
bool IsDangerousCmd(const char* cmd) {
    const char* p = cmd;
    while (*p == ' ' || *p == '\t') ++p;
    static const char* kDanger[] = {"quit", "exit", "restart"};
    for (size_t i = 0; i < sizeof(kDanger) / sizeof(kDanger[0]); ++i) {
        size_t len = strlen(kDanger[i]);
        if (strncmp(p, kDanger[i], len) == 0 &&
            (p[len] == 0 || p[len] == ' ' || p[len] == '\t')) {
            return true;
        }
    }
    return false;
}

// 执行游戏控制台命令. 命令文本不是文件名: 引号/括号/分号/逗号是控制台语法
// 的一部分(引号分组、分号分隔多条命令), 必须原样传给引擎, 不做字符过滤.
// 只做长度限制与危险命令防护.
bool DoExec(const char* cmd, char* result, size_t cap) {
    if (!cmd || !cmd[0]) {
        AppendResult(result, cap, "[执行失败] 命令为空\n");
        return false;
    }
    if (strlen(cmd) > kMaxCmdLen) {
        AppendResult(result, cap, "[执行失败] 命令过长(超过 %d 字符)\n",
                     static_cast<int>(kMaxCmdLen));
        return false;
    }
    if (IsDangerousCmd(cmd)) {
        // 2026-11-30 玩家要求: 普通模式也能退游戏, 但本局第一次只警告不执行 ——
        // 模型必须再发一次同样的命令才算确认; 开发者模式(p2ds_devmode 1)不警告.
        if (!s_ShellDevMode && !s_QuitWarned) {
            s_QuitWarned = true;
            AppendResult(result, cap,
                         "[警告] 这条命令会退出游戏或重开(quit/exit/restart), 普通模式"
                         "第一次只警告不执行. 确实要继续, 请再发一次同样的命令 —— "
                         "本局只警告这一次.\n");
            ConsoleMsg("P2DS: WARNING: agent asked to quit the game (%s) - refused once, "
                       "resend the same command to confirm\n", cmd);
            return false;
        }
        if (!s_ShellDevMode) {
            ConsoleMsg("P2DS: agent quit command allowed (already warned this session): %s\n", cmd);
        }
    }
    // 2026-11-18(第九十二轮): 安全开关只有玩家自己能开. 普通模式下拒绝任何
    // 试图改 p2ds_allowcmd 的控制台命令——AI 想用 shell 必须请玩家自己开.
    // 开发者模式例外(用户要求): 那里放行, 由系统提示词约束.
    if (!s_ShellDevMode && ContainsNoCase(cmd, "p2ds_allowcmd")) {
        AppendResult(result, cap,
                     "[已拒绝] 安全开关 p2ds_allowcmd 只能由玩家自己在控制台打开"
                     "(开发者模式除外), 这条命令没有执行.\n");
        ConsoleMsg("P2DS: agent refused self-opening allowcmd: %s\n", cmd);
        return false;
    }
    if (!g_EngineClient || !g_ConsoleExecUnchecked) {
        AppendResult(result, cap, "[执行失败] 控制台执行器未注入(引擎客户端不可用)\n");
        return false;
    }
    // 第七十一轮: 插件自己的 p2ds_* 命令就地执行(不碰关卡状态, 而且
    // p2ds_screenshot 需要在结果里带回**这次**的真实文件名); 其余引擎命令
    // (含 map/changelevel)一律入队, 交给服务器帧 —— 见文件头 s_Queue 那段.
    const bool isLevelChange = IsLevelChangeCmd(cmd);
    if (strncmp(cmd, "p2ds_", 5) == 0) {
        ExecNow(cmd);
    } else {
        if (isLevelChange && !BeginLevelChange()) {
            AppendResult(result, cap,
                         "[已拒绝] 上一次换关还没完成(游戏还在加载上一个地图). "
                         "换关期间再发 map/changelevel 会让游戏崩溃; 等控制台出现 "
                         "P2DS: map started: <地图> 之后再继续.\n");
            ConsoleMsg("P2DS: agent map refused (previous level change still in flight)\n");
            return false;
        }
        if (!QueueConsoleCmd(cmd)) {
            if (isLevelChange) ClearLevelChange();
            AppendResult(result, cap,
                         "[执行失败] 命令队列已满(%d 条), 等引擎执行完再试\n",
                         kQueueSlots);
            ConsoleMsg("P2DS: WARNING: agent cmd queue full, dropped: %s\n", cmd);
            return false;
        }
    }
    bool repeated = (s_LastExecCmd[0] != 0 && strcmp(s_LastExecCmd, cmd) == 0);
    snprintf(s_LastExecCmd, sizeof(s_LastExecCmd), "%s", cmd);
    // 第两百二十轮(玩家 m08652): 引擎命令只是**入队**, 回执必须说实话 —— 以前一律写
    // "[已执行控制台命令]", 模型据此认定换关成功, 玩家却还停在主菜单.
    if (strncmp(cmd, "p2ds_", 5) == 0) {
        AppendResult(result, cap, "[已执行控制台命令] %s\n", cmd);
    } else {
        AppendResult(result, cap,
                     "[已排队, 等引擎执行] %s\n"
                     "(插件看不到引擎回执; 换关类命令要等服务器帧或下一帧, 不要重复发送)\n", cmd);
    }
    // 截图命令特殊处理(2026-08-23): 把实际生成的文件名附进结果——重名会自动加
    // _1/_2 序号, 模型看不到控制台, 不知道真实名字, 后续 <<SEE:>> 会读错文件
    if (strncmp(cmd, "p2ds_screenshot", 15) == 0 && g_ShotNameProvider) {
        const char* shot = g_ShotNameProvider();
        if (shot && shot[0]) {
            AppendResult(result, cap, "(实际文件名: %s)\n", shot);
        }
    }
    if (repeated) {
        // 打断"重复执行确认效果"的循环(模型看不到命令输出, 会误以为没生效)
        AppendResult(result, cap,
                     "(注意: 这条命令与上一轮执行过的命令完全相同, 已再次执行. "
                     "你看不到命令文字输出是设计如此, 不要为确认效果重复执行; "
                     "如果玩家任务已经完成, 请直接给出最终回答, 不要再执行命令.)\n");
    }
    ConsoleMsg("P2DS: agent exec console cmd: %s%s\n", cmd,
               repeated ? " (repeat)" : "");
    return true;
}

// cmd 的输出编码跟着控制台代码页走: 中文 Windows 上不少内置/外部命令仍写 GBK(936),
// 而我们把结果当 UTF-8 直接拼进请求, SanitizeShellText 会把每个非 UTF-8 字节换成 '?'
// (2026-11-30 玩家 m02826 实机: 'version' 不存在的提示变成一串问号). 先验一遍编码,
// 不合法就按系统 ANSI 代码页转成 UTF-8, 再交给清洗.
bool IsValidUtf8(const char* s) {
    const unsigned char* p = reinterpret_cast<const unsigned char*>(s);
    while (*p) {
        int extra = 0;
        if (*p < 0x80) { ++p; continue; }
        if ((*p & 0xE0) == 0xC0) extra = 1;
        else if ((*p & 0xF0) == 0xE0) extra = 2;
        else if ((*p & 0xF8) == 0xF0) extra = 3;
        else return false;
        ++p;
        for (int i = 0; i < extra; ++i, ++p) {
            if ((*p & 0xC0) != 0x80) return false;
        }
    }
    return true;
}

bool AnsiToUtf8(const char* in, char* out, size_t cap) {
    static wchar_t w[kShellOutCap + 1];
    const int wn = MultiByteToWideChar(GetACP(), 0, in, -1, w,
                                       static_cast<int>(kShellOutCap + 1));
    if (wn <= 0) return false;
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, static_cast<int>(cap),
                                      nullptr, nullptr);
    return n > 0;
}

// 执行一条 Windows shell 命令(cmd.exe /c). 只有 p2ds_allowcmd = 1 时才可达.
// 输出走临时文件而不是管道: 子进程把管道缓冲写满时读端没在读会死锁; 临时文件
// 最省事, 而且进程被杀之后照样能读出已经写下的内容.
bool DoShellCmd(const char* cmd, char* result, size_t cap) {
    if (!cmd || !cmd[0]) {
        AppendResult(result, cap, "[CMD 失败] 命令为空\n");
        return false;
    }
    if (strlen(cmd) > kMaxShellLen) {
        AppendResult(result, cap, "[CMD 失败] 命令过长(上限 %d 字符)\n",
                     static_cast<int>(kMaxShellLen));
        return false;
    }
    if (!s_ShellAllowed) {
        AppendResult(result, cap,
                     "[CMD 未开启] 安全开关 p2ds_allowcmd 默认 0(关闭), 玩家没有打开它,"
                     " 这条命令没有执行. 需要 shell 时请玩家自己在控制台输入"
                     " p2ds_allowcmd 1; 你自己不能打开它(开发者模式除外).\n");
        ConsoleMsg("P2DS: <<CMD:>> refused (allowcmd off): %s\n", cmd);
        return false;
    }
    if (!s_ShellDevMode) {
        const bool power = IsPowerCmd(cmd);
        // 电源类命令先从破坏性词表里摘出来, 走下面"警告一轮"的通道; 同一条命令里
        // 若还带别的破坏性词(如 "shutdown /s && del x"), 仍然按破坏性命令拦掉.
        const char* hit = DestructiveWord(cmd, power);
        if (hit) {
            AppendResult(result, cap,
                         "[CMD 已拦截] 普通模式不允许破坏性命令(命中 \"%s\"). "
                         "换成只读做法, 或请玩家自己执行; 开发者模式(p2ds_devmode 1)不拦.\n",
                         hit);
            ConsoleMsg("P2DS: <<CMD:>> blocked (destructive %s): %s\n", hit, cmd);
            return false;
        }
        if (power && !s_PowerWarned) {
            s_PowerWarned = true;
            AppendResult(result, cap,
                         "[警告] 这条命令会关机 / 睡眠 / 休眠这台电脑(shutdown 或 "
                         "SetSuspendState), 普通模式第一次只警告不执行. 确实要继续, "
                         "请再发一次同样的命令 —— 本局只警告这一次.\n");
            ConsoleMsg("P2DS: WARNING: agent asked to power off/sleep the PC (%s) - "
                       "refused once, resend the same command to confirm\n", cmd);
            return false;
        }
        if (power) {
            ConsoleMsg("P2DS: <<CMD:>> power command allowed (already warned this session): %s\n", cmd);
        }
    }

    char tmpDir[MAX_PATH] = {0};
    if (GetTempPathA(MAX_PATH, tmpDir) == 0 || !tmpDir[0]) {
        AppendResult(result, cap, "[CMD 失败] 取不到临时目录\n");
        return false;
    }
    char outPath[MAX_PATH] = {0};
    snprintf(outPath, sizeof(outPath), "%sp2ds_cmd_%lu.txt", tmpDir,
             static_cast<unsigned long>(GetCurrentProcessId()));

    SECURITY_ATTRIBUTES sa;
    ZeroMemory(&sa, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    const HANDLE hOut = CreateFileA(outPath, GENERIC_WRITE | GENERIC_READ,
                                    FILE_SHARE_READ, &sa, CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    const HANDLE hNul = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ, &sa,
                                    OPEN_EXISTING, 0, nullptr);
    if (hOut == INVALID_HANDLE_VALUE) {
        if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);
        AppendResult(result, cap, "[CMD 失败] 建不了输出文件(err=%lu)\n", GetLastError());
        return false;
    }

    STARTUPINFOW si;   // 宽字符版: 命令文本是 UTF-8, 中文路径不能走 A 版
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hOut;
    si.hStdError = hOut;
    si.hStdInput = (hNul != INVALID_HANDLE_VALUE) ? hNul : hOut;
    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));

    char comspec[MAX_PATH] = {0};
    if (GetEnvironmentVariableA("ComSpec", comspec, MAX_PATH) == 0) {
        snprintf(comspec, sizeof(comspec), "cmd.exe");
    }
    // 命令文本来自模型, 是 UTF-8. CreateProcessA 的 lpCommandLine 按 ANSI 代码页
    // 解释, 中文路径会变乱码 -> 统一转宽字符走 CreateProcessW.
    wchar_t wCmd[1200] = {0};
    if (MultiByteToWideChar(CP_UTF8, 0, cmd, -1, wCmd,
                            static_cast<int>(sizeof(wCmd) / sizeof(wCmd[0]))) <= 0) {
        CloseHandle(hOut);
        if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);
        DeleteFileA(outPath);
        AppendResult(result, cap, "[CMD 失败] 命令文本不是合法 UTF-8\n");
        return false;
    }
    wchar_t wComspec[MAX_PATH] = {0};
    if (MultiByteToWideChar(CP_ACP, 0, comspec, -1, wComspec,
                            static_cast<int>(sizeof(wComspec) / sizeof(wComspec[0]))) <= 0) {
        swprintf(wComspec, MAX_PATH, L"cmd.exe");
    }
    // chcp 65001: 让子进程按 UTF-8 输出, 中文才不会变成 GBK 乱码
    wchar_t wLine[4096] = {0};
    swprintf(wLine, 4096, L"\"%s\" /c chcp 65001>nul & %s", wComspec, wCmd);
    char workDir[MAX_PATH] = {0};
    GetGameDir(workDir, sizeof(workDir));
    wchar_t wWork[MAX_PATH] = {0};
    if (workDir[0]) {
        MultiByteToWideChar(CP_ACP, 0, workDir, -1, wWork,
                            static_cast<int>(sizeof(wWork) / sizeof(wWork[0])));
    }

    const DWORD t0 = GetTickCount();
    const BOOL started = CreateProcessW(
        nullptr, wLine, nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
        wWork[0] ? wWork : nullptr, &si, &pi);
    CloseHandle(hOut);
    if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);
    if (!started) {
        const DWORD err = GetLastError();
        DeleteFileA(outPath);
        AppendResult(result, cap, "[CMD 失败] 起不了 cmd.exe (err=%lu)\n", err);
        ConsoleMsg("P2DS: <<CMD:>> CreateProcess failed (%lu): %s\n", err, cmd);
        return false;
    }
    CloseHandle(pi.hThread);

    bool timedOut = false;
    if (WaitForSingleObject(pi.hProcess, kShellTimeout) == WAIT_TIMEOUT) {
        timedOut = true;
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 2000);
    }
    DWORD exitCode = 0;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    const DWORD spent = GetTickCount() - t0;
    CloseHandle(pi.hProcess);

    char outBuf[kShellOutCap + 1] = {0};
    size_t got = 0;
    long long total = 0;
    const HANDLE hIn = CreateFileA(outPath, GENERIC_READ,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hIn != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER size;
        ZeroMemory(&size, sizeof(size));
        if (GetFileSizeEx(hIn, &size)) total = static_cast<long long>(size.QuadPart);
        DWORD gotBytes = 0;
        if (ReadFile(hIn, outBuf, static_cast<DWORD>(kShellOutCap), &gotBytes, nullptr)) {
            got = gotBytes;
        }
        CloseHandle(hIn);
    }
    DeleteFileA(outPath);
    outBuf[got] = 0;
    if (got > 0 && !IsValidUtf8(outBuf)) {
        // 单个汉字 936 -> UTF-8 会长到 3 字节, 所以目标缓冲按两倍留; 结果再按 8 KB 截断.
        static char conv[kShellOutCap * 2 + 8];
        if (AnsiToUtf8(outBuf, conv, sizeof(conv))) {
            snprintf(outBuf, sizeof(outBuf), "%s", conv);
        }
    }
    SanitizeShellText(outBuf);

    if (timedOut) {
        AppendResult(result, cap,
                     "[CMD 超时] 超过 %d 秒没有结束, 进程已被强制结束(输出可能不全)\n",
                     static_cast<int>(kShellTimeout / 1000));
    } else {
        AppendResult(result, cap, "[CMD] exit=%lu, %lu ms, 输出 %lld 字节%s\n",
                     static_cast<unsigned long>(exitCode),
                     static_cast<unsigned long>(spent), total,
                     (total > static_cast<long long>(kShellOutCap))
                         ? " (超 8 KB 已截断)" : "");
    }
    AppendResult(result, cap, "$ %s\n", cmd);
    if (got) {
        AppendResult(result, cap, "%s\n", outBuf);
    } else {
        AppendResult(result, cap, "(没有输出)\n");
    }
    ConsoleMsg("P2DS: <<CMD:>> %s (exit=%lu, %lu ms, %d bytes%s)\n", cmd,
               static_cast<unsigned long>(exitCode),
               static_cast<unsigned long>(spent), static_cast<int>(got),
               timedOut ? ", timeout" : "");
    return !timedOut;
}

} // namespace

void SetShellPolicy(bool allowed, bool devMode) {
    s_ShellAllowed = allowed;
    s_ShellDevMode = devMode;
}

bool QueueConsoleCmd(const char* cmd) {
    if (!cmd || !cmd[0]) return false;
    bool ok = false;
    AcquireSRWLockExclusive(&s_QueueLock);
    for (int i = 0; i < kQueueSlots; ++i) {
        if (s_Queue[i].used) continue;
        snprintf(s_Queue[i].text, sizeof(s_Queue[i].text), "%s", cmd);
        s_Queue[i].tick = GetTickCount();
        s_Queue[i].used = true;
        ok = true;
        break;
    }
    ReleaseSRWLockExclusive(&s_QueueLock);
    return ok;
}

int DrainConsoleCmds(int maxRun, bool onlyStale) {
    // 服务器帧每帧都会来这里报到(哪怕队列是空的) —— 这条就是"服务器帧还活着"的心跳
    if (!onlyStale) InterlockedExchange(&s_LastServerDrain, (LONG)GetTickCount());
    int ran = 0;
    while (ran < maxRun) {
        char cmd[kMaxCmdLen + 1] = {0};
        bool got = false;
        bool toBuffer = false;
        const DWORD now = GetTickCount();
        AcquireSRWLockExclusive(&s_QueueLock);
        for (int i = 0; i < kQueueSlots; ++i) {
            if (!s_Queue[i].used) continue;
            // 第两百零八轮: 兜底路径(绘制钩子)绝不**就地执行**换关类命令 —— 服务器帧停走时
            // 在 EngineVGui::Paint 栈里跑 map/load/changelevel, 正是崩溃日志里那行
            // "queued cmd executed from the paint hook ... load 516".
            // 第两百二十轮(玩家 m08652): 但也不能一直跳过 —— 主菜单时服务器帧根本不走,
            // map 就永远躺在队列里. 换关类命令交给引擎命令缓冲区(只写不执行), 由引擎自己跑.
            // 第两百二十轮之三(玩家 m08835): 只有"服务器帧还活着"才值得等它 —— 以前不管
            // 服务器帧死没死都等满 kStaleMs, 主菜单里就是白等 5 秒.
            const bool serverAlive = ((DWORD)(now - (DWORD)s_LastServerDrain) < kServerAliveMs);
            if (onlyStale && serverAlive && (now - s_Queue[i].tick) < kStaleMs) continue;
            if (onlyStale && IsLevelChangeCmd(s_Queue[i].text)) toBuffer = true;
            snprintf(cmd, sizeof(cmd), "%s", s_Queue[i].text);
            s_Queue[i].used = false;
            s_Queue[i].text[0] = 0;
            got = true;
            break;
        }
        ReleaseSRWLockExclusive(&s_QueueLock);
        if (!got) break;
        if (toBuffer) {
            if (!ExecViaBuffer(cmd)) {
                ConsoleMsg("P2DS: WARNING: cannot hand \"%s\" to the engine buffer "
                           "(command channel missing), command dropped\n", cmd);
            }
        } else {
            ExecNow(cmd);
        }
        ++ran;
    }
    return ran;
}

int PendingConsoleCmdCount() {
    int n = 0;
    AcquireSRWLockShared(&s_QueueLock);
    for (int i = 0; i < kQueueSlots; ++i) {
        if (s_Queue[i].used) ++n;
    }
    ReleaseSRWLockShared(&s_QueueLock);
    return n;
}

void NotifyLevelInit(const char* mapName) {
    (void)mapName;
    ClearLevelChange();
}
bool Init(const char* contentDir) {
    g_FilesDir[0] = 0;
    g_LevelDir[0] = 0;
    g_ShotDir[0] = 0;
    s_LastExecCmd[0] = 0;   // 新会话: 清空重复命令记忆
    s_SeePendingPath[0] = 0;
    s_SeePendingName[0] = 0;
    if (!contentDir || !contentDir[0]) return false;
    snprintf(g_FilesDir, sizeof(g_FilesDir), "%s\\files", contentDir);
    snprintf(g_LevelDir, sizeof(g_LevelDir), "%s\\level_description", contentDir);
    snprintf(g_ShotDir, sizeof(g_ShotDir), "%s\\screenshots", contentDir);
    CreateDirectoryA(g_FilesDir, nullptr);   // 已存在则忽略
    CreateDirectoryA(g_LevelDir, nullptr);
    CreateDirectoryA(g_ShotDir, nullptr);    // 截图目录(2026-08-23)
    // (2026-08-22 简洁控制台: 目录两行打印已移除)
    return true;
}

bool TakePendingSee(char* pathOut, size_t pathCap, char* nameOut, size_t nameCap) {
    if (!s_SeePendingPath[0]) return false;
    snprintf(pathOut, pathCap, "%s", s_SeePendingPath);
    snprintf(nameOut, nameCap, "%s", s_SeePendingName);
    s_SeePendingPath[0] = 0;
    s_SeePendingName[0] = 0;
    return true;
}

void SetScreenshotNameProvider(FnScreenshotNameProvider fn) {
    g_ShotNameProvider = fn;
}

void SetEngineCbufAddText(FnEngineCbufAddText fn) {
    g_EngineCbufAddText = fn;
}

void SetConsoleExec(void* engineClient, FnConsoleExec execChecked,
                    FnConsoleExec execUnchecked) {
    g_EngineClient = engineClient;
    g_ConsoleExecChecked = execChecked;
    g_ConsoleExecUnchecked = execUnchecked;
    // (2026-08-22 简洁控制台: 注入成功打印已移除; 双通道状态见 p2ds_ui_status)
}

// 标记头匹配(v0.6.0, 2026-11-14): 按"去掉前导 < 与 / 之后比较"的方式容忍模型写坏标记.
// 实测(用户日志)模型输出过 <</C:changelevel bgmap>> —— 多了一个斜杠. 旧实现一律
// strncmp(line, "<<C:", 4), 对不上就整行当普通文本跳过: 命令没执行, 原文还照原样
// 显示给玩家(玩家以为图切了, 其实没有). 现在 <</C: / <<<C: / <C: 都认.
// 返回标记参数起点(模式之后), 不匹配返回 nullptr.
const char* MatchMarker(const char* line, const char* pat) {
    if (!line || !pat) return nullptr;
    const char* p = line;
    while (*p == 0x3c || *p == 0x2f) ++p;      // 跳过前导 < 与 /
    const char* q = pat;
    while (*q == 0x3c || *q == 0x2f) ++q;      // 模式自身的前导 < 一并跳过
    const size_t n = strlen(q);
    if (n == 0) return nullptr;
    if (strncmp(p, q, n) != 0) return nullptr;
    return p + n;
}

int ProcessCommands(const char* reply, char* result, size_t cap) {
    result[0] = 0;
    if (!reply) return 0;
    int count = 0;
    size_t total = strlen(reply);
    size_t pos = 0;
    s_SeePendingPath[0] = 0;   // 每轮命令扫描前清空 <<SEE:>> 挂起(只登记本轮)

    while (pos < total) {
        // 取一行(去掉行尾)
        size_t lineStart = pos;
        size_t lineEnd = pos;
        while (lineEnd < total && reply[lineEnd] != '\n' && reply[lineEnd] != '\r') ++lineEnd;
        size_t lineLen = lineEnd - lineStart;
        pos = lineEnd;
        while (pos < total && (reply[pos] == '\n' || reply[pos] == '\r')) ++pos;

        char line[1024];   // 行缓冲: <<C: 命令最长 512 + 前缀, 必须够大
        size_t n = (lineLen < sizeof(line) - 1) ? lineLen : sizeof(line) - 1;
        memcpy(line, reply + lineStart, n);
        line[n] = 0;

        const char* arg = nullptr;
        if ((arg = MatchMarker(line, "<<SEE:")) != nullptr) {
            // 识图(2026-08-23): 定位截图并登记挂起, 网络识别异步执行
            char name[80];
            snprintf(name, sizeof(name), "%s", arg);
            size_t nl = strlen(name);
            while (nl > 0 && (name[nl - 1] == '>' || name[nl - 1] == ' ')) name[--nl] = 0;
            DoSee(name, result, cap);
            ++count;
        } else if ((arg = MatchMarker(line, "<<RL:")) != nullptr) {
            // 注意: 必须先匹配 RL 再匹配 R(RL 以 R 为前缀)
            char name[80];
            snprintf(name, sizeof(name), "%s", arg);
            size_t nl = strlen(name);
            while (nl > 0 && (name[nl - 1] == '>' || name[nl - 1] == ' ')) name[--nl] = 0;
            DoReadLevel(name, result, cap);
            ++count;
        } else if ((arg = MatchMarker(line, "<<R:")) != nullptr) {
            char name[80];
            snprintf(name, sizeof(name), "%s", arg);
            size_t nl = strlen(name);
            while (nl > 0 && (name[nl - 1] == '>' || name[nl - 1] == ' ')) name[--nl] = 0;
            DoRead(name, result, cap);
            ++count;
        } else if ((arg = MatchMarker(line, "<<CMD:")) != nullptr) {
            // Windows shell 命令(2026-11-18, 第九十二轮): 取到行尾, 剥结尾 >>.
            // 与 <<C:>> 不冲突(第 4 个字符是 M 不是 :), 但要先匹配免得被 C 抢.
            char shell[kMaxShellLen + 1];
            snprintf(shell, sizeof(shell), "%s", arg);
            size_t sl = strlen(shell);
            while (sl > 0 && (shell[sl - 1] == '>' || shell[sl - 1] == ' ')) shell[--sl] = 0;
            DoShellCmd(shell, result, cap);
            ++count;
        } else if ((arg = MatchMarker(line, "<<C:")) != nullptr) {
            // 控制台命令: 取 <<C: 之后到行尾的内容, 剥掉结尾的 >>(命令文本本身
            // 的引号/括号/分号/逗号等控制台语法字符全部保留, 原样传给引擎)
            char cmd[kMaxCmdLen + 1];
            snprintf(cmd, sizeof(cmd), "%s", arg);
            size_t cl = strlen(cmd);
            while (cl > 0 && (cmd[cl - 1] == '>' || cmd[cl - 1] == ' ')) cmd[--cl] = 0;
            DoExec(cmd, result, cap);
            ++count;
        } else if ((arg = MatchMarker(line, "<<W:")) != nullptr) {
            char name[80];
            snprintf(name, sizeof(name), "%s", arg);
            size_t nl = strlen(name);
            while (nl > 0 && (name[nl - 1] == '>' || name[nl - 1] == ' ')) name[--nl] = 0;
            // 收集内容直到 <<E>>
            char content[kMaxFileSize];
            size_t used = 0;
            bool closed = false;
            while (pos < total) {
                size_t s2 = pos;
                size_t e2 = pos;
                while (e2 < total && reply[e2] != '\n' && reply[e2] != '\r') ++e2;
                size_t l2 = e2 - s2;
                pos = e2;
                while (pos < total && (reply[pos] == '\n' || reply[pos] == '\r')) ++pos;
                if (l2 == 4 && memcmp(reply + s2, "<<E>>", 4) == 0) {
                    closed = true;
                    break;
                }
                if (used + l2 + 2 < sizeof(content)) {
                    if (used > 0) content[used++] = '\n';
                    memcpy(content + used, reply + s2, l2);
                    used += l2;
                }
            }
            content[used] = 0;
            if (ValidName(name)) {
                DoWrite(name, content);
                AppendResult(result, cap, "[已写入文件 %s (%d 字节)]\n", name,
                             static_cast<int>(used));
            } else {
                AppendResult(result, cap, "[写入失败] 非法文件名: %s\n", name);
            }
            ++count;
            if (!closed) break;   // 没找到 <<E>>, 停止继续扫描
        } else if (MatchMarker(line, "<<A:") != nullptr) {
            // 动作行(<<A:...>>)由动作解析器负责执行, 不经过这里 —— 它不是"未知
            // 标记". 2026-11-17: 以前这里会跟着打 WARNING: unknown marker line
            // (not executed), 日志里看起来像动作没执行(用户实测: 连发三次 look 都
            // 顶着这条警告), 实际动作是好的. 静默跳过.
            // 不动 count: 动作数由 ProcessAutoPlayActions 单独统计后并入 cmds
            // (P2dsUi_20_Public.inc:647 cmds += actionCmds), 这里再加会重复计数.
        } else if (MatchMarker(line, "<<KEEP:") != nullptr) {
            // 跨窗口保留截图(第百九十二轮): 由 P2dsUi 的 ProcessKeepMarkers 处理,
            // 这里静默跳过 —— 否则每写一次 KEEP 就打一条 "unknown marker line".
        } else if (line[0] == 0x3c) {
            // 未知/写坏的标记行(v0.6.0): 一行都不执行, 但要在控制台留痕 ——
            // 否则玩家看到的只有"AI 说它切了图", 而控制台什么都没有.
            char preview[128];
            snprintf(preview, sizeof(preview), "%.120s", line);
            ConsoleMsg("P2DS: WARNING: unknown marker line (not executed): %s\n", preview);
        }
    }
    return count;
}

} // namespace p2dsagent
