// ============================================================================
// 关卡要点(v0.5.0, 2026-11-14; 顶部卡片已取消)
//
// 数据来源: 构建期内嵌的 assets\level_description\*.txt(kP2dsLevelFiles, 116 条,
// 由 gen_levels.ps1 生成). 每条固定格式: 第 1 行 [章节 标题] / 目标: / 关键机制: /
// 解法: ... / 注意事项: ...
// 只取前 3 行(标题 + 目标 + 关键机制): 解法交给 AI 按现场情况讲, 抢先把流程
// 全摊开反而抹掉了"AI 会自己看图推理"的价值.
// ============================================================================
// 按地图名找内嵌的关卡描述(带不带 .txt 都认, 大小写不敏感); 找不到返回 false
bool FindLevelDescContent(const char* level, const char** outDesc) {
    *outDesc = nullptr;
    if (!level || !level[0]) return false;
    char want[128];
    snprintf(want, sizeof(want), "%s", level);
    size_t wl = strlen(want);
    if (wl > 4 && _stricmp(want + wl - 4, ".txt") == 0) want[wl - 4] = 0;
    if (!want[0]) return false;
    for (int i = 0; i < kP2dsLevelFileCount; ++i) {
        char have[128];
        snprintf(have, sizeof(have), "%s", kP2dsLevelFiles[i].name);
        size_t hl = strlen(have);
        if (hl > 4 && _stricmp(have + hl - 4, ".txt") == 0) have[hl - 4] = 0;
        if (_stricmp(have, want) == 0) {
            *outDesc = p2dsblob::Text(*kP2dsLevelFiles[i].blob);
            return true;
        }
    }
    return false;
}

// 取关卡描述的前 maxLines 行拼成一个字符串(行间 '\n'), 返回行数(0 = 没描述).
// 行内按 cap 截断, 且**不劈开 UTF-8 多字节字符**(劈开会画出方块/乱码)
int LevelDescHead(const char* level, char* out, size_t cap, int maxLines) {
    if (!out || cap < 2) return 0;
    out[0] = 0;
    const char* desc = nullptr;
    if (!FindLevelDescContent(level, &desc) || !desc) return 0;
    size_t used = 0;
    int lines = 0;
    const char* p = desc;
    while (*p && lines < maxLines) {
        const char* nl = strchr(p, '\n');
        size_t len = nl ? static_cast<size_t>(nl - p) : strlen(p);
        while (len > 0) {
            const char c = p[len - 1];
            if (c != ' ' && c != '\t' && c != '\r') break;
            --len;
        }
        if (len > 0 && used + 2 < cap) {
            size_t room = cap - used - 1;            // 留结尾 '\0'
            if (lines > 0 && room > 0) room -= 1;    // 留行间 '\n'
            size_t take = (len < room) ? len : room;
            while (take > 0 && ((static_cast<unsigned char>(p[take]) & 0xC0) == 0x80)) --take;
            if (take > 0) {
                if (lines > 0) out[used++] = '\n';
                memcpy(out + used, p, take);
                used += take;
                ++lines;
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    out[used] = 0;
    return lines;
}

// 进关时把本关要点前三行打到控制台(2026-11-14: 顶部卡片取消, 屏幕上不再画任何
// 关卡文字; 玩家要细看就翻控制台, AI 侧的要点由 L2 在首问时附带).
void LogLevelDesc(const char* level) {
    if (!level || !level[0]) return;
    // 先记账再判断有没有描述: 本函数由每帧调用的 SetGameState 触发, 若在"没有描述"
    // 这条早退路径上不记名字, strcmp 永远不相等 -> 控制台被 "no description" 刷满
    // (2026-11-14 用户实测: bgmap 这类没有关卡描述的地图约 0.1 秒一条)
    snprintf(g_LevelLogLevel, sizeof(g_LevelLogLevel), "%s", level);
    char body[768] = {0};
    const int n = LevelDescHead(level, body, sizeof(body), 3);
    if (n <= 0) {
        ConsoleMsg("P2DS: level: no description for %s\n", level);
        return;
    }
    ConsoleMsg("P2DS: level %s\n", level);
    char* q = body;
    for (int i = 0; i < n && q && *q; ++i) {
        char* nl = strchr(q, '\n');
        if (nl) *nl = 0;
        ConsoleMsg("  | %s\n", q);
        if (!nl) break;
        q = nl + 1;
    }
}

// ============================================================================
// 观察上下文(v0.6.0, 2026-11-14 第五十八轮建; 第六十轮按玩家要求"简化输出"重写)
//
// 为什么改成这样: 第五十八/五十九轮这里会解析关卡描述里的矩形, 替模型算
// "你在哪个房间 / 目标在哪个方位 / 朝哪个方向被挡住". 玩家实机反馈: 这些插件
// **自己算出来的方向和房间名反而把模型带偏** —— 它把 "橙门(房内) 北(+y) 69"
// 当成路线直线撞墙, 方位行还把描述段落标题粘成房间名 "地图外): 玻璃房".
// 玩家决定自己重写关卡描述(写清哪个坐标该怎么做), 所以这里只报原始事实:
// pos / yaw / 上一批实际位移. 房间名、方位词、距离、东南西北一律不再计算.
// ============================================================================

// 往 out 尾部追加一段(不劈 UTF-8), 返回新的 used
static size_t AppendStr(char* out, size_t used, size_t cap, const char* s) {
    if (!s || !s[0] || used + 1 >= cap) return used;
    size_t n = strlen(s);
    if (n > cap - used - 1) {
        n = cap - used - 1;
        while (n > 0 && ((static_cast<unsigned char>(s[n]) & 0xC0) == 0x80)) --n;
    }
    memcpy(out + used, s, n);
    used += n;
    out[used] = 0;
    return used;
}

// 生成观察上下文(最多三行, 只放原始数值):
//   [位置] pos=(x, y, z)    [朝向] pitch=.. yaw=..    [上批] 上一批动作与位移
// 2026-11-17: [朝向] 补上 pitch —— 只给 yaw 时 AI 想「把视角拉回水平」却不知道
// 当前俯仰是多少, 只能拿 look 增量瞎加(用户实测连续三轮 look 0 0 无效). pitch 与
// yaw 都是绝对角度, 规划 face(绝对) 与 look(相对) 都要靠它.
// 拿不到坐标/朝向时对应行整行省略(模型只看到它拿得到的部分).
static void BuildObservationContext(char* out, size_t cap, float moved, bool movedKnown) {
    if (!out || cap < 2) return;
    out[0] = 0;
    size_t used = 0;
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    const bool havePos = p2dmeta::GetLocalPos(&px, &py, &pz);
    float pitch = 0.0f, yaw = 0.0f;
    const bool haveYaw = GetLocalViewAngles(&pitch, &yaw);
    char line[512];
    if (havePos) {
        snprintf(line, sizeof(line), "[位置] pos=(%.0f, %.0f, %.0f)\n", px, py, pz);
    } else {
        snprintf(line, sizeof(line), "[位置] 坐标读不到(主菜单/暂停?)\n");
    }
    used = AppendStr(out, used, cap, line);
    if (haveYaw) {
        snprintf(line, sizeof(line), "[朝向] pitch=%.0f yaw=%.0f\n", pitch, yaw);
        used = AppendStr(out, used, cap, line);
    }
    // 第百九十七轮(玩家 m03591「能不能插件判断是否手持东西以信息发给AI 要不然会浪费太多时间
    // 而且效率不高且有可能误判」): 手上有没有东西是**引擎同步过来的真值**
    // (m_bIsHoldingSomething, 见 PlayerMeta.cpp 的 IsHoldingSomething), 不是拿准星/动作历史猜的.
    // 有了这一行, 模型不用再"按一下 use 再转视角看拿没拿到", 也分得清"再按就是放下".
    bool holding = false;
    if (p2dmeta::IsHoldingSomething(&holding)) {
        snprintf(line, sizeof(line), "[手上] %s\n",
                 holding ? "正拿着一个物体(再按 use 是放下, 不是抓起)"
                         : "空手(按 use 可以抓起准星下的物体)");
        used = AppendStr(out, used, cap, line);
    }
    if (movedKnown) {
        const char* act = g_AutoHudCmds[0] ? g_AutoHudCmds : "(none)";
        // 第百九十五轮(玩家 m03494「autoplay判断瞬移还是移动不全面 有时候走的远了判断瞬移 要不删了」):
        // 以前 moved > 200 就写「被传送/瞬移」—— 可一次 <<A:W 1200>> 在 320 u/s 下就是 384 单位,
        // 走得远反而被写成瞬移, 模型据此认为"位置不可信", 会乱探路. 位移大小本身分不出
        // 走 / 传送门 / 弹射垫 / 换关, 所以这里只报事实: 数字, 加低于卡住阈值时的判定.
        // <24 也只写事实(「几乎没有位移」), 不替模型下"被挡住"的结论 ——
        // 它可能只是想挪一小步; 真正的撞墙判定由 AppendBlockedHint 的 [撞墙提示] 负责.
        const char* verdict = (moved < 24.0f) ? "  (几乎没有位移)" : "";
        snprintf(line, sizeof(line), "[上批] 动作 %s -> 位移 %.0f 单位%s\n",
                 act, moved, verdict);
        used = AppendStr(out, used, cap, line);
    }
}

// ============================================================================
// 语音输入悬浮框(v0.5.0, 2026-11-14 用户要求"单另弄个悬浮框")
// ----------------------------------------------------------------------------
// 为什么单独做一块: 聊天浮层只在菜单/暂停显示, 而语音输入是游玩中用的 ——
// 玩家说完话必须立刻在屏幕上看到"它听成了什么", 否则只能开控制台翻日志.
// 状态机在 PollAsrBox(), 绘制在 DrawAsrBox(), 状态切换统一走 AsrBoxSet().
// 文字用 ASCII 英文标签(引擎字体对中文的链接不可靠, 见 SetupFonts 的注记),
// 识别文本本身原样显示(中文能不能画出来取决于当前字体).
// ============================================================================
void DrawAsrBox() {
    if (!g_AsrBox || g_AsrBoxState == 0) return;
    // 截图窗口期绝对不画(否则会进 AI 看到的画面); 字体/画面没准备好也不画
    if (g_HideUiForShot || !g_ChatFont || !g_Surface) return;

    const ULONGLONG now = GetTickCount64();
    if ((g_AsrBoxState == 3 || g_AsrBoxState == 4) && g_AsrBoxUntil && now >= g_AsrBoxUntil) {
        g_AsrBoxState = 0;
        return;
    }

    int tall = GetFontTall ? GetFontTall(g_Surface, g_ChatFont) : 0;
    if (tall <= 0) tall = 16;
    const int lineH  = tall + S(6.0f);
    const int pad    = S(12.0f);
    const int margin = S(24.0f);
    int boxW = S(760.0f);
    if (boxW > g_ScrW - margin * 2) boxW = g_ScrW - margin * 2;
    if (boxW < S(200.0f)) return;            // 窗口太小就不画(免得糊成一团)
    const int textW = boxW - pad * 2;

    // ---- 标题 / 副标题按状态切换 ----
    char title[256] = {0};
    char note[256]  = {0};
    int  maxBody    = 0;
    Color bar = Color{150, 190, 255, 255};   // 左侧竖条颜色(状态色)

    if (g_AsrBoxState == 1) {
        const double sec = (now > g_AsrBoxRecStart)
                         ? static_cast<double>(now - g_AsrBoxRecStart) / 1000.0 : 0.0;
        const char* dot = ((now / 300) % 2) ? "[*]" : "[ ]";
        snprintf(title, sizeof(title), Tr("%s RECORDING  %.1fs / %ds   (release to recognize)"),
                 dot, sec, g_AsrMaxSec);
        snprintf(note, sizeof(note), Tr("Speak clearly. On release the clip is uploaded and recognized."));
        bar = Color{255, 128, 128, 255};
    } else if (g_AsrBoxState == 2) {
        const double rec = (g_AsrBoxStopTick > g_AsrBoxRecStart)
                         ? static_cast<double>(g_AsrBoxStopTick - g_AsrBoxRecStart) / 1000.0 : 0.0;
        snprintf(title, sizeof(title), Tr("RECOGNIZING ...   (audio %.1fs)"), rec);
        snprintf(note, sizeof(note), Tr("Uploading to /v1/tools/asr, usually 1-3 seconds."));
        bar = Color{150, 190, 255, 255};
    } else if (g_AsrBoxState == 3) {
        snprintf(title, sizeof(title), Tr("RECOGNIZED   audio %.1fs   |   %.0f ms"),
                 static_cast<double>(g_AsrBoxAudioMs) / 1000.0,
                 static_cast<double>(g_AsrBoxLatencyMs));
        snprintf(note, sizeof(note), "%s", g_AsrBoxNote);
        maxBody = 4;                          // 正文最多 4 行, 更长就只显示前 4 行
        bar = Color{150, 240, 170, 255};
    } else {
        snprintf(title, sizeof(title), Tr("VOICE INPUT FAILED"));
        snprintf(note, sizeof(note), "%s", g_AsrBoxNote);
        bar = Color{255, 170, 120, 255};
    }

    // ---- 正文折行(先数出行数, 才能把整块面板贴到底部居中)----
    int usedLines = 0;
    if (maxBody > 0 && g_AsrBoxText[0]) {
        char seg[1024];
        for (int i = 0; i < maxBody; ++i) {
            GetWrappedLine(g_AsrBoxText, i, textW, tall, seg, sizeof(seg));
            if (!seg[0]) break;
            usedLines = i + 1;
        }
    }

    const int rows = 1 + usedLines + (note[0] ? 1 : 0);
    const int boxH = rows * lineH + pad * 2;
    int y1 = g_ScrH - S(150.0f);              // 抬高一点, 避开底部圆形按钮
    if (y1 - boxH < margin) y1 = boxH + margin;
    const int y0 = y1 - boxH;
    const int x0 = (g_ScrW - boxW) / 2;

    // ---- 结果/错误最后 1 秒淡出, 不突兀 ----
    int alpha = 255;
    if ((g_AsrBoxState == 3 || g_AsrBoxState == 4) && g_AsrBoxUntil) {
        const ULONGLONG remain = (g_AsrBoxUntil > now) ? (g_AsrBoxUntil - now) : 0;
        if (remain < 1000) alpha = static_cast<int>(remain * 255 / 1000);
    }
    if (alpha < 0) alpha = 0;
    if (alpha > 255) alpha = 255;
    const unsigned char a8 = static_cast<unsigned char>(alpha);

    DrawRect(x0, y0, x0 + boxW, y0 + boxH,
             UiWithAlpha(g_Pal.hudBg, 225 * alpha / 255));
    DrawRect(x0, y0, x0 + S(4.0f), y0 + boxH, Color{bar.r, bar.g, bar.b, a8});
    DrawRect(x0, y0, x0 + boxW, y0 + S(2.0f), UiWithAlpha(g_Pal.accent, a8));
    DrawRect(x0, y0 + boxH - S(2.0f), x0 + boxW, y0 + boxH, UiWithAlpha(g_Pal.accent, a8));
    // 第两百二十轮之四(玩家 m08886): 右边缘原来是空的, 面板看着像被截断 ——
    // 补一条 2 像素竖线封口, 与上下两条同色同宽(聊天卡片也是这么封的).
    DrawRect(x0 + boxW - S(2.0f), y0, x0 + boxW, y0 + boxH, UiWithAlpha(g_Pal.accent, a8));

    int y = y0 + pad;
    DrawTextWith(g_ChatFont, x0 + pad, y, Color{bar.r, bar.g, bar.b, a8}, title);
    y += lineH;
    for (int i = 0; i < usedLines; ++i) {
        char seg[1024];
        GetWrappedLine(g_AsrBoxText, i, textW, tall, seg, sizeof(seg));
        DrawTextWith(g_ChatFont, x0 + pad, y, Color{240, 242, 250, a8}, seg);
        y += lineH;
    }
    if (note[0]) {
        DrawTextWith(g_ChatFont, x0 + pad, y, Color{170, 180, 205, a8}, note);
    }
}

// ============================================================================
// 自动游玩进度 HUD(v0.6.0, 2026-11-14)
// ----------------------------------------------------------------------------
// 为什么: 自动游玩时模型的回复不进浮层(提示词 §5 纪律 2: 动作轮只有一行 [记] + 动作行,
// 玩家看不到), 动作也只是画面上的一闪而过的变化 —— 玩家分不清插件是在思考、在走、
// 还是已经卡死. 这块把当前阶段 + 已执行批数 + 本轮思考耗时 + 最近一批动作画在屏幕顶部居中.
// 纯本地绘制: 不花 token, 不写盘; 截图窗口期(g_HideUiForShot)自动隐藏.
// 文字一律 ASCII(引擎字体对中文不可靠); 动作串来自 g_AutoHudCmds(ProcessAutoPlayActions).
// ============================================================================
