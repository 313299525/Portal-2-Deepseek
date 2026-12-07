// ============================================================================
// P2dsHeap.cpp -- 第百九十四轮(2026-12-03): 堆体检(定位 0xc0000374 的写者)
//
// 现场(p2ds_content\crash\crash_20261203_212123_3772_first.txt, 玩家 m02955):
//   异常 0xc0000374 HEAP_CORRUPTION, 报在 sar.dll 的堆操作里; 我们的三帧只是黑匣子
//   自己在 VEH 里 CaptureStackBackTrace. 也就是说写者早就写过界了, 只是没人当场看见.
//
// 所以这里做两件事:
//   ① CheckStage 在"回复消费完 / 截图存盘后 / 进图后 / 执行命令后 / 绘制帧尾"各校验一次
//      整个进程堆(HeapValidate + GetProcessHeap), 第一次 FALSE 就把阶段写进面包屑.
//      限频 2 秒: 翻堆是 O(堆块数), 每帧都做会把帧率吃掉.
//   ② CheckBlock 在我们自己的大缓冲(body / resp / toolResult)free 之前定点校验那一块,
//      便宜且能指名"哪个缓冲被写坏了".
//
// 纪律: 体检只是观测, 不改任何数据; 失败后立即停止继续翻堆(否则真现场被后续操作冲掉).
// ============================================================================
#include "pch.h"

#include <windows.h>

#include <cstdio>
#include <cstring>

#include "P2dsHeap.hpp"
#include "P2dsCrash.hpp"
#include "Console.hpp"

namespace p2dsheap {

namespace {

// 第两百零二轮(玩家 m05219): 改成**默认开** —— 崩溃不知道哪一次来, 不能等出事再开;
// 等问题彻底解决再关(p2ds_heapcheck 0 当场关, 不落盘).
bool           s_On       = true;
bool           s_Reported = false;   // 已经报过: 之后不再翻堆, 也不再刷日志
ULONGLONG      s_LastFull = 0;
const ULONGLONG kFullIntervalMs = 2000;
char           s_LastOk[64] = "start";   // 最近一次体检通过的阶段(报错时一起打出来)
char           s_LastBadBlock[32] = {0}; // 上一块报过毛病的缓冲(同一块只报一次, 不刷屏)
char           s_Alert[512] = {0};   // 待显示的结论(中文, 由绘制帧取走后塞进聊天卡片)

bool ValidateHeap() {
    __try {
        return HeapValidate(GetProcessHeap(), 0, nullptr) != FALSE;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool ValidateBlock(void* block) {
    __try {
        return HeapValidate(GetProcessHeap(), 0, block) != FALSE;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// 第两百零三轮之二(玩家 m05449「控制台信息那么多 我压根没空看也看不见」):
// 堆坏了要给玩家一个固定位置、双击就能看的文件. 只写小文本, 不碰 dbghelp ——
// 堆已经坏了, 越少分配越好. 位置固定(crash\heap_last.txt), 每次覆盖, 找起来不用挑时间戳.
void WriteHeapReport(const char* stage, bool selfTest) {
    const char* dir = p2dscrash::Dir();
    if (!dir || !dir[0]) return;
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\%s", dir, selfTest ? "heap_test.txt" : "heap_last.txt");
    FILE* f = nullptr;
    if (fopen_s(&f, path, "wb") != 0 || !f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(f, "\xEF\xBB\xBF");
    if (selfTest) {
        fprintf(f, "p2ds 堆体检**自检**(p2ds_heapcheck 2) —— 这不是真的损坏, 只是让你看看提示长什么样\n");
    } else {
        fprintf(f, "p2ds 堆损坏报告 —— 玩家不用做任何事, 把这个文件发回给作者即可\n");
    }
    fprintf(f, "时间: %04u-%02u-%02u %02u:%02u:%02u\n",
            (unsigned)t.wYear, (unsigned)t.wMonth, (unsigned)t.wDay,
            (unsigned)t.wHour, (unsigned)t.wMinute, (unsigned)t.wSecond);
    fprintf(f, "检测阶段(B): %s\n上一次通过(A): %s\n线程: %s\n",
            stage ? stage : "?", s_LastOk, p2dscrash::ThreadTag());
    fprintf(f, "含义: 堆在被读的那一刻已经坏了; 写坏它的是更早的某段代码, 落在 A 与 B 之间.\n");
    fprintf(f, "      崩溃时栈顶那几帧不是写者 —— 那只是下一次堆操作发现坏块的位置.\n");
    fprintf(f, "还要什么: 如果随后真的崩了, crash 目录里会自动多出 crash_<时间>_<pid>_*.txt 与同名 .dmp,\n");
    fprintf(f, "          把时间最新的那一份一起发回; 没有也没关系.\n");
    fclose(f);
    ConsoleMsg("P2DS: heap check: wrote %s\n", path);
}

// fatal=true: 整个堆坏了 —— 记进黑匣子并停手; fatal=false: 只是这一块看着不对,
// 记一行就够(CRT 若换了私有堆, HeapValidate 会不认这块, 那种情况不该停掉整轮体检).
void Report(const char* stage, const char* block, bool fatal) {
    if (fatal) {
        if (s_Reported) return;
        s_Reported = true;
        ConsoleMsg("P2DS: HEAP CORRUPTED - detected at stage '%s'; last good stage: %s; thread %s\n",
                   stage ? stage : "?", s_LastOk, p2dscrash::ThreadTag());
        ConsoleMsg("P2DS: heap check: send that line back - the corruption was written between "
                   "'%s' and '%s'\n", s_LastOk, stage ? stage : "?");
        WriteHeapReport(stage, false);
        p2dscrash::Mark("HEAP CORRUPTED at stage %s (last ok %s), report written",
                        stage ? stage : "?", s_LastOk);
        p2dscrash::Note("HEAP CORRUPTED: stage=%s last_ok=%s", stage ? stage : "?", s_LastOk);
        p2dscrash::SetStage("heap corrupted (stage %s)", stage ? stage : "?");
        // 玩家不看控制台: 这句会由绘制帧塞进聊天卡片(也是 heap_last.txt 的指路牌)
        snprintf(s_Alert, sizeof(s_Alert),
                 "堆体检发现堆已损坏(阶段 %s)。已写入 p2ds_content\\crash\\heap_last.txt —— "
                 "把这个文件发给我就行, 控制台不用看。",
                 stage ? stage : "?");
        return;
    }
    if (block && s_LastBadBlock[0] && strcmp(block, s_LastBadBlock) == 0) return;
    if (block) snprintf(s_LastBadBlock, sizeof(s_LastBadBlock), "%s", block);
    ConsoleMsg("P2DS: HEAP CORRUPTED - block '%s' is invalid; last good stage: %s; thread %s\n",
               block ? block : "?", s_LastOk, p2dscrash::ThreadTag());
}

} // namespace

void SetEnabled(bool on) {
    if (s_On == on) return;
    s_On = on;
    s_LastFull = 0;
    s_Reported = false;
    ConsoleMsg("P2DS: heap check %s\n",
               on ? "on - the process heap is validated at stage boundaries (at most once per 2 s); "
                    "p2ds_heapcheck 0 turns it off"
                  : "off - no heap validation (p2ds_heapcheck 1 to turn it back on)");
}

bool Enabled() { return s_On; }

// force=true: 这一次不受 2 秒限频(稀有事件用, 见 CheckStageNow 的说明)
static bool DoCheck(const char* stage, bool force) {
    if (!s_On) return true;
    if (s_Reported) return false;
    const ULONGLONG now = GetTickCount64();
    if (!force && s_LastFull != 0 && (now - s_LastFull) < kFullIntervalMs) return true;
    s_LastFull = now;
    if (!ValidateHeap()) {
        Report(stage, nullptr, true);
        return false;
    }
    if (stage && stage[0]) snprintf(s_LastOk, sizeof(s_LastOk), "%s", stage);
    return true;
}

bool CheckStage(const char* stage) { return DoCheck(stage, false); }

bool CheckStageNow(const char* stage) { return DoCheck(stage, true); }

bool CheckBlock(void* block, const char* what) {
    if (!s_On || !block) return true;
    if (s_Reported) return false;
    if (!ValidateBlock(block)) {
        Report(what ? what : "block", what ? what : "block", false);
        return false;
    }
    return true;
}

// 第两百零三轮之二: 自检(p2ds_heapcheck 2) —— 玩家想看提示长什么样, 不用真的把堆弄坏.
void SelfTest() {
    ConsoleMsg("P2DS: heap check self test - the alert should show up in the chat card now\n");
    WriteHeapReport("self test", true);
    snprintf(s_Alert, sizeof(s_Alert),
             "[自检] 堆体检提示长这样。真损坏时会写 p2ds_content\\crash\\heap_last.txt, "
             "把这个文件发给我就行, 控制台不用看。");
}

// 第两百零三轮之二: 绘制帧每帧问一次, 取走就清空(只显示一次).
bool TakeAlert(char* out, int cap) {
    if (!out || cap <= 0 || !s_Alert[0]) return false;
    snprintf(out, static_cast<size_t>(cap), "%s", s_Alert);
    s_Alert[0] = 0;
    return true;
}

} // namespace p2dsheap
