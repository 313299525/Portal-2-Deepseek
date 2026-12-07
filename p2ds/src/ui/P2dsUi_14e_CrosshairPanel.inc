// ============================================================================
// 第百六十四轮(玩家 m03126「那就单另开一个准星体系 可以自定义准星」):
// 准星自成一套 —— 样式 / 长度 / 留白 / 线宽 / 中心点 / 透明度 / 描边 / 颜色,
// 外加一个能边调边看的小面板(与路线编辑器、情境面板同一套版面与关闭语义).
// 配置落在 p2ds_content\crosshair.cfg: 不塞进 settings.cfg 是因为那一条 fprintf 有 20 个
// 参数, 再往里加 9 行等于把整个存档格式押在一次改动上.
// ============================================================================

// 贴图模式的两个函数定义在后面(装载器要用到 SEH 包装), 这里先声明.
bool CrossEnsureTexture();
void CrosshairDrawTexture(int cx, int cy, float k);

// ---- 取色: 6 档预设(面板里循环), 透明度单独一档 ----
Color CrossColorNow() {
    static const unsigned char kRgb[6][3] = {
        { 255, 255, 255 }, { 255,  80,  80 }, { 120, 255, 120 },
        {  90, 220, 255 }, { 255, 225, 110 }, { 255, 130, 255 }
    };
    int i = g_CrossColor;
    if (i < 0 || i > 5) i = 0;
    int a = g_CrossAlpha;
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    return UiRgb(kRgb[i][0], kRgb[i][1], kRgb[i][2], a);
}

const char* CrossStyleName() {
    switch (g_CrossStyle) {
    case 1:  return "dot";
    case 2:  return "cross+ring";
    case 3:  return "ring";
    default: return "cross";
    }
}

const char* CrossColorName() {
    static const char* kName[6] = { "white", "red", "green", "cyan", "yellow", "magenta" };
    int i = g_CrossColor;
    if (i < 0 || i > 5) i = 0;
    return kName[i];
}

// 圆环: 逐行画"外圆减内圆"的横向线段(引擎只有实心圆与线段可用).
void CrosshairRing(int cx, int cy, int r, int th, Color c) {
    if (r < 1 || th < 1) return;
    if (th >= r) { DrawFilledCircle(cx, cy, r, c); return; }
    const int inner = r - th;
    DrawSetColor(g_Surface, c.r, c.g, c.b, c.a);
    for (int y = -r; y <= r; ++y) {
        const int yo2 = r * r - y * y;
        if (yo2 <= 0) continue;
        const int xo = static_cast<int>(std::sqrt(static_cast<float>(yo2)) + 0.5f);
        int xi = 0;
        if (y > -inner && y < inner) {
            const int yn2 = inner * inner - y * y;
            if (yn2 > 0) xi = static_cast<int>(std::sqrt(static_cast<float>(yn2)) + 0.5f);
        }
        if (xo <= xi) continue;
        DrawLine(g_Surface, cx - xo, cy + y, cx - xi, cy + y);
        DrawLine(g_Surface, cx + xi, cy + y, cx + xo, cy + y);
    }
}

// k = 缩放倍率(面板预览用 2 倍, 游玩中用 1).
void CrosshairDrawAt(int cx, int cy, float k) {
    if (!g_Surface) return;
    if (k <= 0.0f) k = 1.0f;
    int len = g_CrossLen;
    int gap = g_CrossGap;
    int wid = g_CrossWidth;
    int dot = g_CrossDot;
    if (len < 0) len = 0;
    if (len > 40) len = 40;
    if (gap < 0) gap = 0;
    if (gap > 40) gap = 40;
    if (wid < 1) wid = 1;
    if (wid > 6) wid = 6;
    if (dot < 0) dot = 0;
    if (dot > 12) dot = 12;
    const int arm = static_cast<int>(S(static_cast<float>(len)) * k);
    const int gp  = static_cast<int>(S(static_cast<float>(gap)) * k);
    int half      = static_cast<int>(S(static_cast<float>(wid)) * k);
    if (half < 1) half = 1;
    int ds        = static_cast<int>(S(static_cast<float>(dot)) * k);
    if (dot > 0 && ds < 1) ds = 1;
    const Color main = CrossColorNow();
    const Color dark = UiRgb(0, 0, 0, (g_CrossAlpha > 40) ? 140 : 90);
    const bool cross = (g_CrossStyle == 0 || g_CrossStyle == 2);
    const bool point = (g_CrossStyle == 1 || g_CrossStyle == 0 || g_CrossStyle == 2);
    const bool ring  = (g_CrossStyle == 2 || g_CrossStyle == 3);
    for (int pass = 0; pass < (g_CrossOutline ? 2 : 1); ++pass) {
        const bool white = (g_CrossOutline == 0) || (pass == 1);
        const Color c  = white ? main : dark;
        const int pad  = white ? 0 : 1;
        const int hw   = half + pad;
        const int a2   = arm + pad;
        if (cross && a2 > 0) {
            DrawRect(cx - gp - a2, cy - hw + 1, cx - gp, cy + hw, c);
            DrawRect(cx + gp, cy - hw + 1, cx + gp + a2, cy + hw, c);
            DrawRect(cx - hw + 1, cy - gp - a2, cx + hw, cy - gp, c);
            DrawRect(cx - hw + 1, cy + gp, cx + hw, cy + gp + a2, c);
        }
        if (ring) {
            int rr = static_cast<int>(S(static_cast<float>(len + gap + 2)) * k);
            if (g_CrossStyle == 3) rr = static_cast<int>(S(static_cast<float>(len + gap)) * k);
            if (rr > 2) CrosshairRing(cx, cy, rr + pad, (half * 2) + (pad ? 2 : 0), c);
        }
        if (point && dot > 0) {
            const int h = ds / 2;
            DrawRect(cx - h - pad, cy - h - pad, cx - h + ds + pad, cy - h + ds + pad, c);
        }
    }
}

// 游玩中那一笔: 屏幕正中, 只在关卡里、非暂停时画(玩家 m03091 定: 精灵压住引擎准星时它替引擎干活)
void DrawCrosshairMark() {
    if (!g_CrossOn) return;
    if (!g_InLevel || !g_Surface) return;
    if (g_ScrW <= 0 || g_ScrH <= 0) return;
    if (IsPauseActive()) return;
    const int cx = g_ScrW / 2;
    const int cy = g_ScrH / 2;
    if (g_CrossMode == 2) return;   // none: 插件一笔都不画, 引擎自己的准星原样留着
    if (g_CrossMode == 1) CrosshairDrawTexture(cx, cy, 1.0f);
    else CrosshairDrawAt(cx, cy, 1.0f);
}

// ---- 存取: p2ds_content\crosshair.cfg(一行一项, 手改也能认) ----
void CrossSaveNow(bool say) {
    if (!g_ContentDir[0]) return;
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\crosshair.cfg", g_ContentDir);
    FILE* f = fopen(path, "w");
    if (!f) {
        if (say) ConsoleMsg("P2DS: crosshair: cannot write %s\n", path);
        return;
    }
    fprintf(f, "p2ds_crosshair %d\n", g_CrossOn ? 1 : 0);
    fprintf(f, "mode %d\n", g_CrossMode);
    fprintf(f, "style %d\n", g_CrossStyle);
    fprintf(f, "len %d\n", g_CrossLen);
    fprintf(f, "gap %d\n", g_CrossGap);
    fprintf(f, "width %d\n", g_CrossWidth);
    fprintf(f, "dot %d\n", g_CrossDot);
    fprintf(f, "alpha %d\n", g_CrossAlpha);
    fprintf(f, "outline %d\n", g_CrossOutline);
    fprintf(f, "color %d\n", g_CrossColor);
    // 第百七十五轮: `tex` 与 `texsize` 原来没存 —— 玩家换的贴图重启就回到默认名, 于是"弄了贴图却不显示".
    fprintf(f, "texsize %d\n", g_CrossTexSize);
    fprintf(f, "tex %s\n", g_CrossTexMat[0] ? g_CrossTexMat : "crosshair.vmt");
    fclose(f);
    if (say) ConsoleMsg("P2DS: crosshair: saved to %s\n", path);
}

void CrossLoadFromDisk() {
    if (!g_ContentDir[0]) return;
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\crosshair.cfg", g_ContentDir);
    FILE* f = fopen(path, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "p2ds_crosshair ", 15) == 0) g_CrossOn = IsTruthy(line + 15);
        else if (strncmp(line, "mode ", 5) == 0)  g_CrossMode = atoi(line + 5);
        else if (strncmp(line, "style ", 6) == 0)   g_CrossStyle = atoi(line + 6);
        else if (strncmp(line, "len ", 4) == 0)     g_CrossLen = atoi(line + 4);
        else if (strncmp(line, "gap ", 4) == 0)     g_CrossGap = atoi(line + 4);
        else if (strncmp(line, "width ", 6) == 0)   g_CrossWidth = atoi(line + 6);
        else if (strncmp(line, "dot ", 4) == 0)     g_CrossDot = atoi(line + 4);
        else if (strncmp(line, "alpha ", 6) == 0)   g_CrossAlpha = atoi(line + 6);
        else if (strncmp(line, "outline ", 8) == 0) g_CrossOutline = atoi(line + 8);
        else if (strncmp(line, "color ", 6) == 0)   g_CrossColor = atoi(line + 6);
        else if (strncmp(line, "texsize ", 8) == 0) g_CrossTexSize = atoi(line + 8);
        else if (strncmp(line, "tex ", 4) == 0) {
            char mat[128] = {0};
            snprintf(mat, sizeof(mat), "%s", line + 4);
            for (char* q = mat; *q; ++q) { if (*q == '\r' || *q == '\n') { *q = 0; break; } }
            if (mat[0]) snprintf(g_CrossTexMat, sizeof(g_CrossTexMat), "%s", mat);
        }
    }
    fclose(f);
    if (g_CrossStyle < 0 || g_CrossStyle > 3) g_CrossStyle = 0;
    if (g_CrossAlpha < 0) g_CrossAlpha = 0;
    if (g_CrossAlpha > 255) g_CrossAlpha = 255;
    if (g_CrossColor < 0 || g_CrossColor > 5) g_CrossColor = 0;
    if (g_CrossTexSize < 4) g_CrossTexSize = 4;
    if (g_CrossTexSize > 256) g_CrossTexSize = 256;
    if (g_CrossMode < 0 || g_CrossMode > 2) g_CrossMode = 2;
}
// ---- 贴图模式(玩家 m03216「还有一种贴图模式 就是直接使用贴图代替准新」) ----
// 第百七十四轮(玩家 m04194 实测: 盘上确实有文件, 引擎却报 Missing Vgui material, 最后是一块 32x32 白块):
// **不再走 ISurface::DrawSetTextureFile** —— 它按引擎自己的 VGUI 材质搜索路径解析, 玩家自建的 p2ds_content / portal2_dlc3
// 不在那条路径里; 而且名字解析失败时它不报错、只绑一张白色占位, DrawGetTextureSize 还照样回 32x32,
// 于是"装载成功"与"白块"在代码里长得一模一样。改成和精灵同一套: 自己在盘上找 vmt -> 读 $basetexture ->
// 解码 vtf -> CreateNewTextureID(procedural) + DrawSetTextureRGBA。这条路不经过引擎搜索路径, 尺寸也是真尺寸。
// 引擎绘制拍里一律不许建纹理(见 SpriteEnsureTexture 的注释).
bool CrossLoadFromDisk(const char* relVmt) {
    if (!g_Surface || !CreateNewTextureID || !DrawSetTextureRGBA || !DrawGetTextureSize) return false;
    char vmtPath[MAX_PATH] = {0};
    if (!SpriteFindFile(relVmt, vmtPath, sizeof(vmtPath))) return false;
    char base[128] = {0};
    char relVtf[192];
    if (SpriteVmtBaseTexture(vmtPath, base, sizeof(base)) && base[0]) {
        if (_strnicmp(base, "materials", 9) == 0) snprintf(relVtf, sizeof(relVtf), "%s", base);
        else snprintf(relVtf, sizeof(relVtf), "materials/%s", base);
    } else {
        snprintf(relVtf, sizeof(relVtf), "%s", relVmt);
        ConsoleMsg("P2DS: crosshair: no $basetexture in \"%s\", assuming the same-name vtf\n", vmtPath);
    }
    size_t vl = strlen(relVtf);
    if (vl > 4 && _stricmp(relVtf + vl - 4, ".vmt") == 0) { relVtf[vl - 4] = 0; vl -= 4; }
    snprintf(relVtf + vl, sizeof(relVtf) - vl, ".vtf");
    char vtfPath[MAX_PATH] = {0};
    if (!SpriteFindFile(relVtf, vtfPath, sizeof(vtfPath))) {
        ConsoleMsg("P2DS: crosshair: vmt found at %s but \"%s\" is missing\n", vmtPath, relVtf);
        return false;
    }
    unsigned char* rgba = nullptr;
    int w = 0, h = 0;
    char derr[160] = {0};
    if (!p2dsvtf::LoadMip0Rgba(vtfPath, &rgba, &w, &h, derr, sizeof(derr))) {
        ConsoleMsg("P2DS: crosshair: decode FAILED: %s (%s)\n", derr, vtfPath);
        return false;
    }
    if (g_CrossTexId <= 0) g_CrossTexId = CreateNewTextureID(g_Surface, true);
    int tw = 0, th = 0;
    if (g_CrossTexId > 0) {
        DrawSetTextureRGBA(g_Surface, g_CrossTexId, rgba, w, h);
        DrawGetTextureSize(g_Surface, g_CrossTexId, tw, th);
    }
    free(rgba);
    if (tw <= 0 || th <= 0) {
        ConsoleMsg("P2DS: crosshair: upload did not take (id=%d size=%dx%d)\n", g_CrossTexId, tw, th);
        g_CrossTexId = -1;
        return false;
    }
    g_CrossTexW     = tw;
    g_CrossTexH     = th;
    g_CrossTexReady = true;
    ConsoleMsg("P2DS: crosshair: loaded \"%s\" %dx%d (decoded %dx%d from %s)\n",
               relVmt, tw, th, w, h, vtfPath);
    return true;
}

bool CrossEnsureTexture() {
    if (g_CrossTexReady) return true;
    if (g_CrossTexFailed) return false;
    if (g_InEnginePaintCall) return false;
    if (!g_Surface || !CreateNewTextureID || !DrawSetTextureRGBA || !DrawGetTextureSize) {
        g_CrossTexFailed = true;
        ConsoleMsg("P2DS: crosshair: surface functions missing (CreateNewTextureID / DrawSetTextureRGBA)\n");
        return false;
    }
    char c0[160];
    char c1[160];
    snprintf(c0, sizeof(c0), "%s", g_CrossTexMat[0] ? g_CrossTexMat : "crosshair.vmt");
    if (strncmp(c0, "materials/", 10) == 0) snprintf(c1, sizeof(c1), "%s", c0);
    else snprintf(c1, sizeof(c1), "materials/%s", c0);
    const char* cands[2] = { c0, c1 };
    const int nCand = (strcmp(c0, c1) == 0) ? 1 : 2;
    for (int i = 0; i < nCand; ++i) {
        char norm[192];
        snprintf(norm, sizeof(norm), "%s", cands[i]);
        const size_t nl = strlen(norm);
        if (nl < 4 || _stricmp(norm + nl - 4, ".vmt") != 0) {
            snprintf(norm + nl, sizeof(norm) - nl, ".vmt");
        }
        if (!CrossLoadFromDisk(norm)) continue;
        if (i == 1) snprintf(g_CrossTexMat, sizeof(g_CrossTexMat), "%s", cands[i]);
        return true;
    }
    g_CrossTexFailed = true;
    ConsoleMsg("P2DS: crosshair: could not load \"%s\" (put <name>.vmt + .vtf under <game>\\p2ds_content\\materials\\<name>.vmt or portal2_dlc3\\materials\\, then reload)\n",
               g_CrossTexMat[0] ? g_CrossTexMat : "crosshair.vmt");
    return false;
}
// ---- none 模式(玩家 m03603「那就把 official 改成 none 就是不加载任何插件准星」) ----
// 这一档插件**一笔都不画**: 引擎自己的准星(以及武器扩散、淡出)完全由游戏负责, 我们只让开位置.
// 之前那一版是"照搬官方贴图", 实测这个 build 的准星是 pak01 里的 sprite 图集、没有单张 vmt 可挂,
// 猜名字只会拿到 32x32 白色占位(玩家 m03453 看到的白方块) —— 所以那一档直接取消, 不再画几何冒充.
const char* CrossModeName() {
    if (g_CrossMode == 1) return "texture";
    if (g_CrossMode == 2) return "none";
    return "drawn";
}
// 换模式要让贴图模式重新装载.
void CrossTextureReload() {
    g_CrossTexReady  = false;
    g_CrossTexFailed = false;
}

// 贴图模式: 屏幕正中, 边长 S(texsize) 像素(可调), 宽高比按纹理走, 透明度取 g_CrossAlpha.
void CrosshairDrawTexture(int cx, int cy, float k) {
    if (!CrossEnsureTexture()) return;
    if (g_CrossTexW <= 0 || g_CrossTexH <= 0) return;
    int side = g_CrossTexSize;
    if (side < 2) side = 2;
    if (side > 256) side = 256;
    const int h = static_cast<int>(S(static_cast<float>(side)) * k);
    int w = h * g_CrossTexW / g_CrossTexH;
    if (w < 1) w = 1;
    const int x0 = cx - w / 2;
    const int y0 = cy - h / 2;
    int a = g_CrossAlpha;
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    DrawSetColor(g_Surface, 255, 255, 255, a);
    DrawSetTexture(g_Surface, g_CrossTexId);
    DrawTexturedRect(g_Surface, x0, y0, x0 + w, y0 + h);
    DrawSetColor(g_Surface, 255, 255, 255, 255);
}
// ---- 面板状态(与路线编辑器 / 情境面板同一套关闭语义: 开面板收菜单栏, 关面板只关自己) ----
bool  g_CrossUiOpen    = false;
int   g_CrossUiX       = 0;
int   g_CrossUiY       = 0;
bool  g_CrossUiPosSet  = false;
bool  g_CrossUiDrag    = false;
int   g_CrossUiDragDX  = 0;
int   g_CrossUiDragDY  = 0;
bool  g_CrossUiAte     = false;
bool  g_CrossUiPrevLbtn = false;
char  g_CrossUiSay[128] = {0};

enum {
    CU_MODE, CU_STYLE, CU_LEN_M, CU_LEN_P, CU_GAP_M, CU_GAP_P,
    CU_WID_M, CU_WID_P, CU_DOT_M, CU_DOT_P, CU_ALPHA_M, CU_ALPHA_P,
    CU_OUT, CU_COLOR, CU_TEX_M, CU_TEX_P, CU_RESET, CU_SAVE, CU_CLOSE
};

struct CrossUiBtn {
    const char* label;
    int x0, y0, x1, y1;
    int action;
};

struct CrossUiGeom {
    int px, py, pw, ph;
    int pvX0, pvY0, pvX1, pvY1;
    int rowY0, rowH;
    int lblX, valX, minusX, plusX, ctlW;
    int btnY, msgY;
};

CrossUiGeom g_CrossGeom;   // 全部字段由 CrossUiLayout 每帧写满
CrossUiBtn  g_CrossBtn[32];
int         g_CrossBtnCount = 0;

void CrossUiSay(const char* text) {
    snprintf(g_CrossUiSay, sizeof(g_CrossUiSay), "%s", text ? text : "");
}

void CrossUiLayout() {
    CrossUiGeom& g = g_CrossGeom;
    g.pw = S(520.0f);
    g.ph = S(520.0f);
    if (g.pw > g_ScrW - S(40.0f)) g.pw = g_ScrW - S(40.0f);
    if (g.ph > g_ScrH - S(40.0f)) g.ph = g_ScrH - S(40.0f);
    if (g.pw < S(320.0f)) g.pw = S(320.0f);
    if (g.ph < S(300.0f)) g.ph = S(300.0f);
    if (g_CrossUiPosSet) {
        g.px = g_CrossUiX;
        g.py = g_CrossUiY;
    } else {
        g.px = (g_ScrW - g.pw) / 2;
        g.py = (g_ScrH - g.ph) / 2;
    }
    if (g.px < S(6.0f)) g.px = S(6.0f);
    if (g.py < S(6.0f)) g.py = S(6.0f);
    if (g.px + g.pw > g_ScrW - S(6.0f)) g.px = g_ScrW - S(6.0f) - g.pw;
    if (g.py + g.ph > g_ScrH - S(6.0f)) g.py = g_ScrH - S(6.0f) - g.ph;
    g.pvX0 = g.px + S(14.0f);
    g.pvY0 = g.py + S(34.0f);
    g.pvX1 = g.px + g.pw - S(14.0f);
    g.pvY1 = g.pvY0 + S(96.0f);
    g.lblX  = g.px + S(16.0f);
    g.valX  = g.px + S(170.0f);
    g.minusX = g.px + S(140.0f);
    g.plusX  = g.px + S(250.0f);
    g.ctlW   = S(28.0f);
    g.rowY0 = g.pvY1 + S(10.0f);
    g.rowH  = S(26.0f);
    g.btnY  = g.py + g.ph - S(58.0f);
    g.msgY  = g.py + g.ph - S(28.0f);
}

void CrossUiAddBtn(int x, int y, int w, const char* label, int action) {
    if (g_CrossBtnCount >= 32) return;
    CrossUiBtn& b = g_CrossBtn[g_CrossBtnCount++];
    b.label = label;
    b.x0 = x;
    b.y0 = y;
    b.x1 = x + w;
    b.y1 = y + S(22.0f);
    b.action = action;
}

void CrossUiBuildWidgets() {
    CrossUiLayout();
    g_CrossBtnCount = 0;
    const CrossUiGeom& g = g_CrossGeom;
    const int rowW = g.ctlW;
    for (int r = 0; r < 10; ++r) {
        const int y = g.rowY0 + r * g.rowH;
        if (r == 0) {
            CrossUiAddBtn(g.valX, y, S(110.0f), "mode", CU_MODE);
        } else if (r == 1) {
            CrossUiAddBtn(g.valX, y, S(110.0f), "style", CU_STYLE);
        } else if (r == 2) {
            CrossUiAddBtn(g.minusX, y, rowW, "-", CU_LEN_M);
            CrossUiAddBtn(g.plusX, y, rowW, "+", CU_LEN_P);
        } else if (r == 3) {
            CrossUiAddBtn(g.minusX, y, rowW, "-", CU_GAP_M);
            CrossUiAddBtn(g.plusX, y, rowW, "+", CU_GAP_P);
        } else if (r == 4) {
            CrossUiAddBtn(g.minusX, y, rowW, "-", CU_WID_M);
            CrossUiAddBtn(g.plusX, y, rowW, "+", CU_WID_P);
        } else if (r == 5) {
            CrossUiAddBtn(g.minusX, y, rowW, "-", CU_DOT_M);
            CrossUiAddBtn(g.plusX, y, rowW, "+", CU_DOT_P);
        } else if (r == 6) {
            CrossUiAddBtn(g.minusX, y, rowW, "-", CU_ALPHA_M);
            CrossUiAddBtn(g.plusX, y, rowW, "+", CU_ALPHA_P);
        } else if (r == 7) {
            CrossUiAddBtn(g.valX, y, S(110.0f), "outline", CU_OUT);
        } else if (r == 8) {
            CrossUiAddBtn(g.valX, y, S(110.0f), "color", CU_COLOR);
        } else {
            CrossUiAddBtn(g.minusX, y, rowW, "-", CU_TEX_M);
            CrossUiAddBtn(g.plusX, y, rowW, "+", CU_TEX_P);
        }
    }
    const int by = g.btnY;
    CrossUiAddBtn(g.px + g.pw - S(14.0f) - S(66.0f), by, S(66.0f), "Reset", CU_RESET);
    CrossUiAddBtn(g.px + g.pw - S(14.0f) - S(138.0f), by, S(66.0f), "Save", CU_SAVE);
    CrossUiAddBtn(g.px + g.pw - S(14.0f) - S(210.0f), by, S(66.0f), "Close", CU_CLOSE);
    CrossUiAddBtn(g.px + g.pw - S(30.0f), g.py + S(3.0f), S(24.0f), "X", CU_CLOSE);
}
bool CrossUiVisibleNow() {
    if (!g_CrossUiOpen) return false;
    if (!ButtonsVisible()) return false;
    if (g_PopupOpen) return false;
    if (g_ScrW <= 0 || g_ScrH <= 0) return false;
    return true;
}

bool CrossUiWantsMouse(int mx, int my) {
    if (!CrossUiVisibleNow()) return false;
    const CrossUiGeom& g = g_CrossGeom;
    return (mx >= g.px && mx <= g.px + g.pw && my >= g.py && my <= g.py + g.ph);
}

bool CrossUiGetRect(int& x0, int& y0, int& x1, int& y1) {
    if (!CrossUiVisibleNow()) return false;
    CrossUiBuildWidgets();
    const CrossUiGeom& g = g_CrossGeom;
    x0 = g.px;
    y0 = g.py;
    x1 = g.px + g.pw;
    y1 = g.py + g.ph;
    return true;
}

bool CrossPanelIsOpen() { return g_CrossUiOpen; }

void CrossPanelOpen(bool on) {
    g_CrossUiOpen = on;
    g_CrossUiPrevLbtn = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    g_CrossUiDrag = false;
    if (on) {
        // 与另外两个全屏浮层互斥(教训 56: 同一时刻只允许一个模态面板)
        if (ScenePanelIsOpen()) ScenePanelOpen(false);
        if (PathEditorIsOpen()) PathEditorOpen(false);
        g_PopupOpen = false;
        CrossUiSay("drag the title bar to move it, X closes the panel");
        ConsoleMsg("P2DS: crosshair: panel open (main menu / pause only; p2ds_crosshair_panel 0 closes it)\n");
    } else {
        ConsoleMsg("P2DS: crosshair: panel closed\n");
    }
}

void CrossUiApply(int action) {
    switch (action) {
    case CU_MODE:   g_CrossMode = (g_CrossMode + 1) % 3;
                    CrossTextureReload();
                    if (g_CrossMode == 0) CrossUiSay("drawn mode: cross / dot / ring");
                    else if (g_CrossMode == 1) CrossUiSay("texture mode: drawn from g_CrossTexMat");
                    else CrossUiSay("none mode: no plugin crosshair, the game draws its own");
                    break;
    case CU_STYLE:  g_CrossStyle = (g_CrossStyle + 1) & 3;
                    CrossUiSay(CrossStyleName()); break;
    case CU_LEN_M:  if (g_CrossLen > 0) --g_CrossLen; break;
    case CU_LEN_P:  if (g_CrossLen < 40) ++g_CrossLen; break;
    case CU_GAP_M:  if (g_CrossGap > 0) --g_CrossGap; break;
    case CU_GAP_P:  if (g_CrossGap < 40) ++g_CrossGap; break;
    case CU_WID_M:  if (g_CrossWidth > 1) --g_CrossWidth; break;
    case CU_WID_P:  if (g_CrossWidth < 6) ++g_CrossWidth; break;
    case CU_DOT_M:  if (g_CrossDot > 0) --g_CrossDot; break;
    case CU_DOT_P:  if (g_CrossDot < 12) ++g_CrossDot; break;
    case CU_ALPHA_M: if (g_CrossAlpha >= 15) g_CrossAlpha -= 15; else g_CrossAlpha = 0; break;
    case CU_ALPHA_P: if (g_CrossAlpha <= 240) g_CrossAlpha += 15; else g_CrossAlpha = 255; break;
    case CU_OUT:    g_CrossOutline = g_CrossOutline ? 0 : 1; break;
    case CU_COLOR:  g_CrossColor = (g_CrossColor + 1) % 6;
                    CrossUiSay(CrossColorName()); break;
    case CU_TEX_M:  if (g_CrossTexSize > 4) g_CrossTexSize -= 4; break;
    case CU_TEX_P:  if (g_CrossTexSize < 256) g_CrossTexSize += 4; break;
    case CU_RESET:  g_CrossStyle = 0; g_CrossLen = 7; g_CrossGap = 3; g_CrossWidth = 1;
                    g_CrossDot = 2; g_CrossAlpha = 215; g_CrossOutline = 1; g_CrossColor = 0;
                    g_CrossTexSize = 64; CrossUiSay("back to the defaults"); break;
    case CU_SAVE:   CrossSaveNow(true); CrossUiSay("saved to crosshair.cfg"); break;
    default: break;
    }
}

bool CrossUiClick(int mx, int my) {
    CrossUiBuildWidgets();
    for (int i = 0; i < g_CrossBtnCount; ++i) {
        const CrossUiBtn& b = g_CrossBtn[i];
        if (mx < b.x0 || mx > b.x1 || my < b.y0 || my > b.y1) continue;
        if (b.action == CU_CLOSE) { CrossPanelOpen(false); return true; }
        CrossUiApply(b.action);
        return true;
    }
    const CrossUiGeom& g = g_CrossGeom;
    if (my >= g.py && my <= g.py + S(26.0f) && mx >= g.px && mx <= g.px + g.pw) {
        g_CrossUiDrag = true;
        g_CrossUiDragDX = mx - g.px;
        g_CrossUiDragDY = my - g.py;
        g_CrossUiPosSet = true;
        return true;
    }
    if (mx >= g.px && mx <= g.px + g.pw && my >= g.py && my <= g.py + g.ph) return true;
    return false;
}

void CrossPanelPoll() {
    g_CrossUiAte = false;
    if (!CrossUiVisibleNow()) {
        g_CrossUiPrevLbtn = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        g_CrossUiDrag = false;
        return;
    }
    CrossUiBuildWidgets();
    const bool lbtn  = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    const bool click = lbtn && !g_CrossUiPrevLbtn;
    g_CrossUiPrevLbtn = lbtn;
    if (!lbtn) g_CrossUiDrag = false;
    const CrossUiGeom& g = g_CrossGeom;
    if (g_CrossUiDrag && lbtn) {
        g_CrossUiX = g_MouseX - g_CrossUiDragDX;
        g_CrossUiY = g_MouseY - g_CrossUiDragDY;
        g_CrossUiPosSet = true;
        g_CrossUiAte = true;
    } else if (click && !SpriteUiCoversPoint(g_MouseX, g_MouseY)) {
        if (CrossUiClick(g_MouseX, g_MouseY)) g_CrossUiAte = true;
    }
    (void)g;
}

bool CrossUiAteClick() { return g_CrossUiAte; }
void DrawCrossPanel() {
    if (!CrossUiVisibleNow()) return;
    if (!g_Surface) return;
    CrossUiBuildWidgets();
    const CrossUiGeom& g = g_CrossGeom;
    int tall = (GetFontTall && UiFont()) ? GetFontTall(g_Surface, UiFont()) : S(15.0f);
    if (tall <= 0) tall = S(15.0f);
    const Color textCol = UiRgb(232, 236, 242, 240);
    const Color dimCol  = UiRgb(150, 160, 172, 220);
    const Color accent  = g_Pal.accent;
    const Color fieldBg = UiRgb(16, 18, 22, 235);
    const Color btnBg   = UiWithAlpha(g_Pal.idleFill, 220);
    const Color btnHot  = UiWithAlpha(g_Pal.hover, 200);

    DrawRect(0, 0, g_ScrW, g_ScrH, UiRgb(0, 0, 0, 120));
    DrawRect(g.px, g.py, g.px + g.pw, g.py + g.ph, UiWithAlpha(g_Pal.popupBg, 250));
    DrawRect(g.px, g.py, g.px + g.pw, g.py + S(26.0f), UiRgb(14, 16, 22, 252));
    DrawRect(g.px, g.py, g.px + g.pw, g.py + 1, accent);
    DrawText(g.px + S(12.0f), g.py + S(5.0f), textCol, "p2ds_crosshair - crosshair editor");
    DrawText(g.px + g.pw - S(150.0f), g.py + S(5.0f), accent, g_CrossOn ? "aim marker: ON" : "aim marker: OFF");

    // 预览区: 与游玩中同一份绘制代码, 只是放大 2 倍
    DrawRect(g.pvX0, g.pvY0, g.pvX1, g.pvY1, fieldBg);
    DrawRect(g.pvX0, g.pvY0, g.pvX1, g.pvY0 + 1, UiRgb(60, 66, 76, 220));
    const int pcx = (g.pvX0 + g.pvX1) / 2;
    const int pcy = (g.pvY0 + g.pvY1) / 2;
    if (g_CrossMode == 1) {
        if (g_CrossTexReady || CrossEnsureTexture()) {
            CrosshairDrawTexture(pcx, pcy, 2.0f);
        } else {
            DrawText(g.pvX0 + S(8.0f), pcy - tall / 2, dimCol, "no texture yet - use: p2ds_crosshair tex <file.vmt>");
        }
    } else if (g_CrossMode == 2) {
        DrawText(g.pvX0 + S(8.0f), pcy - tall / 2, dimCol, "none - the plugin draws nothing here");
    } else {
        CrosshairDrawAt(pcx, pcy, 2.0f);
    }
    DrawText(g.pvX0 + S(6.0f), g.pvY0 + S(3.0f), dimCol, "preview (2x)");

    char line[192];
    for (int r = 0; r < 10; ++r) {
        const int y = g.rowY0 + r * g.rowH;
        const int ty = y + (S(22.0f) - tall) / 2;
        const char* lbl = "";
        switch (r) {
        case 0: lbl = "Mode";     break;
        case 1: lbl = "Style";    break;
        case 2: lbl = "Length";   break;
        case 3: lbl = "Gap";      break;
        case 4: lbl = "Width";    break;
        case 5: lbl = "Dot";      break;
        case 6: lbl = "Alpha";    break;
        case 7: lbl = "Outline";  break;
        case 8: lbl = "Color";    break;
        default: lbl = "Tex size"; break;
        }
        DrawText(g.lblX, ty, dimCol, lbl);
        const char* val = "";
        switch (r) {
        case 0: val = CrossModeName(); break;
        case 1: val = CrossStyleName(); break;
        case 2: snprintf(line, sizeof(line), "%d", g_CrossLen); val = line; break;
        case 3: snprintf(line, sizeof(line), "%d", g_CrossGap); val = line; break;
        case 4: snprintf(line, sizeof(line), "%d", g_CrossWidth); val = line; break;
        case 5: snprintf(line, sizeof(line), "%d", g_CrossDot); val = line; break;
        case 6: snprintf(line, sizeof(line), "%d", g_CrossAlpha); val = line; break;
        case 7: val = g_CrossOutline ? "on" : "off"; break;
        case 8: val = CrossColorName(); break;
        default: snprintf(line, sizeof(line), "%d px", g_CrossTexSize); val = line; break;
        }
        if (r == 2 || r == 3 || r == 4 || r == 5 || r == 6 || r == 9) {
            DrawText(g.minusX + S(60.0f), ty, textCol, val);
        } else {
            DrawText(g.valX + S(118.0f), ty, textCol, val);
        }
    }

    if (g_CrossMode == 1) {
        snprintf(line, sizeof(line), Tr("texture: %s"), g_CrossTexMat[0] ? g_CrossTexMat : "(none - p2ds_crosshair tex <file.vmt>)");
        DrawText(g.lblX, g.msgY - S(20.0f), dimCol, line);
    } else if (g_CrossMode == 2) {
        snprintf(line, sizeof(line), Tr("none: no plugin crosshair (the game's own is untouched)"));
        DrawText(g.lblX, g.msgY - S(20.0f), dimCol, line);
    }

    for (int i = 0; i < g_CrossBtnCount; ++i) {
        const CrossUiBtn& b = g_CrossBtn[i];
        const bool hot = (g_MouseX >= b.x0 && g_MouseX <= b.x1 && g_MouseY >= b.y0 && g_MouseY <= b.y1);
        DrawRect(b.x0, b.y0, b.x1, b.y1, hot ? btnHot : btnBg);
        DrawRect(b.x0, b.y0, b.x1, b.y0 + 1, accent);
        const int tx = b.x0 + (b.x1 - b.x0 - MeasureUiText(b.label, tall)) / 2;
        DrawText(tx, b.y0 + (S(22.0f) - tall) / 2, textCol, b.label);
    }
    DrawText(g.lblX, g.msgY, dimCol, g_CrossUiSay[0] ? g_CrossUiSay : "drag the title bar to move it, X closes the panel");
}

void CmdCrosshair(const CCommand& args) {
    const char* sub = (args.ArgC() >= 2) ? args.Arg(1) : nullptr;
    bool changed = false;
    // 第百七十五轮(玩家 m04242「默认开启准心 要不然玩家自己弄个贴图发现不显示」): 选模式/换贴图
    // 本身就是"我要用它"的意思, 所以这两类子命令顺手把开关打开(原本关着才提示一声).
    bool autoOn = false;
    const bool wasOn = g_CrossOn;
    if (sub) {
        if (_stricmp(sub, "on") == 0) {
            g_CrossOn = true; changed = true;
        } else if (_stricmp(sub, "off") == 0) {
            g_CrossOn = false; changed = true;
        } else if (_stricmp(sub, "mode") == 0 && args.ArgC() >= 3) {
            const char* v = args.Arg(2);
            if (_stricmp(v, "drawn") == 0 || strcmp(v, "0") == 0) {
                g_CrossMode = 0; autoOn = true; changed = true;
            } else if (_stricmp(v, "texture") == 0 || strcmp(v, "1") == 0) {
                g_CrossMode = 1; autoOn = true; CrossTextureReload(); changed = true;
            } else if (_stricmp(v, "none") == 0 || _stricmp(v, "official") == 0 || _stricmp(v, "engine") == 0 || strcmp(v, "2") == 0) {
                g_CrossMode = 2; CrossTextureReload(); changed = true;
            } else {
                ConsoleMsg("P2DS: crosshair: mode must be drawn|texture|none\n");
                return;
            }
        } else if (_stricmp(sub, "style") == 0 && args.ArgC() >= 3) {
            g_CrossStyle = atoi(args.Arg(2)); changed = true;
        } else if (_stricmp(sub, "len") == 0 && args.ArgC() >= 3) {
            g_CrossLen = atoi(args.Arg(2)); changed = true;
        } else if (_stricmp(sub, "gap") == 0 && args.ArgC() >= 3) {
            g_CrossGap = atoi(args.Arg(2)); changed = true;
        } else if (_stricmp(sub, "width") == 0 && args.ArgC() >= 3) {
            g_CrossWidth = atoi(args.Arg(2)); changed = true;
        } else if (_stricmp(sub, "dot") == 0 && args.ArgC() >= 3) {
            g_CrossDot = atoi(args.Arg(2)); changed = true;
        } else if (_stricmp(sub, "alpha") == 0 && args.ArgC() >= 3) {
            g_CrossAlpha = atoi(args.Arg(2)); changed = true;
        } else if (_stricmp(sub, "outline") == 0 && args.ArgC() >= 3) {
            g_CrossOutline = atoi(args.Arg(2)) ? 1 : 0; changed = true;
        } else if (_stricmp(sub, "color") == 0 && args.ArgC() >= 3) {
            g_CrossColor = atoi(args.Arg(2)); changed = true;
        } else if (_stricmp(sub, "texsize") == 0 && args.ArgC() >= 3) {
            g_CrossTexSize = atoi(args.Arg(2)); changed = true;
        } else if (_stricmp(sub, "tex") == 0 && args.ArgC() >= 3) {
            snprintf(g_CrossTexMat, sizeof(g_CrossTexMat), "%s", args.Arg(2));
            g_CrossMode = 1; autoOn = true;
            CrossTextureReload();
            changed = true;
        } else if (_stricmp(sub, "reload") == 0) {
            CrossTextureReload();
            ConsoleMsg("P2DS: crosshair: texture will be re-read on the next frame\n");
        } else if (_stricmp(sub, "reset") == 0) {
            g_CrossStyle = 0; g_CrossLen = 7; g_CrossGap = 3; g_CrossWidth = 1;
            g_CrossDot = 2; g_CrossAlpha = 215; g_CrossOutline = 1; g_CrossColor = 0;
            g_CrossTexSize = 64;
            changed = true;
        } else if (_stricmp(sub, "save") == 0) {
            CrossSaveNow(true);
            return;
        } else {
            ConsoleMsg("P2DS: crosshair: unknown \"%s\" (try p2ds_crosshair with no args)\n", sub);
            return;
        }
        if (g_CrossStyle < 0 || g_CrossStyle > 3) g_CrossStyle = 0;
        if (g_CrossLen < 0) g_CrossLen = 0;
        if (g_CrossLen > 40) g_CrossLen = 40;
        if (g_CrossGap < 0) g_CrossGap = 0;
        if (g_CrossGap > 40) g_CrossGap = 40;
        if (g_CrossWidth < 1) g_CrossWidth = 1;
        if (g_CrossWidth > 6) g_CrossWidth = 6;
        if (g_CrossDot < 0) g_CrossDot = 0;
        if (g_CrossDot > 12) g_CrossDot = 12;
        if (g_CrossAlpha < 0) g_CrossAlpha = 0;
        if (g_CrossAlpha > 255) g_CrossAlpha = 255;
        if (g_CrossColor < 0 || g_CrossColor > 5) g_CrossColor = 0;
        if (g_CrossTexSize < 4) g_CrossTexSize = 4;
        if (g_CrossTexSize > 256) g_CrossTexSize = 256;
        if (changed) CrossSaveNow(false);
    }
    if (autoOn) {
        g_CrossOn = true;
        changed = true;
        if (!wasOn) ConsoleMsg("P2DS: crosshair: aim marker switched ON (choosing a mode/texture turns it on)\n");
    }
    ConsoleMsg("P2DS: crosshair: %s, mode=%s, style=%s, len=%d gap=%d width=%d dot=%d alpha=%d outline=%d color=%s texsize=%d tex=%s\n",
               g_CrossOn ? "on" : "off", CrossModeName(), CrossStyleName(),
               g_CrossLen, g_CrossGap, g_CrossWidth, g_CrossDot, g_CrossAlpha, g_CrossOutline,
               CrossColorName(), g_CrossTexSize, g_CrossTexMat[0] ? g_CrossTexMat : "-");
    // 第百七十四轮(玩家 m04230「面板显示成功了 但是准心没图片」): 状态行第一个词就是 on/off,
    // 面板预览不受开关影响(它直接调绘制函数), 所以"面板有图、游戏里没图"最常见的原因就是它被关了.
    if (!g_CrossOn) {
        ConsoleMsg("P2DS: crosshair: the aim marker is OFF - the panel preview still draws, the in-game one does not "
                   "(p2ds_crosshair on)\n");
    }
    if (!sub) {
        ConsoleMsg("P2DS: crosshair: usage: p2ds_crosshair <on|off|mode drawn|texture|none|style 0..3|len n|gap n|width n|dot n|alpha n|outline 0|1|color 0..5|texsize n|tex <file.vmt>|reload|reset|save>\n");
        ConsoleMsg("P2DS: crosshair:   panel: p2ds_crosshair_panel [0|1] (also p2ds_crosshair_ui); settings live in p2ds_content\\crosshair.cfg\n");
    ConsoleMsg("P2DS: crosshair:   modes: none (no plugin crosshair, default), drawn (our styles), texture (your own .vmt under p2ds_content\\materials, portal2_dlc3 or portal2 materials)\n");
    }
}

void CmdCrosshairPanel(const CCommand& args) {
    const char* v = (args.ArgC() >= 2) ? args.Arg(1) : nullptr;
    bool want = !CrossPanelIsOpen();
    if (v) {
        if (v[0] == '0' || _stricmp(v, "off") == 0) want = false;
        else if (v[0] == '1' || _stricmp(v, "on") == 0) want = true;
    }
    CrossPanelOpen(want);
}

struct CrossCmdDef {
    const char*       name;
    void            (*fn)(const CCommand&);
    const char*       help;
    ConCommand*       cmd;
};

CrossCmdDef g_CrossCmds[] = {
    { "p2ds_crosshair",       &CmdCrosshair,      "p2ds_crosshair [on|off|mode|style|len|gap|width|dot|alpha|outline|color|texsize|tex|reload|reset|save] - the aim marker (drawn or a texture)", nullptr },
    { "p2ds_crosshair_panel", &CmdCrosshairPanel, "p2ds_crosshair_panel [0|1] - open or close the crosshair editor (main menu / pause only)", nullptr },
    { "p2ds_crosshair_ui",    &CmdCrosshairPanel, "p2ds_crosshair_ui [0|1] - same command as p2ds_crosshair_panel", nullptr },
};

const int g_CrossCmdCount = (int)(sizeof(g_CrossCmds) / sizeof(g_CrossCmds[0]));

void CrossRegisterCmds(void* cvar) {
    if (!cvar || !RegisterConCommand || !g_RealConCmdVTable) return;
    for (int i = 0; i < g_CrossCmdCount; ++i) {
        CrossCmdDef& e = g_CrossCmds[i];
        if (e.cmd) continue;
        e.cmd = new ConCommand(e.name, e.fn, e.help, FCVAR_NONE);
        *(void**)e.cmd = g_RealConCmdVTable;
        RegisterConCommand(cvar, e.cmd);
    }
}

void CrossUnregisterCmds(void* cvar) {
    if (!cvar || !UnregisterConCommand) return;
    for (int i = 0; i < g_CrossCmdCount; ++i) {
        if (g_CrossCmds[i].cmd) UnregisterConCommand(cvar, g_CrossCmds[i].cmd);
    }
}

void CrossDeleteCmds() {
    for (int i = 0; i < g_CrossCmdCount; ++i) {
        delete g_CrossCmds[i].cmd;
        g_CrossCmds[i].cmd = nullptr;
    }
}
