void DrawAutoHud() {
    if (!g_AutoHud || !g_AutoPlay || !g_AutoPlayLoop) return;
    if (g_HideUiForShot || !g_ChatFont || !g_Surface) return;

    const ULONGLONG now = GetTickCount64();
    int tall = GetFontTall ? GetFontTall(g_Surface, g_ChatFont) : 0;
    if (tall <= 0) tall = 16;
    const int lineH  = tall + S(4.0f);
    const int pad    = S(9.0f);              // 2026-11-14: 12 -> 9(用户反馈整条偏大)
    const int margin = S(24.0f);
    const int barW   = S(4.0f);              // 左侧状态色竖条宽度

    // ---- 阶段: 玩家最想知道的就这一件事 ----
    char phase[128] = {0};
    Color bar = Color{170, 180, 205, 255};
    if (g_DevMode) {
        snprintf(phase, sizeof(phase), "waiting for you (dev mode)");
    } else if (g_ChatState == 1 && g_AutoThinkStart) {
        const double sec = (now > g_AutoThinkStart)
                         ? static_cast<double>(now - g_AutoThinkStart) / 1000.0 : 0.0;
        snprintf(phase, sizeof(phase), "thinking %.1fs", sec);
        bar = Color{150, 190, 255, 255};
    } else if (g_HoldCount > 0) {
        snprintf(phase, sizeof(phase), "acting (%d keys held)", g_HoldCount);
        bar = Color{150, 240, 170, 255};
    } else if (g_ScreenshotPending) {
        snprintf(phase, sizeof(phase), "capturing screen");
        bar = Color{255, 220, 140, 255};
    } else if (g_AutoWatchPending) {
        snprintf(phase, sizeof(phase), "watching (shoots when still 1.5s)");
        bar = Color{255, 220, 140, 255};
    } else {
        snprintf(phase, sizeof(phase), "idle");
    }

    char title[192];
    snprintf(title, sizeof(title), "AUTO PLAY   batch %d   |   %s", g_AutoRound, phase);
    // 2026-11-14(用户反馈: 卡在角落一直撞墙): 撞墙次数直接显示在标题上, 屏幕上就能
    // 看出它是不是正在死磕同一面墙; 计数器每批动作开始时清零(见 AutoPlayWatchStart)
    if (g_HoldBlockedCount > 0) {
        const size_t tUsed = strlen(title);
        if (tUsed + 16 < sizeof(title)) {
            snprintf(title + tUsed, sizeof(title) - tUsed, "   blocked %d", g_HoldBlockedCount);
        }
    }

    // ---- 宽度按内容自适应(2026-11-14 用户反馈: 固定 720 太宽, 会压到左上角聊天卡片) ----
    // 上限 620: 宽屏居中后左右各留出一大块, 不再和 margin 24 起的聊天卡片重叠;
    // 内容更短时继续收窄, 只包住文字(加左竖条与两侧内边距).
    char act[320] = {0};
    if (g_AutoHudCmds[0]) {
        snprintf(act, sizeof(act), "last actions: %s", g_AutoHudCmds);
    }
    const int actW = act[0] ? TextWidthFont(act, tall) : 0;
    int need = TextWidthFont(title, tall);
    if (need < actW) need = actW;
    const int maxBoxW = S(620.0f);
    int boxW = need + pad * 2 + barW;
    if (boxW > maxBoxW) boxW = maxBoxW;
    const int scrMaxW = g_ScrW - margin * 2;
    if (boxW > scrMaxW) boxW = scrMaxW;
    if (boxW < S(240.0f)) return;            // 窗口太小就别糊成一团
    // 居中, 但绝不压到左上角的聊天卡片(autoplay 循环里卡片常显): 起点至少让到卡片右侧.
    int x0 = (g_ScrW - boxW) / 2;
    const int chatRight = margin + S(P2DS_CHAT_WIDTH) + S(10.0f);
    if (x0 < chatRight) x0 = chatRight;
    const int maxRight = g_ScrW - margin;
    if (x0 + boxW > maxRight) boxW = maxRight - x0;   // 右侧放不下就把宽度收回来
    if (boxW < S(240.0f)) return;
    const int textW = boxW - pad * 2 - barW;
    // ---- 最近一批动作(ASCII): 超出宽度就截断加 ... ----
    if (act[0] && actW > textW) {
        size_t cut = strlen(act);
        while (cut > 12) {
            char probe[320];
            snprintf(probe, sizeof(probe), "%.*s...", static_cast<int>(cut - 3), act);
            if (TextWidthFont(probe, tall) <= textW) {
                snprintf(act, sizeof(act), "%s", probe);
                break;
            }
            cut -= 6;
        }
    }
    // 标题自己也超宽(阶段文案很长)时同样截断, 不让文字画出框外
    if (TextWidthFont(title, tall) > textW) {
        size_t cut = strlen(title);
        while (cut > 8) {
            char probe[192];
            snprintf(probe, sizeof(probe), "%.*s...", static_cast<int>(cut - 3), title);
            if (TextWidthFont(probe, tall) <= textW) {
                snprintf(title, sizeof(title), "%s", probe);
                break;
            }
            cut -= 4;
        }
    }

    // ---- 顶部居中贴块 ----
    const int rows = act[0] ? 2 : 1;
    const int boxH = rows * lineH + pad * 2;
    const int y0 = margin;
    DrawRect(x0, y0, x0 + boxW, y0 + boxH, UiWithAlpha(g_Pal.hudBg, 210));
    DrawRect(x0, y0, x0 + barW, y0 + boxH, bar);
    DrawRect(x0, y0, x0 + boxW, y0 + S(2.0f), g_Pal.accent);
    DrawRect(x0, y0 + boxH - S(2.0f), x0 + boxW, y0 + boxH, g_Pal.accent);
    // 2026-11-14(用户反馈: 右侧没封边, 看着像个往右敞开的色块): 补右边框.
    // 左侧本来就是状态色竖条(barW), 现在上下两条 + 右侧这条同色同宽, 四边才算闭合;
    // 文字右沿留 pad 空当, 不会顶到这条线上.
    DrawRect(x0 + boxW - S(2.0f), y0, x0 + boxW, y0 + boxH, g_Pal.accent);
    DrawTextWith(g_ChatFont, x0 + pad + barW, y0 + pad, bar, title);
    if (act[0]) {
        DrawTextWith(g_ChatFont, x0 + pad + barW, y0 + pad + lineH, Color{170, 180, 205, 255}, act);
    }
}

// ---- 普通模式"它正在干活"状态条(第九十一轮, 用户要求) ----
// 外观复用上面 DrawAutoHud 那一套(顶部居中贴块 / 左侧状态色竖条 / 同配色),
// 但只保留真正在等 AI 的三个阶段: thinking / reading image / fetching page.
// 自动游玩时整条让位给 DrawAutoHud(那里还有批次和最近动作), 不叠两条.
// 思考起点用共用变量 g_AutoThinkStart(发送时刻, 见 P2dsUi_16_ChatFlow.inc);
// 识图与抓网页没有起点变量, 用"本函数第一次看到该状态"当起点——仅用于显示,
// 差一帧无所谓, 也不必在每个置位点加赋值.
void DrawBusyHud() {
    if (g_AutoPlay && g_AutoPlayLoop) return;
    if (g_HideUiForShot || !g_ChatFont || !g_Surface) return;

    static ULONGLONG s_Vision0 = 0;
    static ULONGLONG s_Fetch0  = 0;
    const ULONGLONG now = GetTickCount64();
    if (!g_WaitingVision) s_Vision0 = 0;
    if (!g_WaitingFetch)  s_Fetch0  = 0;

    char phase[96] = {0};
    Color bar = Color{150, 190, 255, 255};          // 思考: 蓝(同 autoplay)
    if (g_ChatState == 1) {
        if (!g_AutoThinkStart) return;
        const double sec = (now > g_AutoThinkStart)
                         ? static_cast<double>(now - g_AutoThinkStart) / 1000.0 : 0.0;
        // 联网开着时服务端自己检索/读页(响应里的 usage.server_tool_use), 插件看不到
        // 那些步骤, 只能在这条上标一句——否则 8 秒的搜索等待看着像卡死(第九十一轮)
        snprintf(phase, sizeof(phase), g_Search ? "thinking %.1fs  (web search)"
                                                : "thinking %.1fs", sec);
    } else if (g_WaitingVision) {
        if (!s_Vision0) s_Vision0 = now;
        snprintf(phase, sizeof(phase), "reading image %.1fs",
                 static_cast<double>(now - s_Vision0) / 1000.0);
        bar = Color{255, 220, 140, 255};            // 挂起: 琥珀(同 autoplay 的 capturing)
    } else if (g_WaitingFetch) {
        if (!s_Fetch0) s_Fetch0 = now;
        snprintf(phase, sizeof(phase), "fetching page %.1fs",
                 static_cast<double>(now - s_Fetch0) / 1000.0);
        bar = Color{255, 220, 140, 255};
    } else {
        return;
    }

    char title[160];
    snprintf(title, sizeof(title), "DeepSeek  %s", phase);

    int tall = GetFontTall ? GetFontTall(g_Surface, g_ChatFont) : 0;
    if (tall <= 0) tall = 16;
    const int lineH  = tall + S(4.0f);
    const int pad    = S(9.0f);
    const int margin = S(24.0f);
    const int barW   = S(4.0f);

    int boxW = TextWidthFont(title, tall) + pad * 2 + barW;
    const int scrMaxW = g_ScrW - margin * 2;
    if (boxW > scrMaxW) boxW = scrMaxW;
    if (boxW < S(160.0f)) return;
    int x0 = (g_ScrW - boxW) / 2;
    // 和 autoplay 那条一样避开左上角聊天卡片: 起点至少让到卡片右侧
    const int chatRight = margin + S(P2DS_CHAT_WIDTH) + S(10.0f);
    if (x0 < chatRight) x0 = chatRight;
    const int maxRight = g_ScrW - margin;
    if (x0 + boxW > maxRight) boxW = maxRight - x0;
    if (boxW < S(160.0f)) return;
    // 暂停时聊天卡片被下移到 148(避开选项卡横幅), 状态条跟着下移, 否则会压在横幅上
    const int y0 = IsPauseActive() ? S(148.0f) : margin;
    const int boxH = lineH + pad * 2;

    DrawRect(x0, y0, x0 + boxW, y0 + boxH, UiWithAlpha(g_Pal.hudBg, 210));
    DrawRect(x0, y0, x0 + barW, y0 + boxH, bar);
    DrawRect(x0, y0, x0 + boxW, y0 + S(2.0f), g_Pal.accent);
    DrawRect(x0, y0 + boxH - S(2.0f), x0 + boxW, y0 + boxH, g_Pal.accent);
    DrawRect(x0 + boxW - S(2.0f), y0, x0 + boxW, y0 + boxH, g_Pal.accent);
    DrawTextWith(g_ChatFont, x0 + pad + barW, y0 + pad, bar, title);
}

// 语音输入悬浮框的状态推进: 每帧一次, 挂在 PollChat 里(PollAsrResult 之后).
// 成功路径由 PollAsrResult 直接置状态 3; 这里只负责"录音停了 / 失败 / 消失".
void PollAsrBox() {
    if (g_AsrBoxState == 0) return;
    const ULONGLONG now = GetTickCount64();

    if (g_AsrBoxState == 1) {
        // 录音已经停了: 正常松手, 或者到了 p2ds_asr_max_sec 上限被自动收尾
        if (!p2dsasr::IsRecording()) {
            if (g_AsrBoxStopTick == 0 || g_AsrBoxStopTick < g_AsrBoxRecStart) {
                g_AsrBoxStopTick = now;
            }
            g_AsrBoxState = 2;
        }
        return;
    }

    if (g_AsrBoxState == 2) {
        if (p2dsasr::IsBusy()) {
            // 兜底: 网络卡死时最多等 45 秒(音频本身就 ≤120 秒, 上传一般 1-3 秒)
            if (g_AsrBoxStopTick && now - g_AsrBoxStopTick > 45000) {
                AsrBoxSet(4, "upload timed out");
            }
            return;
        }
        // 工作线程已结束却还没被 PollAsrResult 接管 => 这次没识别出东西(失败)
        const char* err = p2dsasr::LastError();
        AsrBoxSet(4, (err && err[0]) ? err : "no speech recognized");
        return;
    }

    // 状态 3/4: 到点自动消失
    if (g_AsrBoxUntil && now >= g_AsrBoxUntil) {
        g_AsrBoxState = 0;
    }
}

void DrawChatOverlayInner() {
    // 第百四十三轮: 卡片矩形也跟着清零 —— 没画出来(手动隐藏/彻底淡出)的一帧不该留着一个能拖的旧位置
    g_ChatCardX0 = g_ChatCardY0 = g_ChatCardX1 = g_ChatCardY1 = 0;
    g_ChatScrollBarOn = false;   // 同上: 卡片没画出来就没有滚动条可拖
    g_ClearBtnX0 = g_ClearBtnY0 = g_ClearBtnX1 = g_ClearBtnY1 = 0;
    g_StopBtnX0 = g_StopBtnY0 = g_StopBtnX1 = g_StopBtnY1 = 0;
    g_ShotBtnX0 = g_ShotBtnY0 = g_ShotBtnX1 = g_ShotBtnY1 = 0;
    if (g_HideUiForShot) return;   // 截图窗口期: 不画聊天卡片/输入框(2026-08-23)
    // 2026-08-24: autoplay 工作循环(g_AutoPlayLoop)中**强制常显**——忽略手动隐藏,
    // 玩家可全程观察 AI 的动作过程(需求: 进入工作状态后聊天面板一直显示)
    if (!g_ChatFont || (g_ChatManualHidden && !(g_AutoPlay && g_AutoPlayLoop))) return;

    // 先算几何(悬停判定与渐隐冻结都需要卡片/输入框矩形)
    int tall = GetFontTall ? GetFontTall(g_Surface, g_ChatFont) : 16;
    if (tall <= 0) tall = 16;
    int lineH = tall + S(8.0f);
    int pad = S(10.0f);
    int margin = S(24.0f);
    // 暂停时收窄卡片(避开暂停菜单左侧边缘), 其余状态固定宽(2026-08-29: 520->640, 暂停 480->600)
    bool pausedNow = IsPauseActive();
    int cardW = pausedNow ? S(600.0f) : S(P2DS_CHAT_WIDTH);
    if (cardW > g_ScrW - margin * 2) cardW = g_ScrW - margin * 2;
    if (cardW <= 0) return;

    int maxLines = (g_ScrH - 2 * margin) / lineH - 1;
    if (maxLines < 1) return;
    int visibleLines = maxLines;
    if (visibleLines > P2DS_CHAT_FIXED_ROWS) visibleLines = P2DS_CHAT_FIXED_ROWS;
    int cardH = visibleLines * lineH + 2 * pad;
    // 第百四十三轮第二批(玩家 m01716): 卡片可拖 —— 默认左上角 + g_ChatShift*; 拖过之后暂停不再额外下移.
    const int baseX = margin;
    const int baseY = ((pausedNow && g_ChatShiftX == 0 && g_ChatShiftY == 0) ? S(148.0f) : margin);
    int x0 = baseX + g_ChatShiftX;
    int y0 = baseY + g_ChatShiftY;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x0 + cardW > g_ScrW) x0 = g_ScrW - cardW;
    if (y0 + cardH > g_ScrH) y0 = g_ScrH - cardH;

    // 悬停判定区域: 卡片 + 输入框(输入框仅菜单场景/暂停显示)
    bool inputShown = InMenuOrPaused();
    int hovIx0 = x0 + pad, hovIx1 = x0 + cardW - pad;
    int hovIy0 = y0 + cardH + S(6.0f);
    int hovIy1 = hovIy0 + tall + S(12.0f);
    bool hoverOnCard  = InRect(g_MouseX, g_MouseY, x0, y0, x0 + cardW, y0 + cardH);
    bool hoverOnInput = inputShown &&
                        InRect(g_MouseX, g_MouseY, hovIx0, hovIy0, hovIx1, hovIy1);

    ULONGLONG now = GetTickCount64();
    // 取消输入聚焦的瞬间重置停留计时(否则计时早已超时, 一失焦就立刻消失)
    if (g_ChatWasFocused && !g_ChatInputFocused) {
        g_LastChatTick = now;
    }
    g_ChatWasFocused = g_ChatInputFocused;

    // 渐隐: 最后一条消息后 P2DS_CHAT_FADE_AFTER 开始, P2DS_CHAT_FADE_MS 内淡出;
    // 输入框聚焦(打字中)或鼠标悬停在卡片/输入框上时冻结渐隐;
    // 完全消失后悬停不复活(只有 C 按钮能再显示).
    // autoplay 循环中冻结渐隐(2026-08-24): 面板全程显示
    ULONGLONG age = (g_AutoPlay && g_AutoPlayLoop)
        ? 0
        : (g_ChatInputFocused ? 0 : (now - g_LastChatTick));
    if (age > P2DS_CHAT_FADE_AFTER + P2DS_CHAT_FADE_MS) return;
    if (hoverOnCard || hoverOnInput) {
        g_LastChatTick = now;   // 悬停冻结渐隐
        age = 0;
    }
    int alpha = 255;
    if (age > P2DS_CHAT_FADE_AFTER) {
        ULONGLONG fade = age - P2DS_CHAT_FADE_AFTER;
        if (fade >= P2DS_CHAT_FADE_MS) return;
        alpha = 255 - (int)(255 * fade / P2DS_CHAT_FADE_MS);
    }

    // 名字前缀宽度(两条目共用同一前缀宽; 引擎真实度量)
    int nameW = 0;
    {
        char nameBuf[32];
        CopyText("DeepSeek: ", nameBuf, sizeof(nameBuf));
        for (const char* p = nameBuf; *p; ) {
            float cw = CharWRealF(nameBuf, p);
            nameW += (cw > 0) ? static_cast<int>(cw + 0.5f) : CharW(p, tall);
            p += Utf8CharBytes((unsigned char)*p);
        }
    }
    // 第百四十三轮第三批: 右边常留 12 px 给滚动条 —— 否则滚动条出现/消失会让每行重新折行,
    // 行数(flatCount)跟着跳, 滚动位置也跟着抖.
    int textW = cardW - 2 * pad - nameW - S(12.0f);
    if (textW < tall * 4) return;

    bool empty = (g_ChatLineCount <= 0);

    // 把每条消息按 textW 折行, 展平成"行"列表; 滚动以行为单位(长消息也能完整翻看)
    // 第百零七轮: 结果缓存起来 —— 这段每帧对每条消息逐字符问引擎要宽度(单条上限 4 KB x 10 条),
    // 稳定状态下(没有新消息、卡片宽度/字号没变)算出来的一模一样, 白烧 CPU.
    // 用内容哈希判活: 只读内存, 比一次引擎度量便宜三个数量级.
    struct FlatLine {
        int entry;   // 条目索引
        int line;    // 条目内的行号(0 起)
        int off;     // 该行在 entry.text 里的起始字节(第百零七轮: 省掉 GetWrappedLine 的二次折行)
        int len;     // 该行的字节长度
    };
    static FlatLine s_Flat[P2DS_CHAT_MAX_LINES * P2DS_CHAT_ENTRY_MAXLINES];
    static int      s_FlatCount  = 0;
    static unsigned s_FlatHash   = 0;
    static bool     s_FlatValid  = false;
    static int      s_FlatTextW  = -1;
    static int      s_FlatTall   = -1;

    // 判活用"条数 + 每条长度 + 每条前 32 字节"(FNV-1a): 对话内容只会整条新增或整体清空,
    // 长度和前 32 字节全撞上的改写实际上不存在; 代价是每帧几十次异或, 不是几十 KB 扫一遍.
    unsigned foldHash = 2166136261u;
    for (int i = 0; i < g_ChatLineCount; ++i) {
        const char* const t = g_ChatLines[i].text;
        const int len = static_cast<int>(strlen(t));
        foldHash = (foldHash ^ static_cast<unsigned>(len)) * 16777619u;
        const int head = (len < 32) ? len : 32;
        for (int k = 0; k < head; ++k) foldHash = (foldHash ^ (unsigned char)t[k]) * 16777619u;
        foldHash = (foldHash ^ (unsigned)(g_ChatLines[i].fromUser ? 1 : 0)) * 16777619u;
    }
    if (!s_FlatValid || foldHash != s_FlatHash || textW != s_FlatTextW || tall != s_FlatTall) {
        s_FlatCount = 0;
        for (int i = 0; i < g_ChatLineCount; ++i) {
            const char* p = g_ChatLines[i].text;
            int lineIdx = 0;
            while (*p && lineIdx < P2DS_CHAT_ENTRY_MAXLINES &&
                   s_FlatCount < static_cast<int>(sizeof(s_Flat) / sizeof(s_Flat[0]))) {
                const char* const start = p;
                s_Flat[s_FlatCount].entry = i;
                s_Flat[s_FlatCount].line  = lineIdx;
                s_Flat[s_FlatCount].off   = static_cast<int>(start - g_ChatLines[i].text);
                ++s_FlatCount;
                float used = 0;
                while (*p) {
                    float cw = CharWRealF(g_ChatLines[i].text, p);
                    if (cw <= 0) cw = static_cast<float>(CharW(p, tall));
                    int adv = Utf8CharBytes((unsigned char)*p);
                    if (used + cw > textW) break;
                    used += cw;
                    p += adv;
                }
                s_Flat[s_FlatCount - 1].len = static_cast<int>(p - start);
                ++lineIdx;
            }
        }
        s_FlatHash  = foldHash;
        s_FlatTextW = textW;
        s_FlatTall  = tall;
        s_FlatValid = true;
    }
    const FlatLine* const flatLines = s_Flat;
    const int flatCount = s_FlatCount;

    // 滚动窗口(行): 内容不足固定行数时卡片也保持固定高度.
    // g_ChatScroll < 0 = 钉在底部(默认, 新消息自动滚到最新); 用户滚轮后为显式值.
    int totalLines = (flatCount > visibleLines) ? flatCount : visibleLines;
    int maxScroll = totalLines - visibleLines;
    if (maxScroll < 0) maxScroll = 0;
    if (g_ChatScroll < 0) g_ChatScroll = maxScroll;   // 底部
    if (g_ChatScroll > maxScroll) g_ChatScroll = maxScroll;

    // 左上列锚定; 暂停时下移避开暂停菜单顶部选项卡横幅(横幅横贯屏幕顶部,
    // 顶部位置会叠进选项卡造成"残缺渲染", 2026-08-20 修复; 若仍有重叠调这个偏移量)
    // (x0/y0/cardH 已在函数开头计算, 这里仅更新卡片矩形)
    g_ChatCardX0 = x0;
    g_ChatCardY0 = y0;
    g_ChatCardX1 = x0 + cardW;
    g_ChatCardY1 = y0 + cardH;

    // 滚轮滚动(鼠标悬停在卡片上时): 下滚 = 新消息(底部), 上滚 = 旧消息; 每次 3 行
    // (flatLines 按旧->新排列, 窗口起点 = g_ChatScroll; 越大越新)
    if (!empty && g_WheelDelta != 0) {
        bool overCard = InRect(g_MouseX, g_MouseY, x0, y0, x0 + cardW, y0 + cardH);
        if (overCard) {
            g_ChatScroll += (g_WheelDelta < 0) ? 3 : -3;
            if (g_ChatScroll < 0) g_ChatScroll = 0;
            if (g_ChatScroll > maxScroll) g_ChatScroll = maxScroll;
        }
    }
    g_WheelDelta = 0;

    // 卡片底 + 边框(DeepSeek 蓝)
    DrawRect(x0, y0, x0 + cardW, y0 + cardH,
             Color{16, 20, 36, (unsigned char)(230 * alpha / 255)});
    DrawRect(x0, y0, x0 + cardW, y0 + S(2.0f), UiWithAlpha(g_Pal.accent, alpha));
    DrawRect(x0, y0, x0 + S(2.0f), y0 + cardH, UiWithAlpha(g_Pal.accent, alpha));
    DrawRect(x0 + cardW - S(2.0f), y0, x0 + cardW, y0 + cardH,
             UiWithAlpha(g_Pal.accent, alpha));
    DrawRect(x0, y0 + cardH - S(2.0f), x0 + cardW, y0 + cardH,
             UiWithAlpha(g_Pal.accent, alpha));

    // 滚动条(内容多于卡片时): 第百四十三轮第三批(玩家 m01776): 轨道加粗到 10 px, 并且可以拖滑块/点轨道.
    // 几何存进全局给 ChatScrollBarPoll 用 —— 判定与画出来的位置永远同源.
    g_ChatScrollBarOn = false;
    if (!empty && flatCount > visibleLines) {
        const int trackH = cardH - 2 * pad;
        int thumbH = trackH * visibleLines / flatCount;
        if (thumbH < S(24.0f)) thumbH = S(24.0f);
        int range = flatCount - visibleLines;
        if (range < 1) range = 1;
        const int barX0 = x0 + cardW - S(16.0f);
        const int barX1 = x0 + cardW - S(6.0f);
        const int trackY0 = y0 + pad, trackY1 = y0 + pad + trackH;
        int thumbY = trackY0 + (trackH - thumbH) * g_ChatScroll / range;
        if (thumbY > trackY1 - thumbH) thumbY = trackY1 - thumbH;
        if (thumbY < trackY0) thumbY = trackY0;
        DrawRect(barX0, trackY0, barX1, trackY1,
                 Color{40, 46, 80, (unsigned char)(200 * alpha / 255)});
        DrawRect(barX0, thumbY, barX1, thumbY + thumbH,
                 UiWithAlpha(g_Pal.accent, alpha));
        g_ChatScrollBarOn   = true;
        g_ChatScrollBarX0   = barX0;
        g_ChatScrollBarX1   = barX1 + S(4.0f);    // 命中区比画出来的再宽 4 px, 好点
        g_ChatScrollTrackY0 = trackY0;
        g_ChatScrollTrackY1 = trackY1;
        g_ChatScrollThumbY0 = thumbY;
        g_ChatScrollThumbY1 = thumbY + thumbH;
        g_ChatScrollRange   = range;
    }

    int y = y0 + pad;
    if (empty) {
        DrawTextWith(g_ChatFont, x0 + pad, y, {150, 155, 175, (unsigned char)alpha},
                     "No messages yet - type below to start");
    }
    for (int L = 0; L < visibleLines; ++L) {
        int idx = g_ChatScroll + L;
        if (idx >= flatCount) break;
        if (flatLines[idx].entry < 0 || flatLines[idx].entry >= g_ChatLineCount) break;   // 防御(2026-08-24 C6385)
        const ChatLine& line = g_ChatLines[flatLines[idx].entry];
        Color nameCol = line.fromUser
            ? Color{160, 165, 185, (unsigned char)alpha}
            : UiWithAlpha(g_Pal.accent, alpha);   // DeepSeek 深蓝
        Color textCol = Color{235, 238, 248, (unsigned char)alpha};

        // 名字前缀只画在每条消息的第一行; 续行缩进 nameW 对齐
        if (flatLines[idx].line == 0) {
            char nameBuf[32];
            CopyText(line.fromUser ? "You: " : "DeepSeek: ", nameBuf, sizeof(nameBuf));
            DrawTextWith(g_ChatFont, x0 + pad, y, nameCol, nameBuf);
        }
        char seg[P2DS_CHAT_LINE_LEN];
        // 第百零七轮: 折行边界在展平那一步就算好了, 这里只按 off/len 拷一段, 不再二次折行.
        int off = flatLines[idx].off;
        int len = flatLines[idx].len;
        if (off < 0 || off > static_cast<int>(sizeof(line.text)) - 1) { off = 0; len = 0; }
        if (len < 0) len = 0;
        if (off + len > static_cast<int>(sizeof(line.text)) - 1) len = static_cast<int>(sizeof(line.text)) - 1 - off;
        if (len > static_cast<int>(sizeof(seg)) - 1) len = static_cast<int>(sizeof(seg)) - 1;
        memcpy(seg, line.text + off, static_cast<size_t>(len));
        seg[len] = 0;
        DrawTextWith(g_ChatFont, x0 + pad + nameW, y, textCol, seg);
        y += lineH;
    }

    // ---- 清空上下文按钮(卡片右上角; 仅主菜单/暂停可点击, 见 PollChatInput) ----
    // 2026-08-23: 按钮画在聊天文本之后(否则长文本会把它盖住), 并略微上移(y0+4 -> y0+2)
    {
        const int cbX0 = x0 + cardW - S(64.0f), cbX1 = x0 + cardW - S(6.0f);
        const int cbY0 = y0 + S(2.0f), cbY1 = y0 + S(22.0f);
        g_ClearBtnX0 = cbX0;
        g_ClearBtnY0 = cbY0;
        g_ClearBtnX1 = cbX1;
        g_ClearBtnY1 = cbY1;
        bool hover = InRect(g_MouseX, g_MouseY, cbX0, cbY0, cbX1, cbY1);
        DrawRect(cbX0, cbY0, cbX1, cbY1,
                 hover ? Color{196, 62, 62, (unsigned char)alpha}
                       : UiWithAlpha(g_Pal.idleFill, 220 * alpha / 255));
        DrawTextWith(g_ChatFont, cbX0 + S(12.0f), cbY0 + S(3.0f),
                     {255, 255, 255, (unsigned char)alpha}, "Clear");
    }

    // ---- Stop 按钮(卡片右上角, Clear 左侧; 2026-08-24 用户要求) ----
    // 模型工作中(思考/识图挂起/Snap 延迟发送 = ChatBusy)显示**红色**可点击,
    // 按下立即停止(同 Clear 的硬停, 但不清空历史/浮层/输入框);
    // 空闲显示**灰色**禁用(点击只提示, 不做任何事).
    {
        const int sbX0 = x0 + cardW - S(126.0f), sbX1 = x0 + cardW - S(70.0f);
        const int sbY0 = y0 + S(2.0f), sbY1 = y0 + S(22.0f);
        g_StopBtnX0 = sbX0;
        g_StopBtnY0 = sbY0;
        g_StopBtnX1 = sbX1;
        g_StopBtnY1 = sbY1;
        bool busy = ChatBusy();
        bool hover = InRect(g_MouseX, g_MouseY, sbX0, sbY0, sbX1, sbY1);
        if (busy) {
            // 输出中: 红色(悬停更亮), 白字
            DrawRect(sbX0, sbY0, sbX1, sbY1,
                     hover ? Color{222, 74, 74, (unsigned char)alpha}
                           : Color{196, 58, 58, (unsigned char)alpha});
            DrawTextWith(g_ChatFont, sbX0 + S(10.0f), sbY0 + S(3.0f),
                         {255, 255, 255, (unsigned char)alpha}, "Stop");
        } else {
            // 空闲: 灰色禁用
            DrawRect(sbX0, sbY0, sbX1, sbY1,
                     Color{44, 50, 74, (unsigned char)(200 * alpha / 255)});
            DrawTextWith(g_ChatFont, sbX0 + S(10.0f), sbY0 + S(3.0f),
                         {148, 153, 173, (unsigned char)alpha}, "Stop");
        }
    }

    // ---- 对话输入框(卡片正下方); 游玩中不显示(WASD 被游戏占用, 输入框会误吃按键) ----
    if (!InMenuOrPaused()) return;
    {
        bool thinking = ChatBusy();   // AI 思考中/识图挂起: 输入框禁用 + 提示(2026-08-21/23)
        // 几何与点击判定/原生编辑框共用 GetChatInputRect, 三处不再各算一遍(第六十二轮)
        int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0;
        if (!GetChatInputRect(ix0, iy0, ix1, iy1)) return;
        Color border = thinking
            ? Color{232, 152, 60, (unsigned char)alpha}          // 思考中: 橙色边框
            : (g_ChatInputFocused
                ? UiWithAlpha(g_Pal.accent, alpha)
                : UiWithAlpha(g_Pal.idleBd, 200 * alpha / 255));
        DrawRect(ix0, iy0, ix1, iy1, UiWithAlpha(g_Pal.inputBg, 230 * alpha / 255));
        DrawRect(ix0, iy0, ix1, iy0 + S(2.0f), border);
        DrawRect(ix0, iy1 - S(2.0f), ix1, iy1, border);
        DrawRect(ix0, iy0, ix0 + S(2.0f), iy1, border);
        DrawRect(ix1 - S(2.0f), iy0, ix1, iy1, border);

        // 文本与光标: 插件镜像自绘(编辑框只是输入宿主, 自身渲染已隐藏——
        // 子控件渲染会被游戏画面盖住, 2026-08-23 用户实测). SyncChatEdit 每帧
        // 把编辑框文本/光标读进 g_ChatInput/g_ChatCursor, 这里与旧版同样的
        // 超宽左滑 + 截断逻辑渲染; 搜狗合成中的拼音也在编辑框文本里, 一并内联显示.
        int maxW = (ix1 - ix0) - S(24.0f);
        if (g_ChatInputFocused) {
            size_t lenNow = strlen(g_ChatInput);
            if (g_ChatCursor > lenNow) g_ChatCursor = lenNow;
            if (g_ChatViewFrom > g_ChatCursor) g_ChatViewFrom = g_ChatCursor;
            while (g_ChatViewFrom < g_ChatCursor &&
                   TextWidthUpTo(g_ChatInput + g_ChatViewFrom,
                                 g_ChatCursor - g_ChatViewFrom, tall) > maxW) {
                g_ChatViewFrom = NextCharBound(g_ChatInput, g_ChatViewFrom);
            }
        } else {
            g_ChatViewFrom = 0;
        }
        if (!g_ChatEditEmpty) {
            char disp[600];
            snprintf(disp, sizeof(disp), "%s", g_ChatInput + g_ChatViewFrom);
            float usedW = 0;
            size_t keep = 0;
            for (const char* p = disp; *p; ) {
                float cw = CharWRealF(disp, p);
                if (cw <= 0) cw = static_cast<float>(CharW(p, tall));
                int adv = Utf8CharBytes((unsigned char)*p);
                if (usedW + cw > maxW) break;
                usedW += cw;
                keep += adv;
                p += adv;
            }
            disp[keep] = 0;
            DrawTextWith(g_ChatFont, ix0 + S(6.0f), iy0 + S(5.0f),
                         thinking ? Color{120, 125, 145, (unsigned char)alpha}
                                  : Color{235, 238, 248, (unsigned char)alpha},
                         disp);
        } else {
            // 空输入: 占位提示(思考中显示禁用提示)
            // v0.6.0(2026-11-14): 自动游玩中不再"完全禁用" —— 玩家可以插话问
            // "你为什么这么做"(回车走 AskInterject, 忙则排队, 见该函数)
            const char* placeholder = (thinking && g_AutoPlayLoop)
                ? "AUTO PLAY - type to ask why (Enter = interject)"
                : (thinking ? "AI thinking... (input disabled, wait a moment)"
                            : "Type here (Enter send, Ctrl+V paste)");
            DrawTextWith(g_ChatFont, ix0 + S(6.0f), iy0 + S(5.0f),
                         Color{140, 145, 165, (unsigned char)alpha}, placeholder);
        }
        // 光标(聚焦且非思考中时闪烁): 位置 = 光标字节偏移 - 视窗起点的像素宽
        // v0.6.0: 自动游玩中虽然"忙", 但插话要能用 —— 光标照常闪
        if (g_ChatInputFocused && (!thinking || g_AutoPlayLoop) &&
            ((GetTickCount64() / 500) & 1)) {
            int cxW = TextWidthUpTo(g_ChatInput + g_ChatViewFrom,
                                    g_ChatCursor - g_ChatViewFrom, tall);
            int tx = ix0 + S(6.0f) + cxW;
            DrawRect(tx, iy0 + S(6.0f), tx + S(2.0f), iy1 - S(6.0f),
                     Color{235, 238, 248, (unsigned char)alpha});
        }

        // ---- "截图并发送"按钮(仅看图模式, 2026-08-23): 自动时间戳截图 ->
        // 系统提示词自动发送, AI 下一轮 <<SEE:>> 读取; 思考中/截图在途显示灰色禁用 ----
        if (g_Vision) {
            int sbX0 = ix1 + S(6.0f), sbX1 = x0 + cardW - pad;
            int sbY0 = iy0, sbY1 = iy1;
            g_ShotBtnX0 = sbX0;
            g_ShotBtnY0 = sbY0;
            g_ShotBtnX1 = sbX1;
            g_ShotBtnY1 = sbY1;
            bool sbHover = InRect(g_MouseX, g_MouseY, sbX0, sbY0, sbX1, sbY1);
            bool sbBusy = thinking || g_ScreenshotPending;
            Color sbBd = sbBusy ? UiWithAlpha(g_Pal.idleBd, 200 * alpha / 255)
                                : (sbHover ? g_Pal.hover
                                           : g_Pal.accent);
            DrawRect(sbX0, sbY0, sbX1, sbY1,
                     UiWithAlpha(g_Pal.inputBg, 230 * alpha / 255));
            DrawRect(sbX0, sbY0, sbX1, sbY0 + S(2.0f), sbBd);
            DrawRect(sbX0, sbY1 - S(2.0f), sbX1, sbY1, sbBd);
            DrawRect(sbX0, sbY0, sbX0 + S(2.0f), sbY1, sbBd);
            DrawRect(sbX1 - S(2.0f), sbY0, sbX1, sbY1, sbBd);
            DrawTextWith(g_ChatFont, sbX0 + S(14.0f), sbY0 + S(5.0f),
                         {235, 238, 248, (unsigned char)alpha}, "Snap");
        }
    }
}

// 第百零七轮: 对话浮层每帧多少 ms(60 帧滑窗), 状态页 p2ds_sprite 一并打印.
// 与精灵那块同一个套路: QPC 两次约 40 ns, 常开不影响; 有数字才知道还该不该继续优化.
static double s_ChatPerfAccMs   = 0.0;
static int    s_ChatPerfSamples = 0;

void DrawChatOverlay() {
    static LONGLONG s_ChatFreq = 0;
    if (s_ChatFreq == 0) {
        LARGE_INTEGER fq;
        if (QueryPerformanceFrequency(&fq)) s_ChatFreq = fq.QuadPart;
        if (s_ChatFreq == 0) s_ChatFreq = 1;
    }
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    DrawChatOverlayInner();
    QueryPerformanceCounter(&t1);
    s_ChatPerfAccMs += (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)s_ChatFreq;
    ++s_ChatPerfSamples;
    ++g_ChatPerfFrames;
    if (s_ChatPerfSamples >= 60) {
        g_ChatPerfMs = s_ChatPerfAccMs / (double)s_ChatPerfSamples;
        s_ChatPerfAccMs = 0.0;
        s_ChatPerfSamples = 0;
    }
}

// ============================================================================
// 对话输入框交互(每帧运行): 点击聚焦原生编辑框 + 编辑框显隐/位置同步.
// 字符输入/IME 合成/退格/光标全部由原生 EDIT 控件处理(见 ChatEditWndProc),
// 插件不再轮询键盘——搜狗等 TSF 输入法在标准控件上内联合成, 天然正确.
// ============================================================================
void PollChatInput() {
    // 对话回复轮询: 主菜单里 GameFrame 不会跑, 必须在绘制路径里也轮询
    // (2026-08-20 用户反馈: 主菜单提问后收不到回复); 与 GameFrame 双路轮询幂等安全
    PollChat();

    // 编辑框显隐/位置/字体同步(含游戏窗口重建后的重建)
    SyncChatEdit();

    bool lbtn = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;

    // 游玩中: 无按钮、无输入框(WASD 被游戏占用, 输入框会误吃按键); 多人大厅按菜单场景保留
    if (!InMenuOrPaused()) {
        g_ChatInputFocused = false;
        s_ChatWasLBtn = lbtn;
        return;
    }

    // C 聊天开关按钮点击(主菜单/暂停)
    if (lbtn && !s_ChatWasLBtn && !PathUiAteClick() && !SceneUiAteClick()) {
        const int chatR = S(16.0f);
        int ccx = g_ScrW - S(28.0f) - S(22.0f) - S(34.0f) - chatR;
        int ccy = g_ScrH - S(28.0f) - S(22.0f);
        int dx = g_MouseX - ccx;
        int dy = g_MouseY - ccy;
        if (dx * dx + dy * dy <= (chatR + S(4.0f)) * (chatR + S(4.0f))) {
            ToggleChatVisible();
        }
    }
    // Stop 按钮(2026-08-24, Clear 左侧): 工作中红色可点, 空闲灰色禁用
    if (lbtn && !s_ChatWasLBtn && !PathUiAteClick() && !SceneUiAteClick()) {
        if (g_StopBtnX1 > g_StopBtnX0 &&
            InRect(g_MouseX, g_MouseY, g_StopBtnX0, g_StopBtnY0,
                   g_StopBtnX1, g_StopBtnY1)) {
            if (ChatBusy()) {
                // 2026-08-24: autoplay 循环中玩家手动 Stop = 结束自动游玩
                // (恢复模型/普通历史/解锁输入); 普通模式只停止当前输出
                if (g_AutoPlay) {
                    StopAutoPlay();
                } else {
                    StopChatNow();
                }
            } else if (p2dsvoice::IsBusy()) {
                // 2026-11-14: 模型已经说完, 只是朗读还在念 —— Stop 也必须能把它掐掉
                // (以前这里直接报 nothing to stop, 玩家得等它念完)
                p2dsvoice::Stop();
                ConsoleMsg("P2DS: stopped speaking\n");
            } else {
                ConsoleMsg("P2DS: nothing to stop (model is idle)\n");
            }
        } else if (g_ClearBtnX1 > g_ClearBtnX0 &&
                   InRect(g_MouseX, g_MouseY, g_ClearBtnX0, g_ClearBtnY0,
                          g_ClearBtnX1, g_ClearBtnY1)) {
            ClearChatContext();
        } else if (g_Vision && g_ShotBtnX1 > g_ShotBtnX0 &&
                   InRect(g_MouseX, g_MouseY, g_ShotBtnX0, g_ShotBtnY0,
                          g_ShotBtnX1, g_ShotBtnY1)) {
            SnapSendScreenshot();   // 看图模式: 截图并自动发送(2026-08-23)
        }
    }
    if (lbtn && !s_ChatWasLBtn && !PathUiAteClick() && !SceneUiAteClick()) {
        // 点击聚焦判定: 点中输入框矩形 -> 聚焦原生编辑框; 点别处 -> 失焦
        // 几何来自 GetChatInputRect: 自动扣掉 Snap 按钮宽度, 与绘制/编辑框完全一致(第六十二轮)
        int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0;
        bool clickedInput = GetChatInputRect(ix0, iy0, ix1, iy1) &&
                            InRect(g_MouseX, g_MouseY, ix0, iy0, ix1, iy1);
        if (clickedInput && g_ChatEdit) {
            g_FocusField = 0;   // 互斥: 别和设置页密钥框抢输入
            // 启用游戏窗口 IME 上下文(游戏可能禁用了 IME, 中文输入法需要)
            InitIme();
            if (g_ImmAssociateContextEx && s_GameWindow) {
                g_ImmAssociateContextEx(s_GameWindow, nullptr, IACE_DEFAULT);
            }
            SetFocus(g_ChatEdit);   // 焦点给编辑框: IME 合成/字符输入全部原生
            g_ChatInputFocused = true;
        } else if (g_ChatInputFocused) {
            // 点到输入框外: 失焦, 焦点还给游戏窗口
            g_ChatInputFocused = false;
            if (s_GameWindow) SetFocus(s_GameWindow);
        }
    }
    s_ChatWasLBtn = lbtn;
}

// 聊天开关按钮: 圆形按钮左侧(留足间距, 避免与圆形按钮命中区重叠导致双触发)
void DrawChatButton() {
    int cx = 0, cy = 0, r = 0;
    GetChatButtonGeom(cx, cy, r);   // 与命中判定同源(第六十二轮)
    bool hover = false;
    {
        int dx = g_MouseX - cx;
        int dy = g_MouseY - cy;
        hover = (dx * dx + dy * dy) <= (r + S(4.0f)) * (r + S(4.0f));
    }
    bool shown = !g_ChatManualHidden;   // 空历史状态下也能显示
    DrawFilledCircle(cx, cy, r,
                     hover ? g_Pal.hover
                           : (shown ? g_Pal.accent : g_Pal.idleFill));
    DrawColoredCircle(g_Surface, cx, cy, static_cast<float>(r),
                      255, 255, 255, shown ? 255 : 120);
    DrawText(cx - S(7.0f), cy - S(10.0f), {255, 255, 255, 255}, "C");
}

// 聊天按钮点击: 隐藏/渐隐中 -> 显示; 正常显示 -> 直接隐藏
void ToggleChatVisible() {
    if (g_AutoPlay && g_AutoPlayLoop) {
        // 2026-08-24: autoplay 工作循环中强制显示——C 按钮不可隐藏面板
        g_ChatManualHidden = false;
        g_LastChatTick = GetTickCount64();
        return;
    }
    ULONGLONG now = GetTickCount64();
    ULONGLONG age = now - g_LastChatTick;
    // 注意: 空历史时卡片也显示(空状态提示), 不能用 "行数<=0" 判断"已消失",
    // 否则空历史下永远走"显示"分支, C 按钮无法关闭卡片(2026-08-20 修复).
    bool fadedOut = (age > P2DS_CHAT_FADE_AFTER + P2DS_CHAT_FADE_MS);
    if (g_ChatManualHidden || fadedOut) {
        g_ChatManualHidden = false;
        g_LastChatTick = now;   // 空历史也重置停留计时, 否则立即被渐隐判定为消失
    } else {
        g_ChatManualHidden = true;
        g_ChatInputFocused = false;
    }
}

// ============================================================================
// 聊天卡片拖动(第百四十三轮第二批, 玩家 m01716: "左上角的对话框一直不可以拖动")
// 用 GetAsyncKeyState 边沿判定: 卡片上的点击早被我们自己的窗口过程吞掉, 拿不到自己的鼠标消息;
// 每帧跑在 UiFrameTick 里, 所以游玩中(ProcessInput 不跑)也能拖.
// ============================================================================
void ChatCardDragPoll() {
    static bool sHeld = false;
    const bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    if (!down) {
        sHeld = false;
        g_ChatDragging = false;
        return;
    }
    if (!sHeld) {
        const int w = g_ChatCardX1 - g_ChatCardX0, h = g_ChatCardY1 - g_ChatCardY0;
        if (w <= 0 || h <= 0) return;                                   // 卡片这帧没画出来
        if (s_GameWindow && GetForegroundWindow() != s_GameWindow) return;   // 游戏没聚焦不抢
        if (!InRect(g_MouseX, g_MouseY, g_ChatCardX0, g_ChatCardY0, g_ChatCardX1, g_ChatCardY1)) return;
        // 卡片上的三个小按钮各有自己的点击语义, 按在上面不算拖动
        if (InRect(g_MouseX, g_MouseY, g_ClearBtnX0, g_ClearBtnY0, g_ClearBtnX1, g_ClearBtnY1)) return;
        if (InRect(g_MouseX, g_MouseY, g_StopBtnX0, g_StopBtnY0, g_StopBtnX1, g_StopBtnY1)) return;
        if (InRect(g_MouseX, g_MouseY, g_ShotBtnX0, g_ShotBtnY0, g_ShotBtnX1, g_ShotBtnY1)) return;
        // 第百四十三轮第三批: 滚动条那一竖条归 ChatScrollBarPoll, 按在上面不是拖卡片
        if (g_ChatScrollDrag) return;
        if (g_ChatScrollBarOn && InRect(g_MouseX, g_MouseY, g_ChatScrollBarX0, g_ChatScrollTrackY0,
                                       g_ChatScrollBarX1, g_ChatScrollTrackY1)) return;
        sHeld = true;
        g_ChatDragging = true;
        g_ChatDragOffX = g_MouseX - g_ChatCardX0;
        g_ChatDragOffY = g_MouseY - g_ChatCardY0;
        g_ChatDragBaseX = g_ChatCardX0 - g_ChatShiftX;
        g_ChatDragBaseY = g_ChatCardY0 - g_ChatShiftY;
        return;                                                          // 这一拍只记起点, 下一拍开始挪
    }
    if (!g_ChatDragging) return;
    int nx = g_MouseX - g_ChatDragOffX;
    int ny = g_MouseY - g_ChatDragOffY;
    if (nx < 0) nx = 0;
    if (ny < 0) ny = 0;
    const int w = g_ChatCardX1 - g_ChatCardX0, h = g_ChatCardY1 - g_ChatCardY0;
    if (w > 0 && nx > g_ScrW - w) nx = g_ScrW - w;
    if (h > 0 && ny > g_ScrH - h) ny = g_ScrH - h;
    g_ChatShiftX = nx - g_ChatDragBaseX;
    g_ChatShiftY = ny - g_ChatDragBaseY;
}

// ============================================================================
// 聊天卡片滚动条拖动(第百四十三轮第三批, 玩家 m01776: 旁边那条滚动条只能看不能拖)
// 与卡片拖动同一套: GetAsyncKeyState 边沿(卡片上的点击早被我们自己的窗口过程吞掉).
// 几何全部来自 DrawChatOverlayInner 每帧写的那几个 g_ChatScroll* —— 判定与画出来的一致.
// ============================================================================
void ChatScrollBarPoll() {
    static bool sHeld = false;
    const bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    if (!down) {
        sHeld = false;
        g_ChatScrollDrag = false;
        return;
    }
    if (!g_ChatScrollBarOn || g_ChatScrollRange <= 0) return;
    const int trackH = g_ChatScrollTrackY1 - g_ChatScrollTrackY0;
    const int thumbH = g_ChatScrollThumbY1 - g_ChatScrollThumbY0;
    if (trackH <= 0 || thumbH <= 0) return;
    if (!sHeld) {
        if (s_GameWindow && GetForegroundWindow() != s_GameWindow) return;
        if (g_MouseX < g_ChatScrollBarX0 || g_MouseX > g_ChatScrollBarX1) return;
        if (g_MouseY < g_ChatScrollTrackY0 || g_MouseY > g_ChatScrollTrackY1) return;
        // 卡片底部那三个小按钮压在轨道下端, 按在上面是按钮的事, 不是拖滚动条
        if (InRect(g_MouseX, g_MouseY, g_ClearBtnX0, g_ClearBtnY0, g_ClearBtnX1, g_ClearBtnY1)) return;
        if (InRect(g_MouseX, g_MouseY, g_StopBtnX0, g_StopBtnY0, g_StopBtnX1, g_StopBtnY1)) return;
        if (InRect(g_MouseX, g_MouseY, g_ShotBtnX0, g_ShotBtnY0, g_ShotBtnX1, g_ShotBtnY1)) return;
        sHeld = true;
        g_ChatScrollDrag = true;
        // 按在滑块上 = 保持按点相对滑块顶部的位置; 按在轨道空白处 = 滑块中心跳过来(与常见滚动条一致)
        if (g_MouseY >= g_ChatScrollThumbY0 && g_MouseY <= g_ChatScrollThumbY1) {
            g_ChatScrollDragOff = g_MouseY - g_ChatScrollThumbY0;
        } else {
            g_ChatScrollDragOff = thumbH / 2;
        }
    }
    if (!g_ChatScrollDrag) return;
    const int span = trackH - thumbH;
    int thumbTop = g_MouseY - g_ChatScrollDragOff;
    if (thumbTop < g_ChatScrollTrackY0) thumbTop = g_ChatScrollTrackY0;
    if (thumbTop > g_ChatScrollTrackY0 + span) thumbTop = g_ChatScrollTrackY0 + span;
    g_ChatScroll = (span > 0)
        ? static_cast<int>(static_cast<long long>(thumbTop - g_ChatScrollTrackY0) * g_ChatScrollRange / span)
        : 0;
}

