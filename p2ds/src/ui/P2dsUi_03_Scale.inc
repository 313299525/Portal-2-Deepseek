
// ============================================================================
// 运行时解析 StartDrawing/FinishDrawing(治本链路的最后一块)
//
// 背景(为什么需要这个函数): UI 每帧绘制挂在 IEngineVGui::Paint(虚表 14)上,
// 但该钩子运行在引擎的 UIPANELS 绘制阶段之后——此时 matsurface 的 2D 批已结束,
// 直接调用 DrawXxx 只会把图元追加进一个不会再被提交的批里. 表现: 单人游戏内
// 恰好有后续绘制周期把批冲掉所以能看到, 主菜单没有后续周期 -> 永不显示
// (2026-08-22 用户实测确认). 修复 = 学 SAR: 用 StartDrawing/FinishDrawing 包住
// 我们的绘制, 画完立即提交.
//
// 解析方法(为什么运行时扫描): 该对函数不是 ISurface 虚表成员, 无法按槽位取;
// SAR 用 PaintTraverseEx 函数体内的固定字节偏移(+127/+603)读取, 而函数体偏移
// 随游戏版本漂移(用户版本上该偏移已失效). 但 PaintTraverseEx 自身是虚表函数
// (索引 117, SAR 9568 实测, 与其余已验证索引同源, 槽位不漂移)——
// 从虚表拿到函数入口后, 对其函数体做 x86 线性扫描即可版本无关地找到那对调用.
//
// 选对策略(2026-08-22 第四轮, 用户实测教训): 早期版本按"调用点前 4 条指令内
// 是否有压栈/写栈"区分 Start/Finish——结果用户版本实测 starts=3 fins=0:
// FinishDrawing 调用点前可能有无关压栈(前一条调用残留的参数准备/寄存器保存),
// 分类完全失效. 现改为**顺序选对**: PaintTraverseEx 函数体内**首个**目标落在
// vguimatsurface.dll 内的 E8 调用 = StartDrawing, **末个** = FinishDrawing
// (SAR 9568 实测 +127/+603 正是首/末位置; 压栈分类仅作诊断日志保留).
// 另: 扫描不再停在裸 ret 上——函数体内可能有早退路径的 ret(停在它上面会把
// Finish 漏掉, 这正是 fins=0 的另一个可能原因); 只有 ret 后跟 int3 填充(0xCC)
// 才是真正的函数结束, 或直接遇到 0xCC 也结束.
//
// 安全设计: 任何一步失败都返回 false(不冒险调用错误地址; 绘制由 PaintTraverse
// 面板路径兜底); 调用处还有 SEH 保险, 若版本差异导致这对函数签名不符而崩溃,
// 会自动永久禁用括号并回退(g_BracketFailed). 失败原因与候选数写入
// g_ResolveFailCode 等诊断变量, p2ds_ui_status 可查; 首次失败会把全部候选
// 偏移打印到控制台, 供下一步定位版本差异.
// ============================================================================
bool ResolveDrawBracket() {
    g_StartDrawing = nullptr;
    g_FinishDrawing = nullptr;
    g_ResolveFailCode = 0;
    g_ResolveStarts = 0;
    g_ResolveFins = 0;
    // 注意: 这里不重置 g_BracketCandsLogged(候选清单只允许打印一次, 防重试刷屏)
    if (!g_Surface || g_BracketFailed) { g_ResolveFailCode = 4; return false; }

    uintptr_t paintEx = VMT<uintptr_t>(g_Surface, IDX_SURF_PAINTTRAVERSE_EX);
    if (!paintEx || !IsExecutablePtr(reinterpret_cast<const void*>(paintEx))) {
        g_ResolveFailCode = 4;   // PaintTraverseEx 地址不可用
        return false;
    }

    uintptr_t msStart = 0, msEnd = 0;
    if (!GetModuleBounds("vguimatsurface.dll", msStart, msEnd)) {
        g_ResolveFailCode = 4;   // 模块范围获取失败
        return false;
    }

    struct Cand { uintptr_t site; uintptr_t target; bool push; };
    Cand cands[16];
    int nCands = 0;

    const uint8_t* p = reinterpret_cast<const uint8_t*>(paintEx);
    const uint8_t* limit = p + 8192;   // 函数体一般 1~3KB, 8192 留足版本差异余量
    uint8_t prevOps[4] = {0, 0, 0, 0};
    int prevCnt = 0;

    while (p < limit) {
        uint8_t op = *p;
        // 函数结束判定: ret/ret-imm 后跟 int3 填充才是真结束; 早退路径的 ret
        // 后面还有代码, 必须跳过继续扫(否则 Finish 候选被漏掉)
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
            g_ResolveFailCode = 1;   // 解码失败: 放弃(防误判地址)
            return false;
        }

        if (op == 0xE8 && p + 5 <= limit) {
            int rel = 0;
            memcpy(&rel, p + 1, 4);
            uintptr_t tgt = reinterpret_cast<uintptr_t>(p + 5) + static_cast<intptr_t>(rel);
            if (tgt >= msStart && tgt < msEnd && LooksLikePrologue(tgt)) {
                bool stackArg = false;   // 仅作诊断分类: 调用点前 4 条指令内有压栈/写栈
                for (int i = 0; i < prevCnt; ++i) {
                    uint8_t o = prevOps[i];
                    if ((o >= 0x50 && o <= 0x57) || o == 0x68 || o == 0x6A ||
                        o == 0xFF || o == 0x89) {
                        stackArg = true;
                        break;
                    }
                }
                if (nCands < 16) {
                    cands[nCands].site = reinterpret_cast<uintptr_t>(p);
                    cands[nCands].target = tgt;
                    cands[nCands].push = stackArg;
                    ++nCands;
                }
                if (stackArg) ++g_ResolveStarts;
                else ++g_ResolveFins;
            }
        }

        if (prevCnt < 4) {
            prevOps[prevCnt++] = op;
        } else {
            prevOps[0] = prevOps[1];
            prevOps[1] = prevOps[2];
            prevOps[2] = prevOps[3];
            prevOps[3] = op;
        }
        p += len;
    }

    if (nCands < 2) {
        g_ResolveFailCode = 2;   // 候选不足(无法成对)
        if (!g_BracketCandsLogged) {
            g_BracketCandsLogged = true;   // 只打印一次, 避免每 2 秒重试刷屏
            ConsoleMsg("P2DS: bracket scan found %d matsurface calls in PaintTraverseEx:\n", nCands);
            for (int i = 0; i < nCands; ++i) {
                ConsoleMsg("P2DS:   cand[%d] +%d%s\n", i,
                           static_cast<int>(cands[i].site - paintEx),
                           cands[i].push ? " (push)" : "");
            }
        }
        return false;
    }

    // 顺序选对: 首个候选 = StartDrawing, 末个候选 = FinishDrawing
    // (SAR 9568 实测首/末即这对括号; 用户版本上压栈分类已证明不可靠, 勿再用)
    uintptr_t sSite = cands[0].site;
    uintptr_t fSite = cands[nCands - 1].site;
    if (sSite >= fSite) { g_ResolveFailCode = 3; return false; }               // 顺序异常
    if (sSite - paintEx > 2048) { g_ResolveFailCode = 3; return false; }       // Start 调用点应在函数前部
    if (fSite - paintEx < 64) { g_ResolveFailCode = 3; return false; }         // Finish 调用点应在函数后部

    g_StartDrawing = reinterpret_cast<FnStartDrawing>(cands[0].target);
    g_FinishDrawing = reinterpret_cast<FnFinishDrawing>(cands[nCands - 1].target);
    g_BracketResolved = true;
    return true;
}

// ============================================================================
// UI 缩放(分辨率适配): 所有 UI 尺寸经 S() 缩放, 缩放系数 = 当前字体字高 / 基准字高
// ============================================================================
int S(float v) {
    return static_cast<int>(v * g_UIScale + 0.5f);
}

HFont FontByName(const char* name) {
    if (!g_Scheme || !GetFont) return 0;
    return GetFont(g_Scheme, name, false);
}

// 分辨率变化时调用: 目标字高 = 基准字高 * 屏高/1080(目标限幅 0.8~1.4),
// 从候选 scheme 字体里选字高最接近者, 并据此刷新 UI 缩放.
// 不存在的字体名 GetFont 返回 0, 安全跳过; 全部失败则保持基准字体(缩放 1.0).
// 缩放系数 = 选中字体的真实字高 / 基准字高, 只做 0.5~2.0 的兜底夹取(第六十二轮).
void PickUiScale() {
    float s = (g_ScrH > 0) ? static_cast<float>(g_ScrH) / 1080.0f : 1.0f;
    if (s < 0.8f) s = 0.8f;
    if (s > 1.4f) s = 1.4f;
    const int target = static_cast<int>(g_FontBaseTall * s + 0.5f);

    HFont best = g_FontDefault;
    int bestTall = g_FontBaseTall;
    const char* names[] = { "DefaultFixedOutline", "DefaultFixed", "MenuLarge", "MenuSmall" };
    for (const char* n : names) {
        HFont f = FontByName(n);
        if (!f || !GetFontTall) continue;
        int tall = GetFontTall(g_Surface, f);
        if (tall <= 0) continue;
        int d = tall - target; if (d < 0) d = -d;
        int db = bestTall - target; if (db < 0) db = -db;
        if (d < db) {
            best = f;
            bestTall = tall;
        }
    }
    g_Font = best;
    // v0.6.0(第六十二轮): 缩放系数必须等于字体的**真实**字高比例.
    // 以前这里把 g_UIScale 再夹一遍 0.8~1.4: 引擎字体高度是固定像素, 万一只能取到
    // 36px 而目标是 33px, 夹成 1.4 就等于"框按 33px 画、字按 36px 画", 文字比框大
    // 7%, 长标签("Pro (No Vision)")会顶出按钮. 现在只留 0.5~2.0 兜底, 框与字永远同比例.
    g_UIScale = (g_FontBaseTall > 0)
        ? static_cast<float>(bestTall) / static_cast<float>(g_FontBaseTall)
        : 1.0f;
    if (g_UIScale < 0.5f) g_UIScale = 0.5f;
    if (g_UIScale > 2.0f) g_UIScale = 2.0f;
}

// 弹窗高度(所有控件布局的基准): v0.4.0 因设置页新增"语音朗读"开关 + 音量滑条
// + 音色切换 由 380 增高到 500(2026-11-14); 第六十三轮界面配色行 +36 -> 566;
// 第六十五轮浓淡行 +36 -> 602; 第两百一十六轮语言行 +34 -> 636.
// 改这里就知道要同步 ProcessInput 的命中框.
#define P2DS_POPUP_H 636.0f

// 弹窗位置: 锚定在菜单栏正下方(无缝衔接), 随菜单栏移动; 菜单栏加宽后两者同宽对齐
void CalcPopupPos(int& px, int& py) {
    const int popW = S(480.0f);
    px = g_BarX;
    if (px < 0) px = 0;
    if (px + popW > g_ScrW) px = g_ScrW - popW;
    if (px < 0) px = 0;   // 屏幕比弹窗还窄(极小窗口): 至少贴左, 不整块跑到屏外
    const int popH = S(P2DS_POPUP_H);
    py = g_BarY + S(34.0f);   // 菜单栏底边, 弹窗边框上移 2px 与之重叠 => 无缝(随菜单栏竖直移动)
    if (py + popH > g_ScrH) py = g_ScrH - popH;   // 兜底: 屏幕过小时保证弹窗完整可见
    if (py < 0) py = 0;
    // v0.6.0(第六十二轮): 屏宽/屏高放不下整个设置面板时提示一次(每种分辨率各一次),
    // 否则每帧都打日志会刷屏.
    static int s_warnW = -1, s_warnH = -1;
    if ((g_ScrW < popW || g_ScrH < popH) && (s_warnW != g_ScrW || s_warnH != g_ScrH)) {
        s_warnW = g_ScrW;
        s_warnH = g_ScrH;
        ConsoleMsg("P2DS: WARNING: screen %dx%d is smaller than the settings panel %dx%d"
                   " - part of the UI will be clipped (raise the game resolution)\n",
                   g_ScrW, g_ScrH, popW, popH);
    }
}

// ============================================================================
// 版面几何(第六十二轮): 绘制与命中判定共用同一个来源
// 以前输入框/C 按钮/圆形按钮的矩形在"绘制""点击判定""原生编辑框定位"三处各算一遍,
// 数值一样但分辨率一变就容易漂; 现在统一从这里取 —— 看得见的地方 = 点得中的地方.
// 全部经过 S() 缩放, 所以任何分辨率/任何 UI 缩放下都成立.
// ============================================================================
void GetCircleButtonGeom(int& bx, int& by, int& radius) {
    radius = S(22.0f);
    const int margin = S(28.0f);
    bx = g_ScrW - margin - radius;
    by = g_ScrH - margin - radius;
}

// 聊天开关按钮: 圆形按钮左侧(留 gap 间距, 两个命中区不重叠)
void GetChatButtonGeom(int& cx, int& cy, int& r) {
    r = S(16.0f);
    const int margin = S(28.0f);
    const int gap = S(34.0f);
    cx = g_ScrW - margin - S(22.0f) - gap - r;
    cy = g_ScrH - margin - S(22.0f);
}

// 菜单栏右侧两个按钮: Settings 与 Path Editor(第百三十三轮, 玩家要一个和 p2ds_path_ui 一样的入口).
// 绘制(08_Draw)与命中判定(07_Input)都调这里, 改一处不会忘另一处.
void GetBarButtonsGeom(int& setX0, int& setY0, int& setX1, int& setY1,
                       int& pthX0, int& pthY0, int& pthX1, int& pthY1) {
    const int barW = S(480.0f), barH = S(34.0f);   // 与弹窗同宽
    const int x1 = g_BarX + barW, y1 = g_BarY + barH;
    setY0 = g_BarY + S(6.0f);
    setY1 = y1 - S(6.0f);
    setX1 = x1 - S(10.0f);
    setX0 = x1 - S(92.0f);
    pthY0 = setY0;
    pthY1 = setY1;
    pthX1 = setX0 - S(6.0f);
    pthX0 = pthX1 - S(108.0f);
}

// 对话输入框矩形(已扣掉看图模式右侧 Snap 按钮的宽度).
// 依赖 DrawChatOverlay 本帧写入的 g_ChatCard* —— 卡片还没画过就返回 false.
bool GetChatInputRect(int& ix0, int& iy0, int& ix1, int& iy1) {
    ix0 = iy0 = ix1 = iy1 = 0;
    if (g_ChatCardX1 <= g_ChatCardX0 || g_ChatCardY1 <= 0) return false;
    int tall = (GetFontTall && g_ChatFont) ? GetFontTall(g_Surface, g_ChatFont) : 16;
    if (tall <= 0) tall = 16;
    ix0 = g_ChatCardX0 + S(10.0f);
    ix1 = g_ChatCardX1 - S(10.0f);
    if (g_Vision) ix1 -= S(64.0f);   // 看图模式: 给"截图并发送"按钮让位(2026-08-23)
    iy0 = g_ChatCardY1 + S(6.0f);
    iy1 = iy0 + tall + S(12.0f);
    return (ix1 > ix0 && iy1 > iy0);
}

// 前向声明: ConVar 赋值函数(定义在后文的 ConVar 区块, 前面多处使用)
void SetVarString(ConVar* v, const char* value);

// 前向声明: 对话浮层与相关入口(定义在后文的聊天输出区块, 绘制钩子/输入处理使用)
void DrawChatOverlay();
void ChatCardDragPoll();       // 第百四十三轮: 聊天卡片拖动(定义在 15_Hud.inc 末尾, UiFrameTick 每帧调)
void PotatoTick();             // 第两百二十四轮: 土豆枪嘴部光(定义在 14g, 08_Draw 的 UiFrameTick 每帧调)
void ChatScrollBarPoll();      // 第百四十三轮第三批: 聊天卡片滚动条拖动(同上)
void DrawAsrBox();             // 语音输入悬浮框(v0.5.0: 录音/识别/结果); 定义同下
void DrawAutoHud();            // 自动游玩进度 HUD(v0.6.0: 阶段/轮次/最近动作); 定义同下
void DrawBusyHud();            // 普通模式工作状态条(第九十一轮: thinking / reading image / fetching page)
// 第百九十九轮(流式输出): 右上角思考窗口 + 聊天卡片下方的正文尾巴(定义在 P2dsUi_15_Hud.inc)
void DrawThinkingWindow();
void SampleScreenMetrics();    // 第百一十七轮: 屏幕尺寸/UI 缩放采样(精灵画到引擎 UI 之前时也要先有它)
void DrawWorldSprites();       // 世界坐标精灵(第七十三轮): 把 vmt 贴到世界坐标投影出来的屏幕矩形上
// 第百五十五轮(玩家 m03406): 屏幕 UI 模式 —— 定义在 14_Sprite.inc, 08_Draw 与 12_ChatInput 都比它早.
void DrawSpriteUiLayer();                  // 在 UiFrameTick 最后画, 压在所有自绘面板上面
void SpriteUiDragPoll();                   // 它自己的拖动(GetAsyncKeyState 边沿, 与聊天卡片同一套)
bool SpriteUiGetRect(int* out);            // out[0..3] = 屏幕矩形(不可见时 false)
bool SpriteUiCoversPoint(int mx, int my);  // 这个点是否落在它上面(拦鼠标 / 让面板让开)
void SpriteSaySet(const char* text);       // 第百五十六轮: p2ds_sprite say 的落点(秒数可选)
void DrawSpriteSayBubble();                // 第百五十六轮: 挂在精灵头顶的说话气泡
void SpriteUiPhysicsTick();                // 第百五十六轮: 甩出去之后的重力/反弹/摩擦
void SpriteBandFadeTick();                 // 第百六十二轮: 每帧推进各带不透明度(玩家 m02820)
bool SpritePlaceInFront(float dist);       // 第百五十八轮: 05_Settings 的三档开关要用(它比 14_Sprite 早)
void DrawChatButton();
// 第百三十三轮: 路线编辑器(开发者 UI). 定义在 14b_PathEditor.inc(14_Sprite 之后),
// 调用点在 08_Draw 的 UiFrameTick 与 15_Hud 的 PollChatInput(都比 14b 早), 所以在这里声明.
void PathEditorPoll();
void DrawPathEditor();
bool PathEditorIsOpen();
bool PathUiAteClick();      // 这一拍的点击被路线编辑器吃掉了
bool PathUiWantsMouse(int mx, int my);   // 光标压在编辑器面板上(第百三十三轮: 拦鼠标消息用)
void UiRebuildHitRects();                 // 主线程每帧重算"要拦的矩形"(12_ChatInput; 输入层只读它)
bool InputPatchSelfTest(int* outSize);    // 打上 IsButtonDown 补丁再立刻还原(12_ChatInput)
bool PathUiGetRect(int* out);             // 面板此刻可见时填 out[0..3] = x0,y0,x1,y1(14b 实现, 12 不能引 PathUiGeom)
bool PathUiWantsKeys();                  // 编辑器名字框在收键(键盘消息也不进游戏)
bool PathUiVisibleNow();                 // 面板此刻是否有可见的交互面(12_ChatInput 的探针要用)
void PathEditorOpen(bool on);
void CmdPathUi(const CCommand& args);
// 第百五十三轮: 情境面板(定义在 14d_ScenePanel.inc, 比 07/08/12/15 都晚, 所以在这里声明)
void DrawSceneZones();       // 第百六十一轮: 世界里的情境区域线框(定义在 14c, 08 比它早)
void ScenePanelPoll();
// 准星体系(第百六十四轮): 绘制在 08_Draw, 面板与命令在 14e
void DrawCrosshairMark();
void EntLabelTick();    // 第百八十一轮: 实体标签(客户端版 ent_text)的目标重选
void DrawEntLabel();    // 第百八十一轮: 在准星实体头顶贴类名 + 坐标
void CrossPanelPoll();
void DrawCrossPanel();
bool CrossPanelIsOpen();
void CrossPanelOpen(bool on);
bool CrossUiAteClick();
bool CrossUiVisibleNow();
bool CrossUiWantsMouse(int mx, int my);
bool CrossUiGetRect(int& x0, int& y0, int& x1, int& y1);
void CrossRegisterCmds(void* cvar);
void CrossUnregisterCmds(void* cvar);
void CrossDeleteCmds();
void CrossLoadFromDisk();
void CrossTextureReload();
void DrawScenePanel();
bool ScenePanelIsOpen();
bool SceneUiAteClick();
bool SceneUiWantsMouse(int mx, int my);
bool SceneUiGetRect(int* out);
bool SceneUiWantsKeys();
bool SceneUiVisibleNow();
void ScenePanelOpen(bool on);
void ScenePanelToggle();
void ScenePinSpriteForMap(const char* sceneName);   // 第百五十八轮: 14_Sprite 的 "p2ds_sprite pin" 要用(14c 比它晚)
void ToggleChatVisible();
// imagePath(v0.6.0): 非空时把这张图以 image_url 挂进本轮提问, 模型自己看图
// (自动游玩单跳看图; 读不出图 / 服务端拒图时 P2dsNet 自动退回纯文本重发一次)
// fromWatch(第百八十九轮): true = 这一问来自自动观察(不是玩家提问). 只有它会在窗口满
// 时改发"整理笔记"请求 —— 玩家自己的提问永远优先, 不能被笔记轮吞掉
void AskDeepSeek(const char* user, const char* imagePath = nullptr, bool fromWatch = false);
void PollChatInput();          // 对话输入框交互(钩子节流块调用)
void ClearChatContext();       // 清空上下文(浮层 + 历史轮次 + 开新会话文件)
void StopChatNow();           // 立即停止模型输出(2026-08-24): 同 Clear 的硬停但不清历史/浮层/输入框
void StartAutoPlay();         // 开启自动游玩(2026-08-24): 见 OnAutoPlayChanged
void StopAutoPlay();          // 结束自动游玩(2026-08-24): 硬停 + 恢复模型/普通历史 + 解锁输入
void SetAutoPlayAndSave(bool on);          // 设置页开关: 设 cvar 触发 OnAutoPlayChanged
void AutoPlayWatchStart();    // 输出结束 -> 启动静止观察(2026-08-24)
void AutoPlayShot();          // 静止/hold 结束 -> 自动截图(完成后发消息给 AI)
void PollAutoPlayWatch();     // 每帧观察轮询(挂 PollChat)
// (PollAsrResult 定义在匿名命名空间之外、PollChat 之前(与 PollVisionStep 同型, 见上条注记);
//  这里不要再声明, 否则匿名命名空间内多出一个同名内部函数 -> C2668 调用不明确, 2026-11-14)
void NotifyAutoShotFailed(const char* reason);   // 观察截图失败/超时 -> 通知 AI(2026-08-24+)
// 玩家插话(v0.6.0): 自动游玩中回车不再被吞 —— 空闲立刻问, 忙则排队
bool AskInterject(const char* text);
void PollQueuedInterject();
bool QueueHold(const char* plusCmd, float secs, bool allowDup = false);   // hold 队列公共入口(<<A:>>/p2ds_hold 共用, 2026-08-24; allowDup=瞬时动作连写串行化, 2026-08-24+)
bool GetLocalViewAngles(float* pitch, float* yaw);     // 本地玩家视角(QAngle, <<A:look>> 用)
int  ProcessAutoPlayActions(const char* reply, char* result, size_t cap);   // <<A:>> 动作解析执行
void AddChatLine(bool fromUser, const char* text);   // 聊天浮层加一行(定义在聊天输出区块)
void SwitchHistoryMode(bool vision);                 // 识图/文本模式切换历史(定义见 ClearChatContext 后)
void SnapSendScreenshot();        // 看图模式"截图并发送"按钮(定义见 RequestScreenshot 后)
bool RequestScreenshot(const char* name);   // 截图请求(定义在后; autoplay 观察回环先调用, 2026-08-24)
// (PollVisionStep 声明在 P2dsUI.hpp 的 p2dsui 命名空间——定义在匿名命名空间之外,
//  与 PollChat 同作用域, 2026-08-23 曾因声明放错作用域导致 LNK2001)
void OpenDeepSeekPlatform();   // 设置页链接(ProcessInput 调用, 定义在命令回调区)
void UpdatePromptsFiles();     // 设置页按钮: 删旧运行时提示词/关卡描述并重新释放(2026-08-21)
// 读运行时系统提示词, 缺失写内嵌版(UpdatePromptsFiles 用).
// mode: -1=按当前 g_AutoPlay 选择(autoplay 模式用 autoplay 版, 2026-08-24),
//       0=强制主版(system_prompt.txt), 1=强制 autoplay 版(system_prompt_autoplay.txt)
char* LoadSystemPrompt(int mode = -1);   // 返回 malloc 的整段提示词(调用方 free), 长度按内容定

// 说话热键行(设置页, v0.5.0): 文本框宽度随文字实时收放 + 右侧 Clear 按钮.
// 命中测试(ProcessInput)与绘制(DrawPopup)共用同一份几何, 两处永远一致.
// (定义在 DeepSeek 对话浮层的 CharW/CharWRealF 之后 -- 那里才有文本度量工具)
// 按指定字体量宽(第两百一十七轮): 画中文时用的是 g_ChatFont, 量宽也必须用它.
int  TextWidthFontEx(const char* text, int tall, HFont font);

// 量一行"要画出来的字"的宽度(第两百一十七轮): DrawTextWith 会先 Tr() 再换字体,
// 所以量宽也必须量 Tr 之后那一串、并且用它真正会被画出来的字体. 原来各处直接调
// TextWidthFont()(固定 g_Font) —— 中文行量出来偏窄, 卡片/输入框末尾几个字被裁.
// 引擎给不出宽度(字体没链接该字形)时退回 LangTextWidthApprox 的估宽.
int MeasureUiText(const char* text, int tall) {
    if (!text || !text[0]) return 0;
    const int safeTall = (tall > 0) ? tall : 16;
    const char* shown = text;
    HFont font = g_Font;
    if (g_Lang != P2DS_LANG_EN) {
        shown = Tr(text);
        font = UiFont();
    }
    int w = (font && g_Surface) ? TextWidthFontEx(shown, safeTall, font) : 0;
    if (w <= 0) w = LangTextWidthApprox(shown, safeTall);
    return w;
}

void VoiceKeyBoxLabel(char* out, size_t cap);
void GetVoiceKeyRowGeometry(int px, char* label, size_t cap,
                            int& boxX0, int& boxX1, int& clrX0, int& clrX1);

// ============================================================================
// 绘制辅助
// ============================================================================
void DrawFilledCircle(int cx, int cy, int radius, Color clr) {
    const int r2 = radius * radius;
    DrawSetColor(g_Surface, clr.r, clr.g, clr.b, clr.a);
    for (int y = -radius; y <= radius; ++y) {
        int x = static_cast<int>(std::sqrt(static_cast<float>(r2 - y * y)) + 0.5f);
        DrawLine(g_Surface, cx - x, cy + y, cx + x, cy + y);
    }
}

void DrawRect(int x0, int y0, int x1, int y1, Color clr) {
    DrawSetColor(g_Surface, clr.r, clr.g, clr.b, clr.a);
    DrawFilledRect(g_Surface, x0, y0, x1, y1);
}

void DrawTextWith(HFont font, int x, int y, Color clr, const char* text) {
    if (!font) return;
    // 第两百零九轮: 中文模式(默认)先把这一句过 Tr(), 再把"默认界面字体"整层换成浮层字体
    // —— 中文字形只在浮层字体里有. 卡片本来就传 g_ChatFont, 条件不成立, 不受影响.
    if (g_Lang != P2DS_LANG_EN) {
        text = Tr(text);
        if (font == g_Font && g_ChatFont) font = g_ChatFont;
    }
    DrawSetTextFont(g_Surface, font);
    DrawSetTextColor(g_Surface, clr);
    DrawColoredText(g_Surface, font, x, y, clr.r, clr.g, clr.b, clr.a, "%s", text);
}

void DrawText(int x, int y, Color clr, const char* text) {
    DrawTextWith(g_Font, x, y, clr, text);
}

// ============================================================================
// 图标纹理(像素内嵌于 DLL, DrawSetTextureRGBA 上传)
//
// 注意: IsTextureIDValid 对未上传的纹理也会返回非零值(实测 257),
// 不能作为"已上传"的判断依据; 改用 DrawGetTextureSize 的尺寸判断.
// ============================================================================
bool IconEnsureUploaded() {
    if (!g_Surface || !DrawSetTextureRGBA) return false;
    if (g_IconTexture == -1) {
        g_IconTexture = CreateNewTextureID(g_Surface, true);
        if (g_IconTexture == -1) return false;
    }

    // 尺寸正确 = 已上传成功
    int tw = 0, th = 0;
    if (DrawGetTextureSize) {
        DrawGetTextureSize(g_Surface, g_IconTexture, tw, th);
        if (tw == kP2dsIconW && th == kP2dsIconH) {
            return true;
        }
    }

    // 未上传(或失效): 节流重传
    ULONGLONG now = GetTickCount64();
    if (now - g_LastIconTryTick < 1000) return false;
    g_LastIconTryTick = now;

    DrawSetTextureRGBA(g_Surface, g_IconTexture, kP2dsIconPixels, kP2dsIconW, kP2dsIconH);
    return true;   // 上传后即尝试绘制
}

// ============================================================================
// p2ds_content 目录与设置持久化
// ============================================================================
void InitContentDir() {
    char exe[MAX_PATH] = {0};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    char* slash = strrchr(exe, '\\');
    if (slash) *(slash + 1) = 0;

    snprintf(g_ContentDir, sizeof(g_ContentDir), "%sp2ds_content", exe);
    snprintf(g_ConvDir, sizeof(g_ConvDir), "%s\\conversations", g_ContentDir);

    CreateDirectoryA(g_ContentDir, nullptr);   // 已存在则忽略
    CreateDirectoryA(g_ConvDir, nullptr);
    // 第百七十六轮(玩家 m04260「加一个我们自己创建的插件文件夹 并且权限最高」): 插件自己的素材目录 ——
    // 玩家把 vmt/vtf 放这儿就行, 不用往 portal2 / portal2_dlc* 里塞. 查找顺序里它排第一(见 SpriteFindFile).
    char matDir[MAX_PATH];
    snprintf(matDir, sizeof(matDir), "%s\\materials", g_ContentDir);
    CreateDirectoryA(matDir, nullptr);
    snprintf(matDir, sizeof(matDir), "%s\\materials\\p2ds", g_ContentDir);
    CreateDirectoryA(matDir, nullptr);
}

// ============================================================================
// 官方地图清单(v0.6.0, 2026-11-14)
//
// 为什么: 用户实测"把这张图切到 BGMAP", AI 答"关卡列表里没有 bgmap" —— 它看的是
// 我们内嵌的 116 份关卡描述清单(只有战役/合作关), 而 bgmap.bsp 真实存在于
// portal2_dlc3\maps\. 地图名散落在 portal2\maps 与 portal2_dlc1/2/3\maps
// (少数官方关就在 dlc 目录), 所以启动时扫一遍, 去重后:
//   - 追加一行 [可用地图名 ...] 到本关第一次提问的提问尾部(见 AskDeepSeek);
//   - 写进 p2ds_content\files\available_maps.txt, AI 可用 <<R:available_maps.txt>> 读.
// 只扫一层 *.bsp, 不进子目录(workshop 里几万个, 扫了既慢又没用).
// ============================================================================
