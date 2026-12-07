// ============================================================================
// 14c Scene 情境系统(第百五十轮起): 「条件组合 -> 动作列表」
//
// 玩家 m02593 起的规划, 定名"情境 / Scene", 命令前缀 p2ds_scene_*(m02631).
// 设计草案见 docs\情境系统·设计草案.md; 本文件只实现第一版:
//   - 条件: zone(立方体进出) / map(指定地图) / timer(after|every) /
//           look(yaw 区间或朝向精灵) / speed(above|below|still)
//   - 动作: cmd(控制台命令) / sprite(显隐·换贴图) / warp(传送精灵)
//           ai / hud / walkto 第一版未接, 命令里会明确拒绝(见 SceneParseAction)
//   - 存盘: p2ds_content\scenes\<地图名>.p2sc(二进制, 一图一文件)
//
// 三条硬约束(来自设计草案):
//   1. 求值只在服务器帧(GameFrame -> p2dsui::SceneTick), 绝不在绘制帧执行命令.
//   2. 暂停(simulating=false)整轮跳过, 冷却与延迟按游戏时间推进.
//   3. 动作一律先进待执行队列, 由服务器帧逐个消费, 不在求值循环里直接 exec.
//
// 条件语义(重要): 每个条件是"电平", 不是"脉冲" ——
//   zone enter = 玩家此刻在盒内; zone exit = 玩家此刻在盒外(离开时电平从真变假).
//   timer after N = 进图已过 N 秒(之后持续为真); timer every N = 每 N 秒里有一小段为真.
//   look = 当前视角落在区间内; speed still N = 已连续静止 N 秒.
//   整条情境在"条件组合(all/any)从假变真的那一拍"触发一次, 并由 refireMs 限流.
// ============================================================================

const int kSceneMax      = 16;      // 每张图最多几条情境
const int kSceneCondMax  = 6;       // 一条情境最多几个条件
const int kSceneActMax   = 12;      // 一条情境最多几个动作
const int kScenePendMax  = 64;      // 待执行动作队列深度
const int kSceneTickHz   = 20;      // 求值频率
const int kSceneRunPerTick = 4;     // 每拍最多执行几个动作
const int kSceneNameLen  = 40;
const int kSceneTextLen  = 160;
const int kSceneErrLen   = 96;

enum SceneCondKind {
    SC_ZONE  = 1,
    SC_MAP   = 2,
    SC_TIMER = 3,
    SC_LOOK  = 4,
    SC_SPEED = 5,
};

enum SceneActKind {
    SA_CMD    = 1,
    SA_SPRITE = 2,
    SA_WARP   = 3,
    SA_AI     = 4,      // 第一版未接
    SA_HUD    = 5,      // 第一版未接
    SA_WALKTO = 6,      // 第一版未接
};

struct SceneCond {
    int   kind;
    // zone
    int   edge;                 // 0 = enter, 1 = exit
    // map / timer / look / speed
    char  map[64];
    int   timerMode;            // 0 = after, 1 = every
    float seconds;
    float yawLo;
    float yawHi;
    int   lookSprite;           // 1 = 朝向精灵而不是 yaw 区间
    int   speedMode;            // 0 = above, 1 = below, 2 = still
    float value;
};

struct SceneAction {
    int   kind;
    char  text[kSceneTextLen];
    float delaySec;
    int   firesMax;             // 0 = 不限
    int   firesDone;
};

struct SceneDef {
    char        name[kSceneNameLen];
    int         enabled;
    int         mode;           // 0 = all, 1 = any
    int         maxTriggers;    // 0 = 不限
    int         refireMs;
    int         delayMs;
    int         zoneSet;        // bit0 = 角点 A 已记, bit1 = 角点 B 已记
    float       zoneA[3];
    float       zoneB[3];
    int         condCount;
    SceneCond   conds[kSceneCondMax];
    int         actCount;
    SceneAction acts[kSceneActMax];
};

struct SceneRuntime {
    int       fired;            // 本局已触发次数
    long long lastFireUs;
    long long stillSinceUs;     // speed still 的计时起点
    int       prevAll;          // 上一拍的条件组合结果
    char      lastError[kSceneErrLen];
};

struct ScenePending {
    int       used;
    int       scene;
    int       act;
    long long dueUs;
};

SceneDef     g_Scenes[kSceneMax];
SceneRuntime g_SceneRt[kSceneMax];
ScenePending g_ScenePend[kScenePendMax];

int       g_SceneCount    = 0;
char      g_SceneMap[64]  = { 0 };      // 这份配置属于哪张图(空 = 还没加载)
long long g_SceneLevelUs  = 0;          // 进图/载入配置的时刻
long long g_SceneNextEvalUs = 0;        // 下一次求值的时刻(20 Hz 节流)
int       g_SceneLastFired  = -1;       // 最近触发的是哪一条(列表里标一下)
bool      g_SceneDirty      = false;    // 有改动还没写盘(照路线文件的做法: 只存内存, 手动 save)

// ---- 小工具 ----------------------------------------------------------------

bool SceneNameValid(const char* name) {
    if (!name || !name[0]) return false;
    if (strlen(name) >= (size_t)kSceneNameLen) return false;
    for (const char* p = name; *p; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c < 0x20 || c == 0x7F) return false;
        if (c >= 0x80) continue;                                  // 中文等 UTF-8 多字节
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-' ||
                        c == '.' || c == '(' || c == ')';
        if (!ok) return false;
    }
    return true;
}

int SceneFind(const char* name) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < g_SceneCount; ++i) {
        if (_stricmp(g_Scenes[i].name, name) == 0) return i;
    }
    return -1;
}

void SceneSetError(int si, const char* fmt, ...) {
    if (si < 0 || si >= kSceneMax) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_SceneRt[si].lastError, sizeof(g_SceneRt[si].lastError), fmt, ap);
    va_end(ap);
}

// ---- 存盘: p2ds_content\scenes\<地图名>.bin ------------------------------

const char kSceneMagic[4] = { 'P', '2', 'S', 'C' };
const int  kSceneVersion  = 1;

struct SceneFileHeader {
    char  magic[4];
    int   version;
    int   count;
    char  map[64];
};

bool SceneDir(char* out, size_t cap, bool create) {
    out[0] = 0;
    if (!g_ContentDir[0]) return false;
    snprintf(out, cap, "%s\\scenes", g_ContentDir);
    if (create) CreateDirectoryA(out, nullptr);
    return true;
}

bool SceneFileNameExt(const char* map, const char* ext, char* out, size_t cap) {
    out[0] = 0;
    if (!map || !map[0]) return false;
    char clean[64];
    size_t n = 0;
    for (const char* p = map; *p && n + 1 < sizeof(clean); ++p) {
        const char c = *p;
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-';
        clean[n++] = ok ? c : '_';
    }
    clean[n] = 0;
    if (n == 0) return false;
    char dir[MAX_PATH];
    if (!SceneDir(dir, sizeof(dir), true)) return false;
    snprintf(out, cap, "%s\\%s.%s", dir, clean, ext);
    return true;
}

// 当前格式的后缀: 与文件头 magic "P2SC" 对齐(玩家 m02911 说 .bin 看不出是什么)
bool SceneFileName(const char* map, char* out, size_t cap) {
    return SceneFileNameExt(map, "p2sc", out, cap);
}

void SceneMarkDirty() {
    g_SceneDirty = true;
}

bool SceneSaveNow(bool verbose) {
    if (!g_SceneMap[0]) return false;
    char file[MAX_PATH];
    if (!SceneFileName(g_SceneMap, file, sizeof(file))) return false;
    char tmp[MAX_PATH];
    snprintf(tmp, sizeof(tmp), "%s.tmp", file);
    FILE* f = nullptr;
    if (fopen_s(&f, tmp, "wb") != 0 || !f) {
        if (verbose) ConsoleMsg("P2DS: scene: save: cannot write %s\n", tmp);
        return false;
    }
    SceneFileHeader hdr;
    std::memset(&hdr, 0, sizeof(hdr));
    for (int i = 0; i < 4; ++i) hdr.magic[i] = kSceneMagic[i];
    hdr.version = kSceneVersion;
    hdr.count   = g_SceneCount;
    snprintf(hdr.map, sizeof(hdr.map), "%s", g_SceneMap);
    bool ok = fwrite(&hdr, sizeof(hdr), 1, f) == 1;
    if (ok && g_SceneCount > 0) {
        ok = fwrite(g_Scenes, sizeof(SceneDef), (size_t)g_SceneCount, f) == (size_t)g_SceneCount;
    }
    fclose(f);
    if (!ok) {
        DeleteFileA(tmp);
        if (verbose) ConsoleMsg("P2DS: scene: save: writing %s failed, nothing was replaced\n", file);
        return false;
    }
    DeleteFileA(file);
    if (!MoveFileA(tmp, file)) {
        DeleteFileA(tmp);
        if (verbose) ConsoleMsg("P2DS: scene: save: cannot rename %s (err %lu)\n", file, GetLastError());
        return false;
    }
    g_SceneDirty = false;
    // 旧版存的是 .bin: 已经写成新的 .p2sc 了, 把过期的那份删掉, 否则下次还得靠回退读旧数据
    char oldFile[MAX_PATH];
    if (SceneFileNameExt(g_SceneMap, "bin", oldFile, sizeof(oldFile)) && DeleteFileA(oldFile)) {
        if (verbose) ConsoleMsg("P2DS: scene: removed the old .bin copy (%s)\n", oldFile);
    }
    if (verbose) ConsoleMsg("P2DS: scene: saved %d scene(s) to %s\n", g_SceneCount, file);
    return true;
}

void SceneResetRuntime() {
    std::memset(g_SceneRt, 0, sizeof(g_SceneRt));
    std::memset(g_ScenePend, 0, sizeof(g_ScenePend));
    g_SceneLastFired = -1;
}

bool SceneLoadForMap(const char* map, bool verbose) {
    if (g_SceneDirty) {
        // 照路线文件的做法: 内存里的改动不自动写盘, 换图/重载就会丢 —— 但必须说一声.
        ConsoleMsg("P2DS: scene: WARNING: unsaved changes on %s were dropped "
                   "(use p2ds_scene_save before you leave the map)\n",
                   g_SceneMap[0] ? g_SceneMap : "(the previous map)");
        g_SceneDirty = false;
    }
    g_SceneCount = 0;
    std::memset(g_Scenes, 0, sizeof(g_Scenes));
    SceneResetRuntime();
    snprintf(g_SceneMap, sizeof(g_SceneMap), "%s", (map && map[0]) ? map : "");
    g_SceneLevelUs = NowQpcUs();
    if (!g_SceneMap[0]) return false;
    char file[MAX_PATH];
    if (!SceneFileName(g_SceneMap, file, sizeof(file))) return false;
    FILE* f = nullptr;
    bool legacy = false;
    if (fopen_s(&f, file, "rb") != 0 || !f) {
        // 旧版存的是 <map>.p2sc: 还读得到就照读, 下次存盘会改写成 .p2sc
        char oldFile[MAX_PATH];
        if (SceneFileNameExt(g_SceneMap, "bin", oldFile, sizeof(oldFile)) &&
            fopen_s(&f, oldFile, "rb") == 0 && f) {
            snprintf(file, sizeof(file), "%s", oldFile);
            legacy = true;
        }
    }
    if (!f) {
        if (verbose) ConsoleMsg("P2DS: scene: no config for this map yet (%s)\n", file);
        return false;
    }
    SceneFileHeader hdr;
    if (fread(&hdr, sizeof(hdr), 1, f) != 1 ||
        hdr.magic[0] != 'P' || hdr.magic[1] != '2' || hdr.magic[2] != 'S' ||
        hdr.magic[3] != 'C' || hdr.version != kSceneVersion) {
        fclose(f);
        ConsoleMsg("P2DS: scene: %s is not a scene file of this version, ignored\n", file);
        return false;
    }
    int n = hdr.count;
    if (n < 0) n = 0;
    if (n > kSceneMax) n = kSceneMax;
    if (n > 0 && fread(g_Scenes, sizeof(SceneDef), (size_t)n, f) != (size_t)n) {
        fclose(f);
        g_SceneCount = 0;
        ConsoleMsg("P2DS: scene: %s is truncated, nothing loaded\n", file);
        return false;
    }
    fclose(f);
    g_SceneCount = n;
    if (verbose) ConsoleMsg("P2DS: scene: loaded %d scene(s) for %s%s\n", g_SceneCount, g_SceneMap,
                            legacy ? " (from the old .bin file)" : "");
    return true;
}

// 第百五十八轮(玩家 m01108): 进图复位在 P2dsUi_20_Public.inc 里导出(它要给 p2ds.cpp 链接用).
// 本片段在匿名命名空间里, 函数没有外部链接 —— 直接写在这里会得到
// `LNK2001: 无法解析的外部符号 p2dsui::SceneOnLevelInit`, 所以只留这条注释.

// ---- 条件 ------------------------------------------------------------------

void SceneCondClear(SceneCond& c) {
    std::memset(&c, 0, sizeof(c));
    c.yawLo = -180.0f;
    c.yawHi = 180.0f;
}

bool SceneZonePoints(const SceneDef& d, float* mn, float* mx) {
    if ((d.zoneSet & 3) != 3) return false;
    for (int i = 0; i < 3; ++i) {
        mn[i] = (d.zoneA[i] < d.zoneB[i]) ? d.zoneA[i] : d.zoneB[i];
        mx[i] = (d.zoneA[i] > d.zoneB[i]) ? d.zoneA[i] : d.zoneB[i];
    }
    return true;
}

// 每个条件返回"此刻是否为真"(电平), 不是脉冲.
bool SceneCondNow(int si, const SceneCond& c, long long now) {
    SceneRuntime& rt = g_SceneRt[si];
    switch (c.kind) {
    case SC_ZONE: {
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        if (!p2dmeta::GetLocalPos(&px, &py, &pz)) return false;
        float mn[3], mx[3];
        if (!SceneZonePoints(g_Scenes[si], mn, mx)) {
            SceneSetError(si, "zone: corners not set (use p2ds_scene_zone A then B)");
            return false;
        }
        const bool inside = (px >= mn[0] && px <= mx[0] &&
                             py >= mn[1] && py <= mx[1] &&
                             pz >= mn[2] && pz <= mx[2]);
        return (c.edge == 0) ? inside : !inside;
    }
    case SC_MAP:
        return _stricmp(g_CurLevelName, c.map) == 0;
    case SC_TIMER: {
        const long long el = now - g_SceneLevelUs;
        if (el < 0) return false;
        const float sec = c.seconds > 0.05f ? c.seconds : 0.05f;
        if (c.timerMode == 0) {
            return (float)el >= sec * 1000000.0f;
        }
        const long long periodUs = (long long)(sec * 1000000.0f);
        if (periodUs <= 0) return false;
        const long long winUs = 1000000LL / (long long)kSceneTickHz * 3;   // 约 3 拍宽
        return (el % periodUs) < winUs;
    }
    case SC_LOOK: {
        if (c.lookSprite) {
            float px = 0.0f, py = 0.0f, pz = 0.0f;
            float pitch = 0.0f, yaw = 0.0f;
            if (!p2dmeta::GetLocalPos(&px, &py, &pz)) return false;
            if (!p2dmeta::GetLocalAng(&pitch, &yaw)) return false;
            const float dx = g_SpritePos[0] - px;
            const float dy = g_SpritePos[1] - py;
            if (dx * dx + dy * dy < 1.0f) return false;
            const float want = atan2f(dy, dx) * 57.2957795f;
            float diff = yaw - want;
            while (diff > 180.0f) diff -= 360.0f;
            while (diff < -180.0f) diff += 360.0f;
            return fabsf(diff) <= 25.0f;
        }
        float pitch = 0.0f, yaw = 0.0f;
        if (!p2dmeta::GetLocalAng(&pitch, &yaw)) return false;
        while (yaw > 180.0f) yaw -= 360.0f;
        while (yaw < -180.0f) yaw += 360.0f;
        if (c.yawLo <= c.yawHi) return (yaw >= c.yawLo && yaw <= c.yawHi);
        return (yaw >= c.yawLo || yaw <= c.yawHi);   // 跨 ±180 的写法
    }
    case SC_SPEED: {
        float v[3] = { 0.0f, 0.0f, 0.0f };
        if (!p2dmeta::GetLocalVelocity(v)) return false;
        const float sp = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (c.speedMode == 0) return sp > c.value;
        if (c.speedMode == 1) return sp < c.value;
        if (sp > 5.0f) {
            rt.stillSinceUs = now;
            return false;
        }
        if (rt.stillSinceUs == 0) rt.stillSinceUs = now;
        return (float)(now - rt.stillSinceUs) >= c.value * 1000000.0f;
    }
    default:
        return false;
    }
}

// ---- 动作 ------------------------------------------------------------------

void SceneNoteAction(int si, int ai, const char* fmt, ...) {
    if (si < 0 || si >= kSceneMax) return;
    char buf[kSceneErrLen];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    snprintf(g_SceneRt[si].lastError, sizeof(g_SceneRt[si].lastError), "action %d: %s", ai + 1, buf);
}

void SceneRunAction(int si, int ai, long long now) {
    if (si < 0 || si >= kSceneMax) return;
    SceneDef& d = g_Scenes[si];
    if (ai < 0 || ai >= d.actCount) return;
    SceneAction& a = d.acts[ai];
    if (a.firesMax > 0 && a.firesDone >= a.firesMax) return;
    a.firesDone++;
    switch (a.kind) {
    case SA_CMD:
        if (!a.text[0]) { SceneNoteAction(si, ai, "empty command"); return; }
        if (!p2dsagent::QueueConsoleCmd(a.text)) SceneNoteAction(si, ai, "command queue is full");
        return;
    case SA_SPRITE: {
        if (!a.text[0]) { SceneNoteAction(si, ai, "empty sprite action"); return; }
        // on/off 写起来顺手, 但 p2ds_sprite 的开关只认 1|0(第百三十五轮), 这里转一下.
        const char* val = a.text;
        if (_stricmp(a.text, "on") == 0) val = "1";
        else if (_stricmp(a.text, "off") == 0) val = "0";
        // 开关本身即使精灵关着也要放行; tex / mat 需要精灵已经开着.
        const bool toggle = (strcmp(val, "0") == 0 || strcmp(val, "1") == 0);
        if (!toggle && !g_SpriteOn) { SceneNoteAction(si, ai, "sprite is off"); return; }
        char cmd[128];
        snprintf(cmd, sizeof(cmd), "p2ds_sprite %s", val);
        if (!p2dsagent::QueueConsoleCmd(cmd)) SceneNoteAction(si, ai, "command queue is full");
        return;
    }
    case SA_WARP: {
        if (!g_SpriteOn) { SceneNoteAction(si, ai, "sprite is off"); return; }
        float x = 0.0f, y = 0.0f, z = 0.0f;
        if (_stricmp(a.text, "player") == 0) {
            if (!p2dmeta::GetLocalPos(&x, &y, &z)) { SceneNoteAction(si, ai, "no player position"); return; }
            g_SpritePos[0] = x;
            g_SpritePos[1] = y;
            g_SpritePos[2] = z + 64.0f;
        } else {
            if (sscanf_s(a.text, "%f %f %f", &x, &y, &z) != 3) {
                SceneNoteAction(si, ai, "warp wants 'player' or 'x y z'");
                return;
            }
            g_SpritePos[0] = x;
            g_SpritePos[1] = y;
            g_SpritePos[2] = z;
        }
        g_SpritePosSet = true;
        p2dsagent::QueueConsoleCmd("p2ds_path_stop");   // 路线每帧会改位置, 先让它让位
        return;
    }
    default:
        SceneNoteAction(si, ai, "action type %d is not wired in this build", a.kind);
        return;
    }
}

void SceneQueueAction(int si, int ai, long long now, int extraDelayMs) {
    if (si < 0 || si >= kSceneMax) return;
    SceneDef& d = g_Scenes[si];
    if (ai < 0 || ai >= d.actCount) return;
    SceneAction& a = d.acts[ai];
    if (a.firesMax > 0 && a.firesDone >= a.firesMax) return;
    for (int i = 0; i < kScenePendMax; ++i) {
        if (g_ScenePend[i].used) continue;
        g_ScenePend[i].used  = 1;
        g_ScenePend[i].scene = si;
        g_ScenePend[i].act   = ai;
        g_ScenePend[i].dueUs = now + (long long)((a.delaySec * 1000.0f) + (float)extraDelayMs) * 1000LL;
        return;
    }
    SceneNoteAction(si, ai, "pending queue is full");
}

void ScenePumpPending(long long now) {
    int ran = 0;
    for (int i = 0; i < kScenePendMax && ran < kSceneRunPerTick; ++i) {
        if (!g_ScenePend[i].used) continue;
        if (g_ScenePend[i].dueUs > now) continue;
        const int si = g_ScenePend[i].scene;
        const int ai = g_ScenePend[i].act;
        g_ScenePend[i].used = 0;
        SceneRunAction(si, ai, now);
        ++ran;
    }
}

// ---- 求值 ------------------------------------------------------------------

void SceneFire(int si, long long now) {
    SceneDef& d = g_Scenes[si];
    SceneRuntime& rt = g_SceneRt[si];
    rt.fired++;
    rt.lastFireUs = now;
    g_SceneLastFired = si;
    for (int ai = 0; ai < d.actCount; ++ai) SceneQueueAction(si, ai, now, d.delayMs);
    ConsoleMsg("P2DS: scene: fired '%s' (%d/%d)\n", d.name, rt.fired,
               d.maxTriggers > 0 ? d.maxTriggers : -1);
}

void SceneTickInner(bool simulating) {
    if (!g_InLevel) return;
    if (!simulating) return;                     // 暂停: 不求值, 也不消耗冷却
    const long long now = NowQpcUs();
    if (now < g_SceneNextEvalUs) return;
    g_SceneNextEvalUs = now + (1000000LL / (long long)kSceneTickHz);

    // 换图检测: 配置一图一份, 地图变了就重新载入(坐标全部作废).
    if (_stricmp(g_CurLevelName, g_SceneMap) != 0) {
        SceneLoadForMap(g_CurLevelName, true);
    }

    for (int si = 0; si < g_SceneCount; ++si) {
        SceneDef& d = g_Scenes[si];
        SceneRuntime& rt = g_SceneRt[si];
        if (!d.enabled) { rt.prevAll = 0; continue; }
        if (d.maxTriggers > 0 && rt.fired >= d.maxTriggers) { rt.prevAll = 0; continue; }

        int trues = 0;
        int n = d.condCount;
        if (n <= 0) { rt.prevAll = 0; continue; }
        for (int ci = 0; ci < n; ++ci) {
            if (SceneCondNow(si, d.conds[ci], now)) ++trues;
        }
        const int all = (d.mode == 1) ? (trues >= 1 ? 1 : 0) : (trues == n ? 1 : 0);
        const int rising = (all && !rt.prevAll) ? 1 : 0;
        rt.prevAll = all;
        if (!rising) continue;
        if (rt.lastFireUs != 0 && d.refireMs > 0 &&
            (now - rt.lastFireUs) < (long long)d.refireMs * 1000LL) {
            continue;                            // 冷却中
        }
        SceneFire(si, now);
    }

    ScenePumpPending(now);
}

// ---- 世界里的区域线框(第百六十一轮) ---------------------------------------
// 情境的 zone 是"两个角点决定的立方体", 但玩家在游戏里看不见它 —— 只能靠坐标想.
// 这里用与精灵同一套引擎投影, 把 12 条边画出来: 进区(enter)用青色, 出区(exit)用橙色,
// 两种都有的用白色; 关掉的情境画淡一半. 投影失败的那一条整块不画(不拼凑、不猜).
bool g_SceneZonesOn   = false;   // 开发者用的线框开关: 默认关, 只有显式 p2ds_scene_zones 1 才画(玩家 m04394)
int  g_SceneZoneDrawn = 0;       // 上一帧画了几个盒子(诊断/状态页用)

void DrawSceneZones() {
    // 第百七十七轮(玩家 m04394「我希望这个默认关闭 只有有需要的开发者再打开」): 只认显式开关.
    // 以前情境面板一开就自己画(编辑时不用敲命令), 但那样普通玩家只要碰过面板就会看到线框;
    // 现在编辑的人自己敲 p2ds_scene_zones 1.
    if (!g_SceneZonesOn) return;
    if (!g_InLevel || !g_Surface || !DrawLine) return;
    if (g_ScrW <= 0 || g_ScrH <= 0) return;
    const int saveHold = g_SpriteEngHoldIdx;   // 借用精灵的"上次成功值"槽位, 画完还回去
    int drawn = 0;
    for (int i = 0; i < g_SceneCount; ++i) {
        SceneDef& d = g_Scenes[i];
        if (d.zoneSet != 3) continue;          // 只有两个角点都记了才有盒子
        // 角点编号: bit0 = x(A/B), bit1 = y, bit2 = z. 8 = 两个角点撑开的 8 个顶点.
        float wx[8], wy[8], wz[8];
        for (int c = 0; c < 8; ++c) {
            wx[c] = (c & 1) ? d.zoneB[0] : d.zoneA[0];
            wy[c] = (c & 2) ? d.zoneB[1] : d.zoneA[1];
            wz[c] = (c & 4) ? d.zoneB[2] : d.zoneA[2];
        }
        float sx[8], sy[8];
        bool ok = true;
        g_SpriteEngHoldIdx = 0;
        for (int c = 0; c < 8; ++c) {
            const float wp[3] = { wx[c], wy[c], wz[c] };
            if (!SpriteEngScreenPos(wp, &sx[c], &sy[c])) { ok = false; break; }
        }
        if (!ok) continue;                     // 有一个顶点投影不出来: 这条盒子这一帧不画
        bool hasEnter = false, hasExit = false;
        for (int k = 0; k < d.condCount; ++k) {
            const SceneCond& c = d.conds[k];
            if (c.kind != SC_ZONE) continue;
            if (c.edge == 1) hasExit = true; else hasEnter = true;
        }
        int r = 255, g = 255, b = 255;
        if (hasEnter && !hasExit) { r = 90;  g = 220; b = 255; }
        if (hasExit && !hasEnter) { r = 255; g = 190; b = 90;  }
        // 玩家此刻是不是正好站在这条盒子里(与条件求值用的是同一套判据)
        bool insideNow = false;
        {
            float px = 0.0f, py = 0.0f, pz = 0.0f;
            float mn[3], mx[3];
            if (p2dmeta::GetLocalPos(&px, &py, &pz) && SceneZonePoints(d, mn, mx)) {
                insideNow = (px >= mn[0] && px <= mx[0] && py >= mn[1] && py <= mx[1] &&
                             pz >= mn[2] && pz <= mx[2]);
            }
        }
        const int a = insideNow ? 255 : (d.enabled ? 205 : 90);
        const Color clr = UiRgb(r, g, b, a);
        // 第百七十六轮自查(玩家 m04325「名字显示有点小缺点 先自查看看」): 这个函数原来一次 DrawSetColor 都没有 ——
        // DrawLine 是裸虚表调用, 颜色取「上一次设的值」, 于是 12 条边与两个小十字画的是上一个画面元素留下的颜色,
        // d.enabled 的 90 变暗也从来没生效过. 边框色必须在这里显式设一次.
        DrawSetColor(g_Surface, r, g, b, a);
        // 12 条边: 底面 4 + 顶面 4 + 立柱 4
        static const int kEdges[12][2] = {
            {0,1},{1,3},{3,2},{2,0},
            {4,5},{5,7},{7,6},{6,4},
            {0,4},{1,5},{2,6},{3,7},
        };
        for (int e = 0; e < 12; ++e) {
            const int a0 = kEdges[e][0], a1 = kEdges[e][1];
            DrawLine(g_Surface, (int)sx[a0], (int)sy[a0], (int)sx[a1], (int)sy[a1]);
        }
        // 名字挂在顶面靠左的那个角上方
        int top = 4;
        float topY = sy[4];
        for (int c = 5; c < 8; ++c) { if (sy[c] < topY) { topY = sy[c]; top = c; } }
        // 两个角点各一个小十字: 记点的时候能看见自己到底记在哪
        for (int k = 0; k < 2; ++k) {
            const float wp[3] = { (k == 0) ? d.zoneA[0] : d.zoneB[0],
                                  (k == 0) ? d.zoneA[1] : d.zoneB[1],
                                  (k == 0) ? d.zoneA[2] : d.zoneB[2] };
            float cx = 0.0f, cy = 0.0f;
            if (!SpriteEngScreenPos(wp, &cx, &cy)) continue;
            DrawLine(g_Surface, (int)cx - S(7.0f), (int)cy, (int)cx + S(7.0f), (int)cy);
            DrawLine(g_Surface, (int)cx, (int)cy - S(7.0f), (int)cx, (int)cy + S(7.0f));
        }
        char label[96];
        if (d.maxTriggers > 0) {
            snprintf(label, sizeof(label), "%s  %d/%d", d.name, g_SceneRt[i].fired, d.maxTriggers);
        } else {
            snprintf(label, sizeof(label), "%s", d.name);
        }
        // 玩家 m04325 选「只收名字, 框留着」: 暂停菜单/游戏 UI 盖在上面时, 框继续当参照, 字收起来.
        // 控制台没有独立信号(要另验证引擎槽位), 先按暂停/游戏 UI 这两条已知安全的判据收.
        const bool nameHidden = IsPauseActive() || CoopMenuOpenNow();
        // 名字: 原来只画一层, 亮墙前读不清; 顶角跑到屏幕边上时直接被裁掉一半.
        // 现在按当前字体量宽度 -> 往屏幕里夹 -> 先垫一层暗色再画本体.
        const int lh = (g_FontBaseTall > 0) ? g_FontBaseTall : 16;
        const int padEdge = (int)S(4.0f);
        int lx = (int)sx[top] + padEdge;
        int ly = (int)sy[top] - lh - (int)S(2.0f);
        const int lw = (g_Font && g_Surface) ? MeasureUiText(label, lh) : 0;
        if (ly < padEdge) ly = (int)sy[top] + (int)S(3.0f);          // 顶角已经在屏幕上方: 改挂在它下边
        if (lw > 0 && lx + lw > g_ScrW - padEdge) lx = g_ScrW - padEdge - lw;
        if (lx < padEdge) lx = padEdge;
        if (ly + lh > g_ScrH - padEdge) ly = g_ScrH - padEdge - lh;
        if (!nameHidden) {
            DrawText(lx + 1, ly + 1, UiRgb(0, 0, 0, 200), label);
            DrawText(lx, ly, insideNow ? UiRgb(140, 255, 160, 255) : clr, label);
        }
        ++drawn;
    }
    g_SpriteEngHoldIdx = saveHold;
    g_SceneZoneDrawn = drawn;
    DrawSetColor(g_Surface, 255, 255, 255, 255);   // 复位: 下一笔照旧从白色开始
}

// ---- 命令 ------------------------------------------------------------------

void ScenePrintOne(int si) {
    SceneDef& d = g_Scenes[si];
    SceneRuntime& rt = g_SceneRt[si];
    ConsoleMsg("P2DS: scene: [%d] '%s' %s mode=%s fired=%d/%d refire=%dms delay=%dms cond=%d act=%d%s\n",
               si, d.name, d.enabled ? "on" : "off", (d.mode == 1) ? "any" : "all",
               rt.fired, d.maxTriggers > 0 ? d.maxTriggers : -1,
               d.refireMs, d.delayMs, d.condCount, d.actCount,
               (si == g_SceneLastFired) ? " <last fired>" : "");
    for (int ci = 0; ci < d.condCount; ++ci) {
        const SceneCond& c = d.conds[ci];
        const char* kind = "?";
        if (c.kind == SC_ZONE)  kind = "zone";
        if (c.kind == SC_MAP)   kind = "map";
        if (c.kind == SC_TIMER) kind = "timer";
        if (c.kind == SC_LOOK)  kind = "look";
        if (c.kind == SC_SPEED) kind = "speed";
        if (c.kind == SC_ZONE) {
            float mn[3], mx[3];
            if (SceneZonePoints(d, mn, mx)) {
                ConsoleMsg("P2DS: scene:   when %s %s  box (%.0f %.0f %.0f) .. (%.0f %.0f %.0f)\n",
                           kind, c.edge ? "exit" : "enter", mn[0], mn[1], mn[2], mx[0], mx[1], mx[2]);
            } else {
                ConsoleMsg("P2DS: scene:   when %s %s  box NOT SET\n", kind, c.edge ? "exit" : "enter");
            }
        } else if (c.kind == SC_MAP) {
            ConsoleMsg("P2DS: scene:   when map %s\n", c.map);
        } else if (c.kind == SC_TIMER) {
            ConsoleMsg("P2DS: scene:   when timer %s %.1fs\n",
                       c.timerMode ? "every" : "after", c.seconds);
        } else if (c.kind == SC_LOOK) {
            if (c.lookSprite) ConsoleMsg("P2DS: scene:   when look at sprite\n");
            else ConsoleMsg("P2DS: scene:   when look yaw %.0f..%.0f\n", c.yawLo, c.yawHi);
        } else if (c.kind == SC_SPEED) {
            const char* mn2 = (c.speedMode == 0) ? "above" : (c.speedMode == 1 ? "below" : "still");
            ConsoleMsg("P2DS: scene:   when speed %s %.1f\n", mn2, c.value);
        }
    }
    for (int ai = 0; ai < d.actCount; ++ai) {
        const SceneAction& a = d.acts[ai];
        const char* kind = (a.kind == SA_CMD) ? "cmd" : (a.kind == SA_SPRITE) ? "sprite" :
                           (a.kind == SA_WARP) ? "warp" : (a.kind == SA_AI) ? "ai" :
                           (a.kind == SA_HUD) ? "hud" : (a.kind == SA_WALKTO) ? "walkto" : "?";
        ConsoleMsg("P2DS: scene:   do %s %s (delay %.1fs, fires %d/%d)\n",
                   kind, a.text, a.delaySec, a.firesDone, a.firesMax > 0 ? a.firesMax : -1);
    }
    if (rt.lastError[0]) ConsoleMsg("P2DS: scene:   last error: %s\n", rt.lastError);
}

void CmdSceneList(const CCommand& args) {
    ConsoleMsg("P2DS: scene: map=%s count=%d%s file=p2ds_content\\scenes\\<map>.p2sc\n",
               g_SceneMap[0] ? g_SceneMap : "(none)", g_SceneCount,
               g_SceneDirty ? "  ** unsaved changes - run p2ds_scene_save **" : "");
    if (g_SceneCount == 0) {
        ConsoleMsg("P2DS: scene: no scene on this map yet. Start with: p2ds_scene_add 客厅\n");
        return;
    }
    for (int i = 0; i < g_SceneCount; ++i) ScenePrintOne(i);
}

int SceneEnsure(const char* name, bool* created) {
    if (created) *created = false;
    int si = SceneFind(name);
    if (si >= 0) return si;
    if (g_SceneCount >= kSceneMax) return -1;
    si = g_SceneCount++;
    std::memset(&g_Scenes[si], 0, sizeof(g_Scenes[si]));
    std::memset(&g_SceneRt[si], 0, sizeof(g_SceneRt[si]));
    snprintf(g_Scenes[si].name, sizeof(g_Scenes[si].name), "%s", name);
    g_Scenes[si].enabled   = 1;
    g_Scenes[si].mode      = 0;
    g_Scenes[si].refireMs  = 5000;
    g_Scenes[si].delayMs   = 0;
    g_Scenes[si].maxTriggers = 0;
    if (created) *created = true;
    return si;
}

void CmdSceneAdd(const CCommand& args) {
    if (args.ArgC() < 2) {
        ConsoleMsg("P2DS: scene: usage: p2ds_scene_add <name> [all|any]\n");
        return;
    }
    const char* name = args.Arg(1);
    if (!SceneNameValid(name)) {
        ConsoleMsg("P2DS: scene: name must have no spaces or quotes and be shorter than %d bytes (Chinese is fine)\n", kSceneNameLen);
        return;
    }
    bool created = false;
    const int si = SceneEnsure(name, &created);
    if (si < 0) { ConsoleMsg("P2DS: scene: too many scenes on this map (max %d)\n", kSceneMax); return; }
    if (args.ArgC() >= 3) {
        const char* m = args.Arg(2);
        if (_stricmp(m, "all") == 0) g_Scenes[si].mode = 0;
        else if (_stricmp(m, "any") == 0) g_Scenes[si].mode = 1;
        else ConsoleMsg("P2DS: scene: mode '%s' is not all|any, kept %s\n", m, g_Scenes[si].mode ? "any" : "all");
    }
    ConsoleMsg("P2DS: scene: %s '%s' (mode=%s). Next: p2ds_scene_when %s ...\n",
               created ? "created" : "already exists", name,
               g_Scenes[si].mode ? "any" : "all", name);
    SceneMarkDirty();
}

void CmdSceneZone(const CCommand& args) {
    if (args.ArgC() < 3) {
        ConsoleMsg("P2DS: scene: usage: p2ds_scene_zone <name> A|B  (stand where you want the corner)\n");
        return;
    }
    const int si = SceneFind(args.Arg(1));
    if (si < 0) { ConsoleMsg("P2DS: scene: no scene named '%s' (create it with p2ds_scene_add)\n", args.Arg(1)); return; }
    const char corner = (char)toupper((unsigned char)args.Arg(2)[0]);
    if (corner != 'A' && corner != 'B') {
        ConsoleMsg("P2DS: scene: corner must be A or B\n");
        return;
    }
    float x = 0.0f, y = 0.0f, z = 0.0f;
    if (!p2dmeta::GetLocalPos(&x, &y, &z)) {
        ConsoleMsg("P2DS: scene: cannot read your position right now\n");
        return;
    }
    if (corner == 'A') {
        g_Scenes[si].zoneA[0] = x; g_Scenes[si].zoneA[1] = y; g_Scenes[si].zoneA[2] = z;
        g_Scenes[si].zoneSet |= 1;
    } else {
        g_Scenes[si].zoneB[0] = x; g_Scenes[si].zoneB[1] = y; g_Scenes[si].zoneB[2] = z;
        g_Scenes[si].zoneSet |= 2;
    }
    ConsoleMsg("P2DS: scene: '%s' corner %c = (%.0f %.0f %.0f)%s\n", g_Scenes[si].name, corner, x, y, z,
               (g_Scenes[si].zoneSet == 3) ? "" : " - now walk to the opposite corner and record the other one");
    SceneMarkDirty();
}

bool SceneParseCondition(SceneDef& d, int argc, const char* const* argv) {
    if (argc < 1) return false;
    if (d.condCount >= kSceneCondMax) {
        ConsoleMsg("P2DS: scene: this scene already has %d conditions (max)\n", kSceneCondMax);
        return false;
    }
    SceneCond c;
    SceneCondClear(c);
    const char* kind = argv[0];
    if (_stricmp(kind, "zone") == 0) {
        c.kind = SC_ZONE;
        c.edge = (argc >= 2 && _stricmp(argv[1], "exit") == 0) ? 1 : 0;
        if ((d.zoneSet & 3) != 3) {
            ConsoleMsg("P2DS: scene: zone condition needs both corners first (p2ds_scene_zone <name> A / B)\n");
            return false;
        }
    } else if (_stricmp(kind, "map") == 0) {
        if (argc < 2) { ConsoleMsg("P2DS: scene: usage: map <mapname>\n"); return false; }
        c.kind = SC_MAP;
        snprintf(c.map, sizeof(c.map), "%s", argv[1]);
    } else if (_stricmp(kind, "timer") == 0) {
        c.kind = SC_TIMER;
        c.timerMode = (argc >= 2 && _stricmp(argv[1], "every") == 0) ? 1 : 0;
        c.seconds = (argc >= 3) ? (float)atof(argv[2]) : 30.0f;
        if (c.seconds <= 0.0f) { ConsoleMsg("P2DS: scene: timer seconds must be > 0\n"); return false; }
    } else if (_stricmp(kind, "look") == 0) {
        c.kind = SC_LOOK;
        if (argc >= 2 && _stricmp(argv[1], "sprite") == 0) {
            c.lookSprite = 1;
        } else if (argc >= 3) {
            c.yawLo = (float)atof(argv[1]);
            c.yawHi = (float)atof(argv[2]);
        } else {
            ConsoleMsg("P2DS: scene: usage: look <lo> <hi> | look sprite\n");
            return false;
        }
    } else if (_stricmp(kind, "speed") == 0) {
        c.kind = SC_SPEED;
        if (argc < 3) { ConsoleMsg("P2DS: scene: usage: speed above|below|still <value>\n"); return false; }
        if (_stricmp(argv[1], "above") == 0) c.speedMode = 0;
        else if (_stricmp(argv[1], "below") == 0) c.speedMode = 1;
        else if (_stricmp(argv[1], "still") == 0) c.speedMode = 2;
        else { ConsoleMsg("P2DS: scene: speed wants above|below|still\n"); return false; }
        c.value = (float)atof(argv[2]);
    } else {
        ConsoleMsg("P2DS: scene: unknown condition '%s' (zone|map|timer|look|speed)\n", kind);
        return false;
    }
    d.conds[d.condCount++] = c;
    return true;
}

void CmdSceneWhen(const CCommand& args) {
    if (args.ArgC() < 3) {
        ConsoleMsg("P2DS: scene: usage: p2ds_scene_when <name> zone|map|timer|look|speed ...\n");
        return;
    }
    const int si = SceneFind(args.Arg(1));
    if (si < 0) { ConsoleMsg("P2DS: scene: no scene named '%s'\n", args.Arg(1)); return; }
    const char* av[8] = { 0 };
    int n = 0;
    for (int i = 2; i < args.ArgC() && n < 8; ++i) av[n++] = args.Arg(i);
    if (SceneParseCondition(g_Scenes[si], n, av)) {
        ConsoleMsg("P2DS: scene: '%s' now has %d condition(s)\n", g_Scenes[si].name, g_Scenes[si].condCount);
        SceneMarkDirty();
    }
}

void SceneParseAction(SceneDef& d, int argc, const char* const* argv) {
    if (argc < 2) { ConsoleMsg("P2DS: scene: usage: what <kind> <text>\n"); return; }
    if (d.actCount >= kSceneActMax) {
        ConsoleMsg("P2DS: scene: this scene already has %d actions (max)\n", kSceneActMax);
        return;
    }
    SceneAction a;
    std::memset(&a, 0, sizeof(a));
    const char* kind = argv[0];
    if (_stricmp(kind, "cmd") == 0)        a.kind = SA_CMD;
    else if (_stricmp(kind, "sprite") == 0) a.kind = SA_SPRITE;
    else if (_stricmp(kind, "warp") == 0)   a.kind = SA_WARP;
    else if (_stricmp(kind, "ai") == 0 || _stricmp(kind, "hud") == 0 || _stricmp(kind, "walkto") == 0) {
        ConsoleMsg("P2DS: scene: '%s' actions are designed but not wired in this build yet\n", kind);
        return;
    } else {
        ConsoleMsg("P2DS: scene: unknown action '%s' (cmd|sprite|warp; ai|hud|walkto later)\n", kind);
        return;
    }
    // 尾部 key=value 参数: delay=<秒> / fires=<次数>
    int end = argc;
    for (int i = argc - 1; i >= 1; --i) {
        const char* tok = argv[i];
        if (_strnicmp(tok, "delay=", 6) == 0) {
            a.delaySec = (float)atof(tok + 6);
            if (a.delaySec < 0.0f) a.delaySec = 0.0f;
            end = i;
        } else if (_strnicmp(tok, "fires=", 6) == 0) {
            a.firesMax = atoi(tok + 6);
            if (a.firesMax < 0) a.firesMax = 0;
            end = i;
        } else {
            break;
        }
    }
    char text[kSceneTextLen];
    size_t used = 0;
    text[0] = 0;
    for (int i = 1; i < end; ++i) {
        const char* tok = argv[i];
        const size_t len = strlen(tok);
        if (used + len + 2 >= sizeof(text)) break;
        if (used > 0) text[used++] = ' ';
        std::memcpy(text + used, tok, len);
        used += len;
        text[used] = 0;
    }
    if (used == 0) { ConsoleMsg("P2DS: scene: action text is empty\n"); return; }
    snprintf(a.text, sizeof(a.text), "%s", text);
    d.acts[d.actCount++] = a;
    ConsoleMsg("P2DS: scene: '%s' now has %d action(s) (delay %.1fs, fires %d)\n",
               d.name, d.actCount, a.delaySec, a.firesMax);
}

void CmdSceneDo(const CCommand& args) {
    if (args.ArgC() < 3) {
        ConsoleMsg("P2DS: scene: usage: p2ds_scene_do <name> cmd|sprite|warp <text...> [delay=2] [fires=1]\n");
        return;
    }
    const int si = SceneFind(args.Arg(1));
    if (si < 0) { ConsoleMsg("P2DS: scene: no scene named '%s'\n", args.Arg(1)); return; }
    const char* av[16] = { 0 };
    int n = 0;
    for (int i = 2; i < args.ArgC() && n < 16; ++i) av[n++] = args.Arg(i);
    SceneParseAction(g_Scenes[si], n, av);
    SceneMarkDirty();
}

void CmdSceneSet(const CCommand& args) {
    if (args.ArgC() < 4) {
        ConsoleMsg("P2DS: scene: usage: p2ds_scene_set <name> max|refire|delay <value>\n");
        return;
    }
    const int si = SceneFind(args.Arg(1));
    if (si < 0) { ConsoleMsg("P2DS: scene: no scene named '%s'\n", args.Arg(1)); return; }
    const char* what = args.Arg(2);
    const int v = atoi(args.Arg(3));
    if (_stricmp(what, "max") == 0) {
        g_Scenes[si].maxTriggers = (v < 0) ? 0 : v;
    } else if (_stricmp(what, "refire") == 0) {
        g_Scenes[si].refireMs = (v < 0) ? 0 : v;
    } else if (_stricmp(what, "delay") == 0) {
        g_Scenes[si].delayMs = (v < 0) ? 0 : v;
    } else {
        ConsoleMsg("P2DS: scene: '%s' is not max|refire|delay\n", what);
        return;
    }
    ConsoleMsg("P2DS: scene: '%s' max=%d refire=%dms delay=%dms\n", g_Scenes[si].name,
               g_Scenes[si].maxTriggers, g_Scenes[si].refireMs, g_Scenes[si].delayMs);
    SceneMarkDirty();
}

void CmdSceneOn(const CCommand& args) {
    if (args.ArgC() < 2) { ConsoleMsg("P2DS: scene: usage: p2ds_scene_on <name>\n"); return; }
    const int si = SceneFind(args.Arg(1));
    if (si < 0) { ConsoleMsg("P2DS: scene: no scene named '%s'\n", args.Arg(1)); return; }
    g_Scenes[si].enabled = 1;
    g_SceneRt[si].prevAll = 0;
    ConsoleMsg("P2DS: scene: '%s' on\n", g_Scenes[si].name);
    SceneMarkDirty();
}

void CmdSceneOff(const CCommand& args) {
    if (args.ArgC() < 2) { ConsoleMsg("P2DS: scene: usage: p2ds_scene_off <name>\n"); return; }
    const int si = SceneFind(args.Arg(1));
    if (si < 0) { ConsoleMsg("P2DS: scene: no scene named '%s'\n", args.Arg(1)); return; }
    g_Scenes[si].enabled = 0;
    g_SceneRt[si].prevAll = 0;
    ConsoleMsg("P2DS: scene: '%s' off\n", g_Scenes[si].name);
    SceneMarkDirty();
}

void CmdSceneDel(const CCommand& args) {
    if (args.ArgC() < 2) { ConsoleMsg("P2DS: scene: usage: p2ds_scene_del <name>\n"); return; }
    const int si = SceneFind(args.Arg(1));
    if (si < 0) { ConsoleMsg("P2DS: scene: no scene named '%s'\n", args.Arg(1)); return; }
    for (int i = si; i + 1 < g_SceneCount; ++i) {
        g_Scenes[i] = g_Scenes[i + 1];
        g_SceneRt[i] = g_SceneRt[i + 1];
    }
    --g_SceneCount;
    std::memset(&g_Scenes[g_SceneCount], 0, sizeof(g_Scenes[0]));
    std::memset(&g_SceneRt[g_SceneCount], 0, sizeof(g_SceneRt[0]));
    ConsoleMsg("P2DS: scene: deleted '%s' (%d left)\n", args.Arg(1), g_SceneCount);
    SceneMarkDirty();
}

void CmdSceneTest(const CCommand& args) {
    if (args.ArgC() < 2) { ConsoleMsg("P2DS: scene: usage: p2ds_scene_test <name>\n"); return; }
    const int si = SceneFind(args.Arg(1));
    if (si < 0) { ConsoleMsg("P2DS: scene: no scene named '%s'\n", args.Arg(1)); return; }
    SceneFire(si, NowQpcUs());
}

void CmdSceneSave(const CCommand& args) {
    if (!g_SceneMap[0]) { ConsoleMsg("P2DS: scene: no map yet, nothing to save\n"); return; }
    SceneSaveNow(true);
}

void CmdSceneLoad(const CCommand& args) {
    SceneLoadForMap(g_SceneMap[0] ? g_SceneMap : g_CurLevelName, true);
}

// 第百五十八轮(玩家 m01108): 把精灵此刻的坐标记成"进这张图摆一次"的情境.
// 不新增存盘格式 —— 场景文件本来就一图一份(.p2sc), 进图自动加载, 所以
// [when map <本图>] + [do warp x y z fires=1] + maxTriggers=1 就够用了.
void ScenePinSpriteForMap(const char* sceneName) {
    if (!g_InLevel || !g_CurLevelName[0]) {
        ConsoleMsg("P2DS: scene: not in a level, nothing to pin\n");
        return;
    }
    if (!g_SpriteOn || g_SpriteUiMode) {
        ConsoleMsg("P2DS: scene: the world sprite is not on (run p2ds_sprite 1 first), nothing to pin\n");
        return;
    }
    if (!g_SpritePosSet) {
        ConsoleMsg("P2DS: scene: the sprite has no position yet (p2ds_sprite here | front | at x y z)\n");
        return;
    }
    const char* name = (sceneName && sceneName[0]) ? sceneName : "sprite";
    if (!SceneNameValid(name)) {
        ConsoleMsg("P2DS: scene: name must have no spaces or quotes and be shorter than %d bytes (Chinese is fine)\n", kSceneNameLen);
        return;
    }
    if (_stricmp(g_SceneMap, g_CurLevelName) != 0) SceneLoadForMap(g_CurLevelName, false);
    bool created = false;
    const int si = SceneEnsure(name, &created);
    if (si < 0) {
        ConsoleMsg("P2DS: scene: too many scenes on this map (max %d)\n", kSceneMax);
        return;
    }
    SceneDef& d = g_Scenes[si];
    d.enabled     = 1;
    d.mode        = 0;
    d.maxTriggers = 1;
    d.refireMs    = 0;
    d.delayMs     = 0;
    d.zoneSet     = 0;
    d.condCount   = 1;
    std::memset(d.conds, 0, sizeof(d.conds));
    d.conds[0].kind = SC_MAP;
    snprintf(d.conds[0].map, sizeof(d.conds[0].map), "%s", g_CurLevelName);
    d.actCount = 1;
    std::memset(d.acts, 0, sizeof(d.acts));
    d.acts[0].kind = SA_WARP;
    snprintf(d.acts[0].text, sizeof(d.acts[0].text), "%.1f %.1f %.1f",
             g_SpritePos[0], g_SpritePos[1], g_SpritePos[2]);
    d.acts[0].delaySec  = 0.0f;
    d.acts[0].firesMax  = 1;
    d.acts[0].firesDone = 0;
    std::memset(&g_SceneRt[si], 0, sizeof(g_SceneRt[si]));
    SceneMarkDirty();
    const bool saved = SceneSaveNow(true);
    ConsoleMsg("P2DS: scene: %s '%s' -> the sprite goes back to (%.1f %.1f %.1f) every time %s loads%s\n",
               created ? "created" : "updated", name,
               g_SpritePos[0], g_SpritePos[1], g_SpritePos[2], g_SceneMap,
               saved ? "" : "  ** NOT SAVED - run p2ds_scene_save **");
}

void CmdScenePin(const CCommand& args) {
    ScenePinSpriteForMap(args.ArgC() >= 2 ? args.Arg(1) : nullptr);
}

// 第百五十三轮: 面板开关命令(面板本体在 14d_ScenePanel.inc, 比这里晚)
void ScenePanelToggle();

void CmdScenePanel(const CCommand& args) {
    if (args.ArgC() >= 2) { ScenePanelOpen(atoi(args.Arg(1)) != 0); return; }
    ScenePanelToggle();
}

void CmdSceneZones(const CCommand& args) {
    if (args.ArgC() >= 2) g_SceneZonesOn = (atoi(args.Arg(1)) != 0);
    else                  g_SceneZonesOn = !g_SceneZonesOn;
    int boxes = 0;
    for (int i = 0; i < g_SceneCount; ++i) {
        if (g_Scenes[i].zoneSet == 3) ++boxes;
    }
    if (g_SceneZonesOn) {
        ConsoleMsg("P2DS: scene: zone boxes ON - %d box(es) on this map. "
                   "Run p2ds_scene_zones 0 to hide them (developer helper, default off).\n", boxes);
    } else {
        ConsoleMsg("P2DS: scene: zone boxes OFF\n");
    }
}

struct SceneCmdDef {
    const char*        name;
    FnCommandCallback  fn;
    const char*        help;
    ConCommand*        cmd;
};

SceneCmdDef g_SceneCmds[] = {
    { "p2ds_scene_panel", &CmdScenePanel, "p2ds_scene_panel [0|1] - open or close the scene editor (main menu / pause only); same command as p2ds_scene_ui", nullptr },
    { "p2ds_scene_ui",    &CmdScenePanel, "p2ds_scene_ui [0|1] - same command as p2ds_scene_panel", nullptr },
    { "p2ds_scene_list", &CmdSceneList, "p2ds_scene_list - show every scene on this map (conditions, actions, fired count, last error)", nullptr },
    { "p2ds_scene_add",  &CmdSceneAdd,  "p2ds_scene_add <name> [all|any] - create a scene on this map", nullptr },
    { "p2ds_scene_zone", &CmdSceneZone, "p2ds_scene_zone <name> A|B - record your current position as a corner of the box", nullptr },
    { "p2ds_scene_when", &CmdSceneWhen, "p2ds_scene_when <name> zone [enter|exit] | map <map> | timer after|every <s> | look <lo> <hi>|sprite | speed above|below|still <v>", nullptr },
    { "p2ds_scene_do",   &CmdSceneDo,   "p2ds_scene_do <name> cmd|sprite|warp <text...> [delay=<s>] [fires=<n>] - add an action", nullptr },
    { "p2ds_scene_set",  &CmdSceneSet,  "p2ds_scene_set <name> max|refire|delay <value> - maxTriggers / cooldown ms / delay ms", nullptr },
    { "p2ds_scene_on",   &CmdSceneOn,   "p2ds_scene_on <name> - enable that scene", nullptr },
    { "p2ds_scene_off",  &CmdSceneOff,  "p2ds_scene_off <name> - disable that scene", nullptr },
    { "p2ds_scene_del",  &CmdSceneDel,  "p2ds_scene_del <name> - delete that scene (memory only - run p2ds_scene_save to write it)", nullptr },
    { "p2ds_scene_test", &CmdSceneTest, "p2ds_scene_test <name> - run its actions now, without waiting for the conditions", nullptr },
    { "p2ds_scene_save", &CmdSceneSave, "p2ds_scene_save - write this map's scenes to p2ds_content\\scenes\\<map>.p2sc", nullptr },
    { "p2ds_scene_load", &CmdSceneLoad, "p2ds_scene_load - read that file back (done automatically on map change too)", nullptr },
    { "p2ds_scene_pin",  &CmdScenePin,  "p2ds_scene_pin [name] - remember the sprite's current position for this map, and put it back there once every time the map loads", nullptr },
    { "p2ds_scene_zones", &CmdSceneZones, "p2ds_scene_zones [0|1] - developer helper, default off: draw every zone box in the world", nullptr },
};

const int g_SceneCmdCount = (int)(sizeof(g_SceneCmds) / sizeof(g_SceneCmds[0]));

void SceneRegisterCmds(void* cvar) {
    if (!cvar || !RegisterConCommand || !g_RealConCmdVTable) return;
    for (int i = 0; i < g_SceneCmdCount; ++i) {
        SceneCmdDef& e = g_SceneCmds[i];
        if (e.cmd) continue;
        e.cmd = new ConCommand(e.name, e.fn, e.help, FCVAR_NONE);
        *(void**)e.cmd = g_RealConCmdVTable;
        RegisterConCommand(cvar, e.cmd);
    }
}

void SceneUnregisterCmds(void* cvar) {
    if (!cvar || !UnregisterConCommand) return;
    for (int i = 0; i < g_SceneCmdCount; ++i) {
        if (g_SceneCmds[i].cmd) UnregisterConCommand(cvar, g_SceneCmds[i].cmd);
    }
}

void SceneDeleteCmds(void) {
    for (int i = 0; i < g_SceneCmdCount; ++i) {
        delete g_SceneCmds[i].cmd;
        g_SceneCmds[i].cmd = nullptr;
    }
}
