// ============================================================================
// P2dsGel.cpp -- 第百八十六轮(2026-12-02): 让"这张图能不能喷凝胶"变成玩家自己的选择
//
// 玩家口述(m00296): "加一条指令 这条指令专门让地图可以喷涂凝胶 来源不用我们管 这是玩家自己
//   解决的 我们的工作就是把玩家的选择放宽".
//
// 引擎那道总闸(源码 portal2_src\engine\cmodel.cpp:296-313 CM_RegisterPaintMap):
//   g_PaintManager.m_bShouldRegister = (地图实体串里出现 "paintinmap" 且该键的值里第二个字符是 '1');
//   false 时 MaterialSystem_RegisterPaintSurfaces 给材质系统传 NULL(engine\gl_matsysiface.cpp:603),
//   材质系统因此不分配 paint 缓冲(materialsystem\cmatlightmaps.cpp:414 的 IsEnabled 挡住),
//   ShootPaintSphere / TracePaintSphere 首行就返回(engine\paint.cpp:1523 / :1586).
//
// 做法: 不去找那个 bool 的地址(跨版本会漂), 只改**写它的那两条机器码**要写进去的值:
//   ① 无键路径 0x15c80a: `mov [bool],cl` 之前的 `32 C9 (xor cl,cl)` -> `B1 01 (mov cl,1)`
//   ② 有键路径 0x15c7f8: `0F 94 C3 (sete bl)` -> `B3 01 90 (mov bl,1; nop)`
//   两条都不改指令长度、不动栈、不加跳转/可执行内存, 所以不需要重定位.
//   生效时机: 下一次进图(CM_LoadMap 里跑这个函数), 当前地图要重进.
//
// 纪律(与 P2dsUnlock.cpp 相同): 按特征码定位; 每个偏移都逐字节核对; 任何一处不符就一个字节
//   都不写, 只打日志; 关掉/卸载时逐字节还原. 引擎换 build 后扫不到 = 什么都不做.
// ============================================================================
#include "pch.h"

#include <windows.h>
#include <psapi.h>

#include <cstdio>
#include <cstring>
#include <cstdint>

#include "P2dsGel.hpp"
#include "Console.hpp"

#pragma comment(lib, "psapi.lib")

namespace p2dsgel {

namespace {

const char kTargetModule[] = "engine.dll";
const int kMaxApplied = 4;

// 0x15c7b6 那条 `push "paintinmap"` 之后的固定偏移(对上 2026-09-30 的 engine.dll; 每条都核对).
const int kOffXorCl    = 0x0E;   // 32 C9           xor cl,cl        <- 无键路径要写进去的值
const int kOffCmpChar  = 0x3C;   // 80 78 01 31     cmp byte[eax+1],'1'
const int kOffSete     = 0x42;   // 0F 94 C3        sete bl          <- 有键路径要写进去的值
const int kOffStoreA   = 0x4A;   // 88 1D <bool>    mov [bool],bl
const int kOffStoreB   = 0x54;   // 88 0D <bool>    mov [bool],cl
const int kOffEpilogue = 0x5A;   // 5E 5D C3        pop esi; pop ebp; ret
const int kWindowBytes = 0x60;   // 需要能读到的最大偏移 + 余量

const unsigned char kWantXorCl[2] = { 0xB1, 0x01 };            // mov cl,1
const unsigned char kWantSete[3]  = { 0xB3, 0x01, 0x90 };      // mov bl,1; nop

// ---------------------------------------------------------------------------
// 模块范围
// ---------------------------------------------------------------------------
struct ModuleRegion {
    unsigned char* base;
    size_t         size;
    bool           ok;
};

ModuleRegion GetModuleRegion(const char* name) {
    ModuleRegion r;
    r.base = nullptr;
    r.size = 0;
    r.ok = false;
    HMODULE h = GetModuleHandleA(name);
    if (!h) return r;
    MODULEINFO mi;
    memset(&mi, 0, sizeof(mi));
    if (!GetModuleInformation(GetCurrentProcess(), h, &mi, sizeof(mi))) return r;
    r.base = (unsigned char*)mi.lpBaseOfDll;
    r.size = (size_t)mi.SizeOfImage;
    r.ok = (r.base != nullptr) && (r.size > 0);
    return r;
}

bool BytesAre(const unsigned char* p, const unsigned char* want, int len) {
    return p != nullptr && want != nullptr && len > 0 && memcmp(p, want, (size_t)len) == 0;
}

// ---------------------------------------------------------------------------
// 已应用的补丁(用于还原)
// ---------------------------------------------------------------------------
struct Applied {
    unsigned char* addr;
    unsigned char  original[8];
    int            len;
    char           name[48];
};

Applied s_Applied[kMaxApplied];
int s_AppliedCount = 0;

// ---------------------------------------------------------------------------
// 定位到的两处站点
// ---------------------------------------------------------------------------
struct Site {
    unsigned char* push;      // `push "paintinmap"`
    unsigned char* xorCl;     // 无键路径要写进去的值
    unsigned char* sete;      // 有键路径要写进去的值
    unsigned char* flag;      // g_PaintManager.m_bShouldRegister
    bool           ok;
};

Site s_Site = { nullptr, nullptr, nullptr, nullptr, false };

bool s_Enabled = false;
bool s_Installed = false;
int  s_Mode = 0;
int  s_Attempts = 0;

// 第两百二十轮之八: 读档守门. s_Suspended = "这次 map 加载先别装补丁", 与 s_Enabled(玩家意图)
// 分开 —— 玩家还开着 p2ds_gel, 只是这一刻让路给 load 命令.
bool      s_Suspended    = false;
ULONGLONG s_SuspendTick  = 0;
const ULONGLONG kSuspendLimitMs = 10000;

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
    for (int i = s_AppliedCount - 1; i >= 0; --i) {
        Applied* r = &s_Applied[i];
        if (!r->addr || r->len <= 0) continue;
        if (WriteBytes(r->addr, r->original, (size_t)r->len)) {
            ConsoleMsg("P2DS: gel: restored %s (%d bytes)\n", r->name, r->len);
        } else {
            ConsoleMsg("P2DS: gel: WARNING: cannot restore %s (VirtualProtect failed)\n", r->name);
        }
        r->addr = nullptr;
        r->len = 0;
    }
    s_AppliedCount = 0;
}

// 把 site 处的字节强制成 want; 已经是 want 就什么都不做.
bool ForceBytes(unsigned char* site, const unsigned char* want, int len, const char* name) {
    if (!site || !want || len <= 0 || len > (int)sizeof(((Applied*)0)->original)) return false;
    for (int i = 0; i < s_AppliedCount; ++i) {
        if (s_Applied[i].addr == site) return true;   // 这一处已经由我们改过
    }
    if (memcmp(site, want, (size_t)len) == 0) {
        ConsoleMsg("P2DS: gel: %s already in the target state, nothing to do\n", name);
        return true;
    }
    if (s_AppliedCount >= kMaxApplied) {
        ConsoleMsg("P2DS: gel: WARNING: patch table full, skipped %s\n", name);
        return false;
    }
    Applied* rec = &s_Applied[s_AppliedCount];
    rec->addr = site;
    rec->len = len;
    memcpy(rec->original, site, (size_t)len);
    snprintf(rec->name, sizeof(rec->name), "%s", name);
    if (!WriteBytes(site, want, (size_t)len)) {
        ConsoleMsg("P2DS: gel: WARNING: cannot write %s (VirtualProtect failed)\n", name);
        rec->addr = nullptr;
        rec->len = 0;
        return false;
    }
    ++s_AppliedCount;
    ConsoleMsg("P2DS: gel: patched %s at %p (%d bytes)\n", name, (void*)site, len);
    return true;
}

// ---------------------------------------------------------------------------
// 定位: 字面量 -> push imm32 -> 固定偏移逐字节核对
// ---------------------------------------------------------------------------
bool Discover(Site* out) {
    ModuleRegion m = GetModuleRegion(kTargetModule);
    if (!m.ok) {
        ConsoleMsg("P2DS: gel: %s not loaded\n", kTargetModule);
        return false;
    }

    // 1) 字面量 "paintinmap"(带结尾 0)必须全镜像唯一
    static const unsigned char kLiteral[] = { 'p','a','i','n','t','i','n','m','a','p', 0 };
    int hits = 0;
    unsigned char* literal = nullptr;
    for (size_t i = 0; i + sizeof(kLiteral) <= m.size; ++i) {
        if (memcmp(m.base + i, kLiteral, sizeof(kLiteral)) == 0) {
            ++hits;
            if (!literal) literal = m.base + i;
        }
    }
    if (hits != 1 || !literal) {
        ConsoleMsg("P2DS: gel: WARNING: \"paintinmap\" matched %d places, nothing is changed\n", hits);
        return false;
    }

    // 2) 引用它的一定是 `push imm32`, 而且立即数是 VA(不是 RVA) —— 这里正好验证这一点
    unsigned char needle[5];
    needle[0] = 0x68;
    uint32_t va = (uint32_t)(uintptr_t)literal;
    memcpy(needle + 1, &va, 4);
    hits = 0;
    unsigned char* push = nullptr;
    for (size_t i = 0; i + sizeof(needle) <= m.size; ++i) {
        if (memcmp(m.base + i, needle, sizeof(needle)) == 0) {
            ++hits;
            if (!push) push = m.base + i;
        }
    }
    if (hits != 1 || !push) {
        ConsoleMsg("P2DS: gel: WARNING: `push paintinmap` matched %d places, nothing is changed\n", hits);
        return false;
    }
    if ((size_t)(push - m.base) + (size_t)kWindowBytes > m.size) {
        ConsoleMsg("P2DS: gel: WARNING: paint code too close to the end of engine.dll, nothing is changed\n");
        return false;
    }

    // 3) 每个偏移逐字节核对(不符就是另一个 build, 一个字节都不写)
    static const unsigned char kOrigCmpChar[4] = { 0x80, 0x78, 0x01, 0x31 };
    static const unsigned char kOrigXorCl[2]   = { 0x32, 0xC9 };
    static const unsigned char kOrigSete[3]    = { 0x0F, 0x94, 0xC3 };
    static const unsigned char kOrigEpi[3]     = { 0x5E, 0x5D, 0xC3 };
    static const unsigned char kPushCall[2]    = { 0x50, 0xE8 };
    unsigned char* xorCl   = push + kOffXorCl;
    unsigned char* sete     = push + kOffSete;
    unsigned char* storeA   = push + kOffStoreA;
    unsigned char* storeB   = push + kOffStoreB;

    if (!BytesAre(push + 5, kPushCall, 2) ||
        !BytesAre(push + kOffCmpChar, kOrigCmpChar, 4) ||
        !BytesAre(sete, kOrigSete, 3) ||
        !BytesAre(xorCl, kOrigXorCl, 2) ||
        storeA[0] != 0x88 || storeA[1] != 0x1D ||
        storeB[0] != 0x88 || storeB[1] != 0x0D ||
        !BytesAre(push + kOffEpilogue, kOrigEpi, 3)) {
        ConsoleMsg("P2DS: gel: WARNING: unexpected paint code layout, nothing is changed\n");
        return false;
    }

    // 4) 两条 store 写的必须是同一个地址(那个 bool), 而且落在 engine.dll 里
    uint32_t flagA = 0;
    uint32_t flagB = 0;
    memcpy(&flagA, storeA + 2, 4);
    memcpy(&flagB, storeB + 2, 4);
    if (flagA != flagB) {
        ConsoleMsg("P2DS: gel: WARNING: the two paint stores disagree (%08X vs %08X), nothing is changed\n",
                   (unsigned)flagA, (unsigned)flagB);
        return false;
    }
    unsigned char* flag = (unsigned char*)(uintptr_t)flagA;
    if (flag < m.base || flag >= m.base + m.size) {
        ConsoleMsg("P2DS: gel: WARNING: paint flag %p is outside engine.dll, nothing is changed\n", (void*)flag);
        return false;
    }

    out->push = push;
    out->xorCl = xorCl;
    out->sete = sete;
    out->flag = flag;
    out->ok = true;
    return true;
}

} // namespace

int Mode() {
    return s_Mode;
}

bool Enabled() {
    return s_Enabled;
}

bool Installed() {
    return s_Installed;
}

int EngineFlag() {
    if (!s_Site.ok) return -1;
    return (int)(*(volatile unsigned char*)s_Site.flag);
}

void Configure(int mode) {
    if (mode < 0) mode = 0;
    if (mode > 1) mode = 1;
    s_Mode = mode;
    s_Enabled = (mode != 0);
    if (!s_Enabled) s_Suspended = false;   // 关掉就等于取消挂起(没有补丁要还)
    if (!s_Enabled && s_Installed) {
        RestoreAll();
        s_Installed = false;
        ConsoleMsg("P2DS: gel: switched off -> every patched byte restored\n");
    }
}

bool Suspended() {
    return s_Suspended;
}

void SuspendForLoad(const char* why) {
    s_Suspended = true;
    s_SuspendTick = GetTickCount64();
    if (!s_Installed) return;
    RestoreAll();
    s_Installed = false;
    ConsoleMsg("P2DS: gel: suspended for a savegame load (%s) - every patched byte restored, "
               "so this load registers as \"no paint\"\n", why ? why : "?");
}

void ResumeAfterLoad(const char* why) {
    if (!s_Suspended) return;
    s_Suspended = false;
    if (!s_Enabled) return;
    ConsoleMsg("P2DS: gel: paint is back on after the load (%s)\n", why ? why : "?");
    InstallIfNeeded();
}

void TickLoadGuard() {
    if (!s_Suspended) return;
    if (GetTickCount64() - s_SuspendTick < kSuspendLimitMs) return;
    ConsoleMsg("P2DS: gel: no level load followed within %llu ms - resuming paint\n",
               (unsigned long long)kSuspendLimitMs);
    ResumeAfterLoad("timeout");
}

bool InstallIfNeeded() {
    if (!s_Enabled) return false;
    if (s_Suspended) {
        ConsoleMsg("P2DS: gel: held off until the savegame load in progress finishes\n");
        return false;
    }
    if (s_Installed) return true;
    ++s_Attempts;
    ConsoleMsg("P2DS: gel: attempt #%d (make every map paintable; the paint itself still has to come from you)\n",
               s_Attempts);
    if (!s_Site.ok && !Discover(&s_Site)) {
        ConsoleMsg("P2DS: gel: not applied this map; nothing is changed. It retries on the next map load\n");
        return false;
    }
    bool ok = true;
    if (!ForceBytes(s_Site.xorCl, kWantXorCl, 2, "engine:paintinmap (no key)")) ok = false;
    if (!ForceBytes(s_Site.sete, kWantSete, 3, "engine:paintinmap (key)")) ok = false;
    if (!ok) {
        RestoreAll();
        s_Installed = false;
        ConsoleMsg("P2DS: gel: not applied this time (rolled back)\n");
        return false;
    }
    s_Installed = true;
    ConsoleMsg("P2DS: gel: on (flag at %p). Takes effect when the next map loads - reload the map to paint it\n",
               (void*)s_Site.flag);
    // 第两百二十轮之五(玩家 m08931 读档崩溃): 存档时"这张图有没有颜料"必须和读档时一致 ——
    // 在没重进地图的情况下存档, 存出来的是一份"无颜料世界"的存档; 读档时地图按有颜料加载,
    // 引擎复原实体时会断言(portal2_assert_*.mdmp, 不是访问越界, 我们的崩溃盒看不到).
    ConsoleMsg("P2DS: gel: WARNING: reload the map BEFORE you save. A save made in this session "
               "has no paint state, and loading it with gel on can assert inside the engine.\n");
    return true;
}

void OnLevelInit(const char* mapName) {
    // 第两百二十轮之八: 读档守门挂起的补丁在这里装回去 —— 下一次 map 加载照样能喷.
    if (s_Suspended) ResumeAfterLoad("level init");
    if (!s_Enabled) return;
    if (!s_Site.ok && !Discover(&s_Site)) return;
    int flag = (int)(*(volatile unsigned char*)s_Site.flag);
    ConsoleMsg("P2DS: gel: map \"%s\" -> paint flag = %d (1 = this map can be painted)\n",
               mapName ? mapName : "(null)", flag);
}

void Shutdown() {
    RestoreAll();
    s_Installed = false;
    s_Suspended = false;
    s_Attempts = 0;
    s_Site.ok = false;
}

} // namespace p2dsgel
