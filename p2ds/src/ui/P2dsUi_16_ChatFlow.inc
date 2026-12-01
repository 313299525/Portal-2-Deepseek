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
    free(clean);
}

// 向 DeepSeek 提问(浮层输入框调用): 提问进浮层 + 后台请求.
// 发送顺序: 系统提示词 -> 历史轮次(每轮 = [元数据]用户发言 + 回复) -> 当前轮次(元数据 + 发言).
// 历史轮次内容在写入后永不改写(缓存友好); 当前轮次元数据在此刻冻结.
void AskDeepSeek(const char* user, const char* imagePath) {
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
    // 同一关只附一次, 之后模型已在历史里见过这段, 再附纯属重复计费.
    char* brief = nullptr;
    // 第八十六轮(玩家 m09469 实测): 这份描述以前只附一次, 而内存窗口只有
    // P2DS_MAX_TURNS(=16) 轮(满了一次丢 8 轮; 第八十七轮起为 32 / 16)——附带它的那一轮滚出窗口后, 模型就
    // 再也看不到描述, 而 g_LevelBriefLevel 还记着"已经附过", 于是整局都在盲走
    // (实测会话 conv_autoplay_20261117_125654.txt 共 94 轮, 描述只在第 4 轮出现).
    // 现在用 p2dshist::TurnsDropped() 判断"附了描述的那一轮是否已被丢掉", 丢掉就再附.
    const bool briefDroppedOut = (g_LevelBriefMark >= 0) &&
                                 (p2dshist::TurnsDropped() != g_LevelBriefMark);
    if (g_LevelBrief && g_InLevel && g_CurLevelName[0] &&
        (strcmp(g_LevelBriefLevel, g_CurLevelName) != 0 || briefDroppedOut ||
         p2dshist::TurnCount() == 0)) {
        const char* desc = nullptr;
        const bool hasDesc = FindLevelDescContent(g_CurLevelName, &desc) && desc && desc[0];
        size_t take = 0;
        if (hasDesc) {
            const size_t descLen = strlen(desc);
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
        size_t structTake = strlen(kP2dsRef_structures);
        const size_t structCap = static_cast<size_t>(P2DS_STRUCT_MAX_ATTACH);
        if (structTake > structCap) structTake = structCap;
        while (structTake > 0 &&
               ((static_cast<unsigned char>(kP2dsRef_structures[structTake]) & 0xC0) == 0x80)) {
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
                                            static_cast<int>(structTake), kP2dsRef_structures);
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
    const size_t userFullNeed = strlen(user) + (brief ? strlen(brief) : 0) + 1;
    char* userFull = static_cast<char*>(malloc(userFullNeed));
    if (!userFull) {
        free(brief);   // v0.6.0: 关卡描述改堆缓冲, 失败路径要放
        ConsoleMsg("P2DS: out of memory for question text\n");
        return;
    }
    snprintf(userFull, userFullNeed, "%s%s", user, brief ? brief : "");
    free(brief);       // 已拷进 userFull, 这里提前释放(后面几条早退路径就不用逐个补)
    brief = nullptr;
    // (2026-08-29: g_DevMode 已改为 p2ds_devmode 开关控制, 不再自动检测玩家名)

    char* sys = static_cast<char*>(malloc(P2DS_SYS_PROMPT_MAX));   // 堆: 提示词缓冲(v0.6.0: 64 KB -> 128 KB, autoplay 提示词已 64.5 KB)
    if (!sys) {
        ConsoleMsg("P2DS: out of memory for system prompt\n");
        return;
    }
    LoadSystemPrompt(sys, P2DS_SYS_PROMPT_MAX);

    // 消息组装: 1(系统) + 历史轮次*2 + 1(当前提问); 文本拼进堆缓冲(轮次多, 栈不够)
    const int history = p2dshist::TurnCount();
    const int msgCount = 1 + history * 2 + 1;
    p2dsnet::ChatMessage* msgs = static_cast<p2dsnet::ChatMessage*>(
        malloc(sizeof(p2dsnet::ChatMessage) * msgCount));
    size_t textNeed = strlen(sys) + 1 + 64;   // +64 冗余, 防手算误差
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
    for (int i = 0; i < history; ++i) {
        const p2dshist::Turn* t = p2dshist::GetTurn(i);
        msgs[m].role = "user";
        // v0.6.0 多帧历史: 最近 g_Frames 轮的截图跟着重挂, 模型才有连续视觉记忆
        // (只有 Flash 能收图; Pro 一律不挂)
        msgs[m].image = nullptr;
        if (g_Vision && g_Frames > 0 && t->image[0] && i >= history - g_Frames) {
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
    ConsoleMsg("P2DS: ask search=%d (settings badge %s, cvar %s, thinking=%d)\n",
               g_Search ? 1 : 0, g_Search ? "ON" : "OFF",
               (g_VarSearch && g_VarSearch->m_pszString) ? g_VarSearch->m_pszString : "?",
               g_Thinking ? 1 : 0);
    if (!p2dshist::BeginTurn(metaTime, metaLevel, metaPlayer, userFull) ||
        !p2dsnet::StartChatRequest(g_Key, ApiModelName(g_Model), g_Thinking, g_Search,
                                   msgs, m, imagePath)) {
        p2dshist::CancelPending();
        free(blob);
        free(msgs);
        free(sys);
        free(userFull);
        ConsoleMsg("P2DS: a chat request is already running\n");
        return;
    }
    free(blob);
    free(msgs);
    free(userFull);   // 请求体已经深拷贝进任务(task->texts), 这里可以放

    g_ChatState = 1;
    if (!g_InToolLoop) {
        AddChatLine(true, user);   // 人类提问进浮层; 工具轮次的追问静默(用户无感)
    }
    ConsoleMsg("P2DS: asking DeepSeek (%s, %d history turns, level=%s, frames=%d%s%s)...\n",
               g_Model, history, metaLevel, g_Vision ? g_Frames : 0,
               (imagePath && imagePath[0]) ? ", image=" : "",
               (imagePath && imagePath[0]) ? imagePath : "");
    g_AutoThinkStart = GetTickCount64();   // HUD(v0.6.0): 本轮思考起点
    // 2026-11-14 临时排查(用户要求): 以前压成一行并截到 2KB, 观察消息里的元数据
    // (坐标/朝向)与动作结果结构全被抹平; 现在**原样整段**打到控制台(保留换行,
    // 不截断). 排查完可恢复压行版
    ConsoleMsg("P2DS: >> user (%d bytes):\n%s\n",
               static_cast<int>(strlen(user)), user);
    free(sys);
}
