#include "pch.h"
#include "FileAgent.hpp"
#include "Console.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstring>

// ============================================================================
// FileAgent 实现 -- 见 FileAgent.hpp 的协议说明.
// 设计原则: 命令执行结果由调用方(P2dsUI)作为新用户轮次追加进对话历史,
// 因此文件操作天然成为历史的一部分(追加式, 前缀缓存稳定).
// ============================================================================

namespace p2dsagent {
namespace {

char g_FilesDir[MAX_PATH] = {0};   // p2ds_content\files\    (可读可写沙盒)
char g_LevelDir[MAX_PATH] = {0};   // p2ds_content\level_description\ (只读)
char g_ShotDir[MAX_PATH]  = {0};   // p2ds_content\screenshots\    (只读, <<SEE:>> 识图用)
const size_t kMaxFileSize = 8192;

// <<SEE:>> 挂起(2026-08-23): 网络识别是异步的, 这里只登记待读图片;
// P2dsUI 在 ProcessCommands 返回后取走(TakePendingSee), 启动视觉请求
char s_SeePendingPath[MAX_PATH] = {0};
char s_SeePendingName[80] = {0};

// 控制台命令执行(由 P2dsUI 注入): engineClient + 两条执行通道
//   g_ConsoleExecChecked   = IVEngineClient::ClientCmd(虚表 7, 带 FCVAR 检查)
//   g_ConsoleExecUnchecked = IVEngineClient::ExecuteClientCmd(虚表 104, 无 FCVAR
//                            检查, 与玩家控制台输入同路径, map/changelevel 可用)
void* g_EngineClient = nullptr;
FnConsoleExec g_ConsoleExecChecked = nullptr;
FnConsoleExec g_ConsoleExecUnchecked = nullptr;
FnScreenshotNameProvider g_ShotNameProvider = nullptr;   // 截图实际文件名提供者(2026-08-23)
const size_t kMaxCmdLen = 512;     // 控制台命令文本长度上限

// 上一条已执行的控制台命令(跨轮记忆): 模型看不到命令文字输出, 会倾向"重复执行
// 确认效果"(2026-08-22 用户实测: 一次任务连发三条命令/重复执行). 检测到与上一条
// 完全相同的命令时, 在结果反馈里追加警告, 打断这种循环. Init 时清空.
char s_LastExecCmd[kMaxCmdLen + 1] = {0};

// 截断到最后一个合法 UTF-8 字符边界: 文件读满/结果拼满时截断点可能落在
// 多字节字符中间, 非法 UTF-8 若进入历史会随请求发回服务端导致 HTTP 400
// (2026-08-20 实测教训, 与 ChatHistory::TruncateInvalidUtf8 同款)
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

// 文件名合法性: 非空、无路径分隔符/危险字符、无 ".."、长度 <= 64.
// 额外禁止控制台/脚本解析器的特殊字符: 单双引号、括号、分号、逗号、
// 尖括号、竖线等 —— 这些字符若进文件名, 命令文本经游戏控制台传参时会被
// 拆断/误解析(引号分组、分号分隔命令、逗号参数分隔), 导致工具调用失败.
bool ValidName(const char* name) {
    if (!name || !name[0]) return false;
    size_t len = strlen(name);
    if (len > 64) return false;
    if (strstr(name, "..")) return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(name[i]);
        if (c < 32) return false;
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '\'' || c == '(' || c == ')' || c == ';' ||
            c == ',' || c == '<' || c == '>' || c == '|') return false;
    }
    return true;
}

void MakePath(const char* name, char* out, size_t cap) {
    snprintf(out, cap, "%s\\%s", g_FilesDir, name);
}

void MakeLevelPath(const char* name, char* out, size_t cap) {
    snprintf(out, cap, "%s\\%s", g_LevelDir, name);
}

// 追加文本到 result(带长度保护)
void AppendResult(char* out, size_t cap, const char* fmt, ...) {
    size_t cur = strlen(out);
    if (cur + 1 >= cap) return;
    va_list args;
    va_start(args, fmt);
    cur += static_cast<size_t>(vsnprintf(out + cur, cap - cur, fmt, args));
    va_end(args);
}

void DoRead(const char* name, char* result, size_t cap) {
    if (!ValidName(name)) {
        AppendResult(result, cap, "[读取失败] 非法文件名: %s\n", name);
        return;
    }
    char path[MAX_PATH];
    MakePath(name, path, sizeof(path));
    FILE* f = fopen(path, "rb");
    if (!f) {
        AppendResult(result, cap, "[读取失败] 文件不存在: %s\n", name);
        return;
    }
    char buf[kMaxFileSize];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    TruncateInvalidUtf8(buf);   // 文件可能恰好满 8KB, 截断点避免劈开多字节字符
    AppendResult(result, cap, "[文件 %s 的内容]\n%s\n", name, buf);
    ConsoleMsg("P2DS: agent read %s (%d bytes)\n", name, static_cast<int>(n));
}

// 只读关卡描述: 文件名与地图名一致(如 sp_a1_intro1.txt).
// 兼容: AI 可能漏写 .txt(如 <<RL:sp_a1_intro1>>), 无扩展名时自动补上再读取.
void DoReadLevel(const char* name, char* result, size_t cap) {
    char fixed[80];
    if (name && name[0]) {
        size_t len = strlen(name);
        if (len >= 5 && _stricmp(name + len - 4, ".bsp") == 0) {
            // 2026-08-29: AI 可能直接拿元数据 level 当文件名(旧会话/旧日志里
            // level 曾带 .bsp 后缀), 剥掉再补 .txt——否则读 sp_a1_intro1.bsp.txt
            // 不存在. (g_CurLevelName 现在已统一剥 .bsp, 这是旧数据的双保险)
            snprintf(fixed, sizeof(fixed), "%.*s.txt", static_cast<int>(len - 4), name);
        } else if (len >= 4 && strcmp(name + len - 4, ".txt") == 0) {
            snprintf(fixed, sizeof(fixed), "%s", name);        // 已带 .txt, 直接读
        } else {
            snprintf(fixed, sizeof(fixed), "%s.txt", name);    // 缺扩展名, 补上
        }
    } else {
        fixed[0] = 0;
    }
    if (!ValidName(fixed)) {
        AppendResult(result, cap, "[读取失败] 非法文件名: %s\n", name);
        return;
    }
    char path[MAX_PATH];
    MakeLevelPath(fixed, path, sizeof(path));
    FILE* f = fopen(path, "rb");
    if (!f) {
        AppendResult(result, cap, "[读取失败] 关卡描述不存在: %s\n", name);
        return;
    }
    char buf[kMaxFileSize];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    TruncateInvalidUtf8(buf);
    AppendResult(result, cap, "[关卡 %s 的描述]\n%s\n", fixed, buf);
    ConsoleMsg("P2DS: agent read level desc %s (%d bytes)\n", fixed, static_cast<int>(n));
}

// 识图(<<SEE:>>, 2026-08-23): 校验文件名 -> 在 screenshots\ 下定位图片.
// 扩展名规则(2026-08-23 用户询问 .png 后修正):
//   - 名字里带扩展名(如 xx.png / xx.jpg / xx.jpeg)-> 按字面找, 支持手动放的 png;
//   - .tga 直接拒绝: 视觉模型不支持 TGA, 提示改用 jpeg 截图;
//   - 无扩展名 -> 自动补 .jpg 再试 .tga(与 p2ds_screenshot 输出一致).
// 定位后登记挂起(真正的视觉识别由 P2dsUI/P2dsNet 异步执行), 这里只返回占位结果;
// 描述回来后由 P2dsUI 追加进结果再继续追问.
// 注: 一条回复里多张 <<SEE:>> 时 v1 只读最后一张(简化, 见 TakePendingSee).
void DoSee(const char* name, char* result, size_t cap) {
    if (!ValidName(name)) {
        AppendResult(result, cap, "[识图失败] 非法文件名: %s\n", name);
        return;
    }
    const char* dot = strrchr(name, '.');
    bool isTga = dot && _stricmp(dot, ".tga") == 0;
    if (isTga) {
        // TGA 是游戏纹理格式, 视觉模型吃不了; 直接提示重截, 别浪费一次 API 调用
        AppendResult(result, cap,
                     "[识图失败] TGA 截图视觉模型不支持, 请用 p2ds_screenshot 重新截图(jpeg 格式)\n");
        return;
    }
    char path[MAX_PATH];
    char foundPath[MAX_PATH] = {0};
    if (dot) {
        // 带扩展名(任意, 常见 .jpg/.jpeg/.png): 按字面找
        snprintf(path, sizeof(path), "%s\\%s", g_ShotDir, name);
        FILE* probe = fopen(path, "rb");
        if (probe) {
            fclose(probe);
            snprintf(foundPath, sizeof(foundPath), "%s", path);
        }
    } else {
        // 无扩展名: 自动补(与 p2ds_screenshot 输出一致)
        static const char* kExts[] = {".jpg", ".tga"};
        for (int i = 0; i < 2; ++i) {
            snprintf(path, sizeof(path), "%s\\%s%s", g_ShotDir, name, kExts[i]);
            FILE* probe = fopen(path, "rb");
            if (probe) {
                fclose(probe);
                snprintf(foundPath, sizeof(foundPath), "%s", path);
                break;
            }
        }
    }
    if (!foundPath[0]) {
        AppendResult(result, cap,
                     "[识图失败] 截图不存在: %s(如果刚发过截图命令, 请等截图完成"
                     "(结果里带实际文件名)后再发 <<SEE:>>, 不要同一轮里截完就看)\n",
                     name);
        return;
    }
    // 显示名: 去掉扩展名(描述入史时更好读)
    char disp[80];
    snprintf(disp, sizeof(disp), "%s", name);
    if (dot) disp[dot - name] = 0;
    snprintf(s_SeePendingPath, sizeof(s_SeePendingPath), "%s", foundPath);
    snprintf(s_SeePendingName, sizeof(s_SeePendingName), "%s", disp);
    AppendResult(result, cap, "[截图中] 图片 %s 已交给视觉模型, 描述稍后返回\n", disp);
    ConsoleMsg("P2DS: agent see requested: %s\n", foundPath);
}

void DoWrite(const char* name, const char* content) {
    char path[MAX_PATH];
    MakePath(name, path, sizeof(path));
    FILE* f = fopen(path, "wb");
    if (!f) {
        ConsoleMsg("P2DS: agent write failed (%s)\n", name);
        return;
    }
    fwrite(content, 1, strlen(content), f);
    fclose(f);
    ConsoleMsg("P2DS: agent wrote %s (%d bytes)\n", name, static_cast<int>(strlen(content)));
}

// 拒绝明显的危险命令: 单独一个 quit/exit/restart(去首尾空白后精确匹配).
// 复合命令(如 "sv_cheats 1; noclip")与带参数命令不拦, 由系统提示词约束模型.
bool IsDangerousCmd(const char* cmd) {
    const char* p = cmd;
    while (*p == ' ' || *p == '\t') ++p;
    static const char* kDanger[] = {"quit", "exit", "restart"};
    for (size_t i = 0; i < sizeof(kDanger) / sizeof(kDanger[0]); ++i) {
        size_t len = strlen(kDanger[i]);
        if (strncmp(p, kDanger[i], len) == 0 &&
            (p[len] == 0 || p[len] == ' ' || p[len] == '\t')) {
            return true;
        }
    }
    return false;
}

// 执行游戏控制台命令. 命令文本不是文件名: 引号/括号/分号/逗号是控制台语法
// 的一部分(引号分组、分号分隔多条命令), 必须原样传给引擎, 不做字符过滤.
// 只做长度限制与危险命令防护.
bool DoExec(const char* cmd, char* result, size_t cap) {
    if (!cmd || !cmd[0]) {
        AppendResult(result, cap, "[执行失败] 命令为空\n");
        return false;
    }
    if (strlen(cmd) > kMaxCmdLen) {
        AppendResult(result, cap, "[执行失败] 命令过长(超过 %d 字符)\n",
                     static_cast<int>(kMaxCmdLen));
        return false;
    }
    if (IsDangerousCmd(cmd)) {
        AppendResult(result, cap, "[执行失败] 危险命令已拒绝: %s\n", cmd);
        return false;
    }
    if (!g_EngineClient || !g_ConsoleExecUnchecked) {
        AppendResult(result, cap, "[执行失败] 控制台执行器未注入(引擎客户端不可用)\n");
        return false;
    }
    // 优先 ExecuteClientCmd(无 FCVAR_CLIENTCMD_CAN_EXECUTE 检查, 与玩家输入
    // 同路径): map/changelevel 等受保护命令可执行; ClientCmd 路径会拦截它们
    // ("FCVAR_CLIENTCMD_CAN_EXECUTE prevented running command: map").
    g_ConsoleExecUnchecked(g_EngineClient, cmd);
    bool repeated = (s_LastExecCmd[0] != 0 && strcmp(s_LastExecCmd, cmd) == 0);
    snprintf(s_LastExecCmd, sizeof(s_LastExecCmd), "%s", cmd);
    AppendResult(result, cap, "[已执行控制台命令] %s\n", cmd);
    // 截图命令特殊处理(2026-08-23): 把实际生成的文件名附进结果——重名会自动加
    // _1/_2 序号, 模型看不到控制台, 不知道真实名字, 后续 <<SEE:>> 会读错文件
    if (strncmp(cmd, "p2ds_screenshot", 15) == 0 && g_ShotNameProvider) {
        const char* shot = g_ShotNameProvider();
        if (shot && shot[0]) {
            AppendResult(result, cap, "(实际文件名: %s)\n", shot);
        }
    }
    if (repeated) {
        // 打断"重复执行确认效果"的循环(模型看不到命令输出, 会误以为没生效)
        AppendResult(result, cap,
                     "(注意: 这条命令与上一轮执行过的命令完全相同, 已再次执行. "
                     "你看不到命令文字输出是设计如此, 不要为确认效果重复执行; "
                     "如果玩家任务已经完成, 请直接给出最终回答, 不要再执行命令.)\n");
    }
    ConsoleMsg("P2DS: agent exec console cmd: %s%s\n", cmd,
               repeated ? " (repeat)" : "");
    return true;
}

} // namespace

bool Init(const char* contentDir) {
    g_FilesDir[0] = 0;
    g_LevelDir[0] = 0;
    g_ShotDir[0] = 0;
    s_LastExecCmd[0] = 0;   // 新会话: 清空重复命令记忆
    s_SeePendingPath[0] = 0;
    s_SeePendingName[0] = 0;
    if (!contentDir || !contentDir[0]) return false;
    snprintf(g_FilesDir, sizeof(g_FilesDir), "%s\\files", contentDir);
    snprintf(g_LevelDir, sizeof(g_LevelDir), "%s\\level_description", contentDir);
    snprintf(g_ShotDir, sizeof(g_ShotDir), "%s\\screenshots", contentDir);
    CreateDirectoryA(g_FilesDir, nullptr);   // 已存在则忽略
    CreateDirectoryA(g_LevelDir, nullptr);
    CreateDirectoryA(g_ShotDir, nullptr);    // 截图目录(2026-08-23)
    // (2026-08-22 简洁控制台: 目录两行打印已移除)
    return true;
}

bool TakePendingSee(char* pathOut, size_t pathCap, char* nameOut, size_t nameCap) {
    if (!s_SeePendingPath[0]) return false;
    snprintf(pathOut, pathCap, "%s", s_SeePendingPath);
    snprintf(nameOut, nameCap, "%s", s_SeePendingName);
    s_SeePendingPath[0] = 0;
    s_SeePendingName[0] = 0;
    return true;
}

void SetScreenshotNameProvider(FnScreenshotNameProvider fn) {
    g_ShotNameProvider = fn;
}

void SetConsoleExec(void* engineClient, FnConsoleExec execChecked,
                    FnConsoleExec execUnchecked) {
    g_EngineClient = engineClient;
    g_ConsoleExecChecked = execChecked;
    g_ConsoleExecUnchecked = execUnchecked;
    // (2026-08-22 简洁控制台: 注入成功打印已移除; 双通道状态见 p2ds_ui_status)
}

int ProcessCommands(const char* reply, char* result, size_t cap) {
    result[0] = 0;
    if (!reply) return 0;
    int count = 0;
    size_t total = strlen(reply);
    size_t pos = 0;
    s_SeePendingPath[0] = 0;   // 每轮命令扫描前清空 <<SEE:>> 挂起(只登记本轮)

    while (pos < total) {
        // 取一行(去掉行尾)
        size_t lineStart = pos;
        size_t lineEnd = pos;
        while (lineEnd < total && reply[lineEnd] != '\n' && reply[lineEnd] != '\r') ++lineEnd;
        size_t lineLen = lineEnd - lineStart;
        pos = lineEnd;
        while (pos < total && (reply[pos] == '\n' || reply[pos] == '\r')) ++pos;

        char line[1024];   // 行缓冲: <<C: 命令最长 512 + 前缀, 必须够大
        size_t n = (lineLen < sizeof(line) - 1) ? lineLen : sizeof(line) - 1;
        memcpy(line, reply + lineStart, n);
        line[n] = 0;

        if (strncmp(line, "<<SEE:", 6) == 0) {
            // 识图(2026-08-23): 定位截图并登记挂起, 网络识别异步执行
            char name[80];
            snprintf(name, sizeof(name), "%s", line + 6);
            size_t nl = strlen(name);
            while (nl > 0 && (name[nl - 1] == '>' || name[nl - 1] == ' ')) name[--nl] = 0;
            DoSee(name, result, cap);
            ++count;
        } else if (strncmp(line, "<<RL:", 5) == 0) {
            // 注意: 必须先匹配 RL 再匹配 R(RL 以 R 为前缀)
            char name[80];
            snprintf(name, sizeof(name), "%s", line + 5);
            size_t nl = strlen(name);
            while (nl > 0 && (name[nl - 1] == '>' || name[nl - 1] == ' ')) name[--nl] = 0;
            DoReadLevel(name, result, cap);
            ++count;
        } else if (strncmp(line, "<<R:", 4) == 0) {
            char name[80];
            snprintf(name, sizeof(name), "%s", line + 4);
            size_t nl = strlen(name);
            while (nl > 0 && (name[nl - 1] == '>' || name[nl - 1] == ' ')) name[--nl] = 0;
            DoRead(name, result, cap);
            ++count;
        } else if (strncmp(line, "<<C:", 4) == 0) {
            // 控制台命令: 取 <<C: 之后到行尾的内容, 剥掉结尾的 >>(命令文本本身
            // 的引号/括号/分号/逗号等控制台语法字符全部保留, 原样传给引擎)
            char cmd[kMaxCmdLen + 1];
            snprintf(cmd, sizeof(cmd), "%s", line + 4);
            size_t cl = strlen(cmd);
            while (cl > 0 && (cmd[cl - 1] == '>' || cmd[cl - 1] == ' ')) cmd[--cl] = 0;
            DoExec(cmd, result, cap);
            ++count;
        } else if (strncmp(line, "<<W:", 4) == 0) {
            char name[80];
            snprintf(name, sizeof(name), "%s", line + 4);
            size_t nl = strlen(name);
            while (nl > 0 && (name[nl - 1] == '>' || name[nl - 1] == ' ')) name[--nl] = 0;
            // 收集内容直到 <<E>>
            char content[kMaxFileSize];
            size_t used = 0;
            bool closed = false;
            while (pos < total) {
                size_t s2 = pos;
                size_t e2 = pos;
                while (e2 < total && reply[e2] != '\n' && reply[e2] != '\r') ++e2;
                size_t l2 = e2 - s2;
                pos = e2;
                while (pos < total && (reply[pos] == '\n' || reply[pos] == '\r')) ++pos;
                if (l2 == 4 && memcmp(reply + s2, "<<E>>", 4) == 0) {
                    closed = true;
                    break;
                }
                if (used + l2 + 2 < sizeof(content)) {
                    if (used > 0) content[used++] = '\n';
                    memcpy(content + used, reply + s2, l2);
                    used += l2;
                }
            }
            content[used] = 0;
            if (ValidName(name)) {
                DoWrite(name, content);
                AppendResult(result, cap, "[已写入文件 %s (%d 字节)]\n", name,
                             static_cast<int>(used));
            } else {
                AppendResult(result, cap, "[写入失败] 非法文件名: %s\n", name);
            }
            ++count;
            if (!closed) break;   // 没找到 <<E>>, 停止继续扫描
        }
    }
    return count;
}

} // namespace p2dsagent
