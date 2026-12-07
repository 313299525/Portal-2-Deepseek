
// ============================================================================
// 对外接口
// ============================================================================

// ============================================================================
// DLL 卸载时的救火入口(第百二十六轮)
//
// 引擎换图/回主菜单时不一定调用 IServerPluginCallbacks::Unload —— 实测一局 8 次
// "Loaded plugin p2ds" 而 crash box 里 0 次 disarmed. DLL 一旦被卸掉, 我们装在
// 引擎单例上的 vptr 就成了指向已卸载模块的指针. 所以在 DllMain(DLL_PROCESS_DETACH)
// 里再还原一次: 只写指针 + VirtualQuery, 不打印不分配, 在加载器锁里也安全.
// ============================================================================
void RestoreEngineHooksOnDetach() {
    RestoreEveryVmtPatch();
}

// 注意: 本文件在匿名命名空间之外(见 P2dsUI.cpp), 只有这里的函数有外部链接,
// 跨编译单元(p2ds.cpp)才调得到. 第百二十六轮踩过一次: 这个入口原先写在
// 09_Hooks.inc(匿名命名空间内), 结果 LNK2001 无法解析的外部符号.

void TogglePopup() {
    g_PopupOpen = !g_PopupOpen;
}

bool IsPopupOpen() {
    return g_PopupOpen;
}

// 2026-08-29: 地图名统一剥掉 ".bsp" 后缀(LevelInit 的 pMapName 与 host_map
// 的值都可能带扩展名——用户实测 host_map = "sp_a1_intro1.bsp"). 若不剥:
// 元数据 level=sp_a1_intro1.bsp, AI 按元数据发 <<RL:sp_a1_intro1.bsp>> 会去
// 读 sp_a1_intro1.bsp.txt(不存在), 关卡描述永远读不到; 且 AI 判断换图/关卡
// 对照也会被后缀干扰.
static void StripBspSuffix(char* name, size_t cap) {
    if (!name || !name[0]) return;
    size_t len = strlen(name);
    if (len >= 5 && _stricmp(name + len - 4, ".bsp") == 0) {
        name[len - 4] = 0;
    }
}

void SetGameState(bool inLevel, bool simulating, const char* mapName) {
    if (inLevel != g_InLevel) {
        // 关卡状态切换时面板句柄会变化, 清空目标面板缓存,
        // 让钩子在新的界面场景里重新识别
        g_TopPanel = 0;
        g_PausePanel = 0;
        g_MenuPanel = 0;
        g_MenuCycleTick = 0;
        g_MenuCycleQpc = 0;
        g_MenuLastSeen = 0;
        g_MenuPrevLast = 0;
        g_MenuStableTop = 0;
        g_PauseSeenTick = 0;   // 旧地图的暂停面板信号作废
        g_CoopMenuOpen = false;   // 合作 Esc 菜单锁存复位(换图后旧句柄作废)
        g_CoopMenuPollUs = 0;
        // 第百二十九轮: 换关是"引擎重建自己 VGUI"的时刻 —— 之后 3 秒我们不放任何绘制.
        UiHoldDrawing(inLevel ? "a level started loading" : "back to the menu");
        if (!inLevel) {
            // 回到主菜单: 削减内容, 默认隐藏对话浮层(聊天按钮可再显示)
            g_ChatManualHidden = true;
            g_ChatInputFocused = false;
        }
    }
    g_InLevel = inLevel;
    g_Simulating = simulating;
    if (inLevel && mapName && mapName[0]) {
        snprintf(g_CurLevelName, sizeof(g_CurLevelName), "%s", mapName);
        StripBspSuffix(g_CurLevelName, sizeof(g_CurLevelName));   // 2026-08-29
        // 关卡要点回声(v0.5.0): 地图名真的变了才打一次 —— SetGameState 每帧都被调,
        // 不加这道比较会把同一关的要点刷满控制台
        if (strcmp(g_LevelLogLevel, g_CurLevelName) != 0) {
            LogLevelDesc(g_CurLevelName);
        }
    } else if (!inLevel) {
        g_CurLevelName[0] = 0;
        // 回主菜单: 清掉"本关"记录, 下次进同一关能再打一次控制台回声/再附一次要点
        g_LevelLogLevel[0] = 0;
        g_LevelBriefLevel[0] = 0;
        g_LevelBriefMark = -1;
    }
}

// 情境系统(第百五十一轮): 引擎每帧回调的入口. 真正的求值在 14c 的匿名命名空间里,
// 这里只做一层转发, 让 p2ds.cpp 不必知道 14c 内部的名字.
void SpriteRvProbeTick() {
    SpriteRvProbeTickInner();
}

void SceneTick(bool simulating) {
    SceneTickInner(simulating);
}

// 第百五十八轮(玩家 m01108): 每次进图(含读档、含从菜单回到同一张图)都把情境运行时重新计时.
// SceneLoadForMap 只在"地图名变了"时才跑, 同一张图重进时 fired 计数还停在老值 —— 那会让
// "进图摆一次坐标"这种 maxTriggers=1 的情境再也触发不了. 这里**不清** g_SceneMap / g_Scenes:
// 内存里的改动(包括还没存盘的)原样保留, 只把触发计数、冷却与进图计时归零.
// 定义必须放在这里(命名空间 p2dsui 里, 不是上面的匿名命名空间), 否则 p2ds.cpp 链接不到.
void SceneOnLevelInit() {
    SceneResetRuntime();
    g_SceneLevelUs    = NowQpcUs();
    g_SceneNextEvalUs = 0;
    // 第两百零六轮(玩家 m05907): 换关要给 autoplay 收尾 —— 上一关在飞的请求必须作废,
    // 否则它算完动作照旧执行, 人已经在新关卡, 一起步位置就歪. 这里只置标志: LevelInit
    // 还在引擎调用栈里, 对话状态与堆留给下一帧的 PollChat(HandleLevelSwitch)收拾.
    g_LevelSwitchPending = true;
}

// 第两百零一轮(玩家 m04534): 回血 / 摔落伤害. 每次进图(含读档)都要跑一次:
//   ① 规则类在 LevelInit 里把 player_regenerates_health 重新设成 ON
//      (portal_gamerules.cpp:106-109), 玩家选"关回血"的话这里得再压一次;
//   ② 换图后 g_pGameRules 是新建的对象, 摔伤打开时重装一次 —— 已经装好的会被
//      InstallFallDamage 自己认出来(虚表槽已经是我们的函数), 不会重复打补丁.
void RulesOnLevelInit() {
    p2dsrules::ApplyRegen(g_RegenOn, g_RegenWait);
    if (g_FallDamageOn) p2dsrules::InstallFallDamage(g_FallSafeSpeed, g_FallScale);
}

// 版面自检(第六十二轮): 把所有关键矩形的实际像素和"是否完整落在游戏窗口内"报出来.
// 只算几何不画东西, 所以主菜单/暂停/游玩中都能跑; 换分辨率或换显示器后跑一次
// p2ds_ui_status 就能确认位置与大小没出问题.
void LogLayoutReport() {
    if (g_ScrW <= 0 || g_ScrH <= 0) {
        ConsoleMsg("  layout: screen size unknown yet (wait until the UI has drawn once)\n");
        return;
    }
    const int margin = S(24.0f);
    const int barW = S(480.0f), barH = S(34.0f);
    const int popW = S(480.0f), popH = S(P2DS_POPUP_H);
    int px = 0, py = 0;
    CalcPopupPos(px, py);
    const int barX1 = g_BarX + barW, barY1 = g_BarY + barH;
    const int popX1 = px + popW, popY1 = py + popH;

    // 聊天卡片矩形由 DrawChatOverlay 每帧写入; 还没画过就按最宽估算
    int chatW = S(P2DS_CHAT_WIDTH), chatH = 0;
    if (g_ChatCardX1 > g_ChatCardX0 && g_ChatCardY1 > g_ChatCardY0) {
        chatW = g_ChatCardX1 - g_ChatCardX0;
        chatH = g_ChatCardY1 - g_ChatCardY0;
    }

    int cirX = 0, cirY = 0, cirR = 0;
    GetCircleButtonGeom(cirX, cirY, cirR);
    int cbX = 0, cbY = 0, cbR = 0;
    GetChatButtonGeom(cbX, cbY, cbR);

    const bool barFits = (g_BarX >= 0 && barX1 <= g_ScrW && g_BarY >= 0 && barY1 <= g_ScrH);
    const bool popFits = (px >= 0 && popX1 <= g_ScrW && py >= 0 && popY1 <= g_ScrH);
    const bool chatFits = (margin + chatW <= g_ScrW && chatW > 0);
    const bool cirFits = (cirX - cirR >= 0 && cirX + cirR <= g_ScrW &&
                          cirY - cirR >= 0 && cirY + cirR <= g_ScrH);
    // 自动游玩 HUD: 起点让到聊天卡片右侧, 还要求至少 S(240) 宽
    const int hudNeed = margin * 2 + S(P2DS_CHAT_WIDTH) + S(10.0f) + S(240.0f);
    const bool hudFits = (hudNeed <= g_ScrW);

    ConsoleMsg("  layout: scale=%.3f font tall=%d base=%d\n", g_UIScale,
               (g_Font && GetFontTall) ? GetFontTall(g_Surface, UiFont()) : 0, g_FontBaseTall);
    ConsoleMsg("  layout: bar=(%d,%d)-(%d,%d) fits=%d   popup=(%d,%d)-(%d,%d) fits=%d\n",
               g_BarX, g_BarY, barX1, barY1, barFits ? 1 : 0,
               px, py, popX1, popY1, popFits ? 1 : 0);
    ConsoleMsg("  layout: chat=(%d,%d)-(%d,%d) w=%d h=%d fits=%d\n",
               margin, margin, margin + chatW, margin + chatH, chatW, chatH, chatFits ? 1 : 0);
    ConsoleMsg("  layout: circle=(%d,%d) r=%d fits=%d   chatbtn=(%d,%d) r=%d\n",
               cirX, cirY, cirR, cirFits ? 1 : 0, cbX, cbY, cbR);
    ConsoleMsg("  layout: hud fits=%d (needs %d px: card %d + gap + min %d + margins)\n",
               hudFits ? 1 : 0, hudNeed, S(P2DS_CHAT_WIDTH), S(240.0f));
    if (!barFits || !popFits || !chatFits || !cirFits || !hudFits) {
        ConsoleMsg("  layout: WARNING: part of the UI does not fit - raise the game resolution,"
                   " or drag the menu bar back inside the screen\n");
    }
}

void PrintStatus() {
    ConsoleMsg("P2DS UI status:\n");
    ConsoleMsg("  panel hook: %d\n", g_Hooked);
    ConsoleMsg("  paint hook: hooked=%d verified=%d bad=%d calls=%d mode=%d\n",
               g_EngineVGuiHooked, g_PaintVerified, g_PaintHookBad,
               g_PaintHookCalls, g_PaintMode);
    ConsoleMsg("  draw bracket: resolved=%d failed=%d faults=%d start=0x%X finish=0x%X code=%d starts=%d fins=%d\n",
               g_BracketResolved, g_BracketFailed, g_BracketFaults,
               reinterpret_cast<uintptr_t>(g_StartDrawing),
               reinterpret_cast<uintptr_t>(g_FinishDrawing),
               g_ResolveFailCode, g_ResolveStarts, g_ResolveFins);
    ConsoleMsg("  surface: %d\n", g_Surface != nullptr);
    ConsoleMsg("  input system: %d\n", g_InputSystem != nullptr);
    {
        int over = -1;
        POINT pt;
        if (s_GameWindow && GetCursorPos(&pt) && ScreenToClient(s_GameWindow, &pt)) {
            over = UiSwallowsMousePoint(pt.x, pt.y) ? 1 : 0;
        }
        const PathUiGeom& pg = g_PathUiGeom;
        ConsoleMsg("  input routing: wndproc subclassed=%d hwnd=0x%X rewrapped=%u, mouse msgs seen=%u swallowed=%u,"
                   " raw input msgs=%u eaten=%u, drag moves eaten=%u, isbuttondown hook=%d blocked=%u, cursor over our ui=%d,"
                   " path panel=(%d,%d)-(%d,%d) visible=%d\n",
                   g_OriginalWndProc ? 1 : 0,
                   static_cast<unsigned>(reinterpret_cast<uintptr_t>(s_GameWindow)),
                   g_WndRewrap, g_WndMsgMouse, g_WndMsgSwallowed, g_WndRawMsg, g_WndRawEaten, g_WndMoveEaten,
                   IsButtonDownOrig ? 1 : 0, g_IsDownBlocked, over,
                   pg.px, pg.py, pg.px + pg.pw, pg.py + pg.ph,
                   PathUiVisibleNow() ? 1 : 0);
    }
    ConsoleMsg("  font: %u tall=%d base=%d scale=%.2f\n",
               g_Font,
               (g_Font && GetFontTall) ? GetFontTall(g_Surface, UiFont()) : 0,
               g_FontBaseTall,
               g_UIScale);
    ConsoleMsg("  screen: %dx%d\n", g_ScrW, g_ScrH);
    LogLayoutReport();   // 版面自检: 各矩形定位与越界标志(第六十二轮)

    int iconValid = 0;
    if (g_Surface && IsTextureIDValid && g_IconTexture != -1) {
        iconValid = IsTextureIDValid(g_Surface, g_IconTexture);
    }
    int tw = 0, th = 0;
    if (g_Surface && DrawGetTextureSize && g_IconTexture != -1) {
        DrawGetTextureSize(g_Surface, g_IconTexture, tw, th);
    }
    ConsoleMsg("  icon texture: id=%d valid=%d size=%dx%d\n", g_IconTexture, iconValid, tw, th);
    ConsoleMsg("  panels: top=0x%X pause=0x%X menu=0x%X stableTop=0x%X\n",
               g_TopPanel, g_PausePanel, g_MenuPanel, g_MenuStableTop);
    for (int i = 0; i < 8; ++i) {
        if (g_PanelNames[i][0]) {
            ConsoleMsg("    recent panel: %s\n", g_PanelNames[i]);
        }
    }

    ConsoleMsg("  state: inLevel=%d simulating=%d visible=%d coop=%d engpaused=%d clpaused=%d menuopen=%d gameui=%d pauseslot=%d/%d/%d\n",
               g_InLevel, g_Simulating, InMenuOrPaused(),
               (g_CurLevelName[0] != 0 && strncmp(g_CurLevelName, "mp_", 3) == 0) ? 1 : 0,
               (IsPausedFn && g_EngineClient) ? (IsPausedFn(g_EngineClient) ? 1 : 0) : -1,
               (g_ClPausedVar && g_ClPausedVar->m_pszString &&
                strcmp(g_ClPausedVar->m_pszString, "1") == 0) ? 1 : 0,
               g_CoopMenuOpen ? 1 : 0,
               g_IsGameUIVisibleFn ? (g_IsGameUIVisibleFn(g_EngineVGui) ? 1 : 0) : -1,
               g_PauseSlotVerified ? 1 : 0, g_PauseSlotBad ? 1 : 0, g_PauseSlotSamples);
    ConsoleMsg("  popup: %s view=%d focus=%d\n",
               g_PopupOpen ? "open" : "closed", g_PopupView, g_FocusField);
    ConsoleMsg("  content dir: %s\n", g_ContentDir);
    ConsoleMsg("  model: %s (api: %s)\n", g_Model, ApiModelName(g_Model));
    ConsoleMsg("  key: %s (%d chars)\n",
               g_Key[0] ? "(set)" : "(empty)", (int)strlen(g_Key));
    ConsoleMsg("  commands: open=%d status=%d chat_clear=%d history=%d screenshot=%d snap=%d exit=%d wait=%d hold=%d stop=%d\n",
               g_CmdOpenUI && g_CmdOpenUI->m_bRegistered,
               g_CmdStatus && g_CmdStatus->m_bRegistered,
               g_CmdChatClear && g_CmdChatClear->m_bRegistered,
               g_CmdHistory && g_CmdHistory->m_bRegistered,
               g_CmdScreenshot && g_CmdScreenshot->m_bRegistered,
               g_CmdSnap && g_CmdSnap->m_bRegistered,
               g_CmdExit && g_CmdExit->m_bRegistered,
               g_CmdWait && g_CmdWait->m_bRegistered,
               g_CmdHold && g_CmdHold->m_bRegistered,
               g_CmdStop && g_CmdStop->m_bRegistered);
    // 第两百二十轮之二(玩家 m08742): agent 的换关命令走这条通道, 解析失败会退回
    // ClientCmd 并被 FCVAR_CLIENTCMD_CAN_EXECUTE 拦掉, 所以这里要能一眼看出来.
    ConsoleMsg("  engine: cbuf_add_text=%s (agent console commands)\n",
               g_CbufAddText ? "resolved" : "(missing - map/changelevel will be rejected)");
    ConsoleMsg("  screenshot: pending=%d last=%s\n", g_ScreenshotPending ? 1 : 0,
               g_ScreenshotLast[0] ? g_ScreenshotLast : "(none)");
    ConsoleMsg("  cvars: model=%d key=%d thinking=%d search=%d paintmode=%d autoplay=%d devmode=%d allowcmd=%d "
               "tts=%d tts_volume=%d tts_voice=%d tts_max_chars=%d asr=%d asr_send=%d asr_max_sec=%d asrbox=%d\n",
               g_VarModel != nullptr, g_VarKey != nullptr,
               g_VarThinking != nullptr, g_VarSearch != nullptr,
               g_VarPaintMode != nullptr, g_VarAutoPlay != nullptr,
               g_VarDevMode != nullptr, g_VarAllowCmd != nullptr,
               g_VarTts != nullptr, g_VarTtsVolume != nullptr, g_VarTtsVoice != nullptr,
               g_VarTtsMaxChars != nullptr,
               g_VarAsr != nullptr, g_VarAsrSend != nullptr, g_VarAsrMaxSec != nullptr,
               g_VarAsrBox != nullptr);
    ConsoleMsg("  cvar voice: voice_key=%d value=%s\n",
               g_VarVoiceKey != nullptr, g_VoiceKey[0] ? g_VoiceKey : "(none)");
    // v0.5.0 网页抓取(<<FETCH:url>>): 开关 / 是否正在抓 / 抓哪个网址(第百二十轮起开关是命令 p2ds_fetch 0|1, 不再是 cvar)
    ConsoleMsg("  cvar fetch: enabled=%d (command p2ds_fetch 0|1) waiting=%d url=%s\n",
               g_FetchEnabled ? 1 : 0, g_WaitingFetch ? 1 : 0,
               g_WaitingFetchUrl[0] ? g_WaitingFetchUrl : "(none)");
    // v0.6.0 多帧历史: cvar 存在性 / 每轮额外重挂几帧(0 = 只挂当前帧)
    ConsoleMsg("  cvar frames: frames=%d (0 = current frame only)\n", g_Frames);
    // 第七十六轮: 除了模式与目标人数, 再把引擎自己的 maxplayers 读出来对照
    // (单人图必须是 1 —— 2 以上引擎就判成多人模式, 暂停和单人脚本都会失效)
    {
        const char* mpTxt = "(unreadable)";
        char mpBuf[48];
        mpBuf[0] = 0;
        if (g_pCVar && FindCommandBase) {
            ConVar* mpc = reinterpret_cast<ConVar*>(FindCommandBase(g_pCVar, "maxplayers"));
            if (IsReadablePtr(mpc) && IsReadablePtr(mpc->m_pszString)) {
                snprintf(mpBuf, sizeof(mpBuf), "%s", mpc->m_pszString);
                mpTxt = mpBuf;
            }
        }
        ConsoleMsg("  cvar unlock: mode=%d patched=%d cap=%d (developer switch, never saved; engine maxplayers=%s is left alone)\n",
                   p2dsunlock::Mode(), p2dsunlock::Installed() ? 1 : 0,
                   p2dsunlock::TargetPlayers(), mpTxt);
    }
    // 第百八十六轮: 凝胶总闸 —— engine_flag 是本次进图 CM_RegisterPaintMap 写进去的值(1 = 这张图能喷)
    ConsoleMsg("  cvar gel: mode=%d patched=%d engine_flag=%d (developer switch, never saved; every map becomes paintable on the next map load)\n",
               p2dsgel::Mode(), p2dsgel::Installed() ? 1 : 0, p2dsgel::EngineFlag());
    // 第两百二十轮之八: 读档守门 —— armed=1 表示 load 已经指向我们的包装(读档前会先还原补丁)
    ConsoleMsg("  cvar gel loadguard: mode=%d armed=%d suspended=%d (restores the paint patch before load; p2ds_gel_loadguard 0 = off)\n",
               g_GelLoadGuard ? 1 : 0, GelLoadGuardArmed() ? 1 : 0, p2dsgel::Suspended() ? 1 : 0);
    // 第百九十轮: file_id 通道(截图上传一次, 之后每轮只传 id) —— 关掉 = 老行为(每轮重发 base64)
    {
        int fidUp = 0, fidReuse = 0;
        p2dsnet::FileIdStats(&fidUp, &fidReuse);
        ConsoleMsg("  cvar fileid: mode=%d uploads=%d reused=%d (default on, never saved; any failure falls back to inline base64)\n",
                   g_FileIdOn ? 1 : 0, fidUp, fidReuse);
        // 第百九十四轮: 阶段边界翻堆(诊断堆破坏用, 默认开)
        ConsoleMsg("  cvar heapcheck: mode=%d (default on, never saved; 0 turns it off)\n",
                   p2dsheap::Enabled() ? 1 : 0);
        // 第百九十三轮: 换场景后的静默时长(默认 1500, 硬门禁是 3000; 只为"试更短"留的口子)
        // 第百九十九轮: 流式输出 + 思考窗口
        ConsoleMsg("  cvar stream: mode=%d live=%d (default on, never saved; server rejection falls back to non-streaming)\n",
                   p2dsnet::StreamEnabled() ? 1 : 0, p2dsnet::ChatStreamLive() ? 1 : 0);
        ConsoleMsg("  cvar thinkwin: mode=%d (0 = never, 1 = pause menu only, 2 = always; default 2, never saved)\n",
                   g_ThinkMode);
        // 第两百零七轮: 空间资源回收(离开视野的截图连服务端副本一起删)
        {
            int recDone = 0, recFail = 0;
            p2dsnet::ScreenshotReclaimStats(&recDone, &recFail);
            ConsoleMsg("  cvar reclaim: mode=%d released=%d failed=%d (default on, never saved; 0 keeps every screenshot)\n",
                       g_ReclaimOn ? 1 : 0, recDone, recFail);
        }
        // 第两百零一轮: 回血 / 摔伤(两条都持久化; 摔伤没装成会把原因写在方括号里)
        ConsoleMsg("  cvar regen: mode=%d wait=%.2f s  [%s]\n",
                   g_RegenOn ? 1 : 0, (double)g_RegenWait, p2dsrules::RegenNote());
        ConsoleMsg("  cvar falldamage: mode=%d installed=%d safe=%.0f u/s scale=%.4f  [%s]\n",
                   g_FallDamageOn ? 1 : 0, p2dsrules::FallDamageInstalled() ? 1 : 0,
                   (double)g_FallSafeSpeed, (double)g_FallScale, p2dsrules::FallNote());
        ConsoleMsg("  cvar ui_hold: %lu ms (default 1500; raise it to 3000 if the HUD rebuild ever breaks)\n",
                   static_cast<unsigned long>(g_UiRebuildHoldMs));
    }
    ConsoleMsg("  cvar uicolor: hue=%d (%s)  [0 red / 60 yellow / 120 green / 180 cyan / 230 blue]\n",
               g_UiHue, UiHueName(g_UiHue));
    ConsoleMsg("  console queue: %d pending (executed on the server frame)\n",
             p2dsagent::PendingConsoleCmdCount());
    // 第六十五轮 浓淡: 0 = 灰/黑白, 50 = 现状, 100 = 最浓最深
    ConsoleMsg("  cvar uitone: tone=%d (%s)  [0 gray / %d normal / 100 darkest]\n",
               g_UiTone, UiToneLabel(g_UiTone), P2DS_UI_TONE_DEFAULT);
    ConsoleMsg("  modes: thinking=%d search=%d vision=%d (model: %s api: %s)\n",
               g_Thinking ? 1 : 0, g_Search ? 1 : 0, g_Vision ? 1 : 0, g_Model,
               ApiModelName(g_Model));
    // v0.4.0 语音合成: 开关/音量/发音人/是否正在念
    ConsoleMsg("  tts: read-aloud=%d volume=%d voice=%s max_chars=%d busy=%d\n",
               g_Tts ? 1 : 0, g_TtsVolume, g_TtsVoice, g_TtsMaxChars,
               p2dsvoice::IsBusy() ? 1 : 0);
    // v0.5.0 语音输入(ASR): 开关 / 识别后是否直接发送 / 录音上限秒数 / 当前状态
    ConsoleMsg("  asr: enabled=%d send=%d max_sec=%d box=%d state=%s hotkey=%d key=%s listening=%d\n",
               g_Asr ? 1 : 0, g_AsrSend ? 1 : 0, g_AsrMaxSec, g_AsrBox ? 1 : 0,
               p2dsasr::IsRecording() ? "recording" : (p2dsasr::IsBusy() ? "recognizing" : "idle"),
               g_AsrHotkeyDown ? 1 : 0, g_VoiceKey[0] ? g_VoiceKey : "(none)",
               g_VoiceKeyListening ? 1 : 0);
    ConsoleMsg("  asr box: state=%d audio=%dms latency=%dms note=%.80s\n",
               g_AsrBoxState, g_AsrBoxAudioMs, g_AsrBoxLatencyMs,
               g_AsrBoxNote[0] ? g_AsrBoxNote : "-");
    ConsoleMsg("  level: name=%s brief=%d%s brief_sent_for=%s logged=%s\n",
               g_CurLevelName[0] ? g_CurLevelName : "-",
               g_LevelBrief ? 1 : 0,
               g_AutoPlay ? " (auto-play: never attaches)" : "",
               g_LevelBriefLevel[0] ? g_LevelBriefLevel : "-",
               g_LevelLogLevel[0] ? g_LevelLogLevel : "-");
    ConsoleMsg("  draw stats (current 1s): traverse=%d match=%d draw=%d dropped=%d paintcalls=%d paintdraws=%d\n",
               g_StatTraverseHits, g_StatMatchHits, g_StatDraws,
               g_StatDropped, g_StatPaintCalls, g_StatPaintDraws);
    ConsoleMsg("  ime: start=%d compmsg=%d compstr=%d result=%d end=%d char=%d pollstr=%d composing=%d\n",
               g_ImeStatStartMsg, g_ImeStatCompMsg, g_ImeStatCompStr,
               g_ImeStatResult, g_ImeStatEndMsg, g_ImeStatCharMsg,
               g_ImeStatPollStr, g_ImeComposing ? 1 : 0);
    ConsoleMsg("  say_test: state=%d\n", g_ChatState);
    ConsoleMsg("  chat overlay: lines=%d dropped=%d scroll=%d font=%u\n",
               g_ChatLineCount, g_ChatDropped, g_ChatScroll, g_ChatFont);
    ConsoleMsg("  chat history: turns=%d session=%s\n",
               p2dshist::TurnCount(),
               p2dshist::SessionFile()[0] ? p2dshist::SessionFile() : "(none)");
    ConsoleMsg("  hud chat: %d\n", (g_HudChat && ChatPrintf) ? 1 : 0);
    ConsoleMsg("  engine server: %d\n",
               (g_EngineServer && UserMessageBegin && MessageEnd) ? 1 : 0);
}

// 每帧轮询 DeepSeek 对话请求; 成功后输出到自绘对话浮层(或游戏聊天旧路),
// 并把完整轮次(冻结的元数据 + 提问 + 回复)存入会话文件.
// 若回复含智能体文件命令(<<R:/<<RL:/<<W:), 执行并把结果作为新轮次继续提问
// (结果成为历史的一部分 => 追加式、前缀缓存稳定).
// p2ds_hold 持续状态轮询(每帧, 与 PollChat 同挂; QPC 时间制, 多路调用幂等).
// 受暂停影响的关键: g_HoldLastUs **每帧都更新**(暂停期间 Paint 路径也在跑),
// 但 elapsed 只在 g_Simulating 时累加——暂停/主菜单不计时, 恢复后接着走,
// 因此"真实游戏向前走 1 秒"在暂停时会被冻结.
// delta 防跳变: 暂停很久后第一帧 Paint 路径早已更新 last, 正常不会大;
// 兜底归零(>0.5s 视为异常, 不计入, 防卡顿后猛走).
// 2026-08-29+: 移动命令判定(撞墙检测只对移动做——jump/use/attack 瞬时,
// duck 无位移语义, wait 空命令无按键)
static bool IsMoveCmd(const char* cmd) {
    return cmd[0] && (strcmp(cmd, "forward") == 0 || strcmp(cmd, "back") == 0 ||
                      strcmp(cmd, "moveleft") == 0 || strcmp(cmd, "moveright") == 0);
}

void PollHoldQueue() {
    if (g_HoldCount <= 0) {
        g_HoldLastUs = NowQpcUs();
        return;
    }
    long long now = NowQpcUs();
    if (g_HoldLastUs == 0) {
        g_HoldLastUs = now;
        return;
    }
    long long delta = now - g_HoldLastUs;
    g_HoldLastUs = now;
    if (delta <= 0 || delta > 500000) delta = 0;   // 防跳变
    if (!g_Simulating) return;                     // 暂停不计时(受暂停影响)

    // 撞墙检测采样(2026-08-29 修复严重掉帧): GetLocalPos 内部走 datamap/
    // RecvTable 递归遍历(与 BuildMeta 同款重逻辑), 原实现每帧对每个移动条目
    // 调用, 用户实测游戏 300->9 fps(仅在移动命令按住期间)——改为**每 100ms
    // 采样一次本地坐标, 所有条目共享同一份**(400ms 判定窗口内至少 4 次采样,
    // 判定精度不受影响; 提前释放最多延迟 100ms, 可接受)
    static long long lastSampleUs = 0;
    float sampX = 0, sampY = 0, sampZ = 0;
    bool hasSample = false;
    if (now - lastSampleUs >= 100000) {
        lastSampleUs = now;
        hasSample = p2dmeta::GetLocalPos(&sampX, &sampY, &sampZ);
    }

    for (int i = 0; i < g_HoldCount; ++i) {
        PendingHold& h = g_HoldQueue[i];
        h.elapsedUs += delta;
        // 延迟开始(2026-08-29, 瞬时动作连写串行化): elapsedUs 从负到 0 的
        // 瞬间才真正按下——延迟条目的 +xxx 不能在入队时执行(那样所有串行
        // 条目都在时刻 0 按下, 延迟失去意义); 空命令(纯计时占位)跳过
        if (!h.pressed && h.elapsedUs >= 0 && h.cmd[0]) {
            h.pressed = true;
            char press[80];
            snprintf(press, sizeof(press), "%c%s",
                     h.releaseOnStart ? '-' : '+', h.cmd);
            if (ExecuteClientCmd && g_EngineClient) {
                ExecuteClientCmd(g_EngineClient, press);
                ConsoleMsg("P2DS: p2ds_hold: %s\n", press);
            }
        }
        // 撞墙检测基准(2026-08-29+): 条目生效(按下)后记录一次本地坐标——
        // 每批动作只发生几次(低频, 不做节流)
        if (!h.hasStartPos && h.pressed) {
            h.hasStartPos = p2dmeta::GetLocalPos(&h.sx, &h.sy, &h.sz);
        }
        // 撞墙检测(2026-08-29+, 用户实测: AI 总撞墙)——移动命令按住 >=400ms
        // 后位移仍 <12 单位 = 被障碍物挡住(顶墙): 提前释放(剩余时长不白等,
        // 观察循环立刻截图回传), 并记入 g_HoldBlockedCmd 让回传消息附加
        // [撞墙提示] 给 AI(视觉模型描述"太暗看不清"时这是唯一可靠反馈)
        // 坐标用上面的 100ms 节流采样(所有条目共享, 防掉帧)
        if (!h.blocked && h.hasStartPos && hasSample && h.elapsedUs >= 400000 &&
            IsMoveCmd(h.cmd)) {
            float dx = sampX - h.sx, dy = sampY - h.sy;
            float dist = sqrtf(dx * dx + dy * dy);
            if (dist < 12.0f) {
                h.blocked = true;
                snprintf(g_HoldBlockedCmd, sizeof(g_HoldBlockedCmd), "%s", h.cmd);
                ++g_HoldBlockedCount;   // 2026-08-29+: 连续计数(回传提示分级用)
                ConsoleMsg("P2DS: p2ds_hold: %s blocked (moved %.1f units, "
                           "blocked#%d), releasing early\n",
                           h.cmd, dist, g_HoldBlockedCount);
            }
        }
        if (!h.blocked && h.elapsedUs < h.durationUs) continue;
        // 到期或被挡: 执行相反符号命令(释放/按下); 空命令(纯计时占位)只出队不执行
        char rel[80];
        snprintf(rel, sizeof(rel), "%c%s",
                 h.releaseOnStart ? '+' : '-', h.cmd);
        if (h.cmd[0] && ExecuteClientCmd && g_EngineClient) {
            ExecuteClientCmd(g_EngineClient, rel);
            if (h.blocked) {
                ConsoleMsg("P2DS: p2ds_hold: %s (blocked, early release)\n", h.cmd);
            } else {
                ConsoleMsg("P2DS: p2ds_hold: %s\n", rel);
            }
        }
        memmove(&g_HoldQueue[i], &g_HoldQueue[i + 1],
                (size_t)(g_HoldCount - i - 1) * sizeof(PendingHold));
        --g_HoldCount;
        --i;   // 补位元素还要检查
    }
}

// p2ds_wait 到期轮询(每帧, 与 PollChat 同挂; 时间制, 多路调用幂等).
// 到期指令经 ExecuteClientCmd 缓冲执行, 不嵌套在命令回调栈里(与 p2ds_exit 同理).
// 已执行条目用 memmove 前移, 同帧到期的多条按排队顺序执行(先进先出).
void PollWaitQueue() {
    if (g_WaitCount <= 0) return;
    long long now = NowQpcUs();
    for (int i = 0; i < g_WaitCount; ++i) {
        if (now < g_WaitQueue[i].deadlineUs) continue;
        if (ExecuteClientCmd && g_EngineClient) {
            ConsoleMsg("P2DS: p2ds_wait: exec %s\n", g_WaitQueue[i].cmd);
            ExecuteClientCmd(g_EngineClient, g_WaitQueue[i].cmd);
        } else {
            ConsoleMsg("P2DS: p2ds_wait: cannot exec, channel not ready\n");
        }
        memmove(&g_WaitQueue[i], &g_WaitQueue[i + 1],
                (size_t)(g_WaitCount - i - 1) * sizeof(PendingWait));
        --g_WaitCount;
        --i;   // 补位元素还要检查
    }
}

// p2ds_exit 延迟卸载轮询(每帧, 与 PollChat 同挂: GameFrame + Paint 双路).
// 时间制(QPC 微秒): PaintTraverse 路径一帧可能多次调 PollChat, 帧计数会一帧走完;
// 到期后只执行一次(执行完清 g_ExitPending).
void PollExitUnload() {
    if (!g_ExitPending) return;
    if (g_ExitViaCbuf) {
        // 正常情况: 引擎下一帧执行 plugin_unload -> Unload -> Shutdown 会清掉
        // g_ExitPending(本函数从此不再跑). 3 秒后本函数还在跑 = 命令没生效
        // (缓冲没执行: slot 语义/解析目标不对), 打印诊断并提示手动卸载,
        // 不再自动重试(避免在插件回调栈上触发卸载崩溃).
        if (NowQpcUs() < g_ExitDeadlineUs) return;
        g_ExitPending = false;
        g_ExitViaCbuf = false;
        ConsoleMsg("P2DS: WARNING: plugin_unload did not take effect in 3s\n");
        ConsoleMsg("P2DS: manual fallback: run \"plugin_unload %d\" in the console\n",
                   g_ExitUnloadIndex);
        return;
    }
    if (NowQpcUs() < g_ExitDeadlineUs) return;
    g_ExitPending = false;
    if (g_ExitUnloadIndex >= 0 && ExecuteClientCmd && g_EngineClient) {
        char cmd[64];
        snprintf(cmd, sizeof(cmd), "plugin_unload %d", g_ExitUnloadIndex);
        ConsoleMsg("P2DS: p2ds_exit: %s\n", cmd);
        ExecuteClientCmd(g_EngineClient, cmd);   // 缓冲执行: 引擎侧调 Unload() -> Shutdown
    }
    g_ExitUnloadIndex = -1;
}

// 语音输入(ASR)结果轮询(v0.5.0, 2026-11-14): 录音/上传都在 P2dsAsr.cpp 的工作线程,
// 这里在主线程取走结果并落地(挂 PollChat 无条件链, 与 PollVisionStep 并列)。
// 为什么默认识别完直接发送: 游玩中对话浮层只在菜单/暂停可见, 只把文字填进输入框
// 玩家根本看不到; p2ds_asr_send 0 可改回"只填框不发送"。聊天正忙(ChatBusy)时也
// 只填框, 免得把上一轮回复/工具循环打断。
void PollAsrResult() {
    char text[4096] = {0};
    int durationMs = 0;
    if (!p2dsasr::TakeResult(text, sizeof(text), &durationMs)) {
        return;
    }
    // 首尾空白清掉(识别结果偶尔带前后空格)
    char* p = text;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    size_t len = strlen(p);
    while (len > 0) {
        const char c = p[len - 1];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') break;
        p[--len] = 0;
    }
    if (!p[0]) {
        ConsoleMsg("P2DS: asr: empty text, ignored\n");
        AsrBoxSet(4, "empty text - nothing recognized");
        return;
    }
    if (p != text) {
        memmove(text, p, len + 1);
    }
    ConsoleMsg("P2DS: asr: %d ms: %.300s\n", durationMs, text);

    // 输入框是 1024 字节的镜像缓冲(g_ChatInput), 而一口气说几十秒的识别文本可能更长:
    // 先按 UTF-8 安全截断到放得下, 保证"原生编辑框"与"镜像缓冲"内容**一致**——
    // 否则会出现框里显示一半、发出去的却是另一半的怪状态(截断不能劈多字节字符)
    bool cutOff = false;
    if (len >= sizeof(g_ChatInput)) {
        size_t cut = sizeof(g_ChatInput) - 1;
        while (cut > 0 && ((static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)) --cut;
        text[cut] = 0;
        len = cut;
        cutOff = true;
        ConsoleMsg("P2DS: asr: text truncated to %u bytes (input box limit)\n",
                   static_cast<unsigned>(cut));
    }

    // 悬浮框: 把识别文本 + 音频时长 + 识别耗时摆到屏幕上(游玩时也看得见);
    // 具体处置(直接发送/只填框/截断)在下面的各出口用 AsrBoxSet(3, ...) 补上
    g_AsrBoxAudioMs   = durationMs;
    g_AsrBoxLatencyMs = (g_AsrBoxStopTick && GetTickCount64() > g_AsrBoxStopTick)
                      ? static_cast<int>(GetTickCount64() - g_AsrBoxStopTick) : 0;
    snprintf(g_AsrBoxText, sizeof(g_AsrBoxText), "%s", text);

    // 原生编辑框(宽字符) + 镜像缓冲一起填, 与玩家自己打字后的状态一致
    if (g_ChatEdit && IsWindow(g_ChatEdit)) {
        wchar_t wbuf[1024] = {0};   // 1024 字节 UTF-8 最坏情况(全 ASCII)也是 1024 宽字符
        if (MultiByteToWideChar(CP_UTF8, 0, text, -1, wbuf, 1024) > 0) {
            SetWindowTextW(g_ChatEdit, wbuf);
        }
    }
    snprintf(g_ChatInput, sizeof(g_ChatInput), "%s", text);
    g_ChatCursor   = strlen(g_ChatInput);
    g_ChatViewFrom = 0;

    if (!g_AsrSend) {
        g_ChatInputFocused = true;
        ConsoleMsg("P2DS: asr: put in the input box (p2ds_asr_send 0)\n");
        AsrBoxSet(3, cutOff ? "put in the input box (truncated to fit)"
                            : "put in the input box (p2ds_asr_send 0)");
        return;
    }
    // v0.6.0(2026-11-14): 自动游玩期间 ChatBusy() 恒真, 但玩家仍应能插话 —— 所以
    // 这一条只对"非自动游玩"生效; 自动游玩走下面的 AskInterject(不忙直接发,
    // 忙则排队, 本轮落地后立刻问)
    if (ChatBusy() && !g_AutoPlayLoop) {
        g_ChatInputFocused = true;
        ConsoleMsg("P2DS: asr: chat is busy, text kept in the input box (press Enter to send)\n");
        AsrBoxSet(3, "AI is answering - text kept in the input box, press Enter");
        return;
    }

    // 直接发送: 清空输入框(原生 + 镜像缓冲), 与 SendSnapNote 同款; AskDeepSeek 自己
    // 会把玩家这一句加进浮层并落历史
    if (g_ChatEdit && IsWindow(g_ChatEdit)) SetWindowTextW(g_ChatEdit, L"");
    g_ChatInput[0] = 0;
    g_ChatCursor   = 0;
    g_ChatViewFrom = 0;
    g_ChatInputFocused = false;
    ConsoleMsg("P2DS: asr: sending as question%s\n",
               g_AutoPlayLoop ? " (autoplay: interjection)" : "");
    AsrBoxSet(3, g_AutoPlayLoop ? "sent as an interjection" :
               (cutOff ? "sent as a question (truncated to fit)" : "sent as a question"));
    if (g_AutoPlayLoop) {
        AskInterject(text);   // 自动游玩中: 语音插话
    } else {
        AskDeepSeek(text);
    }
}

// ---- 网页抓取(<<FETCH:url>>, 2026-11-14, v0.5.0)的辅助函数 ----
// 大小写不敏感的子串查找(只用于 <<FETCH:>> 这种固定标记)
const char* NoCaseFind(const char* hay, const char* needle) {
    if (!hay || !needle || !needle[0]) return nullptr;
    const size_t nl = strlen(needle);
    for (const char* p = hay; *p; ++p) {
        size_t k = 0;
        while (k < nl && p[k] &&
               (((p[k] >= 'A' && p[k] <= 'Z') ? p[k] + 32 : p[k]) ==
                ((needle[k] >= 'A' && needle[k] <= 'Z') ? needle[k] + 32 : needle[k]))) {
            ++k;
        }
        if (k == nl) return p;
    }
    return nullptr;
}

// 从 AI 回复里取 <<FETCH:url>>(取第一个); 有就返回 true 并把网址写进 out.
// 标记本身留在回复里不影响显示——这一轮不会进浮层; 需要兜底显示时先用
// StripFetchMarker 抹掉, 否则玩家会看到一坨 <<FETCH:...>>
bool TakeFetchUrl(const char* reply, char* out, size_t cap) {
    const char* p = reply ? NoCaseFind(reply, "<<FETCH:") : nullptr;
    if (!p || !out || cap < 2) return false;
    p += 8;
    while (*p == ' ' || *p == '\t') ++p;
    const char* e = strstr(p, ">>");
    if (!e) return false;
    size_t len = static_cast<size_t>(e - p);
    while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) --len;
    if (len == 0) return false;
    if (len > cap - 1) len = cap - 1;
    memcpy(out, p, len);
    out[len] = 0;
    return out[0] != 0;
}

// 把 <<FETCH:...>> 从文本里抹掉(就地, 可能多个). 找不到原样不动.
void StripFetchMarker(char* text) {
    if (!text) return;
    for (;;) {
        char* p = const_cast<char*>(NoCaseFind(text, "<<FETCH:"));
        if (!p) return;
        char* e = strstr(p, ">>");
        if (!e) return;
        memmove(p, e + 2, strlen(e + 2) + 1);
    }
}

// 工具轮次继续(v0.5.0 抽出, 供网页抓取路径复用; 语义与 PollVisionStep 尾部一致):
// 还有轮次(或 autoplay 循环中)就静默追问模型(结果入史, 玩家无感); 轮次用尽就把
// 结果写进历史并显示原命令回复兜底——历史完整性优先, 后续请求前缀稳定缓存才命中.
void ContinueToolRound(char* toolResult, const char* origReply, const char* logTag) {
    const bool autoLoop = (g_AutoPlay && g_AutoPlayLoop);
    if (autoLoop || g_ToolRoundsLeft > 0) {
        if (!autoLoop) --g_ToolRoundsLeft;
        g_InToolLoop = true;
        AskDeepSeek(toolResult);
        g_InToolLoop = false;
        return;
    }
    SYSTEMTIME st;
    GetLocalTime(&st);
    char metaTime[32];
    snprintf(metaTime, sizeof(metaTime), "%04d-%02d-%02d %02d:%02d:%02d",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    const char* metaLevel = g_InLevel
        ? (g_CurLevelName[0] ? g_CurLevelName : "unknown")
        : "mainmenu";
    char metaPlayer[256];
    p2dmeta::BuildMeta(metaPlayer, sizeof(metaPlayer));
    p2dshist::RecordToolResult(metaTime, metaLevel, metaPlayer, toolResult);
    SayChat((origReply && origReply[0]) ? origReply : "(工具结果已记录)");
    ConsoleMsg("P2DS: agent round limit reached after %s (tool result recorded)\n", logTag);
}

// 空间资源回收(第两百零七轮, 玩家 m06075): 这张图还有没有人要 —— 窗口里任一轮次挂着它,
// 或者它还在"重要截图"名单里(模型自己标过 <<KEEP:>>). 两处都没有才允许删.
// 为什么必须再查一遍: 丢批时同一张图可能既在刚被丢掉的那批里, 又被更早的 KEEP 保着;
// 数据层只负责报告"谁离开了视野", 删不删由这里按当前真实引用判断.
static bool ImageStillNeeded(const char* path) {
    if (!path || !path[0]) return false;
    for (int i = 0; i < p2dshist::TurnCount(); ++i) {
        const p2dshist::Turn* t = p2dshist::GetTurn(i);
        if (t && t->image[0] && _stricmp(t->image, path) == 0) return true;
    }
    for (int i = 0; i < p2dshist::KeepCount(); ++i) {
        if (_stricmp(p2dshist::KeepPath(i), path) == 0) return true;
    }
    return false;
}

// 把"已经离开视野"的截图交给网络层回收线程(删服务端副本 + 删本地文件).
// 挂在 PollChat 的无条件路径上(那里一帧可能被调好几次, 幂等); 每次最多取 4 条,
// 免得一次丢批把几十条一起塞进队列.
#define P2DS_RECLAIM_PER_FRAME 4
void PollScreenshotReclaim() {
    int queued = 0;
    for (int n = 0; n < P2DS_RECLAIM_PER_FRAME; ++n) {
        const char* p = p2dshist::NextDroppedImage();
        if (!p) break;
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s", p);   // 环内那格随时可能被下一次登记覆盖, 先拷走
        if (ImageStillNeeded(path)) continue;
        p2dsnet::QueueScreenshotReclaim(path, g_Key);
        ++queued;
    }
    if (queued > 0) ConsoleMsg("P2DS: reclaim: queued %d screenshot(s) for deletion\n", queued);
}

void PollChat() {
    // 第两百零八轮: 含 <<CMD:>> 的回复不在绘制钩子里处理 —— 那条路径会同步等 shell 命令
    // (最长 15 秒), 整机卡住. 交给 GameFrame 的轮询; 万一服务器帧一直不走, 5 秒后照旧处理
    // (宁可卡一次, 不能把回复丢了).
    static ULONGLONG s_PaintCmdDefer = 0;
    if (g_PollInPaint && p2dsnet::PeekChatState() == 2 &&
        strstr(p2dsnet::GetChatReply(), "<<CMD:") != nullptr) {
        const ULONGLONG nowDefer = GetTickCount64();
        if (s_PaintCmdDefer == 0) {
            s_PaintCmdDefer = nowDefer;
            ConsoleMsg("P2DS: chat reply carries <<CMD:>>; waiting for the server frame so the shell command does not freeze rendering\n");
            return;
        }
        if (nowDefer - s_PaintCmdDefer < 5000) return;
        s_PaintCmdDefer = 0;   // 5 秒还没等到: 照旧处理
    } else {
        s_PaintCmdDefer = 0;
    }
    // 第两百零六轮: 换关的第一件事 —— 作废上一关的请求/排队的插话, 再发起换关压缩轮.
    // 放在最前面: 这一帧后面的 Poll* 都不该再看到上一关的在飞状态.
    if (HandleLevelSwitch()) return;
    PollHoldQueue();
    PollWaitQueue();
    PollExitUnload();
    PollLevelWrite();      // 关卡描述后台补写(2026-08-29; 每帧最多 4 个, 幂等)
    PollScreenshotReclaim();   // 第两百零七轮: 离开视野的截图交给回收线程删(每帧最多 4 条)
    PollAutoPlayWatch();
    PollPendingScreenshot();   // 截图异步写出轮询(无条件路径, 见 PollPendingScreenshot 注释)
    PollSnapPendingSend();     // Snap 延迟发送轮询(0.2s 后截图+发送, 2026-08-23)
    PollVisionStep();          // 识图(<<SEE:>>)结果轮询(无条件路径; 见 PollVisionStep 注释)
    PollFetchStep();           // 网页抓取(<<FETCH:>>)结果轮询(无条件路径, 见 PollFetchStep 注释)
    PollAsrResult();           // 语音输入识别结果轮询(v0.5.0; 无条件路径, 见 PollAsrResult 注释)
    PollAsrBox();              // 语音输入悬浮框状态推进(必须在 PollAsrResult 之后, 见其注释)
    // 说话热键(v0.5.0): 启动后一次性把 settings.cfg 里的键名 bind 进引擎.
    // 放在这里(而不是 Init)是因为 Init 阶段引擎命令缓冲还没就绪, bind 会被丢掉;
    // g_VoiceKeyBindApplied 保证只执行一次.
    if (!g_VoiceKeyBindApplied && g_KeyInitDone) {
        g_VoiceKeyBindApplied = true;
        if (g_VoiceKey[0]) ApplyVoiceKeyBind(nullptr, g_VoiceKey);
    }
    if (g_ChatState != 1) {
        // 第百九十八轮: UI 侧这个变量只该是 0(空闲) / 1(请求中). 终态(2/3)若残留在
        // 这里, 任何"g_ChatState != 0 就是有请求在飞"的判断都会永久为真 —— 自动观察
        // 静止不再截图就是这么坏掉的; 提前 return 的分支(笔记轮/工具轮上限)也靠这行兜住.
        g_ChatState = 0;
        // 空闲门控(2026-08-22): Clear 强制停止后, 迟到的网络终态静默排空并复位——
        // 否则 p2dsnet 状态机卡在终态, 下次 StartChatRequest 报"已有请求在跑";
        // PollChatState 读到终态(2/3)会自动复位回 0
        const int netState = p2dsnet::PollChatState();
        // 第两百零六轮: 换关压缩在这里发起 —— 上一帧 HandleLevelSwitch 已经硬停, 但网络侧
        // 的 g_ChatState 要等工作线程退出/终态被 PollChatState 复位才变 0(同一帧就 AskDeepSeek
        // 必定撞 "a chat request is already running"). g_NotesForce 在 AskDeepSeek 里只生效一次,
        // 所以这里失败也不会每帧重试.
        // netState == 1 表示上一个工作线程还没退出去 —— 这时候 StartChatRequest 的 CAS 必败.
        if (netState != 1 && g_AutoPlayLoop && !g_DevMode && g_NotesLevelChange && g_NotesForce &&
            g_Key[0]) {
            AskDeepSeek("", nullptr, false);
        }
        PollQueuedInterject();   // v0.6.0: 排队的玩家插话在空闲帧立刻发出去
        return;
    }
    int s = p2dsnet::PollChatState();
    if (s == 1) return;
    g_ChatState = s;
    if (s == 2) {
        // 第百九十四轮: 回复到手先翻一次堆 —— worker 刚 free 过 body/图片/文本
        p2dsheap::CheckStage("chat reply");
        const char* reply = p2dsnet::GetChatReply();
        if (g_NotesRound) {
            // 笔记本轮(第百八十九轮): 回复是笔记, 不进对话历史、不执行动作;
            // 存好后马上重新挂观察, 否则自动游玩会停在"等回复"状态不动
            g_NotesRound = false;
            // 第百九十二轮: 笔记最后可以写一行 DROPKEEP: 编号 指定删掉哪些保留图, 这行不属于笔记正文
            ApplyDropKeep(reply);
            static char notesClean[P2DS_NOTES_MAX + 1];
            StripDropKeep(reply, notesClean, sizeof(notesClean));
            // 第两百零六轮: 换关压缩盖住整个窗口, 常规整理只盖 DropBatch(); 覆盖多少由
            // BuildNotesAsk 记在 g_NotesCovered 里 —— 笔记存盘时按它丢, 免得旧关的记忆留在窗口.
            const int  coverTurns  = g_NotesCovered;
            const bool levelSwitch = g_NotesLevelChange;
            g_NotesCovered = 0;
            g_NotesLevelChange = false;
            const bool stored = p2dshist::CompleteTurnAsNotes(notesClean,
                                                              coverTurns > 0 ? coverTurns : -1);
            ConsoleMsg("P2DS: notes: %s (%d bytes, window %d turns, dropped %d, covered %d%s)\n",
                       stored ? "stored" : "WARNING: no pending turn",
                       static_cast<int>(strlen(notesClean)),
                       p2dshist::TurnCount(), p2dshist::TurnsDropped(),
                       coverTurns, levelSwitch ? ", level change" : "");
            // 第百八十九轮(玩家 m01563 要求有反馈): 整理结果也进浮层, 别只在控制台
            if (stored) {
                char noteLine[256];
                if (levelSwitch) {
                    snprintf(noteLine, sizeof(noteLine),
                             "[关卡切换] 上一关的记忆已压成一段笔记, 窗口回到 %d 轮, 开始观察新关卡…",
                             p2dshist::TurnCount());
                } else {
                    snprintf(noteLine, sizeof(noteLine),
                             "[记忆整理] 笔记已更新(%d 字节), 窗口回到 %d 轮, 继续观察…",
                             static_cast<int>(strlen(notesClean)),
                             p2dshist::TurnCount());
                }
                AddChatLine(false, noteLine);
            } else {
                AddChatLine(false, "[记忆整理] 没找到进行中的轮次, 笔记没保存");
            }
            // 手动路径(玩家 m01579「普通对话也要笔记保护」): 笔记存好后补发刚才暂存的问题
            if (g_NotesDeferred) {
                g_NotesDeferred = false;
                if (stored) {
                    AddChatLine(false, "[记忆整理] 完成, 现在回答你的问题…");
                } else {
                    g_NotesBypass = true;   // 没丢成 = 窗口还是满的, 这一轮别又去整理
                    AddChatLine(false, "[记忆整理] 没存成, 先回答你的问题(这一轮会静默丢最旧一批)");
                }
                AskDeepSeek(g_NotesDeferredAsk,
                            g_NotesDeferredImage[0] ? g_NotesDeferredImage : nullptr, false);
                return;
            }
            if (g_AutoPlayLoop && !g_DevMode) AutoPlayWatchStart();
            return;
        }
        // 第百九十二轮: 游玩 AI 自己判断这一轮的画面值不值得跨窗口保留(<<KEEP:说明>>)
        if (reply && reply[0]) ProcessKeepMarkers(reply, g_ScreenshotDst);
        if (reply && reply[0]) {
            if (p2dshist::CompleteTurn(reply)) {
                // (2026-08-29: "turn stored" 每轮一条已移除——会话名加载时打过,
                // 排查看 << assistant 行即可)
            } else {
                ConsoleMsg("P2DS: WARNING: reply without pending turn (not stored)\n");
            }

            // 智能体文件命令: 执行文件读写, 结果作为新用户轮次自动追问模型.
            // 中间轮次(命令回复与工具结果)对用户透明: 只进历史不进浮层;
            // 最终回答(无命令)才显示.
            char* toolResult = static_cast<char*>(malloc(P2DS_TOOL_RESULT_CAP));   // 堆: 工具结果缓冲(2026-08-24, 防 32KB 栈)
            if (!toolResult) {
                SayChat(reply);
                ConsoleMsg("P2DS: out of memory for tool result\n");
                return;
            }
            int cmds = p2dsagent::ProcessCommands(reply, toolResult, P2DS_TOOL_RESULT_CAP);
            // 2026-08-24: <<A:>> 动作协议(autoplay 方案 A)与 FileAgent 命令并列解析,
            // 结果追加在工具结果后面, 一起进入工具循环(对玩家透明)
            int actionCmds = ProcessAutoPlayActions(
                reply, toolResult + strlen(toolResult),
                P2DS_TOOL_RESULT_CAP - static_cast<int>(strlen(toolResult)));
            cmds += actionCmds;
            // 网页抓取(2026-11-14): AI 想读某一页时输出 <<FETCH:url>>. 这一轮不进浮层,
            // 挂起工具循环; 正文回来后由 PollFetchStep 并进工具结果继续追问.
            char fetchUrl[1024] = {0};
            const bool fetchPending =
                g_FetchEnabled && TakeFetchUrl(reply, fetchUrl, sizeof(fetchUrl));
            // 2026-08-24+: 本回复若含 <<C:p2ds_stop>>, CmdStop 已执行
            // StopAutoPlay(标志已置)——停止流程已完成, 不再追问/显示/记录,
            // 否则停止后还多一轮对话(玩家看到多余回复)
            if (g_NoAskAfterStop) {
                g_NoAskAfterStop = false;
                free(toolResult);
                return;
            }
            if (fetchPending) {
                // 抓取期间工具循环挂起(与 <<SEE:>> 同款), 玩家无感
                if (g_Key[0] && p2dsnet::StartFetchRequest(g_Key, fetchUrl)) {
                    snprintf(g_WaitingFetchUrl, sizeof(g_WaitingFetchUrl), "%s", fetchUrl);
                    snprintf(g_WaitingToolResult, sizeof(g_WaitingToolResult), "%s",
                             toolResult);
                    snprintf(g_WaitingOrigReply, sizeof(g_WaitingOrigReply), "%s", reply);
                    StripFetchMarker(g_WaitingOrigReply);   // 兜底显示别把标记念给玩家
                    g_WaitingFetch = true;
                    g_ChatState = 0;   // 对话请求已结束, 挂起期间不占对话状态
                    ConsoleMsg("P2DS: <<FETCH:>> %s (page fetching, tool loop paused)\n",
                               fetchUrl);
                    free(toolResult);
                    return;
                }
                // 起不来(无 key / 已有抓取在跑): 把失败当工具结果继续问, 让 AI 换个办法
                size_t cur = strlen(toolResult);
                snprintf(toolResult + cur, P2DS_TOOL_RESULT_CAP - cur,
                         "[抓取失败] 抓不到 %s(API key 为空或已有抓取在进行)\n",
                         fetchUrl);
                char origCopy[4096];
                snprintf(origCopy, sizeof(origCopy), "%s", reply);
                StripFetchMarker(origCopy);
                ConsoleMsg("P2DS: WARNING: cannot start fetch: %s\n", fetchUrl);
                ContinueToolRound(toolResult, origCopy, "fetch");
                free(toolResult);
                return;
            }
            if (cmds > 0) {
                // <<SEE:>> 识图(2026-08-23): 图片→视觉模型是异步网络请求, 先把工具
                // 循环挂起; 描述回来后由 PollVisionStep 追加结果并继续追问(不进浮层)
                char seePath[MAX_PATH] = {0};
                char seeName[80] = {0};
                char seeAttach[MAX_PATH] = {0};   // v0.6.0: 单跳附图路径(本轮消息挂上)
                bool seePending = p2dsagent::TakePendingSee(seePath, sizeof(seePath),
                                                            seeName, sizeof(seeName));
                if (seePending && !g_Vision) {
                    // 2026-08-29: 不支持看图的模型拒绝 <<SEE:>>——主提示词已声明
                    // "看不了图就不要假装"; 插件端保持一致: 误发 <<SEE:>> 时不再白调
                    // 一次视觉 API, 结果入史让 AI 知道要请玩家把 Model 切到 Flash
                    // (2026-11-14: 识图模式并入 Flash, 只有 Pro 会走到这里)
                    size_t cur = strlen(toolResult);
                    snprintf(toolResult + cur, P2DS_TOOL_RESULT_CAP - cur,
                             "[识图失败] 当前模型(Pro)不接受图片输入, 看不了图. "
                             "请让玩家在设置里把 Model 切到 Flash 再让我看\n");
                    ConsoleMsg("P2DS: <<SEE:>> rejected (model has no vision)\n");
                    seePending = false;   // 挂起已由 TakePendingSee 取走清空, 此处仅跳过识别分支
                }
                // v0.6.0(2026-11-14, 用户实测"看不到更多细节, 只有一帧"): 看图改单跳.
                // 旧实现先把图发给视觉模型转述成文字, 再把这堆文字喂回来, 一路丢细节
                // (颜色/形状/相对位置), 还多一次往返. 现在直接把那张图作为附图挂在
                // 本轮消息上, 让模型自己看. 只有拿不到图 / 不是视觉模型才退回老两跳.
                if (seePending && g_Key[0] && g_Vision && seePath[0]) {
                    const size_t seeCur = strlen(toolResult);
                    snprintf(toolResult + seeCur, P2DS_TOOL_RESULT_CAP - seeCur,
                             "[图片] %s 已经作为附图挂在本次消息里, "
                             "你自己看图回答, 不需要别人转述\n", seeName);
                    snprintf(seeAttach, sizeof(seeAttach), "%s", seePath);
                    ConsoleMsg("P2DS: <<SEE:>> %s (single-hop, image attached to this round)\n",
                               seePath);
                    seePending = false;   // 已由单跳处理, 跳过下面的两跳识别分支
                }
                if (seePending && g_Key[0] &&
                    p2dsnet::StartVisionRequest(g_Key, P2DS_API_VISION, seePath,
                                                P2DS_SEE_PROMPT)) {
                    snprintf(g_WaitingSeeName, sizeof(g_WaitingSeeName), "%s", seeName);
                    snprintf(g_WaitingToolResult, sizeof(g_WaitingToolResult), "%s",
                             toolResult);
                    snprintf(g_WaitingOrigReply, sizeof(g_WaitingOrigReply), "%s", reply);
                    g_WaitingVision = true;
                    g_ChatState = 0;   // 对话请求已结束, 挂起期间不占对话状态
                } else {
                    if (seePending) {
                        size_t cur = strlen(toolResult);
                        snprintf(toolResult + cur, P2DS_TOOL_RESULT_CAP - cur,
                                 "[识图失败] 视觉通道不可用(API key 为空或已有识图请求在跑)\n");
                    }
                    ConsoleMsg("P2DS: agent round: %d commands (silent)\n", cmds);
                    // (2026-08-29: 该行保留——工具轮计数对排查轮次消耗有用)
                    // 2026-08-24 autoplay 修复: 动作轮次不再"立即追问"——挂起观察
                    // (等 p2ds_hold 全部结束 / 1.5 秒静止 -> 截图 -> 拼动作结果回传),
                    // 否则工具 8 轮上限很快耗尽, AI 卡死在"[agent tool result
                    // recorded]"无人追问; autoplay 循环内轮次视为无限(防呆由
                    // 观察循环的卡住检测 + 玩家 Stop 承担).
                    bool autoLoop = (g_AutoPlay && g_AutoPlayLoop);
                    if (actionCmds > 0 && autoLoop && g_DevMode) {
                        // 2026-08-29: 开发者模式手动回合制——动作批执行后**不挂起
                        // 观察、不自动截图回传**, 把回复(含动作行)显示给开发者看,
                        // 等玩家发下一条消息驱动下一轮(玩家说"继续"即按计划行动)
                        g_WaitingToolResult[0] = 0;
                        SayChat(reply);
                        ConsoleMsg("P2DS: autoplay: dev mode - actions shown, "
                                   "waiting for player message (auto-watch paused)\n");
                    } else if (actionCmds > 0 && autoLoop) {
                        snprintf(g_WaitingToolResult, sizeof(g_WaitingToolResult),
                                 "%s", toolResult);   // 动作结果挂起, 截图完成后拼回
                        g_WaitingOrigReply[0] = 0;
                        g_WaitingSeeName[0] = 0;
                        // 2026-08-29: 诊断——动作轮回复的文字量. 回复字符数远大于
                        // 动作行本身 = AI 没遵守"动作轮只写一行 [记]"(提示词 §5 纪律 2;
                        // 第八十八轮由"零文字"放宽为该行, 它进历史不进浮层),
                        // 废话只会拖慢回合(用户实测每步 10~25 秒与输出过长强相关)
                        // 2026-11-14(用户要求: 判断"卡在角落一直撞墙"): 每批动作
                        // 结束打一次本地位置/朝向 + 本批撞墙次数. 观察回传里也带
                        // 这些, 但控制台能直接对着 << assistant / >> user 两行看
                        char metaNow[512] = {0};
                        p2dmeta::BuildLocalMeta(metaNow, sizeof(metaNow));
                        ConsoleMsg("P2DS: autoplay: round %d done - blocked=%d, meta=%s\n",
                                   g_AutoRound + 1, g_HoldBlockedCount, metaNow);
                        ConsoleMsg("P2DS: autoplay: action batch: %d actions, "
                                   "reply %d chars (text >> actions = verbose)\n",
                                   actionCmds, (int)strlen(reply));
                        // 2026-11-14(用户要求自己对着控制台判断卡角/撞墙): 把本批动作原样列出来
                        // (ASCII, 与 HUD 用的同一份 g_AutoHudCmds), 好与上面 << assistant 的内心
                        // 对白、round N done 的 meta 三行对着看
                        ConsoleMsg("P2DS: autoplay: actions: %s\n",
                                   g_AutoHudCmds[0] ? g_AutoHudCmds : "(none)");
                        ++g_AutoRound;   // HUD(v0.6.0): 已执行的动作批数
                        AutoPlayWatchStart();
                    } else if (autoLoop || g_ToolRoundsLeft > 0) {
                        if (!autoLoop) --g_ToolRoundsLeft;
                        g_InToolLoop = true;
                        // v0.6.0: <<SEE:>> 单跳时把那张图挂上; 其它工具轮 seeAttach 为空
                        AskDeepSeek(toolResult,
                                    seeAttach[0] ? seeAttach : nullptr);   // 结果进历史 + 继续问

                        g_InToolLoop = false;
                    } else {
                    // 轮次上限: 工具结果也写入历史(防历史缺段), 但不再追问;
                    // 历史完整性 => 后续请求前缀稳定, 上下文缓存可命中.
                    SYSTEMTIME st;
                    GetLocalTime(&st);
                    char metaTime[32];
                    snprintf(metaTime, sizeof(metaTime), "%04d-%02d-%02d %02d:%02d:%02d",
                             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
                    const char* metaLevel = g_InLevel
                        ? (g_CurLevelName[0] ? g_CurLevelName : "unknown")
                        : "mainmenu";
                    char metaPlayer[256];
                    p2dmeta::BuildMeta(metaPlayer, sizeof(metaPlayer));
                    p2dshist::RecordToolResult(metaTime, metaLevel, metaPlayer, toolResult);
                    SayChat(reply);   // 至少显示这条命令回复
                    ConsoleMsg("P2DS: agent round limit reached (tool result recorded)\n");
                }
                }   // 关闭 <<SEE:>> 挂起失败的 else 块
            } else {
                SayChat(reply);       // 最终回答(或普通回复)正常显示
                // 2026-08-24 autoplay: 模型输出结束 -> 启动静止观察(1.5 秒无移动
                // 或等 p2ds_hold 全部结束后自动截图给 AI, 见 PollAutoPlayWatch)
                // 2026-08-29: 开发者模式下不启动自动观察——回复已显示, 等玩家
                // 发消息驱动下一轮(手动回合制)
                if (g_AutoPlay && g_AutoPlayLoop && !g_DevMode &&
                    !g_AutoWatchPending) {
                    AutoPlayWatchStart();
                }
            }
            // 2026-11-14 临时排查(用户要求: 判断"卡在角落一直撞墙"): 以前把回复
            // 压成一行并截到 2KB, <<A:>> 动作行的结构与模型给的理由全被抹平;
            // 现在**原样整段**打到控制台(保留换行, 不截断). 排查完可恢复压行版
            ConsoleMsg("P2DS: << assistant (%d bytes):\n%s\n",
                       static_cast<int>(strlen(reply)), reply);
            free(toolResult);
        } else {
            p2dshist::CancelPending();
            ConsoleMsg("P2DS: chat request returned empty reply\n");
        }
        // 第百九十八轮(回归取证): 成功终态用完就回空闲. 以前 UI 这个变量停在 2
        // 直到 Clear/Stop/切模式, 于是任何 "g_ChatState != 0 = 有请求在飞" 的判断
        // 都永久为真 —— 自动观察就是这么被挡死的(静止多久都不截图). 若这一轮
        // 里已经又发起了新请求(工具循环/观察), g_ChatState 已是 1, 这里不动它.
        if (g_ChatState == s) g_ChatState = 0;
    } else {
        // 第百八十九轮修(2026-12-03): 笔记轮失败也必须复位这个标志 ——
        // 否则下一次回复(可能是玩家手打的)会被当成笔记存掉: 正文消失 + 窗口白丢 32 轮
        const bool notesFailed = g_NotesRound;   // 这条失败的是"整理记忆"吗? 决定浮层提示
        g_NotesRound = false;
        // 第两百零六轮: 换关压缩失败也把这两个标志收掉, 否则下一轮整理会被当成跨关口径
        g_NotesLevelChange = false;
        g_NotesCovered = 0;
        p2dshist::CancelPending();
        ConsoleMsg("P2DS: chat request failed: %s\n", p2dsnet::GetChatReply());
        if (notesFailed && g_NotesDeferred) {   // 整理失败但玩家的话还等着: 先答, 别让它烂在暂存里
            g_NotesDeferred = false;
            g_NotesBypass = true;
            AddChatLine(false, "[记忆整理] 失败, 先回答你的问题(这一轮会静默丢最旧一批)");
            AskDeepSeek(g_NotesDeferredAsk,
                        g_NotesDeferredImage[0] ? g_NotesDeferredImage : nullptr, false);
            return;
        }
        // 2026-08-29+: autoplay 中请求失败 -> 结束自动游玩并把错误显示给玩家——
        // 旧版失败只打控制台, autoplay 输入框仍锁定(ChatBusy 含 g_AutoPlayLoop),
        // 玩家不知道失败、也无法操作, 只能按 Stop 猜; 现在自动退出并解锁,
        // 错误信息追加在重载的普通历史之后, 保证浮层可见
        if (g_AutoPlay) {
            char errMsg[640];
            snprintf(errMsg, sizeof(errMsg),
                     "[自动游玩] 请求失败: %s (已退出自动游玩, 输入已解锁)\n",
                     p2dsnet::GetChatReply());
            StopAutoPlay();
            AddChatLine(false, errMsg);
            if (notesFailed) {
                AddChatLine(false, "[记忆整理] 这一轮整理失败, 笔记没保存(窗口没丢轮次);"
                                   " 重新开始自动游玩会在下一次窗口满时再试");
            }
        }
    }
}

// 识图(<<SEE:>>)结果轮询(2026-08-23): 视觉请求完成后, 把描述文本追加进同轮的
// 工具结果(与 R/RL/W/C 的结果拼在一起), 继续被挂起的工具循环——结果入史 +
// 追问模型, 玩家只看到最终回答. 挂在 PollChat 无条件路径(PollChat 幂等, 安全).
// 2026-08-24 新增**autoplay 自动识图路径**(g_AutoShotVision): 观察循环截图完成后
// 插件直接调视觉模型, 描述回来后把"动作结果 + [自动游玩] 静止1.5秒... + 描述"
// 一次回传 AI——省去 AI 先发 <<SEE:>> 的一轮往返(token/时间双优化);
// 普通玩家 SEE 挂起仍走下方原逻辑(轮次判断 -> AskDeepSeek).
void PollVisionStep() {
    if (!g_WaitingVision) {
        p2dsnet::PollVisionState();   // 排空迟到终态(与 PollChatState 同款)
        return;
    }
    int s = p2dsnet::PollVisionState();
    if (s == 1) return;               // 请求中
    g_WaitingVision = false;

    char* toolResult = static_cast<char*>(malloc(P2DS_TOOL_RESULT_CAP));   // 堆(2026-08-24, 防 32KB 栈)
    if (!toolResult) {
        SayChat(g_WaitingOrigReply[0] ? g_WaitingOrigReply : "(识图结果处理失败)");
        ConsoleMsg("P2DS: out of memory for vision tool result\n");
        return;
    }
    snprintf(toolResult, P2DS_TOOL_RESULT_CAP, "%s", g_WaitingToolResult);
    if (s == 2) {
        const char* desc = p2dsnet::GetVisionReply();
        size_t cur = strlen(toolResult);
        snprintf(toolResult + cur, P2DS_TOOL_RESULT_CAP - cur,
                 "[截图 %s 的描述]\n%s\n",
                 g_WaitingSeeName[0] ? g_WaitingSeeName : "(unnamed)",
                 (desc && desc[0]) ? desc : "(空描述)");
        ConsoleMsg("P2DS: vision result received (%d chars)\n",
                   static_cast<int>(desc ? strlen(desc) : 0));
    } else {
        const char* err = p2dsnet::GetVisionReply();
        size_t cur = strlen(toolResult);
        snprintf(toolResult + cur, P2DS_TOOL_RESULT_CAP - cur,
                 "[识图失败] 视觉模型未能读取图片: %s\n",
                 (err && err[0]) ? err : "unknown error");
    }

    // 2026-08-24: autoplay 自动识图分支——描述回来直接拼"动作结果+静止通知+描述"
    // 一起回传 AI(加速: 省去 AI 的 <<SEE:>> 往返); 普通 SEE 挂起走下方原逻辑
    if (g_AutoShotVision) {
        g_AutoShotVision = false;
        char msg[4096];
        // 2026-08-24 token 优化: 固定行为说明(继续动作/可 p2ds_stop/静止消息含义)
        // 已写入系统提示词 §6——回传只保留动态信息: 动作结果 + 极简静止通知(描述在 toolResult 尾部)
        // 2026-08-29+: 撞墙检测结果附加 [撞墙提示](按次数分级, 见 AppendBlockedHint)
        char hint[512];   // 同 PollPendingScreenshot: 提示最长约 270 字节
        hint[0] = 0;
        AppendBlockedHint(hint, sizeof(hint));
        snprintf(msg, sizeof(msg),
                 "[自动游玩] 静止1.5秒(或动作结束), 截图: %s.%s\n%s",
                 g_LastShotName, hint, toolResult);
        g_WaitingToolResult[0] = 0;
        free(toolResult);
        AskDeepSeek(msg);
        return;
    }

    // 2026-08-24: autoplay 循环内轮次视为无限(识图描述回传后继续追问)
    bool autoLoopV = (g_AutoPlay && g_AutoPlayLoop);
    if (autoLoopV || g_ToolRoundsLeft > 0) {
        if (!autoLoopV) --g_ToolRoundsLeft;
        g_InToolLoop = true;
        AskDeepSeek(toolResult);   // 结果进历史 + 继续问, 不进浮层
        g_InToolLoop = false;
    } else {
        // 轮次上限: 工具结果也写入历史(防历史缺段), 并显示原命令回复兜底
        SYSTEMTIME st;
        GetLocalTime(&st);
        char metaTime[32];
        snprintf(metaTime, sizeof(metaTime), "%04d-%02d-%02d %02d:%02d:%02d",
                 st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        const char* metaLevel = g_InLevel
            ? (g_CurLevelName[0] ? g_CurLevelName : "unknown")
            : "mainmenu";
        char metaPlayer[256];
        p2dmeta::BuildMeta(metaPlayer, sizeof(metaPlayer));
        p2dshist::RecordToolResult(metaTime, metaLevel, metaPlayer, toolResult);
        SayChat(g_WaitingOrigReply[0] ? g_WaitingOrigReply : "(识图结果已记录)");
        ConsoleMsg("P2DS: agent round limit reached after vision (tool result recorded)\n");
    }
    g_WaitingSeeName[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
    free(toolResult);
}

// 网页抓取(<<FETCH:>>)结果轮询(v0.5.0, 2026-11-14): 与 PollVisionStep 同款——
// 页面正文回来后拼进同轮工具结果, 继续被挂起的工具循环(结果入史 + 静默追问模型),
// 玩家只看到最终回答. 挂在 PollChat 无条件路径(PollChat 幂等, 安全).
void PollFetchStep() {
    if (!g_WaitingFetch) {
        p2dsnet::PollFetchState();   // 排空迟到终态(与 PollChatState 同款)
        return;
    }
    const int s = p2dsnet::PollFetchState();
    if (s == 1) return;              // 请求中
    g_WaitingFetch = false;

    char* toolResult = static_cast<char*>(malloc(P2DS_TOOL_RESULT_CAP));   // 堆(正文最长 24 KB + 包装)
    if (!toolResult) {
        SayChat(g_WaitingOrigReply[0] ? g_WaitingOrigReply : "(网页抓取结果处理失败)");
        ConsoleMsg("P2DS: out of memory for fetch tool result\n");
        g_WaitingFetchUrl[0] = 0;
        return;
    }
    snprintf(toolResult, P2DS_TOOL_RESULT_CAP, "%s", g_WaitingToolResult);
    if (s == 2) {
        const char* title = p2dsnet::GetFetchTitle();
        const char* body = p2dsnet::GetFetchBody();
        const size_t cur = strlen(toolResult);
        snprintf(toolResult + cur, P2DS_TOOL_RESULT_CAP - cur,
                 "[网页 %s]\n标题: %s\n正文(Markdown, 已截断):\n%s\n[/网页]\n",
                 g_WaitingFetchUrl, (title && title[0]) ? title : "(无标题)",
                 (body && body[0]) ? body : "(空正文)");
        ConsoleMsg("P2DS: fetch result received (%d chars)\n",
                   static_cast<int>(body ? strlen(body) : 0));
    } else {
        const char* err = p2dsnet::GetFetchError();
        const char* safeErr = (err && err[0]) ? err : "unknown error";
        const size_t cur = strlen(toolResult);
        snprintf(toolResult + cur, P2DS_TOOL_RESULT_CAP - cur,
                 "[抓取失败] 抓不到 %s: %s\n"
                 "(不要用同一个网址反复重试; 谷歌/搜索结果页/需要登录或靠 JS 渲染的站点"
                 "本来就抓不到, 直接告诉玩家读不了这一页)\n",
                 g_WaitingFetchUrl, safeErr);
        ConsoleMsg("P2DS: fetch failed: %s\n", safeErr);
    }
    ContinueToolRound(toolResult, g_WaitingOrigReply, "fetch");
    g_WaitingFetchUrl[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
    free(toolResult);
}

// ============================================================================
// ============================================================================
// 第七十八轮: 关卡加载时把世界精灵的状态复位(跨关卡的坐标/接口/缓存全部作废).
//
// 为什么必须在这里: 精灵的世界坐标是粘的, 换图后它还留在上一张图的坐标上, 大概率落在地图外或
// 墙体里, 于是表现成 "图生成了但我看不见"(玩家 m08892). 其余复位项见下面每一轮的注释.
// ============================================================================
void SpriteOnLevelInit(const char* mapName) {
    // 第百五十七轮(玩家 m01012): 同一张图读档时, 精灵的旧坐标仍然落在你身边, 保留即可;
    // 只有真正的换图(地图名变了)才把 "已放置" 作废. 地图名由 LevelInit 给, 空值按换图处理.
    static char s_LastLevelMap[256] = { 0 };
    const bool sameMap = (mapName != nullptr && mapName[0] != 0 && strcmp(mapName, s_LastLevelMap) == 0);
    if (mapName != nullptr && mapName[0] != 0) {
        snprintf(s_LastLevelMap, sizeof(s_LastLevelMap), "%s", mapName);
    }
    // 第八十二轮: 精灵的世界坐标是粘的(跨关卡不清) —— 换图之后它还留在上一张图的坐标上,
    // 大概率落在地图外或墙体里, 于是表现成 "图生成了但我看不见"(玩家 m08892 开穿墙飞到
    // 地图外才看见它). 换关时把 "已放置" 标记清掉.
    // 第百五十七轮: 清掉之后不再自动补放(见 DrawWorldSpritesInner 的早退), 所以要给一句话说明.
    if (!sameMap) {
        g_SpritePosSet = false;
        if (g_SpriteOn && !g_SpriteUiMode) {
            ConsoleMsg("P2DS: sprite: new map -> the world sprite is hidden until you run p2ds_sprite 1 "
                       "(it is not put in front of you automatically anymore; a scene pinned with "
                       "p2ds_sprite pin still puts it back)\n");
        }
    }
    // 第百一十三轮: 换图时把引擎投影的失败计数清掉(它可能只是上一张图的相机还没准备好).
    // 第百一十八轮: 顺带忘掉已解析的接口 —— 换图/换存档后引擎可能重建过那个对象, 下一拍重新问一次.
    g_SpriteEngProjFaults = 0;
    g_SpriteEngProjRetry  = 0;
    // 第百四十轮: 换图时把"正在失败"的日志状态也清掉, 否则新图里第一段故障要等 500 ms 才可能出声.
    g_SpriteEngProjFailing    = false;
    g_SpriteEngProjFailLogged = false;
    g_SpriteEngProjFailStreak = 0;
    g_SpriteOverlay       = nullptr;
    g_SpriteScreenPos     = nullptr;
    g_SpriteOverlayState  = 0;
    // 第百二十二轮: 换图后旧的屏幕坐标全部作废(视口/相机都换了), hold 缓存清空, 免得复用到上一张图的点位.
    for (int i = 0; i < 8; ++i) g_SpriteEngHold[i].tick = 0;
    g_SpriteEngHoldIdx = 0;
    g_SpriteEngHolds   = 0;
    // 第一百零二轮: 换图后恐怖跟随也从头再来(距离回到上限, 计数清零), 否则新图一开局就贴脸
    g_SpriteHorrorCur     = 0.0f;
    g_SpriteHorrorStarted = false;
    g_SpriteHorrorMoves   = 0;
    g_SpriteHorrorTick0   = 0;
    // 第百五十六轮: 换图时把甩抛/气泡也收掉 —— 飞行是屏幕坐标的事, 跨图接着飞没有意义;
    // 世界精灵的屏幕矩形作废(下一帧重算), 免得气泡挂在上一张图的位置.
    g_SpriteUiFlying      = false;
    g_SpriteUiVelX        = 0.0f;
    g_SpriteUiVelY        = 0.0f;
    g_SpriteSayText[0]    = 0;
    g_SpriteSayHideAt     = 0;
    g_SpriteWorldRectTick = 0;
    // 第百二十一轮: 换图后玩家实体指针全部失效, 表面记录也重来一遍
    g_SpritePlayerEntTick  = 0;
    g_SpritePlayerEntCount = 0;
    g_SpriteLocalEnt       = nullptr;
    g_SpriteOccSurfCount   = 0;
    g_SpriteOccLastSurf[0] = 0;
    g_SpriteOccLastVerdict = -1;
    // 第百三十二轮(玩家 m07260): 换图后世界坐标全变, 路点作废(录制也一并停)
    SpritePathReset();
    g_SpriteHorrorSeen    = false;
}

// 初始化 / 关闭 -- 对外接口(必须位于匿名命名空间之外)
// ============================================================================
