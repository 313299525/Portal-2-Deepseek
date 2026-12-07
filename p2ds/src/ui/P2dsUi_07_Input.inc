// ============================================================================
// 输入处理(节流, 每帧一次): 拖动菜单栏 / 点击按钮与设置界面
// ============================================================================
void ProcessInput() {
    // 说话热键监听(v0.5.0): 玩家按下的键由插件自己判断, 每帧采样一次
    PollVoiceKeyCapture();

    // 轮询后台连接测试结果(0=空闲 1=测试中 2=成功 3=失败)
    if (g_TestState == 1) {
        int s = p2dsnet::PollTestState();
        if (s == 2 || s == 3) {
            g_TestState = s;
            snprintf(g_TestMessage, sizeof(g_TestMessage), "%s", p2dsnet::GetTestMessage());
            ConsoleMsg("P2DS: connection test -> %s\n", g_TestMessage);
        }
    }

    bool lbuttonDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    bool focused = true;
    if (s_GameWindow) {
        focused = (GetForegroundWindow() == s_GameWindow);
    }

    const int barW = S(480.0f), barH = S(34.0f);   // 菜单栏与弹窗同宽
    int barX0 = g_BarX, barY0 = g_BarY;
    int barX1 = g_BarX + barW, barY1 = barY0 + barH;
    int setX0 = 0, setY0 = 0, setX1 = 0, setY1 = 0;   // Settings 按钮
    int pthX0 = 0, pthY0 = 0, pthX1 = 0, pthY1 = 0;   // Path Editor 按钮(第百三十三轮)
    GetBarButtonsGeom(setX0, setY0, setX1, setY1, pthX0, pthY0, pthX1, pthY1);

    int bx = 0, by = 0, radius = 0;
    GetCircleButtonGeom(bx, by, radius);   // 与绘制同源(第六十二轮)

    const int popW = S(480.0f), popH = S(P2DS_POPUP_H);
    int px = 0, py = 0;
    CalcPopupPos(px, py);
    int fieldX0 = px + S(150.0f), fieldX1 = px + popW - S(20.0f);
    int modelY0 = py + S(62.0f), modelY1 = py + S(90.0f);
    // 2026-11-14: 模型只两选一(Flash 自带看图 / Pro 无看图), 两个按钮分满一行
    // 第六十八轮: 两个按钮改成等宽(玩家反馈 "flash 和 pro 的按钮长短不一"),
    // 几何由 GetModelRowGeom 统一给, 绘制侧调同一个函数
    int flashX0 = 0, flashX1 = 0, proX0 = 0, proX1 = 0;
    GetModelRowGeom(px, flashX0, flashX1, proX0, proX1);
    int keyY0 = py + S(104.0f), keyY1 = py + S(132.0f);
    int thinkX0 = px + S(20.0f), thinkX1 = px + S(230.0f);    // 深度思考开关按钮(命中区含标签)
    int thinkY0 = py + S(138.0f), thinkY1 = py + S(162.0f);
    int searchX0 = px + S(20.0f), searchX1 = px + S(230.0f);  // 搜索开关按钮(命中区含标签)
    int autoX0 = px + S(20.0f), autoX1 = px + S(230.0f);  // AutoPlay 开关按钮(2026-08-24, 命中区含标签)
    int autoY0 = py + S(198.0f), autoY1 = py + S(222.0f);
    int searchY0 = py + S(168.0f), searchY1 = py + S(192.0f);
    int sprX0 = px + S(20.0f), sprX1 = px + S(230.0f);   // 精灵开关(第百三十五轮, 命中区含标签)
    int sprY0 = py + S(424.0f), sprY1 = py + S(448.0f);
    int saveX0 = px + popW - S(110.0f), saveX1 = px + popW - S(20.0f);
    int saveY0 = py + popH - S(46.0f), saveY1 = py + popH - S(20.0f);
    int closeX0 = px + popW - S(30.0f), closeX1 = px + popW - S(8.0f);   // 右上角 X 关闭按钮
    int closeY0 = py + S(10.0f), closeY1 = py + S(32.0f);
    // 第六十八轮: Test 按钮居中整个设置框(玩家要求), 几何由 GetTestButtonGeom 给
    int testX0 = 0, testX1 = 0;
    GetTestButtonGeom(px, testX0, testX1);
    int testY0 = py + popH - S(46.0f), testY1 = py + popH - S(20.0f);
    int linkX0 = px + S(20.0f), linkX1 = px + S(430.0f);   // DeepSeek 平台链接
    int linkY0 = py + S(460.0f), linkY1 = py + S(482.0f);  // 第六十三轮: 下移 36 / 第六十五轮: 再下移 36
    int updX0 = px + S(20.0f), updX1 = px + S(440.0f);     // Update Prompts 按钮(与绘制区一致, 2026-08-22 加宽)
    int updY0 = py + S(494.0f), updY1 = py + S(518.0f);    // 第六十三轮: 下移 36 / 第六十五轮: 再下移 36
    int ttsX0 = px + S(20.0f), ttsX1 = px + S(230.0f);     // 语音朗读开关(v0.4.0, 命中区含标签)
    int ttsY0 = py + S(232.0f), ttsY1 = py + S(256.0f);
    int volX0 = px + S(150.0f), volX1 = px + S(360.0f);    // 朗读音量滑条轨道
    int volY0 = py + S(262.0f), volY1 = py + S(286.0f);
    int voiceStX0 = px + S(150.0f), voiceStX1 = px + S(250.0f);  // 音色 stella(女声)
    int voiceTdX0 = px + S(260.0f), voiceTdX1 = px + S(360.0f);  // 音色 tide(男声)
    int uicX0 = 0, uicX1 = 0, uicY0 = 0, uicY1 = 0;         // 界面配色(色相)滑条轨道(第六十三轮)
    int uicDefX0 = 0, uicDefX1 = 0, uicDefY0 = 0, uicDefY1 = 0;  // 同行右侧的 Default 按钮(第六十四轮)
    int uitX0 = 0, uitX1 = 0, uitY0 = 0, uitY1 = 0;         // 界面配色浓淡滑条轨道(第六十五轮)
    {
        int uicCyy = 0;
        GetUiColorRowGeom(px, py, uicX0, uicX1, uicY0, uicY1,
                          uicDefX0, uicDefX1, uicDefY0, uicDefY1, uicCyy);
        int uitCyy = 0;
        GetUiToneRowGeom(px, py, uitX0, uitX1, uitY0, uitY1, uitCyy);
    }
    int voiceY0 = py + S(364.0f), voiceY1 = py + S(388.0f);   // 第六十三轮: 下移 36(配色行) / 第六十五轮: 再下移 36(浓淡行)
    // 说话热键行(v0.5.0): 黑框宽度随文字实时收放, 右侧 Clear 按钮(清空绑定).
    // 几何与 DrawPopup 共用 GetVoiceKeyRowGeometry, 点击区与画出来的框永远一致.
    int vkeyX0 = 0, vkeyX1 = 0, vclrX0 = 0, vclrX1 = 0;
    GetVoiceKeyRowGeometry(px, nullptr, 0, vkeyX0, vkeyX1, vclrX0, vclrX1);
    int vkeyY0 = py + S(394.0f), vkeyY1 = py + S(418.0f);   // 第六十三轮: 下移 36 / 第六十五轮: 再下移 36
    // 语言栏(第两百一十六轮, 玩家 m07810): 几何与 DrawPopup 共用 GetLangRowGeom —— 画在哪儿就点在哪儿
    int langX[P2DS_LANG_COUNT] = {0}, langW[P2DS_LANG_COUNT] = {0};
    int langY0 = 0, langY1 = 0;
    GetLangRowGeom(px, py, langX, langW, langY0, langY1);

    bool onButton = false;
    {
        int dx = g_MouseX - bx;
        int dy = g_MouseY - by;
        onButton = (dx * dx + dy * dy) <= (radius + S(4.0f)) * (radius + S(4.0f));
    }

    if (focused && lbuttonDown && !s_WasLButtonDown && !PathUiAteClick() && !SceneUiAteClick() && !CrossUiAteClick()) {
        // 菜单栏只在设置弹窗打开时才画出来(见 08_Draw), 所以这三处都得先看 g_PopupOpen:
        // 否则收起之后还留着一片看不见的按钮/拖动区能点(玩家 m08229 要的就是收起来).
        if (g_PopupOpen && InRect(g_MouseX, g_MouseY, setX0, setY0, setX1, setY1)) {
            // Settings 按钮为切换式: 主页 -> 设置, 再按一次恢复主页
            g_PopupOpen = true;
            g_PopupView = (g_PopupView == 1) ? 0 : 1;
        } else if (g_PopupOpen && InRect(g_MouseX, g_MouseY, pthX0, pthY0, pthX1, pthY1)) {
            // 菜单栏只在弹窗开着时画得出来, 所以按这个按钮的结局永远是"面板看得见":
            // 没开就开(随即收起菜单栏), 已开但被弹窗挤下去了就把弹窗收掉叫它回来.
            if (!PathEditorIsOpen()) PathEditorOpen(true);   // 与 p2ds_path_ui 无参时同一条路
            else g_PopupOpen = false;
        } else if (g_PopupOpen && InRect(g_MouseX, g_MouseY, pthX0 - S(178.0f), pthY0, pthX0 - S(86.0f), pthY1)) {
            // 准星面板入口(第百六十四轮): 贴在 Scene 左边(绘制几何见 08_Draw 的 Crosshair 按钮)
            if (!CrossPanelIsOpen()) CrossPanelOpen(true);
            else g_PopupOpen = false;
        } else if (g_PopupOpen && InRect(g_MouseX, g_MouseY, pthX0 - S(80.0f), pthY0, pthX0 - S(6.0f), pthY1)) {
            // 情境面板入口(第百五十三轮): 与 Path Editor 并排, 只在菜单栏看得见时生效
            if (!ScenePanelIsOpen()) ScenePanelOpen(true);
            else g_PopupOpen = false;
        } else if (g_PopupOpen && InRect(g_MouseX, g_MouseY, barX0 - S(2.0f), barY0, barX1 + S(2.0f), barY1)) {   // 含边框那 2px(见 DrawMenuBar)
            g_Dragging = true;
            g_DragOffX = g_MouseX - g_BarX;
            g_DragOffY = g_MouseY - g_BarY;
        } else if (onButton) {
            g_PopupOpen = !g_PopupOpen;
            g_PopupView = 0;
        } else if (g_PopupOpen &&
                   InRect(g_MouseX, g_MouseY, closeX0, closeY0, closeX1, closeY1)) {
            // X 按钮: 关闭弹窗(与圆形按钮一致: 回到主页视图并失焦)
            g_PopupOpen = false;
            g_PopupView = 0;
            g_FocusField = 0;
        } else if (g_PopupOpen && g_PopupView == 1) {
            // 模型选择按钮(Flash / Pro, 不允许手动输入模型名)
            if (InRect(g_MouseX, g_MouseY, flashX0, modelY0, flashX1, modelY1)) {
                SetModelAndSave(P2DS_MODEL_FLASH);
            } else if (InRect(g_MouseX, g_MouseY, proX0, modelY0, proX1, modelY1)) {
                SetModelAndSave(P2DS_MODEL_PRO);
            } else if (InRect(g_MouseX, g_MouseY, thinkX0, thinkY0, thinkX1, thinkY1)) {
                SetThinkingAndSave(!g_Thinking);   // 深度思考开关
            } else if (InRect(g_MouseX, g_MouseY, searchX0, searchY0, searchX1, searchY1)) {
                SetSearchAndSave(!g_Search);       // 搜索开关
            } else if (InRect(g_MouseX, g_MouseY, sprX0, sprY0, sprX1, sprY1)) {
                // 精灵开关(第百三十五轮): 与 p2ds_sprite 同一状态; 第百五十五轮起是三档 ——
                // 关 -> 世界 -> 屏幕 UI -> 关(玩家 m03406: 屏幕 UI 用 p2ds_sprite 2)
                SetSpriteModeAndSave(!g_SpriteOn ? 1 : (g_SpriteUiMode ? 0 : 2));
            } else if (InRect(g_MouseX, g_MouseY, autoX0, autoY0, autoX1, autoY1)) {
                SetAutoPlayAndSave(!g_AutoPlay);   // 一键自动游玩开关(2026-08-24)
            } else if (InRect(g_MouseX, g_MouseY, ttsX0, ttsY0, ttsX1, ttsY1)) {
                SetTtsAndSave(!g_Tts);             // 语音朗读开关(v0.4.0)
            } else if (InRect(g_MouseX, g_MouseY, volX0, volY0, volX1, volY1)) {
                // 音量滑条: 按下就跳到点击位置并进入拖动, 松手时由下方每帧块落盘
                g_TtsVolumeDragging = true;
                SetTtsVolumeLive(TtsVolumeFromMouse(volX0, volX1));
            } else if (InRect(g_MouseX, g_MouseY, uicX0, uicY0, uicX1, uicY1)) {
                // 界面配色滑条(第六十三轮): 按下跳到点击的色相, 拖动实时换色, 松手落盘
                g_UiHueDragging = true;
                SetUiHueLive(UiHueFromMouse(uicX0, uicX1));
            } else if (InRect(g_MouseX, g_MouseY, uitX0, uitY0, uitX1, uitY1)) {
                // 浓淡滑条(第六十五轮): 按下跳到点击位置, 拖动实时换浓淡, 松手落盘
                g_UiToneDragging = true;
                SetUiToneLive(UiToneFromMouse(uitX0, uitX1));
            } else if (InRect(g_MouseX, g_MouseY, uicDefX0, uicDefY0, uicDefX1, uicDefY1)) {
                // Default 按钮(第六十四轮, 2026-11-15 玩家要求): 一键回到默认(230 蓝 + 浓淡 50)
                g_UiHueDragging = false;
                g_UiToneDragging = false;
                SetUiHueAndSave(P2DS_UI_HUE_DEFAULT);
                SetUiToneAndSave(P2DS_UI_TONE_DEFAULT);
            } else if (InRect(g_MouseX, g_MouseY, voiceStX0, voiceY0, voiceStX1, voiceY1)) {
                SetTtsVoiceAndSave("stella");      // 音色: 女声(官方默认)
            } else if (InRect(g_MouseX, g_MouseY, voiceTdX0, voiceY0, voiceTdX1, voiceY1)) {
                SetTtsVoiceAndSave("tide");        // 音色: 男声
            } else if (InRect(g_MouseX, g_MouseY, vkeyX0, vkeyY0, vkeyX1, vkeyY1)) {
                // 说话热键(v0.5.0): 点一下进入监听, 玩家按下哪个键就绑哪个
                g_VoiceKeyListening = true;
                g_VoiceKeyListenStart = 0;
                g_FocusField = 0;                 // 别和密钥输入框抢键盘
                ConsoleMsg("P2DS: press the key you want for voice input (ESC = cancel)...\n");
            } else if (InRect(g_MouseX, g_MouseY, vclrX0, vkeyY0, vclrX1, vkeyY1)) {
                // Clear(v0.5.0): 清空绑定 -> 空串走 cvar -> OnVoiceKeyChanged -> unbind "<旧键>".
                // 监听中点它就是 Cancel(退出监听, 不改绑定).
                if (g_VoiceKeyListening) {
                    g_VoiceKeyListening = false;
                    g_VoiceKeyListenStart = 0;
                    ConsoleMsg("P2DS: voice key capture cancelled\n");
                } else if (g_VoiceKey[0]) {
                    char oldKey[24];
                    snprintf(oldKey, sizeof(oldKey), "%s", g_VoiceKey);
                    SetVoiceKeyAndSave("");
                    ConsoleMsg("P2DS: voice key cleared (unbind \"%s\")\n", oldKey);
                } else {
                    ConsoleMsg("P2DS: voice key is already unbound\n");
                }
            } else if (InRect(g_MouseX, g_MouseY, fieldX0, keyY0, fieldX1, keyY1)) {
                if (g_FocusField != 2) {
                    g_KeyEdit[0] = 0;   // 聚焦时清空编辑缓冲(旧密钥不显示, 输入新密钥)
                }
                g_FocusField = 2;
                g_ChatInputFocused = false;   // 互斥: 别和浮层输入框抢输入
            } else if (InRect(g_MouseX, g_MouseY, testX0, testY0, testX1, testY1)) {
                // 尝试连接: 密钥非空才发起, 后台线程调 DeepSeek API 测试
                g_FocusField = 0;
                if (!g_Key[0]) {
                    g_TestState = 3;
                    snprintf(g_TestMessage, sizeof(g_TestMessage), "%s", "No API key set");
                    ConsoleMsg("P2DS: no API key set, cannot test connection\n");
                } else if (p2dsnet::StartConnectionTest(g_Key)) {
                    g_TestState = 1;
                    g_TestMessage[0] = 0;
                    ConsoleMsg("P2DS: testing DeepSeek connection...\n");
                } else {
                    ConsoleMsg("P2DS: a connection test is already running\n");
                }
            } else if (InRect(g_MouseX, g_MouseY, linkX0, linkY0, linkX1, linkY1)) {
                // DeepSeek 开放平台链接: 浏览器打开
                OpenDeepSeekPlatform();
                g_FocusField = 0;
            } else if (InRect(g_MouseX, g_MouseY, updX0, updY0, updX1, updY1)) {
                // 更新提示词: 删除旧运行时文件并重新释放内嵌版(2026-08-21)
                UpdatePromptsFiles();
                g_FocusField = 0;
            } else if (InRect(g_MouseX, g_MouseY, saveX0, saveY0, saveX1, saveY1)) {
                SaveKeyAndSync();
                g_FocusField = 0;
            } else {
                // 语言栏(第两百一十六轮): 逐个按钮判命中 —— 命中就换语言并落盘, 没命中才交还键盘焦点
                bool langHit = false;
                for (int k = 0; k < P2DS_LANG_COUNT; ++k) {
                    if (g_MouseX < langX[k] || g_MouseX > langX[k] + langW[k]) continue;
                    if (g_MouseY < langY0 || g_MouseY > langY1) continue;
                    SetLangAndSave(k);
                    langHit = true;
                    break;
                }
                if (!langHit) g_FocusField = 0;
            }
        }
    }

    // 音量滑条拖动(v0.4.0): 按住期间每帧跟随鼠标并实时改音量; 松手/关窗才落盘
    // (拖动中每帧写 settings.cfg 会有几十次磁盘 I/O, 也会反复触发 cvar 回调)
    if (g_TtsVolumeDragging) {
        const bool canDrag =
            focused && lbuttonDown && g_PopupOpen && g_PopupView == 1;
        if (canDrag) {
            SetTtsVolumeLive(TtsVolumeFromMouse(volX0, volX1));
        } else {
            g_TtsVolumeDragging = false;
            SetTtsVolumeAndSave(g_TtsVolume);
        }
    }

    // 界面配色滑条拖动(第六十三轮): 与音量滑条同一套节奏——拖动实时换色, 松手才落盘
    if (g_UiHueDragging) {
        const bool canDragHue =
            focused && lbuttonDown && g_PopupOpen && g_PopupView == 1;
        if (canDragHue) {
            SetUiHueLive(UiHueFromMouse(uicX0, uicX1));
        } else {
            g_UiHueDragging = false;
            SetUiHueAndSave(g_UiHue);
        }
    }

    // 界面浓淡滑条拖动(第六十五轮): 同一套节奏
    if (g_UiToneDragging) {
        const bool canDragTone =
            focused && lbuttonDown && g_PopupOpen && g_PopupView == 1;
        if (canDragTone) {
            SetUiToneLive(UiToneFromMouse(uitX0, uitX1));
        } else {
            g_UiToneDragging = false;
            SetUiToneAndSave(g_UiTone);
        }
    }

    if (!lbuttonDown) {
        g_Dragging = false;
    }
    if (g_Dragging) {
        g_BarX = g_MouseX - g_DragOffX;
        if (g_BarX < 0) g_BarX = 0;
        int maxBarX = g_ScrW - barW;
        if (maxBarX < 0) maxBarX = 0;
        if (g_BarX > maxBarX) g_BarX = maxBarX;
        g_BarY = g_MouseY - g_DragOffY;
        if (g_BarY < 0) g_BarY = 0;
        int maxBarY = g_ScrH - barH - popH;   // 保证弹窗始终能在菜单栏下方完整显示
        if (maxBarY < 0) maxBarY = 0;
        if (g_BarY > maxBarY) g_BarY = maxBarY;
        // 记住归一化位置: 换分辨率/换显示器时按比例还原(第六十二轮)
        g_BarXFrac = (maxBarX > 0) ? static_cast<float>(g_BarX) / static_cast<float>(maxBarX) : 0.0f;
        g_BarYFrac = (maxBarY > 0) ? static_cast<float>(g_BarY) / static_cast<float>(maxBarY) : 0.0f;
    }

    s_WasLButtonDown = lbuttonDown;
    PollKeyboard();
}

