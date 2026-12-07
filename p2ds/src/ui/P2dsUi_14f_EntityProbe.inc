// ============================================================================
// 第百七十八轮(玩家 m04421): p2ds_ent —— 实体数据探针
//
// 玩家原话: "加一个指令 用于获取实体数据 获取这个实体的坐标 角度 甚至 Solid
// CollisionGroup 等很隐蔽的数据".  数据全在 PlayerMeta(实体表 + 网络表), 这里只做
// 两件事: ① 选出"看哪个实体"(准星指向要屏幕投影, 只有 UI 侧有); ② 把选择交给
// p2dmeta::DumpEntity.  零 hook、零写入.
// ============================================================================

// 第百八十一轮: 实体标签(客户端版 ent_text)的开关与当前目标
bool      g_EntLabelOn   = false;
int       g_EntLabelIdx  = -1;
ULONGLONG g_EntLabelNext = 0;

// 准星指向: 屏幕上离屏幕中心最近、且不超过 120 px 的实体. 只扫本地玩家 800 u 内的,
// 否则一次命令要投影几千次(每次都是一次引擎虚调用).
int EntityAimIndex() {
    if (!g_InLevel) return -1;
    float me[3] = {0.0f, 0.0f, 0.0f};
    if (!p2dmeta::GetLocalPos(&me[0], &me[1], &me[2])) return -1;
    const float cx = g_ScrW * 0.5f;
    const float cy = g_ScrH * 0.5f;
    const float maxPx = static_cast<float>(S(120.0f));   // S() 返回 int: 不转就是 C4244
    const float maxD  = maxPx * maxPx;
    const float near2 = 800.0f * 800.0f;
    const int saveHold = g_SpriteEngHoldIdx;   // 借用精灵的"上次成功值"槽位, 扫完还回去
    g_SpriteEngHoldIdx = 0;
    int   best  = -1;
    float bestD = maxD;
    for (int i = 0; i < 2047; ++i) {
        void* ent = p2dmeta::GetEntityByIndex(i);
        if (!ent) continue;
        float o[3];
        if (!p2dmeta::ReadEntityOrigin(ent, o)) continue;
        const float dx = o[0] - me[0], dy = o[1] - me[1], dz = o[2] - me[2];
        if (dx * dx + dy * dy + dz * dz > near2) continue;
        float sx = 0.0f, sy = 0.0f;
        if (!SpriteEngScreenPos(o, &sx, &sy)) continue;
        if (sx < 0.0f || sy < 0.0f || sx >= static_cast<float>(g_ScrW) ||
            sy >= static_cast<float>(g_ScrH)) continue;
        const float ddx = sx - cx, ddy = sy - cy;
        const float d = ddx * ddx + ddy * ddy;
        if (d < bestD) { bestD = d; best = i; }
    }
    g_SpriteEngHoldIdx = saveHold;
    return best;
}

void EntityPrintUsage() {
    ConsoleMsg("P2DS: ent: p2ds_ent [spec] [all]\n");
    ConsoleMsg("P2DS: ent:   (no spec)            you\n");
    ConsoleMsg("P2DS: ent:   <index>               entity index 0..2047\n");
    ConsoleMsg("P2DS: ent:   near[:radius]         closest entity to you (radius in units, optional)\n");
    ConsoleMsg("P2DS: ent:   aim                   whatever is under the crosshair (within 120 px)\n");
    ConsoleMsg("P2DS: ent:   <class substring>     first client class whose name contains it, e.g. floor_button\n");
    ConsoleMsg("P2DS: ent:   list [filter]         every class alive on this map, with counts\n");
    ConsoleMsg("P2DS: ent:   raw [spec]            read-only probe: measure the recv-prop layout of that entity\n");
    ConsoleMsg("P2DS: ent:   overlay [spec]        read-only: engine vtable candidates for clearing an overlay bind proxy\n");
    ConsoleMsg("P2DS: ent:   overlay clear [spec] <slot>  clear the bind proxy, then ent_remove will not crash\n");
    ConsoleMsg("P2DS: ent:   overlay guard [0|1]      auto repair (default on): deleting an accessor clears its binding by itself\n");
    ConsoleMsg("P2DS: ent:   label [0|1]           draw the class name + position above the aimed entity (client-side ent_text)\n");
    ConsoleMsg("P2DS: ent:   add \"all\"             walk every networked field (up to 300 lines)\n");
}

void CmdEntityProbe(const CCommand& args) {
    const char* spec = (args.ArgC() >= 2) ? args.Arg(1) : nullptr;
    const char* arg2 = (args.ArgC() >= 3) ? args.Arg(2) : nullptr;
    const bool all = (arg2 != nullptr && strcmp(arg2, "all") == 0);

    if (spec == nullptr || spec[0] == '\0') {
        if (p2dmeta::DumpEntity(nullptr, all) < 0) {
            ConsoleMsg("P2DS: ent: no local player (are you in a level?)\n");
        }
        return;
    }
    if (strcmp(spec, "help") == 0 || strcmp(spec, "?") == 0) { EntityPrintUsage(); return; }
    if (strcmp(spec, "list") == 0) {
        char buf[2048];
        const int n = p2dmeta::ScanEntityClasses(arg2, buf, sizeof(buf));
        if (n < 0) { ConsoleMsg("P2DS: ent: entity list not available\n"); return; }
        ConsoleMsg("P2DS: ent: %d class(es) alive on this map: %s\n", n, buf[0] ? buf : "<none>");
        return;
    }
    if (strcmp(spec, "label") == 0) {
        const bool on = (arg2 == nullptr) ? !g_EntLabelOn : (arg2[0] == '1');
        g_EntLabelOn = on;
        g_EntLabelIdx = -1;
        ConsoleMsg("P2DS: ent: label %s - %s\n", on ? "ON" : "OFF",
                   on ? "drawing class name + position above whatever is under the crosshair"
                      : "stopped");
        return;
    }
    if (strcmp(spec, "overlay") == 0) {
        // 第百八十三轮: 删 info_overlay_accessor 之前先清掉引擎那边的绑定指针
        // 第百八十四轮: 自动修补(默认开) —— 删的时候钩子自己清; 这里也能开关与看状态
        if (arg2 != nullptr && strcmp(arg2, "guard") == 0) {
            if (args.ArgC() >= 4) {
                const char* v = args.Arg(3);
                p2dmeta::OverlayGuardSetEnabled(!(strcmp(v, "0") == 0 || _stricmp(v, "off") == 0));
            }
            ConsoleMsg("P2DS: ent: overlay guard %s - %d accessor hook(s) installed, %d binding(s) cleared before deletion\n",
                       p2dmeta::OverlayGuardEnabled() ? "ON" : "OFF",
                       p2dmeta::OverlayGuardCount(), p2dmeta::OverlayGuardClears());
            return;
        }
        char tmp[16];
        const bool clear = (arg2 != nullptr && strcmp(arg2, "clear") == 0);
        const char* who = clear ? ((args.ArgC() >= 4) ? args.Arg(3) : nullptr) : arg2;
        const char* slotArg = clear ? ((args.ArgC() >= 5) ? args.Arg(4) : nullptr) : nullptr;
        if (who == nullptr) {
            const int idx = EntityAimIndex();
            if (idx < 0) { ConsoleMsg("P2DS: ent: overlay: nothing under the crosshair\n"); return; }
            snprintf(tmp, sizeof(tmp), "%d", idx);
            who = tmp;
        }
        if (clear) p2dmeta::EntOverlayClear(who, slotArg);
        else       p2dmeta::EntOverlayProbe(who);
        return;
    }
    if (strcmp(spec, "raw") == 0) {
        // 第百八十轮: 只读量一次网络表结构(玩家 m04556 的 all 输出里类型/偏移有错位迹象)
        p2dmeta::EntDumpRecvLayout(arg2);
        return;
    }
    if (strcmp(spec, "aim") == 0) {
        const int idx = EntityAimIndex();
        if (idx < 0) {
            ConsoleMsg("P2DS: ent: aim: nothing under the crosshair within %d px\n", S(120.0f));
            return;
        }
        char tmp[16];
        snprintf(tmp, sizeof(tmp), "%d", idx);
        ConsoleMsg("P2DS: ent: aim -> [%d]\n", idx);
        p2dmeta::DumpEntity(tmp, all);
        return;
    }
    if (p2dmeta::DumpEntity(spec, all) < 0) {
        ConsoleMsg("P2DS: ent: nothing matches \"%s\" (p2ds_ent list shows what is alive here)\n", spec);
    }
}

// ---- 注册(与 14c / 14e 同一套: 自建 ConCommand, 卸载时注销并释放) -----------------

struct EntCmdDef {
    const char*        name;
    FnCommandCallback  fn;
    const char*        help;
    ConCommand*        cmd;
};

EntCmdDef g_EntCmds[] = {
    { "p2ds_ent", &CmdEntityProbe,
      "p2ds_ent [spec] [all] - dump one entity (origin, angles, flags, collision group, solid flags, model, owner): spec = (none) you | index | near[:radius] | aim | class substring; list = every class alive; add all to walk the whole network table; overlay [clear <spec> <slot>] = repair an info_overlay_accessor before ent_remove; overlay guard [0|1] = auto repair (default on, guard 0 turns it off)",
      nullptr },
};

const int g_EntCmdCount = (int)(sizeof(g_EntCmds) / sizeof(g_EntCmds[0]));

void EntRegisterCmds(void* cvar) {
    if (!cvar || !RegisterConCommand || !g_RealConCmdVTable) return;
    for (int i = 0; i < g_EntCmdCount; ++i) {
        EntCmdDef& e = g_EntCmds[i];
        if (e.cmd) continue;
        e.cmd = new ConCommand(e.name, e.fn, e.help, FCVAR_NONE);
        *(void**)e.cmd = g_RealConCmdVTable;
        RegisterConCommand(cvar, e.cmd);
    }
}

void EntUnregisterCmds(void* cvar) {
    if (!cvar || !UnregisterConCommand) return;
    for (int i = 0; i < g_EntCmdCount; ++i) {
        if (g_EntCmds[i].cmd) UnregisterConCommand(cvar, g_EntCmds[i].cmd);
    }
}

void EntDeleteCmds(void) {
    for (int i = 0; i < g_EntCmdCount; ++i) {
        delete g_EntCmds[i].cmd;
        g_EntCmds[i].cmd = nullptr;
    }
}

// ============================================================================
// 第百八十一轮(玩家 m04589「起源引擎底层给了一个调试指令 可以参考 ent_text」):
// 客户端版 ent_text —— 在准星指着的实体头顶贴两行字(类名 + 坐标).
//
// 为什么不是直接调那个指令: 参考实现里 ent_text 只是 SetDebugBits(...OVERLAY_TEXT_BIT)
// (game/server/baseentity.cpp:5722), 真正的绘制在服务端 CBaseEntity::DrawDebugTextOverlays
// (:1343 起) —— 客户端的 game/client 里没有基类版本. 它用的 GetFlags/GetEffects/
// BlocksLOS/GetModelName 全是服务端字段, 客户端根本收不到.
// 所以这里只画客户端确实有的: 客户端类名 + m_vecOrigin(网络表) + 屏幕上投影位置.
// ============================================================================


// 200 ms 重选一次: EntityAimIndex 要扫 2047 个下标, 每帧跑没必要.
void EntLabelTick() {
    if (!g_EntLabelOn || !g_InLevel) { g_EntLabelIdx = -1; return; }
    const ULONGLONG now = GetTickCount64();
    if (now < g_EntLabelNext) return;
    g_EntLabelNext = now + 200;
    g_EntLabelIdx = EntityAimIndex();
}

void DrawEntLabel() {
    if (!g_EntLabelOn || !g_InLevel || g_EntLabelIdx < 0) return;
    if (!g_Font || !g_Surface) return;
    void* ent = p2dmeta::GetEntityByIndex(g_EntLabelIdx);
    if (!ent) { g_EntLabelIdx = -1; return; }
    float o[3];
    if (!p2dmeta::ReadEntityOrigin(ent, o)) return;
    float sx = 0.0f, sy = 0.0f;
    const int saveHold = g_SpriteEngHoldIdx;
    g_SpriteEngHoldIdx = 0;
    const bool ok = SpriteEngScreenPos(o, &sx, &sy);
    g_SpriteEngHoldIdx = saveHold;
    if (!ok) return;
    if (sx < 0.0f || sy < 0.0f || sx >= static_cast<float>(g_ScrW) ||
        sy >= static_cast<float>(g_ScrH)) return;

    char cname[48];
    p2dmeta::GetEntityClassName(ent, cname, sizeof(cname));
    float ang[3];
    // 第百八十二轮(玩家 m04643「只显示了一行坐标」): 合成一行 —— 类名 + 坐标 + 朝向角.
    // 两行时上面那行容易被顶出屏幕或被下面那行压掉, 一行反而信息不缺.
    char l1[192];
    if (p2dmeta::ReadEntityAngles(ent, ang)) {
        snprintf(l1, sizeof(l1), Tr("[%d] %s  %.1f %.1f %.1f  ang %.0f %.0f %.0f"),
                 g_EntLabelIdx, cname[0] ? cname : "?",
                 o[0], o[1], o[2], ang[0], ang[1], ang[2]);
    } else {
        snprintf(l1, sizeof(l1), "[%d] %s  %.1f %.1f %.1f",
                 g_EntLabelIdx, cname[0] ? cname : "?", o[0], o[1], o[2]);
    }

    const int tall = (g_FontBaseTall > 0) ? g_FontBaseTall : 16;
    const int pad  = S(4.0f);
    int x = static_cast<int>(sx) - MeasureUiText(l1, tall) / 2;
    int y = static_cast<int>(sy) - tall - S(10.0f);
    if (x < pad) x = pad;
    if (x + MeasureUiText(l1, tall) > g_ScrW - pad) x = g_ScrW - pad - MeasureUiText(l1, tall);
    if (y < pad) y = static_cast<int>(sy) + S(10.0f);
    DrawText(x + 1, y + 1, UiRgb(0, 0, 0, 200), l1);
    DrawText(x, y, UiRgb(255, 235, 120, 240), l1);
}
