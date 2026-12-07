
void LoadSettings() {
    // 设置以 cfg 形式保存(可执行的控制台脚本), 逐行解析
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\settings.cfg", g_ContentDir);
    FILE* f = fopen(path, "r");
    if (!f) return;

    bool legacyVision = false;   // 旧版 p2ds_vision 独立开关行(2026-08-23 起并入 Model 栏)
    // 第百九十二轮: p2ds_frames 默认值从 4 改成 64(整窗), 第百九十五轮跟着窗口抬到 80.
    // 旧 cfg 里那个 4 / 64 是我们自己写的默认值,
    // 不是玩家选的 —— 所以只有 cfg 里同时有 p2ds_frames_set 1 时才采信它, 否则保持新默认.
    int  cfgFrames  = -1;
    bool framesSet  = false;
    char line[600];
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = 0;
        }
        if (strncmp(line, "p2ds_model ", 11) == 0) {
            const char* a = line + 11;
            // 2026-11-14: 只剩两个模型. vision 先判 —— 旧 cfg 里可能存
            // "deepseek-v4-flash-vision-exp"(含 flash 子串) 或 "vision" / "3",
            // 这些都归一化成 Flash(它自带看图, 能力没丢).
            if (strcmp(a, "3") == 0 || NameContains(a, "vision")) {
                snprintf(g_Model, sizeof(g_Model), "%s", P2DS_MODEL_FLASH);
            } else if (strcmp(a, "2") == 0 || NameContains(a, "pro")) {
                snprintf(g_Model, sizeof(g_Model), "%s", P2DS_MODEL_PRO);
            } else {
                snprintf(g_Model, sizeof(g_Model), "%s", P2DS_MODEL_FLASH);   // "1"/flash/未知
            }
        } else if (strncmp(line, "p2ds_key ", 9) == 0) {
            snprintf(g_Key, sizeof(g_Key), "%s", line + 9);
        } else if (strncmp(line, "p2ds_thinking ", 14) == 0) {
            g_Thinking = IsTruthy(line + 14);
        } else if (strncmp(line, "p2ds_search ", 12) == 0) {
            g_Search = IsTruthy(line + 12);
        } else if (strncmp(line, "p2ds_sprite ", 12) == 0) {
            // 第百三十五轮(2026-11-29): 精灵开关落盘(设置页开关与 p2ds_sprite 1|0 共用)
            // 第百五十五轮(2026-11-30, 玩家 m03406): 2 = 屏幕 UI 模式, 1 = 世界精灵, 0 = 关
            const char* sv   = line + 12;
            const int   sv_i = atoi(sv);
            g_SpriteOn     = (sv_i != 0) || IsTruthy(sv);
            g_SpriteUiMode = (sv_i == 2);
        } else if (strncmp(line, "p2ds_fetch ", 11) == 0) {
            // 网页抓取(v0.5.0, 2026-11-14): 允许 AI 用 <<FETCH:url>> 自己抓页面(默认开)
            g_FetchEnabled = IsTruthy(line + 11);
        } else if (strncmp(line, "p2ds_frames_set ", 16) == 0) {
            framesSet = (atoi(line + 16) != 0);   // 新写法的标记: 这个 frames 是玩家自己选的
        } else if (strncmp(line, "p2ds_frames ", 12) == 0) {
            // 多帧历史(v0.6.0): 每轮额外重挂最近 N 轮截图, 0..64(第百九十二轮起默认整窗)
            int v = atoi(line + 12);
            if (v < 0) v = 0;
            if (v > P2DS_FRAMES_LIMIT) v = P2DS_FRAMES_LIMIT;
            cfgFrames = v;   // 先存着, 读完再看有没有 p2ds_frames_set
        } else if (strncmp(line, "p2ds_lang ", 10) == 0) {
            // 第两百零九轮: 界面语言(1 = 中文, 默认; 0 = English); 第两百一十五轮起是编号 0..3,
            // 2 / 3 是日本語 / Русский 的预留槽位. 缺这一行 = 保持中文默认; 坏值或没词表的语言也回中文.
            {
                int v = atoi(line + 10);
                if (v < 0 || v >= P2DS_LANG_COUNT || !LangReady(v)) v = P2DS_LANG_ZH;
                g_Lang = v;
            }
        } else if (strncmp(line, "p2ds_uicolor ", 13) == 0) {
            // 界面配色色相(第六十三轮): 0..359, 默认 230(蓝); 读完立刻重算调色板.
            // 第六十四轮: 严格解析 —— 文件里是坏值就保持当前值(默认蓝), 不再夹到 0 或 359.
            int v = 0;
            if (UiHueParseStrict(line + 13, &v)) g_UiHue = v;
            RefreshUiPalette();
        } else if (strncmp(line, "p2ds_uitone ", 12) == 0) {
            // 界面配色浓淡(第六十五轮): 0..100, 默认 50(现状); 文件里是坏值就保持 50.
            int v = 0;
            if (UiToneParseStrict(line + 12, &v)) g_UiTone = v;
            RefreshUiPalette();
        } else if (strncmp(line, "p2ds_tts_volume ", 16) == 0) {
            // 语音朗读音量(v0.4.0): 0-100, 越界钳制(未写过 = 默认 100)
            int v = atoi(line + 16);
            if (v < 0) v = 0;
            if (v > 100) v = 100;
            g_TtsVolume = v;
        } else if (strncmp(line, "p2ds_tts_voice ", 15) == 0) {
            // 发音人(v0.4.0): 只接受 stella / tide, 其它值一律回落 stella
            snprintf(g_TtsVoice, sizeof(g_TtsVoice), "%s",
                     NameContains(line + 15, "tide") ? "tide" : "stella");
        } else if (strncmp(line, "p2ds_tts_max_chars ", 19) == 0) {
            // 单次朗读计费字符上限(v0.5.0): 50..4000, 越界钳制(未写过 = 默认 300)
            int v = atoi(line + 19);
            if (v < 50) v = 50;
            if (v > P2DS_TTS_MAX_CHARS_LIMIT) v = P2DS_TTS_MAX_CHARS_LIMIT;
            g_TtsMaxChars = v;
        } else if (strncmp(line, "p2ds_tts ", 9) == 0) {
            // 语音朗读开关(v0.4.0): 默认关, 玩家在设置页开启后才写入 1
            g_Tts = IsTruthy(line + 9);
        } else if (strncmp(line, "p2ds_asr_send ", 14) == 0) {
            // 语音输入(v0.5.0): 识别完是否直接当提问发出去(默认 1)
            g_AsrSend = IsTruthy(line + 14);
        } else if (strncmp(line, "p2ds_asr_max_sec ", 17) == 0) {
            // 语音输入(v0.5.0): 单次录音秒数上限, 钳制到 1..120(官方 120 秒限制)
            int v = atoi(line + 17);
            if (v < 1) v = 1;
            if (v > 120) v = 120;
            g_AsrMaxSec = v;
        } else if (strncmp(line, "p2ds_asr ", 9) == 0) {
            // 语音输入总开关(v0.5.0): 默认开(不占资源, 只有按住热键才录音)
            g_Asr = IsTruthy(line + 9);
        } else if (strncmp(line, "p2ds_asrbox ", 12) == 0) {
            // 语音输入悬浮框开关(v0.5.0): 默认开(纯本地绘制, 不花 token)
            g_AsrBox = IsTruthy(line + 12);
        } else if (strncmp(line, "p2ds_voice_key ", 15) == 0) {
            // 说话热键(v0.5.0): 引擎按键名(mouse3 / v / f5 ...), 空 = 未绑定.
            // 只留字母数字, 统一小写 —— 键名不会含空格/标点, 顺手挡掉手写 cfg 的脏值
            char key[24] = {0};
            size_t n = 0;
            const char* src = line + 15;
            for (size_t i = 0; src[i] && n + 1 < sizeof(key); ++i) {
                unsigned char c = (unsigned char)src[i];
                if (c == '\r' || c == '\n' || c == ' ' || c == '\t') break;
                if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
                if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) key[n++] = (char)c;
            }
            key[n] = 0;
            snprintf(g_VoiceKey, sizeof(g_VoiceKey), "%s", key);
        } else if (strncmp(line, "p2ds_prompt_stamp ", 18) == 0) {
        snprintf(g_SavedStamp, sizeof(g_SavedStamp), "%s", line + 18);
    } else if (strncmp(line, "p2ds_welcome_seen ", 18) == 0) {
            // 欢迎页面: 记下玩家已经看过哪个版本(第百四十二轮)
            snprintf(g_WelcomeSeen, sizeof(g_WelcomeSeen), "%s", line + 18);
        } else if (strncmp(line, "p2ds_levelbrief ", 16) == 0) {
            // 进关首问自动附带要点(v0.5.0): 默认开(省一轮往返)
            g_LevelBrief = IsTruthy(line + 16);
        } else if (strncmp(line, "p2ds_regen ", 11) == 0) {
            // 第两百零一轮: 受伤后自动回血(引擎原样 = 1; 0 = 彻底不回血)
            g_RegenOn = IsTruthy(line + 11);
        } else if (strncmp(line, "p2ds_regen_wait ", 16) == 0) {
            float v = (float)atof(line + 16);
            if (!(v >= 0.0f)) v = 0.0f;
            if (v > 60.0f) v = 60.0f;
            g_RegenWait = v;
        } else if (strncmp(line, "p2ds_falldamage ", 21) == 0) {
            // 第两百零一轮: 摔落伤害(默认关; 打开会换规则虚表第 62 槽)
            g_FallDamageOn = IsTruthy(line + 21);
        } else if (strncmp(line, "p2ds_fall_safe ", 20) == 0) {
            float v = (float)atof(line + 20);
            if (!(v >= 0.0f)) v = 580.0f;
            if (v > 4096.0f) v = 4096.0f;
            g_FallSafeSpeed = v;
        } else if (strncmp(line, "p2ds_fall_scale ", 21) == 0) {
            float v = (float)atof(line + 21);
            if (!(v >= 0.0f)) v = 0.2252f;
            if (v > 10.0f) v = 10.0f;
            g_FallScale = v;
        }
        // 2026-08-24: p2ds_autoplay **不持久化**——每次载入插件都从普通模式
        // 开始(用户要求: 载入时默认不要开启自动游玩, 防止误切会话历史);
        // 旧 cfg 里残留的 p2ds_autoplay 1 行被忽略, SaveSettings 重写后自净.
        else if (strncmp(line, "p2ds_vision ", 12) == 0) {
            legacyVision = IsTruthy(line + 12);   // 旧版独立开关, 仅做迁移(2026-08-23)
        }
    }
    fclose(f);
    // 旧 cfg(没有 p2ds_frames_set)里的 frames 是我们写进去的默认值, 不采信 —— 保持新默认 80
    if (cfgFrames >= 0 && framesSet) {
        // 第百九十五轮: 64 是上一版的默认值(玩家真调小会写 0/4/8 这类数), 窗口抬到 80 后一起升级 ——
        // 否则老 cfg 会把它钉在 64, 最旧 16 轮悄悄没有画面, 而界面上看不出任何异常.
        if (cfgFrames == 64) {
            ConsoleMsg("P2DS: settings: p2ds_frames 64 -> %d (old default; window is %d turns now)\n",
                       (int)P2DS_FRAMES_DEFAULT, (int)P2DS_MAX_TURNS);
            cfgFrames = P2DS_FRAMES_DEFAULT;
        }
        g_Frames = cfgFrames;
    }
    // 2026-11-14: 看图能力跟着模型走 —— Flash 自带图像理解, Pro 没有.
    // 旧 cfg 的 p2ds_vision 1(2026-08-23 就已并入 Model 栏)现在无意义:
    // Flash 本来就是默认且带看图, 迁移等于什么都不用做.
    (void)legacyVision;
    g_Vision = (strcmp(g_Model, P2DS_MODEL_FLASH) == 0);
}

void SaveSettings() {
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\settings.cfg", g_ContentDir);
    FILE* f = fopen(path, "w");
    if (!f) return;
    // 2026-08-24: p2ds_autoplay 是运行时开关, 不写入 cfg——每次载入插件都从
    // 普通模式开始(用户要求), 旧的 p2ds_autoplay 行随重写自动移除
    // v0.4.0 追加语音朗读三项(2026-11-14): 开关 / 音量 / 发音人.
    // 旧 cfg 没有这三行 -> LoadSettings 走默认值(关 + 80% + stella), 无需迁移.
    // v0.5.0 追加语音输入三项(2026-11-14): 总开关 / 是否直接发送 / 录音秒数上限.
    // v0.5.0 追加语音输入悬浮框一项: p2ds_asrbox(录音/识别/结果面板).
    // v0.5.0 追加关卡要点一项: 首问附带要点开关(顶部卡片 2026-11-14 已取消).
    // v0.5.0 追加说话热键一项: p2ds_voice_key(引擎按键名, 空 = 未绑定).
    // v0.5.0 追加网页抓取一项: p2ds_fetch(AI 能否用 <<FETCH:url>> 自己抓页面).
    // v0.6.0 追加多帧历史一项: p2ds_frames(每轮额外重挂最近几轮的截图).
    // 第六十三轮追加界面配色一项: p2ds_uicolor(整套界面的色相, 默认 230 蓝).
    // 第六十五轮追加浓淡一项: p2ds_uitone(0..100, 默认 50 = 现状; 0 = 灰/黑白, 100 = 最浓最深).
    // 第两百零一轮追加规则五项: p2ds_regen / p2ds_regen_wait / p2ds_falldamage /
    // p2ds_fall_safe / p2ds_fall_scale(回血与摔落伤害, 都是玩法开关, 所以持久化).
    // 第百一十五轮: p2ds_unlockplayers 不再写进这里 —— 它是开发者指令, 每次启动都是关的.
    fprintf(f, "p2ds_model %s\np2ds_key %s\np2ds_thinking %d\np2ds_search %d\np2ds_sprite %d\n"
               "p2ds_tts %d\np2ds_tts_volume %d\np2ds_tts_voice %s\np2ds_tts_max_chars %d\n"
               "p2ds_asr %d\np2ds_asr_send %d\np2ds_asr_max_sec %d\np2ds_asrbox %d\n"
               "p2ds_levelbrief %d\np2ds_voice_key %s\np2ds_fetch %d\np2ds_frames %d\np2ds_frames_set 1\n"
               "p2ds_uicolor %d\np2ds_uitone %d\np2ds_lang %d\n"
               "p2ds_regen %d\np2ds_regen_wait %.2f\np2ds_falldamage %d\np2ds_fall_safe %.1f\np2ds_fall_scale %.4f\n"
               "p2ds_prompt_stamp %s\np2ds_welcome_seen %s\n",
            g_Model, g_Key, g_Thinking ? 1 : 0, g_Search ? 1 : 0,
            g_SpriteOn ? (g_SpriteUiMode ? 2 : 1) : 0,
            g_Tts ? 1 : 0, g_TtsVolume, g_TtsVoice, g_TtsMaxChars,
            g_Asr ? 1 : 0, g_AsrSend ? 1 : 0, g_AsrMaxSec, g_AsrBox ? 1 : 0,
            g_LevelBrief ? 1 : 0, g_VoiceKey, g_FetchEnabled ? 1 : 0, g_Frames,
            g_UiHue, g_UiTone, g_Lang,
            g_RegenOn ? 1 : 0, (double)g_RegenWait, g_FallDamageOn ? 1 : 0,
            (double)g_FallSafeSpeed, (double)g_FallScale,
            g_SavedStamp, g_WelcomeSeen);
    fclose(f);
}

// 第百四十二轮(玩家 m01291 "加一个手动触发的指令 要不不好调试"): 欢迎页面的手动开关.
//   p2ds_welcome        立刻显示 5 秒(任意键/鼠标键照旧能关)
//   p2ds_welcome reset  先忘掉"这个版本看过了"(写回 cfg), 再显示 —— 下次加载也会再出现.
// 命令本体在 P2dsUi_21_Init.inc 注册, 注销在 22_Shutdown.inc.
void CmdWelcome(const CCommand& args) {
    if (args.ArgC() >= 2 && _stricmp(args.Arg(1), "reset") == 0) {
        g_WelcomeSeen[0] = 0;
        SaveSettings();
        ConsoleMsg("P2DS: welcome: forgot the seen version (it will show again on the next load)\n");
    }
    // 第两百一十三轮之二(玩家 m07591 "使用p2ds_welcome怎么没找到立即更新按钮"): update = 把
    // "内嵌提示词可能已更新"那行提示和按钮**强行**画出来, 用来确认这块 UI 长什么样; 不动
    // settings.cfg, 也不改任何运行时文件. 卡片会一直留着(有待更新时不自动消失), 点按钮就
    // 走既有的 UpdatePromptsFiles 并清掉这个标志, 或者重进游戏.
    if (args.ArgC() >= 2 && _stricmp(args.Arg(1), "update") == 0) {
        g_PromptUpdateNeeded = true;
        ConsoleMsg("P2DS: welcome: forcing the 'prompts may have changed' hint (UI preview only)\n");
    }
    g_WelcomeShow   = true;
    g_WelcomeShowAt = GetTickCount64();
    g_WelcomeHideAt = g_WelcomeShowAt + P2DS_WELCOME_SHOW_MS;
    ConsoleMsg("P2DS: welcome: showing for 5 s, then a 1 s fade (hover resets the timer, any key or the X closes it)\n");
}

// 第百四十二轮(玩家 m01295 "对了 同时像sar把信息也要写入控制台 这个每次进入游戏都写"):
// 控制台欢迎信息块 —— 卡片只在版本变化时出现, 这一块每次启动都写, 一眼确认版本与当前设置.
// 排版按 SAR 那种固定宽度对齐(引擎控制台是等宽字体); 玩家 m01602 交代过: 插件不是每次换关都重载,
// 所以"每次进游戏一次"用 21_Init 里的 static 标记就够, 不需要进程启动时间.
void WelcomeConsoleBlock() {
    char voice[64];
    if (g_VoiceKey[0]) {
        snprintf(voice, sizeof(voice), "%s", g_VoiceKey);
    } else {
        snprintf(voice, sizeof(voice), "%s", "(unbound - Settings -> Voice Key)");
    }
    ConsoleMsg("==============================================================\n");
    ConsoleMsg("  P2DS %s  -  Portal 2 DeepSeek assistant\n", P2DS_VERSION_STR);
    ConsoleMsg("==============================================================\n");
    ConsoleMsg("  Chat     : type in the chat box (menu bar -> Chat)\n");
    ConsoleMsg("  Voice    : hold %s to talk\n", voice);
    ConsoleMsg("  Settings : click Settings on the menu bar (drag the bar to move it)\n");
    ConsoleMsg("  Sprite   : p2ds_sprite 1 | 0, or the switch in the settings panel  [%s]\n",
               g_SpriteOn ? "on" : "off");
    ConsoleMsg("  Help     : p2ds_welcome, p2ds_sprite status, p2ds_ui_status\n");
    if (!g_Key[0]) {
        ConsoleMsg("--------------------------------------------------------------\n");
        ConsoleMsg("  WARNING: no API key yet - open Settings and paste a DeepSeek key\n");
    }
    ConsoleMsg("==============================================================\n");
}

// ============================================================================
// 保存入口(唯一持久化路径 = settings.cfg 的 cfg 文本; 直接写, 不依赖 change 回调)
// ============================================================================
void SaveKeyAndSync() {
    // 空密钥不覆盖已有密钥(聚焦会清空编辑缓冲, 直接保存会抹掉旧密钥)
    if (g_KeyEdit[0] == 0) {
        g_SaveFeedbackUntil = GetTickCount64() + 3000;
        if (g_Key[0]) {
            snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
                     "Key field empty - existing key kept");
            ConsoleMsg("P2DS: key field empty, existing key kept (%d chars)\n",
                       (int)strlen(g_Key));
        } else {
            snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
                     "Key field empty - nothing to save");
            ConsoleMsg("P2DS: key field empty, nothing saved\n");
        }
        return;
    }
    snprintf(g_Key, sizeof(g_Key), "%s", g_KeyEdit);
    SaveSettings();
    if (g_VarKey) SetVarString(g_VarKey, g_Key[0] ? P2DS_KEY_MASK : "");   // cvar 值只保留掩码
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: settings saved (key %d chars)\n", (int)strlen(g_Key));
}

void SetModelAndSave(const char* canonical) {
    if (g_AutoPlay) {
        // 2026-08-24: 自动游玩期间模型锁定 Flash(它自带看图), 玩家无法更改
        ConsoleMsg("P2DS: model is locked to Flash while autoplay is on\n");
        return;
    }
    bool wasVision = g_Vision;
    snprintf(g_Model, sizeof(g_Model), "%s", canonical);
    SaveSettings();
    if (g_VarModel) SetVarString(g_VarModel, canonical);   // 同步 cvar 值(回调即使触发也只是重复保存, 无害)
    // 2026-11-14: 看图能力 = 模型能力. 选 Flash -> g_Vision 真 -> 用 conv_vision_*
    // 那份会话历史; 选 Pro -> 回 conv_* 那份. 两份文件都在磁盘上, 来回切不丢.
    g_Vision = (strcmp(canonical, P2DS_MODEL_FLASH) == 0);
    if (g_Vision != wasVision) {
        SwitchHistoryMode(g_Vision);
    }
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: model = %s\n", g_Model);
}

// 深度思考 / 搜索模式开关(UI 按钮与 ConVar 共用保存路径)
void SetThinkingAndSave(bool on) {
    g_Thinking = on;
    SaveSettings();
    if (g_VarThinking) SetVarString(g_VarThinking, on ? "1" : "0");
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: thinking mode = %d\n", on ? 1 : 0);
}

void SetSearchAndSave(bool on) {
    g_Search = on;
    SaveSettings();
    if (g_VarSearch) SetVarString(g_VarSearch, on ? "1" : "0");
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
}

// 精灵开关(第百三十五轮, 2026-11-29 玩家要求): 设置页开关与 p2ds_sprite 1|0 共用
// 这一份状态, 点一下立刻落盘. 摆放/纹理由绘制那一侧补(换图后 g_SpritePosSet 是清的).
void SetSpriteOnAndSave(bool on) {
    g_SpriteOn = on;
    SaveSettings();
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
}

// 第百五十五轮(2026-11-30, 玩家 m03406 "使用 p2ds_sprite 2 都可以"): 三档开关
//   0 = 关, 1 = 世界精灵(p2ds_sprite 1), 2 = 屏幕 UI 模式(不参与相机/投影, 主菜单里也画).
// 模式跟着 settings.cfg 的 p2ds_sprite 行走; 屏幕 UI 的坐标不落盘.
void SetSpriteModeAndSave(int mode) {
    g_SpriteOn     = (mode != 0);
    g_SpriteUiMode = (mode == 2);
    // 第百五十八轮(玩家 m01108): 从设置页把世界精灵打开时, 这里就是唯一的"落位"机会 ——
    // 绘制那边已经不再自动补放. 只在"从没摆过"且真的在关卡里时放一次, 主菜单里读不到坐标就不要吵.
    if (mode == 1 && g_InLevel && !g_SpritePosSet) {
        SpritePlaceInFront(200.0f);
    }
    SaveSettings();
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
}

// ============================================================================
// 语音朗读(TTS)设置入口(v0.4.0, 2026-11-14)
//
// 用户要求: 设置界面默认关闭 + 玩家可手动开启 + 记录在游戏配置里 + 音量设置
// (默认 100%). 三件事对应: settings.cfg 持久化 + ConVar + 设置页控件;
// 真正的合成与播放全在 P2dsVoice.cpp, 这里只管开关/音量/发音人与落盘.
// ============================================================================
void SetTtsAndSave(bool on) {
    g_Tts = on;
    SaveSettings();
    if (g_VarTts) SetVarString(g_VarTts, on ? "1" : "0");
    if (!on) {
        p2dsvoice::Stop();   // 关闭时立即静音, 不留半句
    }
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: tts read-aloud = %d\n", on ? 1 : 0);
}

// 拖动滑条时每帧调用: 只改内存 + 立即作用于正在播放的音频, 不写盘
void SetTtsVolumeLive(int v) {
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    if (v == g_TtsVolume) return;
    g_TtsVolume = v;
    p2dsvoice::SetVolume(v);   // 下一块数据立即按新音量定标
}

// 松手/键盘调整后落盘 + 同步 cvar
void SetTtsVolumeAndSave(int v) {
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    g_TtsVolume = v;
    p2dsvoice::SetVolume(v);
    SaveSettings();
    if (g_VarTtsVolume) {
        char buf[8];
        snprintf(buf, sizeof(buf), "%d", v);
        SetVarString(g_VarTtsVolume, buf);
    }
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: tts volume = %d%%\n", v);
}

// 发音人: stella(女, 官方默认) / tide(男); 只认这两个名字
void SetTtsVoiceAndSave(const char* name) {
    snprintf(g_TtsVoice, sizeof(g_TtsVoice), "%s",
             (name && NameContains(name, "tide")) ? "tide" : "stella");
    SaveSettings();
    if (g_VarTtsVoice) SetVarString(g_VarTtsVoice, g_TtsVoice);
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: tts voice = %s\n", g_TtsVoice);
    // 试听: 朗读开着且有密钥时念一句短话(几个计费字符), 玩家当场就能听出两个音色的差别;
    // 朗读关着就只改设置不发声, 不产生费用
    if (g_Tts && g_Key[0]) {
        p2dsvoice::Speak(g_Key, "已切换到新音色。", g_TtsVolume, g_TtsVoice);
    }
}

// 界面语言(第两百一十六轮, 玩家 m07810 "设置界面加一个语言设置"):
// 与 p2ds_lang / 欢迎卡片的语言栏共用 g_Lang; 点一下就换、就落盘, 下一帧整张界面跟着变.
void SetLangAndSave(int lang) {
    if (lang < 0 || lang >= P2DS_LANG_COUNT) lang = P2DS_LANG_ZH;
    if (!LangReady(lang)) {
        ConsoleMsg("P2DS: lang: %s has no translation yet (slot %d is reserved) - nothing changed\n",
                   LangName(lang), lang);
        return;
    }
    g_Lang = lang;
    if (g_VarLang) {
        char langBuf[8];
        snprintf(langBuf, sizeof(langBuf), "%d", g_Lang);
        SetVarString(g_VarLang, langBuf);
    }
    SaveSettings();
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: lang: %s (settings page)\n", LangName(g_Lang));
}

// 鼠标横坐标 -> 音量(0-100): 滑条轨道 [x0, x1] 线性映射
int TtsVolumeFromMouse(int x0, int x1) {
    if (x1 <= x0) return g_TtsVolume;
    int v = (g_MouseX - x0) * 100 / (x1 - x0);
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    return v;
}

// 界面配色滑条(第六十三轮): 拖动中只改内存 + 立即重算调色板, 不写盘
void SetUiHueLive(int v) {
    if (v < 0) v = 0;
    if (v > P2DS_UI_HUE_LIMIT) v = P2DS_UI_HUE_LIMIT;
    if (v == g_UiHue) return;
    g_UiHue = v;
    RefreshUiPalette();
}

// 松手/键盘调整后落盘 + 同步 cvar
void SetUiHueAndSave(int v) {
    if (v < 0) v = 0;
    if (v > P2DS_UI_HUE_LIMIT) v = P2DS_UI_HUE_LIMIT;
    g_UiHue = v;
    RefreshUiPalette();
    SaveSettings();
    if (g_VarUiColor) {
        char buf[8];
        snprintf(buf, sizeof(buf), "%d", v);
        SetVarString(g_VarUiColor, buf);
    }
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: ui color hue = %d (%s)\n", v, UiHueName(v));
}

// 鼠标横坐标 -> 色相(0..359): 滑条轨道 [x0, x1] 线性映射
int UiHueFromMouse(int x0, int x1) {
    if (x1 <= x0) return g_UiHue;
    int v = (g_MouseX - x0) * P2DS_UI_HUE_LIMIT / (x1 - x0);
    if (v < 0) v = 0;
    if (v > P2DS_UI_HUE_LIMIT) v = P2DS_UI_HUE_LIMIT;
    return v;
}

// 界面配色行的几何(第六十四轮): 滑条轨道 / 度数文本 / Default 按钮三者共用一份坐标.
// 绘制(DrawPopup)与命中(ProcessInput)都调它 —— 画在哪儿就点在哪儿, 不会再各写一遍.
// 布局: 标签 20 | 轨道 150~336 | 度数 348 | Default 按钮右贴 440(宽度按文字实测, 第六十七轮起不再写死)
void GetUiColorRowGeom(int px, int py,
                       int& trackX0, int& trackX1, int& trackY0, int& trackY1,
                       int& defX0, int& defX1, int& defY0, int& defY1,
                       int& cyy) {
    cyy = py + S(304.0f);
    trackX0 = px + S(150.0f);
    trackX1 = px + S(312.0f);   // 第六十八轮: 336 -> 312, 把度数文本往左挪, 别让 Default 按钮压上来
    trackY0 = py + S(292.0f);
    trackY1 = py + S(316.0f);
    // Default 按钮宽度(第六十七轮, 2026-11-15 玩家要求"修窄一点点"):
    // 原来写死 68px, 现在按 "Default" 的实测字宽 + 左右内边距算, 右边缘仍贴内容右边 440,
    // 于是按钮自己收窄; 换字号/分辨率也不会把文字挤出边框(窄了夹回 46, 宽了夹到 70).
    const int defPadX = S(9.0f);
    const int defTall = (GetFontTall && UiFont() && g_Surface) ? GetFontTall(g_Surface, UiFont()) : S(20.0f);
    int defTw = 0;
    if (g_Font && g_Surface) defTw = MeasureUiText("Default", defTall);
    int defW = (defTw > 0) ? (defTw + defPadX * 2) : S(56.0f);
    if (defW < S(46.0f)) defW = S(46.0f);
    if (defW > S(70.0f)) defW = S(70.0f);
    defX1 = px + S(440.0f);
    defX0 = defX1 - defW;
    if (defX0 < px + S(368.0f)) defX0 = px + S(368.0f);   // 别压到左边的度数文本(第六十八轮 366 -> 368)
    defY0 = cyy - S(11.0f);
    defY1 = cyy + S(11.0f);
}

// ----------------------------------------------------------------------------
// 界面浓淡(tone)滑条(第六十五轮, 2026-11-15 玩家要求)
// ----------------------------------------------------------------------------
// 与色相滑条同一套节奏: 拖动中 SetUiToneLive 只改内存 + 重算调色板(不写盘),
// 松手 SetUiToneAndSave 落盘 + 同步 cvar p2ds_uitone. 浓淡 50 = 现状.
void SetUiToneLive(int v) {
    if (v < 0) v = 0;
    if (v > P2DS_UI_TONE_LIMIT) v = P2DS_UI_TONE_LIMIT;
    if (v == g_UiTone) return;
    g_UiTone = v;
    RefreshUiPalette();
}

void SetUiToneAndSave(int v) {
    if (v < 0) v = 0;
    if (v > P2DS_UI_TONE_LIMIT) v = P2DS_UI_TONE_LIMIT;
    g_UiTone = v;
    RefreshUiPalette();
    SaveSettings();
    if (g_VarUiTone) {
        char buf[8];
        snprintf(buf, sizeof(buf), "%d", v);
        SetVarString(g_VarUiTone, buf);
    }
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: ui color tone = %d (%s)\n", v, UiToneLabel(v));
}

// 鼠标横坐标 -> 浓淡(0..100)
int UiToneFromMouse(int x0, int x1) {
    if (x1 <= x0) return g_UiTone;
    int v = (g_MouseX - x0) * P2DS_UI_TONE_LIMIT / (x1 - x0);
    if (v < 0) v = 0;
    if (v > P2DS_UI_TONE_LIMIT) v = P2DS_UI_TONE_LIMIT;
    return v;
}

// 浓淡行的几何(第六十五轮): 紧挨在 UI Color 行下面(328..352), 轨道与色相行等宽.
// 绘制与命中都调它, 画在哪儿就点在哪儿.
void GetUiToneRowGeom(int px, int py,
                      int& trackX0, int& trackX1, int& trackY0, int& trackY1,
                      int& tyy) {
    tyy = py + S(340.0f);
    trackX0 = px + S(150.0f);
    trackX1 = px + S(312.0f);   // 第六十八轮: 与 UI Color 行等宽, 两行轨道右端对齐
    trackY0 = py + S(328.0f);
    trackY1 = py + S(352.0f);
}

// 设置页模型选择行的几何(第六十八轮, 2026-11-15 玩家反馈 "flash 和 pro 的按钮长短不一"):
// 一行的可用宽度 150..popW-20 平均分给两个按钮, 中间留 S(10) 的缝, 两个按钮等宽.
// 绘制(DrawPopup)与命中(ProcessInput)都调它 —— 画在哪儿就点在哪儿.
void GetModelRowGeom(int px, int& fx0, int& fx1, int& proX0, int& proX1) {
    const int rowX0 = px + S(150.0f);
    const int rowX1 = px + S(480.0f) - S(20.0f);   // popW - 20
    const int gap   = S(10.0f);
    const int btnW  = (rowX1 - rowX0 - gap) / 2;
    fx0   = rowX0;
    fx1   = rowX0 + btnW;
    proX0 = fx1 + gap;
    proX1 = rowX1;
}

// 设置页底部 Test 按钮的几何(第六十八轮, 玩家反馈 "最底下的Test按钮也没有居中整个设置框"):
// 横轴以面板中线为基准, 宽度固定 S(120). Save 仍在右下角不动.
// 绘制与命中都调它 —— 改宽度/位置只改这一处.
void GetTestButtonGeom(int px, int& x0, int& x1) {
    const int cx = px + S(480.0f) / 2;
    x0 = cx - S(60.0f);
    x1 = cx + S(60.0f);
}

// 设置页语言栏的几何(第两百一十六轮, 玩家 m07810): 一行 P2DS_LANG_COUNT 个按钮,
// 从标签右侧 S(150) 排到面板右边 S(460); 宽度按字形估(非英文用 g_Font 量会偏窄, 见 02b_Lang.inc),
// 一行放不下就整体等比压缩. 绘制(DrawPopup)与命中(ProcessInput)都调它 —— 画在哪儿就点在哪儿.
void GetLangRowGeom(int px, int py, int* bx, int* bw, int& by0, int& by1) {
    const int tall  = (GetFontTall && UiFont() && g_Surface) ? GetFontTall(g_Surface, UiFont()) : S(20.0f);
    const int rowX0 = px + S(150.0f);
    const int rowX1 = px + S(460.0f);
    const int gap   = S(8.0f);
    int total = 0;
    for (int k = 0; k < P2DS_LANG_COUNT; ++k) {
        int w = LangTextWidthApprox(kP2dsLangName[k], tall) + S(18.0f);
        if (w < S(44.0f)) w = S(44.0f);
        bw[k] = w;
        total += w;
    }
    total += gap * (P2DS_LANG_COUNT - 1);
    const int avail = rowX1 - rowX0;
    if (total > avail && total > 0) {
        for (int k = 0; k < P2DS_LANG_COUNT; ++k) {
            bw[k] = bw[k] * avail / total;
            if (bw[k] < S(28.0f)) bw[k] = S(28.0f);
        }
    }
    int x = rowX0;
    for (int k = 0; k < P2DS_LANG_COUNT; ++k) {
        bx[k] = x;
        x += bw[k] + gap;
    }
    by0 = py + S(524.0f);   // Update Prompts(494..518) 与状态行(popH-76) 之间那一条
    by1 = py + S(548.0f);
}

