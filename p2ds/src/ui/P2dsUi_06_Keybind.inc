// ============================================================================
// 语音输入热键绑定(v0.5.0, 2026-11-14 玩家要求: 设置界面里自己判断按了哪个键)
// ----------------------------------------------------------------------------
// 流程: 设置页点 Voice Key -> g_VoiceKeyListening = true -> ProcessInput 每帧用
// GetAsyncKeyState 轮询, 捕获玩家按下的第一个可绑定键 -> 换成引擎按键名
// ("mouse3" / "v" / "f5" ...) -> 走 cvar(p2ds_voice_key)落盘 settings.cfg ->
// 立即执行 unbind "<旧键>" / bind "<键>" "+p2ds_voice".
// 两个参数都加双引号(2026-11-14 玩家提醒): 键名/命令串里带空格或特殊字符时,
// 引擎不会把一条 bind 拆成几条.
// 插件只绑自己这一条 +p2ds_voice, 不碰玩家其它 bind; 想恢复官方语音聊天只需
// 在控制台自己 bind 回 +voicerecord.
// ============================================================================

// 虚拟键码 -> 引擎按键名(Source 的 bind 名字); 不支持返回 nullptr.
// 只收"能按住"的普通键: 字母/数字/F1-F12/常用编辑键/鼠标中键与侧键.
// 不收 Shift/Ctrl/Alt(引擎不把它们当 +/- 命令的绑定键), 左右键留给界面点击.
const char* VkToBindName(int vk) {
    static char s_Buf[16];
    if (vk >= 'A' && vk <= 'Z') {
        s_Buf[0] = (char)(vk - 'A' + 'a');
        s_Buf[1] = 0;
        return s_Buf;
    }
    if (vk >= '0' && vk <= '9') {
        s_Buf[0] = (char)vk;
        s_Buf[1] = 0;
        return s_Buf;
    }
    if (vk >= VK_F1 && vk <= VK_F12) {
        snprintf(s_Buf, sizeof(s_Buf), "f%d", vk - VK_F1 + 1);
        return s_Buf;
    }
    switch (vk) {
        case VK_SPACE:    return "space";
        case VK_TAB:      return "tab";
        case VK_CAPITAL:  return "capslock";
        case VK_INSERT:   return "ins";
        case VK_DELETE:   return "del";
        case VK_HOME:     return "home";
        case VK_END:      return "end";
        case VK_PRIOR:    return "pgup";
        case VK_NEXT:     return "pgdn";
        case VK_LEFT:     return "leftarrow";
        case VK_RIGHT:    return "rightarrow";
        case VK_UP:       return "uparrow";
        case VK_DOWN:     return "downarrow";
        case VK_MBUTTON:  return "mouse3";
        case VK_XBUTTON1: return "mouse4";
        case VK_XBUTTON2: return "mouse5";
        default:          return nullptr;
    }
}

// 执行一条客户端命令: 走 ExecuteClientCmd(虚表 104, 与 <<C:>> 同一通道)
void RunVoiceClientCmd(const char* cmd) {
    if (ExecuteClientCmd && g_EngineClient) {
        ExecuteClientCmd(g_EngineClient, cmd);
        return;
    }
    ConsoleMsg("P2DS: engine not ready, run this yourself: %s\n", cmd);
}

// 把"旧键 -> 新键"写进引擎; 键名与命令串都加双引号
void ApplyVoiceKeyBind(const char* oldKey, const char* newKey) {
    char cmd[256];
    if (oldKey && oldKey[0] && (!newKey || strcmp(oldKey, newKey) != 0)) {
        snprintf(cmd, sizeof(cmd), "unbind \"%s\"", oldKey);
        RunVoiceClientCmd(cmd);
    }
    if (newKey && newKey[0]) {
        snprintf(cmd, sizeof(cmd), "bind \"%s\" \"+p2ds_voice\"", newKey);
        RunVoiceClientCmd(cmd);
    } else {
        ConsoleMsg("P2DS: voice key cleared (nothing bound to +p2ds_voice)\n");
    }
}

// 设置页改热键的唯一入口: 统一走 cvar, 由 OnVoiceKeyChanged 负责
// "规范化 -> 内存 -> 引擎绑定 -> 落盘", 控制台 p2ds_voice_key 与界面完全同一条路径
void SetVoiceKeyAndSave(const char* key) {
    if (g_VarVoiceKey) {
        SetVarString(g_VarVoiceKey, (key && key[0]) ? key : "");
        return;
    }
    // cvar 还没建好(极端情况): 只存内存并绑定, 不落盘
    snprintf(g_VoiceKey, sizeof(g_VoiceKey), "%s", (key && key[0]) ? key : "");
    ApplyVoiceKeyBind(nullptr, g_VoiceKey[0] ? g_VoiceKey : nullptr);
}

// 监听中的每帧采样: 玩家按下的第一个可绑定键就是他的选择.
// 前 200ms 不采样: 进入监听的那次鼠标点击/滚轮不该被当成"选了这个键".
void PollVoiceKeyCapture() {
    if (!g_VoiceKeyListening) return;
    const ULONGLONG now = GetTickCount64();
    if (g_VoiceKeyListenStart == 0) g_VoiceKeyListenStart = now;
    if (now - g_VoiceKeyListenStart < 200) return;
    if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {   // 退出监听, 不改绑定
        g_VoiceKeyListening = false;
        g_VoiceKeyListenStart = 0;
        ConsoleMsg("P2DS: voice key capture cancelled\n");
        return;
    }
    for (int vk = 1; vk < 256; ++vk) {
        if (vk == VK_LBUTTON || vk == VK_RBUTTON) continue;   // 左右键留给界面点击
        if (!(GetAsyncKeyState(vk) & 0x8000)) continue;
        const char* name = VkToBindName(vk);
        if (!name) continue;
        char captured[24];
        snprintf(captured, sizeof(captured), "%s", name);
        g_VoiceKeyListening = false;
        g_VoiceKeyListenStart = 0;
        SetVoiceKeyAndSave(captured);
        return;
    }
}

// 自动游玩开关(2026-08-24): 设 cvar 触发 OnAutoPlayChanged(保存 + 开启/关闭流程).
// 控制台 p2ds_autoplay 0/1 与设置页按钮走同一路径.
void SetAutoPlayAndSave(bool on) {
    if (g_VarAutoPlay) {
        SetVarString(g_VarAutoPlay, on ? "1" : "0");
    } else {
        g_AutoPlay = on;   // 极端情况 cvar 未就绪, 直接设内存
        SaveSettings();
    }
}

// ============================================================================
// 文字输入(GetAsyncKeyState 轮询, 焦点在设置界面的输入框时生效)
// ============================================================================
bool KeyEdge(int vk) {
    bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    bool edge = down && !s_KeyPrev[vk];
    s_KeyPrev[vk] = down;
    return edge;
}

// Ctrl+V 粘贴(只保留可打印 ASCII, 跳过换行/制表, 其他字符忽略)
void PasteClipboard(char* buf, size_t cap, size_t& len) {
    if (!OpenClipboard(nullptr)) return;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t* wstr = static_cast<const wchar_t*>(GlobalLock(h));
        if (wstr) {
            for (int i = 0; wstr[i]; ++i) {
                wchar_t ch = wstr[i];
                if (ch == L'\n' || ch == L'\r' || ch == L'\t') continue;
                if (ch >= 32 && ch < 127 && len + 1 < cap) {
                    buf[len++] = static_cast<char>(ch);
                }
            }
            buf[len] = 0;
            GlobalUnlock(h);
        }
    } else {
        h = GetClipboardData(CF_TEXT);
        if (h) {
            const char* str = static_cast<const char*>(GlobalLock(h));
            if (str) {
                for (int i = 0; str[i]; ++i) {
                    char ch = str[i];
                    if (ch == '\n' || ch == '\r' || ch == '\t') continue;
                    if (ch >= 32 && ch < 127 && len + 1 < cap) {
                        buf[len++] = ch;
                    }
                }
                buf[len] = 0;
                GlobalUnlock(h);
            }
        }
    }
    CloseClipboard();
}

void PollKeyboard() {
    // 只有 API Key 输入框支持键盘输入(模型为二选一, 不支持手动输入)
    if (!g_PopupOpen || g_PopupView != 1 || g_FocusField != 2) return;

    ULONGLONG now = GetTickCount64();
    if (now - g_LastKeyTick < 33) return;
    g_LastKeyTick = now;

    char* buf = g_KeyEdit;
    size_t cap = sizeof(g_KeyEdit);
    size_t len = strlen(buf);

    bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    bool ctrl  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;

    // Ctrl+V 粘贴(放在字母循环之前, 避免 'V' 被当作普通输入)
    if (ctrl && KeyEdge('V')) {
        PasteClipboard(buf, cap, len);
    }

    // 字母(按住 Ctrl 时不输入, 避免快捷键被当作打字)
    for (int vk = 'A'; vk <= 'Z'; ++vk) {
        if (!ctrl && KeyEdge(vk) && len + 1 < cap) {
            buf[len++] = (char)(shift ? vk : vk + 32);
            buf[len] = 0;
        }
    }
    // 数字
    for (int vk = '0'; vk <= '9'; ++vk) {
        if (KeyEdge(vk) && len + 1 < cap) {
            buf[len++] = (char)vk;
            buf[len] = 0;
        }
    }
    // 常用符号
    struct { int vk; char ch; } extras[] = {
        {VK_OEM_MINUS, '-'}, {VK_OEM_PERIOD, '.'}, {VK_OEM_2, '/'},
        {VK_OEM_5, '\\'}, {VK_OEM_COMMA, ','}, {VK_OEM_PLUS, '+'},
        {VK_SPACE, ' '}, {VK_OEM_7, '\''}, {VK_OEM_4, '['}, {VK_OEM_6, ']'},
    };
    for (size_t i = 0; i < sizeof(extras) / sizeof(extras[0]); ++i) {
        if (KeyEdge(extras[i].vk) && len + 1 < cap) {
            buf[len++] = extras[i].ch;
            buf[len] = 0;
        }
    }
    // 退格: 支持长按连删(按下立即删一次, 之后约每 90ms 删一次)
    if (GetAsyncKeyState(VK_BACK) & 0x8000) {
        ULONGLONG nowTick = GetTickCount64();
        bool first = KeyEdge(VK_BACK);
        if (first) g_LastBackTick = nowTick - 90;
        if (len > 0 && (first || nowTick - g_LastBackTick >= 90)) {
            buf[--len] = 0;
            g_LastBackTick = nowTick;
        }
    }
    // 回车 = 保存并失焦
    if (KeyEdge(VK_RETURN)) {
        SaveKeyAndSync();
        g_FocusField = 0;
    }
    // Esc = 取消失焦
    if (KeyEdge(VK_ESCAPE)) {
        g_FocusField = 0;
    }
}

