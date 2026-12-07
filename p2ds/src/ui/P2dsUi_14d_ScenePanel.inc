// ============================================================================
// 14d 情境面板(p2ds_scene_panel): 情境系统的可视化入口
//
// 玩家 m02892: 「之后我们写UI界面 这样在UI测试相当于测试命令 但更方便」.
// 定位与 14b 的路线编辑器一样: 只在主菜单/暂停里能看能点(那里引擎把鼠标交给我们),
// 游玩中打开不会崩, 只是看不见 —— 退出暂停就出现.
//
// 面板能做的(和命令面等价, 第百五十三轮第一版):
//   新建/删除情境 · 开/关 · 试跑 · 存盘/读盘 · 记角点 A/B ·
//   加五种条件(zone/map/timer/look/speed, 用默认参数) · 删最后一条条件 ·
//   加三种动作(cmd/sprite/warp, 文本用面板底部的输入行敲) · 删最后一个动作 ·
//   Pin(把精灵此刻坐标记成这张图的"进图摆一次", 与 p2ds_scene_pin / p2ds_sprite pin 同一件事)
// 参数不在面板里细调(那是下一版), 仍然用 p2ds_scene_set / p2ds_scene_when 改.
//
// 面板直接改内存里的 g_Scenes(与路线编辑器改 g_SpritePath 同一做法), 但不写盘 ——
// 写盘只有 p2ds_scene_save 一个出口(玩家 m02853: 「随便操作一下就把文件改掉了」).
// ============================================================================

bool g_SceneUiOpen     = false;
int  g_SceneUiSel      = -1;
int  g_SceneUiScroll   = 0;
bool g_SceneUiEditOn   = false;
char g_SceneUiEdit[kSceneTextLen] = { 0 };
int  g_SceneUiEditMode = 0;      // 0 名字 / 1 地图名 / 2 cmd / 3 sprite / 4 warp
bool g_SceneUiPrevLbtn = false;
bool g_SceneUiAteClick = false;
int  g_SceneUiX = 0, g_SceneUiY = 0;
bool g_SceneUiPosSet   = false;
bool g_SceneUiDragging = false;
int  g_SceneUiDragDX = 0, g_SceneUiDragDY = 0;
bool g_SceneUiSbDrag = false;      // 按住列表右侧滚动条
int  g_SceneUiSbGrab = 0;          // 按下滑块内部的那一点
unsigned char g_SceneUiKeyPrev[256] = { 0 };
unsigned long long g_SceneUiKeyNext[256] = { 0 };   // 按住重复的下一次发放时刻
char g_SceneUiSay[128] = { 0 };

enum {
    SU_NEW = 1, SU_DEL, SU_ON, SU_OFF, SU_TEST, SU_SAVE, SU_LOAD,
    SU_MARKA, SU_MARKB,
    SU_CZONE, SU_CMAP, SU_CTIMER, SU_CLOOK, SU_CSPEED, SU_DELCOND,
    SU_ACMD, SU_ASPRITE, SU_AWARP, SU_DELACT,
    SU_PIN,
    SU_UP, SU_DOWN, SU_CLOSE
};

struct SceneUiBtn { const char* label; int x0, y0, x1, y1; int action; };
SceneUiBtn g_SceneUiBtn[32];
int g_SceneUiBtnCount = 0;

struct SceneUiRow { int x0, y0, x1, y1; int index; };
SceneUiRow g_SceneUiRow[16];
int g_SceneUiRowCount = 0;

struct SceneUiGeom {
    int px, py, pw, ph;
    int listX0, listY0, listX1, listY1, rowH, rows;
    int detX0, detY0, detX1;
    int btn1Y, btn2Y, btn3Y, msgY;
    int editX0, editY0, editX1, editY1;
};
SceneUiGeom g_SceneUiGeom = { 0 };

void SceneUiSay(const char* text) {
    snprintf(g_SceneUiSay, sizeof(g_SceneUiSay), "%s", text ? text : "");
}

void SceneUiLayout() {
    SceneUiGeom& g = g_SceneUiGeom;
    g.pw = S(940.0f);
    g.ph = S(560.0f);
    if (g.pw > g_ScrW - S(40.0f)) g.pw = g_ScrW - S(40.0f);
    if (g.ph > g_ScrH - S(40.0f)) g.ph = g_ScrH - S(40.0f);
    if (g.pw < S(320.0f)) g.pw = S(320.0f);
    if (g.ph < S(240.0f)) g.ph = S(240.0f);
    if (!g_SceneUiPosSet) {
        g_SceneUiX = (g_ScrW - g.pw) / 2;
        g_SceneUiY = (g_ScrH - g.ph) / 2;
    }
    const int maxX = (g_ScrW - g.pw > 0) ? g_ScrW - g.pw : 0;
    const int maxY = (g_ScrH - g.ph > 0) ? g_ScrH - g.ph : 0;
    if (g_SceneUiX < 0) g_SceneUiX = 0;
    if (g_SceneUiX > maxX) g_SceneUiX = maxX;
    if (g_SceneUiY < 0) g_SceneUiY = 0;
    if (g_SceneUiY > maxY) g_SceneUiY = maxY;
    g.px = g_SceneUiX;
    g.py = g_SceneUiY;

    // 版面与 14b 路线编辑器同一套基准(玩家 m03119「scene 的界面和 path 风格统一下」):
    // 同样的 940x560 / 14 边距 / 20 行高 / 22 高按钮 / 底部 24 高输入行 + 底边提示行.
    g.listX0 = g.px + S(14.0f);
    int leftW = S(252.0f);
    if (leftW > g.pw / 3) leftW = g.pw / 3;
    g.listX1 = g.listX0 + leftW;
    g.listY0 = g.py + S(56.0f);
    g.listY1 = g.py + g.ph - S(170.0f);
    g.rowH   = S(20.0f);
    if (g.rowH < 12) g.rowH = 12;
    g.rows   = (g.listY1 - g.listY0) / g.rowH;
    if (g.rows < 4) g.rows = 4;

    g.detX0 = g.listX1 + S(14.0f);
    g.detY0 = g.listY0;
    g.detX1 = g.px + g.pw - S(14.0f);

    g.btn1Y = g.py + g.ph - S(148.0f);
    g.btn2Y = g.py + g.ph - S(120.0f);
    g.btn3Y = g.py + g.ph - S(92.0f);

    g.editX0 = g.px + S(14.0f);
    g.editY0 = g.py + g.ph - S(64.0f);
    g.editX1 = g.px + g.pw - S(14.0f);
    g.editY1 = g.editY0 + S(24.0f);
    g.msgY   = g.py + g.ph - S(32.0f);
}

// 列表右侧滚动条: 几何与绘制/拖动共用一份, 与 14b 的 PathUiSbGeom 同款.
struct SceneUiSb {
    bool shown;
    int tx0, tx1, ty0, ty1, trackH, thumbH, thumbY0, thumbY1, scrollMax;
};

SceneUiSb SceneUiSbGeom() {
    SceneUiSb s;
    s.shown = false;
    s.tx0 = 0; s.tx1 = 0; s.ty0 = 0; s.ty1 = 0;
    s.trackH = 0; s.thumbH = 0; s.thumbY0 = 0; s.thumbY1 = 0; s.scrollMax = 0;
    const SceneUiGeom& g = g_SceneUiGeom;
    s.tx0 = g.listX1 - S(14.0f);
    s.tx1 = g.listX1 - S(3.0f);
    s.ty0 = g.listY0 + S(2.0f);
    s.ty1 = g.listY1 - S(2.0f);
    s.trackH = s.ty1 - s.ty0;
    if (g.rows <= 0 || g_SceneCount <= g.rows || s.trackH < S(20.0f)) return s;
    s.shown     = true;
    s.scrollMax = g_SceneCount - g.rows;
    int th = s.trackH * g.rows / g_SceneCount;
    if (th < S(20.0f)) th = S(20.0f);
    if (th > s.trackH) th = s.trackH;
    s.thumbH = th;
    int scroll = g_SceneUiScroll;
    if (scroll < 0) scroll = 0;
    if (scroll > s.scrollMax) scroll = s.scrollMax;
    s.thumbY0 = s.ty0 + ((s.scrollMax > 0) ? (s.trackH - th) * scroll / s.scrollMax : 0);
    s.thumbY1 = s.thumbY0 + th;
    return s;
}

void SceneUiSbScrollTo(int thumbTop) {
    const SceneUiSb s = SceneUiSbGeom();
    if (!s.shown || s.scrollMax <= 0) return;
    const int travel = s.trackH - s.thumbH;
    int y = thumbTop;
    if (y < s.ty0) y = s.ty0;
    if (y > s.ty0 + travel) y = s.ty0 + travel;
    int scroll = (travel > 0) ? (y - s.ty0) * s.scrollMax / travel : 0;
    if (scroll < 0) scroll = 0;
    if (scroll > s.scrollMax) scroll = s.scrollMax;
    g_SceneUiScroll = scroll;
}

bool SceneUiSbHit(int mx, int my) {
    const SceneUiSb s = SceneUiSbGeom();
    if (!s.shown) return false;
    if (mx < s.tx0 || mx > s.tx1) return false;
    if (my < s.ty0 || my > s.ty1) return false;
    const bool onThumb = (my >= s.thumbY0 && my <= s.thumbY1);
    g_SceneUiSbGrab = onThumb ? (my - s.thumbY0) : (s.thumbH / 2);
    SceneUiSbScrollTo(onThumb ? s.thumbY0 : my - s.thumbH / 2);
    g_SceneUiSbDrag = true;
    return true;
}

void SceneUiAddBtn(int x, int y, int w, const char* label, int action) {
    if (g_SceneUiBtnCount >= 32) return;
    SceneUiBtn& b = g_SceneUiBtn[g_SceneUiBtnCount++];
    b.label  = label;
    b.x0     = x;
    b.y0     = y;
    b.x1     = x + w;
    b.y1     = y + S(22.0f);
    b.action = action;
}

void SceneUiBuildWidgets() {
    SceneUiLayout();
    g_SceneUiBtnCount = 0;
    g_SceneUiRowCount = 0;
    const SceneUiGeom& g = g_SceneUiGeom;

    // 左列: 情境列表(滚动条在 SceneUiSbGeom 里, 与 path 一样靠拖动/滚轮)
    const int maxScroll = (g_SceneCount > g.rows) ? (g_SceneCount - g.rows) : 0;
    if (g_SceneUiScroll > maxScroll) g_SceneUiScroll = maxScroll;
    if (g_SceneUiScroll < 0) g_SceneUiScroll = 0;
    for (int i = 0; i < g.rows && g_SceneUiRowCount < 16; ++i) {
        const int si = g_SceneUiScroll + i;
        if (si >= g_SceneCount) break;
        SceneUiRow& r = g_SceneUiRow[g_SceneUiRowCount++];
        r.index = si;
        r.x0 = g.listX0;
        r.y0 = g.listY0 + i * g.rowH;
        r.x1 = g.listX1;
        r.y1 = r.y0 + g.rowH - 2;
    }
    const int navY = g.btn1Y;   // 与右列第一排按钮同一条基线
    SceneUiAddBtn(g.listX0, navY, S(52.0f), "Up", SU_UP);
    SceneUiAddBtn(g.listX0 + S(58.0f), navY, S(52.0f), "Down", SU_DOWN);

    // 右列: 三排按钮(与 path 的按钮同高同色; 从底部往上排, 任何分辨率都不会压住详情)
    const int gap = S(6.0f);
    int x = g.detX0;
    SceneUiAddBtn(x, g.btn1Y, S(60.0f), "New", SU_NEW);     x += S(60.0f) + gap;
    SceneUiAddBtn(x, g.btn1Y, S(58.0f), "Del", SU_DEL);     x += S(58.0f) + gap;
    SceneUiAddBtn(x, g.btn1Y, S(50.0f), "On", SU_ON);       x += S(50.0f) + gap;
    SceneUiAddBtn(x, g.btn1Y, S(50.0f), "Off", SU_OFF);     x += S(50.0f) + gap;
    SceneUiAddBtn(x, g.btn1Y, S(60.0f), "Test", SU_TEST);   x += S(60.0f) + gap;
    SceneUiAddBtn(x, g.btn1Y, S(62.0f), "Save", SU_SAVE);   x += S(62.0f) + gap;
    SceneUiAddBtn(x, g.btn1Y, S(62.0f), "Load", SU_LOAD);  x += S(62.0f) + gap;
    SceneUiAddBtn(x, g.btn1Y, S(56.0f), "Pin", SU_PIN);

    x = g.detX0;
    SceneUiAddBtn(x, g.btn2Y, S(74.0f), "Mark A", SU_MARKA);   x += S(74.0f) + gap;
    SceneUiAddBtn(x, g.btn2Y, S(74.0f), "Mark B", SU_MARKB);   x += S(74.0f) + gap;
    SceneUiAddBtn(x, g.btn2Y, S(66.0f), "+ Zone", SU_CZONE);   x += S(66.0f) + gap;
    SceneUiAddBtn(x, g.btn2Y, S(66.0f), "+ Map", SU_CMAP);     x += S(66.0f) + gap;
    SceneUiAddBtn(x, g.btn2Y, S(74.0f), "+ Timer", SU_CTIMER); x += S(74.0f) + gap;
    SceneUiAddBtn(x, g.btn2Y, S(70.0f), "+ Look", SU_CLOOK);   x += S(70.0f) + gap;
    SceneUiAddBtn(x, g.btn2Y, S(76.0f), "+ Speed", SU_CSPEED);

    x = g.detX0;
    SceneUiAddBtn(x, g.btn3Y, S(66.0f), "+ Cmd", SU_ACMD);      x += S(66.0f) + gap;
    SceneUiAddBtn(x, g.btn3Y, S(74.0f), "+ Sprite", SU_ASPRITE); x += S(74.0f) + gap;
    SceneUiAddBtn(x, g.btn3Y, S(66.0f), "+ Warp", SU_AWARP);    x += S(66.0f) + gap;
    SceneUiAddBtn(x, g.btn3Y, S(78.0f), "- Cond", SU_DELCOND);  x += S(78.0f) + gap;
    SceneUiAddBtn(x, g.btn3Y, S(70.0f), "- Act", SU_DELACT);
    SceneUiAddBtn(g.detX1 - S(58.0f), g.btn3Y, S(58.0f), "Close", SU_CLOSE);

    // 右上角 X: 位置与尺寸跟 14b 一致(标题栏的点击先判按钮, 所以它一定点得到)
    SceneUiAddBtn(g.px + g.pw - S(30.0f), g.py + S(3.0f), S(24.0f), "X", SU_CLOSE);
}

// 把某个虚拟键翻成 ASCII 可打印字符: 键状态里补上 Shift / Ctrl / Alt / CapsLock,
// 再走 ToAscii —— 这样 Shift+- 是 _, CapsLock 打开时字母是大写(与 WM_CHAR 一致).
char SceneUiKeyToChar(int vk) {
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
    const char ch = (char)(out[0] & 0xFF);
    if (ch < 0x20 || ch > 0x7E) return 0;
    return ch;
}
bool SceneUiKeyEdge(int vk) {
    if (vk <= 0 || vk >= 256) return false;
    const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    const bool edge = down && !g_SceneUiKeyPrev[vk];
    g_SceneUiKeyPrev[vk] = down ? 1 : 0;
    return edge;
}
// 长按重复(玩家 m03276): 我们自己在帧里采样, 不走窗口的自动重复, 所以第一次之后
// 要自己补节奏 —— 首次立即, 之后 400 ms 延迟 + 每 33 ms 一个, 与聊天栏的手感接近.
bool SceneUiKeyRepeat(int vk) {
    if (vk <= 0 || vk >= 256) return false;
    const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    const ULONGLONG now = GetTickCount64();
    if (!down) {
        g_SceneUiKeyPrev[vk] = 0;
        g_SceneUiKeyNext[vk] = 0;
        return false;
    }
    if (!g_SceneUiKeyPrev[vk]) {
        g_SceneUiKeyPrev[vk] = 1;
        g_SceneUiKeyNext[vk] = now + 400;
        return true;
    }
    if (now < g_SceneUiKeyNext[vk]) return false;
    g_SceneUiKeyNext[vk] = now + 33;
    return true;
}

void SceneUiPollEdit() {
    size_t len = strlen(g_SceneUiEdit);
    if (SceneUiKeyEdge(VK_ESCAPE)) { g_SceneUiEditOn = false; SceneUiSay("cancelled"); return; }
    if (SceneUiKeyEdge(VK_RETURN)) { g_SceneUiEditOn = false; return; }
    if (SceneUiKeyRepeat(VK_BACK) && len > 0) { g_SceneUiEdit[len - 1] = 0; return; }
    char add = 0;
    if (SceneUiKeyRepeat(VK_SPACE)) add = ' ';
    if (!add) {
        // 逐个可打印键取边沿, 字符本身交给 ToAscii 算 —— 我们自己在帧里采样, 走不到 WM_CHAR 那条路,
        // 所以 Shift / CapsLock 必须自己喂进键状态(玩家 m03210: 输入 _ 一直是 -).
        static const int kKeys[] = {
            'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M',
            'N', 'O', 'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z',
            '0', '1', '2', '3', '4', '5', '6', '7', '8', '9',
            VK_OEM_1, VK_OEM_2, VK_OEM_3, VK_OEM_4, VK_OEM_5, VK_OEM_6, VK_OEM_7,
            VK_OEM_MINUS, VK_OEM_PLUS, VK_OEM_COMMA, VK_OEM_PERIOD,
            VK_NUMPAD0, VK_NUMPAD1, VK_NUMPAD2, VK_NUMPAD3, VK_NUMPAD4,
            VK_NUMPAD5, VK_NUMPAD6, VK_NUMPAD7, VK_NUMPAD8, VK_NUMPAD9,
            VK_MULTIPLY, VK_ADD, VK_SUBTRACT, VK_DECIMAL, VK_DIVIDE
        };
        for (int i = 0; i < (int)(sizeof(kKeys) / sizeof(kKeys[0])); ++i) {
            if (!SceneUiKeyRepeat(kKeys[i])) continue;
            add = SceneUiKeyToChar(kKeys[i]);
            if (add) break;
        }
    }
    if (!add) return;
    if (len + 1 >= sizeof(g_SceneUiEdit)) return;
    g_SceneUiEdit[len]     = add;
    g_SceneUiEdit[len + 1] = 0;
}

bool SceneUiVisibleNow() {
    if (!g_SceneUiOpen) return false;
    if (!ButtonsVisible()) return false;
    if (g_PopupOpen) return false;
    if (g_ScrW <= 0 || g_ScrH <= 0) return false;
    return true;
}

bool SceneUiWantsMouse(int mx, int my) {
    if (!SceneUiVisibleNow()) return false;
    const SceneUiGeom& g = g_SceneUiGeom;
    return (mx >= g.px && mx <= g.px + g.pw && my >= g.py && my <= g.py + g.ph);
}

bool SceneUiGetRect(int* out) {
    if (!out || !SceneUiVisibleNow()) return false;
    const SceneUiGeom& g = g_SceneUiGeom;
    out[0] = g.px; out[1] = g.py; out[2] = g.px + g.pw; out[3] = g.py + g.ph;
    return true;
}

bool SceneUiWantsKeys() {
    return SceneUiVisibleNow() && g_SceneUiEditOn;
}

void SceneUiCommitEdit() {
    const int si = g_SceneUiSel;
    SceneDef* d = (si >= 0 && si < g_SceneCount) ? &g_Scenes[si] : nullptr;
    if (g_SceneUiEditMode == 0) {
        if (!SceneNameValid(g_SceneUiEdit)) {
            SceneUiSay("that name is not usable (no spaces / quotes, under 40 bytes)");
            return;
        }
        bool created = false;
        const int idx = SceneEnsure(g_SceneUiEdit, &created);
        if (idx < 0) { SceneUiSay("too many scenes on this map (max 16)"); return; }
        g_SceneUiSel = idx;
        SceneMarkDirty();
        SceneUiSay(created ? "scene created - add conditions on the right" : "that scene already exists");
        return;
    }
    if (!d) { SceneUiSay("pick a scene on the left first"); return; }
    if (g_SceneUiEdit[0] == 0) { SceneUiSay("the text line is empty"); return; }
    if (g_SceneUiEditMode == 1) {
        if (d->condCount >= kSceneCondMax) { SceneUiSay("this scene already has 6 conditions"); return; }
        SceneCond c;
        SceneCondClear(c);
        c.kind = SC_MAP;
        snprintf(c.map, sizeof(c.map), "%s", g_SceneUiEdit);
        d->conds[d->condCount++] = c;
        SceneMarkDirty();
        SceneUiSay("map condition added");
        return;
    }
    if (d->actCount >= kSceneActMax) { SceneUiSay("this scene already has 12 actions"); return; }
    SceneAction a;
    std::memset(&a, 0, sizeof(a));
    if (g_SceneUiEditMode == 2) a.kind = SA_CMD;
    else if (g_SceneUiEditMode == 3) a.kind = SA_SPRITE;
    else a.kind = SA_WARP;
    snprintf(a.text, sizeof(a.text), "%s", g_SceneUiEdit);
    d->acts[d->actCount++] = a;
    SceneMarkDirty();
    SceneUiSay("action added");
}

void SceneUiRun(int action) {
    const int si = g_SceneUiSel;
    const bool has = (si >= 0 && si < g_SceneCount);
    switch (action) {
    case SU_NEW:
        g_SceneUiEditMode = 0;
        g_SceneUiEdit[0] = 0;
        g_SceneUiEditOn = true;
        SceneUiSay("type a scene name, Enter to create");
        return;
    case SU_DEL:
        if (!has) { SceneUiSay("nothing selected"); return; }
        for (int i = si; i + 1 < g_SceneCount; ++i) {
            g_Scenes[i] = g_Scenes[i + 1];
            g_SceneRt[i] = g_SceneRt[i + 1];
        }
        --g_SceneCount;
        std::memset(&g_Scenes[g_SceneCount], 0, sizeof(g_Scenes[0]));
        std::memset(&g_SceneRt[g_SceneCount], 0, sizeof(g_SceneRt[0]));
        if (g_SceneUiSel >= g_SceneCount) g_SceneUiSel = g_SceneCount - 1;
        SceneMarkDirty();
        SceneUiSay("scene deleted (still only in memory)");
        return;
    case SU_ON:
    case SU_OFF:
        if (!has) { SceneUiSay("nothing selected"); return; }
        g_Scenes[si].enabled = (action == SU_ON) ? 1 : 0;
        g_SceneRt[si].prevAll = 0;
        SceneMarkDirty();
        SceneUiSay(action == SU_ON ? "enabled" : "disabled");
        return;
    case SU_TEST:
        if (!has) { SceneUiSay("nothing selected"); return; }
        SceneFire(si, NowQpcUs());
        SceneUiSay("ran the actions now");
        return;
    case SU_SAVE:
        if (SceneSaveNow(true)) SceneUiSay("saved to disk");
        else SceneUiSay("save failed - see the console");
        return;
    case SU_LOAD:
        SceneLoadForMap(g_SceneMap[0] ? g_SceneMap : g_CurLevelName, true);
        g_SceneUiSel = (g_SceneCount > 0) ? 0 : -1;
        SceneUiSay("reloaded from disk");
        return;
    case SU_MARKA:
    case SU_MARKB: {
        if (!has) { SceneUiSay("nothing selected"); return; }
        float x = 0.0f, y = 0.0f, z = 0.0f;
        if (!p2dmeta::GetLocalPos(&x, &y, &z)) { SceneUiSay("cannot read your position right now"); return; }
        if (action == SU_MARKA) {
            g_Scenes[si].zoneA[0] = x; g_Scenes[si].zoneA[1] = y; g_Scenes[si].zoneA[2] = z;
            g_Scenes[si].zoneSet |= 1;
        } else {
            g_Scenes[si].zoneB[0] = x; g_Scenes[si].zoneB[1] = y; g_Scenes[si].zoneB[2] = z;
            g_Scenes[si].zoneSet |= 2;
        }
        SceneMarkDirty();
        SceneUiSay((g_Scenes[si].zoneSet == 3) ? "box complete" : "one corner recorded - walk to the opposite corner");
        return;
    }
    case SU_CZONE:
        if (!has) { SceneUiSay("nothing selected"); return; }
        if ((g_Scenes[si].zoneSet & 3) != 3) { SceneUiSay("record corner A and B first"); return; }
        if (g_Scenes[si].condCount >= kSceneCondMax) { SceneUiSay("this scene already has 6 conditions"); return; }
        {
            SceneCond c;
            SceneCondClear(c);
            c.kind = SC_ZONE;
            g_Scenes[si].conds[g_Scenes[si].condCount++] = c;
        }
        SceneMarkDirty();
        SceneUiSay("zone enter condition added");
        return;
    case SU_CMAP:
        if (!has) { SceneUiSay("nothing selected"); return; }
        g_SceneUiEditMode = 1;
        g_SceneUiEdit[0] = 0;
        g_SceneUiEditOn = true;
        SceneUiSay("type a map name (sp_a1_intro2), Enter to add");
        return;
    case SU_CTIMER:
        if (!has) { SceneUiSay("nothing selected"); return; }
        if (g_Scenes[si].condCount >= kSceneCondMax) { SceneUiSay("this scene already has 6 conditions"); return; }
        {
            SceneCond c;
            SceneCondClear(c);
            c.kind = SC_TIMER;
            c.timerMode = 0;
            c.seconds = 30.0f;
            g_Scenes[si].conds[g_Scenes[si].condCount++] = c;
        }
        SceneMarkDirty();
        SceneUiSay("timer after 30 s added (p2ds_scene_when to change)");
        return;
    case SU_CLOOK:
        if (!has) { SceneUiSay("nothing selected"); return; }
        if (g_Scenes[si].condCount >= kSceneCondMax) { SceneUiSay("this scene already has 6 conditions"); return; }
        {
            SceneCond c;
            SceneCondClear(c);
            c.kind = SC_LOOK;
            c.lookSprite = 1;
            g_Scenes[si].conds[g_Scenes[si].condCount++] = c;
        }
        SceneMarkDirty();
        SceneUiSay("look-at-sprite condition added");
        return;
    case SU_CSPEED:
        if (!has) { SceneUiSay("nothing selected"); return; }
        if (g_Scenes[si].condCount >= kSceneCondMax) { SceneUiSay("this scene already has 6 conditions"); return; }
        {
            SceneCond c;
            SceneCondClear(c);
            c.kind = SC_SPEED;
            c.speedMode = 2;
            c.value = 3.0f;
            g_Scenes[si].conds[g_Scenes[si].condCount++] = c;
        }
        SceneMarkDirty();
        SceneUiSay("still 3 s condition added");
        return;
    case SU_DELCOND:
        if (!has || g_Scenes[si].condCount == 0) { SceneUiSay("no condition to remove"); return; }
        --g_Scenes[si].condCount;
        g_SceneRt[si].prevAll = 0;
        SceneMarkDirty();
        SceneUiSay("last condition removed");
        return;
    case SU_ACMD:
        if (!has) { SceneUiSay("nothing selected"); return; }
        g_SceneUiEditMode = 2;
        g_SceneUiEdit[0] = 0;
        g_SceneUiEditOn = true;
        SceneUiSay("type a console command (p2ds_path_play myroute), Enter to add");
        return;
    case SU_ASPRITE:
        if (!has) { SceneUiSay("nothing selected"); return; }
        g_SceneUiEditMode = 3;
        g_SceneUiEdit[0] = 0;
        g_SceneUiEditOn = true;
        SceneUiSay("type 1 / 0 / tex <name>, Enter to add");
        return;
    case SU_AWARP:
        if (!has) { SceneUiSay("nothing selected"); return; }
        g_SceneUiEditMode = 4;
        g_SceneUiEdit[0] = 0;
        g_SceneUiEditOn = true;
        SceneUiSay("type player or x y z, Enter to add");
        return;
    case SU_DELACT:
        if (!has || g_Scenes[si].actCount == 0) { SceneUiSay("no action to remove"); return; }
        --g_Scenes[si].actCount;
        SceneMarkDirty();
        SceneUiSay("last action removed");
        return;
    case SU_PIN: {
        // 与 p2ds_scene_pin / p2ds_sprite pin 同一件事: 面板只负责按一下, 逻辑留在 14c 里.
        if (!g_InLevel) { SceneUiSay("pin only works while you are in a level"); return; }
        if (!g_SpriteOn || g_SpriteUiMode) { SceneUiSay("turn the world sprite on first (p2ds_sprite 1)"); return; }
        if (!g_SpritePosSet) { SceneUiSay("the sprite has no position yet (p2ds_sprite here / front / at)"); return; }
        ScenePinSpriteForMap(nullptr);
        const int pi = SceneFind("sprite");
        if (pi >= 0) g_SceneUiSel = pi;
        SceneUiSay((pi >= 0) ? "pinned for this map - the whole map file was saved"
                             : "pin failed - the console says why");
        return;
    }
    case SU_UP:
        if (g_SceneUiScroll > 0) --g_SceneUiScroll;
        return;
    case SU_DOWN:
        ++g_SceneUiScroll;
        return;
    case SU_CLOSE:
        ScenePanelOpen(false);
        return;
    default:
        return;
    }
}

bool SceneUiClick(int mx, int my) {
    const SceneUiGeom& g = g_SceneUiGeom;
    if (mx < g.px || mx > g.px + g.pw || my < g.py || my > g.py + g.ph) return false;
    // 按钮先判: 标题栏里的 X 也在按钮表里(后判拖动的话它永远点不到)
    for (int i = 0; i < g_SceneUiBtnCount; ++i) {
        const SceneUiBtn& b = g_SceneUiBtn[i];
        if (mx < b.x0 || mx > b.x1 || my < b.y0 || my > b.y1) continue;
        SceneUiRun(b.action);
        return true;
    }
    // 列表滚动条(按下就开始拖, 见 ScenePanelPoll)
    if (SceneUiSbHit(mx, my)) return true;
    // 输入行: 点一下重新聚焦
    if (mx >= g.editX0 && mx <= g.editX1 && my >= g.editY0 && my <= g.editY1) {
        g_SceneUiEditOn = true;
        return true;
    }
    // 列表行
    for (int i = 0; i < g_SceneUiRowCount; ++i) {
        const SceneUiRow& r = g_SceneUiRow[i];
        if (mx >= r.x0 && mx <= r.x1 && my >= r.y0 && my <= r.y1) {
            g_SceneUiSel = r.index;
            g_SceneUiEditOn = false;
            return true;
        }
    }
    // 标题栏: 拖动(放在按钮之后, 与 14b 一致)
    if (my <= g.py + S(26.0f)) {
        g_SceneUiDragging = true;
        g_SceneUiDragDX = mx - g_SceneUiX;
        g_SceneUiDragDY = my - g_SceneUiY;
        return true;
    }
    return true;   // 落在面板里的点击一律吃掉, 不许漏到下面的暂停菜单
}

void ScenePanelPoll() {
    g_SceneUiAteClick = false;
    if (!SceneUiVisibleNow()) {
        g_SceneUiPrevLbtn = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        g_SceneUiDragging = false;
        g_SceneUiSbDrag   = false;
        return;
    }
    SceneUiBuildWidgets();
    const bool lbtn = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    const bool click = lbtn && !g_SceneUiPrevLbtn;
    g_SceneUiPrevLbtn = lbtn;
    if (!lbtn) {
        g_SceneUiDragging = false;
        g_SceneUiSbDrag   = false;
    }
    if (g_SceneUiSbDrag && lbtn) {
        SceneUiSbScrollTo(g_MouseY - g_SceneUiSbGrab);
        g_SceneUiAteClick = true;
    } else if (g_SceneUiDragging && lbtn) {
        g_SceneUiX = g_MouseX - g_SceneUiDragDX;
        g_SceneUiY = g_MouseY - g_SceneUiDragDY;
        g_SceneUiPosSet = true;
        g_SceneUiAteClick = true;
    } else if (click && !SpriteUiCoversPoint(g_MouseX, g_MouseY)) {
        if (SceneUiClick(g_MouseX, g_MouseY)) {
            g_SceneUiAteClick = true;
            g_SceneUiPosSet = true;
        }
    }
    if (g_WheelDelta != 0) {
        const SceneUiGeom& g = g_SceneUiGeom;
        if (g_MouseX >= g.listX0 && g_MouseX <= g.listX1 && g_MouseY >= g.listY0 && g_MouseY <= g.listY1) {
            g_SceneUiScroll -= (g_WheelDelta > 0) ? 1 : -1;
            if (g_SceneUiScroll < 0) g_SceneUiScroll = 0;
            g_WheelDelta = 0;
        }
    }
    if (g_ChatInputFocused) g_SceneUiEditOn = false;
    if (g_SceneUiEditOn) {
        const bool wasEnter = SceneUiKeyEdge(VK_RETURN);
        if (wasEnter) SceneUiCommitEdit();
        else SceneUiPollEdit();
    }
}
bool SceneUiAteClick() { return g_SceneUiAteClick; }

bool ScenePanelIsOpen() { return g_SceneUiOpen; }

void ScenePanelOpen(bool on) {
    g_SceneUiOpen = on;
    g_SceneUiPrevLbtn = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    g_SceneUiEditOn = false;
    g_SceneUiDragging = false;
    if (on) {
        // 第百五十三轮第二批(玩家 m03095): 与路线编辑器互斥 —— 两个全屏浮层同时开只会互相压着
        if (PathEditorIsOpen()) PathEditorOpen(false);
        g_PopupOpen = false;
        g_SceneUiSel = (g_SceneCount > 0) ? 0 : -1;
        g_SceneUiScroll = 0;
        g_SceneUiEdit[0] = 0;
        SceneUiSay("pick a scene, or press New to create one");
        ConsoleMsg("P2DS: scene: panel open (main menu / pause only; p2ds_scene_panel 0 or p2ds_scene_ui 0 closes it)\n");
    } else {
        ConsoleMsg("P2DS: scene: panel closed\n");
    }
}

void ScenePanelToggle() {
    ScenePanelOpen(!g_SceneUiOpen);
}

void DrawScenePanel() {
    if (!SceneUiVisibleNow()) return;
    if (!g_Surface) return;
    SceneUiBuildWidgets();
    const SceneUiGeom& g = g_SceneUiGeom;
    int tall = (GetFontTall && UiFont()) ? GetFontTall(g_Surface, UiFont()) : S(15.0f);
    if (tall <= 0) tall = S(15.0f);
    const Color textCol  = UiRgb(232, 236, 242, 240);
    const Color dimCol   = UiRgb(150, 160, 172, 220);
    const Color accent   = g_Pal.accent;
    const Color rowSel   = UiWithAlpha(g_Pal.hover, 110);
    const Color rowBg    = UiWithAlpha(g_Pal.fieldBg, 150);
    const Color fieldBg  = UiRgb(16, 18, 22, 235);

    DrawRect(0, 0, g_ScrW, g_ScrH, UiRgb(0, 0, 0, 120));
    DrawRect(g.px, g.py, g.px + g.pw, g.py + g.ph, UiWithAlpha(g_Pal.popupBg, 250));
    // 标题栏比 path 更深(玩家 m03119「scene 的顶部菜单栏也做深一点」)
    DrawRect(g.px, g.py, g.px + g.pw, g.py + S(26.0f), UiRgb(14, 16, 22, 252));
    DrawRect(g.px, g.py, g.px + g.pw, g.py + 1, accent);

    char line[320];
    snprintf(line, sizeof(line), Tr("p2ds_scene - scene editor"));
    DrawText(g.px + S(12.0f), g.py + S(5.0f), textCol, line);
    snprintf(line, sizeof(line), Tr("%s   %d scene(s)%s"),
             g_SceneMap[0] ? g_SceneMap : Tr("(no map)"),
             g_SceneCount,
             g_SceneDirty ? Tr("   * unsaved *") : "");
    DrawText(g.px + S(230.0f), g.py + S(5.0f), g_SceneDirty ? UiRgb(255, 208, 120, 240) : accent, line);

    snprintf(line, sizeof(line), Tr("scenes   %d/%d"), g_SceneCount, kSceneMax);
    DrawText(g.listX0, g.py + S(34.0f), dimCol, line);
    DrawRect(g.listX0, g.listY0, g.listX1, g.listY1, fieldBg);
    for (int i = 0; i < g_SceneUiRowCount; ++i) {
        const SceneUiRow& r = g_SceneUiRow[i];
        const SceneDef& d = g_Scenes[r.index];
        const bool sel = (r.index == g_SceneUiSel);
        if (sel) DrawRect(r.x0, r.y0, r.x1, r.y1, rowSel);
        else if ((i & 1) == 0) DrawRect(r.x0, r.y0, r.x1, r.y1, rowBg);
        snprintf(line, sizeof(line), "%s%s", d.name, d.enabled ? "" : "  (off)");
        DrawText(r.x0 + S(6.0f), r.y0 + S(2.0f),
                 sel ? textCol : (d.enabled ? UiRgb(200, 206, 214, 230) : UiRgb(130, 138, 148, 220)), line);
    }
    if (g_SceneCount == 0) {
        DrawText(g.listX0 + S(8.0f), g.listY0 + S(6.0f), dimCol, "no scene on this map yet");
    }
    // 滚动条(与 14b 同款: 内容不超行就不画)
    const SceneUiSb sb = SceneUiSbGeom();
    if (sb.shown) {
        const bool hotSb = (g_MouseX >= sb.tx0 && g_MouseX <= sb.tx1 &&
                            g_MouseY >= sb.thumbY0 && g_MouseY <= sb.thumbY1);
        DrawRect(sb.tx0, sb.ty0, sb.tx1, sb.ty1, UiRgb(44, 48, 56, 220));
        DrawRect(sb.tx0, sb.thumbY0, sb.tx1, sb.thumbY1,
                 (hotSb || g_SceneUiSbDrag) ? UiWithAlpha(accent, 255) : UiWithAlpha(accent, 200));
    }

    // 右列: 选中情境的详情(条件左半 / 动作右半, 两半都停在按钮行上方)
    if (g_SceneUiSel >= 0 && g_SceneUiSel < g_SceneCount) {
        const SceneDef& d = g_Scenes[g_SceneUiSel];
        const SceneRuntime& rt = g_SceneRt[g_SceneUiSel];
        const int detBottom = g.btn1Y - S(10.0f);
        int y = g.detY0;
        snprintf(line, sizeof(line), Tr("%s   mode %s   fired %d/%d   refire %d ms   delay %d ms"),
                 d.name, d.mode ? Tr("any") : Tr("all"), rt.fired,
                 d.maxTriggers > 0 ? d.maxTriggers : -1, d.refireMs, d.delayMs);
        DrawText(g.detX0, y, textCol, line);
        y += S(20.0f);
        if ((d.zoneSet & 3) == 3) {
            snprintf(line, sizeof(line), Tr("box (%.0f %.0f %.0f) .. (%.0f %.0f %.0f)"),
                     d.zoneA[0], d.zoneA[1], d.zoneA[2], d.zoneB[0], d.zoneB[1], d.zoneB[2]);
        } else {
            snprintf(line, sizeof(line), Tr("box not set - stand at a corner and press Mark A / Mark B"));
        }
        DrawText(g.detX0, y, dimCol, line);
        y += S(20.0f);
        if (rt.lastError[0]) {
            snprintf(line, sizeof(line), Tr("last error: %s"), rt.lastError);
            DrawText(g.detX0, y, UiRgb(255, 168, 168, 240), line);
        }

        const int midX = g.detX0 + (g.detX1 - g.detX0) / 2;
        int cy = y + S(22.0f);
        snprintf(line, sizeof(line), Tr("conditions   %d/%d"), d.condCount, kSceneCondMax);
        DrawText(g.detX0, cy, dimCol, line);
        cy += S(18.0f);
        for (int i = 0; i < d.condCount; ++i) {
            const SceneCond& c = d.conds[i];
            if (c.kind == SC_ZONE) {
                snprintf(line, sizeof(line), Tr("  zone %s"), c.edge ? Tr("exit") : Tr("enter"));
            } else if (c.kind == SC_MAP) {
                snprintf(line, sizeof(line), Tr("  map %s"), c.map);
            } else if (c.kind == SC_TIMER) {
                snprintf(line, sizeof(line), Tr("  timer %s %.1f s"), c.timerMode ? Tr("every") : Tr("after"), c.seconds);
            } else if (c.kind == SC_LOOK) {
                if (c.lookSprite) snprintf(line, sizeof(line), Tr("  look at the sprite"));
                else snprintf(line, sizeof(line), Tr("  look yaw %.0f..%.0f"), c.yawLo, c.yawHi);
            } else if (c.kind == SC_SPEED) {
                snprintf(line, sizeof(line), Tr("  speed %s %.1f"),
                         c.speedMode == 0 ? Tr("above") : (c.speedMode == 1 ? Tr("below") : Tr("still")), c.value);
            } else {
                snprintf(line, sizeof(line), "  ?");
            }
            if (cy > detBottom) break;
            DrawText(g.detX0 + S(4.0f), cy, textCol, line);
            cy += S(16.0f);
        }

        int ay = y + S(22.0f);
        snprintf(line, sizeof(line), Tr("actions   %d/%d"), d.actCount, kSceneActMax);
        DrawText(midX + S(8.0f), ay, dimCol, line);
        ay += S(18.0f);
        for (int i = 0; i < d.actCount; ++i) {
            const SceneAction& a = d.acts[i];
            const char* kind = (a.kind == SA_CMD) ? Tr("cmd") : (a.kind == SA_SPRITE) ? Tr("sprite") :
                               (a.kind == SA_WARP) ? Tr("warp") : (a.kind == SA_AI) ? Tr("ai") :
                               (a.kind == SA_HUD) ? Tr("hud") : Tr("walkto");
            snprintf(line, sizeof(line), "  %s %s%s", kind, a.text, (a.firesMax > 0) ? Tr("  [limited]") : "");
            if (ay > detBottom) break;
            DrawText(midX + S(12.0f), ay, textCol, line);
            ay += S(16.0f);
        }
    } else {
        DrawText(g.detX0, g.detY0, dimCol, "no scene selected");
    }

    for (int i = 0; i < g_SceneUiBtnCount; ++i) {
        const SceneUiBtn& b = g_SceneUiBtn[i];
        const bool hot = (g_MouseX >= b.x0 && g_MouseX <= b.x1 && g_MouseY >= b.y0 && g_MouseY <= b.y1);
        DrawRect(b.x0, b.y0, b.x1, b.y1, hot ? UiWithAlpha(g_Pal.hover, 200) : UiWithAlpha(g_Pal.idleFill, 220));
        DrawRect(b.x0, b.y0, b.x1, b.y0 + 1, hot ? accent : g_Pal.idleBd);
        DrawText(b.x0 + S(7.0f), b.y0 + (S(22.0f) - tall) / 2, textCol, b.label);
    }

    // 输入行(与 path 的名字框同款: 底色 + 左侧 2 像素色条 + 模式前缀)
    DrawRect(g.editX0, g.editY0, g.editX1, g.editY1,
             g_SceneUiEditOn ? UiWithAlpha(g_Pal.inputBg, 250) : UiWithAlpha(g_Pal.inputBg, 240));
    DrawRect(g.editX0, g.editY0, g.editX0 + S(2.0f), g.editY1,
             g_SceneUiEditOn ? accent : g_Pal.idleBd);
    const char* prefix = "name> ";
    if (g_SceneUiEditMode == 1) prefix = "map> ";
    else if (g_SceneUiEditMode == 2) prefix = "cmd> ";
    else if (g_SceneUiEditMode == 3) prefix = "sprite> ";
    else if (g_SceneUiEditMode == 4) prefix = "warp> ";
    if (g_SceneUiEditOn) {
        snprintf(line, sizeof(line), "%s%s", prefix, g_SceneUiEdit);
        const int tx = g.editX0 + S(8.0f);
        const int ty = g.editY0 + (S(24.0f) - tall) / 2;
        DrawText(tx, ty, textCol, line);
        // 光标画成竖条并按 530 ms 闪 —— 不能用 "_"(玩家 m03255: 与真的下划线分不清)
        if ((GetTickCount64() / 530) % 2 == 0) {
            const int cw = MeasureUiText(line, tall);
            DrawRect(tx + cw + S(1.0f), ty, tx + cw + S(3.0f), ty + tall, textCol);
        }
    } else {
        DrawText(g.editX0 + S(8.0f), g.editY0 + (S(24.0f) - tall) / 2, dimCol,
                 "text line: press New / + Map / + Cmd / + Sprite / + Warp, type, Enter");
    }
    // 底边提示行(与 path 的 msgY 同一条基线)
    snprintf(line, sizeof(line), "%s",
             g_SceneUiSay[0] ? g_SceneUiSay : "drag the title bar to move it, X closes the panel");
    DrawText(g.editX0, g.msgY, g_SceneUiSay[0] ? accent : dimCol, line);
}
