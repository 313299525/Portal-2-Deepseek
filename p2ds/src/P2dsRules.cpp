// ============================================================================
// P2dsRules.cpp -- 第两百零一轮(2026-12-04, 玩家 m04534): 回血 / 摔落伤害做成插件变量
//
// 机制与源码坐标见 P2dsRules.hpp 的头注释, 这里只记"为什么这么写":
//   · 回血不改内存: 只写引擎自己的 sv_regeneration_wait_time 与 sv_regeneration_force_on.
//     后者带 change 回调(singleplay_gamerules.cpp:28-38), 回调按"当前值"把全局实体
//     player_regenerates_health 设成 ON/OFF. 所以"关回血"= 把那个 cvar 写成 0.
//     ConVar::InternalSetValue(tier1\convar.cpp:844-930) 里既没有 cheat 检查, 也没有
//     "值没变就返回", 每次都会跑 ChangeStringValue 里的回调 ⇒ 这条路可靠.
//     换图时规则类会把状态重新设成 ON(portal_gamerules.cpp:106-109), 所以进图后要再压一次.
//   · 摔伤只换一个虚表槽: 规则对象虚表第 62 槽(0xF8/4)= FlPlayerFallDamage. 换成我们的
//     函数以后, movehelper_server.cpp:383-388 照旧 TakeDamage(DMG_FALL) + 播落地音 +
//     死了放黑屏, 我们只负责吐一个 float. 原函数是 `{ return 0.0f; }` ⇒ D9 EE C3, 装之前
//     核对头两个字节, 不是就一个字节都不改(换图/换版本也不会打出随机补丁).
//   · 返回值走 x87: 引擎那条指令是 `D9 55 FC`(fst dword), 所以桩必须以 float 返回,
//     不能指望 xmm0 —— __fastcall 的 float 返回值在 x86 上恒走 ST0, 调用约定又与
//     __thiscall 完全一致(ecx=this, 栈上 1 个参数, 被调方清栈), 所以直接用 __fastcall
//     写桩, 不需要裸汇编, 也不碰本项目自己的浮点 ABI.
//   · 落地速度优先读服务端结构: CBasePlayer + 0x8F4 = m_Local.m_flFallVelocity —— 引擎
//     自己就是拿这个字段跟 580.0 比完才来问我们的(gamemovement.cpp:4132), 所以它一定存在、
//     一定是这一摔的数. 偏移从引擎那条指令里读出来并复核(见 DiscoverFallVelOffset).
//     兜底才用客户端采样(m_vecAbsVelocity / FL_ONGROUND), 那条路依赖精灵绘制顺手刷新的
//     缓存, 精灵不画时恒为 -1 —— 第两百零一轮之三 就是被这个坑了一次.
// ============================================================================
#include "pch.h"

#include <psapi.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>

#include "P2dsRules.hpp"
#include "Console.hpp"
#include "PlayerMeta.hpp"

#pragma comment(lib, "psapi.lib")

namespace p2dsrules {
namespace {

// ---------------------------------------------------------------------------
// 引擎 ICvar / ConVar(索引与 p2ds\src\ui\P2dsUi_19_ConVars.inc 的 SetVarString 同一套)
//   13 = FindCommandBase(name), 12 = 把字符串写进 ConVar(触发 change 回调)
// ---------------------------------------------------------------------------
typedef void (__thiscall* FnConVarSetString)(void* self, const char* value);
typedef void* (__thiscall* FnFindCommandBase)(void* self, const char* name);

void* g_Cvar = nullptr;

void* VtFn(void* obj, int index) {
    if (!obj) return nullptr;
    void** vt = *(void***)obj;
    if (!vt) return nullptr;
    return vt[index];
}

void* FindCvar(const char* name) {
    if (!g_Cvar || !name) return nullptr;
    FnFindCommandBase fn = (FnFindCommandBase)VtFn(g_Cvar, 13);
    if (!fn) return nullptr;
    return fn(g_Cvar, name);
}

bool CvarSetString(void* convar, const char* value) {
    if (!convar || !value) return false;
    FnConVarSetString fn = (FnConVarSetString)VtFn(convar, 12);
    if (!fn) return false;
    fn(convar, value);
    return true;
}

// ---------------------------------------------------------------------------
// 模块区段(扫特征码/校验指针都要求落在 server.dll 里)
// ---------------------------------------------------------------------------
struct Region {
    unsigned char* base = nullptr;
    size_t size = 0;
};

bool GetRegion(const char* moduleName, Region* out) {
    if (!moduleName || !out) return false;
    HMODULE mod = GetModuleHandleA(moduleName);
    if (!mod) return false;
    MODULEINFO mi;
    memset(&mi, 0, sizeof(mi));
    if (!GetModuleInformation(GetCurrentProcess(), mod, &mi, sizeof(mi))) return false;
    out->base = (unsigned char*)mi.lpBaseOfDll;
    out->size = (size_t)mi.SizeOfImage;
    return out->base != nullptr && out->size > 0;
}

bool Inside(const Region& r, const void* p) {
    if (!p) return false;
    const unsigned char* q = (const unsigned char*)p;
    return q >= r.base && q + 1 <= r.base + r.size;
}

// g_pGameRules 在退出关卡时会被引擎置空, 但进图之前的瞬间可能是"上一个关卡留下的旧指针".
// 解引用前过一遍 VirtualQuery: 没提交/不可读/带 guard 页的一律不动(宁可这次不装, 下一张图再试).
bool Readable(const void* p) {
    if (!p) return false;
    MEMORY_BASIC_INFORMATION mbi;
    memset(&mbi, 0, sizeof(mbi));
    if (VirtualQuery(p, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    return true;
}

// ---------------------------------------------------------------------------
// 回血
// ---------------------------------------------------------------------------
bool g_RegenOn = true;
float g_RegenWait = 1.0f;
char g_RegenNote[192] = "not applied yet";

bool ApplyRegenNow() {
    void* waitCvar = FindCvar("sv_regeneration_wait_time");
    void* forceCvar = FindCvar("sv_regeneration_force_on");
    if (!waitCvar || !forceCvar) {
        snprintf(g_RegenNote, sizeof(g_RegenNote), "engine cvars not found (server not running yet)");
        return false;
    }
    char buf[32];
    snprintf(buf, sizeof(buf), "%.2f", (double)g_RegenWait);
    CvarSetString(waitCvar, buf);
    if (g_RegenOn) {
        CvarSetString(forceCvar, "1");
        snprintf(g_RegenNote, sizeof(g_RegenNote), "on, wait %.2f s (global state ON)", (double)g_RegenWait);
    } else {
        // 先抬到 1 再落回 0: 回调按值设全局实体, 两次都跑就不会被"值没变"卡住.
        CvarSetString(forceCvar, "1");
        CvarSetString(forceCvar, "0");
        snprintf(g_RegenNote, sizeof(g_RegenNote), "off (global state OFF)");
    }
    ConsoleMsg("P2DS: regen: %s\n", g_RegenNote);
    return true;
}

// ---------------------------------------------------------------------------
// 摔伤: 规则对象虚表第 62 槽, 原函数是 `{ return 0.0f; }`
// ---------------------------------------------------------------------------
// 特征码取自 server.dll 里 CMoveHelperServer::PlayerFallingDamage(VA 0x101a6a5f 起):
//   8B 0D <g_pGameRules>      mov  ecx, [g_pGameRules]      ; imm32 由加载器重定位
//   8B 73 04                  mov  esi, [ebx+4]
//   8B 01                     mov  eax, [ecx]
//   8B 90 F8 00 00 00         mov  edx, [eax+0xF8]          ; 槽位 62 = FlPlayerFallDamage
//   56 FF D2                  push esi / call edx
// 全镜像只命中一处(文件偏移 0x1a5e5f); 原始数据里那 4 个字节是 0, 运行时是绝对地址.
const unsigned char kFallSig[20] = {
    0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00,
    0x8B, 0x73, 0x04,
    0x8B, 0x01,
    0x8B, 0x90, 0xF8, 0x00, 0x00, 0x00,
    0x56, 0xFF, 0xD2
};
const int kFallSigLen = 20;
const int kFallSlot = 0xF8 / 4;   // 62
const int kMaxPatches = 4;        // SP/MP 各一套规则类, 留点余量

bool g_FallOn = false;
bool g_FallInstalled = false;
float g_SafeSpeed = 580.0f;
float g_Scale = 0.2252f;
char g_FallNote[192] = "off";

float g_AirSpeed = 0.0f;          // 空中最近一次向下速度(u/s)
ULONGLONG g_AirAt = 0;
float g_ImpactSpeed = 0.0f;       // 落地那一刻的值
ULONGLONG g_ImpactAt = 0;

struct PatchRec {
    void** slot = nullptr;
    void* original = nullptr;
};
PatchRec g_Patches[kMaxPatches];
int g_PatchCount = 0;
unsigned char* g_SiteCache = nullptr;   // 特征码命中位置(换图时不必再扫 8.9 MB)
// 第两百零一轮之三: m_Local.m_flFallVelocity 相对 CBasePlayer 的偏移. 0x8F4 是离线从
// server.dll 里读出来的(引擎自己拿这个字段跟 580.0 比), 安装时再用同一条指令复核一次.
int  g_FallVelOff = 0x8F4;
bool g_FallVelVerified = false;

// 引擎刚用它自己判过"这一摔算不算重摔"(movss xmm0,[player+0x8F4] ; comiss xmm0,[580]),
// 所以这里读到的就是这一摔的落地速度 —— 客户端采样(FL_ONGROUND 缓存)只当兜底.
float ReadFallVelocity(void* pPlayer) {
    if (!pPlayer || g_FallVelOff <= 0) return -1.0f;
    const float* f = (const float*)((const char*)pPlayer + g_FallVelOff);
    if (!Readable(f)) return -1.0f;
    const float v = *f;
    if (!(v == v) || v < 0.0f || v > 20000.0f) return -1.0f;   // NaN/垃圾值就不信
    return v;
}

// 真正的算术. 调用约定: 引擎按 __thiscall 调(ecx=this, 栈上 1 个参数, 被调方清栈),
// __fastcall 在 x86 上与它完全一致(前两个参数 ecx/edx, 其余入栈, 被调方清栈),
// 而 float 返回值在 x86 上恒走 ST0 —— 正是引擎那条 `fst dword` 要的.
float __fastcall FallHook(void* self, void* unusedEdx, void* pPlayer) {
    (void)self;
    (void)unusedEdx;
    if (!g_FallOn) return 0.0f;
    const ULONGLONG now = GetTickCount64();
    float speed = ReadFallVelocity(pPlayer);
    const bool fromEngine = (speed >= 0.0f);
    if (!fromEngine) {
        speed = g_AirSpeed;
        // 第两百零一轮之二: 窗口 600 ms -> 2000 ms. 服务端模拟与服务器帧的先后顺序不保证,
        // 落地那一拍我们的 Tick 可能还没跑, 600 ms 会漏掉刚记下的冲击值.
        if (g_ImpactSpeed > 0.0f && now - g_ImpactAt <= 2000ull) speed = g_ImpactSpeed;
    }
    const float over = speed - g_SafeSpeed;
    static volatile LONG s_Calls = 0;
    const LONG callNo = InterlockedIncrement(&s_Calls);
    if (callNo <= 3) {
        ConsoleMsg("P2DS: fall: hook call #%d speed=%.0f (%s, field +0x%X) safe=%.0f\n",
                   (int)callNo, (double)speed, fromEngine ? "engine" : "client", g_FallVelOff,
                   (double)g_SafeSpeed);
    }
    if (over <= 0.0f) return 0.0f;
    float damage = over * g_Scale;
    if (damage < 1.0f) damage = 1.0f;
    if (damage > 200.0f) damage = 200.0f;
    static ULONGLONG s_LastLog = 0;
    if (now - s_LastLog > 400ull) {
        s_LastLog = now;
        ConsoleMsg("P2DS: fall: impact %.0f u/s (%s) -> %.1f damage\n", (double)speed,
                   fromEngine ? "engine" : "client", (double)damage);
    }
    return damage;
}

void* HookAddr() {
    static void* s_Addr = nullptr;
    if (!s_Addr) {
        typedef float (__fastcall* Fn)(void*, void*, void*);
        Fn fn = &FallHook;
        memcpy(&s_Addr, &fn, sizeof(void*));
    }
    return s_Addr;
}

unsigned char* FindFallSite(const Region& r) {
    if (!r.base || r.size <= (size_t)kFallSigLen) return nullptr;
    const size_t limit = r.size - (size_t)kFallSigLen;
    for (size_t i = 0; i <= limit; ++i) {
        const unsigned char* p = r.base + i;
        if (p[0] != kFallSig[0]) continue;
        bool ok = true;
        for (int k = 0; k < kFallSigLen; ++k) {
            if (k >= 2 && k < 6) continue;   // 这 4 个字节是 g_pGameRules 的地址
            if (p[k] != kFallSig[k]) { ok = false; break; }
        }
        if (ok) return (unsigned char*)p;
    }
    return nullptr;
}

void HexHead(char* out, size_t cap, const unsigned char* p, int n) {
    if (!out || cap == 0) return;
    out[0] = 0;
    size_t used = 0;
    for (int i = 0; i < n; ++i) {
        const int w = snprintf(out + used, cap - used, "%s%02X", i ? " " : "", p[i]);
        if (w <= 0) break;
        used += (size_t)w;
        if (used + 8 >= cap) break;
    }
}

// 复核 m_Local.m_flFallVelocity 的偏移: 引擎自己的两条指令是
//   F3 0F 10 (81..87) <disp32>       movss xmm0, [player + disp32]
//   0F 2F 05 <580.0f 的绝对地址>      comiss xmm0, [580]
// (gamemovement.cpp:4132 的安全落速比较; 同一 disp32 还出现在 350 的 punch 门槛上。)
// 580.0f 这份常量在 server.dll 里的静态地址是 0x105ECBB4, RVA 0x5ECBB4.
void DiscoverFallVelOffset(const Region& r) {
    if (g_FallVelVerified) return;          // 同一个进程里扫一次就够(模块基址不会变)
    g_FallVelVerified = false;
    if (!r.base || r.size < 0x700000) return;
    const unsigned char* base = r.base;
    const unsigned char* const580 = base + 0x5ECBB4;
    for (size_t i = 8; i + 7 <= r.size; ++i) {
        if (base[i] != 0x0F || base[i + 1] != 0x2F || base[i + 2] != 0x05) continue;
        unsigned int addr = 0;
        memcpy(&addr, base + i + 3, sizeof(addr));
        if (addr != (unsigned int)(size_t)const580) continue;
        if (base[i - 8] != 0xF3 || base[i - 7] != 0x0F || base[i - 6] != 0x10) continue;
        const unsigned char modrm = base[i - 5];
        if (modrm < 0x81 || modrm > 0x87) continue;
        int off = 0;
        memcpy(&off, base + i - 4, sizeof(off));
        if (off < 0x100 || off > 0x2000 || (off & 3) != 0) continue;
        g_FallVelOff = off;
        g_FallVelVerified = true;
        ConsoleMsg("P2DS: fall: fall velocity field verified at player+0x%X (engine compares it with 580)\n", off);
        return;
    }
    ConsoleMsg("P2DS: fall: WARNING: fall velocity field not verified, assuming player+0x%X\n", g_FallVelOff);
}

bool InstallNow() {
    Region r;
    if (!GetRegion("server.dll", &r)) {
        snprintf(g_FallNote, sizeof(g_FallNote), "server.dll not loaded");
        return false;
    }
    unsigned char* site = (g_SiteCache && Inside(r, g_SiteCache)) ? g_SiteCache : nullptr;
    if (!site) site = FindFallSite(r);
    if (!site) {
        snprintf(g_FallNote, sizeof(g_FallNote), "signature not found in server.dll");
        ConsoleMsg("P2DS: fall: %s - fall damage left untouched\n", g_FallNote);
        return false;
    }
    unsigned int globalAddr = 0;
    memcpy(&globalAddr, site + 2, sizeof(globalAddr));
    void** ppRules = (void**)(size_t)globalAddr;
    if (!Inside(r, ppRules) || !Inside(r, (const unsigned char*)ppRules + sizeof(void*) - 1)) {
        snprintf(g_FallNote, sizeof(g_FallNote), "g_pGameRules address looks wrong");
        ConsoleMsg("P2DS: fall: %s (0x%08X)\n", g_FallNote, globalAddr);
        return false;
    }
    if (!Readable(ppRules)) {
        snprintf(g_FallNote, sizeof(g_FallNote), "g_pGameRules address not readable");
        return false;
    }
    void* rules = *ppRules;
    if (!rules) {
        snprintf(g_FallNote, sizeof(g_FallNote), "game rules not created yet");
        return false;
    }
    if (!Readable(rules)) {
        snprintf(g_FallNote, sizeof(g_FallNote), "game rules object not readable");
        return false;
    }
    void** vt = *(void***)rules;
    if (!vt || !Readable(vt)) {
        snprintf(g_FallNote, sizeof(g_FallNote), "game rules vtable is null");
        return false;
    }
    void* orig = vt[kFallSlot];
    if (orig == HookAddr()) {
        snprintf(g_FallNote, sizeof(g_FallNote), "hooked (safe %.0f u/s, scale %.4f)", (double)g_SafeSpeed, (double)g_Scale);
        return true;
    }
    if (!Inside(r, orig)) {
        snprintf(g_FallNote, sizeof(g_FallNote), "slot %d does not point into server.dll", kFallSlot);
        ConsoleMsg("P2DS: fall: %s (%p)\n", g_FallNote, orig);
        return false;
    }
    const unsigned char* code = (const unsigned char*)orig;
    const bool isFldz = (code[0] == 0xD9 && code[1] == 0xEE);
    const bool isXorps = (code[0] == 0x0F && code[1] == 0x57 && code[2] == 0xC0);
    if (!isFldz && !isXorps) {
        char hex[64];
        HexHead(hex, sizeof(hex), code, 8);
        snprintf(g_FallNote, sizeof(g_FallNote), "slot %d is not the return-0 stub", kFallSlot);
        ConsoleMsg("P2DS: fall: %s (%p: %s) - fall damage left untouched\n", g_FallNote, orig, hex);
        return false;
    }
    if (g_PatchCount >= kMaxPatches) {
        snprintf(g_FallNote, sizeof(g_FallNote), "too many rules vtables patched");
        return false;
    }
    DWORD oldProt = 0;
    if (!VirtualProtect(&vt[kFallSlot], sizeof(void*), PAGE_READWRITE, &oldProt)) {
        snprintf(g_FallNote, sizeof(g_FallNote), "VirtualProtect failed (%lu)", GetLastError());
        ConsoleMsg("P2DS: fall: %s\n", g_FallNote);
        return false;
    }
    vt[kFallSlot] = HookAddr();
    DWORD ignored = 0;
    VirtualProtect(&vt[kFallSlot], sizeof(void*), oldProt, &ignored);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    g_SiteCache = site;
    DiscoverFallVelOffset(r);
    g_Patches[g_PatchCount].slot = &vt[kFallSlot];
    g_Patches[g_PatchCount].original = orig;
    ++g_PatchCount;
    snprintf(g_FallNote, sizeof(g_FallNote), "hooked (safe %.0f u/s, scale %.4f)", (double)g_SafeSpeed, (double)g_Scale);
    ConsoleMsg("P2DS: fall: hooked FlPlayerFallDamage (vt[%d] %p -> %p, rules %p, sig %p)\n",
               kFallSlot, orig, HookAddr(), rules, (void*)site);
    return true;
}

void RestorePatches() {
    for (int i = g_PatchCount - 1; i >= 0; --i) {
        void** slot = g_Patches[i].slot;
        if (slot) {
            DWORD oldProt = 0;
            if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProt)) {
                *slot = g_Patches[i].original;
                DWORD ignored = 0;
                VirtualProtect(slot, sizeof(void*), oldProt, &ignored);
                FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
                ConsoleMsg("P2DS: fall: vtable slot %p restored to %p\n", (void*)slot, g_Patches[i].original);
            } else {
                ConsoleMsg("P2DS: fall: WARNING: could not restore vtable slot %p (%lu)\n", (void*)slot, GetLastError());
            }
        }
        g_Patches[i].slot = nullptr;
        g_Patches[i].original = nullptr;
    }
    g_PatchCount = 0;
}

} // namespace

void SetCvarInterface(void* cvar) {
    g_Cvar = cvar;
    if (!cvar) ConsoleMsg("P2DS: rules: no cvar interface (engine cvar system not up yet)\n");
}

bool ApplyRegen(bool enabled, float waitSeconds) {
    g_RegenOn = enabled;
    if (!(waitSeconds >= 0.0f)) waitSeconds = 0.0f;   // NaN 兜底
    if (waitSeconds > 60.0f) waitSeconds = 60.0f;
    g_RegenWait = waitSeconds;
    return ApplyRegenNow();
}

bool InstallFallDamage(float safeSpeed, float damageScale) {
    SetFallParams(safeSpeed, damageScale);
    g_FallOn = true;
    g_FallInstalled = InstallNow();
    if (!g_FallInstalled) ConsoleMsg("P2DS: fall: not installed - %s\n", g_FallNote);
    return g_FallInstalled;
}

void RemoveFallDamage() {
    const bool wasInstalled = g_FallInstalled;
    g_FallOn = false;
    RestorePatches();
    g_FallInstalled = false;
    snprintf(g_FallNote, sizeof(g_FallNote), "off");
    if (wasInstalled) ConsoleMsg("P2DS: fall: removed (engine default: no fall damage)\n");
}

bool FallDamageInstalled() {
    return g_FallInstalled;
}

void SetFallParams(float safeSpeed, float damageScale) {
    if (!(safeSpeed >= 0.0f)) safeSpeed = 580.0f;
    if (safeSpeed > 4096.0f) safeSpeed = 4096.0f;
    if (!(damageScale >= 0.0f)) damageScale = 0.2252f;
    if (damageScale > 10.0f) damageScale = 10.0f;
    g_SafeSpeed = safeSpeed;
    g_Scale = damageScale;
}

// 第两百零一轮之二(诊断): 每拍的第一手证据 —— 有没有真的读到 FL_ONGROUND 与速度,
// 以及"我们自己看到的落地速度"有没有超过安全线(引擎那边超了才会调钩子).
void Tick() {
    if (!g_FallOn) return;
    int onGround = p2dmeta::GetLocalOnGround();
    if (onGround < 0) {
        // 第两百零一轮之三: 这个缓存只由精灵绘制顺手刷新(P2dsUi_14_Sprite.inc 的 SpriteSampleLive),
        // 精灵那条路不跑时它恒为 -1 —— 实测就是这样(m04822 的日志: FL_ONGROUND is unknown),
        // 于是采样整条死掉. 这里主动叫一次刷新函数, 它内部会把 FL_ONGROUND 读出来.
        float vo[3] = { 0.0f, 0.0f, 0.0f };
        p2dmeta::GetLocalViewOffset(vo);
        onGround = p2dmeta::GetLocalOnGround();
    }
    if (onGround < 0) {
        static bool s_SaidUnknown = false;
        if (!s_SaidUnknown) {
            s_SaidUnknown = true;
            ConsoleMsg("P2DS: fall: FL_ONGROUND still unknown after refresh; client sampling off (engine field player+0x%X is used instead).\n", g_FallVelOff);
        }
        return;
    }
    float vel[3] = { 0.0f, 0.0f, 0.0f };
    if (!p2dmeta::GetLocalVelocity(vel)) {
        static bool s_SaidNoVel = false;
        if (!s_SaidNoVel) {
            s_SaidNoVel = true;
            ConsoleMsg("P2DS: fall: m_vecAbsVelocity not readable; fall speed cannot be recorded.\n");
        }
        return;
    }
    const float down = -vel[2];
    const ULONGLONG now = GetTickCount64();
    static bool s_SaidLive = false;
    if (!s_SaidLive) {
        s_SaidLive = true;
        ConsoleMsg("P2DS: fall: sampling works (ground=%d, vel.z=%.0f u/s)\n", onGround, (double)vel[2]);
    }
    if (onGround == 0) {
        if (down > 1.0f) {
            g_AirSpeed = down;
            g_AirAt = now;
        }
        return;
    }
    if (g_AirSpeed > 0.0f && now - g_AirAt <= 500ull) {
        g_ImpactSpeed = g_AirSpeed;
        g_ImpactAt = now;
        if (g_AirSpeed >= 300.0f) {
            static ULONGLONG s_LastLand = 0;
            if (now - s_LastLand > 1000ull) {
                s_LastLand = now;
                ConsoleMsg("P2DS: fall: landed at %.0f u/s (engine only calls the hook above %.0f)\n",
                           (double)g_AirSpeed, (double)g_SafeSpeed);
            }
        }
    }
    g_AirSpeed = 0.0f;
}

const char* RegenNote() {
    return g_RegenNote;
}

const char* FallNote() {
    return g_FallNote;
}

void Shutdown() {
    RemoveFallDamage();
    if (g_Cvar) {
        void* waitCvar = FindCvar("sv_regeneration_wait_time");
        if (waitCvar) CvarSetString(waitCvar, "1.0");
    }
    g_Cvar = nullptr;
    snprintf(g_RegenNote, sizeof(g_RegenNote), "off (plugin unloaded)");
    ConsoleMsg("P2DS: rules: shutdown (regen wait time back to 1.0)\n");
}

} // namespace p2dsrules
