#include "pch.h"
#include "ChatHistory.hpp"
#include "Console.hpp"

#include <cstdio>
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

// 识图模式(2026-08-23): true = 会话文件用 conv_vision_* 前缀, 与普通文本对话隔离
bool g_VisionMode = false;
bool g_AutoPlayMode = false;   // 自动游玩模式: conv_autoplay_* 独立会话(2026-08-24)

// 进行中的轮次(提问已冻结, 回复未回)
bool g_HasPending = false;
Turn g_Pending;

char g_SessionFile[64] = {0};   // 仅文件名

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
// 2026-11-14 (v0.5.0): 到顶时一次性丢 P2DS_DROP_BATCH 条, 不是每轮丢 1 条.
// 原因: 服务端前缀缓存要求请求头部的消息序列完全一致, 每轮丢 1 条会让缓存前缀
// 轮轮作废(命中率归零, 输入按原价计费); 批量丢则连续 8 轮前缀稳定, 缓存能命中
void AddTurnToMemory(const Turn& t) {
    if (g_TurnCount >= P2DS_MAX_TURNS) {
        const int drop = (P2DS_MAX_TURNS > P2DS_DROP_BATCH) ? P2DS_DROP_BATCH
                                                            : (P2DS_MAX_TURNS - 1);
        g_TurnsDropped += drop;   // 记账: 调用方据此知道自己附过的内容是否已滚出窗口
        memmove(&g_Turns[0], &g_Turns[drop], sizeof(Turn) * (P2DS_MAX_TURNS - drop));
        g_TurnCount = P2DS_MAX_TURNS - drop;
    }
    g_Turns[g_TurnCount++] = t;
}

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
    fprintf(f, "[user]\n%s\n", t.user);
    fprintf(f, "[assistant]\n");
    // 回复按行写(解析时按行重新拼回)
    const char* p = t.assistant;
    while (*p) {
        const char* nl = strchr(p, '\n');
        size_t seg = nl ? (size_t)(nl - p) : strlen(p);
        if (seg > 0) fwrite(p, 1, seg, f);
        fputc('\n', f);
        if (!nl) break;
        p = nl + 1;
    }
    fclose(f);
    return true;
}

// 解析一个会话文件, 把最后 maxTurns 个完整轮次放进 out(返回轮次数)
int LoadSessionFile(const char* path, Turn* out, int maxTurns) {
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    char line[17000];   // 行缓冲: user 单行最长可接近 16384(关卡描述一行), 必须够大
    int count = 0;
    bool hasTurn = false;   // 当前块是否已读到 [turn]
    int  section = 0;       // 0=元数据 1=user 2=assistant
    Turn cur;
    memset(&cur, 0, sizeof(cur));

    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;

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
            }
            memset(&cur, 0, sizeof(cur));
            hasTurn = true;
            section = 0;
            continue;
        }
        if (!hasTurn) continue;

        if (strncmp(line, "time=", 5) == 0) {
            snprintf(cur.time, sizeof(cur.time), "%s", line + 5);
        } else if (strncmp(line, "level=", 6) == 0) {
            snprintf(cur.level, sizeof(cur.level), "%s", line + 6);
        } else if (strncmp(line, "player=", 7) == 0) {
            snprintf(cur.player, sizeof(cur.player), "%s", line + 7);   // 旧文件无此行, 保持空
        } else if (strcmp(line, "[user]") == 0) {
            section = 1;
        } else if (strcmp(line, "[assistant]") == 0) {
            section = 2;
        } else if (section == 1) {
            // 用户发言或智能体工具结果: 可能多行(工具结果 = 前缀 + 文件内容), 按行拼回;
            // 单行发言(玩家输入)同样原样还原, 与写端 fprintf("[user]\n%s\n") 完全一致
            size_t curLen = strlen(cur.user);
            size_t add = n;
            if (curLen + add + 2 < sizeof(cur.user)) {
                if (curLen > 0) cur.user[curLen++] = '\n';
                memcpy(cur.user + curLen, line, add + 1);
            }
        } else if (section == 2) {
            // 回复多行拼回(超出容量丢弃)
            size_t curLen = strlen(cur.assistant);
            size_t add = strlen(line);
            if (curLen + add + 2 < sizeof(cur.assistant)) {
                if (curLen > 0) cur.assistant[curLen++] = '\n';
                memcpy(cur.assistant + curLen, line, add + 1);
            }
        }
    }
    if (hasTurn && cur.user[0] && cur.assistant[0]) {
        TruncateInvalidUtf8(cur.user);
        TruncateInvalidUtf8(cur.assistant);
        CollapseWholeRepeat(cur.assistant);
        CollapseRepeatedParagraphs(cur.assistant);
        if (count == maxTurns) {
            memmove(&out[0], &out[1], sizeof(Turn) * (maxTurns - 1));
            count = maxTurns - 1;
        }
        out[count++] = cur;
    }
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
    g_TurnsDropped = 0;
    g_HasPending = false;
    g_SessionFile[0] = 0;
    if (!convDir || !convDir[0]) return false;
    snprintf(g_ConvDir, sizeof(g_ConvDir), "%s", convDir);
    g_VisionMode = visionMode;    // 必须先于 MakeSessionName/FindNewestSession 设置
    g_AutoPlayMode = autoplayMode;   // 同上(2026-08-24)

    // 2026-08-29: forceNew = 跳过加载旧会话(StartAutoPlay 用)——每次开启
    // autoplay 都从全新空会话开始, 旧 conv_autoplay_* 文件保留为存档
    // (旧实现是删文件, 历史直接丢失; 用户要求"不读取但保存")
    char name[64];
    if (!forceNew && FindNewestSession(name, sizeof(name))) {
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s\\%s", g_ConvDir, name);
        g_TurnCount = LoadSessionFile(path, g_Turns, P2DS_MAX_TURNS);
        snprintf(g_SessionFile, sizeof(g_SessionFile), "%s", name);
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
    Turn t;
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

void CancelPending() {
    g_HasPending = false;
}

void Clear() {
    g_TurnCount = 0;
    g_TurnsDropped = 0;
    g_HasPending = false;
    g_SessionFile[0] = 0;   // 下次写入开新会话文件; 旧文件保留为存档
}

const char* SessionFile() {
    return g_SessionFile;
}

} // namespace p2dshist
