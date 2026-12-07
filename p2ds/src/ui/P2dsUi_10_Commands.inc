
// ============================================================================
// 控制台命令回调
// ============================================================================
void CmdOpenUI(const CCommand& args) {
    TogglePopup();
    ConsoleMsg("P2DS: UI popup %s\n", g_PopupOpen ? "opened" : "closed");
}

// 第百二十八轮: 引擎钩子总闸. 关 = 三处 vtable 补丁全部还原, 我们一帧都不画、
// 一条路径也不跑; 开 = 原样装回(面板遍历 / 引擎 Paint / 输入块). 只写指针, 命令回调里安全.
void SetEngineHooksEnabled(bool on) {
    if (on == g_UiHooksEnabled) {
        ConsoleMsg("P2DS: ui hooks already %s (p2ds_ui_status 0|1 to toggle)\n",
                   on ? "attached" : "detached");
        return;
    }
    g_UiHooksEnabled = on;
    if (!on) {
        UnhookPanelPaintTraverse();
        UnhookEngineVGuiPaint();
        UninstallInputBlock();
        g_SpriteDrawnThisPass = false;
        g_InEnginePaintCall = false;
        ConsoleMsg("P2DS: ui hooks detached - panel paint, engine vgui paint and the input block are off, "
                   "every patched vtable is restored. Nothing of ours draws from this frame on: if the "
                   "menus look right now, the damage was ours; if they stay broken, it is not (or the "
                   "state is already corrupted). p2ds_ui_status 1 puts the hooks back.\n");
        return;
    }
    const bool panel = HookPanelPaintTraverse();
    const bool paint = HookEngineVGuiPaint();
    InstallInputBlock();
    ConsoleMsg("P2DS: ui hooks attached - panel=%d paint=%d input=%d\n",
               panel ? 1 : 0, paint ? 1 : 0, g_Input ? 1 : 0);
}

// 第百三十三轮第五轮: 光标压在我们界面上时, 让引擎问到的鼠标键一直"没按".
// 首测(玩家 m08931)直接崩溃 ⇒ 不再在 Init 里自动装, 改成一条命令手动开:
// 崩了只崩这一次运行, 重启后回到默认(不装), 不必等新编译.
// 槽位 13 = SDK IInputSystem 第 6 个虚函数 + 7(与实测 45 = GetCursorPosition 同一张表).
// 第百三十三轮第六轮: 先验槽位再装钩子. ButtonCodeToString(29) 返回字符串, 用它确认 +7 这套换算;
// IsButtonDown(13) 也调一次. 两次调用都在 __try 里, 探测本身抛 AV 也不会把进程拖死.
void InputProbeSlots() {
    void* obj = g_InputSystem;
    if (!obj) { ConsoleMsg("P2DS: input: probe: no input system\n"); return; }
    // 第百三十五轮: 这里原来会拿 0 与 107..113 去调 slot 13 "验明正身" ——
    // **那一段已删**(玩家 m09441: p2ds_input_isdown probe 直接崩). 唯一与旧版不同的就是 107..113,
    // 所以这个槽位收到不认识的码位会写坏栈/堆, SEH 兜不住. 现在的 probe 只做两件安全的事:
    // ① 报告已知事实(不调任何猜测槽位); ② 打 slot 29 的码位表(这个槽位被实测证明是"码位 -> 名字").
    const int lbtnAsync = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) ? 1 : 0;
    ConsoleMsg("P2DS: input: probe: not calling slot %d any more - the 2026-11-30 crash happened in a build that called it with codes 107..113 (and also printed names up to 118); both are gone now\n",
               IDX_ISBUTTONDOWN);
    ConsoleMsg("P2DS: input: probe: known facts: slot %d answered code 0 and 106 with TRUE while the mouse was idle (2026-11-29),\n",
               IDX_ISBUTTONDOWN);
    ConsoleMsg("P2DS: input: probe: and the vtable copy/restore path is fine (patch self test = ok, length 66). GetAsyncKeyState says left=%d\n",
               lbtnAsync);
    __try {
        FnButtonCodeToString fb = VMT<FnButtonCodeToString>(obj, IDX_BUTTONCODETOSTRING);
        if (fb) {
            // 只到 114: 新版曾扩到 118, 而那次 probe 崩了 —— 115..118 也成了嫌疑(码位表可能没有那么多项,
            // 返回的指针是野的). 回到旧版实测安全的范围, 让变量只剩"到底调没调 slot 13".
            ConsoleMsg("P2DS: input: probe map 104..114:");
            for (int cc = 104; cc <= 114; ++cc) {
                const char* p = fb(obj, cc);
                ConsoleMsg(" %d=%s", cc, p ? p : "(null)");
            }
            ConsoleMsg("\n");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ConsoleMsg("P2DS: input: probe map threw 0x%08lX\n", GetExceptionCode());
    }
}
void CmdInputIsDown(const CCommand& args) {
    const char* a = (args.ArgC() >= 2) ? args.Arg(1) : nullptr;
    if (a && _stricmp(a, "probe") == 0) { InputProbeSlots(); return; }
    if (a && _stricmp(a, "patch") == 0) {
        int sz = 0;
        const bool ok = InputPatchSelfTest(&sz);
        ConsoleMsg("P2DS: input: patch self test = %s, vtable length = %d. Surviving this line means the patch and the restore are fine; a crash here means the vtable copy is the problem.\n",
                   ok ? "ok" : "refused", sz);
        return;
    }
    const bool off = a && (_stricmp(a, "0") == 0 || _stricmp(a, "off") == 0);
    if (off) {
        UninstallInputButtonBlock();
        ConsoleMsg("P2DS: input: IsButtonDown hook removed - the engine answers those buttons again\n");
        return;
    }
    if (!a) {
        ConsoleMsg("P2DS: input: hook=%d blocked=%u. Usage: p2ds_input_isdown probe | patch | 1 [force] | 0\n",
                   IsButtonDownOrig ? 1 : 0, g_IsDownBlocked);
        return;
    }
    // 1 force = 明知槽位没验明也装一次拦截(玩家明确同意"崩了就放弃这条路"才用).
    const char* b = (args.ArgC() >= 3) ? args.Arg(2) : nullptr;
    const bool force = b && _stricmp(b, "force") == 0;
    InstallInputButtonBlock(force);
    ConsoleMsg("P2DS: input: IsButtonDown hook installed=%d, blocked=%u, forced=%d. This switch crashed the game twice"
               " (2026-11-29 install, 2026-11-30 probe of slot 13); restarting is enough to undo it.\n",
               IsButtonDownOrig ? 1 : 0, g_IsDownBlocked, force ? 1 : 0);
}

void CmdStatus(const CCommand& args) {
    // 第百二十八轮: p2ds_ui_status 0|1 = 摘掉/装回我们的引擎钩子(定位菜单渲染故障用);
    // 不带参数照旧打印全套诊断.
    if (args.ArgC() >= 2) {
        const char* a = args.Arg(1);
        if (_stricmp(a, "0") == 0 || _stricmp(a, "off") == 0) { SetEngineHooksEnabled(false); return; }
        if (_stricmp(a, "1") == 0 || _stricmp(a, "on") == 0)  {
            g_UiDrawingEnabled = true;
            SetEngineHooksEnabled(true);
            return;
        }
        // 第百二十九轮: 2 = 钩子照挂、我们一笔不画(分辨"钩子"还是"钩子里的绘制")
        if (_stricmp(a, "2") == 0) {
            if (!g_UiHooksEnabled) SetEngineHooksEnabled(true);
            g_UiDrawingEnabled = false;
            ConsoleMsg("P2DS: ui drawing off - the hooks stay installed, but nothing of ours is drawn "
                       "(no StartDrawing/FinishDrawing, no overlay). p2ds_ui_status 1 turns it back on.\n");
            return;
        }
    }
    PrintStatus();
}

// 在引擎插件列表里找自己的编号(学 SAR: sar_exit 通过 CServerPlugin 内部结构扫描).
// 布局来源: SAR 的 Plugin.hpp / Utils/SDK/ServerPlugin.hpp(引擎插件系统, 跨版本稳定):
//   IServerPluginHelpers("ISERVERPLUGINHELPERS001", engine.dll) 指向 CServerPlugin;
//   +4  m_Plugins = CPlugin** 数组;  +16 m_Size = 插件数;
//   CPlugin: +0 m_szName[128](引擎用 GetPluginDescription 填充), +132 m_pPlugin.
// 匹配 m_szName == P2DS_DISPLAY_NAME(SAR 同款做法; 本项目 GetPluginDescription
// 返回的就是它). 全部游戏内存指针先过可读校验(项目铁律, 防版本布局漂移崩溃).
int FindSelfPluginIndex() {
    void* helpers = GetInterface("engine.dll", "ISERVERPLUGINHELPERS001");
    if (!helpers || !IsReadablePtr(helpers)) {
        ConsoleMsg("P2DS: p2ds_exit: no IServerPluginHelpers\n");
        return -1;
    }
    uintptr_t base = reinterpret_cast<uintptr_t>(helpers);
    int count = 0;
    const void* pCount = reinterpret_cast<const void*>(base + 16);   // CServerPlugin::m_Size
    if (!IsReadablePtr(pCount)) return -1;
    memcpy(&count, pCount, sizeof(count));
    if (count <= 0 || count > 64) return -1;   // 防护: 数量异常直接放弃
    uintptr_t plugins = 0;
    const void* pPlugins = reinterpret_cast<const void*>(base + 4);  // CServerPlugin::m_Plugins
    if (!IsReadablePtr(pPlugins)) return -1;
    memcpy(&plugins, pPlugins, sizeof(plugins));
    if (!plugins || !IsReadablePtr(reinterpret_cast<const void*>(plugins))) return -1;
    for (int i = 0; i < count; ++i) {
        uintptr_t entry = 0;
        const void* slot = reinterpret_cast<const void*>(
            plugins + (size_t)i * sizeof(uintptr_t));
        if (!IsReadablePtr(slot)) continue;
        memcpy(&entry, slot, sizeof(entry));
        if (!entry || !IsReadablePtr(reinterpret_cast<const void*>(entry))) continue;
        const char* name = reinterpret_cast<const char*>(entry);   // CPlugin::m_szName
        if (!IsReadablePtr(name)) continue;
        if (strncmp(name, P2DS_DISPLAY_NAME, 127) == 0) return i;
    }
    return -1;
}

// 解析引擎内部 Cbuf_AddText(2026-08-24, p2ds_exit 安全卸载用).
// 背景见 CmdExit 注释: ExecuteClientCmd 在部分版本同步执行, 从插件回调栈上
// 触发 plugin_unload 会在 FreeLibrary 后返回已卸载代码 = 崩溃. SAR 的解法是
// 直接调引擎命令缓冲 Cbuf_AddText(引擎帧循环异步执行); SAR 用 ClientCmd
// 函数体内固定字节偏移 46 读取该调用点(SAR 9568 实测).
// 这里学 ResolveDrawBracket 做 x86 线性扫描(版本无关), 但**不能只靠交集**:
// 用户版本实测 common=4/3 且哨兵 echo 未出现——交集选中的"两函数共同调用"
// 的函数不是 Cbuf_AddText(ExecuteClientCmd 里 Cbuf_AddText 可能被内联或经
// 虚表间接调用, 不产生 E8). 选择策略(2026-08-24 第四轮):
//   1) 交集候选里取"ClientCmd 调用点偏移最接近 SAR 46"的(±32 内);
//      教训(2026-08-24 第四轮): 曾取"第一个落在 ±32 内的交集候选", 结果
//      选中 57D1AD30(client+19)——正确目标 57DF8A40 在 client+45(与 SAR
//      +46 完全吻合)被跳过, 必须遍历全部交集取最优;
//   2) ClientCmd 候选里调用点偏移最接近 46 的(SAR 9568 实测提示; 同版本
//      二进制即使有更新, 函数入口附近的调用布局也高度稳定);
//   3) ExecuteClientCmd 第一个候选(低置信, 仅尝试);
//   4) 解析失败 -> 回退轮询路径.
// 全部候选(含偏移)打印到控制台, 便于报回核对.
FnCbufAddText ResolveCbufAddText() {
    uintptr_t msStart = 0, msEnd = 0;
    if (!GetModuleBounds("engine.dll", msStart, msEnd)) return nullptr;

    uintptr_t fns[2] = {0, 0};
    if (ClientCmd && IsExecutablePtr(ClientCmd)) {
        fns[0] = reinterpret_cast<uintptr_t>(ClientCmd);
    }
    if (ExecuteClientCmd && IsExecutablePtr(ExecuteClientCmd)) {
        fns[1] = reinterpret_cast<uintptr_t>(ExecuteClientCmd);
    }

    struct CbufCand { uintptr_t site; uintptr_t target; };
    CbufCand cands[2][8] = {};
    int cnt[2] = {0, 0};
    for (int fi = 0; fi < 2; ++fi) {
        if (!fns[fi]) continue;
        const uint8_t* p = reinterpret_cast<const uint8_t*>(fns[fi]);
        const uint8_t* limit = p + 512;   // 两个函数都是薄封装, 512 字节足够
        while (p < limit) {
            uint8_t op = *p;
            bool fnEnd = false;
            if (op == 0xCC) {
                fnEnd = true;
            } else if (op == 0xC3) {
                fnEnd = (p + 1 >= limit || p[1] == 0xCC);
            } else if (op == 0xC2) {
                fnEnd = (p + 3 >= limit || p[3] == 0xCC);
            }
            if (fnEnd) break;
            int len = X86InstrLen(p, limit);
            if (len <= 0) {
                // 2026-08-24 第三轮: 自写解码器遇到未知指令时不再整体放弃——
                // 提前 break 会把 Cbuf_AddText 调用点漏掉(它之前若有未知指令,
                // 候选为空 -> 回退错地址 -> 命令不执行且无提示, 用户实测).
                // 跳过 1 字节继续扫; E8 误判还需目标在 engine.dll 内 + 序言合法,
                // 风险可控(解析错了最坏是卸载命令不执行, 不会崩).
                p += 1;
                continue;
            }
            if (op == 0xE8 && p + 5 <= limit) {
                int rel = 0;
                memcpy(&rel, p + 1, 4);
                uintptr_t tgt = reinterpret_cast<uintptr_t>(p + 5)
                                + static_cast<intptr_t>(rel);
                if (tgt >= msStart && tgt < msEnd && LooksLikePrologue(tgt)) {
                    bool dup = false;
                    for (int i = 0; i < cnt[fi]; ++i) {
                        if (cands[fi][i].target == tgt) { dup = true; break; }
                    }
                    if (!dup && cnt[fi] < 8) {
                        cands[fi][cnt[fi]].site = reinterpret_cast<uintptr_t>(p);
                        cands[fi][cnt[fi]].target = tgt;
                        ++cnt[fi];
                    }
                }
            }
            p += len;
        }
    }

    // (2026-08-24: 候选清单逐行打印在定位完成后已移除, 保持简洁控制台;
    //   resolve 成功行保留——版本更新后可从控制台确认解析偏移是否漂移)
    // SAR 9568 实测: Cbuf_AddText 调用点在 ClientCmd+46(rel32 字段位置;
    // E8 指令本身在 +45, 差 1 在容差内)
    const int kSarOffset = 46;

    // 1) 交集候选里取"ClientCmd 调用点偏移最接近 SAR 46"的(2026-08-24
    //    第四轮教训: 之前取第一个落在 ±32 窗口内的交集候选, 选中了
    //    57D1AD30(client+19); 实际正确的 Cbuf_AddText 是 57DF8A40
    //    (client+45, 与 SAR +46 完全吻合)——必须遍历全部交集取最优)
    int bestI = -1, bestDiff = 0x7FFFFFFF;
    for (int i = 0; i < cnt[0]; ++i) {
        for (int j = 0; j < cnt[1]; ++j) {
            if (cands[0][i].target != cands[1][j].target) continue;
            int off = static_cast<int>(cands[0][i].site - fns[0]);
            int d = (off > kSarOffset) ? (off - kSarOffset) : (kSarOffset - off);
            if (d < bestDiff) {
                bestDiff = d;
                bestI = i;
            }
        }
    }
    if (bestI >= 0 && bestDiff <= 32) {
        return reinterpret_cast<FnCbufAddText>(cands[0][bestI].target);
    }

    // 2) ClientCmd 候选里调用点偏移最接近 46 的(SAR 9568 实测提示)
    //    (变量名 best2/best2Diff: 与第 1 步的 bestI/bestDiff 区分, 2026-08-24)
    int best2 = -1, best2Diff = 0x7FFFFFFF;
    for (int i = 0; i < cnt[0]; ++i) {
        int off = static_cast<int>(cands[0][i].site - fns[0]);
        int d = (off > kSarOffset) ? (off - kSarOffset) : (kSarOffset - off);
        if (d < best2Diff) { best2Diff = d; best2 = i; }
    }
    if (best2 >= 0) {
        return reinterpret_cast<FnCbufAddText>(cands[0][best2].target);
    }

    // 3) ExecuteClientCmd 第一个候选(低置信, 仅尝试)
    if (cnt[1] > 0) {
        ConsoleMsg("P2DS: WARNING: cbuf resolve: using exec[0] -> %p "
                   "(low confidence)\n", cands[1][0].target);
        return reinterpret_cast<FnCbufAddText>(cands[1][0].target);
    }

    ConsoleMsg("P2DS: WARNING: cbuf resolve failed, fall back to polling path\n");
    return nullptr;
}

// p2ds_exit -- 学 SAR 的 sar_exit: 还原全部 hook/命令并卸载插件本身.
// 实现要点(与 sar_exit 同思路):
//   - 回调内只做两件事: ① 在引擎插件列表里找到自己的编号; ② 记录延迟卸载状态;
//   - 真正的 plugin_unload 由 PollExitUnload 在若干毫秒后从轮询路径发出
//     (ExecuteClientCmd 只把命令排进引擎命令缓冲, 由引擎自己的命令循环执行),
//     延迟与 SAR 的 SAFE_UNLOAD_TICK_DELAY(33 tick ≈ 550ms)同量级——保证
//     命令回调栈完全退场, 引擎卸载 DLL 时我们不在自己的栈上.
void CmdExit(const CCommand& args) {
    if (g_ExitPending) {
        ConsoleMsg("P2DS: p2ds_exit: already pending, will unload in a moment\n");
        return;   // 防重复触发(命令在卸载前仍可被再次调用)
    }
    int idx = FindSelfPluginIndex();
    if (idx < 0) {
        ConsoleMsg("P2DS: p2ds_exit: cannot find self in engine plugin list"
                   " (check with plugin_print)\n");
        return;
    }
    // 预取消全部网络请求并等待线程退出(2026-08-24 修复"卡住后崩溃"第二轮):
    // 取消幂等; 等待保证 FreeLibrary 时没有任何本模块工作线程在跑——若线程未
    // 退出就卸载, 线程访问已卸载代码 = 崩溃.
    p2dsnet::CancelTestRequest();
    p2dsnet::CancelChatRequest();
    p2dsnet::CancelVisionRequest();
    p2dsnet::CancelFetchRequest();   // 第两百零八轮: 抓取超时最长 25 s, 不取消的话这 3 s 等不到就该放行卸载了
    ConsoleMsg("P2DS: p2ds_exit: waiting for network threads...\n");
    if (!p2dsnet::WaitAllThreads(3000)) {
        // 线程未退出就卸载 = 必崩; 安全优先: 取消本次卸载, 提示稍后重试
        ConsoleMsg("P2DS: p2ds_exit: CANCELLED - network thread still running, "
                   "try again in a moment\n");
        return;
    }

    char cmd[64];
    snprintf(cmd, sizeof(cmd), "plugin_unload %d", idx);
    // 优先走引擎命令缓冲 Cbuf_AddText(2026-08-24 第二轮修复): ExecuteClientCmd
    // 在部分版本同步执行——从插件回调栈(PollChat)上触发 plugin_unload 会在
    // FreeLibrary 后返回已卸载代码 = 崩溃(用户实测: 打印成功后卡住再崩溃).
    // Cbuf_AddText 只把文本写进引擎命令缓冲, 由引擎自己的帧循环执行, 栈上
    // 没有任何插件代码; tick 延迟让玩家命令回调栈彻底退场.
    if (g_CbufAddText) {
        ConsoleMsg("P2DS: p2ds_exit: %s (via engine command buffer, slot 0)\n", cmd);
        // (2026-08-24: 诊断哨兵 echo 已完成使命后移除——用户实测缓冲执行正常,
        //  且 Portal 2 无 echo 命令会刷 "Unknown command" 噪音)
        g_CbufAddText(0, cmd, 10);   // 延迟 10 tick(约 0.15s), 引擎帧循环执行
        g_ExitPending = true;        // 防重复触发(命令已排, 卸载前仍可被再次调用)
        g_ExitViaCbuf = true;
        g_ExitUnloadIndex = idx;     // 供 3 秒确认 WARNING 提示手动卸载
        g_ExitDeadlineUs = NowQpcUs() + 3000000;   // 3 秒确认窗口
        return;
    }
    // 回退: 轮询路径(200ms 后 ExecuteClientCmd; 仅 Cbuf_AddText 解析失败时使用)
    ConsoleMsg("P2DS: p2ds_exit: unloading in a moment (plugin index %d)...\n", idx);
    g_ExitPending = true;
    g_ExitUnloadIndex = idx;
    g_ExitDeadlineUs = NowQpcUs() + 200000;
}

// p2ds_wait <秒> <指令...> -- 延迟执行控制台指令(2026-08-24).
// 用法:
//   p2ds_wait 1.5 sv_cheats 1
//   p2ds_wait 0.3 echo hello world
//   p2ds_wait 1 bind "x" "say hello"
// - 秒可为小数(0.01~600, 越界钳制并提示);
// - 指令 = 原始参数字符串(ArgS)剥掉开头秒数 token 后的全部内容, **原样保留**,
//   因此带空格无需加引号, 用了引号也会被原样传下去(引擎分词信息不丢失);
// - 注意: Portal 2 没有原生 wait 命令(老版本 Source 引擎才有; SAR 是通过
//   sar_togglewait 把引擎内部被禁用的 m_bWaitEnabled 标志打开才"装"上 wait,
//   见 SAR Cheats.cpp)——p2ds_wait 完全不依赖 wait, 用 QPC 墙钟秒计时,
//   没装 SAR 也能用, 且不限制指令写法;
// - 到期由 PollWaitQueue 每帧轮询, ExecuteClientCmd 缓冲执行(不在回调栈里执行).
void CmdWait(const CCommand& args) {
    if (args.ArgC() < 3) {
        ConsoleMsg("P2DS: p2ds_wait <seconds> <command...> - run a console command"
                   " after N seconds (decimal ok, command may contain spaces"
                   " without quotes)\n");
        return;
    }
    float secs = static_cast<float>(atof(args.Arg(1)));
    if (secs < 0.01f) {
        secs = 0.01f;
        ConsoleMsg("P2DS: p2ds_wait: %s too small, clamped to 0.01s\n", args.Arg(1));
    } else if (secs > 600.0f) {
        secs = 600.0f;
        ConsoleMsg("P2DS: p2ds_wait: %s too large, clamped to 600s\n", args.Arg(1));
    }
    // 指令 = ArgS(原始参数流)去掉命令名与秒数 token.
    // 2026-08-24 用户实测教训: SDK 注释说 ArgS() 不含命令名, 但 Portal 2 的
    // m_pArgSBuffer **包含命令名**(实测: p2ds_wait 2 echo hello 排队的命令变成
    // "2 echo hello", 即只跳了命令名没跳秒数)——先比对 argv[0] 跳掉命令名
    // (两种引擎语义都兼容), 再跳秒数 token.
    const char* raw = args.ArgS();
    if (strncmp(raw, args.Arg(0), strlen(args.Arg(0))) == 0) {
        raw += strlen(args.Arg(0));                // 跳过命令名(实测 Portal 2 含)
        while (*raw == ' ' || *raw == '\t') ++raw;
    }
    const char* p = raw;
    while (*p && *p != ' ' && *p != '\t') ++p;   // 跳过秒数 token
    while (*p == ' ' || *p == '\t') ++p;         // 跳过空白
    if (!*p) {
        ConsoleMsg("P2DS: p2ds_wait: empty command\n");
        return;
    }
    if (g_WaitCount >= P2DS_WAIT_MAX) {
        ConsoleMsg("P2DS: p2ds_wait: queue full (%d), try again later\n", P2DS_WAIT_MAX);
        return;
    }
    PendingWait& w = g_WaitQueue[g_WaitCount++];
    w.deadlineUs = NowQpcUs() + static_cast<long long>(secs * 1000000.0);
    snprintf(w.cmd, sizeof(w.cmd), "%s", p);   // 超长自动截断(上限 512)
    ConsoleMsg("P2DS: p2ds_wait: %.2fs -> %s\n", secs, w.cmd);
}

// p2ds_hold <秒> <+/->命令 -- 持续一段游戏时间的按键状态(2026-08-24, 用户要求).
// 用法:
//   p2ds_hold 1 +forward    // 立即 +forward, 1 秒(游戏时间)后 -forward(向前走一秒)
//   p2ds_hold 0.5 forward   // 无符号自动补 '+': 同 +forward, 0.5 秒后 -forward
//   p2ds_hold 2 -forward    // 输入 '-' 则反过来: 立即 -forward, 2 秒后 +forward
// - 计时受暂停影响(见 PollHoldQueue: 只累计 g_Simulating 的墙钟时间);
// - 命令名只允许字母/数字/下划线(防注入), 单 token(如 +forward/+jump/+duck);
// - 同一命令已有挂起条目时拒绝(防 +- 交错时序混乱).
void CmdHold(const CCommand& args) {
    if (args.ArgC() < 3) {
        ConsoleMsg("P2DS: p2ds_hold <seconds> <+/->command - hold a +/- input "
                   "state for N game seconds (e.g. p2ds_hold 1 +forward; "
                   "auto-adds '+' if no sign; '-' reverses)\n");
        return;
    }
    float secs = static_cast<float>(atof(args.Arg(1)));
    if (secs < 0.05f) {
        secs = 0.05f;
        ConsoleMsg("P2DS: p2ds_hold: %s too small, clamped to 0.05s\n", args.Arg(1));
    } else if (secs > 600.0f) {
        secs = 600.0f;
        ConsoleMsg("P2DS: p2ds_hold: %s too large, clamped to 600s\n", args.Arg(1));
    }
    const char* rawCmd = args.Arg(2);
    const char* base = rawCmd;
    bool minus = false;
    if (*rawCmd == '+' || *rawCmd == '-') {
        minus = (*rawCmd == '-');
        ++base;
    }
    if (!base[0]) {
        ConsoleMsg("P2DS: p2ds_hold: empty command name\n");
        return;
    }
    for (const char* p = base; *p; ++p) {
        if (!isalnum(static_cast<unsigned char>(*p)) && *p != '_') {
            ConsoleMsg("P2DS: p2ds_hold: invalid command name '%s' "
                       "(alnum/underscore only)\n", rawCmd);
            return;
        }
    }
    if (strlen(base) > 63) {
        ConsoleMsg("P2DS: p2ds_hold: command name too long\n");
        return;
    }
    // 去重: 同命令已有挂起条目则拒绝(防 +- 交错把状态搞乱)
    for (int i = 0; i < g_HoldCount; ++i) {
        if (strcmp(g_HoldQueue[i].cmd, base) == 0) {
            ConsoleMsg("P2DS: p2ds_hold: '%s' already holding, ignored\n", base);
            return;
        }
    }
    if (g_HoldCount >= P2DS_HOLD_MAX) {
        ConsoleMsg("P2DS: p2ds_hold: queue full (%d), try again later\n", P2DS_HOLD_MAX);
        return;
    }
    PendingHold& h = g_HoldQueue[g_HoldCount++];
    h.elapsedUs = 0;
    h.durationUs = static_cast<long long>(secs * 1000000.0);
    snprintf(h.cmd, sizeof(h.cmd), "%s", base);
    h.releaseOnStart = minus;
    h.pressed = true;   // 2026-08-29: 上面已立即执行 first 命令, 标记已按下
                        // (防止 PollHoldQueue 的延迟按下逻辑重复执行 press)
    h.hasStartPos = false;   // 2026-08-29+: 撞墙检测基准坐标(下一帧记录)
    h.blocked = false;

    char first[80], later[80];
    snprintf(first, sizeof(first), "%c%s", minus ? '-' : '+', base);
    snprintf(later, sizeof(later), "%c%s", minus ? '+' : '-', base);
    if (ExecuteClientCmd && g_EngineClient) {
        ExecuteClientCmd(g_EngineClient, first);
        ConsoleMsg("P2DS: p2ds_hold: %.2fs %s -> %s later\n", secs, first, later);
    } else {
        ConsoleMsg("P2DS: p2ds_hold: exec channel not ready\n");
        --g_HoldCount;   // 没执行成功就撤销条目
    }
}

// 把 +xxx 输入命令挂到 hold 队列(2026-08-24, <<A:>> 动作与 p2ds_hold 共用):
// 立即执行 +xxx, secs 秒(游戏时间, 暂停冻结)后自动执行 -xxx 释放.
// allowDup=true(瞬时动作连写用, 2026-08-24+): 允许同命令重复入队, 新条目自动
// **串行延迟**到前面同命令条目全部结束之后(elapsedUs 从 -延迟 起计)——同批
// 同时按两条 +jump 只会触发一次起跳, 串行短按才有"按两次"的效果(如两条
// <<A:jump>>: 第二条在第一条 0.15s 结束后才按下).
// plusCmd 传空串 = 纯计时占位(<<A:wait>>, 2026-08-24+): 不入按键, 到期只出队;
// 观察循环把"hold 全部结束"当作截图时机, 使 wait 语义 = "等 N 毫秒后立即
// 截图回传"而非"无操作等静止 1.5 秒".
// 返回 false = 未入队(队列满 / 执行通道未就绪; allowDup 时不做同命令去重).
// (allowDup 默认值只在前向声明处给出, 见定义区上方; 默认参数不能重复出现)
bool QueueHold(const char* plusCmd, float secs, bool allowDup) {
    const char* base = plusCmd;
    if (*base == '+' || *base == '-') ++base;
    if (secs < 0.05f) secs = 0.05f;
    if (secs > 600.0f) secs = 600.0f;
    if (!allowDup) {
        // 去重: 同命令已有挂起条目则拒绝(防 +- 交错把状态搞乱, p2ds_hold 场景)
        for (int i = 0; i < g_HoldCount; ++i) {
            if (strcmp(g_HoldQueue[i].cmd, base) == 0) return false;
        }
    }
    if (g_HoldCount >= P2DS_HOLD_MAX) return false;
    long long startDelayUs = 0;
    if (allowDup) {
        // 串行排开: 新条目的开始时刻 = 队列中同命令条目的**最晚结束时刻**
        // (结束时刻 = -elapsedUs + durationUs; elapsedUs 为负表示还没开始)
        for (int i = 0; i < g_HoldCount; ++i) {
            if (strcmp(g_HoldQueue[i].cmd, base) == 0) {
                long long endUs = g_HoldQueue[i].durationUs - g_HoldQueue[i].elapsedUs;
                if (endUs > startDelayUs) startDelayUs = endUs;
            }
        }
    }
    PendingHold& h = g_HoldQueue[g_HoldCount++];
    h.elapsedUs = -startDelayUs;
    h.durationUs = static_cast<long long>(secs * 1000000.0);
    snprintf(h.cmd, sizeof(h.cmd), "%s", base);
    h.releaseOnStart = false;   // <<A:>> 语义: 先按下, 到期松开
    h.pressed = false;
    h.hasStartPos = false;   // 2026-08-29+: 撞墙检测基准坐标(生效时在 PollHoldQueue 记录)
    h.blocked = false;
    if (ExecuteClientCmd && g_EngineClient) {
        if (startDelayUs == 0 && base[0]) {
            // 无延迟条目: 立即按下(与旧行为一致), 标记已按下
            // (2026-08-29: 延迟条目必须等 PollHoldQueue 里 elapsedUs 从负到 0
            // 才按下, 否则串行连写的 +xxx 全在时刻 0 执行, 延迟失去意义)
            char first[80], later[80];
            snprintf(first, sizeof(first), "+%s", base);
            snprintf(later, sizeof(later), "-%s", base);
            ExecuteClientCmd(g_EngineClient, first);
            ConsoleMsg("P2DS: hold: %.2fs %s -> %s later\n", secs, first, later);
            h.pressed = true;
        } else if (base[0]) {
            ConsoleMsg("P2DS: hold: %.2fs %s (press delayed %.0fms)\n",
                       secs, base, startDelayUs / 1000.0);
        }
        return true;
    }
    --g_HoldCount;
    return false;
}

// 角度归一化到 (-180, 180](SAR Utils/Math.cpp AngleNormalize 同款):
// Source 引擎的 yaw 是任意度数但常规归一化到 ±180, 跨 ±180 边界时(如 179+90)
// 不归一化会导致元数据显示"跳变"(269 -> -91)让 AI 误判方向.
static float AngleNormalize(float a) {
    a = fmodf(a, 360.0f);
    if (a > 180.0f) a -= 360.0f;
    if (a < -180.0f) a += 360.0f;
    return a;
}

// 读本地玩家视角(QAngle = pitch,yaw,roll; 虚表 18, SAR 9568, 与 PlayerMeta 同源).
// <<A:look>> 相对转向 = 当前视角 + 增量 -> SetViewAngles 绝对设置(2026-08-24).
bool GetLocalViewAngles(float* pitch, float* yaw) {
    if (!g_EngineClient) return false;
    typedef int (__thiscall* FnGetViewAnglesLocal)(void*, float*);
    FnGetViewAnglesLocal fn = reinterpret_cast<FnGetViewAnglesLocal>(
        VMT<uintptr_t>(g_EngineClient, 18));
    if (!fn || !IsExecutablePtr(reinterpret_cast<const void*>(fn))) return false;
    float va[3] = {0, 0, 0};
    if (!fn(g_EngineClient, va)) return false;
    *pitch = va[0];
    *yaw = va[1];
    return true;
}

// 动作 token 精确匹配(W/jump/look 等后面必须是空白或结尾, 防 "jumpX" 误配)
static bool ActionToken(const char* cmd, const char* token) {
    size_t n = strlen(token);
    if (strncmp(cmd, token, n) != 0) return false;
    return cmd[n] == 0 || cmd[n] == ' ' || cmd[n] == '\t';
}

// 执行一条 <<A:>> 动作(2026-08-24, autoplay 方案 A): 移动/跳跃/蹲/传送门/使用经
// QueueHold(游戏时间); look = 当前视角+增量 -> script SetAngles(绝对, 合法非作弊);
// wait 入队纯计时占位(2026-08-24+): 到期出队后观察循环立即截图(见 QueueHold 注释).
// 结果追加到 result, 返回是否成功执行.
// 注意(2026-08-24): jump/use/attack/attack2 是**瞬时指令**(按下触发一次, 长按不
// 重复)——QueueHold 用 0.12~0.15s 短按即可; 需要重复就写多条动作, 不要长按.
// (2026-08-24+): 瞬时动作同批重复传 allowDup=true——QueueHold 去重会拒绝第二条
// (回传 (拒)), 提示词却教 AI "连续两条 jump = 跳两次", 实现上不可能;
// 现在重复条目自动串行短按(第二条在前一条松开后才按下), 不再被拒.
bool ExecuteAutoPlayAction(const char* cmd, char* result, size_t cap) {
    while (*cmd == ' ' || *cmd == '\t') ++cmd;
    if (!cmd[0]) return false;
    size_t used = strlen(result);
    char note[160];
    if ((cmd[0] == 'W' || cmd[0] == 'S' || cmd[0] == 'A' || cmd[0] == 'D') &&
        (cmd[1] == ' ' || cmd[1] == '\t' || cmd[1] == 0)) {
        int ms = 500;
        if (cmd[1]) ms = atoi(cmd + 1);
        if (ms < 50) ms = 50;
        if (ms > 10000) ms = 10000;
        const char* key = (cmd[0] == 'W') ? "+forward"
                        : (cmd[0] == 'S') ? "+back"
                        : (cmd[0] == 'A') ? "+moveleft" : "+moveright";
        const char* dir = (cmd[0] == 'W') ? "前进" : (cmd[0] == 'S') ? "后退"
                       : (cmd[0] == 'A') ? "左移" : "右移";
        bool ok = QueueHold(key, ms / 1000.0f);
        // v0.6.0(2026-11-14): 记下本批发过移动动作 —— 截图时若位移仍为 0 就是
        // "这一轮白跑", 计数跨轮累计后升级提示(见 g_StuckRounds / AppendBlockedHint).
        // 拒绝的(ok=false)也算: 走了没走动和没发出去同样说明卡住了.
        g_BatchHadMove = true;
        snprintf(note, sizeof(note), "[动作] %s%dms%s\n", dir, ms,
                 ok ? "" : "(拒)");
    } else if (ActionToken(cmd, "jump")) {
        bool ok = QueueHold("+jump", 0.15f, true);   // allowDup: 同批多条串行短按
        snprintf(note, sizeof(note), "[动作] 跳%s\n", ok ? "" : "(拒)");
    } else if (ActionToken(cmd, "duck")) {
        int ms = 300;
        if (cmd[4]) ms = atoi(cmd + 4);
        if (ms < 50) ms = 50;
        if (ms > 10000) ms = 10000;
        bool ok = QueueHold("+duck", ms / 1000.0f);
        snprintf(note, sizeof(note), "[动作] 蹲%dms%s\n", ms, ok ? "" : "(拒)");
    } else if (ActionToken(cmd, "look")) {
        float dp = 0, dy = 0;
        int n = sscanf(cmd + 4, "%f %f", &dp, &dy);
        if (n >= 1) {
            float cp = 0, cy = 0;
            if (GetLocalViewAngles(&cp, &cy)) {
                // 2026-08-24 修复: script GetPlayer().SetAngles 只改服务器实体角度,
                // **不影响客户端本地视角**(实测 ang 不变)——改用引擎官方接口
                // IVEngineClient::SetViewAngles(虚表 19, SAR 9568), SAR 转向同款
                typedef void (__thiscall* FnSetViewAngles)(void*, float*);
                FnSetViewAngles setVa = reinterpret_cast<FnSetViewAngles>(
                    VMT<uintptr_t>(g_EngineClient, 19));
                if (setVa && IsExecutablePtr(reinterpret_cast<const void*>(setVa))) {
                    // 2026-08-24 修复: yaw 必须归一化到 (-180,180](跨 ±180 边界时
                    // 如 179+90=269 会显示成 -91, AI 误判方向); pitch 按 Source
                    // 约定 clamp 到 ±89(超过会视角翻转/cl_pitchup 限制)
                    float pitch = cp + dp;
                    float yaw = AngleNormalize(cy + dy);
                    if (pitch > 89.0f) pitch = 89.0f;
                    if (pitch < -89.0f) pitch = -89.0f;
                    float va[3] = {pitch, yaw, 0};
                    setVa(g_EngineClient, va);
                    // 2026-11-17: look 的两个数是增量(在当前角度上叠加), 不是绝对
                    // 角度 —— 用户实测 AI 连续发 look 0 0 想「回到水平」, 结果视角
                    // 纹丝不动(0 增量 = 不改), 白耗三轮. 纯 0 增量时在回传里直说,
                    // 并指向 face 的绝对写法.
                    const bool lookNoop = (dp > -0.01f && dp < 0.01f) &&
                                          (dy > -0.01f && dy < 0.01f);
                    snprintf(note, sizeof(note),
                             "[动作] 转%.1f/%.1f->(%.1f,%.1f)%s\n",
                             dp, dy, pitch, yaw,
                             lookNoop
                                 ? " (增量是 0, 视角没动; look 是相对量, "
                                   "要绝对设定俯仰/水平请用 face 俯仰 水平)"
                                 : "");
                } else {
                    snprintf(note, sizeof(note),
                             "[动作] look 失败(SetViewAngles 不可用)\n");
                }
            } else {
                snprintf(note, sizeof(note), "[动作] look 失败(读不到当前视角)\n");
            }
        } else {
            snprintf(note, sizeof(note), "[动作] look 参数缺失(应为: look 俯仰 水平)\n");
        }
    } else if (ActionToken(cmd, "face")) {
        // 2026-08-29+: 绝对转向——直接设定目标角度, 不依赖相对累加.
        // 背景: look 是"当前角度+增量", AI 发命令前引用的 ang 可能是几轮前的
        // (玩家手动转视角/Snap 期间角度已漂移), 增量结果与预期不符, devmode
        // 下又无执行回传, AI 只能瞎猜(用户实测: AI 以为在左转实际已右转).
        // face 从元数据 ang 直接写目标值: <<A:face yaw>>(只转水平, 俯仰保持)
        // 或 <<A:face pitch yaw>>(两个都设), 引擎侧归一化到 (-180,180].
        float ap = 0, ay = 0;
        int n = sscanf(cmd + 4, "%f %f", &ap, &ay);
        if (n >= 1) {
            float cp = 0, cy = 0;
            if (GetLocalViewAngles(&cp, &cy)) {
                typedef void (__thiscall* FnSetViewAngles)(void*, float*);
                FnSetViewAngles setVa = reinterpret_cast<FnSetViewAngles>(
                    VMT<uintptr_t>(g_EngineClient, 19));
                if (setVa && IsExecutablePtr(reinterpret_cast<const void*>(setVa))) {
                    // 2026-08-29 修复: 单参数时第一个数就是目标 yaw(如 face -90),
                    // pitch 保持当前; 双参数 = face 俯仰 水平. 此前误用 ay(sscanf
                    // 未写入, 恒 0)——导致任何 face 都转成 yaw=0, AI 四次 face 全
                    // 朝同一方向撞墙(用户实测日志: [动作] 面向(1.6,0.0) 重复 5 次)
                    float pitch = (n >= 2) ? ap : cp;   // 单参数 = 只转 yaw
                    float yaw = AngleNormalize((n >= 2) ? ay : ap);
                    if (pitch > 89.0f) pitch = 89.0f;
                    if (pitch < -89.0f) pitch = -89.0f;
                    float va[3] = {pitch, yaw, 0};
                    setVa(g_EngineClient, va);
                    snprintf(note, sizeof(note),
                             "[动作] 面向(%.1f,%.1f)\n", pitch, yaw);
                } else {
                    snprintf(note, sizeof(note),
                             "[动作] face 失败(SetViewAngles 不可用)\n");
                }
            } else {
                snprintf(note, sizeof(note), "[动作] face 失败(读不到当前视角)\n");
            }
        } else {
            snprintf(note, sizeof(note),
                     "[动作] face 参数缺失(应为: face 水平角 或 face 俯仰 水平)\n");
        }
    } else if (ActionToken(cmd, "turn")) {
        // 2026-08-29+: 相对转向——AI 只写"左转/右转多少度", 插件读真实当前
        // 角度计算绝对目标并归一化, AI 零心算. 背景: face 需要 AI 用元数据
        // ang 心算(右转90 = yaw-90 再归一化), flash-vision 心算符号/归一化
        // 常错(用户实测: 从 -93 "右转90" 算成 -3 而非 177, 连错两次)——turn
        // 把计算全部移进插件: <<A:turn 90>> = 左转90(正=左转, 与 yaw 约定一致),
        // <<A:turn -90>> = 右转90. 俯仰保持当前.
        float d = 0;
        if (sscanf(cmd + 4, "%f", &d) == 1) {
            float cp = 0, cy = 0;
            if (GetLocalViewAngles(&cp, &cy)) {
                typedef void (__thiscall* FnSetViewAngles)(void*, float*);
                FnSetViewAngles setVa = reinterpret_cast<FnSetViewAngles>(
                    VMT<uintptr_t>(g_EngineClient, 19));
                if (setVa && IsExecutablePtr(reinterpret_cast<const void*>(setVa))) {
                    float yaw = AngleNormalize(cy + d);
                    float va[3] = {cp, yaw, 0};
                    setVa(g_EngineClient, va);
                    snprintf(note, sizeof(note),
                             "[动作] 转%.1f->(%.1f,%.1f)\n", d, cp, yaw);
                } else {
                    snprintf(note, sizeof(note),
                             "[动作] turn 失败(SetViewAngles 不可用)\n");
                }
            } else {
                snprintf(note, sizeof(note), "[动作] turn 失败(读不到当前视角)\n");
            }
        } else {
            snprintf(note, sizeof(note),
                     "[动作] turn 参数缺失(应为: turn 左转角度, 负=右转)\n");
        }
    } else if (ActionToken(cmd, "portal1")) {
        bool ok = QueueHold("+attack", 0.12f, true);   // allowDup: 同批多条串行短按
        snprintf(note, sizeof(note), "[动作] 蓝门%s\n", ok ? "" : "(拒)");
    } else if (ActionToken(cmd, "portal2")) {
        bool ok = QueueHold("+attack2", 0.12f, true);   // allowDup: 同批多条串行短按
        snprintf(note, sizeof(note), "[动作] 橙门%s\n", ok ? "" : "(拒)");
    } else if (ActionToken(cmd, "use")) {
        bool ok = QueueHold("+use", 0.15f, true);   // allowDup: 同批多条串行短按
        snprintf(note, sizeof(note), "[动作] 使用%s\n", ok ? "" : "(拒)");
    } else if (ActionToken(cmd, "wait")) {
        int ms = 300;
        if (cmd[4]) ms = atoi(cmd + 4);
        if (ms < 50) ms = 50;
        if (ms > 60000) ms = 60000;
        // 2026-08-24+: wait 入队纯计时占位(空命令)——到期出队后观察循环检测到
        // hold 全部结束会**立即截图回传**, 语义 = "等 N 毫秒后看结果", 与提示词
        // 一致(旧实现"无操作"实际要等静止 1.5 秒, AI 感知的等待时长严重不符)
        bool ok = QueueHold("", ms / 1000.0f, true);
        snprintf(note, sizeof(note), "[动作] 等%dms%s\n", ms, ok ? "" : "(拒)");
    } else {
        return false;   // 未知动作: 不执行也不计数(整条回复按普通文本处理)
    }
    size_t n = strlen(note);
    if (used + n < cap) {
        memcpy(result + used, note, n + 1);
    }
    return true;
}

// 解析回复中的 <<A:...>> 动作命令(2026-08-24, autoplay 方案 A).
// 逐行匹配(与 FileAgent 同款: 单独成行); 执行结果追加进 result; 返回动作数
// (调用方并入 cmds, 让工具循环照常继续/对玩家透明).
int ProcessAutoPlayActions(const char* reply, char* result, size_t cap) {
    if (!reply || !reply[0]) return 0;
    int count = 0;
    g_AutoHudCmds[0] = 0;   // HUD(v0.6.0): 每批动作重新攒
    // v0.6.0(2026-11-14, 用户实测"暂停插话那轮它照样发了动作行"): 暂停/主菜单下
    // 移动键被菜单吃掉, 动作批执行了也等于没动, 还会白记一轮 batch. 插件侧硬拦:
    // 不执行、把原因写回结果, 让模型改成一整段说明(等玩家恢复游戏再动手).
    if (InMenuOrPaused()) {
        int skipped = 0;
        const char* q = reply;
        while (*q) {
            const char* nl = strchr(q, '\n');
            const size_t lineLen = nl ? static_cast<size_t>(nl - q) : strlen(q);
            if (lineLen > 4 && strncmp(q, "<<A:", 4) == 0) ++skipped;
            if (!nl) break;
            q = nl + 1;
        }
        if (skipped > 0) {
            const size_t used = strlen(result);
            if (used < cap) {
                snprintf(result + used, cap - used,
                         "[动作] 游戏处于暂停/菜单, %d 条动作没有执行(按了也没用). "
                         "恢复游戏后重新发动作行\n", skipped);
            }
            ConsoleMsg("P2DS: autoplay: %d action(s) skipped (game paused/menu)\n", skipped);
            return 0;
        }
    }
    // v0.6.0(2026-11-14, 玩家实测 "卡得比之前还死, 就在一面墙左右来回蹭"):
    // 只给 [原地未动 x2] 提示没用 —— AI 看图确信 "门就在眼前", 把 "先退后" 当建议忽略,
    // 继续对着同一面墙按 W. 插件侧强制脱困: 连续 2~4 轮没位移时, 丢弃模型这一批的
    // 全部动作, 换成固定脱困序列(后退 -> 左转90度 -> 前进), 并把改写写回 result.
    // >=5 轮就不再强制(彻底卡住: 让它报告并静止等玩家, 免得无限空转烧钱).
    if (g_AutoPlayLoop && !g_DevMode && g_StuckRounds >= 2 && g_StuckRounds <= 4) {
        bool hasAct = false;
        for (const char* q = reply; *q; ) {
            const char* nl = strchr(q, '\n');
            const size_t lineLen = nl ? static_cast<size_t>(nl - q) : strlen(q);
            if (lineLen > 4 && strncmp(q, "<<A:", 4) == 0) {
                hasAct = true;
                break;
            }
            if (!nl) break;
            q = nl + 1;
        }
        if (hasAct) {
            float cp = 0.0f, cy = 0.0f;
            float newYaw = 0.0f;
            const bool haveYaw = GetLocalViewAngles(&cp, &cy);
            if (haveYaw) newYaw = AngleNormalize(cy + 90.0f);
            char escCmd[64] = {0};
            ExecuteAutoPlayAction("S 900", result, cap);   // 先拉开与墙的距离
            ++count;
            if (haveYaw) {
                snprintf(escCmd, sizeof(escCmd), "face %.0f", newYaw);
                ExecuteAutoPlayAction(escCmd, result, cap);
                ++count;
            }
            ExecuteAutoPlayAction("W 700", result, cap);
            ++count;
            snprintf(g_AutoHudCmds, sizeof(g_AutoHudCmds),
                     "S 900%s%s / W 700", haveYaw ? " / face " : "",
                     haveYaw ? escCmd + 5 : "");
            const size_t used = strlen(result);
            if (used < cap) {
                snprintf(result + used, cap - used,
                         "[插件强制脱困] 连续 %d 轮没动, 你的动作被改写成: 后退900ms"
                         " -> 左转90度%s -> 前进700ms. 马上截图, 按新 pos 重新规划, "
                         "不要再对着同一面墙按 W\n",
                         g_StuckRounds, haveYaw ? "" : "(读不到视角, 已跳过)");
            }
            ConsoleMsg("P2DS: autoplay: forced escape (stuck x%d, model actions dropped) - "
                       "S 900, face %.0f, W 700\n", g_StuckRounds, newYaw);
            return count;
        }
    }
    const char* p = reply;
    while (*p) {
        const char* nl = strchr(p, '\n');
        size_t lineLen = nl ? static_cast<size_t>(nl - p) : strlen(p);
        if (lineLen > 4 && strncmp(p, "<<A:", 4) == 0) {
            char line[160] = {0};
            size_t n = lineLen;
            if (n >= sizeof(line)) n = sizeof(line) - 1;
            memcpy(line, p, n);
            line[n] = 0;
            char* end = strstr(line, ">>");
            if (end) *end = 0;
            if (ExecuteAutoPlayAction(line + 4, result, cap)) {
                ++count;
                // HUD(v0.6.0): 另攒一份 ASCII 动作串给屏幕上的进度条用
                // (result 里是中文 [动作] 说明, 引擎字体画中文不可靠)
                const size_t hudUsed = strlen(g_AutoHudCmds);
                if (hudUsed + 4 < sizeof(g_AutoHudCmds)) {
                    snprintf(g_AutoHudCmds + hudUsed, sizeof(g_AutoHudCmds) - hudUsed,
                             "%s%s", hudUsed ? "  " : "", line + 4);
                }
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    return count;
}

// 更新提示词(设置页按钮, 2026-08-21): 删除运行时系统提示词与关卡描述文件,
// 再重新释放内嵌版——用于 DLL 里内嵌的提示词/关卡描述更新后刷新游戏目录的旧文件.
// (老运行时文件"已存在则不覆盖"策略会让旧内容一直生效, 此功能强制重建.)
void UpdatePromptsFiles() {
    char path[MAX_PATH];
    int deleted = 0;
    snprintf(path, sizeof(path), "%s\\system_prompt.txt", g_ContentDir);
    if (DeleteFileA(path)) ++deleted;

    // 删除 level_description 下全部文件
    char pat[MAX_PATH];
    snprintf(pat, sizeof(pat), "%s\\level_description\\*", g_ContentDir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            snprintf(path, sizeof(path), "%s\\level_description\\%s",
                     g_ContentDir, fd.cFileName);
            if (DeleteFileA(path)) ++deleted;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }

    // 重新释放内嵌版: 关卡描述立即重写(同步——玩家点按钮等结果, 删除后必须
    // 马上重建, 不走后台分帧路径); 系统提示词下次聊天时 LoadSystemPrompt
    // 发现缺失会写回, 这里也直接写一份保持即时生效
    ReleaseLevelDescriptions(true);
    char* sysBuf = LoadSystemPrompt(0);   // mode=0: 强制主版(不管当前是否 autoplay)
    free(sysBuf);                          // 这里只要"缺失就写回"的副作用, 内容本身不用
    ReleaseAutoplayPrompt();   // autoplay 提示词: 强制覆盖刷新(2026-08-24)
    ReleaseRefDocs();          // 参考资料(关卡清单/指令手册/结构常识): 同上, 强制覆盖(2026-11-17)
    // 第两百一十三轮: 已刷到本次构建的版本 —— 记下指纹, 欢迎卡片的"立即更新"提示随之消失
    snprintf(g_SavedStamp, sizeof(g_SavedStamp), "%s", g_EmbedStamp);
    g_PromptUpdateNeeded = false;
    SaveSettings();

    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText),
             "Prompts updated (%d old files removed)", deleted);
    ConsoleMsg("P2DS: prompts refreshed: %d files deleted, embedded re-released\n", deleted);
}

// 用系统默认浏览器打开 DeepSeek 开放平台(shell32 ShellExecuteA 运行时获取, 不链接 shell32.lib)
void OpenDeepSeekPlatform() {
    typedef HINSTANCE (WINAPI* FnShellExecuteA)(HWND, const char*, const char*, const char*, const char*, int);
    static FnShellExecuteA pShell = nullptr;
    if (!pShell) {
        HMODULE h = LoadLibraryA("shell32.dll");
        if (h) pShell = reinterpret_cast<FnShellExecuteA>(GetProcAddress(h, "ShellExecuteA"));
    }
    if (pShell) {
        pShell(nullptr, "open", "https://platform.deepseek.com", nullptr, nullptr, 1 /*SW_SHOWNORMAL*/);
        ConsoleMsg("P2DS: opening DeepSeek platform in browser\n");
    } else {
        ConsoleMsg("P2DS: WARNING: shell32 unavailable, cannot open browser\n");
    }
}

// 读取运行时系统提示词(autoplay 模式用 autoplay 版, 2026-08-24);
// 不存在则解压内嵌默认并写回文件. mode: -1=按 g_AutoPlay, 0=强制主版, 1=强制 autoplay 版.
// 第两百一十三轮: 返回 malloc 出来的整段文本(调用方 free), 长度按内容定 ——
// 不再有 128 KB 固定缓冲; 内嵌版是 MSZIP 压缩的, 解压后正好是原文.
char* LoadSystemPrompt(int mode) {
    const bool useAuto = (mode == 1) || (mode == -1 && g_AutoPlay);
    const char* fileName = useAuto ? "system_prompt_autoplay.txt" : "system_prompt.txt";
    const P2dsBlob& embedded = useAuto ? kP2dsSystemPromptAutoplay : kP2dsSystemPrompt;
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\%s", g_ContentDir, fileName);
    // 玩家可编辑的运行时版本优先(能改就不用内嵌的)
    FILE* f = fopen(path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        const long size = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (size >= 0) {
            const size_t kMaxPromptFile = 4 * 1024 * 1024;   // 手改坏了也别把内存吃光
            const size_t want = (size_t)size > kMaxPromptFile ? kMaxPromptFile : (size_t)size;
            char* out = static_cast<char*>(malloc(want + 1));
            if (out) {
                const size_t n = fread(out, 1, want, f);
                fclose(f);
                out[n] = 0;
                if ((size_t)size > want) {
                    ConsoleMsg("P2DS: WARNING: %s is %d bytes, only the first %d are used\\n",
                               fileName, (int)size, (int)want);
                    // 截断点可能劈开 UTF-8 多字节字符 —— 非法字节会让请求 HTTP 400
                    size_t cut = n;
                    while (cut > 0 && ((unsigned char)out[cut] & 0xC0) == 0x80) --cut;
                    if (cut > 0 && ((unsigned char)out[cut - 1] & 0x80) != 0) --cut;
                    out[cut] = 0;
                }
                return out;
            }
            fclose(f);
        } else {
            fclose(f);
        }
    }
    // 内置默认: 由 PreBuildEvent 调用 gen_prompt.ps1 生成(MSZIP 压缩); 写回文件是为了
    // 让玩家可以就地修改运行时版本
    char err[256];
    char* out = p2dsblob::Decompress(embedded, err, sizeof(err));
    if (!out) {
        ConsoleMsg("P2DS: WARNING: embedded %s unavailable: %s\\n", fileName, err);
        out = static_cast<char*>(malloc(1));
        if (out) out[0] = 0;
        return out;
    }
    f = fopen(path, "wb");
    if (f) {
        fwrite(out, 1, strlen(out), f);
        fclose(f);
    }
    return out;
}

