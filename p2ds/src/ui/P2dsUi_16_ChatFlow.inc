// ============================================================================
// 旧路: 经游戏聊天系统输出(SayText2 用户消息 / CHudChat / 控制台)。
// 保留但默认不用(P2DS_USE_GAME_CHAT=false): 1) Steam 过滤剥色码(白字)
// 2) 中文被 ANSI 截断 3) 长度/排版受限。置 true 可切回.
// ============================================================================
const bool P2DS_USE_GAME_CHAT = false;

void SayChatViaGame(const char* text) {
    char clean[220];
    size_t j = 0;
    for (size_t i = 0; text[i] && j + 1 < sizeof(clean); ++i) {
        char ch = text[i];
        if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
        if (ch < 32) continue;
        clean[j++] = ch;
    }
    clean[j] = 0;

    // 首选: SayText2 用户消息(收件人 = 本地玩家).
    // 用 SayText2 而不是 SayText: SayText 路径客户端会过 Steam 文本过滤(UTIL_GetFilteredChatText),
    // 色码被剥掉显示白色(2026-08-19 实测); SM 插件在 OB 游戏里彩色聊天都走 SayText2.
    // 格式(与 SAR 对 Portal 2 双处理器的"签名兼容"结论一致): byte entindex, string 文本, byte bChat.
    if (g_EngineServer && g_EngineClient && UserMessageBegin && MessageEnd && GetLocalPlayerFn) {
        int localPlayer = GetLocalPlayerFn(g_EngineClient);
        ConsoleMsg("P2DS: say-umb try: local=%d\n", localPlayer);
        if (localPlayer > 0) {
            RecipientFilter filter;
            filter.AddPlayer(localPlayer);
            char body[240];
            // 色码说明: Portal 2 聊天色板(实测)只有 \x03 玩家名白 / \x04 绿 / \x05 浅绿 / \x06 橙,
            // 没有蓝色(0x07 及以上不生效, 落回默认白)。这里角色名用橙色 \x06, 回复正文用 \x01 复位白色.
            // 注意: \x 会吞掉后面的十六进制字符("D" 是十六进制数字), 必须拆成相邻字符串字面量.
            snprintf(body, sizeof(body), "\x06" "DeepSeek: " "\x01" "%s", clean);
            BFWrite* msg = reinterpret_cast<BFWrite*>(
                UserMessageBegin(g_EngineServer, &filter, 3, "SayText2"));
            ConsoleMsg("P2DS: say-umb SayText2 -> %p\n", msg);
            if (msg) {
                BFWriteByte(msg, 0);        // entindex 0 = 控制台/无名发言
                BFWriteString(msg, body);
                BFWriteByte(msg, 1);        // bChat
                MessageEnd(g_EngineServer);
                ConsoleMsg("P2DS: say sent via SayText2\n");
                return;
            }
        }
    }

    // 次选: CHudChat::ChatPrintf(旧版本兼容)
    if (ChatPrintf && g_HudChat) {
        // 注意: \x 会吞掉后面的十六进制字符("D" 是十六进制数字), 拆成相邻字符串字面量
        ChatPrintf(g_HudChat, 0, 0, "\x06" "DeepSeek: " "\x01" "%s", clean);
        ConsoleMsg("P2DS: say via CHudChat\n");
        return;
    }

    // 兜底: 拿不到聊天通道, 只打印控制台(绝不回退到玩家自己的 say)
    ConsoleMsg("P2DS: [DeepSeek] %s\n", text);
}

// ---- 语音朗读(v0.4.0, 2026-11-14) ----
// 从回复里抽出"值得读出来"的纯文本:
//   1) 丢掉插件协议行(<<A:...>> / <<C:...>> / <<SEE:...>> / <<R:/<<RL:/<<W:...>>),
//      读出来只是噪音; autoplay 的回复几乎全是动作行 => 自然什么都不读.
//   2) 丢掉 markdown 结构行(标题/表格/代码围栏/分隔线)与空行, 其余行压成空格连读.
//      (行内 markdown 交给服务端 filter_markdown=true 处理, 这里不重复解析)
//   3) 按官方计费口径截断: UTF-8 ASCII 记 1, 多字节字符记 2(官方"汉字算 2 字符"),
//      上限 g_TtsMaxChars(cvar p2ds_tts_max_chars, 默认 300 => 单次约 0.045 元).
//   4) 行首项目符号与行内 markdown 装饰(** / __ / 反引号)剥掉: 念出来是噪音, 而且照抄计费.
// 返回 false = 没有可读内容(不发起请求, 不花钱).
// keptLines / totalLines: 诊断用(被过滤掉多少行), 可为 nullptr
bool BuildTtsText(const char* reply, char* out, size_t cap,
                  int* keptLines = nullptr, int* totalLines = nullptr) {
    if (keptLines) *keptLines = 0;
    if (totalLines) *totalLines = 0;
    if (!reply || !out || cap < 2) return false;
    out[0] = 0;
    size_t o = 0;
    int units = 0;
    int kept = 0;
    int lines = 0;
    bool any = false;
    bool inSources = false;   // 进入 [来源] 块后整块不念(标题+链接念出来毫无意义)
    const char* p = reply;
    while (*p && o + 2 < cap && units < g_TtsMaxChars) {
        const char* lineEnd = p;
        while (*lineEnd && *lineEnd != '\n') ++lineEnd;
        const char* s = p;
        while (s < lineEnd && (*s == ' ' || *s == '\t' || *s == '\r')) ++s;
        bool skip = false;
        if (inSources) {
            skip = true;                                          // 联网搜索的来源清单整块跳过
        } else if (s >= lineEnd) {
            skip = true;                                          // 空行
        } else if (s[0] == '<' && s + 1 < lineEnd && s[1] == '<') {
            skip = true;                                          // <<A:>> 等协议行
        } else if (s[0] == '#' || s[0] == '|' || s[0] == '`') {
            skip = true;                                          // 标题/表格/代码围栏
        } else if (s[0] == '-' && s + 2 < lineEnd && s[1] == '-' && s[2] == '-') {
            skip = true;                                          // 水平分隔线
        } else if (s[0] == '[' && s + 8 <= lineEnd &&
                   strncmp(s, "[来源]", 8) == 0) {
            inSources = true;                                     // 来源块起始行 + 其后的清单
            skip = true;
        } else {
            for (const char* q = s; q + 2 < lineEnd; ++q) {        // 含 :// 的裸链接不念
                if (q[0] == ':' && q[1] == '/' && q[2] == '/') {
                    skip = true;
                    break;
                }
            }
        }
        ++lines;
        if (!skip) {
            ++kept;
            if (any && o + 1 < cap) {
                out[o++] = ' ';
            }
            // 行首项目符号(* / - / + 后跟空格, 以及 1. / 1) / 1、编号)剥掉: 念出来只是噪音
            if (s + 1 < lineEnd && (s[0] == '*' || s[0] == '-' || s[0] == '+') &&
                (s[1] == ' ' || s[1] == '\t')) {
                ++s;
                while (s < lineEnd && (s[0] == ' ' || s[0] == '\t')) ++s;
            } else if (s + 1 < lineEnd && s[0] >= '0' && s[0] <= '9') {
                const char* t = s;
                while (t < lineEnd && *t >= '0' && *t <= '9' && (t - s) < 2) ++t;
                if (t < lineEnd && (*t == '.' || *t == ')')) {
                    ++t;
                    if (t < lineEnd && *t == ' ') ++t;
                    s = t;
                } else if (t + 2 < lineEnd &&
                           static_cast<unsigned char>(t[0]) == 0xE3 &&
                           static_cast<unsigned char>(t[1]) == 0x80 &&
                           static_cast<unsigned char>(t[2]) == 0x81) {   // 全角顿号, 3 字节
                    t += 3;
                    if (t < lineEnd && *t == ' ') ++t;
                    s = t;
                }
            }
            for (const char* q = s;
                 q < lineEnd && o + 1 < cap && units < g_TtsMaxChars; ++q) {
                if (*q == '\r') continue;
                // 行内 markdown 装饰(**粗体** / __下划线__ / 反引号代码)不念, 也不计费
                if (q + 1 < lineEnd && q[0] == '*' && q[1] == '*') { ++q; continue; }
                if (q + 1 < lineEnd && q[0] == '_' && q[1] == '_') { ++q; continue; }
                if (q[0] == 0x60) continue;   // 反引号
                out[o++] = *q;
                if ((static_cast<unsigned char>(*q) & 0xC0) != 0x80) {
                    units += (static_cast<unsigned char>(*q) < 0x80) ? 1 : 2;
                }
            }
            any = true;
        }
        p = (*lineEnd == '\n') ? lineEnd + 1 : lineEnd;
    }
    out[o] = 0;
    if (keptLines) *keptLines = kept;
    if (totalLines) *totalLines = lines;
    return any && o > 0;
}

// 计费字符数(官方口径): ASCII 记 1, 多字节字符记 2 —— 用来核对账单
int CountTtsUnits(const char* s) {
    int units = 0;
    for (const char* p = s; p && *p; ++p) {
        if ((static_cast<unsigned char>(*p) & 0xC0) != 0x80) {
            units += (static_cast<unsigned char>(*p) < 0x80) ? 1 : 2;
        }
    }
    return units;
}

// 语音朗读入口: 开关关闭 / 无密钥 / 无可读内容 时什么都不做
void SpeakReply(const char* reply) {
    if (!g_Tts || !reply || !reply[0] || !g_Key[0]) {
        return;
    }
    const size_t cap = static_cast<size_t>(g_TtsMaxChars) * 4 + 8;
    char* buf = static_cast<char*>(malloc(cap));
    if (!buf) return;
    int keptLines = 0;
    int totalLines = 0;
    const bool ok = BuildTtsText(reply, buf, cap, &keptLines, &totalLines);
    // 诊断(2026-11-14): 回复原文 -> 送进 TTS 的正文.
    // 两者差很远 = 被 <<A:>> 协议行 / markdown 结构行过滤掉了;
    // 两者都短 = AI 这条回复本来就没说几句话(朗读没问题, 是内容少).
    const int units = ok ? CountTtsUnits(buf) : 0;
    static int s_TotalUnits = 0;   // 本进程累计计费字符(重启归零), 用来核对官方账单
    s_TotalUnits += units;
    ConsoleMsg("P2DS: tts text: reply %u bytes / %d lines -> spoken %u bytes / %d lines, %d charge units\n",
               static_cast<unsigned>(strlen(reply)), totalLines,
               static_cast<unsigned>(ok ? strlen(buf) : 0), keptLines, units);
    // 官方计费口径: 3 元/万计费字符(限时 5 折 1.5 元/万), 汉字算 2 字符
    ConsoleMsg("P2DS: tts total: %d charge units since launch (about %.3f yuan at 1.5/10k)\n",
               s_TotalUnits, static_cast<double>(s_TotalUnits) * 1.5 / 10000.0);
    if (ok) {
        p2dsvoice::Speak(g_Key, buf, g_TtsVolume, g_TtsVoice);
    }
    free(buf);
}

// DeepSeek 回复出口: 默认走自绘浮层; P2DS_USE_GAME_CHAT=true 时切回游戏聊天旧路
// 显示前丢掉"标记行"(v0.6.0, 2026-11-14): 模型偶尔把标记写坏(实测 <</C:changelevel
// bgmap>>), FileAgent 认不出就不会执行, 但原文会照原样显示给玩家 —— 玩家以为图切了,
// 其实什么都没发生. 规则: 整行(允许前导空格)以 < 开头且行内出现 >> 的, 视为标记行不显示
// (控制台那边 FileAgent 已打 WARNING). 返回值 = 丢掉的函数行数.
int StripMarkerLinesForDisplay(char* out, size_t cap, const char* in) {
    if (!out || cap == 0) return 0;
    out[0] = 0;
    if (!in) return 0;
    size_t w = 0;
    int dropped = 0;
    const char* p = in;
    while (*p) {
        const char* e = p;
        while (*e && *e != 0x0a) ++e;
        const size_t len = static_cast<size_t>(e - p);
        const char* s = p;
        while (s < e && (*s == 0x20 || *s == 0x09)) ++s;
        bool markerLine = false;
        if (s < e && *s == 0x3c) {
            for (const char* q = s; q + 1 < e; ++q) {
                if (q[0] == 0x3e && q[1] == 0x3e) { markerLine = true; break; }
            }
        }
        if (markerLine) {
            ++dropped;
        } else if (w + len + 2 < cap) {
            memcpy(out + w, p, len);
            w += len;
            out[w++] = 0x0a;
            out[w] = 0;
        }
        p = (*e) ? e + 1 : e;
    }
    while (w > 0 && (out[w - 1] == 0x0a || out[w - 1] == 0x20)) out[--w] = 0;
    if (dropped) {
        ConsoleMsg("P2DS: display: dropped %d marker line(s) from the reply\n", dropped);
    }
    return dropped;
}

void SayChat(const char* text) {
    // v0.6.0: 显示前过滤写坏的标记行(见 StripMarkerLinesForDisplay); 缓冲按长度分配,
    // 回复最长 24 KB, 不上栈
    char* clean = nullptr;
    if (text) {
        const size_t need = strlen(text) * 2 + 32;
        clean = static_cast<char*>(malloc(need));
        if (clean && StripMarkerLinesForDisplay(clean, need, text) > 0) {
            text = clean;
        }
    }
    SpeakReply(text);   // 语音朗读(开关默认关, 关着直接返回)
    if (P2DS_USE_GAME_CHAT) {
        SayChatViaGame(text);
        free(clean);
        return;
    }
    AddChatLine(false, text);
    // 第两百一十七轮: 这一轮是被输出上限截断的(finish_reason=length) —— 在卡片上补一行,
    // 否则玩家看到的只是"话说一半没了", 并不知道可以让它接着说.
    if (p2dsnet::TakeChatReplyTruncated()) {
        AddChatLine(false, Tr("[reply cut off at the max output tokens - say \"continue\" to let it finish]"));
    }
    free(clean);
}

// UTF-8 安全前缀长度: 返回 <= maxBytes 且不劈开多字节字符的长度.
// 为什么必须: 请求体里出现半个 UTF-8 字符, 服务端直接 400, 整轮自动游玩就断了.
size_t Utf8SafePrefix(const char* s, size_t maxBytes) {
    const size_t n = strlen(s);
    if (n <= maxBytes) return n;
    size_t k = maxBytes;
    while (k > 0 && (static_cast<unsigned char>(s[k]) & 0xC0) == 0x80) --k;
    return k;
}

// 砍掉尾部不完整的 UTF-8 字符(snprintf 按字节截断时会在字符中间断掉)
void TrimUtf8Tail(char* s) {
    size_t n = strlen(s);
    while (n > 0) {
        const unsigned char c = static_cast<unsigned char>(s[n - 1]);
        if (c < 0x80) return;
        size_t back = 1;
        while (back < n && (static_cast<unsigned char>(s[n - back]) & 0xC0) == 0x80) ++back;
        const unsigned char lead = static_cast<unsigned char>(s[n - back]);
        const int need = ((lead & 0xE0) == 0xC0) ? 2 : (((lead & 0xF0) == 0xE0) ? 3
                        : (((lead & 0xF8) == 0xF0) ? 4 : 1));
        if (static_cast<size_t>(need) == back) return;   // 完整字符, 收工
        s[n - back] = 0;                                 // 不完整: 丢掉这个残缺字符
        n = n - back;
    }
}

// 笔记轮(第百八十九轮)的提问: 把「旧笔记 + 马上要丢掉的那批轮次」交给模型压成新笔记.
// 每条只取 user 400 / 回复 300 字节(按 UTF-8 边界), 12 条约 9 KB, 仍在单轮 40960 预算内.
// 返回堆缓冲(调用方 free), 内存不足返回 nullptr.
char* BuildNotesAsk() {
    const char* oldNotes = p2dshist::Notes();
    const int total = p2dshist::TurnCount();
    const int dropBatch = p2dshist::DropBatch();
    // 第两百零六轮(玩家 m05907「跨关卡之后强制进行对话压缩 并且把所有信息都进行压缩」):
    // 换关压缩整窗 —— 上一关的路线/机关/坐标在新关卡一步都用不上, 留着只会让模型往回走.
    const bool levelSwitch = g_NotesLevelChange;
    const int take = levelSwitch ? total : ((total < dropBatch) ? total : dropBatch);
    g_NotesCovered = take;   // PollChat 存笔记时按它丢窗口(0 = 用 DropBatch, 见 CompleteTurnAsNotes)
    // 第两百零五轮之四(玩家 m05793「这个压缩只改autoplay的 原版会话不变」): 两套口径.
    // autoplay = 合并 + 只留重点(硬上限 700 字, 缓冲 24 KB); 普通会话 = 原来的七项(1200 字, 48 KB).
    const bool terse = g_AutoPlay && !levelSwitch;   // 换关那套自己更短, 不走 terse
    // 容量按丢批算: 普通 32 轮 x (400 B 提问 + 300 B 回复 + 约 60 B 头) 约 24 KB
    // + 指令头 + 保留图清单(2 KB) + 旧笔记(2 KB) ⇒ 48 KB; autoplay 12 轮约 9 KB ⇒ 24 KB.
    const size_t cap = terse ? 24576 : 49152;
    char* out = static_cast<char*>(malloc(cap));
    if (!out) return nullptr;

    // 保留的旧截图清单(编号给模型用来写 DROPKEEP). 8 条 x 约 170 字节, 留足 2048.
    char keepList[2048];
    size_t kw = 0;
    keepList[0] = 0;
    const int keepTotal = p2dshist::KeepCount();
    for (int i = 0; i < keepTotal && kw + 256 < sizeof(keepList); ++i) {
        const int kn = snprintf(keepList + kw, sizeof(keepList) - kw, "%d) %s\n",
                                i + 1, p2dshist::KeepWhy(i));
        if (kn <= 0) break;
        kw += (static_cast<size_t>(kn) < sizeof(keepList) - kw) ? static_cast<size_t>(kn) : (sizeof(keepList) - kw - 1);
    }
    if (!keepList[0]) snprintf(keepList, sizeof(keepList), "(没有)\n");

    int n;
    if (levelSwitch) {
        n = snprintf(out, cap,
                     "[换关笔记] 你刚跨过一关, 上一关的对话马上整条丢掉. 下面是最旧的 %d 轮,\n"
                     "其中大部分内容对现在这一关已经完全作废.\n"
                     "上一关的地图、路线、房间、机关、按钮、坐标、目标、你给自己定的下一步,\n"
                     "一律作废 —— 不要留下任何只对上一关成立的东西.\n"
                     "只输出一份很短的新笔记, 读者是**在这一关接着玩的你**. 至多 3 条, 总长不超过 200 字:\n"
                     "1) 玩家的长期要求与禁令: 只抄和关卡无关、这一关仍然算数的(按原话).\n"
                     "2) 跨关仍然成立的事实: 身上带着什么、玩法约定、玩家提过但还没处理的要求、还没答的问题.\n"
                     "3) 新关卡开场须知: 从这些轮次里能看出的、关于新关卡的事(通常一条都没有, 没有就省略).\n"
                     "不许写: 上一关的房间名与坐标、机关状态、走过的路线、每轮动作流水账,\n"
                     "「继续探索」「小心前进」「注意安全」这类空话.\n"
                     "三条都没有内容时, 只输出一行 \"(无)\".\n"
                     "不要复述这段指令, 不要加标题或解释, 直接给笔记.\n",
                     take);
    } else if (terse) {
        n = snprintf(out, cap,
                     "[整理笔记] 你的对话窗口要满了, 下面是最旧的 %d 轮(马上会从窗口里丢掉).\n"
                     "把「你之前的笔记」+「这些轮次」**合并**成一份更短的新笔记, 只输出笔记正文.\n"
                     "读者是**下一轮的你**: 它看不到这段对话, 只能靠这份笔记接着玩 —— 所以每一条都必须能改变下一步动作, 其余全部丢掉.\n"
                     "硬要求:\n"
                     "1) 合并不是追加: 旧笔记里还成立的留着(需要就一两个字改掉), 已经过时、已经做完的整条删掉; 不要把旧笔记重抄一遍再往后补, 新笔记必须比「旧笔记 + 这批轮次」明显短.\n"
                     "2) 每条都要能直接执行: 写具体名字(机关/按钮/门/房间)、方向、数量; 不许写「某个机关」「一些按钮」, 也不许写「继续探索」「小心前进」「注意安全」「再看一眼」这类空话或计划.\n"
                     "3) 按价值从高到低排, 前面最重要: ① 玩家说过的话(要求/偏好/禁止, 按原话) ② 当前目标与做到哪一步 ③ 下一步该干什么 ④ 死路(一行一条: 哪条路或哪个做法无效, 别试第二遍) ⑤ 待确认的猜测(标「待确认」).\n"
                     "4) 不写过程: 每轮动作流水账、试了又改的中间步骤、坐标数字、寒暄、你自己说过的话, 全部删掉.\n"
                     "5) 没有内容的项直接省略, 不要写「无」凑数; 总长上限 700 字, 条目化, 中文.\n"
                     "不要复述这段指令, 不要加标题或解释, 直接给笔记.\n",
                     take);
    } else {
        n = snprintf(out, cap,
                     "[整理笔记] 你的对话窗口要满了, 下面是最旧的 %d 轮(马上会从窗口里丢掉).\n"
                     "把「你之前的笔记」+「这些轮次」压成一份新笔记, 只输出笔记正文.\n"
                     "读者是**下一轮的你**: 它看不到这段对话, 只能靠这份笔记接着玩,"
                     " 所以每条都要能直接拿去行动.\n"
                     "必须写清这七项(没有就写「无」, 不要跳过):\n"
                     "- 当前目标: 这一关要达成什么, 现在做到哪一步.\n"
                     "- 我人在哪: 地图名 + 最近的地标或房间名(用关卡描述里的名字).\n"
                     "- 已经做成: 解开的机关、按过的按钮、打开的门, 写**具体名字**,"
                     " 不许写「某个机关」「一些按钮」.\n"
                     "- 还差什么: 下一步该往哪走 / 该按什么 / 该拿什么.\n"
                     "- 死路与坑: 走过但没用、会掉下去、过不去的具体地方, 别再试第二遍.\n"
                     "- 玩家说过的话: 要求、偏好、禁止做的事, 按原话抄.\n"
                     "- 没确认的疑点: 猜过但还没验证的事, 标明「待确认」.\n"
                     "规则: 不超过 1200 字, 条目化, 中文; 具体坐标、每轮动作细节、"
                     "已经完成的临时步骤全部删掉;\n"
                     "**不许写「继续探索」「小心前进」「注意安全」这类空话** —— 只写事实与判断;\n"
                     "不要复述这段指令, 不要加标题或解释, 直接给笔记.\n",
                     take);
    }
    size_t w = (n > 0) ? static_cast<size_t>(n) : 0;
    if (w >= cap) w = cap - 1;
    // 两套口径共用同一段尾巴(保留图清单 + 旧笔记), 免得维护两份.
    n = snprintf(out + w, cap - w,
                 "\n[已经保留的旧截图](跨窗口保留, 不会丢; 下面这些对后面要是没用了, 就在笔记最后"
                 "单独一行写 \"DROPKEEP: 编号,编号\"(编号见列表, 从 1 起); 还有用的别动, 不要写这一行)\n%s\n"
                 "\n[你之前的笔记]\n%s\n",
                 keepList, oldNotes[0] ? oldNotes : "(还没有)");
    if (n > 0) {
        const size_t add = static_cast<size_t>(n);
        w = (w + add < cap) ? (w + add) : (cap - 1);
    }
    for (int i = 0; i < take && w + 2048 < cap; ++i) {
        const p2dshist::Turn* t = p2dshist::GetTurn(i);
        if (!t) continue;
        n = snprintf(out + w, cap - w, "\n[轮次 %d] %s | %s\n[我说] %.*s\n[你答] %.*s\n",
                     i + 1, t->time, t->level,
                     static_cast<int>(Utf8SafePrefix(t->user, 400)), t->user,
                     static_cast<int>(Utf8SafePrefix(t->assistant, 300)), t->assistant);
        if (n <= 0) break;
        w += (static_cast<size_t>(n) < cap - w) ? static_cast<size_t>(n) : (cap - w - 1);
    }
    TrimUtf8Tail(out);
    return out;
}

// 游玩 AI 自选保留截图: 回复里单独一行写 <<KEEP:为什么重要>>, 只认这一轮的截图.
int ProcessKeepMarkers(const char* reply, const char* imagePath) {
    if (!reply || !reply[0] || !imagePath || !imagePath[0]) return 0;
    int taken = 0;
    const char* p = reply;
    while ((p = strstr(p, "<<KEEP:")) != nullptr) {
        p += 7;
        const char* e = strstr(p, ">>");
        if (!e) break;
        char why[160];
        size_t n = static_cast<size_t>(e - p);
        if (n >= sizeof(why)) n = sizeof(why) - 1;
        memcpy(why, p, n);
        why[n] = 0;
        char* b = why;
        while (*b == 32 || *b == 9 || *b == 13 || *b == 10) ++b;
        size_t bl = strlen(b);
        while (bl > 0 && (b[bl - 1] == 32 || b[bl - 1] == 9 || b[bl - 1] == 13 || b[bl - 1] == 10)) --bl;
        b[bl] = 0;
        if (!b[0]) snprintf(b, sizeof(why) - static_cast<size_t>(b - why), "model gave no reason");
        if (p2dshist::AddKeep(imagePath, b)) {
            ++taken;
            ConsoleMsg("P2DS: keep: %s (%d/%d) - %s\n", imagePath, p2dshist::KeepCount(), P2DS_KEEP_MAX, b);
        }
        p = e + 2;
    }
    return taken;
}

// 笔记轮: 模型在最后单独一行写 DROPKEEP: 编号,编号 (1 起) 表示这些保留图已经没用了.
int ApplyDropKeep(const char* text) {
    if (!text) return 0;
    int idx[P2DS_KEEP_MAX];
    int cnt = 0;
    const int have = p2dshist::KeepCount();
    const char* p = text;
    while (*p) {
        const char* e = p;
        while (*e && *e != 10) ++e;
        const char* s = p;
        while (*s == 32 || *s == 9) ++s;
        if (_strnicmp(s, "DROPKEEP:", 9) == 0) {
            const char* q = s + 9;
            while (*q && *q != 10) {
                // 分隔符: 空格/制表/英文逗号/分号, 外加任何非 ASCII 字节(中文逗号、顿号等)
                while (*q == 32 || *q == 9 || *q == 44 || *q == 59 ||
                       static_cast<unsigned char>(*q) >= 0x80) ++q;
                if (*q < 48 || *q > 57) break;
                int v = 0;
                while (*q >= 48 && *q <= 57 && v <= 999) { v = v * 10 + (*q - 48); ++q; }
                if (v >= 1 && v <= have && cnt < P2DS_KEEP_MAX) idx[cnt++] = v - 1;
            }
        }
        p = (*e) ? e + 1 : e;
    }
    for (int i = 0; i < cnt; ++i) {
        for (int j = i + 1; j < cnt; ++j) {
            if (idx[j] > idx[i]) { const int t = idx[i]; idx[i] = idx[j]; idx[j] = t; }
        }
    }
    int dropped = 0;
    int last = -1;
    for (int i = 0; i < cnt; ++i) {
        if (idx[i] == last) continue;
        last = idx[i];
        if (p2dshist::DropKeep(idx[i])) ++dropped;
    }
    if (dropped > 0) ConsoleMsg("P2DS: keep: dropped %d old screenshot(s), %d left\n", dropped, p2dshist::KeepCount());
    return dropped;
}

// 把 DROPKEEP 那几行从笔记正文里删掉(它们只是给插件看的指令).
void StripDropKeep(const char* in, char* out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!in) return;
    size_t w = 0;
    const char* p = in;
    while (*p) {
        const char* e = p;
        while (*e && *e != 10) ++e;
        const char* s = p;
        while (*s == 32 || *s == 9) ++s;
        if (_strnicmp(s, "DROPKEEP:", 9) != 0) {
            const size_t len = static_cast<size_t>(e - p);
            if (w + len + 2 >= cap) break;
            memcpy(out + w, p, len);
            w += len;
            out[w++] = 10;
        }
        p = (*e) ? e + 1 : e;
    }
    while (w > 0 && (out[w - 1] == 10 || out[w - 1] == 32 || out[w - 1] == 9)) --w;
    out[w] = 0;
}

// 向 DeepSeek 提问(浮层输入框调用): 提问进浮层 + 后台请求.
// 发送顺序: 系统提示词 -> 历史轮次(每轮 = [元数据]用户发言 + 回复) -> 当前轮次(元数据 + 发言).
// 历史轮次内容在写入后永不改写(缓存友好); 当前轮次元数据在此刻冻结.
void AskDeepSeek(const char* user, const char* imagePath, bool fromWatch) {
    // v0.4.0: 玩家一提问就打断正在朗读的上一句(新问题优先, 不等它念完)
    p2dsvoice::Stop();
    // 2026-08-24 autoplay: 玩家发送第一句话(或系统注入的观察消息)后进入循环,
    // 之后输入栏全程锁定(玩家只能 Stop / 模型 p2ds_stop)
    if (g_AutoPlay && !g_AutoPlayLoop) {
        g_AutoPlayLoop = true;
        ConsoleMsg("P2DS: autoplay: loop started, input locked (Stop to exit)\n");
    }
    if (!g_Key[0]) {
        ConsoleMsg("P2DS: no API key set (use p2ds_key), cannot chat\n");
        return;
    }
    // 第两百零八轮: 先问能不能发, 再 BeginTurn. 以前是反过来的: 请求在飞时又来一次提问,
    // BeginTurn 已经把在飞那轮的待定槽覆盖掉, 接着失败分支再 CancelPending, 在飞的回复
    // 到达时只能报 "reply without pending turn" —— 那一轮(提问+回复)整段不进历史.
    if (p2dsnet::ChatRequestPending()) {
        ConsoleMsg("P2DS: ask refused: a chat request is still in flight (net state=%d)\n",
                   p2dsnet::PeekChatState());
        return;
    }
    // 第百八十九轮: 自动观察发的问, 而窗口已满 -> 这一轮改发"整理笔记"(见 BuildNotesAsk).
    // 第百八十九轮之七(玩家 m01579「普通对话也要笔记保护」): 手打提问时窗口已满不再静默丢,
    // 而是先把这句话暂存、发一轮整理笔记, 拿到笔记后由 PollChat 补发这句话(浮层全程有提示).
    if (!fromWatch && !g_InToolLoop && !g_NotesForce && !g_NotesDeferred && !g_NotesBypass &&
        p2dshist::TurnCount() >= p2dshist::WindowLimit()) {
        if (strlen(user) < sizeof(g_NotesDeferredAsk)) {
            snprintf(g_NotesDeferredAsk, sizeof(g_NotesDeferredAsk), "%s", user);
            snprintf(g_NotesDeferredImage, sizeof(g_NotesDeferredImage), "%s",
                     (imagePath && imagePath[0]) ? imagePath : "");
            g_NotesDeferred = true;
            g_NotesForce = true;
            AskDeepSeek("", nullptr, false);   // 递归一次: 这次命中 g_NotesForce, 走笔记轮
            return;
        }
        ConsoleMsg("P2DS: notes: question too long to defer (%d bytes), window will drop silently\n",
                   static_cast<int>(strlen(user)));
    }
    g_NotesBypass = false;   // 只放行一次
    const bool notesRound = g_NotesForce ||
                            (fromWatch && (p2dshist::TurnCount() >= p2dshist::WindowLimit()));
    // 人类发起的提问重置工具轮次上限; 工具循环内的自动追问不重置
    if (!g_InToolLoop) {
        g_ToolRoundsLeft = P2DS_AGENT_MAX_ROUNDS;
        // 2026-08-24+: 玩家发起的提问清除 g_NoAskAfterStop 残留——玩家在空闲时
        // 手动执行 p2ds_stop(CmdStop 置标志但无回复在途), 若不清理, 下一次
        // 回复会被 PollChat 误跳过(不显示也不追问)
        g_NoAskAfterStop = false;
    }

    // 当前轮次元数据: 冻结时间与关卡状态(主菜单 = mainmenu, 游戏中 = 地图名)
    // + 玩家名/坐标(2026-08-21; 主菜单/获取失败时为空串)
    SYSTEMTIME st;
    GetLocalTime(&st);
    char metaTime[32];
    snprintf(metaTime, sizeof(metaTime), "%04d-%02d-%02d %02d:%02d:%02d",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    const char* metaLevel = g_InLevel
        ? (g_CurLevelName[0] ? g_CurLevelName : "unknown")
        : "mainmenu";
    char metaPlayer[256];
    p2dmeta::BuildMeta(metaPlayer, sizeof(metaPlayer));
    // 关卡描述(v0.5.0 L2 附前 3 行 -> v0.6.0 附**全文**): 本关第一次提问时把整份
    // 描述附在提问尾部. 为什么改全文: 用户实测"AI 不知道目标、不知道哪个房间在哪",
    // 而描述里真正管用的"位置(按 pos 对号)"和"本关要点"都在第 2 行之后——旧实现
    // 只截前 3 行(768 字节), 恰好把房间表和要点全切掉了. 自动游玩尤其需要, 一次
    // 就把整张地图背下来, 省掉一轮 <<RL:>> 往返.
    // 第两百二十三轮(玩家 m10024): 自动游玩反过来 —— 不再自动附, 开局不读文件,
    // 卡住时由提示词的四步流程自己读 _autoplay 精简版(没有就读原版全文).
    // 同一关只附一次, 之后模型已在历史里见过这段, 再附纯属重复计费.
    char* brief = nullptr;
    // 第八十六轮(玩家 m09469 实测): 这份描述以前只附一次, 而内存窗口只有
    // WindowLimit() 轮(普通 80 / autoplay 48; 满了一次丢 DropBatch() = 普通 32 / autoplay 12)——附带它的那一轮滚出窗口后, 模型就
    // 再也看不到描述, 而 g_LevelBriefLevel 还记着"已经附过", 于是整局都在盲走
    // (实测会话 conv_autoplay_20261117_125654.txt 共 94 轮, 描述只在第 4 轮出现).
    // 现在用 p2dshist::TurnsDropped() 判断"附了描述的那一轮是否已被丢掉", 丢掉就再附.
    const bool briefDroppedOut = (g_LevelBriefMark >= 0) &&
                                 (p2dshist::TurnsDropped() != g_LevelBriefMark);
    // 第两百二十三轮(玩家 m10024): 自动游玩不再自动附整份关卡描述 —— 它开局不读文件,
    // 卡住时按提示词的四步流程自己 <<RL:地图名_autoplay>> / <<RL:地图名>> 去读(普通模式不变).
    if (!notesRound && !g_AutoPlay && g_LevelBrief && g_InLevel && g_CurLevelName[0] &&
        (strcmp(g_LevelBriefLevel, g_CurLevelName) != 0 || briefDroppedOut ||
         p2dshist::TurnCount() == 0)) {
        const char* desc = nullptr;
        const bool hasDesc = FindLevelDescContent(g_CurLevelName, &desc) && desc && desc[0];
        size_t take = 0;
        size_t descTotal = 0;   // 描述真实长度: 超过 P2DS_LEVEL_DESC_MAX 时要告诉模型"还有多少"
        if (hasDesc) {
            const size_t descLen = strlen(desc);
            descTotal = descLen;
            const size_t descCap = static_cast<size_t>(P2DS_LEVEL_DESC_MAX);
            take = descLen > descCap ? descCap : descLen;
            while (take > 0 && ((static_cast<unsigned char>(desc[take]) & 0xC0) == 0x80)) {
                --take;   // 别在半个 UTF-8 字符上截断
            }
        }
        // 地图名清单(v0.6.0): 即使这关没有描述也要附 —— 实测 AI 会因为"我们的描述
        // 清单里没有 bgmap"而回答"没有这张图", 而 bgmap.bsp 就在 dlc3 里.
        BuildMapList();
        size_t mapTake = strlen(g_MapList);
        const size_t mapCap = static_cast<size_t>(P2DS_MAPLIST_MAX_ATTACH);
        if (mapTake > mapCap) mapTake = mapCap;
        while (mapTake > 0 && ((static_cast<unsigned char>(g_MapList[mapTake]) & 0xC0) == 0x80)) {
            --mapTake;   // 同样别劈开中文/多字节(地图名是 ASCII, 但截断点可能落在分隔符后)
        }
        // 第八十七轮(玩家 m09642 要求"内容拓宽"): 把实体与材质常识也随问题附上.
        // 它与关卡描述同级(都是真实快照), 但不受关卡限制 —— 方块/按钮/门/激光的外观与行为每关都一样.
        const char* structText = p2dsblob::Text(kP2dsRef_structures);
        size_t structTake = strlen(structText);
        const size_t structCap = static_cast<size_t>(P2DS_STRUCT_MAX_ATTACH);
        if (structTake > structCap) structTake = structCap;
        while (structTake > 0 &&
               ((static_cast<unsigned char>(structText[structTake]) & 0xC0) == 0x80)) {
            --structTake;   // 同样别劈开多字节字符
        }
        if (take > 0 || mapTake > 0 || structTake > 0) {
            const size_t need = take + mapTake + structTake + 2048;
            brief = static_cast<char*>(malloc(need));
            if (brief) {
                size_t bn = 0;
                if (take > 0) {
                    const int n1 = snprintf(brief, need,
                                            "\n\n[关卡描述 %s 全文](插件自动附带; 这份描述滚出"
                                            "历史后会自动再附一份, 所以这个段落重复出现是正常的, "
                                            "以最新一份为准; 不必再 <<RL:>> 读, 位置表与要点都在里面)\n%.*s",
                                            g_CurLevelName, static_cast<int>(take), desc);
                    if (n1 > 0) bn = static_cast<size_t>(n1);
                    if (take < descTotal) {
                        // 第百九十一轮: 描述本身超过附带上限, 别让模型把"前 16 KB"当成全文
                        const int n1b = snprintf(brief + bn, need - bn,
                                                 "\n\n[这份描述共 %d 字节, 上面只是前 %d 字节, 还剩 %d 字节; "
                                                 "读剩下的发 <<RL:%s#2>>(每段 32 KB)]\n",
                                                 static_cast<int>(descTotal), static_cast<int>(take),
                                                 static_cast<int>(descTotal - take), g_CurLevelName);
                        if (n1b > 0) bn += static_cast<size_t>(n1b);
                    }
                }
                if (mapTake > 0) {
                    const int n2 = snprintf(brief + bn, need - bn,
                                            "\n\n[可用地图名 %d 个](官方地图分散在 portal2\\maps 与 "
                                            "portal2_dlc1/2/3\\maps; 我们关卡描述清单里没有**不代表地图不存在**, "
                                            "比如 bgmap 在 dlc3 里. 切图用 <<C:changelevel 地图名>>, "
                                            "完整清单可 <<R:available_maps.txt>> 读)\n%.*s",
                                            g_MapCount, static_cast<int>(mapTake), g_MapList);
                    if (n2 > 0) bn += static_cast<size_t>(n2);
                }
                if (structTake > 0) {
                    const int n3 = snprintf(brief + bn, need - bn,
                                            "\n\n[实体与材质常识](插件自动附带, 与关卡描述同级: "
                                            "实物外观/行为以此为准; 完整版可 <<R:structures.txt>> 读)\n%.*s",
                                            static_cast<int>(structTake), structText);
                    if (n3 > 0) bn += static_cast<size_t>(n3);
                }
                if (bn == 0 || !brief[0]) {
                    free(brief);
                    brief = nullptr;
                } else {
                    ConsoleMsg("P2DS: levelbrief: attached %s (description %d bytes, maps %d bytes, "
                               "entities %d bytes)\n", g_CurLevelName, static_cast<int>(take),
                               static_cast<int>(mapTake), static_cast<int>(structTake));
                }
            }
        } else {
            ConsoleMsg("P2DS: levelbrief: no description for %s\n", g_CurLevelName);
        }
        // 有没有描述都记下来: 没描述的关每问都去查一遍纯属浪费
        snprintf(g_LevelBriefLevel, sizeof(g_LevelBriefLevel), "%s", g_CurLevelName);
        g_LevelBriefMark = p2dshist::TurnsDropped();   // 记住这份描述附在哪个窗口位置
    }
    // 提问正文(发言 + 可选关卡要点)一次拼好: 发出去的消息必须与存进历史的**逐字节
    // 一致**, 否则下一轮的前缀缓存全部落空
    char* notesAsk = notesRound ? BuildNotesAsk() : nullptr;
    if (notesRound && !notesAsk) {
        ConsoleMsg("P2DS: WARNING: out of memory for notes request (falling back to normal round)\n");
        // 手动路径不能因此把玩家的问题丢在暂存里: 放回来, 这一轮就是它(窗口按老规矩丢最旧一批)
        if (g_NotesDeferred) {
            g_NotesDeferred = false;
            user = g_NotesDeferredAsk;
            imagePath = g_NotesDeferredImage[0] ? g_NotesDeferredImage : nullptr;
        }
    }
    g_NotesForce = false;   // 只强制一次, 无论这轮成没成
    const bool commitNotes = notesRound && (notesAsk != nullptr);
    const char* askText = commitNotes ? notesAsk : user;
    if (commitNotes) imagePath = nullptr;   // 笔记轮不需要画面, 少传 200 KB 图
    const size_t userFullNeed = strlen(askText) + (brief ? strlen(brief) : 0) + 1;
    char* userFull = static_cast<char*>(malloc(userFullNeed));
    if (!userFull) {
        free(brief);   // v0.6.0: 关卡描述改堆缓冲, 失败路径要放
        ConsoleMsg("P2DS: out of memory for question text\n");
        return;
    }
    snprintf(userFull, userFullNeed, "%s%s", askText, brief ? brief : "");
    free(notesAsk);    // userFull 已拷好, 堆缓冲即时放
    notesAsk = nullptr;
    free(brief);       // 已拷进 userFull, 这里提前释放(后面几条早退路径就不用逐个补)
    brief = nullptr;
    // (2026-08-29: g_DevMode 已改为 p2ds_devmode 开关控制, 不再自动检测玩家名)

    char* sys = LoadSystemPrompt();   // 堆: 长度按内容定(内嵌版是 MSZIP 压缩的, 解压后正好整段)
    if (!sys) {
        ConsoleMsg("P2DS: out of memory for system prompt\n");
        return;
    }
    if (notesRound) {
        // 笔记轮用固定短提示(不需要游戏规则, 也省得把 2 万字提示词再发一遍)
        static const char kNotesSystem[] = "你是笔记员. 只做笔记整理, 不玩游戏、不输出动作、不回答问题.";
        free(sys);
        sys = static_cast<char*>(malloc(sizeof(kNotesSystem)));
        if (!sys) {
            ConsoleMsg("P2DS: out of memory for notes prompt\n");
            return;
        }
        memcpy(sys, kNotesSystem, sizeof(kNotesSystem));
    } else if (p2dshist::Notes()[0]) {
        // 冷冻笔记接在系统提示词末尾: 1) 头部只在笔记更新时失效一次, 前缀缓存照旧命中;
        // 2) 不新增一条 user 消息, 不赌"连续两条 user 角色"被服务端接受
        const size_t used = strlen(sys);
        const size_t cap = used + P2DS_NOTES_MAX + 512;
        char* grown = static_cast<char*>(realloc(sys, cap));
        if (grown) {   // realloc 失败就丢掉笔记(提示词照发, 比整轮不发好)
            sys = grown;
            snprintf(sys + used, cap - used,
                     "\n\n[你自己之前的笔记](长期记忆, 每次请求都带; 与当前画面冲突时以画面为准)\n%s\n",
                     p2dshist::Notes());
        }
    }

    // 消息组装: 1(系统) + 历史轮次*2 + 1(当前提问); 文本拼进堆缓冲(轮次多, 栈不够)
    const int history = p2dshist::TurnCount();
    // 第百九十二轮(玩家 m02160): 模型自己标过 <<KEEP:>> 的旧截图, 每次请求都重挂.
    // 它们不占对话轮次(所以不会被窗口丢掉), 位置固定在系统提示词之后 —— 前缀稳定.
    const int keepCount = (!commitNotes && g_Vision) ? p2dshist::KeepCount() : 0;
    const int msgCount = 1 + keepCount * 2 + history * 2 + 1;
    p2dsnet::ChatMessage* msgs = static_cast<p2dsnet::ChatMessage*>(
        malloc(sizeof(p2dsnet::ChatMessage) * msgCount));
    size_t textNeed = strlen(sys) + 1 + 64;   // +64 冗余, 防手算误差
    textNeed += static_cast<size_t>(keepCount) * 512;   // 每张保留图: 两条消息的文本 + 余量
    for (int i = 0; i < history; ++i) {
        const p2dshist::Turn* t = p2dshist::GetTurn(i);
        textNeed += 64 + strlen(t->time) + strlen(t->level) + strlen(t->player) +
                    strlen(t->user) + 1;
        textNeed += strlen(t->assistant) + 1;   // 回复文本也要占位!
        // (2026-08-20 漏算 assistant 长度导致第二轮堆越界崩溃, 勿删)
    }
    textNeed += 64 + strlen(metaTime) + strlen(metaLevel) + strlen(metaPlayer) +
                strlen(userFull) + 1;
    char* blob = static_cast<char*>(malloc(textNeed ? textNeed : 1));
    if (!msgs || !blob) {
        free(msgs);
        free(blob);
        free(sys);
        free(userFull);
        ConsoleMsg("P2DS: out of memory building chat request\n");
        return;
    }

    char* w = blob;
    int m = 0;
    msgs[m].role = "system";
    msgs[m].image = nullptr;   // v0.6.0: ChatMessage 多了图片指针, 每条都要显式初始化
    msgs[m].text = w;
    size_t sysLen = strlen(sys);
    memcpy(w, sys, sysLen + 1);
    w += sysLen + 1;
    ++m;
    for (int i = 0; i < keepCount; ++i) {
        msgs[m].role = "user";
        msgs[m].image = p2dshist::KeepPath(i);
        msgs[m].text = w;
        w += static_cast<size_t>(snprintf(w, textNeed - static_cast<size_t>(w - blob),
                                          "[保留的旧截图 %d/%d] %s",
                                          i + 1, keepCount, p2dshist::KeepWhy(i))) + 1;
        ++m;
        msgs[m].role = "assistant";
        msgs[m].image = nullptr;
        msgs[m].text = w;
        w += static_cast<size_t>(snprintf(w, textNeed - static_cast<size_t>(w - blob),
                                          "[已记住这张图]")) + 1;
        ++m;
    }
    for (int i = 0; i < history; ++i) {
        const p2dshist::Turn* t = p2dshist::GetTurn(i);
        msgs[m].role = "user";
        // v0.6.0 多帧历史: 最近 g_Frames 轮的截图跟着重挂, 模型才有连续视觉记忆
        // (只有 Flash 能收图; Pro 一律不挂)
        msgs[m].image = nullptr;
        if (!commitNotes && g_Vision && g_Frames > 0 && t->image[0] &&
            i >= history - g_Frames) {   // 笔记轮不重挂历史截图
            msgs[m].image = t->image;
        }
        msgs[m].text = w;
        if (t->player[0]) {
            w += static_cast<size_t>(snprintf(w, textNeed - static_cast<size_t>(w - blob),
                                              "[%s | level=%s | %s] %s",
                                              t->time, t->level, t->player, t->user)) + 1;
        } else {
            w += static_cast<size_t>(snprintf(w, textNeed - static_cast<size_t>(w - blob),
                                              "[%s | level=%s] %s",
                                              t->time, t->level, t->user)) + 1;
        }
        ++m;
        msgs[m].role = "assistant";
        msgs[m].image = nullptr;   // assistant 带图 = 服务端 400, 永远不挂
        msgs[m].text = w;
        size_t alen = strlen(t->assistant);
        memcpy(w, t->assistant, alen + 1);
        w += alen + 1;
        ++m;
    }
    msgs[m].role = "user";
    msgs[m].image = (imagePath && imagePath[0]) ? imagePath : nullptr;
    msgs[m].text = w;
    if (metaPlayer[0]) {
        w += static_cast<size_t>(snprintf(w, textNeed - static_cast<size_t>(w - blob),
                                          "[%s | level=%s | %s] %s",
                                          metaTime, metaLevel, metaPlayer, userFull)) + 1;
    } else {
        w += static_cast<size_t>(snprintf(w, textNeed - static_cast<size_t>(w - blob),
                                          "[%s | level=%s] %s",
                                          metaTime, metaLevel, userFull)) + 1;
    }
    ++m;

    // 2026-11-14: 模型只有 Flash / Pro 两个真名(Flash 自带看图, Pro 不接受图片),
    // 会话历史按能力分两份(conv_vision_* / conv_*, 见 SwitchHistoryMode)
    // ApiModelName 只兜空串, 其余原样发给服务端
    // 先冻结本轮元数据, 再发请求; 失败则取消冻结
    // 2026-11-14: 把设置页徽标(card)与真正发出去的请求参数一起打印 ——
    // 徽标和 search 参数都由 g_Search 驱动, 这一行能一次定位任何不一致
    // 2026-12-04(玩家 m05413 选「只关 autoplay」): autoplay 轮不声明官方联网工具.
    // 两条理由: ① 官方 guides/safety.md 写明"声明联网工具的请求即使不开 safety_check 也可能以拒答结束",
    // 而 autoplay 已经撞上过一次(整条回复被换成审核结论, §2.88);
    // ② 实测日志里 search sources 一直是 0 —— 等于每轮白付工具声明与联网的开销.
    // 聊天(非 autoplay)仍按 p2ds_search 走, 玩家想在 autoplay 里联网得先停下来.
    const bool searchNow = g_Search && !(g_AutoPlay && g_AutoPlayLoop);
    ConsoleMsg("P2DS: ask search=%d (settings badge %s, cvar %s, autoplay=%d, thinking=%d)\n",
               searchNow ? 1 : 0, g_Search ? "ON" : "OFF",
               (g_VarSearch && g_VarSearch->m_pszString) ? g_VarSearch->m_pszString : "?",
               (g_AutoPlay && g_AutoPlayLoop) ? 1 : 0,
               g_Thinking ? 1 : 0);
    g_NotesRound = commitNotes;   // 回复到了由 PollChat 走"存笔记"分支
    // 第两百零八轮: 第 5 参是这一轮的截图路径(以前漏传, Turn::image 恒空 —— 多帧历史
    // 重挂成了死代码, 回收侧"历史还在引用这张图"的保护也永远不命中).
    if (!p2dshist::BeginTurn(metaTime, metaLevel, metaPlayer, userFull,
                             (imagePath && imagePath[0]) ? imagePath : nullptr) ||
        !p2dsnet::StartChatRequest(g_Key, ApiModelName(g_Model), g_Thinking, searchNow,
                                   msgs, m, imagePath, commitNotes)) {
        g_NotesRound = false;
        // 第两百零六轮: 换关压缩这一轮没发出去, 收掉"换关口径"标志 —— 否则下一次
        // 窗口满的常规整理会误用跨关提示词 + 整窗丢批.
        g_NotesLevelChange = false;
        g_NotesCovered = 0;
        p2dshist::CancelPending();
        free(blob);
        free(msgs);
        free(sys);
        free(userFull);
        // 2026-12-03: 这行以前只说"已有请求在跑", 但 StartChatRequest 失败也可能是
        // 消息条数越界(P2dsNet 的 P2DS_CHAT_MAX_MESSAGES) —— 打条数才分得清
        ConsoleMsg("P2DS: a chat request is already running (msgs=%d, %d history turns)\n",
                   m, history);
        if (g_NotesDeferred) {   // 整理轮没发出去: 先把暂存的问题答了(这一轮静默丢最旧一批)
            g_NotesDeferred = false;
            g_NotesBypass = true;
            AskDeepSeek(g_NotesDeferredAsk,
                        g_NotesDeferredImage[0] ? g_NotesDeferredImage : nullptr, false);
        }
        return;
    }
    free(blob);
    free(msgs);
    free(userFull);   // 请求体已经深拷贝进任务(task->texts), 这里可以放

    g_ChatState = 1;
    if (!g_InToolLoop) {
        if (!commitNotes) {
            AddChatLine(true, user);   // 人类提问进浮层; 工具轮次静默
        } else {
            // 第百八十九轮(玩家 m01563「这个过程要有反馈 不能让玩家等着急」): 笔记轮
            // 以前完全静默, 玩家只看到画面停住; 浮层给一句, HUD 同时换成整理阶段
            char noteLine[192];
            snprintf(noteLine, sizeof(noteLine),
                     "[记忆整理] 窗口满了, 正在把最旧的 %d 轮压成笔记(深度思考, 可能要等十几秒到一分钟, 之后自动继续)…",
                     p2dshist::DropBatch());
            AddChatLine(false, noteLine);
        }
    }
    ConsoleMsg("P2DS: asking DeepSeek (%s, %d history turns, level=%s, frames=%d%s%s)...\n",
               g_Model, history, metaLevel, g_Vision ? g_Frames : 0,
               (imagePath && imagePath[0]) ? ", image=" : "",
               (imagePath && imagePath[0]) ? imagePath : "");
    g_AutoThinkStart = GetTickCount64();   // HUD(v0.6.0): 本轮思考起点
    // 第百九十五轮(玩家 m03234「打断AI问了问题 watching 卡住」): 手动插话这一轮会耗掉
    // 观察计时, 回来时那 1.5 秒早就跑完了 —— 这里重新起算并刷新基准 meta, 免得回复
    // 一到就立刻补一张截图(还会撞上"请求正在跑"). 自动观察自己发的那轮不动(它就是基准).
    if (!fromWatch && g_AutoWatchPending) {
        g_AutoWatchUs = NowQpcUs();
        g_AutoWatchWarned = false;
        p2dmeta::BuildLocalMeta(g_AutoWatchMeta, sizeof(g_AutoWatchMeta));
    }
    // 2026-11-14 临时排查(用户要求): 以前压成一行并截到 2KB, 观察消息里的元数据
    // (坐标/朝向)与动作结果结构全被抹平; 现在**原样整段**打到控制台(保留换行,
    // 不截断). 排查完可恢复压行版
    if (!commitNotes) {   // 笔记轮的提问有 25 KB, 打出来只会把 console.log 灌满
        ConsoleMsg("P2DS: >> user (%d bytes):\n%s\n",
                   static_cast<int>(strlen(user)), user);
    }
    free(sys);
}
