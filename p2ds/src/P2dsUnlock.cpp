// ============================================================================
// P2dsUnlock.cpp -- 第七十二轮(2026-11-15): 解除引擎的 maxplayers 人数上限
//
// 做法参考 Portal 2: Multiplayer Mod 的服务器插件(p2mm):
//   1) server.dll  GetPlayerLimits 里的 "add eax, 2" 改成 "add eax, <target-1>"
//   2) engine.dll  一处 "test eax,eax / js" 换成 "强制 eax = <target>"
//   另外引擎还要 -allowspectators 参数才肯给出这些名额, 这里只做检查并提示
//   (启动参数在 p2ds.vcxproj 的生成后事件里已经加上).
//
// 第百一十五轮(2026-11-22 玩家要求): 这个功能降级成**开发者手动开关**, 并且插件不再碰 maxplayers.
//   1. 不写进 settings.cfg(不持久化), 每次启动都是关的;
//   2. 默认关 —— 进任何地图都一个字节都不碰;
//   3. 两条字节补丁只负责把引擎/server 的"人数上限"抬到 33(引擎玩家数组本来就是 0..32),
//      **不写 maxclients 字段**: 服务器是怎么开的(maxplayers 多少)就一直是多少.
//   开发者想用时在控制台敲 p2ds_unlockplayers 1, 退出前敲 0 逐字节还原.
//
// 历史: 第七十二轮加了"写 maxclients"的第 3 步(按地图写 1 / 3), 第百一十四轮把目标改成 33 并默认所有图放开;
//   第百一十五轮按玩家要求把第 3 步整段删掉, 默认改回关, 且不再持久化.
//
// 纪律: 每一步都先确认 "模块存在 / 特征码全镜像唯一命中 / 现有字节等于预期",
//       任何一项不满足就整批回滚 + 只打日志; 卸载时逐字节还原.
//       这里**不会**让插件崩溃: 扫不到就是扫不到.
// ============================================================================
#include "pch.h"

#include <windows.h>
#include <psapi.h>

#include <cstdio>
#include <cstring>
#include <cstdint>

#include "P2dsUnlock.hpp"
#include "Console.hpp"

#pragma comment(lib, "psapi.lib")

namespace p2dsunlock {

namespace {

// 第百一十四轮: 3 -> 33(引擎玩家数组就是 0..32 共 33 个槽位, 与原多人 mod p2mm 的取值一致).
// 第百一十五轮: 这个上限只在开发者手动打开时才装; 插件不写 maxplayers, 所以"槽位够"和"这一局几个人"无关.
const int kTargetUnlocked = 33;     // 打开时抬到的人数上限
const int kTargetSingle = 1;        // 关着时报告的上限(原版行为)
const int kMaxPatches = 8;
const int kMaxPatternBytes = 32;

// ---------------------------------------------------------------------------
// 一条已应用的字节补丁(用于还原)
// ---------------------------------------------------------------------------
struct PatchRec {
    unsigned char* addr;            // 被改的首字节地址
    unsigned char  original[16];    // 原始字节
    int            len;             // 字节数
    char           name[48];        // 日志用名字
};

PatchRec s_Patches[kMaxPatches];
int s_PatchCount = 0;

bool s_Enabled = false;
bool s_Installed = false;
int  s_Attempts = 0;

// 第百一十五轮: 只剩一个开关 —— 0 = 关(逐字节还原), 1 = 抬人数上限(开发者手动用).
// 不再按地图决定人数, 也不再写 maxclients: 服务器怎么开就多少人.
const int kModeOff = 0;
const int kModeOn = 1;

int  s_Mode = kModeOff;

// 当前地图名 —— 只用于日志(第百一十五轮起不再按地图决定人数)
char s_CurMap[128] = "(none)";

// ---------------------------------------------------------------------------
// 特征码: "83 C0 02 89 01" 这样的文本, "??" / "?" 表示任意字节
// ---------------------------------------------------------------------------
struct PatternByte {
    unsigned char value;
    bool wildcard;
};

int ParsePattern(const char* text, PatternByte* out, int cap) {
    if (!text || !out || cap <= 0) return 0;
    int n = 0;
    const char* p = text;
    while (*p && n < cap) {
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        if (p[0] == '?' ) {
            // "??" 或 "?" 都算通配
            out[n].value = 0;
            out[n].wildcard = true;
            ++n;
            ++p;
            if (*p == '?') ++p;
            continue;
        }
        int hi = -1, lo = -1;
        for (int k = 0; k < 2; ++k) {
            char c = *p;
            int v = -1;
            if (c >= '0' && c <= '9') v = c - '0';
            else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
            if (v < 0) return -1;      // 写法有误, 整条作废
            if (k == 0) hi = v; else lo = v;
            ++p;
        }
        out[n].value = (unsigned char)((hi << 4) | lo);
        out[n].wildcard = false;
        ++n;
    }
    return n;
}

bool BytesEqual(const unsigned char* p, const PatternByte* pat, int len) {
    for (int i = 0; i < len; ++i) {
        if (pat[i].wildcard) continue;
        if (p[i] != pat[i].value) return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// 模块扫描
// ---------------------------------------------------------------------------
struct ModuleRegion {
    unsigned char* base;
    size_t         size;
    bool           ok;
};

ModuleRegion GetModuleRegion(const char* dllName) {
    ModuleRegion r;
    r.base = nullptr;
    r.size = 0;
    r.ok = false;
    HMODULE h = GetModuleHandleA(dllName);
    if (!h) return r;
    MODULEINFO mi;
    memset(&mi, 0, sizeof(mi));
    if (!GetModuleInformation(GetCurrentProcess(), h, &mi, sizeof(mi))) return r;
    r.base = (unsigned char*)mi.lpBaseOfDll;
    r.size = (size_t)mi.SizeOfImage;
    r.ok = (r.base != nullptr) && (r.size > 0);
    return r;
}

// 在整个模块镜像里找特征码; *hitCount 回填命中数量(要求恰好 1 条)
unsigned char* FindPattern(const ModuleRegion& m, const PatternByte* pat, int patLen, int* hitCount) {
    if (hitCount) *hitCount = 0;
    if (!m.ok || !pat || patLen <= 0 || m.size < (size_t)patLen) return nullptr;
    unsigned char* first = nullptr;
    int hits = 0;
    const size_t last = m.size - (size_t)patLen;
    for (size_t i = 0; i <= last; ++i) {
        unsigned char* p = m.base + i;
        if (!pat[0].wildcard && p[0] != pat[0].value) continue;
        if (!BytesEqual(p, pat, patLen)) continue;
        ++hits;
        if (!first) first = p;
    }
    if (hitCount) *hitCount = hits;
    return first;
}

// ---------------------------------------------------------------------------
// 写入 / 还原
// ---------------------------------------------------------------------------
bool WriteBytes(void* dst, const unsigned char* src, size_t len) {
    if (!dst || !src || !len) return false;
    DWORD oldProtect = 0;
    if (!VirtualProtect(dst, len, PAGE_EXECUTE_READWRITE, &oldProtect)) return false;
    memcpy(dst, src, len);
    FlushInstructionCache(GetCurrentProcess(), dst, len);
    DWORD tmp = 0;
    VirtualProtect(dst, len, oldProtect, &tmp);
    return true;
}

void RestoreAll() {
    for (int i = s_PatchCount - 1; i >= 0; --i) {
        PatchRec* r = &s_Patches[i];
        if (!r->addr || r->len <= 0) continue;
        WriteBytes(r->addr, r->original, (size_t)r->len);
        ConsoleMsg("P2DS: unlock: restored %s (%d bytes)\n", r->name, r->len);
        r->addr = nullptr;
        r->len = 0;
    }
    s_PatchCount = 0;
}

// 改字节: 期望当前字节等于 expect, 改成 want. 已经等于 want 视为"早就是目标状态".
bool PatchBytes(const char* moduleName, const char* name, const char* expectText, const char* wantText) {
    PatternByte expectPat[kMaxPatternBytes];
    PatternByte wantPat[kMaxPatternBytes];
    int expectLen = ParsePattern(expectText, expectPat, kMaxPatternBytes);
    int wantLen = ParsePattern(wantText, wantPat, kMaxPatternBytes);
    if (expectLen <= 0 || wantLen <= 0 || expectLen != wantLen) {
        ConsoleMsg("P2DS: unlock: WARNING: bad pattern for %s, skipped\n", name);
        return false;
    }
    ModuleRegion m = GetModuleRegion(moduleName);
    if (!m.ok) {
        ConsoleMsg("P2DS: unlock: %s not loaded yet, skipped\n", moduleName);
        return false;
    }
    int hits = 0;
    unsigned char* hit = FindPattern(m, expectPat, expectLen, &hits);
    if (!hit) {
        // 也许已经改过了(例如另一个插件先动过手): 按目标字节再找一次
        int wantHits = 0;
        unsigned char* already = FindPattern(m, wantPat, wantLen, &wantHits);
        if (already && wantHits == 1) {
            ConsoleMsg("P2DS: unlock: %s already patched, nothing to do\n", name);
            return true;
        }
        ConsoleMsg("P2DS: unlock: WARNING: signature not found for %s (%d hits), skipped\n", name, hits);
        return false;
    }
    if (hits != 1) {
        ConsoleMsg("P2DS: unlock: WARNING: signature for %s matched %d places, skipped\n", name, hits);
        return false;
    }
    if (s_PatchCount >= kMaxPatches) {
        ConsoleMsg("P2DS: unlock: WARNING: patch table full, skipped %s\n", name);
        return false;
    }
    unsigned char want[kMaxPatternBytes];
    for (int i = 0; i < wantLen; ++i) {
        want[i] = wantPat[i].wildcard ? hit[i] : wantPat[i].value;
    }
    if (memcmp(hit, want, (size_t)wantLen) == 0) {
        // 当前字节已经就是目标状态(例如目标人数正好等于原版值), 什么都不用改
        ConsoleMsg("P2DS: unlock: %s already in the target state, nothing to do\n", name);
        return true;
    }
    PatchRec* rec = &s_Patches[s_PatchCount];
    rec->addr = hit;
    rec->len = wantLen;
    memcpy(rec->original, hit, (size_t)wantLen);
    snprintf(rec->name, sizeof(rec->name), "%s", name);
    if (!WriteBytes(hit, want, (size_t)wantLen)) {
        ConsoleMsg("P2DS: unlock: WARNING: cannot write %s (VirtualProtect failed)\n", name);
        rec->addr = nullptr;
        rec->len = 0;
        return false;
    }
    ++s_PatchCount;
    ConsoleMsg("P2DS: unlock: patched %s at %p (%d bytes)\n", name, (void*)hit, wantLen);
    return true;
}

// 启动命令行里有没有某个开关(不区分大小写); 命令行只读一次, 缓存起来
bool HasSwitch(const char* sw) {
    if (!sw || !sw[0]) return false;
    static char lower[4096];
    static bool filled = false;
    if (!filled) {
        lower[0] = 0;
        const char* p = GetCommandLineA();
        if (p) {
            size_t n = strlen(p);
            if (n >= sizeof(lower)) n = sizeof(lower) - 1;
            for (size_t i = 0; i < n; ++i) {
                char c = p[i];
                lower[i] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
            }
            lower[n] = 0;
        }
        filled = true;
    }
    return strstr(lower, sw) != nullptr;
}

} // namespace

// ---------------------------------------------------------------------------
// 第百一十五轮: 只剩 off / on 两个模式, 名字只用于日志
// ---------------------------------------------------------------------------
namespace {

const char* ModeName(int mode) {
    return (mode <= kModeOff) ? "off" : "on";
}

} // namespace

int Mode() {
    return s_Mode;
}

void Configure(int mode) {
    if (mode < kModeOff) mode = kModeOff;
    if (mode > kModeOn) mode = kModeOn;
    s_Mode = mode;
    s_Enabled = (mode != kModeOff);
    if (!s_Enabled && s_Installed) {
        RestoreAll();
        s_Installed = false;
        ConsoleMsg("P2DS: unlock: switched off -> every patched byte restored\n");
    }
}

bool Enabled() {
    return s_Enabled;
}

bool Installed() {
    return s_Installed;
}

int TargetPlayers() {
    return s_Enabled ? kTargetUnlocked : kTargetSingle;
}

bool InstallIfNeeded() {
    if (!s_Enabled) return false;
    if (s_Installed) return true;
    ++s_Attempts;
    ConsoleMsg("P2DS: unlock: attempt #%d (mode %s, cap %d players; maxclients is not written)\n",
               s_Attempts, ModeName(s_Mode), kTargetUnlocked);

    // 引擎只在启动命令行里有 -allowspectators 时才肯放出这些名额
    if (!HasSwitch("-allowspectators")) {
        ConsoleMsg("P2DS: unlock: WARNING: -allowspectators is not on the command line, the engine may cap players back down\n");
    }
    bool ok = true;
    // 两条字节补丁只负责把"人数上限"抬到 kTargetUnlocked(=33); 真正的 maxclients 由服务器/map 决定, 插件不写:
    //   server 的 "add eax, imm": 原版 imm = 2 对应 2 人 -> imm = target - 1
    //   engine 的 "add al, imm":  原版 p2mm 用 0x21 对应 33 人 -> imm = target
    char wantServer[32];
    char wantClamp[32];
    snprintf(wantServer, sizeof(wantServer), "83 C0 %02X 89 01", (unsigned)((kTargetUnlocked - 1) & 0xFF));
    snprintf(wantClamp, sizeof(wantClamp), "31 C0 04 %02X 8B 17", (unsigned)(kTargetUnlocked & 0xFF));
    // 1) server.dll: GetPlayerLimits 返回上限的地方 "add eax, 2" -> "add eax, target-1"
    if (!PatchBytes("server.dll", "server:GetPlayerLimits+2", "83 C0 02 89 01", wantServer)) ok = false;
    // 2) engine.dll: 把人数再压回去的比较 "test eax,eax / js" 换成 "xor eax,eax / add al,target"
    if (!PatchBytes("engine.dll", "engine:maxplayers clamp", "85 C0 78 13 8B 17", wantClamp)) ok = false;

    if (!ok) {
        RestoreAll();
        s_Installed = false;
        ConsoleMsg("P2DS: unlock: not applied this time (rolled back), will retry on the next map load\n");
        return false;
    }

    s_Installed = true;
    ConsoleMsg("P2DS: unlock: player cap raised to %d (mode %s); maxplayers stays whatever the server/map set\n",
               kTargetUnlocked, ModeName(s_Mode));
    return true;
}

void OnLevelInit(const char* mapName) {
    snprintf(s_CurMap, sizeof(s_CurMap), "%s", mapName ? mapName : "(null)");
    // 第百一十五轮: 开关关着就一个字节都不碰 —— maxplayers 是多少, 这张图就是多少
    if (!s_Enabled) return;
    ConsoleMsg("P2DS: unlock: map \"%s\" -> re-checking the player caps (maxclients is not touched)\n", s_CurMap);
    InstallIfNeeded();
}

void OnLevelShutdown() {
    // 回菜单只记下"地图未知": 补丁留在进程里(开发者没关就一直是抬过上限的状态), 一个字段都不写
    if (!s_Installed) return;
    snprintf(s_CurMap, sizeof(s_CurMap), "(no map)");
}

void Tick() {
    // 第百一十五轮: 空实现 —— 插件不再每帧校准 maxclients(服务器/map 开多少人就是多少人)
}

void Shutdown() {
    RestoreAll();
    if (s_Installed) ConsoleMsg("P2DS: unlock: all patches reverted\n");
    s_Installed = false;
    s_Attempts = 0;
}

} // namespace p2dsunlock
