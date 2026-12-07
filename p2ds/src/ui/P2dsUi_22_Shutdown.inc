
void Shutdown() {
    p2dscrash::SetThreadTag("unload");
    p2dscrash::Note("plugin shutdown begin");
    // 关卡描述后台补写未完成则放弃(2026-08-29): 剩余文件下次加载继续补
    // (幂等, 不影响任何已就绪功能; 卸载路径应快速返回, 不在这里补写)
    g_LevelWritePending = false;
    g_LevelWriteNext = 0;
    // 释放全部 p2ds_hold 挂起状态(2026-08-24): 否则 +xxx 的按键状态会一直
    // 保持(插件没了, 没人发 -xxx), 玩家会一直向前走/蹲着/开枪
    for (int i = 0; i < g_HoldCount; ++i) {
        char rel[80];
        snprintf(rel, sizeof(rel), "%c%s",
                 g_HoldQueue[i].releaseOnStart ? '+' : '-', g_HoldQueue[i].cmd);
        // 空命令 = 纯计时占位(<<A:wait>>, 2026-08-29): 无按键状态, 跳过
        if (g_HoldQueue[i].cmd[0] && ExecuteClientCmd && g_EngineClient) {
            ExecuteClientCmd(g_EngineClient, rel);
        }
    }
    g_HoldCount = 0;
    g_HoldLastUs = 0;

    // 等待连接测试/对话工作线程结束(防止 DLL 卸载时线程仍在执行本模块代码)
    p2dsnet::Shutdown();
    // 语音朗读必须先停再 Join 线程, 否则 DLL 卸载后线程仍会跑 P2dsVoice 代码(v0.4.0)
    p2dsvoice::Shutdown();
    p2dsasr::Shutdown();      // v0.5.0: 语音输入工作线程必须在 DLL 卸载前停掉
    p2dscrash::Note("workers joined, uninstalling hooks");
    UninstallMouseHook();
    UninstallInputBlock();
    // 第两百一十八轮: 开发者手工探针(rvprobe)装的 vtable 槽位也要还原 ——
    // 不还原, 引擎每帧调到的就是本 DLL 已经卸载掉的代码.
    SpriteRestoreVmtProbe("unload");
    DestroyChatEdit();   // 原生输入框宿主(2026-08-23)
    g_TestState = 0;
    g_ChatState = 0;
    g_WheelDelta = 0;

    if (g_pCVar && UnregisterConCommand) {
        if (g_CmdOpenUI) UnregisterConCommand(g_pCVar, g_CmdOpenUI);
        if (g_CmdStatus) UnregisterConCommand(g_pCVar, g_CmdStatus);
        if (g_CmdChatClear) UnregisterConCommand(g_pCVar, g_CmdChatClear);
        if (g_CmdHistory) UnregisterConCommand(g_pCVar, g_CmdHistory);
        if (g_CmdScreenshot) UnregisterConCommand(g_pCVar, g_CmdScreenshot);
        if (g_CmdSnap) UnregisterConCommand(g_pCVar, g_CmdSnap);
        if (g_CmdExit) UnregisterConCommand(g_pCVar, g_CmdExit);
        if (g_CmdWait) UnregisterConCommand(g_pCVar, g_CmdWait);
        if (g_CmdHold) UnregisterConCommand(g_pCVar, g_CmdHold);
        if (g_CmdStop) UnregisterConCommand(g_pCVar, g_CmdStop);
        if (g_CmdVoiceStart) UnregisterConCommand(g_pCVar, g_CmdVoiceStart);
        if (g_CmdVoiceStop) UnregisterConCommand(g_pCVar, g_CmdVoiceStop);
        if (g_CmdFetch) UnregisterConCommand(g_pCVar, g_CmdFetch);
        if (g_CmdColor) UnregisterConCommand(g_pCVar, g_CmdColor);
        if (g_CmdSprite) UnregisterConCommand(g_pCVar, g_CmdSprite);
        if (g_CmdPath) UnregisterConCommand(g_pCVar, g_CmdPath);
        if (g_CmdPathUi) UnregisterConCommand(g_pCVar, g_CmdPathUi);
        if (g_CmdPathPanel) UnregisterConCommand(g_pCVar, g_CmdPathPanel);
        if (g_CmdInputIsDown) UnregisterConCommand(g_pCVar, g_CmdInputIsDown);
        PathUnregisterCmds(g_pCVar);                // 第百三十二轮: 18 条 p2ds_path_* 一起注销
        SpriteUnregisterSubCmds(g_pCVar);          // 第九十七轮: 40 个 p2ds_sprite_* 一起注销
        SceneUnregisterCmds(g_pCVar);
    CrossUnregisterCmds(g_pCVar);
    PotatoUnregisterCmds(g_pCVar);           // 第两百二十四轮: p2ds_potato
    EntUnregisterCmds(g_pCVar);              // 第百七十八轮: p2ds_ent               // 第百六十四轮: 3 条 p2ds_crosshair* 一起注销              // 第百五十一轮: 12 条 p2ds_scene_* 一起注销
        if (g_CmdPrecache) UnregisterConCommand(g_pCVar, g_CmdPrecache);
        if (g_CmdWelcome) UnregisterConCommand(g_pCVar, g_CmdWelcome);
        if (g_CmdCrashNow) UnregisterConCommand(g_pCVar, g_CmdCrashNow);
    }
    delete g_CmdOpenUI;
    delete g_CmdStatus;
    delete g_CmdChatClear;
    delete g_CmdHistory;
    delete g_CmdScreenshot;
    delete g_CmdSnap;
    delete g_CmdExit;
    delete g_CmdWait;
    delete g_CmdHold;
    delete g_CmdStop;
    delete g_CmdVoiceStart;
    delete g_CmdVoiceStop;
    delete g_CmdFetch;
    delete g_CmdColor;
    delete g_CmdSprite;
    delete g_CmdPath;
    delete g_CmdPathUi;
    delete g_CmdPathPanel;
    delete g_CmdInputIsDown;
    PathDeleteCmds();
    SpriteDeleteSubCmds();                      // 第九十七轮: 释放命令表里的 40 个对象
    SceneDeleteCmds();
    CrossDeleteCmds();
    EntDeleteCmds();                         // 第百七十八轮: p2ds_ent
    PotatoDeleteCmds();                      // 第两百二十四轮: p2ds_potato
    g_CrossOn = true;
    g_CrossUiOpen = false;
    g_CrossUiPosSet = false;
    g_CrossTexReady = false;
    g_CrossTexFailed = false;
    g_CrossTexId = 0;                          // 第百五十一轮: 释放命令表里的 12 个对象
    delete g_CmdPrecache;
    delete g_CmdWelcome;
    delete g_CmdCrashNow;
    g_CmdOpenUI = nullptr;
    g_CmdStatus = nullptr;
    g_CmdChatClear = nullptr;
    g_CmdHistory = nullptr;
    g_CmdScreenshot = nullptr;
    g_CmdSnap = nullptr;
    g_CmdExit = nullptr;
    g_CmdWait = nullptr;
    g_CmdHold = nullptr;
    g_CmdStop = nullptr;
    g_CmdVoiceStart = nullptr;
    g_CmdVoiceStop = nullptr;
    g_CmdFetch = nullptr;
    g_CmdColor = nullptr;
    g_CmdSprite = nullptr;
    g_CmdPath = nullptr;
    g_CmdPathUi = nullptr;
    g_CmdPathPanel = nullptr;
    g_CmdInputIsDown = nullptr;
    g_CmdPrecache = nullptr;
    g_CmdWelcome  = nullptr;
    g_CmdCrashNow = nullptr;

    // 销毁 ConVar(注销 + 引擎析构 + 释放)
    DestroyConVarObj(g_VarModel);
    g_VarModel = nullptr;
    DestroyConVarObj(g_VarKey);
    g_VarKey = nullptr;
    DestroyConVarObj(g_VarThinking);
    g_VarThinking = nullptr;
    DestroyConVarObj(g_VarSearch);
    g_VarSearch = nullptr;
    DestroyConVarObj(g_VarTts);
    g_VarTts = nullptr;
    DestroyConVarObj(g_VarTtsVolume);
    g_VarTtsVolume = nullptr;
    DestroyConVarObj(g_VarTtsVoice);
    g_VarTtsVoice = nullptr;
    DestroyConVarObj(g_VarTtsMaxChars);
    g_VarTtsMaxChars = nullptr;
    DestroyConVarObj(g_VarAsr);
    g_VarAsr = nullptr;
    DestroyConVarObj(g_VarAsrSend);
    g_VarAsrSend = nullptr;
    DestroyConVarObj(g_VarAsrMaxSec);
    g_VarAsrMaxSec = nullptr;
    DestroyConVarObj(g_VarAsrBox);
    g_VarAsrBox = nullptr;
    DestroyConVarObj(g_VarLevelBrief);
    g_VarLevelBrief = nullptr;
    DestroyConVarObj(g_VarVoiceKey);
    g_VarVoiceKey = nullptr;
    DestroyConVarObj(g_VarFrames);
    g_VarFrames = nullptr;
    g_Frames = P2DS_FRAMES_DEFAULT;   // v0.6.0: 卸载复位
    DestroyConVarObj(g_VarUiColor);
    DestroyConVarObj(g_VarUiTone);    // 第六十五轮: 浓淡也一起复位
    g_VarUiTone = nullptr;
    g_UiTone = P2DS_UI_TONE_DEFAULT;
    g_VarUiColor = nullptr;
    g_UiHue = P2DS_UI_HUE_DEFAULT;    // 第六十三轮: 卸载复位(下次载入回到蓝色)
    RefreshUiPalette();
    // 第七十二轮: 先把改过的引擎字节逐条还原, 再销毁 cvar
    p2dsunlock::Shutdown();
    DestroyConVarObj(g_VarUnlockPlayers);
    g_VarUnlockPlayers = nullptr;
    g_UnlockPlayers = false;
    g_UnlockPlayersMode = 0;
    // 第两百二十轮之八: 先把 load 的回调换回引擎自己的 —— 不换等于给引擎留了个指向已卸载
    // DLL 的函数指针, 之后谁读档都跳到空地. 必须在 g_pCVar 清空之前做.
    RemoveGelLoadGuard();
    DestroyConVarObj(g_VarGelLoadGuard);
    g_VarGelLoadGuard = nullptr;
    g_GelLoadGuard = true;   // 卸载复位: 下次载入默认守门
    // 第百八十六轮: 凝胶补丁同样先还原再销毁 cvar
    p2dsgel::Shutdown();
    DestroyConVarObj(g_VarGel);
    g_VarGel = nullptr;
    g_GelPaint = false;
    // 第百九十轮: file_id 通道没有要还原的字节, 关掉即可(之后的请求一律内联 base64)
    p2dsnet::SetFileIdUploadEnabled(false);
    DestroyConVarObj(g_VarFileId);
    g_VarFileId = nullptr;
    DestroyConVarObj(g_VarUiHold);
    g_VarUiHold = nullptr;
    g_FileIdOn = true;   // 卸载复位: 下次载入默认开
    // 第百九十四轮: 堆校验没有要还原的东西, 关掉 + 拆 cvar
    p2dsheap::SetEnabled(false);
    DestroyConVarObj(g_VarHeapCheck);
    g_VarHeapCheck = nullptr;
    // 第百九十九轮: 流式/思考窗口只是我们自己的状态, 没有要还原的字节, 关掉 + 拆 cvar
    p2dsnet::SetStreamEnabled(false);
    DestroyConVarObj(g_VarStream);
    g_VarStream = nullptr;
    DestroyConVarObj(g_VarThink);
    g_VarThink = nullptr;
    g_ThinkMode = 2;     // 卸载复位: 下次载入默认"一直显示"
    g_StreamOn  = true;  // 卸载复位: 下次载入默认开
    // 第两百一十八轮(玩家 m08439 退出崩溃的根因): p2ds_lang / p2ds_lang_audit 以前漏在这一串
    // 之外 —— 引擎的 cvar 表里留着指向本 DLL 的 ConVar, p2ds_exit 之后再有人碰它们
    // (退出时写 cfg、cvarlist)就是 use-after-free, 表现为"卸载看起来成功, 半秒后崩溃".
    // 规矩: 21_Init 里 new 一个 cvar, 这里就必须销毁一个(数量对账见文件末尾).
    DestroyConVarObj(g_VarLangAudit);
    g_VarLangAudit = nullptr;
    g_LangAudit = false;
    DestroyConVarObj(g_VarLang);
    g_VarLang = nullptr;
    DestroyConVarObj(g_VarCrashPin);
    g_VarCrashPin = nullptr;
    g_CrashPin = false;
    // 第两百零七轮: 回收线程由 p2dsnet::Shutdown 收尾(先让它收手再等它退出);
    // 这里只把开关关掉、拆 cvar —— 之后任何一条都不再入队.
    p2dsnet::SetScreenshotReclaimEnabled(false);
    DestroyConVarObj(g_VarReclaim);
    g_VarReclaim = nullptr;
    g_ReclaimOn = true;   // 卸载复位: 下次载入默认开
    // 第两百零一轮: 摔伤先把虚表槽还原(不还原就是给别的 DLL 留了个指向我们的指针),
    // 回血只是引擎 cvar, 由 p2dsrules::Shutdown 把 wait_time 写回 1.0.
    p2dsrules::Shutdown();
    DestroyConVarObj(g_VarFallScale);
    g_VarFallScale = nullptr;
    DestroyConVarObj(g_VarFallSafe);
    g_VarFallSafe = nullptr;
    DestroyConVarObj(g_VarFallDamage);
    g_VarFallDamage = nullptr;
    DestroyConVarObj(g_VarRegenWait);
    g_VarRegenWait = nullptr;
    DestroyConVarObj(g_VarRegen);
    g_VarRegen = nullptr;
    g_RegenOn = true;       // 卸载复位: 下次载入按 cfg 覆盖
    g_RegenWait = 1.0f;
    g_FallDamageOn = false;
    g_FallSafeSpeed = 580.0f;
    g_FallScale = 0.2252f;
    DestroyConVarObj(g_VarPaintMode);
    g_VarPaintMode = nullptr;
    DestroyConVarObj(g_VarAutoPlay);
    g_VarAutoPlay = nullptr;
    DestroyConVarObj(g_VarDevMode);
    g_VarDevMode = nullptr;
    g_DevMode = false;   // 2026-08-29: 卸载复位(载入默认关)
    DestroyConVarObj(g_VarAllowCmd);
    g_VarAllowCmd = nullptr;
    g_AllowCmd = false;                     // 第九十二轮: shell 卸载复位(载入默认关)
    p2dsagent::SetShellPolicy(false, false);
    g_Vision = true;
    g_UiReady = false;
    g_ExitPending = false;      // 若在到期前被其他方式卸载(手动 plugin_unload), 停止待卸载轮询
    g_ExitUnloadIndex = -1;
    g_ExitDeadlineUs = 0;
    g_ExitViaCbuf = false;
    g_CbufAddText = nullptr;
    p2dsagent::SetEngineCbufAddText(nullptr);   // 第两百二十轮之二: 缓冲通道随插件一起失效
    g_AutoPlay = false;
    g_AutoPlayLoop = false;
    g_AutoPlayPrevModel[0] = 0;
    g_AutoWatchPending = false;
    g_AutoWatchHoldSeen = false;
    g_AutoShotPending = false;
    g_AutoShotVision = false;
    g_WaitCount = 0;      // 清空 p2ds_wait 队列(卸载时挂起指令不再执行)
    g_WaitingVision = false;
    g_WaitingSeeName[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
    g_WaitingFetch = false;
    g_WaitingFetchUrl[0] = 0;
    g_RealConVarVTable = nullptr;
    g_RealConVarVTable2 = nullptr;
    g_pCVar = nullptr;
    g_RealConCmdVTable = nullptr;
    RegisterConCommand = nullptr;
    UnregisterConCommand = nullptr;

    UnhookEngineVGuiPaint();
    UnhookPanelPaintTraverse();

    g_PaintHookCalls = 0;
    g_PaintHookSawUi = false;
    g_PaintHookBad = false;
    g_PaintVerified = false;
    g_PaintMode = 0;
    g_StartDrawing = nullptr;
    g_FinishDrawing = nullptr;
    g_BracketResolved = false;
    g_BracketFailed = false;
    g_BracketFaults = 0;
    g_BracketRetryAtUs = 0;
    g_LastResolveUs = 0;
    g_ResolveFailCode = 0;
    g_ResolveStarts = 0;
    g_ResolveFins = 0;
    g_BracketCandsLogged = false;
    g_PauseSlotBad = false;      // IsPaused(86) 校准状态复位(每次加载重新校准)
    g_PauseSlotVerified = false;
    g_PauseSlotSamples = 0;
    g_PauseSlotMismatch = 0;
    g_ClPausedVar = nullptr;
    g_CoopMenuOpen = false;      // 合作 Esc 菜单锁存复位
    g_CoopMenuPollUs = 0;
    g_IsGameUIVisibleFn = nullptr;
    g_StatTraverseHits = 0;
    g_StatMatchHits = 0;
    g_StatDraws = 0;
    g_StatDropped = 0;
    g_StatPaintCalls = 0;
    g_StatPaintDraws = 0;
    g_StatRollUs = 0;

    UninstallInputButtonBlock();

    g_Surface         = nullptr;
    g_InputSystem     = nullptr;
    g_Panel           = nullptr;
    DrawSetColor       = nullptr;
    DrawFilledRect     = nullptr;
    DrawLine           = nullptr;
    DrawSetTextFont    = nullptr;
    DrawSetTextColor   = nullptr;
    DrawSetTextureFile = nullptr;
    DrawSetTextureRGBA = nullptr;
    g_SpriteTex        = -1;
    g_SpriteTexReady   = false;
    g_SpriteTexW       = 0;
    g_SpriteTexH       = 0;
    g_SpriteOn         = false;
    g_SpriteUiMode     = false;         // 第百五十五轮: 屏幕 UI 模式也复位
    g_SpriteUiPosSet   = false;
    // 第百五十六轮: 手感与气泡的状态也归零(甩到一半关插件, 下次加载不能接着飞).
    g_SpriteUiFlying   = false;
    g_SpriteUiPress    = false;
    g_SpriteUiPressMoved = false;
    g_SpriteUiDragging = false;
    g_SpriteUiVelX     = 0.0f;
    g_SpriteUiVelY     = 0.0f;
    g_SpriteUiSquash   = false;
    g_SpriteSayText[0] = 0;
    g_SpriteSayHideAt  = 0;
    g_SpriteWorldRectTick = 0;
    g_SpriteAlphaX0 = 0; g_SpriteAlphaY0 = 0; g_SpriteAlphaX1 = 0; g_SpriteAlphaY1 = 0;
    g_SpriteHorror        = 0;          // 第一百零二轮: 恐怖跟随每次启动都从关开始
    g_SpriteHorrorSeen    = false;
    g_SpriteHorrorTick0   = 0;
    g_SpriteHorrorStarted = false;
    g_SpriteHorrorCur     = 0.0f;
    g_SpriteBandCount  = 0;
    for (int i = 0; i < P2DS_SPRITE_BANDS_MAX; ++i) {
        g_SpriteBandTex[i] = -1;
        g_SpriteBandVis[i] = true;
    }
    g_SpriteTrace         = nullptr;
    g_SpriteTraceRay      = nullptr;
    g_SpriteOccTick       = 0;
    DrawSetTexture     = nullptr;
    DrawGetTextureSize = nullptr;
    DrawTexturedRect   = nullptr;
    IsTextureIDValid   = nullptr;
    CreateNewTextureID = nullptr;
    DrawColoredCircle  = nullptr;
    DrawColoredText    = nullptr;
    GetCursorPosition  = nullptr;
    GetScreenSize      = nullptr;
    ClientCmd          = nullptr;
    ExecuteClientCmd   = nullptr;
    g_EngineClient     = nullptr;
    p2dmeta::Shutdown();   // 玩家元数据(函数指针清空)
    OriginalPaintTraverse = nullptr;
    PanelGetName       = nullptr;
    g_PanelBase        = nullptr;
    g_PanelVtable      = nullptr;
    // 第百二十六轮: 补丁块在 VirtualAlloc 的进程内存里, 故意不释放 ——
    // 引擎可能不调用 Unload 就卸掉 DLL, 那块内存必须一直有效(下次 Init 靠 magic 复用).
    g_PanelVtableSize  = 0;
    g_Font             = 0;
    g_FontDefault      = 0;
    g_ChatFont         = 0;
    GetKernedCharWidthFn = nullptr;   // 引擎真实字符宽度(147)
    g_FontBaseTall     = 0;
    g_UIScale          = 1.0f;
    g_SchemeMgr        = nullptr;
    g_Scheme           = nullptr;
    GetIScheme         = nullptr;
    GetFont            = nullptr;
    GetFontTall        = nullptr;
    ChatPrintf         = nullptr;
    g_HudChat          = nullptr;
    UserMessageBegin   = nullptr;
    MessageEnd         = nullptr;
    GetLocalPlayerFn   = nullptr;
    g_EngineServer     = nullptr;
    g_IconTexture      = -1;
    g_PopupOpen        = false;
    g_PopupView        = 0;
    g_FocusField       = 0;
    g_Dragging         = false;
    g_BarXInited       = false;
    g_InLevel          = false;
    g_Simulating       = false;
    g_TopPanel         = 0;
    g_PausePanel       = 0;
    g_MenuPanel        = 0;
    s_GameWindow       = nullptr;
    s_WasLButtonDown   = false;

    // 第两百一十八轮: cvar 对账. 差一个 = 引擎表里留了一个指向已卸载内存的指针,
    // 这种账在"卸载看起来成功"之后才炸, 所以要在这里主动吼出来.
    if (g_ConVarCreated != g_ConVarDestroyed) {
        ConsoleMsg("P2DS: WARNING: cvar accounting mismatch - created %d, destroyed %d"
                   " (the leftover stays in the engine's cvar table and points into this DLL)\n",
                   g_ConVarCreated, g_ConVarDestroyed);
    }

    // 第六十九轮: 卸下崩溃黑匣子(恢复系统/SAR 的过滤器), 已写出的转储文件保留
    p2dscrash::Note("plugin shutdown done");
    p2dscrash::Shutdown();
}
