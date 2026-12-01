// ============================================================================
// 虚表索引(Windows x86, Portal 2 实测 / SDK 头文件校准)
// ============================================================================
// ISurface (VGUI_Surface031)
#define IDX_DRAWSETCOLOR        14
#define IDX_DRAWFILLEDRECT      15
#define IDX_DRAWLINE            18
#define IDX_DRAWSETTEXTFONT     22
#define IDX_DRAWSETTEXTCOLOR    23
// DrawSetTextureFile = 35: 由已实机验证的 36/37/38/39/40/41 推出来的 ——
// SDK 的 ISurface 里 DrawSetTextureFile 紧挨在 DrawSetTextureRGBA 前面.
// 调用点包了 SEH(第七十三轮): 万一对不上只让那次装载失败, 不会带走游戏.
#define IDX_DRAWSETTEXTUREFILE  35
#define IDX_DRAWSETTEXTURERGBA  36
#define IDX_DRAWSETTEXTURE      37
#define IDX_DRAWGETTEXTURESIZE  38
#define IDX_DRAWTEXTUREDRECT    39
#define IDX_ISTEXTUREIDVALID    40
#define IDX_CREATENEWTEXTUREID  41
// DrawTexturedPolygon = 104(第八十一轮, **推算值**). SDK 的 public/vgui/ISurface.h:247:
//   virtual void DrawTexturedPolygon( int n, Vertex_t *pVertice, bool bClipVertices = true ) = 0;
// 它是那个头文件里 0 基第 95 个虚函数, 而本项目已实机验证的三处锚点全都偏移 +9
// (DrawSetTextureFile 26->35 / CreateNewTextureID 32->41 / PaintTraverseEx 108->117),
// 所以 95 + 9 = 104. 同区间的 DrawTexturedSubRect = 103 / DrawTexturedLine = 100(探针用).
// 因为索引是推算的, 调用点包了 SEH + 抛过就永久回退到分带矩形(见 P2dsUi_14_Sprite.inc).
#define IDX_DRAWTEXTUREDPOLYGON 104
#define IDX_DRAWTEXTUREDSUBRECT 103
#define IDX_DRAWCOLOREDCIRCLE   159
#define IDX_DRAWCOLOREDTEXT     160
// IInputSystem (InputSystemVersion001)
#define IDX_GETCURSORPOSITION   45
#define IDX_ISBUTTONDOWN        13   // SDK IInputSystem 第 6 个虚函数(0 基) + 7 = 13; 与 GetCursorPosition 38 + 7 = 45 同一套换算
#define IDX_BUTTONCODETOSTRING  29   // SDK 第 22 个 + 7: 拿它验 +7 这套换算到底成不成立(返回 "MOUSE_LEFT" 之类), 比 IsButtonDown 安全得多
// ISchemeManager (VGUI_Scheme010) / IScheme
#define IDX_GETISCHEME          8
#define IDX_GETFONT             3
// ISurface 字高(SAR Portal 2 实测)
#define IDX_GETFONTTALL         72
// ISurface::GetKernedCharWidth(SAR 9568 实测 147): 引擎真实字符宽度(含前后
// 字距微调)——聊天输入框光标定位用, 修复估算宽度与真实字形不符导致的光标漂移
#define IDX_GETKERNEDCHARWIDTH  147
// IVEngineClient (VEngineClient015)
#define IDX_GETSCREENSIZE       5
#define IDX_CLIENTCMD           7
#define IDX_GETLOCALPLAYER      12
// 第百二十九轮: 改成 11. public\engine\ivdebugoverlay.h:47 的
//   virtual int ScreenPosition(const Vector& point, Vector& screen) = 0;   <- 11
//   virtual int ScreenPosition(float flXPos, float flYPos, Vector& screen) = 0;  <- 12
// 我们是两参调用((this, const float* wp, float* screen)), 语义就是 11; 写 12 等于拿
// 指针当屏幕坐标喂进去 —— 实机日志里 4369 次全是 -nan(ind)、一次都没成功.
// 第百一十三轮: IVDebugOverlay::ScreenPosition —— 引擎自己的世界 -> 屏幕. SAR 1.15.6
// src/Offsets/Portal 2 10090.hpp:234 OFFSET_DEFAULT(ScreenPosition, 12, 11) 证实 Windows 上是 12;
// SAR 的 HUD(Engine::PointToScreen)每帧调它, 同一个 build 一直很稳 —— 相机/fov/蹲下/缩放
// 全由引擎算好, 我们不必再猜哪个槽位是矩阵.
// 第百三十轮(玩家 m06904 "创建精灵会导致游戏卡死"): 11 在这个 build 上会抛 0xC0000005,
// 而 SAR 的 Windows 值是 12(OFFSET_DEFAULT(ScreenPosition, 12, 11) 里 12 就是 Windows),
// 与我们对 IPanel/IScheme 观察到的"实际槽位 = 头文件序号 + 1"一致. 取 12.
// 第百三十一轮: 引擎投影重新默认开(`p2ds\src\ui\P2dsUi_14_Sprite.inc:179 g_SpriteEngProj = 1`),
// 连续 8 次异常才自动关. 第百三十轮曾默认 0(那时槽位是 11, 一调就 0xC0000005).
#define IDX_SCREENPOSITION      12
#define IDX_EXECUTECLIENTCMD    104   // SAR 9568: 无 FCVAR 检查的执行通道(玩家输入同路径)
// IEngineServer (VEngineServer022, P2:MM 实测索引): SayText2 用户消息
#define IDX_USERMESSAGEBEGIN    44
#define IDX_MESSAGEEND          45
// IPanel (VGUI_Panel009)
#define IDX_PANEL_GETNAME       36
#define IDX_PANEL_PAINTTRAVERSE 41
// CHudChat(SAR Portal 2 9568 实测): ChatPrintf 虚表索引 22;
// GetHud/FindElement = cc_leaderboard_enable(+leaderboard 命令回调)函数体偏移处的 rel32 调用
#define IDX_CHATPRINTF          22
#define OFF_CCLB_GET_HUD        125
#define OFF_CCLB_FIND_ELEMENT   135
// ISurface::PaintTraverseEx(SAR 9568 实测索引 117): 其函数体内含到
// StartDrawing/FinishDrawing 的 E8 调用(9568 上偏移 +127/+603, 随游戏版本漂移)——
// 虚表槽位不漂移, 从虚表取函数地址后对其函数体做运行时线性扫描即可版本无关地解析
#define IDX_SURF_PAINTTRAVERSE_EX 117
// IVEngineClient::IsPaused: public\cdll_int.h 里是第 85 个纯虚(:440) —— 本文件其它
// 索引(5/7/12/18/20/104)与头文件逐一核对全部吻合, 所以这里以头为准. SAR 的 86 在
// 这个 build 上是 GetTimescale(:443), 所以以前的校准永远失配.
#define IDX_ISPAUSED            85

// ============================================================================
// 类型定义(x86 __thiscall: this 指针走 ecx, 作为显式第一个参数)
// ============================================================================
typedef unsigned long HFont;

struct Color {
    unsigned char r, g, b, a;
};

// ----------------------------------------------------------------------------
// 界面配色(第六十三轮, 2026-11-15 玩家要求: 设置里能自己挑界面颜色)
// ----------------------------------------------------------------------------
// 原来整套界面用的是同一个色相(230 的蓝)只差饱和度和明度, 所以只给一个"色相"滑块
// 就够了: 默认 230 = 原来的蓝色; 0 红 / 60 黄 / 120 绿 / 180 青 / 270 紫 / 300 品红.
// 设置面板的 UI Color 滑条与命令行 p2ds_uicolor 改的都是这个色相.
#define P2DS_UI_HUE_DEFAULT 230
#define P2DS_UI_HUE_LIMIT   359
int g_UiHue = P2DS_UI_HUE_DEFAULT;

// 第六十五轮(2026-11-15 玩家要求: "选项越多越好, 把权利给到用户自己"):
// 再加一个"浓淡"(tone) —— 整套界面的饱和度/明度统一缩放.
//   0   = 完全去彩(灰/黑白界面, 主色≈白, 底≈深灰)
//   25  = 很淡(粉彩)
//   50  = 现状(乘数 1.0, 与第六十三/六十四轮像素完全一致) ← 默认
//   100 = 最浓最深(饱和拉满 + 明度压到 0.85, 底色更沉)
// 设置面板的 Tone 滑条 / cvar p2ds_uitone / 命令 p2ds_color 的第二个参数都走这个.
#define P2DS_UI_TONE_DEFAULT 50
#define P2DS_UI_TONE_LIMIT   100
int g_UiTone = P2DS_UI_TONE_DEFAULT;

// 一整套界面颜色, 由 RefreshUiPalette() 按当前色相算好
struct UiPalette {
    Color accent;     // 主色: 选中边框 / 滑条填充 / 选中文字
    Color hover;      // 悬停高亮
    Color link;       // 链接文字
    Color knob;       // 滑条把手
    Color barBg;      // 顶部信息栏底
    Color popupBg;    // 设置弹窗底
    Color fieldBg;    // 未选中按钮 / 输入框底
    Color inputBg;    // 对话输入框底(比 fieldBg 更暗)
    Color idleBd;     // 未选中边框
    Color idleFill;   // 灰底按钮
    Color hudBg;      // 自动游玩 HUD 背板
};
UiPalette g_Pal;

// 直接给 RGBA(默认配色用; 写成函数是为了不和绘制处的 Color{...} 混淆)
Color UiRgb(int r, int g, int b, int a) {
    Color c;
    c.r = (unsigned char)(r < 0 ? 0 : (r > 255 ? 255 : r));
    c.g = (unsigned char)(g < 0 ? 0 : (g > 255 ? 255 : g));
    c.b = (unsigned char)(b < 0 ? 0 : (b > 255 ? 255 : b));
    c.a = (unsigned char)(a < 0 ? 0 : (a > 255 ? 255 : a));
    return c;
}

// HSV -> Color(hue 0-359, sat/val 0-1). 不用 fmodf/fabsf, 免得牵连 <cmath>.
Color UiTone(int hue, float sat, float val, int alpha) {
    hue %= 360;
    if (hue < 0) hue += 360;
    if (sat < 0.0f) sat = 0.0f;
    if (sat > 1.0f) sat = 1.0f;
    if (val < 0.0f) val = 0.0f;
    if (val > 1.0f) val = 1.0f;
    const float seg = (float)hue / 60.0f;
    int i = (int)seg;
    if (i > 5) i = 5;
    const float f = seg - (float)i;
    const float c = val * sat;
    const float x = c * (f < 0.5f ? f : 1.0f - f);   // 与标准 HSV 公式一致(折线取 min)
    const float m = val - c;
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (i == 0)      { r = c; g = x; }
    else if (i == 1) { r = x; g = c; }
    else if (i == 2) { g = c; b = x; }
    else if (i == 3) { g = x; b = c; }
    else if (i == 4) { r = x; b = c; }
    else             { r = c; b = x; }
    Color out;
    out.r = (unsigned char)((r + m) * 255.0f + 0.5f);
    out.g = (unsigned char)((g + m) * 255.0f + 0.5f);
    out.b = (unsigned char)((b + m) * 255.0f + 0.5f);
    out.a = (unsigned char)(alpha < 0 ? 0 : (alpha > 255 ? 255 : alpha));
    return out;
}

// 同一个颜色换个透明度(聊天卡片 / HUD 的淡入淡出用)
Color UiWithAlpha(Color c, int a) {
    c.a = (unsigned char)(a < 0 ? 0 : (a > 255 ? 255 : a));
    return c;
}

// 浓淡 -> 饱和度/明度乘数(第六十五轮). 浓淡 50 时两个乘数都必须正好是 1.0,
// 这样"没动过设置"的玩家看到的界面与加浓淡之前一个像素都不差.
void UiToneFactors(int tone, float& satMul, float& valMul) {
    if (tone < 0) tone = 0;
    if (tone > P2DS_UI_TONE_LIMIT) tone = P2DS_UI_TONE_LIMIT;
    const float k = ((float)tone - (float)P2DS_UI_TONE_DEFAULT) / (float)P2DS_UI_TONE_DEFAULT;
    if (k < 0.0f) {
        satMul = 1.0f + k;            // 50 -> 1.0, 0 -> 0.0(整套去彩 = 灰/黑白)
        valMul = 1.0f;                // 淡的一侧不提亮, 免得刺眼
    } else {
        satMul = 1.0f + 0.45f * k;    // 100 -> 1.45(饱和度拉满, UiTone 内部会夹 1.0)
        valMul = 1.0f - 0.15f * k;    // 100 -> 0.85(更沉、更深)
    }
}

// 按 g_UiHue + g_UiTone 重算整套配色. 默认(230 度 + 浓淡 50)时直接给原值,
// 保证不动设置时一个像素都不变.
void RefreshUiPalette() {
    if (g_UiHue == P2DS_UI_HUE_DEFAULT && g_UiTone == P2DS_UI_TONE_DEFAULT) {
        g_Pal.accent   = UiRgb(77, 107, 254, 255);
        g_Pal.hover    = UiRgb(123, 148, 255, 255);
        g_Pal.link     = UiRgb(110, 140, 255, 255);
        g_Pal.knob     = UiRgb(200, 210, 255, 255);
        g_Pal.barBg    = UiRgb(30, 34, 54, 235);
        g_Pal.popupBg  = UiRgb(30, 34, 54, 240);
        g_Pal.fieldBg  = UiRgb(20, 23, 38, 255);
        g_Pal.inputBg  = UiRgb(10, 12, 22, 255);
        g_Pal.idleBd   = UiRgb(70, 76, 110, 255);
        g_Pal.idleFill = UiRgb(50, 56, 88, 255);
        g_Pal.hudBg    = UiRgb(12, 16, 30, 255);
        return;
    }
    // 非默认: 保留每个颜色原来的饱和度/明度关系, 换色相 + 统一乘上浓淡系数
    float sMul = 1.0f, vMul = 1.0f;
    UiToneFactors(g_UiTone, sMul, vMul);
    #define P2DS_TONE_SAT(S) ((S) * sMul)
    #define P2DS_TONE_VAL(V) ((V) * vMul)
    g_Pal.accent   = UiTone(g_UiHue, P2DS_TONE_SAT(0.697f), P2DS_TONE_VAL(0.996f), 255);
    g_Pal.hover    = UiTone(g_UiHue, P2DS_TONE_SAT(0.518f), P2DS_TONE_VAL(1.000f), 255);
    g_Pal.link     = UiTone(g_UiHue, P2DS_TONE_SAT(0.569f), P2DS_TONE_VAL(1.000f), 255);
    g_Pal.knob     = UiTone(g_UiHue, P2DS_TONE_SAT(0.216f), P2DS_TONE_VAL(1.000f), 255);
    g_Pal.barBg    = UiTone(g_UiHue, P2DS_TONE_SAT(0.444f), P2DS_TONE_VAL(0.212f), 235);
    g_Pal.popupBg  = UiTone(g_UiHue, P2DS_TONE_SAT(0.444f), P2DS_TONE_VAL(0.212f), 240);
    g_Pal.fieldBg  = UiTone(g_UiHue, P2DS_TONE_SAT(0.474f), P2DS_TONE_VAL(0.149f), 255);
    g_Pal.inputBg  = UiTone(g_UiHue, P2DS_TONE_SAT(0.545f), P2DS_TONE_VAL(0.086f), 255);
    g_Pal.idleBd   = UiTone(g_UiHue, P2DS_TONE_SAT(0.364f), P2DS_TONE_VAL(0.431f), 255);
    g_Pal.idleFill = UiTone(g_UiHue, P2DS_TONE_SAT(0.432f), P2DS_TONE_VAL(0.345f), 255);
    g_Pal.hudBg    = UiTone(g_UiHue, P2DS_TONE_SAT(0.600f), P2DS_TONE_VAL(0.118f), 255);
    #undef P2DS_TONE_SAT
    #undef P2DS_TONE_VAL
}

// 色相的英文名(控制台与 p2ds_ui_status 用; 设置面板字体没有中文字形, 界面文字一律英文)
const char* UiHueName(int hue) {
    static const char* kNames[12] = {
        "red", "orange", "yellow", "lime", "green", "teal",
        "cyan", "azure", "blue", "violet", "purple", "magenta"
    };
    hue %= 360;
    if (hue < 0) hue += 360;
    int i = (hue + 15) / 30;
    if (i > 11) i = 11;
    return kNames[i];
}

// 浓淡的人话标签(控制台/状态用; 设置面板字体没有中文字形, 一律英文)
const char* UiToneLabel(int tone) {
    if (tone < 0) tone = 0;
    if (tone > P2DS_UI_TONE_LIMIT) tone = P2DS_UI_TONE_LIMIT;
    if (tone == 0)  return "no color (gray / black and white)";
    if (tone < 25)  return "very pale";
    if (tone < 45)  return "pale";
    if (tone <= 55) return "normal (default)";
    if (tone <= 70) return "strong";
    if (tone < 90)  return "deep";
    return "darkest";
}

// 严格解析色相文本(第六十四轮, 2026-11-15 玩家要求): 整串必须是数字(允许小数与正负号),
// 且**原始值**必须落在 0..359 —— 越界一律返回 false, 调用方直接忽视(不改色, 也不夹到边界).
// 这条规则对两条入口完全一致: 控制台命令 p2ds_color, 以及 cvar p2ds_uicolor 的变更回调.
// (之前 cvar 建的时候带了 min/max, 引擎会在进回调之前就把值夹住: 非数字 -> 0, 999 -> 359,
//  玩家看到的就是"越界却变成边界值"; 现在 cvar 不带边界, 边界统统在这里判.)
bool UiHueParseStrict(const char* in, int* outHue) {
    if (!in || !outHue) return false;
    const char* p = in;
    while (*p == ' ' || *p == '\t') ++p;
    const char c0 = *p;
    if (!((c0 >= '0' && c0 <= '9') || c0 == '+' || c0 == '-' || c0 == '.')) {
        return false;   // 不是数字打头(空串 / 单词 / nan / 0x.. 之类)一律算认不出
    }
    char* endp = nullptr;
    const double dv = strtod(p, &endp);
    if (!endp || endp == p) return false;
    while (*endp == ' ' || *endp == '\t') ++endp;
    if (*endp != 0) return false;                                        // 后面还挂着别的字 -> 认不出
    if (!(dv >= 0.0 && dv <= (double)P2DS_UI_HUE_LIMIT)) return false;   // 越界/NaN 都走这里
    int v = (int)(dv + 0.5);                                             // 范围内的小数四舍五入到整度
    if (v > P2DS_UI_HUE_LIMIT) v = P2DS_UI_HUE_LIMIT;
    *outHue = v;
    return true;
}

// 严格解析浓淡文本(第六十五轮): 与 UiHueParseStrict 同一套规矩 —— 整串必须是数字,
// 且**原始值**必须落在 0..100; 越界/认不出一律 false(调用方直接忽视, 不改界面也不夹边界).
bool UiToneParseStrict(const char* in, int* outTone) {
    if (!in || !outTone) return false;
    const char* p = in;
    while (*p == ' ' || *p == '\t') ++p;
    const char c0 = *p;
    if (!((c0 >= '0' && c0 <= '9') || c0 == '+' || c0 == '-' || c0 == '.')) return false;
    char* endp = nullptr;
    const double dv = strtod(p, &endp);
    if (!endp || endp == p) return false;
    while (*endp == ' ' || *endp == '\t') ++endp;
    if (*endp != 0) return false;
    if (!(dv >= 0.0 && dv <= (double)P2DS_UI_TONE_LIMIT)) return false;
    int v = (int)(dv + 0.5);
    if (v < 0) v = 0;
    if (v > P2DS_UI_TONE_LIMIT) v = P2DS_UI_TONE_LIMIT;
    *outTone = v;
    return true;
}

// 颜色单词 -> 色相 + 浓淡(第六十四轮立表, 第六十五轮大幅扩表).
// 覆盖整圈色环 + 常用深浅色名, 每个词自带一个合适的浓淡建议(表里的第二列);
//   色相 = -1 表示"不动色相"(灰/白/黑/深/淡 这类只调浓淡的词);
//   浓淡 = -1 表示"不动浓淡"(纯色环词: red/blue/purple 这些只换色相, 玩家自己调好的浓淡保留).
// default/reset/original/classic 回默认(230 蓝 + 浓淡 50). 大小写不敏感, 整词匹配.
bool UiHueFromWord(const char* in, int* outHue, int* outTone) {
    static const struct { const char* word; int hue; int tone; } kWords[] = {
        // --- 纯色环: 只换色相, 浓淡留给玩家 ---
        { "red",          0,  -1 },
        { "scarlet",      8,  -1 },
        { "vermilion",   12,  -1 },
        { "orange",      30,  -1 },
        { "amber",       45,  -1 },
        { "yellow",      60,  -1 },
        { "chartreuse",  75,  -1 },
        { "lime",        90,  -1 },
        { "green",      120,  -1 },
        { "emerald",    145,  -1 },
        { "teal",       175,  -1 },
        { "turquoise",  165,  -1 },
        { "cyan",       180,  -1 },
        { "aqua",       180,  -1 },
        { "azure",      200,  -1 },
        { "blue",       230,  -1 },
        { "indigo",     245,  -1 },
        { "violet",     265,  -1 },
        { "purple",     270,  -1 },
        { "magenta",    300,  -1 },
        { "fuchsia",    300,  -1 },
        { "pink",       330,   40 },
        { "rose",       340,  -1 },
        { "crimson",    348,  -1 },
        // --- 浅色/粉彩(浓淡 15~50) ---
        { "ivory",       50,   15 },
        { "cream",       45,   20 },
        { "beige",       45,   25 },
        { "tan",         40,   40 },
        { "babyblue",   205,   22 },
        { "skyblue",    197,   30 },
        { "sky",        200,   28 },
        { "lightblue",  205,   33 },
        { "pastel",       0,   22 },
        { "lavender",   265,   30 },
        { "lilac",      270,   32 },
        { "periwinkle", 240,   30 },
        { "mint",       150,   28 },
        { "seafoam",    155,   30 },
        { "peach",       25,   30 },
        { "apricot",     30,   32 },
        { "lemon",       55,   40 },
        { "coral",       15,   50 },
        { "salmon",      10,   35 },
        // --- 深色/金属(浓淡 55~90) ---
        { "navy",       240,   80 },
        { "royalblue",  235,   75 },
        { "cobalt",     225,   70 },
        { "denim",      210,   50 },
        { "steel",      215,   60 },
        { "slate",      220,   80 },
        { "forest",     130,   70 },
        { "olive",       80,   55 },
        { "moss",        95,   60 },
        { "gold",        51,   65 },
        { "goldenrod",   45,   60 },
        { "mustard",     50,   65 },
        { "tangerine",   25,   70 },
        { "tomato",       8,   65 },
        { "brown",       25,   85 },
        { "chocolate",   25,   90 },
        { "coffee",      28,   88 },
        { "maroon",     355,   85 },
        { "burgundy",   345,   85 },
        { "wine",       345,   80 },
        { "copper",      28,   70 },
        { "bronze",      35,   70 },
        { "rust",        20,   75 },
        // --- 无彩/灰阶(不动色相, 只动浓淡) ---
        { "gray",        -1,    0 },
        { "grey",        -1,    0 },
        { "silver",      -1,    8 },
        { "white",       -1,   15 },
        { "charcoal",    -1,   88 },
        { "black",       -1,  100 },
        // --- 只调浓淡的字(色相不动) ---
        { "pale",        -1,   18 },
        { "muted",       -1,   25 },
        { "vivid",       -1,   88 },
        { "deep",        -1,   82 },
        { "dark",        -1,   90 },
        // --- 回默认 ---
        { "default",    P2DS_UI_HUE_DEFAULT, P2DS_UI_TONE_DEFAULT },
        { "reset",      P2DS_UI_HUE_DEFAULT, P2DS_UI_TONE_DEFAULT },
        { "original",   P2DS_UI_HUE_DEFAULT, P2DS_UI_TONE_DEFAULT },
        { "classic",    P2DS_UI_HUE_DEFAULT, P2DS_UI_TONE_DEFAULT },
    };
    if (!in || !in[0]) return false;
    char low[32];
    size_t n = 0;
    for (; in[n] && n < sizeof(low) - 1; ++n) {
        char c = in[n];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        low[n] = c;
    }
    if (in[n]) return false;                 // 比缓冲还长的词, 不可能匹配
    low[n] = 0;
    for (size_t i = 0; i < sizeof(kWords) / sizeof(kWords[0]); ++i) {
        if (strcmp(kWords[i].word, low) == 0) {
            if (outHue) *outHue = kWords[i].hue;
            if (outTone) *outTone = kWords[i].tone;
            return true;
        }
    }
    return false;
}

typedef int  (__thiscall* FnDrawSetColor)(void*, int, int, int, int);
typedef int  (__thiscall* FnDrawFilledRect)(void*, int, int, int, int);
typedef int  (__thiscall* FnDrawLine)(void*, int, int, int, int);
typedef int  (__thiscall* FnDrawSetTextFont)(void*, HFont);
typedef int  (__thiscall* FnDrawSetTextColor)(void*, Color);
typedef int  (__thiscall* FnDrawSetTextureFile)(void*, int, const char*, int, bool);
typedef int  (__thiscall* FnDrawSetTextureRGBA)(void*, int, const unsigned char*, int, int);
typedef int  (__thiscall* FnDrawSetTexture)(void*, int);
typedef int  (__thiscall* FnDrawGetTextureSize)(void*, int, int&, int&);
typedef int  (__thiscall* FnDrawTexturedRect)(void*, int, int, int, int);
// ISurface::Vertex_t 的最小复刻(SDK public/vgui/ISurface.h: 两个 Vector2D = 4 个 float = 16 字节).
// 顺序是 位置 再 纹理坐标, 不要弄反(弄反了图会撕成噪点).
struct P2dsVertex2D      { float x, y; };
struct P2dsSurfaceVertex { P2dsVertex2D pos; P2dsVertex2D tex; };
// n = 顶点个数(DrawTexturedPolygon 内部按扇形三角化, 4 个顶点请按 TL,TR,BR,BL 顺序传);
// pVertice = 顶点数组; bClipVertices = 是否按屏幕裁剪(给 true 就不会画出屏幕外).
typedef int  (__thiscall* FnDrawTexturedPolygon)(void*, int, P2dsSurfaceVertex*, bool);
typedef int  (__thiscall* FnIsTextureIDValid)(void*, int);
typedef int  (__thiscall* FnCreateNewTextureID)(void*, bool);
typedef int  (__thiscall* FnDrawColoredCircle)(void*, int, int, float, int, int, int, int);
// 可变参数成员函数实际按 __cdecl 工作, this 指针作为第一个显式参数(SAR 实测)
typedef int  (__cdecl* FnDrawColoredText)(void*, HFont, int, int, int, int, int, int, const char*, ...);
typedef void (__thiscall* FnGetCursorPosition)(void*, int&, int&);
typedef bool (__thiscall* FnIsButtonDown)(void*, int);
typedef const char* (__thiscall* FnButtonCodeToString)(void*, int);
typedef void* (__thiscall* FnGetIScheme)(void*, unsigned long);
typedef HFont (__thiscall* FnGetFont)(void*, const char*, bool);
typedef int  (__thiscall* FnGetFontTall)(void*, HFont);
// SAR 同款签名(Surface.hpp): this, font, ch, prev, next, wide&, abcA&, abcC&
typedef void (__thiscall* FnGetKernedCharWidth)(void*, HFont, wchar_t, wchar_t, wchar_t,
                                                float&, float&, float&);
typedef int  (__thiscall* FnGetScreenSize)(void*, int&, int&);
typedef void (__thiscall* FnClientCmd)(void*, const char*);
// 第百一十三轮: IVDebugOverlay::ScreenPosition(const Vector& point, Vector& screen) -> int
// (Vector = 3 个 float; 返回 0 也不代表失败, SAR 就直接用它的 out 参数)
typedef int   (__thiscall* FnDebugScreenPosition)(void*, const float*, float*);
// 聊天面板(CHudChat, SAR 同款): GetHud/FindElement 从 cc_leaderboard_enable 函数体内解析
typedef void* (__cdecl*    FnGetHud)(int unk);
typedef void* (__thiscall* FnFindElement)(void*, const char*);
typedef void  (__cdecl*    FnChatPrintf)(void*, int, int, const char*, ...);
// IEngineServer(P2:MM 实测索引): SayText2 用户消息输出
// (filter 参数用 void*, RecipientFilter 定义在匿名命名空间里, 避免跨作用域类型不匹配)
typedef void* (__thiscall* FnUserMessageBegin)(void*, void*, int, const char*);
typedef void  (__thiscall* FnMessageEnd)(void*);
typedef int   (__thiscall* FnGetLocalPlayer)(void*);
typedef void (__thiscall* FnPanelPaintTraverse)(void*, unsigned long, bool, bool);
typedef const char* (__thiscall* FnPanelGetName)(void*, unsigned long);
// 游戏输入屏蔽(SAR 实测): IBaseClientDLL::IN_ActivateMouse=15, CInput::GetButtonBits=2
typedef void (__thiscall* FnINActivateMouse)(void*);
typedef int  (__thiscall* FnGetButtonBits)(void*, bool);
// StartDrawing/FinishDrawing(SAR 同款签名; 零售版实现忽略参数, 见 Surface.cpp):
// 在 IEngineVGui::Paint 钩子里包住我们的绘制, 让 2D 批立即提交
// (不括号时主菜单没有后续绘制周期, 绘制永远滞留在批里不显示)
typedef int  (__thiscall* FnStartDrawing)(void*);
typedef int  (__cdecl*    FnFinishDrawing)();
// IVEngineClient::IsPaused(虚表 86): 引擎级暂停信号(合作暂停判定用, 运行时校准)
typedef bool (__thiscall* FnIsPaused)(void*);

// ---- 模型(2026-11-14 适配官方最新阵容; 见 docs/deepseek-api/zh-cn/quick_start/pricing.md)
// 官方在售只有两个模型:
//   deepseek-flash  = DeepSeek-V4.1-Flash-1017: 1M 上下文, 思考默认开可关,
//                     内置图像理解, 快且便宜 —— 默认
//   deepseek-v4-pro = DeepSeek-V4-Pro-0813: 1M 上下文, 更强, 不支持图像输入
// 旧的 deepseek-v4-flash / deepseek-v4-flash-vision-exp 已下线(服务端仍接受这两个
// 名字, 但实际由 Flash 承接并按 Flash 计费), 插件不再使用.
#define P2DS_MODEL_FLASH "deepseek-flash"
#define P2DS_MODEL_PRO   "deepseek-v4-pro"
// 看图能力(2026-08-23 引入, 2026-11-14 合并): 设置页原先是 Flash / Pro / Vision 三选一,
// 但 Flash(deepseek-flash)本身就内置图像理解, "Vision" 只是它的附属能力, 单列一个模型
// 名只会让人以为还要额外换一次模型. 2026-11-14 按用户要求合并成两选一:
//   Flash           = deepseek-flash, **自带看图**(Snap 按钮 / 自动截图 / <<SEE:>> 都走它),
//                     会话历史用 conv_vision_* 那一份(原识图模式的存档)
//   Pro (No Vision) = deepseek-v4-pro, 更强但不接受图像输入, 会话历史用 conv_* 那一份
// 于是 g_Vision 不再是"另选了一个模型", 而是"当前模型有没有视觉" —— 恒等于
// (g_Model == P2DS_MODEL_FLASH), 由 LoadSettings / SetModelAndSave / OnModelChanged /
// StopAutoPlay 四处统一推导(改模型名时这四处必须一起改).
// 兼容: 旧 cfg 或旧命令里的 "vision" / "3" 一律归一化成 Flash(看图能力保留).
#define P2DS_API_VISION   P2DS_MODEL_FLASH   // 视觉请求一律发 Flash(2026-11-14)
// 模型名 -> 发给 API 的模型名. flash / pro 都是官方真名, 这里只兜空串.
static const char* ApiModelName(const char* model) {
    if (!model || !model[0]) return P2DS_MODEL_FLASH;
    return model;
}
// p2ds_key 的显示掩码: cvar 值在保存后立即替换为该掩码(真实密钥只存 cfg)
#define P2DS_KEY_MASK    "***PROTECTED***"

