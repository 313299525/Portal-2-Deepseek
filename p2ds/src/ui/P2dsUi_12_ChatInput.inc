// 第两百一十七轮: 加了 font 参数 —— 中文/日文/俄文画的时候用的是 g_ChatFont, 用 g_Font(Lucida,
// 没有 CJK 字形)量出来只是个近似值, 卡片宽度与输入框宽度都会偏窄, 末尾几个字被裁.
// 调用方一律走 P2dsUi_03_Scale.inc 的 MeasureUiText() —— 它先过 Tr() 再挑真正的字体.
int TextWidthFontEx(const char* text, int tall, HFont font) {
    if (!text || !text[0]) return 0;
    const int safeTall = (tall > 0) ? tall : 16;
    const HFont useFont = font ? font : g_Font;
    float used = 0.0f;
    const char* s = text;
    const char* p = text;
    while (*p) {
        const int adv = Utf8CharBytes(static_cast<unsigned char>(*p));
        if (adv <= 0) break;
        float cw = 0.0f;
        const unsigned int cp = DecodeUtf8At(p);
        if (GetKernedCharWidthFn && useFont && g_Surface && cp != 0 && cp <= 0xFFFF) {
            const char* q = p;             // 前一字符起点(跳过后续字节)
            while (q > s && (static_cast<unsigned char>(q[-1]) & 0xC0) == 0x80) --q;
            const unsigned int prevCp = (q > s) ? DecodeUtf8At(q - 1) : 0;
            const char* n = p + adv;
            const unsigned int nextCp = (*n) ? DecodeUtf8At(n) : 0;
            float wide = 0.0f, abcA = 0.0f, abcC = 0.0f;
            GetKernedCharWidthFn(g_Surface, useFont, (wchar_t)cp, (wchar_t)prevCp,
                                 (wchar_t)nextCp, wide, abcA, abcC);
            cw = wide;
        }
        if (cw <= 0.0f) cw = static_cast<float>(CharW(p, safeTall));
        used += cw;
        p += adv;
    }
    return static_cast<int>(used + 0.5f);
}

// 说话热键文本框当前该显示什么(三种状态, 玩家要求各自适配宽度):
//   监听中 -> "Press a key..."     已绑定 -> "MOUSE3 (hold)"     未绑定 -> "Click to bind"
void VoiceKeyBoxLabel(char* out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    if (g_VoiceKeyListening) {
        snprintf(out, cap, "%s", "Press a key...");
        return;
    }
    if (!g_VoiceKey[0]) {
        snprintf(out, cap, "%s", "Click to bind");
        return;
    }
    char upper[24];
    size_t ui = 0;
    for (; g_VoiceKey[ui] && ui + 1 < sizeof(upper); ++ui) {
        const char c = g_VoiceKey[ui];
        upper[ui] = (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
    }
    upper[ui] = 0;
    snprintf(out, cap, Tr("%s (hold)"), upper);
}

// 说话热键行几何(px = 弹窗左边): 文本框宽 = 文字宽 + 左右内边距(实时收放),
// Clear 按钮紧贴文本框右侧(玩家要求"在旁边"), 整行右侧不越过弹窗右边距 S(460).
// 监听中按钮文字换成 Cancel(当下能做的就是退出监听), 其余时候是 Clear(清空绑定).
void GetVoiceKeyRowGeometry(int px, char* label, size_t cap,
                            int& boxX0, int& boxX1, int& clrX0, int& clrX1) {
    const int tall = (GetFontTall && UiFont() && g_Surface)
                     ? GetFontTall(g_Surface, UiFont()) : S(24.0f);
    const int padX = S(12.0f);          // 文本框左右内边距
    const int gap  = S(8.0f);           // 文本框与 Clear 按钮之间
    const char* clrText = g_VoiceKeyListening ? "Cancel" : "Clear";

    if (label && cap) VoiceKeyBoxLabel(label, cap);

    int clrW = MeasureUiText(clrText, tall) + padX * 2;
    if (clrW < S(56.0f)) clrW = S(56.0f);     // 太窄不像按钮

    boxX0 = px + S(150.0f);
    const int rowRight = px + S(460.0f);
    const int maxBoxW = rowRight - gap - clrW - boxX0;   // 给 Clear 留的位置

    int boxW = (label && cap) ? MeasureUiText(label, tall) + padX * 2 : S(120.0f);
    // 长键名(rightarrow 之类)先试试带 " (hold)", 放不下就只留键名
    if (label && cap && boxW > maxBoxW && !g_VoiceKeyListening && g_VoiceKey[0]) {
        char only[24];
        size_t ui = 0;
        for (; label[ui] && label[ui] != ' ' && ui + 1 < sizeof(only); ++ui) only[ui] = label[ui];
        only[ui] = 0;
        snprintf(label, cap, "%s", only);
        boxW = MeasureUiText(label, tall) + padX * 2;
    }
    if (boxW < S(80.0f)) boxW = S(80.0f);
    if (maxBoxW > S(20.0f) && boxW > maxBoxW) boxW = maxBoxW;
    if (boxW < S(20.0f)) boxW = S(20.0f);

    boxX1 = boxX0 + boxW;
    clrX0 = boxX1 + gap;
    clrX1 = clrX0 + clrW;
}

// 取 src 的第 lineIdx 个折行段文本(按 textW 宽度折行, UTF-8 字符感知, 不劈开多字节)
void GetWrappedLine(const char* src, int lineIdx, int textW, int tall,
                    char* out, size_t cap) {
    const char* p = src;
    for (int i = 0; i < lineIdx; ++i) {
        float used = 0;
        while (*p) {
            float cw = CharWRealF(src, p);
            if (cw <= 0) cw = static_cast<float>(CharW(p, tall));
            int adv = Utf8CharBytes((unsigned char)*p);
            if (used + cw > textW) break;
            used += cw;
            p += adv;
        }
        if (!*p) break;   // 源文本已走完(请求的行不存在)
    }
    const char* start = p;
    float used = 0;
    while (*p) {
        float cw = CharWRealF(src, p);
        if (cw <= 0) cw = static_cast<float>(CharW(p, tall));
        int adv = Utf8CharBytes((unsigned char)*p);
        if (used + cw > textW) break;
        used += cw;
        p += adv;
    }
    size_t n = static_cast<size_t>(p - start);
    if (n >= cap) n = cap - 1;
    memcpy(out, start, n);
    out[n] = 0;
}

void AddChatLine(bool fromUser, const char* text) {
    if (g_ChatLineCount == P2DS_CHAT_MAX_LINES) {
        ++g_ChatDropped;   // 浮层丢最旧一条: 让"上面还有 N 条"的提示能算数
        memmove(&g_ChatLines[0], &g_ChatLines[1],
                sizeof(ChatLine) * (P2DS_CHAT_MAX_LINES - 1));
        g_ChatLineCount = P2DS_CHAT_MAX_LINES - 1;
    }
    ChatLine& line = g_ChatLines[g_ChatLineCount++];
    line.fromUser = fromUser;
    snprintf(line.text, sizeof(line.text), "%s", text ? text : "");
    g_LastChatTick = GetTickCount64();
    g_ChatScroll = -1;           // -1 = 钉在底部(新消息自动滚到最新; 见 DrawChatOverlay)
    g_ChatManualHidden = false;  // 新消息强制显示浮层(即使之前手动隐藏)
}

// ============================================================================
// 对话输入框辅助: UTF-16 -> UTF-8 追加(中文输入法合成字符与 WM_CHAR 都走这里)
// ============================================================================
void ChatInputAppendW(const wchar_t* wstr) {
    if (!wstr) return;
    char utf8[2048] = {0};
    int n = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, utf8, sizeof(utf8) - 1, nullptr, nullptr);
    if (n <= 1) return;
    size_t add = static_cast<size_t>(n - 1);   // 去掉结尾 \0
    size_t len = strlen(g_ChatInput);
    if (len + add >= sizeof(g_ChatInput)) return;
    if (g_ChatCursor > len) g_ChatCursor = len;
    // 在光标处插入(2026-08-20: 支持在已有文字中间插入)
    memmove(g_ChatInput + g_ChatCursor + add, g_ChatInput + g_ChatCursor,
            len - g_ChatCursor + 1);
    memcpy(g_ChatInput + g_ChatCursor, utf8, add);
    g_ChatCursor += add;
}

void ChatInputAppendChar(wchar_t ch) {
    wchar_t w[2] = { ch, 0 };
    ChatInputAppendW(w);
}

// IME 内联合成(2026-08-22): 用新串替换输入框里的合成段 [g_ImeCompStart,
// g_ImeCompStart+g_ImeCompLen), 光标保持在合成串末尾.
// 合成拼音(GCS_COMPSTR)与提交结果(GCS_RESULTSTR)共用本函数——提交就是
// "把合成段替换成真实字符", 与标准输入框行为一致.
void ReplaceImeSegment(const char* utf8) {
    size_t len = strlen(g_ChatInput);
    if (g_ImeCompStart > len) g_ImeCompStart = len;
    if (g_ImeCompLen > len - g_ImeCompStart) g_ImeCompLen = len - g_ImeCompStart;
    size_t add = strlen(utf8);
    if (len - g_ImeCompLen + add + 1 > sizeof(g_ChatInput)) return;   // 溢出保护
    memmove(g_ChatInput + g_ImeCompStart + add,
            g_ChatInput + g_ImeCompStart + g_ImeCompLen,
            len - g_ImeCompStart - g_ImeCompLen + 1);
    memcpy(g_ChatInput + g_ImeCompStart, utf8, add);
    g_ImeCompLen = add;
    g_ChatCursor = g_ImeCompStart + add;
    if (g_ChatViewFrom > g_ChatCursor) g_ChatViewFrom = g_ChatCursor;
}

// 前向声明: ImePoll 定义在 IME 段(imm32 函数指针全局声明之后, 见下方注释)
void ImePoll();

// ---- 光标操作(UTF-8 字节偏移, 始终落在字符边界) ----
// 后一个字符边界
size_t NextCharBound(const char* s, size_t i) {
    if (!s[i]) return i;
    return i + Utf8CharBytes((unsigned char)s[i]);
}

// UTF-8 字节偏移 -> UTF-16 字符索引(原生编辑框 EM_SETSEL/EM_GETSEL 用).
// 前提: byteOff 落在字符边界(PickCaret 保证). 4 字节 UTF-8(代理对)记 2 个 UTF-16 单元.
int Utf8BytesToWideIndex(const char* s, size_t byteOff) {
    int idx = 0;
    for (size_t i = 0; i < byteOff && s[i]; ) {
        int adv = Utf8CharBytes((unsigned char)s[i]);
        idx += (adv >= 4) ? 2 : 1;
        i += adv;
    }
    return idx;
}

// 从 0 到 end 的像素宽度(引擎真实度量优先, 浮点累积, 末尾一次取整——误差 <=0.5px)
int TextWidthUpTo(const char* s, size_t end, int tall) {
    float w = 0;
    for (size_t i = 0; i < end && s[i]; ) {
        float cw = CharWRealF(s, s + i);
        w += (cw > 0) ? cw : static_cast<float>(CharW(s + i, tall));
        i += Utf8CharBytes((unsigned char)s[i]);
    }
    return static_cast<int>(w + 0.5f);
}

// 按点击的像素偏移选最近的字符边界(与光标同一度量, 点击/光标一致)
size_t PickCaret(const char* s, int relX, int tall) {
    size_t len = strlen(s);
    size_t best = 0;
    int bestD = (relX < 0) ? -relX : relX;
    float w = 0;
    for (size_t i = 0; ; ) {
        int d = static_cast<int>(w + 0.5f) - relX;
        if (d < 0) d = -d;
        if (d < bestD) { bestD = d; best = i; }
        if (i >= len) break;
        float cw = CharWRealF(s, s + i);
        w += (cw > 0) ? cw : static_cast<float>(CharW(s + i, tall));
        i += Utf8CharBytes((unsigned char)s[i]);
    }
    return best;
}

// 粘贴到对话输入框(UTF-8, 跳过换行/制表)

// ============================================================================
// 鼠标滚轮: 子类化游戏窗口 WndProc 读 WM_MOUSEWHEEL(只影响游戏窗口自身;
// 之前的 WH_MOUSE_LL 全局低级钩子会让游戏失焦时全局鼠标移动卡顿, 已弃用)
// ============================================================================
// ============================================================================
// IME(中文输入法): imm32 运行时获取; 输入框聚焦时启用窗口 IME 上下文,
// 合成结果经 WM_IME_COMPOSITION(GCS_RESULTSTR)/WM_IME_CHAR 收取.
// ============================================================================
#ifndef GCS_RESULTSTR
#define GCS_RESULTSTR 0x0800
#endif
#ifndef GCS_COMPSTR
#define GCS_COMPSTR   0x0008   // 实时合成串(拼音)——imm.h 未随 windows.h 引入, 必须补定义(2026-08-22 漏定义导致内联合成不工作)
#endif
#ifndef IACE_DEFAULT
#define IACE_DEFAULT   0x0010
#endif

typedef BOOL (WINAPI* FnImmAssociateContextEx)(HWND, void*, DWORD);
typedef void* (WINAPI* FnImmGetContext)(HWND);
typedef BOOL (WINAPI* FnImmReleaseContext)(HWND, void*);
typedef LONG (WINAPI* FnImmGetCompositionStringW)(void*, DWORD, void*, DWORD);

FnImmAssociateContextEx    g_ImmAssociateContextEx = nullptr;
FnImmGetContext            g_ImmGetContext = nullptr;
FnImmReleaseContext        g_ImmReleaseContext = nullptr;
FnImmGetCompositionStringW g_ImmGetCompositionStringW = nullptr;

// 通道 B v2(2026-08-23, 搜狗实测类名猜测失败): 输入法自定义 UI 的窗口类名
// 各家不同且不公开——不再按类名找, 改为**拼音形态过滤**: 枚举本进程全部窗口,
// 凡窗口文字是"纯小写字母+撇号"(拼音形态, 如 nihao / ni'hao)即视为合成窗.
// 候选窗口(汉字)与游戏窗口("Portal 2" 含大写/空格/数字)都会被形态过滤掉.
static BOOL CALLBACK ImeFindPinyinWndProc(HWND hWnd, LPARAM lParam) {
    // 只枚举本进程窗口: 跨进程 WM_GETTEXT 不可靠且可能因对方挂起而阻塞
    unsigned long pid = 0;
    GetWindowThreadProcessId(hWnd, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    char text[256] = {0};
    int n = GetWindowTextA(hWnd, text, sizeof(text) - 1);
    if (n < 2 || n > 64) return TRUE;   // 拼音长度范围
    text[n] = 0;
    for (int i = 0; text[i]; ++i) {
        char c = text[i];
        if (!((c >= 'a' && c <= 'z') || c == '\'')) return TRUE;
    }
    snprintf(reinterpret_cast<char*>(lParam), 512, "%s", text);
    return FALSE;   // 找到即停
}

// 读输入法 UI 窗口里的合成拼音(通道 B): 桥接不提供 GCS_COMPSTR 时的内联来源;
// 读不到(自定义绘制窗口不响应 WM_GETTEXT 等)返回 false, 拼音留在浮动窗口
bool ImeReadUiText(char* out, size_t cap) {
    out[0] = 0;
    char found[512] = {0};
    EnumWindows(ImeFindPinyinWndProc, reinterpret_cast<LPARAM>(found));
    if (!found[0]) return false;
    snprintf(out, cap, "%s", found);
    return true;
}

// IME 轮询同步(2026-08-23, 每帧在 PollChatInput 里跑), 双通道取合成拼音:
//   通道 A(GCS_COMPSTR 桥接): 经典 IMM 输入法; 用户实测搜狗此处永远为空
//     (compstr=0/pollstr=0)——TSF 桥接型不镜像合成串, 见通道 B;
//   通道 B(读输入法 UI 窗口文字): 枚举本进程窗口按拼音形态过滤(见
//     ImeFindPinyinWndProc)——搜狗等自定义 UI 若响应 WM_GETTEXT 即可内联;
//     自定义绘制窗口读不到时, 拼音留在输入法浮动窗口, 退格保护依然有效.
// 教训(2026-08-23, 勿再犯): 绝不在这里清 g_ImeComposing——TSF 型输入法桥接
// 永远读空, 清掉它会把"退格让位"门控彻底废掉; 合成状态只以
// WM_IME_STARTCOMPOSITION/ENDCOMPOSITION 消息为准(用户实测两者可靠到达).
// 定义必须在本段(imm32 函数指针全局之后)——放在 ReplaceImeSegment 之后会因
// g_ImmGetContext 等未声明而编译失败(2026-08-23 教训).
void ImePoll() {
    if (!g_ImmGetContext || !g_ImmGetCompositionStringW ||
        !g_ImmReleaseContext || !s_GameWindow) return;
    void* hIMC = g_ImmGetContext(s_GameWindow);
    if (!hIMC) return;
    LONG clen = g_ImmGetCompositionStringW(hIMC, GCS_COMPSTR, nullptr, 0);
    if (clen > 0) {
        // 通道 A: 桥接提供了合成串(经典 IMM 输入法)
        wchar_t buf[1024];
        LONG bytes = clen;
        if (bytes > (LONG)(sizeof(buf) - 2)) bytes = (LONG)(sizeof(buf) - 2);
        LONG got = g_ImmGetCompositionStringW(hIMC, GCS_COMPSTR, buf, bytes);
        if (got > 0) {
            buf[got / sizeof(wchar_t)] = 0;
            char utf8[2048] = {0};
            int n = WideCharToMultiByte(CP_UTF8, 0, buf, -1, utf8, sizeof(utf8) - 1,
                                        nullptr, nullptr);
            if (n > 1 && strcmp(utf8, g_ImeCompCache) != 0) {
                snprintf(g_ImeCompCache, sizeof(g_ImeCompCache), "%s", utf8);
                if (g_ImeCompLen == 0) g_ImeCompStart = g_ChatCursor;
                ReplaceImeSegment(utf8);   // 拼音实时进输入框
                g_ImeGotResult = false;    // 继续合成, 允许下一次提交
            }
            g_ImeComposing = true;   // 兜底: 消息不可靠时, 段存在即合成中
            ++g_ImeStatPollStr;
        }
    } else if (g_ImeComposing) {
        // 通道 B: 桥接没有合成串(TSF 型)——尝试读输入法 UI 窗口的拼音
        char pinyin[512] = {0};
        if (ImeReadUiText(pinyin, sizeof(pinyin))) {
            if (strcmp(pinyin, g_ImeCompCache) != 0) {
                snprintf(g_ImeCompCache, sizeof(g_ImeCompCache), "%s", pinyin);
                if (g_ImeCompLen == 0) g_ImeCompStart = g_ChatCursor;
                ReplaceImeSegment(pinyin);
                g_ImeGotResult = false;
            }
            ++g_ImeStatPollStr;
        } else if (g_ImeCompLen > 0 && (g_ImeGotResult || !g_ImeComposing)) {
            // 提交后/合成结束后的收尾: 清掉输入框里的拼音段(读窗口瞬时失败时
            // 不清, 防止拼音被提前抹掉)
            ReplaceImeSegment("");
            g_ImeCompLen = 0;
        }
    } else if (g_ImeCompLen > 0 && g_ImeGotResult) {
        // 非合成状态下的提交收尾(部分提交型输入法)
        ReplaceImeSegment("");
        g_ImeCompLen = 0;
    }
    g_ImmReleaseContext(s_GameWindow, hIMC);
}

void InitIme() {
    if (g_ImmGetContext) return;
    HMODULE h = LoadLibraryA("imm32.dll");
    if (!h) return;
    g_ImmAssociateContextEx = reinterpret_cast<FnImmAssociateContextEx>(
        GetProcAddress(h, "ImmAssociateContextEx"));
    g_ImmGetContext = reinterpret_cast<FnImmGetContext>(GetProcAddress(h, "ImmGetContext"));
    g_ImmReleaseContext = reinterpret_cast<FnImmReleaseContext>(GetProcAddress(h, "ImmReleaseContext"));
    g_ImmGetCompositionStringW = reinterpret_cast<FnImmGetCompositionStringW>(
        GetProcAddress(h, "ImmGetCompositionStringW"));
}

// ============================================================================
// 原生输入框(方案 A, 2026-08-23): Windows EDIT 控件作为聊天输入的宿主
// ============================================================================

// 编辑框子类: 回车发送(思考中忽略但内容保留)、Esc 失焦; 其余交回原窗口过程
// (IME 内联合成/退格/Delete/方向键/Home/End/Ctrl+V/光标选择全部原生)
LRESULT CALLBACK ChatEditWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
        // 点击定位光标(2026-08-23): 编辑框字体(Tahoma)与镜像 vgui 字体宽度不一致,
        // 原生命中测试会把插入点带偏(前面字母/半角符号越多越偏左). 这里用镜像
        // 同款度量(PickCaret/CharWRealF)把点击像素换算成 UTF-8 字节偏移, 再转
        // UTF-16 索引 EM_SETSEL——点哪插哪, 镜像光标位置也一致.
        int tallI = (GetFontTall && g_ChatFont) ? GetFontTall(g_Surface, g_ChatFont) : 16;
        int relX = static_cast<int>(LOWORD(lParam)) - S(6.0f);   // 镜像文本左边距 ix0+S(6)
        if (relX < 0) relX = 0;
        size_t visOff = PickCaret(g_ChatInput + g_ChatViewFrom, relX, tallI);
        size_t bytePos = g_ChatViewFrom + visOff;
        int wIdx = Utf8BytesToWideIndex(g_ChatInput, bytePos);
        SendMessageW(hWnd, EM_SETSEL, static_cast<WPARAM>(wIdx), static_cast<LPARAM>(wIdx));
        return 0;   // 不交给原生(否则会按 Tahoma 度量重新命中)
    }
    if (msg == WM_MOUSEWHEEL) {
        // 编辑框覆盖输入条区域: 滚轮转发进全局累积, 卡片滚动照常工作
        g_WheelDelta += static_cast<long>(GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    }
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_RETURN) {
            // v0.6.0(2026-11-14): 自动游玩期间不再一律吞回车 —— 玩家要能插话问
            // "你为什么这么做". 走 AskInterject(空闲立刻问 / 忙则排队);
            // 其余忙状态(普通模式思考中 / 识图挂起)仍然忽略回车(输入内容保留)
            if (ChatBusy() && !g_AutoPlayLoop) return 0;
            wchar_t wq[1024] = {0};
            GetWindowTextW(hWnd, wq, 1023);
            char q[4096] = {0};
            WideCharToMultiByte(CP_UTF8, 0, wq, -1, q, sizeof(q) - 1, nullptr, nullptr);
            if (q[0]) {
                if (g_AutoPlayLoop) {
                    AskInterject(q);   // 自动游玩中: 插话(开发者模式里等同普通提问)
                } else {
                    AskDeepSeek(q);
                }
                SetWindowTextW(hWnd, L"");
            }
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            g_ChatInputFocused = false;
            if (s_GameWindow) SetFocus(s_GameWindow);
            return 0;
        }
    }
    if (g_OriginalEditProc) {
        return CallWindowProcA(g_OriginalEditProc, hWnd, msg, wParam, lParam);
    }
    return DefWindowProcA(hWnd, msg, wParam, lParam);
}

// 创建编辑框(游戏窗口子窗口, 初始隐藏; 输入框出现时由 SyncChatEdit 显示)
void CreateChatEdit() {
    if (g_ChatEdit || !s_GameWindow) return;
    // 2026-08-23: 必须用 CreateWindowExW 创建 Unicode 编辑框——ANSI 编辑框内部按
    // 系统代码页(中文系统=GBK)存文本, EM_GETSEL 返回 GBK 字节索引; 而 SyncChatEdit
    // 按 UTF-16 索引换算, 含中文时索引超界导致镜像光标恒在末尾
    g_ChatEdit = CreateWindowExW(0, L"EDIT", L"",
                                 WS_CHILD | ES_LEFT | ES_AUTOHSCROLL,
                                 0, 0, 100, 20, s_GameWindow, nullptr,
                                 GetModuleHandle(nullptr), nullptr);
    if (!g_ChatEdit) return;
    g_ChatEditFont = CreateFontA(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH | FF_DONTCARE, "Tahoma");
    if (g_ChatEditFont) {
        SendMessageA(g_ChatEdit, WM_SETFONT,
                     reinterpret_cast<WPARAM>(g_ChatEditFont), TRUE);
    }
    SendMessageA(g_ChatEdit, EM_SETLIMITTEXT, 1023, 0);   // 长度上限(与镜像缓冲一致)
    g_OriginalEditProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrA(g_ChatEdit, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(&ChatEditWndProc)));
    ShowWindow(g_ChatEdit, SW_HIDE);
}

// 销毁编辑框(卸载/重建前)
void DestroyChatEdit() {
    if (g_ChatEdit) {
        if (g_OriginalEditProc) {
            SetWindowLongPtrA(g_ChatEdit, GWLP_WNDPROC,
                              reinterpret_cast<LONG_PTR>(g_OriginalEditProc));
        }
        DestroyWindow(g_ChatEdit);
        g_ChatEdit = nullptr;
        g_OriginalEditProc = nullptr;
    }
    if (g_ChatEditFont) { DeleteObject(g_ChatEditFont); g_ChatEditFont = nullptr; }
    if (g_ChatEditBrush) { DeleteObject(g_ChatEditBrush); g_ChatEditBrush = nullptr; }
}

// 每帧同步编辑框(在 PollChatInput 开头调用): 显隐/位置/字体高度/空状态.
// 注意: 游戏切换全屏等场景会重建游戏窗口, 子编辑框随之销毁——每次先检查
// IsWindow, 失效则重建(防悬空句柄崩溃).
void SyncChatEdit() {
    if (g_ChatEdit && !IsWindow(g_ChatEdit)) {
        DestroyChatEdit();   // 悬空句柄: 清掉后重建
        g_ChatInputFocused = false;
    }
    if (!g_ChatEdit) CreateChatEdit();
    if (!g_ChatEdit) return;

    // 显示条件: 菜单/暂停场景 + 卡片未手动隐藏 + 未彻底淡出 + 卡片矩形有效
    // (autoplay 循环中不淡出, 2026-08-24)
    // 请求在飞(思考可能几十秒)时不淡出: 与卡片同一条规矩, 否则输入框会比卡片先消失
    bool faded = !ChatSending() && !(g_AutoPlay && g_AutoPlayLoop) &&
                 (GetTickCount64() - g_LastChatTick) >
                 (P2DS_CHAT_FADE_AFTER + P2DS_CHAT_FADE_MS);
    bool show = InMenuOrPaused() && !g_ChatManualHidden && !faded &&
                g_ChatCardX1 > g_ChatCardX0 && g_ChatCardY1 > 0;
    if (!show) {
        if (g_ChatInputFocused) {
            g_ChatInputFocused = false;
            if (s_GameWindow) SetFocus(s_GameWindow);   // 焦点还给游戏窗口
        }
        ShowWindow(g_ChatEdit, SW_HIDE);
        return;
    }

    int tallI = (GetFontTall && g_ChatFont) ? GetFontTall(g_Surface, g_ChatFont) : 16;
    int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0;
    if (!GetChatInputRect(ix0, iy0, ix1, iy1)) {
        ShowWindow(g_ChatEdit, SW_HIDE);
        return;
    }
    // v0.6.0(第六十二轮): 编辑框是 Win32 子窗口, 坐标必须是**客户区像素**, 而上面算的是
    // vgui 虚拟分辨率坐标. 独占全屏/常规窗口化下两者相等; 但游戏用了 -w/-h 与桌面不同、
    // 窗口被拉伸、或 DPI 虚拟化时两者不等 —— 那时编辑框(以及跟着它的输入法候选窗)会偏出去.
    // 这里按 客户区大小 / vgui 尺寸 的比例换算一遍, 比例本身夹到 0.5~2.0 兜底.
    float sx = 1.0f, sy = 1.0f;
    if (s_GameWindow) {
        RECT rc = {0, 0, 0, 0};
        if (GetClientRect(s_GameWindow, &rc)) {
            const int cw = rc.right - rc.left, ch = rc.bottom - rc.top;
            if (cw > 0 && g_ScrW > 0) sx = static_cast<float>(cw) / static_cast<float>(g_ScrW);
            if (ch > 0 && g_ScrH > 0) sy = static_cast<float>(ch) / static_cast<float>(g_ScrH);
        }
    }
    if (sx < 0.5f) sx = 0.5f;
    if (sx > 2.0f) sx = 2.0f;
    if (sy < 0.5f) sy = 0.5f;
    if (sy > 2.0f) sy = 2.0f;
    int ww = static_cast<int>((ix1 - ix0) * sx + 0.5f);
    int wh = static_cast<int>((iy1 - iy0) * sy + 0.5f);
    if (ww <= 0) ww = 100;
    if (wh <= 0) wh = 20;
    MoveWindow(g_ChatEdit, static_cast<int>(ix0 * sx + 0.5f), static_cast<int>(iy0 * sy + 0.5f),
               ww, wh, TRUE);
    ShowWindow(g_ChatEdit, SW_SHOW);

    // 字体高度跟随 UI 缩放(变化时重建, 低频)
    static int s_LastEditTall = 0;
    if (tallI != s_LastEditTall) {
        s_LastEditTall = tallI;
        if (g_ChatEditFont) DeleteObject(g_ChatEditFont);
        g_ChatEditFont = CreateFontA(-tallI, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                     CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                     DEFAULT_PITCH | FF_DONTCARE, "Tahoma");
        if (g_ChatEditFont) {
            SendMessageA(g_ChatEdit, WM_SETFONT,
                         reinterpret_cast<WPARAM>(g_ChatEditFont), TRUE);
        }
    }
    // 镜像读取(2026-08-23): 编辑框文本与光标——插件用 vgui 自绘文本/光标
    // (编辑框自身渲染已隐藏, 见 WM_CTLCOLOREDIT), 任意全屏模式都可见;
    // 搜狗合成中的拼音也包含在编辑框文本里, 等于内联拼音一并镜像
    wchar_t wbuf[1024] = {0};
    int wlen = GetWindowTextW(g_ChatEdit, wbuf, 1023);
    DWORD sel = static_cast<DWORD>(SendMessageA(g_ChatEdit, EM_GETSEL, 0, 0));
    int caretW = static_cast<int>(LOWORD(sel));
    if (caretW < 0) caretW = 0;
    if (caretW > wlen) caretW = wlen;
    // 第两百零八轮: 编辑框上限是 1023 个宽字符, 这里是 1023 个字节 —— 原样转换的话
    // 中文超过约 340 字时 WideCharToMultiByte 返回 0(缓冲不够), 自绘输入框整段变空
    // (字其实还在原生框里). 二分出放得下的最长前缀, 保证镜像永远不空.
    const int kMaxMirrorBytes = static_cast<int>(sizeof(g_ChatInput)) - 1;
    int lo = 0, hi = wlen, best = 0;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const int need = WideCharToMultiByte(CP_UTF8, 0, wbuf, mid, nullptr, 0, nullptr, nullptr);
        if (need > 0 && need <= kMaxMirrorBytes) { best = mid; lo = mid + 1; } else hi = mid - 1;
    }
    int utf8Len = (best > 0)
                  ? WideCharToMultiByte(CP_UTF8, 0, wbuf, best, g_ChatInput, kMaxMirrorBytes, nullptr, nullptr)
                  : 0;
    if (utf8Len < 0) utf8Len = 0;
    g_ChatInput[(utf8Len > 0) ? utf8Len : 0] = 0;
    g_ChatCursor = (caretW <= 0) ? 0 : static_cast<size_t>(
        WideCharToMultiByte(CP_UTF8, 0, wbuf, caretW, nullptr, 0, nullptr, nullptr));
    g_ChatEditEmpty = (wlen <= 0);
}

#ifndef WM_MOUSEHWHEEL
#define WM_MOUSEHWHEEL 0x020E   // 老 SDK 头文件里没有这一条; 只用它的值, 不依赖其它语义
#endif

// 玩家 m08652 "鼠标聚焦到我的UI上时 发现也会同步影响到游戏的状态 包括滚轮 左键右键等":
// 我们的界面只是画在引擎画面上的贴图, 引擎根本不知道鼠标正压着它 —— 所以按下去等于同时按到了
// 暂停菜单/游戏里的东西. 这里在窗口消息这一层把落在面板上的鼠标键与滚轮吃掉; 我们自己的交互
// 走 GetAsyncKeyState 物理键位与 g_WheelDelta, 被吃掉照样工作. 几何全部与绘制/命中同源.
// 鼠标键 -> 0 左 / 1 右 / 2 中 / 3 侧键(-1 = 不是按键消息).
int UiMouseBtnSlot(UINT msg) {
    switch (msg) {
        case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK: return 0;
        case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_RBUTTONDBLCLK: return 1;
        case WM_MBUTTONDOWN: case WM_MBUTTONUP: return 2;
        case WM_XBUTTONDOWN: case WM_XBUTTONUP: return 3;
        default: return -1;
    }
}

// 被我们吃掉的"按下"要记下来: 抬起也得吃掉, 否则引擎以为键一直按着(卡住开火/卡住拖拽).
// 反过来, 在面板外按下、移到面板上再松手, 那一下抬起必须放行.
bool s_UiSwallowDown[4] = { false, false, false, false };
bool s_RawSwallowUp = false;   // 同上, 但用于原始输入(WM_INPUT)那条路

bool UiSwallowsMousePoint(int mx, int my);   // 定义在下面(先声明, 否则 C3861)

// 第百三十三轮第六轮(玩家 m08988: 装上 IsButtonDown 钩子立刻崩): 钩子会在引擎自己的回调里被调用,
// 判定里再回头调引擎接口(IsPaused 那条链)是不安全的, 也可能是崩溃原因. 改成: 主线程每帧把要拦的
// 矩形算好存进这几个整数(UiRebuildHitRects), 输入层只读它 + Win32 光标, 一次引擎调用都不做.
int  g_UiHitCount = 0;
int  g_UiHitRect[12][4];   // 第百五十五轮: 6 -> 8(加了屏幕 UI 精灵那一片)
bool g_UiHitReady = false;

void UiRebuildHitRects() {
    g_UiHitCount = 0;
    g_UiHitReady = false;
    if (!s_GameWindow) return;
    // 第百四十三轮第二批(玩家 m01755: "像 path 编辑器一样不能影响游戏的UI按钮"):
    // 聊天卡片随时可能画着(游玩中也画), 落在它上面的一律算我们的界面 —— 先算这一块, 不受下面那句早退影响.
    if (g_ChatCardX1 > g_ChatCardX0 && g_ChatCardY1 > g_ChatCardY0 && g_UiHitCount < 6) {
        g_UiHitRect[g_UiHitCount][0] = g_ChatCardX0;
        g_UiHitRect[g_UiHitCount][1] = g_ChatCardY0;
        g_UiHitRect[g_UiHitCount][2] = g_ChatCardX1;
        g_UiHitRect[g_UiHitCount][3] = g_ChatCardY1;
        ++g_UiHitCount;
    }
    // 第两百一十六轮(玩家 m07810): 欢迎卡片也算我们的界面 —— 它盖在屏幕正中, 不拦的话点卡片上的
    // 按钮会同时按到游戏里的东西(玩家要的就是"像其它 UI 一样不会误触"). 矩形由 DrawWelcome 每帧写.
    if (g_WelcomeShow && g_WelcomeCardX1 > g_WelcomeCardX0 &&
        g_WelcomeCardY1 > g_WelcomeCardY0 && g_UiHitCount < 12) {
        g_UiHitRect[g_UiHitCount][0] = g_WelcomeCardX0;
        g_UiHitRect[g_UiHitCount][1] = g_WelcomeCardY0;
        g_UiHitRect[g_UiHitCount][2] = g_WelcomeCardX1;
        g_UiHitRect[g_UiHitCount][3] = g_WelcomeCardY1;
        ++g_UiHitCount;
    }
    // 第百五十五轮(玩家 m03406): 屏幕 UI 模式的精灵压在所有面板上面, 点它也归我们 ——
    // 同样放在下面那句早退之前, 所以游玩中也拦(它就画在游玩画面上).
    if (SpriteUiGetRect(g_UiHitRect[g_UiHitCount])) ++g_UiHitCount;
    if (!ButtonsVisible() && !PathUiVisibleNow() && !SceneUiVisibleNow() && !CrossUiVisibleNow()) {
        g_UiHitReady = (g_UiHitCount > 0);
        return;   // 游玩中我们的按钮不显示, 只拦聊天卡片那一片
    }
    int bx = 0, by = 0, rad = 0;
    if (PathUiGetRect(g_UiHitRect[g_UiHitCount])) ++g_UiHitCount;
    if (SceneUiGetRect(g_UiHitRect[g_UiHitCount])) ++g_UiHitCount;
    if (CrossUiVisibleNow() && g_UiHitCount < 8) {
        int cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0;
        if (CrossUiGetRect(cx0, cy0, cx1, cy1)) {
            g_UiHitRect[g_UiHitCount][0] = cx0;
            g_UiHitRect[g_UiHitCount][1] = cy0;
            g_UiHitRect[g_UiHitCount][2] = cx1;
            g_UiHitRect[g_UiHitCount][3] = cy1;
            ++g_UiHitCount;
        }
    }
    if (ButtonsVisible()) {
        GetCircleButtonGeom(bx, by, rad);
        g_UiHitRect[g_UiHitCount][0] = bx - rad; g_UiHitRect[g_UiHitCount][1] = by - rad;
        g_UiHitRect[g_UiHitCount][2] = bx + rad; g_UiHitRect[g_UiHitCount][3] = by + rad;
        ++g_UiHitCount;
        GetChatButtonGeom(bx, by, rad);
        g_UiHitRect[g_UiHitCount][0] = bx - rad; g_UiHitRect[g_UiHitCount][1] = by - rad;
        g_UiHitRect[g_UiHitCount][2] = bx + rad; g_UiHitRect[g_UiHitCount][3] = by + rad;
        ++g_UiHitCount;
        if (g_PopupOpen) {
            const int popW = S(480.0f), popH = S(P2DS_POPUP_H);
            int px = 0, py = 0;
            CalcPopupPos(px, py);
            g_UiHitRect[g_UiHitCount][0] = px - S(2.0f); g_UiHitRect[g_UiHitCount][1] = py - S(2.0f);
            g_UiHitRect[g_UiHitCount][2] = px + popW + S(2.0f); g_UiHitRect[g_UiHitCount][3] = py + popH + S(2.0f);
            ++g_UiHitCount;
            g_UiHitRect[g_UiHitCount][0] = g_BarX - S(2.0f); g_UiHitRect[g_UiHitCount][1] = g_BarY - S(2.0f);
            g_UiHitRect[g_UiHitCount][2] = g_BarX + S(482.0f); g_UiHitRect[g_UiHitCount][3] = g_BarY + S(36.0f);
            ++g_UiHitCount;
        }
    }
    g_UiHitReady = (g_UiHitCount > 0);
}

// 只读缓存 + Win32 光标: 可以在引擎自己的回调(IsButtonDown 之类)里安全调用.
bool UiCursorOverCachedRect() {
    if (!g_UiHitReady || g_UiHitCount <= 0 || !s_GameWindow) return false;
    POINT pt;
    if (!GetCursorPos(&pt)) return false;
    if (!ScreenToClient(s_GameWindow, &pt)) return false;
    for (int i = 0; i < g_UiHitCount; ++i) {
        if (pt.x >= g_UiHitRect[i][0] && pt.x <= g_UiHitRect[i][2] &&
            pt.y >= g_UiHitRect[i][1] && pt.y <= g_UiHitRect[i][3]) return true;
    }
    return false;
}

// 光标此刻是否压在我们自己的界面上(用 Win32 光标 + 客户区坐标算, 不依赖引擎).
bool UiCursorOverOurUi() {
    return UiCursorOverCachedRect();
}

bool UiSwallowsMousePoint(int mx, int my) {
    // 游戏不在前台时一律放行: 那是玩家在切回游戏, 别把激活的那一下吃掉
    if (s_GameWindow && GetForegroundWindow() != s_GameWindow) return false;
    // 第两百一十六轮(玩家 m07810): 欢迎卡片上的点击归我们(它盖在屏幕中央, 底下的游戏按钮不许被按到)
    if ((g_WelcomeShow || g_WelcomeCloseRequested) &&
        g_WelcomeCardX1 > g_WelcomeCardX0 && g_WelcomeCardY1 > g_WelcomeCardY0 &&
        mx >= g_WelcomeCardX0 && mx <= g_WelcomeCardX1 &&
        my >= g_WelcomeCardY0 && my <= g_WelcomeCardY1) return true;
    // 第百五十五轮: 屏幕 UI 精灵在最上层, 先认它再认面板(面板里的点击也要让开, 见 14b/14d)
    if (SpriteUiCoversPoint(mx, my)) return true;
    if (PathUiWantsMouse(mx, my)) return true;              // 路线编辑器面板
    if (SceneUiWantsMouse(mx, my)) return true;
    if (CrossUiWantsMouse(mx, my)) return true;              // 准星面板(第百六十四轮)             // 情境面板              // 路线编辑器面板
    // 聊天卡片: 和路线编辑器同样处理 —— 卡片上的点击/滚轮归我们, 不再同时按到引擎的按钮或开火
    if (g_ChatDragging) return true;                        // 拖动期间一律不放行(光标可能已经拖到卡片外)
    if (g_ChatCardX1 > g_ChatCardX0 && g_ChatCardY1 > g_ChatCardY0 &&
        mx >= g_ChatCardX0 && mx <= g_ChatCardX1 &&
        my >= g_ChatCardY0 && my <= g_ChatCardY1) return true;
    if (!ButtonsVisible()) return false;                   // 游玩中我们的按钮不显示, 不拦
    int bx = 0, by = 0, r = 0;
    GetCircleButtonGeom(bx, by, r);                        // 圆钮
    int dx = mx - bx, dy = my - by;
    if (dx * dx + dy * dy <= r * r) return true;
    GetChatButtonGeom(bx, by, r);                          // 聊天钮
    dx = mx - bx; dy = my - by;
    if (dx * dx + dy * dy <= r * r) return true;
    if (g_PopupOpen) {
        const int popW = S(480.0f), popH = S(P2DS_POPUP_H);
        int px = 0, py = 0;
        CalcPopupPos(px, py);
        if (mx >= px - S(2.0f) && mx <= px + popW + S(2.0f) &&
            my >= py - S(2.0f) && my <= py + popH + S(2.0f)) return true;   // 设置弹窗(含它那圈边框)
        if (mx >= g_BarX - S(2.0f) && mx <= g_BarX + S(482.0f) &&
            my >= g_BarY - S(2.0f) && my <= g_BarY + S(36.0f)) return true; // 菜单栏(弹窗的标题条)
    }
    return false;
}

LRESULT CALLBACK GameWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    // 第百四十二轮: 欢迎页面. 第两百一十六轮(玩家 m07810): **鼠标点击不再关掉卡片** ——
    // 以前点别处它就消失, 玩家抱怨"入口没了"; 现在只有键盘按键还关(那是明确要它走),
    // 卡片上的语言栏/立即更新照旧生效, 其它点击被 UiSwallowsMousePoint 吞掉(不漏给底下的游戏按钮).
    if (g_WelcomeShow && GetTickCount64() >= g_WelcomeShowAt + 600 &&
        (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN)) {
        g_WelcomeShow = false;
    }
    if (g_WelcomeShow && msg == WM_LBUTTONDOWN && GetTickCount64() >= g_WelcomeShowAt + 600) {
        // 第两百一十六轮之三: 右上角 X 优先(玩家自己的关闭入口); 没命中才轮到语言栏/立即更新
        if (!WelcomeCloseClicked(g_MouseX, g_MouseY)) {
            WelcomeLangClicked(g_MouseX, g_MouseY);
            WelcomeUpdateClicked(g_MouseX, g_MouseY);
        }
    }
    // 玩家 m08787 实测: 滚轮不漏了(走的是下面那几条窗口消息), 左键还漏 ⇒ 按键走的是另一条路.
    // 原始输入(WM_INPUT)把按键/滚轮放在同一个结构的 usButtonFlags 里; 纯移动(f == 0)必须照常
    // 放行, 否则引擎的暂停菜单光标会僵住. 滚轮不在这里加 g_WheelDelta —— 窗口消息那条已经在加了,
    // 两条路都加会滚两倍.
    if (msg == WM_INPUT) {
        ++g_WndRawMsg;   // 只计数(状态页 raw msgs 用); 探测用的前三条日志已删
        bool eatRaw = false;
        RAWINPUT ri;
        UINT sz = sizeof(ri);
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, &ri, &sz,
                            sizeof(RAWINPUTHEADER)) > 0 && ri.header.dwType == RIM_TYPEMOUSE) {
            const USHORT f = ri.data.mouse.usButtonFlags;
            if (f != 0) {
                const bool over = UiCursorOverOurUi();
                const bool downBits = (f & (RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN |
                                           RI_MOUSE_MIDDLE_BUTTON_DOWN | RI_MOUSE_BUTTON_4_DOWN |
                                           RI_MOUSE_BUTTON_5_DOWN)) != 0;
                if (g_WelcomeShow && downBits && GetTickCount64() >= g_WelcomeShowAt + 600) {
                    // 第两百一十六轮: 点击只触发卡片上的按钮, 不再关卡片(见 GameWndProc 里那段说明);
                    // 之三: X 是例外 —— 玩家点了就真关
                    if (!WelcomeCloseClicked(g_MouseX, g_MouseY)) {
                        WelcomeLangClicked(g_MouseX, g_MouseY);
                        WelcomeUpdateClicked(g_MouseX, g_MouseY);
                    }
                }
                const bool upBits = (f & (RI_MOUSE_LEFT_BUTTON_UP | RI_MOUSE_RIGHT_BUTTON_UP |
                                          RI_MOUSE_MIDDLE_BUTTON_UP | RI_MOUSE_BUTTON_4_UP |
                                          RI_MOUSE_BUTTON_5_UP)) != 0;
                if (downBits && over) { s_RawSwallowUp = true; eatRaw = true; }
                else if (upBits && s_RawSwallowUp) { s_RawSwallowUp = false; eatRaw = true; }
                if (over && (f & (RI_MOUSE_WHEEL | RI_MOUSE_HWHEEL))) eatRaw = true;
            }
        }
        if (eatRaw) {
            ++g_WndRawEaten;
            DefWindowProcA(hWnd, msg, wParam, lParam);   // 系统要求处理完 WM_INPUT 后交给它清理缓冲
            return 0;
        }
    }
    if (msg == WM_CTLCOLOREDIT && g_ChatEdit &&
        reinterpret_cast<HWND>(lParam) == g_ChatEdit) {
        // 编辑框作"输入宿主"——自身渲染隐藏(文字与背景同色): 文本/光标由插件
        // 每帧镜像到 vgui 自绘(SyncChatEdit 读文本+EM_GETSEL, DrawChatOverlay
        // 绘制), 任意全屏模式(含独占全屏)下都可见(2026-08-23 用户实测:
        // 子控件渲染会被游戏画面盖住, 仅击键瞬间闪现)
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetBkMode(dc, OPAQUE);
        SetBkColor(dc, RGB(10, 12, 22));
        SetTextColor(dc, RGB(10, 12, 22));
        if (!g_ChatEditBrush) g_ChatEditBrush = CreateSolidBrush(RGB(10, 12, 22));
        return reinterpret_cast<LRESULT>(g_ChatEditBrush);
    }
    // 落在自己界面上的鼠标键/滚轮: 吃掉, 不进引擎(玩家 m08652). WM_MOUSEWHEEL 的坐标是屏幕坐标,
    // 其它是客户区坐标, 统一用 GetCursorPos + ScreenToClient 换算一次最省事.
    {
        POINT pt;
        const bool over = GetCursorPos(&pt) && ScreenToClient(hWnd, &pt) &&
                          UiSwallowsMousePoint(pt.x, pt.y);
        const int slot = UiMouseBtnSlot(msg);
        const bool isMouse = (slot >= 0 || msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL);
        bool eat = false;
        if (slot >= 0) {
            const bool down = (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN ||
                               msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN ||
                               msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDBLCLK);
            if (down && over) { s_UiSwallowDown[slot] = true; eat = true; }
            else if (!down && s_UiSwallowDown[slot]) { s_UiSwallowDown[slot] = false; eat = true; }
        } else if ((msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) && over) {
            if (msg == WM_MOUSEWHEEL) {
                g_WheelDelta += static_cast<long>(GET_WHEEL_DELTA_WPARAM(wParam));
            }
            eat = true;   // 我们的界面自己处理滚轮
        }
        if (isMouse) {
            ++g_WndMsgMouse;
            if (eat) ++g_WndMsgSwallowed;
            // 第百三十六轮第十一轮: 诊断探针已完成任务(2026-11-30 实测通过), 关掉以免刷控制台.
            // 要重新取证就把下面这行注释解开(判据: over=0 = 我们命中算错; over=1 eaten=1 仍漏 = 引擎在轮询).
            // ConsoleMsg("P2DS: input: btn msg=0x%04X client=(%d,%d) over=%d eaten=%d\n",
            //            static_cast<unsigned>(msg), pt.x, pt.y, over ? 1 : 0, eat ? 1 : 0);
        }
        // 玩家 m08988: 在我们界面上按住拖动会把引擎控制台文字选中; 玩家 m09607 实测: 把"按住期间的移动"
        // 一并吃掉之后, 点击/双击/拖动都不再漏进引擎(2026-11-30 定案). 结论: 引擎那头是**跟移动消息**
        // 才拖起来的 —— 按下被我们吃了, 它仍然会跟着后续的鼠标移动去拖. 四个键统一处理, 松手即恢复,
        // 平时移动光标完全不受影响(只有"那次按下被我们吃掉"的这段时间才吃移动).
        if (msg == WM_MOUSEMOVE &&
            (s_UiSwallowDown[0] || s_UiSwallowDown[1] || s_UiSwallowDown[2] || s_UiSwallowDown[3])) {
            ++g_WndMoveEaten;
            return 0;
        }
        if (eat) return 0;
    }
    if (msg == WM_MOUSEWHEEL) {
        g_WheelDelta += static_cast<long>(GET_WHEEL_DELTA_WPARAM(wParam));
    } else if (msg == WM_IME_STARTCOMPOSITION && g_ChatInputFocused) {
        // 标准内联合成: 合成从当前光标位置开始, 拼音将实时显示在输入框里
        // (返回 1 声明由应用绘制合成串, 输入法不再显示自带浮动窗口)
        ++g_ImeStatStartMsg;
        g_ImeComposing = true;
        g_ImeGotResult = false;
        size_t lenNow = strlen(g_ChatInput);
        if (g_ChatCursor > lenNow) g_ChatCursor = lenNow;
        g_ImeCompStart = g_ChatCursor;
        g_ImeCompLen = 0;
        return 1;
    } else if (msg == WM_IME_COMPOSITION && g_ChatInputFocused) {
        ++g_ImeStatCompMsg;
        if (g_ImmGetContext && g_ImmGetCompositionStringW && g_ImmReleaseContext) {
            void* hIMC = g_ImmGetContext(hWnd);
            if (hIMC) {
                // 提交串(GCS_RESULTSTR): 用户确定候选, 用真实字符替换合成段.
                // 同一次合成只提交一次——部分输入法 RESULTSTR 与 WM_IME_CHAR
                // 双通道送达, 后者会被 g_ImeGotResult 挡住防重复
                if ((lParam & GCS_RESULTSTR) && !g_ImeGotResult) {
                    LONG len = g_ImmGetCompositionStringW(hIMC, GCS_RESULTSTR, nullptr, 0);
                    if (len > 0) {
                        wchar_t buf[1024];
                        LONG bytes = len;
                        if (bytes > (LONG)(sizeof(buf) - 2)) bytes = (LONG)(sizeof(buf) - 2);
                        LONG got = g_ImmGetCompositionStringW(hIMC, GCS_RESULTSTR, buf, bytes);
                        if (got > 0) {
                            buf[got / sizeof(wchar_t)] = 0;
                            char utf8[2048] = {0};
                            int n = WideCharToMultiByte(CP_UTF8, 0, buf, -1,
                                                        utf8, sizeof(utf8) - 1,
                                                        nullptr, nullptr);
                            if (n > 1) {
                                ReplaceImeSegment(utf8);
                                g_ImeGotResult = true;
                                ++g_ImeStatResult;
                                // 部分提交型输入法会继续合成: 下一段从当前光标开始
                                g_ImeCompStart = g_ChatCursor;
                                g_ImeCompLen = 0;
                            }
                        }
                    }
                }
                // 合成串(GCS_COMPSTR): 实时拼音, 替换合成段显示在输入框内
                if (lParam & GCS_COMPSTR) {
                    LONG len = g_ImmGetCompositionStringW(hIMC, GCS_COMPSTR, nullptr, 0);
                    wchar_t buf[1024];
                    if (len <= 0) {
                        ReplaceImeSegment("");
                        g_ImeGotResult = false;   // 清空后继续合成, 允许下一次提交
                    } else {
                        LONG bytes = len;
                        if (bytes > (LONG)(sizeof(buf) - 2)) bytes = (LONG)(sizeof(buf) - 2);
                        LONG got = g_ImmGetCompositionStringW(hIMC, GCS_COMPSTR, buf, bytes);
                        if (got > 0) {
                            buf[got / sizeof(wchar_t)] = 0;
                            char utf8[2048] = {0};
                            int n = WideCharToMultiByte(CP_UTF8, 0, buf, -1,
                                                        utf8, sizeof(utf8) - 1,
                                                        nullptr, nullptr);
                            if (n > 1) {
                                ReplaceImeSegment(utf8);
                                g_ImeGotResult = false;   // 合成继续, 允许下一次提交
                                ++g_ImeStatCompStr;
                            }
                        }
                    }
                }
                g_ImmReleaseContext(hWnd, hIMC);
            }
        }
        return 1;   // 声明已处理: 合成串由我们的输入框渲染
    } else if (msg == WM_IME_CHAR && g_ChatInputFocused) {
        // 旧式输入法不走 GCS_RESULTSTR, 直接发 WM_IME_CHAR 提交字符.
        // 合成中: 作为提交处理(ReplaceImeSegment); 非合成: 普通追加.
        // 已收到 RESULTSTR 的现代输入法这里忽略(防双通道重复提交)
        if (wParam >= 32) {
            if (!g_ImeComposing) {
                ChatInputAppendChar(static_cast<wchar_t>(wParam));
            } else if (!g_ImeGotResult) {
                wchar_t wc = static_cast<wchar_t>(wParam);
                char utf8[8] = {0};
                int n = WideCharToMultiByte(CP_UTF8, 0, &wc, 1, utf8, sizeof(utf8) - 1,
                                            nullptr, nullptr);
                if (n > 0) {
                    ReplaceImeSegment(utf8);
                    g_ImeGotResult = true;
                    g_ImeCompStart = g_ChatCursor;
                    g_ImeCompLen = 0;
                    ++g_ImeStatCharMsg;
                }
            }
        }
        return 0;   // 吞掉, 不进游戏
    } else if (msg == WM_CHAR && g_ChatInputFocused) {
        // 非合成(含输入法英文模式): 照常按字符追加.
        // 合成期间: TSF 桥接型输入法不走 RESULTSTR, 提交字符经 WM_CHAR 送达——
        // 当作提交处理(与 WM_IME_CHAR 同款, gotResult 防重复)
        wchar_t ch = static_cast<wchar_t>(wParam);
        if (ch >= 32 && ch != 127) {
            if (!g_ImeComposing) {
                ChatInputAppendChar(ch);
            } else if (!g_ImeGotResult) {
                char utf8[8] = {0};
                int n = WideCharToMultiByte(CP_UTF8, 0, &ch, 1, utf8, sizeof(utf8) - 1,
                                            nullptr, nullptr);
                if (n > 0) {
                    ReplaceImeSegment(utf8);
                    g_ImeGotResult = true;
                    g_ImeCompStart = g_ChatCursor;
                    g_ImeCompLen = 0;
                    ++g_ImeStatCharMsg;
                }
            }
        }
    } else if (msg == WM_IME_ENDCOMPOSITION) {
        ++g_ImeStatEndMsg;
        // 合成结束(输入法在失焦/取消/提交后都会发): 无论焦点如何都清状态,
        // 防陈旧合成状态影响后续输入
        g_ImeComposing = false;
        g_ImeGotResult = false;
        g_ImeCompLen = 0;
    }

    // 打字期间屏蔽游戏键盘响应(主菜单回车不再误开设置, 游戏内菜单键不误触发;
    // 游戏移动输入走 GetAsyncKeyState 物理轮询, 由 Hooked_GetButtonBits 另行屏蔽)
    // 路线编辑器的名字框在打字时同样收键(玩家 m08652: 打到游戏里会触发绑定键)
    if (g_ChatInputFocused || PathUiWantsKeys() || SceneUiWantsKeys()) {
        if (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_CHAR ||
            msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP || msg == WM_IME_CHAR) {
            return 0;
        }
    }

    if (g_OriginalWndProc) {
        return CallWindowProcA(g_OriginalWndProc, hWnd, msg, wParam, lParam);
    }
    return DefWindowProcA(hWnd, msg, wParam, lParam);
}

// ============================================================================
// 游戏输入屏蔽(SAR 同款): hook CInput::GetButtonBits(虚表索引 2), 打字期间返回 0
// (移动/开火/跳跃等按钮位全清; 仍调用原函数保持其内部累积状态复位)
// ============================================================================
int __fastcall Hooked_GetButtonBits(void* thisptr, void* /*edx*/, bool bResetState) {
    int bits = 0;
    if (g_OriginalGetButtonBits) {
        bits = g_OriginalGetButtonBits(thisptr, bResetState);
    }
    if (g_ChatInputFocused) {
        return 0;
    }
    // 玩家 m08730 "没成 没效果": 有的输入路径不走窗口消息(引擎自己轮询), 所以光标压在我们
    // 界面上时把游戏侧的按键位也清零 —— 至少开火/跳跃/使用不会从我们的面板底下漏出去.
    if (UiCursorOverOurUi()) return 0;
    return bits;
}

// 经 IBaseClientDLL::IN_ActivateMouse(15) 函数体定位 CInput 对象并挂 GetButtonBits 钩子
void InstallInputBlock() {
    if (g_Input) return;
    void* clientDll = GetInterface("client.dll", "VClient016");
    if (!clientDll) return;
    FnINActivateMouse inActivate = VMT<FnINActivateMouse>(clientDll, 15);
    if (!inActivate) return;
    // g_Input 全局的绝对地址内嵌在 IN_ActivateMouse 函数体偏移 +2 处; 解引用得 CInput 对象
    uintptr_t addr = reinterpret_cast<uintptr_t>(inActivate) + 2;
    uintptr_t globalAddr = *reinterpret_cast<uintptr_t*>(addr);
    if (!globalAddr) return;
    void* inputObj = *reinterpret_cast<void**>(globalAddr);
    if (!inputObj) return;

    g_Input = inputObj;
    g_InputBase = reinterpret_cast<uintptr_t**>(inputObj);
    g_InputVtable = *g_InputBase;
    // 第百二十六轮: 与 IPanel / IEngineVGui 同一套进程级补丁(以前用 make_unique 堆副本,
    // DLL 被引擎卸掉而没走 Unload 时, CInput 的 vptr 就指向已释放的内存).
    uintptr_t origFn = 0;
    uintptr_t* origTable = nullptr;
    int size = 0;
    if (!P2dsVmtPatch(inputObj, 2, reinterpret_cast<uintptr_t>(&Hooked_GetButtonBits),
                      &origFn, &origTable, &size, "input system")) {
        g_Input = nullptr;
        g_InputBase = nullptr;
        g_InputVtable = nullptr;
        return;
    }
    g_OriginalGetButtonBits = reinterpret_cast<FnGetButtonBits>(origFn);
    g_InputVtable = origTable;
    RegisterVmtTarget(inputObj);
    // (2026-08-22 简洁控制台: 安装成功的打印已移除)
}

void UninstallInputBlock() {
    if (g_Input) P2dsVmtRestore(g_Input);
    g_Input = nullptr;
    g_InputBase = nullptr;
    g_InputVtable = nullptr;
    g_OriginalGetButtonBits = nullptr;
}

// 玩家 m08868 实测: 窗口消息与原始输入两条都拦了, 左键照样能按到暂停菜单 ⇒ VGUI 不是从消息里
// 拿按键状态的, 它问输入系统要(IInputSystem::IsButtonDown). 那就在那一层回答"没按": 光标压在
// 我们自己的界面上时, 鼠标键一律报未按下. 我们自己不用这个接口(走 GetAsyncKeyState), 不受影响.
// 只拦鼠标码(MOUSE_LEFT=106 .. MOUSE_WHEEL_DOWN=112, 见 ButtonCode.h), 键盘照常.
// 第百三十三轮第七轮: 这个钩子可能在输入线程里被调用 —— 里面绝不能打日志(ConsoleMsg 进引擎控制台,
// 从非主线程调是第三个崩溃嫌疑), 也绝不能回调引擎. 现在只剩"计数器 + Win32 光标 + 几个整数".
// 鼠标码从 107 起: 探针实测 ButtonCodeToString(106) = "SCROLLLOCKTOGGLE" ⇒ 这个 build 的键表比
// SDK 头文件多一项, 鼠标是 107(MOUSE_LEFT) .. 113(MOUSE_WHEEL_DOWN).
bool __fastcall Hooked_IsButtonDown(void* self, void* /*edx*/, int code) {
    if (code >= 107 && code <= 113 && UiCursorOverOurUi()) {
        ++g_IsDownBlocked;
        return false;
    }
    return IsButtonDownOrig ? IsButtonDownOrig(self, code) : false;
}

// 第百三十三轮第七轮: 分清"打补丁就崩"还是"补丁被调用才崩" —— 打上再立刻还原, 只暴露几十微秒.
bool InputPatchSelfTest(int* outSize) {
    if (!g_InputSystem) return false;
    uintptr_t origFn = 0;
    uintptr_t* origTable = nullptr;
    int size = 0;
    DWORD thrown = 0;
    bool ok = false;
    // 第百三十五轮: 补丁机制本身也可能抛(遍历/拷贝踩到不可读页), 包住它, 让崩溃变成一行日志.
    __try {
        ok = P2dsVmtPatch(g_InputSystem, IDX_ISBUTTONDOWN, reinterpret_cast<uintptr_t>(&Hooked_IsButtonDown),
                          &origFn, &origTable, &size, "input self test");
    } __except (thrown = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    if (thrown) {
        ConsoleMsg("P2DS: input: the vtable patch itself threw 0x%08lX - this build will not take the patch\n",
                   static_cast<unsigned long>(thrown));
        return false;
    }
    if (!ok) return false;
    P2dsVmtRestore(g_InputSystem);
    if (outSize) *outSize = size;
    return true;
}

// 第百三十五轮: 原来这里有个 InputSlotLooksRight() —— 靠"调 slot 13 看返回值"来验明正身.
// **它被删掉了**(2026-11-30, 玩家 m09441 实测: p2ds_input_isdown probe 直接崩). 那次 probe 里唯一
// 与旧版不同的就是拿 107..113 去问 slot 13 ⇒ 这个槽位在收到它不认识的码位时会走到不可收拾的地方,
// SEH 都兜不住(不是普通 AV, 是栈/堆被写坏). 结论: **不再拿猜测的码位去调它**.
// 同一次实测还证明: p2ds_input_isdown patch self test = ok, vtable length = 66 ⇒ 复制表 + 换 vptr +
// 还原这条路是好的, 问题只在"槽位 13 到底是不是 IsButtonDown".

bool InstallInputButtonBlock(bool force) {
    if (!g_InputSystem || IsButtonDownOrig) return false;
    // 2026-11-30 实测(玩家 m09441/m09559): 装上后引擎一调用, 进程立刻没了 ⇒ 这个槽位不能碰.
    // 保留 force 只为"以后有人验明槽位后能复现", 默认一条路都不给.
    if (!force) {
        ConsoleMsg("P2DS: input: not installing - slot %d is proven unsafe on this build: it crashed the process as soon as the engine called it (2026-11-30). The vtable copy itself is fine; the function at that slot is not what we think it is. Only p2ds_input_isdown 1 force overrides this.\n", IDX_ISBUTTONDOWN);
        return false;
    }

    uintptr_t origFn = 0;
    uintptr_t* origTable = nullptr;
    int size = 0;
    DWORD thrown = 0;
    bool ok = false;
    __try {
        ok = P2dsVmtPatch(g_InputSystem, IDX_ISBUTTONDOWN,
                          reinterpret_cast<uintptr_t>(&Hooked_IsButtonDown),
                          &origFn, &origTable, &size, "input button state");
    } __except (thrown = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    if (thrown) {
        ConsoleMsg("P2DS: input: installing the IsButtonDown patch threw 0x%08lX - nothing was changed\n",
                   static_cast<unsigned long>(thrown));
        return false;
    }
    if (!ok) {
        ConsoleMsg("P2DS: input: the input system vtable would not take the patch at slot %d\n", IDX_ISBUTTONDOWN);
        return false;
    }
    ConsoleMsg("P2DS: input: input system vtable length = %d entries\n", size);
    IsButtonDownOrig = reinterpret_cast<FnIsButtonDown>(origFn);
    RegisterVmtTarget(g_InputSystem);
    ConsoleMsg("P2DS: input: IInputSystem::IsButtonDown slot %d patched - mouse buttons are answered as"
               " not pressed while the cursor is over our own panels\n", IDX_ISBUTTONDOWN);
    return true;
}

void UninstallInputButtonBlock() {
    if (g_InputSystem && IsButtonDownOrig) P2dsVmtRestore(g_InputSystem);
    IsButtonDownOrig = nullptr;
}

void InstallMouseHook() {
    if (!s_GameWindow) {
        ConsoleMsg("P2DS: input: game window not found (FindWindowA(\"Valve001\") returned null) -"
                   " nothing can be swallowed, tell the developer\n");
        return;
    }
    if (g_OriginalWndProc) return;
    g_OriginalWndProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrA(s_GameWindow, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(&GameWndProc)));
}

// 引擎(或 SDL)在切分辨率/全屏时可能把窗口过程换回自己的, 那样我们就再也收不到消息了.
// 每 2 秒对一次账, 被换掉就重新包一层(玩家 m08730 之后加的, 也是下一次取证的依据).
void EnsureMouseHook() {
    if (!s_GameWindow) return;
    const LONG_PTR cur = GetWindowLongPtrA(s_GameWindow, GWLP_WNDPROC);
    if (cur == reinterpret_cast<LONG_PTR>(&GameWndProc)) return;
    if (cur == reinterpret_cast<LONG_PTR>(g_OriginalWndProc)) {
        // 有人把我们的层摘了, 但原过程还在: 重新包一层
        ++g_WndRewrap;
        const LONG_PTR again = SetWindowLongPtrA(s_GameWindow, GWLP_WNDPROC,
                                                 reinterpret_cast<LONG_PTR>(&GameWndProc));
        ConsoleMsg("P2DS: input: the window proc had been put back to 0x%X - re-wrapped it (%u time(s))%s\n",
                   static_cast<unsigned>(cur), g_WndRewrap,
                   (again == 0) ? " [SetWindowLongPtr failed]" : "");
        return;
    }
    // 连原过程都变了: 把当前过程当成新的原过程再包一层(最坏情况也不会丢消息)
    ++g_WndRewrap;
    g_OriginalWndProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(
        s_GameWindow, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&GameWndProc)));
    ConsoleMsg("P2DS: input: unknown window proc 0x%X seen - re-wrapped on top of it (%u time(s))\n",
               static_cast<unsigned>(cur), g_WndRewrap);
}

void UninstallMouseHook() {
    if (g_OriginalWndProc && s_GameWindow) {
        SetWindowLongPtrA(s_GameWindow, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(g_OriginalWndProc));
        g_OriginalWndProc = nullptr;
    }
}

