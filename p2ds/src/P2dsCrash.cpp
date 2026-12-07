// ============================================================================
// P2dsCrash.cpp -- 崩溃黑匣子实现(第六十九轮 2026-11-15; 第七十轮 v2 加 VEH)
//
// 为什么自己写而不用 WER LocalDumps:
//   1. 往 HKLM 写 portal2.exe 子键需要管理员权限, 玩家不一定愿意改注册表;
//      插件自己在进程内装过滤器, 零权限零注册表.
//   2. 我们需要的不只是栈: 还要知道"崩溃时是哪条线程、它在干什么、最近执行过
//      什么命令". 这些只有插件自己知道, WER 的转储里没有.
//
// v1(第六十九轮)只装了 SetUnhandledExceptionFilter, 实机第一次崩溃时**一个文件
// 都没写出来**, 而 SAR 自己的崩溃报告照常产出 -- 说明 SAR 的过滤器在我们之后
// 安装(它在 autoexec.cfg 里 plugin_load, 比命令行上的 p2ds 晚), 顶层过滤器只有
// "最后安装的那个"会被调用, 于是我们的 v1 过滤器根本没被叫到.
//
// v2 的应对(三层, 任意一层活着就有报告):
//   1. AddVectoredExceptionHandler(1, ...) -- 第一次机会异常, 在 SEH/顶层过滤器
//      之前触发, 不受"谁最后安装"影响. 只对致命的异常码记录(访问冲突/栈溢出/
//      非法指令/整数除零/快速失败/堆破坏), 且跳过"读极低地址"的探针式 AV.
//   2. Rearm(): 把我们的过滤器**重新装回最顶层**(被 SAR 之类的后来者顶掉后抢回来),
//      由渲染 hook 每 128 帧调一次、换关时也调一次.
//   3. std::set_terminate: C++ 异常逃逸 / abort 时也留一份报告.
//
// 输出(玩家游戏目录 p2ds_content\crash\):
//   box.txt                              时间线(装载/换关/重装过滤器), 进程静默死掉也能看
//   last_notes.txt                       最近 48 条面包屑的快照(节流 1 秒写一次)
//   crash_<时间>_<pid>_<kind>.txt        纯文本报告(异常/模块+偏移/栈/面包屑/模块清单)
//   crash_<时间>_<pid>_<kind>.dmp        minidump(配 p2ds.pdb 可还原函数与行号)
//                                       kind = first / final / term
//
// 线程安全: 面包屑用 SRWLOCK; 写报告用 InterlockedExchange 防重入(二次崩溃直接放过).
// 不分配堆内存(除写文件时的 FILE 与 dbghelp 的加载), 避免堆已损坏时再炸一次.
//
// 注意: 本文件为 UTF-8 编码(带 BOM), 工程启用 /utf-8; 注释只用半角标点.
// ============================================================================

#include "pch.h"
#include "P2dsCrash.hpp"

#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>

#include <cstdio>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <exception>

namespace p2dscrash {
namespace {

const int kNoteCount  = 48;    // 面包屑条数
const int kNoteLen    = 200;   // 单条长度
const int kTagLen     = 24;    // 线程身份名长度
const int kStageLen   = 96;    // 线程当前阶段描述长度
const int kFrameCount = 24;    // 报告里回溯的栈帧数
const int kCodeSlots  = 8;     // 第一次机会异常里"每个异常码只记一次"的槽位

char          s_Dir[MAX_PATH] = {0};
char          s_Note[kNoteCount][kNoteLen];
volatile LONG s_NoteWrites = 0;
SRWLOCK       s_Lock = SRWLOCK_INIT;
volatile LONG s_Writing = 0;                       // 写报告防重入
volatile LONG s_VehHits = 0;                       // 第一次机会异常命中数
volatile LONG s_Seen[kCodeSlots] = {0};            // 已记录过的异常码
volatile LONG s_LastFlush = 0;                     // last_notes.txt 上次落盘时刻(ms)
volatile LONG s_RearmCount = 0;                    // 抢回过滤器的次数

// ---- 第七十一轮(2026-11-15): 心跳 + 上次运行是否干净卸载 ----
// 玩家实机里 box.txt 的最后一行是 LevelInit, 之后什么都没有, 也没有 disarmed:
// 既没走 Unload, 也没留下异常报告. 心跳每 10 秒写一行, 于是
//   box.txt 心跳停在 T    -> 进程在 T 之后被冻住/挂死
//   box.txt 心跳一直到结束 -> 进程是瞬间死掉的(异常/致命错误)
// 两种完全不同的故障就能分开了.
volatile LONG s_BeatWrites = 0;
HANDLE s_BeatThread = nullptr;
HANDLE s_BeatStop   = nullptr;

void WriteNotesFile();   // 第七十一轮: 心跳线程要用, 定义在本文件后半段

// 第两百一十八轮: 退出期诊断模式(见 P2dsCrash.hpp 的 SetPinMode). 钉住之后模块不会真的卸载,
// Shutdown() 因此可以故意保留三层处理器, 去抓"插件卸载之后"的崩溃.
bool s_Pin = false;

bool LastRunWasClean() {
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\box.txt", s_Dir);
    FILE* f = nullptr;
    if (fopen_s(&f, path, "rb") != 0 || !f) return true;    // 没有旧文件 = 第一次跑
    long size = 0;
    if (fseek(f, 0, SEEK_END) == 0) size = ftell(f);
    if (size <= 0) { fclose(f); return true; }
    const long start = (size > 4096) ? (size - 4096) : 0;
    fseek(f, start, SEEK_SET);
    char buf[4097] = {0};
    const size_t got = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[got] = 0;
    return strstr(buf, "disarmed") != nullptr;
}

DWORD WINAPI BeatProc(LPVOID) {
    SetThreadTag("heartbeat");
    while (WaitForSingleObject(s_BeatStop, 10000) == WAIT_TIMEOUT) {
        InterlockedIncrement(&s_BeatWrites);
        Mark("heartbeat #%d uptime=%.1fs notes=%d veh=%d rearm=%d",
             (int)s_BeatWrites, (double)GetTickCount64() / 1000.0,
             (int)s_NoteWrites, (int)s_VehHits, (int)s_RearmCount);
        WriteNotesFile();
    }
    return 0;
}

void BeatStart() {
    if (s_BeatThread) return;
    s_BeatStop = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    if (!s_BeatStop) return;
    s_BeatThread = CreateThread(nullptr, 0, &BeatProc, nullptr, 0, nullptr);
}

void BeatStopIt() {
    if (s_BeatStop) SetEvent(s_BeatStop);
    if (s_BeatThread) {
        WaitForSingleObject(s_BeatThread, 2000);
        CloseHandle(s_BeatThread);
        s_BeatThread = nullptr;
    }
    if (s_BeatStop) {
        CloseHandle(s_BeatStop);
        s_BeatStop = nullptr;
    }
}

LPTOP_LEVEL_EXCEPTION_FILTER s_PrevFilter = nullptr;
PVOID                        s_VehHandle = nullptr;
std::terminate_handler       s_PrevTerminate = nullptr;

// 每条线程自己的身份与当前阶段: POD 的 __declspec(thread), 没有析构, DLL 卸载安全.
__declspec(thread) char t_Tag[kTagLen]     = "unknown";
__declspec(thread) char t_Stage[kStageLen] = "";

void MakeStamp(char* out, size_t cap) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    snprintf(out, cap, "%04d%02d%02d_%02d%02d%02d",
             (int)st.wYear, (int)st.wMonth, (int)st.wDay,
             (int)st.wHour, (int)st.wMinute, (int)st.wSecond);
}

// 地址 -> 模块路径 + 模块基址 + 模块内偏移(这一步取代了 SAR 那些无法符号化的绝对地址).
struct ModHit {
    bool          found;
    char          path[MAX_PATH];
    unsigned long long base;
    unsigned long long size;
    unsigned long long rva;
};

void FindModule(unsigned long long addr, ModHit& hit) {
    hit.found = false;
    hit.path[0] = 0;
    hit.base = 0;
    hit.size = 0;
    hit.rva = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32,
                                          GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) return;
    MODULEENTRY32W me;
    me.dwSize = sizeof(me);
    if (Module32FirstW(snap, &me)) {
        do {
            unsigned long long b = (unsigned long long)(uintptr_t)me.modBaseAddr;
            unsigned long long s = (unsigned long long)me.modBaseSize;
            if (addr >= b && addr < b + s) {
                WideCharToMultiByte(CP_ACP, 0, me.szExePath, -1, hit.path, MAX_PATH, nullptr, nullptr);
                hit.base = b;
                hit.size = s;
                hit.rva  = addr - b;
                hit.found = true;
                break;
            }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
}

void WriteAddressLine(FILE* f, const char* prefix, unsigned long long addr) {
    ModHit hit;
    FindModule(addr, hit);
    if (hit.found) {
        fprintf(f, "%s%p  %s+0x%llx\n", prefix, (void*)(uintptr_t)addr, hit.path, hit.rva);
    } else {
        fprintf(f, "%s%p  <no module>\n", prefix, (void*)(uintptr_t)addr);
    }
}

const char* CodeName(DWORD code) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:      return "ACCESS_VIOLATION (非法读写/执行)";
    case EXCEPTION_STACK_OVERFLOW:        return "STACK_OVERFLOW (栈溢出)";
    case EXCEPTION_ILLEGAL_INSTRUCTION:   return "ILLEGAL_INSTRUCTION (非法指令)";
    case EXCEPTION_INT_DIVIDE_BY_ZERO:    return "INT_DIVIDE_BY_ZERO (整数除零)";
    case EXCEPTION_PRIV_INSTRUCTION:      return "PRIV_INSTRUCTION (特权指令)";
    case EXCEPTION_IN_PAGE_ERROR:         return "IN_PAGE_ERROR (分页错误)";
    case 0xC0000374:                      return "HEAP_CORRUPTION (堆破坏)";
    case 0xC0000409:                      return "STACK_BUFFER_OVERRUN / FAST_FAIL (快速失败)";
    default:                              return "";
    }
}

// 只对这些码做第一次机会记录: 别把引擎里正常用 SEH 探针的地方当崩溃.
bool IsFatalCode(DWORD code) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:
    case EXCEPTION_STACK_OVERFLOW:
    case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case EXCEPTION_PRIV_INSTRUCTION:
    case EXCEPTION_IN_PAGE_ERROR:
    case 0xC0000374:
    case 0xC0000409:
        return true;
    default:
        return false;
    }
}

// C++ runtime 的 std::bad_alloc / 纯虚调用等常被映射成这两个, 一并认.
// 第两百一十八轮(玩家 m08532「以免崩溃时无法定位」): 堆破坏 0xC0000374 也留 minidump ——
// 这类崩溃只写文本报告时, 事后只能靠面包屑猜, 而它正是本项目历史上最常见的一种.
bool IsDumpWorthy(DWORD code) {
    return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_STACK_OVERFLOW ||
           code == 0xC0000374 || code == 0xC0000409;
}

// 同一异常码只在第一次机会里写一份报告(避免一个循环里刷出几百个文件).
bool MarkCodeSeen(DWORD code) {
    LONG want = (LONG)(code ? code : 1u);
    for (int i = 0; i < kCodeSlots; ++i) {
        LONG cur = s_Seen[i];
        if (cur == want) return false;
        if (cur == 0) {
            if (InterlockedCompareExchange(&s_Seen[i], want, 0) == 0) return true;
            if (s_Seen[i] == want) return false;
        }
    }
    return false;
}

void WriteModulesSection(FILE* f) {
    static const char* want[] = {
        "p2ds.dll", "sar.dll", "client.dll", "server.dll", "engine.dll",
        "vguimatsurface.dll", "shaderapidx9.dll", "materialsystem.dll", "vgui2.dll"
    };
    const int n = (int)(sizeof(want) / sizeof(want[0]));
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32,
                                          GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) return;
    fprintf(f, "\nmodules\n");
    MODULEENTRY32W me;
    me.dwSize = sizeof(me);
    if (Module32FirstW(snap, &me)) {
        do {
            char path[MAX_PATH];
            if (WideCharToMultiByte(CP_ACP, 0, me.szExePath, -1, path, MAX_PATH,
                                    nullptr, nullptr) <= 0) continue;
            const char* base = strrchr(path, '\\');
            base = base ? base + 1 : path;
            for (int i = 0; i < n; ++i) {
                if (_stricmp(base, want[i]) == 0) {
                    fprintf(f, "  %-20s base=%p size=0x%08x\n", base,
                            (void*)(uintptr_t)me.modBaseAddr, (unsigned)me.modBaseSize);
                    break;
                }
            }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
}

void WriteReport(EXCEPTION_POINTERS* ep, const char* path, const char* kind) {
    FILE* f = nullptr;
    if (fopen_s(&f, path, "wb") != 0 || !f) return;

    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(f, "P2DS crash report\n");
    fprintf(f, "kind      : %s\n", kind ? kind : "?");
    fprintf(f, "time      : %04d-%02d-%02d %02d:%02d:%02d\n",
            (int)st.wYear, (int)st.wMonth, (int)st.wDay,
            (int)st.wHour, (int)st.wMinute, (int)st.wSecond);
    fprintf(f, "pid       : %d\n", (int)GetCurrentProcessId());
    fprintf(f, "tid       : %d  (thread tag: %s)\n", (int)GetCurrentThreadId(), t_Tag);
    fprintf(f, "stage     : %s\n", t_Stage[0] ? t_Stage : "(none)");
    fprintf(f, "uptime    : %.1f s\n", (double)GetTickCount64() / 1000.0);
    fprintf(f, "handlers  : veh=%p uef=%p veh-hits=%d rearm=%d\n",
            s_VehHandle, (void*)s_PrevFilter, (int)s_VehHits, (int)s_RearmCount);

    if (ep && ep->ExceptionRecord) {
        EXCEPTION_RECORD* er = ep->ExceptionRecord;
        fprintf(f, "\nexception\n  code    : 0x%08lx  %s\n", (unsigned long)er->ExceptionCode,
                CodeName(er->ExceptionCode));
        fprintf(f, "  flags   : 0x%08lx%s\n", (unsigned long)er->ExceptionFlags,
                (er->ExceptionFlags & EXCEPTION_NONCONTINUABLE) ? "  (NONCONTINUABLE)" : "");
        WriteAddressLine(f, "  address : ", (unsigned long long)(uintptr_t)er->ExceptionAddress);
        if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2) {
            const char* what = (er->ExceptionInformation[0] == 0) ? "read" :
                               (er->ExceptionInformation[0] == 1) ? "write  " : "execute";
            fprintf(f, "  access  : %s at %p\n", what,
                    (void*)(uintptr_t)er->ExceptionInformation[1]);
        }
        if (er->NumberParameters > 0) {
            fprintf(f, "  params  :");
            for (DWORD i = 0; i < er->NumberParameters && i < 8; ++i) {
                fprintf(f, " 0x%llx", (unsigned long long)er->ExceptionInformation[i]);
            }
            fprintf(f, "\n");
        }
    } else {
        fprintf(f, "\n(no exception record)\n");
    }

    fprintf(f, "\nstack (faulting thread, symbol-less: module+rva; pdb = p2ds.pdb)\n");
    void* frames[kFrameCount];
    USHORT got = CaptureStackBackTrace(0, kFrameCount, frames, nullptr);
    for (USHORT i = 0; i < got; ++i) {
        char prefix[16];
        snprintf(prefix, sizeof(prefix), "  #%02d ", (int)i);
        WriteAddressLine(f, prefix, (unsigned long long)(uintptr_t)frames[i]);
    }

    fprintf(f, "\nbreadcrumbs (oldest first, %d slots)\n", kNoteCount);
    LONG writes = s_NoteWrites;
    int  count  = (writes < kNoteCount) ? (int)writes : kNoteCount;
    int  start  = (writes < kNoteCount) ? 0 : (int)(writes % kNoteCount);
    for (int i = 0; i < count; ++i) {
        int idx = (start + i) % kNoteCount;
        if (s_Note[idx][0]) fprintf(f, "  %s\n", s_Note[idx]);
    }

    WriteModulesSection(f);

    fprintf(f, "\n(end)\n");
    fclose(f);
}

bool WriteMiniDump(EXCEPTION_POINTERS* ep, const char* path) {
    HMODULE dbg = LoadLibraryA("dbghelp.dll");
    if (!dbg) return false;
    typedef BOOL (WINAPI* FnMiniDumpWriteDump)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
                                              PMINIDUMP_EXCEPTION_INFORMATION,
                                              PMINIDUMP_USER_STREAM_INFORMATION,
                                              PMINIDUMP_CALLBACK_INFORMATION);
    FnMiniDumpWriteDump fn =
        reinterpret_cast<FnMiniDumpWriteDump>(GetProcAddress(dbg, "MiniDumpWriteDump"));
    if (!fn) {
        FreeLibrary(dbg);
        return false;
    }
    HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        FreeLibrary(dbg);
        return false;
    }
    MINIDUMP_EXCEPTION_INFORMATION mei;
    mei.ThreadId          = GetCurrentThreadId();
    mei.ExceptionPointers = ep;
    mei.ClientPointers    = FALSE;
    MINIDUMP_TYPE type = (MINIDUMP_TYPE)(MiniDumpWithThreadInfo |
                                         MiniDumpWithDataSegs |
                                         MiniDumpWithUnloadedModules |
                                         MiniDumpWithIndirectlyReferencedMemory);
    BOOL ok = fn(GetCurrentProcess(), GetCurrentProcessId(), file, type,
                 ep ? &mei : nullptr, nullptr, nullptr);
    CloseHandle(file);
    FreeLibrary(dbg);
    return ok != FALSE;
}

// 三种来源(第一次机会 / 未处理 / terminate)共用一条写盘路径.
void CrashCore(EXCEPTION_POINTERS* ep, const char* kind, bool wantDump) {
    if (!s_Dir[0]) return;
    // 二次崩溃(写报告时又炸)直接放过, 不递归.
    if (InterlockedExchange(&s_Writing, 1) != 0) return;
    char stamp[32];
    MakeStamp(stamp, sizeof(stamp));
    char txt[MAX_PATH];
    snprintf(txt, sizeof(txt), "%s\\crash_%s_%d_%s.txt", s_Dir, stamp,
             (int)GetCurrentProcessId(), kind);
    WriteReport(ep, txt, kind);      // 先写文本: 不依赖 dbghelp, 成功率更高
    if (wantDump) {
        char dmp[MAX_PATH];
        snprintf(dmp, sizeof(dmp), "%s\\crash_%s_%d_%s.dmp", s_Dir, stamp,
                 (int)GetCurrentProcessId(), kind);
        WriteMiniDump(ep, dmp);
    }
    InterlockedExchange(&s_Writing, 0);
}

// 第一次机会: 在 SEH / 顶层过滤器之前触发, 谁最后装过滤器都拦不住它.
LONG CALLBACK VecHandler(EXCEPTION_POINTERS* ep) {
    if (!ep || !ep->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
    EXCEPTION_RECORD* er = ep->ExceptionRecord;
    if (!IsFatalCode(er->ExceptionCode)) return EXCEPTION_CONTINUE_SEARCH;
    // 引擎里常见"读一个极低地址看指针是否有效"的 SEH 探针, 不当崩溃.
    if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2 &&
        er->ExceptionInformation[1] < 0x1000) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    InterlockedIncrement(&s_VehHits);
    if (MarkCodeSeen(er->ExceptionCode)) {
        CrashCore(ep, "first", IsDumpWorthy(er->ExceptionCode));
    }
    return EXCEPTION_CONTINUE_SEARCH;   // 绝不吞掉异常
}

// 第二道: 未处理异常(通常已经没人能救了), 这里一定要留全量证据.
LONG WINAPI CrashFilter(EXCEPTION_POINTERS* ep) {
    CrashCore(ep, "final", true);
    if (s_PrevFilter) return s_PrevFilter(ep);
    return EXCEPTION_CONTINUE_SEARCH;
}

// 第三道: C++ terminate / abort(纯虚调用、异常逃逸、std::terminate).
void TerminateHandler() {
    CrashCore(nullptr, "term", true);
    if (s_PrevTerminate) s_PrevTerminate();
    abort();
}

void WriteNotesFile() {
    if (!s_Dir[0]) return;
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\last_notes.txt", s_Dir);
    FILE* f = nullptr;
    if (fopen_s(&f, path, "wb") != 0 || !f) return;
    fprintf(f, "P2DS crash box - live breadcrumbs (%d slots, oldest first)\n", kNoteCount);
    fprintf(f, "pid %d  uptime %.1f s  write#%d\n\n",
            (int)GetCurrentProcessId(), (double)GetTickCount64() / 1000.0, (int)s_NoteWrites);
    LONG writes = s_NoteWrites;
    int  count  = (writes < kNoteCount) ? (int)writes : kNoteCount;
    int  start  = (writes < kNoteCount) ? 0 : (int)(writes % kNoteCount);
    for (int i = 0; i < count; ++i) {
        int idx = (start + i) % kNoteCount;
        if (s_Note[idx][0]) fprintf(f, "  %s\n", s_Note[idx]);
    }
    fclose(f);
}

} // namespace

void Install(const char* contentDir) {
    if (!contentDir || !contentDir[0]) return;
    if (s_Dir[0]) return;   // 已经装过
    snprintf(s_Dir, sizeof(s_Dir), "%s\\crash", contentDir);
    CreateDirectoryA(s_Dir, nullptr);

    // 第七十一轮: 上一次运行有没有走到 Unload(box.txt 末尾没有 disarmed = 没有)
    if (!LastRunWasClean()) {
        Mark("previous run ended without a clean unload (see the lines above)");
    }

    s_PrevFilter  = SetUnhandledExceptionFilter(&CrashFilter);
    s_VehHandle   = AddVectoredExceptionHandler(1, &VecHandler);   // 1 = 最先调用
    s_PrevTerminate = std::set_terminate(&TerminateHandler);

    Note("crash box armed (veh+uef+terminate): %s (prev filter %p)", s_Dir, (void*)s_PrevFilter);
    Mark("armed dir=%s prev-filter=%p prev-terminate=%p", s_Dir, (void*)s_PrevFilter,
         (void*)s_PrevTerminate);
    WriteNotesFile();
    BeatStart();
}

void SetPinMode(bool on) {
    s_Pin = on;
    if (!on) return;
    HMODULE pinned = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                           reinterpret_cast<LPCSTR>(&s_Pin), &pinned)) {
        Note("pin mode on: this DLL stays mapped after unload (restart the game to undo)");
        Mark("pin mode on: module %p pinned, crash handlers stay armed after unload", (void*)pinned);
    } else {
        Note("pin mode: GetModuleHandleExA failed (%lu) - the module is not pinned", GetLastError());
    }
}

bool PinMode() {
    return s_Pin;
}

void Shutdown() {
    BeatStopIt();
    if (s_Pin) {
        // 第两百一十八轮: 诊断模式 —— 模块被钉住, 处理器代码不会消失, 所以这里故意不收回.
        // 引擎关窗 / 写 cfg / 清 cvar 期间的崩溃才有机会被写成带模块名的报告.
        Note("crash box kept armed for exit (pin mode)");
        Mark("kept armed (pin mode): handlers stay valid because the DLL is pinned");
        return;
    }
    if (s_VehHandle) {
        RemoveVectoredExceptionHandler(s_VehHandle);
        s_VehHandle = nullptr;
    }
    if (s_PrevTerminate) {
        std::set_terminate(s_PrevTerminate);
        s_PrevTerminate = nullptr;
    }
    if (s_PrevFilter) SetUnhandledExceptionFilter(s_PrevFilter);
    s_PrevFilter = nullptr;
    Note("crash box disarmed");
    Mark("disarmed");
}

bool Rearm() {
    if (!s_Dir[0] || !s_PrevFilter) return false;
    LPTOP_LEVEL_EXCEPTION_FILTER prev = SetUnhandledExceptionFilter(&CrashFilter);
    if (prev && prev != &CrashFilter) {
        // 有别人(SAR 之类)在之后装了自己的过滤器, 把它记下来继续链回, 我们重新占最顶层.
        s_PrevFilter = prev;
        InterlockedIncrement(&s_RearmCount);
        Note("crash box re-armed (later handler %p had taken over)", (void*)prev);
        Mark("rearm: took back the top-level filter from %p", (void*)prev);
        return true;
    }
    return false;
}

void SetThreadTag(const char* tag) {
    if (!tag || !tag[0]) return;
    snprintf(t_Tag, sizeof(t_Tag), "%s", tag);
}

void SetStage(const char* fmt, ...) {
    if (!fmt) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t_Stage, sizeof(t_Stage), fmt, ap);
    va_end(ap);
}

void Note(const char* fmt, ...) {
    if (!fmt) return;
    char msg[150];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    char line[kNoteLen];
    snprintf(line, sizeof(line), "[%8.3f] t%-5d %-9s %s",
             (double)GetTickCount64() / 1000.0, (int)GetCurrentThreadId(), t_Tag, msg);
    AcquireSRWLockExclusive(&s_Lock);
    LONG idx = s_NoteWrites % kNoteCount;
    snprintf(s_Note[idx], kNoteLen, "%s", line);
    InterlockedIncrement(&s_NoteWrites);
    ReleaseSRWLockExclusive(&s_Lock);

    // 顺带把面包屑落一份盘: 万一进程是被别人 TerminateProcess 掉的(根本轮不到
    // 异常过滤器), 现场也不会全丢. 节流: 最多每秒写一次.
    DWORD now  = (DWORD)GetTickCount64();
    LONG  last = s_LastFlush;
    if ((LONG)(now - (DWORD)last) >= 1000) {
        if (InterlockedCompareExchange(&s_LastFlush, (LONG)now, last) == last) {
            WriteNotesFile();
        }
    }
}

void Mark(const char* fmt, ...) {
    if (!fmt || !s_Dir[0]) return;
    char msg[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\box.txt", s_Dir);
    FILE* f = nullptr;
    if (fopen_s(&f, path, "ab") != 0 || !f) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d.%03d [%8.3f] t%-5d %-9s %s\n",
            (int)st.wYear, (int)st.wMonth, (int)st.wDay,
            (int)st.wHour, (int)st.wMinute, (int)st.wSecond, (int)st.wMilliseconds,
            (double)GetTickCount64() / 1000.0, (int)GetCurrentThreadId(), t_Tag, msg);
    fclose(f);
}

// 手动快照: 不崩溃也能把当前现场(线程/阶段/面包屑/模块/栈)写下来, 用来验证管道.
void Snapshot(const char* why) {
    Note("manual snapshot: %s", why ? why : "?");
    Mark("manual snapshot: %s", why ? why : "?");
    CrashCore(nullptr, "manual", true);
}

const char* ThreadTag() { return t_Tag; }

const char* Dir() { return s_Dir; }

} // namespace p2dscrash
