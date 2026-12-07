
// ============================================================================
// IPanel::PaintTraverse 钩子(回退绘制 + 信号采集)
//
// 闪烁结构性主因: VGUI 面板重绘是脏标记驱动——静止菜单/暂停/控制台聚焦时
// 目标面板根本不被遍历, 面板驱动绘制必然时有时无(节流/阈值调参只能减轻).
// 治本由 IEngineVGui::Paint 钩子承担(引擎每帧必调), 本钩子平时只做信号采集:
//   面板名采样、目标面板识别、g_PauseSeenTick 刷新(IsPauseActive 的第二信号).
// 仅当 Paint 钩子未验证/被判坏(PaintPathActive()==false)时才走回退绘制路径.
// ============================================================================
void __fastcall Hooked_PaintTraverse(void* thisptr, void* /*edx*/,
                                     unsigned long panel,
                                     bool forceRepaint, bool allowForce) {
    p2dscrash::SetThreadTag("paint");
    p2dscrash::SetStage("Panel::PaintTraverse (hook entry)");
    // 第百二十八轮: 总闸关掉时我们连一笔都不画, 只把调用透传给引擎
    // (p2ds_ui_status 0 就是用它判断"菜单坏是不是我们造成的").
    if (!g_UiHooksEnabled) {
        if (OriginalPaintTraverse) OriginalPaintTraverse(thisptr, panel, forceRepaint, allowForce);
        return;
    }
    if (OriginalPaintTraverse) {
        OriginalPaintTraverse(thisptr, panel, forceRepaint, allowForce);
    }

    if (!g_Surface) return;

    // 取证统计与回复轮询(无条件): 面板遍历驱动下静止场景遍历稀疏,
    // 回复轮询挂在无条件路径保证不饿死(PollChat 幂等, 与 GameFrame/Paint 路径多路轮询安全).
    StatsTick();
    ++g_StatTraverseHits;
    // 第两百零八轮: 告诉 PollChat 这次是从绘制钩子进来的 —— 含 <<CMD:>> 的回复要留给
    // 服务器帧那条路径(shell 命令在调用线程同步等最长 15 秒, 在这条栈上会整机卡住).
    g_PollInPaint = true;
    PollChat();
    g_PollInPaint = false;
    // 第百九十四轮: 每个绘制帧的边界先记下"上一帧还是好的".
    // 第两百零八轮: 整堆校验压到 10 秒一次 —— HeapValidate 全程持堆锁, 每帧翻一满是真卡顿.
    static ULONGLONG s_LastPaintHeapCheck = 0;
    const ULONGLONG nowHeapCheck = GetTickCount64();
    if (nowHeapCheck - s_LastPaintHeapCheck >= 10000) {
        s_LastPaintHeapCheck = nowHeapCheck;
        p2dsheap::CheckStage("paint frame");
    }

    // 场景判定(与绘制门控一致): 主菜单 / 暂停 / 游玩.
    // 暂停用 IsPauseActive()(simulating + 暂停面板出现双信号), 见函数注释.
    ULONGLONG nowHook = GetTickCount64();
    bool pauseActive = IsPauseActive();
    bool menuScene   = InMenuScene();

    // 识别目标面板: 只画在顶层/暂停菜单/主菜单这几个全屏面板上
    // (既保证置顶, 又避免在小面板的裁剪区域内画出残缺界面)
    bool isTarget = false;
    bool menuMatch = false;   // 当前面板属于主菜单面板族(mainmenu/background/gameui)
    if (panel == g_TopPanel || panel == g_PausePanel || panel == g_MenuPanel) {
        if (menuScene) {
            menuMatch = true;
        } else if (pauseActive) {
            isTarget = (panel == g_PausePanel);
            if (isTarget) g_PauseSeenTick = nowHook;
        } else {
            isTarget = (panel == g_TopPanel);
        }
    }
    if (!isTarget && !menuMatch && PanelGetName) {
        const char* name = PanelGetName(thisptr, panel);
        if (name) {
            // 记录最近面板名(诊断用)
            snprintf(g_PanelNames[g_PanelNameIdx % 8], 64, "%s", name);
            g_PanelNameIdx++;

            bool isTop   = NameContains(name, "MatSystemTopPanel");
            bool isPause = NameContains(name, "pause") || NameContains(name, "gamemenu");
            bool isMenu  = NameContains(name, "mainmenu") || NameContains(name, "background") ||
                           NameContains(name, "gameui");
            // 2026-08-21: 控制台面板可能名字里含 gameui 之类子串被误判为菜单面板,
            // 污染 stableTop -> 打开控制台时闪烁. 排除 console 名字的面板.
            if (NameContains(name, "console") || NameContains(name, "Console")) {
                isMenu = false;
            }
            if (isTop) g_TopPanel = panel;
            if (isPause) {
                g_PausePanel = panel;
                g_PauseSeenTick = nowHook;   // 暂停菜单面板正在绘制 = 暂停中(版本无关信号)
            }
            if (isMenu) g_MenuPanel = panel;

            if (menuScene && isMenu) {
                menuMatch = true;
            } else if (pauseActive) {
                isTarget = isPause;
            } else {
                isTarget = isTop;
            }
        }
    }

    if (menuMatch || isTarget) ++g_StatMatchHits;

    // 治本模式: IEngineVGui::Paint 钩子已验证 -> 绘制每帧在 Paint 路径完成,
    // 这里只做信号采集(面板识别/pause 信号刷新), 直接返回.
    if (PaintPathActive()) return;

    // ---- 回退绘制路径(仅在 Paint 钩子不可用时; 逻辑 = 原面板驱动绘制 + QPC 节流) ----
    long long nowUs = NowQpcUs();

    // 主菜单: 稳定双目标绘制(2026-08-20 终局; 2026-08-21 两处修正)——
    // ①帧边界判定用 QueryPerformanceCounter(GetTickCount 分辨率 15.6ms 与
    //   16ms 阈值几乎相等, 60fps 下隔帧漂移 -> 目标①时画时不画 -> 闪烁);
    // ②连续两帧相同的"最后匹配面板"(= 稳定顶层, 保证置顶显示; 悬停驱动的
    //   临时面板会破坏稳定性, 未连续两帧一致前不画它, 从根源消除闪烁).
    if (menuScene && menuMatch) {
        if (nowUs - g_MenuCycleQpc >= 16000) {   // 新帧边界(16ms, QPC 微秒稳定)
            g_MenuCycleQpc = nowUs;
            if (g_MenuLastSeen != 0 && g_MenuLastSeen == g_MenuPrevLast) {
                g_MenuStableTop = g_MenuLastSeen;
            }
            g_MenuPrevLast = g_MenuLastSeen;
            g_MenuLastSeen = panel;
            isTarget = true;                    // 目标 ①: 帧内第一个匹配面板
        } else {
            isTarget = (panel == g_MenuStableTop);   // 目标 ②: 稳定顶层面板
            g_MenuLastSeen = panel;
        }
    }

    // 暂停: 每 16ms 只画一次(暂停菜单有父面板 + 选项卡等子面板, 名字都含 pause,
    // 子面板带局部变换/裁剪, 在其上绘制会产生"残缺渲染进选项卡"). 主菜单已固定
    // 单一面板无需守卫. 节流判定 QPC 微秒(GetTickCount 分辨率陷阱, 见 12.7-13).
    if (isTarget && pauseActive && g_InLevel) {
        if (nowUs - g_LastDrawUs < 16000) {
            isTarget = false;
        } else {
            g_LastDrawUs = nowUs;
        }
    }

    if (!isTarget) {
        // 回退: 尚未识别出任何目标面板(或主菜单里始终匹配不到菜单面板)时,
        // 节流绘制每帧第一个面板——保证任何场景都至少有一处绘制.
        // (2026-08-22: 删除原"250ms 未见暂停面板就画 TopPanel"的消失帧分支——
        //  它只依据面板重绘节律触发, 暂停菜单静止时把 UI 画到被菜单盖住的底层,
        //  是"暂停+控制台"闪烁的消失帧制造者而非保护者; 暂停刚结束的短暂宽限期
        //  可见性由 IsPauseActive 600ms 宽限自身覆盖.)
        bool anyFound = (g_TopPanel != 0 || g_PausePanel != 0 || g_MenuPanel != 0);
        bool noMenuYet = (menuScene && g_MenuPanel == 0);
        if (anyFound && !noMenuYet) {
            ++g_StatDropped;
            return;
        }
    }

    // 每帧一次(节流, QPC 微秒): 取光标/屏幕尺寸 + 输入处理 + 绘制
    if (nowUs - g_LastInputUs < 16000) return;
    g_LastInputUs = nowUs;

    ++g_StatDraws;
    UiFrameTick();
}

// ============================================================================
// 第百一十七轮(玩家 m04235 "渲染会渲染在各种UI之上"): 把世界精灵画到引擎 UI 的下面.
// 引擎的界面是在 OriginalPaint(PAINT_UIPANELS 那一拍)里画的, 所以只要先贴精灵再调
// Original, 之后画出来的面板(HUD / 菜单 / 暂停 / 控制台 / 我们自己的浮层)就压在精灵
// 上面. 只挪精灵: 我们自己的界面仍在引擎 UI 之后画(置顶是刻意的).
//   g_SpriteLayer 0 = 不挪(旧行为, 盖在所有东西上面)
//                 1 = PAINT_UIPANELS 之前画(默认, 自己开括号; layer 2/3 两档实验已删)
// 第百二十二轮(玩家 m04922 "我的hud全部出问题了 很多hud不渲染 而且sprite也在上下抽"): 曾默认关闭这条路;
// 第百三十轮第二批(玩家 m07028 实测定案)起默认 = 1: 能看见, 而且被 HUD / 暂停菜单压住.
// 在这一拍里我们自己开 StartDrawing/FinishDrawing 会跟引擎正在进行的绘制会话抢状态, 是 HUD 症状的
// 第一嫌疑; 而且这一拍拿到的 view 有时还没结算完, 引擎投影会写回 NaN. 打开时只打一次警告.
// 返回 true = 本轮已画, UiFrameTick 里不再画第二次.
// ============================================================================
// ============================================================================
// 第百二十九轮(玩家 m06691: `p2ds_ui_status 2` 之后切关/回主菜单完全正常): 括号本身是唯一变量,
// 三处 vtable 补丁无害. 于是凡是"引擎正在重建自己的 VGUI"的时刻, 我们按住一会儿不画:
//   - 换关(SetGameState 的关卡状态翻转)   - 分辨率变化(整套字体/面板重排)
//   - 插件重装(引擎每次换场景都会重新加载我们, 见 UI init 日志计数)
// 这段时间玩家看到的是载入画面/黑屏, 不画零代价; 过了就照常.
// ============================================================================
// 第百九十三轮: 时长改成可调(p2ds_ui_hold). 默认 1500 —— 3000 是第百二十九轮的定案值,
// 玩家 m02886 实机试过 1500(HUD/暂停/控制台都正常)后要求"按最合适的来"; 任何机器上
// 出现 HUD 异常就 p2ds_ui_hold 3000 回定案值.
// 按住期的记账(只用于恢复时打一行日志 + 诊断).
const char* s_HoldWhy    = "";
DWORD       s_HoldStart  = 0;
bool        s_HoldLogged = false;

// 第百三十六轮(2026-11-29 玩家实测: UI 画几帧后整局不画, 开控制台偶尔闪一下):
// 唯一能解释"永久"的是括号抛过一次异常后 g_BracketFailed 把重解析一棒子打死
// (P2dsUi_03_Scale.inc:41), 之后只剩面板重绘兜底. 改成静默期后重试, 到上限才永久关.
// 静默期 5 秒: 这期间面板路径仍在画(只是只在重绘时出现), 玩家只看见"卡一下".
const DWORD kUiBracketRetryMs   = 5000;
const int   kUiBracketMaxFaults = 3;

// ms = 0 用 g_UiRebuildHoldMs; awaitState = true 表示除了时长, 还要等 SetGameState
// 报出场景切换(插件重装那一次). 上限仍然生效, 免得某个场景下永远画不出来.
void UiHoldDrawing(const char* why, DWORD ms = 0, bool awaitState = false) {
    if (ms == 0) ms = g_UiRebuildHoldMs;
    // 不许把正在生效的按住缩短: 场景切换那 3 秒不能被紧接着的一次插件重装(1 秒)顶掉
    if (g_UiHoldUntil != 0 && g_UiHoldUntil > GetTickCount() + ms) return;
    s_HoldWhy      = why ? why : "";
    s_HoldStart    = GetTickCount();
    s_HoldLogged   = false;
    // 名义时长用 ms; 等场景切换时放宽到 ms 与 2 秒里较大的那个(有上限才不会永远画不出来)
    DWORD awaitCap = ms > 2000 ? ms : 2000;
    g_UiHoldUntil      = s_HoldStart + ms;
    g_UiHoldHardUntil  = s_HoldStart + (awaitState ? awaitCap : ms);
    g_UiHoldAwaitState = awaitState;
}

bool UiDrawingHeld() {
    if (g_UiHoldUntil == 0) return false;
    const DWORD now = GetTickCount();
    if (now < g_UiHoldUntil) return true;
    // 还在等 SetGameState 报出场景切换(插件重装那一次): 继续按住, 到上限为止
    if (g_UiHoldAwaitState && now < g_UiHoldHardUntil) return true;
    const DWORD heldMs = now - s_HoldStart;
    g_UiHoldUntil      = 0;   // 到期即释放, 下一次打点重新置位
    g_UiHoldHardUntil  = 0;
    g_UiHoldAwaitState = false;
    if (!s_HoldLogged) {
        s_HoldLogged = true;
        ConsoleMsg("P2DS: ui: drawing resumed after %.1f s (was holding: %s)\n",
                   static_cast<double>(heldMs) / 1000.0, s_HoldWhy);
    }
    return false;
}

bool DrawSpritesUnderEngineUi(int mode) {
    if (UiDrawingHeld()) return false;   // 换关窗口里连精灵一起按住
    if (g_SpriteLayer <= 0 || !g_Surface) return false;
    if ((mode & ~PAINT_MODE_VALID_MASK) != 0) return false;   // 模式越界 = 槽位不是 Paint
    if (g_PaintHookBad || !PaintPathActive()) return false;
    // 第百六十二轮第六批(玩家 m02853 "精灵在1模式还是会遮挡准星"):
    // 以前只允许 PAINT_UIPANELS, 于是**关卡里(INGAMEPANELS)这条路根本不走**, 精灵只能由
    // UiFrameTick 末尾补画一笔 —— 那一笔在引擎 HUD 之后, 所以准星被压住了.
    // 现在两个阶段都在这儿画: 关卡里在引擎画 HUD 之前贴, 准星/血量自然压着它.
    // 玩家 m03090 实测(改成"关卡里在 HUD 之前画"之后): 离远了贴图消失、离近了只有正对才看得见、
    // 左上角还多出一个正方形贴图 —— 说明 HUD 那一拍的屏幕坐标系与我们自己的那一拍不是同一个
    // (引擎在那里用的是 hudViewSetup 的视口, 不是整屏). 所以回到 UIPANELS 那一拍: 精灵压在 HUD
    // 之上(准星会被压住, 这一条改由"我们自己画一个准星"来解决, 见 §2.59).
    if ((mode & PAINT_UIPANELS) == 0) return false;
    // 没有括号就不在这里画: 2D 批冲不掉, 反而可能留在批里串到别的画面;
    // 交给 UiFrameTick 画(那是画在上面, 但至少看得见).
    if (!g_BracketResolved || !g_StartDrawing || !g_FinishDrawing) return false;
    SampleScreenMetrics();                 // 精灵按 g_ScrW/g_ScrH 算宽高比与像素尺寸
    if (g_ScrW <= 0 || g_ScrH <= 0) return false;
    __try {
        g_StartDrawing(g_Surface);
        DrawWorldSprites();
        g_FinishDrawing();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_SpriteLayer = 0;
        ConsoleMsg("P2DS: WARNING: drawing the sprites under the engine UI faulted -> "
                   "they stay on top (p2ds_sprite_layer 0)\n");
        return false;
    }
    g_SpriteDrawnThisPass = true;
    g_SpriteDrawSrc = (mode & PAINT_INGAMEPANELS) ? 2 : 1;
    g_SpriteDrawnAt = GetTickCount64();
    static bool s_LayerWarned = false;
    if (!s_LayerWarned) {
        s_LayerWarned = true;
    }
    return true;
}

// ============================================================================
// IEngineVGui::Paint 钩子(治本): 引擎每帧必调, 不依赖面板脏标记——
// 静止菜单/暂停/控制台聚焦时面板不再重绘, 面板遍历驱动的绘制必然时有时无;
// 只有每帧无条件回调能根治(与 SAR HUD 同源).
// 画在 OriginalPaint 之后 => UI 天然置顶(会盖住控制台, 这正是消除"开控制台
// 更闪"观感的行为变化; 若日后要求控制台打开时不画 UI 可在此加 console 门控,
// 每帧必调的钩子里做这种门控是稳定的).
// 受控实验结论(2026-08-22 用户实测): 不调 StartDrawing/FinishDrawing 直接绘制
// 在单人游戏内能显示(还有后续绘制周期冲刷 2D 批), 但主菜单没有后续周期,
// 绘制永远滞留在批里 -> 主菜单不显示. 已改为运行时解析该对函数并包住绘制
// (见 ResolveDrawBracket), 解析失败时退回直接绘制路径.
// ============================================================================
void __fastcall Hooked_EngineVGuiPaint(void* thisptr, void* /*edx*/, int mode) {
    // 第六十九轮: 崩溃黑匣子 —— 渲染线程身份 + 当前阶段
    p2dscrash::SetThreadTag("paint");
    p2dscrash::SetStage("EngineVGui::Paint (hook entry)");
    // 第百二十八轮: 总闸关掉时直接透传(命令队列兜底也不跑), 保证"我们什么都不做".
    if (!g_UiHooksEnabled) {
        if (g_OriginalEngineVGuiPaint) g_OriginalEngineVGuiPaint(thisptr, mode);
        return;
    }
    // 第七十轮: 顶层异常过滤器只认最后安装的那个 —— SAR 在 autoexec.cfg 里晚于
    // 命令行上的 p2ds 加载, 会把它顶掉(第一次实机崩溃时我们一个文件都没写出来).
    {
        static unsigned int s_RearmTick = 0;
        if ((++s_RearmTick & 127u) == 0u && p2dscrash::Rearm()) {
            ConsoleMsg("P2DS: crash box re-armed (another plugin had taken over the crash filter)\n");
        }
    }
    // 第七十一轮: 命令队列的兜底 —— 主菜单时服务器帧根本不走, GameFrame 取不到的命令
    // 由这里代跑(换关类命令不就地执行, 交给引擎命令缓冲区, 见 FileAgent.cpp).
    // 第两百二十轮之三(玩家 m08835「发命令要等上几秒」): 原来每 64 个绘制帧才来一次
    // (60fps 下约 1 秒), 排队时等于又加一秒延迟 —— 现在队列里有东西就每帧来拿.
    {
        static unsigned int s_DrainTick = 0;
        if (p2dsagent::PendingConsoleCmdCount() > 0 || (++s_DrainTick & 63u) == 0u) {
            const int ran = p2dsagent::DrainConsoleCmds(1, true);
            if (ran > 0) {
                ConsoleMsg("P2DS: WARNING: queued cmd handled from the paint hook "
                           "(the server frame was idle; level changes go to the engine "
                           "command buffer instead of running here)\n");
            }
        }
    }
    // 第百一十七轮: 精灵必须画在引擎 UI 之前, 所以只能在这里动手(在 Original 之前).
    // 第百二十四轮: 这一拍到底画没画精灵由下面几条路各自置位; 每拍开头先归零.
    g_SpriteDrawnThisPass = false;
    g_PaintModesSeen |= (mode & PAINT_MODE_VALID_MASK);
    // 第百七十二轮(玩家 m04086「不留了」): paintmode 3 整档删除, 精灵回到这里画(引擎 UI 之前).
    DrawSpritesUnderEngineUi(mode);
    // 第百二十六轮: 这一段里引擎正在自己遍历面板/画 HUD 与菜单. 我们唯一被允许做的事是"贴一笔",
    // 绝不能在这里创建或上传纹理 —— 那会顶掉 MatSystemSurface 的当前状态, 之后引擎画的界面一直错.
    g_InEnginePaintCall = true;
    if (g_OriginalEngineVGuiPaint) {
        g_OriginalEngineVGuiPaint(thisptr, mode);
    }
    g_InEnginePaintCall = false;

    if (!g_Surface) return;

    // 计数与槽位合理性验证: 合法模式只有 UIPANELS/INGAMEPANELS/CURSOR 三位,
    // 出现其他位 = 槽位拿到的不是 Paint(版本漂移) -> 永久回退面板绘制路径.
    ++g_PaintHookCalls;
    StatsTick();
    ++g_StatPaintCalls;
    if ((mode & ~PAINT_MODE_VALID_MASK) != 0) {
        if (!g_PaintHookBad) {
            g_PaintHookBad = true;
            ConsoleMsg("P2DS: WARNING: IEngineVGui::Paint hook got unexpected mode %d, "
                       "falling back to panel-driven drawing\n", mode);
        }
        return;
    }
    if (mode & PAINT_UIPANELS) {
        g_PaintHookSawUi = true;
    }
    if (!g_PaintVerified && g_PaintHookCalls >= 3 && g_PaintHookSawUi) {
        g_PaintVerified = true;
    }

    // 括号未解析时每 2 秒重试一次(与是否接管绘制无关; 此时绘制由 PaintTraverse
    // 面板路径兜底, 解析成功后会平滑切回 Paint 每帧路径)
    if (!g_BracketResolved) {
        long long us = NowQpcUs();
        if (us >= g_BracketRetryAtUs && us - g_LastResolveUs >= 2000000) {
            g_LastResolveUs = us;
            ResolveDrawBracket();
        }
    }

    if (!PaintPathActive()) return;          // 验证前/括号未解析/强制面板路径: PaintTraverse 负责绘制
    // 第百七十一轮(玩家 m04047「UI 会被控制台以及暂停菜单覆盖」): 界面必须等引擎整拍返回之后再画,
    // 才压得住控制台与暂停菜单 —— 它们不是根面板的子树, 在别的绘制批里单独遍历.
    if (!(mode & PAINT_UIPANELS)) return;    // 只画 UI 面板阶段(每帧只画一次)

    // 分辨率变化同样是 UI 重建(整套字体/面板重排): 在这里只看不动 g_ScrW/g_ScrH,
    // 那两个量由 SampleScreenMetrics 负责(它还要顺带 PickUiScale).
    if (GetScreenSize) {
        static int s_HookW = 0, s_HookH = 0;
        int w = 0, h = 0;
        GetScreenSize(nullptr, w, h);
        if (w > 0 && h > 0) {
            if (s_HookW != 0 && (w != s_HookW || h != s_HookH)) UiHoldDrawing("the screen size changed");
            s_HookW = w;
            s_HookH = h;
        }
    }
    if (UiDrawingHeld()) return;   // 换关/改分辨率/刚重装: 引擎正在重建 UI, 我们一笔不画
    // 第百二十九轮诊断档 p2ds_ui_status 2: 钩子照挂, 但我们一笔都不画 —— 用来分辨
    // "钩子本身"和"钩子里的绘制"哪个才是 UI 损坏的来源.
    if (!g_UiDrawingEnabled) return;

    // 分屏合作时 Paint 按视口多次调用: 每个视口各画一次(与面板路径在 TopPanel
    // 每视口各遍历一次的行为一致, 全屏坐标覆盖两个半屏; 半透明卡片叠加略深,
    // 与旧行为相同, 可接受). 不按 slot 过滤——避免多人客户端 GetLocalPlayer
    // 取值不确定时误伤大厅/合作场景的可见性.

    ++g_StatPaintDraws;
    if (g_BracketResolved && g_StartDrawing && g_FinishDrawing) {
        // SAR 同款括号: 我们的绘制立即提交, 不再依赖后续面板绘制周期冲刷
        // (主菜单只有 UIPANELS 一个绘制阶段 -> 不括号永远不显示).
        // SEH 保险: 版本差异导致这对函数签名不符而崩溃时, 永久禁用括号
        // 回退 PaintTraverse 面板路径(绝不因解析错误拖垮游戏).
        __try {
            g_StartDrawing(g_Surface);
            UiFrameTick();
            g_FinishDrawing();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            g_BracketResolved = false;
            g_StartDrawing = nullptr;
            g_FinishDrawing = nullptr;
            ++g_BracketFaults;
            if (g_BracketFaults >= kUiBracketMaxFaults) {
                g_BracketFailed = true;
                ConsoleMsg("P2DS: WARNING: draw bracket faulted %d times, disabled for this session "
                           "(falling back to panel-driven drawing)\n", g_BracketFaults);
            } else {
                // 不永久钉死: 静默期走面板路径(重绘时仍在画), 到点重解析再看
                g_BracketRetryAtUs = NowQpcUs() + static_cast<long long>(kUiBracketRetryMs) * 1000;
                ConsoleMsg("P2DS: WARNING: draw bracket faulted (%d/%d), retrying in %u ms "
                           "(panel-driven drawing until then)\n",
                           g_BracketFaults, kUiBracketMaxFaults,
                           static_cast<unsigned>(kUiBracketRetryMs));
            }
        }
    } else {
        UiFrameTick();   // 仅 p2ds_paintmode 2 强制且括号未解析时走到这里(直接绘制)
    }
}

// ============================================================================
// 进程级 vtable 补丁块(第百二十六轮)
//
// 为什么不能 new[]/make_unique: 实测一局里 "IEngineVGui::Paint hook installed" 出现 8 次
// (每次换图/回主菜单, 引擎都把本插件卸掉再装回来), 而 Unload() 里的清理一次都没跑
// (crash box 里那局的 disarmed 标记是 0). DLL 堆上的副本会随 DLL 一起消失, 引擎单例
// (IPanel / IEngineVGui)的 vptr 却还指着那块内存 —— 之后整个 VGUI 都在从已释放的内存
// 里取函数指针. 这就是"退出到主菜单后菜单/控制台文字发黑、按钮不画"的来路.
//
// 修法: 副本放 VirtualAlloc 的进程内存(不随 DLL 卸载回收), 永不释放; 重装时靠 magic
// 认出"这是上一个实例打的补丁", 复用并把钩子槽改成本实例的函数地址, 原始函数指针从
// 块里读回来 —— 重装多少次都不会叠补丁, 引擎也永远看不到野 vptr.
// ============================================================================
namespace {

const unsigned int kP2dsVmtMagic  = 0x53443250u;   // 'P2DS'(小端)
const unsigned int kP2dsVmtHeader = 64;            // 头部固定 64 字节, 由 vptr 反推块首

struct P2dsVmtBlock {
    unsigned int magic;          // kP2dsVmtMagic
    unsigned int entries;        // 虚表项数(不含 RTTI 槽)
    uintptr_t    originalFn;     // 被替换槽的原始函数
    uintptr_t    originalTable;  // 补丁前的 vtable 指针(还原用)
    uintptr_t    hookedTable;    // 我们装上去的 vtable 指针(entries + 1)
};

// vptr -> 块首; 不是已提交的私有内存就直接返回 nullptr(引擎自己的 vtable 在 .rdata,
// VirtualQuery 会报 MEM_IMAGE)
P2dsVmtBlock* P2dsVmtBlockFromVptr(uintptr_t* vptr) {
    if (!vptr) return nullptr;
    unsigned char* entries = reinterpret_cast<unsigned char*>(vptr) - sizeof(uintptr_t);
    P2dsVmtBlock* blk = reinterpret_cast<P2dsVmtBlock*>(entries - kP2dsVmtHeader);
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(blk, &mbi, sizeof(mbi)) != sizeof(mbi)) return nullptr;
    if (mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE) return nullptr;
    return blk;
}

bool P2dsVmtIsOurs(P2dsVmtBlock* blk) {
    if (!blk) return false;
    __try {
        return blk->magic == kP2dsVmtMagic;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// 把 obj 虚表第 index 项换成 hook. 返回 false = 不碰(宁可回退面板绘制路径).
bool P2dsVmtPatch(void* obj, int index, uintptr_t hook, uintptr_t* outOriginalFn,
                  uintptr_t** outOriginalTable, int* outSize, const char* tag) {
    if (!obj || index < 0) return false;
    uintptr_t** base = reinterpret_cast<uintptr_t**>(obj);
    uintptr_t* cur = *base;
    if (!cur) return false;

    P2dsVmtBlock* old = P2dsVmtBlockFromVptr(cur);
    if (P2dsVmtIsOurs(old)) {
        if (static_cast<int>(old->entries) <= index) return false;
        uintptr_t* entries = reinterpret_cast<uintptr_t*>(
            reinterpret_cast<unsigned char*>(old) + kP2dsVmtHeader);
        entries[index + 1] = hook;
        old->hookedTable = reinterpret_cast<uintptr_t>(entries + 1);
        *base = entries + 1;
        if (outOriginalFn)    *outOriginalFn    = old->originalFn;
        if (outOriginalTable) *outOriginalTable = reinterpret_cast<uintptr_t*>(old->originalTable);
        if (outSize)          *outSize          = static_cast<int>(old->entries);
        ConsoleMsg("P2DS: %s: reusing the vtable patch left by the previous session "
                   "(the engine reloaded this plugin; the copy lives in process memory, "
                   "so the engine never saw a freed table)\n", tag);
        return true;
    }

    // 虚表不在模块镜像里(实测 0x21C91A7C 是个堆地址)不是错误 —— 那是别的插件(SAR)早就
    // 给同一个对象打过补丁, 它把副本放在自己的堆上. 我们只是照旧往上再叠一层: 复制它的表,
    // 只换我们那一个槽, 原始函数指针从它的表里接过来(链式调用不断).
    // 第百二十六轮第一版在这里 return false, 结果 Paint 钩子装不上(paint=0), 自己的 UI
    // 全没了、精灵只剩面板路径(闪). 认自己块的那一步在上面, 所以不会重复叠加.
    // 第百三十三轮第七轮: 原来是无上限的 while (cur[size]) ++size —— 表尾后面若没有 0, 这个循环会一路
    // 读进未映射页(装 IInputSystem 时就崩在这里). 加上限: 我们的表最多百来项.
    // 第百三十五轮: 每读一项之前先问"这个 dword 所在的页有没有被映射" —— 表尾刚好压在页边界时,
    // 只看 cur[size] 会直接读进未映射页, 那是装 IInputSystem 那次崩溃最可能的来源. 加上限只管住了
    // "跑多远", 管不住"读到哪".
    // 第百三十七轮(玩家 m00690): .rdata 里的虚表是连续排的, 128 项内读不到 0 是常态而不是异常.
    // 旧版在这条路上直接 return false, 于是那一整局没有 IEngineVGui::Paint 钩子 -> 每帧绘制永远不算
    // "已验证" -> PaintTraverse 只会丢弃 -> 我们自己的浮层全不见(现场日志:
    // "engine vgui: vtable walk gave up at 128 entries (no null terminator nearby) - not patching").
    // 现在找不到 0 就把上限当长度, 但先确认 index 之前每一项都是真代码指针(证明它确实是虚表).
    int size = 0;
    while (size < 128) {
        if (!IsReadablePtr(reinterpret_cast<const void*>(cur + size))) {
            ConsoleMsg("P2DS: %s: vtable walk reached an unreadable page after %d entries - not patching\n",
                       tag, size);
            return false;
        }
        if (!cur[size]) break;
        ++size;
    }
    if (size >= 128) {
        for (int i = 0; i <= index; ++i) {
            if (!IsExecutablePtr(reinterpret_cast<const void*>(cur[i]))) {
                ConsoleMsg("P2DS: %s: no null terminator within 128 entries and entry %d is not code - not patching\n",
                           tag, i);
                return false;
            }
        }
        size = 128;
    }
    if (index >= size) {
        ConsoleMsg("P2DS: %s: vtable is only %d entries, index %d is out of range - not patching\n", tag, size, index);
        return false;
    }
    if (!IsReadablePtr(reinterpret_cast<const void*>(cur - 1))) {
        ConsoleMsg("P2DS: %s: the entry before the vtable is unreadable - not patching\n", tag);
        return false;
    }

    void* raw = VirtualAlloc(nullptr, kP2dsVmtHeader + sizeof(uintptr_t) * (size_t)(size + 1),
                             MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!raw) return false;
    P2dsVmtBlock* blk = reinterpret_cast<P2dsVmtBlock*>(raw);
    uintptr_t* entries = reinterpret_cast<uintptr_t*>(
        reinterpret_cast<unsigned char*>(raw) + kP2dsVmtHeader);
    std::memcpy(entries, cur - 1, sizeof(uintptr_t) * (size_t)(size + 1));
    blk->entries       = static_cast<unsigned int>(size);
    blk->originalFn    = cur[index];
    blk->originalTable = reinterpret_cast<uintptr_t>(cur);
    blk->hookedTable   = reinterpret_cast<uintptr_t>(entries + 1);
    entries[index + 1] = hook;
    blk->magic         = kP2dsVmtMagic;    // 最后写: 半成品块不会被当成我们的
    *base = entries + 1;
    if (outOriginalFn)    *outOriginalFn    = blk->originalFn;
    if (outOriginalTable) *outOriginalTable = reinterpret_cast<uintptr_t*>(blk->originalTable);
    if (outSize)          *outSize          = size;
    return true;
}

void P2dsVmtRestore(void* obj) {
    if (!obj) return;
    uintptr_t** base = reinterpret_cast<uintptr_t**>(obj);
    uintptr_t* cur = *base;
    P2dsVmtBlock* blk = P2dsVmtBlockFromVptr(cur);
    if (!P2dsVmtIsOurs(blk)) return;
    if (reinterpret_cast<uintptr_t>(cur) != blk->hookedTable) return;   // 别人又改过, 别动
    *base = reinterpret_cast<uintptr_t*>(blk->originalTable);
}

// 打过补丁的对象(现在连着 4 个: g_Panel / g_EngineVGui / CInput / g_InputSystem, 留两个余量).
// 单独记一份, 因为 Shutdown 会把 g_Panel/g_EngineVGui 清成 nullptr, 而 DllMain(DLL_PROCESS_DETACH)
// 里还要靠这张表还原. 表满时 RegisterVmtTarget 会静默丢掉新的那个 —— 加钩子记得看这里的上限.
void* g_VmtPatchTargets[6] = { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr };
int   g_VmtPatchTargetCount = 0;

void RegisterVmtTarget(void* obj) {
    if (!obj) return;
    for (int i = 0; i < g_VmtPatchTargetCount; ++i) {
        if (g_VmtPatchTargets[i] == obj) return;
    }
    if (g_VmtPatchTargetCount < 6) g_VmtPatchTargets[g_VmtPatchTargetCount++] = obj;
}

void RestoreEveryVmtPatch() {
    for (int i = 0; i < g_VmtPatchTargetCount; ++i) P2dsVmtRestore(g_VmtPatchTargets[i]);
}

}  // namespace

// ============================================================================
// 安装 / 卸载 PaintTraverse 钩子(vgui2.dll 的 IPanel 单例)
// ============================================================================
bool HookPanelPaintTraverse() {
    if (!g_Panel) return false;

    g_PanelBase = reinterpret_cast<uintptr_t**>(g_Panel);
    g_PanelVtable = *g_PanelBase;
    if (!g_PanelVtable) return false;

    uintptr_t origFn = 0;
    uintptr_t* origTable = nullptr;
    int size = 0;
    if (!P2dsVmtPatch(g_Panel, IDX_PANEL_PAINTTRAVERSE,
                      reinterpret_cast<uintptr_t>(&Hooked_PaintTraverse),
                      &origFn, &origTable, &size, "panel")) {
        return false;
    }
    OriginalPaintTraverse = reinterpret_cast<FnPanelPaintTraverse>(origFn);
    g_PanelVtable = origTable;
    g_PanelVtableSize = size;
    RegisterVmtTarget(g_Panel);

    uintptr_t* now = *g_PanelBase;
    PanelGetName = reinterpret_cast<FnPanelGetName>(now[IDX_PANEL_GETNAME]);
    g_Hooked = true;
    return true;
}

void UnhookPanelPaintTraverse() {
    if (g_Hooked) P2dsVmtRestore(g_Panel);
    g_Hooked = false;
}

// ============================================================================
// 安装 / 卸载 IEngineVGui::Paint 钩子(SAR 同款: VEngineVGui001, 索引 14)
// ============================================================================
bool HookEngineVGuiPaint() {
    if (g_EngineVGuiHooked) return true;

    g_EngineVGui = GetInterface("engine.dll", "VEngineVGui001");
    if (!g_EngineVGui) {
        ConsoleMsg("P2DS: WARNING: IEngineVGui (VEngineVGui001) not found, "
                   "staying on panel-driven drawing\n");
        return false;
    }

    g_EngineVGuiBase = reinterpret_cast<uintptr_t**>(g_EngineVGui);
    g_EngineVGuiVtable = *g_EngineVGuiBase;
    if (!g_EngineVGuiVtable) return false;

    uintptr_t origFn = 0;
    uintptr_t* origTable = nullptr;
    int size = 0;
    if (!P2dsVmtPatch(g_EngineVGui, IDX_ENGINEVGUI_PAINT,
                      reinterpret_cast<uintptr_t>(&Hooked_EngineVGuiPaint),
                      &origFn, &origTable, &size, "engine vgui")) {
        return false;
    }
    g_OriginalEngineVGuiPaint = reinterpret_cast<FnEngineVGuiPaint>(origFn);
    g_EngineVGuiVtable = origTable;
    RegisterVmtTarget(g_EngineVGui);
    g_EngineVGuiHooked = true;
    return true;
}

void UnhookEngineVGuiPaint() {
    if (g_EngineVGuiHooked) P2dsVmtRestore(g_EngineVGui);
    g_EngineVGuiHooked = false;
    g_EngineVGuiBase = nullptr;
    g_EngineVGuiVtable = nullptr;
    g_OriginalEngineVGuiPaint = nullptr;
    g_EngineVGui = nullptr;
}

// ============================================================================
// 字体与 UI 缩放
// ============================================================================
// 初始化 scheme/字体接口 + 基准字体(在 Init 第 6 步调用)
bool InitFonts() {
    g_SchemeMgr = GetInterface("vgui2.dll", "VGUI_Scheme010");
    if (g_SchemeMgr) {
        GetIScheme = VMT<FnGetIScheme>(g_SchemeMgr, IDX_GETISCHEME);
        g_Scheme = GetIScheme ? GetIScheme(g_SchemeMgr, 1) : nullptr;
        if (g_Scheme) {
            GetFont = VMT<FnGetFont>(g_Scheme, IDX_GETFONT);
        }
    }
    if (g_Surface) {
        GetFontTall = VMT<FnGetFontTall>(g_Surface, IDX_GETFONTTALL);
        // 引擎真实字符宽度(147, SAR 9568): 聊天输入框光标/折行/点击定位用
        uintptr_t kcw = VMT<uintptr_t>(g_Surface, IDX_GETKERNEDCHARWIDTH);
        if (kcw && IsExecutablePtr(reinterpret_cast<const void*>(kcw))) {
            GetKernedCharWidthFn = reinterpret_cast<FnGetKernedCharWidth>(kcw);
        }
    }
    g_FontDefault = FontByName("DefaultFixedOutline");
    g_Font = g_FontDefault;
    if (g_Font && GetFontTall) {
        g_FontBaseTall = GetFontTall(g_Surface, g_Font);
    }
    if (g_FontBaseTall <= 0) g_FontBaseTall = 24;   // 兜底
    g_UIScale = 1.0f;

    // 浮层字体: 优先 Tahoma/Verdana 系(中文 Windows 上会做 GDI 字体链接到宋体/雅黑;
    // 当前 DefaultFixedOutline = Lucida Console 不链接, 中文显示为 �)。探测失败退回 g_Font.
    g_ChatFont = g_Font;
    {
        const char* candidates[] = {
            "Default", "CloseCaption_Normal", "DefaultSmall", "MenuLarge", "Trebuchet24",
        };
        for (const char* n : candidates) {
            HFont f = FontByName(n);
            if (f) {
                g_ChatFont = f;
                break;
            }
        }
    }

    // 第两百零九轮: 中文界面靠 g_ChatFont 的字形链接, 这里把两套字体的行高打出来 ——
    // 万一中文版行高差太多(界面挤在一起), 看这行就知道差多少.
    {
        const int uiTall   = (GetFontTall && g_Font)     ? GetFontTall(g_Surface, g_Font)     : 0;
        const int chatTall = (GetFontTall && g_ChatFont) ? GetFontTall(g_Surface, g_ChatFont) : 0;
        ConsoleMsg("P2DS: fonts: ui tall=%d, chat tall=%d, lang=%s (%d; p2ds_lang 0 = English)\n",
                   uiTall, chatTall, LangName(g_Lang), g_Lang);
    }
    // (2026-08-19 已放弃: 曾用 SEH 探测 CreateFont/SetFontGlyphSet 动态建"微软雅黑"字体,
    // 但探测导致游戏崩溃——错误索引的调用污染了引擎字体管理器。中文渲染在进程内无解,
    // 浮层中文只能留给外部 overlay 方案; 当前请用英文系统提示词, 浮层渲染英文完全正常.)
    return g_Font != 0;
}
