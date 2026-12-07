// ============================================================================
// 第两百二十四轮(玩家「让游戏内 AI 说话时 土豆亮灭或者闪」): 土豆传送枪的嘴部光.
//
// 机制(全在客户端, 不碰服务器, 不用任何联网字段):
//   材质 models/weapons/v_models/v_portalgun/potatOS_vmodel.vmt 里挂了
//   Proxies { LightedMouth { resultVar $selfillumtint } }. 这个代理
//   (game\client\portal2\c_npc_personality_core.cpp:254-322) 每帧读
//   GetGLaDOSActor()->GetBaseAnimating()->GetMouth()->mouthopen
//   (public\mouthinfo.h:69-77: 0 = 闭嘴, 255 = 张嘴), 经 MouthDecay(:20-37)
//   算成 0..1 的灰度系数写进 $selfillumtint 的三个通道.
//   => 写这个字节就是土豆亮/灭/闪. 材质里没有颜色常量, 色相来自 potatOS_vmodel
//   那张贴图(它乘这个灰度); 想改颜色是另一件事, 不在本模块范围.
//
// 哪颗土豆: 只有实体名是 "@glados" / "@actor_potatos" 的才会被
//   c_ai_basenpc.cpp:161-174 认成演员并 ActivateEnvelope(). 客户端拿不到实体名
//   (那要引擎的字符串表, 本插件没有), 所以这里用 CMouthInfo 自己的形状当指纹:
//   m_needsEnvelope(偏移 10) == 1 —— 只有这两个实体被置过位.
//
// 取口型结构: CMouthInfo *C_BaseAnimating::GetMouth() 就是 `return &m_mouth;`
//   (c_baseanimating.h:597 / :872), MSVC 编出来是 `8D 81 disp32 C3`
//   (lea eax,[ecx+disp]; ret). 在实体主虚表里按形状找这个槽, disp 即 m_mouth 偏移.
//   槽号与偏移都不写死, 换 build 照样成立; 一个都对不上就什么都不写.
//
// 不写的时候一律不碰这个字节: 游戏自己在给演员播台词时引擎每帧都会写它
//   (engine\audio\private\snd_mix.cpp:5211-5241), 我们只在想让它亮的时候抢写,
//   收尾时写一次 0 把字节还给引擎.
// ============================================================================
#define P2DS_POTATO_MAX 8
#define P2DS_POTATO_PULSE_MS 110        // 一轮闪烁的时长: 110 ms ≈ 9 次/秒
bool      g_PotatoOn       = true;                     // p2ds_potato on|off 的归一化值
int       g_PotatoIdx[P2DS_POTATO_MAX]  = {0};         // 演员在实体表里的下标
void*     g_PotatoEnt[P2DS_POTATO_MAX]  = {0};         // 上次认下的实体指针(每帧核对)
int       g_PotatoOff[P2DS_POTATO_MAX]  = {0};         // m_mouth 在实体里的偏移(从 lea 读出来)
int       g_PotatoCount    = 0;                        // 认下的演员个数(通常是 1)
ULONGLONG g_PotatoNextScan = 0;                        // 下一次重扫实体表的时刻
ULONGLONG g_PotatoTickMs   = 0;                        // 上一帧的时刻(衰减按时间算, 与帧率无关)
ULONGLONG g_PotatoSpokeMs  = 0;                        // 最近一次"有新字进来"的时刻(停 300 ms 才算说完)
int       g_PotatoPhaseMs  = 0;                        // 锯齿相位 0..P2DS_POTATO_PULSE_MS
int       g_PotatoLastLen  = 0;                        // 上一帧的正文长度(判断有没有新字)
float     g_PotatoGain     = 0.0f;                     // 嘴张开度 0..1(新字进来才回 1)
bool      g_PotatoWrote    = false;                    // 上一帧是不是我们写的(收尾要写回 0)
bool      g_PotatoSaid     = false;                    // 认到演员只在控制台说一次
// client.dll 的映像范围: 虚表槽里的函数指针必须落在这里才算数(与 PlayerMeta.cpp:2818 同一套).
bool PotatoInClientImage(const unsigned char* p) {
    static unsigned char* s_base = nullptr;
    static size_t         s_size = 0;
    static bool           s_done = false;
    if (!s_done) {
        s_done = true;
        HMODULE h = GetModuleHandleA("client.dll");
        if (h) {
            const unsigned char* base = reinterpret_cast<const unsigned char*>(h);
            const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
            if (dos->e_magic == IMAGE_DOS_SIGNATURE) {
                const IMAGE_NT_HEADERS32* nt =
                    reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
                if (nt->Signature == IMAGE_NT_SIGNATURE && nt->OptionalHeader.SizeOfImage > 0x1000) {
                    s_base = const_cast<unsigned char*>(base);
                    s_size = nt->OptionalHeader.SizeOfImage;
                }
            }
        }
    }
    if (!s_base) return false;
    return p >= s_base && p < s_base + s_size;
}

// 在实体主虚表里找 GetMouth 的槽: 形状 `8D 81 disp32 C3`. 找不到返回 -1(调用方一个字节都不写).
int PotatoMouthSlot(void* ent, int* outOff) {
    if (!ent) return -1;
    void*** obj = reinterpret_cast<void***>(ent);
    void**  vt  = reinterpret_cast<void**>(obj[0]);   // 主虚表: IClientUnknown 那张, IClientEntity 自己的追加在后
    if (!vt) return -1;
    // IClientUnknown 有 7 个槽(public\iclientunknown.h:34-40), 之后才是 IClientEntity 的
    // Release(:35) / GetAbsOrigin(:38) / GetAbsAngles(:39) / GetMouth(:41) —— 推到 GetMouth 是 10,
    // 这里不认死号, 从 7 扫到 13 按形状认.
    for (int i = 7; i <= 13; ++i) {
        const unsigned char* fn = reinterpret_cast<const unsigned char*>(vt[i]);
        if (!PotatoInClientImage(fn)) continue;
        if (fn[0] != 0x8D || fn[1] != 0x81) continue;  // lea eax, [ecx + disp32]
        if (fn[6] != 0xC3) continue;                   // 紧接 ret: 函数体就是 `return &m_mouth;`
        int disp = 0;
        memcpy(&disp, fn + 2, sizeof(disp));
        if (disp < 0x40 || disp > 0x4000) continue;    // C_BaseAnimating 的成员, 落在实体对象里
        if (disp & 3) continue;
        if (outOff) *outOff = disp;
        return i;
    }
    return -1;
}

// CMouthInfo 是 #pragma pack(4) 的(public\mouthinfo.h:21/109):
//   +0 mouthopen(byte) / +1 sndcount(byte) / +4 sndavg(int) / +8 m_nVoiceSources(short)
//   / +10 m_needsEnvelope(short) / +12 CVoiceData[4].
bool PotatoNeedsEnvelope(void* ent, int off) {
    short v = 0;
    memcpy(&v, reinterpret_cast<unsigned char*>(ent) + off + 10, sizeof(v));
    return v == 1;
}

// 每帧最多认一次太贵(2048 个下标), 一秒一次就够; 实体换了指针不一致时这一帧不写.
void PotatoRescan() {
    g_PotatoCount = 0;
    if (!g_InLevel) return;
    for (int i = 0; i < 2048 && g_PotatoCount < P2DS_POTATO_MAX; ++i) {
        void* ent = p2dmeta::GetEntityByIndex(i);
        if (!ent) continue;
        int off = 0;
        if (PotatoMouthSlot(ent, &off) < 0) continue;
        if (!PotatoNeedsEnvelope(ent, off)) continue;
        g_PotatoIdx[g_PotatoCount] = i;
        g_PotatoEnt[g_PotatoCount] = ent;
        g_PotatoOff[g_PotatoCount] = off;
        ++g_PotatoCount;
    }
    if (g_PotatoCount > 0 && !g_PotatoSaid) {
        g_PotatoSaid = true;
        char cname[48];
        p2dmeta::GetEntityClassName(g_PotatoEnt[0], cname, sizeof(cname));
        ConsoleMsg("P2DS: potato: actor [%d] %s mouth+0x%X - the gun potato now follows the AI reply\n",
                   g_PotatoIdx[0], cname[0] ? cname : "?", g_PotatoOff[0]);
    }
}

// UiFrameTick 每帧调: 只要还在出新字就按 9 次/秒 满亮<->全灭地闪, 停了 300 ms 就按 14/秒 收干;
// 收干之后写一次 0 把字节还给引擎.
void PotatoTick() {
    if (!g_InLevel) {
        g_PotatoCount  = 0;
        g_PotatoWrote  = false;
        g_PotatoGain   = 0.0f;
        g_PotatoSaid   = false;
        g_PotatoTickMs  = 0;
        g_PotatoSpokeMs = 0;
        g_PotatoPhaseMs = 0;
        return;
    }
    const ULONGLONG now = GetTickCount64();
    // 第两百二十五轮(玩家「闪得更急促」): 衰减改成按真实时间算 —— 原来每帧 ×0.88, 60 帧下是
    // 130 ms 的余辉, 30 帧翻倍, 144 帧几乎没有; 线性 14/秒 则任何帧率都是 71 ms 见底.
    float dt = g_PotatoTickMs ? static_cast<float>(now - g_PotatoTickMs) * 0.001f : 0.016f;
    g_PotatoTickMs = now;
    if (dt > 0.25f) dt = 0.25f;             // 卡顿或切出去回来时不追赶, 最多按 250 ms 算
    if (now >= g_PotatoNextScan) {
        g_PotatoNextScan = now + 1000;
        PotatoRescan();
    }
    if (g_PotatoCount <= 0) { g_PotatoWrote = false; return; }
    const char* reply = p2dsnet::GetChatReply();
    const int len = reply ? static_cast<int>(strlen(reply)) : 0;
    // 第两百二十五轮之二(玩家「闪烁不仅要频率高 还要剧烈一点就是亮度跨越大一点」):
    // 嘴部亮度 = clamp(mouthopen/64) (c_npc_personality_core.cpp:20-37) —— 到 64 就是满亮,
    // 所以写 0..64 就够, 写 255 是白写; 下面按 110 ms 一轮的锯齿推进: 满亮 -> 全灭, 一秒 9 次.
    const bool grew = (g_ChatState == 1 && len > g_PotatoLastLen);
    g_PotatoLastLen = (g_ChatState == 1) ? len : 0;
    if (grew) g_PotatoSpokeMs = now;
    const bool speaking = g_PotatoOn && g_PotatoSpokeMs && (now - g_PotatoSpokeMs < 300);
    if (speaking) {
        g_PotatoPhaseMs = (g_PotatoPhaseMs + static_cast<int>(dt * 1000.0f)) % P2DS_POTATO_PULSE_MS;
        const float ph = static_cast<float>(g_PotatoPhaseMs) / static_cast<float>(P2DS_POTATO_PULSE_MS);
        g_PotatoGain = (ph < 0.3f) ? 1.0f : 1.0f - (ph - 0.3f) / 0.7f;   // 前 30% 满亮, 其余一路掉到 0
    } else {
        g_PotatoPhaseMs = 0;
        g_PotatoGain -= dt * 14.0f;          // 说完之后 71 ms 收干
        if (g_PotatoGain < 0.01f) g_PotatoGain = 0.0f;
    }
    if (!g_PotatoOn) g_PotatoGain = 0.0f;    // 关开关也走收尾: 否则字节停在最后一帧的值
    const bool active = (g_PotatoGain > 0.0f);
    if (!active && !g_PotatoWrote) return;   // 不亮的时候一个字节都不碰: 游戏自己的台词还在写它
    const unsigned char v = active ? static_cast<unsigned char>(g_PotatoGain * 64.0f + 0.5f) : 0;
    for (int i = 0; i < g_PotatoCount; ++i) {
        void* ent = p2dmeta::GetEntityByIndex(g_PotatoIdx[i]);
        if (ent != g_PotatoEnt[i]) continue;               // 换了实体 -> 等下次重扫
        if (!PotatoNeedsEnvelope(ent, g_PotatoOff[i])) continue;
        reinterpret_cast<unsigned char*>(ent)[g_PotatoOff[i]] = v;   // +0 = mouthopen
    }
    g_PotatoWrote = active;
}

// ---- p2ds_potato: 开关 + 只读探针 -----------------------------------------
void PotatoPrintState() {
    ConsoleMsg("P2DS: potato: %s - %d mouth-shaped actor(s) on this map\n",
               g_PotatoOn ? "ON" : "OFF", g_PotatoCount);
    for (int i = 0; i < g_PotatoCount; ++i) {
        void* ent = p2dmeta::GetEntityByIndex(g_PotatoIdx[i]);
        if (!ent) continue;
        char cname[48];
        p2dmeta::GetEntityClassName(ent, cname, sizeof(cname));
        const unsigned char* mouth = reinterpret_cast<const unsigned char*>(ent) + g_PotatoOff[i];
        unsigned char open = mouth[0];
        int  sndavg = 0;
        short nsrc = 0;
        memcpy(&sndavg, mouth + 4, sizeof(sndavg));
        memcpy(&nsrc,   mouth + 8, sizeof(nsrc));
        ConsoleMsg("P2DS: potato:   [%d] %-20s mouth+0x%X mouthopen=%d sndavg=%d voices=%d\n",
                   g_PotatoIdx[i], cname[0] ? cname : "?", g_PotatoOff[i],
                   static_cast<int>(open), sndavg, static_cast<int>(nsrc));
    }
    if (g_PotatoCount == 0) {
        ConsoleMsg("P2DS: potato: none - either this map has no @glados / @actor_potatos, or the "
                   "GetMouth shape changed (then nothing is written at all)\n");
    }
}

void CmdPotato(const CCommand& args) {
    const char* a = (args.ArgC() >= 2) ? args.Arg(1) : nullptr;
    if (a && (_stricmp(a, "on") == 0 || strcmp(a, "1") == 0))  { g_PotatoOn = true;  g_PotatoSaid = false; }
    if (a && (_stricmp(a, "off") == 0 || strcmp(a, "0") == 0)) { g_PotatoOn = false; }
    g_PotatoNextScan = 0;   // 让下一次 tick 立刻重扫(刚进图 / 刚换图时用)
    PotatoPrintState();
}

// ---- 只读探针: 客户端能不能摸到土豆材质里的 $selfillumtint ------------------
// 第两百二十五轮之三(玩家「如果我想加一个蓝光的效果可以吗」-> 先做只读探针):
// 只回答一件事 —— 能不能从我们这边拿到 materialsystem 的 IMaterialSystem, 并且从
// potatOS_vmodel 里找到 $selfillumtint; 一个数值都不改, 摸不到就当场停手.
// 槽号来自 Portal 2 自己的源码树: public/materialsystem/imaterialsystem.h:680-963
//   (IMaterialSystem: IAppSystem 的 5 个槽之后数到 FindMaterial = 78),
// public/materialsystem/imaterial.h:460-492 (IMaterial: GetName = 0, FindVar = 11),
// public/materialsystem/imaterialvar.h (IMaterialVar: IsDefined = 18, GetVecValueInternal = 30).
// 每次调用前都用 materialsystem.dll 的 .text 范围校验函数指针, 对不上就不调 —— 宁可查不出,
// 也不拿错槽号去打一个陌生函数.
typedef void* (*PotatoCreateInterfaceFn)(const char*, int*);
typedef void* (__thiscall* PotatoFindMaterialFn)(void*, const char*, const char*, bool, const char*);
typedef const char* (__thiscall* PotatoGetNameFn)(void*);
typedef void* (__thiscall* PotatoFindVarFn)(void*, const char*, bool*, bool);
typedef bool (__thiscall* PotatoIsDefinedFn)(void*);
typedef void (__thiscall* PotatoGetVecFn)(void*, float*, int);

bool PotatoTextRange(HMODULE h, unsigned char** base, size_t* size) {
    unsigned char* p = reinterpret_cast<unsigned char*>(h);
    const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(p);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const IMAGE_NT_HEADERS32* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(p + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        if (memcmp(sec[i].Name, ".text", 6) == 0) {
            *base = p + sec[i].VirtualAddress;
            *size = sec[i].Misc.VirtualSize;
            return (*size > 0x1000);
        }
    }
    return false;
}

bool PotatoPtrInText(const void* p, const unsigned char* base, size_t size) {
    const unsigned char* q = reinterpret_cast<const unsigned char*>(p);
    return q && q >= base && q < base + size;
}

// 第两百二十五轮之四(2026-12-05 实测): slot 78 = 0x267AE9F0 落在 materialsystem.dll 之外 —— 原来那条
// "函数指针必须在 materialsystem.dll 的 .text 里"的安全网把正常情况也拒了. Portal 2 的材质系统可以被别的
// 模块接管或挂钩(vtable 槽指向别的 dll, 例如 SAR), 所以判据改成"必须是某个已加载模块里的可执行页",
// 并且把模块名 + 偏移打出来 —— 这样既不会误拒, 又能先看清是谁在实现这个槽.
bool PotatoModuleOwner(const void* p, char* name, size_t nameSize, void** base, size_t* imageSize) {
    HMODULE h = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCSTR>(p), &h) || !h) return false;
    char full[MAX_PATH];
    const DWORD n = GetModuleFileNameA(h, full, MAX_PATH);
    if (!n) return false;
    const char* leaf = full;
    for (DWORD i = 0; i < n; ++i) {
        if (full[i] == '\\' || full[i] == '/') leaf = full + i + 1;
    }
    snprintf(name, nameSize, "%s", leaf);
    if (base) *base = reinterpret_cast<void*>(h);
    if (imageSize) {
        size_t sz = 0;
        const unsigned char* img = reinterpret_cast<const unsigned char*>(h);
        const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(img);
        if (dos->e_magic == IMAGE_DOS_SIGNATURE) {
            const IMAGE_NT_HEADERS32* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(img + dos->e_lfanew);
            if (nt->Signature == IMAGE_NT_SIGNATURE) sz = nt->OptionalHeader.SizeOfImage;
        }
        *imageSize = sz;
    }
    return true;
}

bool PotatoIsCode(const void* p) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(p, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
    if (mbi.Type != MEM_IMAGE) return false;
    const DWORD prot = mbi.Protect & 0xFF;
    return prot == PAGE_EXECUTE || prot == PAGE_EXECUTE_READ ||
           prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY;
}

// 目标指针是否落在已提交且可读的页里 —— 专门拦"虚调用返回垃圾指针"那类(0xFFFF 被当成对象解引用)
bool PotatoReadable(const void* p) {
    if (!p || reinterpret_cast<size_t>(p) < 0x10000) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(p, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
    if (mbi.State != MEM_COMMIT) return false;
    const DWORD prot = mbi.Protect & 0xFF;
    return prot == PAGE_READONLY || prot == PAGE_READWRITE || prot == PAGE_WRITECOPY ||
           prot == PAGE_EXECUTE_READ || prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY;
}

// 校验并打印一个 vtable 槽: 只有落在 materialsystem.dll 自己的代码段里才允许调用.
// 第两百二十五轮之五(2026-12-05 23:41 教训): slot 78 已被别的模块接管, 我们按猜的签名调过去,
// 返回值 0xFFFF 又被咱们当成 IMaterial 裸解引用 —— 崩在 paint 线程. 打印 owner 只用于取证, 不改变拒绝.
bool PotatoSlotOk(const char* what, const void* fn) {
    char   name[MAX_PATH] = "?";
    void*  base           = nullptr;
    size_t imgSize        = 0;
    if (!PotatoModuleOwner(fn, name, sizeof(name), &base, &imgSize) || !PotatoIsCode(fn)) {
        ConsoleMsg("P2DS: mat: %s = %p is not code in a loaded module - refused\n", what, fn);
        return false;
    }
    ConsoleMsg("P2DS: mat: %s = %p in %s+0x%X (image 0x%X)\n", what, fn, name,
               static_cast<unsigned>(reinterpret_cast<const unsigned char*>(fn) -
                                     reinterpret_cast<const unsigned char*>(base)),
               static_cast<unsigned>(imgSize));
    if (_stricmp(name, "materialsystem.dll") != 0) {
        ConsoleMsg("P2DS: mat: %s belongs to %s - NOT called (only materialsystem's own slots are safe)\n",
                   what, name);
        return false;
    }
    return true;
}

void CmdPotatoMat(const CCommand& args) {
    (void)args;
    HMODULE hMat = GetModuleHandleA("materialsystem.dll");
    unsigned char* tbase = nullptr;
    size_t         tsize = 0;
    if (!hMat || !PotatoTextRange(hMat, &tbase, &tsize)) {
        ConsoleMsg("P2DS: mat: materialsystem.dll not loaded (or no .text) - probe skipped\n");
        return;
    }
    PotatoCreateInterfaceFn ci = reinterpret_cast<PotatoCreateInterfaceFn>(
        reinterpret_cast<void*>(GetProcAddress(hMat, "CreateInterface")));
    if (!ci) {
        ConsoleMsg("P2DS: mat: materialsystem.dll has no CreateInterface export - probe skipped\n");
        return;
    }
    void* ims = ci("VMaterialSystem080", nullptr);
    ConsoleMsg("P2DS: mat: materialsystem .text %p+0x%X; VMaterialSystem080 -> %p\n",
               static_cast<void*>(tbase), static_cast<unsigned>(tsize), ims);
    if (!ims) return;

    void** vmt = *reinterpret_cast<void***>(ims);
    ConsoleMsg("P2DS: mat: vtable %p\n", static_cast<void*>(vmt));
    if (!PotatoSlotOk("slot 78 (FindMaterial)", vmt[78])) return;

    const char* want = "models/weapons/v_models/v_portalgun/potatOS_vmodel";
    void* mat = nullptr;
    __try {
        mat = reinterpret_cast<PotatoFindMaterialFn>(vmt[78])(ims, want, "Model textures", false, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ConsoleMsg("P2DS: mat: FindMaterial raised - vtable does not match this build, stopped\n");
        return;
    }
    if (!mat) {
        ConsoleMsg("P2DS: mat: FindMaterial('%s') -> null (not loaded yet: run it inside a level)\n", want);
        return;
    }

    if (!PotatoReadable(mat)) {
        ConsoleMsg("P2DS: mat: FindMaterial('%s') -> %p is not a readable object - stopped (wrong slot)\n", want, mat);
        return;
    }
    void** mvmt = *reinterpret_cast<void***>(mat);
    if (!PotatoSlotOk("IMaterial slot 0 (GetName)", mvmt[0])) return;
    if (!PotatoSlotOk("IMaterial slot 11 (FindVar)", mvmt[11])) return;
    const char* name  = nullptr;
    bool        found = false;
    void*       var   = nullptr;
    __try {
        name = reinterpret_cast<PotatoGetNameFn>(mvmt[0])(mat);
        var  = reinterpret_cast<PotatoFindVarFn>(mvmt[11])(mat, "$selfillumtint", &found, false);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ConsoleMsg("P2DS: mat: IMaterial calls raised - stopped\n");
        return;
    }
    ConsoleMsg("P2DS: mat: IMaterial %p name '%s'\n", mat, name ? name : "?");
    if (!name || _stricmp(name, want) != 0) {
        ConsoleMsg("P2DS: mat: name mismatch - the slot guess is wrong for this build, stopping\n");
        return;
    }
    if (!var || !found) {
        ConsoleMsg("P2DS: mat: $selfillumtint NOT found - a blue tint would need a material swap\n");
        return;
    }

    if (!PotatoReadable(var)) {
        ConsoleMsg("P2DS: mat: FindVar returned %p which is not a readable object - stopped\n", var);
        return;
    }
    void** vvmt = *reinterpret_cast<void***>(var);
    if (!PotatoSlotOk("IMaterialVar slot 18 (IsDefined)", vvmt[18])) return;
    if (!PotatoSlotOk("IMaterialVar slot 30 (GetVecValueInternal)", vvmt[30])) return;
    bool  defined = false;
    float vec[4]  = {0.0f, 0.0f, 0.0f, 0.0f};
    __try {
        defined = reinterpret_cast<PotatoIsDefinedFn>(vvmt[18])(var);
        reinterpret_cast<PotatoGetVecFn>(vvmt[30])(var, vec, 3);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ConsoleMsg("P2DS: mat: IMaterialVar calls raised - stopped\n");
        return;
    }
    ConsoleMsg("P2DS: mat: $selfillumtint %p defined=%d vec=(%.3f %.3f %.3f) - read-only, nothing changed\n",
               var, defined ? 1 : 0, vec[0], vec[1], vec[2]);
}

struct PotatoCmdDef {
    const char*        name;
    FnCommandCallback  fn;
    const char*        help;
    ConCommand*        cmd;
};

PotatoCmdDef g_PotatoCmds[] = {
    { "p2ds_potato", &CmdPotato,
      "p2ds_potato [on|off] - let the potato on the portal gun glow while the AI reply streams in (uses the game's own LightedMouth proxy: writes CMouthInfo.mouthopen of the @actor_potatos / @glados actor; read-only probe when run without arguments)",
      nullptr },
    { "p2ds_potato_mat", &CmdPotatoMat,
      "p2ds_potato_mat - read-only probe: can the plugin reach $selfillumtint of potatOS_vmodel (find material, find var, print value; changes nothing)",
      nullptr },
};

const int g_PotatoCmdCount = static_cast<int>(sizeof(g_PotatoCmds) / sizeof(g_PotatoCmds[0]));

void PotatoRegisterCmds(void* cvar) {
    if (!cvar || !RegisterConCommand || !g_RealConCmdVTable) return;
    for (int i = 0; i < g_PotatoCmdCount; ++i) {
        PotatoCmdDef& e = g_PotatoCmds[i];
        if (e.cmd) continue;
        e.cmd = new ConCommand(e.name, e.fn, e.help, FCVAR_NONE);
        *(void**)e.cmd = g_RealConCmdVTable;
        RegisterConCommand(cvar, e.cmd);
    }
}

void PotatoUnregisterCmds(void* cvar) {
    if (!cvar || !UnregisterConCommand) return;
    for (int i = 0; i < g_PotatoCmdCount; ++i) {
        if (g_PotatoCmds[i].cmd) UnregisterConCommand(cvar, g_PotatoCmds[i].cmd);
    }
}

void PotatoDeleteCmds() {
    for (int i = 0; i < g_PotatoCmdCount; ++i) {
        delete g_PotatoCmds[i].cmd;
        g_PotatoCmds[i].cmd = nullptr;
    }
}
