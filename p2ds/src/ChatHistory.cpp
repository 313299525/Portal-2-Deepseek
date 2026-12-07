#include "pch.h"
#include "ChatHistory.hpp"
#include "Console.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

// ============================================================================
// ChatHistory 实现 -- 见 ChatHistory.hpp 的格式说明.
// 关键原则: 会话文件 append-only; 轮次元数据在提问时冻结, 之后任何路径都不改写,
// 保证发给 DeepSeek 的前文逐字节稳定(上下文前缀缓存命中).
// ============================================================================

namespace p2dshist {
namespace {

char g_ConvDir[MAX_PATH] = {0};
Turn g_Turns[P2DS_MAX_TURNS];
int  g_TurnCount = 0;
int  g_TurnsDropped = 0;   // 累计被丢出窗口的轮次数(第八十六轮: 关卡描述防丢用)
int  g_FoldedTurns  = 0;   // 已写进会话文件的累计折叠轮数(重启时据此还原窗口, 不再按块数推断)
// 第两百零五轮之四: 窗口/丢批按模式走(玩家 m05793「这个压缩只改autoplay的 原版会话不变」).
// 普通会话 = 80/32(原版行为), autoplay = 48/12; 只由 Init 切, 其它地方不许直接写.
int  g_WindowLimit  = P2DS_MAX_TURNS;
int  g_DropBatch    = P2DS_DROP_BATCH;

// 识图模式(2026-08-23): true = 会话文件用 conv_vision_* 前缀, 与普通文本对话隔离
bool g_VisionMode = false;
bool g_AutoPlayMode = false;   // 自动游玩模式: conv_autoplay_* 独立会话(2026-08-24)

// 进行中的轮次(提问已冻结, 回复未回)
bool g_HasPending = false;
Turn g_Pending;

char g_SessionFile[64] = {0};   // 仅文件名

// 冷冻笔记(第百八十九轮): 会话文件里最后一份 [summary] 的内容, 空 = 还没有
char g_Notes[P2DS_NOTES_MAX + 1] = {0};

// 重要截图(第百九十二轮): 模型用 <<KEEP:说明>> 自己标的图, 窗口丢轮次时不跟着消失
char g_KeepPath[P2DS_KEEP_MAX][MAX_PATH] = {0};
char g_KeepWhy[P2DS_KEEP_MAX][192] = {0};
int  g_KeepCount = 0;

// 空间资源回收(第两百零七轮, 玩家 m06075): 一张图离开视野(轮次被丢、重要截图被挤掉或
// 主动删掉、上下文被清空)时先往这里排一条路径. 数据层只负责报告, 真正的删除由 UI 线程
// 转发给网络层的回收线程(本地文件 + Files API 上的副本)——这里没有 API key, 也不该在
// 游戏帧里做 IO. 环形队列满了覆盖最旧的(漏一条只是晚点删, 不会漏掉整批).
#define P2DS_DROPPED_IMG_MAX 64
char g_DroppedImg[P2DS_DROPPED_IMG_MAX][MAX_PATH] = {0};
int  g_DroppedImgHead  = 0;   // 下一条写入位置
int  g_DroppedImgCount = 0;   // 还没被取走的条数

void RememberDroppedImage(const char* path) {
    if (!path || !path[0]) return;
    for (int i = 0; i < g_DroppedImgCount; ++i) {   // 同一张图只排一条(整理轮与丢批可能各报一次)
        const int idx = (g_DroppedImgHead - g_DroppedImgCount + i + P2DS_DROPPED_IMG_MAX * 2) %
                        P2DS_DROPPED_IMG_MAX;
        if (_stricmp(g_DroppedImg[idx], path) == 0) return;
    }
    snprintf(g_DroppedImg[g_DroppedImgHead], MAX_PATH, "%s", path);
    g_DroppedImgHead = (g_DroppedImgHead + 1) % P2DS_DROPPED_IMG_MAX;
    if (g_DroppedImgCount < P2DS_DROPPED_IMG_MAX) ++g_DroppedImgCount;
}

// 截断到最后一个合法 UTF-8 字符边界(历史里可能残留被截断的回复——非法 UTF-8
// 随请求发回服务端会 HTTP 400; 2026-08-20 实测: 一条坏轮次会让之后所有提问 400)
void TruncateInvalidUtf8(char* s) {
    size_t i = 0;
    while (s[i]) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        int len;
        if (c < 0x80) len = 1;
        else if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        else { s[i] = 0; return; }
        for (int k = 1; k < len; ++k) {
            if (s[i + k] == 0 || (static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) {
                s[i] = 0;
                return;
            }
        }
        i += len;
    }
}

// 若整个文本是同一段内容重复 k 次(如 X X X), 只保留一份(模型重复输出循环;
// 不折叠会让历史自我强化, 2026-08-20 实测)
void CollapseWholeRepeat(char* s) {
    size_t n = strlen(s);
    for (int k = 3; k >= 2; --k) {
        if (n % k != 0 || n == 0) continue;
        size_t seg = n / k;
        bool ok = true;
        for (int i = 1; i < k && ok; ++i) {
            if (memcmp(s, s + seg * i, seg) != 0) ok = false;
        }
        if (ok) {
            s[seg] = 0;
            return;
        }
    }
}

// 折叠连续相同的段落(以换行分隔), 只保留第一段
void CollapseRepeatedParagraphs(char* s) {
    char prev[2048];
    prev[0] = 0;
    char* dst = s;
    char* src = s;
    bool first = true;
    while (*src) {
        char para[2048];
        size_t j = 0;
        while (src[j] && src[j] != '\n' && j + 1 < sizeof(para)) {
            para[j] = src[j];
            ++j;
        }
        para[j] = 0;
        bool same = (prev[0] != 0) && (strcmp(prev, para) == 0);
        if (!same) {
            if (!first) *dst++ = '\n';
            memcpy(dst, para, j);
            dst += j;
            snprintf(prev, sizeof(prev), "%s", para);
            first = false;
        }
        src += j;
        while (*src == '\n') ++src;
    }
    *dst = 0;
}

// 生成新会话文件名 conv_YYYYMMDD_HHMMSS.txt(本地时间; 同秒重名加 _2/_3 后缀).
// 识图模式用 conv_vision_YYYYMMDD_HHMMSS.txt 前缀(2026-08-23 用户要求: 看图模式的
// 对话独立成文件, 与普通模式互不混写)
void MakeSessionName(char* out, size_t cap) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    const char* prefix = g_AutoPlayMode ? "conv_autoplay_"
                          : (g_VisionMode ? "conv_vision_" : "conv_");
    for (int attempt = 0; ; ++attempt) {
        char name[64];
        if (attempt == 0) {
            snprintf(name, sizeof(name), "%s%04d%02d%02d_%02d%02d%02d.txt",
                     prefix, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
                     st.wSecond);
        } else {
            snprintf(name, sizeof(name), "%s%04d%02d%02d_%02d%02d%02d_%d.txt",
                     prefix, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
                     st.wSecond, attempt + 1);
        }
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s\\%s", g_ConvDir, name);
        FILE* probe = fopen(path, "rb");
        if (!probe) {   // 不存在: 名字可用
            snprintf(out, cap, "%s", name);
            return;
        }
        fclose(probe);
    }
}

// 追加到内存轮次(满则丢最旧; 旧轮次仍保留在文件里)
// 2026-11-14 (v0.5.0): 到顶时一次性丢一整批(g_DropBatch), 不是每轮丢 1 条.
// 原因: 服务端前缀缓存要求请求头部的消息序列完全一致, 每轮丢 1 条会让缓存前缀
// 轮轮作废(命中率归零, 输入按原价计费); 批量丢则连续 8 轮前缀稳定, 缓存能命中
void AddTurnToMemory(const Turn& t) {
    if (g_TurnCount >= g_WindowLimit) {
        const int drop = (g_WindowLimit > g_DropBatch) ? g_DropBatch : (g_WindowLimit - 1);
        for (int i = 0; i < drop; ++i) RememberDroppedImage(g_Turns[i].image);   // 这批图不用再留
        g_TurnsDropped += drop;   // 记账: 调用方据此知道自己附过的内容是否已滚出窗口
        memmove(&g_Turns[0], &g_Turns[drop], sizeof(Turn) * (g_WindowLimit - drop));
        g_TurnCount = g_WindowLimit - drop;
    }
    g_Turns[g_TurnCount++] = t;
}

// 第两百零八轮: 实现在下面(正文按行写 + 行首 '[' 转义), 这里先声明.
static void WriteBodyLines(FILE* f, const char* text);

// 追加一个完整 [turn] 块到当前会话文件; 无当前文件则先创建新文件
bool AppendTurnToFile(const Turn& t) {
    if (!g_ConvDir[0]) return false;
    if (!g_SessionFile[0]) {
        MakeSessionName(g_SessionFile, sizeof(g_SessionFile));
    }
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\%s", g_ConvDir, g_SessionFile);
    FILE* f = fopen(path, "ab");
    if (!f) return false;
    fprintf(f, "[turn]\n");
    fprintf(f, "time=%s\n", t.time);
    fprintf(f, "level=%s\n", t.level);
    if (t.player[0]) fprintf(f, "player=%s\n", t.player);
    fprintf(f, "[user]\n");
    WriteBodyLines(f, t.user);
    fprintf(f, "[assistant]\n");
    WriteBodyLines(f, t.assistant);
    fclose(f);
    return true;
}

// 第两百零八轮: 正文按行写, 行首 '[' 之前补一个空格.
// 加载端是按整行匹配 [turn]/[user]/[assistant] 的, 正文里出现这样一行(<<R:>> 读回来的
// 文件内容、模型自己复述标记)会把历史切断 —— 重启后那一轮之后的内容全丢.
static void WriteBodyLines(FILE* f, const char* text) {
    const char* p = (text && text[0]) ? text : "";
    for (;;) {
        const char* nl = strchr(p, '\n');
        const size_t seg = nl ? static_cast<size_t>(nl - p) : strlen(p);
        if (seg == 0 && !nl) break;   // 结尾不补空行(与旧写端一致)
        if (seg > 0 && p[0] == '[') fputc(' ', f);
        if (seg > 0) fwrite(p, 1, seg, f);
        fputc('\n', f);
        if (!nl) break;
        p = nl + 1;
    }
}

// 追加一份笔记到当前会话文件(append-only; 加载时最后一份生效).
// 行首的 '[' 前面补一个空格: 否则模型写出 "[turn]" 这样的行会被解析器当成块标记,
// 后面的笔记整段丢失.
bool AppendNotesToFile(const char* notes, int folded) {
    if (!g_ConvDir[0] || !notes || !notes[0]) return false;
    if (!g_SessionFile[0]) MakeSessionName(g_SessionFile, sizeof(g_SessionFile));
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\%s", g_ConvDir, g_SessionFile);
    FILE* f = fopen(path, "ab");
    if (!f) return false;
    fprintf(f, "[summary]\n");
    // 折叠轮数显式落盘: 不能靠"数块数 x 每批轮数"推断 —— 会话文件是 append-only, 块数乘以每批
    // 轮数会超过文件里的轮次数, 窗口被算成 0(玩家 m02647: 浮层看起来是空对话).
    fprintf(f, "folded=%d\n", folded > 0 ? folded : 0);
    const char* p = notes;
    while (*p) {
        const char* nl = strchr(p, '\n');
        const size_t seg = nl ? static_cast<size_t>(nl - p) : strlen(p);
        if (seg > 0) {
            if (p[0] == '[') fputc(' ', f);
            fwrite(p, 1, seg, f);
        }
        fputc('\n', f);
        if (!nl) break;
        p = nl + 1;
    }
    fclose(f);
    return true;
}

// 把当前保留清单整份追加进会话文件(append-only, 加载时最后一份生效).
// 为什么整份重写而不是单条追加: 模型可能 DROPKEEP 修剪, 单条追加无法表达"删掉".
bool AppendKeepsToFile() {
    if (!g_ConvDir[0]) return false;
    if (!g_SessionFile[0]) MakeSessionName(g_SessionFile, sizeof(g_SessionFile));
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\%s", g_ConvDir, g_SessionFile);
    FILE* f = fopen(path, "ab");
    if (!f) return false;
    fprintf(f, "[kept]\n");
    for (int i = 0; i < g_KeepCount; ++i) {
        fprintf(f, "%s\t%s\n", g_KeepPath[i], g_KeepWhy[i]);
    }
    fclose(f);
    return true;
}

// 解析一个会话文件, 把最后 maxTurns 个完整轮次放进 out(返回轮次数)
int LoadSessionFile(const char* path, Turn* out, int maxTurns) {
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    // 行缓冲: 现在单轮 user 上限 160 KB, 一行最长可能就是一整份文件; 放栈上会吃掉渲染线程栈,
    // 所以 static. 缓冲比 P2DS_TURN_USER_MAX 更大, 长行才不会被 fgets 切成几段(切了会多出换行)
    static char line[P2DS_TURN_USER_MAX + 4096];
    int count = 0;
    // 第两百零八轮: 表满之后按环形写, 收尾只重排一次. 以前是每多一轮就 memmove 一次
    // (sizeof(Turn) 约 189 KB x 79 = 14.9 MB), 会话文件 append-only ⇒ 玩越久启动越慢.
    Turn* reorder = nullptr;
    int  ringNext = 0;
    int totalTurns = 0;      // 文件里读到过多少完整轮次(环形只留最近 maxTurns, 这个不截)
    int foldedInFile  = 0;   // [summary] 块首行 folded= 记的累计折叠轮数(老文件没有该行, 保持 0)
    bool hasTurn = false;   // 当前块是否已读到 [turn]
    bool inNotes = false;   // 正在读 [summary] 块(到下一个 [turn] 结束)
    bool inKept = false;    // 正在读 [kept] 块(重要截图清单, 到下一个块标记结束)
    int  section = 0;       // 0=元数据 1=user 2=assistant
    // static: Turn 现在约 160 KB(单轮 user 上限抬到 160 KB, 见 P2DS_TURN_USER_MAX),
    // 放栈上会把渲染线程的栈按掉一大截; 这个函数只在启动/换档时跑一次, 不重入
    static Turn cur;
    memset(&cur, 0, sizeof(cur));

    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;

        if (strcmp(line, "[summary]") == 0) {
            // 笔记块: 覆盖式(最后一份生效), 不属于任何轮次
            inNotes = true;
            inKept = false;
            g_Notes[0] = 0;
            continue;
        }
        if (strcmp(line, "[kept]") == 0) {
            // 重要截图清单: 覆盖式(最后一份生效), 一行 "路径<TAB>说明"
            inKept = true;
            inNotes = false;
            g_KeepCount = 0;
            continue;
        }
        if (inKept) {
            if (strcmp(line, "[turn]") != 0) {
                char* tab = strchr(line, '\t');
                if (tab && g_KeepCount < P2DS_KEEP_MAX) {
                    *tab = 0;
                    snprintf(g_KeepPath[g_KeepCount], sizeof(g_KeepPath[0]), "%s", line);
                    snprintf(g_KeepWhy[g_KeepCount], sizeof(g_KeepWhy[0]), "%s", tab + 1);
                    ++g_KeepCount;
                }
                continue;
            }
            inKept = false;
        }
        if (inNotes && strcmp(line, "[turn]") != 0) {
            // 块首行是 folded=<累计折叠轮数>(2026-12-03 起); 老文件没有这行 ⇒ foldedInFile 保持 0, 不裁窗口
            if (g_Notes[0] == 0 && strncmp(line, "folded=", 7) == 0) {
                foldedInFile = atoi(line + 7);
                if (foldedInFile < 0) foldedInFile = 0;
                continue;
            }
            size_t curLen = strlen(g_Notes);
            if (curLen + n + 2 < sizeof(g_Notes)) {
                if (curLen > 0) g_Notes[curLen++] = '\n';
                memcpy(g_Notes + curLen, line, n + 1);
            }
            continue;
        }
        inNotes = false;
        if (strcmp(line, "[turn]") == 0) {
            // 上一块收尾: user 与 assistant 都非空才算完整轮次;
            // 入库前清洗非法 UTF-8(旧版本写入的截断内容)
            if (hasTurn && cur.user[0] && cur.assistant[0]) {
                TruncateInvalidUtf8(cur.user);
                TruncateInvalidUtf8(cur.assistant);
                CollapseWholeRepeat(cur.assistant);        // 洗掉历史上的三遍回复
                CollapseRepeatedParagraphs(cur.assistant);
                if (count == maxTurns) {
                    memmove(&out[0], &out[1], sizeof(Turn) * (maxTurns - 1));
                    count = maxTurns - 1;
                }
                out[count++] = cur;
                ++totalTurns;
            }
            memset(&cur, 0, sizeof(cur));
            hasTurn = true;
            section = 0;
            continue;
        }
        if (!hasTurn) continue;

        // 第两百零八轮: 元数据只在 section 0(还没进正文)时认 —— 否则正文里一行
        // "time=..." / "level=..." / "player=..." 会被当成元数据改写这一轮的记录.
        if (section == 0 && strncmp(line, "time=", 5) == 0) {
            snprintf(cur.time, sizeof(cur.time), "%s", line + 5);
        } else if (section == 0 && strncmp(line, "level=", 6) == 0) {
            snprintf(cur.level, sizeof(cur.level), "%s", line + 6);
        } else if (section == 0 && strncmp(line, "player=", 7) == 0) {
            snprintf(cur.player, sizeof(cur.player), "%s", line + 7);   // 旧文件无此行, 保持空
        } else if (strcmp(line, "[user]") == 0) {
            section = 1;
        } else if (strcmp(line, "[assistant]") == 0) {
            section = 2;
        } else if (section == 1) {
            // 用户发言或智能体工具结果: 可能多行(工具结果 = 前缀 + 文件内容), 按行拼回.
            // 写端在行首 '[' 前补过空格(见 WriteBodyLines), 这里原样剥掉(只挪指针, 零拷贝).
            const char* body = line;
            size_t add = n;
            if (add >= 2 && body[0] == ' ' && body[1] == '[') { ++body; --add; }
            size_t curLen = strlen(cur.user);
            if (curLen + add + 2 < sizeof(cur.user)) {
                if (curLen > 0) cur.user[curLen++] = '\n';
                memcpy(cur.user + curLen, body, add);
                cur.user[curLen + add] = 0;
            }
        } else if (section == 2) {
            // 回复多行拼回(超出容量丢弃)
            const char* body = line;
            if (body[0] == ' ' && body[1] == '[') ++body;
            size_t curLen = strlen(cur.assistant);
            size_t add = strlen(body);
            if (curLen + add + 2 < sizeof(cur.assistant)) {
                if (curLen > 0) cur.assistant[curLen++] = '\n';
                memcpy(cur.assistant + curLen, body, add + 1);
            }
        }
    }
    if (hasTurn && cur.user[0] && cur.assistant[0]) {
        TruncateInvalidUtf8(cur.user);
        TruncateInvalidUtf8(cur.assistant);
        CollapseWholeRepeat(cur.assistant);
        CollapseRepeatedParagraphs(cur.assistant);
        if (count < maxTurns) {
            out[count++] = cur;
        } else if (reorder || (reorder = static_cast<Turn*>(malloc(sizeof(Turn) * maxTurns))) != nullptr) {
            out[ringNext] = cur;
            ringNext = (ringNext + 1) % maxTurns;
        } else {
            // 分配失败(几乎不可能): 退回老路径, 慢但正确
            memmove(&out[0], &out[1], sizeof(Turn) * (maxTurns - 1));
            out[maxTurns - 1] = cur;
        }
        ++totalTurns;
    }
    // 2026-12-03 (玩家 m02596「退出游戏重进时压缩相关内容不见了, 再说话又整理一遍」):
    // 会话文件是 append-only —— 被笔记覆盖掉的旧轮次**仍然在文件里**, 所以加载时要把文件里
    // 记的折叠轮数扣掉, 否则重进游戏后窗口又回到满 48 轮, 下一句话立刻触发一次重复整理。
    // 折叠数只认 [summary] 块首行的 folded=, 不按块数推断: 块数乘以每批轮数会超过文件里的
    // 轮次数, 窗口被算成 0, 浮层就空了(玩家 m02647)。老文件没有该行 ⇒ folded=0 ⇒ 不裁
    // (行为与旧版一致; 升级后第一次整理起才有显式折叠数写入)。
    // 环形写入收尾: 按时间顺序重排一次(整段只搬一次内存)
    if (reorder) {
        if (ringNext > 0) {
            memcpy(reorder, &out[ringNext], sizeof(Turn) * (maxTurns - ringNext));
            memcpy(&reorder[maxTurns - ringNext], &out[0], sizeof(Turn) * ringNext);
            memcpy(&out[0], reorder, sizeof(Turn) * maxTurns);
        }
        free(reorder);
        reorder = nullptr;
    }
    const int folded = foldedInFile;
    int keep = totalTurns - folded;
    if (keep < 0) keep = 0;
    if (keep > maxTurns) keep = maxTurns;
    if (keep > count) keep = count;
    if (keep < count) {
        memmove(&out[0], &out[count - keep], sizeof(Turn) * keep);
        count = keep;
    }
    g_TurnsDropped = folded;   // 状态行/日志里的"已丢"与文件保持一致
    g_FoldedTurns  = folded;   // 下一次整理在这个数上累加
    fclose(f);
    return count;
}

// 找最新会话文件(按最后写入时间), 文件名写进 out; 无则返回 false.
// 模式隔离(2026-08-23): 识图模式只看 conv_vision_*; 普通模式只看 conv_* 并
// 排除 conv_vision_*(两种模式的会话文件共存, 互不读取)
bool FindNewestSession(char* out, size_t cap) {
    char pattern[MAX_PATH];
    if (g_AutoPlayMode) {
        snprintf(pattern, sizeof(pattern), "%s\\conv_autoplay_*.txt", g_ConvDir);
    } else if (g_VisionMode) {
        snprintf(pattern, sizeof(pattern), "%s\\conv_vision_*.txt", g_ConvDir);
    } else {
        snprintf(pattern, sizeof(pattern), "%s\\conv_*.txt", g_ConvDir);
    }
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return false;

    bool found = false;
    FILETIME newest = {0, 0};
    char name[64] = {0};
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (!g_VisionMode && !g_AutoPlayMode &&
            (strncmp(fd.cFileName, "conv_vision_", 12) == 0 ||
             strncmp(fd.cFileName, "conv_autoplay_", 14) == 0)) continue;
        if (CompareFileTime(&fd.ftLastWriteTime, &newest) > 0) {
            newest = fd.ftLastWriteTime;
            snprintf(name, sizeof(name), "%s", fd.cFileName);
            found = true;
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);

    if (found) snprintf(out, cap, "%s", name);
    return found;
}

} // namespace

bool Init(const char* convDir, bool visionMode, bool autoplayMode, bool forceNew) {
    g_TurnCount = 0;
    // 模式决定窗口/丢批(第两百零五轮之四): autoplay 48/12, 其余 80/32.
    // 这里是唯一切换点 —— 进 autoplay / 回普通会话 / 换识图模式都要过 Init.
    SetWindow(autoplayMode ? P2DS_AUTO_MAX_TURNS : P2DS_MAX_TURNS,
              autoplayMode ? P2DS_AUTO_DROP_BATCH : P2DS_DROP_BATCH);
    g_TurnsDropped = 0;
    g_FoldedTurns = 0;
    g_HasPending = false;
    g_SessionFile[0] = 0;
    if (!convDir || !convDir[0]) return false;
    snprintf(g_ConvDir, sizeof(g_ConvDir), "%s", convDir);
    g_VisionMode = visionMode;    // 必须先于 MakeSessionName/FindNewestSession 设置
    g_AutoPlayMode = autoplayMode;   // 同上(2026-08-24)

    // 2026-08-29: forceNew = 跳过加载旧会话(StartAutoPlay 用)——每次开启
    // autoplay 都从全新空会话开始, 旧 conv_autoplay_* 文件保留为存档
    // (旧实现是删文件, 历史直接丢失; 用户要求"不读取但保存")
    g_Notes[0] = 0;   // 换会话 = 笔记随会话走(由 LoadSessionFile 里的 [summary] 恢复)
    g_KeepCount = 0;  // 重要截图清单同理(由 [kept] 块恢复)
    char name[64];
    if (!forceNew && FindNewestSession(name, sizeof(name))) {
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s\\%s", g_ConvDir, name);
        g_TurnCount = LoadSessionFile(path, g_Turns, g_WindowLimit);   // 按当前模式的窗口上限载入(之四)
        snprintf(g_SessionFile, sizeof(g_SessionFile), "%s", name);
        // 2026-12-03: 加载后一行摘要 —— 窗口轮数应当 = 文件轮数 - 每块 [summary] 记下的 folded=,
        // 重进游戏后若这里又显示 48 轮, 说明"还原被丢轮次"没生效(下一句话会立刻再整理).
        ConsoleMsg("P2DS: history loaded: %d turns, folded %d, notes %d bytes, keeps %d, window %d/%d (%s)\n",
                   g_TurnCount, g_TurnsDropped, static_cast<int>(strlen(g_Notes)), g_KeepCount,
                   g_WindowLimit, g_DropBatch, autoplayMode ? "autoplay" : "normal");
    } else {
        ConsoleMsg("P2DS: no %s chat history yet (new session on first reply)\n",
                   autoplayMode ? "autoplay" : (visionMode ? "vision" : "text"));
    }
    return true;
}

int TurnCount() {
    return g_TurnCount;
}

int TurnsDropped() {
    return g_TurnsDropped;
}

int WindowLimit() {
    return g_WindowLimit;
}

int DropBatch() {
    return g_DropBatch;
}

void SetWindow(int maxTurns, int dropBatch) {
    if (maxTurns < 4) maxTurns = 4;
    if (maxTurns > P2DS_MAX_TURNS) maxTurns = P2DS_MAX_TURNS;
    if (dropBatch < 1) dropBatch = 1;
    if (dropBatch >= maxTurns) dropBatch = maxTurns - 1;
    g_WindowLimit = maxTurns;
    g_DropBatch = dropBatch;
}

const Turn* GetTurn(int index) {
    if (index < 0 || index >= g_TurnCount) return nullptr;
    return &g_Turns[index];
}

bool BeginTurn(const char* metaTime, const char* metaLevel, const char* metaPlayer,
               const char* user, const char* image) {
    memset(&g_Pending, 0, sizeof(g_Pending));
    snprintf(g_Pending.time, sizeof(g_Pending.time), "%s", metaTime ? metaTime : "");
    snprintf(g_Pending.level, sizeof(g_Pending.level), "%s", metaLevel ? metaLevel : "");
    snprintf(g_Pending.player, sizeof(g_Pending.player), "%s", metaPlayer ? metaPlayer : "");
    snprintf(g_Pending.user, sizeof(g_Pending.user), "%s", user ? user : "");
    // v0.6.0: 记住本轮挂的图(只在内存; 不写会话文件, 见 Turn::image 注释)
    snprintf(g_Pending.image, sizeof(g_Pending.image), "%s", image ? image : "");
    TruncateInvalidUtf8(g_Pending.user);   // 工具结果可能被上层截断, 防非法 UTF-8 入史(400)
    g_HasPending = true;
    return true;
}

// 记录一条"工具结果轮次"(无模型回复; 用于工具轮次上限兜底):
// user = 工具结果(关卡描述等), assistant = 固定 ASCII 标记.
// 标记文本恒定 => 后续请求前缀逐字节稳定, 上下文缓存可命中.
bool RecordToolResult(const char* metaTime, const char* metaLevel, const char* metaPlayer,
                      const char* toolResult) {
    static Turn t;   // 同上: 约 160 KB, 别放栈上
    memset(&t, 0, sizeof(t));
    snprintf(t.time, sizeof(t.time), "%s", metaTime ? metaTime : "");
    snprintf(t.level, sizeof(t.level), "%s", metaLevel ? metaLevel : "");
    snprintf(t.player, sizeof(t.player), "%s", metaPlayer ? metaPlayer : "");
    snprintf(t.user, sizeof(t.user), "%s", toolResult ? toolResult : "");
    TruncateInvalidUtf8(t.user);
    snprintf(t.assistant, sizeof(t.assistant), "%s", "[agent tool result recorded]");
    AddTurnToMemory(t);
    if (!AppendTurnToFile(t)) {
        ConsoleMsg("P2DS: WARNING: failed to append tool result turn\n");
    }
    return true;
}

bool CompleteTurn(const char* assistant) {
    if (!g_HasPending) return false;
    snprintf(g_Pending.assistant, sizeof(g_Pending.assistant), "%s", assistant ? assistant : "");
    TruncateInvalidUtf8(g_Pending.assistant);   // 防截断尾部进入文件与历史
    AddTurnToMemory(g_Pending);
    if (!AppendTurnToFile(g_Pending)) {
        ConsoleMsg("P2DS: WARNING: failed to append turn to %s\n", g_SessionFile);
    }
    g_HasPending = false;
    return true;
}

const char* Notes() {
    return g_Notes;
}

int KeepCount() {
    return g_KeepCount;
}

const char* KeepPath(int index) {
    if (index < 0 || index >= g_KeepCount) return "";
    return g_KeepPath[index];
}

const char* KeepWhy(int index) {
    if (index < 0 || index >= g_KeepCount) return "";
    return g_KeepWhy[index];
}

bool AddKeep(const char* path, const char* why) {
    if (!path || !path[0]) return false;
    for (int i = 0; i < g_KeepCount; ++i) {   // 同一张图只留一条(重复标记只是换说明)
        if (_stricmp(g_KeepPath[i], path) == 0) {
            snprintf(g_KeepWhy[i], sizeof(g_KeepWhy[i]), "%s", why ? why : "");
            TruncateInvalidUtf8(g_KeepWhy[i]);
            AppendKeepsToFile();
            return true;
        }
    }
    if (g_KeepCount >= P2DS_KEEP_MAX) {   // 满了先丢最早的(模型自己在笔记轮还能修剪)
        RememberDroppedImage(g_KeepPath[0]);   // 被挤掉的图不再必要(若仍有轮次引用它, UI 侧会跳过)
        for (int i = 1; i < g_KeepCount; ++i) {
            memcpy(g_KeepPath[i - 1], g_KeepPath[i], sizeof(g_KeepPath[i]));
            memcpy(g_KeepWhy[i - 1], g_KeepWhy[i], sizeof(g_KeepWhy[i]));
        }
        --g_KeepCount;
    }
    snprintf(g_KeepPath[g_KeepCount], sizeof(g_KeepPath[g_KeepCount]), "%s", path);
    snprintf(g_KeepWhy[g_KeepCount], sizeof(g_KeepWhy[g_KeepCount]), "%s", why ? why : "");
    TruncateInvalidUtf8(g_KeepWhy[g_KeepCount]);
    ++g_KeepCount;
    AppendKeepsToFile();
    return true;
}

bool DropKeep(int index) {
    if (index < 0 || index >= g_KeepCount) return false;
    RememberDroppedImage(g_KeepPath[index]);   // 主动修剪掉的图也可以回收了(下面会把数组左移)
    for (int i = index + 1; i < g_KeepCount; ++i) {
        memcpy(g_KeepPath[i - 1], g_KeepPath[i], sizeof(g_KeepPath[i]));
        memcpy(g_KeepWhy[i - 1], g_KeepWhy[i], sizeof(g_KeepWhy[i]));
    }
    --g_KeepCount;
    g_KeepPath[g_KeepCount][0] = 0;
    g_KeepWhy[g_KeepCount][0] = 0;
    AppendKeepsToFile();
    return true;
}

// 取一条"图已离开视野"的路径(取走即前进; 没有则 nullptr). 返回的指针指向环形队列内部,
// 调用方要马上拷走(下一次登记可能覆盖这个槽).
const char* NextDroppedImage() {
    if (g_DroppedImgCount <= 0) return nullptr;
    const int idx = (g_DroppedImgHead - g_DroppedImgCount + P2DS_DROPPED_IMG_MAX) % P2DS_DROPPED_IMG_MAX;
    --g_DroppedImgCount;
    return g_DroppedImg[idx];
}

bool CompleteTurnAsNotes(const char* notes, int coverTurns) {
    if (!g_HasPending) return false;
    // 第两百零六轮: 覆盖多少轮由调用方说(换关压缩 = 整个窗口); 缺省按常规丢批.
    int cover = (coverTurns < 0) ? g_DropBatch : coverTurns;
    if (cover > g_TurnCount) cover = g_TurnCount;
    if (cover < 0) cover = 0;
    snprintf(g_Notes, sizeof(g_Notes), "%s", notes ? notes : "");
    TruncateInvalidUtf8(g_Notes);   // 截断在半个字符上会让之后每次请求都 400
    g_HasPending = false;           // 这一轮只是整理笔记, 不进对话历史
    // 这一块笔记覆盖掉的最旧轮数累计(窗口里不足一批时不记, 免得文件与内存对不上)
    const int foldedAfter = g_FoldedTurns + cover;
    if (!AppendNotesToFile(g_Notes, foldedAfter)) {
        ConsoleMsg("P2DS: WARNING: failed to append notes to %s\n", g_SessionFile);
    }
    // 笔记已经覆盖了最旧的 cover 轮, 现在把它们丢出窗口
    if (cover > 0) {
        for (int i = 0; i < cover; ++i) RememberDroppedImage(g_Turns[i].image);   // 已被笔记覆盖
        g_TurnsDropped += cover;
        g_FoldedTurns = foldedAfter;
        memmove(&g_Turns[0], &g_Turns[cover],
                sizeof(Turn) * (g_TurnCount - cover));
        g_TurnCount -= cover;
    }
    return true;
}

void CancelPending() {
    g_HasPending = false;
}

void Clear() {
    for (int i = 0; i < g_TurnCount; ++i) RememberDroppedImage(g_Turns[i].image);   // 清空前把旧图排进回收
    for (int i = 0; i < g_KeepCount; ++i) RememberDroppedImage(g_KeepPath[i]);
    g_Notes[0] = 0;   // 清空上下文 = 这次的笔记也作废(旧会话文件里还留着)
    g_KeepCount = 0;  // 重要截图也清掉(它们的轮次已经不在了, 留着会指向旧会话)
    g_TurnCount = 0;
    g_TurnsDropped = 0;
    g_FoldedTurns = 0;
    g_HasPending = false;
    g_SessionFile[0] = 0;   // 下次写入开新会话文件; 旧文件保留为存档
}

const char* SessionFile() {
    return g_SessionFile;
}

} // namespace p2dshist
