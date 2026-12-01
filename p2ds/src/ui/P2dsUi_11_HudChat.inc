
// ============================================================================
// 聊天面板(CHudChat) -- 让 DeepSeek 以"角色"身份发言, 而不是玩家自己的 say.
// 取法与 SAR 相同(Portal 2 9568 实测):
//   +leaderboard 命令的回调函数就是 cc_leaderboard_enable, 其函数体偏移
//   125/135 处分别是到 CHud::GetHud / CHud::FindElement 的 rel32 调用;
//   拿到 CHudChat 对象后, ChatPrintf 在虚表索引 22.
// ============================================================================
bool InitHudChat(void* cvar) {
    g_HudChat = nullptr;
    ChatPrintf = nullptr;
    if (!cvar) return false;
    auto find = VMT<FnFindCommandBase>(cvar, 13);
    void* leaderboard = find ? find(cvar, "+leaderboard") : nullptr;
    if (!leaderboard) return false;

    uintptr_t cb = reinterpret_cast<uintptr_t>(
        reinterpret_cast<ConCommand*>(leaderboard)->m_fnCommandCallback);
    if (!cb) return false;

    // rel32 解析: 目标 = 指令地址 + rel + 4
    auto ResolveRel = [](uintptr_t src) -> uintptr_t {
        int rel = *reinterpret_cast<int*>(src);
        return src + rel + 4;
    };
    // 校验解析出的地址落在可执行内存里(防游戏版本漂移导致乱调)
    auto LooksLikeCode = [](uintptr_t addr) -> bool {
        MEMORY_BASIC_INFORMATION mbi = {0};
        if (!VirtualQuery(reinterpret_cast<const void*>(addr), &mbi, sizeof(mbi))) return false;
        return (mbi.State == MEM_COMMIT) &&
               (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                               PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
    };

    uintptr_t getHudAddr = ResolveRel(cb + OFF_CCLB_GET_HUD);
    uintptr_t findElementAddr = ResolveRel(cb + OFF_CCLB_FIND_ELEMENT);
    if (!LooksLikeCode(getHudAddr) || !LooksLikeCode(findElementAddr)) return false;

    FnGetHud GetHud = reinterpret_cast<FnGetHud>(getHudAddr);
    FnFindElement FindElement = reinterpret_cast<FnFindElement>(findElementAddr);
    void* hud = GetHud(-1);
    if (!hud) return false;
    g_HudChat = FindElement(hud, "CHudChat");
    if (!g_HudChat) return false;
    ChatPrintf = VMT<FnChatPrintf>(g_HudChat, IDX_CHATPRINTF);
    return ChatPrintf != nullptr;
}

// ============================================================================
// 以"DeepSeek 角色"在游戏聊天里发言.
// 首选(版本无关): IEngineServer::UserMessageBegin 发 SayText 用户消息,
//   entindex=0(控制台/无名发言) + 角色名橙色 \x06(正文 \x01 复位白);
// 次选: CHudChat::ChatPrintf(9568 版可用, 新版字节偏移漂移会失败);
// 兜底: 只打印控制台.
// ============================================================================

// Portal 2 的 bf_write(旧版布局, 与 P2:MM bitbuf.h 一致): 这里只用字节对齐写入
struct BFWrite {
    unsigned char* m_pData;             // 0
    int            m_nDataBytes;        // 4
    int            m_nDataBits;         // 8
    int            m_iCurBit;           // 12
    bool           m_bOverflow;         // 16
    bool           m_bAssertOnOverflow; // 17
    const char*    m_pDebugName;        // 20
};

// IRecipientFilter 最小实现(虚函数顺序与引擎一致, 见 P2:MM irecipientfilter.h):
// 引擎接口的虚析构占槽 0, 实现类必须同样把虚析构放第一位, 否则后续虚函数整体错位——
// 引擎会把 GetRecipientCount 读成 IsInitMessage(返回 1), 消息被视为"初始消息"只发给
// 正在连接的玩家, 已连接的玩家收不到, 表现为"发出去了但什么都不显示"(2026-08-19 定位).
class RecipientFilter {
public:
    virtual ~RecipientFilter() {}
    RecipientFilter() {
        memset(recipients, 0, sizeof(recipients));
        recipient_count = 0;
    }
    virtual bool IsReliable() const { return true; }    // 可靠发送(与游戏自身 say 一致)
    virtual bool IsInitMessage() const { return false; }
    virtual int  GetRecipientCount() const { return recipient_count; }
    virtual int  GetRecipientIndex(int slot) const {
        return ((slot < 0) || (slot >= recipient_count)) ? -1 : recipients[slot];
    }
    void AddPlayer(int playerIndex) {
        if (recipient_count >= 256) return;
        recipients[recipient_count++] = playerIndex;
    }
private:
    int recipients[256];
    int recipient_count;
};

// 与 Portal 2 bf_write::WriteUBitLong 同语义(旧版布局, 位级写入, 任意位偏移均正确;
// 本插件只写字节, 不会跨 dword, 但仍按完整位逻辑实现)
void BFWriteUBitLong(BFWrite* b, unsigned int data, int numbits) {
    if ((b->m_iCurBit + numbits) > b->m_nDataBits) {
        b->m_iCurBit = b->m_nDataBits;
        b->m_bOverflow = true;
        return;
    }
    int offset = b->m_iCurBit & 31;
    unsigned int mask = (numbits >= 32) ? 0xFFFFFFFFu : ((1u << numbits) - 1u);
    unsigned int* pDWord = reinterpret_cast<unsigned int*>(
        b->m_pData + ((b->m_iCurBit >> 5) * 4));
    unsigned int dword;
    memcpy(&dword, pDWord, 4);                    // LoadLittleDWord
    dword &= ~(mask << offset);
    dword |= (data & mask) << offset;
    memcpy(pDWord, &dword, 4);                    // StoreLittleDWord
    b->m_iCurBit += numbits;
}

void BFWriteByte(BFWrite* b, unsigned char v) {
    BFWriteUBitLong(b, v, 8);
}

void BFWriteString(BFWrite* b, const char* s) {
    if (!s) {
        BFWriteByte(b, 0);
        return;
    }
    do {
        BFWriteByte(b, static_cast<unsigned char>(*s));
    } while (*s++ != 0);
}

// ============================================================================
// DeepSeek 对话浮层(自绘聊天卡片) -- 替代游戏聊天的首选输出:
// 颜色任意(深蓝主题)、支持中文、不受 Steam 过滤/长度限制; 最后一条消息后渐隐.
// 中文关键结论(2026-08-19 实测): Portal 2 的 DrawColoredText("%s") 内部按 UTF-8 解码
// (不是系统代码页!), 直接传原始 UTF-8 字节即可正确显示中文; 之前的 GBK 转换才是乱码根源.
// ============================================================================

// 文本直传(UTF-8 原样): 引擎内部按 UTF-8 解码, 勿做代码页转换
void CopyText(const char* src, char* dst, size_t cap) {
    snprintf(dst, cap, "%s", src ? src : "");
}

// UTF-8 字符占用的字节数(换行切割不劈开多字节字符)
int Utf8CharBytes(unsigned char lead) {
    if (lead < 0x80) return 1;
    if ((lead & 0xE0) == 0xC0) return 2;
    if ((lead & 0xF0) == 0xE0) return 3;
    if ((lead & 0xF8) == 0xF0) return 4;
    return 1;   // 非法字节按单字节处理
}

// 估算单字符宽: CJK 按一字高, ASCII 按字符类别查表(比例字体近似, 单位 = 字高千分比).
// 老版 ASCII 统一 tall*5/9 在比例字体下逐字符累积误差 -> 光标随输入变多越偏越远;
// 查表后误差降到 1 像素级, 折行/光标/点击定位共用同一估算, 自洽.
// 注意: 估算只是兜底——2026-08-22 起优先用引擎真实度量 CharWRealF(下方), 见其注释.
int CharW(const char* p, int tall) {
    unsigned char c = static_cast<unsigned char>(*p);
    if (c >= 0x80) return tall * 95 / 100;                 // 全角/CJK 近似 0.95em
    if (c == 'i' || c == 'l' || c == 'I' || c == 'j' || c == '!' || c == ':' ||
        c == ';' || c == '.' || c == ',' || c == '\'' || c == '|' || c == '`' ||
        c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}') {
        return tall * 32 / 100;
    }
    if (c == 'm' || c == 'w' || c == 'M' || c == 'W' || c == '@' || c == '#' ||
        c == '%' || c == '&') {
        return tall * 85 / 100;
    }
    if (c == ' ') return tall * 32 / 100;
    return tall * 52 / 100;                                // 其余 ASCII 0.52em
}

// UTF-8 解码 p 处的字符为码点(非法字节/越界返回 0)
unsigned int DecodeUtf8At(const char* p) {
    unsigned char c = static_cast<unsigned char>(*p);
    if (c < 0x80) return c;
    int adv = Utf8CharBytes(c);
    auto cont = [&](int k) {
        return k < adv && ((unsigned char)p[k] & 0xC0) == 0x80;
    };
    if (c >= 0xC0 && c < 0xE0 && adv == 2 && cont(1))
        return ((c & 0x1F) << 6) | ((unsigned char)p[1] & 0x3F);
    if (c >= 0xE0 && c < 0xF0 && adv == 3 && cont(1) && cont(2))
        return ((c & 0x0F) << 12) | (((unsigned char)p[1] & 0x3F) << 6) |
               ((unsigned char)p[2] & 0x3F);
    if (c >= 0xF0 && adv == 4 && cont(1) && cont(2) && cont(3))
        return ((c & 0x07) << 18) | (((unsigned char)p[1] & 0x3F) << 12) |
               (((unsigned char)p[2] & 0x3F) << 6) | ((unsigned char)p[3] & 0x3F);
    return 0;
}

// 引擎真实字符宽度(2026-08-22 修复光标漂移): 用 ISurface::GetKernedCharWidth
// (虚表 147, SAR 9568 实测) 取真实字形宽度, 含与前后字符的字距微调——这正是
// DrawColoredText 渲染时使用的度量, 浮点累积后取整, 光标/折行/点击定位与渲染
// 完全一致(旧估算查表与真实字形不符, 逐字符累积偏移, 写得越多越明显).
// s = 字符串起点(取前一字距用), p = 当前字符. 返回 0 表示不可用, 调用方回退 CharW.
float CharWRealF(const char* s, const char* p) {
    if (!GetKernedCharWidthFn || !g_ChatFont || !g_Surface) return 0.0f;
    unsigned int cp = DecodeUtf8At(p);
    if (cp == 0 || cp > 0xFFFF) return 0.0f;   // 非法/代理对(emoji)走估算兜底
    // 前一字符: 从 p 往回跳过连续字节(0x80-0xBF)到前一个首字节
    const char* q = p;
    while (q > s && ((unsigned char)q[-1] & 0xC0) == 0x80) --q;
    unsigned int prevCp = (q > s) ? DecodeUtf8At(q - 1) : 0;
    // 下一字符
    const char* n = p + Utf8CharBytes((unsigned char)*p);
    unsigned int nextCp = (*n) ? DecodeUtf8At(n) : 0;
    float wide = 0, abcA = 0, abcC = 0;
    GetKernedCharWidthFn(g_Surface, g_ChatFont, (wchar_t)cp,
                         (wchar_t)prevCp, (wchar_t)nextCp, wide, abcA, abcC);
    return (wide > 0) ? wide : 0.0f;
}

// ============================================================================
// 设置页控件自适应宽度(v0.5.0, 2026-11-14 玩家要求)
// ----------------------------------------------------------------------------
// 说话热键那一栏的黑色文本框原本固定 180px: 短文字(鼠标中键 = "MOUSE3")留一大片
// 空白, 长文字("Press a key... (ESC = cancel)")直接溢出到框外. 现在按文字实时收放.
// 宽度用引擎真实字形度量(ISurface::GetKernedCharWidth, 与 DrawColoredText 渲染
// 同一套度量), 与画出来的宽度一致; 度量不可用时退回 CharW 估算(浮层光标同款兜底).
// ============================================================================
