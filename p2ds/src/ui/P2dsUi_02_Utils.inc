// ============================================================================
// 小工具
// ============================================================================
template <typename T>
T VMT(void* ptr, int index) {
    return reinterpret_cast<T>((*reinterpret_cast<void***>(ptr))[index]);
}

void* GetInterface(const char* moduleName, const char* interfaceName) {
    HMODULE h = GetModuleHandleA(moduleName);
    if (!h) return nullptr;

    using ModuleCreateInterfaceFn = void* (__cdecl*)(const char*, int*);
    auto fn = reinterpret_cast<ModuleCreateInterfaceFn>(
        GetProcAddress(h, "CreateInterface"));
    if (!fn) return nullptr;

    int ret = 0;
    void* iface = fn(interfaceName, &ret);
    return (ret == 0) ? iface : nullptr;
}

bool InRect(int x, int y, int x0, int y0, int x1, int y1) {
    return x >= x0 && x <= x1 && y >= y0 && y <= y1;
}

// 大小写不敏感的子串匹配(用于识别面板名)
bool NameContains(const char* name, const char* needle) {
    if (!name || !needle) return false;
    for (const char* p = name; *p; ++p) {
        const char* a = p;
        const char* b = needle;
        while (*a && *b &&
               tolower(static_cast<unsigned char>(*a)) == tolower(static_cast<unsigned char>(*b))) {
            ++a;
            ++b;
        }
        if (!*b) return true;
    }
    return false;
}

// 布尔 cvar 值归一化: "1"/"true"/"on" = true, 其余 = false
bool IsTruthy(const char* s) {
    return s && (strcmp(s, "1") == 0 || NameContains(s, "true") || NameContains(s, "on"));
}

// QueryPerformanceCounter 微秒(帧边界/节流判定用; GetTickCount 分辨率陷阱, 见 12.7-13)
long long NowQpcUs() {
    LARGE_INTEGER qc, qf;
    QueryPerformanceFrequency(&qf);
    QueryPerformanceCounter(&qc);
    return qc.QuadPart * 1000000 / qf.QuadPart;
}

// 绘制路径选择: Paint 每帧路径是否接管绘制.
//   0=auto: Paint 钩子已验证 且 Start/Finish 括号已解析(缺一不可——括号未解析时
//      Paint 路径的绘制无法提交, 主菜单不显示、游戏内发糊(2026-08-22 用户实测);
//      此时由 PaintTraverse 面板路径兜底: 旧行为, 可见且清晰, 只在静止菜单
//      场景偶尔闪烁, 远好于"看不见/发糊");
//   1=强制面板驱动路径(诊断逃生阀, 忽略验证状态);
//   2=强制 Paint 路径(诊断逃生阀, 跳过验证与括号; 槽位判坏仍阻止).
bool PaintPathActive() {
    if (g_PaintHookBad) return false;
    if (g_PaintMode == 1) return false;
    if (g_PaintMode == 2) return true;
    return g_PaintVerified && g_BracketResolved;
}

// ---- 取证统计(每秒重置, p2ds_ui_status 打印; 闪烁根因定位用) ----
int  g_StatTraverseHits = 0;   // 本秒 PaintTraverse 钩子被调次数(面板遍历总数)
int  g_StatMatchHits    = 0;   // 本秒目标面板匹配遍历次数
int  g_StatDraws        = 0;   // 本秒实际绘制次数(面板回退路径)
int  g_StatDropped      = 0;   // 本秒静默丢弃次数(已识别目标但本遍历无匹配)
int  g_StatPaintCalls   = 0;   // 本秒 IEngineVGui::Paint 调用次数
int  g_StatPaintDraws   = 0;   // 本秒 Paint 每帧路径绘制次数
long long g_StatRollUs  = 0;

// 每秒滚动重置统计(在各钩子入口调用, 先滚后计)
void StatsTick() {
    long long us = NowQpcUs();
    if (us - g_StatRollUs >= 1000000) {
        g_StatRollUs = us;
        g_StatTraverseHits = 0;
        g_StatMatchHits = 0;
        g_StatDraws = 0;
        g_StatDropped = 0;
        g_StatPaintCalls = 0;
        g_StatPaintDraws = 0;
    }
}

// ============================================================================
// StartDrawing/FinishDrawing 运行时解析辅助
// ============================================================================
// 可执行内存校验(从游戏内存取出的函数指针, 调用前必查; 见 12.7-12)
bool IsExecutablePtr(const void* p) {
    MEMORY_BASIC_INFORMATION mbi = {0};
    if (!VirtualQuery(p, &mbi, sizeof(mbi))) return false;
    return (mbi.State == MEM_COMMIT) &&
           (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                           PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

// 可读内存校验(从游戏内存取出的数据指针, 解引用前必查; 见 12.7-12)
bool IsReadablePtr(const void* p) {
    MEMORY_BASIC_INFORMATION mbi = {0};
    if (!VirtualQuery(p, &mbi, sizeof(mbi))) return false;
    return (mbi.State == MEM_COMMIT) &&
           (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                           PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                           PAGE_EXECUTE_WRITECOPY)) != 0;
}

// 合作"菜单打开"判定(2026-08-23 终局, 用户实测定位):
// **主信号: IEngineVGui::IsGameUIVisible(虚表 2, SAR 9568)——实测语义 = "游戏
//   UI 覆盖层(菜单)当前可见": 合作按 Esc 开菜单时=1、关菜单时=0**。引擎级
//   信号, 不依赖面板重绘、静止不过期、关闭即清零——正是"菜单打开"的完美判定
//   (之前语义猜反了才走了面板探测弯路).
// 兜底(IsGameUIVisible 不可用时): 面板出现锁存 + 50ms SEH 面板存活探测.
// 注意: 定义必须放在本段之后(依赖 NowQpcUs/NameContains/IsReadablePtr/
// g_PausePanel 的声明, 它们都定义在文件前部, 2026-08-23 编译教训).
bool CoopMenuOpenNow() {
    if (g_IsGameUIVisibleFn && g_EngineVGui) {
        return g_IsGameUIVisibleFn(g_EngineVGui);
    }
    // ---- 兜底: 面板锁存 + 存活探测(主信号不可用时) ----
    if (GetTickCount64() - g_PauseSeenTick < 600) {
        g_CoopMenuOpen = true;
        return true;
    }
    if (!g_CoopMenuOpen) return false;
    long long us = NowQpcUs();
    if (us - g_CoopMenuPollUs >= 50000) {   // 20Hz 探测, 关闭后最多 50ms 内解锁
        g_CoopMenuPollUs = us;
        bool alive = false;
        if (g_PausePanel && PanelGetName && g_Panel) {
            __try {
                const char* n = PanelGetName(g_Panel, g_PausePanel);
                if (n && IsReadablePtr(n)) {
                    // 限长拷贝到本地缓冲(SEH 保护, 防陈旧句柄返回乱指针/无终止串)
                    char nb[72];
                    int k = 0;
                    while (k < 64 && n[k]) ++k;
                    memcpy(nb, n, k);
                    nb[k] = 0;
                    if (k > 0 && (NameContains(nb, "pause") || NameContains(nb, "gamemenu"))) {
                        alive = true;
                    }
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                alive = false;   // 陈旧句柄崩溃 -> 视为菜单已关闭
            }
        }
        if (!alive) {
            g_CoopMenuOpen = false;
            g_PausePanel = 0;
        }
    }
    return g_CoopMenuOpen;
}

// 模块地址范围(PE32 SizeOfImage): 校验扫描目标落在模块内
bool GetModuleBounds(const char* name, uintptr_t& start, uintptr_t& end) {
    HMODULE h = GetModuleHandleA(name);
    if (!h) return false;
    const uint8_t* base = reinterpret_cast<const uint8_t*>(h);
    if (*(const uint16_t*)base != 0x5A4D) return false;      // "MZ"
    uint32_t e_lfanew = *(const uint32_t*)(base + 0x3C);
    const uint8_t* nt = base + e_lfanew;
    if (*(const uint32_t*)nt != 0x00004550) return false;    // "PE\0\0"
    uint32_t sizeOfImage = *(const uint32_t*)(nt + 4 + 20 + 56);   // OptionalHeader.SizeOfImage
    start = reinterpret_cast<uintptr_t>(base);
    end = start + sizeOfImage;
    return sizeOfImage > 0 && end > start;
}

// 目标地址像不像函数入口(序言/跳板启发式): 过滤扫描中随机落在模块内的假目标.
// 接受有帧指针(push ebp; mov ebp,esp)、无帧指针(/O2 常见: push reg / sub esp /
// mov/lea 直接读参)、SEH 序言与 jmp 跳板——覆盖面取宽: 真目标被误拒的代价
// (解析失败, 绘制退回旧路径)大于假目标被误收的代价(SEH 保险会兜住).
bool LooksLikePrologue(uintptr_t a) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(a);
    if (!IsExecutablePtr(p)) return false;
    uint8_t b0 = p[0];
    if (b0 == 0xE9) return true;                        // jmp 跳板(仍是可调用入口)
    if (b0 == 0x8B && p[1] == 0xFF) return true;        // mov edi,edi 热补丁前缀
    if (b0 == 0x55) return true;                        // push ebp
    if (b0 >= 0x50 && b0 <= 0x57) return true;          // push reg
    if (b0 == 0x68 || b0 == 0x6A) return true;          // push imm
    if (b0 == 0x83 || b0 == 0x81) return true;          // sub esp,imm
    if (b0 == 0x8B || b0 == 0x89 || b0 == 0x8D) return true;   // mov/lea(无帧函数直接读参)
    if (b0 == 0x64) return true;                        // mov eax,fs:[0](SEH)
    if (b0 == 0xA1) return true;                        // mov eax,[moffs]
    if (b0 >= 0xB8 && b0 <= 0xBF) return true;          // mov reg,imm32
    return false;
}

// ============================================================================
// x86 指令长度解码(仅覆盖 MSVC x86 常见指令, 用于 PaintTraverseEx 函数体线性
// 扫描定位 E8 调用; 遇到无法识别的字节返回 0, 调用方中止扫描并放弃解析)
// ============================================================================
int X86InstrLen(const uint8_t* p, const uint8_t* end) {
    if (!p || p >= end) return 0;
    bool opSize = false;
    for (;;) {
        if (p >= end) return 0;
        uint8_t b = *p;
        if (b == 0x66) { opSize = true; ++p; }
        else if (b == 0x67 || b == 0x64 || b == 0x65 || b == 0x2E || b == 0x3E ||
                 b == 0xF0 || b == 0xF2 || b == 0xF3) { ++p; }
        else break;
    }
    uint8_t b = *p;
    // ModRM 后的附加长度(disp/sib/imm), 返回值含 ModRM 字节本身
    auto modrmLen = [&](const uint8_t* m, int imm8, int imm32) -> int {
        if (m >= end) return 0;
        uint8_t mb = *m;
        int n = 1;
        uint8_t mod = mb >> 6;
        uint8_t rm = mb & 7;
        if (mod == 3) {
            // 寄存器直接寻址: 无 disp
        } else if (rm == 4) {
            if (m + 1 >= end) return 0;
            uint8_t sib = *(m + 1);
            ++n;
            if ((sib & 7) == 5 && mod == 0) n += 4;      // disp32
            else if (mod == 1) n += 1;
            else if (mod == 2) n += 4;
        } else {
            if (rm == 5 && mod == 0) n += 4;             // disp32
            else if (mod == 1) n += 1;
            else if (mod == 2) n += 4;
        }
        n += imm8 + imm32;
        return n;
    };

    if (b == 0x0F) {
        if (p + 1 >= end) return 0;
        uint8_t b2 = p[1];
        if (b2 >= 0x80 && b2 <= 0x8F) return 6;                  // Jcc rel32
        if (b2 == 0x1F || b2 == 0x38 || b2 == 0x3A) {           // nop 族 / 3 字节 opcode 族
            int n = modrmLen(p + 2, (b2 == 0x3A) ? 1 : 0, 0);
            return n <= 0 ? 0 : 2 + n;
        }
        if (b2 == 0x70 || b2 == 0x71 || b2 == 0x72 || b2 == 0x73 ||
            b2 == 0xC2 || b2 == 0xC4 || b2 == 0xC5 || b2 == 0xC6) {
            int n = modrmLen(p + 2, 1, 0);                      // SSE 移位/比较: +imm8
            return n <= 0 ? 0 : 2 + n;
        }
        if (b2 == 0x05 || b2 == 0x06 || b2 == 0x0B || b2 == 0x0E ||
            b2 == 0x31 || b2 == 0x32 || b2 == 0xA2 || b2 == 0xA4 || b2 == 0xAA) {
            return 2;                                            // 无 ModRM 的系统类指令
        }
        int n = modrmLen(p + 2, 0, 0);                          // 其余默认 ModRM
        return n <= 0 ? 0 : 2 + n;
    }
    if (b <= 0x3F) { int n = modrmLen(p + 1, 0, 0); return n <= 0 ? 0 : 1 + n; }
    if (b <= 0x5F) return 1;                                     // INC/DEC reg, PUSH/POP reg
    if (b == 0x60 || b == 0x61) return 1;                        // PUSHA/POPA
    if (b == 0x62 || b == 0x63) { int n = modrmLen(p + 1, 0, 0); return n <= 0 ? 0 : 1 + n; }
    if (b == 0x68) return 5;                                     // push imm32
    if (b == 0x69) { int n = modrmLen(p + 1, 0, 4); return n <= 0 ? 0 : 1 + n; }
    if (b == 0x6A) return 2;                                     // push imm8
    if (b == 0x6B) { int n = modrmLen(p + 1, 1, 0); return n <= 0 ? 0 : 1 + n; }
    if (b >= 0x6C && b <= 0x6F) return 1;                        // INS/OUTS
    if (b >= 0x70 && b <= 0x7F) return 2;                        // Jcc rel8
    if (b == 0x80 || b == 0x82 || b == 0x83) { int n = modrmLen(p + 1, 1, 0); return n <= 0 ? 0 : 1 + n; }
    if (b == 0x81) { int n = modrmLen(p + 1, 0, opSize ? 2 : 4); return n <= 0 ? 0 : 1 + n; }
    if (b == 0x84 || b == 0x85 || b == 0x86 || b == 0x87 ||
        (b >= 0x88 && b <= 0x8B) || b == 0x8C || b == 0x8D || b == 0x8E || b == 0x8F) {
        int n = modrmLen(p + 1, 0, 0);
        return n <= 0 ? 0 : 1 + n;
    }
    if (b == 0x90) return 1;                                     // nop
    if (b >= 0x91 && b <= 0x97) return 1;                        // xchg eax,reg
    if (b == 0x98 || b == 0x99) return 1;                        // cbw/cwd
    if (b == 0x9A) return 7;                                     // callf(罕见)
    if (b == 0x9B) return 1;                                     // wait
    if (b >= 0x9C && b <= 0x9F) return 1;
    if (b >= 0xA0 && b <= 0xA3) return 5;                        // mov moffs
    if (b >= 0xA4 && b <= 0xA7) return 1;                        // movs
    if (b == 0xA8 || b == 0xA9) return opSize ? 3 : 5;           // test imm
    if (b >= 0xAA && b <= 0xAF) return 1;                        // stos/lods/scas
    if (b >= 0xB0 && b <= 0xB7) return 2;                        // mov reg,imm8
    if (b >= 0xB8 && b <= 0xBF) return 5;                        // mov reg,imm32
    if (b == 0xC0 || b == 0xC1) { int n = modrmLen(p + 1, 1, 0); return n <= 0 ? 0 : 1 + n; }
    if (b == 0xC2) return 3;                                     // ret imm16
    if (b == 0xC3) return 1;                                     // ret
    if (b == 0xC4 || b == 0xC5) { int n = modrmLen(p + 1, 0, 0); return n <= 0 ? 0 : 1 + n; }
    if (b == 0xC6) { int n = modrmLen(p + 1, 1, 0); return n <= 0 ? 0 : 1 + n; }
    if (b == 0xC7) { int n = modrmLen(p + 1, 0, opSize ? 2 : 4); return n <= 0 ? 0 : 1 + n; }
    if (b == 0xC8) return 4;                                     // enter(罕见)
    if (b == 0xC9) return 1;                                     // leave
    if (b == 0xCA) return 3;
    if (b == 0xCB || b == 0xCC || b == 0xCE || b == 0xCF) return 1;
    if (b == 0xCD) return 2;
    if (b >= 0xD0 && b <= 0xD3) { int n = modrmLen(p + 1, 1, 0); return n <= 0 ? 0 : 1 + n; }
    if (b == 0xD4 || b == 0xD5) return 2;
    if (b == 0xD6 || b == 0xD7) return 1;
    if (b >= 0xD8 && b <= 0xDF) {                                // x87
        if (p + 1 >= end) return 0;
        if ((p[1] & 0xC0) == 0xC0) return 2;                     // 寄存器操作
        int n = modrmLen(p + 1, 0, 0);
        return n <= 0 ? 0 : 1 + n;
    }
    if (b >= 0xE0 && b <= 0xE3) return 2;                        // loop/jcxz
    if (b >= 0xE4 && b <= 0xE7) return 2;                        // in/out
    if (b == 0xE8 || b == 0xE9) return 5;                        // call/jmp rel32
    if (b == 0xEA) return 7;
    if (b == 0xEB) return 2;                                     // jmp rel8
    if (b >= 0xEC && b <= 0xEF) return 1;
    if (b == 0xF1 || b == 0xF4 || b == 0xF5) return 1;
    if (b == 0xF6 || b == 0xF7) {                                // group3: /0 /1 有 imm
        if (p + 1 >= end) return 0;
        uint8_t grp = (p[1] >> 3) & 7;
        int n = modrmLen(p + 1, (grp == 0) ? 1 : 0,
                         (grp == 1 && !opSize) ? 4 : 0);
        return n <= 0 ? 0 : 1 + n;
    }
    if (b == 0xF8 || b == 0xF9 || b == 0xFA || b == 0xFB || b == 0xFC || b == 0xFD) return 1;
    if (b == 0xFE || b == 0xFF) { int n = modrmLen(p + 1, 0, 0); return n <= 0 ? 0 : 1 + n; }
    return 0;   // 无法识别
}

// ---- IsPaused 槽位候选绑定(第百一十六轮; 声明在 P2dsUi_01_State.inc) ----
// 只做"取虚表槽位 + 可执行校验", 不调用; -1 = 全部候选都放弃.
void PauseSlotBind(int candIdx) {
    g_PauseSlotCandIdx = candIdx;
    IsPausedFn = nullptr;
    g_PauseSlotMismatch = 0;
    if (!g_EngineClient) return;
    if (candIdx < 0 || candIdx >= 4) return;
    const int slot = g_PauseSlotCand[candIdx];
    void* fn = reinterpret_cast<void*>(VMT<uintptr_t>(g_EngineClient, slot));
    if (fn && IsExecutablePtr(fn)) {
        IsPausedFn = reinterpret_cast<FnIsPaused>(fn);
    }
}
