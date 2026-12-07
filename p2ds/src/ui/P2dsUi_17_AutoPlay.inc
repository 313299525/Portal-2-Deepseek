
// ============================================================================
// 玩家插话(v0.6.0, 2026-11-14 用户要求): 自动游玩循环中插入一句玩家的话
// ============================================================================
// 老行为: g_AutoPlayLoop 恒真 -> ChatBusy() 恒真 -> 输入框禁用 + 回车被吞,
// 玩家看着角色卡在角落一直撞墙, 却问不出一句"你为什么这么做", 只能 Stop.
// 现在回车走 AskInterject():
//   * 空闲(没有请求在途 / 没有识图 / 抓取 / 截图在跑): 放弃本轮自动观察, 立刻发;
//   * 忙: 存进 g_InterjectBuf, 本轮落地后由 PollQueuedInterject() 发.
// 插话本身是普通的一轮提问(进历史), 前缀说明"玩家在打断你"并允许继续输出
// <<A:>> 动作行 —— 答完一两句之后自动游玩照常继续.
bool InterjectBlocked() {
    // 不能直接复用 ChatBusy(): 它在自动游玩期间恒真, 正是这里要绕开的锁
    return (g_ChatState == 1) || g_WaitingVision || g_WaitingFetch || g_SnapPendingSend ||
           g_AutoShotPending || g_ScreenshotPending;
}

bool AskInterject(const char* text) {
    if (!text || !text[0]) return false;
    if (!g_AutoPlayLoop || g_DevMode) {
        AskDeepSeek(text);   // 不在自动游玩(或开发者模式): 就是普通提问
        return true;
    }
    if (InterjectBlocked()) {
        snprintf(g_InterjectBuf, sizeof(g_InterjectBuf), "%s", text);
        ConsoleMsg("P2DS: interject: queued (busy) - will ask as soon as this round lands\n");
        // 第百九十五轮(玩家 m03362): 排队不能只在控制台说 —— 玩家在暂停菜单里
        // 打完字, 输入框一清空就像什么都没发生, 他会以为"这游戏不让我说话".
        AddChatLine(false, "[插话已排队] 这一轮还在跑, 落地后马上把你这句话问出去");
        return true;
    }
    // 放弃这一轮自动观察(本来静止 1 秒后要截图回传的): 玩家的问题优先
    g_AutoWatchPending = false;
    // 2026-11-14: 输入框只在暂停/主菜单出现, 所以玩家插话时游戏多半是暂停的.
    // 暂停期间动作不会生效(移动键被菜单吃掉, 观察计时也被冻结), 这一轮就让模型
    // 只答不动 —— 否则动作批空跑一次还白记一轮 batch, 玩家恢复游戏后照样能继续.
    char msg[5600];   // v0.6.0: 多了观察上下文
    char ctx[768];
    BuildObservationContext(ctx, sizeof(ctx), 0.0f, false);
    // v0.6.0(2026-11-14, 用户实测"插话那轮没图, 它只能拿坐标事后编理由"):
    // 插话默认附最近一张截图, 让它看着答. 图没了(被清理/没截过)就纯文字问.
    const char* shot = nullptr;
    if (g_ScreenshotLast[0] &&
        GetFileAttributesA(g_ScreenshotLast) != INVALID_FILE_ATTRIBUTES) {
        shot = g_ScreenshotLast;
    }
    if (InMenuOrPaused()) {
        snprintf(msg, sizeof(msg),
                 "%s[玩家插话] %s\n"
                 "(玩家在自动游玩过程中暂停了游戏, 就为问你这一句. 先直接回答他, "
                 "2~4 句, 说清你刚才在做什么 / 为什么这么做; 不要停掉自动游玩. "
                 "游戏现在是暂停的, 这一轮**不要输出 <<A:>> 动作行**(动作不会生效), "
                 "玩家恢复游戏后你再看图继续操作. "
                 "注意: 附带的截图是**暂停前最后一帧**(你上一轮看到的那张), 不是此刻的"
                 "实时画面 —— 暂停期间画面不会更新; 恢复游戏后以新回传的截图为准, "
                 "不要拿这张旧图当现状)",
                 ctx, text);
    } else {
        snprintf(msg, sizeof(msg),
                 "%s[玩家插话] %s\n"
                 "(玩家在自动游玩过程中打断你, 想看你怎么想. 先直接回答他, 2~4 句, "
                 "说清你刚才在做什么 / 为什么这么做; 不要停掉自动游玩. "
                 "之后要继续操作就照常单独输出 <<A:>> 动作行. "
                 "注意: 附带的截图是**上一轮动作结束时的那一帧**, 不是提问这一瞬间的"
                 "实时画面; 要判断现状就等下一轮新截图, 不要拿这张旧图当现状)",
                 ctx, text);
    }
    ConsoleMsg("P2DS: interject: asking - %s (image=%s)\n", text,
               shot ? shot : "(none)");
    AskDeepSeek(msg, shot);
    return true;
}

// 每帧(PollChat 空闲路径): 有排队插话而且不忙了 -> 立刻发出去
void PollQueuedInterject() {
    if (!g_InterjectBuf[0]) return;
    if (InterjectBlocked()) return;
    char text[4200];
    snprintf(text, sizeof(text), "%s", g_InterjectBuf);
    g_InterjectBuf[0] = 0;
    ConsoleMsg("P2DS: interject: sending queued question\n");
    AskInterject(text);
}

// (2026-08-22: p2ds_say_test 调试命令已移除——提问统一走浮层输入框, 简洁控制台)

// 清空上下文: 浮层 + 内存轮次 + 开新会话文件(旧会话文件保留为存档).
// UI 的 Clear 按钮与 p2ds_chat_clear 命令共用此入口.
// 2026-08-22 用户要求: Clear 必须"强迫停止"——按下后 AI 不得再输出任何内容:
//   1) 丢弃未决轮次(不落盘);
//   2) 硬停止进行中的网络请求(关闭 WinHTTP 请求句柄, 工作线程立即结束);
//   3) 复位聊天状态机——轮询门控直接忽略迟到的回复;
//   4) 迟到的网络终态由 PollChat 的空闲分支静默排空(否则状态机卡在终态,
//      下次 StartChatRequest 会误报"已有请求在跑").
void ClearChatContext() {
    // 2026-08-29+: autoplay 中 Clear = 同时结束自动游玩(解锁输入)——用户实测
    // "自动游玩中按 Clear 后聊天框仍锁定": ClearChatContext 只清对话, 不碰
    // g_AutoPlay/g_AutoPlayLoop, 而 ChatBusy 含 g_AutoPlayLoop, 输入框继续禁用.
    // 与 Stop 语义对齐: Clear = 退出 autoplay(恢复模型/普通历史) + 清空上下文.
    // (StopAutoPlay 内部已硬停请求并重载普通历史, 下面的 Clear 再清空一次,
    // 最终状态 = 普通模式 + 空历史 + 输入解锁, 与玩家预期一致)
    if (g_AutoPlay) {
        StopAutoPlay();
    }
    p2dshist::Clear();
    p2dshist::CancelPending();
    // 第两百零八轮: 笔记轮的四个标志一并复位, 否则"等换关压缩"的意图会挂到下一句提问上
    g_NotesRound = false;
    g_NotesLevelChange = false;
    g_NotesForce = false;
    g_NotesCovered = 0;
    p2dsnet::CancelChatRequest();
    p2dsnet::CancelVisionRequest();   // 识图(<<SEE:>>)也一并硬停(2026-08-23)
    p2dsnet::CancelFetchRequest();    // 网页抓取(<<FETCH:>>)挂起一并硬停(v0.5.0)
    p2dsvoice::Stop();                // 语音朗读一并停(v0.4.0)
    g_ChatState = 0;
    g_WaitingVision = false;
    g_WaitingSeeName[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
    g_WaitingFetch = false;
    g_WaitingFetchUrl[0] = 0;
    g_SnapPendingSend = false;   // Snap 延迟发送一并取消(2026-08-23)
    g_HideUiForShot = false;
    g_InToolLoop = false;
    g_ChatLineCount = 0;
    g_ChatDropped = 0;
    g_ChatScroll = 0;
    g_ChatInput[0] = 0;
    g_ChatCursor = 0;
    g_ChatViewFrom = 0;
    if (g_ChatEdit && IsWindow(g_ChatEdit)) {
        SetWindowTextA(g_ChatEdit, "");   // 原生输入框同步清空(2026-08-23)
    }
    g_ChatInputFocused = false;
    g_ChatWasFocused = false;
    g_ImeComposing = false;   // 清空上下文时同步复位 IME 合成状态(防陈旧段)
    g_ImeGotResult = false;
    g_ImeCompStart = 0;
    g_ImeCompLen = 0;
    g_ImeCompCache[0] = 0;
    g_ToolRoundsLeft = P2DS_AGENT_MAX_ROUNDS;
    g_InToolLoop = false;
    g_ChatManualHidden = false;      // 让空状态卡片立即可见, 作为清空反馈
    g_LastChatTick = GetTickCount64();
    ConsoleMsg("P2DS: conversation context cleared (old session archived)\n");
}

// 立即停止模型输出(2026-08-24, Stop 按钮/用户要求):
// 与 ClearChatContext 的"硬停"部分完全一致(关闭 WinHTTP 请求句柄 -> 工作线程
// 快速失败 -> 忽略迟到回复), 但**不清空**历史轮次/浮层/输入框——区别:
//   Clear = 停止 + 清空上下文;  Stop = 只停止, 保留对话继续聊.
// 工具循环/识图挂起/Snap 延迟发送一并打断; 浮层加一行 [stopped] 作为反馈
// (不写入历史: 只有 CompleteTurn 才落盘).
// 第两百零六轮: 拆出核心 —— 换关时要用同一套硬停, 但卡片上写的不能是"[stopped by user]"
// (玩家根本没按 Stop, 是关卡换了). 文案为空则只硬停, 不往卡片写东西.
void StopChatCore(const char* cardLine, const char* logLine) {
    p2dsnet::CancelChatRequest();     // 关闭对话请求句柄, 阻塞中的 WinHTTP 立即失败
    p2dsnet::CancelVisionRequest();   // 识图(<<SEE:>>)挂起一并硬停
    p2dsnet::CancelFetchRequest();    // 网页抓取(<<FETCH:>>)挂起一并硬停(v0.5.0)
    p2dsvoice::Stop();                // 语音朗读一并停(v0.4.0: Stop = 立刻闭嘴)
    p2dshist::CancelPending();        // 未决轮次不落盘
    g_ChatState = 0;                  // 轮询门控忽略迟到回复
    g_WaitingVision = false;
    g_WaitingSeeName[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
    g_WaitingFetch = false;
    g_WaitingFetchUrl[0] = 0;
    g_SnapPendingSend = false;        // Snap 延迟发送取消
    g_HideUiForShot = false;          // 截图窗口期标志复位(恢复自绘 UI)
    g_InToolLoop = false;             // 打断工具循环(不再继续追问模型)
    g_ToolRoundsLeft = P2DS_AGENT_MAX_ROUNDS;
    // 第两百零六轮: 在飞的如果是"整理笔记", 这一轮已经作废 —— 不收拾的话下一个回复
    // 会被 PollChat 当成笔记存掉(正文消失 + 窗口白丢一批).
    g_NotesRound = false;
    g_NotesLevelChange = false;
    g_NotesForce = false;      // 第两百零八轮: 这个也必须收 —— 留着的话玩家下一句提问会被当笔记轮吞掉
    g_NotesCovered = 0;
    g_LastChatTick = GetTickCount64();  // 重置渐隐计时(刚操作过卡片)
    if (cardLine && cardLine[0]) AddChatLine(false, cardLine);
    if (logLine && logLine[0]) ConsoleMsg("%s", logLine);
}

void StopChatNow() {
    StopChatCore(Tr("[stopped by user]"), "P2DS: output stopped by user\n");
}

// 开启自动游玩(2026-08-24, OnAutoPlayChanged 调用): 硬停当前输出 -> 记住原模型并
// 强制 Flash(不写 cfg, 退出时恢复) -> 清空历史 -> 切独立 conv_autoplay_* 会话 ->
// 清浮层 -> 等玩家发送第一句话(AskDeepSeek 里 g_AutoPlayLoop=true 后输入锁定).
void StartAutoPlay() {
    StopChatNow();
    g_NoAskAfterStop = false;   // 2026-08-24+: 新会话开始, 清掉停止标志残留
    snprintf(g_AutoPlayPrevModel, sizeof(g_AutoPlayPrevModel), "%s", g_Model);
    snprintf(g_Model, sizeof(g_Model), "%s", P2DS_MODEL_FLASH);   // 强制 Flash(它自带看图)
    g_Vision = true;                                              // 自动游玩必须能看屏幕
    g_AutoPlayLoop = false;              // 等玩家首句(发后锁定)
    g_AutoRound = 0;                     // HUD(v0.6.0): 新一轮自动游玩从头计数
    g_AutoHudCmds[0] = 0;
    g_AutoThinkStart = 0;
    g_StuckRounds = 0;                   // v0.6.0: 跨轮"原地未动"计数复位
    g_BatchHadMove = false;
    g_WatchStartValid = false;
    p2dshist::Clear();                   // 开启后自动清空记录(内存)
    // (2026-08-29: 不再删除磁盘上的旧 conv_autoplay_* 会话文件——用户要求
    // "每次 autoplay 历史不被读取, 但也要保存下来": 删除 = 历史直接丢失;
    // 现在由 p2dshist::Init 的 forceNew=true 跳过加载, 旧文件保留为存档)
    p2dshist::Init(g_ConvDir, false, true, true);   // 独立 conv_autoplay_* 会话(全新, 不读旧档)
    g_ChatLineCount = 0;                 // 清浮层(与 Clear 一致)
    g_ChatDropped = 0;
    g_ChatScroll = 0;
    g_ChatManualHidden = false;          // 显示空卡片提示玩家输入
    g_LastChatTick = GetTickCount64();
    ConsoleMsg("P2DS: autoplay ON (Flash locked, independent history, "
               "send first message)\n");
}

// 结束自动游玩(2026-08-24): 硬停输出 -> 退出循环 -> 恢复原模型 -> 重载普通会话
// 历史 -> 解锁输入. 玩家 Stop 按钮 / p2ds_stop 命令 / 模型 <<C:p2ds_stop>> 共用.
void StopAutoPlay() {
    StopChatNow();
    g_AutoPlayLoop = false;
    g_AutoWatchPending = false;
    g_AutoWatchHoldSeen = false;
    g_AutoShotPending = false;
    g_AutoShotVision = false;
    if (g_AutoPlayPrevModel[0]) {
        snprintf(g_Model, sizeof(g_Model), "%s", g_AutoPlayPrevModel);
    }
    g_Vision = (strcmp(g_Model, P2DS_MODEL_FLASH) == 0);
    g_AutoPlay = false;
    SwitchHistoryMode(g_Vision);   // 重载普通模式历史(autoplay 会话文件保留存档)
    g_AutoRound = 0;               // HUD(v0.6.0) 状态复位(下次开启从 0 数)
    g_AutoHudCmds[0] = 0;
    g_AutoThinkStart = 0;
    g_StuckRounds = 0;             // v0.6.0: 跨轮"原地未动"计数复位(下次从 0 数)
    g_BatchHadMove = false;
    g_WatchStartValid = false;
    ConsoleMsg("P2DS: autoplay stopped, back to normal mode\n");
}

// p2ds_stop -- 停止输出; 自动游玩模式下同时结束自动游玩(2026-08-24).
// 玩家控制台手动执行, 或模型经 <<C:p2ds_stop>> 触发(autoplay 提示词已说明).
void CmdStop(const CCommand& args) {
    if (g_AutoPlay) {
        // 2026-08-24+: 若由模型回复里的 <<C:p2ds_stop>> 触发(PollChat 正在处理
        // 该回复), 置标志跳过本回复的后续追问——StopAutoPlay 后 autoLoop=false
        // 但工具轮次 >0, 不拦会多追问一轮(玩家看到停止后 AI 又回了一条);
        // 玩家手动/控制台触发时标志残留, 由下次玩家提问清除(见 AskDeepSeek)
        g_NoAskAfterStop = true;
        StopAutoPlay();
    } else {
        StopChatNow();
    }
}

// +p2ds_voice / -p2ds_voice -- 按住说话(语音输入 ASR, v0.5.0, 2026-11-14 用户要求).
// 用法: 控制台 bind v "+p2ds_voice"; 按住 v 说话, 松开自动上传识别.
// 命令名带 p2ds_ 前缀, 与官方的 +voicerecord(游戏内语音聊天)互不影响: 官方那个
// 是跟队友说话的语音聊天, 这个是把话变成文字发给 AI, 两者可以同时绑不同的键.
void CmdVoiceStart(const CCommand& args) {
    (void)args;
    if (!g_Asr) {
        ConsoleMsg("P2DS: voice input is off (p2ds_asr 0)\n");
        AsrBoxSet(4, "voice input is off (p2ds_asr 0)");   // 屏幕上也要给个理由
        return;
    }
    if (!g_Key[0]) {
        ConsoleMsg("P2DS: no API key set (use p2ds_key), cannot record\n");
        AsrBoxSet(4, "no API key set");
        return;
    }
    if (g_AsrHotkeyDown) return;   // 按住期间引擎可能重复触发, 只认第一次
    if (p2dsasr::IsBusy()) {
        ConsoleMsg("P2DS: voice input busy (%s)\n",
                   p2dsasr::IsRecording() ? "recording" : "recognizing");
        AsrBoxSet(4, "still busy with the previous clip");
        return;
    }
    // 2026-11-14 用户要求: 玩家一开口就立刻闭嘴 —— 否则话筒会把角色自己的朗读
    // 录进去, 识别结果变成 AI 自己说的话(上一句还在念的时候按住说话就会这样)
    p2dsvoice::Stop();
    g_AsrHotkeyDown = p2dsasr::BeginCapture(g_Key, g_AsrMaxSec);
    if (g_AsrHotkeyDown) {
        // 悬浮框进入录音态: 每次新录音都清掉上一句的文本与统计
        g_AsrBoxRecStart  = GetTickCount64();
        g_AsrBoxStopTick  = 0;
        g_AsrBoxText[0]   = 0;
        g_AsrBoxAudioMs   = 0;
        g_AsrBoxLatencyMs = 0;
        AsrBoxSet(1, nullptr);
    } else {
        const char* err = p2dsasr::LastError();
        AsrBoxSet(4, (err && err[0]) ? err : "cannot start recording");
    }
}

void CmdVoiceStop(const CCommand& args) {
    (void)args;
    g_AsrHotkeyDown = false;
    if (g_AsrBoxState == 1) g_AsrBoxStopTick = GetTickCount64();   // 悬浮框: 松手时刻(算识别耗时)
    p2dsasr::EndCapture();   // 不在录音状态时是空操作
}

// ---- 自动游玩观察回环(2026-08-24) ----
// 模型输出结束后启动: 记录起始本地玩家元数据; 若 p2ds_hold(含 wait 计时占位)
// 还在跑, 等它全部结束; 之后一律要求**连续静止 P2DS_AUTO_STILL_US(1 秒)**才截图 ——
// 动作刚结束不立刻回传(玩家 m05669: 想趁这个空档插话或自己摆弄两下).
// 期间玩家(角色)移动则重置计时; 静止 1 秒 -> 自动截图(时间戳命名) -> 截图
// 完成(PollPendingScreenshot)后给 AI 发系统消息 -> AI 看图后继续操作 -> 循环,
// 直到 Stop/p2ds_stop.
// 静止判定只信**本地玩家**(BuildLocalMeta, 2026-08-24+): 合作模式下 BuildMeta
// 含远程玩家 pos, 队友一动计时就被无限重置, 自动游玩永远等不到截图(卡死).

// 观察截图失败/超时的统一通知(2026-08-24+): 把动作结果+失败原因回传 AI——
// 旧实现只清标志打日志, AI 永远等不到下一轮回传 = 静默卡死(只能玩家 Stop).
void NotifyAutoShotFailed(const char* reason) {
    if (!g_AutoPlay || !g_AutoPlayLoop) return;
    char msg[4096];
    snprintf(msg, sizeof(msg),
             "[自动游玩] 截图失败(%s). %s请重试或报告.\n",
             reason, g_WaitingToolResult);
    g_WaitingToolResult[0] = 0;
    AskDeepSeek(msg);
}

// 撞墙提示文案(2026-08-29+, 按累计次数分级, g_HoldBlockedCount 由
// AutoPlayWatchStart 每批清零): 1~2 次 = 换方向; >=3 次 = 判定卡死(角落/缝隙),
// 停止移动尝试、报告并保持静止等玩家(用户实测: AI 四向全撞墙后仍继续瞎转,
// 最终自己 p2ds_stop 退出——应改为卡住时等待玩家而不是退出)
// 2026-11-14 追加 **跨轮"一步没动"**(g_StuckRounds, 由 PollPendingScreenshot 计数):
// 它比批内计数更能说明问题 —— AI 一轮只发一个移动动作时 g_HoldBlockedCount 永远
// 只是 1, 到不了上面 x3 那条分支, 于是每轮只收到"换方向或绕行"的软提示, 它就换个
// 方向继续原地试(玩家实测: 卡角落后一直往前撞墙). 这两级判定放在最前面.
static void AppendBlockedHint(char* buf, size_t cap) {
    if (g_StuckRounds >= 4) {
        snprintf(buf, cap,
                 " [原地未动 x%d] 连续 %d 轮没动, 判定卡死. 停止移动, 输出卡住报告"
                 "并静止等待玩家指示(不要 p2ds_stop)",
                 g_StuckRounds, g_StuckRounds);
        return;
    }
    if (g_StuckRounds >= 2) {
        // v0.6.0(2026-11-14, 玩家实测"提示写了它也不听, 照样对同一面墙按 W"): 提示之外
        // 补一句"插件会强制改写"——让它在规划阶段就别再浪费一轮重复撞墙.
        snprintf(buf, cap,
                 " [原地未动 x%d] 连续 %d 轮坐标没变. 这一批若再发移动动作, 插件会"
                 "改成 后退900ms + 左转90度 + 前进700ms; 先按关卡描述想清楚被什么挡住"
                 "(目标在结构内部就绕到入口). 退后也没位移 = 完全卡住, 报告并等玩家",
                 g_StuckRounds, g_StuckRounds);
        return;
    }
    if (g_HoldBlockedCount <= 0) return;
    if (g_HoldBlockedCount >= 3) {
        snprintf(buf, cap,
                 " [撞墙提示 x%d] 多次被挡, 已判定卡死(角落/缝隙)——停止一切移动尝试, "
                 "输出卡住报告并保持静止等待玩家指示(不要 p2ds_stop 退出)",
                 g_HoldBlockedCount);
    } else {
        snprintf(buf, cap,
                 " [撞墙提示] 移动被挡(位移不足), 立即换方向或绕行, "
                 "不要继续向该方向前进");
    }
}

void AutoPlayWatchStart() {
    // 2026-08-29: 开发者模式暂停自动观察(手动回合制)——调用方已过滤, 这里
    // 再挡一道防止未来新调用点漏判
    if (g_DevMode) return;
    g_HoldBlockedCmd[0] = 0;      // 2026-08-29+: 新一批动作开始, 清撞墙提示
    g_HoldBlockedCount = 0;       // 同上: 撞墙计数清零(每批重新计)
    // v0.6.0(2026-11-14): 记下本批起点坐标 —— 截图时算水平位移, 判"这一轮到底有没有
    // 走". 注意 g_BatchHadMove 不能在这里清: 调用点在 ProcessAutoPlayActions 之后,
    // 会把刚置上的真值擦掉(由 PollPendingScreenshot 用完再清).
    g_WatchStartValid = p2dmeta::GetLocalPos(&g_WatchStartX, &g_WatchStartY, &g_WatchStartZ);
    g_AutoWatchPending = true;
    g_AutoWatchUs = NowQpcUs();
    g_AutoWatchWarned = false;
    g_AutoWatchHoldSeen = (g_HoldCount > 0);
    p2dmeta::BuildLocalMeta(g_AutoWatchMeta, sizeof(g_AutoWatchMeta));
}

void AutoPlayShot() {
    g_AutoWatchPending = false;
    g_AutoShotPending = true;
    if (!RequestScreenshot(nullptr)) {
        g_AutoShotPending = false;
        ConsoleMsg("P2DS: autoplay: screenshot request failed\n");
        NotifyAutoShotFailed("请求被拒, 可能上一张截图还在写");   // 2026-08-24+
    } else {
        // 2026-08-24: 截图窗口期隐藏自绘 UI(聊天卡片等), 防截进画面——
        // 视觉模型才能看清场景; PollPendingScreenshot 完成/失败时自动恢复
        g_HideUiForShot = true;
    }
}

void PollAutoPlayWatch() {
    // 第百九十五轮: 请求在飞(玩家手动插话/上一轮还没回)时不观察 —— 否则回过神就
    // 立刻补一张截图、再发一轮, 正好撞上"a chat request is already running".
    if (!g_AutoPlayLoop || g_DevMode || !g_AutoWatchPending || g_AutoShotPending) return;
    // 第百九十八轮修: 这里原来写的是 g_ChatState != 0 —— 但 UI 侧这个变量在一轮成功后
    // 会**停在 2**(PollChat :695 把终态抄进 UI 变量, 只有 Clear/Stop/切模式才清 0),
    // 于是观察被永久挡住: 静止多久都不截图, 自动游玩第一轮后就不动了.
    // 真正要挡的是"请求/识图/抓取/截图还在飞", 用与插话同一套判据.
    // 第百九十八轮: 挡住也要能查 —— 15 秒还挡着就打一行(每 15 s 最多一行),
    // 否则"静止不截图"在控制台完全没有线索(本轮的回归就是这么查出来的).
    static DWORD blockedSince = 0;
    if (InterjectBlocked()) {
        const DWORD t = GetTickCount();
        if (blockedSince == 0) {
            blockedSince = t;
        } else if (t - blockedSince > 15000) {
            const DWORD waited = t - blockedSince;
            blockedSince = t;
            ConsoleMsg("P2DS: autoplay: watching blocked %.0f s - chat=%d vision=%d fetch=%d shot=%d screenshot=%d\n",
                       waited / 1000.0, static_cast<int>(g_ChatState),
                       static_cast<int>(g_WaitingVision), static_cast<int>(g_WaitingFetch),
                       static_cast<int>(g_AutoShotPending), static_cast<int>(g_ScreenshotPending));
        }
        return;
    }
    blockedSince = 0;
    // BuildMeta 有诊断节流日志(每 10 次打一行), 观察期间降低检查频率防刷屏
    static long long lastCheckUs = 0;
    long long now = NowQpcUs();
    if (now - lastCheckUs < 200000) return;
    lastCheckUs = now;
    // 2026-08-24+: 单人关卡暂停时**冻结观察计时**(墙钟不累计)——否则暂停菜单
    // 打开期间墙钟照走, 自动截图会把暂停菜单截进画面(视觉模型分析一堆
    // 无关 UI); 恢复后重新计满 1 秒. 合作关卡 simulating 恒 false(12.7-17
    // 教训, 不可信), 用地图名前缀区分——合作菜单(选项悬浮)打开时游戏仍在
    // 模拟, 保持墙钟计时(截图截到悬浮菜单由画面描述自行消化, 可接受).
    bool coopLevel = (g_CurLevelName[0] == 'm' && g_CurLevelName[1] == 'p' &&
                      g_CurLevelName[2] == '_');
    if (g_InLevel && !g_Simulating && !coopLevel) {
        g_AutoWatchUs = now;   // 暂停: 计时基准刷新, 恢复后重新计 1 秒
        return;
    }
    // 第百九十五轮(玩家 m03234: 「卡在 watching 不动」其实是自己一直在走): 20 秒还等不到
    // 1 秒静止就明说一次, 别让 HUD 的 watching 看起来像卡死. 每轮观察只提示一次.
    if (!g_AutoWatchWarned && now - g_AutoWatchUs > 20000000) {
        g_AutoWatchWarned = true;
        ConsoleMsg("P2DS: autoplay: watching for over 20 s - the 1 s stillness never completed "
                   "(the character keeps moving, an action is still running, or the game window lost focus). "
                   "p2ds_stop leaves autoplay, p2ds_devmode 1 switches to manual turns.\n");
    }
    if (g_HoldCount > 0) {
        g_AutoWatchHoldSeen = true;   // hold(含 wait 计时占位)还在跑: 等全部结束
        return;
    }
    if (g_AutoWatchHoldSeen) {
        // 第两百零五轮(玩家 m05669「动作结束后也不要立即截图」): 动作刚结束先不起截图,
        // 而是把静止计时和 meta 基准重新起一次 —— 之后照常要连续静止 P2DS_AUTO_STILL_US,
        // 这段时间玩家可以插话或自己动两下(一动就会重置, 不会在半路把画面截走).
        g_AutoWatchHoldSeen = false;
        g_AutoWatchUs = NowQpcUs();
        p2dmeta::BuildLocalMeta(g_AutoWatchMeta, sizeof(g_AutoWatchMeta));
        return;
    }
    char meta[512];
    // 2026-08-24+: 静止判定用本地玩家 meta(BuildLocalMeta)而非 BuildMeta——
    // 见观察回环注释(合作模式队友移动不重置计时)
    p2dmeta::BuildLocalMeta(meta, sizeof(meta));
    if (strcmp(meta, g_AutoWatchMeta) != 0) {
        // 2026-08-24: 玩家(角色)在动 = 通常是 AI 动作正在生效——**重置静止计时**
        // 而不是取消观察(autoplay 中玩家输入被锁, 动的只可能是 AI 的动作;
        // 取消会导致动作挂起轮永远等不到截图追问而卡死)
        snprintf(g_AutoWatchMeta, sizeof(g_AutoWatchMeta), "%s", meta);
        g_AutoWatchUs = NowQpcUs();
        return;
    }
    if (NowQpcUs() - g_AutoWatchUs >= P2DS_AUTO_STILL_US) {
        AutoPlayShot();               // 连续静止 1 秒 -> 截图
    }
}

// 第两百零六轮(玩家 m05907): 换关的收尾. 玩家原话:「如果切换关卡时 上个AI的话要强制停止
// 有几次AI进电梯跨下一个关卡 结果还在思考上一关 结果执行了指令导致初始位置偏移」.
// 两件事必须一起做: ① 上一关在飞的请求(以及排队中的插话)整体作废 —— 它的动作在新关卡里
//   一步都不许执行; ② 换关后强制压一次记忆, 只留跨关仍然成立的关键信息(提示词在
//   BuildNotesAsk 的 g_NotesLevelChange 分支).
// 触发: SceneOnLevelInit() 只置 g_LevelSwitchPending, 由 PollChat 每帧开头调这里消费 ——
// LevelInit 跑在引擎调用栈里, 当场不碰对话状态与堆.
bool HandleLevelSwitch() {
    if (!g_LevelSwitchPending) return false;
    g_LevelSwitchPending = false;
    if (!g_AutoPlay) return false;    // 普通对话换关照旧(玩家只要求改 autoplay)
    const bool wasBusy = ChatSending() || g_ChatState != 0 || g_InToolLoop;
    if (wasBusy) {
        ConsoleMsg("P2DS: level change: dropping the previous level request (chat=%d tool=%d)\n",
                   static_cast<int>(g_ChatState), static_cast<int>(g_InToolLoop));
        StopChatCore("[关卡切换] 上一关的请求已作废, 它算出来的动作不会执行",
                     "P2DS: level change: previous level request dropped, queued reply ignored\n");
    }
    // 上一关的观察/回合状态一律作废(清单同 StopAutoPlay)
    g_AutoWatchPending = false;
    g_AutoWatchHoldSeen = false;
    g_AutoShotPending = false;
    g_AutoShotVision = false;
    g_WatchStartValid = false;
    g_AutoThinkStart = 0;
    g_StuckRounds = 0;
    g_BatchHadMove = false;
    g_AutoRound = 0;
    g_AutoHudCmds[0] = 0;
    g_InterjectBuf[0] = 0;            // 排队中的插话说的是上一关, 不能到新关卡再发出去
    if (g_DevMode) return true;       // 开发者模式是手动回合制, 别偷偷发压缩请求
    if (!g_AutoPlayLoop) return true;  // 还没开始玩(等玩家首句): 没有在飞的东西要收拾
    if (p2dshist::TurnCount() <= 0) {
        if (!g_DevMode) AutoPlayWatchStart();   // 没有历史可压: 直接重新观察新关卡
        return true;
    }
    // 换关压缩: 一轮笔记轮盖住整个窗口(提示词见 BuildNotesAsk), 落地后 PollChat 会
    // 照常 AutoPlayWatchStart() 接上自动观察, 这里不用再管之后的观察.
    g_NotesLevelChange = true;
    g_NotesForce = true;              // AskDeepSeek 的 notesRound 靠它进笔记分支
    ConsoleMsg("P2DS: level switch: compressing all %d turns of the previous level\n",
               p2dshist::TurnCount());
    AddChatLine(false, "[关卡切换] 正在把上一关的记忆压成一小段…");
    // 请求不在这里发: 同一帧里刚 CancelChatRequest 时 p2dsnet 的 g_ChatState 还是 1,
    // 立刻 StartChatRequest 会撞 "a chat request is already running". 交给 PollChat 的空闲
    // 门控(PollChatState 把终态复位之后再发), 下一帧就开始, 玩家感觉不到.
    return true;
}

// 看图/纯文本模式切换(2026-08-23 用户要求; 2026-11-14 起由模型决定):
// Flash(能看图)的对话独立成文件(conversations\conv_vision_*.txt), Pro 用 conv_*;
// 切换模式 = 切换读取/写入不同的历史文件.
// 流程: 硬停进行中的请求(防写进错误模式的文件) -> 清浮层 -> 重载新模式最新会话.
void SwitchHistoryMode(bool vision) {
    if (g_ChatState == 1) {          // 请求进行中: 与 Clear 同款硬停(不落盘)
        p2dsnet::CancelChatRequest();
        g_ChatState = 0;
    }
    p2dsnet::CancelVisionRequest();  // 挂起的识图请求一并硬停(2026-08-23)
    p2dsnet::CancelFetchRequest();   // 挂起的网页抓取一并硬停(v0.5.0)
    p2dsvoice::Stop();               // 切模式 = 换一份对话, 上一句朗读立刻停(2026-11-14)
    g_WaitingVision = false;
    g_WaitingSeeName[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
    g_WaitingFetch = false;
    g_WaitingFetchUrl[0] = 0;
    g_SnapPendingSend = false;   // Snap 延迟发送一并取消(2026-08-23)
    g_HideUiForShot = false;
    p2dshist::CancelPending();
    g_InToolLoop = false;
    g_ToolRoundsLeft = P2DS_AGENT_MAX_ROUNDS;
    g_ChatLineCount = 0;
    g_ChatDropped = 0;
    g_ChatScroll = 0;
    g_ChatInput[0] = 0;
    g_ChatCursor = 0;
    g_ChatViewFrom = 0;
    g_ChatInputFocused = false;
    g_ChatWasFocused = false;
    if (g_ChatEdit && IsWindow(g_ChatEdit)) SetWindowTextA(g_ChatEdit, "");
    g_ChatManualHidden = false;
    g_LastChatTick = GetTickCount64();

    p2dshist::Init(g_ConvDir, vision);   // 载入该模式最新会话(内部打印 loaded 行)
    for (int i = 0; i < p2dshist::TurnCount(); ++i) {
        const p2dshist::Turn* t = p2dshist::GetTurn(i);
        AddChatLine(true, t->user);
        AddChatLine(false, t->assistant);
    }
    ConsoleMsg("P2DS: switched to %s history (%d turns, session: %s)\n",
               vision ? "flash (vision)" : "pro (text only)",
               p2dshist::TurnCount(),
               p2dshist::SessionFile()[0] ? p2dshist::SessionFile() : "(none)");
}

void CmdChatClear(const CCommand& args) {
    ClearChatContext();
}

// 读取记忆: 打印当前上下文里的全部历史轮次(时间/关卡/发言/回复, 各截取前若干字符)
void CmdHistory(const CCommand& args) {
    int n = p2dshist::TurnCount();
    ConsoleMsg("P2DS: conversation memory (%d turns, session: %s)\n",
               n, p2dshist::SessionFile()[0] ? p2dshist::SessionFile() : "(none)");
    for (int i = 0; i < n; ++i) {
        const p2dshist::Turn* t = p2dshist::GetTurn(i);
        char u[161];
        char a[321];
        snprintf(u, sizeof(u), "%.160s", t->user);
        snprintf(a, sizeof(a), "%.320s", t->assistant);
        for (char* p = u; *p; ++p) if (*p < 32) *p = ' ';   // 换行换空格, 控制台排版
        for (char* p = a; *p; ++p) if (*p < 32) *p = ' ';
        ConsoleMsg("  [%d] %s | level=%s\n    you:      %s\n    DeepSeek: %s\n",
                   i + 1, t->time, t->level, u, a);
    }
    if (n == 0) {
        ConsoleMsg("  (empty - no conversation memory yet)\n");
    }
}
