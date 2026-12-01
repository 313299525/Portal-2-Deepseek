// ---- 接口对象 ----
void* g_Surface     = nullptr;   // ISurface
void* g_InputSystem = nullptr;   // IInputSystem
void* g_Panel       = nullptr;   // IPanel (被 Hook)
void* g_EngineClient = nullptr;  // IVEngineClient (say 聊天输出用)
void* g_EngineServer = nullptr;  // IEngineServer (SayText2 聊天输出用)
void* g_HudChat      = nullptr;  // CHudChat 面板(DeepSeek 角色发言用)

// ---- ISurface 函数指针 ----
FnDrawSetColor       DrawSetColor       = nullptr;
FnDrawFilledRect     DrawFilledRect     = nullptr;
FnDrawLine           DrawLine           = nullptr;
FnDrawSetTextFont    DrawSetTextFont    = nullptr;
FnDrawSetTextColor   DrawSetTextColor   = nullptr;
FnDrawSetTextureFile DrawSetTextureFile = nullptr;
FnDrawSetTextureRGBA DrawSetTextureRGBA = nullptr;
FnDrawSetTexture     DrawSetTexture     = nullptr;
FnDrawGetTextureSize DrawGetTextureSize = nullptr;
FnDrawTexturedRect   DrawTexturedRect   = nullptr;
FnIsTextureIDValid   IsTextureIDValid   = nullptr;
FnCreateNewTextureID CreateNewTextureID = nullptr;
FnDrawColoredCircle  DrawColoredCircle  = nullptr;
FnDrawColoredText    DrawColoredText    = nullptr;

// ---- 字体/scheme ----
void*                 g_SchemeMgr = nullptr;
void*                 g_Scheme    = nullptr;
FnGetIScheme          GetIScheme  = nullptr;
FnGetFont             GetFont     = nullptr;
FnGetFontTall         GetFontTall = nullptr;

// ---- 其他 ----
FnGetCursorPosition   GetCursorPosition = nullptr;
FnIsButtonDown        IsButtonDownOrig = nullptr;
FnGetScreenSize       GetScreenSize     = nullptr;
FnClientCmd           ClientCmd         = nullptr;
FnClientCmd           ExecuteClientCmd  = nullptr;   // 虚表 104, 无 FCVAR 检查(供 <<C:>> 执行 map 等受保护命令)
FnChatPrintf          ChatPrintf        = nullptr;
FnUserMessageBegin    UserMessageBegin  = nullptr;
FnMessageEnd          MessageEnd        = nullptr;
FnGetLocalPlayer      GetLocalPlayerFn  = nullptr;
FnPanelPaintTraverse  OriginalPaintTraverse = nullptr;
FnPanelGetName        PanelGetName      = nullptr;

HFont          g_Font        = 0;
HFont          g_FontDefault = 0;         // 基准字体 DefaultFixedOutline
int            g_FontBaseTall = 0;        // 基准字体的字高(像素, 与分辨率无关)
float          g_UIScale     = 1.0f;      // UI 缩放(当前字体字高 / 基准字高)
int            g_IconTexture = -1;
bool           g_Hooked      = false;
ULONGLONG g_LastIconTryTick = 0;   // 图标重传节流

// ---- VMT Hook 数据 ----
// 第百二十六轮: 补丁副本不再放 DLL 堆 —— 引擎每次会话切换都会把本插件卸掉重装,
// 而 Unload() 里那段清理不会被调用, 堆上的副本随 DLL 一起消失, 引擎单例的 vptr
// 就指向已释放的内存(整套 VGUI 从那一刻起从坏内存里取函数指针).
// 现在副本走 VirtualAlloc 的进程内存并永不释放, 详见 P2dsUi_09_Hooks.inc 的 P2dsVmtPatch.
uintptr_t**                  g_PanelBase    = nullptr;
uintptr_t*                   g_PanelVtable  = nullptr;   // 补丁前的原始 vtable(还原用)
int                          g_PanelVtableSize = 0;

// ---- IEngineVGui::Paint 每帧绘制钩子(治本: 不依赖面板重绘, 每帧必画) ----
// 索引 14 = SAR Portal 2 9568 实测(Win; 15 是 Linux 值), 与其余已验证索引同源.
// 引擎每帧按绘制阶段调用(模式 = PAINT_UIPANELS/PAINT_INGAMEPANELS/PAINT_CURSOR
// 位组合), 画在 OriginalPaint 之后天然置顶. 验证门控: 前 3 次调用只计数不绘制,
// 模式参数越界则判定版本漂移并永久回退面板绘制路径(遵守"禁猜索引"铁律).
#define IDX_ENGINEVGUI_PAINT      14
#define PAINT_UIPANELS            (1 << 0)
#define PAINT_INGAMEPANELS        (1 << 1)
#define PAINT_CURSOR              (1 << 2)
#define PAINT_MODE_VALID_MASK     (PAINT_UIPANELS | PAINT_INGAMEPANELS | PAINT_CURSOR)

typedef void (__thiscall* FnEngineVGuiPaint)(void*, int);

void*                        g_EngineVGui       = nullptr;   // IEngineVGui (VEngineVGui001)
uintptr_t**                  g_EngineVGuiBase   = nullptr;
uintptr_t*                   g_EngineVGuiVtable = nullptr;   // 补丁前的原始 vtable(还原用)
FnEngineVGuiPaint            g_OriginalEngineVGuiPaint = nullptr;
bool                         g_EngineVGuiHooked = false;

int  g_PaintHookCalls = 0;        // Paint 钩子累计调用次数
bool g_PaintHookSawUi = false;    // 见过 PAINT_UIPANELS 模式的调用
bool g_PaintHookBad   = false;    // 模式参数越界(槽位不是 Paint) -> 永久回退面板绘制
bool g_PaintVerified  = false;    // 已验证 -> 绘制走 Paint 每帧路径
int  g_PaintMode      = 0;        // 0=auto(默认) 1=强制面板绘制路径 2=强制 Paint 路径(诊断逃生阀)

// ---- 第百一十七轮(玩家 m04235): 世界精灵的绘制层级 ----
//   0 = 盖在所有引擎 UI 上面(HUD / 菜单 / 暂停 / 控制台)
//   1 = 在引擎画 PAINT_UIPANELS 之前画, 让引擎的界面压住它(默认)
// 第百三十轮第二批(玩家 m07028 实测定案): 1 = 能看见且被 HUD 压住, 所以默认 = 1; 走的是 layer 0 那条
// 已证明能上屏的 StartDrawing -> 画 -> FinishDrawing 括号路径, 只是时机挪到 PAINT_UIPANELS 之前.
// 兜底: 若 HUD 又出问题 -> p2ds_sprite_layer 0(看得见, 但盖在所有 UI 上面).
// layer 2 / 3 两档实验(第百二十四 ~ 百三十轮)实测不可用/看不见, 已在清理死代码时删除.
int  g_SpriteLayer         = 1;

// 第百三十五轮(2026-11-29, 玩家要求): 精灵开关改成可持久化的布尔值 —— 设置页的开关和
// p2ds_sprite 1|0 共用这一份状态, 由 LoadSettings / SaveSettings 读写 settings.cfg.
// 定义必须早于 05_Settings(它先读这行), 所以从 14_Sprite.inc 挪到这里.
bool g_SpriteOn            = false;
// 第百五十五轮(2026-11-30, 玩家 m03406 "屏幕UI模式"): 第三种状态 —— 2 = 当屏幕 UI 画,
// 不读相机 / 不做投影 / 不进遮挡, 所以主菜单里也看得见, 还能用鼠标拖.
// 模式本身跟 0|1 走同一条 settings.cfg 行; 屏幕坐标不落盘(玩家: "不写cfg 或者之后再改").
bool g_SpriteUiMode        = false;
bool g_SpriteUiPosSet      = false;   // 拖过之后就固定在那儿, 否则每帧回右上角
int  g_SpriteUiX           = 0, g_SpriteUiY = 0;
int  g_SpriteUiW           = 0, g_SpriteUiH = 0;
bool g_SpriteUiDragging    = false;
int  g_SpriteUiDragOffX    = 0, g_SpriteUiDragOffY = 0;
// 第百五十八轮: 世界精灵的坐标与"摆过没有"也上移到这里 —— 05_Settings 的 SetSpriteModeAndSave(1)
// 要读 g_SpritePosSet 才决定要不要放到面前, 而 05 比 14_Sprite 早(与上面 g_SpriteOn 同一个原因).
bool  g_SpritePosSet       = false;
float g_SpritePos[3]       = { 0.0f, 0.0f, 0.0f };

// 第百五十六轮(2026-11-30, 玩家 m03595): 屏幕 UI 精灵的手感 —— 拖拽改成过阻尼弹簧跟手,
// 松手按甩动速度抛出去(重力 + 屏幕四边反弹 + 落地摩擦), 落地与点击时压一下(Q 弹).
// 参数全部照桌宠 dsh-pet 0.4.9 的 shared-core.js / motion.js 抄, 见 docs\待办与搁置.md §2.50.
bool  g_SpriteUiFlying     = false;
float g_SpriteUiVelX       = 0.0f, g_SpriteUiVelY = 0.0f;   // px/s(逻辑像素, 与 S() 同一坐标)
bool  g_SpriteUiPress      = false;   // 左键正按在精灵上(还没到拖动阈值也算)
int   g_SpriteUiPressX     = 0, g_SpriteUiPressY = 0;
bool  g_SpriteUiPressMoved = false;
bool       g_SpriteUiSquash      = false;
ULONGLONG  g_SpriteUiSquashStart = 0;
float      g_SpriteUiSquashDepth = 0.55f;

// 纹理的不透明包围盒(纹理像素坐标): 解码时顺手统计一次, 命中判定只用这块 —— 精灵压在面板上时,
// 透明边不该把下面的按钮吃掉. x1 <= x0 表示未知(引擎装载那条路拿不到像素), 按整张算.
int g_SpriteAlphaX0 = 0, g_SpriteAlphaY0 = 0, g_SpriteAlphaX1 = 0, g_SpriteAlphaY1 = 0;

// 世界精灵上一帧画出来的屏幕矩形: 说话气泡要挂在它头顶. tick 用来判断这份矩形是否还新鲜.
int       g_SpriteWorldX0 = 0, g_SpriteWorldY0 = 0, g_SpriteWorldX1 = 0, g_SpriteWorldY1 = 0;
ULONGLONG g_SpriteWorldRectTick = 0;

// 说话气泡: p2ds_sprite say <文本>(第百五十六轮). 文本本身不落盘, 到点自己消失.
char      g_SpriteSayText[512] = {0};
ULONGLONG g_SpriteSayHideAt    = 0;
bool g_InEnginePaintCall   = false;   // 正在执行 IEngineVGui::Paint 的 Original(含引擎自己的面板遍历)
bool g_SpriteDrawnThisPass = false;   // 本轮精灵已在引擎 UI 之前画过 -> UiFrameTick 不再画第二次
int  g_PaintModesSeen      = 0;       // 见过的 Paint 模式位(诊断: 这个 build 到底调不调 INGAMEPANELS)

// ---- 第百二十八轮: 我们的引擎钩子总闸(诊断/逃生阀) ----
// 玩家 m06020 "问题仍在": 第百二十七轮已经把精灵画回最上面(layer 0), 并且禁止在引擎
// 绘制回合里创建/上传纹理, 主菜单与控制台依旧坏. 那一局的日志里精灵纹理一次都没创建
// (paint=1 但没有半句 "occlusion bands ready"), 所以精灵那条线不是元凶; 剩下两种可能:
// 我们自己的绘制其它部分, 或者更早一次会话留在引擎状态里的破坏. 缺口就是"到底是不是我们":
//   p2ds_ui_status 0 -> 把三处钩子(IPanel::PaintTraverse / IEngineVGui::Paint / CInput 的
//   GetButtonBits)全部摘掉并还原 vtable, 之后我们一帧都不画; 菜单这时恢复正常 = 是我们;
//   依旧坏 = 不是钩子(或已被破坏的状态不会自己恢复).
//   p2ds_ui_status 1 -> 原样装回(换图/重启都会回到开启状态).
bool g_UiHooksEnabled = true;

// 第百二十九轮: 钩子照挂、但一笔不画(p2ds_ui_status 2). 玩家实测 C/D 都好、AB 全坏,
// 说明损坏要么来自钩子本身, 要么来自钩子里的绘制 —— 这一个开关把两者切开.
bool g_UiDrawingEnabled = true;

// 第百二十九轮: "引擎正在重建自己 VGUI"的窗口截止时刻. 三种时刻会打这个点: 换关(LevelInit /
// LevelShutdown)、分辨率变化、插件重装(引擎每次换场景都会把我们卸掉再装回来). 在这之前我们
// 一笔都不画 —— 这一拍里开 StartDrawing/FinishDrawing 会把整个 VGUI 会话弄坏(实测).
// 打点与判定见 P2dsUi_09_Hooks.inc 的 UiHoldDrawing / UiDrawingHeld.
DWORD g_UiHoldUntil = 0;

// ---- StartDrawing/FinishDrawing 运行时解析状态 ----
FnStartDrawing  g_StartDrawing    = nullptr;
FnFinishDrawing g_FinishDrawing   = nullptr;
bool            g_BracketResolved = false;   // 已解析并验证可用
bool            g_BracketFailed   = false;   // 解析结果经 SEH 判定不可用: 不再重试
int             g_BracketFaults   = 0;       // 括号抛异常的累计次数(到上限才永久关)
long long       g_BracketRetryAtUs = 0;      // 抛过异常后的静默期截止(QPC 微秒)
long long       g_LastResolveUs   = 0;       // 解析重试节流(QPC 微秒)
FnIsPaused      IsPausedFn        = nullptr; // IVEngineClient::IsPaused(86, SAR 9568)
// IsPaused(86) 槽位运行时校准状态(2026-08-23): 逐样本比对后才信任(见 IsPauseActive)
bool g_PauseSlotBad      = false;   // 样本矛盾 -> 槽位不可信, 永久回退
bool g_PauseSlotVerified = false;   // 至少一次单人暂停样本一致(诊断)
int  g_PauseSlotSamples  = 0;       // 一致样本计数(诊断)
int  g_PauseSlotMismatch = 0;       // 连续不一致计数(>=3 才判坏: 防加载过渡瞬态误杀,
                                    // 用户实测 13 万样本仅 1 次瞬态不一致就误判过)
// cl_paused ConVar(合作暂停第三信号, 2026-08-23): 暂停菜单打开时引擎置 1,
// 恢复置 0——不依赖面板重绘, 静止菜单也不会过期
ConVar* g_ClPausedVar = nullptr;
// 合作"菜单打开"检测状态(2026-08-23 用户关键信息: 合作模式按 Esc 只打开选项
// 悬浮菜单, 游戏并不暂停——引擎 paused/cl_paused 对"菜单是否打开"无效, 只有
// 开发者彻底暂停才置位. 因此合作判定检测"菜单打开"而非"暂停")
bool      g_CoopMenuOpen = false;     // 锁存: 菜单当前打开(面板出现时置位)
long long g_CoopMenuPollUs = 0;       // 面板存活探测节流(QPC 微秒)
// IEngineVGui::IsGameUIVisible(虚表 2, SAR 9568): 诊断用(观察它与 Esc 菜单的关系)
typedef bool (__thiscall* FnIsGameUIVisible)(void*);
FnIsGameUIVisible g_IsGameUIVisibleFn = nullptr;
// 解析失败诊断(最近一次尝试的结果; p2ds_ui_status 打印, 定位用户版本扫描失败原因):
//   1 = x86 解码遇到未知指令 2 = 候选不足 3 = 顺序/边界校验失败 4 = 前置条件缺失
int g_ResolveFailCode = 0;
int g_ResolveStarts   = 0;   // 最近一次扫描到的压栈分类候选数(仅诊断)
int g_ResolveFins     = 0;   // 最近一次扫描到的无压栈候选数(仅诊断)
bool g_BracketCandsLogged = false;   // 候选清单只打印一次(防重试刷屏)

// ---- 控制台命令 ----
void*                     g_pCVar              = nullptr;
void*                     g_RealConCmdVTable   = nullptr;
FnRegisterConCommand      RegisterConCommand   = nullptr;
FnUnregisterConCommand    UnregisterConCommand = nullptr;
FnFindCommandBase         FindCommandBase      = nullptr;   // ICvar::FindCommandBase(13), 截图用探测命令是否存在
ConCommand*               g_CmdOpenUI          = nullptr;
ConCommand*               g_CmdStatus          = nullptr;
ConCommand*               g_CmdChatClear       = nullptr;
ConCommand*               g_CmdHistory         = nullptr;
ConCommand*               g_CmdScreenshot      = nullptr;   // p2ds_screenshot [name](唯一命令, 别名已全部取消)
ConCommand*               g_CmdSnap            = nullptr;   // p2ds_snap: 调用看图模式"截图并发送"(2026-08-23)
ConCommand*               g_CmdExit            = nullptr;   // p2ds_exit: 学 sar_exit 的安全自卸载(2026-08-24)
ConCommand*               g_CmdWait            = nullptr;   // p2ds_wait <秒> <指令...>: 延迟执行控制台指令(2026-08-24)
ConCommand*               g_CmdHold            = nullptr;   // p2ds_hold <秒> <+/->命令: 持续按键状态(2026-08-24)
ConCommand*               g_CmdStop            = nullptr;   // p2ds_stop: 停止输出/结束自动游玩(2026-08-24)
ConCommand*               g_CmdVoiceStart      = nullptr;   // +p2ds_voice: 按住说话开始录音(2026-11-14, 与官方 +voicerecord 无关)
ConCommand*               g_CmdVoiceStop       = nullptr;   // -p2ds_voice: 松开结束录音并上传识别(2026-11-14)
ConCommand*               g_CmdFetch           = nullptr;   // p2ds_fetch <url> | p2ds_fetch 0|1: 让 AI 读网页 / 开关(2026-11-14; 第百二十轮起开关也走这条命令)
ConCommand*               g_CmdColor           = nullptr;   // p2ds_color <0..359|颜色单词>: 直接改界面配色(第六十四轮, 2026-11-15)
ConCommand*               g_CmdSprite          = nullptr;   // p2ds_sprite: 世界坐标精灵测试(第七十三轮, 玩家自备的 bag.vmt)
ConCommand*               g_CmdPath            = nullptr;   // p2ds_path: 精灵路线(录制/手点/回放); 第百三十二轮从 p2ds_sprite 里独立出来
ConCommand*               g_CmdPathUi          = nullptr;
ConCommand*               g_CmdPathPanel       = nullptr;   // 第百五十三轮: p2ds_path_panel, 与 p2ds_path_ui 同一个回调(玩家 m03028)
ConCommand*               g_CmdInputIsDown     = nullptr;   // p2ds_input_isdown: 手动装/卸 IsButtonDown 钩子(默认不装, 首测崩过, 见 docs §2.23 第四/五轮)   // p2ds_path_ui: 路线编辑器(开发者 UI, 主菜单/暂停里开); 第百三十三轮
ConCommand*               g_CmdPrecache         = nullptr;   // p2ds_precache: 问引擎认不认一个模型/材质名字(第七十九轮, 2026-11-29 从 p2ds_precache_model 改名)
ConCommand*               g_CmdCrashNow        = nullptr;   // p2ds_crashnow: 立刻写一份现场报告/minidump(第七十轮, 用来验证黑匣子管道)
ConCommand*               g_CmdWelcome         = nullptr;   // p2ds_welcome [reset]: 手动弹出欢迎页面(第百四十二轮, 方便调试)

// ---- p2ds_hold 持续状态队列(2026-08-24) ----
// p2ds_hold <秒> <+/->命令: 立即执行带符号命令(无符号自动补 '+'), 游戏模拟时间
// 到达秒数后执行相反符号命令(如 +forward -> 1s 后 -forward; 输入 -forward 则
// 先松开、到期再按下). 计时只累计"模拟中"的墙钟时间(g_Simulating 门控,
// PollHoldQueue 每帧取 QPC 增量)——**暂停不计时**, 因此是真实游戏时间
// (玩家要求: "受暂停影响, 真实向前走一秒").
#define P2DS_HOLD_MAX 8
struct PendingHold {
    long long elapsedUs;    // 已累计的模拟时间(微秒); **可为负 = 延迟开始**
                            // (瞬时动作同批重复时串行排开: 新条目从 -延迟 起计,
                            // 到 0 的瞬间才真正按下(见 pressed), PollHoldQueue 只按
                            // elapsedUs < durationUs 就不释放, 负值自然继续等)
    long long durationUs;   // 目标持续(微秒)
    char cmd[64];           // 基础命令名(无符号, 如 "forward"); **空串 = 纯计时
                            // 占位(<<A:wait>>): 到期只出队不执行按键, 观察循环
                            // 把"hold 全部结束"当作截图时机(等 N 毫秒立即截图)
    bool releaseOnStart;    // true = 输入带 '-': 开始执行 -xxx, 到期执行 +xxx
    bool pressed;           // 2026-08-29: 按下动作是否已执行——无延迟条目在
                            // QueueHold 入队时立即按下并置 true; 延迟条目(串行
                            // 连写)等 elapsedUs 从负到 0 的瞬间才按下(否则两条
                            // jump 同时在时刻 0 按下, 延迟失去意义, 仍只跳一次)
    float sx, sy, sz;       // 2026-08-29+: 条目生效时刻的本地坐标(撞墙检测基准)
    bool  hasStartPos;      // 基准坐标已记录(GetLocalPos 可用时)
    bool  blocked;          // 2026-08-29+: 撞墙/被挡(移动命令按住期间位移不足,
                            // 提前释放, 剩余时长不白等; 见 PollHoldQueue)
};
PendingHold g_HoldQueue[P2DS_HOLD_MAX];
int g_HoldCount = 0;
long long g_HoldLastUs = 0;   // 上次 PollHoldQueue 时刻(QPC; 每帧更新, 暂停期间也更新)
char g_HoldBlockedCmd[64] = {0};   // 2026-08-29+: 本批动作中撞墙被挡的移动命令名
                                   // (AutoPlayWatchStart 清空; 截图回传时附加
                                   // [撞墙提示] 给 AI, 见 PollPendingScreenshot/
                                   // PollVisionStep 的 msg 拼装)
int  g_HoldBlockedCount = 0;   // 2026-08-29+: 本批撞墙累计次数(AutoPlayWatchStart
                               // 清零)——连续多次被挡 = 卡死在角落/缝隙, 回传提示
                               // 升级为"停止移动尝试, 报告并等待玩家"

// ---- 跨轮"原地未动"检测(v0.6.0, 2026-11-14 用户实测: 角色卡在角落反复撞墙) ----
// 为什么: g_HoldBlockedCount 每批动作开始就被 AutoPlayWatchStart 清零, 而 AI 通常
// 一轮只发一个移动动作 -> 计数永远停在 1, AppendBlockedHint 里 "x3 判定卡死" 那条
// 分支永远走不到. 玩家实测日志: round 7/8 的 pos 一模一样 (-1152.00,4279.97),
// forward 每次 "moved 0.0 units", AI 却在原地反复 W/D. 这里改成按**轮**统计:
// 一批里发过移动动作、截图时水平位移仍 < 24 单位 = 这一轮白跑, 连续 2/4 轮就把
// 回传提示升级(见 AppendBlockedHint / PollPendingScreenshot).
int   g_StuckRounds = 0;        // 连续"原地未动"的轮数(有位移就归零)
bool  g_BatchHadMove = false;   // 本批是否发过移动动作(W/S/A/D; 截图时用完清零)
float g_WatchStartX = 0.0f;     // 本批开始时的本地坐标(截图时用来算水平位移)
float g_WatchStartY = 0.0f;
float g_WatchStartZ = 0.0f;
bool  g_WatchStartValid = false;

// ---- 关卡描述后台写入(2026-08-29) ----
// 首次加载/目录被清时 116 个描述文件需要重建——同步写会被 Windows Defender
// 逐个扫描新写入文件, plugin_load 卡约 1 秒(用户实测: 首次加载卡 1 秒,
// 之后 "116 kept" 秒进, 根因就是写文件); 改为后台分帧写(每帧 4 个, 见
// PollLevelWrite), 加载瞬间返回, 写入摊到约 30 帧完成. Update Prompts 仍
// 同步写(用户点按钮等结果, 见 ReleaseLevelDescriptions(sync)).
bool g_LevelWritePending = false;   // 有缺失文件待后台补写
int  g_LevelWriteNext = 0;          // 下一个待写索引(推进式, 幂等)
int  g_LevelWriteWritten = 0;       // 统计(完成时打印)
int  g_LevelWriteKept = 0;
int  g_LevelWriteFailed = 0;

// 引擎内部命令缓冲函数 Cbuf_AddText(2026-08-24, p2ds_exit 安全卸载用):
// ExecuteClientCmd 在部分版本同步执行, 从插件回调栈上触发 plugin_unload 会在
// FreeLibrary 后返回已卸载代码 = 崩溃(用户实测); Cbuf_AddText 只把文本写进引擎
// 命令缓冲, 由引擎自己的帧循环执行, 栈上没有任何插件代码. 见 ResolveCbufAddText.
typedef void (__cdecl* FnCbufAddText)(int slot, const char* text, int tickDelay);
FnCbufAddText g_CbufAddText = nullptr;
bool          g_ExitViaCbuf = false;   // p2ds_exit 已走引擎命令缓冲(无需轮询)

// ---- 自动游玩模式(2026-08-24 一键开关) ----
// g_AutoPlay = 模式开启(ConVar p2ds_autoplay, **运行时开关不持久化**——每次
// 载入插件都从普通模式开始, 2026-08-24 用户要求): 强制 Flash 模型(自带看图,
// 玩家无法更改)、独立 conv_autoplay_* 会话(开启时自动清空)、玩家发首句后输入全程锁定;
// g_AutoPlayLoop = 首句已发、循环进行中(输入锁定);
// 观察回环: 模型输出结束 -> 1.5 秒无移动(或等 p2ds_hold 全部结束) -> 自动截图 ->
// 系统消息给 AI 继续操作; 玩家 Stop 按钮 / p2ds_stop 命令 / 模型 <<C:p2ds_stop>>
// 结束自动游玩(恢复原模型与普通历史, 解锁输入).
bool g_AutoPlay = false;
bool g_AutoPlayLoop = false;
char g_AutoPlayPrevModel[128] = {0};   // 开启前的模型, 退出时恢复(不写 cfg)
bool g_DevMode = false;      // 开发者手动回合制(2026-08-29): 由控制台开关
                             // **p2ds_devmode 0/1 控制(默认 0=关, 运行时不持久化,
                             // 每次载入插件默认关闭)**——曾按玩家名自动检测(含
                             // "我是个昵称-hello"), 用户要求改为显式开关;
                             // 开启后 autoplay 的自动观察暂停: AI 回复完不再
                             // 自动截图回传, 回复(含动作行)显示给玩家, 输入
                             // 不锁定, 等玩家发下一条消息继续(手动回合制,
                             // 方便逐步调试 AI 操作).
// 第九十二轮(2026-11-18): <<CMD:>> Windows shell 开关. 由 p2ds_allowcmd 控制,
// **默认 0=关且不持久化**(每次载入插件回到关, 用户要求). 只有玩家能打开;
// AI 在普通模式下试图改它会被 FileAgent::DoExec 拒掉(开发者模式例外).
bool g_AllowCmd = false;
bool g_AutoWatchPending = false;   // 输出结束后观察中(1.5 秒静止 / 等 hold 结束)
long long g_AutoWatchUs = 0;       // 观察开始时刻(QPC)
char g_AutoWatchMeta[512] = {0};   // 观察起始本地玩家元数据(比较判断是否移动)
bool g_NoAskAfterStop = false;     // 模型 <<C:p2ds_stop>> 已触发停止(2026-08-24+):
                                   // 本回复处理完不再追问/显示——否则 StopAutoPlay
                                   // 后 autoLoop=false 但工具轮次 >0, 仍会多追问
                                   // 一轮, 玩家看到停止后 AI 又回了一条
                                   // (消费点: PollChat; 残留由玩家下次提问清除)
bool g_AutoWatchHoldSeen = false;  // 观察期间曾见 hold 挂起(等它全部结束再截图)
bool g_AutoShotPending = false;    // 静止条件满足 -> 等截图完成 -> 发消息给 AI
bool g_AutoShotVision  = false;    // (v0.6.0 起不再置真: 自动游玩改成单跳看图, 本变量留作旧流程标记)

// ---- 玩家插话(v0.6.0, 2026-11-14 用户要求): 自动游玩中也能问"你为什么这么做" ----
// 以前 g_AutoPlayLoop 恒真 -> ChatBusy() 恒真 -> 回车被吞 + 输入框禁用, 玩家看着
// 角色卡在角落里一直撞墙却一句也问不出来, 只能 Stop 掉整个自动游玩. 现在回车
// 走 AskInterject(): 空闲就立刻发, 请求在途/等截图就排队, 本轮落地后由
// PollQueuedInterject() 发出去(两函数见 AskDeepSeek 之后)
char g_InterjectBuf[4096] = {0};   // 排队中的玩家插话(空 = 没有)
// ---- v0.6.0 autoplay 进度 HUD(自动游玩期间屏幕顶部的一条状态) ----
// 为什么: 自动游玩时模型回复不进浮层, 动作也只是画面上一闪而过的变化 ——
// 玩家分不清插件是在思考、在走、还是已经卡死(用户反馈「根本不知道它在干什么」).
// 纯本地绘制: 不花 token, 不写盘, 截图窗口期自动隐藏.
bool g_AutoHud = true;                     // 是否显示(g_AutoPlay && g_AutoPlayLoop 时画)
int  g_AutoRound = 0;                      // 本次自动游玩已执行的动作批数
char g_AutoHudCmds[256] = {0};             // 最近一批动作的 ASCII 命令串(W 2000  turn -90)
ULONGLONG g_AutoThinkStart = 0;            // 本轮请求发出时刻(HUD 显示思考耗时)

// ---- p2ds_exit 延迟卸载状态(2026-08-24) ----
// 学 SAR 的 sar_exit: 绝不在命令回调里直接卸载(回调栈还在本 DLL 内, 卸载即崩),
// 只记录目标插件编号与到期时刻, 由 PollExitUnload 每帧轮询(时间制, 多路调用幂等),
// 到期后把 "plugin_unload N" 排进引擎命令缓冲——引擎在它自己的命令处理循环里
// 调用我们的 Unload()(内部走 p2dsui::Shutdown 还原 hook/命令/cvar), 栈是干净的.
bool      g_ExitPending      = false;
int       g_ExitUnloadIndex  = -1;      // 待卸载的插件编号(-1 = 无)
long long g_ExitDeadlineUs   = 0;       // 到期时刻(QueryPerformanceCounter 微秒)

// ---- p2ds_wait 延迟执行队列(2026-08-24) ----
// p2ds_wait <秒> <指令...>: 秒可为小数(0.01~600); 指令从原始参数流(ArgS, 保留
// 引号)里剥掉秒数 token 后原样取回——因此指令带空格也无需加引号. 到期后经
// ExecuteClientCmd(虚表 104)缓冲执行, 与其它插件命令同通道.
#define P2DS_WAIT_MAX      8      // 同时挂起的最大条数(超了拒绝并提示)
#define P2DS_WAIT_CMD_LEN  512    // 与 CCommand::COMMAND_MAX_LENGTH / <<C:>> 上限一致
struct PendingWait {
    long long deadlineUs;         // 到期时刻(QPC 微秒)
    char cmd[P2DS_WAIT_CMD_LEN];
};
PendingWait g_WaitQueue[P2DS_WAIT_MAX];
int g_WaitCount = 0;
ConVar*                   g_VarModel           = nullptr;
ConVar*                   g_VarKey             = nullptr;
ConVar*                   g_VarThinking        = nullptr;
ConVar*                   g_VarSearch          = nullptr;
ConVar*                   g_VarFrames          = nullptr;   // p2ds_frames: 每轮额外重挂最近 N 轮截图(v0.6.0)
ConVar*                   g_VarUnlockPlayers   = nullptr;   // p2ds_unlockplayers: 开发者指令(第七十二轮; 第百一十五轮起 0/1, 默认 0, 不持久化)
ConVar*                   g_VarPaintMode       = nullptr;   // 绘制路径逃生阀(诊断用, 不持久化)
ConVar*                   g_VarAutoPlay        = nullptr;   // p2ds_autoplay: 一键自动游玩开关(2026-08-24, 持久化)
ConVar*                   g_VarDevMode         = nullptr;   // p2ds_devmode: 开发者手动回合制开关(2026-08-29, 运行时不持久化)
ConVar*                   g_VarAllowCmd        = nullptr;   // p2ds_allowcmd: <<CMD:>> shell 开关(第九十二轮, 默认 0=关, 运行时不持久化)
ConVar*                   g_VarTts             = nullptr;   // p2ds_tts: 语音朗读开关(v0.4.0, 默认关, 持久化)
ConVar*                   g_VarTtsVolume       = nullptr;   // p2ds_tts_volume: 朗读音量 0-100(v0.4.0, 默认 100)
ConVar*                   g_VarUiColor         = nullptr;   // p2ds_uicolor: 界面配色色相 0-359(第六十三轮, 默认 230 蓝)
ConVar*                   g_VarUiTone          = nullptr;   // p2ds_uitone: 界面配色浓淡 0-100(第六十五轮, 默认 50)
ConVar*                   g_VarTtsVoice        = nullptr;   // p2ds_tts_voice: 发音人 stella/tide(v0.4.0, 默认 stella)
ConVar*                   g_VarTtsMaxChars     = nullptr;   // p2ds_tts_max_chars: 单次朗读计费字符上限(v0.5.0, 默认 300)
ConVar*                   g_VarAsr             = nullptr;   // p2ds_asr: 语音输入总开关(v0.5.0, 默认 1)
ConVar*                   g_VarAsrSend         = nullptr;   // p2ds_asr_send: 识别完是否直接发送(v0.5.0, 默认 1)
ConVar*                   g_VarAsrMaxSec       = nullptr;   // p2ds_asr_max_sec: 单次最长录音秒数(v0.5.0, 默认 60)
ConVar*                   g_VarAsrBox          = nullptr;   // p2ds_asrbox: 语音输入悬浮框开关(v0.5.0, 默认 1)
ConVar*                   g_VarLevelBrief      = nullptr;   // p2ds_levelbrief: 首问附带关卡要点(v0.5.0, 默认 1)
ConVar*                   g_VarVoiceKey        = nullptr;   // p2ds_voice_key: 说话热键绑定名(v0.5.0, 空 = 未绑定, 持久化)
void*                     g_RealConVarVTable   = nullptr;   // 游戏真实 ConVar 主虚表
void*                     g_RealConVarVTable2  = nullptr;   // ConVar 内部 IConVar 虚表

// ---- 输入状态 ----
bool s_WasLButtonDown = false;
HWND s_GameWindow     = nullptr;

// ---- 游戏状态(由插件回调驱动) ----
bool g_InLevel    = false;   // 是否在关卡内
bool g_Simulating = false;   // 是否正在模拟(暂停 = false)
char g_CurLevelName[96] = {0};   // 当前地图名(对话元数据用; 主菜单为空)

// ---- 关卡要点(v0.5.0, 2026-11-14; 顶部卡片已取消, 只留控制台回声 + 首问附带) ----
// 数据来源: 构建期内嵌的 assets\level_description\*.txt(kP2dsLevelFiles, 116 条).
// 2026-11-14 用户反馈: 进关时顶部那张卡片装不下整段流程(一行就远超卡片宽度),
// 屏幕上只剩噪声 —— 整块取消, 屏幕上不再出现任何关卡文字; 本关要点仍在"第一次
// 提问"时附给 AI(L2), 控制台也打一份供翻看.
bool      g_LevelBrief = true;        // p2ds_levelbrief: 本关第一次提问自动附带要点
char      g_LevelLogLevel[96] = {0};  // 已把要点回声到控制台的地图名(每关一次)
char      g_LevelBriefLevel[96] = {0};// 已附带过要点的地图名(同一关只附带一次)
// 第八十六轮: 附带那一刻的 p2dshist::TurnsDropped() 快照(-1 = 还没附过). 快照一变
// 说明"附了描述的那一轮已经滚出内存窗口", 此时必须再附一份, 否则模型整段描述丢失.
int       g_LevelBriefMark = -1;
ULONGLONG g_PauseSeenTick = 0;   // 最近一次绘制到暂停菜单面板的时刻(暂停判定辅助)

// (2026-08-23 用户规定: 多人模式大厅(mp_coop_lobby_*)不再特判——一律按普通
//  地图处理, 按钮显示完全走 IsPauseActive 判定, 与单人一致; 原 IsLobbyMap
//  特判已整体移除, 勿再加回)

// 前向声明: 合作"菜单打开"判定(定义在依赖声明之后, 见下方同名函数)
bool CoopMenuOpenNow();

// 前向声明: 输入块钩子(定义在 12_ChatInput.inc; 10_Commands.inc 的 p2ds_ui_status 0|1 要用,
// 而 10 在 12 之前被包含 —— 声明与定义都在同一个匿名命名空间里, 不会 LNK2001)
void InstallInputBlock();
bool InstallInputButtonBlock(bool force = false);
void UninstallInputButtonBlock();
void EnsureMouseHook();      // 窗口过程被换掉就重新包一层(第百三十三轮 m08730 之后)
void UninstallInputBlock();

// IsPaused 槽位候选(第百一十六轮): 实机日志里 86 在单人关卡校准中必定失配
// ("P2DS: WARNING: IsPaused slot mismatch in single player, disabled"), 而 public/
// cdll_int.h:212 里 IsPaused 的声明序号是 85 —— 86 是别的 build 的 SAR 值. 现在改成
// 候选表 + 校准驱动: 连续失配 3 次就换下一个候选, 全部失配才彻底关掉. 这样既不会因为
// 一次瞬态误杀好槽位(旧的 130k 样本 1 次抖动事故), 也不会死守一个错槽位.
int g_PauseSlotCand[4] = { 85, 86, 84, 87 };
int g_PauseSlotCandIdx = -1;

// 绑定候选槽位的实现放在 P2dsUi_02_Utils.inc(VMT / IsExecutablePtr 在那里定义, 本文件先包含).
void PauseSlotBind(int candIdx);

// 暂停判定(2026-08-20): simulating 信号不可靠(部分游戏版本暂停时 GameFrame 不更新,
// 状态停在 true), 以"最近 600ms 内绘制过 pause/gamemenu 面板"作为第二信号——
// 暂停菜单只在暂停时存在并绘制. 双信号取或.
// 2026-08-23 用户关键信息(合作模式): 按 Esc **只打开选项悬浮菜单, 游戏并不暂停**,
// 只有开发者彻底暂停才置引擎 paused——因此引擎 paused/cl_paused 信号对"菜单是否
// 打开"无效, 合作判定必须检测"菜单打开"(见 CoopMenuOpenNow)而非"暂停".
// 单人模式: Esc 是真正暂停, !g_Simulating 可靠, 维持原判定.
// 教训(勿再加回): 曾加"合作侧二次校验"被大厅常驻菜单面板污染误杀好槽位(已删);
// 也勿把"校准通过"当启用门槛(用户加载后直接进多人, 校准没机会跑).
bool IsPauseActive() {
    if (!g_InLevel) return false;
    bool coop = (g_CurLevelName[0] != 0 && strncmp(g_CurLevelName, "mp_", 3) == 0);
    bool panelFresh = (GetTickCount64() - g_PauseSeenTick < 600);
    bool enginePaused = (IsPausedFn && g_EngineClient) ? IsPausedFn(g_EngineClient) : false;

    // 第百二十九轮: 候选槽位校准整段删除. 槽位已按 public\cdll_int.h 定为 85, 而校准的
    // 基准(!g_Simulating)在引擎暂停时根本不更新(GameFrame 不再被调), 于是稳定误判,
    // 四个候选轮一圈后把自己关掉 —— 日志里那一串 WARNING 就是它. 且本函数并不使用
    // enginePaused 做返回值(单人用 !g_Simulating || panelFresh), 它只是诊断量.
    if (IsPausedFn && !coop && !g_PauseSlotBad) {
        ++g_PauseSlotSamples;
        if (enginePaused && !g_Simulating) g_PauseSlotVerified = true;
    }

    if (coop) {
        // 合作关卡(含大厅): 检测"Esc 选项菜单是否打开"(锁存 + 面板存活探测),
        // 不再依赖暂停信号
        return CoopMenuOpenNow();
    }
    return !g_Simulating || panelFresh;
}

// (CoopMenuOpenNow 的定义在文件后部的依赖声明之后, 此处见前向声明)

// 菜单场景 = 真主菜单(无关卡). 多人模式(含大厅)一律按普通地图处理,
// 不再特判(2026-08-23 用户规定)
bool InMenuScene() {
    return !g_InLevel;
}

// 交互 UI 显示条件(按钮/弹窗/输入框/设置): 菜单场景或暂停中
bool InMenuOrPaused() {
    return InMenuScene() || IsPauseActive();
}

// 按钮/弹窗显示条件: 菜单场景或暂停中(2026-08-23 起: 多人所有地图与单人一致——
// 暂停时按钮显示、游玩时隐藏; IsPauseActive 的合作校准修正保证游玩中正确隐藏)
bool ButtonsVisible() {
    return InMenuScene() || IsPauseActive();
}

// ---- UI 状态 ----
bool g_PopupOpen   = false;
int  g_PopupView   = 0;      // 0 = 主页, 1 = 设置
int  g_FocusField  = 0;      // 0 = 无, 1 = 模型, 2 = API Key
int  g_BarX        = 0;      // 菜单栏 x(初始化时居中)
int  g_BarY        = 18;     // 菜单栏 y(默认顶部, 可竖直拖动)
// v0.6.0(第六十二轮): 菜单栏位置的归一化比例(0~1, 相对可移动范围).
// 以前换分辨率只把菜单栏"夹进窗口", 1920x1080 拖到右下角的菜单栏切到 1280x720 会贴边;
// 现在按比例还原, 换分辨率/换显示器后视觉位置基本不动.
float g_BarXFrac   = -1.0f;  // <0 = 还没算过(首次/还没拖过)
float g_BarYFrac   = -1.0f;
bool g_BarXInited  = false;
bool g_Dragging    = false;
int  g_DragOffX    = 0;
int  g_DragOffY    = 0;

// ---- 每帧缓存 ----
int g_ScrW = 0, g_ScrH = 0;
int g_MouseX = 0, g_MouseY = 0;
long long g_LastInputUs = 0;   // 输入处理节流(QPC 微秒; GetTickCount 分辨率约 15.6ms
                               // 与 16ms 阈值同量级, 60fps 下隔帧漂移 -> 闪烁, 见 12.7-13)
long long g_LastDrawUs  = 0;   // 暂停场景绘制节流(QPC 微秒)

// ---- 绘制目标面板(只在这几个全屏面板上绘制 => 置顶且无残缺) ----
unsigned long g_TopPanel   = 0;   // MatSystemTopPanel
unsigned long g_PausePanel = 0;   // 暂停菜单面板
unsigned long g_MenuPanel  = 0;   // 主菜单相关面板(mainmenu/background 等)
unsigned long g_MenuCycleTick = 0;   // 主菜单帧边界判定(GetTickCount, 见下方 QPC 说明)
unsigned long g_MenuLastSeen  = 0;   // 本帧最后匹配的主菜单面板
unsigned long g_MenuPrevLast  = 0;   // 上一帧最后匹配的主菜单面板
unsigned long g_MenuStableTop = 0;   // 连续两帧相同的顶层面板(稳定, 才作为置顶绘制目标)
long long g_MenuCycleQpc = 0;        // 帧边界判定(QueryPerformanceCounter 微秒;
                                     // GetTickCount 分辨率约 15.6ms 与 16ms 阈值几乎相等,
                                     // 60fps 下隔帧漂移 -> 目标①时画时不画 -> 闪烁, QPC 稳定)

// 最近见过的面板名(诊断用, p2ds_ui_status 会打印)
char g_PanelNames[8][64] = {{0}};
int  g_PanelNameIdx      = 0;

// ---- 设置与持久化 ----
char g_ContentDir[MAX_PATH] = {0};
char g_ConvDir[MAX_PATH]    = {0};
char g_Model[256]           = P2DS_MODEL_FLASH;
char g_Key[512]             = "";          // 真实密钥(仅内存 + cfg, 不显示)
char g_KeyEdit[512]         = {0};         // 设置界面输入框的编辑缓冲
bool g_Thinking             = true;         // 深度思考模式(默认开, 2026-08-22 用户要求)
bool g_Search               = false;        // 搜索模式(默认关, 2026-08-22 用户要求)
bool g_Vision               = true;         // 当前模型能否看图(2026-11-14 并入 Flash): = (g_Model == Flash)
// ---- 语音朗读(TTS, v0.4.0, 2026-11-14 用户要求) ----
// 默认关闭、玩家在设置页手动开启、写入 settings.cfg 随下一次更新延续;
// 音量默认 100%(插件侧对 16 位样本定标, 不改系统/游戏音量).
// 2026-11-14: 实测 80% 偏小(官方 pcm 本身幅度不大), 100% 正好; 想小声就拖滑条.
bool g_Tts                  = false;
int  g_TtsVolume            = 100;
char g_TtsVoice[16]         = "stella";     // 发音人: stella(女, 官方默认) / tide(男)
int  g_TtsMaxChars          = 300;          // 单次朗读的计费字符上限(汉字算 2): 300 ≈ 150 汉字 ≈ 35 秒语音
bool g_TtsVolumeDragging    = false;        // 音量滑条拖动中(松手才落盘, 拖动中实时生效)
bool g_UiHueDragging        = false;        // 界面配色滑条拖动中(第六十三轮, 松手才落盘)
bool g_UiToneDragging       = false;        // 界面浓淡滑条拖动中(第六十五轮)
// 单次朗读的计费字符上限(v0.5.0, 2026-11-14 改成运行时可调的 cvar p2ds_tts_max_chars).
// 官方计费 3 元/万计费字符(限时 5 折 1.5), 汉字算 2 字符:
//   300 计费字符 ≈ 150 汉字 ≈ 35 秒语音 ≈ 0.045 元(限时) —— 默认值, 花多少看得见
//   1000 计费字符 = 之前写死的旧值, 一次念满约 0.15 元(限时), 长回复会连着顶到上限
#define P2DS_TTS_MAX_CHARS_DEFAULT  300
#define P2DS_TTS_MAX_CHARS_LIMIT    4000   // 官方单请求上限 10000 计费字符, 这里留足余量

// ---- 语音输入(ASR, v0.5.0, 2026-11-14 用户要求"先做语音输入") ----
// 触发方式: 控制台把键绑到 +p2ds_voice(按住说话, 松手识别)。命令名带 p2ds_ 前缀,
// 与官方的 +voicerecord(游戏内语音聊天)完全无关, 插件不改玩家 bind 配置。
// 录音与上传都在 P2dsAsr.cpp 的工作线程, 主线程只在 PollAsrResult 里取结果。
bool g_Asr           = true;     // 总开关(默认开: 不按热键就完全不录音)
bool g_AsrSend       = true;     // 识别完直接当提问发出去(游玩中输入框不可见)
int  g_AsrMaxSec     = 60;       // 单次录音上限(硬上限 120, 官方限制)
bool g_AsrHotkeyDown = false;    // +p2ds_voice 已按下(防引擎重复触发)

// ---- 语音输入热键绑定(v0.5.0, 2026-11-14 玩家要求"按键绑定由插件自己判断") ----
// 设置页点一下 "Voice Key" 就进入监听, 玩家按下的第一个键被插件捕获(不要求玩家
// 自己知道键名), 随后插件执行 bind "<键>" "+p2ds_voice"(按住说话, 松手识别).
// 键名存 settings.cfg, 每次载入插件自动重新绑定 —— 玩家重置 config.cfg 也不丢.
char      g_VoiceKey[24]        = {0};    // 例 "mouse3" / "v"; 空 = 未绑定
bool      g_VoiceKeyListening   = false;  // 设置页正在等玩家按键
ULONGLONG g_VoiceKeyListenStart = 0;      // 开始监听时刻(前 200ms 不采样, 防把点击当按键)
bool      g_VoiceKeyBindApplied = false;  // 启动后已把绑定写进引擎(一次性)

// ---- 欢迎页面(第百四十二轮, 玩家 m01291 "类似 sar 一样") ----
// 每个版本只在第一次加载时出现一次: 版本串不一样就显示并把新版本写回 settings.cfg,
// 之后同一进程里 Init 再跑(每张图都会)也不再出现.
char      g_WelcomeSeen[40] = {0};        // 已经看过的版本串("v0.7.0-beta" 之类)
bool      g_WelcomeShow     = false;      // 当前是否正在画
bool      g_WelcomePending  = false;      // 版本对不上, 等 surface 就绪再亮(Init 那一刻 surface 往往还是空的)
ULONGLONG g_WelcomeShowAt   = 0;          // 亮起来的时刻(前 600 ms 不吃按键, 免得刚打完载入命令就被自己的按键关掉)
ULONGLONG g_WelcomeHideAt   = 0;          // 自动消失时刻(任意键/鼠标键也会立刻关)

// ---- 语音输入悬浮框(v0.5.0, 2026-11-14 用户要求"单另弄个悬浮框") ----
// 与聊天浮层完全独立的一块小面板(屏幕底部居中, 游玩中也显示): 录音中滚秒数,
// 上传时显示识别中, 出结果后把**识别文本 + 音频时长 + 识别耗时**留屏 6 秒——
// 玩家一眼就能确认"它到底听成了什么"; 失败也把原因摆在屏幕上, 不必翻控制台.
// 文字全部是 ASCII 英文标签(引擎字体对中文的支持不保证), 识别文本原样显示.
bool      g_AsrBox           = true;   // p2ds_asrbox: 悬浮框总开关(默认开)
int       g_AsrBoxState      = 0;      // 0=隐藏 1=录音中 2=识别中 3=出结果 4=出错
ULONGLONG g_AsrBoxRecStart   = 0;      // 本轮开始录音的时刻
ULONGLONG g_AsrBoxStopTick   = 0;      // 松手(开始上传)的时刻
ULONGLONG g_AsrBoxUntil      = 0;      // 结果/错误停留的截止时刻
int       g_AsrBoxAudioMs    = 0;      // 接口返回的音频时长
int       g_AsrBoxLatencyMs  = 0;      // 松手 -> 拿到结果的耗时
char      g_AsrBoxText[1024] = {0};    // 识别文本(显示用)
char      g_AsrBoxNote[128]  = {0};    // 附加说明: 已发送 / 只填框 / 截断 / 出错原因

// 悬浮框状态切换: 出错留 3.2 秒, 出结果留 6 秒(够看清自己说了什么)
void AsrBoxSet(int state, const char* note) {
    g_AsrBoxState = state;
    if (note) {
        snprintf(g_AsrBoxNote, sizeof(g_AsrBoxNote), "%s", note);
    }
    if (state == 3 || state == 4) {
        g_AsrBoxUntil = GetTickCount64() + (state == 4 ? 3200 : 6000);
    }
}

// ---- DeepSeek 连接测试状态(镜像 p2dsnet) ----
int  g_TestState   = 0;          // 0=空闲 1=测试中 2=成功 3=失败
char g_TestMessage[128] = {0};   // 反馈文案(英文)

// ---- DeepSeek 对话 ----
int  g_ChatState   = 0;          // 0=空闲 1=请求中 2=成功 3=失败

// ---- 智能体文件操作循环(FileAgent) ----
#define P2DS_AGENT_MAX_ROUNDS 8    // 每条用户消息最多触发几轮文件操作(防死循环)
                                    // 8: 一次问答可读关卡描述+读笔记+写笔记, 4 太紧
int  g_ToolRoundsLeft = 0;
bool g_InToolLoop     = false;

// ---- 多帧历史(v0.6.0, 2026-11-14 用户要求"多看几帧, 钱要花在刀刃上") ----
// 以前每轮只挂**当前**一张截图, 模型每次都是"第一次看见画面"——它看不见上一轮自己
// 撞的是哪面墙、刚才是从哪个方向转过来的. 现在把最近 N 轮的截图一起重挂上去
// (历史里存了每轮的图片路径, 见 ChatHistory Turn.image), 模型才有连续的视觉记忆.
// 0 = 旧行为(只挂当前帧); 上限 8: 每张图 ≤1024 token, 8+1 张约 9k token/轮.
#define P2DS_FRAMES_DEFAULT 4
#define P2DS_FRAMES_LIMIT   8

// 系统提示词缓冲上限(v0.6.0, 2026-11-14): 原来的三处调用都用 65536, 而 autoplay 版
// 提示词已经长到 64525 字节(只剩 1 KB 余量) —— 再往里加几行就会静默截断并劈开 UTF-8,
// 表现是 HTTP 400 invalid unicode code point. 三处调用点统一用这个上限(堆分配).
#define P2DS_SYS_PROMPT_MAX (128 * 1024)

// 关卡描述上限(v0.6.0, 2026-11-14): 原来是 8 KB(FileAgent 的 kMaxFileSize 同一档).
// 玩家要自己在描述里写清"每个房间在哪、目标是什么"(第一关已经从 5847 涨到 8007 字节),
// 8 KB 只剩不到 200 字节余量 —— 抬到 16 KB, 首次提问一次性附上全文(约 4k token, 每关一次).
// FileAgent.cpp 的 kMaxFileSize 必须同步(<<RL:>> 走那边读).
#define P2DS_LEVEL_DESC_MAX (16 * 1024)
// 首问附带的地图名清单上限(字节): 2026-11-17 第八十七轮 1500 -> 4096,
// 与 g_MapList 缓冲区(P2dsUi_04_Data.inc:1, 4096 字节)同档 = 整份加载鹼洗名单全附, 不再只附前 1.5 KB.
#define P2DS_MAPLIST_MAX_ATTACH (4096)
// 实体与材质常识(ref\structures.txt)附带上限(字节, 2026-11-17 第八十七轮新增).
// 为什么要随问题一起附: 模型以前要靠 <<R:structures.txt>> 单独跑一轮才能拿到实物外观/行为,
// 拿不到就猜(方块/按钮认错的老问题). 现在每次附关卡描述时一并附上, 正文只得到一分真相.
#define P2DS_STRUCT_MAX_ATTACH (8 * 1024)

// ---- 识图(<<SEE:>>, 2026-08-23): 图片→视觉模型是异步网络请求, 工具循环先挂起 ----
#define P2DS_SEE_PROMPT "请用中文简要描述这张《传送门 2》游戏截图, **只关注游戏场景本身**: 房间布局、地面/墙面/天花板、门/按钮/方块/传送门/激光/机关、角色位置、前方可行路径与目标。**忽略所有 UI 噪音**: 屏幕角落的调试文字/HUD/性能数据(fps/net_graph/ping)/按键提示/控制台日志/截图文件名等一律不要描述也不要分析。看不清就直说, 不要编造。"
bool  g_WaitingVision = false;            // 视觉请求进行中, 工具循环挂起
char  g_WaitingSeeName[80] = {0};         // 图片显示名(去扩展名)
char  g_WaitingToolResult[32768] = {0};   // 与 SEE 同轮的其他命令结果, 描述回来后一并入史
char  g_WaitingOrigReply[8192] = {0};     // 原命令回复(轮次上限兜底显示用; 2026-11-14 v0.5.0: 2048 -> 8192)

// ---- 网页抓取(<<FETCH:url>>, 2026-11-14, v0.5.0) ----
// 与服务端工具 deepseek_read_url 互补: 服务端只读"最后一条用户消息里的链接",
// AI 想读搜索结果里某一页(或玩家之前提过的网址)时, 只能由插件自己抓.
// 抓取是异步 HTTP, 与 <<SEE:>> 同款: 挂起工具循环, 正文回来后当工具结果继续追问,
// 玩家只看得到最终回答. 官方接口 POST /v1/tools/fetch(见 p2dsnet::StartFetchRequest).
bool  g_WaitingFetch = false;             // 抓取请求进行中, 工具循环挂起
char  g_WaitingFetchUrl[1024] = {0};      // 正在抓的网址(结果标题行用)
bool  g_FetchEnabled = true;              // p2ds_fetch: 允许 AI 用 <<FETCH:url>>(默认开)
int   g_Frames = P2DS_FRAMES_DEFAULT;      // p2ds_frames: 每轮额外重挂最近 N 轮截图(0..8, v0.6.0)
bool  g_UnlockPlayers = false;             // p2ds_unlockplayers: 开发者指令(第七十二轮加; 第百一十五轮起默认关, 不持久化)
int   g_UnlockPlayersMode = 0;             // 第百一十五轮: 0 = 关(一个字节都不碰) / 1 = 把人数上限抬到 33; 插件不写 maxplayers
bool  g_SnapPendingSend = false;       // Snap 按下后延迟发送中(输入锁定, 2026-08-23)
ULONGLONG g_SnapStartTick = 0;
bool  g_HideUiForShot = false;         // 截图窗口期隐藏自绘 UI(聊天卡片), 防截进画面

// 聊天"忙"状态(2026-08-23): AI 思考中 或 识图(<<SEE:>>)挂起期间都锁输入。
// 之前识图挂起时 g_ChatState 被置 0 让位给视觉请求, 输入框短暂解锁,
// 用户可借空隙发送文本打断工具循环——所有"输入框禁用"判定必须走这里
bool ChatBusy() {
    // 2026-08-24: autoplay 首句发送后 g_AutoPlayLoop 恒真——输入栏全程锁定
    // (玩家只能 Stop; 或模型 <<C:p2ds_stop>> 结束自动游玩)
    // 2026-08-29: 开发者模式(g_DevMode)下 autoplay 输入**不锁定**——自动观察
    // 暂停后需要玩家发消息驱动下一轮(手动回合制), 玩家随时可打字
    return (g_ChatState == 1) || g_WaitingVision || g_WaitingFetch || g_SnapPendingSend ||
           (g_AutoPlayLoop && !g_DevMode);
}

// ---- DeepSeek 对话浮层(自绘聊天卡片, 替代游戏聊天) ----
#define P2DS_CHAT_MAX_LINES     10
#define P2DS_CHAT_WIDTH         640.0f   // 2026-08-29: 520 太窄(用户要求加宽)
#define P2DS_CHAT_FADE_AFTER    12000   // 最后一条消息后多久开始渐隐(ms)
#define P2DS_CHAT_FADE_MS       3000    // 渐隐时长
#define P2DS_CHAT_LINE_LEN      4096    // 单条消息文本上限(2026-08-29: 2048 会截断长回复, 加大)
#define P2DS_CHAT_ENTRY_MAXLINES 32     // 单条消息最多显示行数(超长部分滚动可看, 不加省略号)
#define P2DS_CHAT_FIXED_ROWS    12      // 卡片固定行数(2026-08-29: 8 行太少, 加长)
struct ChatLine {
    bool fromUser;
    char text[P2DS_CHAT_LINE_LEN];      // UTF-8 原文
};
ChatLine      g_ChatLines[P2DS_CHAT_MAX_LINES];
int           g_ChatLineCount = 0;
// 第百零七轮: 每帧开销统计(定义在这, 因为 14_Sprite 比 15_Hud 先包含, 状态页要用).
double        g_ChatPerfMs     = 0.0;   // 对话浮层(折行缓存 + 绘制)的 60 帧均值
int           g_ChatPerfFrames = 0;
int           g_ChatScroll    = 0;       // 滚轮滚动: 从最新条目向上滚的条数
ULONGLONG g_LastChatTick  = 0;
HFont         g_ChatFont      = 0;       // 浮层专用字体(优先带 CJK 字形的 scheme 字体)
FnGetKernedCharWidth GetKernedCharWidthFn = nullptr;   // 引擎真实字符宽度(147, 光标定位用)
WNDPROC       g_OriginalWndProc = nullptr; // 游戏窗口 WndProc 子类化(读滚轮, 不拖累全局鼠标)
long          g_WheelDelta    = 0;       // 累积滚轮增量(一格 120)
// 第百三十三轮(玩家 m08730 "没成 没效果"): 先量清楚窗口消息到底有没有到我们手里.
unsigned int  g_WndMsgMouse     = 0;     // 游戏窗口过程里见到的鼠标键/滚轮消息数
unsigned int  g_WndMsgSwallowed = 0;     // 其中被我们吃掉(没进引擎)的条数
unsigned int  g_WndRewrap       = 0;     // 窗口过程被别人换回去、我们又装回来的次数
unsigned int  g_WndRawMsg       = 0;     // WM_INPUT(原始输入)消息数 —— 按键若走这条路, 只拦窗口消息是拦不住的
unsigned int  g_WndRawEaten     = 0;     // 其中被我们摘掉的条数
unsigned int  g_IsDownBlocked   = 0;     // IInputSystem::IsButtonDown 被我们答成"没按"的次数
unsigned int  g_WndMoveEaten    = 0;     // "按下被我们吃掉"期间顺带吃掉的 WM_MOUSEMOVE 条数(拖动不再传给引擎)

// ---- 对话输入框(浮层卡片底部) ----
char  g_ChatInput[1024] = {0};          // UTF-8(中文输入法合成字符经 WM_CHAR 进来)
size_t g_ChatCursor = 0;                // 光标字节偏移(始终落在字符边界上)
size_t g_ChatViewFrom = 0;              // 显示视窗起点字节偏移(输入超宽时自动左移)
bool  g_ChatInputFocused = false;
// IME 内联合成状态(2026-08-22): 标准输入框行为——拼音实时显示在输入框内,
// 候选确定时用真实字符替换合成段; 合成期间插件的退格/回车等处理全部让位给输入法.
bool   g_ImeComposing = false;   // 合成中(WM_IME_STARTCOMPOSITION .. ENDCOMPOSITION)
bool   g_ImeGotResult = false;   // 本次合成已收到提交(RESULTSTR/IME_CHAR 二选一, 防双通道重复)
size_t g_ImeCompStart = 0;       // 合成段起点(输入框字节偏移)
size_t g_ImeCompLen   = 0;       // 合成段长度(字节)
// IME 诊断计数(2026-08-23, p2ds_ui_status 打印): 定位"拼音不进输入框"的具体环节——
// 哪类信号真的到达、哪个通道读到了数据, 一眼定位
int  g_ImeStatStartMsg = 0;   // 收到 WM_IME_STARTCOMPOSITION 次数
int  g_ImeStatCompMsg  = 0;   // 收到 WM_IME_COMPOSITION 次数
int  g_ImeStatCompStr  = 0;   // 消息里 GCS_COMPSTR 读到非空合成串次数
int  g_ImeStatResult   = 0;   // 消息里 GCS_RESULTSTR 读到提交串次数
int  g_ImeStatEndMsg   = 0;   // 收到 WM_IME_ENDCOMPOSITION 次数
int  g_ImeStatCharMsg  = 0;   // 合成期间 WM_CHAR/WM_IME_CHAR 提交次数
int  g_ImeStatPollStr  = 0;   // 轮询 IMC 读到非空合成串次数(TSF 桥接探测)
char g_ImeCompCache[1024] = {0};   // 上次轮询到的合成串(变化才替换, 防每帧 memmove)
bool  g_ChatWasFocused = false;         // 上一帧聚焦状态(失焦瞬间重置渐隐计时用)
bool  g_ChatManualHidden = false;       // 聊天按钮手动隐藏(新消息/按钮再按恢复)
bool  s_ChatWasLBtn = false;            // 输入框点击边沿检测(游玩中 ProcessInput 不跑, 独立一份)
int   g_ChatCardX0 = 0, g_ChatCardY0 = 0, g_ChatCardX1 = 0, g_ChatCardY1 = 0;  // 每帧由 DrawChatOverlay 更新
// 卡片拖动(第百四十三轮第二批, 玩家 m01716 "左上角的对话框一直不可以拖动"):
// 位移是相对默认左上角的像素偏移; 拖过一次之后暂停也不再按 148 往下挪(玩家自己摆过位置).
bool  g_ChatDragging = false;
int   g_ChatDragOffX = 0, g_ChatDragOffY = 0;      // 按下点相对卡片左上角
int   g_ChatDragBaseX = 0, g_ChatDragBaseY = 0;    // 拖动期间的默认位置(不随位移变化)
int   g_ChatShiftX   = 0, g_ChatShiftY   = 0;      // 当前位移
// 卡片滚动条(第百四十三轮第三批, 玩家 m01776 "旁边的滚动条没法手动拖动"): 每帧由绘制写入几何, 拖动只读这几份.
bool  g_ChatScrollBarOn   = false;                  // 这一帧画了滚动条(内容多到放不下)
bool  g_ChatScrollDrag    = false;                  // 正在拖滑块
int   g_ChatScrollDragOff = 0;                      // 按下点相对滑块顶部
int   g_ChatScrollBarX0 = 0, g_ChatScrollBarX1 = 0; // 轨道左右
int   g_ChatScrollTrackY0 = 0, g_ChatScrollTrackY1 = 0;
int   g_ChatScrollThumbY0 = 0, g_ChatScrollThumbY1 = 0;
int   g_ChatScrollRange   = 0;                      // 可滚条数 = flatCount - visibleLines
// 原生输入框(2026-08-23, 用户选定方案 A): 聊天输入框换成 Windows 原生 EDIT
// 控件——搜狗等 TSF 输入法在标准控件上提供完整内联合成(拼音内联/候选定位/
// 退格/光标/选择全原生), 自绘输入框无法读取它们的合成串(诊断已证: IMM 桥接
// 为空、自绘窗口不响应 WM_GETTEXT). 编辑框只作"输入宿主", 外观仍由插件绘制
// 边框/背景, 文本与光标由控件自己渲染(WM_CTLCOLOREDIT 调深色主题)
HWND    g_ChatEdit = nullptr;
WNDPROC g_OriginalEditProc = nullptr;
HFONT   g_ChatEditFont = nullptr;
HBRUSH  g_ChatEditBrush = nullptr;
bool    g_ChatEditEmpty = true;   // 上一帧编辑框是否为空(占位提示绘制用)
// 清空上下文按钮(聊天卡片右上角, 每帧由 DrawChatOverlay 更新)
int   g_ClearBtnX0 = 0, g_ClearBtnY0 = 0, g_ClearBtnX1 = 0, g_ClearBtnY1 = 0;
int   g_StopBtnX0 = 0, g_StopBtnY0 = 0, g_StopBtnX1 = 0, g_StopBtnY1 = 0;   // Stop 按钮(2026-08-24, Clear 左侧)
int   g_ShotBtnX0 = 0, g_ShotBtnY0 = 0, g_ShotBtnX1 = 0, g_ShotBtnY1 = 0;   // "截图并发送"按钮(仅看图模式)

// ---- 截图状态(2026-08-23 上移到聊天区全局: Snap 按钮绘制需要, 声明必须早于 DrawChatOverlay) ----
bool  g_ScreenshotPending = false;
char  g_ScreenshotSrc[MAX_PATH] = {0};   // 引擎写出的源文件 portal2\screenshots\<name>.jpg
char  g_ScreenshotDst[MAX_PATH] = {0};   // 目标文件 p2ds_content\screenshots\<name>.jpg
ULONGLONG g_ScreenshotStartTick = 0;
char  g_ScreenshotLast[MAX_PATH] = {0};  // 最近一次结果(诊断, p2ds_ui_status 打印)
char  g_LastShotName[96] = {0};          // 最近一次截图请求的实际文件名(重名自动 _1/_2,
                                         // 2026-08-23: 提供给 FileAgent 附进命令结果/按钮提示词,
                                         // 模型才能用对名字发 <<SEE:>>)
// ---- 游戏输入屏蔽(打字时): hook CInput::GetButtonBits, 聚焦时返回 0 屏蔽移动/开火等 ----
void*        g_Input = nullptr;         // CInput 对象
uintptr_t**  g_InputBase = nullptr;
uintptr_t*   g_InputVtable = nullptr;
FnGetButtonBits g_OriginalGetButtonBits = nullptr;

// ---- 键盘状态(文字输入) ----
bool s_KeyPrev[256] = {false};
ULONGLONG g_LastKeyTick = 0;
ULONGLONG g_LastBackTick = 0;       // 退格长按连删节流

// ---- 保存反馈 ----
ULONGLONG g_SaveFeedbackUntil = 0;  // Save 后绿色提示显示截止 tick(0=不显示)
char g_SaveFeedbackText[128] = {0};     // 反馈文案

