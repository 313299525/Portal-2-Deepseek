char g_MapList[4096] = {0};      // 逗号分隔的地图名(超出 4096 字节就截断)
int  g_MapCount = 0;
bool g_MapListBuilt = false;

// 追加一个地图名(同名跳过, 满了放弃)
bool AppendMapName(const char* name) {
    if (!name || !name[0]) return false;
    const size_t nl = strlen(name);
    const char* p = g_MapList;
    while (*p) {
        const char* e = strchr(p, 0x2c);
        const size_t len = e ? static_cast<size_t>(e - p) : strlen(p);
        if (len == nl && strncmp(p, name, nl) == 0) return false;   // 已存在
        if (!e) break;
        p = e + 1;
    }
    size_t cur = strlen(g_MapList);
    const size_t add = cur ? nl + 1 : nl;
    if (cur + add + 1 >= sizeof(g_MapList)) return false;
    if (cur) g_MapList[cur++] = 0x2c;
    memcpy(g_MapList + cur, name, nl);
    g_MapList[cur + nl] = 0;
    ++g_MapCount;
    return true;
}

// 扫一个目录下的 *.bsp 文件名(去扩展名)
void ScanMapsInDir(const char* dir) {
    char pattern[MAX_PATH];
    snprintf(pattern, sizeof(pattern), "%s\\*.bsp", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        char stem[128];
        snprintf(stem, sizeof(stem), "%s", fd.cFileName);
        char* dot = strrchr(stem, 0x2e);
        if (dot) *dot = 0;
        AppendMapName(stem);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

// 扫 portal2\maps + portal2_dlc1/2/3\maps(整个进程只扫一次)
void BuildMapList() {
    if (g_MapListBuilt) return;
    g_MapListBuilt = true;
    g_MapList[0] = 0;
    g_MapCount = 0;
    char exe[MAX_PATH] = {0};
    if (GetModuleFileNameA(nullptr, exe, MAX_PATH) == 0) return;
    char* slash = strrchr(exe, 0x5c);
    if (!slash) return;
    *slash = 0;                                   // ...\Portal 2\portal2(DLL 所在目录)
    char dir[MAX_PATH];
    snprintf(dir, sizeof(dir), "%s\\maps", exe);
    ScanMapsInDir(dir);
    static const char* kDlc[3] = { "portal2_dlc1", "portal2_dlc2", "portal2_dlc3" };
    for (int i = 0; i < 3; ++i) {
        snprintf(dir, sizeof(dir), "%s\\..\\%s\\maps", exe, kDlc[i]);
        ScanMapsInDir(dir);
    }
}

// 把清单落盘给 AI 用 <<R:available_maps.txt>> 读(启动时写一次, 覆盖旧的)
void WriteMapListFile() {
    BuildMapList();
    if (g_MapCount <= 0) return;
    char dir[MAX_PATH];
    snprintf(dir, sizeof(dir), "%s\\files", g_ContentDir);
    CreateDirectoryA(dir, nullptr);
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\available_maps.txt", dir);
    FILE* f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "// 官方可用地图名(启动时扫描 portal2\\maps 与 portal2_dlc1/2/3\\maps, 不含 workshop)\n");
    fprintf(f, "// 切图: <<C:changelevel 地图名>>\n%s\n", g_MapList);
    fclose(f);
}

// 释放内嵌的关卡描述到 p2ds_content\level_description\:
//   - 数据来自构建期内嵌的 kP2dsLevelFiles(gen_levels.ps1 从 assets\level_description 生成);
//   - 与 system_prompt 同策略: 文件已存在则不覆盖(用户可自行编辑运行时版本);
//   - AI 通过 FileAgent 的 <<RL:文件名>> 按地图名只读这些文件.
// 释放内嵌关卡描述到 level_description 目录(缺失才写, 不覆盖用户编辑版).
// sync=true: **同步写**全部缺失文件(Update Prompts 用——玩家点按钮等结果,
// 删除后必须立即重建); sync=false(默认): 同步只做存在性检查(毫秒级),
// 缺失文件改由 PollLevelWrite 后台分帧补写——2026-08-29 用户实测首次加载
// (目录被清后)同步写 116 个文件会被 Windows Defender 逐个扫描, plugin_load
// 卡约 1 秒; 后台写让加载瞬间返回, 写入摊到约 30 帧完成(每帧 4 个).
// (默认参数只在本定义处给出——本函数无前向声明, 全文件调用点都在定义之后)
void ReleaseLevelDescriptions(bool sync = false) {
    char dir[MAX_PATH];
    snprintf(dir, sizeof(dir), "%s\\level_description", g_ContentDir);
    CreateDirectoryA(dir, nullptr);
    if (sync) {
        int written = 0, kept = 0, failed = 0;
        for (int i = 0; i < kP2dsLevelFileCount; ++i) {
            char path[MAX_PATH];
            snprintf(path, sizeof(path), "%s\\%s", dir, kP2dsLevelFiles[i].name);
            FILE* f = fopen(path, "rb");
            if (f) {
                fclose(f);
                ++kept;   // 已存在(可能被用户编辑过), 不覆盖
                continue;
            }
            f = fopen(path, "wb");
            if (f) {
                fwrite(kP2dsLevelFiles[i].content, 1, strlen(kP2dsLevelFiles[i].content), f);
                fclose(f);
                ++written;
            } else {
                ++failed;
                ConsoleMsg("P2DS: WARNING: cannot write level desc %s (errno=%d)\n",
                           kP2dsLevelFiles[i].name, errno);
            }
        }
        return;
    }
    // 后台路径: 同步检查存在性(116 次 fopen 只读, 毫秒级), 有缺失则置
    // g_LevelWritePending, 由 PollLevelWrite 每帧补写
    g_LevelWritePending = false;
    g_LevelWriteNext = 0;
    g_LevelWriteWritten = 0;
    g_LevelWriteKept = 0;
    g_LevelWriteFailed = 0;
    for (int i = 0; i < kP2dsLevelFileCount; ++i) {
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s\\%s", dir, kP2dsLevelFiles[i].name);
        FILE* f = fopen(path, "rb");
        if (f) {
            fclose(f);
            ++g_LevelWriteKept;
        }
    }
    if (g_LevelWriteKept < kP2dsLevelFileCount) {
        g_LevelWritePending = true;
    }
}

// 每帧补写缺失的关卡描述(挂 PollChat 无条件路径, 2026-08-29):
// 每帧最多写 4 个文件, 把 116 个文件的一次性写盘 + Defender 扫描摊到约 30 帧;
// 幂等: 写前复查存在(用户可能手动创建/Update Prompts 已同步写过), 已存在则
// 计 kept 跳过; 全部补齐后打印汇总. 卸载时未写完则放弃(Shutdown 清标志),
// 下次加载继续补(补写对任何场景无害, 不影响 UI/对话).
void PollLevelWrite() {
    if (!g_LevelWritePending) return;
    int n = 0;
    while (g_LevelWriteNext < kP2dsLevelFileCount && n < 4) {
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s\\level_description\\%s",
                 g_ContentDir, kP2dsLevelFiles[g_LevelWriteNext].name);
        FILE* f = fopen(path, "rb");
        if (f) {
            fclose(f);
            ++g_LevelWriteKept;
        } else {
            f = fopen(path, "wb");
            if (f) {
                fwrite(kP2dsLevelFiles[g_LevelWriteNext].content, 1,
                       strlen(kP2dsLevelFiles[g_LevelWriteNext].content), f);
                fclose(f);
                ++g_LevelWriteWritten;
            } else {
                ++g_LevelWriteFailed;
                ConsoleMsg("P2DS: WARNING: cannot write level desc %s (errno=%d)\n",
                           kP2dsLevelFiles[g_LevelWriteNext].name, errno);
            }
        }
        ++g_LevelWriteNext;
        ++n;
    }
    if (g_LevelWriteNext >= kP2dsLevelFileCount) {
        g_LevelWritePending = false;
    }
}

// 释放 autoplay 系统提示词到运行时目录(2026-08-24, 用户要求):
// 与主 system_prompt.txt 的"已存在则不覆盖"策略**相反**——autoplay 提示词
// 每次插件加载都**无条件覆盖**(内嵌版总是最新; 它是开发中的功能, 不需要玩家
// 自定义, 避免旧运行时文件让新协议一直不生效). 内嵌数组由 gen_prompt.ps1
// 从 assets\prompt\system_prompt_autoplay.txt 生成(kP2dsSystemPromptAutoplay).
void ReleaseAutoplayPrompt() {
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\system_prompt_autoplay.txt", g_ContentDir);
    FILE* f = fopen(path, "wb");
    if (f) {
        fwrite(kP2dsSystemPromptAutoplay, 1, strlen(kP2dsSystemPromptAutoplay), f);
        fclose(f);
    } else {
        ConsoleMsg("P2DS: WARNING: cannot write autoplay prompt (errno=%d)\n", errno);
    }
}

// 释放参考资料到 p2ds_content\files\(2026-11-17, 第八十四轮):
// 关卡清单 / 指令手册 / Portal 2 结构常识这类"体积大、不必每轮常驻"的内容不再整段写进
// 系统提示词, 而是拆成独立 txt, 由 AI 按需 <<R:文件名>> 读(单文件必须 < 16 KB,
// 见 FileAgent.cpp 的 kMaxFileSize)。内嵌数组由 gen_prompt.ps1 从 assets\prompt\ref\*.txt 生成。
// 与 autoplay 提示词同策略: 每次加载都**无条件覆盖**(内嵌版即最新, 玩家不需要改这些参考文档)。
// 只有 3 个文件, 同步写即可(不像 116 个关卡描述那样需要分帧补写)。
void ReleaseRefDocs() {
    char dir[MAX_PATH];
    snprintf(dir, sizeof(dir), "%s\\files", g_ContentDir);
    CreateDirectoryA(dir, nullptr);
    int written = 0, failed = 0;
    for (int i = 0; i < kP2dsRefFileCount; ++i) {
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s\\%s", dir, kP2dsRefFiles[i].name);
        FILE* f = fopen(path, "wb");
        if (f) {
            fwrite(kP2dsRefFiles[i].content, 1, strlen(kP2dsRefFiles[i].content), f);
            fclose(f);
            ++written;
        } else {
            ++failed;
            ConsoleMsg("P2DS: WARNING: cannot write ref doc %s (errno=%d)\n",
                       kP2dsRefFiles[i].name, errno);
        }
    }
}
