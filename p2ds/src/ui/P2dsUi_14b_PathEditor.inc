// ============================================================================
// 第百三十三轮(玩家 m07894): 路线编辑器(开发者专用).
//
// 只在主菜单 / 暂停里开(那里引擎把鼠标交给我们, 与聊天按钮同一套:
// GetCursorPosition 取坐标, GetAsyncKeyState(VK_LBUTTON) 取点击). 进出口是
// p2ds_path_ui 命令; 手上没有鼠标时所有功能仍然有控制台命令, 这个面板只是
// 把 p2ds_path 那些动作摆成一张能点的表.
//
// 绘制全部走本插件现成的 2D 原语(UiFrameTick 那条括号里画), 不新建 VGUI 面板,
// 也不碰引擎自己的绘制会话 —— 这是第百一十七~一百二十九轮那串 HUD 事故的底线.
// 动作本身一律委托给 SpritePathCommand, 与命令行走同一份实现(不复制语义).
// ============================================================================
bool  g_PathUiOpen       = false;
int   g_PathUiSel        = -1;      // 选中的点(0 基), -1 = 没选
int   g_PathUiScroll     = 0;       // 点列表顶部是第几个
int   g_PathUiFileSel    = -1;      // 选中的路线文件
int   g_PathUiFileScroll = 0;
bool  g_PathUiEditOn     = false;   // 名字输入框有焦点
char  g_PathUiEdit[64]   = { 0 };
char  g_PathUiMsg[192]   = { 0 };
DWORD g_PathUiMsgTick    = 0;
bool  g_PathUiPrevLbtn   = false;
bool  g_PathUiAteClick   = false;   // 这一拍的点击被面板吃了(下面的菜单栏/聊天按钮就不再响应)
// 第百三十三轮(玩家 m08108 "不能拖动少了自由度"): 面板位置 + 标题栏拖动状态.
// 没拖过就居中; 拖过之后按屏幕坐标记住(只活在本次运行里, 与菜单栏位置一致的做法).
int   g_PathUiX = 0, g_PathUiY = 0;
bool  g_PathUiPosSet   = false;
bool  g_PathUiDragging = false;
int   g_PathUiDragDX = 0, g_PathUiDragDY = 0;
// 第百三十三轮(玩家 m08229 "按下按钮的同时 顺手把菜单栏隐藏了"): 打开编辑器时把菜单栏(连它挂着的
// 设置弹窗)收起来, 让屏幕立刻换画面; 记一下是不是我们收的, 关编辑器时只还原自己收的那一次.
// 第百三十三轮(玩家 m08631 "滚动条有点窄 希望可以鼠标拖动"): 0 = 没拖, 1 = 文件表, 2 = 点列表;
// g_PathUiSbGrab 是按下点落在滑块内部的位置(像素), 拖动时滑块不会突然跳到鼠标上.
int   g_PathUiSbDrag = 0;
int   g_PathUiSbGrab = 0;
unsigned char g_PathUiKeyPrev[256] = { 0 };
unsigned long long g_PathUiKeyNext[256] = { 0 };   // 按住重复的下一次发放时刻
char  g_PathUiNames[128][64];
int   g_PathUiNameCount  = 0;
DWORD g_PathUiNamesTick  = 0;

enum {
    PU_LOAD = 1, PU_DELFILE, PU_SAVE, PU_EXPORT,
    PU_REC, PU_PLAY, PU_STOP, PU_ADD, PU_DELPT, PU_CLEAR,
    PU_TMINUS, PU_TPLUS, PU_MODE, PU_CLOSE,
    PU_STOPPT, PU_GO        // 第百三十八轮(玩家 m00825): 停靠点 / 从停靠点继续
};

struct PathUiBtn { const char* label; int x0, y0, x1, y1; int action; };
PathUiBtn g_PathUiBtn[24];
int g_PathUiBtnCount = 0;
struct PathUiRow { int x0, y0, x1, y1; int index; int kind; };   // kind 0 = 文件, 1 = 点
PathUiRow g_PathUiRow[48];
int g_PathUiRowCount = 0;

struct PathUiGeom {
    int px, py, pw, ph;
    int listX0, listX1, listY0, listY1;
    int ptX0, ptX1, ptY0, ptY1;
    int rowH, btnY1, btnY2;
    int listRows, ptRows;               // 两个列表各能放几行(算出后把整段高度平均分给每行, 不留空白条)
    int nameX0, nameY0, nameX1, nameY1;
    int msgY;
};
PathUiGeom g_PathUiGeom;

void PathUiSay(const char* text) {
    snprintf(g_PathUiMsg, sizeof(g_PathUiMsg), "%s", text ? text : "");
    g_PathUiMsgTick = GetTickCount();
}

void PathUiRefreshNames() {
    g_PathUiNameCount = SpritePathEnumFiles(g_PathUiNames, 128);
    if (g_PathUiFileSel >= g_PathUiNameCount) g_PathUiFileSel = g_PathUiNameCount - 1;
    g_PathUiNamesTick = GetTickCount();
}

// 版面只算一次, 绘制与命中用同一份(和数据面板的 GetUiColorRowGeom 一个思路).
void PathUiLayout() {
    PathUiGeom& g = g_PathUiGeom;
    g.pw = S(940.0f);
    g.ph = S(560.0f);
    if (g.pw > g_ScrW - S(40.0f)) g.pw = g_ScrW - S(40.0f);
    if (g.ph > g_ScrH - S(40.0f)) g.ph = g_ScrH - S(40.0f);
    if (g.pw < S(320.0f)) g.pw = S(320.0f);
    if (g.ph < S(240.0f)) g.ph = S(240.0f);
    // 位置: 没拖过就居中(玩家 m08108: 默认位置可以), 拖过就按记住的坐标, 并始终夹进屏幕
    if (!g_PathUiPosSet) {
        g_PathUiX = (g_ScrW - g.pw) / 2;
        g_PathUiY = (g_ScrH - g.ph) / 2;
    }
    const int maxX = (g_ScrW - g.pw > 0) ? g_ScrW - g.pw : 0;
    const int maxY = (g_ScrH - g.ph > 0) ? g_ScrH - g.ph : 0;
    if (g_PathUiX < 0) g_PathUiX = 0;
    if (g_PathUiX > maxX) g_PathUiX = maxX;
    if (g_PathUiY < 0) g_PathUiY = 0;
    if (g_PathUiY > maxY) g_PathUiY = maxY;
    g.px = g_PathUiX;
    g.py = g_PathUiY;
    g.listX0 = g.px + S(14.0f);
    int leftW = S(252.0f);
    if (leftW > g.pw / 3) leftW = g.pw / 3;
    g.listX1 = g.listX0 + leftW;
    g.listY0 = g.py + S(56.0f);
    g.listY1 = g.py + g.ph - S(130.0f);
    g.ptX0   = g.listX1 + S(14.0f);
    g.ptX1   = g.px + g.pw - S(14.0f);
    g.ptY0   = g.listY0;
    g.ptY1   = g.listY1;
    g.rowH   = S(20.0f);
    if (g.rowH < 12) g.rowH = 12;
    g.btnY1  = g.listY1 + S(8.0f);
    g.btnY2  = g.btnY1 + S(26.0f);
    g.nameY0 = g.py + g.ph - S(64.0f);
    g.nameY1 = g.nameY0 + S(24.0f);
    g.nameX0 = g.px + S(14.0f);
    g.nameX1 = g.px + g.pw - S(14.0f);
    g.msgY   = g.py + g.ph - S(32.0f);
}

void PathUiAddBtn(const char* label, int x, int y, int w, int action) {
    if (g_PathUiBtnCount >= 24) return;
    PathUiBtn& b = g_PathUiBtn[g_PathUiBtnCount++];
    b.label  = label;
    b.x0     = x;
    b.y0     = y;
    b.x1     = x + w;
    b.y1     = y + S(22.0f);
    b.action = action;
}

// 按钮与可见行(绘制和点击共用, 每帧重建一次).
void PathUiBuildWidgets() {
    PathUiLayout();
    const PathUiGeom& g = g_PathUiGeom;
    g_PathUiBtnCount = 0;
    g_PathUiRowCount = 0;
    int x = g.listX0;
    // 标题栏右上角的关闭按钮: 玩家 m08074 "没有关闭按钮"
    PathUiAddBtn("X", g.px + g.pw - S(30.0f), g.py + S(3.0f), S(24.0f), PU_CLOSE);
    PathUiAddBtn("Load",   x, g.btnY1, S(58.0f), PU_LOAD);    x += S(64.0f);
    PathUiAddBtn("Del",    x, g.btnY1, S(48.0f), PU_DELFILE); x += S(54.0f);
    PathUiAddBtn("Save",   x, g.btnY1, S(56.0f), PU_SAVE);
    x = g.ptX0;
    PathUiAddBtn("Rec",    x, g.btnY1, S(46.0f), PU_REC);     x += S(52.0f);
    PathUiAddBtn("Play",   x, g.btnY1, S(50.0f), PU_PLAY);    x += S(56.0f);
    PathUiAddBtn("Stop",   x, g.btnY1, S(50.0f), PU_STOP);    x += S(56.0f);
    PathUiAddBtn("Add",    x, g.btnY1, S(46.0f), PU_ADD);     x += S(52.0f);
    PathUiAddBtn("Del pt", x, g.btnY1, S(58.0f), PU_DELPT);   x += S(64.0f);
    if (x + S(56.0f) < g.ptX1) { PathUiAddBtn("Clear", x, g.btnY1, S(54.0f), PU_CLEAR); x += S(60.0f); }
    // 第百三十八轮(玩家 m00825): Go = 从停靠点继续走; Stop pt = 把选中的点标成/取消停靠点(标签显示当前状态)
    if (x + S(56.0f) < g.ptX1) { PathUiAddBtn("Go", x, g.btnY1, S(50.0f), PU_GO); x += S(56.0f); }
    if (x + S(56.0f) < g.ptX1) {
        static char s_stopLbl[48];
        const bool selStop = (g_PathUiSel >= 0 && g_PathUiSel < g_SpritePathCount && g_SpritePath[g_PathUiSel].stop != 0);
        snprintf(s_stopLbl, sizeof(s_stopLbl), Tr("Stop pt: %s"), selStop ? Tr("ON") : Tr("off"));
        PathUiAddBtn(s_stopLbl, x, g.btnY1, S(76.0f), PU_STOPPT);
    }
    x = g.ptX0;
    PathUiAddBtn("t -0.05", x, g.btnY2, S(64.0f), PU_TMINUS); x += S(70.0f);
    PathUiAddBtn("t +0.05", x, g.btnY2, S(64.0f), PU_TPLUS);  x += S(70.0f);
    // 模式按钮直接显示当前值(玩家 m08253: 默认不循环, 但要看得见现在是什么状态) ——
    // 静态缓冲, 每帧重建时指针不变, 按钮里存的是指针.
    static char s_modeLbl[40];
    snprintf(s_modeLbl, sizeof(s_modeLbl), Tr("Mode: %s"),
             Tr(SpritePathModeName(g_SpritePathMode)));
    PathUiAddBtn(s_modeLbl, x, g.btnY2, S(104.0f), PU_MODE);  x += S(110.0f);
    PathUiAddBtn("Export",  x, g.btnY2, S(64.0f), PU_EXPORT); x += S(70.0f);
    if (x + S(56.0f) < g.ptX1) PathUiAddBtn("Close", x, g.btnY2, S(56.0f), PU_CLOSE);

    // 左列: 路线文件(每帧重建, 名字表 1 秒刷一次就够)
    if (g_PathUiNamesTick == 0 || GetTickCount() - g_PathUiNamesTick > 1000u) PathUiRefreshNames();
    // 行数四舍五入, 再把整段高度平均分给每一行: 玩家 m08598 "最后下面的一列永远是空的" ——
    // 原来 floor(H/rowH) 只在顶部铺满, 底部剩下大半行的空白条; 现在行一直铺到 listY1/ptY1,
    // 每行高度最多差 1 像素, 文字位置不变.
    const int listH = g.listY1 - g.listY0;
    const int ptH   = g.ptY1 - g.ptY0;
    int fileRows = (listH > 0) ? (listH + g.rowH / 2) / g.rowH : 1;
    int ptRows   = (ptH > 0) ? (ptH + g.rowH / 2) / g.rowH : 1;
    if (fileRows < 1) fileRows = 1;
    if (ptRows < 1) ptRows = 1;
    g_PathUiGeom.listRows = fileRows;
    g_PathUiGeom.ptRows   = ptRows;
    const bool fileMore = g_PathUiNameCount > fileRows;
    const bool ptMore   = g_SpritePathCount > ptRows;
    if (g_PathUiFileScroll > g_PathUiNameCount - fileRows) g_PathUiFileScroll = g_PathUiNameCount - fileRows;
    if (g_PathUiFileScroll < 0) g_PathUiFileScroll = 0;
    for (int i = 0; i < fileRows && g_PathUiFileScroll + i < g_PathUiNameCount; ++i) {
        if (g_PathUiRowCount >= 48) break;
        PathUiRow& r = g_PathUiRow[g_PathUiRowCount++];
        r.index = g_PathUiFileScroll + i;
        r.kind  = 0;
        r.x0    = g.listX0;
        r.x1    = g.listX1 - (fileMore ? S(16.0f) : 0);   // 有滚动条时给条子让位
        r.y0    = g.listY0 + (i * listH) / fileRows;
        r.y1    = g.listY0 + ((i + 1) * listH) / fileRows;
    }
    if (g_PathUiScroll > g_SpritePathCount - ptRows) g_PathUiScroll = g_SpritePathCount - ptRows;
    if (g_PathUiScroll < 0) g_PathUiScroll = 0;
    for (int i = 0; i < ptRows && g_PathUiScroll + i < g_SpritePathCount; ++i) {
        if (g_PathUiRowCount >= 48) break;
        PathUiRow& r = g_PathUiRow[g_PathUiRowCount++];
        r.index = g_PathUiScroll + i;
        r.kind  = 1;
        r.x0    = g.ptX0;
        r.x1    = g.ptX1 - (ptMore ? S(16.0f) : 0);
        r.y0    = g.ptY0 + (i * ptH) / ptRows;
        r.y1    = g.ptY0 + ((i + 1) * ptH) / ptRows;
    }
}

// 滚动条几何: 画它、点它、拖它必须是同一份数, 否则按下去会跳(玩家 m08631).
// kind 0 = 文件表, 1 = 点列表. shown=false 表示内容没超出可见行, 这条不画也点不到.
struct PathUiSb {
    bool shown;
    int  tx0, tx1, ty0, ty1;      // 轨道
    int  trackH, thumbH;          // 轨道高 / 滑块高
    int  thumbY0, thumbY1;        // 滑块
    int  scrollMax;               // 能滚的总行数
};
PathUiSb PathUiSbGeom(int kind) {
    PathUiSb s;
    s.shown = false;
    s.tx0 = 0; s.tx1 = 0; s.ty0 = 0; s.ty1 = 0;
    s.trackH = 0; s.thumbH = 0; s.thumbY0 = 0; s.thumbY1 = 0; s.scrollMax = 0;
    const PathUiGeom& g = g_PathUiGeom;
    const int total = (kind == 0) ? g_PathUiNameCount : g_SpritePathCount;
    const int rows  = (kind == 0) ? g.listRows : g.ptRows;
    const int y0    = (kind == 0) ? g.listY0 : g.ptY0;
    const int y1    = (kind == 0) ? g.listY1 : g.ptY1;
    const int x1    = (kind == 0) ? g.listX1 : g.ptX1;
    s.tx0 = x1 - S(14.0f);        // 宽 S(11)(玩家 m08631: 原来 5 像素太窄, 抓不住)
    s.tx1 = x1 - S(3.0f);
    s.ty0 = y0 + S(2.0f);
    s.ty1 = y1 - S(2.0f);
    s.trackH = s.ty1 - s.ty0;
    if (rows <= 0 || total <= rows || s.trackH < S(20.0f)) return s;
    s.shown     = true;
    s.scrollMax = total - rows;
    int th = s.trackH * rows / total;
    if (th < S(20.0f)) th = S(20.0f);
    if (th > s.trackH) th = s.trackH;
    s.thumbH  = th;
    const int scroll = (kind == 0) ? g_PathUiFileScroll : g_PathUiScroll;
    s.thumbY0 = s.ty0 + ((s.scrollMax > 0) ? (s.trackH - th) * scroll / s.scrollMax : 0);
    s.thumbY1 = s.thumbY0 + th;
    return s;
}

// 把列表滚到"滑块顶端落在 thumbTop"的位置(拖动的唯一落点逻辑).
void PathUiSbScrollTo(int kind, int thumbTop) {
    const PathUiSb s = PathUiSbGeom(kind);
    if (!s.shown || s.scrollMax <= 0) return;
    const int travel = s.trackH - s.thumbH;
    int y = thumbTop;
    if (y < s.ty0) y = s.ty0;
    if (y > s.ty0 + travel) y = s.ty0 + travel;
    int scroll = (travel > 0) ? (y - s.ty0) * s.scrollMax / travel : 0;
    if (scroll < 0) scroll = 0;
    if (scroll > s.scrollMax) scroll = s.scrollMax;
    if (kind == 0) g_PathUiFileScroll = scroll;
    else           g_PathUiScroll     = scroll;
}

// 鼠标落在哪条滚动条上(0 = 都没落在), 以及按下去时滑块内部的那一点.
int PathUiSbHit(int mx, int my, int* grab) {
    for (int kind = 0; kind < 2; ++kind) {
        const PathUiSb s = PathUiSbGeom(kind);
        if (!s.shown) continue;
        if (mx < s.tx0 || mx > s.tx1) continue;
        if (my < s.ty0 || my > s.ty1) continue;
        const bool onThumb = (my >= s.thumbY0 && my <= s.thumbY1);
        if (grab) *grab = onThumb ? (my - s.thumbY0) : (s.thumbH / 2);
        PathUiSbScrollTo(kind, onThumb ? s.thumbY0 : my - s.thumbH / 2);
        return kind + 1;
    }
    return 0;
}

// 名字框内容: 有字就用它, 没字回落到当前路线名(再没有就是空).
const char* PathUiNameText() {
    if (g_PathUiEdit[0]) return g_PathUiEdit;
    return g_SpritePathName;
}

void PathUiRun(int action) {
    const char* v[4] = { nullptr, nullptr, nullptr, nullptr };
    char num[16];
    char msg[128];
    switch (action) {
    case PU_LOAD: {
        const char* nm = (g_PathUiFileSel >= 0 && g_PathUiFileSel < g_PathUiNameCount)
                         ? g_PathUiNames[g_PathUiFileSel] : PathUiNameText();
        if (!nm || !nm[0]) { PathUiSay("pick a route on the left first"); return; }
        if (SpritePathLoad(nm)) {
            g_PathUiEdit[0] = 0;
            g_PathUiSel = (g_SpritePathCount > 0) ? 0 : -1;
            PathUiSay("loaded");
        } else PathUiSay("load failed (see console)");
        break; }
    case PU_DELFILE: {
        const char* nm = (g_PathUiFileSel >= 0 && g_PathUiFileSel < g_PathUiNameCount)
                         ? g_PathUiNames[g_PathUiFileSel] : PathUiNameText();
        if (!nm || !nm[0]) { PathUiSay("pick a route on the left first"); return; }
        SpritePathDelete(nm);
        g_PathUiNamesTick = 0;          // 立刻重扫列表
        PathUiSay("deleted");
        break; }
    case PU_SAVE: {
        const char* nm = PathUiNameText();
        if (SpritePathSave((nm && nm[0]) ? nm : nullptr)) {
            g_PathUiNamesTick = 0;
            PathUiSay("saved as .p2dp");
        } else PathUiSay("save failed (see console)");
        break; }
    case PU_EXPORT: {
        const char* nm = PathUiNameText();
        if (SpritePathExport((nm && nm[0]) ? nm : nullptr)) PathUiSay("exported .inc (paste it into the source)");
        else PathUiSay("export failed (see console)");
        break; }
    case PU_REC: {
        // 录制被拒(精灵没开)时 g_SpritePathRecord 仍是 false —— 不能一句话都说成"停了并存过".
        const bool wasRec = g_SpritePathRecord;
        v[0] = "record";
        SpritePathCommand(1, v);
        if (g_SpritePathRecord)      PathUiSay("recording - walk the route, press Rec again to stop");
        else if (wasRec)             PathUiSay("stopped and saved");
        else                         PathUiSay("cannot record: the sprite is off (p2ds_sprite 1 first)");
        break; }
    case PU_PLAY:
        v[0] = "play";
        SpritePathCommand(1, v);
        PathUiSay(g_SpritePathOn ? "walking"
                  : (g_SpritePathCount < 2 ? "nothing to play - record or load a route first"
                                           : "did not start (see console)"));
        break;
    case PU_STOP:     v[0] = "stop";   SpritePathCommand(1, v); PathUiSay("stopped in place"); break;
    case PU_ADD:      v[0] = "add";    SpritePathCommand(1, v); PathUiSay("point added where you stand"); break;
    case PU_CLEAR:    v[0] = "clear";  SpritePathCommand(1, v); g_PathUiSel = -1; PathUiSay("points cleared"); break;
    case PU_DELPT: {
        if (g_PathUiSel < 0 || g_PathUiSel >= g_SpritePathCount) { PathUiSay("pick a point on the right first"); return; }
        snprintf(num, sizeof(num), "%d", g_PathUiSel + 1);
        v[0] = "del"; v[1] = num;
        SpritePathCommand(2, v);
        if (g_PathUiSel >= g_SpritePathCount) g_PathUiSel = g_SpritePathCount - 1;
        PathUiSay("point removed");
        break; }
    case PU_TMINUS:
    case PU_TPLUS: {
        if (g_PathUiSel < 0 || g_PathUiSel >= g_SpritePathCount) { PathUiSay("pick a point on the right first"); return; }
        SpritePathPoint& p = g_SpritePath[g_PathUiSel];
        const float was = p.t;
        float t = p.t + ((action == PU_TPLUS) ? 0.05f : -0.05f);
        if (t < 0.0f) t = 0.0f;   // 0 = 这一段瞬移(第百三十三轮: t == 0 就是瞬移)
        if (t > kSpritePathMaxT) t = kSpritePathMaxT;
        p.t = t;
        snprintf(msg, sizeof(msg), Tr("point %d: %.2f s -> %.2f s%s"), g_PathUiSel + 1, (double)was, (double)t,
                 (t <= 0.0f) ? Tr(" (instant jump)") : "");
        PathUiSay(msg);
        break; }
    case PU_MODE:
        g_SpritePathMode = (g_SpritePathMode + 1) % 3;
        snprintf(msg, sizeof(msg), Tr("mode %s"), Tr(SpritePathModeName(g_SpritePathMode)));
        PathUiSay(msg);
        break;
    case PU_STOPPT: {
        if (g_PathUiSel < 0 || g_PathUiSel >= g_SpritePathCount) { PathUiSay("pick a point on the right first"); return; }
        SpritePathPoint& p = g_SpritePath[g_PathUiSel];
        p.stop = p.stop ? 0 : 1;
        snprintf(msg, sizeof(msg), Tr("point %d: stop point %s (%d in this route)"), g_PathUiSel + 1,
                 p.stop ? Tr("on") : Tr("off"), SpritePathStopCount());
        PathUiSay(msg);
        break; }
    case PU_GO: {
        const bool wasHeld = g_SpritePathHeld;
        v[0] = "go";
        SpritePathCommand(1, v);
        if (wasHeld)                          PathUiSay("continuing from the stop point");
        else if (!g_SpritePathOn)             PathUiSay("not walking - press Play first");
        else                                  PathUiSay("not waiting at a stop point");
        break; }
    case PU_CLOSE:
        PathEditorOpen(false);   // 第百五十三轮第二批: 与命令/右上角 X 走同一条路(打一行 closed, 复位状态)
        break;
    default: break;
    }
}

bool PathUiHitButton(int mx, int my) {
    for (int i = 0; i < g_PathUiBtnCount; ++i) {
        const PathUiBtn& b = g_PathUiBtn[i];
        if (mx >= b.x0 && mx <= b.x1 && my >= b.y0 && my <= b.y1) return true;
    }
    return false;
}

// 标题栏(整条, 按钮除外): 拖这里搬面板
bool PathUiHitTitle(int mx, int my) {
    const PathUiGeom& g = g_PathUiGeom;
    if (mx < g.px || mx > g.px + g.pw) return false;
    if (my < g.py || my > g.py + S(26.0f)) return false;
    return !PathUiHitButton(mx, my);
}

bool PathUiClick(int mx, int my) {
    for (int i = 0; i < g_PathUiBtnCount; ++i) {
        const PathUiBtn& b = g_PathUiBtn[i];
        if (mx < b.x0 || mx > b.x1 || my < b.y0 || my > b.y1) continue;
        PathUiRun(b.action);
        return true;
    }
    for (int i = 0; i < g_PathUiRowCount; ++i) {
        const PathUiRow& r = g_PathUiRow[i];
        if (mx < r.x0 || mx > r.x1 || my < r.y0 || my > r.y1) continue;
        if (r.kind == 0) { g_PathUiFileSel = r.index; return true; }
        g_PathUiSel = r.index;
        return true;
    }
    const PathUiGeom& g = g_PathUiGeom;
    if (my >= g.nameY0 && my <= g.nameY1 && mx >= g.nameX0 && mx <= g.nameX1) {
        g_PathUiEditOn = true;
        // 聊天输入框是原生 EDIT 控件, 它拿着 Win32 焦点时我们的键盘轮询收不到字符 —— 先把焦点还给游戏窗口
        g_ChatInputFocused = false;
        if (s_GameWindow) SetFocus(s_GameWindow);
        if (!g_PathUiEdit[0]) snprintf(g_PathUiEdit, sizeof(g_PathUiEdit), "%s", g_SpritePathName);
        return true;
    }
    // 面板里点空白: 没收焦点, 但不把点击漏给下面的聊天按钮
    return (mx >= g.px && mx <= g.px + g.pw && my >= g.py && my <= g.py + g.ph);
}

bool PathUiKeyEdge(int vk) {
    if (vk <= 0 || vk >= 256) return false;
    const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    const bool edge = down && !g_PathUiKeyPrev[vk];
    g_PathUiKeyPrev[vk] = down ? 1 : 0;
    return edge;
}
// 长按重复(玩家 m03276): 首次立即, 之后 400 ms 延迟 + 每 33 ms 一个, 与聊天栏手感接近.
bool PathUiKeyRepeat(int vk) {
    if (vk <= 0 || vk >= 256) return false;
    const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    const ULONGLONG now = GetTickCount64();
    if (!down) {
        g_PathUiKeyPrev[vk] = 0;
        g_PathUiKeyNext[vk] = 0;
        return false;
    }
    if (!g_PathUiKeyPrev[vk]) {
        g_PathUiKeyPrev[vk] = 1;
        g_PathUiKeyNext[vk] = now + 400;
        return true;
    }
    if (now < g_PathUiKeyNext[vk]) return false;
    g_PathUiKeyNext[vk] = now + 33;
    return true;
}

// 虚拟键 -> 文件名合法字符: 键状态里补 Shift / CapsLock 后走 ToAscii, 再按白名单过滤
// (字母一律小写, 与之前的写法一致; 只收 a-z 0-9 _ -).
char PathUiKeyToChar(int vk) {
    BYTE ks[256];
    ZeroMemory(ks, sizeof(ks));
    if (GetAsyncKeyState(VK_SHIFT) & 0x8000) ks[VK_SHIFT] = 0x80;
    if (GetAsyncKeyState(VK_CONTROL) & 0x8000) ks[VK_CONTROL] = 0x80;
    if (GetAsyncKeyState(VK_MENU) & 0x8000) ks[VK_MENU] = 0x80;
    if (GetKeyState(VK_CAPITAL) & 1) ks[VK_CAPITAL] = 0x01;
    const UINT sc = MapVirtualKeyA((UINT)vk, MAPVK_VK_TO_VSC);
    WORD out[4] = { 0, 0, 0, 0 };
    const int n = ToAscii((UINT)vk, sc, ks, out, 0);
    if (n < 1) return 0;
    char ch = (char)(out[0] & 0xFF);
    if (ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32);
    const bool legal = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
    return legal ? ch : 0;
}

// 名字输入: 只收字母 / 数字 / _ / -(文件名合法字符), 回车收工, Esc 放弃.
void PathUiPollEdit() {
    size_t len = strlen(g_PathUiEdit);
    if (PathUiKeyEdge(VK_ESCAPE)) { g_PathUiEditOn = false; return; }
    if (PathUiKeyEdge(VK_RETURN)) { g_PathUiEditOn = false; return; }
    if (PathUiKeyRepeat(VK_BACK) && len > 0) { g_PathUiEdit[len - 1] = 0; return; }
    char add = 0;
    if (PathUiKeyRepeat(VK_SPACE)) add = '_';
    if (!add) {
        // Shift+- 应该是 _ (玩家 m03210 在 scene 面板报的那个毛病, 这里同一份写法):
        // 字符交给 ToAscii 算, 只留文件名合法的那几个字符.
        static const int kKeys[] = {
            'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M',
            'N', 'O', 'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z',
            '0', '1', '2', '3', '4', '5', '6', '7', '8', '9',
            VK_OEM_MINUS, VK_SUBTRACT
        };
        for (int i = 0; i < (int)(sizeof(kKeys) / sizeof(kKeys[0])); ++i) {
            if (!PathUiKeyRepeat(kKeys[i])) continue;
            add = PathUiKeyToChar(kKeys[i]);
            if (add) break;
        }
    }
    if (!add) return;
    if (len + 1 >= sizeof(g_PathUiEdit)) return;
    g_PathUiEdit[len]     = add;
    g_PathUiEdit[len + 1] = 0;
}

// 面板此刻是否有可见的交互面(玩家 m08074: 面板开着的时候设置/聊天也得能用).
bool PathUiVisibleNow() {
    if (!g_PathUiOpen) return false;
    if (!ButtonsVisible()) return false;      // 游玩中: 面板留着, 但不画也不吃输入
    if (g_PopupOpen) return false;            // 我们的设置弹窗打开时让位, 否则它就压在弹窗上面
    if (g_ScrW <= 0 || g_ScrH <= 0) return false;
    return true;
}

// 玩家 m08652: 光标压在面板上时, 点击与滚轮不能再漏进游戏(否则会点到暂停菜单背后的按钮).
// 只看上一帧算好的面板矩形, 够精确: 面板位置只在拖动标题栏时变, 而那时鼠标正在拖面板本身.
bool PathUiWantsMouse(int mx, int my) {
    if (!PathUiVisibleNow()) return false;
    const PathUiGeom& g = g_PathUiGeom;
    return (mx >= g.px && mx <= g.px + g.pw && my >= g.py && my <= g.py + g.ph);
}

// 第百三十三轮第六轮: 12_ChatInput 不能引用 PathUiGeom(14b 才定义), 所以这里给一个纯矩形出口.
bool PathUiGetRect(int* out) {
    if (!out || !PathUiVisibleNow()) return false;
    const PathUiGeom& g = g_PathUiGeom;
    out[0] = g.px; out[1] = g.py; out[2] = g.px + g.pw; out[3] = g.py + g.ph;
    return true;
}

// 名字框在收键的时候, 键盘消息也不该进游戏(否则打进去的字会触发绑定键).
bool PathUiWantsKeys() {
    return PathUiVisibleNow() && g_PathUiEditOn;
}

void PathEditorPoll() {
    g_PathUiAteClick = false;                 // 每帧清: 只有面板真的吃掉的那一拍才算
    if (!PathUiVisibleNow()) {
        g_PathUiPrevLbtn = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        g_PathUiSbDrag   = 0;
        return;
    }
    PathUiBuildWidgets();
    const bool lbtn = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    const bool click = lbtn && !g_PathUiPrevLbtn;
    g_PathUiPrevLbtn = lbtn;
    // 只吃落在面板里的点击: 面板外的点击照常交给菜单栏/聊天按钮(PathUiClick 只在自己矩形内返回 true)
    // 第百五十五轮: 屏幕 UI 精灵压在本面板上面, 落在它身上的点击归它拖动, 这里不许再当成面板点击
    if (click && !SpriteUiCoversPoint(g_MouseX, g_MouseY)) {
        int grab = 0;
        const int sb = PathUiSbHit(g_MouseX, g_MouseY, &grab);
        if (sb > 0) {
            g_PathUiSbDrag = sb;
            g_PathUiSbGrab = grab;
            PathUiBuildWidgets();          // 滚动位置刚变过, 行表立刻跟上
            g_PathUiAteClick = true;
        } else if (PathUiHitTitle(g_MouseX, g_MouseY)) {
            g_PathUiDragging = true;
            g_PathUiDragDX   = g_MouseX - g_PathUiGeom.px;
            g_PathUiDragDY   = g_MouseY - g_PathUiGeom.py;
            g_PathUiAteClick = true;
        } else {
            g_PathUiAteClick = PathUiClick(g_MouseX, g_MouseY);
        }
    }
    // 按住滚动条拖: 鼠标可以移出列表, 松手才结束
    if (g_PathUiSbDrag > 0) {
        if (lbtn) {
            PathUiSbScrollTo(g_PathUiSbDrag - 1, g_MouseY - g_PathUiSbGrab);
            PathUiBuildWidgets();
        } else {
            g_PathUiSbDrag = 0;
        }
        g_PathUiAteClick = true;
    }
    // 拖着标题栏: 面板跟着鼠标走(鼠标可以移出面板, 松手才结束)
    if (g_PathUiDragging) {
        if (lbtn) {
            g_PathUiPosSet = true;
            g_PathUiX = g_MouseX - g_PathUiDragDX;
            g_PathUiY = g_MouseY - g_PathUiDragDY;
            PathUiBuildWidgets();       // 位置变了, 按钮/行表立刻跟着搬
        } else {
            g_PathUiDragging = false;
        }
        g_PathUiAteClick = true;
    }
    // 滚轮: 只在面板上滚, 并且只滚光标所在的列表
    if (g_WheelDelta != 0) {
        const PathUiGeom& g = g_PathUiGeom;
        if (g_MouseX >= g.px && g_MouseX <= g.px + g.pw && g_MouseY >= g.py && g_MouseY <= g.py + g.ph) {
            const int step = (g_WheelDelta < 0) ? 3 : -3;
            if (g_MouseX >= g.listX0 && g_MouseX <= g.listX1 && g_MouseY >= g.listY0 && g_MouseY <= g.listY1) {
                g_PathUiFileScroll += step;
            } else if (g_MouseX >= g.ptX0 && g_MouseX <= g.ptX1 && g_MouseY >= g.ptY0 && g_MouseY <= g.ptY1) {
                g_PathUiScroll += step;
            }
            g_WheelDelta = 0;
        }
    }
    if (g_ChatInputFocused) g_PathUiEditOn = false;   // 聊天输入框拿到焦点: 名字框让位
    if (g_PathUiEditOn) PathUiPollEdit();
}

bool PathUiAteClick() { return g_PathUiAteClick; }

void PathEditorOpen(bool on) {
    g_PathUiOpen = on;
    g_PathUiPrevLbtn = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    g_PathUiEditOn = false;
    g_PathUiSbDrag = 0;
    g_PathUiNamesTick = 0;
    if (on) {
        // 第百五十三轮第二批(玩家 m03095): 两个面板都是全屏浮层, 同时开只会互相压着 ->
        // 打开一个就把另一个收掉, 顺序固定(先关对方再亮自己).
        if (ScenePanelIsOpen()) ScenePanelOpen(false);
        g_PopupOpen = false;   // 先收菜单栏: 按下去就要看得见变化(玩家 m08229)
        g_PathUiSel = (g_SpritePathCount > 0) ? 0 : -1;
        g_PathUiScroll = 0;
        g_PathUiFileScroll = 0;
        g_PathUiEdit[0] = 0;
        PathUiSay("developer route editor: pick a route on the left, edit points on the right");
        ConsoleMsg("P2DS: path: editor open (main menu / pause only; p2ds_path_ui 0 or p2ds_path_panel 0 closes it)\n");
    } else {
        // 第百五十三轮第二批(玩家 m03095): 关闭面板不再把菜单栏弹回来 ——
        // 原来只有"命令关闭"会还、面板里的 Close/X 不会, 同一件事两种结果. 现在都不还.
        ConsoleMsg("P2DS: path: editor closed\n");
    }
}

bool PathEditorIsOpen() { return g_PathUiOpen; }

// p2ds_path_ui [0|1]: 不带参数 = 开关. 只在主菜单/暂停里能看能点(那里引擎把鼠标交给我们),
// 游玩中打开不会崩, 只是看不见 —— 退出暂停就出现.
void CmdPathUi(const CCommand& args) {
    if (args.ArgC() >= 2) {
        const char* a = args.Arg(1);
        const bool off = a && (a[0] == '0' || _stricmp(a, "off") == 0 || _stricmp(a, "false") == 0);
        PathEditorOpen(!off);
        return;
    }
    PathEditorOpen(!g_PathUiOpen);
}

void DrawPathEditor() {
    if (!PathUiVisibleNow()) return;
    if (!g_Surface) return;
    PathUiBuildWidgets();
    const PathUiGeom& g = g_PathUiGeom;
    int tall = (GetFontTall && UiFont()) ? GetFontTall(g_Surface, UiFont()) : S(15.0f);
    if (tall <= 0) tall = S(15.0f);
    const Color textCol  = UiRgb(232, 236, 242, 240);
    const Color dimCol   = UiRgb(150, 160, 172, 220);
    const Color accent   = g_Pal.accent;
    const Color rowSel   = UiWithAlpha(g_Pal.hover, 110);
    const Color rowBg    = UiWithAlpha(g_Pal.fieldBg, 150);
    const Color fieldBg  = UiRgb(16, 18, 22, 235);
    // 背后压暗一层, 面板文字才看得清(只在主菜单/暂停里出现, 不挡游玩)
    DrawRect(0, 0, g_ScrW, g_ScrH, UiRgb(0, 0, 0, 120));
    DrawRect(g.px, g.py, g.px + g.pw, g.py + g.ph, UiWithAlpha(g_Pal.popupBg, 250));
    // 标题栏底色恒定: 悬停不再提亮(玩家 m08141: 提亮会盖住标题文字, 拖动区不该抢视觉)
    DrawRect(g.px, g.py, g.px + g.pw, g.py + S(26.0f), UiWithAlpha(g_Pal.barBg, 250));
    DrawRect(g.px, g.py, g.px + g.pw, g.py + 1, accent);
    char line[256];
    snprintf(line, sizeof(line), Tr("p2ds_path - route editor   (developer)"));
    DrawText(g.px + S(12.0f), g.py + S(5.0f), textCol, line);
    snprintf(line, sizeof(line), Tr("%s   %s   %d point(s)   mode %s"),
             g_SpritePathName[0] ? g_SpritePathName : Tr("(unnamed)"),
             g_SpritePathRecord ? Tr("RECORDING") : (g_SpritePathHeld ? Tr("holding at a stop") : (g_SpritePathOn ? Tr("walking") : Tr("stopped"))),
             g_SpritePathCount, Tr(SpritePathModeName(g_SpritePathMode)));
    DrawText(g.px + S(300.0f), g.py + S(5.0f), accent, line);
    // 表头顺带写清"现在看到的是第几到第几"(玩家 m08598: 底下还有东西要看得出来)
    {
        const int shown = (g_PathUiNameCount < g.listRows) ? g_PathUiNameCount : g.listRows;
        snprintf(line, sizeof(line), Tr("routes: %d  (%d-%d)"),
                 g_PathUiNameCount, (shown > 0) ? g_PathUiFileScroll + 1 : 0, g_PathUiFileScroll + shown);
    }
    DrawText(g.listX0, g.py + S(34.0f), dimCol, line);
    {
        const int shown = (g_SpritePathCount < g.ptRows) ? g_SpritePathCount : g.ptRows;
        snprintf(line, sizeof(line), Tr("points: %d/%d  (%d-%d)"),
                 g_SpritePathCount, kSpritePathMax, (shown > 0) ? g_PathUiScroll + 1 : 0, g_PathUiScroll + shown);
    }
    DrawText(g.ptX0, g.py + S(34.0f), dimCol, line);
    // 列表底
    DrawRect(g.listX0, g.listY0, g.listX1, g.listY1, fieldBg);
    DrawRect(g.ptX0, g.ptY0, g.ptX1, g.ptY1, fieldBg);
    for (int i = 0; i < g_PathUiRowCount; ++i) {
        const PathUiRow& r = g_PathUiRow[i];
        const bool sel = (r.kind == 0) ? (r.index == g_PathUiFileSel) : (r.index == g_PathUiSel);
        if (sel) DrawRect(r.x0, r.y0, r.x1, r.y1, rowSel);
        else if ((i & 1) == 0) DrawRect(r.x0, r.y0, r.x1, r.y1, rowBg);
        if (r.kind == 0) {
            char kind[8];
            const int bytes = SpritePathFileBytes(g_PathUiNames[r.index], kind, sizeof(kind));
            snprintf(line, sizeof(line), "%s  %s %d B", g_PathUiNames[r.index], kind, bytes);
            DrawText(r.x0 + S(6.0f), r.y0 + S(2.0f), sel ? textCol : UiRgb(200, 206, 214, 230), line);
        } else {
            const SpritePathPoint& p = g_SpritePath[r.index];
            const bool cur = (g_SpritePathOn && r.index == g_SpritePathCur);
            snprintf(line, sizeof(line), "#%d  %.1f, %.1f, %.1f   %.2f s%s%s%s",
                     r.index + 1, p.x, p.y, p.z, p.t,
                     p.teleport ? "  [tp]" : "",
                     p.stop ? "  [stop]" : "",
                     cur ? "  <- walking" : "");
            const Color rowText = cur ? accent : (p.stop ? UiRgb(255, 196, 80, 240) : (sel ? textCol : UiRgb(200, 206, 214, 230)));
            DrawText(r.x0 + S(6.0f), r.y0 + S(2.0f), rowText, line);
        }
    }
    // 滚动条: 只有内容超出可见行时才画(玩家 m08598 "要么把这个补上, 要么做一个指示表示底下还有东西").
    // 几何来自 PathUiSbGeom, 与拖动/命中同一份; 鼠标在滑块上或正在拖时提亮(玩家 m08631 要能拖).
    for (int kind = 0; kind < 2; ++kind) {
        const PathUiSb s = PathUiSbGeom(kind);
        if (!s.shown) continue;
        const bool hot = (g_PathUiSbDrag == kind + 1) ||
                         (g_MouseX >= s.tx0 && g_MouseX <= s.tx1 && g_MouseY >= s.thumbY0 && g_MouseY <= s.thumbY1);
        DrawRect(s.tx0, s.ty0, s.tx1, s.ty1, UiRgb(44, 48, 56, 220));
        DrawRect(s.tx0, s.thumbY0, s.tx1, s.thumbY1, hot ? UiWithAlpha(accent, 255) : UiWithAlpha(accent, 200));
        // 第百三十九轮第二批(玩家 m00976 "为path编辑器的滚动条加一个亮点代表精灵运行路径点到哪了"):
        // 轨道上那道亮条 = 精灵此刻的目标点(g_SpritePathCur)在整条路线里的位置. 只在滚动条存在时画 ——
        // 路线短到一屏放得下时, 当前点那一行本来就是高亮的, 不需要第二套指示.
        if (kind == 1 && g_SpritePathCount > 0 && (g_SpritePathOn || g_SpritePathHeld)) {
            int my0 = s.ty0;
            if (g_SpritePathCount > 1) my0 = s.ty0 + (s.trackH - 1) * g_SpritePathCur / (g_SpritePathCount - 1);
            const int mh = S(3.0f);
            if (my0 > s.ty1 - mh) my0 = s.ty1 - mh;
            if (my0 < s.ty0)      my0 = s.ty0;
            DrawRect(s.tx0 - S(2.0f), my0, s.tx1 + S(2.0f), my0 + mh, UiWithAlpha(accent, 255));
        }
    }
    // 按钮
    for (int i = 0; i < g_PathUiBtnCount; ++i) {
        const PathUiBtn& b = g_PathUiBtn[i];
        const bool hot = (g_MouseX >= b.x0 && g_MouseX <= b.x1 && g_MouseY >= b.y0 && g_MouseY <= b.y1);
        DrawRect(b.x0, b.y0, b.x1, b.y1, hot ? UiWithAlpha(g_Pal.hover, 200) : UiWithAlpha(g_Pal.idleFill, 220));
        DrawRect(b.x0, b.y0, b.x1, b.y0 + 1, hot ? accent : g_Pal.idleBd);
        DrawText(b.x0 + S(8.0f), b.y0 + (S(22.0f) - tall) / 2, textCol, b.label);
    }
    // 名字框
    DrawRect(g.nameX0, g.nameY0, g.nameX1, g.nameY1,
             g_PathUiEditOn ? UiWithAlpha(g_Pal.hover, 190) : UiWithAlpha(g_Pal.inputBg, 240));
    DrawRect(g.nameX0, g.nameY0, g.nameX0 + 2, g.nameY1, g_PathUiEditOn ? accent : g_Pal.idleBd);
    snprintf(line, sizeof(line), Tr("save as: %s"), PathUiNameText());
    const int nbX = g.nameX0 + S(8.0f);
    const int nbY = g.nameY0 + (S(24.0f) - tall) / 2;
    DrawText(nbX, nbY, textCol, line);
    if (g_PathUiEditOn) {
        // 光标画成竖条并按 530 ms 闪 —— 不能用 "_"(玩家 m03255: 与真的下划线分不清)
        if ((GetTickCount64() / 530) % 2 == 0) {
            const int nbW = MeasureUiText(line, tall);
            DrawRect(nbX + nbW + S(1.0f), nbY, nbX + nbW + S(3.0f), nbY + tall, textCol);
        }
    } else {
        const int nbW = MeasureUiText(line, tall);
        DrawText(nbX + nbW + S(6.0f), nbY, dimCol, "(click to type, Enter to confirm)");
    }
    if (g_PathUiMsg[0] && GetTickCount() - g_PathUiMsgTick < 4000u) {
        DrawText(g.px + S(14.0f), g.msgY, accent, g_PathUiMsg);
    } else {
        DrawText(g.px + S(14.0f), g.msgY, dimCol,
                 "Rec = walk it | Play = walks it | Add = point here | Stop pt = wait there | Go = carry on | X closes");
    }
}
