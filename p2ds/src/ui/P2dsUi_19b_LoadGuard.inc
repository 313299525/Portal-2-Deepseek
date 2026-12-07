// ============================================================================
// P2dsUi_19b_LoadGuard.inc -- 第两百二十轮之八(2026-12-05, 玩家 m09168):
//   「那还是做一下防崩溃设计 或者拦截等」—— p2ds_gel 1 时读档不再让引擎去申请 2 GiB.
//
// 现象(§2.105): 凝胶开着, 读一份"没重进地图就存下来"的档, 引擎在复原实体的路上申请
//   2147483648 字节, 32 位进程必然失败:
//     ***** OUT OF MEMORY! attempted allocation size: 2147483648 ****
//   然后它自己写 dump 结束进程 —— 我们的 VEH / 崩溃盒连通知都收不到(两份 62 MB 的 mdmp 里
//   都只有这一句), 所以只能改触发条件, 不能改后果.
//
// 为什么只能从命令下手: 颜料是在 CM_LoadMap 里注册的(引擎 map 加载最前面), 早于服务器
//   spawn 与任何插件回调; 插件的 LevelInit 里再关颜料已经晚了.
//
// 做法: 把引擎 load 命令(host.cpp 里的 Host_Loadgame_f)的 m_fnCommandCallback 换成我们的
//   包装. 包装先 p2dsgel::SuspendForLoad() 把补丁逐字节还原, 再把命令行原样转交给引擎 ——
//   这一次 map 加载按"这张图没声明 paintinmap"注册, 不存在颜料复原路径, 也就没有那 2 GiB.
//   进图后 p2dsgel::OnLevelInit 里自动装回去, 下一次 map 加载照样能喷.
//
// 字段偏移不写死: 先 FindCommandBase("load") 拿真实对象, 在前 24 字节里找一个指向 "load\0"
//   的字当作名字字段(Source 的 ConCommandBase: vtable, m_pNext, m_bRegistered, m_pszName, ...),
//   名字之后 +12 才是 m_fnCommandCallback(名字 +4 = help, +8 = flags). 只有同时满足
//     · 名字字段找得到, 且字符串正好是 "load";
//     · 那个位置的回调是可执行内存, 并且落在 engine.dll 里;
//     · VirtualProtect 成功
//   才写指针; 任何一条不成立就一个字节都不动, 只打日志(P2dsGel / P2dsUnlock 同款纪律).
//   卸载时换回去 —— 不换就是给引擎留了个指向已卸载 DLL 的函数指针.
// ============================================================================

namespace {

typedef void (*FnGelLoadCb)(const CCommand& args);

int      s_GelLoadGuardState  = 0;        // 0 = 没装 / 1 = 已装 / 2 = 这个 build 上装不上(不再重试)
void**   s_GelLoadCbSlot      = nullptr;  // 引擎那个回调字所在的地址
void*    s_GelLoadCbOriginal  = nullptr;  // 换之前的值

bool GelLoadGuardArmed() {
    return s_GelLoadGuardState == 1;
}

// 回调必须真的是 engine.dll 里的代码 —— 只要求"可执行"不够, 名字后面那几格也可能是别的字段.
bool GelLoadCbIsEngine(void* cb) {
    if (!cb || !IsExecutablePtr(cb)) return false;
    HMODULE owner = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCSTR>(cb), &owner)) {
        return false;
    }
    HMODULE engine = GetModuleHandleA("engine.dll");
    return engine != nullptr && owner == engine;
}

// 引擎执行 load 时先跑这里: 撤掉颜料补丁, 再把命令行原样交给 Host_Loadgame_f.
// 参数按新式回调(const CCommand&)声明; 引擎若登记的是老式无参回调, cdecl 多传一个实参无害.
void __cdecl GelLoadGuardCallback(const CCommand& args) {
    const bool wasInstalled = p2dsgel::Installed();
    p2dsgel::SuspendForLoad("load");
    if (wasInstalled) {
        ConsoleMsg("P2DS: gel: load guard - paint held off for this savegame load (the map registers without paint; map <name> afterwards to paint it)\n");
        AddChatLine(false, Tr("Paint is off for this load - a save restored with paint forced on can run the engine out of memory. Reload the map (map <name>) to paint it again"));
    }
    FnGelLoadCb original = reinterpret_cast<FnGelLoadCb>(s_GelLoadCbOriginal);
    if (original) original(args);
}

bool InstallGelLoadGuard() {
    if (s_GelLoadGuardState == 1) return true;
    if (!g_GelLoadGuard) return false;
    if (!g_pCVar || !FindCommandBase) {
        ConsoleMsg("P2DS: gel: load guard not installed (cvar interface not ready) - loading a save with paint on stays unguarded\n");
        return false;
    }
    void* base = FindCommandBase(g_pCVar, "load");
    if (!base || !IsReadablePtr(base)) {
        s_GelLoadGuardState = 2;
        ConsoleMsg("P2DS: gel: load guard: the engine has no load command I can reach - loading a save with paint on stays unguarded\n");
        return false;
    }
    char* obj = reinterpret_cast<char*>(base);
    int nameOff = -1;
    for (int off = 0; off <= 20 && nameOff < 0; off += 4) {
        if (!IsReadablePtr(obj + off)) continue;
        const char* word = *reinterpret_cast<const char* const*>(obj + off);
        if (word && IsReadablePtr(word) && strcmp(word, "load") == 0) nameOff = off;
    }
    if (nameOff < 0) {
        s_GelLoadGuardState = 2;
        ConsoleMsg("P2DS: gel: load guard: cannot find the name field of load (first words %08x %08x %08x %08x) - leaving it alone\n",
                   (unsigned)(*(const unsigned*)(obj)), (unsigned)(*(const unsigned*)(obj + 4)),
                   (unsigned)(*(const unsigned*)(obj + 8)), (unsigned)(*(const unsigned*)(obj + 12)));
        return false;
    }
    void** slot = reinterpret_cast<void**>(obj + nameOff + 12);
    if (!IsReadablePtr(slot)) {
        s_GelLoadGuardState = 2;
        ConsoleMsg("P2DS: gel: load guard: the callback slot of load is not readable - leaving it alone\n");
        return false;
    }
    void* cb = *slot;
    if (!GelLoadCbIsEngine(cb)) {
        s_GelLoadGuardState = 2;
        ConsoleMsg("P2DS: gel: load guard: load has no engine callback (name at +%d, slot %p -> %p) - leaving it alone\n",
                   nameOff, reinterpret_cast<void*>(slot), cb);
        return false;
    }
    DWORD oldProtect = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProtect)) {
        s_GelLoadGuardState = 2;
        ConsoleMsg("P2DS: gel: load guard: VirtualProtect failed on the load callback - leaving it alone\n");
        return false;
    }
    *slot = reinterpret_cast<void*>(&GelLoadGuardCallback);
    DWORD tmpProtect = 0;
    VirtualProtect(slot, sizeof(void*), oldProtect, &tmpProtect);
    s_GelLoadCbSlot = slot;
    s_GelLoadCbOriginal = cb;
    s_GelLoadGuardState = 1;
    ConsoleMsg("P2DS: gel: load guard armed - load restores the paint patch first (name field +%d, callback %p)\n",
               nameOff, cb);
    return true;
}

void RemoveGelLoadGuard() {
    if (s_GelLoadGuardState == 1 && s_GelLoadCbSlot && s_GelLoadCbOriginal) {
        DWORD oldProtect = 0;
        if (VirtualProtect(s_GelLoadCbSlot, sizeof(void*), PAGE_READWRITE, &oldProtect)) {
            *s_GelLoadCbSlot = s_GelLoadCbOriginal;
            DWORD tmpProtect = 0;
            VirtualProtect(s_GelLoadCbSlot, sizeof(void*), oldProtect, &tmpProtect);
            ConsoleMsg("P2DS: gel: load guard removed - load points at the engine again\n");
        } else {
            ConsoleMsg("P2DS: gel: WARNING: cannot restore the load callback (VirtualProtect failed) - the engine keeps a pointer into this DLL\n");
        }
    }
    s_GelLoadGuardState = 0;
    s_GelLoadCbSlot = nullptr;
    s_GelLoadCbOriginal = nullptr;
}

void OnGelLoadGuardChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarGelLoadGuard || !g_KeyInitDone) return;
    const bool on = IsTruthy(g_VarGelLoadGuard->m_pszString);
    g_GelLoadGuard = on;
    g_InVarCallback = true;
    SetVarString(g_VarGelLoadGuard, on ? "1" : "0");
    g_InVarCallback = false;
    if (on) {
        InstallGelLoadGuard();
    } else {
        RemoveGelLoadGuard();
        ConsoleMsg("P2DS: gel: load guard off - loading a save while paint is forced on can kill the game again\n");
    }
}

} // namespace
