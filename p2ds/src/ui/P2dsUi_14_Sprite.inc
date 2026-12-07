// ============================================================================
// 世界坐标精灵(第七十三轮, 玩家 m07456: 先把玩家自备的 bag.vmt 精灵画出来)
//
// 素材: 玩家自己放的 Portal 2\portal2_dlc3\materials\bag.vmt + bag.vtf
// (名字就是 bag, 没有子目录). 装载走 ISurface::DrawSetTextureFile —— 让引擎
// 自己去挂载点找材料、解 DXT、按 vmt 上色; 我们只负责"世界坐标 -> 屏幕矩形".
//
// 坐标/角度约定(Source, 与 PlayerMeta 一致): x/y 水平, z 垂直; yaw 0 = +x,
// yaw 90 = +y(单位度); pitch 向上为正. 水平 fov 用 90 度(游戏默认), 可改.
//
// 这一版只求"看得见": 不做遮挡(墙后面也看得见)、不做雾/光照、画在 HUD 底下.
// 引擎级遮挡本应走 env_sprite 实体, 那条路(ent_create + precache)已放弃(玩家 m08440).
// ============================================================================
// 第百三十四轮注: 这段头注释、下面三个 #define 与七个精灵全局在清理死代码时被误删,
// 现按 backups\backup_20261118_111201 的原文恢复(数值与当时一致).
#define P2DS_SPRITE_MAT_MAX     200
#define P2DS_SPRITE_FOV_DEFAULT 90.0f
#define P2DS_SPRITE_H_DEFAULT   96.0f    // 世界单位; 玩家身高约 72

int   g_SpriteTex      = -1;             // ISurface 纹理 id(-1 = 还没创建)
int   g_SpriteTexW     = 0;
int   g_SpriteTexH     = 0;
bool  g_SpriteTexReady = false;
// g_SpriteOn 已上移到 P2dsUi_01_State.inc(05_Settings 的 LoadSettings 要先读到它)
// g_SpritePosSet / g_SpritePos 已上移到 P2dsUi_01_State.inc(05_Settings 比本片段早,
// 它的 SetSpriteModeAndSave 要读"摆过没有"; 与 g_SpriteOn 同一个原因).
float g_SpriteHeight   = P2DS_SPRITE_H_DEFAULT;
float g_SpriteFov      = P2DS_SPRITE_FOV_DEFAULT;
char  g_SpriteMat[P2DS_SPRITE_MAT_MAX]       = "materials/moyu.vmt";
char  g_SpriteMatEngine[P2DS_SPRITE_MAT_MAX] = "moyu.vmt";  // 引擎侧写法(去掉 materials\ 前缀); 现在只用于日志与诊断
char  g_SpriteTexMode[16] = "";              // 纹理来源: "decode"(自解码) / "vmt"(引擎装载)
bool  g_SpriteFlip = false;                  // 上下翻转(导出器行序反了就打开)
bool  g_SpriteLoadFailed = false;            // 装载失败过就锁住, 不然每帧重试会把控制台刷爆
float g_SpriteEye      = 64.0f;              // 眼睛相对脚底的高度(Source VIEW_OFFSET_Z = 64)

// 摆放函数本体在后面(命令那一带); 绘制侧启动补位要先看到它
bool SpritePlaceInFront(float dist);

// ============================================================================
// 第七十八轮(2026-11-16, 玩家 m08198 批准): 正确的遮挡关系(A2 分带射线)
//
// 2D 屏幕层没有深度缓冲, "被墙挡住" 只能自己问引擎. 做法:
//   1. 装载时把整张图切成 N 条横带, 每条带一个独立 procedural 纹理 id(用的全是
//      已实机验证过的 ISurface 索引: CreateNewTextureID 41 / DrawSetTextureRGBA 36 /
//      DrawGetTextureSize 38 / DrawSetTexture 37 / DrawTexturedRect 39),
//      于是"遮挡"退化成"这一条带画不画".
//   2. 每条带取 3 个世界采样点(左/中/右), 从眼睛各打一条只测世界几何的射线
//      (IEngineTrace::TraceRay, 虚表 5, filter 返回 TRACE_WORLD_ONLY);
//      过半采样点通 -> 这条带画.
//   3. 射线按 20Hz 重算, 中间帧复用上次结果(每帧 24 条太浪费, 肉眼也看不出来).
//
// 已知取舍(A 路线的固有缺点, 别当 bug 修):
//   - 玻璃/水/铁网在碰撞几何里仍是实体, 会被判成遮挡 -> 玻璃后面的整条带不画;
//   - 没有雾/光照, 亮度不随环境变;
//   - 只测世界几何(门/箱子这类实体不挡); 顺带避开了"射线从自己身体里出发 = startsolid"
//     那种误判.
// ============================================================================
// 第八十轮(2026-11-16): 上限从 16 提到 32. 每条带是一张独立 procedural 纹理,
// 32 条 = 32 张纹理 + 32 次 DrawTexturedRect, 仍是可接受的量级(见 docs/历史变更记录.md 第八十轮).
#define P2DS_SPRITE_BANDS_MAX   32
// 第八十轮: 默认值也从 8 提到 16(玩家要求更细), 上限 32.
#define P2DS_SPRITE_BANDS_DEF   24
// 第百零七轮: 默认从 120 改成 0 = 不按时间节流, 每帧都可以重算 —— 真正的省法是下面
// SpriteUpdateOcclusion 里的变化检测(相机和精灵都没动时一条射线都不打). 以前 120 Hz
// 是为了硬压 48 条射线/帧的开销, 结果站着不动也每秒白打 5760 条.
#define P2DS_SPRITE_OCC_HZ_DEF  0
#define P2DS_TRACE_MASK_SOLID   0x200400B      // MASK_SOLID(见 SDK public/bspflags.h)

// IVEngineServer(VEngineServer022) 里与预缓存有关的两个槽位(0 基).
#define IDX_ENGINESERVER_PRECACHEMODEL    5
#define IDX_ENGINESERVER_ISMODELPRECACHED 9
// IEngineTrace(EngineTraceClient004 / EngineTraceServer004) 的 TraceRay 槽位(0 基).
#define IDX_ENGINETRACE_TRACERAY          5

typedef void (__thiscall* FnSpriteTraceRay)(void*, const void*, unsigned int, void*, void*);
typedef int  (__thiscall* FnEnginePrecacheModel)(void*, const char*, bool);
typedef bool (__thiscall* FnEngineIsModelPrecached)(void*, const char*);

void* g_SpriteTrace    = nullptr;      // IEngineTrace 接口
void* g_SpriteTraceRay = nullptr;      // TraceRay 函数指针
FnEnginePrecacheModel    g_EnginePrecacheFn         = nullptr;   // IVEngineServer::PrecacheModel(按需解析)
FnEngineIsModelPrecached g_EngineIsModelPrecachedFn = nullptr;   // IVEngineServer::IsModelPrecached(按需解析)
bool  g_SpriteOcc      = true;         // 遮挡总开关
int   g_SpriteOccHz    = P2DS_SPRITE_OCC_HZ_DEF;
bool  g_SpriteOccDisable = false;      // 射线抛过异常就永久关掉(不再试)
DWORD g_SpriteOccTick  = 0;            // 上次重算的时刻
int   g_SpriteOccCalls = 0;            // 累计射线数(诊断用)
int   g_SpriteOccSkips = 0;            // 第百零七轮: 画面没变而整拍跳过重算的次数(诊断用)
int   g_SpriteBandsWanted = P2DS_SPRITE_BANDS_DEF;   // 下次装载切几条带
int   g_SpriteBandCount   = 0;         // 当前纹理实际切了几条(0 = 整张图, 第七十三轮老行为)
int   g_SpriteBandTex[P2DS_SPRITE_BANDS_MAX] =
    { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
bool  g_SpriteBandVis[P2DS_SPRITE_BANDS_MAX] = { true };
// 第百六十二轮(玩家 m02624: "横着一条一条的台阶/硬边" + "精灵盖在墙上"): 每条带的遮挡不再只有
// "画/不画"两态 —— 用 5 条射线算出 0..255 的不透明度, 硬边就变成渐变; 贴墙那段也会半透明,
// 而不是整块盖在墙上.
unsigned char g_SpriteBandAlpha[P2DS_SPRITE_BANDS_MAX] = { 255 };
unsigned char g_SpriteBandWant[P2DS_SPRITE_BANDS_MAX]  = { 255 };   // 射线算出的目标不透明度(每 33 ms 才更新)
// 第九十七轮: 全部条带都被遮挡剔除时, 只在"刚变成全遮"那一下打一行日志(否则 20 Hz 会刷屏).
float g_SpriteLastFrac  = 1.0f;      // 最近一次 trace 的 fraction(1 = 一路通, <1 = 中途撞到东西)
int   g_SpriteLastSolid = 0;         // 最近一次 trace 的 startsolid
bool  g_SpriteAllCulled = false;
// ---- 第百二十一轮(玩家 m04616/m04679): 实体遮挡 + 透明材质不挡 ----
// 档位: 0 = 只看世界刷子(旧的 TRACE_WORLD_ONLY), 1 = 再加静态道具(不碰实体), 2 = 连实体一起测(默认).
// 这样箱子/门/玻璃/队友都会参与判定, 而玻璃这类透明面可以被判成"不挡".
int          g_SpriteOccEnt         = 2;
bool         g_SpriteOccGlass       = true;      // 玻璃/水/栅栏这类透明面算"不挡"
bool         g_SpriteOccPlayers     = false;     // 队友/NPC 是否挡(默认不挡: 人挡人太烦)
unsigned int g_SpriteTraceMask      = P2DS_TRACE_MASK_SOLID & ~0x2u;   // 去掉 CONTENTS_WINDOW(0x2 = 玻璃)
void*        g_SpriteLocalEnt       = nullptr;   // 自己(永不挡自己)
void*        g_SpritePlayerEnts[34] = { nullptr };// 其他玩家 / NPC
int          g_SpritePlayerEntCount = 0;
DWORD        g_SpritePlayerEntTick  = 0;
int          g_SpriteOccTransHits   = 0;         // 命中但被判成透明的次数(诊断)
char         g_SpriteOccLastSurf[64] = "-";
unsigned int g_SpriteOccLastFlags   = 0;
int          g_SpriteOccLastProps   = 0;
int          g_SpriteOccLastContents = 0;
int          g_SpriteOccLastVerdict  = -1;       // 0 = 挡, 1 = 透明不挡, -1 = 还没命中过
struct SpriteOccSurfRec {
    char         name[48];
    unsigned int flags;
    int          props;
    int          verdict;
};
SpriteOccSurfRec g_SpriteOccSurf[16];
int          g_SpriteOccSurfCount = 0;
// ---- 第九十八轮(玩家 m01187 "增加跟随模式")-----------------------------------
// 精灵本来钉死在一个世界坐标里, 玩家走开就留在原地(上一轮"不见了"的根因). 跟随模式让它
// 每帧重新贴到你身上; 三种跟法共用一个 tick, 用 g_SpriteFollow 选:
//   0 = 关(老行为)   1 = 始终在正前方   2 = 同伴式偏移   3 = 看不见/太远才追上来
int   g_SpriteFollow       = 0;
float g_SpriteFollowDist   = 200.0f;   // 模式 1/3 的正前方距离(世界单位)
float g_SpriteFollowSmooth = 0.0f;     // 0 = 每帧硬贴; >0 = 每秒逼近的比例(越大跟得越紧)
float g_SpriteFollowOff[3] = { 0.0f, 0.0f, 0.0f };  // 模式 2 的相对偏移(开启那一刻从当前位置算)
bool  g_SpriteFollowOffOk  = false;
// 第百六十五轮(玩家 m03660「贴精灵特别近的时候 视角稍微动一下 精灵会扭曲」): 近距离限制.
// 立牌是按"一条带一个屏幕包围盒/一张梯形"拼的, 贴到脸上时一条带的两条边在屏幕上差出几十像素,
// 包围盒互相压叠 => 看起来就是扭曲. 这个值 = 精灵包围球表面与眼睛至少留多少世界单位(0 = 关).
float g_SpriteNearMin      = 24.0f;
int   g_SpriteNearClamps    = 0;      // 累计被推开的帧数(诊断用, 不进存档)
// 第百六十六轮(玩家 m03780): 本体不透明度 80%, 外加"越近越淡"的近距离渐变.
// 渐变只按绘制距离算(用的是被 nearmin 推过之后的 spos), 所以贴到脸上时会停在最淡那一档而不是淡到看不见.
int   g_SpriteOpacity         = 80;      // 本体不透明度(%), 100 = 原来的样子
float g_SpriteFadeStart     = 180.0f;  // 眼睛到它的距离小于这个值开始变淡(世界单位)
float g_SpriteFadeEnd       = 72.0f;   // 到这个距离变到最淡
int   g_SpriteFadeFloor     = 30;      // 最淡时保留 base 的百分之多少(0 = 什么都不画)
DWORD g_SpriteFollowTick0  = 0;        // 上一次 tick 的时刻(算 dt)     // 当前这一帧是不是"一条都没画"
// ---- 第一百零二轮(玩家 m01953): 恐怖跟随(SCP-173 / 哭泣天使) -------------------
// 玩家原话: "玩家视角中没有 sprite 时, 将传送到玩家附近看不见的地方". 就是那套
// "被看着就冻住、没人看就位移"的雕像机制:
//   看着 = 一动不动; 看不见 = 瞬移到你身后看不见的地方, 而且每移一次就更近一点.
// 落点三条硬要求(缺一条就等于把它扔进墙里): 在你背对的一侧、从眼睛到它一路无遮挡
// (回头就该看见)、脚下有地面(向下射线打得中且起点不在几何体里). 与普通跟随互斥.
int   g_SpriteHorror         = 0;      // 1 = 恐怖跟随开
float g_SpriteHorrorDist     = 320.0f; // 第一次传送的距离(也是上限)
float g_SpriteHorrorMinDist  = 110.0f; // 步步逼近的下限
float g_SpriteHorrorSpread   = 40.0f;  // 允许偏离正后方多少度
float g_SpriteHorrorStep     = 0.85f;  // 每消失一次, 距离乘以这个数
float g_SpriteHorrorDelay    = 0.7f;   // 看不见多久它才动(秒); 0 = 立刻
float g_SpriteHorrorCur      = 0.0f;   // 当前这一级距离(0 = 还没起步)
bool  g_SpriteHorrorSeen     = false;  // 上一拍它是不是在你的视野里
bool  g_SpriteHorrorStarted  = false;  // 是否已经用过一次(第一次不缩距离)
DWORD g_SpriteHorrorTick0    = 0;      // 上一次"你看着它"或它上次移动的时刻
int   g_SpriteHorrorMoves    = 0;      // 累计移动次数(诊断用)
bool  g_SpriteUpright   = true;        // 立牌: 高边永远世界 +z, 抬头低头不再跟着相机倾斜(第七十九轮, 玩家 m08513)
// 第八十一轮(玩家 m08977): 立牌改用 ISurface::DrawTexturedPolygon(索引 104, 推算值)一次画真梯形.
// 分带矩形只能逼近梯形, 斜眼看/有高低差时轮廓永远是台阶; 真梯形是 4 个带 UV 的顶点, 边是直的.
// 第八十二轮实机(玩家 m08986): poly 1 时**一个像素都不画**(调用不抛异常, 日志也正常), poly 0 立刻出现.
// 第八十三轮查明(玩家 m09029 / m09041): 槽位没错, 是顶点**绕序**反了 —— 立牌的宽方向算成了屏幕
// 左侧, TL,TR,BR,BL 落到屏幕上变成顺时针, 被材质系统当背面整块剔掉, 所以既不抛异常也不出图.
// 宽方向已改成指向屏幕右侧(见 DrawWorldSprites 里的 hrx/hry), 于是这里默认回到 1 = 真梯形.
int   g_SpritePoly      = 1;           // 1 = 真梯形 DrawTexturedPolygon(默认), 0 = 只用分带矩形
int   g_SpritePolyFails = 0;           // 抛过几次异常; >0 = 本局永久回退, 不再试
int   g_SpritePolyClip  = 1;           // DrawTexturedPolygon 第 3 个参数 bClipVertices
int   g_SpritePolyRev   = 0;           // 顶点绕序反过来(诊断用, p2ds_sprite polyrev)
int   g_SpritePolySlot  = IDX_DRAWTEXTUREDPOLYGON;   // 虚表槽位(第百二十五轮起固定; 没有现场换槽位的命令了)
FnDrawTexturedPolygon g_SpritePolyFn = nullptr;   // 懒取的函数指针(槽位一换就清空重取)
bool  g_SpritePolyLogged = false;      // 第一次成功调用留一行日志(诊断用)

// 第百一十三轮(玩家 m03509 给了 SAR 1.15.6 源码): 最稳的一条路不是猜矩阵, 是让引擎自己投影.
// SAR 的 HUD 从不读 WorldToScreenMatrix, 它把每个点交给 IVDebugOverlay::ScreenPosition(Windows 下
// 虚表 12), 由引擎用当前 CViewSetup 算 —— 相机位置/视角/fov/蹲下/+zoom 全在引擎手里, 一次虚调用.
// 所以这里引一条新后端: 能用就让引擎算, 拿不到/抛异常就退回原来的手工投影(= 和以前一模一样).
void* g_SpriteOverlay      = nullptr;   // IVDebugOverlay004
FnDebugScreenPosition g_SpriteScreenPos = nullptr;
int   g_SpriteOverlayState = 0;         // 0 = 还没试, 1 = 可用, -1 = 这台机器上没有
// 第百三十一轮(玩家 m07150 "恢复成之前的那种顺滑的样子"): 默认重新打开.
// 记录里第百一十三/一百一十八轮的"开局非常顺滑"就是这条路在工作 —— 引擎拿当前 CViewSetup 算,
// 相机位置/视角/fov/蹲下/+zoom 全在引擎手里, 我们不用自己建模.
// 第百三十轮把它默认关掉, 是因为当时槽位写的是 11(等于头文件里的 AddCoordFrameOverlay): 那一版
// 要么静默返回(哨兵没被写), 要么直接 0xC0000005. slot 12 是 SAR 在 Windows 上用的那个, 它的问题
// 只在"主菜单/换关/暂停"这些视图矩阵还没就绪的时刻(写回 NaN) —— 正常游玩是好的. 所以现在:
// 默认开; NaN 只退避并复用上次成功值; 抛异常才计数, 连续 8 次才关.
int   g_SpriteEngProj      = 1;         // 0 = 关(纯手工投影), 1 = 引擎投影(默认, IVDebugOverlay004 slot 12)
int   g_SpriteEngProjFaults = 0;        // 连续失败次数(第百一十八轮: 只用来退避/重解析, 不再自动关闭)
int   g_SpriteEngProjCalls = 0;         // 累计调用次数(状态页显示, 证明这条路真的在用)
// 第百一十八轮(玩家 m04403): 一局里"先非常顺滑, 过一会打回手工投影" —— 旧逻辑是连续 30 次失败就永久关,
// 而一帧要投影 4~6 个点, 所以 8 帧的瞬时问题就能把整条后端打掉. 现在只退避, 不关闭.
int   g_SpriteEngProjResolves   = 0;    // 失败够久时重新解析 VDebugOverlay004 的次数
DWORD g_SpriteEngProjRetry      = 0;    // 冷却到这个 tick 才允许再试(0 = 不冷却)
unsigned long g_SpriteEngProjLastCode = 0;  // 最近一次异常码(0 = 没抛异常, 只是没写出可用数值)
int   g_SpriteEngProjExceptions = 0;    // 第百三十一轮: 抛异常的次数(冷却 1500 ms, 连续 8 次才关掉这条路)
// 第百四十轮(玩家 m01096): 精灵贴到相机上、或从画面边缘出去时, 这个 build 的 ScreenPosition 会把相机
// 背后的点写成 -1e9 级垃圾(哨兵写回了, 数值不可用). 那是正常的几何情况, 不是引擎坏 —— 以前它每个点
// 打一行, 一帧 4~6 个点, 控制台直接刷屏. 现在: 垃圾值只进 offscreen 计数; 真故障才按"进入失败 /
// 恢复"两个状态各打一行(少于 500 ms 的抖动一行都不打).
int   g_SpriteEngProjOffscreen   = 0;    // 点落在相机背后/近裁剪面之后: 引擎写回垃圾值的累计次数(正常情况)
bool  g_SpriteEngProjFailing     = false; // 正在连续真故障(日志按状态翻转打, 不按次数)
bool  g_SpriteEngProjFailLogged  = false; // 这一段已经打过"还在失败"那一行
DWORD g_SpriteEngProjFailSince   = 0;    // 这一段真故障是何时开始的
DWORD g_SpriteEngProjFailLogTick = 0;    // 上一次打"还在失败"的时间(30 s 一次)
int   g_SpriteEngProjFailStreak  = 0;    // 这一段一共失败了多少个点(恢复日志用)
// 第百二十二轮(玩家 m04922 "sprite 也在上下抽"): 引擎投影偶发写回 NaN, 一失败就整帧退回手工投影,
// 精灵于是在两套投影的结果之间逐帧跳. 这里给每个绘制槽位留一份上次成功的屏幕坐标, 300 ms 内失败就用它.
struct SpriteEngHold { float x, y; DWORD tick; };
SpriteEngHold g_SpriteEngHold[8];       // 0..3 = 立牌四角, 4..5 = 姿态路的脚下/头顶
int   g_SpriteEngHoldIdx = 0;           // 一次绘制内递增, DrawWorldSprites 开头归零
int   g_SpriteEngHolds   = 0;           // 用掉缓存(没有真调引擎)的次数
float g_SpriteEyeLive       = 64.0f;      // 由矩阵相机平面反解出来的眼睛高度(蹲下时会变)

// ---- 第九十四轮(玩家 m00856): 手工投影的两个写死值改成读实时值 ----
// 引擎矩阵(slot 36)在 Portal 2 9568 上一直抛异常, 整局都走手工投影, 于是:
//   (a) 蹲下: 眼睛高度写死 64, 真实值在玩家实体的网络字段 m_vecViewOffset.z(蹲下约 40);
//   (b) 缩放: fov 写死 90, 控制台改 fov / fov_desired 之后投影不跟着变.
// 两个量引擎里都有: 前者走 p2dmeta::GetLocalViewOffset(网络表), 后者走 ICvar 找到的 ConVar
// (m_fValue 偏移 44, 见 ConCmd.hpp). 采样与相机位置同一节拍(30 Hz), 拿不到就退回写死值.
bool  g_SpriteLive        = true;    // 1 = 手工投影用实时眼睛高度/fov(默认), 0 = 回到写死值
bool  g_SpriteEyeOffOk    = false;   // 上一拍是否读到了 m_vecViewOffset
float g_SpriteEyeOff      = 64.0f;   // 最新读到的眼睛离地高度
bool  g_SpriteFovLiveOk   = false;   // 上一拍是否读到了 fov
float g_SpriteFovLive     = 90.0f;   // 最新读到的 fov(手工投影用它)
const char* g_SpriteFovSrc = "-";   // 这个值来自哪个变量(cl_fov / fov_desired / fov)
float g_SpriteCvFov       = -1.0f;   // 诊断: 三个候选变量各自的值, -1 = 引擎里没有这个变量
float g_SpriteCvDesired   = -1.0f;
float g_SpriteCvClFov     = -1.0f;

// ---- 蹲下过渡 + +zoom 的 fov ----
// 第百零三轮(玩家 m02082)修正: 插件里**不再**自己插值. 第一百轮加过一条 90 单位/秒的线性斜坡,
// 那在"蹲到底才跳变"的旧数据源上看起来像过渡, 实际是又叠了一层 0.4 s 延迟, 玩家实测比不修还差.
// 现在高度直接取引擎给的当前值(m_vecViewOffset 本身就是插值好的); 拿不到时 PlayerMeta 用
// m_bDucked/m_bDucking 推引擎自己的 400/200 ms 曲线, 一样是连续的 —— 谁都不需要二次平滑.
float g_SpriteEyeRaw     = 64.0f;   // 引擎给的当前眼睛高度(GetLocalViewOffset)

// 第百零五轮(玩家 m02339): FL_DUCKING 那条路只有"蹲到底才跳变"的阶跃, 而玩家要的是蹲的过程里
// 精灵跟着眼睛一起沉下去. 引擎的曲线只由"蹲键按住多久"决定(SimpleSpline, 400 ms 下 / 200 ms 上),
// 所以这里跟 +zoom 一样从 config.cfg 里找 bind "<键>" "+duck", 按住期间自己积分同一条曲线;
// FL_DUCKING 的两个跳变(蹲完置位 / 起完清零)只当校正点, 不再当唯一数据源.
int   g_SpriteDuckKey      = 0;     // +duck 绑定的 VK 码(0 = 还没解析 / 没找到)
char  g_SpriteDuckKeyName[32] = "-";// 绑定名(CTRL 之类), 只用于日志 / 状态页
bool  g_SpriteDuckHeld     = false; // 本拍按住没有


// +zoom(第百零八轮重做): 玩家 m02787 实测这游戏的 +zoom 是"按一下切换"(+zoom 一按进入缩放,
// 再按一次退出, -zoom 无效; +zoom_in / +zoom_out 是任意状态强制进出). 所以"按住才算缩放"的
// 按键轮询从根上就是错的 —— 改成直接读引擎状态: 网络字段 m_iFOV(0 = 没缩放, 45 = 缩放中) +
// 过渡时长 m_Local.m_flFOVRate, 见 p2dmeta::GetLocalFovState.
int   g_SpriteZoomAuto    = 1;      // 1 = 跟引擎的缩放状态(默认), 0 = 永远按 cl_fov/fov_desired 画
int   g_SpriteZoomIFov    = 0;      // 最近一拍读到的 m_iFOV(0 = 没缩放)
int   g_SpriteZoomIFovStart = 0;    // 过渡起点(诊断用)
float g_SpriteZoomRate    = 0.2f;   // 过渡秒数(m_flFOVRate, 读不到就 0.2)
bool  g_SpriteZoomStateOk = false;  // m_iFOV 能不能读到
float g_SpriteFovDraw     = 90.0f;  // 本拍投影实际用的 fov(含缩放过渡)
const char* g_SpriteFovDrawSrc = "-";// 它的来源, 状态页/日志用

// Ray_t 的布局(SDK public/cmodel.h:60): 四个 VectorAligned(各 16 字节, 16 对齐)
// + const matrix3x4_t* + 两个 bool; sizeof = 80, 整体 16 字节对齐.
struct __declspec(align(16)) P2dsVec4F { float x, y, z, w; };
struct __declspec(align(16)) P2dsRayT {
    P2dsVec4F    start;                // 偏移 0
    P2dsVec4F    delta;                // 偏移 16
    P2dsVec4F    startOffset;          // 偏移 32
    P2dsVec4F    extents;              // 偏移 48
    const void*  worldAxisTransform;   // 偏移 64
    bool         isRay;                // 偏移 68
    bool         isSwept;              // 偏移 69
};

// ITraceFilter 的最小实现(SDK public/engine/IEngineTrace.h): 虚表顺序 [0] ShouldHitEntity,
// [1] GetTraceType. 返回 1 = TRACE_WORLD_ONLY, 也就是"只和世界几何(刷子)相交".
// 第百二十一轮: 过滤器行为跟着 g_SpriteOccEnt 走.
// 档 0/1 一律不碰实体(静态道具由 TraceRay 的内容掩码决定); 档 2 才逐个问实体.
// 自己永远不挡自己; 其他玩家/NPC 默认也不挡(g_SpriteOccPlayers 打开才挡).
class P2dsWorldTraceFilter {
public:
    virtual bool ShouldHitEntity(void* entity, int contentsMask) {
        (void)contentsMask;
        if (g_SpriteOccEnt < 2) return false;
        if (entity == nullptr) return false;
        if (entity == g_SpriteLocalEnt) return false;
        if (!g_SpriteOccPlayers) {
            for (int i = 0; i < g_SpritePlayerEntCount; ++i) {
                if (g_SpritePlayerEnts[i] == entity) return false;
            }
        }
        return true;
    }
    virtual int GetTraceType() const { return (g_SpriteOccEnt > 0) ? 0 : 1; }
};

// 真正调 IEngineTrace::TraceRay 的地方(单独一个函数, 好让 SEH 包住).
// 万一索引对不上: 只关掉遮挡, 绝不让异常冒出去.
bool SpriteCallTraceRay(void* iface, const void* ray, unsigned int mask, void* filter, void* traceOut) {
    if (!iface || !g_SpriteTraceRay) return false;
    FnSpriteTraceRay fn = reinterpret_cast<FnSpriteTraceRay>(g_SpriteTraceRay);
    __try {
        fn(iface, ray, mask, filter, traceOut);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_SpriteOccDisable = true;
        ConsoleMsg("P2DS: sprite: WARNING: occlusion trace raised an exception -> occlusion OFF "
                   "(p2ds_sprite occ 1 turns it back on)\n");
        return false;
    }
    return true;
}

// ---- 第百二十一轮: 实体 / 材质辅助 ----
// 玩家实体指针 2 秒刷新一次(纯引擎接口调用, 不碰 datamap).
void SpriteRefreshPlayerEnts() {
    const DWORD now = GetTickCount();
    if (g_SpritePlayerEntTick != 0 && static_cast<long>(now - g_SpritePlayerEntTick) < 2000) return;
    g_SpritePlayerEntTick  = now;
    g_SpriteLocalEnt       = p2dmeta::GetLocalEntity();
    const int n            = p2dmeta::GetPlayerEntities(g_SpritePlayerEnts, 34);
    g_SpritePlayerEntCount = (n < 0) ? 0 : ((n > 34) ? 34 : n);
}

// SEH 里复制一个 C 串: 表面名/材质名是引擎给的指针, 不能直接信.
bool SpriteCopyCStr(const void* src, char* out, size_t cap) {
    if (!src || !out || cap == 0) return false;
    out[0] = 0;
    __try {
        const char* p = static_cast<const char*>(src);
        size_t i = 0;
        for (; i + 1 < cap; ++i) {
            const char c = p[i];
            if (c == 0) break;
            out[i] = c;
        }
        out[i] = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out[0] = 0;
        return false;
    }
    return true;
}

// 表面判定: 1 = 透明(不挡), 0 = 不透明(挡), -1 = 判不出来(调用方按挡处理)
int SpriteSurfaceVerdict(const char* matName, unsigned int flags) {
    // SURF_SKY 0x4 / SURF_WARP 0x8(水面扭曲) / SURF_TRANS 0x10.
    // 第百六十二轮第三批(玩家 m02724 "有些判断不对"): SURF_NODRAW 0x80 以前被算成透明 —— 错的:
    // nodraw 只是"引擎不画这个面", 它照样挡人(func_brush 用 nodraw 做的隐形墙就是典型).
    if (flags & (0x4u | 0x8u | 0x10u)) return 1;
    static const char* const kSoft[] = {
        "glass", "window", "warp", "water", "goo", "slime", "refract", "puddle",
        "transparent", "grate", "fence", "chainlink", "chain_link", "screen", "energy"
    };
    static const char* const kHard[] = {
        "metal", "concrete", "brick", "tile", "wall", "rock", "wood", "plaster",
        "block", "girder", "pipe", "stone", "steel", "panel"
    };
    // 硬表先跑: 以前软表先跑, "metal_grate" 先命中 "grate" -> 实心金属格栅被判透明.
    // 材质名里同时出现两种词时, 实心词更能代表它到底是什么.
    for (int i = 0; i < static_cast<int>(sizeof(kHard) / sizeof(kHard[0])); ++i) {
        if (NameContains(matName, kHard[i])) return 0;
    }
    for (int i = 0; i < static_cast<int>(sizeof(kSoft) / sizeof(kSoft[0])); ++i) {
        if (NameContains(matName, kSoft[i])) return 1;
    }
return -1;       // 名字判不出来 -> 调用方按挡处理(材质测试那条路已删: 没有命令能打开它)
}

// 每种表面只记一行日志(上限 16 种), 免得每帧刷屏; 同时把最近一次命中存下来给状态页.
void SpriteNoteSurface(const char* name, unsigned int flags, int props, int contents, int verdict) {
    g_SpriteOccLastFlags    = flags;
    g_SpriteOccLastProps    = props;
    g_SpriteOccLastContents = contents;
    g_SpriteOccLastVerdict  = verdict;
    snprintf(g_SpriteOccLastSurf, sizeof(g_SpriteOccLastSurf), "%s", name);
    for (int i = 0; i < g_SpriteOccSurfCount; ++i) {
        if (_stricmp(g_SpriteOccSurf[i].name, name) == 0) return;
    }
    if (g_SpriteOccSurfCount >= 16) return;
    SpriteOccSurfRec& rec = g_SpriteOccSurf[g_SpriteOccSurfCount++];
    snprintf(rec.name, sizeof(rec.name), "%s", name);
    rec.flags   = flags;
    rec.props   = props;
    rec.verdict = verdict;
    ConsoleMsg("P2DS: sprite: occlusion: surface \"%s\" (flags 0x%04X, surfaceProps %d, contents 0x%X) -> %s\n",
               rec.name, flags, props, contents,
               (verdict == 1) ? "transparent, it does not block the sprite"
                              : ((verdict == 0) ? "opaque, it blocks the sprite" : "unknown, treated as opaque"));
}

// trace_t 里 surface 在偏移 60(name@60, surfaceProps@64, flags@66), contents@48 —— 见 public/gametrace.h.
bool SpriteOccHitTransparent(unsigned char* traceBuf) {
    if (!g_SpriteOccGlass) return false;
    const void*  namePtr  = nullptr;
    unsigned int flags    = 0;
    int          props    = 0;
    int          contents = 0;
    memcpy(&namePtr,  traceBuf + 60, sizeof(namePtr));
    memcpy(&flags,    traceBuf + 66, sizeof(flags));
    memcpy(&props,    traceBuf + 64, sizeof(props));
    memcpy(&contents, traceBuf + 48, sizeof(contents));
    char name[48];
    if (!SpriteCopyCStr(namePtr, name, sizeof(name)) || !name[0]) {
        snprintf(name, sizeof(name), "%s", "(no material)");
    }
    int verdict = SpriteSurfaceVerdict(name, flags);
    if (verdict < 0) verdict = 0;
    SpriteNoteSurface(name, flags, props, contents, verdict);
    if (verdict == 1) {
        ++g_SpriteOccTransHits;
        return true;
    }
    return false;
}

void SpriteRecalcTraceMask() {
    g_SpriteTraceMask = P2DS_TRACE_MASK_SOLID;
    if (g_SpriteOccGlass) g_SpriteTraceMask &= ~0x2u;    // 玻璃刷子(只有 CONTENTS_WINDOW)直接穿过去
}

const char* SpriteOccEntName() {
    switch (g_SpriteOccEnt) {
        case 0:  return "world brushes only (TRACE_WORLD_ONLY)";
        case 1:  return "world + static props (no entities)";
        default: return g_SpriteOccPlayers ? "world + props + every entity (players included)"
                                           : "world + props + entities, other players excluded";
    }
}
// 从 from 到 to 打一条射线: true = 中途被挡住了(世界刷子 + 按 g_SpriteOccEnt 决定的实体).
// trace_t(SDK public/gametrace.h) 里只读两个字段: fraction(偏移 44) 与 startsolid(偏移 55),
// 所以给一个 160 字节的缓冲就够, 不必把整个 trace_t 完整重定义一遍(免得布局写错反而更危险).
bool SpriteSegmentBlocked(const float* from, const float* to) {
    if (!g_SpriteTrace || !g_SpriteTraceRay || g_SpriteOccDisable) return false;
    if (g_SpriteOccEnt > 0) SpriteRefreshPlayerEnts();
    // 第百六十二轮第二批(玩家 m02712 "前面是个透明贴图 而后面是个墙 他好像也会显示"):
    // 以前"第一个命中是透明的"就直接 return false —— 于是透明的玻璃/贴花/天空盒之后的墙永远查不到,
    // 精灵就整块盖在墙上. 现在透明命中只算"穿过这一层", 从命中点往后挪半个单位继续查, 最多 4 层.
    float cur[3] = { from[0], from[1], from[2] };
    for (int pass = 0; pass < 4; ++pass) {
        alignas(16) P2dsRayT ray;
        memset(&ray, 0, sizeof(ray));
        ray.start.x = cur[0];
        ray.start.y = cur[1];
        ray.start.z = cur[2];
        ray.delta.x = to[0] - cur[0];
        ray.delta.y = to[1] - cur[1];
        ray.delta.z = to[2] - cur[2];
        ray.isRay   = true;
        ray.isSwept = true;
        P2dsWorldTraceFilter filter;
        alignas(8) unsigned char traceBuf[160];
        memset(traceBuf, 0, sizeof(traceBuf));
        if (!SpriteCallTraceRay(g_SpriteTrace, &ray, g_SpriteTraceMask, &filter, traceBuf)) return false;
        float fraction = 1.0f;
        memcpy(&fraction, traceBuf + 44, sizeof(fraction));
        const unsigned char startsolid = traceBuf[55];
        g_SpriteLastFrac  = fraction;
        g_SpriteLastSolid = (int)startsolid;
        ++g_SpriteOccCalls;
        if (fraction >= 0.999f && startsolid == 0) return false;
        // 打到东西之后再看它是不是透明的(玻璃/水/栅栏不挡)
        if (!SpriteOccHitTransparent(traceBuf)) return true;
        // 透明层: 沿这条线往后挪过命中点再查下一层
        const float dx = to[0] - cur[0];
        const float dy = to[1] - cur[1];
        const float dz = to[2] - cur[2];
        const float len = sqrtf(dx * dx + dy * dy + dz * dz);
        if (len < 1.0f) return false;
        const float step = fraction * len + 0.5f;
        if (step >= len) return false;
        cur[0] += dx * (step / len);
        cur[1] += dy * (step / len);
        cur[2] += dz * (step / len);
    }
    return false;   // 连穿 4 层透明都没碰到实体: 当没挡(与旧行为一致)
}

// 第百零七轮: 上一拍算遮挡时用的输入(眼睛 / 精灵脚下 / 右向量 / 世界尺寸 / 带数).
// 只要这些都没变, 可见性就与上一拍逐条相同 —— 站着不动时每帧 48 条射线全是白打.
static bool  s_OccHad     = false;
static float s_OccEye[3]  = { 0.0f, 0.0f, 0.0f };
static float s_OccPos[3]  = { 0.0f, 0.0f, 0.0f };
static float s_OccRight[3] = { 0.0f, 0.0f, 0.0f };
static float s_OccW = 0.0f, s_OccH = 0.0f;
static int   s_OccBands = -1;
// 第百二十三轮(玩家 m05060 "玩家如果位置不动 精灵就不会刷新 ... 挡住后放下仍然不显示"):
// 只按输入变化决定重算的代价是 —— 站着不动时箱子/门/物理道具照旧在动, 遮挡结果却停在旧值:
// 精灵要么永远挡不住, 要么被挡住之后再也不出现. 所以再加一道最大年龄: 静止时至少每 100 ms 重算
// 一次(10 Hz; 每次 16 条带 x 3 条射线), 动起来照旧每帧.
static DWORD s_OccLastTick = 0;
static const DWORD kOccMaxAgeMs = 100;
// 第百三十轮(玩家 m06752 "sprite 又开始卡卡的"): 坐标采样恢复成每帧之后, "按输入变化"这条闸
// 会让 16 带 x 3 条射线跟着帧率走(300 fps = 14,400 条/秒). 射线比读 3 个 float 贵几个数量级,
// 所以再压一道下限: 两次重算至少隔 30 Hz. 带的可视性是布尔量, 33 ms 的滞后看不出来.
static const DWORD kOccMinIntervalMs = 33;

// 第百三十轮(玩家 m06752 "偶尔闪烁"): 每条带原来是 3 条射线过半就翻, 站在墙边/门框边时
// 几条带的判定会在相邻两拍之间来回跳, 看上去就是横向条纹在闪. 这里加一道迟滞:
// 一条带要真的换状态, 必须连续两拍都这么判(33 ms, 肉眼看不出来, 但足以滤掉单拍抖动).
static unsigned char s_OccRawPrev[P2DS_SPRITE_BANDS_MAX] = { 0 };

// 两个世界点差超过 0.05 单位才算"动了"(位置来自插值采样, 站着不动也会有 1e-4 级抖动).
bool SpriteOccMoved3(const float* a, const float* b) {
    for (int i = 0; i < 3; ++i) {
        float d = a[i] - b[i];
        if (d < 0.0f) d = -d;
        if (d > 0.05f) return true;
    }
    return false;
}

// 重算每条带的可见性. 两道闸: ① g_SpriteOccHz > 0 时的时间节流 ② 输入没变化就整拍跳过.
// eye = 眼睛世界坐标; pos = 精灵脚下; right = 相机右向量; worldW/worldH = 精灵世界尺寸.
// 每帧推进一次(与射线的 33 ms 节流无关): 变暗 tau 18 ms / 变亮 tau 35 ms,
// 95% 分别约 55 ms 与 105 ms 收完 —— 眼睛基本看不出"一块一块地变".
void SpriteBandFadeTick() {
    static ULONGLONG s_FadeLast = 0;
    const ULONGLONG now = GetTickCount64();
    if (s_FadeLast == 0) { s_FadeLast = now; return; }
    float dt = (float)((double)(now - s_FadeLast) / 1000.0);
    s_FadeLast = now;
    if (dt <= 0.0f) return;
    if (dt > 0.10f) dt = 0.10f;                 // 卡了一帧(切图/暂停)不要一次跳完
    for (int i = 0; i < P2DS_SPRITE_BANDS_MAX; ++i) {
        const int want = g_SpriteBandWant[i];
        const int cur  = g_SpriteBandAlpha[i];
        if (cur == want) {
            if (g_SpriteBandVis[i] != (cur >= 24)) g_SpriteBandVis[i] = (cur >= 24);
            continue;
        }
        const float tau = (want < cur) ? 0.018f : 0.035f;
        const float k   = 1.0f - expf(-dt / tau);
        int v = (int)((float)cur + ((float)want - (float)cur) * k + 0.5f);
        if (v < 0) v = 0;
        if (v > 255) v = 255;
        // 收尾: 差 2 以内直接贴到目标, 免得永远差一点点
        if (want > cur && want - v <= 2) v = want;
        if (want < cur && v - want <= 2) v = want;
        g_SpriteBandAlpha[i] = (unsigned char)v;
        g_SpriteBandVis[i]   = (v >= 24);
    }
}

void SpriteUpdateOcclusion(const float* eye, const float* pos, const float* right,
                           float worldW, float worldH) {
    const int bands = (g_SpriteBandCount > 0) ? g_SpriteBandCount : P2DS_SPRITE_BANDS_DEF;
    if (!g_SpriteOcc || !g_SpriteTrace || !g_SpriteTraceRay || g_SpriteOccDisable) {
        for (int i = 0; i < P2DS_SPRITE_BANDS_MAX; ++i) {
            g_SpriteBandVis[i]   = true;
            g_SpriteBandAlpha[i] = 255;
        }
        g_SpriteAllCulled = false;
        s_OccHad = false;
        return;
    }
    if (g_SpriteOccHz > 0) {                       // 0 = 不按时间限制(默认)
        const DWORD now = GetTickCount();
        if (g_SpriteOccTick != 0 && (now - g_SpriteOccTick) < (DWORD)(1000 / g_SpriteOccHz)) return;
        g_SpriteOccTick = now;
    }
    if (s_OccHad && (GetTickCount() - s_OccLastTick) < kOccMinIntervalMs) {
        ++g_SpriteOccSkips;                        // 距上一拍不到 33 ms: 射线不跟着帧率涨
        return;
    }
    if (s_OccHad && s_OccBands == bands && s_OccW == worldW && s_OccH == worldH &&
        (GetTickCount() - s_OccLastTick) < kOccMaxAgeMs &&
        !SpriteOccMoved3(eye, s_OccEye) && !SpriteOccMoved3(pos, s_OccPos) &&
        !SpriteOccMoved3(right, s_OccRight)) {
        ++g_SpriteOccSkips;                        // 什么都没动: 上一拍的结果就是这一拍的
        return;
    }
    // 第百六十二轮: 5 条射线(更细的横向轮廓)算出这条带"有多少是通的", 换成 0..255 的不透明度.
    // 台阶之所以是台阶, 是因为以前一条带只有两态; 现在边界那几条带各有自己的透明度, 看上去是渐变.
    static const float kSide[5] = { -0.5f, -0.25f, 0.0f, 0.25f, 0.5f };
    for (int i = 0; i < bands && i < P2DS_SPRITE_BANDS_MAX; ++i) {
        // i = 0 是最上面那一条
        const float t  = ((float)i + 0.5f) / (float)bands;
        const float wz = pos[2] + worldH * (1.0f - t);
        int clear = 0;
        for (int s = 0; s < 5; ++s) {
            float to[3];
            to[0] = pos[0] + right[0] * worldW * kSide[s];
            to[1] = pos[1] + right[1] * worldW * kSide[s];
            to[2] = wz;
            if (!SpriteSegmentBlocked(eye, to)) ++clear;
        }
        const int want = clear * 255 / 5;          // 0 = 整条被挡, 255 = 整条通
        // 玩家 m02820「能不能让渐变再快一点 尽量看不出瑕疵」: 平滑不再在这里按"每拍固定比例"做,
        // 改成只记目标值, 由每帧的 SpriteBandFadeTick 按时间常数推进(帧率越高越快, 且与 33 ms
        // 的射线节流脱钩). 原来一拍一个台阶, 帧率一高反而更慢.
        g_SpriteBandWant[i]  = (unsigned char)want;
        g_SpriteBandVis[i]   = (want >= 24);        // 低于这个值就当"看不见"(统计与整体剔除都用它)
        s_OccRawPrev[i]      = (unsigned char)(want >> 4);
    }
    for (int i = bands; i < P2DS_SPRITE_BANDS_MAX; ++i) {
        g_SpriteBandVis[i]   = true;
        g_SpriteBandAlpha[i] = 255;
    }

    // 第九十七轮(玩家 m01079 "sprite 不见了"): 一条带都没剩下时说明整块精灵被墙/地板挡穿,
    // 光看屏幕分不清是"没画"还是"被剔掉", 所以在切换成全遮的那一刻打一行, 附带 trace 的证据.
    int visible = 0;
    for (int i = 0; i < bands && i < P2DS_SPRITE_BANDS_MAX; ++i) {
        if (g_SpriteBandVis[i]) ++visible;
    }
    if (visible == 0 && !g_SpriteAllCulled) {
        ConsoleMsg("P2DS: sprite: occlusion culled ALL %d band(s) -> nothing is drawn.  "
                   "eye=(%.1f,%.1f,%.1f) sprite=(%.1f,%.1f,%.1f) last trace fraction=%.3f startsolid=%d\n",
                   bands, eye[0], eye[1], eye[2], pos[0], pos[1], pos[2],
                   g_SpriteLastFrac, g_SpriteLastSolid);
        ConsoleMsg("P2DS: sprite:   the sprite is probably behind a wall / inside geometry; "
                   "p2ds_sprite_occ_off draws it anyway (p2ds_sprite_front 200 re-places it in front of you)\n");
    }
    g_SpriteAllCulled = (visible == 0);

    // 记住这一拍的输入, 下一拍用它判断"要不要重算"
    for (int i = 0; i < 3; ++i) {
        s_OccEye[i]   = eye[i];
        s_OccPos[i]   = pos[i];
        s_OccRight[i] = right[i];
    }
    s_OccW = worldW; s_OccH = worldH; s_OccBands = bands; s_OccHad = true;
    s_OccLastTick = GetTickCount();
}

// 把解出来的 RGBA 切成 N 条横带, 每条一个独立纹理 id. 返回 false = 走不通(调用方退回整张图).
// 注意: 只有 procedural 纹理(CreateNewTextureID 第二参数 = true)才能被 DrawSetTextureRGBA
// 真的绑上 mip —— 这条结论是第七十四轮实机日志(size=0x0 那次)换来的.
bool SpriteUploadBands(const unsigned char* rgba, int w, int h) {
    if (!g_Surface || !CreateNewTextureID || !DrawSetTextureRGBA || !DrawGetTextureSize) return false;
    if (!rgba || w <= 0 || h <= 0) return false;
    g_SpriteBandCount = 0;
    int bands = g_SpriteBandsWanted;
    if (bands < 2) bands = 0;
    if (bands > P2DS_SPRITE_BANDS_MAX) bands = P2DS_SPRITE_BANDS_MAX;
    if (bands > 0 && h < bands * 2) bands = 0;      // 图太矮, 切了也是一堆糊条
    if (bands == 0) return false;
    for (int i = 0; i < P2DS_SPRITE_BANDS_MAX; ++i) {
        g_SpriteBandTex[i]   = -1;
        g_SpriteBandVis[i]   = true;
        g_SpriteBandAlpha[i] = 255;
    }
    const size_t rowBytes = (size_t)w * 4;
    for (int i = 0; i < bands; ++i) {
        const int y0 = (int)((long long)h * i / bands);
        const int y1 = (int)((long long)h * (i + 1) / bands);
        if (y1 <= y0) { g_SpriteBandCount = 0; return false; }
        int id = CreateNewTextureID(g_Surface, true);
        if (id <= 0) {
            ConsoleMsg("P2DS: sprite: bands: CreateNewTextureID failed at band %d, "
                       "falling back to a single texture\n", i);
            g_SpriteBandCount = 0;
            return false;
        }
        DrawSetTextureRGBA(g_Surface, id, rgba + rowBytes * (size_t)y0, w, y1 - y0);
        int tw = 0, th = 0;
        DrawGetTextureSize(g_Surface, id, tw, th);
        if (tw <= 0 || th <= 0) {
            ConsoleMsg("P2DS: sprite: bands: band %d upload did not take (size=%dx%d), "
                       "falling back to a single texture\n", i, tw, th);
            g_SpriteBandCount = 0;
            return false;
        }
        g_SpriteBandTex[i] = id;
    }
    g_SpriteBandCount = bands;
    return true;
}

// 材料名归一: "materials/bag.vmt" -> 引擎要的 "bag.vmt"(去掉 materials\ 前缀).
void SpriteMakeEngineName(const char* mat, char* out, size_t cap) {
    out[0] = 0;
    if (!mat) return;
    const char* p = mat;
    if (_strnicmp(p, "materials/", 10) == 0 || _strnicmp(p, "materials\\", 10) == 0) p += 10;
    snprintf(out, cap, "%s", p);
}

// 真正调用 ISurface::DrawSetTextureFile 的地方(单独一个函数, 好让 SEH 包住).
// 虚表索引 35 是由已实机验证的 36/37/38/39/40/41 推出来的: SDK 的 ISurface 里
// DrawSetTextureFile 紧挨在 DrawSetTextureRGBA 前面. 万一对不上也只让这一次
// 装载失败, 不能把游戏带走.
//
// 第七十四轮实机结论: 这条路**画出来是白方块** —— 引擎没把 mip 真的绑到我们
// 这个纹理 id 上. 所以现在只当对照组: 自解码失败时才试它.
bool SpriteCallSetTextureFile(const char* path) {
    if (!DrawSetTextureFile || !g_Surface || g_SpriteTex <= 0) return false;
    __try {
        DrawSetTextureFile(g_Surface, g_SpriteTex, path, 1, true);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_SpriteTex = -1;    // 这个 id 可能已经不可用了, 下次重建
        return false;
    }
    return true;
}

// 从 g_ContentDir("<root>p2ds_content") 反推游戏根目录(结尾带反斜杠).
void SpriteGameRoot(char* out, size_t cap) {
    out[0] = 0;
    const char* tail = "p2ds_content";
    const size_t tl = strlen(tail);
    const size_t n  = strlen(g_ContentDir);
    if (n > tl && _stricmp(g_ContentDir + n - tl, tail) == 0) {
        snprintf(out, cap, "%.*s", (int)(n - tl), g_ContentDir);
    }
}

// 在游戏目录里找一个材料文件: rel 形如 "materials/bag.vmt"(斜杠随意).
// 搜索顺序: p2ds_content(插件自己的目录, 最高优先) -> portal2_dlc3 -> portal2 -> portal2_dlc1 -> portal2_dlc2.
bool SpriteFindFile(const char* rel, char* out, size_t cap) {
    out[0] = 0;
    char norm[P2DS_SPRITE_MAT_MAX * 2];
    snprintf(norm, sizeof(norm), "%s", rel ? rel : "");
    for (char* p = norm; *p; ++p) {
        if (*p == '/') *p = '\\';
    }
    // 第百七十六轮(玩家 m04260「加一个我们自己创建的插件文件夹 并且权限最高」): 插件目录排第一.
    // 路径 = <游戏目录>\p2ds_content\materials\...; 好处是玩家换贴图不用碰游戏文件, 也不会被游戏更新覆盖.
    if (g_ContentDir[0] && norm[0]) {
        char mine[MAX_PATH];
        snprintf(mine, sizeof(mine), "%s\\%s", g_ContentDir, norm);
        if (GetFileAttributesA(mine) != INVALID_FILE_ATTRIBUTES) {
            snprintf(out, cap, "%s", mine);
            return true;
        }
    }
    char root[MAX_PATH] = {0};
    SpriteGameRoot(root, sizeof(root));
    if (!root[0]) return false;
    static const char* kDirs[4] = {"portal2_dlc3\\", "portal2\\", "portal2_dlc1\\", "portal2_dlc2\\"};
    for (int i = 0; i < 4; ++i) {
        char full[MAX_PATH];
        snprintf(full, sizeof(full), "%s%s%s", root, kDirs[i], norm);
        if (GetFileAttributesA(full) != INVALID_FILE_ATTRIBUTES) {
            snprintf(out, cap, "%s", full);
            return true;
        }
    }
    return false;
}

// 读 vmt 里的 $basetexture 值(它决定用哪张 vtf).
bool SpriteVmtBaseTexture(const char* vmtPath, char* out, size_t cap) {
    out[0] = 0;
    FILE* f = nullptr;
    if (fopen_s(&f, vmtPath, "rb") != 0 || !f) return false;
    char buf[8192];
    const size_t got = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[got] = 0;
    for (const char* p = buf; *p; ++p) {
        if (_strnicmp(p, "\"$basetexture\"", 14) != 0) continue;
        const char* v = strchr(p + 14, '\"');
        if (!v) return false;
        ++v;
        const char* e = strchr(v, '\"');
        if (!e) return false;
        const size_t len = (size_t)(e - v);
        if (len == 0 || len >= cap) return false;
        memcpy(out, v, len);
        out[len] = 0;
        return true;
    }
    return false;
}

// 自己把 vtf 解成 RGBA 再上传(第七十四轮). 这是圆形按钮图标验证过的路径:
// ISurface::CreateNewTextureID(false) + DrawSetTextureRGBA, 不经过材料系统.
// 第两百一十一轮: 解码之后的那一段(翻转 / 不透明包围盒 / 上传)抽成函数, 磁盘版与内嵌版共用.
static bool SpriteFinishRgba(unsigned char* rgba, int w, int h) {
    if (g_SpriteFlip && h > 1) {
        const size_t row = (size_t)w * 4;
        unsigned char* tmp = (unsigned char*)malloc(row);
        if (tmp) {
            for (int y = 0; y < h / 2; ++y) {
                unsigned char* a = rgba + (size_t)y * row;
                unsigned char* b = rgba + (size_t)(h - 1 - y) * row;
                memcpy(tmp, a, row);
                memcpy(a, b, row);
                memcpy(b, tmp, row);
            }
            free(tmp);
        }
    }
    // 第百五十六轮: 顺手量一次不透明包围盒(alpha <= 8 当透明). 像素在这一行之后就被 free 了,
    // 所以这里是唯一不用额外内存的时机; 判定失败也不影响画面, 只是命中区退回整张矩形.
    {
        int bx0 = w, by0 = h, bx1 = -1, by1 = -1;
        for (int y = 0; y < h; ++y) {
            const unsigned char* row = rgba + (size_t)y * (size_t)w * 4;
            for (int x = 0; x < w; ++x) {
                if (row[(size_t)x * 4 + 3] <= 8) continue;
                if (x < bx0) bx0 = x;
                if (x > bx1) bx1 = x;
                if (y < by0) by0 = y;
                if (y > by1) by1 = y;
            }
        }
        if (bx1 >= bx0 && by1 >= by0) {
            g_SpriteAlphaX0 = bx0; g_SpriteAlphaY0 = by0;
            g_SpriteAlphaX1 = bx1 + 1; g_SpriteAlphaY1 = by1 + 1;
        }
    }
    // 注意: DrawSetTextureRGBA 只认 procedural 纹理(CreateNewTextureID 第二个参数 = true),
    // 这条路就是右边圆形按钮图标一直在用的那条; 传 false 也能拿到 id, 但上传后
    // DrawGetTextureSize 仍报 0x0 (= 其实什么都没绑上). 第七十四轮末实机日志: size=0x0.
    // 第七十八轮: 先试"切成 N 条横带"上传(遮挡靠它一条一条决定画不画).
    // 失败就继续走下面的整张图老路 —— 宁可没有遮挡, 也不能没有图.
    if (SpriteUploadBands(rgba, w, h)) {
        free(rgba);
        g_SpriteTexW     = w;
        g_SpriteTexH     = h;
        g_SpriteTexReady = true;
        snprintf(g_SpriteTexMode, sizeof(g_SpriteTexMode), "bands");
        return true;
    }
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (g_SpriteTex <= 0) {
            g_SpriteTex = CreateNewTextureID(g_Surface, true);
        }
        int tw = 0, th = 0;
        if (g_SpriteTex > 0) {
            DrawSetTextureRGBA(g_Surface, g_SpriteTex, rgba, w, h);
            DrawGetTextureSize(g_Surface, g_SpriteTex, tw, th);
        }
        else {
            ConsoleMsg("P2DS: sprite: decode: CreateNewTextureID(procedural) failed\n");
        }
        if (tw > 0 && th > 0) {
            free(rgba);
            g_SpriteTexW     = tw;
            g_SpriteTexH     = th;
            g_SpriteTexReady = true;
            snprintf(g_SpriteTexMode, sizeof(g_SpriteTexMode), "decode");
            return true;
        }
        ConsoleMsg("P2DS: sprite: decode: upload did not take (size=%dx%d), retrying with a fresh texture id\n",
                   tw, th);
        g_SpriteTex = -1;          // 下一轮重建 id
    }
    free(rgba);
    return false;
}

// 第两百一十一轮(玩家 m07057 / m07183): 磁盘上没有这张图时, 用编进 DLL 的那一份.
// 发行物只有一个 p2ds.dll, 别人装插件不会顺手把 vtf 拷到 portal2_dlc3\materials,
// 所以 moyu 的 vtf 原样编进 src\P2dsSpriteData.hpp(gen_sprite.ps1 生成, 不依赖工程配置);
// 磁盘优先的规矩不变(自定义贴图照旧生效).
static bool SpriteLoadEmbedded(const char* engName) {
    const char* name = engName;
    const char* slash = strrchr(name, '/');
    if (slash) name = slash + 1;
    const char* back = strrchr(name, '\\');
    if (back) name = back + 1;
    char base[P2DS_SPRITE_MAT_MAX];
    snprintf(base, sizeof(base), "%s", name);
    char* dot = strrchr(base, '.');
    if (dot) *dot = 0;
    const P2dsSpriteBlob* blob = nullptr;
    for (int i = 0; i < kP2dsSpriteBlobCount; ++i) {
        if (_stricmp(base, kP2dsSpriteBlobs[i].name) == 0) { blob = &kP2dsSpriteBlobs[i]; break; }
    }
    if (!blob) return false;
    unsigned char* vtf = static_cast<unsigned char*>(malloc(blob->total));
    if (!vtf) {
        ConsoleMsg("P2DS: sprite: embedded: out of memory (%lu B)\n", (unsigned long)blob->total);
        return false;
    }
    size_t off = 0;
    for (int i = 0; i < blob->chunkCount; ++i) {
        memcpy(vtf + off, blob->chunks[i], blob->sizes[i]);
        off += blob->sizes[i];
    }
    if (off != (size_t)blob->total) {
        ConsoleMsg("P2DS: sprite: embedded: chunk table is broken (%lu B assembled, %lu B declared)\n",
                   (unsigned long)off, (unsigned long)blob->total);
        free(vtf);
        return false;
    }
    unsigned char* rgba = nullptr;
    int w = 0, h = 0;
    char err[160] = {0};
    const bool decoded = p2dsvtf::LoadMip0RgbaFromMemory(vtf, off, &rgba, &w, &h, err, sizeof(err));
    free(vtf);
    if (!decoded) {
        ConsoleMsg("P2DS: sprite: embedded: decode FAILED: %s (\"%s\", %lu B)\n",
                   err, base, (unsigned long)blob->total);
        return false;
    }
    ConsoleMsg("P2DS: sprite: using embedded \"%s\" (%dx%d, %lu B; disk copy not found)\n",
               base, w, h, (unsigned long)blob->total);
    return SpriteFinishRgba(rgba, w, h);
}

bool SpriteLoadFromDisk() {
    if (!g_Surface || !CreateNewTextureID || !DrawSetTextureRGBA || !DrawGetTextureSize) return false;
    // 第百五十六轮: 换了纹理, 上一张的不透明包围盒立刻作废(算不出来就按整张算).
    g_SpriteAlphaX0 = 0; g_SpriteAlphaY0 = 0; g_SpriteAlphaX1 = 0; g_SpriteAlphaY1 = 0;
    char eng[P2DS_SPRITE_MAT_MAX];
    SpriteMakeEngineName(g_SpriteMat, eng, sizeof(eng));      // "moyu.vmt"
    char relVmt[P2DS_SPRITE_MAT_MAX * 2];
    if (_strnicmp(eng, "materials", 9) == 0) {
        snprintf(relVmt, sizeof(relVmt), "%s", eng);
    } else {
        snprintf(relVmt, sizeof(relVmt), "materials/%s", eng);
    }
    size_t rl = strlen(relVmt);
    if (rl < 4 || _stricmp(relVmt + rl - 4, ".vmt") != 0) {
        snprintf(relVmt + rl, sizeof(relVmt) - rl, ".vmt");
    }
    char vmtPath[MAX_PATH] = {0};
    if (!SpriteFindFile(relVmt, vmtPath, sizeof(vmtPath))) {
        ConsoleMsg("P2DS: sprite: decode: cannot find \"%s\" on disk (looked in p2ds_content\\materials first, then portal2 + portal2_dlc1..3)\n", relVmt);
        return SpriteLoadEmbedded(eng);
    }
    char base[P2DS_SPRITE_MAT_MAX];
    char relVtf[P2DS_SPRITE_MAT_MAX * 2];
    if (SpriteVmtBaseTexture(vmtPath, base, sizeof(base))) {
        if (_strnicmp(base, "materials", 9) == 0) snprintf(relVtf, sizeof(relVtf), "%s", base);
        else snprintf(relVtf, sizeof(relVtf), "materials/%s", base);
    } else {
        snprintf(relVtf, sizeof(relVtf), "%s", relVmt);
        ConsoleMsg("P2DS: sprite: decode: no $basetexture in \"%s\", assuming same-name vtf\n", vmtPath);
    }
    size_t vl = strlen(relVtf);
    if (vl > 4 && _stricmp(relVtf + vl - 4, ".vmt") == 0) {
        relVtf[vl - 4] = 0;
        vl -= 4;
    }
    snprintf(relVtf + vl, sizeof(relVtf) - vl, ".vtf");
    char vtfPath[MAX_PATH] = {0};
    if (!SpriteFindFile(relVtf, vtfPath, sizeof(vtfPath))) {
        ConsoleMsg("P2DS: sprite: decode: vmt found at \"%s\" but \"%s\" is missing\n", vmtPath, relVtf);
        return SpriteLoadEmbedded(eng);
    }
    {
        int iw = 0, ih = 0, ifmt = 0, imips = 0, imj = 0, imn = 0, imip0 = 0;
        char ierr[160] = {0};
        if (p2dsvtf::ReadInfo(vtfPath, &iw, &ih, &ifmt, &imips, &imj, &imn, &imip0,
                              ierr, sizeof(ierr))) {
        }
    }
    unsigned char* rgba = nullptr;
    int w = 0, h = 0;
    char derr[160] = {0};
    if (!p2dsvtf::LoadMip0Rgba(vtfPath, &rgba, &w, &h, derr, sizeof(derr))) {
        ConsoleMsg("P2DS: sprite: decode: FAILED: %s (%s)\n", derr, vtfPath);
        return SpriteLoadEmbedded(eng);
    }
    return SpriteFinishRgba(rgba, w, h);
}

// 装载纹理(幂等): 成功一次以后直接复用; 失败只打日志, 不重试轰炸.
// 顺序: 自解码(第七十四轮, 实测可用的上传路径) -> 引擎装载(第七十三轮, 白方块对照组).
bool SpriteEnsureTexture() {
    // 第百二十六轮(玩家 m05956): 纹理的创建与上传绝不能在引擎自己的绘制回合里做.
    // 那一刻 MatSystemSurface 正被引擎使用, CreateNewTextureID / SetTextureFile 会顶掉它的状态,
    // 之后引擎自己画的 HUD / 菜单 / 控制台就一直错下去, 而且换回 layer 0 / 关掉精灵都救不回来.
    // 这一帧直接放弃, 下一帧在 Original 之后(UiFrameTick)补上.
    if (g_InEnginePaintCall) return false;
    // 注意: 分带模式下 g_SpriteTex 一直是 -1(带纹理各自有 id), 所以这里只看
    // g_SpriteTexReady —— 否则每帧都会重新解码+上传一次纹理.
    if (g_SpriteTexReady) return true;
    if (g_SpriteLoadFailed) return false;          // 上次失败过了, 等 reload / mat / on 重置
    if (!g_Surface) return false;
    if (SpriteLoadFromDisk()) return true;
    if (!CreateNewTextureID || !DrawGetTextureSize || !DrawSetTextureFile) {
        g_SpriteLoadFailed = true;
        ConsoleMsg("P2DS: sprite: surface functions missing (CreateNewTextureID / DrawSetTextureFile)\n");
        return false;
    }
    char eng[P2DS_SPRITE_MAT_MAX];
    SpriteMakeEngineName(g_SpriteMat, eng, sizeof(eng));       // "bag.vmt"
    char c0[P2DS_SPRITE_MAT_MAX];
    char c1[P2DS_SPRITE_MAT_MAX];
    char c2[P2DS_SPRITE_MAT_MAX + 16];
    char c3[P2DS_SPRITE_MAT_MAX + 16];
    snprintf(c0, sizeof(c0), "%s", g_SpriteMat);               // materials/bag.vmt
    snprintf(c1, sizeof(c1), "%s", eng);                       // bag.vmt
    size_t en = strlen(eng);
    if (en > 4 && _stricmp(eng + en - 4, ".vmt") == 0) {
        snprintf(c2, sizeof(c2), "materials/%.*s", (int)(en - 4), eng);   // materials/bag
        snprintf(c3, sizeof(c3), "%.*s", (int)(en - 4), eng);             // bag
    } else {
        snprintf(c2, sizeof(c2), "materials/%s", eng);
        snprintf(c3, sizeof(c3), "%s", eng);
    }
    const char* cands[4] = {c0, c1, c2, c3};
    for (int i = 0; i < 4; ++i) {
        if (g_SpriteTex <= 0) {
            g_SpriteTex = CreateNewTextureID(g_Surface, false);
            if (g_SpriteTex <= 0) return false;
        }
        if (!SpriteCallSetTextureFile(cands[i])) {
            ConsoleMsg("P2DS: sprite: DrawSetTextureFile(\"%s\") failed (bad index or bad file)\n",
                       cands[i]);
            continue;
        }
        int tw = 0, th = 0;
        DrawGetTextureSize(g_Surface, g_SpriteTex, tw, th);
        if (tw > 0 && th > 0) {
            g_SpriteTexW     = tw;
            g_SpriteTexH     = th;
            g_SpriteTexReady = true;
            snprintf(g_SpriteTexMode, sizeof(g_SpriteTexMode), "vmt");
            snprintf(g_SpriteMat, sizeof(g_SpriteMat), "%s", cands[i]);
            return true;
        }
    }
    g_SpriteLoadFailed = true;
    ConsoleMsg("P2DS: sprite: WARNING: could not load \"%s\" by any route.\n", g_SpriteMat);
    ConsoleMsg("P2DS: sprite: WARNING: the built-in texture is moyu (inside p2ds.dll); for anything else put <name>.vmt + <name>.vtf under <game>\\p2ds_content\\materials\\ then run p2ds_sprite reload\n");
    return false;
}

// 每帧绘制: 把精灵坐标投影到屏幕矩形, 再把纹理贴上去(与图标纹理同一套 API).
// 世界点 -> 屏幕坐标(相机在眼睛上). false = 这个点在相机后方/贴脸, 调用方应整条丢掉.
// 第七十九轮抽出来的: 立牌要算 4 个角, 相机构图仍只要一个中心, 两边共用同一套公式.
bool SpriteProjectWorld(const float* p, const float* cam,
                        float fx, float fy, float fz,
                        float rx, float ry, float rz,
                        float ux, float uy, float uz,
                        float tanH, float tanV, float halfW, float halfH,
                        float* outX, float* outY) {
    const float dx = p[0] - cam[0];
    const float dy = p[1] - cam[1];
    // 第八十三轮: 用 g_SpriteEyeLive(有引擎矩阵时它是反解出来的真实眼睛高度, 蹲下会变),
    // 拿不到矩阵时它等于写死的 g_SpriteEye, 行为和以前一样.
    const float dz = p[2] - (cam[2] + g_SpriteEyeLive);
    const float vy = dx * fx + dy * fy + dz * fz;
    if (vy < 8.0f) return false;
    const float vx = dx * rx + dy * ry + dz * rz;
    const float vz = dx * ux + dy * uy + dz * uz;
    *outX = halfW + (vx / vy) / tanH * halfW;
    *outY = halfH - (vz / vy) / tanV * halfH;
    return true;
}

// ---- 第八十一轮: 真梯形(ISurface::DrawTexturedPolygon) ----
// 立牌投到屏幕上是梯形. 分带矩形(x0, yb0, x1, yb1)永远只能逼近它: 斜着看或者高低差大的时候,
// 轮廓是台阶、段与段之间还要靠重叠 1px 去盖缝. 这里改成 4 个带 UV 的顶点, 一次 draw call:
//   - 边是直的(相邻带共用同一条边的**浮点**坐标 -> 天然没有缝, 不用再外扩 1px);
//   - 硬件双线性过滤, 不再逐段拉伸;
//   - 每带仍是一次调用, 所以分带可见性(遮挡)照旧生效.
// 索引 104 是推算值, 所以三道保险: 接口/指针在不在 -> 每次调用包 SEH -> 抛过就永久回退.
bool SpriteDrawTexturedPoly(const float* xs, const float* ys, const float* uv, bool clip) {
    if (g_SpritePoly <= 0 || g_SpritePolyFails > 0) return false;
    if (!g_Surface) return false;
    if (!g_SpritePolyFn) {
        g_SpritePolyFn = VMT<FnDrawTexturedPolygon>(g_Surface, g_SpritePolySlot);
        if (!g_SpritePolyFn) return false;
    }
    FnDrawTexturedPolygon fn = g_SpritePolyFn;
    P2dsSurfaceVertex v[4];
    for (int i = 0; i < 4; ++i) {
        v[i].pos.x = xs[i];
        v[i].pos.y = ys[i];
        v[i].tex.x = uv[i * 2 + 0];
        v[i].tex.y = uv[i * 2 + 1];
    }
    // 第八十二轮: 顶点绕序可换 —— 万一材质系统按背面剔除, 一条命令就能反过来验证
    if (g_SpritePolyRev) {
        P2dsSurfaceVertex tv = v[1];
        v[1] = v[3];
        v[3] = tv;
    }
    bool ok = true;
    __try {
        fn(g_Surface, 4, v, clip ? true : false);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    if (!ok) {
        ++g_SpritePolyFails;
        ConsoleMsg("P2DS: sprite: WARNING: ISurface slot %d raised an exception -> falling back to the "
                   "banded rectangles for the rest of this session\n", g_SpritePolySlot);
        ConsoleMsg("P2DS: sprite: WARNING: the sprite still shows, just with stepped edges. "
                   "Round 125 fixed the slot (104); p2ds_sprite poly 0 stops trying.\n");
    } else if (!g_SpritePolyLogged) {
        // 索引是推算的, 但"没抛异常"不等于"正好是 DrawTexturedPolygon"(可能落到别的函数上, 什么都不画).
        // 所以第一次成功调用留一行, 玩家一眼能对上: 图没了就是槽位不对(第百二十五轮起槽位固定, 没有 polyslot 命令了).
        g_SpritePolyLogged = true;
    }
    return ok;
}

// ---- 第百一十三轮: 引擎自己的投影(IVDebugOverlay::ScreenPosition) ----
// 懒解析一次: 拿不到就永久记 -1(只打一行日志), 之后每拍都只是普通分支, 不再碰 GetModuleHandle/GetProcAddress.
bool SpriteOverlayReady() {
    if (g_SpriteOverlayState != 0) return g_SpriteOverlayState > 0;
    g_SpriteOverlayState = -1;
    g_SpriteOverlay = GetInterface("engine.dll", "VDebugOverlay004");
    if (!g_SpriteOverlay) {
        ConsoleMsg("P2DS: sprite: engine projection: VDebugOverlay004 not found -> the sprite keeps the manual projection\n");
        return false;
    }
    FnDebugScreenPosition fn = nullptr;
    __try {
        fn = VMT<FnDebugScreenPosition>(g_SpriteOverlay, IDX_SCREENPOSITION);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        fn = nullptr;
    }
    if (!fn || !IsExecutablePtr(reinterpret_cast<const void*>(fn))) {
        ConsoleMsg("P2DS: sprite: engine projection: VDebugOverlay004 has nothing callable at slot %d -> manual projection\n",
                   IDX_SCREENPOSITION);
        return false;
    }
    g_SpriteScreenPos    = fn;
    g_SpriteOverlayState = 1;
    return true;
}

// 一个世界点 -> 屏幕像素.
// 第百一十八轮(玩家 m04403)改判定: 以前信 ScreenPosition 的返回值, 连续 30 次失败就永久关掉这条后端.
// 但这个 build 的返回值约定并不可靠(屏幕数值本身是对的, 返回的 int 可能是垃圾), 而一帧要投影 4~6 个点,
// 于是 8 帧的瞬时问题就把整局打回手工投影 —— 表现就是"一开始非常顺滑, 过一会又卡卡的, 蹲下瑕疵也回来了".
// 现在只看"哨兵有没有被引擎写回", 失败只影响这一拍; 连续失败先重新解析接口, 再多就退化成每秒试一次, 永不自动关闭.
bool SpriteEngScreenPos(const float* wp, float* outX, float* outY) {
    if (g_SpriteEngProj <= 0 || !wp || !outX || !outY) return false;
    // 第百二十二轮: 每个绘制槽位(立牌四角 0..3, 姿态路脚下/头顶 4/5)各记一份上次成功的屏幕坐标.
    const int   hold  = (g_SpriteEngHoldIdx < 8) ? g_SpriteEngHoldIdx : 7;
    ++g_SpriteEngHoldIdx;
    const DWORD now   = GetTickCount();
    const float holdX = g_SpriteEngHold[hold].x;
    const float holdY = g_SpriteEngHold[hold].y;
    const bool  holdOk = g_SpriteEngHold[hold].tick != 0 &&
                         static_cast<long>(now - g_SpriteEngHold[hold].tick) < 300 &&
                         holdX == holdX && holdY == holdY &&          // NaN 自比较为 false
                         holdX > -1.0e6f && holdX < 1.0e6f &&
                         holdY > -1.0e6f && holdY < 1.0e6f;
    if (!SpriteOverlayReady()) {
        // 重新解析的那一拍拿不到接口: 有缓存就继续用, 别为了一个接口指针让精灵跳一下.
        if (!holdOk) return false;
        ++g_SpriteEngHolds;
        *outX = holdX;
        *outY = holdY;
        return true;
    }
    if (g_SpriteEngProjRetry != 0) {
        if (static_cast<long>(now - g_SpriteEngProjRetry) < 0) {
            if (!holdOk) return false;      // 冷却中且没有可复用的值: 这一拍用手工投影
            ++g_SpriteEngHolds;
            *outX = holdX;
            *outY = holdY;
            return true;
        }
        g_SpriteEngProjRetry = 0;
    }
    const float kSentinel = -1.0e9f;
    float screen[3] = { kSentinel, kSentinel, 0.0f };
    unsigned long code = 0;
    __try {
        g_SpriteScreenPos(g_SpriteOverlay, wp, screen);
    } __except (code = static_cast<unsigned long>(GetExceptionCode()), EXCEPTION_EXECUTE_HANDLER) {
    }
    const bool wrote = (screen[0] != kSentinel && screen[1] != kSentinel);
    const bool sane  = wrote && screen[0] > -1.0e6f && screen[0] < 1.0e6f &&
                               screen[1] > -1.0e6f && screen[1] < 1.0e6f;
    if (code == 0 && sane) {
        g_SpriteEngProjFaults = 0;
        if (g_SpriteEngProjFailing) {
            const DWORD span = GetTickCount() - g_SpriteEngProjFailSince;
            g_SpriteEngProjFailing    = false;
            g_SpriteEngProjFailLogged = false;
            if (span >= 500u) {
                ConsoleMsg("P2DS: sprite: engine projection recovered (%d failed point(s) in %u ms) -> back to the engine projection\n",
                           g_SpriteEngProjFailStreak, static_cast<unsigned>(span));
            }
            g_SpriteEngProjFailStreak = 0;
        }
        ++g_SpriteEngProjCalls;
        if (g_SpriteEngProjCalls == 1) {
        }
        g_SpriteEngHold[hold].x    = screen[0];
        g_SpriteEngHold[hold].y    = screen[1];
        g_SpriteEngHold[hold].tick = now;
        *outX = screen[0];
        *outY = screen[1];
        return true;
    }
    // 第百四十轮(玩家 m01096): 精灵贴到相机上 / 从画面边缘出去时, 引擎会把相机背后的点写成 -1e9 级垃圾
    // (哨兵被写回了, 数值不可用). 这是正常的几何情况, 不是引擎坏:
    //   - 只进 offscreen 计数, 不进故障计数、不打日志;
    //   - 也不复用旧点 —— 把一个角钉在上一帧的位置、另外三个角跟着动, 看上去就是"精灵变形";
    //     返回 false 让整块立牌这一帧统一走手工投影, 形状是连续的.
    if (code == 0 && wrote && !sane) {
        ++g_SpriteEngProjOffscreen;
        return false;
    }
    // 真故障(哨兵没被写回): 有新鲜的上次成功值就复用它 —— 精灵停在上一帧的位置, 不会在两套投影之间来回抽.
    if (holdOk) {
        ++g_SpriteEngHolds;
        *outX = holdX;
        *outY = holdY;
    }
    ++g_SpriteEngProjFaults;
    if (code != 0) g_SpriteEngProjLastCode = code;
    if (code != 0) {
        // 第百三十一轮: 不再"抛一次就永久关". 第百三十轮那样做, 一次零星异常就把顺滑的引擎投影打死,
        // 而 slot 12 的异常本来就集中在换关/暂停那几拍. 改成计数 + 1.5 s 冷却, 连续 8 次才关.
        ++g_SpriteEngProjExceptions;
        g_SpriteEngProjRetry = now + 1500;
        ConsoleMsg("P2DS: sprite: the engine projection threw 0x%08lX (exception %d of 8) -> manual projection for the next 1500 ms%s\n",
                   code, g_SpriteEngProjExceptions,
                   (g_SpriteEngProjExceptions >= 8) ? "; that was the last one, the engine path is off for this session" : "");
        if (g_SpriteEngProjExceptions >= 8) g_SpriteEngProj = 0;
        g_SpriteEngProjFailStreak = 0;   // 异常走上面那条日志, 不进"连续失败"那段的计数
        return holdOk;
    }
    ++g_SpriteEngProjFailStreak;
    const int n = g_SpriteEngProjFaults;
    // 第百四十轮(玩家 m01096): 以前是"前 3 次 + 每 300 次"各打一行, 但 g_SpriteEngProjFaults 每次成功都会
    // 清零 —— 一帧里 4~6 个点交替成功/失败时计数在 1~3 之间来回跳, 条件永远成立, 控制台就刷屏了.
    // 现在按状态翻转打: 连续失败超过 500 ms 打一行(带现场数值), 之后每 30 s 一行, 恢复时一行.
    const DWORD logNow = GetTickCount();
    if (!g_SpriteEngProjFailing) {
        g_SpriteEngProjFailing    = true;
        g_SpriteEngProjFailLogged = false;
        g_SpriteEngProjFailSince  = logNow;
    } else if (!g_SpriteEngProjFailLogged && logNow - g_SpriteEngProjFailSince >= 500u) {
        g_SpriteEngProjFailLogged  = true;
        g_SpriteEngProjFailLogTick = logNow;
        ConsoleMsg("P2DS: sprite: engine projection keeps failing (last point %.1f, %.1f, %.1f; sentinel written back = %d, "
                   "x %.1f, y %.1f) -> the manual projection is used until it recovers.  Counters: p2ds_sprite status\n",
                   wp[0], wp[1], wp[2], wrote ? 1 : 0, screen[0], screen[1]);
    } else if (g_SpriteEngProjFailLogged && logNow - g_SpriteEngProjFailLogTick >= 30000u) {
        g_SpriteEngProjFailLogTick = logNow;
        ConsoleMsg("P2DS: sprite: engine projection still failing: %d point(s) over %u s -> manual projection\n",
                   g_SpriteEngProjFailStreak, static_cast<unsigned>((logNow - g_SpriteEngProjFailSince) / 1000u));
    }
    if (n == 60 || n == 600) {
        // 引擎可能重建过这个对象: 忘掉缓存, 下一拍重新解析一次(只会再试一次, 不会连环解析)
        g_SpriteOverlay      = nullptr;
        g_SpriteScreenPos    = nullptr;
        g_SpriteOverlayState = 0;
        ++g_SpriteEngProjResolves;
        ConsoleMsg("P2DS: sprite: engine projection still failing after %d attempts -> re-resolving VDebugOverlay004 (resolve #%d)\n",
                   n, g_SpriteEngProjResolves);
    }
    // 第百二十二轮: 一帧要投影 4~6 个点, 连续 8 次失败就歇 250 ms(以前要 120 次), 免得每个点都去踩
    // 一个已知会写 NaN 的引擎调用.
    if (n >= 8)  g_SpriteEngProjRetry = now + 250;
    if (n >= 64) g_SpriteEngProjRetry = now + 1000;
    return holdOk;
}

// ---- 相机采样缓存(第八十二轮, 玩家 m08892: 不画也掉帧 990 -> 200) ----
// 老的 DrawWorldSprites 每帧调 p2dmeta::GetLocalPos + GetLocalAng, 而这两个函数内部
// 各自完整走一遍 GetOnePlayer(datamap/RecvTable 递归遍历, 单次约 2~4 ms) —— 一帧两次.
// 拆开看: GetOnePlayer 里**只有坐标是贵的**(RecvTable 递归找 m_vecOrigin),
// 角度走的是引擎 GetViewAngles(虚表 18, 一次虚调用, 便宜). 所以这里:
//   位置 = 按 g_SpriteSampleHz 采样(0 = 每帧)
//   角度 = 每帧读引擎视角(GetLocalViewAngles, 见 P2dsUi_10_Commands.inc), 转头零延迟
// 第百零一轮(玩家 m01857 "刷新频率改大一点 要不然卡卡的"): 原来位置写死 30 Hz,
// 只因为每拍都得把 datamap 递归一遍(2~4 ms). PlayerMeta 现在把 m_vecAbsOrigin 的
// 实体偏移缓存了(见 p2dmeta::OriginFastPathReady), 每拍只剩 3 个 float 的读,
// 第百二十五轮: 采样率固定为每帧(以前可以用 p2ds_sprite_hz N 降频).
// 偏移还没解析出来时自动退回 30 Hz, 免得每帧几毫秒的整表递归把帧率吃掉.
int  g_SpriteSampleHz   = 0;      // 0 = 每帧; >0 = 上限 Hz
bool g_SpriteSampleFast = false;  // 上一拍是否走的坐标快速路径(状态页用)
// 第百三十轮: 相机位置是每拍重采还是沿用缓存(第百三十一轮 compiler C2065: 这两个必须在 SpriteSampleCamera 之前声明).
unsigned int g_SpriteCamDue   = 0;
unsigned int g_SpriteCamReuse = 0;
float g_SpriteCamPos[3] = { 0.0f, 0.0f, 0.0f };
float g_SpriteCamAng[2] = { 0.0f, 0.0f };
DWORD g_SpriteCamTick   = 0;
bool  g_SpriteCamValid  = false;


// 找一个「确定是 ConVar」的参照物虚表(第九十六轮). 第九十五轮把参照物写死成 g_ClPausedVar:
// 插件初始化时 cl_paused 若还没注册, g_ClPausedVar 就是空, 于是三个 fov 候选全被挡回 -1,
// 日志表现成 "fov=-1.0 fov_desired=-1.0 cl_fov=-1.0 (none found)", 玩家看到的就是 sprite 不跟 fov. 
// 现在改成运行时逐个试, 且失败不缓存(ConVar 注册可能晚于插件加载).
const void* SpriteConVarRefVTable() {
    static const void* sRef = nullptr;
    if (sRef) return sRef;
    if (g_ClPausedVar && IsReadablePtr(g_ClPausedVar)) {
        sRef = *reinterpret_cast<void* const*>(g_ClPausedVar);
    }
    if (!sRef && FindCommandBase && g_pCVar) {
        static const char* kRefs[] = { "cl_paused", "host_map", "developer", "sv_cheats" };
        for (int i = 0; i < 4 && !sRef; ++i) {
            void* b = FindCommandBase(g_pCVar, kRefs[i]);
            if (b && IsReadablePtr(b)) sRef = *reinterpret_cast<void* const*>(b);
        }
    }
    return sRef;
}

// 只有真 ConVar 才在 +44 放 m_fValue; ConCommand 对象只有 24 字节, 无脑读 +44 是越界.
// 判定: 虚表与参照物一致 -> 直接认; 否则看 ConVar 签名(m_pszString / m_pszDefaultValue 都是
// 可读数字串, 且 m_StringLength 与 strlen 相符). 两条都不过就不碰内存.
bool SpriteLooksLikeConVar(void* base) {
    if (!base || !IsReadablePtr(base)) return false;
    const void* want = SpriteConVarRefVTable();
    if (want && *reinterpret_cast<void* const*>(base) == want) return true;
    if (!IsReadablePtr(reinterpret_cast<char*>(base) + 44)) return false;   // +44 不在可读页就不读
    const ConVar* cv = reinterpret_cast<const ConVar*>(base);
    if (!cv->m_pszString || !IsReadablePtr(cv->m_pszString)) return false;
    if (!cv->m_pszDefaultValue || !IsReadablePtr(cv->m_pszDefaultValue)) return false;
    // 第九十九轮实测: m_StringLength 是**缓冲区大小** = strlen + 1(ConVar::Create 里按 strlen+1 分配),
    // 这里原来要求 strlen == m_StringLength, 于是每个真 ConVar 都被判成"不像 ConVar":
    // 日志里 cl_fov / fov_desired 对象都找到了, 却一律 REJECT, fov 永远是 -1(缩放不跟). 两种都收.
    const int slen = static_cast<int>(strlen(cv->m_pszString));
    if (cv->m_StringLength < 0 || cv->m_StringLength > 64) return false;
    if (cv->m_StringLength != slen && cv->m_StringLength != slen + 1) return false;
    int n = 0;
    for (const char* q = cv->m_pszString; *q && n < 24; ++q, ++n) {
        const char c = *q;
        if (!((c >= '0' && c <= '9') || c == '-' || c == '.' || c == ' ')) return false;
    }
    return n > 0;
}

// 读引擎 ConVar 的 float 值; 读到的值按 fov 的合理范围再筛一遍(NaN/垃圾值丢弃).
// m_fValue 若是空的(有的 build 只填字符串)再退一步解析 m_pszString —— 两条路都过范围检查才认.
// 第九十九轮: 布局兜底. 万一这版引擎的 ConVar 与 ConCmd.hpp 里的成员顺序差一个(多/少 4 字节),
// 就用「数字串指针 + 8 字节之后是同一个数」这个签名在 24..56 之间把 m_fValue 找出来, 找到就一直用.
// 扫描只在标准布局被拒时做一次, 结果文件级缓存(布局与对象无关).
static int s_CvScanOff = -2;       // -2 = 还没扫过, -1 = 扫过没有, >= 0 = 命中的 m_fValue 偏移

int SpriteConVarScanLayout(void* base) {
    char* b = reinterpret_cast<char*>(base);
    for (int so = 24; so <= 56; so += 4) {
        const char* p = *reinterpret_cast<char* const*>(b + so);
        if (!p || !IsReadablePtr(p)) continue;
        int n = 0;
        bool numeric = true;
        while (n < 24 && p[n]) {
            const char c = p[n];
            if (!((c >= '0' && c <= '9') || c == '-' || c == '.' || c == ' ')) { numeric = false; break; }
            ++n;
        }
        if (!numeric || n <= 0) continue;
        const int lo = so + 8;      // m_pszString(4) -> m_StringLength(4) -> m_fValue(4)
        if (!IsReadablePtr(b + lo)) continue;
        const float fv = *reinterpret_cast<const float*>(b + lo);
        const float sv = static_cast<float>(atof(p));
        if (!(fv == fv) || !(sv == sv)) continue;
        const float d = (fv > sv) ? (fv - sv) : (sv - fv);
        if (d <= 0.01f && sv >= 5.0f && sv <= 179.0f) return lo;
    }
    return -1;
}

bool SpriteConVarFloat(const char* name, float* out) {
    if (!FindCommandBase || !g_pCVar || !name || !out) return false;
    void* base = FindCommandBase(g_pCVar, name);
    if (!base || !IsReadablePtr(base)) return false;
    // 第九十九轮: 标准布局先试, 但**不早退** —— 值不合理(m_fValue 是垃圾/只填了字符串)时
    // 继续往下走扫描兜底, 免得一个判据不过就整条路放弃.
    if (SpriteLooksLikeConVar(base)) {
        const ConVar* cv = reinterpret_cast<const ConVar*>(base);
        float v = cv->m_fValue;
        if (!(v == v) || v < 5.0f || v > 179.0f) {
            v = -1.0f;
            if (cv->m_pszString && IsReadablePtr(cv->m_pszString))
                v = static_cast<float>(atof(cv->m_pszString));
        }
        if (v == v && v >= 5.0f && v <= 179.0f) {
            *out = v;
            return true;
        }
    }
    if (s_CvScanOff == -2) {
        s_CvScanOff = SpriteConVarScanLayout(base);
        if (s_CvScanOff >= 0)
            ConsoleMsg("P2DS: sprite: convar layout: standard offsets rejected -> scan found m_fValue at +%d\n",
                       s_CvScanOff);
        else
            ConsoleMsg("P2DS: sprite: convar layout: standard offsets rejected and the scan found nothing "
                       "(fov stays unreadable, projection keeps the fixed value)\n");
    }
    if (s_CvScanOff < 0) return false;
    const float v = *reinterpret_cast<const float*>(reinterpret_cast<const char*>(base) + s_CvScanOff);
    if (!(v == v) || v < 5.0f || v > 179.0f) return false;
    *out = v;
    return true;
}

// 第百零七轮: 每帧要读的三个 fov 候选. FindCommandBase 是 ICvar 的哈希查表 + 若干字符串
// 比较, 每帧三次纯属浪费 —— 对象地址在引擎生命周期里是固定的, 所以缓存指针, 4 秒重解析
// 一次(覆盖地图切换 / 插件重载后重注册). 布局判定只在解析那一下做, 之后每帧只是一次内存读.
struct SpriteCvSlot {
    const char* name;
    void*       base;
    DWORD       stamp;
    int         mode;     // 0 = 标准布局(ConVar::m_fValue), 1 = 扫描出来的偏移, -1 = 用不了
};

static SpriteCvSlot s_SlotFov     = { "fov",         nullptr, 0, 0 };
static SpriteCvSlot s_SlotDesired = { "fov_desired", nullptr, 0, 0 };
static SpriteCvSlot s_SlotClFov   = { "cl_fov",      nullptr, 0, 0 };

bool SpriteConVarSlotFloat(SpriteCvSlot* slot, float* out) {
    if (!slot || !out) return false;
    const DWORD now = GetTickCount();
    if (!slot->base || (now - slot->stamp) > 4000) {
        slot->stamp = now;
        slot->base  = (FindCommandBase && g_pCVar) ? FindCommandBase(g_pCVar, slot->name) : nullptr;
        slot->mode  = -1;
        if (slot->base && IsReadablePtr(slot->base)) {
            if (SpriteLooksLikeConVar(slot->base)) {
                slot->mode = 0;
            } else {
                // 标准布局不认: 让老函数跑一次扫描(它负责打日志), 成功就按扫描出的偏移读.
                float probe = 0.0f;
                slot->mode = SpriteConVarFloat(slot->name, &probe) ? 1 : -1;
            }
        }
    }
    if (!slot->base || slot->mode < 0) return false;
    if (slot->mode == 1 && s_CvScanOff < 0) return false;   // 扫描没命中偏移就别硬读
    float v = (slot->mode == 0)
        ? reinterpret_cast<const ConVar*>(slot->base)->m_fValue
        : *reinterpret_cast<const float*>(reinterpret_cast<const char*>(slot->base) + s_CvScanOff);
    if (!(v == v) || v < 5.0f || v > 179.0f) return false;
    *out = v;
    return true;
}

// 诊断: 逐个候选打印「找没找到 / 虚表对不对 / 原始字段」, 一条日志说清 fov 为什么读不到.
void SpriteConVarDiag() {
    static const char* kNames[] = { "fov", "fov_desired", "cl_fov", "cl_viewmodelfov", "cl_paused" };
    const void* want = SpriteConVarRefVTable();
    ConsoleMsg("P2DS: sprite: convar diag (g_pCVar=%p FindCommandBase=%p ref vtable=%p "
               "g_ClPausedVar=%p)\n",
               g_pCVar, reinterpret_cast<const void*>(FindCommandBase), want, g_ClPausedVar);
    for (int i = 0; i < 5; ++i) {
        void* base = (FindCommandBase && g_pCVar) ? FindCommandBase(g_pCVar, kNames[i]) : nullptr;
        if (!base || !IsReadablePtr(base)) {
            ConsoleMsg("P2DS:   %-16s NOT FOUND\n", kNames[i]);
            continue;
        }
        const void* vt = *reinterpret_cast<void* const*>(base);
        const bool ok = SpriteLooksLikeConVar(base);
        const ConVar* cv = reinterpret_cast<const ConVar*>(base);
        // 第九十九轮: 被 REJECT 时也要把真实读到的值打出来 —— 上一版这里打的是哨兵值,
        // 日志里只有 "?" 和 -1, 分不清是布局不对还是字符串不对.
        const bool baseOk = IsReadablePtr(reinterpret_cast<const char*>(base) + 48);
        const bool strOk  = baseOk && cv->m_pszString && IsReadablePtr(cv->m_pszString);
        const bool defOk  = baseOk && cv->m_pszDefaultValue && IsReadablePtr(cv->m_pszDefaultValue);
        const bool nameOk = IsReadablePtr(reinterpret_cast<const char*>(base) + 16) &&
                            cv->m_pszName && IsReadablePtr(cv->m_pszName);
        ConsoleMsg("P2DS:   %-16s %p vtable=%p%s  float=%.2f str=\"%.16s\" def=\"%.16s\" "
                   "len=%d strlen=%d name=\"%.20s\"  -> %s\n",
                   kNames[i], base, vt, (want && vt == want) ? "(match)" : "(diff)",
                   baseOk ? cv->m_fValue : -1.0f,
                   strOk ? cv->m_pszString : "?", defOk ? cv->m_pszDefaultValue : "?",
                   baseOk ? cv->m_StringLength : -1,
                   strOk ? static_cast<int>(strlen(cv->m_pszString)) : -1,
                   nameOk ? cv->m_pszName : "?", ok ? "ACCEPT" : "REJECT");
    }
}


// 第九十五轮: 把 live 采样结果自动打进控制台 —— 首次 + 值变化时各一行.
// 玩家 m00904 那一局就是因为没人敲状态命令, console.log 里只剩 "eye height stays fixed" 一行,
// fov 到底读到没有、读的是哪个变量, 全无证据. 这个函数每拍都调用(第百零一轮起默认
// 每帧), 绝不能每拍都打.
float SpriteAbsF(float v) { return (v < 0.0f) ? -v : v; }

// 眼睛高度来自哪条路(PlayerMeta::GetEyeHeightSource 的文字版), 日志/状态页共用.
const char* SpriteEyeSourceName() {
    switch (p2dmeta::GetEyeHeightSource()) {
    case 1:  return "m_vecViewOffset (exact)";
    case 2:  return "duck state curve (m_bDucked/m_bDucking)";
    case 3:  return "FL_DUCKING step + +duck key curve (400/200 ms, the engine timer is not readable)";
    default: return "unknown";
    }
}

// 第百零七轮: 0 Hz = 不按时间节流, 打印时要说人话, 不要显示 "0 Hz".
const char* SpriteOccRateText() {
    static char s[24];
    if (g_SpriteOccHz <= 0) return "every frame";
    _snprintf_s(s, sizeof(s), _TRUNCATE, "%d Hz", g_SpriteOccHz);
    return s;
}

// 第百一十七轮(玩家 m04235): 精灵画在引擎 UI 的上面还是下面(只剩两档: layer 2/3 已删).
const char* SpriteLayerName() {
    if (g_SpriteLayer <= 0) return "on top of everything (it covers the engine HUD)";
    return "under the UI - drawn right before the engine paints PAINT_UIPANELS (default since round 130: the HUD and the pause menu cover it)";
}

void SpriteLogLive() {
    // 第百四十一轮(玩家 m01289): eye height / fov 这两条"一变化就打一行"的观察窗删掉了,
    // 数值随时可以用 p2ds_sprite status 现看.
    // 一个候选都没找到时自动 dump 一次 ICvar 侧的证据 —— 玩家不必敲命令, console.log 自己带答案.
    if (!g_SpriteFovLiveOk) {
        static bool sDiagDone = false;
        if (!sDiagDone) { sDiagDone = true; SpriteConVarDiag(); }
    }
}
// ---- 第百零五轮: bind 名解析(config.cfg -> VK), +duck 键位用 ----
// bind 名 -> VK 码. 只认 config.cfg 里实际会出现的写法: 鼠标键 / 单字母 / 数字 / 几个常见键 / F1..F12.
int SpriteVkFromBindName(const char* k) {
    if (!k || !k[0]) return 0;
    if (_stricmp(k, "MOUSE1") == 0) return 0x01;
    if (_stricmp(k, "MOUSE2") == 0) return 0x02;
    if (_stricmp(k, "MOUSE3") == 0) return 0x04;
    if (_stricmp(k, "MOUSE4") == 0) return 0x05;
    if (_stricmp(k, "MOUSE5") == 0) return 0x06;
    if (_stricmp(k, "SPACE") == 0)  return 0x20;
    if (_stricmp(k, "TAB") == 0)    return 0x09;
    if (_stricmp(k, "SHIFT") == 0)  return 0x10;
    if (_stricmp(k, "CTRL") == 0)   return 0x11;
    if (_stricmp(k, "ALT") == 0)    return 0x12;
    if (k[0] == 'F' || k[0] == 'f') {           // F1..F12
        const int n = atoi(k + 1);
        if (n >= 1 && n <= 12) return 0x70 + (n - 1);
    }
    const char c = k[0];
    if (c >= 'a' && c <= 'z') return c - 'a' + 'A';
    if (c >= 'A' && c <= 'Z') return c;
    if (c >= '0' && c <= '9') return c;
    return 0;
}

// 在 <游戏目录>\<mod>\cfg\config.cfg 里找 bind "<键>" "<bindCmd>"; 命中就返回 VK 码并把键名抄进 nameOut.
// 游戏目录 = 本插件 dll 所在目录(portal2.exe 就在那儿, 见 p2ds.vcxproj 的 PostBuildEvent).
// 第百零五轮: 原先只认 "+zoom", 现在蹲键也要用同一套解析, 于是把命令名做成参数.
// 第百七十三轮(玩家 m04167「可以」): 原来写死 portal2\cfg\config.cfg. 玩家自建的 portal2_dlc3 里也可能有,
// 引擎基础目录 update\ 也有同名文件(本机实测: portal2\cfg 与 update\cfg 各一份), 所以按"用户优先"多根找.
int SpriteParseBindKeyFromConfig(const char* bindCmd, char* nameOut, size_t nameCap) {
    HMODULE self = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCSTR>(&SpriteParseBindKeyFromConfig), &self))
        return 0;
    char mod[MAX_PATH];
    if (!GetModuleFileNameA(self, mod, sizeof(mod))) return 0;
    char* slash = strrchr(mod, '\\');
    if (!slash) return 0;
    *slash = '\0';
    char path[MAX_PATH + 64];
    path[0] = 0;
    // 用户自己写的配置在 portal2\ 里最优先; 然后是玩家自建的 dlc 目录; 最后是引擎基础目录 update\.
    static const char* kCfgRoots[5] = { "portal2\\", "portal2_dlc3\\", "portal2_dlc1\\", "portal2_dlc2\\", "update\\" };
    for (int i = 0; i < 5 && !path[0]; ++i) {
        char full[MAX_PATH + 64];
        _snprintf_s(full, sizeof(full), _TRUNCATE, "%s\\%scfg\\config.cfg", mod, kCfgRoots[i]);
        if (GetFileAttributesA(full) != INVALID_FILE_ATTRIBUTES) snprintf(path, sizeof(path), "%s", full);
    }
    if (!path[0]) _snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\portal2\\cfg\\config.cfg", mod);
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        ConsoleMsg("P2DS: sprite: bind %s: cannot open %s (error %lu)\n", bindCmd, path, GetLastError());
        return 0;
    }
    char* buf = new char[64 * 1024];
    if (!buf) { CloseHandle(h); return 0; }
    DWORD got = 0;
    const BOOL ok = ReadFile(h, buf, 64 * 1024 - 1, &got, nullptr);
    CloseHandle(h);
    if (!ok) { delete[] buf; return 0; }
    buf[got] = '\0';
    int vk = 0;
    for (char* line = buf; line && *line; ) {
        char* eol = strchr(line, '\n');
        if (eol) *eol = '\0';
        char* p = line;
        while (*p == ' ' || *p == '\t' || *p == '\r') ++p;
        if (_strnicmp(p, "bind", 4) == 0 && (p[4] == ' ' || p[4] == '\t')) {
            p += 4;
            while (*p == ' ' || *p == '\t') ++p;
            char key[64];
            int  kn = 0;
            if (*p == '"') { ++p; while (*p && *p != '"' && kn < 63) key[kn++] = *p++; }
            else            { while (*p && *p != ' ' && *p != '\t' && *p != '\r' && kn < 63) key[kn++] = *p++; }
            key[kn] = '\0';
            while (*p == ' ' || *p == '\t') ++p;
            char cmd[64];
            int  cn = 0;
            if (*p == '"') { ++p; while (*p && *p != '"' && cn < 63) cmd[cn++] = *p++; }
            else            { while (*p && *p != ' ' && *p != '\t' && *p != '\r' && cn < 63) cmd[cn++] = *p++; }
            cmd[cn] = '\0';
            if (kn > 0 && bindCmd && _stricmp(cmd, bindCmd) == 0) {
                vk = SpriteVkFromBindName(key);
                if (nameOut && nameCap) strncpy_s(nameOut, nameCap, key, _TRUNCATE);
                break;
            }
        }
        if (!eol) break;
        line = eol + 1;
    }
    delete[] buf;
    return vk;
}

// 引擎真实的缩放状态(第百零八轮). +zoom 是切换语义, 猜按键必错, 所以只读 m_iFOV:
// 0 = 没缩放, 45 = 缩放中. 状态翻转各打一行日志, 稳态静默.
void SpriteSampleZoom() {
    int   iFov   = 0;
    int   iStart = 0;
    float rate   = 0.0f;
    const bool ok = p2dmeta::GetLocalFovState(&iFov, &iStart, &rate);
    const bool was = g_SpriteZoomStateOk;
    const int  prev = g_SpriteZoomIFov;
    g_SpriteZoomStateOk = ok;
    if (!ok) {
        if (was) {
            ConsoleMsg("P2DS: sprite: zoom state lost (m_iFOV unreadable) -> the projection stays on the live fov\n");
        }
        g_SpriteZoomIFov      = 0;
        g_SpriteZoomIFovStart = 0;
        g_SpriteZoomRate      = 0.2f;
        return;
    }
    g_SpriteZoomIFov      = iFov;
    g_SpriteZoomIFovStart = iStart;
    g_SpriteZoomRate      = (rate > 0.01f && rate < 3.0f) ? rate : 0.2f;
    if (!was) {
    } else if (iFov != prev) {
        ConsoleMsg("P2DS: sprite: zoom %s (m_iFOV=%d), transition %.2f s\n",
                   iFov > 0 ? "ON" : "OFF", iFov, static_cast<double>(g_SpriteZoomRate));
    }
}

// 本拍投影实际用的 fov(第百零八轮): 缩放中 -> m_iFOV, 否则 -> 引擎的实时 fov(cl_fov 优先).
// 目标一变就按 m_flFOVRate 做 smoothstep 斜坡 —— 引擎自己也是这么过渡的
// (C_BasePlayer::GetFOV :2499 SimpleSplineRemapValClamped(0..1, m_iFOVStart, fFOV)),
// 不做斜坡的话按下缩放的瞬间精灵会瞬移.
float SpriteFovForDraw() {
    if (!g_SpriteLive) {
        g_SpriteFovDraw    = g_SpriteFov;
        g_SpriteFovDrawSrc = "fixed (live off)";
        return g_SpriteFovDraw;
    }
    const bool zoomed = (g_SpriteZoomAuto && g_SpriteZoomStateOk && g_SpriteZoomIFov > 0);
    const float target = zoomed ? static_cast<float>(g_SpriteZoomIFov)
                                : (g_SpriteFovLiveOk ? g_SpriteFovLive : g_SpriteFov);
    const char* src = zoomed ? "m_iFOV (+zoom)"
                             : (g_SpriteFovLiveOk ? g_SpriteFovSrc : "fixed");
    static float sShown = -1.0f;
    static float sFrom  = 0.0f;
    static int   sTgtI  = -1;
    static DWORD sTick0 = 0;
    static float sRate  = 0.2f;
    const DWORD now = GetTickCount();
    const int   tgt = static_cast<int>(target + 0.5f);
    if (sShown < 0.0f) {
        sShown = target;
        sFrom  = target;
        sTgtI  = tgt;
        sTick0 = now;
    } else if (tgt != sTgtI) {
        sFrom  = sShown;
        sTgtI  = tgt;
        sTick0 = now;
        sRate  = (g_SpriteZoomRate > 0.01f && g_SpriteZoomRate < 3.0f) ? g_SpriteZoomRate : 0.2f;
    }
    float t = static_cast<float>(now - sTick0) / (sRate * 1000.0f);
    if (t >= 1.0f) {
        sShown = target;
    } else {
        if (t < 0.0f) t = 0.0f;
        const float s = t * t * (3.0f - 2.0f * t);
        sShown = sFrom + (target - sFrom) * s;
    }
    g_SpriteFovDraw    = sShown;
    g_SpriteFovDrawSrc = src;
    return sShown;
}
// +duck 的键位: 解析一次就缓存(玩家改键后重载插件); 找不到 bind 就假定 CTRL(Source 默认蹲键).
int SpriteResolveDuckKey() {
    static bool sTried = false;
    if (sTried || g_SpriteDuckKey) return g_SpriteDuckKey;
    sTried = true;
    char name[32] = "-";
    int vk = SpriteParseBindKeyFromConfig("+duck", name, sizeof(name));
    if (!vk) {
        vk = 0x11;
        strcpy_s(name, "CTRL");
    }
    g_SpriteDuckKey = vk;
    strcpy_s(g_SpriteDuckKeyName, name);
    return vk;
}

// 蹲键状态(每拍轮询; 只记状态, 不打日志).
void SpriteSampleDuck() {
    const bool held = (SpriteResolveDuckKey() != 0) &&
                      ((GetAsyncKeyState(g_SpriteDuckKey) & 0x8000) != 0);
    g_SpriteDuckHeld = held;
}

// FL_DUCKING(源 3)只有阶跃值, 这里按蹲键自己积分引擎那条曲线:
//   下蹲 SimpleSpline(elapsed / 400 ms), 起身 SimpleSpline(1 - elapsed / 200 ms), 眼睛 64 -> 28.
// 引擎把"蹲完"写进 FL_DUCKING 时把进度对齐到端点, 所以站着不动时进度不会漂.
float SpriteDuckCurveEye(float flagEye) {
    static float sProg = 0.0f;      // 0 = 站直, 1 = 蹲到底
    static DWORD sTick = 0;
    static int   sFlag = -1;        // -1 = 还没初始化
    const DWORD now = GetTickCount();
    const int flag = (flagEye < 46.0f) ? 1 : 0;    // 28 = 蹲着, 64 = 站着
    if (sFlag != flag) {
        sFlag = flag;
        sProg = flag ? 1.0f : 0.0f;
        sTick = now;
    }
    float dt = (sTick != 0 && now > sTick) ? static_cast<float>(now - sTick) / 1000.0f : 0.0f;
    if (dt > 0.1f) dt = 0.1f;
    sTick = now;
    // 第百零六轮(玩家 m02453): 空中按蹲不算数 —— 没碰到地就不许往下沉, 落地后再接着蹲.
    // 用实体自己的 FL_ONGROUND(FL_ONGROUND 由 PlayerMeta 每拍顺手读出, 见 GetLocalOnGround).
    const int ground = p2dmeta::GetLocalOnGround();     // 1 = 站在地上, 0 = 空中, -1 = 不知道
    if (ground == 0) {
        const float spAir = sProg * sProg * (3.0f - 2.0f * sProg);
        return 64.0f - 36.0f * spAir;
    }
    if (g_SpriteDuckHeld) {
        if (sProg < 1.0f) sProg += dt / 0.4f;
    } else {
        if (sProg > 0.0f) sProg -= dt / 0.2f;
    }
    if (sProg < 0.0f) sProg = 0.0f;
    if (sProg > 1.0f) sProg = 1.0f;
    const float sp = sProg * sProg * (3.0f - 2.0f * sProg);
    return 64.0f - 36.0f * sp;
}

// 与相机位置同一节拍采样(固定每帧; 第百二十五轮删掉了 p2ds_sprite_hz 这个频率旋钮):
// 眼睛离地高度 + 当前 fov + 引擎缩放状态(m_iFOV) + +duck 键位.
void SpriteSampleLive() {
    float vo[3] = { 0.0f, 0.0f, 0.0f };
    g_SpriteEyeOffOk = p2dmeta::GetLocalViewOffset(vo);
    // 第百零三轮: 直接跟引擎的眼睛高度, 插件这一侧不做平滑(理由见 g_SpriteEyeRaw 处的注释).
    // 第百零五轮(玩家 m02339): 源 3(FL_DUCKING)只有"蹲到底"的阶跃, 光有它就只能蹲完之后才动;
    // 这时改用蹲键 + 引擎曲线(见 SpriteDuckCurveEye), 蹲的过程中眼睛和精灵一起沉/起.
    if (g_SpriteEyeOffOk) {
        g_SpriteEyeRaw = vo[2];
        if (p2dmeta::GetEyeHeightSource() == 3) {
            SpriteSampleDuck();
            g_SpriteEyeOff = SpriteDuckCurveEye(g_SpriteEyeRaw);
        } else {
            g_SpriteEyeOff = g_SpriteEyeRaw;
        }
    }

    float v = 0.0f;
    // 第百零七轮: 走缓存槽(每帧三次内存读, 不是三次 ICvar 查表)
    g_SpriteCvFov     = SpriteConVarSlotFloat(&s_SlotFov, &v)     ? v : -1.0f;
    g_SpriteCvDesired = SpriteConVarSlotFloat(&s_SlotDesired, &v) ? v : -1.0f;
    g_SpriteCvClFov   = SpriteConVarSlotFloat(&s_SlotClFov, &v)   ? v : -1.0f;

    // 引擎真正用的 fov(C_BasePlayer::GetFOV): 有 SetFOV 给的覆盖值就用覆盖值, 否则用
    // fov_desired. 覆盖值不在任何 ConVar 里, 只有 cl_fov(引擎每帧同步下来的实际 fov)能反映它,
    // 所以 cl_fov 优先; 没有 cl_fov 的 build 才退回 fov_desired / fov.
    g_SpriteFovLiveOk = true;
    if (g_SpriteCvClFov >= 0.0f) {
        g_SpriteFovLive = g_SpriteCvClFov;     g_SpriteFovSrc = "cl_fov";
    } else if (g_SpriteCvDesired >= 0.0f) {
        g_SpriteFovLive = g_SpriteCvDesired;   g_SpriteFovSrc = "fov_desired";
    } else if (g_SpriteCvFov >= 0.0f) {
        g_SpriteFovLive = g_SpriteCvFov;       g_SpriteFovSrc = "fov";
    } else {
        g_SpriteFovLiveOk = false;             g_SpriteFovSrc = "-";
    }
    SpriteSampleZoom();
    SpriteFovForDraw();       // 本拍的投影 fov(+zoom 状态 + m_flFOVRate 斜坡)
    SpriteLogLive();
}

// true = pos[3] / ang[2] 都填好了(位置可能来自缓存), false = 拿不到(主菜单/无本地玩家)
bool SpriteSampleCamera(float* pos, float* ang) {
    const DWORD now = GetTickCount();
    // 第百零一轮: 频率运行时可调; 快速路径没就绪就压回 30 Hz(否则每拍一次整表递归)
    g_SpriteSampleFast = p2dmeta::OriginFastPathReady();
    int hz = g_SpriteSampleHz;
    // 第百零七轮: 慢路径每拍是一次整张 datamap 递归(2~4 ms), 150 Hz 会直接把帧预算吃光;
    // 压到 60(仍比老的 30 高一倍), 等 m_vecAbsOrigin 缓存好就自动回到每帧.
    if (!g_SpriteSampleFast && (hz <= 0 || hz > 60)) hz = 60;
    bool due = !g_SpriteCamValid;
    if (!due) {
        if (hz <= 0) {
            due = true;                                   // 0 = 每帧
        } else {
            DWORD iv = (DWORD)(1000 / hz);
            if (iv < 1) iv = 1;
            due = ((now - g_SpriteCamTick) >= iv);
        }
    }
    if (due) {
        ++g_SpriteCamDue;
        float p[3] = { 0.0f, 0.0f, 0.0f };
        if (!p2dmeta::GetLocalPos(&p[0], &p[1], &p[2])) {
            g_SpriteCamValid = false;
            return false;
        }
        g_SpriteCamPos[0] = p[0]; g_SpriteCamPos[1] = p[1]; g_SpriteCamPos[2] = p[2];
        g_SpriteCamTick  = now;
        g_SpriteCamValid = true;
        SpriteSampleLive();   // 眼睛离地高度 / fov 与位置同一个节拍(频率同上)
    }
    else {
        ++g_SpriteCamReuse;
    }
    // 角度每帧都读(便宜); 读不到就沿用上次的值, 不因此整帧不画
    GetLocalViewAngles(&g_SpriteCamAng[0], &g_SpriteCamAng[1]);
    if (pos) { pos[0] = g_SpriteCamPos[0]; pos[1] = g_SpriteCamPos[1]; pos[2] = g_SpriteCamPos[2]; }
    if (ang) { ang[0] = g_SpriteCamAng[0]; ang[1] = g_SpriteCamAng[1]; }
    return true;
}

// ---- 第百三十二轮(玩家 m07260 "可不可以为sprite安排路径 在哪里走之类的") ----------------
// 精灵的位置只有一个出口 g_SpritePos, 所以"路径"不是新管线, 只是第四种决定这个点的来源
// (前三种: front / follow / horror). 几种来源抢同一个坐标必然互相拉扯(第百零二轮踩过),
// 所以路径在走的时候独占: SpriteFollowTick 第一行先问它, 接管就直接 return.
// 第百三十三轮(玩家 m08298): **t == 0 就是瞬移** —— 时间 0 = 这一段不存在, 播放时直接落点;
// t > 0 就按这段时间老实走过去. teleport 字段从此只用于兼容旧文件和打印, 播放不看它.
// (旧写法是按位移大小自己猜瞬移, 玩家要求改成"时间说了算", 猜的部分只留在录制端.)
// 第百三十二轮第四轮(玩家 m07620): 每个点带一个"到下一个点走多少秒"的 t.
// 播放不再全局匀速: 每一段的速度 = 段长 / 出发点的 t, 录的时候跑得快它就快, 你犹豫它就慢.
// t 缺失或无效时沿用前一个点的 t(连前一个都没有就用 0.05 秒); t == 0 是合法值(= 瞬移段).
// stop(第百三十八轮, 玩家 m00825): 走到这个点就停住, 等 p2ds_path_go / 编辑器 Go 按钮再继续.
struct SpritePathPoint { float x, y, z; int teleport; float t; int stop; };
const int       kSpritePathMax = 512;     // 50 ms 采样下 512 点 = 25.6 秒的路, 内存 10 KB
// 录制判瞬移的低限(玩家 m08311): 一个采样周期里按"上一段速度 + 加速度"算出来的最大可能位移,
// xyz 三个轴分别比, 任何一个超了才算瞬移; 小于这个下限的一律不算(全速 320 u/s 一拍才 16 单位).
const float     kSpritePathJumpDist = 64.0f;
// 允许速度在一拍里涨多快: 重力(Source 600 u/s^2) / 加速垫 / 速度谜题都会让速度几帧内涨起来,
// 但 50 ms 里最多涨 125 u/s; 取 2500 u/s^2 留足余量, 空中飞跃和弹射不会被误判成瞬移.
const float     kSpritePathAccelMax = 2500.0f;
const float     kSpritePathDefaultT = 0.05f;   // 一个点的默认段时长(秒)
const float     kSpritePathMaxT     = 2.0f;
const DWORD     kSpritePathSampleMs = 50;      // 录制采样间隔(第百三十二轮第四轮: 100 -> 50)
// 0 秒段(瞬移)播放时也要占掉一拍: 录的时候这一段真实过了 50 ms, 0 秒跳完会让后面每个点都提前,
// 过两道门整体就快一截(玩家 m08298 提的就是这个).
const float     kSpritePathTeleportHold = (float)kSpritePathSampleMs / 1000.0f;
// 水平不到 1 单位不记点: 站着不动不灌点数, 蹲行的 3.75 单位 / 50 ms 还能记下来
const float     kSpritePathMinStep  = 1.0f;
SpritePathPoint g_SpritePath[kSpritePathMax];
int   g_SpritePathCount        = 0;
int   g_SpritePathCur          = 0;       // 当前目标点
int   g_SpritePathFrom         = 0;       // 这一段是从哪个点出发的(取它的 t 当段时长)
int   g_SpritePathDir          = 1;       // 来回模式的走向(+1 / -1)
// 第百三十三轮(玩家 m08253): 默认不循环 —— 走到最后一点就停住留在那儿, 要循环得自己选.
// mode 只影响"到了最后一点之后去哪": 0 = once(停住), 1 = loop(回起点), 2 = ping-pong(往回走).
int   g_SpritePathMode         = 0;       // 0 = once, 1 = loop, 2 = ping-pong
float g_SpritePathSpeed        = 120.0f;  // 兜底速度(单位/秒): 只在某段的 t 无效时才用
bool  g_SpritePathOn           = false;
bool  g_SpritePathRecord       = false;
DWORD g_SpritePathSampleTick   = 0;
float g_SpritePathNow[3]       = { 0.0f, 0.0f, 0.0f };   // 真实位置(不含上下起伏)
float g_SpritePathTravel       = 0.0f;    // 累计走过的距离(起伏的相位)
unsigned int g_SpritePathSteps = 0;       // 换过多少次段(诊断)
// 第百三十三轮(玩家 m08298/m08311): t == 0 的段(瞬移)播放时先等一拍再落点; 录制端用它判瞬移.
float g_SpritePathWait         = 0.0f;    // 当前这个 0 秒段已经等了多久(秒)
// 第百三十八轮(玩家 m00825): 站在停靠点上等继续. 位置钉死, 不加走路起伏.
bool  g_SpritePathHeld         = false;
float g_SpritePathPrevSpd      = 0.0f;    // 上一段的三维速度(单位/秒), 录制判瞬移的基准
// 第百三十三轮(玩家 m08419/m08469): 引擎自己给的速度(客户端实体 m_vecAbsVelocity, 与 sar_hud_velang
// 同一个量). 拿它当上一拍的基准比"自己用位移反推"准得多 —— 重力/加速垫的加速已经含在里面了.
float g_SpritePathPrevVel[3]   = { 0.0f, 0.0f, 0.0f };
bool  g_SpritePathPrevVelOk    = false;   // 上面那三个数还算不算数(读不到的那一拍就作废)
// 第百三十三轮(m08544): 被去重挡掉的采样也要算速度. 直上直下地掉 / 贴着墙走时水平位移不到 1 单位,
// 那些采样不记点 —— 但如果不更新速度基准, "掉下去之后收下的第一点"就会拿很久以前的速度去比,
// 于是高速移动被误判成瞬移. 这里单独留一份"上一拍 50 ms 的实际速度"和"上一个收下的点的原始相机位置".
float g_SpritePathSamplePos[3] = { 0.0f, 0.0f, 0.0f };  // 上一拍采样的相机位置(未吸附地面)
bool  g_SpritePathSampleOk     = false;
float g_SpritePathSampleSpd    = 0.0f;   // 上一拍那 50 ms 走出来的三维速度(单位/秒)
float g_SpritePathRawLast[3]   = { 0.0f, 0.0f, 0.0f };  // 上一个收下的点的相机位置(未吸附)
bool  g_SpritePathRawLastOk    = false;
double g_SpritePathSec         = 0.0;     // 播放秒表(上一帧的 QPC 秒数), 0 = 重新起算
double g_SpritePathSampleSec   = 0.0;     // 录制秒表(上一次采样的 QPC 秒数)
double g_SpritePathPendingT    = 0.0;     // 还没落到点上的时间(被去重丢掉的采样也累进来)
char   g_SpritePathName[64]    = { 0 };   // 这份路线的名字(存过 / 读进来的), 录完自动存就用它

// QPC 换成秒. GetTickCount 只有 1 ms 粒度, 300 fps 时那就是 30% 的步长误差(一顿一顿).
// 频率只查一次; 拿不到就按 1 kHz 算, 宁可粗一点也不能停在 0.
double SpritePathNowSec() {
    static double s_freq = 0.0;
    if (!(s_freq > 0.0)) {
        LARGE_INTEGER f;
        if (QueryPerformanceFrequency(&f) && f.QuadPart > 0) s_freq = (double)f.QuadPart;
        else s_freq = 1000.0;
    }
    LARGE_INTEGER c;
    if (!QueryPerformanceCounter(&c)) return 0.0;
    return (double)c.QuadPart / s_freq;
}

const char* SpritePathModeName(int m) {
    if (m == 0) return "once";
    if (m == 2) return "ping-pong";
    return "loop";
}

// 第百三十三轮(玩家 m08298): 旧文件里瞬移记在"到达点"的 teleport 标记上, 现在只看段时长 t == 0.
// 载入后翻译一次: 带标记的那个点, 它**前面**那一段的 t 置 0(标记本身不再参与播放).
void SpritePathTranslateOldTeleports() {
    for (int i = 1; i < g_SpritePathCount; ++i) {
        if (g_SpritePath[i].teleport) g_SpritePath[i - 1].t = 0.0f;
    }
}

// 换图 / 卸载: 世界坐标全变了, 路点必须作废
void SpritePathReset() {
    g_SpritePathCount     = 0;
    g_SpritePathCur       = 0;
    g_SpritePathFrom      = 0;
    g_SpritePathDir       = 1;
    g_SpritePathOn        = false;
    g_SpritePathRecord    = false;
    g_SpritePathSec       = 0.0;
    g_SpritePathSampleSec = 0.0;
    g_SpritePathPendingT  = 0.0;
    g_SpritePathTravel    = 0.0f;
    g_SpritePathWait      = 0.0f;   // 0 秒段等了多少秒(第百三十三轮)
    g_SpritePathHeld      = false;
    g_SpritePathPrevSpd   = 0.0f;   // 录制判瞬移的速度基准
    g_SpritePathPrevVelOk = false;  // 引擎速度也跟着作废
    g_SpritePathSampleOk  = false;  // 上一拍的位置/速度都作废
    g_SpritePathRawLastOk = false;
}

// 把一个点贴到地面: 从上方 96 单位往下打一条射线(和遮挡同一套 P2dsRayT + filter),
// 命中就用命中点的 z; 打不到(虚空/地图外)保留调用者给的 z, 不猜.
bool SpritePathSnapToFloor(float* p) {
    if (!g_SpriteTrace || !g_SpriteTraceRay || g_SpriteOccDisable) return false;
    alignas(16) P2dsRayT ray;
    memset(&ray, 0, sizeof(ray));
    ray.start.x = p[0];
    ray.start.y = p[1];
    ray.start.z = p[2] + 96.0f;
    ray.delta.x = 0.0f;
    ray.delta.y = 0.0f;
    ray.delta.z = -192.0f;
    ray.isRay   = true;
    ray.isSwept = true;
    P2dsWorldTraceFilter filter;
    alignas(8) unsigned char traceBuf[160];
    memset(traceBuf, 0, sizeof(traceBuf));
    if (!SpriteCallTraceRay(g_SpriteTrace, &ray, g_SpriteTraceMask, &filter, traceBuf)) return false;
    float fraction = 1.0f;
    memcpy(&fraction, traceBuf + 44, sizeof(fraction));
    if (!(fraction > 0.0f && fraction < 1.0f)) return false;
    const float z = p[2] + 96.0f - 192.0f * fraction;
    if (!(z == z) || z < -32000.0f || z > 32000.0f) return false;
    p[2] = z + 1.0f;      // 站在地面上, 不要嵌进去
    return true;
}

// 加一个点(做 NaN / 越界校验, 和 PlayerMeta 的 ReadOriginCached 同款). 返回新的点数, -1 = 拒绝.
// teleport = 到达这个点不算"走过去", 播放时直接瞬移过去(不再插值).
// t = 这个点到下一个点走多少秒; 无效(NaN / 越界 / 没给)就沿用前一个点的 t, 再不行用 0.05.
int SpritePathAdd(const float* p, bool snap, bool teleport, float t) {
    if (g_SpritePathCount >= kSpritePathMax) return -1;
    float q[3] = { p[0], p[1], p[2] };
    for (int i = 0; i < 3; ++i) {
        if (!(q[i] == q[i])) return -1;
        if (q[i] < -32000.0f || q[i] > 32000.0f) return -1;
    }
    if (snap) SpritePathSnapToFloor(q);
    float useT = t;
    // t == 0 是合法的: 那一段是瞬移(第百三十三轮, 玩家 m08298). 只有 NaN / 负数 / 超上限才算无效.
    if (!(useT == useT) || useT < 0.0f || useT > kSpritePathMaxT) {
        useT = kSpritePathDefaultT;
        if (g_SpritePathCount > 0) {
            const float prev = g_SpritePath[g_SpritePathCount - 1].t;
            // 前一点是 0 秒(瞬移)时不继承: 否则连着 add 几下会变成一串瞬移
            if (prev == prev && prev > 0.0f && prev <= kSpritePathMaxT) useT = prev;
        }
    }
    SpritePathPoint& e = g_SpritePath[g_SpritePathCount];
    e.x = q[0];
    e.y = q[1];
    e.z = q[2];
    e.teleport = teleport ? 1 : 0;
    e.t = useT;
    e.stop = 0;
    ++g_SpritePathCount;
    return g_SpritePathCount;
}

// ---- 路线文件(第百三十二轮第五轮, 玩家 m07740) ---------------------------------
float SpritePathAvgT();   // 定义在后面(打印用), 这里先声明: load 要打平均段时长
// 玩家的用法是"录下来存成文件, 以后搬进插件当内置路线". 所以路线有两个出口:
//   1. p2ds_path_save / _load / _files / _delete: p2ds_content\paths\<名字>.txt,
//      运行时读写, 改路线不用重编译;
//   2. p2ds_path_export: 同一份数据写成一段 C++ 数组(<名字>.inc),
//      贴进下面的 g_BakedPaths[] 就是内置路线 —— 重编译这一步本来就绕不过去, 所以只导出代码.
// 文件格式: 每行一个点, 空白分隔, # 开头是注释:
//     x y z 秒 [teleport]
// 只认前 4 个数; 第 5 个以 t/T 开头或等于 1 就是瞬移点; 少写的用默认 0.05 秒.

struct SpriteBakedPath {
    const char*            name;
    const SpritePathPoint* pts;
    int                    count;
};

// 内置路线表: p2ds_path_export 导出的数组贴进来 + 在这里加一行, p2ds_path_use <名字> 就能用.
// 占位那一行只是为了让空表合法(0 元素的数组在 C++ 里不合法), 名称为空的会被跳过.
const SpriteBakedPath g_BakedPaths[] = {
    { nullptr, nullptr, 0 },
};
const int g_BakedPathCount = (int)(sizeof(g_BakedPaths) / sizeof(g_BakedPaths[0]));

bool SpritePathDir(char* out, size_t cap, bool create) {
    out[0] = 0;
    if (!g_ContentDir[0]) return false;
    snprintf(out, cap, "%s\\paths", g_ContentDir);
    if (create) CreateDirectoryA(out, nullptr);   // 已存在会被忽略
    return true;
}

// 名字 -> 文件名: 只留字母 / 数字 / _ / -, 其它换成 _ (防止 ../ 之类的写法跑出目录)
bool SpritePathFile(const char* name, const char* ext, char* out, size_t cap) {
    out[0] = 0;
    if (!name || !name[0]) return false;
    char clean[64];
    size_t n = 0;
    for (const char* p = name; *p && n + 1 < sizeof(clean); ++p) {
        const char c = *p;
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '_' || c == '-';
        clean[n++] = ok ? c : '_';
    }
    clean[n] = 0;
    while (n > 0 && clean[n - 1] == '_') clean[--n] = 0;   // 去掉结尾的 _
    if (n == 0) return false;
    char dir[MAX_PATH];
    if (!SpritePathDir(dir, sizeof(dir), true)) return false;
    snprintf(out, cap, "%s\\%s%s", dir, clean, ext);
    return true;
}

// 没起名字的时候用时间当文件名(玩家 m08580: 关卡名太长, 列表里看不全, 去掉).
// 只留 "年月日_时分秒": 同一关里连录几条也分得清, 换图更不会重名.
void SpritePathStampName(char* out, size_t cap) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    snprintf(out, cap, "%04d%02d%02d_%02d%02d%02d",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

// ============================================================================
// 第百三十三轮(玩家 m07894 "不要写成txt 优化文件大小"): 路线改用二进制存盘.
// 布局(小端, x86 原生对齐, 显式 pack(1)):
//   header 22 B: magic "P2DP" + u16 版本 + u8 模式 + u8 标志 + u16 点数 + float3 基准点
//   point   9 B: i16 dx dy dz (1/4 单位, 相对基准点) + u16 毫秒 + u8 标志(bit0 瞬移)
// 512 点的路线 = 22 + 4608 = 4.6 KB; 同样的 txt 约 15 KB. 坐标量化误差 0.125 单位,
// 时间量化 1 毫秒, 对回放没有可感知影响.
// ============================================================================
const float kPathPosScale = 4.0f;          // 1/4 单位一格: i16 覆盖基准点 ±8191 单位
const float kPathPosInv   = 1.0f / kPathPosScale;
const unsigned short kPathVersion = 1;

#pragma pack(push, 1)
struct PathFileHeader {
    char           magic[4];
    unsigned short version;
    unsigned char  mode;
    unsigned char  flags;
    unsigned short count;
    float          baseX, baseY, baseZ;
};
struct PathFilePoint {
    short          dx, dy, dz;
    unsigned short ms;
    unsigned char  flags;
};
#pragma pack(pop)

// 目录里现有的路线文件(两种扩展名都算), 名字去掉扩展名, 供 p2ds_path_files 与编辑器列表共用.
int SpritePathEnumFiles(char names[][64], int cap) {
    if (!names || cap <= 0) return 0;
    char dir[MAX_PATH];
    if (!SpritePathDir(dir, sizeof(dir), true)) return 0;
    int n = 0;
    const char* exts[2] = { "*.p2dp", "*.txt" };
    for (int e = 0; e < 2; ++e) {
        char pat[MAX_PATH];
        snprintf(pat, sizeof(pat), "%s\\%s", dir, exts[e]);
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA(pat, &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            if (n >= cap) break;
            char nm[64];
            snprintf(nm, sizeof(nm), "%s", fd.cFileName);
            char* dot = strrchr(nm, '.');
            if (dot) *dot = 0;
            if (!nm[0]) continue;
            bool dup = false;
            for (int i = 0; i < n; ++i) if (_stricmp(names[i], nm) == 0) { dup = true; break; }
            if (dup) continue;
            snprintf(names[n], 64, "%s", nm);
            ++n;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    return n;
}

// 二进制写盘: 失败时不留半个文件(先写临时文件再改名).
bool SpritePathSaveBin(const char* file) {
    const int n = g_SpritePathCount;
    if (n <= 0) return false;
    if (n > kSpritePathMax) return false;
    PathFileHeader hdr;
    std::memset(&hdr, 0, sizeof(hdr));
    hdr.magic[0] = 'P'; hdr.magic[1] = '2'; hdr.magic[2] = 'D'; hdr.magic[3] = 'P';
    hdr.version = kPathVersion;
    hdr.mode    = (unsigned char)(g_SpritePathMode & 0xFF);
    hdr.flags   = 1;                      // bit0: 基准点有效
    hdr.count   = (unsigned short)n;
    hdr.baseX   = g_SpritePath[0].x;
    hdr.baseY   = g_SpritePath[0].y;
    hdr.baseZ   = g_SpritePath[0].z;
    char tmp[MAX_PATH];
    snprintf(tmp, sizeof(tmp), "%s.tmp", file);
    FILE* f = nullptr;
    if (fopen_s(&f, tmp, "wb") != 0 || !f) {
        ConsoleMsg("P2DS: path: save: cannot write %s\n", tmp);
        return false;
    }
    bool ok = fwrite(&hdr, sizeof(hdr), 1, f) == 1;
    int clamped = 0;
    for (int i = 0; ok && i < n; ++i) {
        const SpritePathPoint& p = g_SpritePath[i];
        PathFilePoint fp;
        std::memset(&fp, 0, sizeof(fp));
        const float dx = (p.x - hdr.baseX) * kPathPosScale;
        const float dy = (p.y - hdr.baseY) * kPathPosScale;
        const float dz = (p.z - hdr.baseZ) * kPathPosScale;
        const float lim = 32767.0f;
        if (dx < -lim || dx > lim || dy < -lim || dy > lim || dz < -lim || dz > lim) ++clamped;
        fp.dx = (short)(dx < -lim ? -lim : (dx > lim ? lim : dx));
        fp.dy = (short)(dy < -lim ? -lim : (dy > lim ? lim : dy));
        fp.dz = (short)(dz < -lim ? -lim : (dz > lim ? lim : dz));
        float ms = p.t * 1000.0f;
        if (!(ms == ms)) ms = kSpritePathDefaultT * 1000.0f;   // NaN 防御
        if (ms < 1.0f)      ms = 1.0f;
        if (ms > 65535.0f)  ms = 65535.0f;
        fp.ms = (unsigned short)(ms + 0.5f);
        // bit0 = 瞬移段(由 t 派生, 第百三十三轮), bit1 = 停靠点(第百三十八轮).
        // 旧版本读新文件只是忽略 bit1, 位置与时间都照旧.
        fp.flags = (unsigned char)(((p.t <= 0.0f) ? 1 : 0) | (p.stop ? 2 : 0));
        ok = fwrite(&fp, sizeof(fp), 1, f) == 1;
    }
    fclose(f);
    if (!ok) {
        DeleteFileA(tmp);
        ConsoleMsg("P2DS: path: save: writing %s failed, nothing was replaced\n", file);
        return false;
    }
    DeleteFileA(file);                   // MoveFile 不覆盖, 先删旧的(它就是要被替换的那份)
    if (!MoveFileA(tmp, file)) {
        DeleteFileA(tmp);
        ConsoleMsg("P2DS: path: save: cannot rename %s (err %lu)\n", file, GetLastError());
        return false;
    }
    if (clamped) {
        ConsoleMsg("P2DS: path: save: %d point(s) were farther than %.0f units from the first one and got clamped\n",
                   clamped, 32767.0f / kPathPosScale);
    }
    return true;
}

bool SpritePathLoadBin(const char* file, bool verbose) {
    FILE* f = nullptr;
    if (fopen_s(&f, file, "rb") != 0 || !f) return false;
    PathFileHeader hdr;
    if (fread(&hdr, sizeof(hdr), 1, f) != 1 ||
        hdr.magic[0] != 'P' || hdr.magic[1] != '2' || hdr.magic[2] != 'D' || hdr.magic[3] != 'P' ||
        hdr.version != kPathVersion || hdr.count < 2 || hdr.count > kSpritePathMax) {
        fclose(f);
        if (verbose) ConsoleMsg("P2DS: path: load: %s is not a v%u route file\n", file, (unsigned int)kPathVersion);
        return false;
    }
    SpritePathReset();
    float base[3] = { hdr.baseX, hdr.baseY, hdr.baseZ };
    int bad = 0;
    for (int i = 0; i < (int)hdr.count; ++i) {
        PathFilePoint fp;
        if (fread(&fp, sizeof(fp), 1, f) != 1) { ++bad; break; }
        float pt[3] = { base[0] + fp.dx * kPathPosInv,
                        base[1] + fp.dy * kPathPosInv,
                        base[2] + fp.dz * kPathPosInv };
        const float t = (float)fp.ms * 0.001f;
        const int added = SpritePathAdd(pt, false, (fp.flags & 1) != 0, t);
        if (added < 0) ++bad;
        else if ((fp.flags & 2) != 0) g_SpritePath[added - 1].stop = 1;   // 停靠点(第百三十八轮)
    }
    fclose(f);
    SpritePathTranslateOldTeleports();   // 旧文件的 teleport 标记 -> 前一段 t = 0
    const int n = g_SpritePathCount;
    if (n < 2) {
        SpritePathReset();
        if (verbose) ConsoleMsg("P2DS: path: load: %s has %d usable point(s), a route needs 2 - nothing loaded\n", file, n);
        return false;
    }
    g_SpritePathMode = hdr.mode <= 2 ? hdr.mode : 0;   // 文件里的模式字节坏了: 按默认 once
    g_SpritePathCur  = 0;
    g_SpritePathFrom = 0;
    g_SpritePathOn   = false;
    g_SpritePathSec  = 0.0;
    if (verbose) {
        ConsoleMsg("P2DS: path: load: %d point(s), %.2f s per segment, mode %s, %.1f KB%s%s\n",
                   n, SpritePathAvgT(), SpritePathModeName(g_SpritePathMode),
                   (double)(sizeof(PathFileHeader) + sizeof(PathFilePoint) * n) / 1024.0,
                   bad ? ", " : "", bad ? "the file is truncated" : "");
    }
    return true;
}

// 载入一条内置路线(表里的数组)到当前路线
bool SpritePathUseBaked(const char* name) {
    for (int i = 0; i < g_BakedPathCount; ++i) {
        const SpriteBakedPath& b = g_BakedPaths[i];
        if (!b.name || !b.pts || b.count < 2) continue;
        if (_stricmp(b.name, name) != 0) continue;
        SpritePathReset();
        int n = 0;
        for (int j = 0; j < b.count && n < kSpritePathMax; ++j) {
            const SpritePathPoint& s = b.pts[j];
            float pt[3] = { s.x, s.y, s.z };
            const int added = SpritePathAdd(pt, false, s.teleport != 0, s.t);
            if (added > 0) {
                ++n;
                if (s.stop) g_SpritePath[added - 1].stop = 1;   // 导出成 6 项之后内置路线也能带停靠点
            }
        }
        SpritePathTranslateOldTeleports();   // 内置路线里的旧 teleport 标记同样翻译
        if (n < 2) return false;
        snprintf(g_SpritePathName, sizeof(g_SpritePathName), "%s", b.name);
        ConsoleMsg("P2DS: path: use: baked route \"%s\" loaded, %d point(s) (p2ds_path_play walks it)\n",
                   b.name, n);
        return true;
    }
    ConsoleMsg("P2DS: path: use: no baked route called \"%s\" (this build has %d; p2ds_path_files lists them)\n",
               name ? name : "", g_BakedPathCount - 1);
    return false;
}

// 第百三十三轮: 新存盘是 .p2dp(二进制), 老版本留下的 .txt 仍然认.
bool SpritePathFileExists(const char* name) {
    const char* exts[2] = { ".p2dp", ".txt" };
    for (int i = 0; i < 2; ++i) {
        char file[MAX_PATH];
        if (!SpritePathFile(name, exts[i], file, sizeof(file))) return false;
        const DWORD a = GetFileAttributesA(file);
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0) return true;
    }
    return false;
}

bool SpritePathBakedExists(const char* name) {
    for (int i = 0; i < g_BakedPathCount; ++i) {
        const SpriteBakedPath& b = g_BakedPaths[i];
        if (b.name && b.pts && b.count >= 2 && _stricmp(b.name, name) == 0) return true;
    }
    return false;
}

bool SpritePathSave(const char* name) {
    if (g_SpritePathCount <= 0) {
        ConsoleMsg("P2DS: path: save: there is no point to save (record or add first)\n");
        return false;
    }
    char useName[64];
    if (name && name[0])            snprintf(useName, sizeof(useName), "%s", name);
    else if (g_SpritePathName[0])   snprintf(useName, sizeof(useName), "%s", g_SpritePathName);
    else                            SpritePathStampName(useName, sizeof(useName));
    char file[MAX_PATH];
    if (!SpritePathFile(useName, ".p2dp", file, sizeof(file))) {
        ConsoleMsg("P2DS: path: save: \"%s\" is not a usable name\n", useName);
        return false;
    }
    if (!SpritePathSaveBin(file)) return false;
    snprintf(g_SpritePathName, sizeof(g_SpritePathName), "%s", useName);
    ConsoleMsg("P2DS: path: save: %d point(s), %d byte(s) -> %s\n", g_SpritePathCount,
               (int)(sizeof(PathFileHeader) + sizeof(PathFilePoint) * g_SpritePathCount), file);
    return true;
}

// 文件的字节数 + 它是哪一代格式("bin" / "txt"); 没这个文件返回 -1.
int SpritePathFileBytes(const char* name, char* kind, size_t cap) {
    const char* exts[2] = { ".p2dp", ".txt" };
    const char* tags[2] = { "bin", "txt" };
    for (int i = 0; i < 2; ++i) {
        char file[MAX_PATH];
        if (!SpritePathFile(name, exts[i], file, sizeof(file))) continue;
        WIN32_FILE_ATTRIBUTE_DATA fa;
        if (!GetFileAttributesExA(file, GetFileExInfoStandard, &fa)) continue;
        if (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (kind && cap) snprintf(kind, cap, "%s", tags[i]);
        return (int)fa.nFileSizeLow;
    }
    if (kind && cap) kind[0] = 0;
    return -1;
}

bool SpritePathLoadText(const char* name);   // 定义在后面(老格式解析)

// 第百三十三轮: 先找 .p2dp(新格式, 二进制), 没有才退回 .txt(老格式, 手写也认).
bool SpritePathLoad(const char* name) {
    char file[MAX_PATH];
    if (!SpritePathFile(name, ".p2dp", file, sizeof(file))) {
        ConsoleMsg("P2DS: path: load: usage: p2ds_path_load <name>  (files live in %s\\paths)\n", g_ContentDir);
        return false;
    }
    const DWORD a = GetFileAttributesA(file);
    if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        if (!SpritePathLoadBin(file, true)) return false;
        snprintf(g_SpritePathName, sizeof(g_SpritePathName), "%s", name);
        ConsoleMsg("P2DS: path: load: \"%s\" is ready, p2ds_path_play walks it\n", g_SpritePathName);
        return true;
    }
    return SpritePathLoadText(name);
}

// 老格式(.txt): # 注释 + 每行 x y z 秒 [teleport]; 现在只读不写.
bool SpritePathLoadText(const char* name) {
    char file[MAX_PATH];
    if (!SpritePathFile(name, ".txt", file, sizeof(file))) {
        ConsoleMsg("P2DS: path: load: usage: p2ds_path_load <name>  (files live in %s\\paths)\n", g_ContentDir);
        return false;
    }
    FILE* f = nullptr;
    if (fopen_s(&f, file, "rb") != 0 || !f) {
        ConsoleMsg("P2DS: path: load: no such file: %s  (p2ds_path_files lists what is there)\n", file);
        return false;
    }
    SpritePathReset();
    int modeSeen = -1;
    int bad = 0;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '\r' || *p == '\n') continue;
        if (!strncmp(p, "# mode:", 7)) {
            char m[16] = { 0 };
            if (sscanf(p + 7, "%15s", m) == 1) {
                if (_stricmp(m, "once") == 0)      modeSeen = 0;
                else if (_stricmp(m, "ping-pong") == 0) modeSeen = 2;
                else if (_stricmp(m, "loop") == 0) modeSeen = 1;
            }
            continue;
        }
        if (*p == '#') continue;
        float x = 0.0f, y = 0.0f, z = 0.0f, t = 0.0f;
        char extra[32] = { 0 };
        const int got = sscanf(p, "%f %f %f %f %31s", &x, &y, &z, &t, extra);
        if (got < 3) { ++bad; continue; }
        const bool tp = (got >= 5) && (extra[0] == 't' || extra[0] == 'T' || extra[0] == '1');
        float pt[3] = { x, y, z };
        if (SpritePathAdd(pt, false, tp, (got >= 4) ? t : 0.0f) < 0) { ++bad; continue; }
    }
    fclose(f);
    SpritePathTranslateOldTeleports();   // 旧文件的 teleport 标记 -> 前一段 t = 0
    const int n = g_SpritePathCount;
    if (n < 2) {
        SpritePathReset();
        ConsoleMsg("P2DS: path: load: %s has %d usable point(s), a route needs 2 - nothing loaded\n", file, n);
        return false;
    }
    if (modeSeen >= 0) g_SpritePathMode = modeSeen;
    g_SpritePathCur  = 0;
    g_SpritePathFrom = 0;
    g_SpritePathOn   = false;
    g_SpritePathSec  = 0.0;
    snprintf(g_SpritePathName, sizeof(g_SpritePathName), "%s", name);
    ConsoleMsg("P2DS: path: load: \"%s\" -> %d point(s), %.2f s per segment, mode %s%s%s\n",
               g_SpritePathName, n, SpritePathAvgT(), SpritePathModeName(g_SpritePathMode),
               bad ? ", " : "", bad ? "some lines skipped" : "");
    if (bad) ConsoleMsg("P2DS: path: load: %d line(s) were not a usable point\n", bad);
    ConsoleMsg("P2DS: path: load: p2ds_path_play walks it (play starts where the sprite is if it is close)\n");
    return true;
}

void SpritePathFiles() {
    int baked = 0;
    for (int i = 0; i < g_BakedPathCount; ++i) if (g_BakedPaths[i].name) ++baked;
    if (baked) {
        ConsoleMsg("P2DS: path: files: %d baked route(s) in this build:\n", baked);
        for (int i = 0; i < g_BakedPathCount; ++i) {
            if (!g_BakedPaths[i].name) continue;
            ConsoleMsg("P2DS: path:   %s  [baked, %d point(s)]\n", g_BakedPaths[i].name, g_BakedPaths[i].count);
        }
    }
    char dir[MAX_PATH];
    if (!SpritePathDir(dir, sizeof(dir), true)) {
        ConsoleMsg("P2DS: path: files: no content directory yet (it is created at startup)\n");
        return;
    }
    static char names[128][64];
    const int n = SpritePathEnumFiles(names, 128);
    if (n <= 0) {
        ConsoleMsg("P2DS: path: files: no route file in %s (record, then it saves itself)\n", dir);
        return;
    }
    ConsoleMsg("P2DS: path: files: %d route file(s) in %s:\n", n, dir);
    for (int i = 0; i < n; ++i) {
        char kind[8];
        const int bytes = SpritePathFileBytes(names[i], kind, sizeof(kind));
        ConsoleMsg("P2DS: path:   %-24s  %s, %d byte(s)\n", names[i], kind, bytes);
    }
}

void SpritePathDelete(const char* name) {
    if (!name || !name[0]) {
        ConsoleMsg("P2DS: path: delete: usage: p2ds_path_delete <name>\n");
        return;
    }
    const char* exts[2] = { ".p2dp", ".txt" };
    bool any = false;
    for (int i = 0; i < 2; ++i) {
        char file[MAX_PATH];
        if (!SpritePathFile(name, exts[i], file, sizeof(file))) continue;
        if (DeleteFileA(file)) {
            any = true;
            ConsoleMsg("P2DS: path: delete: removed %s\n", file);
        }
    }
    if (!any) {
        ConsoleMsg("P2DS: path: delete: no file for \"%s\" (p2ds_path_files lists them)\n", name);
        return;
    }
    if (!_stricmp(g_SpritePathName, name)) g_SpritePathName[0] = 0;
}

// 导出成一段能直接贴进本文件的 C++ 代码(重编译绕不过, 所以只导出代码)
bool SpritePathExport(const char* name) {
    if (g_SpritePathCount <= 0) {
        ConsoleMsg("P2DS: path: export: there is no point to export (load or record first)\n");
        return false;
    }
    char useName[64];
    if (name && name[0])          snprintf(useName, sizeof(useName), "%s", name);
    else if (g_SpritePathName[0]) snprintf(useName, sizeof(useName), "%s", g_SpritePathName);
    else                          SpritePathStampName(useName, sizeof(useName));
    char ident[64];
    size_t k = 0;
    for (const char* p = useName; *p && k + 1 < sizeof(ident); ++p) {
        const char c = *p;
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        ident[k++] = ok ? c : '_';
    }
    ident[k] = 0;
    if (k == 0) {
        ConsoleMsg("P2DS: path: export: \"%s\" is not a usable name\n", useName);
        return false;
    }
    char file[MAX_PATH];
    if (!SpritePathFile(useName, ".inc", file, sizeof(file))) return false;
    FILE* f = nullptr;
    if (fopen_s(&f, file, "wb") != 0 || !f) {
        ConsoleMsg("P2DS: path: export: cannot write %s\n", file);
        return false;
    }
    fprintf(f, "// p2ds baked route \"%s\" - %d point(s), map %s, mode %s\n",
            useName, g_SpritePathCount, g_CurLevelName[0] ? g_CurLevelName : "?",
            SpritePathModeName(g_SpritePathMode));
    fprintf(f, "// exported by p2ds_path_export. To bake it into the plugin:\n");
    fprintf(f, "//   1. paste the array below into p2ds\\src\\ui\\P2dsUi_14_Sprite.inc, right ABOVE g_BakedPaths[]\n");
    fprintf(f, "//   2. add one line to g_BakedPaths[]:  { \"%s\", kPath_%s, kPath_%s_Count },\n",
            useName, ident, ident);
    fprintf(f, "//   3. rebuild; then p2ds_path_use %s loads it without any file\n", useName);
    fprintf(f, "static const SpritePathPoint kPath_%s[] = {\n", ident);
    for (int i = 0; i < g_SpritePathCount; ++i) {
        const SpritePathPoint& p = g_SpritePath[i];
        fprintf(f, "    { %.3ff, %.3ff, %.3ff, %d, %.4ff, %d },\n", p.x, p.y, p.z, (p.t <= 0.0f) ? 1 : 0, p.t, p.stop ? 1 : 0);
    }
    fprintf(f, "};\n");
    fprintf(f, "const int kPath_%s_Count = %d;\n", ident, g_SpritePathCount);
    fclose(f);
    ConsoleMsg("P2DS: path: export: %d point(s) -> %s\n", g_SpritePathCount, file);
    ConsoleMsg("P2DS: path: export: the file's header says exactly which two lines to paste into P2dsUi_14_Sprite.inc\n");
    return true;
}

// 录制: 每 50 ms 采一次玩家脚下位置; 距上一点水平不到 1 单位就不记(站着不动不灌点数).
// 采到的是"脚下的地面", 不是眼睛: 跳、蹲、上下坡都不会变成路线里的上下抖动.
// 第百三十二轮第四轮(玩家 m07620): 采样从 100 ms 改到 50 ms, 并把"上一点到这一点真实过了多少秒"
// 写进上一点的 t —— 播放时那一段就按你当时的速度走, 不再被全局一个速度抹平.
void SpritePathRecordTick(const float* cam) {
    if (!g_SpritePathRecord || !cam) return;
    const DWORD now = GetTickCount();
    if (g_SpritePathSampleTick != 0 && static_cast<long>(now - g_SpritePathSampleTick) < (long)kSpritePathSampleMs) return;
    const double nowSec = SpritePathNowSec();
    const double prevSampleSec = g_SpritePathSampleSec;   // 上一拍的时间(算这 50 ms 走多快)
    const float  lastSampleSpd = g_SpritePathSampleSpd;   // 上一拍那段的速度(判瞬移的基准之一)
    if (g_SpritePathSampleSec > 0.0 && nowSec > g_SpritePathSampleSec) {
        g_SpritePathPendingT += (nowSec - g_SpritePathSampleSec);
        // 站着不动 / 读盘: 一段最多记 0.5 秒, 不让一次停顿把后面的路拖成慢动作
        if (g_SpritePathPendingT > 0.5) g_SpritePathPendingT = 0.5;
    }
    g_SpritePathSampleSec  = nowSec;
    g_SpritePathSampleTick = now;
    float pt[3] = { cam[0], cam[1], cam[2] };
    SpritePathSnapToFloor(pt);              // 打不到地面(虚空 / 地图外)就保留原来的 z
    // 这一拍之前那一段(通常 50 ms)你实际走了多快: 用**未吸附**的相机位置和真实时间算, 3D.
    // 去重挡掉的采样(直上直下地掉 / 贴墙走)不记点, 但速度必须留在这里, 否则下一拍会拿很早
    // 以前的速度当基准 —— m08544 里"高速移动被判成瞬移"就是这么来的.
    if (g_SpritePathSampleOk && prevSampleSec > 0.0 && nowSec > prevSampleSec + 0.001) {
        const float sdt = (float)(nowSec - prevSampleSec);
        const float sx  = cam[0] - g_SpritePathSamplePos[0];
        const float sy  = cam[1] - g_SpritePathSamplePos[1];
        const float sz  = cam[2] - g_SpritePathSamplePos[2];
        g_SpritePathSampleSpd = sqrtf(sx * sx + sy * sy + sz * sz) / sdt;
    } else {
        g_SpritePathSampleSpd = 0.0f;
    }
    g_SpritePathSamplePos[0] = cam[0];
    g_SpritePathSamplePos[1] = cam[1];
    g_SpritePathSamplePos[2] = cam[2];
    g_SpritePathSampleOk = true;
    // 这一段的真实间隔(秒). 被去重丢掉的采样(慢走 / 原地小动)也把时间累进来了, 所以慢走不会被回放成快走.
    float segT = (float)g_SpritePathPendingT;
    if (segT < 0.01f) segT = kSpritePathDefaultT;
    bool jump = false;
    float jx = 0.0f, jy = 0.0f, jz = 0.0f;   // 判定用的各轴位移(只给日志看)
    float ev[3] = { 0.0f, 0.0f, 0.0f };      // 这一拍的引擎速度(读不到就一直是 0)
    const bool evOk = p2dmeta::GetLocalVelocity(ev);   // 第一点也要取, 下一段才有基准
    float dMaxUsed = kSpritePathJumpDist;
    const float prevSpdUsed = g_SpritePathPrevSpd;   // 判完会重置, 日志要的是判之前的值
    if (g_SpritePathCount > 0) {
        const SpritePathPoint& last = g_SpritePath[g_SpritePathCount - 1];
        const float dx = pt[0] - last.x, dy = pt[1] - last.y, dz = pt[2] - last.z;
        // 水平距离才是"你走没走"; z 不参与去重, 否则原地跳一下就多一个点
        if (dx * dx + dy * dy < kSpritePathMinStep * kSpritePathMinStep) return;
        // 第百三十三轮(玩家 m08311 / m08398): 拿上一段的速度当基准, 加上这一段时间里加速度能加出来的
        // 位移, 算出"物理上最多能走多远"; xyz 三个轴分别比, 任何一个超了才算瞬移.
        // 重力(600 u/s^2) / 加速垫 / 速度谜题带来的加速都落在 kSpritePathAccelMax(2500) 里 ——
        // 不这么做的话, 空中飞跃那几帧的速度暴涨会被当成瞬移, 录出来的路线就断成一段段.
        // 位移这一项必须按**真实**间隔算: 按 0.1 s 截断的话, 掉帧时(0.5 s 才采到一次)跑动
        // 320 u/s 会走 160 单位, 却只允许 64, 正常跑动会被误判成瞬移(m08398 担心的正是这个).
        // 加速度这一项反过来要截断: 那个间隔里没有观测, 不能按 0.5 s 白送 625 单位的额度.
        // 1.25 是安全系数: 允许位移略高于真值, 宁可漏判(平滑滑过去)也不要误判(把连续走切成跳).
        float accelT = (segT > 0.1f) ? 0.0f : segT;
        // 基准取大: "上一段被收下的点"的速度 vs "上一拍 50 ms"的速度. 后者才反映你现在有多快;
        // 前者在一串采样被去重挡掉之后会过期(掉下去 / 贴墙走) —— m08544 的误判就是这么来的.
        const float spdBase = (lastSampleSpd > prevSpdUsed) ? lastSampleSpd : prevSpdUsed;
        dMaxUsed = spdBase * segT * 1.25f + 0.5f * kSpritePathAccelMax * accelT * accelT;
        // 第百三十三轮(玩家 m08419 / m08453 / m08469): 引擎直接给的速度能读到时, 就按玩家说的
        // "取上一拍和这一拍速度的最大值"算这一拍最多能走多远 —— 重力 / 加速垫 / 速度谜题带来的加速
        // 都已经在那个速度里了, 不用 kSpritePathAccelMax 去猜. 读不到或没有上一拍就还是上面那套.
        // 两条取大: 引擎速度只会让判定更宽松(宁可漏判, 不要误判), 读错了也不会比原来更容易误判.
        if (evOk && g_SpritePathPrevVelOk) {
            const float pv0 = g_SpritePathPrevVel[0];
            const float pv1 = g_SpritePathPrevVel[1];
            const float pv2 = g_SpritePathPrevVel[2];
            const float vPrev = sqrtf(pv0 * pv0 + pv1 * pv1 + pv2 * pv2);
            const float vNow  = sqrtf(ev[0] * ev[0] + ev[1] * ev[1] + ev[2] * ev[2]);
            const float vMax  = (vPrev > vNow) ? vPrev : vNow;
            const float dMaxVel = vMax * segT * 1.15f + 8.0f;
            if (dMaxVel > dMaxUsed) dMaxUsed = dMaxVel;
        }
        if (dMaxUsed < kSpritePathJumpDist) dMaxUsed = kSpritePathJumpDist;
        // 判定用**未吸附**的相机位移: 贴地射线跨台阶/边缘时可能落到底下另一层地面, 那个 z
        // 跳变不是位移, 拿它比会把正常走位判成瞬移. 没有原始位置(第一点)时才退回贴地坐标.
        if (g_SpritePathRawLastOk) {
            jx = cam[0] - g_SpritePathRawLast[0];
            jy = cam[1] - g_SpritePathRawLast[1];
            jz = cam[2] - g_SpritePathRawLast[2];
        } else {
            jx = dx; jy = dy; jz = dz;
        }
        jump = (fabsf(jx) > dMaxUsed) || (fabsf(jy) > dMaxUsed) || (fabsf(jz) > dMaxUsed);
    }
    if (g_SpritePathCount >= kSpritePathMax) {
        g_SpritePathRecord = false;
        ConsoleMsg("P2DS: path: record: %d points is the cap, recording stopped (p2ds_path play)\n",
                   kSpritePathMax);
        SpritePathSave(nullptr);   // 到顶也要落盘, 不然这一段路白录
        return;
    }
    g_SpritePathPendingT = 0.0;
    // 上一个点的 t = 它到这里真实花了多少秒; 判成瞬移的段直接写 0(第百三十三轮: t == 0 就是瞬移)
    if (g_SpritePathCount > 0) g_SpritePath[g_SpritePathCount - 1].t = jump ? 0.0f : segT;
    // 下一段的速度基准: 瞬移段之后从 0 重新累积(横跨地图的那一下不是"速度")
    if (jump) {
        g_SpritePathPrevSpd = 0.0f;
        g_SpritePathSampleSpd = 0.0f;   // 瞬移那一拍算出来的"速度"不是速度, 别带到下一段
    } else {
        const float dist3 = sqrtf(jx * jx + jy * jy + jz * jz);
        g_SpritePathPrevSpd = (segT > 0.001f) ? (dist3 / segT) : 0.0f;
    }
    // 下一段的引擎速度基准(这一拍没读到就作废, 免得拿更早的速度去比)
    if (evOk) {
        g_SpritePathPrevVel[0] = ev[0];
        g_SpritePathPrevVel[1] = ev[1];
        g_SpritePathPrevVel[2] = ev[2];
        g_SpritePathPrevVelOk = true;
    } else {
        g_SpritePathPrevVelOk = false;
    }
    const int n = SpritePathAdd(pt, false, jump, kSpritePathDefaultT);
    if (n < 0) {
        g_SpritePathRecord = false;
        ConsoleMsg("P2DS: path: record: the player position is not a usable point, recording stopped\n");
        return;
    }
    // 这一拍收下了: 记下它的原始相机位置, 下一段的位移从这里量(避开贴地吸附的 z 跳变)
    g_SpritePathRawLast[0] = cam[0];
    g_SpritePathRawLast[1] = cam[1];
    g_SpritePathRawLast[2] = cam[2];
    g_SpritePathRawLastOk  = true;
    if (jump) {
        ConsoleMsg("P2DS: path: record: segment %d -> %d moved %.0f / %.0f / %.0f units in %.0f ms at a previous speed of %.0f u/s (limit %.0f) -> 0 s instant jump, playback will not slide across it\n",
                   n - 1, n, (double)jx, (double)jy, (double)jz, (double)(segT * 1000.0f),
                   (double)prevSpdUsed, (double)dMaxUsed);
        // 这一行是为了下一次误判能一眼看出是哪个基准不对(m08544): 三个数都是判之前的值
        if (evOk) {
            const float evLen = sqrtf(ev[0] * ev[0] + ev[1] * ev[1] + ev[2] * ev[2]);
            ConsoleMsg("P2DS: path: record:    baselines: last segment %.0f u/s, last %u ms %.0f u/s, engine %.0f u/s\n",
                       (double)prevSpdUsed, (unsigned int)kSpritePathSampleMs,
                       (double)lastSampleSpd, (double)evLen);
        } else {
            ConsoleMsg("P2DS: path: record:    baselines: last segment %.0f u/s, last %u ms %.0f u/s, engine not readable on this build\n",
                       (double)prevSpdUsed, (unsigned int)kSpritePathSampleMs,
                       (double)lastSampleSpd);
        }
    }
}

// true = 这一拍的位置由路径决定(调用者立刻 return). 录制采样也在这里 ——
// 所以它必须在 follow/horror 的早退之前被调用.
// 第百三十二轮第二轮(玩家 m07529 "移动并不顺滑" / m07533 "尤其是跳着走"): 三处改动 ——
//   1. 时间用 QPC, 不用 GetTickCount(300 fps 时 1 ms 的粒度就是 30% 的步长误差 -> 一顿一顿);
//   2. 走到一个点之后把这一帧还没用完的距离接着用在下一段, 不再一到点就往前跳 2 单位;
//   3. 传送点(穿过传送门录到的)直接瞬移, 不插值 —— 否则精灵会从门前平滑滑到门后, 横穿整张地图.
bool SpritePathAdvance() {
    if (g_SpritePathMode == 0) {
        if (g_SpritePathCur >= g_SpritePathCount - 1) {
            g_SpritePathOn    = false;
            g_SpritePathSec   = 0.0;
            ConsoleMsg("P2DS: path: finished (%d point(s), %u step(s)); the sprite stays where it is\n",
                       g_SpritePathCount, g_SpritePathSteps);
            return false;
        }
        ++g_SpritePathCur;
        return true;
    }
    if (g_SpritePathMode == 2) {
        if (g_SpritePathCur + g_SpritePathDir >= g_SpritePathCount ||
            g_SpritePathCur + g_SpritePathDir < 0) {
            g_SpritePathDir = -g_SpritePathDir;
        }
        g_SpritePathCur += g_SpritePathDir;
        if (g_SpritePathCur < 0) g_SpritePathCur = 0;
        if (g_SpritePathCur >= g_SpritePathCount) g_SpritePathCur = g_SpritePathCount - 1;
        return true;
    }
    g_SpritePathCur = (g_SpritePathCur + 1) % g_SpritePathCount;
    return true;
}

bool SpritePathTick(const float* cam) {
    SpritePathRecordTick(cam);
    if (g_SpriteFollow > 0 || g_SpriteHorror) g_SpritePathOn = false;   // 别的模式接管: 路径让位
    if (!g_SpritePathOn || g_SpritePathCount < 2) return false;

    // 帧间隔: QPC 微秒级; 上限 100 ms(掉帧 / 暂停回来不让它一次跳很远)
    const double nowSec = SpritePathNowSec();
    float dt = (g_SpritePathSec > 0.0 && nowSec > g_SpritePathSec) ? (float)(nowSec - g_SpritePathSec) : 0.0f;
    g_SpritePathSec = nowSec;
    if (!(dt > 0.0f)) dt = 0.0f;
    if (dt > 0.1f)    dt = 0.1f;

    // 第百三十八轮(玩家 m00825): 站在停靠点上等继续. 位置钉在 g_SpritePathNow, 也不加走路起伏;
    // 秒表上面已经刷新过, 所以解除停靠之后的第一段从那一拍起算, 停着等的时间不会算进段时长.
    if (g_SpritePathHeld) {
        g_SpritePos[0] = g_SpritePathNow[0];
        g_SpritePos[1] = g_SpritePathNow[1];
        g_SpritePos[2] = g_SpritePathNow[2];
        g_SpritePosSet = true;
        return true;
    }

    // 兜底速度: 只有某一段的 t 无效(手加的点 / 脏数据)时才用得上
    const float fallback = (g_SpritePathSpeed > 8.0f) ? g_SpritePathSpeed : 8.0f;
    float leftT = dt;                 // 这一帧还剩多少秒, 到点了就结转到下一段

    // 一帧可能跨过好几个点(点密 / 跑得快): 剩下的时间接着用, 最多处理 8 段
    for (int guard = 0; guard < 8 && g_SpritePathOn; ++guard) {
        const SpritePathPoint& target = g_SpritePath[g_SpritePathCur];
        const float dx = target.x - g_SpritePathNow[0];
        const float dy = target.y - g_SpritePathNow[1];
        const float dz = target.z - g_SpritePathNow[2];
        const float dist = sqrtf(dx * dx + dy * dy + dz * dz);
        // 这一段的时长 = 出发点存的 t: t == 0 就是瞬移段(第百三十三轮, 玩家 m08298), t > 0 就按时间走.
        const SpritePathPoint& fromPt = g_SpritePath[g_SpritePathFrom];
        float segT = fromPt.t;
        if (!(segT == segT) || segT > kSpritePathMaxT) segT = kSpritePathDefaultT;   // 脏数据; t == 0 合法
        if (segT <= 0.0f) {
            // 瞬移段: 先按录制节拍等一拍(kSpritePathTeleportHold)再落点.
            // 录的时候这一段真实过了 50 ms, 0 秒跳完会让后面每个点都提前, 过两道门整体就快一截.
            const float need = kSpritePathTeleportHold - g_SpritePathWait;
            if (need > leftT + 0.0001f) {
                g_SpritePathWait += leftT;   // 这一帧就在门口等着, 位置不动
                break;
            }
            g_SpritePathWait = 0.0f;
            leftT -= need;
            g_SpritePathNow[0] = target.x;
            g_SpritePathNow[1] = target.y;
            g_SpritePathNow[2] = target.z;
            ++g_SpritePathSteps;
            const int arrived = g_SpritePathCur;
            const bool stopHere = (g_SpritePath[arrived].stop != 0);
            if (!SpritePathAdvance()) break;
            g_SpritePathFrom = arrived;
            if (stopHere && g_SpritePathOn) {   // 停靠点: 站住, 等 p2ds_path_go(第百三十八轮)
                g_SpritePathHeld = true;
                break;
            }
            continue;
        }
        const float fx = target.x - fromPt.x, fy = target.y - fromPt.y, fz = target.z - fromPt.z;
        const float segLen = sqrtf(fx * fx + fy * fy + fz * fz);
        const float segSpeed = (segLen > 0.001f) ? (segLen / segT) : fallback;
        const float needT = (segSpeed > 0.001f) ? (dist / segSpeed) : 0.0f;
        if (needT <= leftT + 0.0001f) {
            g_SpritePathNow[0] = target.x;
            g_SpritePathNow[1] = target.y;
            g_SpritePathNow[2] = target.z;
            g_SpritePathTravel += dist;
            leftT -= needT;
            ++g_SpritePathSteps;
            const int arrived = g_SpritePathCur;
            const bool stopHere = (g_SpritePath[arrived].stop != 0);
            if (!SpritePathAdvance()) break;
            g_SpritePathFrom = arrived;
            if (stopHere && g_SpritePathOn) {   // 停靠点: 站住, 等 p2ds_path_go(第百三十八轮)
                g_SpritePathHeld = true;
                break;
            }
            continue;
        }
        if (dist > 0.0001f && needT > 0.0001f) {
            const float k = leftT / needT;
            g_SpritePathNow[0] += dx * k;
            g_SpritePathNow[1] += dy * k;
            g_SpritePathNow[2] += dz * k;
            g_SpritePathTravel += dist * k;
        }
        break;
    }

    g_SpritePos[0] = g_SpritePathNow[0];
    g_SpritePos[1] = g_SpritePathNow[1];
    g_SpritePos[2] = g_SpritePathNow[2];
    // 走路起伏: 一个周期 96 单位(120 u/s 时约 1.25 s 一次), 幅度 1.5 ——
    // 原来 sinf(travel * 0.35) 是 6.7 Hz 的上下抖, 看着就是"不顺滑".
    if (g_SpritePathOn) g_SpritePos[2] += 1.5f * sinf(g_SpritePathTravel * 0.065f);
    g_SpritePosSet = true;
    return true;
}

// 平均每段多少秒(只用于打印; 段时长本身是按点存的)
float SpritePathAvgT() {
    if (g_SpritePathCount <= 0) return 0.0f;
    float sum = 0.0f;
    for (int i = 0; i < g_SpritePathCount; ++i) sum += g_SpritePath[i].t;
    return sum / (float)g_SpritePathCount;
}

// 这条路线上有几个停靠点(打印与编辑器共用, 第百三十八轮)
int SpritePathStopCount() {
    int n = 0;
    for (int i = 0; i < g_SpritePathCount; ++i) if (g_SpritePath[i].stop) ++n;
    return n;
}

void SpritePathPrint() {
    int jumps = 0;
    for (int i = 0; i < g_SpritePathCount; ++i) if (g_SpritePath[i].t <= 0.0f) ++jumps;
    ConsoleMsg("P2DS: path = %s, %d point(s), %d stop point(s), mode %s, %.2f s per segment (fallback %.0f u/s), next %d/%d, %u step(s), %d instant jump(s)%s\n",
               g_SpritePathHeld ? "holding at a stop point" : (g_SpritePathOn ? "walking" : "stopped"),
               g_SpritePathCount, SpritePathStopCount(), SpritePathModeName(g_SpritePathMode),
               SpritePathAvgT(), g_SpritePathSpeed,
               (g_SpritePathCount > 0) ? (g_SpritePathCur + 1) : 0, g_SpritePathCount,
               g_SpritePathSteps, jumps, g_SpritePathRecord ? ", RECORDING" : "");
}

// 子命令: p2ds_path ...  (av[0] = 子命令, nv = 它后面的参数个数)
void SpritePathCommand(int nv, const char* const* av) {
    const char* what = (nv >= 1) ? av[0] : nullptr;
    if (!what || !what[0]) {
        SpritePathPrint();
        ConsoleMsg("P2DS: path:   two commands do the whole job:\n");
        ConsoleMsg("P2DS: path:     p2ds_path_record [name]   walk the route; run it again to stop and save it as that name\n");
        ConsoleMsg("P2DS: path:     p2ds_path_play [name]     the sprite walks it; a name loads p2ds_content\\paths\\<name>.txt (or a baked one)\n");
        ConsoleMsg("P2DS: path:   plus p2ds_path_stop, p2ds_path_files (what names exist), p2ds_path_export [name] (C++ array to bake in).\n");
        ConsoleMsg("P2DS: path:   p2ds_path_mark turns the point you just recorded into a stop point (p2ds_path_mark <n> toggles point n);\n");
        ConsoleMsg("P2DS: path:   the sprite waits there until p2ds_path_go. The editor has the same two buttons (Stop here / Go).\n");
        ConsoleMsg("P2DS: path:   the old whole commands all still work too (p2ds_path_record_start / _record_stop / _add / _time / ...).\n");
        ConsoleMsg("P2DS: path:   p2ds_path_ui (or p2ds_path_panel) opens a clickable editor (main menu / pause only): routes on the left, points on the right.\n");
        ConsoleMsg("P2DS: path:   everything else is the two-word form, one-offs you rarely need:\n");
        ConsoleMsg("P2DS: path:     p2ds_path <add [x y z] [s]|del <n>|time <n> <s>|clear|list|save [name]|load <name>|delete <name>|use <name>|mode once|loop|ping-pong|speed <u/s>>\n");
        ConsoleMsg("P2DS: path:   route files live in %s\\paths ; record stop saves one automatically\n", g_ContentDir);
        ConsoleMsg("P2DS: path:   every point stores how long it takes to reach the next one: recording writes what it really took");
        ConsoleMsg("P2DS: path:   (sampled every %u ms), a missing or invalid time inherits the previous point, default %.2f s.\n",
                   (unsigned int)kSpritePathSampleMs, kSpritePathDefaultT);
        ConsoleMsg("P2DS: path:   a segment whose time is 0 is an instant jump (portal): playback waits one sample (%.2f s), lands, then carries on;\n",
                   (double)kSpritePathTeleportHold);
        ConsoleMsg("P2DS: path:   recording decides that from the previous segment's speed - > %.0f units on any axis (or more than the speed\n",
                   kSpritePathJumpDist);
        ConsoleMsg("P2DS: path:   plus %.0f u/s^2 of acceleration in one sample could cover) is written as 0 s, everything else as the real time.\n",
                   (double)kSpritePathAccelMax);
        return;
    }
    // 第百三十二轮第六轮(玩家 m07797): 录制就是一条命令当开关 ——
    // p2ds_path_record <名字> 开始(带名字 = 录一条新路线), 再敲一次 = 停 + 自动存成那个名字.
    if (_stricmp(what, "record") == 0) {
        const char* v = (nv >= 2) ? av[1] : nullptr;
        const bool stopWord  = v && (_stricmp(v, "stop") == 0 || _stricmp(v, "0") == 0 || _stricmp(v, "off") == 0);
        const bool startWord = v && (_stricmp(v, "start") == 0 || _stricmp(v, "1") == 0 || _stricmp(v, "on") == 0);
        if (g_SpritePathRecord || stopWord) {
            g_SpritePathRecord = false;
            ConsoleMsg("P2DS: path: record: stopped, %d point(s)\n", g_SpritePathCount);
            if (g_SpritePathCount > 0) SpritePathSave(nullptr);   // 自动落盘: 录完就丢太亏
            else ConsoleMsg("P2DS: path: record: no point was captured (did you move more than 1 unit at a time?)\n");
            return;
        }
        // 玩家 m08253: 精灵没开时采样根本不会跑(SpritePathTick 只在精灵那一侧调用), 开了录制也是空录,
        // 不如当场拒绝并告诉玩家该敲什么 —— 否则表现就是"按了没反应".
        if (!g_SpriteOn) {
            ConsoleMsg("P2DS: path: record: the sprite is off, so no position would be sampled - turn it on first (p2ds_sprite 1), then record\n");
            return;
        }
        // 只有"不是 start/stop"的那个词才当名字 —— 老命令 p2ds_path_record_start / _record_stop 也走这里
        if (v && v[0] && !startWord) {
            if (g_SpritePathCount > 0) {
                const int old = g_SpritePathCount;
                SpritePathReset();
                ConsoleMsg("P2DS: path: record: starting a new route \"%s\" (%d old point(s) dropped - they were saved when you stopped)\n",
                           v, old);
            }
            snprintf(g_SpritePathName, sizeof(g_SpritePathName), "%s", v);
        }
        g_SpritePathRecord     = true;
        g_SpritePathSampleTick = 0;
        g_SpritePathSampleSec  = 0.0;      // 秒表从这一拍起算, 第一段不会拿到旧的时间差
        g_SpritePathPendingT   = 0.0;
        g_SpritePathPrevSpd    = 0.0f;   // 判瞬移的速度基准从 0 起算(第百三十三轮)
        g_SpritePathPrevVelOk  = false;  // 引擎速度也从这一拍起算
        g_SpritePathSampleOk   = false;  // 上一拍的位置作废(第一拍没有 50 ms 可以比)
        g_SpritePathSampleSpd  = 0.0f;
        g_SpritePathRawLastOk  = false;
        ConsoleMsg("P2DS: path: record: walk the route now, every %u ms becomes a point (%d max); "
                   "p2ds_path_record again ends it and saves it as \"%s\"\n",
                   (unsigned int)kSpritePathSampleMs, kSpritePathMax,
                   g_SpritePathName[0] ? g_SpritePathName : "map_timestamp");
        return;
    }
    if (_stricmp(what, "add") == 0) {
        float pt[3] = { 0.0f, 0.0f, 0.0f };
        bool have = false;
        if (nv >= 4) {
            pt[0] = (float)atof(av[1]);
            pt[1] = (float)atof(av[2]);
            pt[2] = (float)atof(av[3]);
            have  = true;
        } else {
            // 不带坐标 = 你脚下(和 record 记的是同一个东西); 读不到玩家时才退回精灵当前位置
            float x = 0.0f, y = 0.0f, z = 0.0f;
            if (p2dmeta::GetLocalPos(&x, &y, &z)) {
                pt[0] = x;
                pt[1] = y;
                pt[2] = z;
                have  = true;
            } else if (g_SpritePosSet) {
                pt[0] = g_SpritePos[0];
                pt[1] = g_SpritePos[1];
                pt[2] = g_SpritePos[2];
                have  = true;
            }
        }
        if (!have) {
            ConsoleMsg("P2DS: path: add: no position to use (the sprite is not placed and you are not in a level)\n");
            return;
        }
        // 可选第 5 个参数 = 这个点到下一个点走多少秒; 不给或无效就沿用前一个点的
        const float t = (nv >= 5) ? (float)atof(av[4]) : 0.0f;
        const int n = SpritePathAdd(pt, true, false, t);
        if (n < 0) {
            ConsoleMsg("P2DS: path: add: refused (%d points already, or the position is invalid)\n", kSpritePathMax);
            return;
        }
        const SpritePathPoint& q = g_SpritePath[n - 1];
        ConsoleMsg("P2DS: path: add: point %d at (%.1f, %.1f, %.1f), %.2f s to the next%s\n", n, q.x, q.y, q.z, q.t,
                   (q.z <= pt[2] + 1.01f && q.z >= pt[2] - 1.01f) ? "" : "  (snapped to the floor)");
        return;
    }
    if (_stricmp(what, "del") == 0) {
        if (nv < 2) {
            ConsoleMsg("P2DS: path: del: usage: p2ds_path del <n> (1..%d)\n", g_SpritePathCount);
            return;
        }
        int idx = atoi(av[1]) - 1;
        if (idx < 0 || idx >= g_SpritePathCount) {
            ConsoleMsg("P2DS: path: del: no point %d (%d point(s))\n", idx + 1, g_SpritePathCount);
            return;
        }
        for (int i = idx; i < g_SpritePathCount - 1; ++i) g_SpritePath[i] = g_SpritePath[i + 1];
        --g_SpritePathCount;
        if (g_SpritePathCur >= g_SpritePathCount) g_SpritePathCur = 0;
        ConsoleMsg("P2DS: path: del: removed point %d, %d left\n", idx + 1, g_SpritePathCount);
        return;
    }
    if (_stricmp(what, "clear") == 0) {
        const int had = g_SpritePathCount;
        SpritePathReset();
        ConsoleMsg("P2DS: path: clear: %d point(s) dropped\n", had);
        return;
    }
    if (_stricmp(what, "list") == 0) {
        SpritePathPrint();
        for (int i = 0; i < g_SpritePathCount; ++i) {
            const SpritePathPoint& pp = g_SpritePath[i];
            ConsoleMsg("P2DS: path:   %2d. (%.1f, %.1f, %.1f)  %.2f s%s%s%s\n", i + 1,
                       pp.x, pp.y, pp.z, pp.t,
                       (pp.t <= 0.0f) ? "  [instant teleport]" : "",
                       pp.stop ? "  [stop]" : "",
                       (i == g_SpritePathCur && g_SpritePathOn) ? "  <- next" : "");
        }
        return;
    }
    // 第百三十二轮第六轮(玩家 m07797): p2ds_path_play <名字> 一步到位 —— 读文件 / 内置路线, 然后走.
    if (_stricmp(what, "play") == 0) {
        const char* nm = (nv >= 2) ? av[1] : nullptr;
        // 名字相同且内存里真有点时不再读盘(刚录完直接 play 就是这种情况); 空路线时仍然去读,
        // 否则 clear 之后 play <同一个名字> 会得到 "needs at least 2 points".
        const bool sameRoute = nm && nm[0] && _stricmp(nm, g_SpritePathName) == 0 && g_SpritePathCount >= 2;
        if (nm && nm[0] && !sameRoute) {
            bool ok = false;
            if (SpritePathFileExists(nm))      ok = SpritePathLoad(nm);
            else if (SpritePathBakedExists(nm)) ok = SpritePathUseBaked(nm);
            else {
                ConsoleMsg("P2DS: path: play: no route called \"%s\" on disk or baked in this build (p2ds_path_files lists both)\n",
                           nm);
                return;
            }
            if (!ok) return;
        }
        if (g_SpritePathCount < 2) {
            ConsoleMsg("P2DS: path: play: needs at least 2 points (have %d); record or add first\n", g_SpritePathCount);
            return;
        }
        if (g_SpriteFollow != 0 || g_SpriteHorror) {
            g_SpriteFollow      = 0;
            g_SpriteFollowOffOk = true;
            g_SpriteHorror      = 0;
            ConsoleMsg("P2DS: path: play: follow and horror switched off (a path owns the position)\n");
        }
        if (g_SpritePosSet) {
            g_SpritePathNow[0] = g_SpritePos[0];
            g_SpritePathNow[1] = g_SpritePos[1];
            g_SpritePathNow[2] = g_SpritePos[2];
            // 起点离精灵太远 = 直接放到起点上, 不要让它从地图另一头走过去
            const float sx = g_SpritePath[0].x - g_SpritePathNow[0];
            const float sy = g_SpritePath[0].y - g_SpritePathNow[1];
            if (sx * sx + sy * sy > kSpritePathJumpDist * kSpritePathJumpDist) {
                g_SpritePathNow[0] = g_SpritePath[0].x;
                g_SpritePathNow[1] = g_SpritePath[0].y;
                g_SpritePathNow[2] = g_SpritePath[0].z;
            }
        } else {
            g_SpritePathNow[0] = g_SpritePath[0].x;
            g_SpritePathNow[1] = g_SpritePath[0].y;
            g_SpritePathNow[2] = g_SpritePath[0].z;
        }
        g_SpritePathOn     = true;
        g_SpritePathCur    = 0;
        g_SpritePathFrom   = 0;      // 第一段从 0 出发, 用它的 t
        g_SpritePathDir    = 1;
        g_SpritePathSec    = 0.0;    // 秒表归零: 第一帧 dt = 0, 不会一开播就窜出去
        g_SpritePathTravel = 0.0f;
        g_SpritePathSteps  = 0;
        g_SpritePathWait   = 0.0f;   // 0 秒段重新计时
        g_SpritePathHeld   = false;  // 重新开播就解除停靠等待(第百三十八轮)
        g_SpritePathPrevSpd = 0.0f;
        g_SpritePathPrevVelOk = false;
        ConsoleMsg("P2DS: path: play: %d point(s), mode %s, %.2f s per point on average (p2ds_path stop ends it)\n",
                   g_SpritePathCount, SpritePathModeName(g_SpritePathMode), SpritePathAvgT());
        return;
    }
    if (_stricmp(what, "stop") == 0) {
        g_SpritePathOn   = false;
        g_SpritePathHeld = false;
        g_SpritePathSec  = 0.0;
        ConsoleMsg("P2DS: path: stop: the sprite stays where it is (%d point(s) kept)\n", g_SpritePathCount);
        return;
    }
    // 第百三十八轮(玩家 m00825): 停靠点 —— 走到这一点就停下, 直到 p2ds_path_go(控制台或编辑器 Go 按钮).
    //   mark            把最后一个点(刚录下来的那个)标成/取消停靠点, 录制不用停
    //   mark <n>        切换第 n 个点(1 基, 与 list 的编号一致)
    //   mark <n> 0|1    直接设成不是 / 是
    if (_stricmp(what, "mark") == 0) {
        int idx = g_SpritePathCount - 1;
        if (nv >= 2 && av[1] && av[1][0]) idx = atoi(av[1]) - 1;
        if (idx < 0 || idx >= g_SpritePathCount) {
            ConsoleMsg("P2DS: path: mark: no point %d (%d point(s))\n", idx + 1, g_SpritePathCount);
            return;
        }
        int on = g_SpritePath[idx].stop ? 0 : 1;
        if (nv >= 3 && av[2] && av[2][0]) on = (_stricmp(av[2], "0") == 0) ? 0 : 1;
        g_SpritePath[idx].stop = on;
        ConsoleMsg("P2DS: path: mark: point %d of %d is %sa stop point (%d stop point(s) in this route)\n",
                   idx + 1, g_SpritePathCount, on ? "" : "no longer ", SpritePathStopCount());
        return;
    }
    if (_stricmp(what, "go") == 0) {
        if (g_SpritePathHeld) {
            g_SpritePathHeld = false;
            g_SpritePathWait = 0.0f;
            g_SpritePathSec  = SpritePathNowSec();   // 从此刻继续计时, 停着等的那段不算进段时长
            ConsoleMsg("P2DS: path: go: continuing from the stop point\n");
        } else if (!g_SpritePathOn) {
            ConsoleMsg("P2DS: path: go: the route is not walking (p2ds_path_play starts one)\n");
        } else {
            ConsoleMsg("P2DS: path: go: not waiting at a stop point right now\n");
        }
        return;
    }
    if (_stricmp(what, "time") == 0) {
        if (nv < 2) {
            ConsoleMsg("P2DS: path: time: usage: p2ds_path time <n> <seconds>  (that point to the next one; 0 = instant jump; default %.2f)\n",
                       kSpritePathDefaultT);
            return;
        }
        int idx = atoi(av[1]) - 1;
        if (idx < 0 || idx >= g_SpritePathCount) {
            ConsoleMsg("P2DS: path: time: no point %d (%d point(s))\n", idx + 1, g_SpritePathCount);
            return;
        }
        const float want = (nv >= 3) ? (float)atof(av[2]) : 0.0f;
        const bool ok = (want == want) && want >= 0.0f && want <= kSpritePathMaxT;   // 0 = 这一段瞬移
        float t = want;
        if (!ok) {
            t = kSpritePathDefaultT;
            if (idx > 0) {
                const float prev = g_SpritePath[idx - 1].t;
                if (prev == prev && prev > 0.0f && prev <= kSpritePathMaxT) t = prev;   // 0 秒段不往下继承
            }
        }
        g_SpritePath[idx].t = t;
        ConsoleMsg("P2DS: path: time: point %d -> next takes %.2f s%s\n", idx + 1, t,
                   ok ? "" : "  (missing or invalid, inherited from the previous point)");
        return;
    }
    if (_stricmp(what, "save") == 0) {
        SpritePathSave((nv >= 2) ? av[1] : nullptr);
        return;
    }
    if (_stricmp(what, "load") == 0) {
        if (nv < 2) {
            ConsoleMsg("P2DS: path: load: usage: p2ds_path_load <name>  (p2ds_path_files lists what is there)\n");
            return;
        }
        SpritePathLoad(av[1]);
        return;
    }
    if (_stricmp(what, "files") == 0) {
        SpritePathFiles();
        return;
    }
    if (_stricmp(what, "delete") == 0) {
        SpritePathDelete((nv >= 2) ? av[1] : nullptr);
        return;
    }
    if (_stricmp(what, "export") == 0) {
        SpritePathExport((nv >= 2) ? av[1] : nullptr);
        return;
    }
    if (_stricmp(what, "use") == 0) {
        if (nv < 2) {
            ConsoleMsg("P2DS: path: use: usage: p2ds_path_use <name>  (p2ds_path_files lists the baked ones)\n");
            return;
        }
        SpritePathUseBaked(av[1]);
        return;
    }
    if (_stricmp(what, "mode") == 0) {
        const char* v = (nv >= 2) ? av[1] : nullptr;
        if (v && (_stricmp(v, "once") == 0 || _stricmp(v, "0") == 0)) g_SpritePathMode = 0;
        else if (v && (_stricmp(v, "loop") == 0 || _stricmp(v, "1") == 0)) g_SpritePathMode = 1;
        else if (v && (_stricmp(v, "pingpong") == 0 || _stricmp(v, "ping-pong") == 0 || _stricmp(v, "2") == 0)) g_SpritePathMode = 2;
        SpritePathPrint();
        return;
    }
    if (_stricmp(what, "speed") == 0) {
        if (nv >= 2) {
            float s = (float)atof(av[1]);
            if (s < 8.0f)   s = 8.0f;
            if (s > 400.0f) s = 400.0f;
            g_SpritePathSpeed = s;
        }
        SpritePathPrint();
        return;
    }
    SpritePathPrint();
}

// p2ds_path 本体(第百三十二轮, 玩家 m07471 "打错了 p2ds_path"): 路线是独立命令.
// 为什么独立而不是 p2ds_sprite 的子命令: 这条路是"玩家排的", 不是"精灵的属性"(精灵会关、会换图),
// 而且名字里带 p2ds_ 才不会和引擎自带命令 / 别的插件混在一起.
void CmdPath(const CCommand& args) {
    const char* v[8];
    int nv = args.ArgC() - 1;
    if (nv < 0) nv = 0;
    if (nv > 8) nv = 8;
    for (int i = 0; i < 8; ++i) v[i] = nullptr;
    for (int i = 0; i < nv; ++i) v[i] = args.Arg(1 + i);
    SpritePathCommand(nv, v);
}

// 整条命令(玩家 m07584 "把命令都弄成下划线成整体命令 要不然引擎不给提示"):
// 引擎的 TAB 补全只认"整条命令名", 参数位置的 record/start 它永远提示不出来;
// 所以每个动作再挂一条 p2ds_path_xxx 的顶层命令, 和不带下划线的写法完全等价.
#define P2DS_PATH_FIXED(fn, a0, a1)                                             \
    void fn(const CCommand& args) {                                             \
        (void)args;                                                             \
        const char* v[2];                                                       \
        v[0] = (a0);                                                            \
        v[1] = (a1);                                                            \
        SpritePathCommand((a1) ? 2 : ((a0) ? 1 : 0), v);                        \
    }

// 带自由参数的整条命令: 命令行自己的参数接在固定词后面(p2ds_path_add x y z)
#define P2DS_PATH_WITHARGS(fn, a0)                                              \
    void fn(const CCommand& args) {                                             \
        const char* v[8];                                                       \
        v[0] = (a0);                                                            \
        int nv = 1;                                                             \
        for (int i = 1; i < 8; ++i) v[i] = nullptr;                             \
        for (int i = 1; i < args.ArgC() && nv < 8; ++i) v[nv++] = args.Arg(i);   \
        SpritePathCommand(nv, v);                                               \
    }

// 第百三十二轮第六轮(玩家 m07797 "太繁琐了"), 补两条合并版:
//   p2ds_path_record [名字]  录 + 停 + 自动存成这个名字
//   p2ds_path_play [名字]    读文件 / 内置路线 + 直接走
// 玩家 m07822 "原指令也留着" ⇒ 下面这一整张旧表全部保留, 一条没删:
// 想用细的(加/删/改时间/存/读/删文件/内置)还是原来的整条命令, 与两段式写法等价.
P2DS_PATH_WITHARGS(CmdPathRecord,   "record")
P2DS_PATH_FIXED(CmdPathRecordStart, "record", "start")
P2DS_PATH_FIXED(CmdPathRecordStop,  "record", "stop")
P2DS_PATH_WITHARGS(CmdPathPlay,     "play")
P2DS_PATH_FIXED(CmdPathStop,        "stop",  nullptr)
P2DS_PATH_WITHARGS(CmdPathAdd,      "add")
P2DS_PATH_WITHARGS(CmdPathDel,      "del")
P2DS_PATH_WITHARGS(CmdPathTime,     "time")
P2DS_PATH_FIXED(CmdPathClear,       "clear", nullptr)
P2DS_PATH_FIXED(CmdPathList,        "list",  nullptr)
P2DS_PATH_WITHARGS(CmdPathMode,     "mode")
P2DS_PATH_WITHARGS(CmdPathSpeed,    "speed")
P2DS_PATH_WITHARGS(CmdPathSave,     "save")
P2DS_PATH_WITHARGS(CmdPathLoad,     "load")
P2DS_PATH_FIXED(CmdPathFiles,       "files", nullptr)
P2DS_PATH_WITHARGS(CmdPathDelete,   "delete")
P2DS_PATH_WITHARGS(CmdPathExport,   "export")
P2DS_PATH_WITHARGS(CmdPathUse,      "use")
P2DS_PATH_WITHARGS(CmdPathMark,     "mark")
P2DS_PATH_FIXED(CmdPathGo,          "go",   nullptr)

struct PathCmdDef {
    const char*      name;
    FnCommandCallback fn;
    const char*      help;
    ConCommand*      cmd;
};

PathCmdDef g_PathCmds[] = {
    { "p2ds_path_record", &CmdPathRecord, "p2ds_path_record [name] - walk and it becomes a route (50 ms per point); run it again to stop and save it under that name", nullptr },
    { "p2ds_path_play",   &CmdPathPlay,   "p2ds_path_play [name] - the sprite walks the route; with a name it loads p2ds_content\\paths\\<name>.txt (or a baked one) first", nullptr },
    { "p2ds_path_stop",   &CmdPathStop,   "stop walking; the sprite stays where it is, the points are kept",                                    nullptr },
    { "p2ds_path_files",  &CmdPathFiles,  "list the baked routes and the route files on disk",                                                   nullptr },
    { "p2ds_path_export", &CmdPathExport, "p2ds_path_export [name] - write a C++ array you can paste into the plugin to bake the route in",        nullptr },
    { "p2ds_path_record_start", &CmdPathRecordStart, "start recording a route (every 50 ms your feet position becomes a point)",              nullptr },
    { "p2ds_path_record_stop",  &CmdPathRecordStop,  "stop recording (and save it, same as running p2ds_path_record again)",                     nullptr },
    { "p2ds_path_add",     &CmdPathAdd,     "p2ds_path_add [x y z] [s] - add a point (no coords = where you stand)",                           nullptr },
    { "p2ds_path_del",     &CmdPathDel,     "p2ds_path_del <n> - remove one point",                                                           nullptr },
    { "p2ds_path_time",    &CmdPathTime,    "p2ds_path_time <n> <seconds> - time from that point to the next (default 0.05)",                   nullptr },
    { "p2ds_path_clear",   &CmdPathClear,   "drop every point",                                                                               nullptr },
    { "p2ds_path_list",    &CmdPathList,    "print the state and every point",                                                                  nullptr },
    { "p2ds_path_mode",    &CmdPathMode,    "p2ds_path_mode <once|loop|ping-pong> - what happens at the last point (default once: stop at the last point)",              nullptr },
    { "p2ds_path_speed",   &CmdPathSpeed,   "p2ds_path_speed <units/s> - fallback 8..400, default 120 (only used when a point has no time)",      nullptr },
    { "p2ds_path_save",    &CmdPathSave,    "p2ds_path_save [name] - write the route to p2ds_content\\paths\\<name>.txt (no name = the last name, or map_timestamp)", nullptr },
    { "p2ds_path_load",    &CmdPathLoad,    "p2ds_path_load <name> - read that file back (no rebuild needed)",                                    nullptr },
    { "p2ds_path_delete",  &CmdPathDelete,  "p2ds_path_delete <name> - remove that route file",                                                nullptr },
    { "p2ds_path_use",     &CmdPathUse,     "p2ds_path_use <name> - load a baked route (see p2ds_path_files)",                                  nullptr },
    { "p2ds_path_mark",    &CmdPathMark,    "p2ds_path_mark [n] [0|1] - toggle point n (no n = the point just recorded) as a stop point: the sprite waits there until p2ds_path_go", nullptr },
    { "p2ds_path_go",      &CmdPathGo,      "continue walking after a stop point",                                                                nullptr },
};

const int g_PathCmdCount = (int)(sizeof(g_PathCmds) / sizeof(g_PathCmds[0]));

void PathRegisterCmds(void* cvar) {
    if (!cvar || !RegisterConCommand || !g_RealConCmdVTable) return;
    int made = 0;
    for (int i = 0; i < g_PathCmdCount; ++i) {
        PathCmdDef& e = g_PathCmds[i];
        if (e.cmd) continue;
        e.cmd = new ConCommand(e.name, e.fn, e.help, FCVAR_NONE);
        *(void**)e.cmd = g_RealConCmdVTable;
        RegisterConCommand(cvar, e.cmd);
        ++made;
    }
}

void PathUnregisterCmds(void* cvar) {
    if (!cvar || !UnregisterConCommand) return;
    for (int i = 0; i < g_PathCmdCount; ++i) {
        PathCmdDef& e = g_PathCmds[i];
        if (!e.cmd) continue;
        UnregisterConCommand(cvar, e.cmd);
    }
}

void PathDeleteCmds() {
    for (int i = 0; i < g_PathCmdCount; ++i) {
        delete g_PathCmds[i].cmd;
        g_PathCmds[i].cmd = nullptr;
    }
}

#undef P2DS_PATH_FIXED
#undef P2DS_PATH_WITHARGS

// ---- 路径结束 ----------------------------------------------------------------
// 跟随(第九十八轮): 由 DrawWorldSprites 每帧调一次, 位置在眼睛高度算好之后.
// 三种模式只在"目标点怎么算"上不同; 落到 g_SpritePos 的方式(硬贴/平滑)是共用的.
void SpriteFollowTick(const float* cam, const float* camAng) {
    if (SpritePathTick(cam)) return;   // 第百三十二轮: 路径在走就独占位置(录制采样也在这里, 所以必须在下面的早退之前)
    if (g_SpriteHorror) return;      // 第一百零二轮: 恐怖跟随接管时, 普通跟随让位(两套逻辑抢同一个坐标)
    if (g_SpriteFollow <= 0) return;
    const DWORD now = GetTickCount();
    float dt = (g_SpriteFollowTick0 == 0) ? 0.0f : (float)(now - g_SpriteFollowTick0) * 0.001f;
    if (dt < 0.0f)  dt = 0.0f;
    if (dt > 0.25f) dt = 0.25f;          // 掉帧 / 暂停回来不给大跳
    g_SpriteFollowTick0 = now;

    const float kDeg = 0.0174532925199433f;
    const float yr   = camAng[1] * kDeg;
    const float eyeZ = cam[2] + g_SpriteEyeLive;

    // 模式 2 = 同伴: 保持开启那一刻量下来的相对偏移, 你走它走(不随视角旋转)
    if (g_SpriteFollow == 2) {
        if (!g_SpriteFollowOffOk) {
            if (!g_SpritePosSet) return;             // 还没摆过 = 没东西可跟
            g_SpriteFollowOff[0] = g_SpritePos[0] - cam[0];
            g_SpriteFollowOff[1] = g_SpritePos[1] - cam[1];
            g_SpriteFollowOff[2] = g_SpritePos[2] - cam[2];
            g_SpriteFollowOffOk  = true;
        }
        g_SpritePos[0] = cam[0] + g_SpriteFollowOff[0];
        g_SpritePos[1] = cam[1] + g_SpriteFollowOff[1];
        g_SpritePos[2] = cam[2] + g_SpriteFollowOff[2];
        g_SpritePosSet = true;
        return;
    }

    // 模式 3 = 只在看不见 / 太远时才追: 看得见又够近就完全不动(最不打扰)
    if (g_SpriteFollow == 3 && g_SpritePosSet && !g_SpriteAllCulled) {
        const float dx = g_SpritePos[0] - cam[0];
        const float dy = g_SpritePos[1] - cam[1];
        if ((dx * dx + dy * dy) <= g_SpriteFollowDist * g_SpriteFollowDist) return;
    }

    // 模式 1/3 的目标点: 视线正前方 g_SpriteFollowDist 单位, z = 脚下
    float dist = (g_SpriteFollowDist > 8.0f) ? g_SpriteFollowDist : 8.0f;
    float target[3];
    target[0] = cam[0] + cosf(yr) * dist;
    target[1] = cam[1] + sinf(yr) * dist;
    target[2] = cam[2];
    // 撞墙就把距离缩到墙前: 精灵插在墙里会被遮挡剔除挡掉, 等于没跟上
    if (g_SpriteOcc && g_SpriteTrace && g_SpriteTraceRay && !g_SpriteOccDisable) {
        const float eye[3] = { cam[0], cam[1], eyeZ };
        for (int pass = 0; pass < 2; ++pass) {
            const float probe[3] = { target[0], target[1], target[2] + g_SpriteHeight * 0.5f };
            if (!SpriteSegmentBlocked(eye, probe)) break;
            const float f  = (g_SpriteLastFrac > 0.05f && g_SpriteLastFrac < 1.0f) ? g_SpriteLastFrac : 0.25f;
            const float d2 = dist * f - 12.0f;
            dist = (d2 > 40.0f) ? d2 : 40.0f;
            target[0] = cam[0] + cosf(yr) * dist;
            target[1] = cam[1] + sinf(yr) * dist;
        }
    }

    // 平滑: 只有模式 1 平滑(模式 3 是"追上来"语义, 必须立刻到位); 第一次摆也直接到位
    float a = 1.0f;
    if (g_SpriteFollow == 1 && g_SpritePosSet && g_SpriteFollowSmooth > 0.0f) {
        a = g_SpriteFollowSmooth * dt;
        if (a > 1.0f) a = 1.0f;
    }
    g_SpritePos[0] += (target[0] - g_SpritePos[0]) * a;
    g_SpritePos[1] += (target[1] - g_SpritePos[1]) * a;
    g_SpritePos[2] += (target[2] - g_SpritePos[2]) * a;
    g_SpritePosSet = true;
}

// ---- 第一百零二轮(玩家 m01953): 恐怖跟随 ------------------------------------
// 它现在算不算"被你看着": 在水平视野锥内 + 没被墙全遮 + 按精灵自身角宽度放宽一点
// (否则只有半张脸进画面时会被判成看不见, 于是你眼睁睁看它瞬移).
bool SpriteHorrorInView(const float* cam, const float* camAng) {
    if (!g_SpritePosSet) return false;
    if (g_SpriteAllCulled) return false;                  // 整块被墙挡住 = 看不见
    const float kDeg = 0.0174532925199433f;
    const float fovUse = SpriteFovForDraw();                 // 与投影吃同一个 fov(含 +zoom 过渡)
    float tanV = tanf(fovUse * 0.5f * kDeg) * 0.75f;
    if (tanV < 0.01f) tanV = 0.01f;
    const float aspect  = (g_ScrH > 0) ? ((float)g_ScrW / (float)g_ScrH) : (16.0f / 9.0f);
    const float halfDeg = atanf(tanV * aspect) / kDeg;
    const float dx = g_SpritePos[0] - cam[0];
    const float dy = g_SpritePos[1] - cam[1];
    const float hd = sqrtf(dx * dx + dy * dy);
    if (hd < 1.0f) return true;                            // 贴脸: 怎么转身都在画面里
    const float yr = camAng[1] * kDeg;
    float cd = (dx * cosf(yr) + dy * sinf(yr)) / hd;       // 与视线水平方向的余弦
    if (cd >  1.0f) cd =  1.0f;
    if (cd < -1.0f) cd = -1.0f;
    const float angDeg       = acosf(cd) / kDeg;
    const float halfWidthDeg = atanf((g_SpriteHeight * 0.5f) / hd) / kDeg;
    return (angDeg <= halfDeg + halfWidthDeg);
}

// 在 (x, y) 找地面: 从 zRef+56 往下打 256 单位. false = 悬空 / 起点就在几何体里, 这个点不能用.
bool SpriteHorrorGround(float x, float y, float zRef, float* outZ) {
    if (!outZ) return false;
    if (!g_SpriteTrace || !g_SpriteTraceRay || g_SpriteOccDisable) return false;
    const float from[3] = { x, y, zRef + 56.0f };
    const float to[3]   = { x, y, zRef - 200.0f };
    if (!SpriteSegmentBlocked(from, to)) return false;
    if (g_SpriteLastSolid != 0) return false;
    const float fr = (g_SpriteLastFrac > 0.0f) ? g_SpriteLastFrac : 0.0f;
    *outZ = from[2] + (to[2] - from[2]) * fr + 1.0f;       // +1 免得脚底和地面同面闪烁
    return true;
}

// 每帧调一次(在 SpriteFollowTick 之后). 看着 = 什么都不做; 看不见 = 按 delay 节流地挪到你身后,
// 每挪一次距离乘 step(所以一直不看它, 它就一步步贴到你背后).
void SpriteHorrorTick(const float* cam, const float* camAng) {
    if (!g_SpriteHorror) return;
    const DWORD now  = GetTickCount();
    const bool  seen = SpriteHorrorInView(cam, camAng);

    if (seen) {
        if (!g_SpriteHorrorSeen) {
            g_SpriteHorrorSeen = true;
            ConsoleMsg("P2DS: sprite: horror: it is in your view -> frozen (it will not move while you look at it)\n");
        }
        g_SpriteHorrorTick0 = now;      // 计时从"你最后一次看着它"开始算
        return;
    }
    if (g_SpriteHorrorSeen) {
        g_SpriteHorrorSeen = false;
        ConsoleMsg("P2DS: sprite: horror: out of view -> it may move%s\n",
                   (g_SpriteHorrorDelay > 0.0f) ? " (after the delay)" : " now");
    }
    if (g_SpritePosSet && g_SpriteHorrorTick0 != 0) {
        const DWORD delayMs = (DWORD)(((g_SpriteHorrorDelay > 0.0f) ? g_SpriteHorrorDelay : 0.0f) * 1000.0f);
        if ((now - g_SpriteHorrorTick0) < delayMs) return;
    }

    // 距离: 第一次用上限, 之后每挪一次就近一点, 但不越过下限
    if (!g_SpriteHorrorStarted) {
        g_SpriteHorrorCur     = (g_SpriteHorrorDist > 8.0f) ? g_SpriteHorrorDist : 8.0f;
        g_SpriteHorrorStarted = true;
    } else if (g_SpriteHorrorCur > g_SpriteHorrorMinDist + 0.5f) {
        const float step = (g_SpriteHorrorStep > 0.05f) ? g_SpriteHorrorStep : 0.05f;
        g_SpriteHorrorCur *= step;
        if (g_SpriteHorrorCur < g_SpriteHorrorMinDist) g_SpriteHorrorCur = g_SpriteHorrorMinDist;
    } else if (g_SpritePosSet) {
        // 已经贴到最近了: 你还站在它旁边就别再挪(否则每 delay 秒在背后抖一次), 你走开了才重新贴上来
        const float ddx = g_SpritePos[0] - cam[0];
        const float ddy = g_SpritePos[1] - cam[1];
        const float dd  = sqrtf(ddx * ddx + ddy * ddy);
        if (dd <= g_SpriteHorrorMinDist * 1.25f) return;
        g_SpriteHorrorCur = g_SpriteHorrorMinDist;
    }

    // 落点: 正后方 ± spread, 依次换角度试; 每一次都要"回头看得见 + 脚下有地面"
    static const float kOff[9] = { 0.0f, 30.0f, -30.0f, 55.0f, -55.0f, 20.0f, -20.0f, 75.0f, -75.0f };
    const float kDeg     = 0.0174532925199433f;
    const float spread   = (g_SpriteHorrorSpread > 0.0f) ? g_SpriteHorrorSpread : 0.0f;
    const bool  canTrace = (g_SpriteTrace && g_SpriteTraceRay && !g_SpriteOccDisable);
    const float eye[3]   = { cam[0], cam[1], cam[2] + g_SpriteEyeLive };
    float best[3] = { 0.0f, 0.0f, 0.0f };
    bool  placed  = false;
    for (int i = 0; i < 9 && !placed; ++i) {
        const float offDeg = kOff[(i + g_SpriteHorrorMoves) % 9] * (spread / 75.0f);
        const float a      = (camAng[1] + 180.0f + offDeg) * kDeg;
        const float tx = cam[0] + cosf(a) * g_SpriteHorrorCur;
        const float ty = cam[1] + sinf(a) * g_SpriteHorrorCur;
        float gz = cam[2];
        if (canTrace) {
            if (!SpriteHorrorGround(tx, ty, cam[2], &gz)) continue;
            const float probe[3] = { tx, ty, gz + g_SpriteHeight * 0.5f };
            if (SpriteSegmentBlocked(eye, probe)) continue;   // 隔着墙: 回头也看不见, 不要
        }
        best[0] = tx; best[1] = ty; best[2] = gz;
        placed  = true;
    }
    if (!placed) {                      // 这一轮没有合法落点(贴墙/角落), 下一拍再试
        g_SpriteHorrorTick0 = now;
        return;
    }
    g_SpritePos[0] = best[0];
    g_SpritePos[1] = best[1];
    g_SpritePos[2] = best[2];
    g_SpritePosSet = true;
    g_SpriteAllCulled  = false;         // 落点已验证一路通, 别让上一帧的遮挡结论延续
    g_SpriteHorrorTick0 = now;
    ++g_SpriteHorrorMoves;
    {
        const float nxt = (g_SpriteHorrorCur * g_SpriteHorrorStep > g_SpriteHorrorMinDist)
                        ? (g_SpriteHorrorCur * g_SpriteHorrorStep) : g_SpriteHorrorMinDist;
        ConsoleMsg("P2DS: sprite: horror: moved to (%.1f, %.1f, %.1f) - %.0f units behind you "
                   "(move #%d, next %.0f)\n",
                   best[0], best[1], best[2], g_SpriteHorrorCur, g_SpriteHorrorMoves, nxt);
    }
}

// 第百三十九轮(玩家 m00963 "暂停游戏时同时暂停精灵"): 暂停期间每帧调一次, 什么都不推进.
// 三条时间源各自刷新到当前时刻 —— 解除暂停后的第一帧 dt 只是一帧, 不是"暂停了多久",
// 所以精灵从刚才那一格接着走, 而不是补走一大段. 位置一律不动:
//   路径在走 -> 钉在 g_SpritePathNow(它的真实位置, 不含走路起伏);
//   跟随/恐怖 -> 谁都不调, 坐标保持上一帧的值.
// 停靠标志 g_SpritePathHeld 不在这里动: 停在停靠点上暂停再回来, 仍然站在原地等 p2ds_path_go;
// 暂停期间按 play 也等于排队 —— 秒表不前进, 解除暂停后才从第一段开始走.
void SpriteFreezeTick() {
    const DWORD now = GetTickCount();
    g_SpriteFollowTick0 = now;                 // 跟随: 回来时 dt 从这一拍算
    g_SpriteHorrorTick0 = now;                 // 恐怖跟随: 暂停的时间不算进"看不见多久"
    g_SpritePathSec     = SpritePathNowSec();  // 路径秒表: 只刷新, 不前进
    // 录制秒表同样刷新: 否则恢复后的第一次采样会把"暂停了多久"当成一段的真实用时,
    // 顺带把那一拍的速度算成 0, 下一次位移就可能被判成瞬移(录出一条 t = 0 的假瞬移段).
    g_SpritePathSampleSec  = g_SpritePathSec;
    g_SpritePathSampleTick = now;
    if (g_SpritePathOn) {
        g_SpritePos[0] = g_SpritePathNow[0];
        g_SpritePos[1] = g_SpritePathNow[1];
        g_SpritePos[2] = g_SpritePathNow[2];
        g_SpritePosSet = true;
    }
}

// 第八十二轮探针(第百二十五轮删掉了 polytest 命令, 这段绘制代码保留但永远不会被触发): 画一对方块 ——
//   左 = ISurface::DrawTexturedPolygon(4 个带 UV 的顶点), 右 = DrawTexturedRect(已知能用)的对照组.
// 必须在 paint 遍历里画: 控制台那一刻调 ISurface 什么都画不出来, 所以命令只负责打开「画几百帧」的开关.

// 第百零七轮: 这块每帧到底花多少, 用数字说 —— QPC 两次约 40 ns, 常开也不影响,
// 60 帧滑窗平均后进状态页(玩家判断"能不能再提频率"就看这一行).
static double s_PerfAccMs   = 0.0;
static int    s_PerfSamples = 0;
double g_SpritePerfMs = 0.0;
int    g_SpritePerfFrames = 0;
// 第百三十轮(玩家 m07056: "映射表之后就顺滑了"): 卡顿到底出在采样还是绘制节奏, 用两个计数直接量.
// draw Hz = 最近 60 次真实绘制之间的墙钟时间; cam due/reuse = 相机位置是每拍重采还是沿用缓存.
int    g_SpriteDrawHz      = 0;
DWORD  g_SpriteDrawHzTick  = 0;
unsigned int g_SpriteDrawTotal = 0;

// 第百六十六轮: 这一帧该用多少 alpha. base = g_SpriteOpacity%, 再按距离做"越近越淡".
// 距离用调用方给的(已经过 nearmin 推过的)眼睛->中心距离, 所以贴脸时稳定停在 FadeFloor 那一档.
unsigned char SpriteAlphaForDraw(float dist) {
    int base = g_SpriteOpacity;
    if (base < 0)   base = 0;
    if (base > 100) base = 100;
    float a = (float)base * 2.55f;
    if (g_SpriteFadeStart > 1.0f && g_SpriteFadeStart > g_SpriteFadeEnd + 1.0f) {
        int floorPct = g_SpriteFadeFloor;
        if (floorPct < 0)   floorPct = 0;
        if (floorPct > 100) floorPct = 100;
        float k = 1.0f;
        if (dist <= g_SpriteFadeEnd) {
            k = (float)floorPct / 100.0f;
        } else if (dist < g_SpriteFadeStart) {
            const float t = (g_SpriteFadeStart - dist) / (g_SpriteFadeStart - g_SpriteFadeEnd);
            k = 1.0f - (1.0f - (float)floorPct / 100.0f) * t;
        }
        a *= k;
    }
    if (a < 0.0f)   a = 0.0f;
    if (a > 255.0f) a = 255.0f;
    return (unsigned char)(a + 0.5f);
}

void DrawWorldSpritesInner() {
    // 第百一十九轮(玩家 m04484): 暂停时不再跳过绘制. 以前这里有一句 IsPauseActive() 就直接 return,
    // 因为它会盖在暂停菜单上; 第百一十七轮把精灵挪到引擎 UI 之前画(layer 1)之后, 暂停界面自己就压住它了,
    // 所以那句门禁删掉 —— 暂停里精灵照常跟着相机走, 恢复游戏时不会有一帧跳变.
    // 第百二十六轮(玩家 m05532 "退出到主菜单 主菜单渲染出错"): 世界精灵只属于关卡.
    // 离开关卡后 g_SpriteOn 仍是 true, 以前只靠"读不到本地玩家"间接挡住; 现在关卡外直接不进
    // 来 —— 连 SpriteEnsureTexture 都不碰, 引擎画主菜单那一拍里我们不做任何 surface 调用.
    if (g_ScrW <= 0 || g_ScrH <= 0) return;
    if (!DrawSetColor || !DrawSetTexture || !DrawTexturedRect) return;
    if (!g_SpriteOn) return;
    // 第百五十五轮(玩家 m03406): 屏幕 UI 模式不走这条世界坐标路径 —— 它由 UiFrameTick 末尾的
    // DrawSpriteUiLayer 单独画(不读相机 / 不做投影 / 不进遮挡, 所以主菜单里也画得出来).
    if (g_SpriteUiMode) return;
    if (!g_InLevel) return;
    // 第百五十七轮(玩家 m01012): 换图之后不再自动补放到面前 —— 那样会在 3 秒静默期结束的
    // 那一瞬间, 正对视线冒出一只 96 单位高的立牌. 现在"位置没摆过"就干脆不画, 等玩家自己
    // 发 p2ds_sprite 1(那条命令会按需要 SpritePlaceInFront, 见 4650 一带).
    if (!g_SpritePosSet) return;
    // 第百七十轮(玩家 m04020): 已经备好纹理时**不要再调** SpriteEnsureTexture ——
    // 它在引擎绘制拍里(g_InEnginePaintCall)一律返回 false(那道闸门是为了禁止"在引擎绘制中新建纹理"),
    // 而这条路也可能落在引擎的绘制拍里, 于是会被自己的闸门挡死 = 精灵一笔不画.
    if (!g_SpriteTexReady && !SpriteEnsureTexture()) return;
    // 第八十二轮: 每帧两次 datamap 递归改成一次采样 + 30 Hz 缓存(见 SpriteSampleCamera)
    float cam[3]    = { 0.0f, 0.0f, 0.0f };
    float camAng[2] = { 0.0f, 0.0f };
    if (!SpriteSampleCamera(cam, camAng)) return;   // 主菜单/无本地玩家

    // 第百二十五轮: 矩阵扫描整段删除之后, 这里只决定眼睛高度(遮挡射线与手工兜底都用它).
    // m_vecViewOffset 读到真值就用真值(蹲下/爬梯由引擎给的), 读不到就是写死的 64.
    const float eyeFallback = (g_SpriteLive && g_SpriteEyeOffOk) ? g_SpriteEyeOff : g_SpriteEye;
    g_SpriteEyeLive = eyeFallback;
    // 第九十八轮: 跟随模式在这里落位 —— 此时眼睛高度已是本帧真值, 后面的投影直接用 g_SpritePos
    // 第百三十九轮(玩家 m00963): 暂停 = 精灵也停. 这一段不推进任何精灵状态(位置/跟随/恐怖/路径),
    // 但下面的投影与绘制照常走 —— 精灵停在原地可见, 不会在暂停菜单后面偷偷走.
    if (IsPauseActive()) {
        SpriteFreezeTick();
    } else {
        SpriteFollowTick(cam, camAng);
        // 第一百零二轮: 恐怖跟随(看着冻住 / 看不见就挪到你背后). 必须在投影之前改坐标.
        SpriteHorrorTick(cam, camAng);
    }

    const float pitch = camAng[0];
    const float yaw   = camAng[1];

    const float kDeg = 0.0174532925199433f;
    const float yr   = yaw * kDeg;
    const float pr   = pitch * kDeg;
    const float syw  = sinf(yr);
    const float cyw  = cosf(yr);
    const float sp   = sinf(pr);
    const float cp   = cosf(pr);
    // 前 / 右 / 上(Source: yaw 0 = +x, yaw 90 = +y, z 向上)
    // pitch 的正负: Source 的 QAngle 里 pitch **正值 = 往下看**(AngleVectors 给的是
    // forward.z = -sin(pitch)). 以前这里写成 +sin(pitch), 于是上下整个镜像 —— 抬头时精灵
    // 朝屏幕上方"飞出去"而不是被下边框吞没(玩家 m08496 实机反馈), 低头同理.
    const float fx = cyw * cp, fy = syw * cp, fz = -sp;
    const float rx = syw,      ry = -cyw,     rz = 0.0f;
    const float ux = ry * fz - rz * fy;
    const float uy = rz * fx - rx * fz;
    const float uz = rx * fy - ry * fx;

    // ---- 第百六十五轮: 近距离限制(只在绘制里生效, 不改 g_SpritePos) ----
    // 玩家 m03660 原话: 「贴精灵特别近的时候 视角稍微动一下 精灵会扭曲」. 根因是立牌由多条带拼成,
    // 每条带各画一张梯形/包围盒: 贴到身上时一条带的左右两边长度差会放大到几十像素, 相邻带的包围盒
    // 互相压叠, 看上去就像被捏歪. 不让它靠得比"包围球 + 余量"更近, 这个放大就消失了.
    float spos[3] = { g_SpritePos[0], g_SpritePos[1], g_SpritePos[2] };
    if (g_SpriteNearMin > 0.0f && g_SpriteHeight > 0.0f) {
        const float texAspect = (g_SpriteTexH > 0) ? ((float)g_SpriteTexW / (float)g_SpriteTexH) : 0.5f;
        const float halfDiag  = 0.5f * sqrtf(g_SpriteHeight * g_SpriteHeight * (1.0f + texAspect * texAspect));
        const float want      = g_SpriteNearMin + halfDiag;
        const float ddx = g_SpritePos[0] - cam[0];
        const float ddy = g_SpritePos[1] - cam[1];
        const float ddz = g_SpritePos[2] - (cam[2] + g_SpriteEyeLive);
        const float d   = sqrtf(ddx * ddx + ddy * ddy + ddz * ddz);
        if (d < want) {
            const float k = (d > 0.001f) ? (want / d) : 0.0f;
            if (k > 0.0f) {
                spos[0] = cam[0] + ddx * k;
                spos[1] = cam[1] + ddy * k;
                spos[2] = cam[2] + g_SpriteEyeLive + ddz * k;
            } else {
                spos[0] = cam[0] + fx * want;
                spos[1] = cam[1] + fy * want;
                spos[2] = cam[2] + g_SpriteEyeLive + fz * want;
            }
            ++g_SpriteNearClamps;
        }
    }
    // 相机在**眼睛**上, 不在脚下: GetLocalPos 给的是实体原点(脚底), 真实视角比它高约
    // 64 单位(Source VIEW_OFFSET_Z). 拿脚底当相机 -> 整幅画面里这条精灵的垂直位置整体
    // 偏移(玩家说的"位置透视关系不对"有一半来自这里).
    const float dx = spos[0] - cam[0];
    const float dy = spos[1] - cam[1];
    const float dz = spos[2] - (cam[2] + g_SpriteEyeLive);
    const unsigned char spriteA = SpriteAlphaForDraw(sqrtf(dx * dx + dy * dy + dz * dz));
    const float vx = dx * rx + dy * ry + dz * rz;
    const float vy = dx * fx + dy * fy + dz * fz;
    const float vz = dx * ux + dy * uy + dz * uz;
    if (vy < 8.0f) return;                       // 在身后 / 贴到脸上

    // Source 的 fov 约定: 垂直方向固定, 横的按宽高比放大(Hor+). fov 90 指的是 4:3 下
    // 的水平 fov, 所以 tanV = tan(fov/2) * 3/4, 实际 tanH = tanV * aspect
    // (16:9 时 fov 90 实际看到约 106 度水平). 之前把它当"当前宽高比下的水平 fov"
    // 反推垂直, 宽屏上垂直视角偏大 -> 精灵画小、位置往画面中心挤.
    // 第九十四轮: fov 改读实时值(控制台 fov / fov_desired / cl_fov); 拿不到才用写死的 g_SpriteFov.
    // 第百零八轮: +zoom 是切换语义(见 SpriteSampleZoom), 缩放状态读 m_iFOV, 过渡按 m_flFOVRate
    // 做 smoothstep —— 全都收在 SpriteFovForDraw 里, 这里只取结果.
    const float fovUse = SpriteFovForDraw();
    float tanV = tanf(fovUse * 0.5f * kDeg) * 0.75f;
    if (tanV < 0.01f) tanV = 0.01f;
    const float aspect = (float)g_ScrW / (float)g_ScrH;
    const float tanH   = tanV * aspect;
    const float halfW  = (float)g_ScrW * 0.5f;
    const float halfH  = (float)g_ScrH * 0.5f;

    // ---- 立牌姿态(第七十九轮, 玩家 m08513) ----
    // 老做法(第七十三~七十八轮)是"贴着相机平面"画: 矩形的两条边平行于屏幕, 抬头/低头时
    // 整张图跟着相机一起倾斜, 从上方看过去就像一张平铺在地板上的纸.
    // 立牌的高边永远是世界 +z, 宽边在水平面内(垂直于视线), 于是抬头/低头只改变它的大小
    // 与屏幕位置, 不变形. 立牌投到屏幕上是梯形, 而 DrawTexturedRect 只能画轴对齐矩形,
    // 所以复用已有的分带纹理: 每条带在世界里是一段竖直薄片, 各自取投影后的包围盒画一次,
    // 带子越多台阶越细(默认 8 条; 分带纹理没切成功时退化成整张一块).
    if (g_SpriteUpright) {
        const float worldW = g_SpriteHeight * ((float)g_SpriteTexW / (float)g_SpriteTexH);
        float eye3[3] = { cam[0], cam[1], cam[2] + g_SpriteEyeLive };
        // 水平面内的"宽"方向: 精灵指向相机的水平向量再转 90 度(所以永远正对玩家)
        const float tcx = cam[0] - spos[0];
        const float tcy = cam[1] - spos[1];
        const float hl  = sqrtf(tcx * tcx + tcy * tcy);
        float hrx = rx, hry = ry;
        if (hl > 1.0f) { hrx = -tcy / hl; hry = tcx / hl; }   // 指向屏幕右侧(原来指向左侧 -> 绕序反了)
        const float rightV[3] = { hrx, hry, 0.0f };
        const int   segs   = (g_SpriteBandCount > 0) ? g_SpriteBandCount : 1;
        // 第百零七轮: segs == 1 时整张一块画完, 谁也不看 g_SpriteBandVis -> 别白打这 48 条射线.
        if (segs > 1) {
            SpriteUpdateOcclusion(eye3, spos, rightV, worldW, g_SpriteHeight);
        } else {
            g_SpriteAllCulled = false;       // 整张一块画, 没有"被剔除"这回事
        }
        const float halfWW = worldW * 0.5f;
        // 第百一十三轮: 引擎投影 —— 整帧只把立牌四个外角(左/右 x 头/脚)交给引擎算一次,
        // 带子之间在屏幕空间线性插值(96 单位高的牌在 200 单位外, 一条边的弯曲远小于 1 像素).
        // 于是一条带 0 次虚调用, 整帧 4 次, 而相机位置/眼睛高度/fov 全是引擎的真值.
        float engX[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        float engY[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        bool  engQuad = (g_SpriteEngProj > 0);
        if (engQuad) {
            const float zTopAll = spos[2] + g_SpriteHeight;
            const float zBotAll = spos[2];
            for (int c = 0; c < 4 && engQuad; ++c) {
                const float sgn = ((c == 1 || c == 2) ? 1.0f : -1.0f);
                float wp[3];
                wp[0] = spos[0] + hrx * halfWW * sgn;
                wp[1] = spos[1] + hry * halfWW * sgn;
                wp[2] = (c < 2) ? zTopAll : zBotAll;
                engQuad = SpriteEngScreenPos(wp, &engX[c], &engY[c]);
            }
        }
        DrawSetColor(g_Surface, 255, 255, 255, spriteA);
        for (int bi = 0; bi < segs && bi < P2DS_SPRITE_BANDS_MAX; ++bi) {
            int texId = g_SpriteTex;
            if (segs > 1) {
                const int bandA = g_SpriteBandAlpha[bi];
                if (bandA < 8) continue;            // 基本看不见: 省一次多边形提交
                if (g_SpriteBandTex[bi] <= 0) continue;
                texId = g_SpriteBandTex[bi];
                DrawSetColor(g_Surface, 255, 255, 255, static_cast<unsigned char>((int)bandA * (int)spriteA / 255));
            }
            // 带 0 = 纹理最上面 = 世界 z 最高的那一段
            const float fT   = (float)bi;
            const float fN   = (float)segs;
            const float zTop = spos[2] + g_SpriteHeight * (fN - fT) / fN;
            const float zBot = spos[2] + g_SpriteHeight * (fN - fT - 1.0f) / fN;
            // 顶点顺序 TL, TR, BR, BL(DrawTexturedPolygon 内部按扇形三角化, 顺序必须绕一圈).
            // 带 0 = 纹理最上面 = 世界 z 最高的那一段, 所以前两个顶点在 zTop, 后两个在 zBot.
            float xsq[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            float ysq[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            bool  ok     = true;
            if (engQuad) {
                // 这条带在整幅里的参数: u = 0 在脚下, u = 1 在头顶; 左右两条边各插一次.
                const float u0 = (fN - fT - 1.0f) / fN;
                const float u1 = (fN - fT) / fN;
                xsq[0] = engX[3] + (engX[0] - engX[3]) * u1;   // 左上
                ysq[0] = engY[3] + (engY[0] - engY[3]) * u1;
                xsq[1] = engX[2] + (engX[1] - engX[2]) * u1;   // 右上
                ysq[1] = engY[2] + (engY[1] - engY[2]) * u1;
                xsq[2] = engX[2] + (engX[1] - engX[2]) * u0;   // 右下
                ysq[2] = engY[2] + (engY[1] - engY[2]) * u0;
                xsq[3] = engX[3] + (engX[0] - engX[3]) * u0;   // 左下
                ysq[3] = engY[3] + (engY[0] - engY[3]) * u0;
            } else {
                for (int c = 0; c < 4 && ok; ++c) {
                    const float sgn = ((c == 1 || c == 2) ? 1.0f : -1.0f);   // c=1,2 是右边两个角
                    float wp[3];
                    wp[0] = spos[0] + hrx * halfWW * sgn;
                    wp[1] = spos[1] + hry * halfWW * sgn;
                    wp[2] = (c < 2) ? zTop : zBot;
                    ok = SpriteProjectWorld(wp, cam, fx, fy, fz, rx, ry, rz, ux, uy, uz, tanH, tanV, halfW, halfH, &xsq[c], &ysq[c]);
                }
            }
            if (!ok) continue;
            float xmin = xsq[0], xmax = xsq[0], ymin = ysq[0], ymax = ysq[0];
            for (int c = 1; c < 4; ++c) {
                if (xsq[c] < xmin) xmin = xsq[c];
                if (xsq[c] > xmax) xmax = xsq[c];
                if (ysq[c] < ymin) ymin = ysq[c];
                if (ysq[c] > ymax) ymax = ysq[c];
            }
            if (xmax < 0.0f || ymax < 0.0f) continue;
            if (xmin > (float)g_ScrW || ymin > (float)g_ScrH) continue;
            if ((xmax - xmin) < 1.0f || (ymax - ymin) < 1.0f) continue;
            DrawSetTexture(g_Surface, texId);
            // 第八十一轮: 优先画真梯形 —— 4 个顶点各自带着自己的屏幕坐标, 边是直的;
            // 相邻带共用同一条边的浮点坐标, 所以不会再出现发丝缝(那 1px 外扩只留给回退路径).
            const float uvq[8] = { 0.0f, 0.0f,  1.0f, 0.0f,  1.0f, 1.0f,  0.0f, 1.0f };
            if (SpriteDrawTexturedPoly(xsq, ysq, uvq, g_SpritePolyClip != 0)) continue;
            // 回退(引擎里那个槽位不是 DrawTexturedPolygon / 抛过异常 / 玩家 poly 0):
            // 老的分带矩形. 第八十轮: 每段四边各向外多画 1px, 相邻段互相压 2px, 消掉取整缝.
            const int sx0 = (int)xmin - 1;
            const int sy0 = (int)ymin - 1;
            const int sx1 = (int)xmax + 1;
            const int sy1 = (int)ymax + 1;
            DrawTexturedRect(g_Surface, sx0, sy0, sx1, sy1);
        }
        DrawSetColor(g_Surface, 255, 255, 255, 255);   // 别把最后一条带的透明度留给后面的绘制
        return;
    }
    // 第百一十三轮: 引擎投影优先 —— 脚下与头顶各问引擎一次, 高度取两点像素差.
    // +zoom / 蹲下 / fov 变化全自动跟上; 引擎那条路拿不到时才用下面这两行手工公式兜底.
    float scrX = 0.0f, scrY = 0.0f, hPx = 0.0f;
    bool  stanceEng = false;
    if (g_SpriteEngProj > 0) {
        const float baseP[3] = { spos[0], spos[1], spos[2] };
        const float headP[3] = { spos[0], spos[1], spos[2] + g_SpriteHeight };
        float hx = 0.0f, hy = 0.0f;
        if (SpriteEngScreenPos(baseP, &scrX, &scrY) && SpriteEngScreenPos(headP, &hx, &hy)) {
            hPx       = (scrY > hy) ? (scrY - hy) : (hy - scrY);
            stanceEng = (hPx > 0.5f);
        }
    }
    if (!stanceEng) {
        scrX = halfW + (vx / vy) / tanH * halfW;
        scrY = halfH - (vz / vy) / tanV * halfH;
        hPx  = (g_SpriteHeight / (vy * 2.0f * tanV)) * (float)g_ScrH;
    }
    if (hPx < 2.0f) return;
    if (hPx > (float)g_ScrH * 12.0f) hPx = (float)g_ScrH * 12.0f;
    float wPx = hPx * ((float)g_SpriteTexW / (float)g_SpriteTexH);
    if (wPx > (float)g_ScrW * 12.0f) return;
    const int x0 = (int)(scrX - wPx * 0.5f);
    const int x1 = (int)(scrX + wPx * 0.5f);
    const int y0 = (int)(scrY - hPx);            // 坐标 = 脚下, 向上画
    const int y1 = (int)scrY;
    if (x1 < 0 || y1 < 0 || x0 > g_ScrW || y0 > g_ScrH) return;
    // 第百五十六轮: 记住这一帧精灵在屏幕上的矩形, 说话气泡挂在它头顶(300 ms 内有效).
    g_SpriteWorldX0 = x0;
    g_SpriteWorldY0 = y0;
    g_SpriteWorldX1 = x1;
    g_SpriteWorldY1 = y1;
    g_SpriteWorldRectTick = GetTickCount64();
    DrawSetColor(g_Surface, 255, 255, 255, spriteA);
    // 第七十八轮: 分带绘制 —— 每条带先问引擎"看得见吗", 再决定画不画.
    // 纹理没切成带(g_SpriteBandCount == 0)就整张一次性画完(第七十三~七十五轮的老行为).
    if (g_SpriteBandCount > 0) {
        float eye3[3]   = { cam[0], cam[1], cam[2] + g_SpriteEyeLive };
        float rightV[3] = { rx, ry, rz };
        const float worldW = g_SpriteHeight * ((float)g_SpriteTexW / (float)g_SpriteTexH);
        SpriteUpdateOcclusion(eye3, spos, rightV, worldW, g_SpriteHeight);
        for (int bi = 0; bi < g_SpriteBandCount && bi < P2DS_SPRITE_BANDS_MAX; ++bi) {
            if (!g_SpriteBandVis[bi]) continue;
            if (g_SpriteBandTex[bi] <= 0) continue;
            const int yb0 = y0 + (int)((long long)(y1 - y0) * bi / g_SpriteBandCount);
            const int yb1 = y0 + (int)((long long)(y1 - y0) * (bi + 1) / g_SpriteBandCount);
            if (yb1 <= yb0) continue;
            // 第八十轮: 内部缝上下各外扩 1px(最外两条边保持原样, 整幅高度不变),
            // 相邻带重叠 2px, 消掉发丝缝.
            const int yb0d = (yb0 > y0) ? (yb0 - 1) : yb0;
            const int yb1d = (yb1 < y1) ? (yb1 + 1) : yb1;
            // 第百六十二轮: 这条带的不透明度由遮挡算出来 —— 边界那几条带半透明, 台阶变渐变.
            DrawSetColor(g_Surface, 255, 255, 255, static_cast<unsigned char>((int)g_SpriteBandAlpha[bi] * (int)spriteA / 255));
            DrawSetTexture(g_Surface, g_SpriteBandTex[bi]);
            DrawTexturedRect(g_Surface, x0, yb0d, x1, yb1d);
        }
        DrawSetColor(g_Surface, 255, 255, 255, 255);
        return;
    }
    DrawSetTexture(g_Surface, g_SpriteTex);
    DrawTexturedRect(g_Surface, x0, y0, x1, y1);
}

void DrawWorldSprites() {
    static LONGLONG s_Freq = 0;
    if (s_Freq == 0) {
        LARGE_INTEGER fq;
        if (QueryPerformanceFrequency(&fq)) s_Freq = fq.QuadPart;
        if (s_Freq == 0) s_Freq = 1;
    }
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    g_SpriteEngHoldIdx = 0;
    DrawWorldSpritesInner();
    QueryPerformanceCounter(&t1);
    s_PerfAccMs += (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)s_Freq;
    ++s_PerfSamples;
    ++g_SpritePerfFrames;
    ++g_SpriteDrawTotal;
    if (s_PerfSamples >= 60) {
        g_SpritePerfMs = s_PerfAccMs / (double)s_PerfSamples;
        s_PerfAccMs = 0.0;
        s_PerfSamples = 0;
        const DWORD nowTick = GetTickCount();
        if (g_SpriteDrawHzTick != 0) {
            const DWORD span = nowTick - g_SpriteDrawHzTick;
            g_SpriteDrawHz = (span > 0) ? (int)(60000u / span) : 0;
        }
        g_SpriteDrawHzTick = nowTick;
    }
}

// ============================================================================
// 第百五十五轮(2026-11-30, 玩家 m03406 "屏幕UI模式"): 精灵的第三种画法 —— 当屏幕 UI.
//
// 它跟世界精灵共用同一张纹理和同一条开关线(settings.cfg 的 p2ds_sprite, 2 = 本模式),
// 但完全不碰相机: 不求眼睛高度、不做 world->screen 投影、不做遮挡射线, 也不看 g_InLevel.
// 所以主菜单里也画得出来. 尺寸按屏幕高度的 1/3 算, 保持纹理宽高比; 首次出现在右上角,
// 用左键可以拖(坐标不落盘). 画在 UiFrameTick 的最后一行 —— 压在所有自绘面板上面(玩家选的层级).
// ============================================================================
bool SpriteUiGetRect(int* out) {
    if (!out) return false;
    if (!g_SpriteOn || !g_SpriteUiMode) return false;
    if (g_SpriteUiW <= 0 || g_SpriteUiH <= 0) return false;
    // 第百五十六轮: 命中矩形 = 不透明包围盒在屏幕上的映射. 纹理四周那圈透明边不参与命中,
    // 否则精灵压在面板上时下面的按钮会被它吃掉(照桌宠 pointer-target.js 的 HIT_BOX 思路).
    int bx0 = g_SpriteUiX, by0 = g_SpriteUiY;
    int bx1 = g_SpriteUiX + g_SpriteUiW, by1 = g_SpriteUiY + g_SpriteUiH;
    if (g_SpriteTexW > 0 && g_SpriteTexH > 0 &&
        g_SpriteAlphaX1 > g_SpriteAlphaX0 && g_SpriteAlphaY1 > g_SpriteAlphaY0) {
        bx0 = g_SpriteUiX + (int)((long long)g_SpriteUiW * g_SpriteAlphaX0 / g_SpriteTexW);
        by0 = g_SpriteUiY + (int)((long long)g_SpriteUiH * g_SpriteAlphaY0 / g_SpriteTexH);
        bx1 = g_SpriteUiX + (int)((long long)g_SpriteUiW * g_SpriteAlphaX1 / g_SpriteTexW);
        by1 = g_SpriteUiY + (int)((long long)g_SpriteUiH * g_SpriteAlphaY1 / g_SpriteTexH);
    }
    out[0] = bx0;
    out[1] = by0;
    out[2] = bx1;
    out[3] = by1;
    return true;
}

bool SpriteUiCoversPoint(int mx, int my) {
    int r[4] = { 0, 0, 0, 0 };
    if (!SpriteUiGetRect(r)) return false;
    return mx >= r[0] && mx <= r[2] && my >= r[1] && my <= r[3];
}

// 屏幕 UI 精灵的尺寸: 高 = 屏幕的 1/3, 宽按纹理比, 上限屏幕的 3/4(宽高一起缩).
// 画、物理、气泡定位共用这一份, 免得三处各算一套算出不同的矩形.
void SpriteUiSize(int* w, int* h) {
    int hh = g_ScrH / 3;
    if (hh < S(64.0f)) hh = S(64.0f);
    int ww = (int)((long long)hh * g_SpriteTexW / g_SpriteTexH);
    if (ww < S(32.0f)) ww = S(32.0f);
    const int maxW = g_ScrW * 3 / 4;
    if (ww > maxW) {
        ww = maxW;
        hh = (int)((long long)ww * g_SpriteTexH / g_SpriteTexW);
        if (hh < S(32.0f)) hh = S(32.0f);
    }
    *w = ww;
    *h = hh;
}

// 可移动范围: 允许精灵挂到屏幕外, 但每个方向至少留 S(24) 的可点区在屏内(桌宠的
// MIN_REACHABLE_PX = 24, window-fit.js 的 reachInset). 拖出去之后还点得回来, 才不会变成隐形.
void SpriteUiBounds(int w, int h, int* minX, int* maxX, int* minY, int* maxY) {
    const int keep = S(24.0f);
    *minX = -(w - keep);
    *maxX = g_ScrW - keep;
    *minY = -(h - keep);
    *maxY = g_ScrH - keep;
    if (*maxX < *minX) { const int c = (g_ScrW - w) / 2; *minX = c; *maxX = c; }
    if (*maxY < *minY) { const int c = (g_ScrH - h) / 2; *minY = c; *maxY = c; }
}

// Q 弹曲线(照桌宠 shared-core.js 的 squashScale): 前 45% 压到 squash, 后 55% 用
// easeOutBack(c1 = 1.70158) 弹回 1, 上限 1.12 的过冲.
float SpriteUiSquashCurve(float u, float squash) {
    if (u <= 0.0f) return 1.0f;
    if (u >= 1.0f) return 1.0f;
    if (u < 0.45f) {
        const float p = u / 0.45f;
        return 1.0f - (1.0f - squash) * p * p;
    }
    const float p  = (u - 0.45f) / 0.55f;
    const float c1 = 1.70158f;
    const float c3 = c1 + 1.0f;
    const float q  = p - 1.0f;
    const float f  = 1.0f + c3 * q * q * q + c1 * q * q;
    const float v  = squash + (1.0f - squash) * (f > 0.0f ? f : 0.0f);
    return (v > 1.12f) ? 1.12f : v;
}

void SpriteUiStartSquash(float depth) {
    if (depth < 0.35f) depth = 0.35f;
    if (depth > 0.95f) depth = 0.95f;
    g_SpriteUiSquash      = true;
    g_SpriteUiSquashStart = GetTickCount64();
    g_SpriteUiSquashDepth = depth;
}

// 这一帧该用的竖直缩放; 曲线走完顺手清标记(220 ms, 与桌宠 SQ_DURATION_MS 同值).
float SpriteUiSquashScaleNow() {
    if (!g_SpriteUiSquash) return 1.0f;
    const ULONGLONG span = GetTickCount64() - g_SpriteUiSquashStart;
    if (span >= 220u) {
        g_SpriteUiSquash = false;
        return 1.0f;
    }
    return SpriteUiSquashCurve((float)span / 220.0f, g_SpriteUiSquashDepth);
}

// 落地冲击速度 -> 压扁深度: 300 px/s 以下不压, 1500 px/s 压到 0.55(桌宠 landingSquash).
float SpriteUiLandingDepth(float impact) {
    const float soft = (float)S(300.0f);
    const float hard = (float)S(1500.0f);
    float t = (fabsf(impact) - soft) / (hard - soft);
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    return 1.0f - t * (1.0f - 0.55f);
}

void DrawSpriteUiLayer() {
    if (!g_SpriteOn || !g_SpriteUiMode) return;
    if (g_ScrW <= 0 || g_ScrH <= 0) return;
    if (!DrawSetColor || !DrawSetTexture || !DrawTexturedRect) return;
    if (!SpriteEnsureTexture()) return;              // 纹理没准备好就先不画(下一帧再试)
    if (g_SpriteTexW <= 0 || g_SpriteTexH <= 0) return;

    int w = 0, h = 0;
    SpriteUiSize(&w, &h);
    if (!g_SpriteUiPosSet) {                         // 没拖过: 右上角, 离屏幕边 S(24)
        g_SpriteUiX = g_ScrW - w - S(24.0f);
        g_SpriteUiY = S(24.0f);
    }
    int minX = 0, maxX = 0, minY = 0, maxY = 0;
    SpriteUiBounds(w, h, &minX, &maxX, &minY, &maxY);
    if (g_SpriteUiX < minX) g_SpriteUiX = minX;
    if (g_SpriteUiY < minY) g_SpriteUiY = minY;
    if (g_SpriteUiX > maxX) g_SpriteUiX = maxX;
    if (g_SpriteUiY > maxY) g_SpriteUiY = maxY;
    g_SpriteUiW = w;
    g_SpriteUiH = h;

    // Q 弹: 只压高度, 底边钉住不动(桌宠 transformOrigin = bottom 的等价做法).
    const float sc = SpriteUiSquashScaleNow();
    const int x0 = g_SpriteUiX;
    const int x1 = x0 + w;
    const int y1 = g_SpriteUiY + h;
    int y0 = y1 - (int)((float)h * sc + 0.5f);
    if (y0 > y1 - 1) y0 = y1 - 1;
    // 玩家 m03840: 屏幕 UI 模式**不吃**不透明度 —— 半透明时相邻带的接缝会显出一条条分割线(逐带贴图, 内部缝各外扩 1px),
    // 所以这一档固定不透明, 只有世界里的立牌才有 80% 与渐变.
    DrawSetColor(g_Surface, 255, 255, 255, 255);
    // 分带模式下 g_SpriteTex 是 -1(每带一个 id), 所以照世界路径那样逐带贴, 内部缝各外扩 1px.
    if (g_SpriteBandCount > 0) {
        for (int bi = 0; bi < g_SpriteBandCount && bi < P2DS_SPRITE_BANDS_MAX; ++bi) {
            if (g_SpriteBandTex[bi] <= 0) continue;
            const int yb0 = y0 + (int)((long long)(y1 - y0) * bi / g_SpriteBandCount);
            const int yb1 = y0 + (int)((long long)(y1 - y0) * (bi + 1) / g_SpriteBandCount);
            if (yb1 <= yb0) continue;
            const int yb0d = (yb0 > y0) ? (yb0 - 1) : yb0;
            const int yb1d = (yb1 < y1) ? (yb1 + 1) : yb1;
            DrawSetTexture(g_Surface, g_SpriteBandTex[bi]);
            DrawTexturedRect(g_Surface, x0, yb0d, x1, yb1d);
        }
        return;
    }
    if (g_SpriteTex > 0) {
        DrawSetTexture(g_Surface, g_SpriteTex);
        DrawTexturedRect(g_Surface, x0, y0, x1, y1);
    }
}

// ============================================================================
// 第百五十六轮(2026-11-30, 玩家 m03595 看完桌宠 dsh-pet 0.4.9 之后): 屏幕 UI 精灵的手感.
// 公式全部照桌宠抄, 出处见 docs\待办与搁置.md §2.50:
//   弹簧跟手 = shared-core.js:2976 springStep, K = 200, C = 30, dt 封顶 1/30(motion.js:66);
//   甩抛     = shared-core.js:2855 throwStepRegion, 重力 1400 / 恢复 0.78 / 地面摩擦 2.5 / 每 8 px 一步、最多 64 步;
//   Q 弹     = shared-core.js:2685 squashScale, 220 ms, 底座固定;
//   松手速度 = shared-core.js:3017 estimateReleaseVelocity 的简化版(最近 150 ms 位移, 死区 500 px/s).
// 位置单位是 S() 之后的逻辑像素, 所以速度用 px/s, 重力与死区也跟着 S() 伸缩.
// ============================================================================
long long s_UiTrailT[8] = {0};
int       s_UiTrailX[8] = {0};
int       s_UiTrailY[8] = {0};
int       s_UiTrailN = 0;
long long s_UiPhysLastUs = 0;
long long s_UiDragLastUs = 0;

void SpriteUiTrailPush(int x, int y) {
    if (s_UiTrailN >= 8) {
        for (int i = 1; i < 8; ++i) {
            s_UiTrailT[i - 1] = s_UiTrailT[i];
            s_UiTrailX[i - 1] = s_UiTrailX[i];
            s_UiTrailY[i - 1] = s_UiTrailY[i];
        }
        --s_UiTrailN;
    }
    s_UiTrailT[s_UiTrailN] = NowQpcUs();
    s_UiTrailX[s_UiTrailN] = x;
    s_UiTrailY[s_UiTrailN] = y;
    ++s_UiTrailN;
}

// 松手速度: 只取最近 150 ms 的样本; 跨度不足 20 ms 或速度不到死区都不抛(原地放下).
bool SpriteUiReleaseVelocity(float* outVx, float* outVy) {
    if (!outVx || !outVy || s_UiTrailN < 2) return false;
    const long long now = s_UiTrailT[s_UiTrailN - 1];
    int first = s_UiTrailN - 1;
    while (first > 0 && now - s_UiTrailT[first - 1] <= 150000) --first;
    const long long span = now - s_UiTrailT[first];
    if (span < 20000) return false;
    const float dt = (float)span / 1000000.0f;
    float vx = (float)(s_UiTrailX[s_UiTrailN - 1] - s_UiTrailX[first]) / dt;
    float vy = (float)(s_UiTrailY[s_UiTrailN - 1] - s_UiTrailY[first]) / dt;
    float speed = sqrtf(vx * vx + vy * vy);
    const float deadZone = (float)S(500.0f);
    if (speed < deadZone) return false;
    const float maxSpeed = (float)S(3600.0f);
    if (speed > maxSpeed) {
        vx = vx / speed * maxSpeed;
        vy = vy / speed * maxSpeed;
    }
    *outVx = vx;
    *outVy = vy;
    return true;
}

// 抛出去之后的每一帧: 重力 + 屏幕四边反弹 + 落地摩擦. 撞地那一下(还没弹起时)按冲击速度压一次.
void SpriteUiPhysicsTick() {
    if (!g_SpriteUiFlying) {
        s_UiPhysLastUs = 0;
        return;
    }
    if (!g_SpriteOn || !g_SpriteUiMode || g_ScrW <= 0 || g_ScrH <= 0 ||
        g_SpriteTexW <= 0 || g_SpriteTexH <= 0) {
        g_SpriteUiFlying = false;
        s_UiPhysLastUs = 0;
        return;
    }
    const long long now = NowQpcUs();
    float dt = (s_UiPhysLastUs > 0) ? (float)(now - s_UiPhysLastUs) / 1000000.0f : (1.0f / 60.0f);
    s_UiPhysLastUs = now;
    if (dt < 0.001f) dt = 0.001f;
    if (dt > 0.05f) dt = 0.05f;                      // 桌宠 MAX_STEP_DT = 0.05

    int w = 0, h = 0;
    SpriteUiSize(&w, &h);
    // 落地范围与拖动范围故意不同: 拖动允许挂出屏幕(留 24 px 能抓回来),
    // 但抛出去之后必须弹回完整可见的范围, 否则甩一下就掉到屏幕底下不回来了.
    const int minX = 0;
    const int minY = 0;
    const int maxX = (g_ScrW > w) ? (g_ScrW - w) : 0;
    const int maxY = (g_ScrH > h) ? (g_ScrH - h) : 0;

    float x = (float)g_SpriteUiX;
    float y = (float)g_SpriteUiY;
    const bool wasAirborne = (y < (float)maxY - 1.0f);
    const float speed = sqrtf(g_SpriteUiVelX * g_SpriteUiVelX + g_SpriteUiVelY * g_SpriteUiVelY);
    int stepPx = S(8.0f);                             // 桌宠 SUBSTEP_PX = 8
    if (stepPx < 1) stepPx = 1;
    int steps = 1 + (int)(speed * dt / (float)stepPx);
    if (steps > 64) steps = 64;                       // 桌宠 SUBSTEP_MAX = 64
    if (steps < 1) steps = 1;
    const float sub = dt / (float)steps;
    const float gravity = (float)S(1400.0f);
    const float restitution = 0.78f;
    const float friction = 2.5f;
    bool grounded = false;
    bool landed   = false;
    for (int i = 0; i < steps; ++i) {
        g_SpriteUiVelY += gravity * sub;
        x += g_SpriteUiVelX * sub;
        y += g_SpriteUiVelY * sub;
        if (x < (float)minX) {
            x = (float)minX;
            if (g_SpriteUiVelX < 0.0f) g_SpriteUiVelX = -g_SpriteUiVelX * restitution;
        } else if (x > (float)maxX) {
            x = (float)maxX;
            if (g_SpriteUiVelX > 0.0f) g_SpriteUiVelX = -g_SpriteUiVelX * restitution;
        }
        if (y < (float)minY) {
            y = (float)minY;
            if (g_SpriteUiVelY < 0.0f) g_SpriteUiVelY = -g_SpriteUiVelY * restitution;
        } else if (y > (float)maxY) {
            y = (float)maxY;
            grounded = true;
            if (g_SpriteUiVelY > 0.0f) {
                const float impact = g_SpriteUiVelY;
                if (impact > (float)S(300.0f)) {
                    // 一次抛掷只压一次: 第一下触地(不管落在哪个子步)才是"落地".
                    if (wasAirborne && !landed) {
                        SpriteUiStartSquash(SpriteUiLandingDepth(impact));
                        landed = true;
                    }
                    g_SpriteUiVelY = -impact * restitution;
                } else {
                    g_SpriteUiVelY = 0.0f;
                }
            }
            const float damp = 1.0f - friction * sub;
            g_SpriteUiVelX *= (damp > 0.0f) ? damp : 0.0f;
        }
    }
    if (grounded && fabsf(g_SpriteUiVelY) < (float)S(20.0f) && fabsf(g_SpriteUiVelX) < (float)S(20.0f)) {
        g_SpriteUiVelX = 0.0f;
        g_SpriteUiVelY = 0.0f;
        g_SpriteUiFlying = false;
        s_UiPhysLastUs = 0;
    }
    g_SpriteUiX = (int)((x >= 0.0f) ? (x + 0.5f) : (x - 0.5f));
    g_SpriteUiY = (int)((y >= 0.0f) ? (y + 0.5f) : (y - 0.5f));
}

// 拖动: 落在它上面的点击早被我们自己的窗口过程吞掉, 所以这里只看 GetAsyncKeyState 的左键
// 边沿, 并用 UiFrameTick 每帧刷新的 g_MouseX/g_MouseY. 位置不再硬贴指针, 而是过阻尼弹簧追
// 目标(松手时那股速度正好变成甩出去的初速度); 没超过 5 px 就松开算点击, 只弹一下.
void SpriteUiDragPoll() {
    static bool sHeld = false;
    const bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    if (!down) {
        if (sHeld) {
            if (g_SpriteUiPress && g_SpriteUiPressMoved && g_SpriteUiDragging) {
                float vx = 0.0f, vy = 0.0f;
                if (SpriteUiReleaseVelocity(&vx, &vy)) {
                    g_SpriteUiVelX = vx;
                    g_SpriteUiVelY = vy;
                    g_SpriteUiFlying = true;
                    s_UiPhysLastUs = 0;
                }
            } else if (g_SpriteUiPress && !g_SpriteUiPressMoved) {
                SpriteUiStartSquash(0.55f);          // 点击 = 只弹一下(玩家 m03743 选的语义)
            }
        }
        sHeld = false;
        s_UiDragLastUs = 0;
        g_SpriteUiPress = false;
        g_SpriteUiPressMoved = false;
        g_SpriteUiDragging = false;
        s_UiTrailN = 0;
        return;
    }
    if (!g_SpriteOn || !g_SpriteUiMode) {
        sHeld = false;
        s_UiDragLastUs = 0;
        g_SpriteUiPress = false;
        g_SpriteUiPressMoved = false;
        g_SpriteUiDragging = false;
        s_UiTrailN = 0;
        return;
    }
    if (!sHeld) {
        if (g_SpriteUiW <= 0 || g_SpriteUiH <= 0) return;        // 这一帧还没画出来
        if (s_GameWindow && GetForegroundWindow() != s_GameWindow) return;
        if (!SpriteUiCoversPoint(g_MouseX, g_MouseY)) return;
        sHeld = true;
        s_UiDragLastUs = 0;
        g_SpriteUiPress = true;
        g_SpriteUiPressMoved = false;
        g_SpriteUiDragging = false;
        g_SpriteUiPressX = g_MouseX;
        g_SpriteUiPressY = g_MouseY;
        g_SpriteUiDragOffX = g_MouseX - g_SpriteUiX;
        g_SpriteUiDragOffY = g_MouseY - g_SpriteUiY;
        g_SpriteUiPosSet = true;
        // 空中抓住: 就地停住(速度一起清掉, 否则松手会接着刚才那股劲飞出去).
        g_SpriteUiFlying = false;
        g_SpriteUiVelX = 0.0f;
        g_SpriteUiVelY = 0.0f;
        s_UiTrailN = 0;
        SpriteUiTrailPush(g_SpriteUiX, g_SpriteUiY);
        return;
    }
    if (g_SpriteUiPress && !g_SpriteUiPressMoved) {
        const int dx = g_MouseX - g_SpriteUiPressX;
        const int dy = g_MouseY - g_SpriteUiPressY;
        const int th = S(5.0f);                          // 桌宠 DRAG_THRESHOLD = 5
        if (dx * dx + dy * dy >= th * th) {
            g_SpriteUiPressMoved = true;
            g_SpriteUiDragging = true;
        }
    }
    if (g_SpriteUiDragging) {
        const long long now = NowQpcUs();
        float dt = (s_UiDragLastUs > 0) ? (float)(now - s_UiDragLastUs) / 1000000.0f : (1.0f / 60.0f);
        s_UiDragLastUs = now;
        if (dt < 0.001f) dt = 0.001f;
        if (dt > (1.0f / 30.0f)) dt = (1.0f / 30.0f);    // 桌宠的 dt 上限
        const float tx = (float)(g_MouseX - g_SpriteUiDragOffX);
        const float ty = (float)(g_MouseY - g_SpriteUiDragOffY);
        float x = (float)g_SpriteUiX;
        float y = (float)g_SpriteUiY;
        const float kSpring = 200.0f;                    // SPRING_K
        const float cSpring = 30.0f;                     // SPRING_C
        g_SpriteUiVelX = g_SpriteUiVelX + ((tx - x) * kSpring - g_SpriteUiVelX * cSpring) * dt;
        g_SpriteUiVelY = g_SpriteUiVelY + ((ty - y) * kSpring - g_SpriteUiVelY * cSpring) * dt;
        x += g_SpriteUiVelX * dt;
        y += g_SpriteUiVelY * dt;
        int w = 0, h = 0;
        SpriteUiSize(&w, &h);
        int minX = 0, maxX = 0, minY = 0, maxY = 0;
        SpriteUiBounds(w, h, &minX, &maxX, &minY, &maxY);
        if (x < (float)minX) { x = (float)minX; if (g_SpriteUiVelX < 0.0f) g_SpriteUiVelX = 0.0f; }
        if (y < (float)minY) { y = (float)minY; if (g_SpriteUiVelY < 0.0f) g_SpriteUiVelY = 0.0f; }
        if (x > (float)maxX) { x = (float)maxX; if (g_SpriteUiVelX > 0.0f) g_SpriteUiVelX = 0.0f; }
        if (y > (float)maxY) { y = (float)maxY; if (g_SpriteUiVelY > 0.0f) g_SpriteUiVelY = 0.0f; }
        g_SpriteUiX = (int)(x + 0.5f);
        g_SpriteUiY = (int)(y + 0.5f);
    }
    SpriteUiTrailPush(g_SpriteUiX, g_SpriteUiY);
}

// ============================================================================
// 第百五十六轮: 说话气泡(p2ds_sprite say). 调用点 = CmdSprite 里的特例,
// 因为文本要原样取回(ArgS), 不能按空格拆成 8 个参数.
// ============================================================================
void SpriteSaySet(const char* text) {
    g_SpriteSayText[0] = 0;
    g_SpriteSayHideAt = 0;
    if (!text) return;
    while (*text == ' ' || *text == '\t') ++text;
    if (!*text) return;
    int sec = 6;
    // 可选前导秒数: 纯数字 + 空白 + 还有正文, 才算秒数; 否则整段当正文.
    {
        const char* p = text;
        int digits = 0;
        int val = 0;
        while (*p >= '0' && *p <= '9' && digits < 3) {
            val = val * 10 + (*p - '0');
            ++p;
            ++digits;
        }
        if (digits > 0 && (*p == ' ' || *p == '\t')) {
            const char* q = p;
            while (*q == ' ' || *q == '\t') ++q;
            if (*q) {
                sec = val;
                text = q;
            }
        }
    }
    if (sec < 1) sec = 1;
    if (sec > 60) sec = 60;
    snprintf(g_SpriteSayText, sizeof(g_SpriteSayText), "%s", text);
    g_SpriteSayHideAt = GetTickCount64() + (unsigned long long)sec * 1000ull;
    ConsoleMsg("P2DS: sprite: say %ds: %s\n", sec, g_SpriteSayText);
}

void DrawSpriteSayBubble() {
    if (!g_SpriteSayText[0]) return;
    if (!g_SpriteOn) return;
    if (g_ScrW <= 0 || g_ScrH <= 0 || !g_Surface || !g_Font) return;
    if (GetTickCount64() >= g_SpriteSayHideAt) {
        g_SpriteSayText[0] = 0;
        return;
    }
    // 锚点: 屏幕 UI 模式用自己的矩形; 世界模式用世界精灵上一帧画出来的矩形(300 ms 内有效).
    int ax0 = 0, ay0 = 0, ax1 = 0, ay1 = 0;
    if (g_SpriteUiMode) {
        if (g_SpriteUiW <= 0 || g_SpriteUiH <= 0) return;
        ax0 = g_SpriteUiX;
        ay0 = g_SpriteUiY;
        ax1 = ax0 + g_SpriteUiW;
        ay1 = ay0 + g_SpriteUiH;
    } else {
        if (g_SpriteWorldRectTick == 0 || GetTickCount64() - g_SpriteWorldRectTick > 300ull) return;
        ax0 = g_SpriteWorldX0;
        ay0 = g_SpriteWorldY0;
        ax1 = g_SpriteWorldX1;
        ay1 = g_SpriteWorldY1;
        if (ax1 <= ax0 || ay1 <= ay0) return;
    }

    const int lineTall = (GetFontTall && UiFont()) ? GetFontTall(g_Surface, UiFont()) : S(16.0f);
    if (lineTall <= 0) return;
    const int pad = S(10.0f);
    const int gap = S(4.0f);
    int maxTextW = g_ScrW * 2 / 5;
    if (maxTextW > S(460.0f)) maxTextW = S(460.0f);
    if (maxTextW < S(160.0f)) maxTextW = S(160.0f);

    // 折行: 逐字符量宽, 最多 8 行(超出的直接截掉, 气泡不是文档).
    // 结果按 (文本哈希, 行高, 最大宽) 缓存 —— CharWRealF 每次都要问引擎 kern pair, 每帧重算
    // 等于拿 60 Hz 去量同一段文字(聊天卡片第一百零七轮踩过同一个坑).
    static unsigned s_CacheHash = 0;
    static int s_CacheTall = 0;
    static int s_CacheMaxW = 0;
    static int s_LineStart[8] = {0};
    static int s_LineLen[8] = {0};
    static int s_LineW[8] = {0};
    static int s_Lines = 0;
    unsigned hash = 2166136261u;
    for (const char* q = g_SpriteSayText; *q; ++q) {
        hash ^= (unsigned)(unsigned char)*q;
        hash *= 16777619u;
    }
    if (hash != s_CacheHash || lineTall != s_CacheTall || maxTextW != s_CacheMaxW) {
        s_CacheHash = hash;
        s_CacheTall = lineTall;
        s_CacheMaxW = maxTextW;
        s_Lines = 0;
        const char* p = g_SpriteSayText;
        while (*p && s_Lines < 8) {
            const char* start = p;
            float used = 0.0f;
            while (*p) {
                float cw = CharWRealF(g_SpriteSayText, p);
                if (cw <= 0.0f) cw = (float)CharW(p, lineTall);
                const int adv = Utf8CharBytes((unsigned char)*p);
                if (adv <= 0) break;
                if (used + cw > (float)maxTextW) break;
                used += cw;
                p += adv;
            }
            if (p == start) break;
            s_LineStart[s_Lines] = (int)(start - g_SpriteSayText);
            s_LineLen[s_Lines] = (int)(p - start);
            s_LineW[s_Lines] = (int)(used + 0.5f);
            ++s_Lines;
        }
    }
    const int lines = s_Lines;
    if (lines <= 0) return;

    int textW = 0;
    for (int i = 0; i < lines; ++i) {
        if (s_LineW[i] > textW) textW = s_LineW[i];
    }
    const int boxW = textW + pad * 2;
    const int boxH = lines * lineTall + (lines - 1) * gap + pad * 2;
    const int cx = (ax0 + ax1) / 2;
    int bx = cx - boxW / 2;
    if (bx < S(6.0f)) bx = S(6.0f);
    if (bx + boxW > g_ScrW - S(6.0f)) bx = g_ScrW - S(6.0f) - boxW;
    int by = ay0 - boxH - S(10.0f);
    bool below = false;
    if (by < S(6.0f)) {
        by = ay1 + S(10.0f);
        below = true;
    }
    if (by + boxH > g_ScrH - S(6.0f)) by = g_ScrH - S(6.0f) - boxH;
    if (by < 0) by = 0;

    const Color face = UiRgb(16, 20, 36, 235);
    DrawRect(bx + S(3.0f), by + S(3.0f), bx + boxW + S(3.0f), by + boxH + S(3.0f), UiRgb(0, 0, 0, 70));
    DrawRect(bx, by, bx + boxW, by + boxH, face);
    // 尾巴: 一小段逐行加宽的实心三角, 指向精灵; 先画尾巴再压边框, 边框就不会被它截断.
    const int tailH = S(7.0f);
    const int tailW = S(7.0f);
    for (int i = 0; i < tailH; ++i) {
        const int half = (tailW * (tailH - i)) / (tailH > 0 ? tailH : 1);
        if (!below) DrawRect(cx - half, by + boxH + i, cx + half + 1, by + boxH + i + 1, face);
        else DrawRect(cx - half, by - i - 1, cx + half + 1, by - i, face);
    }
    DrawRect(bx, by, bx + boxW, by + S(1.0f), UiWithAlpha(g_Pal.accent, 220));
    DrawRect(bx, by + boxH - S(1.0f), bx + boxW, by + boxH, UiWithAlpha(g_Pal.accent, 220));
    DrawRect(bx, by, bx + S(1.0f), by + boxH, UiWithAlpha(g_Pal.accent, 220));
    DrawRect(bx + boxW - S(1.0f), by, bx + boxW, by + boxH, UiWithAlpha(g_Pal.accent, 220));

    int ty = by + pad;
    for (int i = 0; i < lines; ++i) {
        char buf[256];
        int n = s_LineLen[i];
        if (n > (int)sizeof(buf) - 1) n = (int)sizeof(buf) - 1;
        memcpy(buf, g_SpriteSayText + s_LineStart[i], (size_t)n);
        buf[n] = 0;
        DrawText(bx + pad, ty, Color{255, 255, 255, 255}, buf);
        ty += lineTall + gap;
    }
}

// 把精灵放到"玩家正前方 dist 单位"(水平方向, 脚下高度不变)
bool SpritePlaceInFront(float dist) {
    float cam[3]   = { 0.0f, 0.0f, 0.0f };
    float camAng[2] = { 0.0f, 0.0f };
    if (!SpriteSampleCamera(cam, camAng)) {   // 第八十二轮: 一次 GetLocalView + 30 Hz 缓存
        ConsoleMsg("P2DS: sprite: cannot read your position (main menu?)\n");
        return false;
    }
    const float yaw = camAng[1];
    const float kDeg = 0.0174532925199433f;
    const float yr   = yaw * kDeg;
    g_SpritePos[0] = cam[0] + cosf(yr) * dist;
    g_SpritePos[1] = cam[1] + sinf(yr) * dist;
    g_SpritePos[2] = cam[2];
    g_SpritePosSet = true;
    return true;
}

// ---- p2ds_precache(第七十九轮, 玩家 m08513 点名要的通用工具) ----------------------------
// 用途: 做实体/贴图前先确认"这个名字引擎认不认", 少走一遍黑盒弯路. 报三样东西 —— 引擎返回的
// 索引(>=0 = 接受), 以及调用前后的 IsModelPrecached. 名字原来叫 p2ds_precache_model,
// 2026-11-29 改成 p2ds_precache: 它不挑模型, 材质(vmt/vtf)也吃, "model" 反而是误导.
int EnginePrecacheModel(const char* name) {
    if (!g_EngineServer || !name || !name[0]) return -1;
    if (!g_EnginePrecacheFn) {
        g_EnginePrecacheFn = VMT<FnEnginePrecacheModel>(g_EngineServer, IDX_ENGINESERVER_PRECACHEMODEL);
    }
    if (!g_EnginePrecacheFn) return -1;
    __try {
        return g_EnginePrecacheFn(g_EngineServer, name, false);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

bool EngineIsModelPrecached(const char* name) {
    if (!g_EngineServer || !name || !name[0]) return false;
    if (!g_EngineIsModelPrecachedFn) {
        g_EngineIsModelPrecachedFn = VMT<FnEngineIsModelPrecached>(g_EngineServer, IDX_ENGINESERVER_ISMODELPRECACHED);
    }
    if (!g_EngineIsModelPrecachedFn) return false;
    __try {
        return g_EngineIsModelPrecachedFn(g_EngineServer, name);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// 注意: 引擎真正的预缓存表在关卡加载那一刻就定死了, 这里只是让它在表里登记一条, 对已经载入的
// 关卡不一定立刻生效; 索引 >= 0 表示引擎接受了这个名字(路径与格式没问题).
void CmdPrecache(const CCommand& args) {
    if (args.ArgC() < 2) {
        ConsoleMsg("P2DS: precache: usage: p2ds_precache <model-or-material> [more...]\n");
        ConsoleMsg("P2DS: precache:   e.g. p2ds_precache materials/bag.vmt models/props/crate01.mdl\n");
        ConsoleMsg("P2DS: precache:   prints the index the engine returned (>=0 = accepted) + IsModelPrecached\n");
        return;
    }
    if (!g_EngineServer) {
        ConsoleMsg("P2DS: precache: IVEngineServer not available, nothing to do\n");
        return;
    }
    if (!g_EnginePrecacheFn) {
        g_EnginePrecacheFn = VMT<FnEnginePrecacheModel>(g_EngineServer, IDX_ENGINESERVER_PRECACHEMODEL);
    }
    if (!g_EnginePrecacheFn) {
        ConsoleMsg("P2DS: precache: cannot reach IVEngineServer::PrecacheModel, nothing to do\n");
        return;
    }
    for (int i = 1; i < args.ArgC(); ++i) {
        const char* name = args.Arg(i);
        if (!name || !name[0]) continue;
        const bool before = EngineIsModelPrecached(name);
        const int  idx    = EnginePrecacheModel(name);
        const bool after  = EngineIsModelPrecached(name);
        ConsoleMsg("P2DS: precache: \"%s\" -> index %d, IsModelPrecached %d -> %d\n",
                   name, idx, before ? 1 : 0, after ? 1 : 0);
    }
}

// ---- 控制台自动补全(第百三十七轮第二批, 玩家 m00765 要求建议栏显示当前值) -------------------
// 引擎会把"玩家已经打了一半的整行"传进来, 我们回两行完整命令行: 当前值在前, 另一档在后,
// 所以建议栏里直接看得见现在是 0 还是 1(p2ds_asr 那种 cvar 天生带值, 命令没有"值", 只能这么给).
// 已经在打子命令(tex / mat / layer / status ...)时返回 0, 把补全让回引擎, 不抢输入.
int SpriteCommandCompletion(const char* partial, char commands[COMMAND_COMPLETION_MAXITEMS][COMMAND_COMPLETION_ITEM_LENGTH]) {
    const char* p = partial ? partial : "";
    const char* sp = strchr(p, ' ');
    if (sp) {
        while (*sp == ' ') ++sp;
        if (*sp && *sp != '0' && *sp != '1' && *sp != '2') return 0;
    }
    const int cur = !g_SpriteOn ? 0 : (g_SpriteUiMode ? 2 : 1);
    snprintf(commands[0], COMMAND_COMPLETION_ITEM_LENGTH, "p2ds_sprite %d", cur);
    snprintf(commands[1], COMMAND_COMPLETION_ITEM_LENGTH, "p2ds_sprite %d", (cur + 1) % 3);
    return 2;
}

// ---- 贴图短名(第百三十六轮, 玩家 m00624 "之后肯定要加入很多贴图") -------------------------
// 短名只在两个目录里找: <game>\<dlc>\materials\p2ds\<name>.vmt(以后新加的贴图都放这儿),
// 其次是 materials\<name>.vmt(现在的 bag.vmt 就在这儿). 带路径或带 .vmt 的参数按原样用,
// 与 p2ds_sprite mat 完全一致. 不落盘: 每次启动回到默认材质(玩家 m00624 选的).
bool SpriteResolveTexName(const char* name, char* out, size_t cap, bool* asPath) {
    out[0] = 0;
    if (asPath) *asPath = false;
    if (!name || !name[0]) return false;
    if (strchr(name, '/') || strchr(name, '\\') || NameContains(name, ".vmt")) {
        if (asPath) *asPath = true;
        snprintf(out, cap, "%s", name);
        return true;
    }
    char rel[P2DS_SPRITE_MAT_MAX * 2];
    char full[MAX_PATH];
    snprintf(rel, sizeof(rel), "materials/p2ds/%s.vmt", name);
    if (SpriteFindFile(rel, full, sizeof(full))) { snprintf(out, cap, "%s", rel); return true; }
    snprintf(rel, sizeof(rel), "materials/%s.vmt", name);
    if (SpriteFindFile(rel, full, sizeof(full))) { snprintf(out, cap, "%s", rel); return true; }
    snprintf(out, cap, "%s", rel);      // 两个都没有: 回退到根目录那条, 让装载器打日志
    return false;
}

// 列出插件目录与 portal2_dlc3 下的 materials\p2ds\*.vmt 与 materials\*.vmt.
// 第百七十六轮(玩家 m04260): 插件自己的 p2ds_content\materials\ 排第一(和 SpriteFindFile 的查找顺序一致), dlc3 第二.
void SpriteListTexNames() {
    char root[MAX_PATH] = {0};
    SpriteGameRoot(root, sizeof(root));
    ConsoleMsg("P2DS: sprite: textures on disk (short name -> file):\n");
    int shown = 0;
    char bases[2][MAX_PATH];
    int nb = 0;
    if (g_ContentDir[0]) snprintf(bases[nb++], MAX_PATH, "%s\\materials\\", g_ContentDir);
    if (root[0]) snprintf(bases[nb++], MAX_PATH, "%sportal2_dlc3\\materials\\", root);
    const char* sub[2] = {"p2ds\\", ""};
    for (int b = 0; b < nb; ++b) {
        for (int d = 0; d < 2; ++d) {
            char pat[MAX_PATH];
            snprintf(pat, sizeof(pat), "%s%s*.vmt", bases[b], sub[d]);
            WIN32_FIND_DATAA fd;
            HANDLE h = FindFirstFileA(pat, &fd);
            if (h == INVALID_HANDLE_VALUE) continue;
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                char nm[128];
                snprintf(nm, sizeof(nm), "%s", fd.cFileName);
                char* dot = strrchr(nm, '.');
                if (dot) *dot = 0;
                ConsoleMsg("P2DS: sprite:   %-20s %s%s%s\n", nm, bases[b], sub[d], fd.cFileName);
                if (++shown >= 40) {
                    ConsoleMsg("P2DS: sprite:   ... (stopped at 40)\n");
                    FindClose(h);
                    return;
                }
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
    }
    if (shown == 0) {
        ConsoleMsg("P2DS: sprite:   (none yet) - put <name>.vmt + <name>.vtf under p2ds_content\\materials\\p2ds\\ (checked first) or portal2_dlc3\\materials\\p2ds\\\n");
    }
}

// 第九十七轮(玩家 m01079 "把所有相关的指令分开"): 命令体只留一份, 由这个函数统一分派.
// p2ds_sprite <sub> <a> <b> <c>  与  p2ds_sprite_<sub> <a> <b> <c>  都进这里 —— 两种写法行为完全一致.
// nv = 子命令后面的参数个数, A0/A1/A2 = 前三个参数(越界是 nullptr, 和 CCommand::Arg 的语义一样).
// 第百六十二轮(玩家 m02613 "精灵的遮挡能不能改成引擎内部渲染"): 这一步之前的只读探针.
// 目标 = 在动手 hook 世界渲染之前, 先确认这个 build 到底给了什么:
//   ① materialsystem.dll 里有哪些接口版本串(不同 build 号不同, 不能写死);
//   ② 用现成的 GetInterface 能不能真的拿到 IMaterialSystem;
//   ③ engine / client 里有没有渲染视图的接口串(下一步要挂"3D 之后、半透明之前"那一拍).
// **只读**: 不调用任何虚函数、不 hook、不建纹理 —— 打错了最多是数字不对, 不会崩.
void SpriteProbe3D() {
    ConsoleMsg("P2DS: sprite: probe3d = read only (nothing installed, no engine methods called)\n");
    static const char* kModules[3]  = { "materialsystem.dll", "engine.dll", "client.dll" };
    static const char* kPrefixes[2] = { "VMaterialSystem", "VRenderView" };
    for (int m = 0; m < 3; ++m) {
        HMODULE mod = GetModuleHandleA(kModules[m]);
        if (!mod) { ConsoleMsg("  %s: NOT loaded\n", kModules[m]); continue; }
        const unsigned char* base = reinterpret_cast<const unsigned char*>(mod);
        const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) { ConsoleMsg("  %s: bad DOS header\n", kModules[m]); continue; }
        const IMAGE_NT_HEADERS* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) { ConsoleMsg("  %s: bad NT header\n", kModules[m]); continue; }
        const unsigned long imgSize = nt->OptionalHeader.SizeOfImage;
        ConsoleMsg("  %s: base=%p size=%lu\n", kModules[m], reinterpret_cast<const void*>(base), imgSize);
        int found = 0;
        unsigned long off = 0;
        while (off + 32 < imgSize && found < 12) {
            const unsigned char* at = base + off;
            MEMORY_BASIC_INFORMATION mbi;
            if (!VirtualQuery(at, &mbi, sizeof(mbi))) break;
            const unsigned long regionLeft =
                static_cast<unsigned long>(reinterpret_cast<const unsigned char*>(mbi.BaseAddress) + mbi.RegionSize - at);
            const unsigned long span = (regionLeft < imgSize - off) ? regionLeft : (imgSize - off);
            const DWORD prot = mbi.Protect;
            const bool readable = (mbi.State == MEM_COMMIT) &&
                (prot & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                         PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
            if (readable && !(prot & PAGE_GUARD)) {
                for (unsigned long i = 0; i + 20 < span; ++i) {
                    const char* pfx = nullptr;
                    for (int k = 0; k < 2; ++k) {
                        const size_t n = strlen(kPrefixes[k]);
                        if (i + n < span && memcmp(at + i, kPrefixes[k], n) == 0) { pfx = kPrefixes[k]; break; }
                    }
                    if (!pfx) continue;
                    char name[64];
                    size_t n = 0;
                    while (n < sizeof(name) - 1 && i + n < span) {
                        const unsigned char c = at[i + n];
                        if (c < 0x20 || c > 0x7E) break;
                        name[n++] = static_cast<char>(c);
                    }
                    name[n] = 0;
                    if (n < 8) continue;
                    void* iface = GetInterface(kModules[m], name);
                    ConsoleMsg("    %s -> %p\n", name, iface);
                    ++found;
                    i += n;                       // 同一个串不要重复报
                    if (found >= 12) break;
                }
            }
            if (span == 0) break;
            off += span;
        }
        if (found == 0) ConsoleMsg("    (no interface string with the prefixes above)\n");
    }
    ConsoleMsg("P2DS: sprite: probe3d done - paste every line above back\n");
}

// ---- 第百六十二轮第四批: 找 IRenderView 的 SceneEnd 槽(第 5 批才在那里画) --------------
// 为什么非要挂在这里: 引擎在 viewrender 的 3D 段结束时深度缓冲还是满的, 到 2D/HUD 段
// (以及我们在 VGUI 的 PaintTraverse 里) 已经被 ClearBuffers(…depth…) 清掉了 ——
// 在我们现在这个绘制点上, 无论用什么接口都做不出"和世界比深度".
// 这一步只做两件事: ① 把 VEngineRenderView0xx 的虚表前 32 项打出来;
// ② 往指定槽位装一个"只计数、不画东西"的 stub, 用调用次数认出 SceneBegin/SceneEnd.
// stub 故意不调原函数: 零参成员函数(call 约定 thiscall)没法通用地转发栈参数,
// 硬转会把栈错开 4 字节. 认槽位这一轮宁可让画面出点问题, 也不冒栈错位的险.
void*      g_SpriteRvIface     = nullptr;
const char* g_SpriteRvVersion  = "";
int        g_SpriteRvSlot      = -1;
long       g_SpriteRvCalls     = 0;
ULONGLONG  g_SpriteRvFirstCall = 0;
ULONGLONG  g_SpriteRvLastCall  = 0;
uintptr_t  g_SpriteRvOrigFn    = 0;
uintptr_t* g_SpriteRvOrigTable = nullptr;
int        g_SpriteRvTableSize = 0;
// 自动扫槽(玩家 m02853 实测 14 号槽在关卡里 calls=0, 猜不出来了): 每 400 ms 换一个槽,
// 谁的计数涨了就说明那是每帧被调的那个. 换槽时会先还原, 所以画面只是间歇性不对.
bool       g_RvAuto      = false;
int        g_RvAutoFrom  = 8;
int        g_RvAutoTo    = 24;
int        g_RvAutoSlot  = -1;
ULONGLONG  g_RvAutoStepAt = 0;

void __fastcall SpriteRvSlotStub(void* self, void* unusedEdx) {
    (void)self; (void)unusedEdx;
    if (g_SpriteRvCalls == 0) g_SpriteRvFirstCall = GetTickCount64();
    g_SpriteRvLastCall = GetTickCount64();
    ++g_SpriteRvCalls;
}

const char* SpritePtrModuleName(uintptr_t fn) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(reinterpret_cast<const void*>(fn), &mbi, sizeof(mbi)) != sizeof(mbi)) return "unmapped";
    static const char* const kMods[4] = { "engine.dll", "materialsystem.dll", "client.dll", nullptr };
    for (int i = 0; kMods[i]; ++i) {
        HMODULE h = GetModuleHandleA(kMods[i]);
        if (h && reinterpret_cast<const unsigned char*>(mbi.AllocationBase) ==
                 reinterpret_cast<const unsigned char*>(h)) return kMods[i];
    }
    return "other";
}

void* SpriteGetRenderView() {
    if (g_SpriteRvIface) return g_SpriteRvIface;
    static const char* const kVers[4] = { "VEngineRenderView014", "VEngineRenderView013",
                                          "VEngineRenderView012", "VEngineRenderView011" };
    static const char* const kMods[2] = { "engine.dll", "client.dll" };
    for (int m = 0; m < 2; ++m) {
        for (int i = 0; i < 4; ++i) {
            void* ptr = GetInterface(kMods[m], kVers[i]);
            if (!ptr) continue;
            g_SpriteRvIface   = ptr;
            g_SpriteRvVersion = kVers[i];
            ConsoleMsg("P2DS: sprite: rvprobe: %s -> %p (from %s)\n", kVers[i], ptr, kMods[m]);
            return ptr;
        }
    }
    ConsoleMsg("P2DS: sprite: rvprobe: no VEngineRenderView0xx handle (tried 014/013/012/011 "
               "in engine.dll and client.dll)\n");
    return nullptr;
}

// 第两百一十八轮(玩家 m08439 退出崩溃): 探针往引擎对象里装的槽位是"手工临时补丁" ——
// 卸载前必须还原, 否则引擎每帧调到的就是本 DLL 已经卸载掉的代码(表现为退出时莫名崩溃).
void SpriteRestoreVmtProbe(const char* reason) {
    g_RvAuto = false;
    g_RvAutoSlot = -1;
    if (g_SpriteRvSlot >= 0 && g_SpriteRvIface && g_SpriteRvOrigTable) {
        *reinterpret_cast<uintptr_t**>(g_SpriteRvIface) = g_SpriteRvOrigTable;
        ConsoleMsg("P2DS: sprite: rvprobe: slot %d restored (%s)\n", g_SpriteRvSlot,
                   reason ? reason : "shutdown");
    }
    g_SpriteRvSlot = -1;
    g_SpriteRvOrigFn = 0;
    g_SpriteRvOrigTable = nullptr;
    g_SpriteRvCalls = 0;
    g_SpriteRvFirstCall = 0;
    g_SpriteRvLastCall = 0;
}

void SpriteRvProbe(const char* arg) {
    void* iface = SpriteGetRenderView();
    if (!iface) return;
    uintptr_t* vt = *reinterpret_cast<uintptr_t**>(iface);
    if (!vt) { ConsoleMsg("P2DS: sprite: rvprobe: interface has a null vtable\n"); return; }
    if (!arg || !arg[0]) {
        ConsoleMsg("P2DS: sprite: rvprobe state: iface=%p vt=%p slot=%d calls=%ld, vtable walk = %d entries\n",
                   iface, reinterpret_cast<void*>(vt), g_SpriteRvSlot, g_SpriteRvCalls, g_SpriteRvTableSize);
        if (g_SpriteRvSlot >= 0) {
            ConsoleMsg("P2DS: sprite:   first call %llu ms ago, last call %llu ms ago (0 = never since install)\n",
                       static_cast<unsigned long long>((g_SpriteRvFirstCall ? GetTickCount64() - g_SpriteRvFirstCall : 0)),
                       static_cast<unsigned long long>((g_SpriteRvLastCall ? GetTickCount64() - g_SpriteRvLastCall : 0)));
        }
        ConsoleMsg("P2DS: sprite: usage: p2ds_sprite rvprobe <list|<slot>|off>>\n");
        return;
    }
    if (_stricmp(arg, "list") == 0) {
        ConsoleMsg("P2DS: sprite: rvprobe vtable (%s, first 32 entries):\n", g_SpriteRvVersion);
        for (int i = 0; i < 32; ++i) {
            if (!IsReadablePtr(reinterpret_cast<const void*>(vt + i))) {
                ConsoleMsg("P2DS: sprite:   [%2d] (unreadable page - table ends here)\n", i);
                break;
            }
            const uintptr_t fn = vt[i];
            if (!fn) { ConsoleMsg("P2DS: sprite:   [%2d] null\n", i); break; }
            ConsoleMsg("P2DS: sprite:   [%2d] %p  %s%s\n", i, reinterpret_cast<void*>(fn), SpritePtrModuleName(fn),
                       IsExecutablePtr(reinterpret_cast<const void*>(fn)) ? "" : "  (not executable)");
        }
        return;
    }
    if (_stricmp(arg, "off") == 0) {
        if (g_SpriteRvSlot < 0 || !g_SpriteRvOrigTable) {
            ConsoleMsg("P2DS: sprite: rvprobe: nothing installed\n");
        }
        SpriteRestoreVmtProbe("off");
        return;
    }
    if (_stricmp(arg, "auto") == 0) {
        g_RvAutoFrom = 8;
        g_RvAutoTo   = 24;
        if (g_RvAutoFrom < 0) g_RvAutoFrom = 0;
        if (g_RvAutoTo > 63) g_RvAutoTo = 63;
        if (g_RvAutoTo < g_RvAutoFrom) g_RvAutoTo = g_RvAutoFrom;
        if (g_SpriteRvSlot >= 0) SpriteRvProbe("off");
        g_RvAuto = true;
        g_RvAutoSlot = -1;
        g_RvAutoStepAt = 0;
        ConsoleMsg("P2DS: sprite: rvprobe auto: sweeping slots %d..%d, 400 ms each; "
                   "the one that gets called is the per-frame hook\n", g_RvAutoFrom, g_RvAutoTo);
        ConsoleMsg("P2DS: sprite:   stay in a level while this runs; the picture may look wrong while "
                   "a slot is patched, it is restored between slots.\n");
        return;
    }
    const int slot = atoi(arg);
    if (slot < 0 || slot > 63) {
        ConsoleMsg("P2DS: sprite: rvprobe: slot must be 0..63 (got %d)\n", slot);
        return;
    }
    if (g_SpriteRvSlot >= 0) SpriteRvProbe("off");
    if (!P2dsVmtPatch(iface, slot, reinterpret_cast<uintptr_t>(&SpriteRvSlotStub),
                      &g_SpriteRvOrigFn, &g_SpriteRvOrigTable, &g_SpriteRvTableSize, "sprite rvprobe")) {
        ConsoleMsg("P2DS: sprite: rvprobe: could not patch slot %d (see the reason above)\n", slot);
        return;
    }
    RegisterVmtTarget(iface);   // 第两百一十八轮: 也进 DllMain(DLL_PROCESS_DETACH) 的统一还原
    g_SpriteRvSlot = slot;
    g_SpriteRvCalls = 0;
    g_SpriteRvFirstCall = 0;
    g_SpriteRvLastCall = 0;
    ConsoleMsg("P2DS: sprite: rvprobe: slot %d now counts calls and does nothing else.\n", slot);
    ConsoleMsg("P2DS: sprite:   play a few seconds, then run p2ds_sprite rvprobe (no argument) and "
               "p2ds_sprite rvprobe off\n");
}


// 每帧(客户端帧)推进一步, 由 P2dsUi_20_Public.inc 的 SpriteRvProbeTick 转出来.
// ---- 第百六十二轮第七批: 从 IMaterialSystem 拿到 IMatRenderContext(仍是探测) ----
// 槽位不猜死: 用"返回值长得像不像"自证 —— 真正的 IMatRenderContext 对象, 它的虚表在
// materialsystem.dll 的镜像里; 猜错的槽位返回的通常是 0 或别的模块的东西.
// 第百六十二轮第八批修正: 参考头文件里 IAppSystem 是 8 个虚函数(没有 IsSingleton),
// IMaterialSystem 自己在 GetRenderContext 之前有 109 个 => 目标槽 = 8 + 109 = 117.
// 盲扫调用会崩(玩家 m03348: 112 号槽直接把进程带走), 所以先用 `p2ds_sprite vtscan` 只读看字节.
void*     g_WrMatSys  = nullptr;
int       g_WrCtxIdx  = -1;
void*     g_WrCtx     = nullptr;
bool      g_WrAuto    = false;
int       g_WrAutoFrom = 110;
int       g_WrAutoTo   = 145;
int       g_WrAutoNext = 0;
ULONGLONG g_WrAutoStepAt = 0;

const char* WrModuleOfPtr(const void* ptr, char* buf, size_t n);   // 第九批: 定义在 vtfields 那段

bool WrPtrInModule(const void* ptr, const char* module) {
    HMODULE h = GetModuleHandleA(module);
    if (!h || !ptr) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(ptr, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
    return reinterpret_cast<const unsigned char*>(mbi.AllocationBase) ==
           reinterpret_cast<const unsigned char*>(h);
}

// 试一个槽位: 调它, 再看返回值像不像渲染上下文. 返回 true = 像.
bool WrTryCtx(int index, bool quiet) {
    void* ms = g_WrMatSys;
    if (!ms) {
        ms = GetInterface("materialsystem.dll", "VMaterialSystem080");
        if (!ms) {
            ConsoleMsg("P2DS: sprite: wrctx: no VMaterialSystem080 in materialsystem.dll\n");
            return false;
        }
        g_WrMatSys = ms;
        ConsoleMsg("P2DS: sprite: wrctx: VMaterialSystem080 -> %p\n", ms);
    }
    uintptr_t* vt = *reinterpret_cast<uintptr_t**>(ms);
    if (!vt) { ConsoleMsg("P2DS: sprite: wrctx: material system has a null vtable\n"); return false; }
    if (index < 0 || index > 400 || !IsReadablePtr(reinterpret_cast<const void*>(vt + index))) {
        if (!quiet) ConsoleMsg("P2DS: sprite: wrctx: slot %d is out of the readable vtable\n", index);
        return false;
    }
    const uintptr_t fnAddr = vt[index];
    if (!IsExecutablePtr(reinterpret_cast<const void*>(fnAddr))) {
        if (!quiet) ConsoleMsg("P2DS: sprite: wrctx: slot %d is not code (%p)\n", index, reinterpret_cast<void*>(fnAddr));
        return false;
    }
    typedef void* (__thiscall *CtxFn)(void* self);
    CtxFn fn = reinterpret_cast<CtxFn>(fnAddr);
    void* ctx = nullptr;
    bool ctxOk = false;
    char modName[96] = {0};
    __try {
        ctx = fn(ms);
        if (ctx && IsReadablePtr(ctx)) {
            void* objVt = *reinterpret_cast<void**>(ctx);
            if (objVt) ctxOk = (WrModuleOfPtr(objVt, modName, sizeof(modName))[0] != 0);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (!quiet) ConsoleMsg("P2DS: sprite: wrctx: slot %d faulted - not a render-context getter\n", index);
        return false;
    }
    if (!quiet) {
        ConsoleMsg("P2DS: sprite: wrctx: slot %d -> %p (%s)\n", index, ctx,
                   ctxOk ? "its vtable lives in a module - looks like IMatRenderContext; see in=..."
                         : "not an object (no vtable anywhere)");
        if (ctxOk) ConsoleMsg("P2DS: sprite: wrctx: slot %d object vtable module = %s\n", index, modName);
    }
    if (ctxOk) {
        g_WrCtxIdx = index;
        g_WrCtx    = ctx;
    }
    return ctxOk;
}

void WrCtxProbe(const char* arg) {
    if (!arg || !arg[0]) {
        ConsoleMsg("P2DS: sprite: wrctx state: matsys=%p ctxIdx=%d ctx=%p\n", g_WrMatSys, g_WrCtxIdx, g_WrCtx);
        ConsoleMsg("P2DS: sprite: usage: p2ds_sprite wrctx <index|auto> | p2ds_sprite vtscan [from [to]]\n");
        return;
    }
    if (_stricmp(arg, "auto") == 0) {
        g_WrAuto = true;
        g_WrAutoNext = g_WrAutoFrom;
        g_WrAutoStepAt = 0;
        ConsoleMsg("P2DS: sprite: wrctx auto: sweeping slots %d..%d, 120 ms each (a wrong slot may crash - "
                   "that is the cost of finding it)\n", g_WrAutoFrom, g_WrAutoTo);
        return;
    }
    WrTryCtx(atoi(arg), false);
}

// 第百六十二轮第八批(玩家 m03348 的实测: 扫到 112 号槽进程就没了): 不再盲扫调用,
// 改成只读地把虚表附近每个槽的**代码开头几字节**打出来 —— getter 的机器码形如
// `8B 41 xx C3`(mov eax,[ecx+d8]; ret) 或 `8B 81 xx xx xx xx C3`(disp32), 一眼能挑出来,
// 而且读字节不会执行任何东西. 挑到候选之后再用 `p2ds_sprite wrctx <槽号>` 单个调用验证.
// 参考头文件算出来的位置: IAppSystem 8 个 + IMaterialSystem 自己 109 个 => slot 117
// (public\materialsystem\imaterialsystem.h:1164 `virtual IMatRenderContext *GetRenderContext() = 0;`).
void WrVtScan(const char* arg) {
    void* ms = g_WrMatSys ? g_WrMatSys : GetInterface("materialsystem.dll", "VMaterialSystem080");
    if (!ms) {
        ConsoleMsg("P2DS: sprite: vtscan: no VMaterialSystem080 in materialsystem.dll\n");
        return;
    }
    g_WrMatSys = ms;
    uintptr_t* vt = *reinterpret_cast<uintptr_t**>(ms);
    if (!vt) {
        ConsoleMsg("P2DS: sprite: vtscan: material system has a null vtable\n");
        return;
    }
    HMODULE hMod = GetModuleHandleA("materialsystem.dll");
    const uintptr_t rvaBase = reinterpret_cast<uintptr_t>(hMod);
    int from = 105;
    int to   = 130;
    if (arg && arg[0]) {
        int a = 0, b = 0;
        if (sscanf(arg, "%d %d", &a, &b) == 2) { from = a; to = b; }
        else if (sscanf(arg, "%d", &a) == 1) { from = a; to = a + 12; }
    }
    if (from < 0) from = 0;
    if (to > 200) to = 200;
    ConsoleMsg("P2DS: sprite: vtscan: matsys=%p vtable=%p, slots %d..%d (read-only, nothing is called)\n",
               ms, reinterpret_cast<void*>(vt), from, to);
    for (int i = from; i <= to; ++i) {
        const uintptr_t fn = vt[i];
        const unsigned char* code = reinterpret_cast<const unsigned char*>(fn);
        if (!IsExecutablePtr(reinterpret_cast<const void*>(fn))) {
            ConsoleMsg("P2DS: sprite: vtscan: slot %d -> %p (not code)\n", i, reinterpret_cast<void*>(fn));
            continue;
        }
        unsigned char b[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        __try {
            for (int k = 0; k < 8; ++k) b[k] = code[k];
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ConsoleMsg("P2DS: sprite: vtscan: slot %d -> %p (code not readable)\n", i, reinterpret_cast<void*>(fn));
            continue;
        }
        const char* kind = "";
        if (b[0] == 0x8B && b[1] == 0x01 && b[2] == 0xC3) kind = "  <== getter (mov eax,[ecx]; ret)";
        else if (b[0] == 0x8B && (b[1] & 0xC7) == 0x41 && b[2] == 0xC3) kind = "  <== getter (mov eax,[ecx+d8]; ret)";
        else if (b[0] == 0x8B && b[1] == 0x81 && b[6] == 0xC3) kind = "  <== getter (mov eax,[ecx+d32]; ret)";
        else if (b[0] == 0x8B && (b[1] & 0xC7) == 0x41 && b[2] == 0x8B) kind = "  (loads a member first)";
        ConsoleMsg("P2DS: sprite: vtscan: slot %d rva=%p bytes=%02X%02X%02X%02X%02X%02X%02X%02X%s\n",
                   i, reinterpret_cast<void*>(fn - rvaBase),
                   b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], kind);
    }
    ConsoleMsg("P2DS: sprite: vtscan: header math says GetRenderContext should be slot 117; "
               "verify it with: p2ds_sprite wrctx 117\n");
}
// 第百六十二轮第九批(玩家 m03420: 117 号槽一调就 fault; 而 vtscan 显示接口对象的虚表在堆上
// `vtable=21A4ECD4`, 不是 materialssystem.dll 的 .rdata —— 说明"返回值的虚表要在模块里"这条判据本身是错的).
// 换一条完全只读的路: 虚表里"返回成员"的 getter 编译出来就是 `8B 41 xx C3`(mov eax,[ecx+d8]; ret)
// 或 `8B 81 xx xx xx xx C3`(disp32) —— 那么成员就在 `接口对象 + off` 上, **直接读那个地址**就行,
// 根本不需要调用函数. 这个命令把全虚表里这类槽挑出来, 并把"当前那个成员的值"一起打出来.
const char* WrModuleOfPtr(const void* ptr, char* buf, size_t n) {
    buf[0] = 0;
    if (!ptr) return buf;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(ptr, &mbi, sizeof(mbi)) != sizeof(mbi)) return buf;
    char path[MAX_PATH];
    if (!GetModuleFileNameA(reinterpret_cast<HMODULE>(mbi.AllocationBase), path, sizeof(path))) return buf;
    const char* base = strrchr(path, '\\');
    snprintf(buf, n, "%s", base ? base + 1 : path);
    return buf;
}

void WrVtFields() {
    void* ms = g_WrMatSys ? g_WrMatSys : GetInterface("materialsystem.dll", "VMaterialSystem080");
    if (!ms) { ConsoleMsg("P2DS: sprite: vtfields: no VMaterialSystem080\n"); return; }
    g_WrMatSys = ms;
    uintptr_t* vt = *reinterpret_cast<uintptr_t**>(ms);
    if (!vt) { ConsoleMsg("P2DS: sprite: vtfields: null vtable\n"); return; }
    HMODULE hMod = GetModuleHandleA("materialsystem.dll");
    const uintptr_t rvaBase = reinterpret_cast<uintptr_t>(hMod);
    int ptrSlots = 0, hitSlots = 0;
    ConsoleMsg("P2DS: sprite: vtfields: matsys=%p, scanning slots 0..400 for member getters (read-only)\n", ms);
    for (int i = 0; i <= 400; ++i) {
        const uintptr_t fn = vt[i];
        if (!IsExecutablePtr(reinterpret_cast<const void*>(fn))) continue;
        unsigned char b[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        __try {
            const unsigned char* code = reinterpret_cast<const unsigned char*>(fn);
            for (int k = 0; k < 8; ++k) b[k] = code[k];
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            continue;
        }
        int off = -1;
        bool isPtr = false;
        if (b[0] == 0x8B && b[1] == 0x01 && b[2] == 0xC3) { off = 0; isPtr = true; }
        else if (b[0] == 0x8B && (b[1] & 0xC7) == 0x41 && b[2] == 0xC3) { off = b[2]; isPtr = true; }
        else if (b[0] == 0x8B && b[1] == 0x81 && b[6] == 0xC3) { off = (int)(b[2] | (b[3] << 8) | (b[4] << 16) | ((unsigned)b[5] << 24)); isPtr = true; }
        if (isPtr) ++ptrSlots;
        if (!isPtr || off < 0 || off > 0x4000) continue;
        const void* fieldAddr = reinterpret_cast<const char*>(ms) + off;
        void* value = nullptr;
        __try {
            value = *reinterpret_cast<void* const*>(fieldAddr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            continue;
        }
        char modName[96];
        void* objVt = nullptr;
        if (value && IsReadablePtr(value)) {
            __try { objVt = *reinterpret_cast<void* const*>(value); } __except (EXCEPTION_EXECUTE_HANDLER) { objVt = nullptr; }
        }
        WrModuleOfPtr(value, modName, sizeof(modName));
        if (!value) continue;
        ++hitSlots;
        ConsoleMsg("P2DS: sprite: vtfields: slot %d rva=%p off=0x%04X value=%p vt=%p in=%s\n",
                   i, reinterpret_cast<void*>(fn - rvaBase), off, value, objVt, modName[0] ? modName : "?");
    }
    ConsoleMsg("P2DS: sprite: vtfields: %d pointer-getter slots, %d of them hold a non-null member value\n",
               ptrSlots, hitSlots);
}
// 第十批(玩家 m03435 选了"零风险只读扫描"): 全虚表里找**叶子函数** —— 没有 `push ebp` 栈帧、
// 前 12 字节里没有 call/jmp、16 字节内就 `ret`. `GetRenderContext` 那种"先取数组基址、再按下标取"
// 的写法正好落在这类里, 而且一眼能从字节看出是不是 `mov eax,[ecx+d]` 开头. 只读, 不调用.
// 只看"第一条指令是从 [ecx+disp] 取数"(rm 字段 = 001), reg 是谁都行 ——
// 0x49 是 `mov ecx,[ecx+d8]`, 0x81 是 `mov eax,[ecx+d32]`, 0x89 是 `mov ecx,[ecx+d32]`, 都是候选写法.
int WrDecodeFirstLoad(const unsigned char* b, int* outOff) {
    *outOff = 0;
    if ((b[0] != 0x8B) && (b[0] != 0x8A)) return 0;
    const int mod = (b[1] >> 6) & 3;
    const int rm  = b[1] & 7;
    if (rm != 1) return 0;                      // 001 = [ecx]
    if (mod == 0) { *outOff = 0; return 1; }
    if (mod == 1) { *outOff = b[2]; return 1; }
    if (mod == 2) { *outOff = (int)(b[2] | (b[3] << 8) | (b[4] << 16) | ((unsigned)b[5] << 24)); return 1; }
    return 0;
}

void WrVtLeaf(const char* arg) {
    const int startSlot = (arg && arg[0]) ? atoi(arg) : 0;
    void* ms = g_WrMatSys ? g_WrMatSys : GetInterface("materialsystem.dll", "VMaterialSystem080");
    if (!ms) { ConsoleMsg("P2DS: sprite: vtleaf: no VMaterialSystem080\n"); return; }
    g_WrMatSys = ms;
    uintptr_t* vt = *reinterpret_cast<uintptr_t**>(ms);
    if (!vt) { ConsoleMsg("P2DS: sprite: vtleaf: null vtable\n"); return; }
    HMODULE hMod = GetModuleHandleA("materialsystem.dll");
    const uintptr_t rvaBase = reinterpret_cast<uintptr_t>(hMod);
    int printed = 0;
    ConsoleMsg("P2DS: sprite: vtleaf: scanning slots %d..400 for leaf functions (read-only, nothing is called)\n", startSlot);
    for (int i = startSlot; i <= 400; ++i) {
        if (printed >= 80) {
            ConsoleMsg("P2DS: sprite: vtleaf: stopped at 80 lines - rerun p2ds_sprite vtleaf %d to continue\n", i);
            break;
        }
        const uintptr_t fn = vt[i];
        if (!IsExecutablePtr(reinterpret_cast<const void*>(fn))) continue;
        unsigned char b[16] = {0};
        __try {
            const unsigned char* code = reinterpret_cast<const unsigned char*>(fn);
            for (int k = 0; k < 16; ++k) b[k] = code[k];
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            continue;
        }
        int off = 0;
        const int isLoad = WrDecodeFirstLoad(b, &off);
        if (!isLoad) continue;
        bool hasCallOrJmp = false, hasRet = false;
        for (int k = 0; k < 12; ++k) if (b[k] == 0xE8 || b[k] == 0xE9) hasCallOrJmp = true;
        for (int k = 2; k < 16; ++k) if (b[k] == 0xC3) hasRet = true;
        if (hasCallOrJmp || !hasRet) continue;
        ++printed;
        ConsoleMsg("P2DS: sprite: vtleaf: slot %d rva=%p off=0x%04X bytes=%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X\n",
                   i, reinterpret_cast<void*>(fn - rvaBase), off,
                   b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11]);
    }
    ConsoleMsg("P2DS: sprite: vtleaf: %d leaf loaders printed\n", printed);
}
void SpriteRvProbeTickInner() {
    if (g_WrAuto) {
        const ULONGLONG nowW = GetTickCount64();
        if (nowW < g_WrAutoStepAt) return;
        if (g_WrAutoNext > g_WrAutoTo) {
            ConsoleMsg("P2DS: sprite: wrctx auto: no slot in %d..%d returned a materialsystem object\n",
                       g_WrAutoFrom, g_WrAutoTo);
            g_WrAuto = false;
            return;
        }
        // 一次只调一个槽, 而且**先打再调**: 万一这个槽把进程带走, 最后一行就是凶手.
        const int slot = g_WrAutoNext;
        ++g_WrAutoNext;
        g_WrAutoStepAt = nowW + 300;
        ConsoleMsg("P2DS: sprite: wrctx: trying slot %d (if the log stops here, that slot killed the process)\n", slot);
        if (WrTryCtx(slot, false)) {
            ConsoleMsg("P2DS: sprite: wrctx auto: slot %d is the render-context getter (ctx=%p)\n", slot, g_WrCtx);
            g_WrAuto = false;
            return;
        }
        return;
    }
    if (!g_RvAuto) return;
    const ULONGLONG now = GetTickCount64();
    if (g_RvAutoStepAt == 0) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%d", g_RvAutoFrom);
        SpriteRvProbe(buf);
        g_RvAutoSlot   = g_RvAutoFrom;
        g_RvAutoStepAt = now + 400;
        return;
    }
    if (now < g_RvAutoStepAt) return;
    if (g_SpriteRvSlot >= 0 && g_SpriteRvCalls > 0) {
        ConsoleMsg("P2DS: sprite: rvprobe auto: slot %d was called %ld time(s) in 400 ms -> that is the "
                   "per-frame render-view hook\n", g_SpriteRvSlot, g_SpriteRvCalls);
        SpriteRvProbe("off");
        g_RvAuto = false;
        return;
    }
    const int next = g_RvAutoSlot + 1;
    SpriteRvProbe("off");
    if (next > g_RvAutoTo) {
        ConsoleMsg("P2DS: sprite: rvprobe auto: done - no slot in %d..%d was called (nothing virtual on this "
                   "path fires per frame)\n", g_RvAutoFrom, g_RvAutoTo);
        g_RvAuto = false;
        return;
    }
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", next);
    SpriteRvProbe(buf);
    g_RvAutoSlot   = next;
    g_RvAutoStepAt = GetTickCount64() + 400;
}

// 玩家 m02988: 准星被压时, 先看这一帧是谁画的精灵(见 g_SpriteDrawSrc 的说明).
const char* SpriteDrawSrcName() {
    switch (g_SpriteDrawSrc) {
    case 1:  return "before UIPANELS (menus, below our UI)";
    case 2:  return "before INGAMEPANELS (in a level, below the HUD/crosshair)";
    case 3:  return "fallback after the engine pass (ON TOP of the HUD)";
    default: return "nothing yet this session";
    }
}

void SpriteDispatch(const char* sub, int nv, const char* const* av) {
    // 玩家 m02958: 使用说明里写着 "status|diag", 但分派里没有这两个子命令, 敲 p2ds_sprite status 报未知子命令.
    // 说明书写了什么就得能敲, 所以这两条当别名收下(status = 无参状态, diag 走顶层命令 p2ds_sprite_diag).
    if (sub && _stricmp(sub, "status") == 0) { sub = nullptr; nv = 0; av = nullptr; }
    const char* const A0 = (nv >= 1) ? av[0] : nullptr;
    const char* const A1 = (nv >= 2) ? av[1] : nullptr;
    const char* const A2 = (nv >= 3) ? av[2] : nullptr;
    if (sub && _stricmp(sub, "stance") == 0) {
        const char* v = (nv >= 1) ? A0 : nullptr;
        if (v && (_stricmp(v, "camera") == 0 || _stricmp(v, "screen") == 0 || _stricmp(v, "billboard") == 0)) {
            g_SpriteUpright = false;
        } else if (v && (_stricmp(v, "upright") == 0 || _stricmp(v, "stand") == 0 || _stricmp(v, "card") == 0)) {
            g_SpriteUpright = true;
        }
        ConsoleMsg("P2DS: sprite: stance = %s\n", g_SpriteUpright ? "upright" : "camera");
        ConsoleMsg("P2DS: sprite:   upright = stands on the ground, only perspective tilts it (default)\n");
        ConsoleMsg("P2DS: sprite:   camera  = old behaviour, the whole quad tilts with your view\n");
        return;
    }
    // 第百三十二轮: 路线子系统不在这里 —— 它是独立命令 p2ds_path (注册见 P2dsUi_21_Init.inc).
    // 第九十四轮: 手工投影读不读实时眼睛高度/fov. 关掉 = 完全回到老行为(写死 g_SpriteEye / g_SpriteFov).
    if (sub && _stricmp(sub, "live") == 0) {
        const char* v = (nv >= 1) ? A0 : nullptr;
        if (v && (_stricmp(v, "0") == 0 || _stricmp(v, "off") == 0)) {
            g_SpriteLive = false;
        } else if (v && (_stricmp(v, "1") == 0 || _stricmp(v, "on") == 0)) {
            g_SpriteLive = true;
        }
        ConsoleMsg("P2DS: sprite: live sampling = %s (eye %.1f %s, fov %.1f from %s)\n",
                   g_SpriteLive ? "on" : "off", g_SpriteEyeOff,
                   g_SpriteEyeOffOk ? "read ok" : "not available", g_SpriteFovLive, g_SpriteFovSrc);
        ConsoleMsg("P2DS: sprite: +zoom follow = %s, engine state %s (m_iFOV=%d), projection fov %.2f\n",
                   g_SpriteZoomAuto ? "on" : "off",
                   g_SpriteZoomStateOk ? "readable" : "unreadable",
                   g_SpriteZoomIFov, static_cast<double>(g_SpriteFovDraw));
        ConsoleMsg("P2DS: sprite:   on  = crouching and any console fov change are followed by the 2D projection\n");
        ConsoleMsg("P2DS: sprite:   off = fixed eye %.1f / fov %.1f (p2ds_sprite eye|fov N still sets those)\n",
                   g_SpriteEye, g_SpriteFov);
        return;
    }
    // 第百零八轮(玩家 m02787): +zoom 是"按一下切换"(再按一下退出, -zoom 无效), 猜按键必错,
    // 所以这条命令现在只管"投影要不要跟引擎的缩放状态"; 状态本身来自网络字段 m_iFOV.
    if (sub && _stricmp(sub, "zoom") == 0) {
        const char* v = (nv >= 1) ? A0 : nullptr;
        if (v && (_stricmp(v, "0") == 0 || _stricmp(v, "off") == 0)) {
            g_SpriteZoomAuto = 0;
        } else if (v && (_stricmp(v, "1") == 0 || _stricmp(v, "on") == 0)) {
            g_SpriteZoomAuto = 1;
        }
        ConsoleMsg("P2DS: sprite: +zoom follow = %s; engine state %s (m_iFOV=%d, m_iFOVStart=%d, "
                   "rate %.2f s), projection fov %.2f from %s\n",
                   g_SpriteZoomAuto ? "on" : "off",
                   g_SpriteZoomStateOk ? "readable" : "unreadable",
                   g_SpriteZoomIFov, g_SpriteZoomIFovStart,
                   static_cast<double>(g_SpriteZoomRate),
                   static_cast<double>(g_SpriteFovDraw), g_SpriteFovDrawSrc);
        return;
    }
    // 第九十六轮: 现场取证 —— p2ds_sprite cvars 把 ICvar 里 fov/fov_desired/cl_fov 的真实状态打出来.
    if (sub && _stricmp(sub, "cvars") == 0) {
        SpriteConVarDiag();
        return;
    }
    // 第百一十三轮(玩家 m03509 的 SAR 源码): 让引擎自己投影 —— 相机/fov/蹲下/+zoom 全由它算.
    if (sub && _stricmp(sub, "engproj") == 0) {
        const char* v = (nv >= 1) ? A0 : nullptr;
        if (v && (_stricmp(v, "0") == 0 || _stricmp(v, "off") == 0)) {
            g_SpriteEngProj       = 0;
            g_SpriteEngProjExceptions = 0;
            g_SpriteEngProjFaults = 0;
            g_SpriteEngProjRetry  = 0;
            g_SpriteEngProjFailing    = false;
            g_SpriteEngProjFailLogged = false;
            g_SpriteEngProjFailStreak = 0;
        } else if (v && (_stricmp(v, "1") == 0 || _stricmp(v, "on") == 0)) {
            g_SpriteEngProj         = 1;
            g_SpriteEngProjExceptions = 0;
            g_SpriteEngProjFaults   = 0;
            g_SpriteEngProjRetry    = 0;
            g_SpriteEngProjLastCode = 0;
            g_SpriteEngProjFailing    = false;
            g_SpriteEngProjFailLogged = false;
            g_SpriteEngProjFailStreak = 0;
            SpriteOverlayReady();
        }
        ConsoleMsg("P2DS: sprite: engine projection = %s (IVDebugOverlay004 %s, slot %d, calls %d, faults %d in a row, "
                   "resolves %d, holds %d, offscreen %d, failing %d, last exception 0x%08lX%s)\n",
                   (g_SpriteEngProj > 0) ? "on" : "off",
                   (g_SpriteOverlayState > 0) ? "ready" : ((g_SpriteOverlayState < 0) ? "not available" : "not resolved yet"),
                   IDX_SCREENPOSITION, g_SpriteEngProjCalls, g_SpriteEngProjFaults, g_SpriteEngProjResolves, g_SpriteEngHolds,
                   g_SpriteEngProjOffscreen, g_SpriteEngProjFailing ? 1 : 0,
                   g_SpriteEngProjLastCode, (g_SpriteEngProjRetry != 0) ? ", cooling down" : "");
        ConsoleMsg("P2DS: sprite:   on  = the engine projects the sprite itself (camera + fov + crouch + zoom)\n");
        ConsoleMsg("P2DS: sprite:   off = manual projection, or the WorldToScreenMatrix once one is verified\n");
        return;
    }
    // 现场对账: 精灵脚下与头顶各问一次引擎, 数值是否合理一眼就能看出来.
    if (sub && _stricmp(sub, "engproj_probe") == 0) {
        if (!g_SpritePosSet) {
            ConsoleMsg("P2DS: sprite: engproj_probe: the sprite is not placed yet (p2ds_sprite front [dist])\n");
            return;
        }
        if (g_SpriteEngProj <= 0) {
            ConsoleMsg("P2DS: sprite: engproj_probe: the engine projection is switched off (p2ds_sprite engproj 1)\n");
            return;
        }
        if (!SpriteOverlayReady()) {
            ConsoleMsg("P2DS: sprite: engproj_probe: IVDebugOverlay004 is not available on this build\n");
            return;
        }
        const float baseP[3] = { g_SpritePos[0], g_SpritePos[1], g_SpritePos[2] };
        const float headP[3] = { g_SpritePos[0], g_SpritePos[1], g_SpritePos[2] + g_SpriteHeight };
        float bx = 0.0f, by = 0.0f, hx = 0.0f, hy = 0.0f;
        const bool okB = SpriteEngScreenPos(baseP, &bx, &by);
        const bool okH = SpriteEngScreenPos(headP, &hx, &hy);
        ConsoleMsg("P2DS: sprite: engproj_probe: base -> %s(%.1f, %.1f), head -> %s(%.1f, %.1f), pixel height %.1f, screen %dx%d\n",
                   okB ? "" : "FAILED ", bx, by, okH ? "" : "FAILED ", hx, hy,
                   (okB && okH) ? (((by > hy) ? (by - hy) : (hy - by))) : 0.0, g_ScrW, g_ScrH);
        ConsoleMsg("P2DS: sprite: engproj_probe: sprite at (%.1f, %.1f, %.1f), height %.1f, eye %.1f; a sane result has the head ABOVE the base (smaller y) and x near the centre when the sprite is straight ahead\n",
                   g_SpritePos[0], g_SpritePos[1], g_SpritePos[2], g_SpriteHeight, g_SpriteEyeLive);
        return;
    }
    // 第八十三轮: 投影来源开关. 关掉就回到老的手工投影(固定眼睛高度 64, 不跟蹲下/缩放).
    // 第百一十轮: 一次只碰一个槽位(盲扫已经崩过一次, 所以必须逐个来).
    // 第百零九轮: 手动扫一段槽位 —— 必须显式给出范围, 无参只打警告(盲扫会崩游戏).
    // 第百一十二轮: 默认改成**只读**扫描(看机器码形状 + 读成员内容打分, 一个虚函数都不调用);
    // 老的"逐个真调用"版本留在 call 关键字后面, 想复现崩溃时才用.
    // 第百零九轮: 手工指定槽位(不想扫的时候用; 下一帧就会被量一遍).
    // 第百零九轮: 行/列向量约定(扫描会自动判, 这里只是留个手闸).
    if (sub && _stricmp(sub, "poly") == 0) {
        const char* v = (nv >= 1) ? A0 : nullptr;
        if (v && (_stricmp(v, "0") == 0 || _stricmp(v, "off") == 0)) {
            g_SpritePoly = 0;
        } else if (v && (_stricmp(v, "1") == 0 || _stricmp(v, "on") == 0)) {
            g_SpritePoly      = 1;
            g_SpritePolyFails = 0;                 // 换个 build 之后允许再试一次
        }
        ConsoleMsg("P2DS: sprite: poly = %s (ISurface slot %d, thrown %d time(s))\n",
                   (g_SpritePoly && g_SpritePolyFails == 0) ? "on" : "off",
                   g_SpritePolySlot, g_SpritePolyFails);
        ConsoleMsg("P2DS: sprite:   on  = upright sprite drawn as real trapezoids "
                   "(4 vertices per band, straight edges, no seams)\n");
        ConsoleMsg("P2DS: sprite:   off = banded axis-aligned rectangles (fallback: stepped edges, 1px overlap)\n");
        ConsoleMsg("P2DS: sprite:   (round 83: the winding was the bug - on is the default)\n");
        return;
    }
    if (!sub || !sub[0]) {
        ConsoleMsg("P2DS: sprite: %s, material \"%s\", texture=%d size=%dx%d ready=%d mode=%s flip=%d\n",
                   !g_SpriteOn ? "off" : (g_SpriteUiMode ? "on (screen UI)" : "on (world)"),
                   g_SpriteMat, g_SpriteTex,
                   g_SpriteTexW, g_SpriteTexH, g_SpriteTexReady ? 1 : 0,
                   g_SpriteTexMode[0] ? g_SpriteTexMode : "-", g_SpriteFlip ? 1 : 0);
    ConsoleMsg("P2DS: sprite: last draw = %s; bracket=%d hookbad=%d inlevel=%d drewthispass=%d state=%d\n",
        SpriteDrawSrcName(), g_BracketResolved ? 1 : 0, g_PaintHookBad ? 1 : 0,
        g_InLevel ? 1 : 0, g_SpriteDrawnThisPass ? 1 : 0, g_SpriteLayer);
        ConsoleMsg("P2DS: sprite: pos=(%.1f,%.1f,%.1f) height=%.1f fov=%.2f drawn (from %s; live %.1f via %s) "
                   "eye=%.1f (live %.1f, engine %.1f from %s)%s\n",
                   g_SpritePos[0], g_SpritePos[1], g_SpritePos[2], g_SpriteHeight,
                   static_cast<double>(g_SpriteFovDraw), g_SpriteFovDrawSrc,
                   (g_SpriteLive && g_SpriteFovLiveOk) ? g_SpriteFovLive : g_SpriteFov,
                   (g_SpriteLive && g_SpriteFovLiveOk) ? g_SpriteFovSrc : "fixed",
                   g_SpriteEye, g_SpriteEyeLive, g_SpriteEyeRaw, SpriteEyeSourceName(),
                   g_SpritePosSet ? "" : "  (not placed yet)");
        ConsoleMsg("P2DS: sprite: +zoom follow = %s, engine state %s (m_iFOV=%d, start=%d, rate %.2f s) -> fov %.2f%s\n",
                   g_SpriteZoomAuto ? "on" : "off",
                   g_SpriteZoomStateOk ? "readable" : "UNREADABLE (m_iFOV not in the recv table)",
                   g_SpriteZoomIFov, g_SpriteZoomIFovStart, static_cast<double>(g_SpriteZoomRate),
                   static_cast<double>(g_SpriteFovDraw),
                   (g_SpriteZoomStateOk && g_SpriteZoomIFov > 0) ? "  (zoomed right now)" : "");
        ConsoleMsg("P2DS: sprite: +duck key %s (vk 0x%02X), %s; eye now %.1f (engine %s); ground = %s\n",
                   g_SpriteDuckKeyName, g_SpriteDuckKey,
                   g_SpriteDuckHeld ? "HELD" : "released", g_SpriteEyeOff, SpriteEyeSourceName(),
                   (p2dmeta::GetLocalOnGround() == 1) ? "yes (crouch allowed)"
                       : ((p2dmeta::GetLocalOnGround() == 0) ? "no, airborne (crouch on hold)" : "unknown"));
        ConsoleMsg("P2DS: sprite: live sampling %s -> eye %.1f from m_vecViewOffset %s; "
                   "fov candidates: fov=%.1f fov_desired=%.1f cl_fov=%.1f (-1 = variable not found)\n",
                   g_SpriteLive ? "on" : "off", g_SpriteEyeOff, g_SpriteEyeOffOk ? "ok" : "n/a",
                   g_SpriteCvFov, g_SpriteCvDesired, g_SpriteCvClFov);
        ConsoleMsg("P2DS: sprite: follow = %d (%s), dist = %.0f, smoothing = %.1f/s, offset = (%.1f,%.1f,%.1f)%s\n",
                   g_SpriteFollow,
                   (g_SpriteFollow == 1) ? "in front" :
                   (g_SpriteFollow == 2) ? "companion" :
                   (g_SpriteFollow == 3) ? "rescue" : "off",
                   g_SpriteFollowDist, g_SpriteFollowSmooth,
                   g_SpriteFollowOff[0], g_SpriteFollowOff[1], g_SpriteFollowOff[2],
                   g_SpriteFollowOffOk ? "" : "  (offset not measured yet)");
        // 第一百零二轮(玩家 m01953): 恐怖跟随(SCP-173)的状态
        ConsoleMsg("P2DS: sprite: horror = %d (%s), dist %.0f -> min %.0f (current %.0f), step %.2f, delay %.2fs, "
                   "spread %.0f deg, moves %d, last tick: %s\n",
                   g_SpriteHorror,
                   g_SpriteHorror ? "ON - frozen while watched, teleports behind you when you look away" : "off",
                   g_SpriteHorrorDist, g_SpriteHorrorMinDist, g_SpriteHorrorCur,
                   g_SpriteHorrorStep, g_SpriteHorrorDelay, g_SpriteHorrorSpread, g_SpriteHorrorMoves,
                   g_SpriteHorrorSeen ? "in view" : "out of view");
        ConsoleMsg("P2DS: sprite: near limit = %.0f units beyond its bounding sphere (0 = off), %d frame(s) pushed back\n",
                   g_SpriteNearMin, g_SpriteNearClamps);
        ConsoleMsg("P2DS: sprite: opacity = %d%%, near fade %.0f -> %.0f units (floor %d%% of it, start 0 = off)\n",
                   g_SpriteOpacity, g_SpriteFadeStart, g_SpriteFadeEnd, g_SpriteFadeFloor);
        ConsoleMsg("P2DS: sprite: p2ds_path = %s, %d point(s), %d stop point(s), mode %s, %.2f s per segment (fallback %.0f u/s), next %d/%d, %u step(s)%s\n",
                   g_SpritePathHeld ? "holding at a stop point" : (g_SpritePathOn ? "walking" : "stopped"),
                   g_SpritePathCount, SpritePathStopCount(), SpritePathModeName(g_SpritePathMode),
                   SpritePathAvgT(), g_SpritePathSpeed,
                   (g_SpritePathCount > 0) ? (g_SpritePathCur + 1) : 0, g_SpritePathCount,
                   g_SpritePathSteps, g_SpritePathRecord ? ", RECORDING" : "");
        ConsoleMsg("P2DS: sprite: stance=%s (upright = stands on the ground / camera = tilts with your view), "
                   "poly=%s (slot %d, clip %s, rev %s, thrown %d)\n",
                   g_SpriteUpright ? "upright" : "camera",
                   (g_SpritePoly && g_SpritePolyFails == 0) ? "on (trapezoids)" : "off (banded rects)",
                   g_SpritePolySlot, g_SpritePolyClip ? "on" : "off", g_SpritePolyRev ? "on" : "off", g_SpritePolyFails);
        ConsoleMsg("P2DS: sprite: projection = manual model (the engine projects it when IVDebugOverlay works; the WorldToScreenMatrix path was removed in round 125)\n");
        // 第百一十七轮(玩家 m04235): 精灵的绘制层级 —— 压在 UI 上, 还是被 UI 压住
        ConsoleMsg("P2DS: sprite: layer = %d (%s); paint modes seen: 0x%X (UIPANELS %s, INGAMEPANELS %s)\n",
                   g_SpriteLayer, SpriteLayerName(), g_PaintModesSeen,
                   (g_PaintModesSeen & PAINT_UIPANELS) ? "yes" : "not yet",
                   (g_PaintModesSeen & PAINT_INGAMEPANELS) ? "yes" : "not yet");
        ConsoleMsg("P2DS: sprite: engine projection = %s (IVDebugOverlay004 %s, slot %d, calls %d, faults %d in a row, "
                   "resolves %d, holds %d, offscreen %d, failing %d, last exception 0x%08lX%s)  %s\n",
                   (g_SpriteEngProj > 0) ? "on" : "off",
                   (g_SpriteOverlayState > 0) ? "ready" : ((g_SpriteOverlayState < 0) ? "not available" : "not resolved yet"),
                   IDX_SCREENPOSITION, g_SpriteEngProjCalls, g_SpriteEngProjFaults, g_SpriteEngProjResolves, g_SpriteEngHolds,
                   g_SpriteEngProjOffscreen, g_SpriteEngProjFailing ? 1 : 0,
                   g_SpriteEngProjLastCode, (g_SpriteEngProjRetry != 0) ? ", cooling down" : "",
                   (g_SpriteEngProj > 0 && g_SpriteOverlayState > 0)
                       ? "(the engine projects the sprite: camera + fov + crouch + zoom are its own)"
                       : "(manual projection is doing the work)");
        ConsoleMsg("P2DS: sprite: occlusion=%s bands=%d/%d hz=%s traces=%d skipped=%d iface=%p%s\n",
                   g_SpriteOcc ? "on" : "off", g_SpriteBandCount, g_SpriteBandsWanted,
                   SpriteOccRateText(), g_SpriteOccCalls, g_SpriteOccSkips, g_SpriteTrace,
                   g_SpriteOccDisable ? "  (DISABLED after an exception)" : "");
        ConsoleMsg("P2DS: sprite: occlusion entities=%d (%s), transparent=%s, other players=%s, mask 0x%X, last surface \"%s\" (%s)\n",
                   g_SpriteOccEnt, SpriteOccEntName(), g_SpriteOccGlass ? "pass" : "block",
                   g_SpriteOccPlayers ? "block" : "pass", g_SpriteTraceMask,
                   g_SpriteOccLastSurf,
                   (g_SpriteOccLastVerdict == 1) ? "transparent" : ((g_SpriteOccLastVerdict == 0) ? "opaque" : "none"));
        {
            // 第八十二轮: 哪条带被遮挡判定剔掉了 —— 图看不见时一眼定位(1 = 画, 0 = 剔掉)
            char vis[P2DS_SPRITE_BANDS_MAX + 1];
            const int vb = (g_SpriteBandCount > 0) ? g_SpriteBandCount : 1;
            int n = 0;
            for (int i = 0; i < vb && i < P2DS_SPRITE_BANDS_MAX; ++i) {
                vis[n++] = g_SpriteBandVis[i] ? '1' : '0';
            }
            vis[n] = 0;
            // 第九十七轮: 全零 = 屏幕上什么都没有, 这一行要能自己说出来
            bool anyVis = false;
            for (int i = 0; i < vb && i < P2DS_SPRITE_BANDS_MAX; ++i) { if (g_SpriteBandVis[i]) { anyVis = true; break; } }
            ConsoleMsg("P2DS: sprite: vis=%s (band 0 = top; 1 = drawn, 0 = culled by occlusion)%s\n", vis,
                       anyVis ? "" : "   <-- ALL CULLED: nothing is drawn, try p2ds_sprite_occ_off");
        }
        {
            float cam[3]    = { 0.0f, 0.0f, 0.0f };
            float camAng[2] = { 0.0f, 0.0f };
            const bool ok = p2dmeta::GetLocalView(cam, camAng);
            ConsoleMsg("P2DS: sprite: you: pos=%s(%.1f,%.1f,%.1f) ang=%s(%.1f,%.1f)  (camera sampled at %d Hz, cache %s)\n",
                       ok ? "" : "(n/a)", cam[0], cam[1], cam[2],
                       ok ? "" : "(n/a)", camAng[0], camAng[1],
                       g_SpriteSampleHz, g_SpriteCamValid ? "warm" : "cold");
            ConsoleMsg("P2DS: sprite: sample rate = %d Hz (%s), coordinate fast path = %s%s\n",
                       g_SpriteSampleHz,
                       (g_SpriteSampleHz <= 0) ? "every frame" : "throttled",
                       g_SpriteSampleFast ? "ready" : "not ready",
                       g_SpriteSampleFast ? "" : "  (auto-capped to 60 Hz until m_vecAbsOrigin is cached)");
            {
                // 第百三十三轮(玩家 m08469): 引擎速度这条路通不通, 一眼能看出来
                float vprobe[3] = { 0.0f, 0.0f, 0.0f };
                const bool velOk = p2dmeta::GetLocalVelocity(vprobe);
                ConsoleMsg("P2DS: sprite: engine speed %s\n",
                           velOk ? "available (client dataDesc; the path recorder compares against it)"
                                 : "not readable on this build (the recorder derives it from positions)");
            }
            ConsoleMsg("P2DS: sprite: draw rate = %d Hz over the last 60 draws (%u draw(s) total); camera position sampled %u time(s), reused %u time(s) - high reuse = the camera is throttled, low draw rate = the paint pass is the limit\n",
                       g_SpriteDrawHz, g_SpriteDrawTotal, g_SpriteCamDue, g_SpriteCamReuse);
            ConsoleMsg("P2DS: sprite: cost = %.3f ms/frame (60-frame average; %d frame(s) measured, 0.000 = nothing drawn yet)\n",
                       g_SpritePerfMs, g_SpritePerfFrames);
            ConsoleMsg("P2DS: sprite: chat overlay cost = %.3f ms/frame (60-frame average; %d frame(s) measured)\n",
                       g_ChatPerfMs, g_ChatPerfFrames);
        }
    ConsoleMsg("P2DS: sprite: usage: p2ds_sprite <0|1|2|probe3d|rvprobe|status|diag|list|front [dist]|at <x> <y> <z>|pin [scene]|height <u>|fov <deg>|eye <u>|live <0|1>|cvars|zoom <0|1>|engproj <0|1>|engproj_probe|mat <path>|reload|flip|stance <upright|camera>|poly <0|1>|occ <0|1>|layer <0|1>|follow <0|1|2|3>|horror <0|1>|horror_watson|nearmin <0..512>|alpha <0..100>|fade <start> [end] [floor]|say [sec] <text...>>\n");
        // 第九十七轮(玩家 m01079): 每个子命令都有独立的顶层命令, 状态页里直接给名字
        ConsoleMsg("P2DS: sprite: top-level shortcuts exist for the common ones: p2ds_sprite_on / _off / _status / _diag / _fov / _eye / _live / _occ ... (p2ds_sprite_list prints all of them)\n");
        ConsoleMsg("P2DS: sprite:   1|0 = draw on/off (saved to settings.cfg; the settings panel has the same switch); front [dist] = place dist units ahead (default 200)\n");

        ConsoleMsg("P2DS: sprite:   at x y z = place at world position (z = feet); height = sprite height in world units\n");
        ConsoleMsg("P2DS: sprite:   pin [scene] = remember this position for the current map (as a scene named 'sprite'):"
                   " every time the map loads the sprite is put back here once. Saved right away in p2ds_content\\scenes\\<map>.p2sc.\n");
        ConsoleMsg("P2DS: sprite:   fov = horizontal fov used for projection (default %.0f); mat = vmt path\n",
                   P2DS_SPRITE_FOV_DEFAULT);
        ConsoleMsg("P2DS: sprite:   tex <name> = switch the texture by short name (materials/p2ds/<name>.vmt, else materials/<name>.vmt);\n");
        ConsoleMsg("P2DS: sprite:     no name lists what is on disk. Every switch takes effect immediately and is not saved.\n");
        ConsoleMsg("P2DS: sprite:   stance upright = stands on the ground; camera = tilts with your view\n");
        ConsoleMsg("P2DS: sprite:   poly on|off = draw the upright sprite as real trapezoids (on by default since round 83)\n");
        ConsoleMsg("P2DS: sprite:   engproj on|off = the engine's own debug overlay (IVDebugOverlay004::ScreenPosition) does\n");
        ConsoleMsg("P2DS: sprite:     the world->screen work, so the camera, the fov, crouching and +zoom are the engine's\n");
        ConsoleMsg("P2DS: sprite:     own numbers instead of our model of them. engproj_probe prints feet/head on screen.\n");
        ConsoleMsg("P2DS: sprite:     A failed call only costs that one frame (it uses the manual path); the engine path is\n");
        ConsoleMsg("P2DS: sprite:     an exception only costs 1.5 s (manual projection in the meantime); 8 in a row switch it off.\n");
        ConsoleMsg("P2DS: sprite: the route system is its own command now: p2ds_path (record / add / del / time / clear / list / play / stop / mode / speed)\n");
        ConsoleMsg("P2DS: sprite:   every point stores how long the step to the next one takes, so playback keeps your own pace.\n");
        ConsoleMsg("P2DS: sprite:   it moves this same sprite, but while it runs it owns the position (follow and horror are switched off).\n");
        ConsoleMsg("P2DS: sprite:   live on|off = while the manual projection is in use, read the real eye height (m_vecViewOffset) and fov (ConVar) instead of 64/90\n");
        // 第九十九轮: fov 读不到时用它取证 —— cvars 打每个候选的判定结果
        ConsoleMsg("P2DS: sprite:   cvars = why each fov candidate is accepted or rejected\n");
        // 第百零八轮(玩家 m02787): +zoom 是切换语义, 缩放期间只有 m_iFOV 反映真实状态
        ConsoleMsg("P2DS: sprite:   zoom <0|1> = follow the engine's zoom state (network field m_iFOV: +zoom toggles it, so no key is guessed); the transition length comes from m_flFOVRate\n");
        ConsoleMsg("P2DS: sprite:   the camera is sampled every frame (round 125: no rate knob any more; the position read is cached, so it is cheap)\n");
        ConsoleMsg("P2DS: sprite:   2 = screen UI mode: the sprite is drawn as a UI image on top of every panel (no camera,\n");
        ConsoleMsg("P2DS: sprite:     no projection, no occlusion), so it also shows in the main menu; drag it with the left button.\n");
        // 第百五十六轮(玩家 m03595): 手感照桌宠的公式 —— 弹簧跟手、松手甩出去、撞边弹、落地压一下.
        ConsoleMsg("P2DS: sprite:     the drag follows a spring (it lags a little and settles), a fast release throws it:"
                   " it falls, bounces off the screen edges and stops with friction; a click (press + release without"
                   " moving) just squashes it. The hit box is the opaque part of the texture, so the panels under its"
                   " transparent margin stay clickable.\n");
        ConsoleMsg("P2DS: sprite:   say [seconds] <text...> = a speech bubble above the sprite (default 6 s, 1..60);"
                   " no text clears it. Works in both modes: in screen UI mode it hangs over the sprite, in world"
                   " mode over the projected sprite. Nothing is saved.\n");
        ConsoleMsg("P2DS: sprite:   layer <0|1> = where the sprite sits in the stack: 1 = under the UI, drawn right before the engine paints the UI panels (default since round 130; the HUD and the pause menu cover it), 0 = on top of every UI (it covers the HUD)\n");
        // 第一百零二轮(玩家 m01953): 恐怖跟随 —— "被看着就冻住, 看不见就贴到你背后"
        ConsoleMsg("P2DS: sprite:   horror <0|1> = freeze while you look at it, teleport behind you (out of sight) when you look away; horror_min / _step / _spread tune it (distance and delay are fixed since round 125), horror_now / _reset for testing; horror_watson = the Sherlock Holmes / Watson off-screen teleport homage (150 units, same distance every time, no delay)\n");
        ConsoleMsg("P2DS: sprite:   reload = re-read vmt/vtf from disk (after editing the files); flip = toggle vertical flip\n");
        ConsoleMsg("P2DS: sprite:   nearmin <0..512> = keep the sprite at least this many units beyond its bounding sphere when drawing (default %.0f, 0 = off). Closer than that it would warp as you turn, so only its drawn position is pushed back - the real position, follow mode and paths are untouched\n", g_SpriteNearMin);
        ConsoleMsg("P2DS: sprite:   alpha <0..100> = base opacity (default %d%%); fade <start> [end] [floor%%] = get fainter as you walk in: full opacity beyond <start> units, down to <floor>%% of it at <end> units (default %.0f -> %.0f, floor %d%%, start 0 = off)\n", g_SpriteOpacity, g_SpriteFadeStart, g_SpriteFadeEnd, g_SpriteFadeFloor);
        ConsoleMsg("P2DS: sprite:   eye <units> = eye height used by the 2D projection (default 64)\n");
        ConsoleMsg("P2DS: sprite:   occ <0|1|glass <0|1>|surface [clear]> = occlusion of the 2D sprite (on by default: world brushes, static props and entities; %d bands, refreshed every frame the view changes and at least every %d ms)\n",
                   P2DS_SPRITE_BANDS_DEF, (int)kOccMaxAgeMs);
        ConsoleMsg("P2DS: sprite:   occ glass 0 makes glass/water/grate block again (round 125: the number of bands, the ray rate and the entity tier are fixed); surface lists every surface the traces have hit\n");
        ConsoleMsg("P2DS: sprite:   probe3d = read only: list the material-system / render-view interface strings this build has, and whether we can get them (nothing installed)\n");
        ConsoleMsg("P2DS: sprite:   rvprobe <list|<slot>|off>> = find the render-view slot that runs once per frame (step 1 of drawing inside the engine 3D pass); list = dump the vtable, a number = put a call counter on that slot, off = restore\n");
    ConsoleMsg("P2DS: sprite:   vtscan [from [to]] = read-only: dump the material-system vtable slots with their first bytes,"
               " so a getter (mov eax,[ecx+d8]; ret) can be spotted without calling anything.\n");
    ConsoleMsg("P2DS: sprite:   vtfields = read-only: for every vtable slot that is a plain member getter, print the member"
               " offset and the value it currently holds (no function is called).\n");
    ConsoleMsg("P2DS: sprite:   vtleaf [from] = read-only: list the vtable slots whose function is a framesless loader"
               " (mov reg,[ecx+d] ... ret), which is what an array+index getter compiles to.\n");
    ConsoleMsg("P2DS: sprite:   wrctx <slot|auto> = call one slot and see whether it hands back the render context; the header math"
               " puts GetRenderContext at slot 117 (IAppSystem 8 + IMaterialSystem 109). A wrong slot may take the process down.\n");
        return;
    }
    if (strcmp(sub, "wrctx") == 0) { WrCtxProbe(nv >= 1 ? A0 : nullptr); return; }
    if (strcmp(sub, "vtscan") == 0) { WrVtScan(nv >= 1 ? A0 : nullptr); return; }   // 第百六十二轮第八批: 只读扫虚表
    if (strcmp(sub, "vtfields") == 0) { WrVtFields(); return; }                        // 第九批: 只读找"成员 getter"
    if (strcmp(sub, "vtleaf") == 0) { WrVtLeaf(nv >= 1 ? A0 : nullptr); return; }         // 第十批: 只读找叶子函数(含数组+下标写法)
    if (strcmp(sub, "rvprobe") == 0) { SpriteRvProbe(nv >= 1 ? A0 : nullptr); return; }
    if (strcmp(sub, "probe3d") == 0) {
        SpriteProbe3D();
        return;
    }
    if (strcmp(sub, "2") == 0) {
        // 第百五十五轮(玩家 m03406): 屏幕 UI 模式. 不需要玩家位置, 所以主菜单里也能开.
        SetSpriteModeAndSave(2);
        ConsoleMsg("P2DS: sprite: screen UI mode - drawn on top of every panel, drag it with the left button\n");
        g_SpriteLoadFailed = false;
        SpriteEnsureTexture();
        return;
    }
    if (strcmp(sub, "1") == 0) {
        SetSpriteModeAndSave(1);
        // 第百五十八轮第二批(玩家 m01108): 有坐标就按坐标来 —— 只有"从没摆过"才放到面前.
        // 第八十二轮那套"离你超过 1200 单位就当过期, 搬回面前"已经删掉: 它会把你自己用
        // at / here / front 填好的位置顶掉. 现在离多远都照坐标画, 看不见就是看不见.
        // 落位统一由 SetSpriteModeAndSave(1) 负责(设置页开关与这条命令共用同一条路).
        ConsoleMsg("P2DS: sprite: drawing ON (pos=(%.1f,%.1f,%.1f), material \"%s\")\n",
                   g_SpritePos[0], g_SpritePos[1], g_SpritePos[2], g_SpriteMat);
        g_SpriteLoadFailed = false;
        SpriteEnsureTexture();
        return;
    }
    if (strcmp(sub, "0") == 0) {
        SetSpriteModeAndSave(0);
        ConsoleMsg("P2DS: sprite: drawing OFF\n");
        return;
    }
    if (_stricmp(sub, "pin") == 0) {
        // 第百五十八轮第二批(玩家 m01108): 用情境记"每张图进图摆一次" —— 不新增存盘格式,
        // 场景文件本来就一图一份(.p2sc)并在进图时自动加载.
        const char* scene = (nv >= 1 && A0 && A0[0]) ? A0 : nullptr;
        ScenePinSpriteForMap(scene);
        return;
    }
    if (_stricmp(sub, "here") == 0) {
        float cam[3];
        if (!p2dmeta::GetLocalPos(&cam[0], &cam[1], &cam[2])) {
            ConsoleMsg("P2DS: sprite: cannot read your position (main menu?)\n");
            return;
        }
        g_SpritePos[0] = cam[0];
        g_SpritePos[1] = cam[1];
        g_SpritePos[2] = cam[2];
        g_SpritePosSet = true;
        ConsoleMsg("P2DS: sprite: placed at your feet (%.1f,%.1f,%.1f)\n",
                   g_SpritePos[0], g_SpritePos[1], g_SpritePos[2]);
        return;
    }
    if (_stricmp(sub, "front") == 0) {
        float dist = 200.0f;
        if (nv >= 1 && A0 && A0[0]) dist = (float)atof(A0);
        if (dist < 16.0f) dist = 16.0f;
        if (dist > 4000.0f) dist = 4000.0f;
        if (!SpritePlaceInFront(dist)) return;
        ConsoleMsg("P2DS: sprite: placed %.0f units ahead (%.1f,%.1f,%.1f)\n",
                   dist, g_SpritePos[0], g_SpritePos[1], g_SpritePos[2]);
        return;
    }
    if (_stricmp(sub, "at") == 0) {
        if (nv < 3) {
            ConsoleMsg("P2DS: sprite: usage: p2ds_sprite at <x> <y> <z>\n");
            return;
        }
        g_SpritePos[0] = (float)atof(A0);
        g_SpritePos[1] = (float)atof(A1);
        g_SpritePos[2] = (float)atof(A2);
        g_SpritePosSet = true;
        ConsoleMsg("P2DS: sprite: placed at (%.1f,%.1f,%.1f)\n",
                   g_SpritePos[0], g_SpritePos[1], g_SpritePos[2]);
        return;
    }
    if (_stricmp(sub, "height") == 0) {
        if (nv < 1) {
            ConsoleMsg("P2DS: sprite: height = %.1f (usage: p2ds_sprite height <units>)\n", g_SpriteHeight);
            return;
        }
        float h = (float)atof(A0);
        if (h < 8.0f) h = 8.0f;
        if (h > 2048.0f) h = 2048.0f;
        g_SpriteHeight = h;
        ConsoleMsg("P2DS: sprite: height = %.1f world units\n", g_SpriteHeight);
        return;
    }
    if (_stricmp(sub, "fov") == 0) {
        if (nv < 1) {
            ConsoleMsg("P2DS: sprite: fov = %.1f (usage: p2ds_sprite fov <30..150>)\n", g_SpriteFov);
            return;
        }
        float f = (float)atof(A0);
        if (f < 30.0f) f = 30.0f;
        if (f > 150.0f) f = 150.0f;
        g_SpriteFov = f;
        ConsoleMsg("P2DS: sprite: fov = %.1f\n", g_SpriteFov);
        return;
    }
    if (_stricmp(sub, "tex") == 0) {
        if (nv < 1 || !A0 || !A0[0]) {
            ConsoleMsg("P2DS: sprite: texture = \"%s\"\n", g_SpriteMat);
            SpriteListTexNames();
            ConsoleMsg("P2DS: sprite:   switch with: p2ds_sprite tex <name>   (full path form: p2ds_sprite mat materials/bag.vmt)\n");
            return;
        }
        char rel[P2DS_SPRITE_MAT_MAX];
        bool asPath = false;
        const bool found = SpriteResolveTexName(A0, rel, sizeof(rel), &asPath);
        snprintf(g_SpriteMat, sizeof(g_SpriteMat), "%s", rel);
        SpriteMakeEngineName(g_SpriteMat, g_SpriteMatEngine, sizeof(g_SpriteMatEngine));
        g_SpriteTexReady = false;
        g_SpriteLoadFailed = false;
        g_SpriteTexW = g_SpriteTexH = 0;
        if (asPath) {
            ConsoleMsg("P2DS: sprite: tex \"%s\" taken as a path, same as mat -> \"%s\", reloading\n", A0, g_SpriteMat);
        } else if (found) {
            ConsoleMsg("P2DS: sprite: tex \"%s\" -> \"%s\", reloading\n", A0, g_SpriteMat);
        } else {
            ConsoleMsg("P2DS: sprite: WARNING: no \"%s.vmt\" under materials/p2ds/ or materials/, trying \"%s\" anyway\n",
                       A0, g_SpriteMat);
        }
        SpriteEnsureTexture();      // 立刻装载, 结果直接打在控制台
        return;
    }
    if (_stricmp(sub, "mat") == 0) {
        if (nv < 1 || !A0 || !A0[0]) {
            ConsoleMsg("P2DS: sprite: material = \"%s\" (usage: p2ds_sprite mat materials/bag.vmt)\n", g_SpriteMat);
            return;
        }
        snprintf(g_SpriteMat, sizeof(g_SpriteMat), "%s", A0);
        SpriteMakeEngineName(g_SpriteMat, g_SpriteMatEngine, sizeof(g_SpriteMatEngine));
        g_SpriteTexReady = false;
        g_SpriteLoadFailed = false;
        g_SpriteTexW = g_SpriteTexH = 0;
        ConsoleMsg("P2DS: sprite: material -> \"%s\" (engine name \"%s\"), reloading\n",
                   g_SpriteMat, g_SpriteMatEngine);
        SpriteEnsureTexture();
        return;
    }
    if (_stricmp(sub, "reload") == 0) {
        g_SpriteTexReady = false;
        g_SpriteTexW = 0;
        g_SpriteTexH = 0;
        g_SpriteTexMode[0] = 0;
        g_SpriteLoadFailed = false;
        ConsoleMsg("P2DS: sprite: reloading \"%s\" ...\n", g_SpriteMat);
        SpriteEnsureTexture();       // 立刻试一次, 结果直接打在控制台
        return;
    }
    if (_stricmp(sub, "flip") == 0) {
        g_SpriteFlip = !g_SpriteFlip;
        g_SpriteLoadFailed = false;
        g_SpriteTexReady = false;
        g_SpriteTexW = 0;
        g_SpriteTexH = 0;
        ConsoleMsg("P2DS: sprite: vertical flip = %s (reloading)\n", g_SpriteFlip ? "on" : "off");
        SpriteEnsureTexture();
        return;
    }
    if (_stricmp(sub, "eye") == 0) {
        if (nv < 1) {
            ConsoleMsg("P2DS: sprite: eye = %.1f (eye height above your feet; usage: p2ds_sprite eye <units>)\n", g_SpriteEye);
            return;
        }
        float e = (float)atof(A0);
        if (e < 0.0f)   e = 0.0f;
        if (e > 128.0f) e = 128.0f;
        g_SpriteEye = e;
    ConsoleMsg("P2DS: sprite: eye height = %.1f (fallback; the engine's own eye height is used whenever it is available)\n", g_SpriteEye);
        return;
    }
    if (_stricmp(sub, "occ") == 0) {
        // 遮挡的运行时开关/参数(不写进 settings.cfg, 故意做成每次进游戏重来).
        const char* what = (nv >= 1) ? A0 : nullptr;
        if (!what || !what[0]) {
            ConsoleMsg("P2DS: sprite: occlusion = %s (bands %d/%d, %s, %d trace(s) so far, %d unchanged frame(s) skipped, iface=%p)%s\n",
                       g_SpriteOcc ? "on" : "off", g_SpriteBandCount, g_SpriteBandsWanted,
                       SpriteOccRateText(), g_SpriteOccCalls, g_SpriteOccSkips, g_SpriteTrace,
                       g_SpriteOccDisable ? "  (DISABLED after an exception)" : "");
            ConsoleMsg("P2DS: sprite: occlusion entities = %d: %s\n", g_SpriteOccEnt, SpriteOccEntName());
            ConsoleMsg("P2DS: sprite: occlusion is refreshed at least every %d ms even when you stand still "
                       "(moving props still occlude, dropped props stop occluding)\n", (int)kOccMaxAgeMs);
            ConsoleMsg("P2DS: sprite: occlusion transparent surfaces = %s, other players = %s (%d transparent hit(s)), trace mask 0x%X\n",
                       g_SpriteOccGlass ? "pass through" : "block",
                       g_SpriteOccPlayers ? "block" : "pass through",
                       g_SpriteOccTransHits, g_SpriteTraceMask);
            ConsoleMsg("P2DS: sprite: occlusion last hit: \"%s\" flags 0x%04X surfaceProps %d contents 0x%X -> %s\n",
                       g_SpriteOccLastSurf, g_SpriteOccLastFlags, g_SpriteOccLastProps, g_SpriteOccLastContents,
                       (g_SpriteOccLastVerdict == 1) ? "transparent" : ((g_SpriteOccLastVerdict == 0) ? "opaque" : "nothing hit yet"));
            ConsoleMsg("P2DS: sprite: usage: p2ds_sprite occ <0|1|glass <0|1>|surface [clear]>\n");
            return;
        }
        if (_stricmp(what, "glass") == 0) {
            g_SpriteOccGlass = (nv >= 2 && A1) ? (atoi(A1) != 0) : !g_SpriteOccGlass;
            SpriteRecalcTraceMask();
            ConsoleMsg("P2DS: sprite: transparent surfaces -> %s (trace mask 0x%X)\n",
                       g_SpriteOccGlass ? "do not block" : "block", g_SpriteTraceMask);
            return;
        }
        if (_stricmp(what, "surface") == 0) {
            if (nv >= 2 && A1 && _stricmp(A1, "clear") == 0) {
                g_SpriteOccSurfCount   = 0;
                g_SpriteOccLastSurf[0] = 0;
                g_SpriteOccLastVerdict = -1;
                g_SpriteOccTransHits   = 0;
                ConsoleMsg("P2DS: sprite: occlusion surface history cleared\n");
                return;
            }
            ConsoleMsg("P2DS: sprite: occlusion surfaces hit on this map (%d, up to 16):\n", g_SpriteOccSurfCount);
            for (int i = 0; i < g_SpriteOccSurfCount; ++i) {
                ConsoleMsg("P2DS: sprite:   [%d] \"%s\" flags 0x%04X surfaceProps %d -> %s\n", i,
                           g_SpriteOccSurf[i].name, g_SpriteOccSurf[i].flags, g_SpriteOccSurf[i].props,
                           (g_SpriteOccSurf[i].verdict == 1) ? "transparent, passes"
                                                             : ((g_SpriteOccSurf[i].verdict == 0) ? "opaque, blocks" : "unknown, blocks"));
            }
            if (g_SpriteOccSurfCount == 0) {
                ConsoleMsg("P2DS: sprite:   (nothing hit yet - no occlusion trace has struck a surface since the map loaded)\n");
            }
            return;
        }
        g_SpriteOcc = (atoi(what) != 0);
        ConsoleMsg("P2DS: sprite: occlusion = %s\n", g_SpriteOcc ? "on" : "off");
        return;
    }
    if (_stricmp(sub, "layer") == 0) {
        // 第百一十七轮(玩家 m04235): 精灵压在所有 UI 上 -> 挪到引擎 UI 之前画.
        if (nv < 1 || !A0 || !A0[0]) {
            ConsoleMsg("P2DS: sprite: layer = %d (%s)\n", g_SpriteLayer, SpriteLayerName());
            ConsoleMsg("P2DS: sprite:   paint modes this build calls: 0x%X (UIPANELS %s)\n",
                       g_PaintModesSeen, (g_PaintModesSeen & PAINT_UIPANELS) ? "yes" : "not yet");
            ConsoleMsg("P2DS: sprite: usage: p2ds_sprite_layer <0|1>  (1 = under the UI just before "
                       "PAINT_UIPANELS (default since round 130; the HUD and the pause menu cover it), "
                       "0 = on top of every UI)\n");
            return;
        }
        const int v = (atoi(A0) != 0) ? 1 : 0;
        g_SpriteLayer = v;
        g_SpriteDrawnThisPass = false;
        const char* extra = (v == 0)
            ? "  (the sprite covers the engine HUD again)"
            : "  (default: drawn right before the engine paints PAINT_UIPANELS, so the HUD and the pause menu cover it)";
        ConsoleMsg("P2DS: sprite: layer -> %d (%s)%s\n", g_SpriteLayer, SpriteLayerName(), extra);
        return;
    }
    // ---- 第一百零二轮(玩家 m01953): 恐怖跟随(SCP-173 / 哭泣天使) ----------------
    if (_stricmp(sub, "horror") == 0) {
        if (nv < 1 || !A0 || !A0[0]) {
            ConsoleMsg("P2DS: sprite: horror = %d (%s), dist %.0f -> min %.0f (current %.0f), "
                       "step %.2f, delay %.2fs, spread %.0f deg, moves %d, last tick: %s\n",
                       g_SpriteHorror,
                       g_SpriteHorror ? "ON - frozen while you watch, teleports behind you when you look away" : "off",
                       g_SpriteHorrorDist, g_SpriteHorrorMinDist, g_SpriteHorrorCur,
                       g_SpriteHorrorStep, g_SpriteHorrorDelay, g_SpriteHorrorSpread, g_SpriteHorrorMoves,
                       g_SpriteHorrorSeen ? "in view" : "out of view");
    ConsoleMsg("P2DS: sprite: usage: p2ds_sprite horror <0|1>  (or p2ds_sprite_horror on|off)\n");
            return;
        }
        const int on = (atoi(A0) != 0) ? 1 : 0;
        g_SpriteHorror        = on;
        g_SpriteHorrorSeen    = false;
        g_SpriteHorrorTick0   = 0;
        g_SpriteHorrorStarted = false;
        g_SpriteHorrorCur     = 0.0f;
        if (on) {
            if (g_SpriteFollow != 0) {
                g_SpriteFollow      = 0;
                g_SpriteFollowOffOk = true;
                ConsoleMsg("P2DS: sprite: follow OFF (horror takes over)\n");
            }
            if (!g_SpritePosSet) SpritePlaceInFront(200.0f);
            ConsoleMsg("P2DS: sprite: horror ON - it freezes while you look at it; look away and it teleports %.0f units "
                       "behind you, closing in %.0f%% every move down to %.0f\n",
                       g_SpriteHorrorDist, (1.0f - g_SpriteHorrorStep) * 100.0f, g_SpriteHorrorMinDist);
        } else {
            ConsoleMsg("P2DS: sprite: horror OFF (it stays where it is)\n");
        }
        return;
    }
    if (_stricmp(sub, "horror_min") == 0) {
        if (nv < 1 || !A0 || !A0[0]) {
            ConsoleMsg("P2DS: sprite: horror min dist = %.0f (usage: p2ds_sprite horror_min <8..1000>)\n", g_SpriteHorrorMinDist);
            return;
        }
        float m = (float)atof(A0);
        if (m < 8.0f)    m = 8.0f;
        if (m > 1000.0f) m = 1000.0f;
        if (m > g_SpriteHorrorDist) m = g_SpriteHorrorDist;
        g_SpriteHorrorMinDist = m;
        ConsoleMsg("P2DS: sprite: horror min dist = %.0f (it never comes closer than this)\n", g_SpriteHorrorMinDist);
        return;
    }
    if (_stricmp(sub, "nearmin") == 0) {
        if (nv < 1 || !A0 || !A0[0]) {
            ConsoleMsg("P2DS: sprite: near limit = %.0f units beyond its bounding sphere, %d frame(s) pushed back "
                       "(usage: p2ds_sprite nearmin <0..512>, 0 = off)\n", g_SpriteNearMin, g_SpriteNearClamps);
            return;
        }
        float m = (float)atof(A0);
        if (m < 0.0f)   m = 0.0f;
        if (m > 512.0f) m = 512.0f;
        g_SpriteNearMin = m;
        if (m <= 0.0f) {
            ConsoleMsg("P2DS: sprite: near limit OFF - it can come right up to you (and will warp when it does)\n");
        } else {
            ConsoleMsg("P2DS: sprite: near limit = %.0f units beyond its bounding sphere - closer than that it is only "
                       "pushed back for drawing, its real position does not move\n", g_SpriteNearMin);
        }
        return;
    }
    if (_stricmp(sub, "alpha") == 0) {
        if (nv < 1 || !A0 || !A0[0]) {
            ConsoleMsg("P2DS: sprite: opacity = %d%% (usage: p2ds_sprite alpha <0..100>)\n", g_SpriteOpacity);
            return;
        }
        int a = atoi(A0);
        if (a < 0)   a = 0;
        if (a > 100) a = 100;
        g_SpriteOpacity = a;
        ConsoleMsg("P2DS: sprite: opacity = %d%%%s\n", g_SpriteOpacity,
                   (a == 0) ? " (invisible - use 1..100 to see it again)" : "");
        return;
    }
    if (_stricmp(sub, "fade") == 0) {
        // 三个都可省略: 不带参只打印; 1 个参数 = 只改起点; 2 个 = 起点 + 终点; 3 个 = 再改最淡保留量
        if (nv < 1 || !A0 || !A0[0]) {
            ConsoleMsg("P2DS: sprite: near fade: full opacity beyond %.0f units, fading from %.0f down to %.0f, "
                       "never below %d%% of %d%% (usage: p2ds_sprite fade <start> [end] [floor%%], start 0 = off)\n",
                       g_SpriteFadeStart, g_SpriteFadeStart, g_SpriteFadeEnd, g_SpriteFadeFloor, g_SpriteOpacity);
            return;
        }
        float f0 = (float)atof(A0);
        if (f0 < 0.0f)   f0 = 0.0f;
        if (f0 > 2000.0f) f0 = 2000.0f;
        float f1 = g_SpriteFadeEnd;
        if (nv >= 2 && A1 && A1[0]) {
            f1 = (float)atof(A1);
            if (f1 < 0.0f)    f1 = 0.0f;
            if (f1 > 2000.0f) f1 = 2000.0f;
        }
        int fl = g_SpriteFadeFloor;
        if (nv >= 3 && A2 && A2[0]) {
            fl = atoi(A2);
            if (fl < 0)   fl = 0;
            if (fl > 100) fl = 100;
        }
        if (f0 > 0.0f && f1 >= f0) f1 = (f0 > 8.0f) ? (f0 - 8.0f) : 0.0f;
        g_SpriteFadeStart = f0;
        g_SpriteFadeEnd   = f1;
        g_SpriteFadeFloor = fl;
        if (f0 <= 0.0f) {
            ConsoleMsg("P2DS: sprite: near fade OFF - opacity stays at %d%% at any distance\n", g_SpriteOpacity);
        } else {
            ConsoleMsg("P2DS: sprite: near fade: %.0f%% up to %.0f units, then down to %d%% of it at %.0f units and closer\n",
                       (float)g_SpriteOpacity, g_SpriteFadeStart, g_SpriteFadeFloor, g_SpriteFadeEnd);
        }
        return;
    }
    if (_stricmp(sub, "horror_step") == 0) {
        if (nv < 1 || !A0 || !A0[0]) {
            ConsoleMsg("P2DS: sprite: horror step = %.2f (distance multiplier per move; usage: p2ds_sprite horror_step <0.05..1>)\n",
                       g_SpriteHorrorStep);
            return;
        }
        float s = (float)atof(A0);
        if (s < 0.05f) s = 0.05f;
        if (s > 1.0f)  s = 1.0f;
        g_SpriteHorrorStep = s;
        ConsoleMsg("P2DS: sprite: horror step = %.2f (%s)\n", g_SpriteHorrorStep,
                   (g_SpriteHorrorStep >= 0.999f) ? "it keeps the same distance" : "it closes in every move");
        return;
    }
    if (_stricmp(sub, "horror_spread") == 0) {
        if (nv < 1 || !A0 || !A0[0]) {
            ConsoleMsg("P2DS: sprite: horror spread = %.0f deg (usage: p2ds_sprite horror_spread <0..90>)\n", g_SpriteHorrorSpread);
            return;
        }
        float a = (float)atof(A0);
        if (a < 0.0f)  a = 0.0f;
        if (a > 90.0f) a = 90.0f;
        g_SpriteHorrorSpread = a;
        ConsoleMsg("P2DS: sprite: horror spread = %.0f deg (0 = always straight behind you)\n", g_SpriteHorrorSpread);
        return;
    }
    if (_stricmp(sub, "horror_now") == 0) {
        // 只是把"看不见多久了"清零: 真正的位移仍然要等你转开视线(否则你正看着它就跳走, 破功)
        if (!g_SpriteHorror) {
            g_SpriteHorror = 1;
            ConsoleMsg("P2DS: sprite: horror was off -> switched it on first\n");
        }
        if (!g_SpritePosSet) SpritePlaceInFront(200.0f);
        g_SpriteHorrorTick0 = 0;
        ConsoleMsg("P2DS: sprite: horror: delay cleared - it moves on the next frame you are not looking at it\n");
        return;
    }
    if (_stricmp(sub, "horror_reset") == 0) {
        g_SpriteHorrorCur     = 0.0f;
        g_SpriteHorrorStarted = false;
        g_SpriteHorrorMoves   = 0;
        g_SpriteHorrorTick0   = 0;
        ConsoleMsg("P2DS: sprite: horror: distance reset to %.0f, move counter cleared\n", g_SpriteHorrorDist);
        return;
    }
    if (_stricmp(sub, "horror_watson") == 0) {
        // 第一百零二轮之二(玩家 m02055 澄清): 致敬《福尔摩斯》里华生"出画就瞬移"那个 bug ——
        // 不逼近、不惊吓: 只要他不在画面里, 就直接挪到你背后 150 单位, 你一回头他就在那儿.
        // 上下限相等 + step 1 = 每次都是同一个距离, 只有你把他落下(超过 1.25 倍)时才再追一次.
        g_SpriteHorror        = 1;
        g_SpriteHorrorDist    = 150.0f;
        g_SpriteHorrorMinDist = 150.0f;
        g_SpriteHorrorStep    = 1.0f;
        g_SpriteHorrorDelay   = 0.0f;
        g_SpriteHorrorSpread  = 50.0f;
        g_SpriteHorrorSeen    = false;
        g_SpriteHorrorTick0   = 0;
        g_SpriteHorrorStarted = false;
        g_SpriteHorrorCur     = 0.0f;
        if (g_SpriteFollow != 0) {
            g_SpriteFollow      = 0;
            g_SpriteFollowOffOk = true;
            ConsoleMsg("P2DS: sprite: follow OFF (horror takes over)\n");
        }
        if (!g_SpritePosSet) SpritePlaceInFront(200.0f);
        ConsoleMsg("P2DS: sprite: horror: Watson mode (Sherlock Holmes off-screen teleport homage) - "
                   "%.0f units behind you, no closing in, no delay\n", g_SpriteHorrorDist);
        return;
    }
    if (_stricmp(sub, "follow") == 0) {
        // 第九十八轮(玩家 m01187): 跟随模式. 无参数 = 打印当前设置.
        if (nv < 1 || !A0 || !A0[0]) {
            ConsoleMsg("P2DS: sprite: follow = %d (%s), dist = %.0f, smoothing = %.1f/s\n",
                       g_SpriteFollow,
                       (g_SpriteFollow == 1) ? "always in front" :
                       (g_SpriteFollow == 2) ? "companion (fixed offset)" :
                       (g_SpriteFollow == 3) ? "only when hidden / too far" : "off",
                       g_SpriteFollowDist, g_SpriteFollowSmooth);
            ConsoleMsg("P2DS: sprite: usage: p2ds_sprite follow <0|1|2|3>  (0 off, 1 in front, 2 companion, 3 rescue)\n");
            return;
        }
        int m = atoi(A0);
        if (m < 0) m = 0;
        if (m > 3) m = 3;
        g_SpriteFollow      = m;
        g_SpriteFollowOffOk = (m != 2);      // 切到同伴模式时重新量一次偏移
        if (m > 0 && g_SpriteHorror) {        // 第一百零二轮: 两个模式抢同一个坐标, 开一个就关另一个
            g_SpriteHorror = 0;
            ConsoleMsg("P2DS: sprite: horror OFF (follow takes over)\n");
        }
        g_SpriteFollowTick0 = 0;
        if (m > 0) {
            if (!g_SpritePosSet) SpritePlaceInFront(g_SpriteFollowDist);  // 没摆过就没东西可跟
            ConsoleMsg("P2DS: sprite: follow ON, mode %d (%s), dist %.0f\n", m,
                       (m == 1) ? "in front" : (m == 2) ? "companion" : "rescue", g_SpriteFollowDist);
        } else {
            ConsoleMsg("P2DS: sprite: follow OFF (the sprite stays where it is)\n");
        }
        return;
    }
    if (_stricmp(sub, "follow_snap") == 0) {
        g_SpriteFollowSmooth = 0.0f;
        ConsoleMsg("P2DS: sprite: follow smoothing off (snaps to the target every frame)\n");
        return;
    }
    ConsoleMsg("P2DS: sprite: unknown subcommand \"%s\" (try p2ds_sprite with no args)\n", sub);
}

// ---- 第九十七轮: p2ds_sprite_* 一堆独立命令 ----------------------------------
// 每个子命令都有自己的顶层命令(玩家 m01079: "多写一点 不怕繁琐"). 这些函数只做参数搬运,
// 所以以后改逻辑只改上面那一处 SpriteDispatch, 不会出现两份行为不一致的实现.
static void SpriteRun(const char* sub, int nv, const char* a0, const char* a1) {
    const char* v[8];
    v[0] = a0;
    v[1] = a1;
    for (int i = 2; i < 8; ++i) v[i] = nullptr;
    SpriteDispatch(sub, nv, v);
}

// 通用转发: 命令自己后面有几个参数就搬几个
#define P2DS_SPRITE_FWD(fn, subname)                                          \
    void fn(const CCommand& args) {                                           \
        const char* v[8];                                                     \
        int nv = args.ArgC() - 1;                                             \
        if (nv < 0) nv = 0;                                                   \
        if (nv > 8) nv = 8;                                                   \
        for (int i = 0; i < 8; ++i) v[i] = nullptr;                           \
        for (int i = 0; i < nv; ++i) v[i] = args.Arg(1 + i);                   \
        SpriteDispatch(subname, nv, v);                                       \
    }

// 固定参数转发: 命令名本身就说明了参数(比如 p2ds_sprite_live_on = p2ds_sprite live 1)
#define P2DS_SPRITE_FIXED(fn, subname, arg0)                                  \
    void fn(const CCommand& args) {                                           \
        (void)args;                                                           \
        SpriteRun(subname, 1, arg0, nullptr);                                  \
    }

P2DS_SPRITE_FWD(CmdSpriteOn,        "1")
P2DS_SPRITE_FWD(CmdSpriteOff,       "0")
P2DS_SPRITE_FWD(CmdSpriteUi,        "2")
P2DS_SPRITE_FWD(CmdSpriteFront,     "front")
P2DS_SPRITE_FWD(CmdSpriteHere,      "here")
P2DS_SPRITE_FWD(CmdSpriteAt,        "at")
P2DS_SPRITE_FWD(CmdSpritePin,       "pin")
P2DS_SPRITE_FWD(CmdSpriteHeight,    "height")
P2DS_SPRITE_FWD(CmdSpriteFov,       "fov")
P2DS_SPRITE_FWD(CmdSpriteEye,       "eye")
P2DS_SPRITE_FWD(CmdSpriteLive,      "live")
P2DS_SPRITE_FWD(CmdSpriteCvars,     "cvars")
P2DS_SPRITE_FWD(CmdSpriteZoom,      "zoom")
P2DS_SPRITE_FIXED(CmdSpriteZoomOn,  "zoom",     "1")
P2DS_SPRITE_FIXED(CmdSpriteZoomOff, "zoom",     "0")
P2DS_SPRITE_FWD(CmdSpriteEngProj,      "engproj")
P2DS_SPRITE_FWD(CmdSpriteEngProjProbe, "engproj_probe")
P2DS_SPRITE_FWD(CmdSpriteTex,       "tex")
P2DS_SPRITE_FWD(CmdSpriteMat,       "mat")
P2DS_SPRITE_FWD(CmdSpriteReload,    "reload")
P2DS_SPRITE_FWD(CmdSpriteFlip,      "flip")
P2DS_SPRITE_FWD(CmdSpriteStance,    "stance")
P2DS_SPRITE_FWD(CmdSpritePoly,      "poly")
P2DS_SPRITE_FWD(CmdSpriteOcc,       "occ")
P2DS_SPRITE_FWD(CmdSpriteLayer,     "layer")

P2DS_SPRITE_FIXED(CmdSpriteLiveOn,   "live", "1")
P2DS_SPRITE_FIXED(CmdSpriteLiveOff,  "live", "0")
P2DS_SPRITE_FIXED(CmdSpriteEngProjOn,  "engproj", "1")
P2DS_SPRITE_FIXED(CmdSpriteEngProjOff, "engproj", "0")
P2DS_SPRITE_FIXED(CmdSpritePolyOn,   "poly", "1")
P2DS_SPRITE_FIXED(CmdSpritePolyOff,  "poly", "0")
P2DS_SPRITE_FIXED(CmdSpriteOccOn,    "occ",  "1")
// 第九十八轮: 跟随模式(玩家 m01187). follow_on 与 follow_front 是同义名, 玩家不用记数字.
P2DS_SPRITE_FWD(CmdSpriteFollow,           "follow")
P2DS_SPRITE_FWD(CmdSpriteFollowSnap,       "follow_snap")
P2DS_SPRITE_FIXED(CmdSpriteFollowOn,        "follow", "1")
P2DS_SPRITE_FIXED(CmdSpriteFollowOff,       "follow", "0")
P2DS_SPRITE_FIXED(CmdSpriteFollowFront,     "follow", "1")
P2DS_SPRITE_FIXED(CmdSpriteFollowCompanion, "follow", "2")
P2DS_SPRITE_FIXED(CmdSpriteFollowRescue,    "follow", "3")
// 第一百零二轮: 恐怖跟随(SCP-173 / 哭泣天使)
P2DS_SPRITE_FWD(CmdSpriteHorror,           "horror")
P2DS_SPRITE_FWD(CmdSpriteHorrorMin,        "horror_min")
P2DS_SPRITE_FWD(CmdSpriteHorrorStep,       "horror_step")
P2DS_SPRITE_FWD(CmdSpriteHorrorSpread,     "horror_spread")
P2DS_SPRITE_FWD(CmdSpriteHorrorNow,        "horror_now")
P2DS_SPRITE_FWD(CmdSpriteHorrorReset,      "horror_reset")
P2DS_SPRITE_FWD(CmdSpriteHorrorWatson,     "horror_watson")
P2DS_SPRITE_FIXED(CmdSpriteHorrorOn,       "horror", "1")
P2DS_SPRITE_FIXED(CmdSpriteHorrorOff,      "horror", "0")

P2DS_SPRITE_FIXED(CmdSpriteOccOff,   "occ",  "0")
// 纯状态: 不带任何参数, 与 p2ds_sprite 空参数完全一致
void CmdSpriteStatus(const CCommand& args) { (void)args; SpriteDispatch(nullptr, 0, nullptr); }


void CmdSpriteList(const CCommand& args);      // 定义在命令表后面(它要遍历那张表)
void CmdSpriteDiag(const CCommand& args);

// 命令表: 名字 / 分派用的子命令名(nullptr = 不带子命令) / 回调 / 一行说明 / 创建出来的对象
struct SpriteSubCmdDef {
    const char*      name;
    const char*      sub;
    FnCommandCallback fn;
    const char*      help;
    ConCommand*      cmd;
};

SpriteSubCmdDef g_SpriteSubCmds[] = {
    { "p2ds_sprite_on",        "1",         &CmdSpriteOn,        "draw the sprite on (placed in front only when no position was ever set)",            nullptr },
    { "p2ds_sprite_off",       "0",         &CmdSpriteOff,       "stop drawing the sprite",                                                              nullptr },
    { "p2ds_sprite_ui",        "2",         &CmdSpriteUi,        "screen UI mode: a UI image (no camera) on top of every panel, visible in the main menu, draggable", nullptr },
    { "p2ds_sprite_status",    nullptr,     &CmdSpriteStatus,    "print the whole sprite state (same as p2ds_sprite with no arguments)",                  nullptr },
    { "p2ds_sprite_diag",      nullptr,     &CmdSpriteDiag,      "status + convar dump + a live sample + m_vecViewOffset, all in one go (bug hunting)",   nullptr },
    { "p2ds_sprite_list",      nullptr,     &CmdSpriteList,      "list every p2ds_sprite_* command with a one-line description",                            nullptr },
    { "p2ds_sprite_front",     "front",     &CmdSpriteFront,     "p2ds_sprite_front [dist] - place the sprite dist units ahead (default 200)",             nullptr },
    { "p2ds_sprite_at",        "at",        &CmdSpriteAt,        "p2ds_sprite_at <x> <y> <z> - place the sprite at a world position (z = feet)",            nullptr },
    { "p2ds_sprite_pin",       "pin",       &CmdSpritePin,       "p2ds_sprite_pin [scene] - remember the sprite's position for this map (a scene named 'sprite'), put back once on every map load", nullptr },
    { "p2ds_sprite_height",    "height",    &CmdSpriteHeight,    "p2ds_sprite_height <units> - sprite height in world units (8..2048)",                    nullptr },
    { "p2ds_sprite_fov",       "fov",       &CmdSpriteFov,       "p2ds_sprite_fov <30..150> - fov used while the manual projection is live",               nullptr },
    { "p2ds_sprite_eye",       "eye",       &CmdSpriteEye,       "p2ds_sprite_eye <units> - fallback eye height when the live value is unavailable",       nullptr },
    { "p2ds_sprite_live",      "live",      &CmdSpriteLive,      "p2ds_sprite_live <0|1> - read the real eye height and fov (crouch / zoom follow)",       nullptr },
    { "p2ds_sprite_cvars",     "cvars",     &CmdSpriteCvars,     "print what ICvar really has for fov / fov_desired / cl_fov",                             nullptr },
    { "p2ds_sprite_zoom",      "zoom",      &CmdSpriteZoom,      "p2ds_sprite_zoom <0|1> - follow the engine's zoom state (m_iFOV) in the projection",           nullptr },
    { "p2ds_sprite_engproj",    "engproj",    &CmdSpriteEngProj,   "p2ds_sprite_engproj <0|1> - let the engine's debug overlay project the sprite (camera, fov, crouch, +zoom all come from it)", nullptr },
    { "p2ds_sprite_engproj_probe", "engproj_probe", &CmdSpriteEngProjProbe, "p2ds_sprite_engproj_probe - print where the engine puts the sprite's feet and head on screen (sanity check)", nullptr },
    { "p2ds_sprite_mat",       "mat",       &CmdSpriteMat,       "p2ds_sprite_mat <vmt path> - switch the material and reload it",                          nullptr },
    { "p2ds_sprite_tex",       "tex",       &CmdSpriteTex,       "p2ds_sprite_tex <name> - switch the texture by short name (materials/p2ds/<name>.vmt, else materials/<name>.vmt); no name = list",  nullptr },
    { "p2ds_sprite_reload",    "reload",    &CmdSpriteReload,    "re-read the vmt/vtf from disk (after editing the files)",                                nullptr },
    { "p2ds_sprite_flip",      "flip",      &CmdSpriteFlip,      "toggle the vertical flip and reload",                                                    nullptr },
    { "p2ds_sprite_stance",    "stance",    &CmdSpriteStance,    "p2ds_sprite_stance <upright|camera> - upright stands on the ground, camera tilts",        nullptr },
    { "p2ds_sprite_poly",      "poly",      &CmdSpritePoly,      "p2ds_sprite_poly <0|1> - real trapezoids (on) or banded rectangles (off)",               nullptr },
    { "p2ds_sprite_occ",       "occ",       &CmdSpriteOcc,       "p2ds_sprite_occ <0|1|glass <0|1>|surface [clear]> - occlusion of the 2D sprite; glass 1 = transparent surfaces (glass, water, grates) do not block",                       nullptr },
    { "p2ds_sprite_layer",     "layer",     &CmdSpriteLayer,     "p2ds_sprite_layer <0|1> - 1 = under the UI just before PAINT_UIPANELS (default since round 130), 0 = on top of every UI", nullptr },
    { "p2ds_sprite_follow",           "follow",        &CmdSpriteFollow,           "p2ds_sprite_follow [0|1|2|3] - make the sprite follow you (0 off, 1 in front, 2 companion, 3 rescue)", nullptr },
    // 第一百零二轮(玩家 m01953): 恐怖跟随(SCP-173 / 哭泣天使) —— 看着冻住, 看不见就贴到你背后
    { "p2ds_sprite_horror",            "horror",        &CmdSpriteHorror,           "p2ds_sprite_horror [0|1] - freeze while watched, teleport behind you when you look away", nullptr },
    { "p2ds_sprite_horror_watson",     "horror_watson", &CmdSpriteHorrorWatson,     "Sherlock Holmes homage: it stays exactly 150 units behind you and only teleports when you lose sight of it", nullptr },
};

const int g_SpriteSubCmdCount = (int)(sizeof(g_SpriteSubCmds) / sizeof(g_SpriteSubCmds[0]));

// 遍历命令表: 创建 + 注册 / 注销 / 释放. Init 与 Shutdown 各调一次, 免得在两个文件里抄 40 行.
void SpriteRegisterSubCmds(void* cvar) {
    if (!cvar || !RegisterConCommand || !g_RealConCmdVTable) return;
    int made = 0;
    for (int i = 0; i < g_SpriteSubCmdCount; ++i) {
        SpriteSubCmdDef& e = g_SpriteSubCmds[i];
        if (e.cmd) continue;
        e.cmd = new ConCommand(e.name, e.fn, e.help, FCVAR_NONE);
        *(void**)e.cmd = g_RealConCmdVTable;
        RegisterConCommand(cvar, e.cmd);
        ++made;
    }
}

void SpriteUnregisterSubCmds(void* cvar) {
    if (!cvar || !UnregisterConCommand) return;
    for (int i = 0; i < g_SpriteSubCmdCount; ++i) {
        SpriteSubCmdDef& e = g_SpriteSubCmds[i];
        if (!e.cmd) continue;
        UnregisterConCommand(cvar, e.cmd);
    }
}

void SpriteDeleteSubCmds(void) {
    for (int i = 0; i < g_SpriteSubCmdCount; ++i) {
        delete g_SpriteSubCmds[i].cmd;
        g_SpriteSubCmds[i].cmd = nullptr;
    }
}

// p2ds_sprite_list: 把命令表里的每一条一口气列出来(玩家 m01079 要的就是这个)
void CmdSpriteList(const CCommand& args) {
    (void)args;
    ConsoleMsg("P2DS: sprite: %d top-level commands (each one is the same as p2ds_sprite <sub>)\n", g_SpriteSubCmdCount);
    for (int i = 0; i < g_SpriteSubCmdCount; ++i) {
        ConsoleMsg("P2DS: sprite:   %-22s %s\n", g_SpriteSubCmds[i].name, g_SpriteSubCmds[i].help);
    }
}

// p2ds_sprite_diag: 精灵出问题时一条命令把能查的都打出来(状态 / ConVar / 实时采样 / 眼睛高度).
void CmdSpriteDiag(const CCommand& args) {
    (void)args;
    ConsoleMsg("P2DS: sprite: ==== diag: status ====\n");
    SpriteDispatch(nullptr, 0, nullptr);
    ConsoleMsg("P2DS: sprite: ==== diag: convar (fov candidates) ====\n");
    SpriteConVarDiag();
    ConsoleMsg("P2DS: sprite: ==== diag: live sample (read now, not the cached 30 Hz value) ====\n");
    SpriteSampleLive();
    ConsoleMsg("P2DS: sprite: live=%d -> eye=%.1f (source: %s), fov=%.1f from %s [fov=%.1f fov_desired=%.1f cl_fov=%.1f]\n",
               g_SpriteLive ? 1 : 0, g_SpriteEyeOff, SpriteEyeSourceName(),
               g_SpriteFovLive, g_SpriteFovSrc, g_SpriteCvFov, g_SpriteCvDesired, g_SpriteCvClFov);
    {
        float vo[3] = { 0.0f, 0.0f, 0.0f };
        const bool ok = p2dmeta::GetLocalViewOffset(vo);
        ConsoleMsg("P2DS: sprite: GetLocalViewOffset -> %s (%.1f, %.1f, %.1f)   [z = eye height above your feet]\n",
                   ok ? "ok" : "NOT FOUND", vo[0], vo[1], vo[2]);
    }
    ConsoleMsg("P2DS: sprite: ==== diag: datamap fields (absolute offsets, pred first) ====\n");
    p2dmeta::DumpPlayerFields("fov");
    p2dmeta::DumpPlayerFields("duck");
    p2dmeta::DumpPlayerFields("view");
    ConsoleMsg("P2DS: sprite: ==== diag: end (if the sprite is invisible check vis=..., then p2ds_sprite_occ_off) ====\n");
}

#undef P2DS_SPRITE_FWD
#undef P2DS_SPRITE_FIXED

// p2ds_sprite 本体保留: 老写法 p2ds_sprite <sub> 仍然可用.
void CmdSprite(const CCommand& args) {
    const char* v[8];
    const char* sub = (args.ArgC() >= 2) ? args.Arg(1) : nullptr;
    // 第百五十六轮: say 要整段文本, 不能按空格拆成 8 个参数 —— 直接从 ArgS 取原文.
    if (sub && _stricmp(sub, "say") == 0) {
        // ArgS 会不会带命令名随引擎版本而变(与 p2ds_wait 同一条教训), 所以按词找 say:
        // 找到就取它之后, 找不到就把整串当文本.
        const char* raw = args.ArgS();
        const char* after = raw ? raw : "";
        const char* p = after;
        while (p && *p) {
            const char* tok = p;
            while (*p && *p != ' ' && *p != '\t') ++p;
            const size_t len = (size_t)(p - tok);
            while (*p == ' ' || *p == '\t') ++p;
            after = p;
            if (len == 3 && _strnicmp(tok, "say", 3) == 0) break;
        }
        SpriteSaySet(after);
        return;
    }
    int nv = args.ArgC() - 2;
    if (nv < 0) nv = 0;
    if (nv > 8) nv = 8;
    for (int i = 0; i < 8; ++i) v[i] = nullptr;
    for (int i = 0; i < nv; ++i) v[i] = args.Arg(2 + i);
    SpriteDispatch(sub, nv, v);
}

