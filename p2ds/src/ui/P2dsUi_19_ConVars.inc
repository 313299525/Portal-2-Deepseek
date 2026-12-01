void SetVarString(ConVar* v, const char* value) {
    if (!v || !g_RealConVarVTable) return;
    auto fn = VMT<FnInternalSetValue>(v, 12);   // SAR: InternalSetValue = 12 (Win)
    fn(v, value);
}

// 创建并注册 ConVar(偷取游戏真实 ConVar 虚表, SAR 同款)
bool CreateConVarObj(ConVar* v, FnChangeCallback_t cb) {
    if (!g_RealConVarVTable || !g_RealConVarVTable2) return false;
    *(void**)v = g_RealConVarVTable;
    v->ConVar_VTable = g_RealConVarVTable2;
    auto create = VMT<FnConVarCreate>(&g_RealConVarVTable2, 27);   // SAR: Create = 27 (Win)
    if (!create) return false;
    create(v, v->m_pszName, v->m_pszDefaultValue, v->m_nFlags, v->m_pszHelpString,
           v->m_bHasMin, v->m_fMinVal, v->m_bHasMax, v->m_fMaxVal, cb);
    return true;
}

void DestroyConVarObj(ConVar* v) {
    if (!v) return;
    if (g_pCVar && UnregisterConCommand) {
        UnregisterConCommand(g_pCVar, v);
    }
    if (g_RealConVarVTable2) {
        auto dtor = VMT<FnConVarDtor>(&g_RealConVarVTable2, 9);   // SAR: Dtor = 9 (Win)
        if (dtor) dtor(v, 0);
    }
    delete v;
}

// p2ds_model 变更回调: 模糊归一化 + 保存
void OnModelChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarModel) return;
    // 2026-08-24: 自动游玩期间模型锁定 Flash(它自带看图; 控制台赋值也被拒/强制回 Flash)
    if (g_AutoPlay) {
        const char* m = g_VarModel->m_pszString;
        if (m && strcmp(m, P2DS_MODEL_FLASH) != 0) {
            g_InVarCallback = true;
            SetVarString(g_VarModel, P2DS_MODEL_FLASH);
            g_InVarCallback = false;
            ConsoleMsg("P2DS: model locked to Flash while autoplay is on\n");
        }
        return;
    }
    const char* raw = g_VarModel->m_pszString;
    const char* canonical;
    // 2026-11-14: 只剩 flash / pro 两个真名. 旧名 "vision" / "3" /
    // "deepseek-v4-flash-vision-exp" 一律归一化成 Flash(它自带看图).
    if (raw && (strcmp(raw, "3") == 0 || NameContains(raw, "vision"))) {
        canonical = P2DS_MODEL_FLASH;
    } else if (raw && (strcmp(raw, "2") == 0 || NameContains(raw, "pro"))) {
        canonical = P2DS_MODEL_PRO;
    } else {
        canonical = P2DS_MODEL_FLASH;   // "1" / flash / 无效输入 -> 默认 Flash
    }
    if (raw && strcmp(raw, canonical) != 0) {
        g_InVarCallback = true;
        SetVarString(g_VarModel, canonical);
        g_InVarCallback = false;
    }
    bool wasVision = g_Vision;
    snprintf(g_Model, sizeof(g_Model), "%s", canonical);
    SaveSettings();
    // 2026-11-14: 看图能力 = 模型能力(Flash 有, Pro 没有), 切换时换独立会话历史;
    // 初始化阶段(g_UiReady=false)历史未加载, 不切
    g_Vision = (strcmp(canonical, P2DS_MODEL_FLASH) == 0);
    if (g_Vision != wasVision && g_UiReady) {
        SwitchHistoryMode(g_Vision);
    }
    // (2026-08-22 简洁控制台: 不再打印——加载同步设置与每次赋值都会触发回调,
    //  打印会刷屏; 设置界面有反馈, 真要看值用 p2ds_ui_status)
}

// p2ds_autoplay 变更回调(2026-08-24): 一键自动游玩开关.
// 开: StartAutoPlay(硬停 -> 记住原模型并强制 Flash -> 清空历史 -> 切独立
//     conv_autoplay_* 会话 -> 等玩家首句); 关: StopAutoPlay(完整退出).
void OnAutoPlayChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarAutoPlay || !g_KeyInitDone) return;
    bool v = IsTruthy(g_VarAutoPlay->m_pszString);
    if (v == g_AutoPlay) return;   // 值未变(含我们自己 SetVarString 的回写)
    g_AutoPlay = v;
    SaveSettings();
    if (v) {
        StartAutoPlay();
    } else {
        StopAutoPlay();
    }
}

// p2ds_devmode 变更回调(2026-08-29): 开发者手动回合制开关(运行时不持久化).
// 开: autoplay 的自动观察暂停(见 g_DevMode 注释); 关: 恢复自动观察闭环.
void OnDevModeChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarDevMode || !g_KeyInitDone) return;
    g_DevMode = IsTruthy(g_VarDevMode->m_pszString);
    // 开发者模式影响 shell 拦截策略(普通模式拦破坏性命令, 开发者模式不拦), 同步过去
    p2dsagent::SetShellPolicy(g_AllowCmd, g_DevMode);
    ConsoleMsg("P2DS: dev mode (manual-turn autoplay) %s\n",
               g_DevMode ? "ON" : "OFF");
}

// p2ds_allowcmd 变更回调(第九十二轮, 2026-11-18): <<CMD:>> Windows shell 开关.
// 默认 0=关, **不持久化**(用户要求: 每次启动回关, 玩家想用自己开).
// 打开时会打一条 WARNING, 因为这意味着 AI 能在这台机器上跑任意命令.
void OnAllowCmdChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarAllowCmd || !g_KeyInitDone) return;
    g_AllowCmd = IsTruthy(g_VarAllowCmd->m_pszString);
    p2dsagent::SetShellPolicy(g_AllowCmd, g_DevMode);
    if (g_AllowCmd) {
        ConsoleMsg("P2DS: WARNING: shell (<<CMD:>>) ENABLED - the model can now run "
                   "Windows commands on this machine. 输入 p2ds_allowcmd 0 关闭.\n");
    } else {
        ConsoleMsg("P2DS: shell (<<CMD:>>) disabled\n");
    }
}

// p2ds_key 变更回调: 保存真实密钥, 并把 cvar 值替换为掩码
// (Portal 2 控制台不会用 FCVAR_PROTECTED 掩码显示, 必须自己把值换成掩码)
void OnKeyChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarKey || !g_KeyInitDone) return;
    const char* raw = g_VarKey->m_pszString;
    if (raw && strcmp(raw, P2DS_KEY_MASK) == 0) return;   // 掩码回写, 忽略
    snprintf(g_Key, sizeof(g_Key), "%s", raw ? raw : "");
    SaveSettings();   // cfg 中保存真实密钥(仅本地文件)
    g_InVarCallback = true;
    SetVarString(g_VarKey, g_Key[0] ? P2DS_KEY_MASK : "");
    g_InVarCallback = false;
}

// p2ds_thinking 变更回调: 归一化 0/1 并保存
void OnThinkingChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarThinking || !g_KeyInitDone) return;
    bool v = IsTruthy(g_VarThinking->m_pszString);
    g_Thinking = v;
    g_InVarCallback = true;
    SetVarString(g_VarThinking, v ? "1" : "0");
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_search 变更回调: 归一化 0/1 并保存
void OnSearchChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarSearch || !g_KeyInitDone) return;
    bool v = IsTruthy(g_VarSearch->m_pszString);
    g_Search = v;
    g_InVarCallback = true;
    SetVarString(g_VarSearch, v ? "1" : "0");
    g_InVarCallback = false;
    SaveSettings();
    // 第百四十一轮: 这里原来打一行 "search mode = N"; 现在的值是 p2ds_ui_status 的 cvars 行
}

// p2ds_frames 变更回调: 钳制 0..8 并保存(v0.6.0 多帧历史)
void OnFramesChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarFrames || !g_KeyInitDone) return;
    int v = atoi(g_VarFrames->m_pszString ? g_VarFrames->m_pszString : "");
    if (v < 0) v = 0;
    if (v > P2DS_FRAMES_LIMIT) v = P2DS_FRAMES_LIMIT;
    g_Frames = v;
    g_InVarCallback = true;
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", v);
    SetVarString(g_VarFrames, buf);
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_unlockplayers 变更回调(第七十二轮; 第百一十五轮降级成开发者指令).
// 打开就装两条字节补丁(只抬人数上限), 关掉就逐字节还原; **不写 settings.cfg**, 也不写 maxplayers
// —— 服务器/map 开几个人就几个人. 补丁失败不影响插件其它功能, 状态看 p2ds_ui_status 的 cvar unlock 行.
void OnUnlockPlayersChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarUnlockPlayers || !g_KeyInitDone) return;
    const char* txt = g_VarUnlockPlayers->m_pszString ? g_VarUnlockPlayers->m_pszString : "";
    int mode = atoi(txt);
    if (mode < 0) mode = 0;
    if (mode > 1) mode = 1;
    g_UnlockPlayersMode = mode;
    g_UnlockPlayers = (mode != 0);
    g_InVarCallback = true;
    {
        char modeBuf[8];
        snprintf(modeBuf, sizeof(modeBuf), "%d", mode);
        SetVarString(g_VarUnlockPlayers, modeBuf);
    }
    g_InVarCallback = false;
    p2dsunlock::Configure(mode);
    if (mode != 0) p2dsunlock::InstallIfNeeded();
}

// p2ds_tts 变更回调: 归一化 0/1 并保存(v0.4.0 语音朗读开关)
void OnTtsChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarTts || !g_KeyInitDone) return;
    bool v = IsTruthy(g_VarTts->m_pszString);
    g_Tts = v;
    if (!v) p2dsvoice::Stop();   // 关掉立即闭嘴, 不等念完
    g_InVarCallback = true;
    SetVarString(g_VarTts, v ? "1" : "0");
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_tts_volume 变更回调: 钳制 0-100 并保存(v0.4.0)
void OnTtsVolumeChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarTtsVolume || !g_KeyInitDone) return;
    int v = g_VarTtsVolume->m_pszString ? atoi(g_VarTtsVolume->m_pszString) : g_TtsVolume;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    g_TtsVolume = v;
    p2dsvoice::SetVolume(v);
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", v);
    g_InVarCallback = true;
    SetVarString(g_VarTtsVolume, buf);
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_uicolor 变更回调(第六十三轮): 与 p2ds_color 完全同一条规则 —— 严格解析,
// 越界/认不出就**直接忽视**(颜色一个像素都不动, 也不夹到 0 或 359), 并把 cvar 的字符串
// 还原成当前生效的色相, 免得控制台里留着一串其实没被采纳的值(第六十四轮修).
void OnUiColorChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarUiColor || !g_KeyInitDone) return;
    const char* raw = g_VarUiColor->m_pszString ? g_VarUiColor->m_pszString : "";
    char keep[16];
    snprintf(keep, sizeof(keep), "%d", g_UiHue);
    int v = 0;
    if (!UiHueParseStrict(raw, &v)) {
        int byWord = -1, byTone = -1;
        if (UiHueFromWord(raw, &byWord, &byTone)) {   // p2ds_uicolor blue / gray / default 这种写法也认
            if (byWord >= 0) g_UiHue = byWord;
            if (byTone >= 0) g_UiTone = byTone;      // 第六十五轮: gray/silver/navy 这类词自带浓淡
            RefreshUiPalette();
            char num[8];
            snprintf(num, sizeof(num), "%d", g_UiHue);
            g_InVarCallback = true;
            SetVarString(g_VarUiColor, num);
            g_InVarCallback = false;
            SaveSettings();
            ConsoleMsg("P2DS: p2ds_uicolor: \"%s\" -> hue %d (%s)\n", raw, g_UiHue, UiHueName(g_UiHue));
            return;
        }
        if (strcmp(raw, keep) != 0) {
            g_InVarCallback = true;
            SetVarString(g_VarUiColor, keep);
            g_InVarCallback = false;
        }
        ConsoleMsg("P2DS: p2ds_uicolor: \"%s\" is not a hue 0..%d, ignored (still %d, nothing changed)\n",
                   raw, P2DS_UI_HUE_LIMIT, g_UiHue);
        return;
    }
    g_UiHue = v;
    RefreshUiPalette();
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", v);
    if (strcmp(raw, buf) != 0) {                     // 小数 / 带正号 等统一写回整度
        g_InVarCallback = true;
        SetVarString(g_VarUiColor, buf);
        g_InVarCallback = false;
    }
    SaveSettings();
}

// p2ds_uitone 变更回调(第六十五轮): 与 p2ds_uicolor 同一套规矩 —— 严格解析,
// 越界/认不出就**直接忽视**(界面一个像素都不动, 也不夹到 0 或 100),
// 并把 cvar 字符串还原成当前生效的浓淡.
void OnUiToneChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarUiTone || !g_KeyInitDone) return;
    const char* raw = g_VarUiTone->m_pszString ? g_VarUiTone->m_pszString : "";
    char keep[16];
    snprintf(keep, sizeof(keep), "%d", g_UiTone);
    int v = 0;
    if (!UiToneParseStrict(raw, &v)) {
        if (strcmp(raw, keep) != 0) {
            g_InVarCallback = true;
            SetVarString(g_VarUiTone, keep);
            g_InVarCallback = false;
        }
        ConsoleMsg("P2DS: p2ds_uitone: \"%s\" is not a tone 0..%d, ignored (still %d, nothing changed)\n",
                   raw, P2DS_UI_TONE_LIMIT, g_UiTone);
        return;
    }
    g_UiTone = v;
    RefreshUiPalette();
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", v);
    if (strcmp(raw, buf) != 0) {                     // 小数 / 带正号 等统一写回整数
        g_InVarCallback = true;
        SetVarString(g_VarUiTone, buf);
        g_InVarCallback = false;
    }
    SaveSettings();
}

// p2ds_tts_voice 变更回调: 只认 stella/tide, 其它一律回落 stella 并保存(v0.4.0)
void OnTtsVoiceChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarTtsVoice || !g_KeyInitDone) return;
    const char* raw = g_VarTtsVoice->m_pszString;
    snprintf(g_TtsVoice, sizeof(g_TtsVoice), "%s",
             (raw && NameContains(raw, "tide")) ? "tide" : "stella");
    g_InVarCallback = true;
    SetVarString(g_VarTtsVoice, g_TtsVoice);
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_tts_max_chars 变更回调: 钳 50..4000 并保存(v0.5.0, 控制单次朗读花多少钱)
void OnTtsMaxCharsChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarTtsMaxChars || !g_KeyInitDone) return;
    int v = g_VarTtsMaxChars->m_pszString ? atoi(g_VarTtsMaxChars->m_pszString) : g_TtsMaxChars;
    if (v < 50) v = 50;
    if (v > P2DS_TTS_MAX_CHARS_LIMIT) v = P2DS_TTS_MAX_CHARS_LIMIT;
    g_TtsMaxChars = v;
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", v);
    g_InVarCallback = true;
    SetVarString(g_VarTtsMaxChars, buf);
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_asr 变更回调: 归一化 0/1 并保存(v0.5.0 语音输入总开关)
void OnAsrChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarAsr || !g_KeyInitDone) return;
    bool v = IsTruthy(g_VarAsr->m_pszString);
    g_Asr = v;
    if (!v) {
        // 关掉总开关: 正在录/正在识别的这一句直接作废, 不再发请求(省钱)
        p2dsasr::Cancel();
        g_AsrHotkeyDown = false;
        g_AsrBoxState = 0;              // 悬浮框一起收掉, 不留一块"识别中"卡在屏幕上
    }
    g_InVarCallback = true;
    SetVarString(g_VarAsr, v ? "1" : "0");
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_asr_send 变更回调: 归一化 0/1 并保存(v0.5.0)
void OnAsrSendChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarAsrSend || !g_KeyInitDone) return;
    bool v = IsTruthy(g_VarAsrSend->m_pszString);
    g_AsrSend = v;
    g_InVarCallback = true;
    SetVarString(g_VarAsrSend, v ? "1" : "0");
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_asr_max_sec 变更回调: 钳制 1-120(官方单段上限 120 秒)并保存(v0.5.0)
void OnAsrMaxSecChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarAsrMaxSec || !g_KeyInitDone) return;
    int v = g_VarAsrMaxSec->m_pszString ? atoi(g_VarAsrMaxSec->m_pszString) : g_AsrMaxSec;
    if (v < 1) v = 1;
    if (v > 120) v = 120;
    g_AsrMaxSec = v;
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", v);
    g_InVarCallback = true;
    SetVarString(g_VarAsrMaxSec, buf);
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_asrbox 变更回调: 归一化 0/1 并保存(v0.5.0 语音输入悬浮框开关)
void OnAsrBoxChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarAsrBox || !g_KeyInitDone) return;
    bool v = IsTruthy(g_VarAsrBox->m_pszString);
    g_AsrBox = v;
    if (!v) g_AsrBoxState = 0;          // 关掉时立刻收起面板
    g_InVarCallback = true;
    SetVarString(g_VarAsrBox, v ? "1" : "0");
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_voice_key 变更回调(v0.5.0 说话热键): 规范化键名 -> 内存 -> 引擎 bind -> 落盘.
// 控制台 p2ds_voice_key mouse3 与设置页点按钮走同一条路径(设置页只负责捕获键名).
// 键名只留 a-z/0-9(引擎键名: v / mouse3 / f5 / space ...), 空串 = 解绑.
void OnVoiceKeyChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarVoiceKey || !g_KeyInitDone) return;
    char key[24] = {0};
    size_t n = 0;
    const char* src = g_VarVoiceKey->m_pszString ? g_VarVoiceKey->m_pszString : "";
    for (size_t i = 0; src[i] && n + 1 < sizeof(key); ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') break;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) key[n++] = (char)c;
    }
    key[n] = 0;
    char oldKey[24];
    snprintf(oldKey, sizeof(oldKey), "%s", g_VoiceKey);
    snprintf(g_VoiceKey, sizeof(g_VoiceKey), "%s", key);
    g_InVarCallback = true;
    SetVarString(g_VarVoiceKey, g_VoiceKey);   // 归一化回写(玩家可能输入了 "MOUSE3")
    g_InVarCallback = false;
    ApplyVoiceKeyBind(oldKey[0] ? oldKey : nullptr, g_VoiceKey[0] ? g_VoiceKey : nullptr);
    SaveSettings();
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    if (g_VoiceKey[0]) {
        snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText),
                 "Voice key = %s (saved to settings.cfg)", g_VoiceKey);
    } else {
        snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
                 "Voice key cleared (saved to settings.cfg)");
    }
}


// p2ds_levelbrief 变更回调: 归一化 0/1 并保存(v0.5.0 首问附带关卡要点)
void OnLevelBriefChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarLevelBrief || !g_KeyInitDone) return;
    const bool v = IsTruthy(g_VarLevelBrief->m_pszString);
    g_LevelBrief = v;
    if (!v) {
        g_LevelBriefLevel[0] = 0;   // 重新打开后允许再附一次
        g_LevelBriefMark = -1;
    }
    g_InVarCallback = true;
    SetVarString(g_VarLevelBrief, v ? "1" : "0");
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_paintmode 变更回调: 归一化 0/1/2(绘制路径逃生阀, 诊断用, 不持久化)
void OnPaintModeChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarPaintMode) return;
    int v = 0;
    if (g_VarPaintMode->m_pszString) v = atoi(g_VarPaintMode->m_pszString);
    if (v < 0) v = 0;
    if (v > 2) v = 2;
    g_PaintMode = v;
    g_InVarCallback = true;
    SetVarString(g_VarPaintMode, v == 1 ? "1" : (v == 2 ? "2" : "0"));
    g_InVarCallback = false;
    ConsoleMsg("P2DS: paint mode = %d (%s)\n", v,
               v == 1 ? "panel-driven path"
                      : (v == 2 ? "forced per-frame Paint" : "auto"));
}

