// 磁盘上的运行时光标提示词/关卡描述与本版内嵌文本是否一致(第两百一十三轮, 玩家 m07591):
// 只看版本指纹不够 —— 第一次见到 p2ds_prompt_stamp 时, 旧版本留下的 system_prompt.txt
// 内容可能已经过时. 主提示词与 116 份关卡描述**都逐字节比**(总 90 KB 量级, 只在 Init 跑一次).
// 第两百一十六轮之五(玩家 m08105): 原来关卡描述只比长度, 改一个字而长度不变就会漏 —— 那时
// 版本指纹变了却判定"已经是最新", 还会把新指纹静默写回, 下次更不会提示. 内嵌版解不开
// (Text 返回空串)时一律按"一致"算, 免得解压失败反而每次启动都亮更新按钮.
static bool FileTextEquals(const char* path, const char* text) {
    if (!text || !text[0]) return true;   // 内嵌版拿不到: 不当成"不一样"
    const size_t want = strlen(text);
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    bool same = (size == (long)want);
    if (same) {
        char buf[4096];
        size_t done = 0;
        while (done < want) {
            const size_t n = fread(buf, 1, sizeof(buf), f);
            if (n == 0 || memcmp(buf, text + done, n) != 0) {
                same = false;
                break;
            }
            done += n;
        }
    }
    fclose(f);
    return same;
}

static bool RuntimePromptsMatchEmbedded() {
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\system_prompt.txt", g_ContentDir);
    if (!FileTextEquals(path, p2dsblob::Text(kP2dsSystemPrompt))) return false;
    if (g_LevelWritePending) return true;   // 后台还在补写: 现在比一定不齐, 别因此误报
    for (int i = 0; i < kP2dsLevelFileCount; ++i) {
        snprintf(path, sizeof(path), "%s\\level_description\\%s", g_ContentDir, kP2dsLevelFiles[i].name);
        if (!FileTextEquals(path, p2dsblob::Text(*kP2dsLevelFiles[i].blob))) return false;
    }
    return true;
}

bool Init(CreateInterfaceFn engineFactory) {
    if (g_Hooked) return true;
    g_ConVarCreated = 0;     // 第两百一十八轮: cvar 记账按"这一次载入"算, 热重载后重新数
    g_ConVarDestroyed = 0;

    // 0. 重置状态
    s_WasLButtonDown = false;
    for (int i = 0; i < 256; ++i) s_KeyPrev[i] = false;
    g_LastIconTryTick = 0;
    g_PopupOpen = false;
    g_PopupView = 0;
    g_FocusField = 0;
    g_Dragging = false;
    g_BarXInited = false;
    g_BarY = 18;
    g_InLevel = false;
    g_Simulating = false;
    g_TopPanel = 0;
    g_PausePanel = 0;
    g_MenuPanel = 0;
    g_MenuCycleTick = 0;
    g_MenuCycleQpc = 0;
    g_MenuLastSeen = 0;
    g_MenuPrevLast = 0;
    g_MenuStableTop = 0;
    g_PanelNameIdx = 0;
    g_KeyEdit[0] = 0;
    g_Thinking = true;       // 默认开(2026-08-22; 随后 LoadSettings 按 cfg 覆盖)
    g_Search = false;        // 默认关(2026-08-22; 随后 LoadSettings 按 cfg 覆盖)
    g_Vision = true;         // 默认 Flash 带看图(2026-11-14; 随后 LoadSettings 按 cfg 覆盖)
    g_AutoPlay = false;      // 自动游玩默认关(2026-08-24; 随后 LoadSettings 按 cfg 覆盖)
    g_AutoPlayLoop = false;
    g_AutoPlayPrevModel[0] = 0;
    g_DevMode = false;       // 开发者手动回合制默认关(2026-08-29; 运行时开关, 不持久化)
    g_AllowCmd = false;      // <<CMD:>> shell 默认关(第九十二轮; 运行时开关, 不持久化)
    p2dsagent::SetShellPolicy(false, false);   // 载入时先锁死, cvar 回调随后按实际值同步
    g_AutoWatchPending = false;
    g_AutoWatchHoldSeen = false;
    g_AutoShotPending = false;
    g_AutoShotVision = false;
    g_UiReady = false;
    g_WaitingVision = false;   // <<SEE:>> 挂起复位
    g_WaitingSeeName[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
    g_WaitingFetch = false;
    g_WaitingFetchUrl[0] = 0;
    g_LastShotName[0] = 0;
    g_SnapPendingSend = false;
    g_SnapStartTick = 0;
    g_HideUiForShot = false;
    g_LastInputUs = 0;
    g_LastDrawUs = 0;
    g_PauseSeenTick = 0;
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
    g_TestState = 0;
    g_TestMessage[0] = 0;
    g_SaveFeedbackUntil = 0;
    g_SaveFeedbackText[0] = 0;
    g_ChatState = 0;
    g_ChatLineCount = 0;
    g_ChatDropped = 0;
    g_ChatScroll = 0;
    g_LastChatTick = 0;
    g_WheelDelta = 0;
    g_ChatInput[0] = 0;
    g_ChatCursor = 0;
    g_ChatViewFrom = 0;
    g_ChatInputFocused = false;
    g_ChatWasFocused = false;
    g_ImeComposing = false;   // IME 合成状态复位(防陈旧段)
    g_ImeGotResult = false;
    g_ImeCompStart = 0;
    g_ImeCompLen = 0;
    g_ImeCompCache[0] = 0;
    g_ImeStatStartMsg = 0;
    g_ImeStatCompMsg = 0;
    g_ImeStatCompStr = 0;
    g_ImeStatResult = 0;
    g_ImeStatEndMsg = 0;
    g_ImeStatCharMsg = 0;
    g_ImeStatPollStr = 0;
    g_ChatCardX0 = g_ChatCardY0 = g_ChatCardX1 = g_ChatCardY1 = 0;
    g_ClearBtnX0 = g_ClearBtnY0 = g_ClearBtnX1 = g_ClearBtnY1 = 0;
    g_StopBtnX0 = g_StopBtnY0 = g_StopBtnX1 = g_StopBtnY1 = 0;
    g_CurLevelName[0] = 0;

    // 1. 游戏窗口(点击焦点检查)
    s_GameWindow = FindWindowA("Valve001", nullptr);
    CreateChatEdit();   // 原生输入框宿主(2026-08-23 方案 A; 隐藏态, 输入框出现时显示)

    // 2. p2ds_content 目录 + 加载设置
    InitContentDir();
    LoadSettings();
    // 第百一十五轮: 解除人数上限降级成开发者指令, 启动时不装补丁(默认关) ——
    // 想要就自己在控制台敲 p2ds_unlockplayers 1, 那时由它的回调去装.
    p2dsunlock::Configure(g_UnlockPlayersMode);
    p2dsagent::Init(g_ContentDir);   // 智能体文件沙盒 p2ds_content\files 目录
    // 第六十九轮(2026-11-15): 崩溃黑匣子 —— 玩家实机出现"载入地图后不到 1 秒崩溃",
    // 而 SAR 的崩溃日志没有可用符号. 这里在进程内装未处理异常过滤器(零权限/不改注册表),
    // 崩溃时写 p2ds_content\crash\crash_<时间>_<pid>.dmp + .txt(异常/模块偏移/栈/面包屑).
    p2dscrash::Install(g_ContentDir);
    p2dscrash::SetThreadTag("init");
    p2dscrash::SetStage("plugin init");
    p2dscrash::Note("plugin init: content=%s", g_ContentDir);
    WriteMapListFile();              // v0.6.0: 扫 maps 目录, 写 available_maps.txt(见 BuildMapList)
    p2dsagent::SetScreenshotNameProvider(&LastScreenshotName);   // 截图实际文件名回传(2026-08-23)
    // 第两百一十三轮: 内嵌提示词改存 MSZIP 压缩块, 这里把解压失败日志接到控制台
    p2dsblob::SetLog(ConsoleMsg);
    ReleaseLevelDescriptions();      // 释放内嵌关卡描述(缺失才写; 2026-08-29 起
                                     // 缺失文件后台分帧补写, 加载不被写盘阻塞)
    // 2.1 立即释放系统提示词到运行时目录(2026-08-22 用户要求): 插件一加载就写,
    //     不用等首次聊天; 与关卡描述同策略——文件已存在则不覆盖(尊重玩家自定义
    //     的 system_prompt.txt). LoadSystemPrompt 内部实现"缺失才写".
    {
        char* sysBuf = LoadSystemPrompt();   // 缺失就写回内嵌版; 内容留到首次聊天时再读
        free(sysBuf);
    }
    // autoplay 提示词例外(2026-08-24 用户要求): **不检测是否存在, 每次加载
    // 都无条件覆盖刷新**(内嵌版总是最新; autoplay 是开发者功能, 不需要玩家
    // 自定义运行时版本), 见 ReleaseAutoplayPrompt.
    ReleaseAutoplayPrompt();
    ReleaseRefDocs();                // v0.8.0: 参考资料(关卡清单/指令手册/结构常识)无条件覆盖刷新
    // 第两百一十三轮: 内嵌提示词指纹 + 内容级比较 —— 只有"版本变了"**而且**磁盘上的运行时
    // 文件确实和本版内嵌文本不一样, 才在欢迎卡片上提示"内嵌提示词可能已更新"并给一个
    // 立即更新按钮(玩家 m07408/m07591). 只看指纹会漏: 第一次见到这个键时旧版本留下的
    // system_prompt.txt 内容已经过时, 却被静默当成最新(玩家 m07591 因此找不到按钮).
    // 指纹末尾的 +f2 是记录格式版本 —— 加上它就等于让之前那条静默采纳的记录作废.
    snprintf(g_EmbedStamp, sizeof(g_EmbedStamp), "%s+%s+f2", kP2dsPromptStamp, kP2dsLevelStamp);
    {
        const bool stampDiffers = (g_SavedStamp[0] == 0) || (_stricmp(g_SavedStamp, g_EmbedStamp) != 0);
        const bool fileDiffers = stampDiffers && !RuntimePromptsMatchEmbedded();
        g_PromptUpdateNeeded = fileDiffers;
        if (stampDiffers) {
            ConsoleMsg("P2DS: prompts: embedded %s, released %s, runtime files %s\n",
                       g_EmbedStamp, g_SavedStamp[0] ? g_SavedStamp : "(none)",
                       fileDiffers ? "outdated - the welcome card offers an update" : "already current");
        }
        if (stampDiffers && !fileDiffers) {
            // 新装 / 文件已经和本版一致: 记下指纹, 不打扰玩家
            snprintf(g_SavedStamp, sizeof(g_SavedStamp), "%s", g_EmbedStamp);
            SaveSettings();
        }
    }
    // 2026-08-24: autoplay 不持久化, 载入时恒为普通模式(用户要求: 载入默认
    // 不开自动游玩, 防止误清历史/误切 conv_autoplay_* 会话导致加载错对话);
    // 玩家需要时手动开 p2ds_autoplay / 设置页 AutoPlay 按钮.
    g_ToolRoundsLeft = P2DS_AGENT_MAX_ROUNDS;
    g_InToolLoop = false;

    // 2.5 对话历史: 读取最新会话文件恢复上下文(轮次进内存, 全部进浮层显示).
    // 能看图的 Flash 读独立的 conv_vision_*.txt, 与纯文本的 Pro(conv_*) 历史隔离
    p2dshist::Init(g_ConvDir, g_Vision);
    for (int i = 0; i < p2dshist::TurnCount(); ++i) {
        const p2dshist::Turn* t = p2dshist::GetTurn(i);
        AddChatLine(true, t->user);
        AddChatLine(false, t->assistant);
    }

    // 3. ISurface
    g_Surface = GetInterface("vguimatsurface.dll", "VGUI_Surface031");
    if (g_Surface) {
        DrawSetColor       = VMT<FnDrawSetColor>(g_Surface, IDX_DRAWSETCOLOR);
        DrawFilledRect     = VMT<FnDrawFilledRect>(g_Surface, IDX_DRAWFILLEDRECT);
        DrawLine           = VMT<FnDrawLine>(g_Surface, IDX_DRAWLINE);
        DrawSetTextFont    = VMT<FnDrawSetTextFont>(g_Surface, IDX_DRAWSETTEXTFONT);
        DrawSetTextColor   = VMT<FnDrawSetTextColor>(g_Surface, IDX_DRAWSETTEXTCOLOR);
    DrawSetTextureFile = VMT<FnDrawSetTextureFile>(g_Surface, IDX_DRAWSETTEXTUREFILE);
        DrawSetTextureRGBA = VMT<FnDrawSetTextureRGBA>(g_Surface, IDX_DRAWSETTEXTURERGBA);
        DrawSetTexture     = VMT<FnDrawSetTexture>(g_Surface, IDX_DRAWSETTEXTURE);
        DrawGetTextureSize = VMT<FnDrawGetTextureSize>(g_Surface, IDX_DRAWGETTEXTURESIZE);
        DrawTexturedRect   = VMT<FnDrawTexturedRect>(g_Surface, IDX_DRAWTEXTUREDRECT);
        IsTextureIDValid   = VMT<FnIsTextureIDValid>(g_Surface, IDX_ISTEXTUREIDVALID);
        CreateNewTextureID = VMT<FnCreateNewTextureID>(g_Surface, IDX_CREATENEWTEXTUREID);
        DrawColoredCircle  = VMT<FnDrawColoredCircle>(g_Surface, IDX_DRAWCOLOREDCIRCLE);
        DrawColoredText    = VMT<FnDrawColoredText>(g_Surface, IDX_DRAWCOLOREDTEXT);
    }

    // 4. IInputSystem
    g_InputSystem = GetInterface("inputsystem.dll", "InputSystemVersion001");
    if (g_InputSystem) {
        GetCursorPosition = VMT<FnGetCursorPosition>(g_InputSystem, IDX_GETCURSORPOSITION);
    }

    // 5. 屏幕尺寸(IVEngineClient)
    {
        void* engineClient = nullptr;
        if (engineFactory) {
            int ret = 0;
            engineClient = engineFactory("VEngineClient015", &ret);
            if (ret != 0) engineClient = nullptr;
        }
        if (!engineClient) {
            engineClient = GetInterface("engine.dll", "VEngineClient015");
        }
        if (engineClient) {
            g_EngineClient = engineClient;
            GetScreenSize = VMT<FnGetScreenSize>(engineClient, IDX_GETSCREENSIZE);
            ClientCmd = VMT<FnClientCmd>(engineClient, IDX_CLIENTCMD);   // say 聊天输出用
            ExecuteClientCmd = VMT<FnClientCmd>(engineClient, IDX_EXECUTECLIENTCMD);
            // 引擎命令缓冲函数(p2ds_exit 安全卸载用, 2026-08-24): 版本无关扫描,
            // 失败会打 WARNING 并回退轮询路径
            g_CbufAddText = ResolveCbufAddText();
            GetLocalPlayerFn = VMT<FnGetLocalPlayer>(engineClient, IDX_GETLOCALPLAYER);
            // IsPaused: 引擎级暂停信号. 第百一十六轮起走候选槽位表(85/86/84/87),
            // 由单人关卡的校准结果驱动切换 —— 实机日志证明 86 在这个 build 里失配,
            // 而 public/cdll_int.h:212 的声明序号是 85. 见 PauseSlotBind.
            PauseSlotBind(0);
            // 注入给 FileAgent: AI 可用 <<C:命令>> 执行游戏控制台命令
            p2dsagent::SetConsoleExec(engineClient, ClientCmd, ExecuteClientCmd);
            // 第两百二十轮之二(玩家 m08742): 换关类命令走引擎原始 Cbuf_AddText,
            // 不再过 ClientCmd 的 FCVAR_CLIENTCMD_CAN_EXECUTE 检查(那会把 map 拒掉)
            p2dsagent::SetEngineCbufAddText(g_CbufAddText);
            p2dmeta::Init(engineClient);   // 玩家名+坐标元数据(<<C:>> 同款注入)
        }
    }

    // 5.5 IEngineServer(SayText2 用户消息输出, P2:MM 实测接口版本 VEngineServer022)
    {
        void* engineServer = nullptr;
        if (engineFactory) {
            int ret = 0;
            engineServer = engineFactory("VEngineServer022", &ret);
            if (ret != 0) engineServer = nullptr;
        }
        if (!engineServer) {
            engineServer = GetInterface("engine.dll", "VEngineServer022");
        }
        if (engineServer) {
            g_EngineServer = engineServer;
            UserMessageBegin = VMT<FnUserMessageBegin>(engineServer, IDX_USERMESSAGEBEGIN);
            MessageEnd = VMT<FnMessageEnd>(engineServer, IDX_MESSAGEEND);
        }
    }

    // 5.6 IEngineTrace(第七十八轮: 精灵分带遮挡用的射线). 两个版本串在 engine.dll 里都在;
    //     先试 client 版, 失败退回 server 版. TraceRay 是 0 基第 5 个槽位
    //     (0 = GetPointContents), 见 SDK public/engine/IEngineTrace.h.
    {
        void* trace = nullptr;
        const char* ver = "EngineTraceClient004";
        if (engineFactory) {
            int ret = 0;
            trace = engineFactory(ver, &ret);
            if (ret != 0) trace = nullptr;
        }
        if (!trace) trace = GetInterface("engine.dll", ver);
        if (!trace) {
            ver = "EngineTraceServer004";
            if (engineFactory) {
                int ret = 0;
                trace = engineFactory(ver, &ret);
                if (ret != 0) trace = nullptr;
            }
            if (!trace) trace = GetInterface("engine.dll", ver);
        }
        if (trace) {
            void* slot = reinterpret_cast<void*>(VMT<uintptr_t>(trace, IDX_ENGINETRACE_TRACERAY));
            if (slot && IsExecutablePtr(slot)) {
                g_SpriteTrace    = trace;
                g_SpriteTraceRay = slot;
            } else {
                ConsoleMsg("P2DS: sprite: WARNING: \"%s\" found but its TraceRay slot is not executable "
                           "-> occlusion stays off\n", ver);
            }
        } else {
            ConsoleMsg("P2DS: sprite: WARNING: no IEngineTrace (EngineTraceClient004/Server004) "
                       "-> occlusion stays off\n");
        }
    }

    // 6. 字体与 UI 缩放(基准字体 DefaultFixedOutline, 分辨率变化时在绘制循环里 PickUiScale)
    InitFonts();

    // 7. IPanel + PaintTraverse 钩子
    g_Panel = GetInterface("vgui2.dll", "VGUI_Panel009");
    bool hooked = HookPanelPaintTraverse();

    // 7.5 IEngineVGui::Paint 钩子(治本: 每帧绘制, 不依赖面板重绘; 索引 14 = SAR 9568 实测)
    bool paintHooked = HookEngineVGuiPaint();
    // 7.55 IsGameUIVisible(虚表 2, SAR 9568): 诊断用——观察它与合作 Esc 菜单的关系
    if (g_EngineVGui) {
        uintptr_t guiSlot = VMT<uintptr_t>(g_EngineVGui, 2);
        if (guiSlot && IsExecutablePtr(reinterpret_cast<const void*>(guiSlot))) {
            g_IsGameUIVisibleFn = reinterpret_cast<FnIsGameUIVisible>(guiSlot);
        }
    }

    // 7.6 运行时解析 StartDrawing/FinishDrawing(PaintTraverseEx 虚表 117 + 函数体
    // 线性扫描, 版本无关; 失败则保持"直接绘制"路径, Paint 钩子里每 2 秒重试).
    // 失败时把 failCode/starts/fins 打进日志——这是定位"主菜单不显示"的关键信息.
    if (!ResolveDrawBracket()) {
        ConsoleMsg("P2DS: WARNING: draw bracket not resolved "
                   "(code=%d starts=%d fins=%d), will retry every 2s\n",
                   g_ResolveFailCode, g_ResolveStarts, g_ResolveFins);
    }

    // 8. 预创建图标纹理 ID(像素已嵌入, 首次绘制时上传)
    if (g_Surface && g_IconTexture == -1) {
        g_IconTexture = CreateNewTextureID(g_Surface, true);
    }

    // 9. 注册控制台命令
    {
        void* cvar = nullptr;
        if (engineFactory) {
            int ret = 0;
            cvar = engineFactory("VEngineCvar007", &ret);
            if (ret != 0) cvar = nullptr;
        }
        if (!cvar) {
            cvar = GetInterface("vstdlib.dll", "VEngineCvar007");
        }
        if (cvar) {
            RegisterConCommand = VMT<FnRegisterConCommand>(cvar, 9);
            UnregisterConCommand = VMT<FnUnregisterConCommand>(cvar, 10);
            auto find = VMT<FnFindCommandBase>(cvar, 13);
            FindCommandBase = find;   // 供截图命令运行时探测 jpeg/screenshot 是否存在

            void* realCmd = find ? find(cvar, "listdemo") : nullptr;
            if (realCmd) {
                g_RealConCmdVTable = *(void**)realCmd;
            }

            if (g_RealConCmdVTable) {
                g_CmdOpenUI = new ConCommand("p2ds_openui", &CmdOpenUI,
                                             "p2ds_openui - toggle the P2DS UI popup",
                                             FCVAR_NONE);
                g_CmdStatus = new ConCommand("p2ds_ui_status", &CmdStatus,
                                             "p2ds_ui_status - print P2DS UI diagnostics; p2ds_ui_status 0|1 - detach/attach every engine hook of ours (panel paint, engine vgui paint, input); 2 - keep the hooks but draw nothing (tells the hooks apart from our drawing)",
                                             FCVAR_NONE);
                // (2026-08-22: p2ds_say_test 调试命令已移除, 简洁控制台)
                g_CmdChatClear = new ConCommand("p2ds_chat_clear", &CmdChatClear,
                                                "p2ds_chat_clear - clear chat history and start a new conversation context",
                                                FCVAR_NONE);
                g_CmdHistory = new ConCommand("p2ds_history", &CmdHistory,
                                              "p2ds_history - print the conversation memory (time/level/user/reply)",
                                              FCVAR_NONE);
                g_CmdScreenshot = new ConCommand("p2ds_screenshot", &CmdScreenshot,
                                                 "p2ds_screenshot [name] - take a screenshot to p2ds_content\\screenshots\\<name>.jpg (no name = YYYYMMDD_HHMMSS, auto _1/_2 on same-name)",
                                                 FCVAR_NONE);
                g_CmdSnap = new ConCommand("p2ds_snap", &CmdSnap,
                                           "p2ds_snap - Flash model only: timestamped screenshot + auto-send system prompt to AI (same as Snap button, 2026-08-23)",
                                           FCVAR_NONE);
                g_CmdExit = new ConCommand("p2ds_exit", &CmdExit,
                                           "p2ds_exit - restore all hooks/commands and unload the p2ds plugin itself (like SAR sar_exit, 2026-08-24)",
                                           FCVAR_NONE);
                g_CmdWait = new ConCommand("p2ds_wait", &CmdWait,
                                           "p2ds_wait <seconds> <command...> - run a console command after N seconds (decimal ok; command may contain spaces without quotes, 2026-08-24)",
                                           FCVAR_NONE);
                g_CmdHold = new ConCommand("p2ds_hold", &CmdHold,
                                           "p2ds_hold <seconds> <+/->command - hold a +/- input state for N game seconds (e.g. p2ds_hold 1 +forward; no sign auto-adds '+', '-' reverses; pause-freezes the timer, 2026-08-24)",
                                           FCVAR_NONE);
                g_CmdStop = new ConCommand("p2ds_stop", &CmdStop,
                                           "p2ds_stop - stop the current model output; in autoplay mode also exit autoplay (model may call it via <<C:p2ds_stop>>, 2026-08-24)",
                                           FCVAR_NONE);
                // 语音输入(2026-11-14): 一对 +/- 命令, 玩家自己 bind; 名字避开官方 +voicerecord
                g_CmdVoiceStart = new ConCommand("+p2ds_voice", &CmdVoiceStart,
                                                 "+p2ds_voice - hold to record speech (release = stop and recognize). Bind it, e.g. bind v \"+p2ds_voice\" (does not conflict with the game +voicerecord, 2026-11-14)",
                                                 FCVAR_NONE);
                g_CmdVoiceStop = new ConCommand("-p2ds_voice", &CmdVoiceStop,
                                                "-p2ds_voice - release the voice-input key: stop recording and upload to DeepSeek ASR",
                                                FCVAR_NONE);
                // v0.5.0 网页抓取(2026-11-14): 玩家手动让 AI 读一个网址(服务端 Fetch 接口)
                g_CmdFetch = new ConCommand("p2ds_fetch", &CmdFetch,
                                            "p2ds_fetch <url> - let the AI read a web page; p2ds_fetch 0|1 - allow/forbid AI-initiated fetching (server-side fetch: POST /v1/tools/fetch; 5 yuan / 1000 successful calls; JS-heavy pages such as google.com or search result pages cannot be read, 2026-11-14)",
                                            FCVAR_NONE);
                // 界面配色命令(第六十四轮, 2026-11-15 玩家要求): 数字越界 / 认不出的词一律忽视,
                // 支持小数(四舍五入)与英文颜色单词, default 回默认蓝
                g_CmdColor = new ConCommand("p2ds_color", &CmdColor,
                                            "p2ds_color <0..359 | color word> - set the UI accent hue (default 230 = blue). A number outside 0..359 or an unknown word is ignored (nothing changes); decimals round to nearest; words: red orange yellow lime green teal cyan azure blue indigo violet purple magenta pink rose crimson, default/reset/original/classic = 230 (2026-11-15)",
                                            FCVAR_NONE);
                // 精灵路线(第百三十二轮): 独立命令 —— 路线属于"玩家排的东西", 不属于精灵的开关
                g_CmdPath = new ConCommand("p2ds_path", &CmdPath,
                                           "p2ds_path <record [name]|play [name]|stop|files|export [name]> does the whole job (record names the route and saves it when you run it again; play with a name loads p2ds_content\\paths\\<name>.txt or a baked one first); fine tuning: record start|stop, add [x y z] [s], del <n>, time <n> <s>, save [name], load <name>, delete <name>, use <name>, clear, list, mode once|loop|ping-pong, speed <u/s>. Each point stores the seconds to the next one (50 ms sampling, real pace; default 0.05 s, missing/invalid inherits the previous point). No args = current state",
                                           FCVAR_NONE);
                // 路线编辑器(第百三十三轮, 玩家 m07894): 开发者专用 UI, 只在主菜单/暂停里能点
                // 第百五十三轮(玩家 m03028): 两个系统都收 ui 与 panel 两种写法, 免得"path 是 ui、scene 是 panel"看着别扭
                g_CmdPathPanel = new ConCommand("p2ds_path_panel", &CmdPathUi,
                                               "p2ds_path_panel [0|1] - same command as p2ds_path_ui (developer route editor, main menu / pause only)",
                                               FCVAR_NONE);
                g_CmdPathUi = new ConCommand("p2ds_path_ui", &CmdPathUi,
                                             "p2ds_path_ui [0|1] - developer route editor (main menu / pause only). Click a route on the left, edit its points on the right: Rec / Play / Stop / Add (a point where you stand) / Del pt / t -0.05 / t +0.05 / Mode / Save / Load / Del / Export; routes are saved as binary .p2dp (2026-11-24)",
                                             FCVAR_NONE);
                // 世界坐标精灵(第七十三轮, 玩家 m07456): 先把玩家自备的 bag.vmt 画出来
                g_CmdSprite = new ConCommand("p2ds_sprite", &CmdSprite,
                                             "p2ds_sprite [sub] - draw a world sprite from a vmt (default materials/moyu.vmt); no args = status. Every subcommand also exists as its own command (p2ds_sprite_on / _off / _status / _diag / _fov / _occ, ...), see p2ds_sprite_list (2026-11-19)",
                                             FCVAR_NONE);
                // 崩溃取证(第七十轮): 玩家不用等真崩就能验证黑匣子管道
                g_CmdCrashNow = new ConCommand("p2ds_crashnow", &CmdCrashNow,
                                               "p2ds_crashnow - write a crash report + minidump of the CURRENT state right now (no crash needed); files: p2ds_content\\crash\\crash_<time>_<pid>_manual.txt/.dmp. Use it to check the crash box works (2026-11-15)",
                                               FCVAR_NONE);
                // 手动预缓存(第七十九轮, 玩家点名要的通用工具; 2026-11-29 改名 p2ds_precache)
                // 欢迎页面手动触发(第百四十二轮, 玩家 m01291 "加一个手动触发的指令 要不不好调试")
                g_CmdWelcome = new ConCommand("p2ds_welcome", &CmdWelcome,
                                              "p2ds_welcome [reset|update] - show the welcome card right now for 5 s (any key or a mouse click closes it). reset = also forget the 'already seen this version' mark in settings.cfg, so the next load shows it again. update = also force the 'embedded prompts may have changed' hint and its Update button, to preview that UI (settings.cfg and the released files are not touched)",
                                              FCVAR_NONE);
                g_CmdPrecache = new ConCommand("p2ds_precache", &CmdPrecache,
                                               "p2ds_precache <model-or-material> [more...] - ask the engine to precache it and print the index it returned (>=0 = accepted), plus IsModelPrecached before/after. Handy before building entities or textures",
                                               FCVAR_NONE);
                // 第百三十三轮第五轮: IsButtonDown 钩子默认不装(首测崩过), 一条命令手动试
                g_CmdInputIsDown = new ConCommand("p2ds_input_isdown", &CmdInputIsDown,
                                                  "p2ds_input_isdown [probe|patch|1 [force]|0] - input side of the click-through problem. probe = read-only report (it no longer calls the guessed slot: doing that crashed the build on 2026-11-30) + the button-code name table; patch = copy/restore the vtable once (safe, proves the mechanism works); 1 = install the IsButtonDown hook (refused: slot 13 is proven unsafe on this build - installing it crashed the process on 2026-11-30; only force overrides), 0 = remove it. No args = current state",
                                                  FCVAR_NONE);
                // 只注册 p2ds_screenshot 一个命令(2026-08-23 用户要求: 控制台命令
                // 列表不想看到别名; 曾试过 p2ds_screenshotr/p2ds_screenshots 均已取消)
                *(void**)g_CmdOpenUI = g_RealConCmdVTable;
                *(void**)g_CmdStatus = g_RealConCmdVTable;
                *(void**)g_CmdChatClear = g_RealConCmdVTable;
                *(void**)g_CmdHistory = g_RealConCmdVTable;
                *(void**)g_CmdScreenshot = g_RealConCmdVTable;
                *(void**)g_CmdSnap = g_RealConCmdVTable;
                *(void**)g_CmdExit = g_RealConCmdVTable;
                *(void**)g_CmdWait = g_RealConCmdVTable;
                *(void**)g_CmdHold = g_RealConCmdVTable;
                *(void**)g_CmdStop = g_RealConCmdVTable;
                *(void**)g_CmdVoiceStart = g_RealConCmdVTable;
                *(void**)g_CmdVoiceStop = g_RealConCmdVTable;
                *(void**)g_CmdFetch = g_RealConCmdVTable;
                *(void**)g_CmdColor = g_RealConCmdVTable;
                *(void**)g_CmdSprite = g_RealConCmdVTable;
                *(void**)g_CmdPath = g_RealConCmdVTable;
                *(void**)g_CmdPathUi = g_RealConCmdVTable;
                *(void**)g_CmdPathPanel = g_RealConCmdVTable;
                *(void**)g_CmdInputIsDown = g_RealConCmdVTable;
                *(void**)g_CmdPrecache = g_RealConCmdVTable;
                *(void**)g_CmdWelcome = g_RealConCmdVTable;
                *(void**)g_CmdCrashNow = g_RealConCmdVTable;
                // 第百三十七轮第二批(玩家 m00765): 控制台建议栏显示 p2ds_sprite 的当前值.
                // m_pCommandCompletionCallback + m_bHasCompletionCallback 是引擎 ConCommand 的既有字段
                // (ConCmd.hpp:86-88, 与 SAR 布局一致), 只写我们自己 new 出来的对象.
                g_CmdSprite->m_pCommandCompletionCallback = reinterpret_cast<void*>(&SpriteCommandCompletion);
                g_CmdSprite->m_bHasCompletionCallback = true;
                if (RegisterConCommand) {
                    RegisterConCommand(cvar, g_CmdOpenUI);
                    RegisterConCommand(cvar, g_CmdStatus);
                    RegisterConCommand(cvar, g_CmdChatClear);
                    RegisterConCommand(cvar, g_CmdHistory);
                    RegisterConCommand(cvar, g_CmdScreenshot);
                    RegisterConCommand(cvar, g_CmdSnap);
                    RegisterConCommand(cvar, g_CmdExit);
                    RegisterConCommand(cvar, g_CmdWait);
                    RegisterConCommand(cvar, g_CmdHold);
                    RegisterConCommand(cvar, g_CmdStop);
                    RegisterConCommand(cvar, g_CmdVoiceStart);
                    RegisterConCommand(cvar, g_CmdVoiceStop);
                    RegisterConCommand(cvar, g_CmdFetch);
                    RegisterConCommand(cvar, g_CmdColor);
                    RegisterConCommand(cvar, g_CmdSprite);
                    RegisterConCommand(cvar, g_CmdPath);
                    RegisterConCommand(cvar, g_CmdPathUi);
                    RegisterConCommand(cvar, g_CmdPathPanel);
                    RegisterConCommand(cvar, g_CmdInputIsDown);
                    // 第百三十二轮(玩家 m07584): 整条命令 —— 引擎的 TAB 补全只认整条命令名
                    PathRegisterCmds(cvar);
                    // 第百五十一轮: 情境系统的 12 条 p2ds_scene_* 命令
                    SceneRegisterCmds(cvar);
    // 第百六十四轮: 准星体系(3 条命令) + 读回 p2ds_content\crosshair.cfg
    CrossRegisterCmds(cvar);
    CrossLoadFromDisk();
    EntRegisterCmds(cvar);            // 第百七十八轮: p2ds_ent 实体数据探针
    PotatoRegisterCmds(cvar);         // 第两百二十四轮: p2ds_potato 土豆枪嘴部光
                    // 第九十七轮(玩家 m01079): 把每个子命令都注册成独立的 p2ds_sprite_* 命令(见 14_Sprite.inc 的命令表)
                    SpriteRegisterSubCmds(cvar);
                    RegisterConCommand(cvar, g_CmdPrecache);
                    RegisterConCommand(cvar, g_CmdWelcome);
                    RegisterConCommand(cvar, g_CmdCrashNow);
                }
            } else {
                ConsoleMsg("P2DS: WARNING: cannot find real ConCommand vtable\n");
            }

            // ConVar 版 p2ds_model / p2ds_key:
            // 引擎原生在命令列表里显示 "命令名 + 当前值"(sv_cheats 同款),
            // p2ds_key 带 FCVAR_PROTECTED => 控制台显示 ***PROTECTED***.
            void* svLan = find ? find(cvar, "sv_lan") : nullptr;
            if (svLan) {
                g_RealConVarVTable = *(void**)svLan;
                g_RealConVarVTable2 = ((ConVar*)svLan)->ConVar_VTable;
            }
            if (g_RealConVarVTable && g_RealConVarVTable2) {
                g_VarModel = new ConVar("p2ds_model", g_Model, FCVAR_NONE,
                                        "DeepSeek model: flash/1 = deepseek-flash (default, V4.1, 1M ctx, "
                                        "supports images: snap + <<SEE:>>), pro/2 = deepseek-v4-pro "
                                        "(stronger, no image input)",
                                        false, 0, false, 0);
                // 注意: 默认值必须为空串——引擎查询 ConVar(不带值)时会打印
                // ( def. "默认值" ), 默认值存真实密钥会从这一行泄露
                g_VarKey = new ConVar("p2ds_key", "", FCVAR_PROTECTED,
                                      "DeepSeek API key (protected)",
                                      false, 0, false, 0);
                // 默认值 2026-08-22 调整: 深度思考默认开、搜索默认关(用户要求)
                g_VarThinking = new ConVar("p2ds_thinking", "1", FCVAR_NONE,
                                           "Deep thinking mode: 1/on/true = enabled (default 1)",
                                           false, 0, false, 0);
                g_VarSearch = new ConVar("p2ds_search", "0", FCVAR_NONE,
                                         "Search mode: 1/on/true = server-side web search via deepseek_web_search (default 0)",
                                         false, 0, false, 0);
                // v0.4.0 语音合成(TTS)朗读: 开关 + 音量 + 发音人, 三项都持久化到 settings.cfg
                g_VarTts = new ConVar("p2ds_tts", "0", FCVAR_NONE,
                                      "Read replies aloud via DeepSeek TTS: 1/on/true = enabled (default 0)",
                                      false, 0, false, 0);
                g_VarTtsVolume = new ConVar("p2ds_tts_volume", "100", FCVAR_NONE,
                                            "TTS playback volume 0-100 (default 100)",
                                            false, 0, false, 0);
                g_VarTtsVoice = new ConVar("p2ds_tts_voice", "stella", FCVAR_NONE,
                                           "TTS voice: stella (female, default) / tide (male)",
                                           false, 0, false, 0);
                // v0.5.0: 单次朗读计费字符上限(汉字算 2), 控住花的钱
                g_VarTtsMaxChars = new ConVar("p2ds_tts_max_chars", "300", FCVAR_NONE,
                                              "Max charge units per spoken reply (CJK counts 2, 50-4000, default 300 ~ 35 s speech)",
                                              false, 0, false, 0);
                g_VarAsr = new ConVar("p2ds_asr", "1", FCVAR_NONE,
                                      "Voice input (ASR) master switch: 1/on/true = enabled (default 1). Bind a key to +p2ds_voice and hold it to talk (2026-11-14)",
                                      false, 0, false, 0);
                g_VarAsrSend = new ConVar("p2ds_asr_send", "1", FCVAR_NONE,
                                          "After speech recognition: 1 = send the text as a question right away (default), 0 = only put it in the input box",
                                          false, 0, false, 0);
                g_VarAsrMaxSec = new ConVar("p2ds_asr_max_sec", "60", FCVAR_NONE,
                                            "Max recording seconds per utterance, 1-120 (default 60; the API limit is 120)",
                                            false, 0, false, 0);
                g_VarAsrBox = new ConVar("p2ds_asrbox", "1", FCVAR_NONE,
                                         "Show the on-screen voice input panel (recording seconds, recognized text, latency): 1/on (default) = show, 0 = off (2026-11-14)",
                                         false, 0, false, 0);
                g_VarLevelBrief = new ConVar("p2ds_levelbrief", "1", FCVAR_NONE,
                                             "Attach the level brief to the first question after entering a map: 1/on (default) = attach, 0 = off. Auto-play never attaches it (the model reads the level description itself when stuck)",
                                             false, 0, false, 0);
                g_VarVoiceKey = new ConVar("p2ds_voice_key", "", FCVAR_NONE,
                                           "Key bound to +p2ds_voice for voice input (e.g. mouse3 / v / f5; empty = not bound). Set it from the settings page or here; the plugin binds it for you",
                                           false, 0, false, 0);
                // 第百二十轮: 网页抓取开关不再是同名 ConVar —— 它与命令 p2ds_fetch 撞名, 引擎每次
                // 启动都喊 "unable to link p2ds_fetch and p2ds_fetch because one or more is a ConCommand".
                // 开关改由命令自己处理(p2ds_fetch 0|1), 值存在 g_FetchEnabled, 仍写进 settings.cfg.
                // v0.6.0: 多帧历史 —— 每轮额外把最近 N 轮的截图一起重挂(0 = 只挂当前帧)
                g_VarFrames = new ConVar("p2ds_frames", "80", FCVAR_NONE,
                                         "How many previous screenshots to re-attach to each request (0..80; 0 = current frame only; default = whole window). Since Files API file_id (2026-12-03) the same screenshot is uploaded once, so re-attaching the whole window only costs image tokens",
                                         true, 0, true, P2DS_FRAMES_LIMIT);
                // 第六十三轮: 界面配色 —— 整套界面共用一个色相, 默认 230(原来的蓝)
                // 故意不带 min/max(第六十四轮): 引擎会在进回调之前把值夹住(非数字 -> 0, 999 -> 359),
                // 玩家要的是"越界直接忽视"; 边界检查统一放在 OnUiColorChanged / UiHueParseStrict 里做.
                g_VarUiColor = new ConVar("p2ds_uicolor", "230", FCVAR_NONE,
                                          "UI accent hue for the whole interface: 0..359 (0 red / 60 yellow / 120 green / 180 cyan / 230 blue = default / 270 purple); out-of-range values are ignored - see p2ds_color for color words",
                                          false, 0, false, 0);
                // 第六十五轮: 界面浓淡 —— 0 = 完全去彩(灰/黑白), 50 = 现状(默认), 100 = 最浓最深.
                // 与色相同样故意不带 min/max: 越界直接忽视, 边界检查在 OnUiToneChanged 里做.
                g_VarUiTone = new ConVar("p2ds_uitone", "50", FCVAR_NONE,
                                          "UI tone for the whole interface: 0..100 (0 = no color / gray, 50 = default, 100 = darkest). Scales saturation and value of the entire palette; out-of-range values are ignored - see p2ds_color",
                                          false, 0, false, 0);
                // 第七十二轮: 解除引擎的 maxplayers 上限; 第百一十五轮降级成开发者指令.
                // 0 = 关(逐字节还原, 默认) / 1 = 把人数上限抬到 33(引擎玩家数组 0..32);
                // 不写 settings.cfg, 每次启动都是 0; 也不写 maxplayers —— 服务器/map 开几个人就几个人.
                g_VarUnlockPlayers = new ConVar("p2ds_unlockplayers", "0", FCVAR_NONE,
                                                "DEVELOPER: raise the engine's player cap to 33 slots (its own player array is 0..32). 0 = off (restores every patched byte, default), 1 = on. Not saved to settings.cfg - it starts off every launch. It never writes maxplayers: whatever the server/map set stays. Extra slots do not spawn anyone, and a single-player map with more than 1 player runs multiplayer rules (no pause). Needs -allowspectators on the command line, which the post-build step already adds",
                                                false, 0, false, 0);
                // 第百八十六轮: 让没有 paintinmap 的地图也能喷凝胶 —— 只放宽"这张图许不许喷"这一条,
                // 凝胶从哪来(刷涂料/刷地板)由玩家自己解决. 0 = 关(逐字节还原, 默认) / 1 = 每张图都当成开.
                // 不写 settings.cfg, 每次启动都是 0; 打开后**下一次进图**才生效(当前图的光图页已按"没凝胶"分配完).
                g_VarGel = new ConVar("p2ds_gel", "0", FCVAR_NONE,
                                      "DEVELOPER: let every map be paintable even when it never declared paintinmap. 0 = off (restores every patched byte, default), 1 = on. Not saved to settings.cfg - it starts off every launch. It only removes the map's veto: the paint itself still has to come from somewhere (paint spheres/brushes on your side). Takes effect on the next map load",
                                      false, 0, false, 0);
                // 第两百二十轮之八(玩家 m09168): 读档守门. 换掉引擎 load 命令的回调, 读档前把
                // 凝胶补丁还回去 —— 开着 p2ds_gel 读一份"没重进地图就存下来"的档, 引擎复原实体
                // 时会申请 2147483648 字节(OUT OF MEMORY)直接带走进程. 1 = 守门(默认) / 0 = 老行为.
                // 不写 settings.cfg; 找不到 load 命令或回调不在 engine.dll 里就一个字节都不改.
                g_VarGelLoadGuard = new ConVar("p2ds_gel_loadguard", "1", FCVAR_NONE,
                                               "Restore the paint patch before a savegame is loaded, so loading a save that was made without paint cannot run the engine out of memory. 1 = guarded (default), 0 = off (the old behavior). Not saved to settings.cfg",
                                               false, 0, false, 0);
                // 第百九十轮: 截图先上传 Files API 换 file_id, 之后每轮只传 id(默认开).
                // 关掉 = 老行为(每轮把整张图 base64 重发). 不写 settings.cfg, 每次启动都是开;
                // 上传带 2 小时有效期(第百九十二轮从 1 小时改的), 服务端自动回收, 不会在账号里越堆越多.
                g_VarFileId = new ConVar("p2ds_fileid", "1", FCVAR_NONE,
                                         "Upload each screenshot once and reference it by file_id afterwards (default 1). 0 = inline base64 every round (old behavior). Not saved to settings.cfg - it starts on every launch. Any failure (upload error, rejected id) falls back to inline base64 automatically; uploaded files expire server-side after 2 hours",
                                         false, 0, false, 0);
                // 第百九十四轮(玩家 m02955 autoplay 过关前 0xc0000374 堆破坏): 阶段边界上翻一次堆,
                // 把"哪一步之后堆坏了"钉出来. 只在诊断时关; 每 2 秒最多一次全堆校验, 不掉帧.
                // 第两百零二轮(玩家 m05219): 默认改成 1 —— 不知道哪一次会崩, 先一直开着夹;
                // 等问题解决再 p2ds_heapcheck 0. 换关时那几次校验是最贵的一档, 会有一点点卡顿.
                g_VarHeapCheck = new ConVar("p2ds_heapcheck", "1", FCVAR_NONE,
                                            "Validate the process heap at stage boundaries (chat request/finish, paint frame, screenshot, level shutdown/init, overlay clear, console exec) so a 0xc0000374 crash leaves a bracket. Default 1; 0 turns it off; 2 = self test (writes crash\\heap_test.txt and shows the alert in the chat card, does not touch the heap). At most one full validation every 2 seconds. Not saved to settings.cfg",
                                            false, 0, false, 0);
                // 第百九十三轮(玩家 m02748「载入插件时界面闪一下消失 然后等3秒」): 引擎换场景时
                // 我们按住多久不画. 3000 是第百二十九轮的定案值, 玩家 m02886 实机试过 1500 也正常
                // (HUD/暂停/控制台都对), 所以默认取 1500; 出问题就 p2ds_ui_hold 3000 回定案值.
                g_VarUiHold = new ConVar("p2ds_ui_hold", "1500", FCVAR_NONE,
                                         "Milliseconds to skip all drawing after a scene change (level load / back to menu / resolution change). Default 1500 (verified on m02886); raise it back to 3000 if the HUD ever comes back broken. Not saved to settings.cfg",
                                         true, 0, true, 10000);
                // 第百九十九轮: 流式输出(打字机效果). 默认开; 关掉 = 等整份回复再显示(老行为).
                // 不写 settings.cfg, 每次启动都是开. 服务端不认流式会自动退回非流式, 不死板.
                g_VarStream = new ConVar("p2ds_stream", "1", FCVAR_NONE,
                                         "Stream the reply token by token (default 1). 0 = wait for the whole reply (old behavior). Not saved to settings.cfg - it starts on every launch. If the server ever rejects streaming, requests fall back to non-streaming automatically",
                                         false, 0, false, 0);
                // 第百九十九轮: 思考窗口(右上角). 0 = 不显示 / 1 = 只在暂停菜单 / 2 = 一直显示(默认).
                // 名字带 win 是为了跟 p2ds_thinking(深度思考开关)分开, 别让玩家以为关了它就不思考.
                // 只影响画面, 不影响请求; 不写 settings.cfg.
                g_VarThink = new ConVar("p2ds_thinkwin", "2", FCVAR_NONE,
                                        "Show the streaming reasoning window: 0 = never, 1 = only in the pause menu, 2 = always (default). Drawing only - it costs no tokens. Not saved to settings.cfg",
                                        false, 0, false, 0);
                // 第两百零七轮(玩家 m06075): 空间资源回收. 一张图离开视野(窗口丢批 / 重要截图
                // 被挤掉或修剪 / 上下文清空)时删本地 jpg, 并 DELETE /files/:id 释放服务端那份.
                // 关掉只是不删文件, 队列照收照丢 —— 想自己留图时用.
                g_VarReclaim = new ConVar("p2ds_reclaim", "1", FCVAR_NONE,
                                          "Delete screenshots that fell out of the window (local jpg + DELETE /files/<id> on the server). 0 = keep every file. Not saved to settings.cfg",
                                          false, 0, false, 0);
                // 第两百零九轮(玩家 m06974): 界面语言. 0 = English, 1 = 中文(默认),
                // 2 = 日本語 / 3 = Русский(第两百一十五轮预留: 词表还没填, 选了会被拒绝).
                // 非英文只出现在屏幕上; 控制台与日志保持英文(引擎控制台没有中文字形).
                g_VarLang = new ConVar("p2ds_lang", "1", FCVAR_NONE,
                                       "Interface language: 0 = English, 1 = Chinese (default), 2 = Japanese / 3 = Russian = reserved slots with no translations yet (picking them is refused). Console/log lines stay English. Saved to settings.cfg; takes effect immediately",
                                       false, 0, false, 0);
                // 第两百一十七轮: 漏翻审计(只在会话内有效, 不落盘) —— 加完新文案之后开一下,
                // 把游戏里能看到的每一块都点一遍, 控制台就会列出没进词表的句子.
                g_VarLangAudit = new ConVar("p2ds_lang_audit", "0", FCVAR_NONE,
                                            "Log UI lines that have no translation for the current language (max 64, console only).",
                                            false, 0, false, 0);
                // 第两百一十八轮(玩家 m08439「退出p2ds时游戏崩溃」): 退出期诊断. 平时关着;
                // 打开后本 DLL 钉在进程里、卸载时黑匣子不收回, 下次退出崩溃就能拿到带模块名的报告.
                // 钉住之后不能热重载, 查完重开游戏即可; 不进 settings.cfg.
                g_VarCrashPin = new ConVar("p2ds_crash_pin", "0", FCVAR_NONE,
                                           "Keep this DLL mapped and the crash box armed after plugin_unload, so a crash during engine shutdown still writes a report with module names. Diagnostic only; once on, restart the game to undo it (the plugin cannot be hot-reloaded). Not saved to settings.cfg",
                                           false, 0, false, 0);
                // 第两百零一轮(玩家 m04534): 回血 / 摔落伤害. 回血默认按引擎原样(1);
                // 摔伤默认关(0) —— Portal 本来摔不死, 想要摔伤才打开.
                // p2ds_regen 关掉不改内存: 把引擎的 sv_regeneration_force_on 写 0, 它自己的
                // change 回调会把全局实体 player_regenerates_health 压成 OFF.
                // 摔伤打开后会把规则虚表第 62 槽换成我们的函数(名字/数值先在设置里调好再开).
                g_VarRegen = new ConVar("p2ds_regen", "1", FCVAR_NONE,
                                        "Regenerate health after taking damage (Portal default: on). 0 = no automatic healing at all. Implemented by writing the engine cvar sv_regeneration_force_on, so nothing is patched in memory. Saved to settings.cfg",
                                        false, 0, false, 0);
                g_VarRegenWait = new ConVar("p2ds_regen_wait", "1.0", FCVAR_NONE,
                                            "Seconds after the last damage before healing starts (engine sv_regeneration_wait_time, default 1.0, then +1 HP per tick). Saved to settings.cfg",
                                            true, 0.0f, true, 60.0f);
                g_VarFallDamage = new ConVar("p2ds_falldamage", "0", FCVAR_NONE,
                                             "Take fall damage like Half-Life 2 (default 0 = Portal behavior, falling never hurts). 1 = hook the game rules virtual FlPlayerFallDamage; damage, landing sound and death screen stay engine-side. Saved to settings.cfg",
                                             false, 0, false, 0);
                g_VarFallSafe = new ConVar("p2ds_fall_safe", "580", FCVAR_NONE,
                                           "Landing speed (units/s) that still hurts nobody. Engine constant PLAYER_MAX_SAFE_FALL_SPEED = 580. Saved to settings.cfg",
                                           true, 0.0f, true, 4096.0f);
                g_VarFallScale = new ConVar("p2ds_fall_scale", "0.2252", FCVAR_NONE,
                                            "Damage per 1 unit/s above the safe speed. Engine constant 100/(1024-580) = 0.2252. Saved to settings.cfg",
                                            true, 0.0f, true, 10.0f);
                RefreshUiPalette();   // 第六十三轮: 先按已载入的色相把整块调色板算好(绘制处都用它)
                g_KeyInitDone = false;   // Create 阶段引擎可能以默认值触发回调, 先屏蔽防误写
                if (CreateConVarObj(g_VarModel, &OnModelChanged) &&
                    CreateConVarObj(g_VarKey, &OnKeyChanged) &&
                    CreateConVarObj(g_VarThinking, &OnThinkingChanged) &&
                    CreateConVarObj(g_VarSearch, &OnSearchChanged) &&
                    CreateConVarObj(g_VarTts, &OnTtsChanged) &&
                    CreateConVarObj(g_VarTtsVolume, &OnTtsVolumeChanged) &&
                    CreateConVarObj(g_VarTtsVoice, &OnTtsVoiceChanged) &&
                    CreateConVarObj(g_VarTtsMaxChars, &OnTtsMaxCharsChanged) &&
                    CreateConVarObj(g_VarAsr, &OnAsrChanged) &&
                    CreateConVarObj(g_VarAsrSend, &OnAsrSendChanged) &&
                    CreateConVarObj(g_VarAsrMaxSec, &OnAsrMaxSecChanged) &&
                    CreateConVarObj(g_VarAsrBox, &OnAsrBoxChanged) &&
                    CreateConVarObj(g_VarLevelBrief, &OnLevelBriefChanged) &&
                    CreateConVarObj(g_VarVoiceKey, &OnVoiceKeyChanged) &&
                    CreateConVarObj(g_VarFrames, &OnFramesChanged) &&
                    CreateConVarObj(g_VarUiColor, &OnUiColorChanged) &&
                    CreateConVarObj(g_VarUiTone, &OnUiToneChanged) &&
                    CreateConVarObj(g_VarUnlockPlayers, &OnUnlockPlayersChanged) &&
                    CreateConVarObj(g_VarGel, &OnGelChanged) &&
                    CreateConVarObj(g_VarGelLoadGuard, &OnGelLoadGuardChanged) &&
                    CreateConVarObj(g_VarFileId, &OnFileIdChanged) &&
                    CreateConVarObj(g_VarUiHold, &OnUiHoldChanged) &&
                    CreateConVarObj(g_VarHeapCheck, &OnHeapCheckChanged) &&
                    CreateConVarObj(g_VarStream, &OnStreamChanged) &&
                    CreateConVarObj(g_VarThink, &OnThinkChanged) &&
                    CreateConVarObj(g_VarReclaim, &OnReclaimChanged) &&
                    CreateConVarObj(g_VarLang, &OnLangChanged) &&
                    CreateConVarObj(g_VarLangAudit, &OnLangAuditChanged) &&
                    CreateConVarObj(g_VarCrashPin, &OnCrashPinChanged) &&
                    CreateConVarObj(g_VarRegen, &OnRegenChanged) &&
                    CreateConVarObj(g_VarRegenWait, &OnRegenWaitChanged) &&
                    CreateConVarObj(g_VarFallDamage, &OnFallDamageChanged) &&
                    CreateConVarObj(g_VarFallSafe, &OnFallSafeChanged) &&
                    CreateConVarObj(g_VarFallScale, &OnFallScaleChanged)) {
                    // 第两百零一轮: 先把引擎 cvar 接口交给规则模块, 下面的同步回调才走得通.
                    p2dsrules::SetCvarInterface(cvar);
                    // 把已加载的设置同步进 cvar(回调会归一化并保存)
                    SetVarString(g_VarModel, g_Model);
                    g_KeyInitDone = true;   // 同步真实密钥时让回调生效(存储 + 保存 + 回写掩码)
                    SetVarString(g_VarKey, g_Key);
                    // 显式回写掩码: 不依赖 InternalSetValue 是否触发回调, 保证 cvar 值永远是掩码
                    SetVarString(g_VarKey, g_Key[0] ? P2DS_KEY_MASK : "");
                    SetVarString(g_VarThinking, g_Thinking ? "1" : "0");
                    SetVarString(g_VarSearch, g_Search ? "1" : "0");
                    char ttsVol[8];
                    snprintf(ttsVol, sizeof(ttsVol), "%d", g_TtsVolume);
                    SetVarString(g_VarTts, g_Tts ? "1" : "0");
                    SetVarString(g_VarTtsVolume, ttsVol);
                    SetVarString(g_VarTtsVoice, g_TtsVoice);
                    char ttsMax[8];
                    snprintf(ttsMax, sizeof(ttsMax), "%d", g_TtsMaxChars);
                    SetVarString(g_VarTtsMaxChars, ttsMax);
                    char asrSec[8];
                    snprintf(asrSec, sizeof(asrSec), "%d", g_AsrMaxSec);
                    SetVarString(g_VarAsr, g_Asr ? "1" : "0");
                    SetVarString(g_VarAsrSend, g_AsrSend ? "1" : "0");
                    SetVarString(g_VarAsrMaxSec, asrSec);
                    SetVarString(g_VarAsrBox, g_AsrBox ? "1" : "0");
                    SetVarString(g_VarLevelBrief, g_LevelBrief ? "1" : "0");
                    char framesBuf[8];
                    snprintf(framesBuf, sizeof(framesBuf), "%d", g_Frames);
                    SetVarString(g_VarFrames, framesBuf);
                    char hueBuf[8];
                    snprintf(hueBuf, sizeof(hueBuf), "%d", g_UiHue);
                    SetVarString(g_VarUiColor, hueBuf);
                    char toneBuf[8];
                    snprintf(toneBuf, sizeof(toneBuf), "%d", g_UiTone);
                    SetVarString(g_VarUiTone, toneBuf);
                    // 第百九十九轮: 流式开关每次都显式下发一遍 —— 卸载时我们把它关掉了,
                    // DLL 若没被真正重映射, P2dsNet 那边的静态量还停在"关".
                    p2dsnet::SetStreamEnabled(g_StreamOn);
                    SetVarString(g_VarStream, g_StreamOn ? "1" : "0");
                    char thinkBuf[8];
                    snprintf(thinkBuf, sizeof(thinkBuf), "%d", g_ThinkMode);
                    SetVarString(g_VarThink, thinkBuf);
                    // 第两百零七轮: 回收开关也要显式下发一遍(建 cvar 时回调被 g_KeyInitDone 挡住了)
                    p2dsnet::SetScreenshotReclaimEnabled(g_ReclaimOn);
                    SetVarString(g_VarReclaim, g_ReclaimOn ? "1" : "0");
                    // 第两百零九轮: 界面语言也要显式下发(建 cvar 时回调同样被 g_KeyInitDone 挡住)
                    {
                        char langBuf[8];
                        snprintf(langBuf, sizeof(langBuf), "%d", g_Lang);
                        SetVarString(g_VarLang, langBuf);
                    }
                    SetVarString(g_VarLangAudit, g_LangAudit ? "1" : "0");   // 审计开关(会话内, 默认关)
                    SetVarString(g_VarCrashPin, g_CrashPin ? "1" : "0");     // 退出期诊断(默认关)
                    // 第两百零一轮: 回血 / 摔伤(先同步 cvar, 再按 cfg 里的值真正下发一遍)
                    SetVarString(g_VarRegen, g_RegenOn ? "1" : "0");
                    {
                        char regenWaitBuf[32];
                        snprintf(regenWaitBuf, sizeof(regenWaitBuf), "%.2f", (double)g_RegenWait);
                        SetVarString(g_VarRegenWait, regenWaitBuf);
                    }
                    SetVarString(g_VarFallDamage, g_FallDamageOn ? "1" : "0");
                    {
                        char fallSafeBuf[32];
                        snprintf(fallSafeBuf, sizeof(fallSafeBuf), "%.1f", (double)g_FallSafeSpeed);
                        SetVarString(g_VarFallSafe, fallSafeBuf);
                        char fallScaleBuf[32];
                        snprintf(fallScaleBuf, sizeof(fallScaleBuf), "%.4f", (double)g_FallScale);
                        SetVarString(g_VarFallScale, fallScaleBuf);
                    }
                    // 回调上面已经按值下发过, 这里再显式来一次: 引擎此刻可能还没有那两个 cvar
                    // (server.dll 的 ConVar 在进图前就注册好了, 但 FindCommandBase 早取也可能取不到).
                    p2dsrules::ApplyRegen(g_RegenOn, g_RegenWait);
                    if (g_FallDamageOn) p2dsrules::InstallFallDamage(g_FallSafeSpeed, g_FallScale);
                    // 第两百零二轮(玩家 m05219): 堆体检默认开, 但建 cvar 时回调被 g_KeyInitDone 挡掉了,
                    // 这里显式下发一遍 —— 否则 s_On 会停在模块默认值, cvar 说什么都不算数.
                    p2dsheap::SetEnabled(true);
                    SetVarString(g_VarHeapCheck, "1");
                    ConsoleMsg("P2DS: heap check is ON by default - after a crash send back the line "
                               "\"HEAP CORRUPTED - detected at stage X; last good stage Y\" (p2ds_heapcheck 0 turns it off, "
                               "2 shows what the in-game alert looks like)\n");
                    {
                        char unlockBuf[8];
                        snprintf(unlockBuf, sizeof(unlockBuf), "%d", g_UnlockPlayersMode);
                        SetVarString(g_VarUnlockPlayers, unlockBuf);
                    }
                    // 说话热键: Init 阶段屏蔽回调(引擎命令缓冲还没就绪, 绑了也不算数),
                    // 真正的 bind 由 PollChat 启动后一次性执行
                    {
                        const bool wasInCallback = g_InVarCallback;
                        g_InVarCallback = true;
                        SetVarString(g_VarVoiceKey, g_VoiceKey);
                        g_InVarCallback = wasInCallback;
                    }
                }
                g_KeyInitDone = true;
                // 第两百二十轮之八: cvar 全部建好、回调已放行, 这时才装读档守门(它要 FindCommandBase)
                InstallGelLoadGuard();
                // 启动提示(2026-11-14): 语音输入靠玩家自己 bind, 这里只报一句怎么用
                // 2026-11-14: 启动时把关键开关打一遍 —— 设置页徽标 / cvar / 请求参数
                // 三方对齐, 一眼看出 cfg 到底载入了什么
            } else {
                ConsoleMsg("P2DS: WARNING: cannot find ConVar vtable\n");
            }

            // p2ds_paintmode: 绘制路径逃生阀(诊断用, 不进 settings.cfg).
            // 0=auto(验证后 Paint 每帧路径) 1=强制面板驱动路径 2=强制 Paint 路径.
            // 用途: 若 Paint 钩子在用户版本上异常(验证不通过/绘制不显示),
            // 控制台 p2ds_paintmode 1 可立即切回旧面板路径, 无需重编译.
            g_VarPaintMode = new ConVar("p2ds_paintmode", "0", FCVAR_NONE,
                                        "draw path: 0=auto, 1=panel path, 2=per-frame Paint",
                                        false, 0, false, 0);
            if (!CreateConVarObj(g_VarPaintMode, &OnPaintModeChanged)) {
                ConsoleMsg("P2DS: WARNING: cannot register p2ds_paintmode\n");
            }

            // p2ds_autoplay: 一键自动游玩开关(2026-08-24, 持久化到 settings.cfg).
            // 开启 = 强制 Flash 模型(自带看图) + 独立 conv_autoplay_* 会话(自动清空) +
            // 玩家首句后输入锁定 + 输出结束自动截图回环; 关闭/Stop 恢复普通模式.
            g_VarAutoPlay = new ConVar("p2ds_autoplay", "0", FCVAR_NONE,
                                       "Auto Play mode (runtime only, not persisted - plugin loads in normal mode): 1/on/true = AI plays the game itself (Flash model locked, independent history, input locked after first message, 2026-08-24)",
                                       false, 0, false, 0);
            if (!CreateConVarObj(g_VarAutoPlay, &OnAutoPlayChanged)) {
                ConsoleMsg("P2DS: WARNING: cannot register p2ds_autoplay\n");
            }

            // p2ds_devmode: 开发者手动回合制开关(2026-08-29, 运行时不持久化,
            // 默认 0=关). 开启后 autoplay 的自动观察暂停——AI 回复(含动作行)
            // 显示给玩家, 输入不锁定, 等玩家发消息驱动下一轮(逐步调试用).
            g_VarDevMode = new ConVar("p2ds_devmode", "0", FCVAR_NONE,
                                      "Developer manual-turn mode (runtime only, not persisted): 1/on/true = pause autoplay auto-watch, AI reply shown to player, wait for player message each turn (2026-08-29)",
                                      false, 0, false, 0);
            if (!CreateConVarObj(g_VarDevMode, &OnDevModeChanged)) {
                ConsoleMsg("P2DS: WARNING: cannot register p2ds_devmode\n");
            }

            // p2ds_allowcmd: <<CMD:>> Windows shell 开关(第九十二轮 2026-11-18,
            // 运行时不持久化, 默认 0=关). 只有玩家自己能在控制台打开:
            // AI 发起的 p2ds_allowcmd 会被 FileAgent::DoExec 拒掉(开发者模式除外).
            g_VarAllowCmd = new ConVar("p2ds_allowcmd", "0", FCVAR_NONE,
                                       "Allow the model to run Windows shell commands via <<CMD:>> (runtime only, not persisted, default 0=off; only the player should turn this on). 1/on/true = enabled (2026-11-18)",
                                       false, 0, false, 0);
            if (!CreateConVarObj(g_VarAllowCmd, &OnAllowCmdChanged)) {
                ConsoleMsg("P2DS: WARNING: cannot register p2ds_allowcmd\n");
            }

            g_pCVar = cvar;
            // 聊天面板(CHudChat): DeepSeek 角色发言用(失败则回复只打印控制台)
            InitHudChat(cvar);

            // 运行时载入插件(已错过 LevelInit 回调)时, 关卡名会是空 => 元数据
            // level=unknown. 从 host_map ConVar 兜底获取当前地图名(2026-08-21):
            // FindCommandBase(13, 已实测) 拿真实 ConVar, m_pszString(偏移 36) 读值.
            auto find2 = VMT<FnFindCommandBase>(cvar, 13);
            void* hm = find2 ? find2(cvar, "host_map") : nullptr;
            if (hm) {
                ConVar* hmc = reinterpret_cast<ConVar*>(hm);
                if (hmc->m_pszString && hmc->m_pszString[0]) {
                    snprintf(g_CurLevelName, sizeof(g_CurLevelName), "%s", hmc->m_pszString);
                    StripBspSuffix(g_CurLevelName, sizeof(g_CurLevelName));   // 2026-08-29
                    // (2026-08-22 简洁控制台: 不再打印; 元数据里本来就有 level)
                }
            }

            // cl_paused ConVar(合作暂停第三信号, 2026-08-23): 暂停菜单打开时引擎
            // 置 1、恢复置 0, 不依赖面板重绘——静止菜单也不会过期. 与 host_map
            // 同款取法(FindCommandBase + m_pszString 偏移 36), 指针先过可读校验
            void* clp = find2 ? find2(cvar, "cl_paused") : nullptr;
            if (clp) {
                ConVar* clpc = reinterpret_cast<ConVar*>(clp);
                if (IsReadablePtr(clpc) && IsReadablePtr(clpc->m_pszString)) {
                    g_ClPausedVar = clpc;
                }
            }
        } else {
            ConsoleMsg("P2DS: WARNING: ICvar not found\n");
        }
    }

    // 9.6 鼠标滚轮钩子(对话浮层滚动)
    InstallMouseHook();

    // 9.7 游戏输入屏蔽钩子(打字时 GetButtonBits 返回 0)
    InstallInputBlock();

    // 9.8 第百二十九轮: 引擎每次换场景都会把我们卸掉再装回来(一局能看到 8 次 UI init),
    // 也就是说 Init 本身就发生在换关窗口里 —— 装完钩子先按住 1 秒, 别在这一拍开绘制括号.
    // 第百九十三轮(玩家 m02748): 除了 1 秒, 还要等 SetGameState 真的报出场景切换 —— 场景切换
    // 往往比这 1 秒晚, 按住到期后画出的那一两帧就是玩家看到的"闪一下消失"。
    // 只在地图里等场景切换: 主菜单启动时不会有切换, 等了只会白按住两秒.
    const bool reloadInLevel = g_CurLevelName[0] != 0;
    UiHoldDrawing("the plugin was (re)loaded", 1000, reloadInLevel);

    // 9.9 第百四十二轮(玩家 m01291): 欢迎页面 —— 版本串与 settings.cfg 里记下的不一样就显示一次,
    // 并立刻把新版本写回 cfg(同一进程里每张图都会再跑 Init, 但那时版本已经对上了).
    // 5 秒后自动消失; 任意键 / 鼠标键由 GameWndProc 立刻关掉(见 DrawWelcome).
    // 第百四十三轮(玩家 m01662: 清空 cfg 也没看到欢迎 UI): Init 这一刻 g_Surface 还是空的, 所以这里只排队,
    // 真正亮起来 + 把版本写回 cfg 放到 UiFrameTick 等 surface 就绪(见 P2dsUi_08_Draw.inc).
    // 第两百一十三轮: 内嵌提示词待更新时也亮一次(版本串没变也要给"立即更新"按钮)
    if (strcmp(g_WelcomeSeen, P2DS_VERSION_STR) != 0 || g_PromptUpdateNeeded) g_WelcomePending = true;

    // 9.10 第百四十二轮(玩家 m01295): 像 SAR 一样, 每次进游戏在控制台打一块欢迎信息.
    // 玩家 m01602 交代: 插件不是每次换关都重载, 所以 static 标记就能保证"一次进程只打一次".
    static bool s_WelcomeLogged = false;
    if (!s_WelcomeLogged) {
        s_WelcomeLogged = true;
        WelcomeConsoleBlock();
    }

    // 10. 诊断
    ConsoleMsg("P2DS " P2DS_VERSION_STR " | UI init: panel=%d surface=%d input=%d screensize=%d font=%u hooked=%d paint=%d\n",
               g_Panel != nullptr,
               g_Surface != nullptr,
               g_InputSystem != nullptr,
               GetScreenSize != nullptr,
               g_Font,
               hooked,
               paintHooked);
    // (2026-08-22 简洁控制台: content dir 一行已移除, 需要时看 p2ds_ui_status)

    g_UiReady = true;   // Init 完成: 此后模型切换(视觉模型)允许切换会话历史
    return hooked;
}
