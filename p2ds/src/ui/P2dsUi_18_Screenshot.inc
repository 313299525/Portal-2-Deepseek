
// ============================================================================
// 截图命令 p2ds_screenshot [name](2026-08-23, 方案 A: 引擎 jpeg + 移动到目标目录)
//
// 机制(调研结论): Portal 2(Source 2009)的截屏命令 jpeg <filename> <quality 1-100>
// 由引擎(engine.dll)实现, 输出到写目录(DEFAULT_WRITE_PATH = gameinfo.txt 首个 Game
// 目录, 默认 portal2\ 下的 screenshots\<filename>.jpg. 截屏是异步的(命令先排队,
// 渲染帧结束后才写文件), 因此这里在每帧轮询(挂在 PollChat 无条件路径, 幂等)等文件
// 出现后 MoveFile 到 p2ds_content\screenshots\ —— 只依赖已验证索引与 WinAPI,
// 不猜任何虚表槽位. 注意: jpeg 命令没有 FCVAR_CLIENTCMD_CAN_EXECUTE 标志,
// ClientCmd(虚表 7)执行会被引擎拒绝(2026-08-23 用户实测), 必须走
// ExecuteClientCmd(虚表 104, 无 FCVAR 检查, <<C:>> 同路径).
//
// 命名规范(用户要求):
//   - 给了名字 -> 净化: 路径分隔符/危险字符(: * ? " < > |)/控制字符/空格全部转
//     下划线并折叠, 去首尾空白与结尾点, 禁止 "." "..", 基础名限 48 字符;
//   - 没给名字 -> YYYYMMDD_HHMMSS(本地时间, 年月日时分秒);
//   - 重名(含同秒重复): 自动追加 _1/_2/_3... 后缀, 直到源/目标目录都无同名文件.
// ============================================================================
// 2026-11-14 (v0.5.0): 90 -> 78. 识图只做"看懂画面", 78 画质下模型识别率实测无差别,
// 但 base64 体积小约 40%——上传更快(base64 后仍远低于 8MB 上限)
#define P2DS_SCREENSHOT_QUALITY   78
#define P2DS_SCREENSHOT_WAIT_MS   5000
#define P2DS_SCREENSHOT_NAME_MAX  64
// (g_ScreenshotPending 等截图状态全局声明在聊天区全局处——2026-08-23 Snap 按钮
//  绘制(DrawChatOverlay)需要引用 g_ScreenshotPending, 声明必须早于绘制函数)

void SanitizeScreenshotName(const char* in, char* out, size_t outSize) {
    const size_t kBaseMax = 48;   // 基础名上限, 给 _NNN 后缀留空间
    char buf[P2DS_SCREENSHOT_NAME_MAX] = {0};
    size_t o = 0;
    char last = 0;
    for (const unsigned char* p = (const unsigned char*)in; *p && o < kBaseMax; ++p) {
        unsigned char c = *p;
        if (c < 32 || c == ' ' || c == '/' || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            c = '_';
        }
        if (c == '_' && last == '_') continue;   // 折叠连续下划线
        buf[o++] = (char)c;
        last = (char)c;
    }
    while (o > 0 && (buf[o - 1] == ' ' || buf[o - 1] == '.' || buf[o - 1] == '_')) --o;
    size_t s = 0;
    while (s < o && buf[s] == ' ') ++s;
    if (s > 0) memmove(buf, buf + s, o - s + 1);
    if (buf[0] == 0 || strcmp(buf, ".") == 0 || strcmp(buf, "..") == 0) {
        strcpy(buf, "shot");   // 净化后为空/危险名 -> 兜底名
    }
    snprintf(out, outSize, "%s", buf);
}

void MakeTimestampScreenshotName(char* out, size_t outSize) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    snprintf(out, outSize, "%04u%02u%02u_%02u%02u%02u",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

// 重名判定: 源目录(portal2\screenshots)或目标目录(p2ds_content\screenshots)
// 已存在 <name>.<ext> 即视为占用(同秒/同名都走 _1/_2 递增).
bool ScreenshotNameTaken(const char* srcDir, const char* dstDir, const char* name,
                         const char* ext) {
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\%s.%s", srcDir, name, ext);
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) return true;
    snprintf(path, sizeof(path), "%s\\%s.%s", dstDir, name, ext);
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

// 请求一张截图(2026-08-23 重构: 命令与"截图并发送"按钮共用).
// name = nullptr/空 -> 时间戳命名(YYYYMMDD_HHMMSS, 同秒自动 _1/_2, 永不冲突);
// name 非空 -> 净化后使用. 成功后 g_LastShotName = 实际文件名(可能带序号).
// 返回 false 时失败原因已打印.
bool RequestScreenshot(const char* name) {
    if (!ExecuteClientCmd || !g_EngineClient) {
        ConsoleMsg("P2DS: screenshot unavailable (engine client not ready)\n");
        return false;
    }
    if (g_ScreenshotPending) {
        ConsoleMsg("P2DS: a screenshot is already in progress, wait a moment\n");
        return false;
    }

    char exe[MAX_PATH] = {0};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    char* slash = strrchr(exe, '\\');
    if (slash) *(slash + 1) = 0;
    char srcDir[MAX_PATH], dstDir[MAX_PATH];
    snprintf(srcDir, sizeof(srcDir), "%sportal2\\screenshots", exe);
    snprintf(dstDir, sizeof(dstDir), "%sp2ds_content\\screenshots", exe);
    CreateDirectoryA(dstDir, nullptr);   // 目标目录不存在则创建(已存在忽略)

    // 2026-08-23 用户实测: jpeg 命令没有 FCVAR_CLIENTCMD_CAN_EXECUTE 标志,
    // ClientCmd(虚表 7)执行被引擎拒绝("FCVAR_CLIENTCMD_CAN_EXECUTE prevented..."),
    // 必须走 ExecuteClientCmd(虚表 104, 无 FCVAR 检查, 与 <<C:>> 同路径).
    // 另用 FindCommandBase 探测 jpeg 是否注册, 缺失时回退 screenshot(TGA, 尽力带名).
    bool jpegOk = FindCommandBase && FindCommandBase(g_pCVar, "jpeg") != nullptr;
    const char* ext = jpegOk ? "jpg" : "tga";
    if (!jpegOk) {
        ConsoleMsg("P2DS: jpeg command not found on this build, "
                   "falling back to screenshot (tga)\n");
    }

    char base[P2DS_SCREENSHOT_NAME_MAX];
    if (name && name[0]) {
        SanitizeScreenshotName(name, base, sizeof(base));
    } else {
        MakeTimestampScreenshotName(base, sizeof(base));
    }

    char unique[P2DS_SCREENSHOT_NAME_MAX + 8];
    int n = 0;
    for (;;) {
        if (n >= 999) {   // 上限保护, 防死循环
            ConsoleMsg("P2DS: WARNING: too many same-name screenshots, giving up\n");
            return false;
        }
        if (n == 0) snprintf(unique, sizeof(unique), "%s", base);
        else        snprintf(unique, sizeof(unique), "%s_%d", base, n);
        if (!ScreenshotNameTaken(srcDir, dstDir, unique, ext)) break;
        ++n;
    }

    snprintf(g_ScreenshotSrc, sizeof(g_ScreenshotSrc), "%s\\%s.%s", srcDir, unique, ext);
    snprintf(g_ScreenshotDst, sizeof(g_ScreenshotDst), "%s\\%s.%s", dstDir, unique, ext);
    snprintf(g_LastShotName, sizeof(g_LastShotName), "%s.%s", unique, ext);   // 供 FileAgent/按钮回传
    g_ScreenshotPending = true;
    // 第两百轮(玩家 m04141): 从这里就藏起自绘 UI —— 不只是 Snap/autoplay 那两条路,
    // 模型自己发的 <<C:p2ds_screenshot>> 也在这条路上, 否则思考窗口会被截进画面.
    g_HideUiForShot = true;
    g_ScreenshotStartTick = GetTickCount64();
    g_ScreenshotLast[0] = 0;

    char cmd[256];
    if (jpegOk) {
        snprintf(cmd, sizeof(cmd), "jpeg %s %d", unique, P2DS_SCREENSHOT_QUALITY);
    } else {
        snprintf(cmd, sizeof(cmd), "screenshot %s", unique);   // 部分版本支持文件名
    }
    ExecuteClientCmd(g_EngineClient, cmd);   // 虚表 104, 无 FCVAR 检查(7 会拦 jpeg)
    // (2026-08-29: "screenshot requested" 行已移除——screenshot saved/WARNING 足够排查)
    return true;
}

void CmdScreenshot(const CCommand& args) {
    RequestScreenshot((args.ArgC() >= 2 && args.Arg(1) && args.Arg(1)[0])
                          ? args.Arg(1)
                          : nullptr);
}

// p2ds_snap: 与 Snap 按钮同一入口(2026-08-23)——AI 可经 <<C:p2ds_snap>> 触发,
// 玩家也可在控制台手动触发; 仅看图模式有效, 忙(思考/识图挂起)时拒绝
void CmdSnap(const CCommand& args) {
    SnapSendScreenshot();
}

// p2ds_fetch <url>: 手动让 AI 读一个网页(v0.5.0, 2026-11-14).
// p2ds_fetch 0|1: 同一个开关的写法(第百二十轮). 它以前是一个同名 ConVar, 与这条命令撞名,
// 引擎每次启动都喊 "unable to link p2ds_fetch and p2ds_fetch because one or more is a ConCommand".
// 抓取在服务端完成(POST /v1/tools/fetch), 正文回来后作为工具结果静默追问模型,
// 玩家看到的只有模型的总结; 抓不到时会明确说读不了(谷歌首页/搜索结果页/需登录站点
// 基本都是这种情况——它们靠 JS 渲染, 服务端只拿得到空正文).
void CmdFetch(const CCommand& args) {
    const char* url = (args.ArgC() > 1) ? args.Arg(1) : nullptr;
    if (!url || !url[0]) {
        ConsoleMsg("P2DS: usage: p2ds_fetch <url> - let the AI read a web page.\n");
        ConsoleMsg("P2DS:   e.g. p2ds_fetch https://example.com/a.html\n");
        ConsoleMsg("P2DS:   p2ds_fetch 1|0 - turn AI-initiated fetching on/off\n");
        return;
    }
    // 开关(第百二十轮): 不再是同名 ConVar —— 只要参数里没有 "://" 就先看它是不是 on/off 词
    if (!strstr(url, "://")) {
        const bool on = (_stricmp(url, "1") == 0 || _stricmp(url, "on") == 0 ||
                         _stricmp(url, "true") == 0 || _stricmp(url, "yes") == 0);
        const bool off = (_stricmp(url, "0") == 0 || _stricmp(url, "off") == 0 ||
                          _stricmp(url, "false") == 0 || _stricmp(url, "no") == 0);
        if (on || off) {
            g_FetchEnabled = on;
            SaveSettings();
            ConsoleMsg("P2DS: fetch %s (p2ds_fetch 1|0)\n",
                       on ? "enabled - the AI may read web pages via <<FETCH:url>>"
                          : "disabled - <<FETCH:url>> is refused");
            return;
        }
    }
    if (!g_Key[0]) {
        ConsoleMsg("P2DS: no API key set (use p2ds_key), cannot fetch\n");
        return;
    }
    if (ChatBusy()) {
        ConsoleMsg("P2DS: AI is busy (thinking or reading something), cannot fetch now\n");
        return;
    }
    if (!g_FetchEnabled) {
        ConsoleMsg("P2DS: fetch is disabled (p2ds_fetch 1 to enable)\n");
        return;
    }
    if (!p2dsnet::StartFetchRequest(g_Key, url)) {
        ConsoleMsg("P2DS: cannot start fetch (another fetch is already running)\n");
        return;
    }
    snprintf(g_WaitingFetchUrl, sizeof(g_WaitingFetchUrl), "%s", url);
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
    g_WaitingFetch = true;
    g_ToolRoundsLeft = P2DS_AGENT_MAX_ROUNDS;   // 玩家手动发起 = 人类提问, 重置工具轮次
    ConsoleMsg("P2DS: fetch: %s (page fetching)\n", url);
}

// p2ds_color <0..359 | 颜色单词> [浓淡 0..100](第六十四轮立, 第六十五轮加第二个参数):
// 控制台直接改界面配色. 玩家定的规则, 一条都不许"帮忙":
//   - 数字超出 0..359 -> 直接忽视(不改, 也不夹到边界);
//   - 范围内的小数 -> 四舍五入到整度(230.6 -> 231);
//   - 也认英文颜色单词(UiHueFromWord, 70 多个), 大小写不敏感;
//     有的词自带浓淡建议(如 skyblue = 197 + 浓淡 30, navy = 240 + 80, gray = 不动色相 + 浓淡 0),
//     纯色环词(red/blue/purple...)只换色相, 玩家自己调好的浓淡不动;
//     default/reset/original/classic 回默认(230 蓝 + 浓淡 50);
//   - 认不出来的词 -> 直接忽视;
//   - 第二个参数(可选)是浓淡 0..100: 越界/认不出同样忽视, 不影响第一个参数已经生效的部分;
//   - 也支持 p2ds_color tone <0..100> 只调浓淡, 不碰色相.
// 生效走 SetUiHueAndSave() / SetUiToneAndSave(): 重算调色板 + 写 settings.cfg + 同步 cvar,
// 与拖设置页滑条是同一条路, 不会出现"命令改了但设置页显示旧值".
void CmdColor(const CCommand& args) {
    if (args.ArgC() < 2 || !args.Arg(1) || !args.Arg(1)[0]) {
        ConsoleMsg("P2DS: ui color = %d (%s), tone = %d (%s)  [default %d blue + tone %d]\n",
                   g_UiHue, UiHueName(g_UiHue), g_UiTone, UiToneLabel(g_UiTone),
                   P2DS_UI_HUE_DEFAULT, P2DS_UI_TONE_DEFAULT);
        ConsoleMsg("P2DS: usage: p2ds_color <0..%d | color word> [tone 0..%d]\n",
                   P2DS_UI_HUE_LIMIT, P2DS_UI_TONE_LIMIT);
        ConsoleMsg("P2DS:        p2ds_color tone <0..%d>      (only tone, hue kept)\n",
                   P2DS_UI_TONE_LIMIT);
        ConsoleMsg("P2DS:   e.g. p2ds_color 120  |  p2ds_color purple  |  p2ds_color skyblue\n");
        ConsoleMsg("P2DS:        p2ds_color navy 80  |  p2ds_color tone 0 (= gray)  |  p2ds_color default\n");
        ConsoleMsg("P2DS:   tones: 0 gray/no color, 25 pale, %d normal, 100 darkest\n",
                   P2DS_UI_TONE_DEFAULT);
        ConsoleMsg("P2DS:   words: red scarlet vermilion orange amber yellow chartreuse lime green\n");
        ConsoleMsg("P2DS:          emerald teal turquoise cyan aqua azure blue indigo violet purple\n");
        ConsoleMsg("P2DS:          magenta fuchsia pink rose crimson | ivory cream beige tan babyblue\n");
        ConsoleMsg("P2DS:          skyblue sky lightblue pastel lavender lilac periwinkle mint seafoam\n");
        ConsoleMsg("P2DS:          peach apricot lemon coral salmon | navy royalblue cobalt denim steel\n");
        ConsoleMsg("P2DS:          slate forest olive moss gold goldenrod mustard tangerine tomato\n");
        ConsoleMsg("P2DS:          brown chocolate coffee maroon burgundy wine copper bronze rust\n");
        ConsoleMsg("P2DS:          gray grey silver white charcoal black pale muted vivid deep dark\n");
        ConsoleMsg("P2DS:          | default reset original classic\n");
        return;
    }
    // 只调浓淡: p2ds_color tone 20
    if (args.Arg(1) && (strcmp(args.Arg(1), "tone") == 0 || strcmp(args.Arg(1), "TONE") == 0)) {
        int t = 0;
        if (args.ArgC() >= 3 && UiToneParseStrict(args.Arg(2), &t)) {
            SetUiToneAndSave(t);
        } else {
            ConsoleMsg("P2DS: p2ds_color tone: needs a number 0..%d (still %d, nothing changed)\n",
                       P2DS_UI_TONE_LIMIT, g_UiTone);
        }
        return;
    }
    const char* tok = args.Arg(1);
    // 第二个参数(可选)是浓淡: 先严格解析, 认不出就不带浓淡走
    int toneArg = -2;   // -2 = 命令行没给 / 给了但认不出
    if (args.ArgC() >= 3 && args.Arg(2) && args.Arg(2)[0]) {
        int t = 0;
        if (UiToneParseStrict(args.Arg(2), &t)) {
            toneArg = t;
        } else {
            ConsoleMsg("P2DS: p2ds_color: \"%s\" is not a tone 0..%d, tone ignored (still %d)\n",
                       args.Arg(2), P2DS_UI_TONE_LIMIT, g_UiTone);
        }
    }
    // 先按数字解析(与 cvar 回调共用 UiHueParseStrict): 越界 = 忽视, 范围内的小数四舍五入.
    int num = 0;
    if (UiHueParseStrict(tok, &num)) {
        SetUiHueAndSave(num);
        if (toneArg >= 0) SetUiToneAndSave(toneArg);
        return;
    }
    const char tc0 = tok[0];
    if ((tc0 >= '0' && tc0 <= '9') || tc0 == '+' || tc0 == '-' || tc0 == '.') {
        ConsoleMsg("P2DS: p2ds_color: %s is out of range 0..%d, ignored (still %d, nothing changed)\n",
                   tok, P2DS_UI_HUE_LIMIT, g_UiHue);
        return;
    }
    int hue = -1, tone = -1;
    if (UiHueFromWord(tok, &hue, &tone)) {           // 英文颜色单词
        if (hue >= 0) SetUiHueAndSave(hue);
        if (toneArg >= 0) {
            SetUiToneAndSave(toneArg);               // 命令行给了浓淡, 优先于词表建议
        } else if (tone >= 0) {
            SetUiToneAndSave(tone);                  // 词表自带的浓淡建议(skyblue / navy / gray...)
        }
        if (hue < 0 && toneArg < 0 && tone < 0) {
            ConsoleMsg("P2DS: p2ds_color: \"%s\" changed nothing (still hue %d, tone %d)\n",
                       tok, g_UiHue, g_UiTone);
        }
        return;
    }
    ConsoleMsg("P2DS: p2ds_color: \"%s\" is neither a hue (0..%d) nor a known color word, ignored (still %d, nothing changed)\n",
               tok, P2DS_UI_HUE_LIMIT, g_UiHue);
}

// p2ds_crashnow(第七十轮): 立刻把当前现场写成 报告 + minidump, 不需要真的崩溃.
// 黑匣子原本只在真崩时写文件, 而第一次实机崩溃一个文件都没写出来; 有了这条命令,
// 玩家可以先验证管道是通的, 再去复现崩溃 —— 否则分不清是没崩溃还是没拦住.
void CmdCrashNow(const CCommand& args) {
    (void)args;
    ConsoleMsg("P2DS: p2ds_crashnow: writing snapshot to %s ...\n",
               p2dscrash::Dir()[0] ? p2dscrash::Dir() : "(crash box not installed)");
    p2dscrash::Snapshot("p2ds_crashnow");
    ConsoleMsg("P2DS: p2ds_crashnow: done (crash_<time>_<pid>_manual.txt/.dmp)\n");
}

// 最近一次截图请求的实际文件名(供 FileAgent 的 p2ds_screenshot 结果附注用,
// 2026-08-23: 模型看不到控制台, 重名自动 _1/_2 后必须把真实名字告诉它)
const char* LastScreenshotName() {
    return g_LastShotName;
}

// 看图模式"截图并发送"按钮(2026-08-23, 用户设计): 自动时间戳截图(不重名) ->
// 把系统级提示词(带实际文件名)作为用户消息自动发送, AI 下一轮用 <<SEE:>> 读取.
// 输入框里有文字时一起发出去(提示词接在玩家话后面), 发完清空输入框.
// AI 自主截图(<<C:p2ds_screenshot>> + <<SEE:>>)不受影响.
void SnapSendScreenshot() {
    if (!g_Vision) {
        ConsoleMsg("P2DS: snap needs a vision-capable model (switch Model to Flash)\n");
        return;
    }
    if (ChatBusy()) {
        // 思考中/识图挂起/延迟发送中一律禁止再次触发(2026-08-23)
        ConsoleMsg("P2DS: AI is busy (thinking or reading screenshot), cannot send now\n");
        return;
    }
    // 2026-08-23 用户要求: 先锁输入 -> 取消暂停/关控制台 -> 0.2s 后再截图发送,
    // 防止截到控制台/暂停菜单. 输入锁定由 g_SnapPendingSend -> ChatBusy 立即生效.
    g_SnapPendingSend = true;
    g_SnapStartTick = GetTickCount64();
    g_HideUiForShot = true;   // 截图窗口期不画聊天卡片等自绘 UI(游玩中仍会画浮层)
    // 关控制台 + 关暂停菜单/合作选项菜单 + 解除引擎暂停.
    // 命令存在性已核实(engine.dll 字符串): hideconsole / gameui_hide / unpause
    if (ExecuteClientCmd && g_EngineClient) {
        ExecuteClientCmd(g_EngineClient, "hideconsole");
        ExecuteClientCmd(g_EngineClient, "gameui_hide");
        ExecuteClientCmd(g_EngineClient, "unpause");
    }
    ConsoleMsg("P2DS: snap preparing (input locked, unpause + 200ms)...\n");
}

// 截图已请求成功后: 拼系统标记提示词并自动发送(0.2s 延迟轮询里调用)
void SendSnapNote() {
    // 读输入框当前文字(以原生编辑框为准, 防镜像滞后一帧)
    char userText[1024] = {0};
    if (g_ChatEdit && IsWindow(g_ChatEdit)) {
        wchar_t wbuf[1024] = {0};
        GetWindowTextW(g_ChatEdit, wbuf, 1023);
        WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, userText, sizeof(userText) - 1,
                            nullptr, nullptr);
    } else {
        snprintf(userText, sizeof(userText), "%s", g_ChatInput);
    }
    char note[1152];
    if (userText[0]) {
        snprintf(note, sizeof(note),
                 "%s [系统截图: %s] 玩家已手动截图, 请用 <<SEE:%s>> 读取这张截图后回答",
                 userText, g_LastShotName, g_LastShotName);
    } else {
        snprintf(note, sizeof(note),
                 "[系统截图: %s] 玩家已手动截图, 请用 <<SEE:%s>> 读取这张截图后回答",
                 g_LastShotName, g_LastShotName);
    }
    // 已发送: 清空输入框(原生 + 镜像缓冲)
    if (g_ChatEdit && IsWindow(g_ChatEdit)) SetWindowTextW(g_ChatEdit, L"");
    g_ChatInput[0] = 0;
    g_ChatCursor = 0;
    g_ChatViewFrom = 0;
    ConsoleMsg("P2DS: snap-send: %s\n", g_LastShotName);
    AskDeepSeek(note);   // 自动发送(触发时机已由 PollSnapPendingSend 保证非忙)
}

// 每帧轮询: 按下 Snap 后等 0.2s(控制台/暂停菜单收起来、画面切回游戏), 再真正
// 截图并发送. 挂在 PollChat 无条件路径(与 PollPendingScreenshot 并列).
void PollSnapPendingSend() {
    if (!g_SnapPendingSend) return;
    if (GetTickCount64() - g_SnapStartTick < 200) return;
    g_SnapPendingSend = false;
    if (!RequestScreenshot(nullptr)) {
        g_HideUiForShot = false;
        ConsoleMsg("P2DS: snap screenshot failed\n");
        return;
    }
    SendSnapNote();   // 截图已排队(异步), 提示词立即发送——AI 回复时文件早已就位
}

// 每帧轮询: 引擎异步写出 jpg 后移到目标目录. 挂在 PollChat 无条件路径
// (GameFrame / PaintTraverse / PollChatInput 多路调用, PollChat 幂等, 安全).
// 失败重试: 文件已出现但 MoveFile 遇共享冲突(引擎可能仍在写入)时保持 pending
// 等下一帧, 直到超时保护兜底.
void PollPendingScreenshot() {
    if (!g_ScreenshotPending) return;
    // 兜底: 引擎正常一两帧就写完, 过了 1.2 s 还没落盘就别再压着自绘 UI —— 画面在发命令那一刻
    // 就已经定了, 之后清标志不影响截图内容; 真正的失败由下面的超时分支收尾.
    if (g_HideUiForShot && GetTickCount64() - g_ScreenshotStartTick > 1200) g_HideUiForShot = false;
    if (GetFileAttributesA(g_ScreenshotSrc) != INVALID_FILE_ATTRIBUTES) {
        if (MoveFileA(g_ScreenshotSrc, g_ScreenshotDst)) {
            snprintf(g_ScreenshotLast, sizeof(g_ScreenshotLast), "%s", g_ScreenshotDst);
            ConsoleMsg("P2DS: screenshot saved: %s\n", g_ScreenshotDst);
            // 第百九十四轮: 截图落盘之后翻一次堆(崩前 40 秒正有 p2ds_screenshot 在 paint 线程跑)
            p2dsheap::CheckStage("screenshot saved");
            g_ScreenshotPending = false;
            g_HideUiForShot = false;   // 截图完成: 恢复自绘 UI(2026-08-23)
            // 2026-08-24 autoplay: 静止观察触发的截图完成后, 发系统消息给 AI,
            // 让它 <<SEE:>> 看图后决定下一步(继续 p2ds_hold 或 p2ds_stop 结束)
            if (g_AutoShotPending) {
                g_AutoShotPending = false;
                // v0.6.0 (2026-11-14): 单跳看图 —— 截图**直接挂进决策请求**, 不再先
                // 调一次识图 API 再把文字描述拿去决策. 旧流程两次网络往返(识图 +
                // 决策), 实测每步 8~12 秒; 现在只剩一次, 而且模型看到的是原图,
                // 不是别人转述的文字. 动作结果(g_WaitingToolResult)照旧拼进正文.
                // 拿不到图 / 服务端拒图时 P2dsNet 会自动退回纯文本重发一次,
                // 所以观察回环不会因为图没挂上而静默卡死.
                // v0.6.0(2026-11-14, 用户实测"卡在角落反复撞墙"): 跨轮原地检测 ——
                // 本批发过移动动作却没位移 = 这一轮白跑, 连续累计后升级回传提示
                // (g_HoldBlockedCount 每批清零, 单批计数到不了 3, 见 AppendBlockedHint)。
                // 必须在 AppendBlockedHint 之前算, 否则提示里拿不到本轮刚累加的轮数。
                float movedNow = 0.0f;    // v0.6.0: 本批水平位移, 喂给观察上下文
                bool  movedKnown = false;
                {
                    float px = 0.0f, py = 0.0f, pz = 0.0f;
                    if (g_WatchStartValid && g_BatchHadMove &&
                        p2dmeta::GetLocalPos(&px, &py, &pz)) {
                        const float dxm = px - g_WatchStartX;
                        const float dym = py - g_WatchStartY;
                        const float moved = sqrtf(dxm * dxm + dym * dym);
                        movedNow = moved;      // v0.6.0: 观察上下文也要用(含传送检测)
                        movedKnown = true;
                        if (moved < 24.0f) {
                            ++g_StuckRounds;
                            ConsoleMsg("P2DS: autoplay: no progress (%d round(s) in a row, "
                                       "moved %.1f units)\n", g_StuckRounds, moved);
                        } else if (g_StuckRounds != 0) {
                            ConsoleMsg("P2DS: autoplay: moving again (%.1f units, "
                                       "stuck counter reset)\n", moved);
                            g_StuckRounds = 0;
                        }
                    }
                    g_BatchHadMove = false;   // 用完即清(下一批由 ExecuteAutoPlayAction 置)
                }
                char msg[6144];   // v0.6.0: 多了观察上下文(最多约 700 字节)
                char ctx[768];
                char hint[512];   // 跨轮原地提示最长约 270 字节(中文 3 字节/字)
                BuildObservationContext(ctx, sizeof(ctx), movedNow, movedKnown);
                hint[0] = 0;
                AppendBlockedHint(hint, sizeof(hint));   // 2026-08-29+ 撞墙 / 2026-11-14 跨轮原地
                // v0.6.0(2026-11-14, 用户实测"AI 没有空间感"): 位置/朝向/方位/上批位移
                // 由插件算好写在最前面, 模型不用再在推理里做 atan2 换算, 也不会把
                // "房间坐标框"当成"路线". 截图那一路由 imagePath 附图(单跳).
                snprintf(msg, sizeof(msg),
                         "[自动游玩] 静止1.5秒(或动作结束), 截图: %s\n%s%s%s",
                         g_LastShotName, ctx, hint, g_WaitingToolResult);
                g_WaitingToolResult[0] = 0;
                ConsoleMsg("P2DS: autoplay: round %d observation attached (%s)\n",
                           g_AutoRound, g_LastShotName);
                // 2026-11-14(用户要求自己对着控制台判断"卡在角落撞墙"): 截图这一刻的
                // 真实坐标/朝向. 与上面 "round N done ... meta=" 那行(动作刚入队时采的)
                // 前后对比 = 这一批到底有没有走动, 不用再靠猜.
                {
                    char metaShot[512] = {0};
                    p2dmeta::BuildLocalMeta(metaShot, sizeof(metaShot));
                    ConsoleMsg("P2DS: autoplay: shot meta: %s\n", metaShot);
                }
                AskDeepSeek(msg, g_ScreenshotDst, true);   // 第百八十九轮: 窗口满时改发整理笔记
            }
        } else {
            DWORD err = GetLastError();
            if (GetTickCount64() - g_ScreenshotStartTick > P2DS_SCREENSHOT_WAIT_MS) {
                snprintf(g_ScreenshotLast, sizeof(g_ScreenshotLast),
                         "move failed (err=%lu): %s", err, g_ScreenshotSrc);
                ConsoleMsg("P2DS: WARNING: screenshot move failed (err=%lu): %s\n",
                           err, g_ScreenshotSrc);
                g_ScreenshotPending = false;
                g_HideUiForShot = false;
                g_AutoShotPending = false;   // autoplay 等待中的截图失败: 放弃本次
                NotifyAutoShotFailed("移动失败");   // 2026-08-24+: 通知 AI 防静默卡死
            }
        }
        return;
    }
    if (GetTickCount64() - g_ScreenshotStartTick > P2DS_SCREENSHOT_WAIT_MS) {
        snprintf(g_ScreenshotLast, sizeof(g_ScreenshotLast),
                 "timed out, engine did not write: %s", g_ScreenshotSrc);
        ConsoleMsg("P2DS: WARNING: screenshot timed out, engine did not write %s\n",
                   g_ScreenshotSrc);
        g_ScreenshotPending = false;
        g_HideUiForShot = false;
        g_AutoShotPending = false;   // autoplay 等待中的截图超时: 放弃本次
        NotifyAutoShotFailed("超时, 引擎未写出");   // 2026-08-24+: 通知 AI 防静默卡死
    }
}

// ============================================================================
// ConVar 版 p2ds_model / p2ds_key
//
// 用 ConVar(而非 ConCommand)注册后, 引擎原生会在控制台命令列表里显示
// "p2ds_model deepseek-flash" 这种 "命令名 + 当前值" 的形式(sv_cheats 同款),
// 输入过程中即可看到当前值; p2ds_key 带 FCVAR_PROTECTED, 控制台显示
// ***PROTECTED*** 而非真实密钥.
//
// 模糊匹配: 设置值通过 change callback 归一化
// (flash/1 -> deepseek-flash, pro/2 -> deepseek-v4-pro, 旧的 vision/3 也并回 flash, 其他 -> flash).
// ============================================================================
typedef int  (__thiscall* FnConVarCreate)(ConVar*, const char*, const char*, int, const char*, bool, float, bool, float, FnChangeCallback_t);
typedef int  (__thiscall* FnConVarDtor)(ConVar*, char);
typedef void (__thiscall* FnInternalSetValue)(void*, const char*);

bool g_InVarCallback = false;
bool g_KeyInitDone   = false;   // p2ds_key 初始化同步期间屏蔽 change 回调(防默认空串清掉已加载密钥)
bool g_UiReady       = false;   // Init 完成标志: 运行中模型切换(含视觉模型)才允许切换会话历史
                                // (初始化阶段历史尚未加载, 切了也是白切)

// 通过引擎内部虚表设置 ConVar 字符串值(等价于控制台赋值)
