// ============================================================================
// 绘制
// ============================================================================
void DrawMenuBar() {
    const int barW = S(480.0f), barH = S(34.0f);   // 与弹窗同宽
    const int bd   = S(2.0f);                      // 边框厚度, 与 DrawPopup 那一圈相同
    int x0 = g_BarX, y0 = g_BarY;
    int x1 = g_BarX + barW, y1 = y0 + barH;
    // 弹窗的边框画在面板外面(DrawPopup 第一行: px-bd .. px+popW+bd), 所以它的外沿每侧比
    // barX..barX+barW 宽 bd. 菜单栏的底色和边框必须画到那条外沿上, 否则看着比下面的弹窗
    // 窄几个像素(玩家 m08534). 文字与 Settings 按钮仍按 x0/x1 排版, 命中区不变.
    const int ox0 = x0 - bd, ox1 = x1 + bd;

    Color barBg   = g_Pal.barBg;
    Color barLine = g_Pal.accent;
    Color setBg   = (g_PopupOpen && g_PopupView == 1) ? g_Pal.accent
                                                      : g_Pal.idleFill;
    Color setHover = g_Pal.hover;

    DrawRect(ox0, y0, ox1, y1, barBg);
    DrawRect(ox0, y0, ox1, y0 + bd, barLine);   // 顶部蓝线
    // 玩家 m08141: 这条栏就是拖动区(拖它连设置弹窗一起搬), 原来只有顶部一条线,
    // 左右两头敞着像个没封口的条子 -> 补两侧竖线; 弹窗关着时再补一条底边, 整条才算闭合.
    // 弹窗开着时底边由弹窗自己的边框接着(两条竖线正好落在弹窗边框的延长线上), 所以不必重复画.
    DrawRect(ox0, y0, ox0 + bd, y1, barLine);
    DrawRect(ox1 - bd, y0, ox1, y1, barLine);
    if (!g_PopupOpen) DrawRect(ox0, y1 - bd, ox1, y1, barLine);

    DrawText(x0 + S(14.0f), y0 + S(8.0f), {255, 255, 255, 255}, "P2DS");

    int sx0 = 0, sy0 = 0, sx1 = 0, sy1 = 0;
    int ptx0 = 0, pty0 = 0, ptx1 = 0, pty1 = 0;
    GetBarButtonsGeom(sx0, sy0, sx1, sy1, ptx0, pty0, ptx1, pty1);
    bool hover = InRect(g_MouseX, g_MouseY, sx0, sy0, sx1, sy1);
    DrawRect(sx0, sy0, sx1, sy1, hover ? setHover : setBg);
    DrawText(sx0 + S(18.0f), sy0 + S(4.0f), {255, 255, 255, 255}, "Settings");

    // 路线编辑器入口(第百三十三轮): 与 `p2ds_path_ui` 同一个开关; 开着时按钮常亮, 一眼能看出它还开着.
    bool ptHot = InRect(g_MouseX, g_MouseY, ptx0, pty0, ptx1, pty1);
    Color ptBg = PathEditorIsOpen() ? g_Pal.accent : g_Pal.idleFill;
    DrawRect(ptx0, pty0, ptx1, pty1, ptHot ? setHover : ptBg);
    DrawText(ptx0 + S(9.0f), pty0 + S(4.0f), {255, 255, 255, 255}, "Path Editor");

    // 情境面板入口(第百五十三轮): 贴在 Path Editor 左边, 开着时按钮常亮
    const int scX1 = ptx0 - S(6.0f);
    const int scX0 = scX1 - S(74.0f);
    bool scHot = InRect(g_MouseX, g_MouseY, scX0, pty0, scX1, pty1);
    Color scBg = ScenePanelIsOpen() ? g_Pal.accent : g_Pal.idleFill;
    DrawRect(scX0, pty0, scX1, pty1, scHot ? setHover : scBg);
    DrawText(scX0 + S(14.0f), pty0 + S(4.0f), {255, 255, 255, 255}, "Scene");
}

void DrawCircleButton() {
    int bx = 0, by = 0, radius = 0;
    GetCircleButtonGeom(bx, by, radius);   // 与命中判定同源(第六十二轮)

    bool hover = false;
    {
        int dx = g_MouseX - bx;
        int dy = g_MouseY - by;
        hover = (dx * dx + dy * dy) <= (radius + S(4.0f)) * (radius + S(4.0f));
    }

    if (IconEnsureUploaded()) {
        DrawFilledCircle(bx, by, radius, {60, 60, 60, 150});
        // 关键: 重置调制色为白色, 否则纹理被上一个 DrawSetColor 染色
        DrawSetColor(g_Surface, 255, 255, 255, 255);
        DrawSetTexture(g_Surface, g_IconTexture);
        DrawTexturedRect(g_Surface, bx - radius, by - radius, bx + radius, by + radius);
    } else {
        DrawFilledCircle(bx, by, radius, hover ? g_Pal.hover
                                               : g_Pal.accent);
    }

    if (hover) {
        DrawColoredCircle(g_Surface, bx, by, static_cast<float>(radius + S(3.0f)),
                          255, 255, 255, 200);
    } else {
        DrawColoredCircle(g_Surface, bx, by, static_cast<float>(radius),
                          255, 255, 255, 120);
    }
}

void DrawPopup() {
    const int popW = S(480.0f), popH = S(P2DS_POPUP_H);
    int px = 0, py = 0;
    CalcPopupPos(px, py);

    Color border  = g_Pal.accent;
    Color bg      = g_Pal.popupBg;
    Color fieldBg = g_Pal.fieldBg;
    Color focusBd = g_Pal.hover;
    Color idleBd  = g_Pal.idleBd;

    DrawRect(px - S(2.0f), py - S(2.0f), px + popW + S(2.0f), py + popH + S(2.0f), border);
    DrawRect(px, py, px + popW, py + popH, bg);

    // ---- 右上角 X 关闭按钮(两个视图都有) ----
    {
        const int cx0 = px + popW - S(30.0f), cx1 = px + popW - S(8.0f);
        const int cy0 = py + S(10.0f), cy1 = py + S(32.0f);
        bool closeHover = InRect(g_MouseX, g_MouseY, cx0, cy0, cx1, cy1);
        DrawRect(cx0, cy0, cx1, cy1,
                 closeHover ? Color{196, 62, 62, 255} : g_Pal.idleFill);
        DrawSetColor(g_Surface, 255, 255, 255, 255);
        DrawLine(g_Surface, cx0 + S(4.0f), cy0 + S(4.0f), cx1 - S(4.0f), cy1 - S(4.0f));
        DrawLine(g_Surface, cx1 - S(4.0f), cy0 + S(4.0f), cx0 + S(4.0f), cy1 - S(4.0f));
    }

    if (g_PopupView == 0) {
        // ---- 主页 ----
        DrawText(px + S(20.0f), py + S(18.0f), {255, 255, 255, 255}, "P2DS - Portal 2 + DeepSeek");
        DrawRect(px + S(16.0f), py + S(46.0f), px + popW - S(16.0f), py + S(48.0f), UiWithAlpha(g_Pal.accent, 160));
        DrawText(px + S(20.0f), py + S(70.0f), {210, 210, 220, 255}, "Welcome to the P2DS plugin!");
        DrawText(px + S(20.0f), py + S(96.0f), {210, 210, 220, 255}, "Click Settings on the bar above to edit the");
        DrawText(px + S(20.0f), py + S(122.0f), {210, 210, 220, 255}, "configure the DeepSeek model and API key.");
        DrawText(px + S(20.0f), py + S(160.0f), {210, 210, 220, 255}, "This UI only shows in the main menu or");
        DrawText(px + S(20.0f), py + S(186.0f), {210, 210, 220, 255}, "while the game is paused.");
        // 版本与开发者署名(2026-08-22; UI 英文——游戏字体无中文字形)
        DrawText(px + S(20.0f), py + S(232.0f), {140, 145, 165, 255},
                 "Version " P2DS_VERSION_STR);
        DrawText(px + S(20.0f), py + S(258.0f), {140, 145, 165, 255},
                 "Developer: " P2DS_DEV_NAME_ASCII);
        DrawText(px + S(20.0f), py + popH - S(40.0f), {150, 150, 160, 255},
                 "Click X (top right) or the circle button to close.");
    } else {
        // ---- 设置 ----
        DrawText(px + S(20.0f), py + S(18.0f), {255, 255, 255, 255}, "DeepSeek Settings");
        DrawRect(px + S(16.0f), py + S(46.0f), px + popW - S(16.0f), py + S(48.0f), UiWithAlpha(g_Pal.accent, 160));

        DrawText(px + S(20.0f), py + S(66.0f), {210, 210, 220, 255}, "Model:");
        DrawText(px + S(20.0f), py + S(108.0f), {210, 210, 220, 255}, "API Key:");

        // 模型选择器: Flash / Pro (No Vision) 两个按钮(2026-11-14: 三选一合并成两选一;
        // Flash 自带看图, 会话历史 conv_vision_*; Pro 没有图像输入, 会话历史 conv_*)
        bool flashSel = (strcmp(g_Model, P2DS_MODEL_FLASH) == 0);
        bool proSel   = (strcmp(g_Model, P2DS_MODEL_PRO) == 0);
        // 2026-08-24: autoplay 期间模型锁定 Flash, 两个按钮整体禁用(灰色)
        Color mdlBd  = g_AutoPlay ? Color{110, 110, 120, 255} : focusBd;
        Color mdlSel = g_AutoPlay ? Color{160, 160, 170, 255}
                                  : Color{255, 255, 255, 255};
        Color mdlIdl = g_AutoPlay ? Color{110, 112, 130, 255}
                                  : Color{210, 210, 220, 255};
        // 第六十八轮: 两个按钮等宽 + 按钮里的文字水平居中(原来两个按钮宽度不同,
        // 文字还是硬写 +22 / +26 的偏置, 玩家反馈 "flash 和 pro 的按钮长短不一").
        int fbX0 = 0, fbX1 = 0, pbX0 = 0, pbX1 = 0;
        GetModelRowGeom(px, fbX0, fbX1, pbX0, pbX1);
        const int mdlTall = (GetFontTall && g_Font && g_Surface) ? GetFontTall(g_Surface, g_Font)
                                                                : S(20.0f);
        const char* mdlFTxt = "Flash";
        const char* mdlPTxt = "Pro (No Vision)";
        int mdlFW = (g_Font && g_Surface) ? TextWidthFont(mdlFTxt, mdlTall) : 0;
        int mdlPW = (g_Font && g_Surface) ? TextWidthFont(mdlPTxt, mdlTall) : 0;
        int mdlFX = fbX0 + S(10.0f), mdlPX = pbX0 + S(10.0f);
        if (mdlFW > 0 && mdlFW < (fbX1 - fbX0) - S(8.0f)) mdlFX = fbX0 + ((fbX1 - fbX0) - mdlFW) / 2;
        if (mdlPW > 0 && mdlPW < (pbX1 - pbX0) - S(8.0f)) mdlPX = pbX0 + ((pbX1 - pbX0) - mdlPW) / 2;
        DrawRect(fbX0, py + S(62.0f), fbX1, py + S(90.0f), flashSel ? mdlBd : idleBd);
        DrawRect(fbX0 + S(2.0f), py + S(64.0f), fbX1 - S(2.0f), py + S(88.0f), fieldBg);
        DrawText(mdlFX, py + S(70.0f), flashSel ? mdlSel : mdlIdl, mdlFTxt);
        DrawRect(pbX0, py + S(62.0f), pbX1, py + S(90.0f), proSel ? mdlBd : idleBd);
        DrawRect(pbX0 + S(2.0f), py + S(64.0f), pbX1 - S(2.0f), py + S(88.0f), fieldBg);
        DrawText(mdlPX, py + S(70.0f), proSel ? mdlSel : mdlIdl, mdlPTxt);

        DrawRect(px + S(150.0f), py + S(104.0f), px + popW - S(20.0f), py + S(132.0f),
                 g_FocusField == 2 ? focusBd : idleBd);
        DrawRect(px + S(152.0f), py + S(106.0f), px + popW - S(22.0f), py + S(130.0f), fieldBg);
        // 未聚焦时显示掩码, 聚焦时显示编辑缓冲(点击聚焦会先清空)
        // 第六十八轮: 掩码 ***PROTECTED*** 水平居中于输入框(玩家反馈 "没有居中于框中");
        // 聚焦编辑时仍左对齐(边打字边居中会左右跳).
        {
            const bool keyEditing = (g_FocusField == 2);
            const char* keyTxt = keyEditing ? g_KeyEdit : (g_Key[0] ? P2DS_KEY_MASK : "");
            const int keyTall = (GetFontTall && g_Font && g_Surface) ? GetFontTall(g_Surface, g_Font)
                                                                    : S(20.0f);
            const int keyInX0 = px + S(152.0f), keyInX1 = px + S(458.0f);   // 内框(与上面两层 DrawRect 一致)
            int keyX = px + S(160.0f);
            if (!keyEditing && keyTxt[0] && g_Font && g_Surface) {
                const int keyW = TextWidthFont(keyTxt, keyTall);
                if (keyW > 0 && keyW < (keyInX1 - keyInX0) - S(8.0f)) {
                    keyX = keyInX0 + ((keyInX1 - keyInX0) - keyW) / 2;
                }
            }
            DrawText(keyX, py + S(112.0f), {230, 230, 240, 255}, keyTxt);
        }

        // 深度思考 / 搜索模式开关(点击切换; ON 蓝底, OFF 灰底)
        {
            int tx0 = px + S(150.0f), tx1 = px + S(230.0f);
            int ty0 = py + S(138.0f), ty1 = py + S(162.0f);
            bool hov = InRect(g_MouseX, g_MouseY, tx0, ty0, tx1, ty1);
            DrawRect(tx0, ty0, tx1, ty1,
                     g_Thinking ? g_Pal.accent
                                : (hov ? g_Pal.hover : idleBd));
            DrawText(px + S(20.0f), ty0 + S(6.0f), {210, 210, 220, 255}, "Deep Think:");
            DrawText(tx0 + S(26.0f), ty0 + S(6.0f), {255, 255, 255, 255},
                     g_Thinking ? "ON" : "OFF");
        }
        {
            int tx0 = px + S(150.0f), tx1 = px + S(230.0f);
            int ty0 = py + S(168.0f), ty1 = py + S(192.0f);
            bool hov = InRect(g_MouseX, g_MouseY, tx0, ty0, tx1, ty1);
            DrawRect(tx0, ty0, tx1, ty1,
                     g_Search ? g_Pal.accent
                              : (hov ? g_Pal.hover : idleBd));
            DrawText(px + S(20.0f), ty0 + S(6.0f), {210, 210, 220, 255}, "Search:");
            DrawText(tx0 + S(26.0f), ty0 + S(6.0f), {255, 255, 255, 255},
                     g_Search ? "ON" : "OFF");
        }
        // AutoPlay 一键自动游玩开关(2026-08-24): ON 红色(特殊模式), OFF 灰
        {
            int tx0 = px + S(150.0f), tx1 = px + S(230.0f);
            int ty0 = py + S(198.0f), ty1 = py + S(222.0f);
            bool hov = InRect(g_MouseX, g_MouseY, tx0, ty0, tx1, ty1);
            DrawRect(tx0, ty0, tx1, ty1,
                     g_AutoPlay ? Color{196, 58, 58, 255}
                                : (hov ? g_Pal.hover : idleBd));
            DrawText(px + S(20.0f), ty0 + S(6.0f), {210, 210, 220, 255}, "AutoPlay:");
            DrawText(tx0 + S(26.0f), ty0 + S(6.0f), {255, 255, 255, 255},
                     g_AutoPlay ? "ON" : "OFF");
        }
        // 语音朗读开关(v0.4.0, 2026-11-14): 默认 OFF; 开启后 DeepSeek 的回复
        // 会用语音合成朗读出来(官方 TTS, 3 元/万计费字符), 玩家自行决定开不开
        {
            int tx0 = px + S(150.0f), tx1 = px + S(230.0f);
            int ty0 = py + S(232.0f), ty1 = py + S(256.0f);
            bool hov = InRect(g_MouseX, g_MouseY, tx0, ty0, tx1, ty1);
            DrawRect(tx0, ty0, tx1, ty1,
                     g_Tts ? g_Pal.accent
                           : (hov ? g_Pal.hover : idleBd));
            DrawText(px + S(20.0f), ty0 + S(6.0f), {210, 210, 220, 255}, "Speak Reply:");
            DrawText(tx0 + S(26.0f), ty0 + S(6.0f), {255, 255, 255, 255},
                     g_Tts ? "ON" : "OFF");
        }
        // 朗读音量滑条(v0.4.0): 0-100%, 默认 100%; 拖动实时生效, 松手落盘.
        // 音量在插件侧对 16 位样本定标, 不碰系统音量, 与游戏音量互不影响.
        {
            int lx0 = px + S(20.0f);
            int trackX0 = px + S(150.0f), trackX1 = px + S(360.0f);
            int cyy = py + S(274.0f);
            DrawText(lx0, cyy - S(6.0f), {210, 210, 220, 255}, "Volume:");
            DrawRect(trackX0, cyy - S(3.0f), trackX1, cyy + S(3.0f), fieldBg);
            const int fillX = trackX0 + (trackX1 - trackX0) * g_TtsVolume / 100;
            if (fillX > trackX0) {
                DrawRect(trackX0, cyy - S(3.0f), fillX, cyy + S(3.0f),
                         g_Pal.accent);
            }
            DrawRect(fillX - S(4.0f), cyy - S(8.0f), fillX + S(4.0f), cyy + S(8.0f),
                     g_Pal.knob);
            char volTxt[16];
            snprintf(volTxt, sizeof(volTxt), "%d%%", g_TtsVolume);
            // 第六十八轮: 百分比与下面 UI Color 行的 Default 按钮对齐(玩家要求), 居中到
            // 同一个按钮中轴; 极端字号下按钮矩形取不到宽度就退回轨道右侧老位置.
            {
                const int volTall = (GetFontTall && g_Font && g_Surface) ? GetFontTall(g_Surface, g_Font)
                                                                        : S(20.0f);
                int volT0 = 0, volT1 = 0, volTY0 = 0, volTY1 = 0;
                int volD0 = 0, volD1 = 0, volDY0 = 0, volDY1 = 0, volCyy = 0;
                GetUiColorRowGeom(px, py, volT0, volT1, volTY0, volTY1,
                                  volD0, volD1, volDY0, volDY1, volCyy);
                int volX = trackX1 + S(16.0f);
                const int volW = (g_Font && g_Surface) ? TextWidthFont(volTxt, volTall) : 0;
                if (volW > 0 && volD1 > volD0) volX = volD0 + ((volD1 - volD0) - volW) / 2;
                DrawText(volX, cyy - S(6.0f), {230, 230, 240, 255}, volTxt);
            }
        }
        // 界面配色滑条(第六十三轮, 2026-11-15 玩家要求): 整套界面共用一个色相, 默认 230 = 原来的蓝.
        // 轨道画成彩虹(24 段, 每段 15 度), 玩家一眼看出拖到哪是什么颜色; 右侧是度数与 Default 按钮.
        // 几何与 ProcessInput 的命中区共用 GetUiColorRowGeom(第六十四轮), 画在哪儿就点在哪儿.
        {
            int lx0 = px + S(20.0f);
            int trackX0 = 0, trackX1 = 0, trackY0 = 0, trackY1 = 0;
            int defX0 = 0, defX1 = 0, defY0 = 0, defY1 = 0;
            int cyy = 0;
            GetUiColorRowGeom(px, py, trackX0, trackX1, trackY0, trackY1,
                              defX0, defX1, defY0, defY1, cyy);
            DrawText(lx0, cyy - S(6.0f), {210, 210, 220, 255}, "UI Color:");
            const int segs = 24;
            for (int i = 0; i < segs; ++i) {
                int sx = trackX0 + (trackX1 - trackX0) * i / segs;
                int ex = trackX0 + (trackX1 - trackX0) * (i + 1) / segs;
                DrawRect(sx, cyy - S(3.0f), ex, cyy + S(3.0f),
                         UiTone(i * (360 / segs), 0.85f, 1.0f, 255));
            }
            const int hueX = trackX0 + (trackX1 - trackX0) * g_UiHue / P2DS_UI_HUE_LIMIT;
            DrawRect(hueX - S(4.0f), cyy - S(8.0f), hueX + S(4.0f), cyy + S(8.0f), g_Pal.knob);
            char hueTxt[16];
            snprintf(hueTxt, sizeof(hueTxt), "%d", g_UiHue);
            DrawText(trackX1 + S(12.0f), cyy - S(6.0f), {230, 230, 240, 255}, hueTxt);
            // Default 按钮(第六十四轮): 一键回默认蓝 + 浓淡 50.
            // 第六十七轮(2026-11-15 玩家要求"左右边封口"): 四边都用当前主色描 2px 闭合成一个完整的框,
            // 顺便当"当前主色"的小样; 文字改成按实测宽度水平居中 + 垂直居中, 不再写死 +10/+5.
            const bool defHov = InRect(g_MouseX, g_MouseY, defX0, defY0, defX1, defY1);
            DrawRect(defX0, defY0, defX1, defY1, defHov ? g_Pal.idleFill : fieldBg);
            const int defBd = S(2.0f);
            DrawRect(defX0, defY0, defX1, defY0 + defBd, g_Pal.accent);              // 上
            DrawRect(defX0, defY1 - defBd, defX1, defY1, g_Pal.accent);              // 下
            DrawRect(defX0, defY0, defX0 + defBd, defY1, g_Pal.accent);              // 左(封口)
            DrawRect(defX1 - defBd, defY0, defX1, defY1, g_Pal.accent);              // 右(封口)
            const int defTall = (GetFontTall && g_Font && g_Surface) ? GetFontTall(g_Surface, g_Font) : S(20.0f);
            const int defTw = (g_Font && g_Surface) ? TextWidthFont("Default", defTall) : 0;
            const int defInner = defX1 - defX0 - defBd * 2;
            int defTx = defX0 + defBd + S(2.0f);
            if (defTw > 0 && defTw <= defInner) defTx = defX0 + (defX1 - defX0 - defTw) / 2;
            int defTy = defY0 + (defY1 - defY0 - defTall) / 2;
            if (defTy < defY0 + defBd) defTy = defY0 + defBd;
            DrawText(defTx, defTy, {230, 230, 240, 255}, "Default");
        }

        // 界面浓淡滑条(第六十五轮, 2026-11-15 玩家要求: 选项越多越好):
        // 轨道从"无彩灰"渐变到"当前色相的浓色", 一眼看出往哪边拉是什么效果.
        // 0 = 灰/黑白, 50 = 现状, 100 = 最浓最深; 右侧显示数值, 最右端给一个"回到 50"的短提示.
        {
            int lx0 = px + S(20.0f);
            int tX0 = 0, tX1 = 0, tY0 = 0, tY1 = 0;
            int tcyy = 0;
            GetUiToneRowGeom(px, py, tX0, tX1, tY0, tY1, tcyy);
            DrawText(lx0, tcyy - S(6.0f), {210, 210, 220, 255}, "Tone:");
            const int tsegs = 20;
            for (int i = 0; i < tsegs; ++i) {
                const int sx = tX0 + (tX1 - tX0) * i / tsegs;
                const int ex = tX0 + (tX1 - tX0) * (i + 1) / tsegs;
                const int tval = i * P2DS_UI_TONE_LIMIT / (tsegs - 1);
                float sMul = 1.0f, vMul = 1.0f;
                UiToneFactors(tval, sMul, vMul);
                DrawRect(sx, tcyy - S(3.0f), ex, tcyy + S(3.0f),
                         UiTone(g_UiHue, 0.85f * sMul, 1.0f * vMul, 255));
            }
            const int tX = tX0 + (tX1 - tX0) * g_UiTone / P2DS_UI_TONE_LIMIT;
            DrawRect(tX - S(4.0f), tcyy - S(8.0f), tX + S(4.0f), tcyy + S(8.0f), g_Pal.knob);
            char toneTxt[16];
            snprintf(toneTxt, sizeof(toneTxt), "%d", g_UiTone);
            DrawText(tX1 + S(12.0f), tcyy - S(6.0f), {230, 230, 240, 255}, toneTxt);
            // 第六十八轮: "normal" 不写死偏移, 改成**跟着 Default 按钮走** —— 取同一个按钮矩形,
            // 水平居中到按钮的中轴(和按钮里的 "Default" 文字同一条中轴); 贴按钮右边缘太靠右,
            // 玩家实测"没有和 Default 对齐". 宽度按实测字宽算, 换分辨率/字号也不会偏.
            const char* toneLbl = (g_UiTone == P2DS_UI_TONE_DEFAULT) ? "normal" : "";
            if (toneLbl[0]) {
                int cTrack0 = 0, cTrack1 = 0, cTrackY0 = 0, cTrackY1 = 0, cCyy = 0;
                int cDefX0 = 0, cDefX1 = 0, cDefY0 = 0, cDefY1 = 0;
                GetUiColorRowGeom(px, py, cTrack0, cTrack1, cTrackY0, cTrackY1,
                                  cDefX0, cDefX1, cDefY0, cDefY1, cCyy);
                const int lblTall = (GetFontTall && g_Font && g_Surface) ? GetFontTall(g_Surface, g_Font) : S(20.0f);
                const int lblW = (g_Font && g_Surface) ? TextWidthFont(toneLbl, lblTall) : S(42.0f);
                int lblX = cDefX0 + ((cDefX1 - cDefX0) - lblW) / 2;   // 与按钮中轴对齐
                if (lblX < tX1 + S(10.0f)) lblX = tX1 + S(10.0f);      // 再挤也别压到浓淡数字
                DrawText(lblX, tcyy - S(6.0f), {150, 152, 168, 255}, toneLbl);
            }
        }

        // 音色切换(v0.4.0, 2026-11-14 玩家要求): stella(女声, 官方默认) / tide(男声).
        // 与 Model 栏同一套画法(选中蓝边亮字); 点击立即落盘, 下一次朗读生效,
        // 开着朗读时顺便念一句试听(几个字符的费用, 可立刻听出差别)
        {
            int vy0 = py + S(364.0f), vy1 = py + S(388.0f);   // 第六十三轮: 下移 36 / 第六十五轮: 再下移 36
            int stX0 = px + S(150.0f), stX1 = px + S(250.0f);
            int tdX0 = px + S(260.0f), tdX1 = px + S(360.0f);
            const bool stellaSel = (strcmp(g_TtsVoice, "tide") != 0);
            const bool tideSel = !stellaSel;
            bool stHov = InRect(g_MouseX, g_MouseY, stX0, vy0, stX1, vy1);
            bool tdHov = InRect(g_MouseX, g_MouseY, tdX0, vy0, tdX1, vy1);
            DrawText(px + S(20.0f), vy0 + S(6.0f), {210, 210, 220, 255}, "Voice:");
            DrawRect(stX0, vy0, stX1, vy1, stellaSel ? mdlBd : idleBd);
            DrawRect(stX0 + S(2.0f), vy0 + S(2.0f), stX1 - S(2.0f), vy1 - S(2.0f), fieldBg);
            DrawText(stX0 + S(14.0f), vy0 + S(6.0f),
                     stellaSel ? mdlSel : (stHov ? mdlSel : mdlIdl), "Stella (F)");
            DrawRect(tdX0, vy0, tdX1, vy1, tideSel ? mdlBd : idleBd);
            DrawRect(tdX0 + S(2.0f), vy0 + S(2.0f), tdX1 - S(2.0f), vy1 - S(2.0f), fieldBg);
            DrawText(tdX0 + S(20.0f), vy0 + S(6.0f),
                     tideSel ? mdlSel : (tdHov ? mdlSel : mdlIdl), "Tide (M)");
        }

        // 说话热键绑定(v0.5.0, 2026-11-14 玩家要求): 点一下进入监听, 玩家按哪个键就绑哪个.
        // 按键名与命令串在 bind 里都带双引号(玩家提醒: 否则引擎可能拆错).
        // 2026-11-14 再改: 黑框宽度按文字实时收放(未绑定/已绑定/等待按键 三种),
        // 右侧加 Clear 按钮(清空绑定 = unbind "<键>"); 监听中变成 Cancel.
        {
            int ky0 = py + S(394.0f), ky1 = py + S(418.0f);   // 第六十三轮: 下移 36 / 第六十五轮: 再下移 36
            char kLabel[64] = {0};
            int kx0 = 0, kx1 = 0, clrX0 = 0, clrX1 = 0;
            GetVoiceKeyRowGeometry(px, kLabel, sizeof(kLabel), kx0, kx1, clrX0, clrX1);
            const bool kHov = InRect(g_MouseX, g_MouseY, kx0, ky0, kx1, ky1);
            const bool clrHov = InRect(g_MouseX, g_MouseY, clrX0, ky0, clrX1, ky1);
            const bool clrActive = g_VoiceKeyListening || g_VoiceKey[0] != 0;
            DrawText(px + S(20.0f), ky0 + S(6.0f), {210, 210, 220, 255}, "Voice Key:");
            DrawRect(kx0, ky0, kx1, ky1, (g_VoiceKeyListening || kHov) ? mdlBd : idleBd);
            DrawRect(kx0 + S(2.0f), ky0 + S(2.0f), kx1 - S(2.0f), ky1 - S(2.0f), fieldBg);
            DrawText(kx0 + S(12.0f), ky0 + S(6.0f),
                     (g_VoiceKeyListening || kHov) ? mdlSel : mdlIdl, kLabel);
            // Clear / Cancel: 没有绑定也不在监听时变暗(点了也无事发生)
            DrawRect(clrX0, ky0, clrX1, ky1, (clrHov && clrActive) ? mdlBd : idleBd);
            DrawRect(clrX0 + S(2.0f), ky0 + S(2.0f), clrX1 - S(2.0f), ky1 - S(2.0f), fieldBg);
            DrawText(clrX0 + S(12.0f), ky0 + S(6.0f),
                     clrActive ? (clrHov ? mdlSel : mdlIdl) : Color{120, 122, 138, 255},
                     g_VoiceKeyListening ? "Cancel" : "Clear");
        }

        // 精灵开关(第百三十五轮, 2026-11-29 玩家要求): 与 p2ds_sprite 1|0 同一状态,
        // 点一下立刻写 settings.cfg; 位置/纹理由绘制侧按需补(换图后 g_SpritePosSet 是清的).
        // 第百五十五轮(玩家 m03406): 三档 —— OFF -> ON(世界) -> UI(屏幕) -> OFF.
        {
            int tx0 = px + S(150.0f), tx1 = px + S(230.0f);
            int ty0 = py + S(424.0f), ty1 = py + S(448.0f);
            bool hov = InRect(g_MouseX, g_MouseY, tx0, ty0, tx1, ty1);
            DrawRect(tx0, ty0, tx1, ty1,
                     g_SpriteOn ? g_Pal.accent
                                : (hov ? g_Pal.hover : idleBd));
            DrawText(px + S(20.0f), ty0 + S(6.0f), {210, 210, 220, 255}, "Sprite:");
            DrawText(tx0 + S(26.0f), ty0 + S(6.0f), {255, 255, 255, 255},
                     !g_SpriteOn ? "OFF" : (g_SpriteUiMode ? "UI" : "ON"));
        }

        // DeepSeek 开放平台链接(点击浏览器打开)
        {
            int lx0 = px + S(20.0f), lx1 = px + S(430.0f);
            int ly0 = py + S(460.0f), ly1 = py + S(482.0f);   // 第六十三轮: 下移 36 / 第六十五轮: 再下移 36
            bool lhov = InRect(g_MouseX, g_MouseY, lx0, ly0, lx1, ly1);
            DrawText(px + S(20.0f), py + S(460.0f),
                     lhov ? Color{255, 255, 255, 255} : g_Pal.link,
                     "Open DeepSeek Platform (platform.deepseek.com)");
            if (lhov) {
                DrawRect(lx0, ly1 - S(2.0f), lx0 + S(376.0f), ly1, g_Pal.link);
            }
        }

        // Update Prompts 按钮(2026-08-21): 删除旧运行时提示词/关卡描述并重新释放内嵌版
        // (2026-08-22: 按钮加宽 300->440, 原宽度文字 "Update Prompts (refresh embedded
        // files)" 溢出按钮右缘)
        {
            int ux0 = px + S(20.0f), ux1 = px + S(440.0f);
            int uy0 = py + S(494.0f), uy1 = py + S(518.0f);   // 第六十三轮: 下移 36 / 第六十五轮: 再下移 36
            bool uhov = InRect(g_MouseX, g_MouseY, ux0, uy0, ux1, uy1);
            DrawRect(ux0, uy0, ux1, uy1,
                     uhov ? g_Pal.hover : g_Pal.accent);
            DrawText(ux0 + S(12.0f), uy0 + S(6.0f), {255, 255, 255, 255},
                     "Update Prompts (refresh embedded files)");
        }

        // Test 连接测试按钮; 测试中显示灰色禁用
        // 第六十八轮: 水平居中整个设置框(玩家要求), 几何与命中区共用 GetTestButtonGeom;
        // 文字也居中(原来写死 +40, 换成 "Testing..." 就偏了).
        int tx0 = 0, tx1 = 0;
        GetTestButtonGeom(px, tx0, tx1);
        int ty0 = py + popH - S(46.0f), ty1 = py + popH - S(20.0f);
        bool testHover = InRect(g_MouseX, g_MouseY, tx0, ty0, tx1, ty1);
        DrawRect(tx0, ty0, tx1, ty1,
                 testHover ? g_Pal.hover
                           : (g_TestState == 1 ? g_Pal.idleBd
                                               : g_Pal.accent));
        {
            const char* tTxt = (g_TestState == 1) ? "Testing..." : "Test";
            const int tTall = (GetFontTall && g_Font && g_Surface) ? GetFontTall(g_Surface, g_Font)
                                                                   : S(20.0f);
            const int tW = (g_Font && g_Surface) ? TextWidthFont(tTxt, tTall) : 0;
            int tX = tx0 + S(12.0f);
            if (tW > 0 && tW < (tx1 - tx0) - S(8.0f)) tX = tx0 + ((tx1 - tx0) - tW) / 2;
            DrawText(tX, ty0 + S(6.0f), {255, 255, 255, 255}, tTxt);
        }

        // 第六十六轮: 状态文案统一挪到 Test / Save 按钮上方那条空带里。
        // 原来 Test 反馈画在 py+S(392)、保存反馈画在 py+S(404); 第六十五轮给设置页
        // 加了 Tone 行、下面各行整体下移 36 之后, 这两行正好压在 Voice Key 行上
        // (玩家实测 "Settings saved to settings.cfg" 与 Voice Key 重叠)。现在两段
        // 反馈共用一条状态行(左对齐), 保存成功时文字左侧多一个绿色小圆点 ——
        // 位置跟着 popH 走, 以后再往面板里加行也不会被压住。
        {
            const int stTall = (GetFontTall && g_Font) ? GetFontTall(g_Surface, g_Font) : S(20.0f);
            const int stY = py + popH - S(76.0f);
            const bool saveShown = (g_SaveFeedbackUntil > GetTickCount64());
            if (saveShown) {
                const int dotR = S(5.0f);
                const int dotX = px + S(20.0f) + dotR;
                const int dotY = stY + stTall / 2;
                DrawFilledCircle(dotX, dotY, dotR, {120, 220, 120, 255});
                DrawText(dotX + dotR + S(8.0f), stY, {120, 220, 120, 255},
                         g_SaveFeedbackText);
            } else if (g_TestState == 1) {
                DrawText(px + S(20.0f), stY, {255, 214, 102, 255},
                         "Testing connection to DeepSeek...");
            } else if (g_TestState == 2) {
                DrawText(px + S(20.0f), stY, {120, 220, 120, 255}, g_TestMessage);
            } else if (g_TestState == 3) {
                DrawText(px + S(20.0f), stY, {230, 100, 100, 255}, g_TestMessage);
            }
        }
    }
}

// ============================================================================
// 每帧 UI 主流程(从绘制路径提取, Paint 每帧路径与面板回退路径共用):
// 分辨率/光标采样 + 输入处理 + 绘制. 调用频率由调用方决定——
// Paint 路径每帧一次(帧率多高就画多高), 面板回退路径 16ms 节流一次.
// 输入处理必须保持"每帧一次"语义: 边沿检测(KeyEdge/点击)在每面板遍历里
// 重复执行会被破坏, 因此它只能挂在单次调用的路径上.
// ============================================================================
// 第百一十七轮(玩家 m04235): 屏幕尺寸 / UI 缩放的采样单独成函数 —— 世界精灵被挪到
// 引擎 UI 之前绘制, 那条路也要先有 g_ScrW/g_ScrH(宽高比) 才画得对, 否则首帧或刚换完
// 分辨率的那一帧会用旧值/零值.
void SampleScreenMetrics() {
    if (GetScreenSize) {
        int w = 0, h = 0;
        GetScreenSize(nullptr, w, h);
        if (w > 0 && h > 0 && (w != g_ScrW || h != g_ScrH)) {
            // 分辨率变化: 重选字体与 UI 缩放, 并把菜单栏重新钳制进游戏窗口
            g_ScrW = w;
            g_ScrH = h;
            PickUiScale();
            const int barW = S(480.0f), barH = S(34.0f), popH = S(P2DS_POPUP_H);
            if (!g_BarXInited) {
                g_BarX = (g_ScrW - barW) / 2;
                g_BarXInited = true;
            }
            int maxBarX = g_ScrW - barW;
            if (maxBarX < 0) maxBarX = 0;
            int maxBarY = g_ScrH - barH - popH;
            if (maxBarY < 0) maxBarY = 0;
            // 第六十二轮: 换分辨率时按归一化比例还原菜单栏位置(以前只夹取, 会贴边);
            // 比例还没有(首次/没拖过)就用当前值算一个.
            if (g_BarXFrac >= 0.0f) g_BarX = static_cast<int>(g_BarXFrac * maxBarX + 0.5f);
            if (g_BarYFrac >= 0.0f) g_BarY = static_cast<int>(g_BarYFrac * maxBarY + 0.5f);
            if (g_BarX < 0) g_BarX = 0;
            if (g_BarX > maxBarX) g_BarX = maxBarX;
            if (g_BarY < 0) g_BarY = 0;
            if (g_BarY > maxBarY) g_BarY = maxBarY;
            if (g_BarXFrac < 0.0f && maxBarX > 0)
                g_BarXFrac = static_cast<float>(g_BarX) / static_cast<float>(maxBarX);
            if (g_BarYFrac < 0.0f && maxBarY > 0)
                g_BarYFrac = static_cast<float>(g_BarY) / static_cast<float>(maxBarY);
        }
    }
}

// ============================================================================
// 欢迎页面(第百四十二轮, 玩家 m01291 "类似 sar 一样"): 每个版本第一次加载时出现一次 ——
// 屏幕正中的**纯色**天蓝块(颜色固定, 不跟设置里的配色走, 玩家 m01620), 标题 + 版本 + 三行用法
// 提示 + 加载时的异常提示(比如还没填 API key).
// 任意键 / 鼠标键立刻关(GameWndProc 只清标记, 消息照常放行), 否则 5 秒自动消失.
// 显示与否由 Init 决定(见 P2dsUi_21_Init.inc), 这里只管画.
// ============================================================================
void DrawWelcome() {
    const int lineTall = (GetFontTall && g_Font && g_Surface) ? GetFontTall(g_Surface, g_Font)
                                                             : S(20.0f);
    const int lineGap  = lineTall + S(12.0f);   // 第百四十二轮: 卡片做大一点, 行距跟着放大
    const int pad      = S(30.0f);

    char title[96];
    snprintf(title, sizeof(title), "P2DS %s", P2DS_VERSION_STR);
    char sub[192];
    snprintf(sub, sizeof(sub), "Portal 2 DeepSeek assistant - this page shows once per version");

    char hint[3][224];
    if (g_VoiceKey[0]) {
        snprintf(hint[0], sizeof(hint[0]),
                 "Talk to the AI: hold %s to speak, or type in the chat box", g_VoiceKey);
    } else {
        snprintf(hint[0], sizeof(hint[0]),
                 "Talk to the AI: type in the chat box (a voice key can be bound in Settings)");
    }
    snprintf(hint[1], sizeof(hint[1]),
             "Settings / model / voice key: click Settings on the menu bar (drag it to move)");
    snprintf(hint[2], sizeof(hint[2]),
             "Sprite: p2ds_sprite 1 | 0 shows or hides it (same switch as the settings panel)");

    char warn[2][224];
    int warnN = 0;
    if (!g_Key[0]) {
        snprintf(warn[warnN++], sizeof(warn[0]),
                 "No API key yet - open Settings and paste a DeepSeek key");
    }

    // 卡片宽度按最长一行量出来(引擎字体宽度随分辨率/缩放变), 再夹到屏幕宽度以内
    const char* all[8];
    all[0] = title; all[1] = sub;
    all[2] = hint[0]; all[3] = hint[1]; all[4] = hint[2];
    for (int i = 0; i < warnN; ++i) all[5 + i] = warn[i];
    int maxW = 0;
    if (g_Font && g_Surface) {
        for (int i = 0; i < 5 + warnN; ++i) {
            const int w = TextWidthFont(all[i], lineTall);
            if (w > maxW) maxW = w;
        }
    }
    int cardW = maxW + pad * 2;
    if (cardW < S(760.0f)) cardW = S(760.0f);
    const int maxCardW = (g_ScrW > 0) ? g_ScrW - S(40.0f) : cardW;
    if (maxCardW > 0 && cardW > maxCardW) cardW = maxCardW;

    // 版式(玩家 m01644): 标题独占一条更亮的浅蓝天带, 下画一条 2 px 白线分隔, 再是副标题与提示.
    const int headH    = pad + lineTall + S(4.0f);
    const int rowsBelow = 4 + warnN;                   // 副标题 + 三行提示 + 警告
    int cardH = headH + S(16.0f) + lineGap * (rowsBelow - 1) + lineTall + pad;
    int x0 = (g_ScrW - cardW) / 2;
    int y0 = (g_ScrH - cardH) * 2 / 5;                 // 视觉中心略高于几何中心(约四成高)
    const int margin = S(16.0f);
    if (x0 < margin) x0 = margin;
    if (y0 < margin) y0 = margin;
    const int x1 = x0 + cardW, y1 = y0 + cardH;

    // 玩家 m01620/m01644: 固定天蓝(不跟第六十三轮的 p2ds_color 主题走) + 一点透明 + 投影, 看起来轻一点.
    const Color sky     = UiRgb(52, 152, 219, 188);    // 主体: 天蓝, 约 26% 透(玩家 m01707: 像天上一抹蓝)
    const Color skyHead = UiRgb(74, 178, 240, 202);    // 标题带: 再亮一档, 比主体稍实一点好认字
    const Color skyEdge = UiRgb(33, 108, 158, 188);    // 上下压边: 收住轮廓
    DrawRect(x0 + S(9.0f), y0 + S(9.0f), x1 + S(9.0f), y1 + S(9.0f), UiRgb(0, 0, 0, 55));   // 投影(淡一点, 让它像浮着)
    DrawRect(x0, y0, x1, y1, sky);
    DrawRect(x0, y0, x1, y0 + headH, skyHead);
    DrawRect(x0, y0 + headH, x1, y0 + headH + S(2.0f), UiRgb(255, 255, 255, 100));   // 分隔线跟着调亮, 半透明的块靠它立结构
    const int bd = S(4.0f);
    DrawRect(x0, y0, x1, y0 + bd, skyEdge);
    DrawRect(x0, y1 - bd, x1, y1, skyEdge);

    int ty = y0 + pad;
    DrawText(x0 + pad, ty, {255, 255, 255, 255}, title);
    ty = y0 + headH + S(16.0f);
    DrawText(x0 + pad, ty, {228, 244, 255, 255}, sub);
    ty += lineGap;
    for (int i = 0; i < 3; ++i) {
        DrawText(x0 + pad, ty, {255, 255, 255, 255}, hint[i]);
        ty += lineGap;
    }
    for (int i = 0; i < warnN; ++i) {
        DrawText(x0 + pad, ty, {255, 236, 168, 255}, warn[i]);
        ty += lineGap;
    }
}

void UiFrameTick() {
    SampleScreenMetrics();
    if (g_WelcomeShow && GetTickCount64() >= g_WelcomeHideAt) g_WelcomeShow = false;
    if (GetCursorPosition) {
        GetCursorPosition(g_InputSystem, g_MouseX, g_MouseY);
    }
    // 每 2 秒核对一次游戏窗口过程: 引擎切分辨率/全屏时会把它换回自己的(玩家 m08730)
    static DWORD s_HookCheckTick = 0;
    if (GetTickCount() - s_HookCheckTick > 2000u) {
        s_HookCheckTick = GetTickCount();
        EnsureMouseHook();
    }
    // 输入层(窗口消息/原始输入/IsButtonDown)只读这份缓存, 不回头调引擎. 放在屏幕尺寸判断之外,
    // 否则尺寸无效时缓存会一直停在上一帧的 true.
    UiRebuildHitRects();
    ChatScrollBarPoll();  // 第百四十三轮第三批: 滚动条拖动先跑, 卡片拖动看到 g_ChatScrollDrag 就让开
    ChatCardDragPoll();   // 第百四十三轮: 聊天卡片拖动(任何场景都能拖, 不依赖 ProcessInput 的菜单态)
    SpriteUiDragPoll();   // 第百五十五轮: 屏幕 UI 精灵的拖动(它压在所有面板上面, 所以先于面板吃点击)
    SpriteUiPhysicsTick();   // 第百五十六轮: 甩出去之后的每帧物理(重力/反弹/摩擦/落地 Q 弹)
    // 输入处理: 交互 UI 只在按钮可见场景; 对话输入框任何状态都响应(游玩中也能提问)
    if (g_ScrW > 0 && g_ScrH > 0) {
        // 第百三十三轮: 路线编辑器先跑 —— 它只吃落在自己面板里的点击, 并置一个一帧有效的标记,
        // 下面的 ProcessInput / PollChatInput 见到标记就跳过这一拍(面板外的点击照常生效)
        PathEditorPoll();
        ScenePanelPoll();   // 第百五十三轮: 情境面板(与路线编辑器同序, 都是先吃自己面板里的点击)
        if (ButtonsVisible()) {
            ProcessInput();
        }
        PollChatInput();
    }

    if (g_ScrW <= 0 || g_ScrH <= 0) return;

    // 第百四十三轮(玩家 m01662): 欢迎页面在 Init 里排的队到这里才亮 —— 那时 surface 已就绪、屏幕尺寸也已量到.
    if (g_WelcomePending && g_Surface != nullptr) {
        g_WelcomePending = false;
        snprintf(g_WelcomeSeen, sizeof(g_WelcomeSeen), "%s", P2DS_VERSION_STR);
        g_WelcomeShow   = true;
        g_WelcomeShowAt = GetTickCount64();
        g_WelcomeHideAt = g_WelcomeShowAt + 5000;
        SaveSettings();   // 记下"这个版本看过了"
    }

    // 按钮可见场景: 完整交互 UI(含聊天按钮); 其余只画对话浮层
    if (ButtonsVisible()) {
        DrawCircleButton();
        DrawChatButton();   // 聊天开关按钮: 仅菜单场景/暂停(游玩中不显示, 2026-08-20 用户反馈)
        if (g_PopupOpen) {
            DrawMenuBar();
            DrawPopup();
        }
    }
    // 对话浮层: 任何状态都画(渐隐状态由内部处理)
    DrawChatOverlay();
    DrawAsrBox();               // 语音输入悬浮框(v0.5.0): 录音/识别/结果, 独立于聊天浮层
    // 第百一十七轮(玩家 m04235): 精灵可能已经在引擎 UI 之前画过了(见 g_SpriteLayer),
    // 这里再画一次就会盖在 UI 上头 —— 只有那一拍没画过时才补画.
    // 第百二十二轮(m04922 HUD 出问题): 层级默认回到 0, 所以正常情况就是在这里画.
    if (!g_SpriteDrawnThisPass) DrawWorldSprites();
    DrawAutoHud();              // 自动游玩进度 HUD(v0.6.0): 阶段/批数/最近动作
    DrawBusyHud();              // 普通模式工作状态条(第九十一轮): 思考/读图/抓网页 + 秒数
    if (g_WelcomeShow) DrawWelcome();   // 第百四十二轮: 每次加载后的欢迎卡片(几秒后自己消失)
    // 第百三十三轮: 路线编辑器最后画(压在其他浮层上面); 只在主菜单/暂停里出现
    if (ButtonsVisible()) DrawPathEditor();
    if (ButtonsVisible()) DrawScenePanel();   // 第百五十三轮: 情境面板压在最上面
    // 第百五十五轮(玩家 m03406): 屏幕 UI 模式的精灵画在最后 —— 它要压在所有自绘面板上面,
    // 而且完全不走相机/投影/遮挡(主菜单里也照样看得见).
    if (g_SpriteUiMode) DrawSpriteUiLayer();
    // 第百五十六轮: 说话气泡压在最上面(世界模式挂在投影出来的矩形上, UI 模式挂在精灵头顶).
    DrawSpriteSayBubble();
}
