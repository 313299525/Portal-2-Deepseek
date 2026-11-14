// ============================================================================
// P2dsUI -- 游戏内 UI 实现 v3
//
// 功能:
//   1. 右下角圆形按钮(内嵌 DeepSeek logo 纹理), 点击开关弹窗.
//   2. 顶部菜单栏(480x34, 与弹窗同宽; 可拖动, 横向与竖直), 含 "Settings" 按钮, 点击打开设置界面.
//   3. 弹窗两个视图: 主页 / 设置(模型 + API Key 编辑, 回车保存).
//   4. 只在主菜单或暂停时显示全部 UI(游玩中隐藏).
//   5. UI 每帧经 IEngineVGui::Paint 绘制一次(引擎每帧必调、不依赖面板重绘,
//      画在引擎 UI 之后天然置顶, 盖住控制台/暂停菜单; 面板遍历驱动的旧路径
//      保留为回退保险——Paint 钩子未验证/被判坏时自动降级).
//   6. 插件加载时自动在游戏根目录创建 p2ds_content\ 及
//      conversations 子目录, 设置保存到 settings.cfg(可执行的 cfg 脚本).
//   7. 分辨率变化自动适配: 重选字号最接近的字体并整体缩放 UI,
//      菜单栏/弹窗位置重新钳制进游戏窗口.
//
// 技术路线:
//   - 主绘制路径: Hook IEngineVGui::Paint (VEngineVGui001, engine.dll, 索引 14,
//     SAR Portal 2 9568 实测), 引擎每帧必调, 画在 OriginalPaint 之后天然置顶;
//     静止菜单/暂停/控制台聚焦下面板不再重绘时照样每帧绘制, 闪烁从根上消除.
//   - 回退路径: Hook IPanel::PaintTraverse (VGUI_Panel009, vgui2.dll, 索引 41),
//     仅在 Paint 钩子未验证/被判坏时承担绘制; 平时只做面板名与暂停信号采集.
//   - 两个路径都不调 StartDrawing/FinishDrawing(该对函数是字节偏移, 随版本漂移).
//   - ISurface (VGUI_Surface031) 绘制; IInputSystem 取光标;
//     GetAsyncKeyState 检测鼠标与键盘(文字输入).
//   - 状态检测: 由插件的 LevelInit/GameFrame/LevelShutdown 回调驱动
//     (主菜单 = 无关卡; 暂停 = 关卡内且 simulating=false).
//
// 注意: 游戏字体无中文字形, UI 文字一律使用英文.
// ============================================================================

#include "pch.h"
#include "P2dsUI.hpp"
#include "P2dsIconData.hpp"
#include "P2dsPromptData.hpp"
#include "P2dsLevelData.hpp"
#include "ConCmd.hpp"
#include "Console.hpp"
#include "P2dsNet.hpp"
#include "P2dsVoice.hpp"
#include "P2dsAsr.hpp"
#include "ChatHistory.hpp"
#include "FileAgent.hpp"
#include "PlayerMeta.hpp"
#include "Version.hpp"

#include <cmath>
#include <cctype>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

// ============================================================================
// 虚表索引(Windows x86, Portal 2 实测 / SDK 头文件校准)
// ============================================================================
// ISurface (VGUI_Surface031)
#define IDX_DRAWSETCOLOR        14
#define IDX_DRAWFILLEDRECT      15
#define IDX_DRAWLINE            18
#define IDX_DRAWSETTEXTFONT     22
#define IDX_DRAWSETTEXTCOLOR    23
#define IDX_DRAWSETTEXTURERGBA  36
#define IDX_DRAWSETTEXTURE      37
#define IDX_DRAWGETTEXTURESIZE  38
#define IDX_DRAWTEXTUREDRECT    39
#define IDX_ISTEXTUREIDVALID    40
#define IDX_CREATENEWTEXTUREID  41
#define IDX_DRAWCOLOREDCIRCLE   159
#define IDX_DRAWCOLOREDTEXT     160
// IInputSystem (InputSystemVersion001)
#define IDX_GETCURSORPOSITION   45
// ISchemeManager (VGUI_Scheme010) / IScheme
#define IDX_GETISCHEME          8
#define IDX_GETFONT             3
// ISurface 字高(SAR Portal 2 实测)
#define IDX_GETFONTTALL         72
// ISurface::GetKernedCharWidth(SAR 9568 实测 147): 引擎真实字符宽度(含前后
// 字距微调)——聊天输入框光标定位用, 修复估算宽度与真实字形不符导致的光标漂移
#define IDX_GETKERNEDCHARWIDTH  147
// IVEngineClient (VEngineClient015)
#define IDX_GETSCREENSIZE       5
#define IDX_CLIENTCMD           7
#define IDX_GETLOCALPLAYER      12
#define IDX_EXECUTECLIENTCMD    104   // SAR 9568: 无 FCVAR 检查的执行通道(玩家输入同路径)
// IEngineServer (VEngineServer022, P2:MM 实测索引): SayText2 用户消息
#define IDX_USERMESSAGEBEGIN    44
#define IDX_MESSAGEEND          45
// IPanel (VGUI_Panel009)
#define IDX_PANEL_GETNAME       36
#define IDX_PANEL_PAINTTRAVERSE 41
// CHudChat(SAR Portal 2 9568 实测): ChatPrintf 虚表索引 22;
// GetHud/FindElement = cc_leaderboard_enable(+leaderboard 命令回调)函数体偏移处的 rel32 调用
#define IDX_CHATPRINTF          22
#define OFF_CCLB_GET_HUD        125
#define OFF_CCLB_FIND_ELEMENT   135
// ISurface::PaintTraverseEx(SAR 9568 实测索引 117): 其函数体内含到
// StartDrawing/FinishDrawing 的 E8 调用(9568 上偏移 +127/+603, 随游戏版本漂移)——
// 虚表槽位不漂移, 从虚表取函数地址后对其函数体做运行时线性扫描即可版本无关地解析
#define IDX_SURF_PAINTTRAVERSE_EX 117
// IVEngineClient::IsPaused(SAR 9568 实测索引 86): 引擎级暂停信号——合作关卡
// simulating 不可靠, 经运行时校准后(见 IsPauseActive)用作合作暂停判定主信号
#define IDX_ISPAUSED            86

// ============================================================================
// 类型定义(x86 __thiscall: this 指针走 ecx, 作为显式第一个参数)
// ============================================================================
typedef unsigned long HFont;

struct Color {
    unsigned char r, g, b, a;
};

typedef int  (__thiscall* FnDrawSetColor)(void*, int, int, int, int);
typedef int  (__thiscall* FnDrawFilledRect)(void*, int, int, int, int);
typedef int  (__thiscall* FnDrawLine)(void*, int, int, int, int);
typedef int  (__thiscall* FnDrawSetTextFont)(void*, HFont);
typedef int  (__thiscall* FnDrawSetTextColor)(void*, Color);
typedef int  (__thiscall* FnDrawSetTextureRGBA)(void*, int, const unsigned char*, int, int);
typedef int  (__thiscall* FnDrawSetTexture)(void*, int);
typedef int  (__thiscall* FnDrawGetTextureSize)(void*, int, int&, int&);
typedef int  (__thiscall* FnDrawTexturedRect)(void*, int, int, int, int);
typedef int  (__thiscall* FnIsTextureIDValid)(void*, int);
typedef int  (__thiscall* FnCreateNewTextureID)(void*, bool);
typedef int  (__thiscall* FnDrawColoredCircle)(void*, int, int, float, int, int, int, int);
// 可变参数成员函数实际按 __cdecl 工作, this 指针作为第一个显式参数(SAR 实测)
typedef int  (__cdecl* FnDrawColoredText)(void*, HFont, int, int, int, int, int, int, const char*, ...);
typedef void (__thiscall* FnGetCursorPosition)(void*, int&, int&);
typedef void* (__thiscall* FnGetIScheme)(void*, unsigned long);
typedef HFont (__thiscall* FnGetFont)(void*, const char*, bool);
typedef int  (__thiscall* FnGetFontTall)(void*, HFont);
// SAR 同款签名(Surface.hpp): this, font, ch, prev, next, wide&, abcA&, abcC&
typedef void (__thiscall* FnGetKernedCharWidth)(void*, HFont, wchar_t, wchar_t, wchar_t,
                                                float&, float&, float&);
typedef int  (__thiscall* FnGetScreenSize)(void*, int&, int&);
typedef void (__thiscall* FnClientCmd)(void*, const char*);
// 聊天面板(CHudChat, SAR 同款): GetHud/FindElement 从 cc_leaderboard_enable 函数体内解析
typedef void* (__cdecl*    FnGetHud)(int unk);
typedef void* (__thiscall* FnFindElement)(void*, const char*);
typedef void  (__cdecl*    FnChatPrintf)(void*, int, int, const char*, ...);
// IEngineServer(P2:MM 实测索引): SayText2 用户消息输出
// (filter 参数用 void*, RecipientFilter 定义在匿名命名空间里, 避免跨作用域类型不匹配)
typedef void* (__thiscall* FnUserMessageBegin)(void*, void*, int, const char*);
typedef void  (__thiscall* FnMessageEnd)(void*);
typedef int   (__thiscall* FnGetLocalPlayer)(void*);
typedef void (__thiscall* FnPanelPaintTraverse)(void*, unsigned long, bool, bool);
typedef const char* (__thiscall* FnPanelGetName)(void*, unsigned long);
// 游戏输入屏蔽(SAR 实测): IBaseClientDLL::IN_ActivateMouse=15, CInput::GetButtonBits=2
typedef void (__thiscall* FnINActivateMouse)(void*);
typedef int  (__thiscall* FnGetButtonBits)(void*, bool);
// StartDrawing/FinishDrawing(SAR 同款签名; 零售版实现忽略参数, 见 Surface.cpp):
// 在 IEngineVGui::Paint 钩子里包住我们的绘制, 让 2D 批立即提交
// (不括号时主菜单没有后续绘制周期, 绘制永远滞留在批里不显示)
typedef int  (__thiscall* FnStartDrawing)(void*);
typedef int  (__cdecl*    FnFinishDrawing)();
// IVEngineClient::IsPaused(虚表 86): 引擎级暂停信号(合作暂停判定用, 运行时校准)
typedef bool (__thiscall* FnIsPaused)(void*);

// ---- 模型(2026-11-14 适配官方最新阵容; 见 docs/deepseek-api/zh-cn/quick_start/pricing.md)
// 官方在售只有两个模型:
//   deepseek-flash  = DeepSeek-V4.1-Flash-1017: 1M 上下文, 思考默认开可关,
//                     内置图像理解, 快且便宜 —— 默认
//   deepseek-v4-pro = DeepSeek-V4-Pro-0813: 1M 上下文, 更强, 不支持图像输入
// 旧的 deepseek-v4-flash / deepseek-v4-flash-vision-exp 已下线(服务端仍接受这两个
// 名字, 但实际由 Flash 承接并按 Flash 计费), 插件不再使用.
#define P2DS_MODEL_FLASH "deepseek-flash"
#define P2DS_MODEL_PRO   "deepseek-v4-pro"
// 看图能力(2026-08-23 引入, 2026-11-14 合并): 设置页原先是 Flash / Pro / Vision 三选一,
// 但 Flash(deepseek-flash)本身就内置图像理解, "Vision" 只是它的附属能力, 单列一个模型
// 名只会让人以为还要额外换一次模型. 2026-11-14 按用户要求合并成两选一:
//   Flash           = deepseek-flash, **自带看图**(Snap 按钮 / 自动截图 / <<SEE:>> 都走它),
//                     会话历史用 conv_vision_* 那一份(原识图模式的存档)
//   Pro (No Vision) = deepseek-v4-pro, 更强但不接受图像输入, 会话历史用 conv_* 那一份
// 于是 g_Vision 不再是"另选了一个模型", 而是"当前模型有没有视觉" —— 恒等于
// (g_Model == P2DS_MODEL_FLASH), 由 LoadSettings / SetModelAndSave / OnModelChanged /
// StopAutoPlay 四处统一推导(改模型名时这四处必须一起改).
// 兼容: 旧 cfg 或旧命令里的 "vision" / "3" 一律归一化成 Flash(看图能力保留).
#define P2DS_API_VISION   P2DS_MODEL_FLASH   // 视觉请求一律发 Flash(2026-11-14)
// 模型名 -> 发给 API 的模型名. flash / pro 都是官方真名, 这里只兜空串.
static const char* ApiModelName(const char* model) {
    if (!model || !model[0]) return P2DS_MODEL_FLASH;
    return model;
}
// p2ds_key 的显示掩码: cvar 值在保存后立即替换为该掩码(真实密钥只存 cfg)
#define P2DS_KEY_MASK    "***PROTECTED***"

namespace p2dsui {
namespace {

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
uintptr_t**                  g_PanelBase    = nullptr;
uintptr_t*                   g_PanelVtable  = nullptr;
std::unique_ptr<uintptr_t[]> g_PanelCopy;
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
uintptr_t*                   g_EngineVGuiVtable = nullptr;
std::unique_ptr<uintptr_t[]> g_EngineVGuiCopy;
FnEngineVGuiPaint            g_OriginalEngineVGuiPaint = nullptr;
bool                         g_EngineVGuiHooked = false;

int  g_PaintHookCalls = 0;        // Paint 钩子累计调用次数
bool g_PaintHookSawUi = false;    // 见过 PAINT_UIPANELS 模式的调用
bool g_PaintHookBad   = false;    // 模式参数越界(槽位不是 Paint) -> 永久回退面板绘制
bool g_PaintVerified  = false;    // 已验证 -> 绘制走 Paint 每帧路径
int  g_PaintMode      = 0;        // 0=auto(默认) 1=强制面板绘制路径 2=强制 Paint 路径(诊断逃生阀)

// ---- StartDrawing/FinishDrawing 运行时解析状态 ----
FnStartDrawing  g_StartDrawing    = nullptr;
FnFinishDrawing g_FinishDrawing   = nullptr;
bool            g_BracketResolved = false;   // 已解析并验证可用
bool            g_BracketFailed   = false;   // 解析结果经 SEH 判定不可用: 不再重试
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
ConCommand*               g_CmdFetch           = nullptr;   // p2ds_fetch <url>: 让 AI 读一个网页(2026-11-14)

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
bool g_AutoShotVision  = false;    // 截图完成 -> 自动识图中(描述+动作结果一起回传 AI, 2026-08-24 加速: 省去 AI 的 <<SEE:>> 往返)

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
ConVar*                   g_VarFetch           = nullptr;   // p2ds_fetch: 允许 AI 用 <<FETCH:url>> 抓网页(v0.5.0)
ConVar*                   g_VarPaintMode       = nullptr;   // 绘制路径逃生阀(诊断用, 不持久化)
ConVar*                   g_VarAutoPlay        = nullptr;   // p2ds_autoplay: 一键自动游玩开关(2026-08-24, 持久化)
ConVar*                   g_VarDevMode         = nullptr;   // p2ds_devmode: 开发者手动回合制开关(2026-08-29, 运行时不持久化)
ConVar*                   g_VarTts             = nullptr;   // p2ds_tts: 语音朗读开关(v0.4.0, 默认关, 持久化)
ConVar*                   g_VarTtsVolume       = nullptr;   // p2ds_tts_volume: 朗读音量 0-100(v0.4.0, 默认 100)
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
ULONGLONG g_PauseSeenTick = 0;   // 最近一次绘制到暂停菜单面板的时刻(暂停判定辅助)

// (2026-08-23 用户规定: 多人模式大厅(mp_coop_lobby_*)不再特判——一律按普通
//  地图处理, 按钮显示完全走 IsPauseActive 判定, 与单人一致; 原 IsLobbyMap
//  特判已整体移除, 勿再加回)

// 前向声明: 合作"菜单打开"判定(定义在依赖声明之后, 见下方同名函数)
bool CoopMenuOpenNow();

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

    // ---- IsPaused(86) 槽位运行时校准(仅单人关卡内, 基准可靠; 诊断/保险丝) ----
    if (IsPausedFn && !coop && !g_PauseSlotBad) {
        bool simPaused = !g_Simulating;
        if (enginePaused != simPaused) {
            if (++g_PauseSlotMismatch >= 3) {
                g_PauseSlotBad = true;
                ConsoleMsg("P2DS: WARNING: IsPaused slot mismatch in single player, disabled\n");
            }
        } else {
            g_PauseSlotMismatch = 0;
            ++g_PauseSlotSamples;
            if (simPaused) g_PauseSlotVerified = true;   // 拿到暂停样本(诊断)
        }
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
int           g_ChatScroll    = 0;       // 滚轮滚动: 从最新条目向上滚的条数
ULONGLONG g_LastChatTick  = 0;
HFont         g_ChatFont      = 0;       // 浮层专用字体(优先带 CJK 字形的 scheme 字体)
FnGetKernedCharWidth GetKernedCharWidthFn = nullptr;   // 引擎真实字符宽度(147, 光标定位用)
WNDPROC       g_OriginalWndProc = nullptr; // 游戏窗口 WndProc 子类化(读滚轮, 不拖累全局鼠标)
long          g_WheelDelta    = 0;       // 累积滚轮增量(一格 120)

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
ULONGLONG g_ChatBackTick = 0;       // 退格连删节流
bool  s_ChatWasLBtn = false;            // 输入框点击边沿检测(游玩中 ProcessInput 不跑, 独立一份)
int   g_ChatCardX0 = 0, g_ChatCardY0 = 0, g_ChatCardX1 = 0, g_ChatCardY1 = 0;  // 每帧由 DrawChatOverlay 更新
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
std::unique_ptr<uintptr_t[]> g_InputCopy;
FnGetButtonBits g_OriginalGetButtonBits = nullptr;

// ---- 键盘状态(文字输入) ----
bool s_KeyPrev[256] = {false};
ULONGLONG g_LastKeyTick = 0;
ULONGLONG g_LastBackTick = 0;       // 退格长按连删节流

// ---- 保存反馈 ----
ULONGLONG g_SaveFeedbackUntil = 0;  // Save 后绿色提示显示截止 tick(0=不显示)
char g_SaveFeedbackText[128] = {0};     // 反馈文案

// ============================================================================
// 小工具
// ============================================================================
template <typename T>
T VMT(void* ptr, int index) {
    return reinterpret_cast<T>((*reinterpret_cast<void***>(ptr))[index]);
}

void* GetInterface(const char* moduleName, const char* interfaceName) {
    HMODULE h = GetModuleHandleA(moduleName);
    if (!h) return nullptr;

    using ModuleCreateInterfaceFn = void* (__cdecl*)(const char*, int*);
    auto fn = reinterpret_cast<ModuleCreateInterfaceFn>(
        GetProcAddress(h, "CreateInterface"));
    if (!fn) return nullptr;

    int ret = 0;
    void* iface = fn(interfaceName, &ret);
    return (ret == 0) ? iface : nullptr;
}

bool InRect(int x, int y, int x0, int y0, int x1, int y1) {
    return x >= x0 && x <= x1 && y >= y0 && y <= y1;
}

// 大小写不敏感的子串匹配(用于识别面板名)
bool NameContains(const char* name, const char* needle) {
    if (!name || !needle) return false;
    for (const char* p = name; *p; ++p) {
        const char* a = p;
        const char* b = needle;
        while (*a && *b &&
               tolower(static_cast<unsigned char>(*a)) == tolower(static_cast<unsigned char>(*b))) {
            ++a;
            ++b;
        }
        if (!*b) return true;
    }
    return false;
}

// 布尔 cvar 值归一化: "1"/"true"/"on" = true, 其余 = false
bool IsTruthy(const char* s) {
    return s && (strcmp(s, "1") == 0 || NameContains(s, "true") || NameContains(s, "on"));
}

// QueryPerformanceCounter 微秒(帧边界/节流判定用; GetTickCount 分辨率陷阱, 见 12.7-13)
long long NowQpcUs() {
    LARGE_INTEGER qc, qf;
    QueryPerformanceFrequency(&qf);
    QueryPerformanceCounter(&qc);
    return qc.QuadPart * 1000000 / qf.QuadPart;
}

// 绘制路径选择: Paint 每帧路径是否接管绘制.
//   0=auto: Paint 钩子已验证 且 Start/Finish 括号已解析(缺一不可——括号未解析时
//      Paint 路径的绘制无法提交, 主菜单不显示、游戏内发糊(2026-08-22 用户实测);
//      此时由 PaintTraverse 面板路径兜底: 旧行为, 可见且清晰, 只在静止菜单
//      场景偶尔闪烁, 远好于"看不见/发糊");
//   1=强制面板驱动路径(诊断逃生阀, 忽略验证状态);
//   2=强制 Paint 路径(诊断逃生阀, 跳过验证与括号; 槽位判坏仍阻止).
bool PaintPathActive() {
    if (g_PaintHookBad) return false;
    if (g_PaintMode == 1) return false;
    if (g_PaintMode == 2) return true;
    return g_PaintVerified && g_BracketResolved;
}

// ---- 取证统计(每秒重置, p2ds_ui_status 打印; 闪烁根因定位用) ----
int  g_StatTraverseHits = 0;   // 本秒 PaintTraverse 钩子被调次数(面板遍历总数)
int  g_StatMatchHits    = 0;   // 本秒目标面板匹配遍历次数
int  g_StatDraws        = 0;   // 本秒实际绘制次数(面板回退路径)
int  g_StatDropped      = 0;   // 本秒静默丢弃次数(已识别目标但本遍历无匹配)
int  g_StatPaintCalls   = 0;   // 本秒 IEngineVGui::Paint 调用次数
int  g_StatPaintDraws   = 0;   // 本秒 Paint 每帧路径绘制次数
long long g_StatRollUs  = 0;

// 每秒滚动重置统计(在各钩子入口调用, 先滚后计)
void StatsTick() {
    long long us = NowQpcUs();
    if (us - g_StatRollUs >= 1000000) {
        g_StatRollUs = us;
        g_StatTraverseHits = 0;
        g_StatMatchHits = 0;
        g_StatDraws = 0;
        g_StatDropped = 0;
        g_StatPaintCalls = 0;
        g_StatPaintDraws = 0;
    }
}

// ============================================================================
// StartDrawing/FinishDrawing 运行时解析辅助
// ============================================================================
// 可执行内存校验(从游戏内存取出的函数指针, 调用前必查; 见 12.7-12)
bool IsExecutablePtr(const void* p) {
    MEMORY_BASIC_INFORMATION mbi = {0};
    if (!VirtualQuery(p, &mbi, sizeof(mbi))) return false;
    return (mbi.State == MEM_COMMIT) &&
           (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                           PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

// 可读内存校验(从游戏内存取出的数据指针, 解引用前必查; 见 12.7-12)
bool IsReadablePtr(const void* p) {
    MEMORY_BASIC_INFORMATION mbi = {0};
    if (!VirtualQuery(p, &mbi, sizeof(mbi))) return false;
    return (mbi.State == MEM_COMMIT) &&
           (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                           PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                           PAGE_EXECUTE_WRITECOPY)) != 0;
}

// 合作"菜单打开"判定(2026-08-23 终局, 用户实测定位):
// **主信号: IEngineVGui::IsGameUIVisible(虚表 2, SAR 9568)——实测语义 = "游戏
//   UI 覆盖层(菜单)当前可见": 合作按 Esc 开菜单时=1、关菜单时=0**。引擎级
//   信号, 不依赖面板重绘、静止不过期、关闭即清零——正是"菜单打开"的完美判定
//   (之前语义猜反了才走了面板探测弯路).
// 兜底(IsGameUIVisible 不可用时): 面板出现锁存 + 50ms SEH 面板存活探测.
// 注意: 定义必须放在本段之后(依赖 NowQpcUs/NameContains/IsReadablePtr/
// g_PausePanel 的声明, 它们都定义在文件前部, 2026-08-23 编译教训).
bool CoopMenuOpenNow() {
    if (g_IsGameUIVisibleFn && g_EngineVGui) {
        return g_IsGameUIVisibleFn(g_EngineVGui);
    }
    // ---- 兜底: 面板锁存 + 存活探测(主信号不可用时) ----
    if (GetTickCount64() - g_PauseSeenTick < 600) {
        g_CoopMenuOpen = true;
        return true;
    }
    if (!g_CoopMenuOpen) return false;
    long long us = NowQpcUs();
    if (us - g_CoopMenuPollUs >= 50000) {   // 20Hz 探测, 关闭后最多 50ms 内解锁
        g_CoopMenuPollUs = us;
        bool alive = false;
        if (g_PausePanel && PanelGetName && g_Panel) {
            __try {
                const char* n = PanelGetName(g_Panel, g_PausePanel);
                if (n && IsReadablePtr(n)) {
                    // 限长拷贝到本地缓冲(SEH 保护, 防陈旧句柄返回乱指针/无终止串)
                    char nb[72];
                    int k = 0;
                    while (k < 64 && n[k]) ++k;
                    memcpy(nb, n, k);
                    nb[k] = 0;
                    if (k > 0 && (NameContains(nb, "pause") || NameContains(nb, "gamemenu"))) {
                        alive = true;
                    }
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                alive = false;   // 陈旧句柄崩溃 -> 视为菜单已关闭
            }
        }
        if (!alive) {
            g_CoopMenuOpen = false;
            g_PausePanel = 0;
        }
    }
    return g_CoopMenuOpen;
}

// 模块地址范围(PE32 SizeOfImage): 校验扫描目标落在模块内
bool GetModuleBounds(const char* name, uintptr_t& start, uintptr_t& end) {
    HMODULE h = GetModuleHandleA(name);
    if (!h) return false;
    const uint8_t* base = reinterpret_cast<const uint8_t*>(h);
    if (*(const uint16_t*)base != 0x5A4D) return false;      // "MZ"
    uint32_t e_lfanew = *(const uint32_t*)(base + 0x3C);
    const uint8_t* nt = base + e_lfanew;
    if (*(const uint32_t*)nt != 0x00004550) return false;    // "PE\0\0"
    uint32_t sizeOfImage = *(const uint32_t*)(nt + 4 + 20 + 56);   // OptionalHeader.SizeOfImage
    start = reinterpret_cast<uintptr_t>(base);
    end = start + sizeOfImage;
    return sizeOfImage > 0 && end > start;
}

// 目标地址像不像函数入口(序言/跳板启发式): 过滤扫描中随机落在模块内的假目标.
// 接受有帧指针(push ebp; mov ebp,esp)、无帧指针(/O2 常见: push reg / sub esp /
// mov/lea 直接读参)、SEH 序言与 jmp 跳板——覆盖面取宽: 真目标被误拒的代价
// (解析失败, 绘制退回旧路径)大于假目标被误收的代价(SEH 保险会兜住).
bool LooksLikePrologue(uintptr_t a) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(a);
    if (!IsExecutablePtr(p)) return false;
    uint8_t b0 = p[0];
    if (b0 == 0xE9) return true;                        // jmp 跳板(仍是可调用入口)
    if (b0 == 0x8B && p[1] == 0xFF) return true;        // mov edi,edi 热补丁前缀
    if (b0 == 0x55) return true;                        // push ebp
    if (b0 >= 0x50 && b0 <= 0x57) return true;          // push reg
    if (b0 == 0x68 || b0 == 0x6A) return true;          // push imm
    if (b0 == 0x83 || b0 == 0x81) return true;          // sub esp,imm
    if (b0 == 0x8B || b0 == 0x89 || b0 == 0x8D) return true;   // mov/lea(无帧函数直接读参)
    if (b0 == 0x64) return true;                        // mov eax,fs:[0](SEH)
    if (b0 == 0xA1) return true;                        // mov eax,[moffs]
    if (b0 >= 0xB8 && b0 <= 0xBF) return true;          // mov reg,imm32
    return false;
}

// ============================================================================
// x86 指令长度解码(仅覆盖 MSVC x86 常见指令, 用于 PaintTraverseEx 函数体线性
// 扫描定位 E8 调用; 遇到无法识别的字节返回 0, 调用方中止扫描并放弃解析)
// ============================================================================
int X86InstrLen(const uint8_t* p, const uint8_t* end) {
    if (!p || p >= end) return 0;
    bool opSize = false;
    for (;;) {
        if (p >= end) return 0;
        uint8_t b = *p;
        if (b == 0x66) { opSize = true; ++p; }
        else if (b == 0x67 || b == 0x64 || b == 0x65 || b == 0x2E || b == 0x3E ||
                 b == 0xF0 || b == 0xF2 || b == 0xF3) { ++p; }
        else break;
    }
    uint8_t b = *p;
    // ModRM 后的附加长度(disp/sib/imm), 返回值含 ModRM 字节本身
    auto modrmLen = [&](const uint8_t* m, int imm8, int imm32) -> int {
        if (m >= end) return 0;
        uint8_t mb = *m;
        int n = 1;
        uint8_t mod = mb >> 6;
        uint8_t rm = mb & 7;
        if (mod == 3) {
            // 寄存器直接寻址: 无 disp
        } else if (rm == 4) {
            if (m + 1 >= end) return 0;
            uint8_t sib = *(m + 1);
            ++n;
            if ((sib & 7) == 5 && mod == 0) n += 4;      // disp32
            else if (mod == 1) n += 1;
            else if (mod == 2) n += 4;
        } else {
            if (rm == 5 && mod == 0) n += 4;             // disp32
            else if (mod == 1) n += 1;
            else if (mod == 2) n += 4;
        }
        n += imm8 + imm32;
        return n;
    };

    if (b == 0x0F) {
        if (p + 1 >= end) return 0;
        uint8_t b2 = p[1];
        if (b2 >= 0x80 && b2 <= 0x8F) return 6;                  // Jcc rel32
        if (b2 == 0x1F || b2 == 0x38 || b2 == 0x3A) {           // nop 族 / 3 字节 opcode 族
            int n = modrmLen(p + 2, (b2 == 0x3A) ? 1 : 0, 0);
            return n <= 0 ? 0 : 2 + n;
        }
        if (b2 == 0x70 || b2 == 0x71 || b2 == 0x72 || b2 == 0x73 ||
            b2 == 0xC2 || b2 == 0xC4 || b2 == 0xC5 || b2 == 0xC6) {
            int n = modrmLen(p + 2, 1, 0);                      // SSE 移位/比较: +imm8
            return n <= 0 ? 0 : 2 + n;
        }
        if (b2 == 0x05 || b2 == 0x06 || b2 == 0x0B || b2 == 0x0E ||
            b2 == 0x31 || b2 == 0x32 || b2 == 0xA2 || b2 == 0xA4 || b2 == 0xAA) {
            return 2;                                            // 无 ModRM 的系统类指令
        }
        int n = modrmLen(p + 2, 0, 0);                          // 其余默认 ModRM
        return n <= 0 ? 0 : 2 + n;
    }
    if (b <= 0x3F) { int n = modrmLen(p + 1, 0, 0); return n <= 0 ? 0 : 1 + n; }
    if (b <= 0x5F) return 1;                                     // INC/DEC reg, PUSH/POP reg
    if (b == 0x60 || b == 0x61) return 1;                        // PUSHA/POPA
    if (b == 0x62 || b == 0x63) { int n = modrmLen(p + 1, 0, 0); return n <= 0 ? 0 : 1 + n; }
    if (b == 0x68) return 5;                                     // push imm32
    if (b == 0x69) { int n = modrmLen(p + 1, 0, 4); return n <= 0 ? 0 : 1 + n; }
    if (b == 0x6A) return 2;                                     // push imm8
    if (b == 0x6B) { int n = modrmLen(p + 1, 1, 0); return n <= 0 ? 0 : 1 + n; }
    if (b >= 0x6C && b <= 0x6F) return 1;                        // INS/OUTS
    if (b >= 0x70 && b <= 0x7F) return 2;                        // Jcc rel8
    if (b == 0x80 || b == 0x82 || b == 0x83) { int n = modrmLen(p + 1, 1, 0); return n <= 0 ? 0 : 1 + n; }
    if (b == 0x81) { int n = modrmLen(p + 1, 0, opSize ? 2 : 4); return n <= 0 ? 0 : 1 + n; }
    if (b == 0x84 || b == 0x85 || b == 0x86 || b == 0x87 ||
        (b >= 0x88 && b <= 0x8B) || b == 0x8C || b == 0x8D || b == 0x8E || b == 0x8F) {
        int n = modrmLen(p + 1, 0, 0);
        return n <= 0 ? 0 : 1 + n;
    }
    if (b == 0x90) return 1;                                     // nop
    if (b >= 0x91 && b <= 0x97) return 1;                        // xchg eax,reg
    if (b == 0x98 || b == 0x99) return 1;                        // cbw/cwd
    if (b == 0x9A) return 7;                                     // callf(罕见)
    if (b == 0x9B) return 1;                                     // wait
    if (b >= 0x9C && b <= 0x9F) return 1;
    if (b >= 0xA0 && b <= 0xA3) return 5;                        // mov moffs
    if (b >= 0xA4 && b <= 0xA7) return 1;                        // movs
    if (b == 0xA8 || b == 0xA9) return opSize ? 3 : 5;           // test imm
    if (b >= 0xAA && b <= 0xAF) return 1;                        // stos/lods/scas
    if (b >= 0xB0 && b <= 0xB7) return 2;                        // mov reg,imm8
    if (b >= 0xB8 && b <= 0xBF) return 5;                        // mov reg,imm32
    if (b == 0xC0 || b == 0xC1) { int n = modrmLen(p + 1, 1, 0); return n <= 0 ? 0 : 1 + n; }
    if (b == 0xC2) return 3;                                     // ret imm16
    if (b == 0xC3) return 1;                                     // ret
    if (b == 0xC4 || b == 0xC5) { int n = modrmLen(p + 1, 0, 0); return n <= 0 ? 0 : 1 + n; }
    if (b == 0xC6) { int n = modrmLen(p + 1, 1, 0); return n <= 0 ? 0 : 1 + n; }
    if (b == 0xC7) { int n = modrmLen(p + 1, 0, opSize ? 2 : 4); return n <= 0 ? 0 : 1 + n; }
    if (b == 0xC8) return 4;                                     // enter(罕见)
    if (b == 0xC9) return 1;                                     // leave
    if (b == 0xCA) return 3;
    if (b == 0xCB || b == 0xCC || b == 0xCE || b == 0xCF) return 1;
    if (b == 0xCD) return 2;
    if (b >= 0xD0 && b <= 0xD3) { int n = modrmLen(p + 1, 1, 0); return n <= 0 ? 0 : 1 + n; }
    if (b == 0xD4 || b == 0xD5) return 2;
    if (b == 0xD6 || b == 0xD7) return 1;
    if (b >= 0xD8 && b <= 0xDF) {                                // x87
        if (p + 1 >= end) return 0;
        if ((p[1] & 0xC0) == 0xC0) return 2;                     // 寄存器操作
        int n = modrmLen(p + 1, 0, 0);
        return n <= 0 ? 0 : 1 + n;
    }
    if (b >= 0xE0 && b <= 0xE3) return 2;                        // loop/jcxz
    if (b >= 0xE4 && b <= 0xE7) return 2;                        // in/out
    if (b == 0xE8 || b == 0xE9) return 5;                        // call/jmp rel32
    if (b == 0xEA) return 7;
    if (b == 0xEB) return 2;                                     // jmp rel8
    if (b >= 0xEC && b <= 0xEF) return 1;
    if (b == 0xF1 || b == 0xF4 || b == 0xF5) return 1;
    if (b == 0xF6 || b == 0xF7) {                                // group3: /0 /1 有 imm
        if (p + 1 >= end) return 0;
        uint8_t grp = (p[1] >> 3) & 7;
        int n = modrmLen(p + 1, (grp == 0) ? 1 : 0,
                         (grp == 1 && !opSize) ? 4 : 0);
        return n <= 0 ? 0 : 1 + n;
    }
    if (b == 0xF8 || b == 0xF9 || b == 0xFA || b == 0xFB || b == 0xFC || b == 0xFD) return 1;
    if (b == 0xFE || b == 0xFF) { int n = modrmLen(p + 1, 0, 0); return n <= 0 ? 0 : 1 + n; }
    return 0;   // 无法识别
}

// ============================================================================
// 运行时解析 StartDrawing/FinishDrawing(治本链路的最后一块)
//
// 背景(为什么需要这个函数): UI 每帧绘制挂在 IEngineVGui::Paint(虚表 14)上,
// 但该钩子运行在引擎的 UIPANELS 绘制阶段之后——此时 matsurface 的 2D 批已结束,
// 直接调用 DrawXxx 只会把图元追加进一个不会再被提交的批里. 表现: 单人游戏内
// 恰好有后续绘制周期把批冲掉所以能看到, 主菜单没有后续周期 -> 永不显示
// (2026-08-22 用户实测确认). 修复 = 学 SAR: 用 StartDrawing/FinishDrawing 包住
// 我们的绘制, 画完立即提交.
//
// 解析方法(为什么运行时扫描): 该对函数不是 ISurface 虚表成员, 无法按槽位取;
// SAR 用 PaintTraverseEx 函数体内的固定字节偏移(+127/+603)读取, 而函数体偏移
// 随游戏版本漂移(用户版本上该偏移已失效). 但 PaintTraverseEx 自身是虚表函数
// (索引 117, SAR 9568 实测, 与其余已验证索引同源, 槽位不漂移)——
// 从虚表拿到函数入口后, 对其函数体做 x86 线性扫描即可版本无关地找到那对调用.
//
// 选对策略(2026-08-22 第四轮, 用户实测教训): 早期版本按"调用点前 4 条指令内
// 是否有压栈/写栈"区分 Start/Finish——结果用户版本实测 starts=3 fins=0:
// FinishDrawing 调用点前可能有无关压栈(前一条调用残留的参数准备/寄存器保存),
// 分类完全失效. 现改为**顺序选对**: PaintTraverseEx 函数体内**首个**目标落在
// vguimatsurface.dll 内的 E8 调用 = StartDrawing, **末个** = FinishDrawing
// (SAR 9568 实测 +127/+603 正是首/末位置; 压栈分类仅作诊断日志保留).
// 另: 扫描不再停在裸 ret 上——函数体内可能有早退路径的 ret(停在它上面会把
// Finish 漏掉, 这正是 fins=0 的另一个可能原因); 只有 ret 后跟 int3 填充(0xCC)
// 才是真正的函数结束, 或直接遇到 0xCC 也结束.
//
// 安全设计: 任何一步失败都返回 false(不冒险调用错误地址; 绘制由 PaintTraverse
// 面板路径兜底); 调用处还有 SEH 保险, 若版本差异导致这对函数签名不符而崩溃,
// 会自动永久禁用括号并回退(g_BracketFailed). 失败原因与候选数写入
// g_ResolveFailCode 等诊断变量, p2ds_ui_status 可查; 首次失败会把全部候选
// 偏移打印到控制台, 供下一步定位版本差异.
// ============================================================================
bool ResolveDrawBracket() {
    g_StartDrawing = nullptr;
    g_FinishDrawing = nullptr;
    g_ResolveFailCode = 0;
    g_ResolveStarts = 0;
    g_ResolveFins = 0;
    // 注意: 这里不重置 g_BracketCandsLogged(候选清单只允许打印一次, 防重试刷屏)
    if (!g_Surface || g_BracketFailed) { g_ResolveFailCode = 4; return false; }

    uintptr_t paintEx = VMT<uintptr_t>(g_Surface, IDX_SURF_PAINTTRAVERSE_EX);
    if (!paintEx || !IsExecutablePtr(reinterpret_cast<const void*>(paintEx))) {
        g_ResolveFailCode = 4;   // PaintTraverseEx 地址不可用
        return false;
    }

    uintptr_t msStart = 0, msEnd = 0;
    if (!GetModuleBounds("vguimatsurface.dll", msStart, msEnd)) {
        g_ResolveFailCode = 4;   // 模块范围获取失败
        return false;
    }

    struct Cand { uintptr_t site; uintptr_t target; bool push; };
    Cand cands[16];
    int nCands = 0;

    const uint8_t* p = reinterpret_cast<const uint8_t*>(paintEx);
    const uint8_t* limit = p + 8192;   // 函数体一般 1~3KB, 8192 留足版本差异余量
    uint8_t prevOps[4] = {0, 0, 0, 0};
    int prevCnt = 0;

    while (p < limit) {
        uint8_t op = *p;
        // 函数结束判定: ret/ret-imm 后跟 int3 填充才是真结束; 早退路径的 ret
        // 后面还有代码, 必须跳过继续扫(否则 Finish 候选被漏掉)
        bool fnEnd = false;
        if (op == 0xCC) {
            fnEnd = true;
        } else if (op == 0xC3) {
            fnEnd = (p + 1 >= limit || p[1] == 0xCC);
        } else if (op == 0xC2) {
            fnEnd = (p + 3 >= limit || p[3] == 0xCC);
        }
        if (fnEnd) break;

        int len = X86InstrLen(p, limit);
        if (len <= 0) {
            g_ResolveFailCode = 1;   // 解码失败: 放弃(防误判地址)
            return false;
        }

        if (op == 0xE8 && p + 5 <= limit) {
            int rel = 0;
            memcpy(&rel, p + 1, 4);
            uintptr_t tgt = reinterpret_cast<uintptr_t>(p + 5) + static_cast<intptr_t>(rel);
            if (tgt >= msStart && tgt < msEnd && LooksLikePrologue(tgt)) {
                bool stackArg = false;   // 仅作诊断分类: 调用点前 4 条指令内有压栈/写栈
                for (int i = 0; i < prevCnt; ++i) {
                    uint8_t o = prevOps[i];
                    if ((o >= 0x50 && o <= 0x57) || o == 0x68 || o == 0x6A ||
                        o == 0xFF || o == 0x89) {
                        stackArg = true;
                        break;
                    }
                }
                if (nCands < 16) {
                    cands[nCands].site = reinterpret_cast<uintptr_t>(p);
                    cands[nCands].target = tgt;
                    cands[nCands].push = stackArg;
                    ++nCands;
                }
                if (stackArg) ++g_ResolveStarts;
                else ++g_ResolveFins;
            }
        }

        if (prevCnt < 4) {
            prevOps[prevCnt++] = op;
        } else {
            prevOps[0] = prevOps[1];
            prevOps[1] = prevOps[2];
            prevOps[2] = prevOps[3];
            prevOps[3] = op;
        }
        p += len;
    }

    if (nCands < 2) {
        g_ResolveFailCode = 2;   // 候选不足(无法成对)
        if (!g_BracketCandsLogged) {
            g_BracketCandsLogged = true;   // 只打印一次, 避免每 2 秒重试刷屏
            ConsoleMsg("P2DS: bracket scan found %d matsurface calls in PaintTraverseEx:\n", nCands);
            for (int i = 0; i < nCands; ++i) {
                ConsoleMsg("P2DS:   cand[%d] +%d%s\n", i,
                           static_cast<int>(cands[i].site - paintEx),
                           cands[i].push ? " (push)" : "");
            }
        }
        return false;
    }

    // 顺序选对: 首个候选 = StartDrawing, 末个候选 = FinishDrawing
    // (SAR 9568 实测首/末即这对括号; 用户版本上压栈分类已证明不可靠, 勿再用)
    uintptr_t sSite = cands[0].site;
    uintptr_t fSite = cands[nCands - 1].site;
    if (sSite >= fSite) { g_ResolveFailCode = 3; return false; }               // 顺序异常
    if (sSite - paintEx > 2048) { g_ResolveFailCode = 3; return false; }       // Start 调用点应在函数前部
    if (fSite - paintEx < 64) { g_ResolveFailCode = 3; return false; }         // Finish 调用点应在函数后部

    g_StartDrawing = reinterpret_cast<FnStartDrawing>(cands[0].target);
    g_FinishDrawing = reinterpret_cast<FnFinishDrawing>(cands[nCands - 1].target);
    g_BracketResolved = true;
    ConsoleMsg("P2DS: draw bracket resolved: Start=+%d Finish=+%d (scanned PaintTraverseEx, %d cands)\n",
               static_cast<int>(sSite - paintEx), static_cast<int>(fSite - paintEx), nCands);
    return true;
}

// ============================================================================
// UI 缩放(分辨率适配): 所有 UI 尺寸经 S() 缩放, 缩放系数 = 当前字体字高 / 基准字高
// ============================================================================
int S(float v) {
    return static_cast<int>(v * g_UIScale + 0.5f);
}

HFont FontByName(const char* name) {
    if (!g_Scheme || !GetFont) return 0;
    return GetFont(g_Scheme, name, false);
}

// 分辨率变化时调用: 目标字高 = 基准字高 * 屏高/1080(限幅 0.8~1.4),
// 从候选 scheme 字体里选字高最接近者, 并据此刷新 UI 缩放.
// 不存在的字体名 GetFont 返回 0, 安全跳过; 全部失败则保持基准字体(缩放 1.0).
void PickUiScale() {
    float s = (g_ScrH > 0) ? static_cast<float>(g_ScrH) / 1080.0f : 1.0f;
    if (s < 0.8f) s = 0.8f;
    if (s > 1.4f) s = 1.4f;
    const int target = static_cast<int>(g_FontBaseTall * s + 0.5f);

    HFont best = g_FontDefault;
    int bestTall = g_FontBaseTall;
    const char* names[] = { "DefaultFixedOutline", "DefaultFixed", "MenuLarge", "MenuSmall" };
    for (const char* n : names) {
        HFont f = FontByName(n);
        if (!f || !GetFontTall) continue;
        int tall = GetFontTall(g_Surface, f);
        if (tall <= 0) continue;
        int d = tall - target; if (d < 0) d = -d;
        int db = bestTall - target; if (db < 0) db = -db;
        if (d < db) {
            best = f;
            bestTall = tall;
        }
    }
    g_Font = best;
    g_UIScale = (g_FontBaseTall > 0)
        ? static_cast<float>(bestTall) / static_cast<float>(g_FontBaseTall)
        : 1.0f;
    if (g_UIScale < 0.8f) g_UIScale = 0.8f;
    if (g_UIScale > 1.4f) g_UIScale = 1.4f;
}

// 弹窗高度(所有控件布局的基准): v0.4.0 因设置页新增"语音朗读"开关 + 音量滑条
// + 音色切换 由 380 增高到 500(2026-11-14). 改这里就知道要同步 ProcessInput 的命中框.
#define P2DS_POPUP_H 530.0f

// 弹窗位置: 锚定在菜单栏正下方(无缝衔接), 随菜单栏移动; 菜单栏加宽后两者同宽对齐
void CalcPopupPos(int& px, int& py) {
    const int popW = S(480.0f);
    px = g_BarX;
    if (px < 0) px = 0;
    if (px + popW > g_ScrW) px = g_ScrW - popW;
    const int popH = S(P2DS_POPUP_H);
    py = g_BarY + S(34.0f);   // 菜单栏底边, 弹窗边框上移 2px 与之重叠 => 无缝(随菜单栏竖直移动)
    if (py + popH > g_ScrH) py = g_ScrH - popH;   // 兜底: 屏幕过小时保证弹窗完整可见
    if (py < 0) py = 0;
}

// 前向声明: ConVar 赋值函数(定义在后文的 ConVar 区块, 前面多处使用)
void SetVarString(ConVar* v, const char* value);

// 前向声明: 对话浮层与相关入口(定义在后文的聊天输出区块, 绘制钩子/输入处理使用)
void DrawChatOverlay();
void DrawAsrBox();             // 语音输入悬浮框(v0.5.0: 录音/识别/结果); 定义同下
void DrawChatButton();
void ToggleChatVisible();
void AskDeepSeek(const char* user);
void PollChatInput();          // 对话输入框交互(钩子节流块调用)
void ClearChatContext();       // 清空上下文(浮层 + 历史轮次 + 开新会话文件)
void StopChatNow();           // 立即停止模型输出(2026-08-24): 同 Clear 的硬停但不清历史/浮层/输入框
void StartAutoPlay();         // 开启自动游玩(2026-08-24): 见 OnAutoPlayChanged
void StopAutoPlay();          // 结束自动游玩(2026-08-24): 硬停 + 恢复模型/普通历史 + 解锁输入
void SetAutoPlayAndSave(bool on);          // 设置页开关: 设 cvar 触发 OnAutoPlayChanged
void AutoPlayWatchStart();    // 输出结束 -> 启动静止观察(2026-08-24)
void AutoPlayShot();          // 静止/hold 结束 -> 自动截图(完成后发消息给 AI)
void PollAutoPlayWatch();     // 每帧观察轮询(挂 PollChat)
// (PollAsrResult 定义在匿名命名空间之外、PollChat 之前(与 PollVisionStep 同型, 见上条注记);
//  这里不要再声明, 否则匿名命名空间内多出一个同名内部函数 -> C2668 调用不明确, 2026-11-14)
void NotifyAutoShotFailed(const char* reason);   // 观察截图失败/超时 -> 通知 AI(2026-08-24+)
bool QueueHold(const char* plusCmd, float secs, bool allowDup = false);   // hold 队列公共入口(<<A:>>/p2ds_hold 共用, 2026-08-24; allowDup=瞬时动作连写串行化, 2026-08-24+)
bool GetLocalViewAngles(float* pitch, float* yaw);     // 本地玩家视角(QAngle, <<A:look>> 用)
int  ProcessAutoPlayActions(const char* reply, char* result, size_t cap);   // <<A:>> 动作解析执行
void AddChatLine(bool fromUser, const char* text);   // 聊天浮层加一行(定义在聊天输出区块)
void SwitchHistoryMode(bool vision);                 // 识图/文本模式切换历史(定义见 ClearChatContext 后)
void SnapSendScreenshot();        // 看图模式"截图并发送"按钮(定义见 RequestScreenshot 后)
bool RequestScreenshot(const char* name);   // 截图请求(定义在后; autoplay 观察回环先调用, 2026-08-24)
// (PollVisionStep 声明在 P2dsUI.hpp 的 p2dsui 命名空间——定义在匿名命名空间之外,
//  与 PollChat 同作用域, 2026-08-23 曾因声明放错作用域导致 LNK2001)
void OpenDeepSeekPlatform();   // 设置页链接(ProcessInput 调用, 定义在命令回调区)
void UpdatePromptsFiles();     // 设置页按钮: 删旧运行时提示词/关卡描述并重新释放(2026-08-21)
// 读运行时系统提示词, 缺失写内嵌版(UpdatePromptsFiles 用).
// mode: -1=按当前 g_AutoPlay 选择(autoplay 模式用 autoplay 版, 2026-08-24),
//       0=强制主版(system_prompt.txt), 1=强制 autoplay 版(system_prompt_autoplay.txt)
void LoadSystemPrompt(char* out, size_t cap, int mode = -1);

// 说话热键行(设置页, v0.5.0): 文本框宽度随文字实时收放 + 右侧 Clear 按钮.
// 命中测试(ProcessInput)与绘制(DrawPopup)共用同一份几何, 两处永远一致.
// (定义在 DeepSeek 对话浮层的 CharW/CharWRealF 之后 -- 那里才有文本度量工具)
int  TextWidthFont(const char* text, int tall);
void VoiceKeyBoxLabel(char* out, size_t cap);
void GetVoiceKeyRowGeometry(int px, char* label, size_t cap,
                            int& boxX0, int& boxX1, int& clrX0, int& clrX1);

// ============================================================================
// 绘制辅助
// ============================================================================
void DrawFilledCircle(int cx, int cy, int radius, Color clr) {
    const int r2 = radius * radius;
    DrawSetColor(g_Surface, clr.r, clr.g, clr.b, clr.a);
    for (int y = -radius; y <= radius; ++y) {
        int x = static_cast<int>(std::sqrt(static_cast<float>(r2 - y * y)) + 0.5f);
        DrawLine(g_Surface, cx - x, cy + y, cx + x, cy + y);
    }
}

void DrawRect(int x0, int y0, int x1, int y1, Color clr) {
    DrawSetColor(g_Surface, clr.r, clr.g, clr.b, clr.a);
    DrawFilledRect(g_Surface, x0, y0, x1, y1);
}

void DrawTextWith(HFont font, int x, int y, Color clr, const char* text) {
    if (!font) return;
    DrawSetTextFont(g_Surface, font);
    DrawSetTextColor(g_Surface, clr);
    DrawColoredText(g_Surface, font, x, y, clr.r, clr.g, clr.b, clr.a, "%s", text);
}

void DrawText(int x, int y, Color clr, const char* text) {
    DrawTextWith(g_Font, x, y, clr, text);
}

// ============================================================================
// 图标纹理(像素内嵌于 DLL, DrawSetTextureRGBA 上传)
//
// 注意: IsTextureIDValid 对未上传的纹理也会返回非零值(实测 257),
// 不能作为"已上传"的判断依据; 改用 DrawGetTextureSize 的尺寸判断.
// ============================================================================
bool IconEnsureUploaded() {
    if (!g_Surface || !DrawSetTextureRGBA) return false;
    if (g_IconTexture == -1) {
        g_IconTexture = CreateNewTextureID(g_Surface, true);
        if (g_IconTexture == -1) return false;
    }

    // 尺寸正确 = 已上传成功
    int tw = 0, th = 0;
    if (DrawGetTextureSize) {
        DrawGetTextureSize(g_Surface, g_IconTexture, tw, th);
        if (tw == kP2dsIconW && th == kP2dsIconH) {
            return true;
        }
    }

    // 未上传(或失效): 节流重传
    ULONGLONG now = GetTickCount64();
    if (now - g_LastIconTryTick < 1000) return false;
    g_LastIconTryTick = now;

    DrawSetTextureRGBA(g_Surface, g_IconTexture, kP2dsIconPixels, kP2dsIconW, kP2dsIconH);
    return true;   // 上传后即尝试绘制
}

// ============================================================================
// p2ds_content 目录与设置持久化
// ============================================================================
void InitContentDir() {
    char exe[MAX_PATH] = {0};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    char* slash = strrchr(exe, '\\');
    if (slash) *(slash + 1) = 0;

    snprintf(g_ContentDir, sizeof(g_ContentDir), "%sp2ds_content", exe);
    snprintf(g_ConvDir, sizeof(g_ConvDir), "%s\\conversations", g_ContentDir);

    CreateDirectoryA(g_ContentDir, nullptr);   // 已存在则忽略
    CreateDirectoryA(g_ConvDir, nullptr);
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
    ConsoleMsg("P2DS: releasing level descriptions to %s (%d embedded)\n",
               dir, kP2dsLevelFileCount);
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
        ConsoleMsg("P2DS: level descriptions: %d written, %d kept, %d failed\n",
                   written, kept, failed);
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
        ConsoleMsg("P2DS: level descriptions: %d embedded, %d missing, "
                   "writing in background (load not blocked)\n",
                   kP2dsLevelFileCount, kP2dsLevelFileCount - g_LevelWriteKept);
    } else {
        ConsoleMsg("P2DS: level descriptions: %d kept, 0 missing (fast path)\n",
                   kP2dsLevelFileCount);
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
        ConsoleMsg("P2DS: level descriptions: %d written, %d kept, %d failed "
                   "(background done)\n",
                   g_LevelWriteWritten, g_LevelWriteKept, g_LevelWriteFailed);
    }
}

// 释放 autoplay 系统提示词到运行时目录(2026-08-24, 用户要求):
// 与主 system_prompt.txt 的"已存在则不覆盖"策略**相反**——autoplay 提示词
// 每次插件加载都**无条件覆盖**(内嵌版总是最新; 它是开发中的功能, 不需要玩家
// 自定义, 避免旧运行时文件让新协议一直不生效). 内嵌数组由 gen_prompt.ps1
// 从 assets\system_prompt_autoplay.txt 生成(kP2dsSystemPromptAutoplay).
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

void LoadSettings() {
    // 设置以 cfg 形式保存(可执行的控制台脚本), 逐行解析
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\settings.cfg", g_ContentDir);
    FILE* f = fopen(path, "r");
    if (!f) return;

    bool legacyVision = false;   // 旧版 p2ds_vision 独立开关行(2026-08-23 起并入 Model 栏)
    char line[600];
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = 0;
        }
        if (strncmp(line, "p2ds_model ", 11) == 0) {
            const char* a = line + 11;
            // 2026-11-14: 只剩两个模型. vision 先判 —— 旧 cfg 里可能存
            // "deepseek-v4-flash-vision-exp"(含 flash 子串) 或 "vision" / "3",
            // 这些都归一化成 Flash(它自带看图, 能力没丢).
            if (strcmp(a, "3") == 0 || NameContains(a, "vision")) {
                snprintf(g_Model, sizeof(g_Model), "%s", P2DS_MODEL_FLASH);
            } else if (strcmp(a, "2") == 0 || NameContains(a, "pro")) {
                snprintf(g_Model, sizeof(g_Model), "%s", P2DS_MODEL_PRO);
            } else {
                snprintf(g_Model, sizeof(g_Model), "%s", P2DS_MODEL_FLASH);   // "1"/flash/未知
            }
        } else if (strncmp(line, "p2ds_key ", 9) == 0) {
            snprintf(g_Key, sizeof(g_Key), "%s", line + 9);
        } else if (strncmp(line, "p2ds_thinking ", 14) == 0) {
            g_Thinking = IsTruthy(line + 14);
        } else if (strncmp(line, "p2ds_search ", 12) == 0) {
            g_Search = IsTruthy(line + 12);
        } else if (strncmp(line, "p2ds_fetch ", 11) == 0) {
            // 网页抓取(v0.5.0, 2026-11-14): 允许 AI 用 <<FETCH:url>> 自己抓页面(默认开)
            g_FetchEnabled = IsTruthy(line + 11);
        } else if (strncmp(line, "p2ds_tts_volume ", 16) == 0) {
            // 语音朗读音量(v0.4.0): 0-100, 越界钳制(未写过 = 默认 100)
            int v = atoi(line + 16);
            if (v < 0) v = 0;
            if (v > 100) v = 100;
            g_TtsVolume = v;
        } else if (strncmp(line, "p2ds_tts_voice ", 15) == 0) {
            // 发音人(v0.4.0): 只接受 stella / tide, 其它值一律回落 stella
            snprintf(g_TtsVoice, sizeof(g_TtsVoice), "%s",
                     NameContains(line + 15, "tide") ? "tide" : "stella");
        } else if (strncmp(line, "p2ds_tts_max_chars ", 19) == 0) {
            // 单次朗读计费字符上限(v0.5.0): 50..4000, 越界钳制(未写过 = 默认 300)
            int v = atoi(line + 19);
            if (v < 50) v = 50;
            if (v > P2DS_TTS_MAX_CHARS_LIMIT) v = P2DS_TTS_MAX_CHARS_LIMIT;
            g_TtsMaxChars = v;
        } else if (strncmp(line, "p2ds_tts ", 9) == 0) {
            // 语音朗读开关(v0.4.0): 默认关, 玩家在设置页开启后才写入 1
            g_Tts = IsTruthy(line + 9);
        } else if (strncmp(line, "p2ds_asr_send ", 14) == 0) {
            // 语音输入(v0.5.0): 识别完是否直接当提问发出去(默认 1)
            g_AsrSend = IsTruthy(line + 14);
        } else if (strncmp(line, "p2ds_asr_max_sec ", 17) == 0) {
            // 语音输入(v0.5.0): 单次录音秒数上限, 钳制到 1..120(官方 120 秒限制)
            int v = atoi(line + 17);
            if (v < 1) v = 1;
            if (v > 120) v = 120;
            g_AsrMaxSec = v;
        } else if (strncmp(line, "p2ds_asr ", 9) == 0) {
            // 语音输入总开关(v0.5.0): 默认开(不占资源, 只有按住热键才录音)
            g_Asr = IsTruthy(line + 9);
        } else if (strncmp(line, "p2ds_asrbox ", 12) == 0) {
            // 语音输入悬浮框开关(v0.5.0): 默认开(纯本地绘制, 不花 token)
            g_AsrBox = IsTruthy(line + 12);
        } else if (strncmp(line, "p2ds_voice_key ", 15) == 0) {
            // 说话热键(v0.5.0): 引擎按键名(mouse3 / v / f5 ...), 空 = 未绑定.
            // 只留字母数字, 统一小写 —— 键名不会含空格/标点, 顺手挡掉手写 cfg 的脏值
            char key[24] = {0};
            size_t n = 0;
            const char* src = line + 15;
            for (size_t i = 0; src[i] && n + 1 < sizeof(key); ++i) {
                unsigned char c = (unsigned char)src[i];
                if (c == '\r' || c == '\n' || c == ' ' || c == '\t') break;
                if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
                if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) key[n++] = (char)c;
            }
            key[n] = 0;
            snprintf(g_VoiceKey, sizeof(g_VoiceKey), "%s", key);
        } else if (strncmp(line, "p2ds_levelbrief ", 16) == 0) {
            // 进关首问自动附带要点(v0.5.0): 默认开(省一轮往返)
            g_LevelBrief = IsTruthy(line + 16);
        }
        // 2026-08-24: p2ds_autoplay **不持久化**——每次载入插件都从普通模式
        // 开始(用户要求: 载入时默认不要开启自动游玩, 防止误切会话历史);
        // 旧 cfg 里残留的 p2ds_autoplay 1 行被忽略, SaveSettings 重写后自净.
        else if (strncmp(line, "p2ds_vision ", 12) == 0) {
            legacyVision = IsTruthy(line + 12);   // 旧版独立开关, 仅做迁移(2026-08-23)
        }
    }
    fclose(f);
    // 2026-11-14: 看图能力跟着模型走 —— Flash 自带图像理解, Pro 没有.
    // 旧 cfg 的 p2ds_vision 1(2026-08-23 就已并入 Model 栏)现在无意义:
    // Flash 本来就是默认且带看图, 迁移等于什么都不用做.
    (void)legacyVision;
    g_Vision = (strcmp(g_Model, P2DS_MODEL_FLASH) == 0);
}

void SaveSettings() {
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\settings.cfg", g_ContentDir);
    FILE* f = fopen(path, "w");
    if (!f) return;
    // 2026-08-24: p2ds_autoplay 是运行时开关, 不写入 cfg——每次载入插件都从
    // 普通模式开始(用户要求), 旧的 p2ds_autoplay 行随重写自动移除
    // v0.4.0 追加语音朗读三项(2026-11-14): 开关 / 音量 / 发音人.
    // 旧 cfg 没有这三行 -> LoadSettings 走默认值(关 + 80% + stella), 无需迁移.
    // v0.5.0 追加语音输入三项(2026-11-14): 总开关 / 是否直接发送 / 录音秒数上限.
    // v0.5.0 追加语音输入悬浮框一项: p2ds_asrbox(录音/识别/结果面板).
    // v0.5.0 追加关卡要点一项: 首问附带要点开关(顶部卡片 2026-11-14 已取消).
    // v0.5.0 追加说话热键一项: p2ds_voice_key(引擎按键名, 空 = 未绑定).
    // v0.5.0 追加网页抓取一项: p2ds_fetch(AI 能否用 <<FETCH:url>> 自己抓页面).
    fprintf(f, "p2ds_model %s\np2ds_key %s\np2ds_thinking %d\np2ds_search %d\n"
               "p2ds_tts %d\np2ds_tts_volume %d\np2ds_tts_voice %s\np2ds_tts_max_chars %d\n"
               "p2ds_asr %d\np2ds_asr_send %d\np2ds_asr_max_sec %d\np2ds_asrbox %d\n"
               "p2ds_levelbrief %d\np2ds_voice_key %s\np2ds_fetch %d\n",
            g_Model, g_Key, g_Thinking ? 1 : 0, g_Search ? 1 : 0,
            g_Tts ? 1 : 0, g_TtsVolume, g_TtsVoice, g_TtsMaxChars,
            g_Asr ? 1 : 0, g_AsrSend ? 1 : 0, g_AsrMaxSec, g_AsrBox ? 1 : 0,
            g_LevelBrief ? 1 : 0, g_VoiceKey, g_FetchEnabled ? 1 : 0);
    fclose(f);
}

// ============================================================================
// 保存入口(唯一持久化路径 = settings.cfg 的 cfg 文本; 直接写, 不依赖 change 回调)
// ============================================================================
void SaveKeyAndSync() {
    // 空密钥不覆盖已有密钥(聚焦会清空编辑缓冲, 直接保存会抹掉旧密钥)
    if (g_KeyEdit[0] == 0) {
        g_SaveFeedbackUntil = GetTickCount64() + 3000;
        if (g_Key[0]) {
            snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
                     "Key field empty - existing key kept");
            ConsoleMsg("P2DS: key field empty, existing key kept (%d chars)\n",
                       (int)strlen(g_Key));
        } else {
            snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
                     "Key field empty - nothing to save");
            ConsoleMsg("P2DS: key field empty, nothing saved\n");
        }
        return;
    }
    snprintf(g_Key, sizeof(g_Key), "%s", g_KeyEdit);
    SaveSettings();
    if (g_VarKey) SetVarString(g_VarKey, g_Key[0] ? P2DS_KEY_MASK : "");   // cvar 值只保留掩码
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: settings saved (key %d chars)\n", (int)strlen(g_Key));
}

void SetModelAndSave(const char* canonical) {
    if (g_AutoPlay) {
        // 2026-08-24: 自动游玩期间模型锁定 Flash(它自带看图), 玩家无法更改
        ConsoleMsg("P2DS: model is locked to Flash while autoplay is on\n");
        return;
    }
    bool wasVision = g_Vision;
    snprintf(g_Model, sizeof(g_Model), "%s", canonical);
    SaveSettings();
    if (g_VarModel) SetVarString(g_VarModel, canonical);   // 同步 cvar 值(回调即使触发也只是重复保存, 无害)
    // 2026-11-14: 看图能力 = 模型能力. 选 Flash -> g_Vision 真 -> 用 conv_vision_*
    // 那份会话历史; 选 Pro -> 回 conv_* 那份. 两份文件都在磁盘上, 来回切不丢.
    g_Vision = (strcmp(canonical, P2DS_MODEL_FLASH) == 0);
    if (g_Vision != wasVision) {
        SwitchHistoryMode(g_Vision);
    }
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: model = %s\n", g_Model);
}

// 深度思考 / 搜索模式开关(UI 按钮与 ConVar 共用保存路径)
void SetThinkingAndSave(bool on) {
    g_Thinking = on;
    SaveSettings();
    if (g_VarThinking) SetVarString(g_VarThinking, on ? "1" : "0");
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: thinking mode = %d\n", on ? 1 : 0);
}

void SetSearchAndSave(bool on) {
    g_Search = on;
    SaveSettings();
    if (g_VarSearch) SetVarString(g_VarSearch, on ? "1" : "0");
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: search mode = %d\n", on ? 1 : 0);
}

// ============================================================================
// 语音朗读(TTS)设置入口(v0.4.0, 2026-11-14)
//
// 用户要求: 设置界面默认关闭 + 玩家可手动开启 + 记录在游戏配置里 + 音量设置
// (默认 100%). 三件事对应: settings.cfg 持久化 + ConVar + 设置页控件;
// 真正的合成与播放全在 P2dsVoice.cpp, 这里只管开关/音量/发音人与落盘.
// ============================================================================
void SetTtsAndSave(bool on) {
    g_Tts = on;
    SaveSettings();
    if (g_VarTts) SetVarString(g_VarTts, on ? "1" : "0");
    if (!on) {
        p2dsvoice::Stop();   // 关闭时立即静音, 不留半句
    }
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: tts read-aloud = %d\n", on ? 1 : 0);
}

// 拖动滑条时每帧调用: 只改内存 + 立即作用于正在播放的音频, 不写盘
void SetTtsVolumeLive(int v) {
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    if (v == g_TtsVolume) return;
    g_TtsVolume = v;
    p2dsvoice::SetVolume(v);   // 下一块数据立即按新音量定标
}

// 松手/键盘调整后落盘 + 同步 cvar
void SetTtsVolumeAndSave(int v) {
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    g_TtsVolume = v;
    p2dsvoice::SetVolume(v);
    SaveSettings();
    if (g_VarTtsVolume) {
        char buf[8];
        snprintf(buf, sizeof(buf), "%d", v);
        SetVarString(g_VarTtsVolume, buf);
    }
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: tts volume = %d%%\n", v);
}

// 发音人: stella(女, 官方默认) / tide(男); 只认这两个名字
void SetTtsVoiceAndSave(const char* name) {
    snprintf(g_TtsVoice, sizeof(g_TtsVoice), "%s",
             (name && NameContains(name, "tide")) ? "tide" : "stella");
    SaveSettings();
    if (g_VarTtsVoice) SetVarString(g_VarTtsVoice, g_TtsVoice);
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: tts voice = %s\n", g_TtsVoice);
    // 试听: 朗读开着且有密钥时念一句短话(几个计费字符), 玩家当场就能听出两个音色的差别;
    // 朗读关着就只改设置不发声, 不产生费用
    if (g_Tts && g_Key[0]) {
        p2dsvoice::Speak(g_Key, "已切换到新音色。", g_TtsVolume, g_TtsVoice);
    }
}

// 鼠标横坐标 -> 音量(0-100): 滑条轨道 [x0, x1] 线性映射
int TtsVolumeFromMouse(int x0, int x1) {
    if (x1 <= x0) return g_TtsVolume;
    int v = (g_MouseX - x0) * 100 / (x1 - x0);
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    return v;
}

// ============================================================================
// 语音输入热键绑定(v0.5.0, 2026-11-14 玩家要求: 设置界面里自己判断按了哪个键)
// ----------------------------------------------------------------------------
// 流程: 设置页点 Voice Key -> g_VoiceKeyListening = true -> ProcessInput 每帧用
// GetAsyncKeyState 轮询, 捕获玩家按下的第一个可绑定键 -> 换成引擎按键名
// ("mouse3" / "v" / "f5" ...) -> 走 cvar(p2ds_voice_key)落盘 settings.cfg ->
// 立即执行 unbind "<旧键>" / bind "<键>" "+p2ds_voice".
// 两个参数都加双引号(2026-11-14 玩家提醒): 键名/命令串里带空格或特殊字符时,
// 引擎不会把一条 bind 拆成几条.
// 插件只绑自己这一条 +p2ds_voice, 不碰玩家其它 bind; 想恢复官方语音聊天只需
// 在控制台自己 bind 回 +voicerecord.
// ============================================================================

// 虚拟键码 -> 引擎按键名(Source 的 bind 名字); 不支持返回 nullptr.
// 只收"能按住"的普通键: 字母/数字/F1-F12/常用编辑键/鼠标中键与侧键.
// 不收 Shift/Ctrl/Alt(引擎不把它们当 +/- 命令的绑定键), 左右键留给界面点击.
const char* VkToBindName(int vk) {
    static char s_Buf[16];
    if (vk >= 'A' && vk <= 'Z') {
        s_Buf[0] = (char)(vk - 'A' + 'a');
        s_Buf[1] = 0;
        return s_Buf;
    }
    if (vk >= '0' && vk <= '9') {
        s_Buf[0] = (char)vk;
        s_Buf[1] = 0;
        return s_Buf;
    }
    if (vk >= VK_F1 && vk <= VK_F12) {
        snprintf(s_Buf, sizeof(s_Buf), "f%d", vk - VK_F1 + 1);
        return s_Buf;
    }
    switch (vk) {
        case VK_SPACE:    return "space";
        case VK_TAB:      return "tab";
        case VK_CAPITAL:  return "capslock";
        case VK_INSERT:   return "ins";
        case VK_DELETE:   return "del";
        case VK_HOME:     return "home";
        case VK_END:      return "end";
        case VK_PRIOR:    return "pgup";
        case VK_NEXT:     return "pgdn";
        case VK_LEFT:     return "leftarrow";
        case VK_RIGHT:    return "rightarrow";
        case VK_UP:       return "uparrow";
        case VK_DOWN:     return "downarrow";
        case VK_MBUTTON:  return "mouse3";
        case VK_XBUTTON1: return "mouse4";
        case VK_XBUTTON2: return "mouse5";
        default:          return nullptr;
    }
}

// 执行一条客户端命令: 走 ExecuteClientCmd(虚表 104, 与 <<C:>> 同一通道)
void RunVoiceClientCmd(const char* cmd) {
    if (ExecuteClientCmd && g_EngineClient) {
        ExecuteClientCmd(g_EngineClient, cmd);
        return;
    }
    ConsoleMsg("P2DS: engine not ready, run this yourself: %s\n", cmd);
}

// 把"旧键 -> 新键"写进引擎; 键名与命令串都加双引号
void ApplyVoiceKeyBind(const char* oldKey, const char* newKey) {
    char cmd[256];
    if (oldKey && oldKey[0] && (!newKey || strcmp(oldKey, newKey) != 0)) {
        snprintf(cmd, sizeof(cmd), "unbind \"%s\"", oldKey);
        RunVoiceClientCmd(cmd);
    }
    if (newKey && newKey[0]) {
        snprintf(cmd, sizeof(cmd), "bind \"%s\" \"+p2ds_voice\"", newKey);
        RunVoiceClientCmd(cmd);
        ConsoleMsg("P2DS: voice key = %s (bind \"%s\" \"+p2ds_voice\", hold to talk)\n",
                   newKey, newKey);
    } else {
        ConsoleMsg("P2DS: voice key cleared (nothing bound to +p2ds_voice)\n");
    }
}

// 设置页改热键的唯一入口: 统一走 cvar, 由 OnVoiceKeyChanged 负责
// "规范化 -> 内存 -> 引擎绑定 -> 落盘", 控制台 p2ds_voice_key 与界面完全同一条路径
void SetVoiceKeyAndSave(const char* key) {
    if (g_VarVoiceKey) {
        SetVarString(g_VarVoiceKey, (key && key[0]) ? key : "");
        return;
    }
    // cvar 还没建好(极端情况): 只存内存并绑定, 不落盘
    snprintf(g_VoiceKey, sizeof(g_VoiceKey), "%s", (key && key[0]) ? key : "");
    ApplyVoiceKeyBind(nullptr, g_VoiceKey[0] ? g_VoiceKey : nullptr);
}

// 监听中的每帧采样: 玩家按下的第一个可绑定键就是他的选择.
// 前 200ms 不采样: 进入监听的那次鼠标点击/滚轮不该被当成"选了这个键".
void PollVoiceKeyCapture() {
    if (!g_VoiceKeyListening) return;
    const ULONGLONG now = GetTickCount64();
    if (g_VoiceKeyListenStart == 0) g_VoiceKeyListenStart = now;
    if (now - g_VoiceKeyListenStart < 200) return;
    if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {   // 退出监听, 不改绑定
        g_VoiceKeyListening = false;
        g_VoiceKeyListenStart = 0;
        ConsoleMsg("P2DS: voice key capture cancelled\n");
        return;
    }
    for (int vk = 1; vk < 256; ++vk) {
        if (vk == VK_LBUTTON || vk == VK_RBUTTON) continue;   // 左右键留给界面点击
        if (!(GetAsyncKeyState(vk) & 0x8000)) continue;
        const char* name = VkToBindName(vk);
        if (!name) continue;
        char captured[24];
        snprintf(captured, sizeof(captured), "%s", name);
        g_VoiceKeyListening = false;
        g_VoiceKeyListenStart = 0;
        SetVoiceKeyAndSave(captured);
        return;
    }
}

// 自动游玩开关(2026-08-24): 设 cvar 触发 OnAutoPlayChanged(保存 + 开启/关闭流程).
// 控制台 p2ds_autoplay 0/1 与设置页按钮走同一路径.
void SetAutoPlayAndSave(bool on) {
    if (g_VarAutoPlay) {
        SetVarString(g_VarAutoPlay, on ? "1" : "0");
    } else {
        g_AutoPlay = on;   // 极端情况 cvar 未就绪, 直接设内存
        SaveSettings();
    }
}

// ============================================================================
// 文字输入(GetAsyncKeyState 轮询, 焦点在设置界面的输入框时生效)
// ============================================================================
bool KeyEdge(int vk) {
    bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    bool edge = down && !s_KeyPrev[vk];
    s_KeyPrev[vk] = down;
    return edge;
}

// Ctrl+V 粘贴(只保留可打印 ASCII, 跳过换行/制表, 其他字符忽略)
void PasteClipboard(char* buf, size_t cap, size_t& len) {
    if (!OpenClipboard(nullptr)) return;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t* wstr = static_cast<const wchar_t*>(GlobalLock(h));
        if (wstr) {
            for (int i = 0; wstr[i]; ++i) {
                wchar_t ch = wstr[i];
                if (ch == L'\n' || ch == L'\r' || ch == L'\t') continue;
                if (ch >= 32 && ch < 127 && len + 1 < cap) {
                    buf[len++] = static_cast<char>(ch);
                }
            }
            buf[len] = 0;
            GlobalUnlock(h);
        }
    } else {
        h = GetClipboardData(CF_TEXT);
        if (h) {
            const char* str = static_cast<const char*>(GlobalLock(h));
            if (str) {
                for (int i = 0; str[i]; ++i) {
                    char ch = str[i];
                    if (ch == '\n' || ch == '\r' || ch == '\t') continue;
                    if (ch >= 32 && ch < 127 && len + 1 < cap) {
                        buf[len++] = ch;
                    }
                }
                buf[len] = 0;
                GlobalUnlock(h);
            }
        }
    }
    CloseClipboard();
}

void PollKeyboard() {
    // 只有 API Key 输入框支持键盘输入(模型为二选一, 不支持手动输入)
    if (!g_PopupOpen || g_PopupView != 1 || g_FocusField != 2) return;

    ULONGLONG now = GetTickCount64();
    if (now - g_LastKeyTick < 33) return;
    g_LastKeyTick = now;

    char* buf = g_KeyEdit;
    size_t cap = sizeof(g_KeyEdit);
    size_t len = strlen(buf);

    bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    bool ctrl  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;

    // Ctrl+V 粘贴(放在字母循环之前, 避免 'V' 被当作普通输入)
    if (ctrl && KeyEdge('V')) {
        PasteClipboard(buf, cap, len);
    }

    // 字母(按住 Ctrl 时不输入, 避免快捷键被当作打字)
    for (int vk = 'A'; vk <= 'Z'; ++vk) {
        if (!ctrl && KeyEdge(vk) && len + 1 < cap) {
            buf[len++] = (char)(shift ? vk : vk + 32);
            buf[len] = 0;
        }
    }
    // 数字
    for (int vk = '0'; vk <= '9'; ++vk) {
        if (KeyEdge(vk) && len + 1 < cap) {
            buf[len++] = (char)vk;
            buf[len] = 0;
        }
    }
    // 常用符号
    struct { int vk; char ch; } extras[] = {
        {VK_OEM_MINUS, '-'}, {VK_OEM_PERIOD, '.'}, {VK_OEM_2, '/'},
        {VK_OEM_5, '\\'}, {VK_OEM_COMMA, ','}, {VK_OEM_PLUS, '+'},
        {VK_SPACE, ' '}, {VK_OEM_7, '\''}, {VK_OEM_4, '['}, {VK_OEM_6, ']'},
    };
    for (size_t i = 0; i < sizeof(extras) / sizeof(extras[0]); ++i) {
        if (KeyEdge(extras[i].vk) && len + 1 < cap) {
            buf[len++] = extras[i].ch;
            buf[len] = 0;
        }
    }
    // 退格: 支持长按连删(按下立即删一次, 之后约每 90ms 删一次)
    if (GetAsyncKeyState(VK_BACK) & 0x8000) {
        ULONGLONG nowTick = GetTickCount64();
        bool first = KeyEdge(VK_BACK);
        if (first) g_LastBackTick = nowTick - 90;
        if (len > 0 && (first || nowTick - g_LastBackTick >= 90)) {
            buf[--len] = 0;
            g_LastBackTick = nowTick;
        }
    }
    // 回车 = 保存并失焦
    if (KeyEdge(VK_RETURN)) {
        SaveKeyAndSync();
        g_FocusField = 0;
    }
    // Esc = 取消失焦
    if (KeyEdge(VK_ESCAPE)) {
        g_FocusField = 0;
    }
}

// ============================================================================
// 输入处理(节流, 每帧一次): 拖动菜单栏 / 点击按钮与设置界面
// ============================================================================
void ProcessInput() {
    // 说话热键监听(v0.5.0): 玩家按下的键由插件自己判断, 每帧采样一次
    PollVoiceKeyCapture();

    // 轮询后台连接测试结果(0=空闲 1=测试中 2=成功 3=失败)
    if (g_TestState == 1) {
        int s = p2dsnet::PollTestState();
        if (s == 2 || s == 3) {
            g_TestState = s;
            snprintf(g_TestMessage, sizeof(g_TestMessage), "%s", p2dsnet::GetTestMessage());
            ConsoleMsg("P2DS: connection test -> %s\n", g_TestMessage);
        }
    }

    bool lbuttonDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    bool focused = true;
    if (s_GameWindow) {
        focused = (GetForegroundWindow() == s_GameWindow);
    }

    const int barW = S(480.0f), barH = S(34.0f);   // 菜单栏与弹窗同宽
    int barX0 = g_BarX, barY0 = g_BarY;
    int barX1 = g_BarX + barW, barY1 = barY0 + barH;
    int setX0 = barX1 - S(92.0f), setX1 = barX1 - S(10.0f);   // Settings 按钮
    int setY0 = barY0 + S(6.0f), setY1 = barY1 - S(6.0f);

    const int radius = S(22.0f), margin = S(28.0f);
    int bx = g_ScrW - margin - radius;
    int by = g_ScrH - margin - radius;

    const int popW = S(480.0f), popH = S(P2DS_POPUP_H);
    int px = 0, py = 0;
    CalcPopupPos(px, py);
    int fieldX0 = px + S(150.0f), fieldX1 = px + popW - S(20.0f);
    int modelY0 = py + S(62.0f), modelY1 = py + S(90.0f);
    // 2026-11-14: 模型只两选一(Flash 自带看图 / Pro 无看图), 两个按钮分满一行
    int flashX0 = px + S(150.0f), flashX1 = px + S(255.0f);
    int proX0 = px + S(265.0f), proX1 = px + popW - S(20.0f);
    int keyY0 = py + S(104.0f), keyY1 = py + S(132.0f);
    int thinkX0 = px + S(20.0f), thinkX1 = px + S(230.0f);    // 深度思考开关按钮(命中区含标签)
    int thinkY0 = py + S(138.0f), thinkY1 = py + S(162.0f);
    int searchX0 = px + S(20.0f), searchX1 = px + S(230.0f);  // 搜索开关按钮(命中区含标签)
    int autoX0 = px + S(20.0f), autoX1 = px + S(230.0f);  // AutoPlay 开关按钮(2026-08-24, 命中区含标签)
    int autoY0 = py + S(198.0f), autoY1 = py + S(222.0f);
    int searchY0 = py + S(168.0f), searchY1 = py + S(192.0f);
    int saveX0 = px + popW - S(110.0f), saveX1 = px + popW - S(20.0f);
    int saveY0 = py + popH - S(46.0f), saveY1 = py + popH - S(20.0f);
    int closeX0 = px + popW - S(30.0f), closeX1 = px + popW - S(8.0f);   // 右上角 X 关闭按钮
    int closeY0 = py + S(10.0f), closeY1 = py + S(32.0f);
    int testX0 = px + popW - S(250.0f), testX1 = px + popW - S(130.0f);  // Test 连接测试按钮(Save 左侧)
    int testY0 = py + popH - S(46.0f), testY1 = py + popH - S(20.0f);
    int linkX0 = px + S(20.0f), linkX1 = px + S(430.0f);   // DeepSeek 平台链接
    int linkY0 = py + S(388.0f), linkY1 = py + S(410.0f);  // v0.5.0: 再下移 30(让位给说话热键行)
    int updX0 = px + S(20.0f), updX1 = px + S(440.0f);     // Update Prompts 按钮(与绘制区一致, 2026-08-22 加宽)
    int updY0 = py + S(422.0f), updY1 = py + S(446.0f);    // v0.5.0: 再下移 30(让位给说话热键行)
    int ttsX0 = px + S(20.0f), ttsX1 = px + S(230.0f);     // 语音朗读开关(v0.4.0, 命中区含标签)
    int ttsY0 = py + S(232.0f), ttsY1 = py + S(256.0f);
    int volX0 = px + S(150.0f), volX1 = px + S(360.0f);    // 朗读音量滑条轨道
    int volY0 = py + S(262.0f), volY1 = py + S(286.0f);
    int voiceStX0 = px + S(150.0f), voiceStX1 = px + S(250.0f);  // 音色 stella(女声)
    int voiceTdX0 = px + S(260.0f), voiceTdX1 = px + S(360.0f);  // 音色 tide(男声)
    int voiceY0 = py + S(292.0f), voiceY1 = py + S(316.0f);
    // 说话热键行(v0.5.0): 黑框宽度随文字实时收放, 右侧 Clear 按钮(清空绑定).
    // 几何与 DrawPopup 共用 GetVoiceKeyRowGeometry, 点击区与画出来的框永远一致.
    int vkeyX0 = 0, vkeyX1 = 0, vclrX0 = 0, vclrX1 = 0;
    GetVoiceKeyRowGeometry(px, nullptr, 0, vkeyX0, vkeyX1, vclrX0, vclrX1);
    int vkeyY0 = py + S(322.0f), vkeyY1 = py + S(346.0f);

    bool onButton = false;
    {
        int dx = g_MouseX - bx;
        int dy = g_MouseY - by;
        onButton = (dx * dx + dy * dy) <= (radius + S(4.0f)) * (radius + S(4.0f));
    }

    if (focused && lbuttonDown && !s_WasLButtonDown) {
        if (InRect(g_MouseX, g_MouseY, setX0, setY0, setX1, setY1)) {
            // Settings 按钮为切换式: 主页 -> 设置, 再按一次恢复主页
            g_PopupOpen = true;
            g_PopupView = (g_PopupView == 1) ? 0 : 1;
        } else if (InRect(g_MouseX, g_MouseY, barX0, barY0, barX1, barY1)) {
            g_Dragging = true;
            g_DragOffX = g_MouseX - g_BarX;
            g_DragOffY = g_MouseY - g_BarY;
        } else if (onButton) {
            g_PopupOpen = !g_PopupOpen;
            g_PopupView = 0;
        } else if (g_PopupOpen &&
                   InRect(g_MouseX, g_MouseY, closeX0, closeY0, closeX1, closeY1)) {
            // X 按钮: 关闭弹窗(与圆形按钮一致: 回到主页视图并失焦)
            g_PopupOpen = false;
            g_PopupView = 0;
            g_FocusField = 0;
        } else if (g_PopupOpen && g_PopupView == 1) {
            // 模型选择按钮(Flash / Pro, 不允许手动输入模型名)
            if (InRect(g_MouseX, g_MouseY, flashX0, modelY0, flashX1, modelY1)) {
                SetModelAndSave(P2DS_MODEL_FLASH);
            } else if (InRect(g_MouseX, g_MouseY, proX0, modelY0, proX1, modelY1)) {
                SetModelAndSave(P2DS_MODEL_PRO);
            } else if (InRect(g_MouseX, g_MouseY, thinkX0, thinkY0, thinkX1, thinkY1)) {
                SetThinkingAndSave(!g_Thinking);   // 深度思考开关
            } else if (InRect(g_MouseX, g_MouseY, searchX0, searchY0, searchX1, searchY1)) {
                SetSearchAndSave(!g_Search);       // 搜索开关
            } else if (InRect(g_MouseX, g_MouseY, autoX0, autoY0, autoX1, autoY1)) {
                SetAutoPlayAndSave(!g_AutoPlay);   // 一键自动游玩开关(2026-08-24)
            } else if (InRect(g_MouseX, g_MouseY, ttsX0, ttsY0, ttsX1, ttsY1)) {
                SetTtsAndSave(!g_Tts);             // 语音朗读开关(v0.4.0)
            } else if (InRect(g_MouseX, g_MouseY, volX0, volY0, volX1, volY1)) {
                // 音量滑条: 按下就跳到点击位置并进入拖动, 松手时由下方每帧块落盘
                g_TtsVolumeDragging = true;
                SetTtsVolumeLive(TtsVolumeFromMouse(volX0, volX1));
            } else if (InRect(g_MouseX, g_MouseY, voiceStX0, voiceY0, voiceStX1, voiceY1)) {
                SetTtsVoiceAndSave("stella");      // 音色: 女声(官方默认)
            } else if (InRect(g_MouseX, g_MouseY, voiceTdX0, voiceY0, voiceTdX1, voiceY1)) {
                SetTtsVoiceAndSave("tide");        // 音色: 男声
            } else if (InRect(g_MouseX, g_MouseY, vkeyX0, vkeyY0, vkeyX1, vkeyY1)) {
                // 说话热键(v0.5.0): 点一下进入监听, 玩家按下哪个键就绑哪个
                g_VoiceKeyListening = true;
                g_VoiceKeyListenStart = 0;
                g_FocusField = 0;                 // 别和密钥输入框抢键盘
                ConsoleMsg("P2DS: press the key you want for voice input (ESC = cancel)...\n");
            } else if (InRect(g_MouseX, g_MouseY, vclrX0, vkeyY0, vclrX1, vkeyY1)) {
                // Clear(v0.5.0): 清空绑定 -> 空串走 cvar -> OnVoiceKeyChanged -> unbind "<旧键>".
                // 监听中点它就是 Cancel(退出监听, 不改绑定).
                if (g_VoiceKeyListening) {
                    g_VoiceKeyListening = false;
                    g_VoiceKeyListenStart = 0;
                    ConsoleMsg("P2DS: voice key capture cancelled\n");
                } else if (g_VoiceKey[0]) {
                    char oldKey[24];
                    snprintf(oldKey, sizeof(oldKey), "%s", g_VoiceKey);
                    SetVoiceKeyAndSave("");
                    ConsoleMsg("P2DS: voice key cleared (unbind \"%s\")\n", oldKey);
                } else {
                    ConsoleMsg("P2DS: voice key is already unbound\n");
                }
            } else if (InRect(g_MouseX, g_MouseY, fieldX0, keyY0, fieldX1, keyY1)) {
                if (g_FocusField != 2) {
                    g_KeyEdit[0] = 0;   // 聚焦时清空编辑缓冲(旧密钥不显示, 输入新密钥)
                }
                g_FocusField = 2;
                g_ChatInputFocused = false;   // 互斥: 别和浮层输入框抢输入
            } else if (InRect(g_MouseX, g_MouseY, testX0, testY0, testX1, testY1)) {
                // 尝试连接: 密钥非空才发起, 后台线程调 DeepSeek API 测试
                g_FocusField = 0;
                if (!g_Key[0]) {
                    g_TestState = 3;
                    snprintf(g_TestMessage, sizeof(g_TestMessage), "%s", "No API key set");
                    ConsoleMsg("P2DS: no API key set, cannot test connection\n");
                } else if (p2dsnet::StartConnectionTest(g_Key)) {
                    g_TestState = 1;
                    g_TestMessage[0] = 0;
                    ConsoleMsg("P2DS: testing DeepSeek connection...\n");
                } else {
                    ConsoleMsg("P2DS: a connection test is already running\n");
                }
            } else if (InRect(g_MouseX, g_MouseY, linkX0, linkY0, linkX1, linkY1)) {
                // DeepSeek 开放平台链接: 浏览器打开
                OpenDeepSeekPlatform();
                g_FocusField = 0;
            } else if (InRect(g_MouseX, g_MouseY, updX0, updY0, updX1, updY1)) {
                // 更新提示词: 删除旧运行时文件并重新释放内嵌版(2026-08-21)
                UpdatePromptsFiles();
                g_FocusField = 0;
            } else if (InRect(g_MouseX, g_MouseY, saveX0, saveY0, saveX1, saveY1)) {
                SaveKeyAndSync();
                g_FocusField = 0;
            } else {
                g_FocusField = 0;
            }
        }
    }

    // 音量滑条拖动(v0.4.0): 按住期间每帧跟随鼠标并实时改音量; 松手/关窗才落盘
    // (拖动中每帧写 settings.cfg 会有几十次磁盘 I/O, 也会反复触发 cvar 回调)
    if (g_TtsVolumeDragging) {
        const bool canDrag =
            focused && lbuttonDown && g_PopupOpen && g_PopupView == 1;
        if (canDrag) {
            SetTtsVolumeLive(TtsVolumeFromMouse(volX0, volX1));
        } else {
            g_TtsVolumeDragging = false;
            SetTtsVolumeAndSave(g_TtsVolume);
        }
    }

    if (!lbuttonDown) {
        g_Dragging = false;
    }
    if (g_Dragging) {
        g_BarX = g_MouseX - g_DragOffX;
        if (g_BarX < 0) g_BarX = 0;
        int maxBarX = g_ScrW - barW;
        if (maxBarX < 0) maxBarX = 0;
        if (g_BarX > maxBarX) g_BarX = maxBarX;
        g_BarY = g_MouseY - g_DragOffY;
        if (g_BarY < 0) g_BarY = 0;
        int maxBarY = g_ScrH - barH - popH;   // 保证弹窗始终能在菜单栏下方完整显示
        if (maxBarY < 0) maxBarY = 0;
        if (g_BarY > maxBarY) g_BarY = maxBarY;
    }

    s_WasLButtonDown = lbuttonDown;
    PollKeyboard();
}

// ============================================================================
// 绘制
// ============================================================================
void DrawMenuBar() {
    const int barW = S(480.0f), barH = S(34.0f);   // 与弹窗同宽
    int x0 = g_BarX, y0 = g_BarY;
    int x1 = g_BarX + barW, y1 = y0 + barH;

    Color barBg   = {30, 34, 54, 235};
    Color barLine = {77, 107, 254, 255};
    Color setBg   = (g_PopupOpen && g_PopupView == 1) ? Color{77, 107, 254, 255}
                                                      : Color{50, 56, 88, 255};
    Color setHover = {123, 148, 255, 255};

    DrawRect(x0, y0, x1, y1, barBg);
    DrawRect(x0, y0, x1, y0 + S(2.0f), barLine);   // 顶部蓝线

    DrawText(x0 + S(14.0f), y0 + S(8.0f), {255, 255, 255, 255}, "P2DS");

    int sx0 = x1 - S(92.0f), sx1 = x1 - S(10.0f);
    int sy0 = y0 + S(6.0f), sy1 = y1 - S(6.0f);
    bool hover = InRect(g_MouseX, g_MouseY, sx0, sy0, sx1, sy1);
    DrawRect(sx0, sy0, sx1, sy1, hover ? setHover : setBg);
    DrawText(sx0 + S(18.0f), sy0 + S(4.0f), {255, 255, 255, 255}, "Settings");
}

void DrawCircleButton() {
    const int radius = S(22.0f), margin = S(28.0f);
    int bx = g_ScrW - margin - radius;
    int by = g_ScrH - margin - radius;

    bool hover = false;
    {
        int dx = g_MouseX - bx;
        int dy = g_MouseY - by;
        hover = (dx * dx + dy * dy) <= (radius + S(4.0f)) * (radius + S(4.0f));
    }

    if (IconEnsureUploaded()) {
        DrawFilledCircle(bx, by, radius, {60, 60, 60, 150});
        // 关键: 重置调制色为白色, 否则纹理被上一个 DrawSetColor 染色
        DrawSetColor(g_Surface, 255, 255, 255, 255);
        DrawSetTexture(g_Surface, g_IconTexture);
        DrawTexturedRect(g_Surface, bx - radius, by - radius, bx + radius, by + radius);
    } else {
        DrawFilledCircle(bx, by, radius, hover ? Color{123, 148, 255, 255}
                                               : Color{77, 107, 254, 255});
    }

    if (hover) {
        DrawColoredCircle(g_Surface, bx, by, static_cast<float>(radius + S(3.0f)),
                          255, 255, 255, 200);
    } else {
        DrawColoredCircle(g_Surface, bx, by, static_cast<float>(radius),
                          255, 255, 255, 120);
    }
}

void DrawPopup() {
    const int popW = S(480.0f), popH = S(P2DS_POPUP_H);
    int px = 0, py = 0;
    CalcPopupPos(px, py);

    Color border  = {77, 107, 254, 255};
    Color bg      = {30, 34, 54, 240};
    Color fieldBg = {20, 23, 38, 255};
    Color focusBd = {123, 148, 255, 255};
    Color idleBd  = {70, 76, 110, 255};

    DrawRect(px - S(2.0f), py - S(2.0f), px + popW + S(2.0f), py + popH + S(2.0f), border);
    DrawRect(px, py, px + popW, py + popH, bg);

    // ---- 右上角 X 关闭按钮(两个视图都有) ----
    {
        const int cx0 = px + popW - S(30.0f), cx1 = px + popW - S(8.0f);
        const int cy0 = py + S(10.0f), cy1 = py + S(32.0f);
        bool closeHover = InRect(g_MouseX, g_MouseY, cx0, cy0, cx1, cy1);
        DrawRect(cx0, cy0, cx1, cy1,
                 closeHover ? Color{196, 62, 62, 255} : Color{50, 56, 88, 255});
        DrawSetColor(g_Surface, 255, 255, 255, 255);
        DrawLine(g_Surface, cx0 + S(4.0f), cy0 + S(4.0f), cx1 - S(4.0f), cy1 - S(4.0f));
        DrawLine(g_Surface, cx1 - S(4.0f), cy0 + S(4.0f), cx0 + S(4.0f), cy1 - S(4.0f));
    }

    if (g_PopupView == 0) {
        // ---- 主页 ----
        DrawText(px + S(20.0f), py + S(18.0f), {255, 255, 255, 255}, "P2DS - Portal 2 + DeepSeek");
        DrawRect(px + S(16.0f), py + S(46.0f), px + popW - S(16.0f), py + S(48.0f), {77, 107, 254, 160});
        DrawText(px + S(20.0f), py + S(70.0f), {210, 210, 220, 255}, "Welcome to the P2DS plugin!");
        DrawText(px + S(20.0f), py + S(96.0f), {210, 210, 220, 255}, "Click Settings on the bar above to edit the");
        DrawText(px + S(20.0f), py + S(122.0f), {210, 210, 220, 255}, "configure the DeepSeek model and API key.");
        DrawText(px + S(20.0f), py + S(160.0f), {210, 210, 220, 255}, "This UI only shows in the main menu or");
        DrawText(px + S(20.0f), py + S(186.0f), {210, 210, 220, 255}, "while the game is paused.");
        // 版本与开发者署名(2026-08-22; UI 英文——游戏字体无中文字形)
        DrawText(px + S(20.0f), py + S(232.0f), {140, 145, 165, 255},
                 "Version " P2DS_VERSION_STR);
        DrawText(px + S(20.0f), py + S(258.0f), {140, 145, 165, 255},
                 "Developer: " P2DS_DEV_NAME_ASCII);
        DrawText(px + S(20.0f), py + popH - S(40.0f), {150, 150, 160, 255},
                 "Click X (top right) or the circle button to close.");
    } else {
        // ---- 设置 ----
        DrawText(px + S(20.0f), py + S(18.0f), {255, 255, 255, 255}, "DeepSeek Settings");
        DrawRect(px + S(16.0f), py + S(46.0f), px + popW - S(16.0f), py + S(48.0f), {77, 107, 254, 160});

        DrawText(px + S(20.0f), py + S(66.0f), {210, 210, 220, 255}, "Model:");
        DrawText(px + S(20.0f), py + S(108.0f), {210, 210, 220, 255}, "API Key:");

        // 模型选择器: Flash / Pro (No Vision) 两个按钮(2026-11-14: 三选一合并成两选一;
        // Flash 自带看图, 会话历史 conv_vision_*; Pro 没有图像输入, 会话历史 conv_*)
        bool flashSel = (strcmp(g_Model, P2DS_MODEL_FLASH) == 0);
        bool proSel   = (strcmp(g_Model, P2DS_MODEL_PRO) == 0);
        // 2026-08-24: autoplay 期间模型锁定 Flash, 两个按钮整体禁用(灰色)
        Color mdlBd  = g_AutoPlay ? Color{110, 110, 120, 255} : focusBd;
        Color mdlSel = g_AutoPlay ? Color{160, 160, 170, 255}
                                  : Color{255, 255, 255, 255};
        Color mdlIdl = g_AutoPlay ? Color{110, 112, 130, 255}
                                  : Color{210, 210, 220, 255};
        int fbX0 = px + S(150.0f), fbX1 = px + S(255.0f);
        int pbX0 = px + S(265.0f), pbX1 = px + popW - S(20.0f);
        DrawRect(fbX0, py + S(62.0f), fbX1, py + S(90.0f), flashSel ? mdlBd : idleBd);
        DrawRect(fbX0 + S(2.0f), py + S(64.0f), fbX1 - S(2.0f), py + S(88.0f), fieldBg);
        DrawText(fbX0 + S(22.0f), py + S(70.0f), flashSel ? mdlSel : mdlIdl, "Flash");
        DrawRect(pbX0, py + S(62.0f), pbX1, py + S(90.0f), proSel ? mdlBd : idleBd);
        DrawRect(pbX0 + S(2.0f), py + S(64.0f), pbX1 - S(2.0f), py + S(88.0f), fieldBg);
        DrawText(pbX0 + S(26.0f), py + S(70.0f), proSel ? mdlSel : mdlIdl, "Pro (No Vision)");

        DrawRect(px + S(150.0f), py + S(104.0f), px + popW - S(20.0f), py + S(132.0f),
                 g_FocusField == 2 ? focusBd : idleBd);
        DrawRect(px + S(152.0f), py + S(106.0f), px + popW - S(22.0f), py + S(130.0f), fieldBg);
        // 未聚焦时显示掩码, 聚焦时显示编辑缓冲(点击聚焦会先清空)
        DrawText(px + S(160.0f), py + S(112.0f), {230, 230, 240, 255},
                 (g_FocusField == 2) ? g_KeyEdit
                                     : (g_Key[0] ? P2DS_KEY_MASK : ""));

        // 深度思考 / 搜索模式开关(点击切换; ON 蓝底, OFF 灰底)
        {
            int tx0 = px + S(150.0f), tx1 = px + S(230.0f);
            int ty0 = py + S(138.0f), ty1 = py + S(162.0f);
            bool hov = InRect(g_MouseX, g_MouseY, tx0, ty0, tx1, ty1);
            DrawRect(tx0, ty0, tx1, ty1,
                     g_Thinking ? Color{77, 107, 254, 255}
                                : (hov ? Color{123, 148, 255, 255} : idleBd));
            DrawText(px + S(20.0f), ty0 + S(6.0f), {210, 210, 220, 255}, "Deep Think:");
            DrawText(tx0 + S(26.0f), ty0 + S(6.0f), {255, 255, 255, 255},
                     g_Thinking ? "ON" : "OFF");
        }
        {
            int tx0 = px + S(150.0f), tx1 = px + S(230.0f);
            int ty0 = py + S(168.0f), ty1 = py + S(192.0f);
            bool hov = InRect(g_MouseX, g_MouseY, tx0, ty0, tx1, ty1);
            DrawRect(tx0, ty0, tx1, ty1,
                     g_Search ? Color{77, 107, 254, 255}
                              : (hov ? Color{123, 148, 255, 255} : idleBd));
            DrawText(px + S(20.0f), ty0 + S(6.0f), {210, 210, 220, 255}, "Search:");
            DrawText(tx0 + S(26.0f), ty0 + S(6.0f), {255, 255, 255, 255},
                     g_Search ? "ON" : "OFF");
        }
        // AutoPlay 一键自动游玩开关(2026-08-24): ON 红色(特殊模式), OFF 灰
        {
            int tx0 = px + S(150.0f), tx1 = px + S(230.0f);
            int ty0 = py + S(198.0f), ty1 = py + S(222.0f);
            bool hov = InRect(g_MouseX, g_MouseY, tx0, ty0, tx1, ty1);
            DrawRect(tx0, ty0, tx1, ty1,
                     g_AutoPlay ? Color{196, 58, 58, 255}
                                : (hov ? Color{123, 148, 255, 255} : idleBd));
            DrawText(px + S(20.0f), ty0 + S(6.0f), {210, 210, 220, 255}, "AutoPlay:");
            DrawText(tx0 + S(26.0f), ty0 + S(6.0f), {255, 255, 255, 255},
                     g_AutoPlay ? "ON" : "OFF");
        }
        // 语音朗读开关(v0.4.0, 2026-11-14): 默认 OFF; 开启后 DeepSeek 的回复
        // 会用语音合成朗读出来(官方 TTS, 3 元/万计费字符), 玩家自行决定开不开
        {
            int tx0 = px + S(150.0f), tx1 = px + S(230.0f);
            int ty0 = py + S(232.0f), ty1 = py + S(256.0f);
            bool hov = InRect(g_MouseX, g_MouseY, tx0, ty0, tx1, ty1);
            DrawRect(tx0, ty0, tx1, ty1,
                     g_Tts ? Color{77, 107, 254, 255}
                           : (hov ? Color{123, 148, 255, 255} : idleBd));
            DrawText(px + S(20.0f), ty0 + S(6.0f), {210, 210, 220, 255}, "Speak Reply:");
            DrawText(tx0 + S(26.0f), ty0 + S(6.0f), {255, 255, 255, 255},
                     g_Tts ? "ON" : "OFF");
        }
        // 朗读音量滑条(v0.4.0): 0-100%, 默认 100%; 拖动实时生效, 松手落盘.
        // 音量在插件侧对 16 位样本定标, 不碰系统音量, 与游戏音量互不影响.
        {
            int lx0 = px + S(20.0f);
            int trackX0 = px + S(150.0f), trackX1 = px + S(360.0f);
            int cyy = py + S(274.0f);
            DrawText(lx0, cyy - S(6.0f), {210, 210, 220, 255}, "Volume:");
            DrawRect(trackX0, cyy - S(3.0f), trackX1, cyy + S(3.0f), fieldBg);
            const int fillX = trackX0 + (trackX1 - trackX0) * g_TtsVolume / 100;
            if (fillX > trackX0) {
                DrawRect(trackX0, cyy - S(3.0f), fillX, cyy + S(3.0f),
                         {77, 107, 254, 255});
            }
            DrawRect(fillX - S(4.0f), cyy - S(8.0f), fillX + S(4.0f), cyy + S(8.0f),
                     {200, 210, 255, 255});
            char volTxt[16];
            snprintf(volTxt, sizeof(volTxt), "%d%%", g_TtsVolume);
            DrawText(trackX1 + S(16.0f), cyy - S(6.0f), {230, 230, 240, 255}, volTxt);
        }

        // 音色切换(v0.4.0, 2026-11-14 玩家要求): stella(女声, 官方默认) / tide(男声).
        // 与 Model 栏同一套画法(选中蓝边亮字); 点击立即落盘, 下一次朗读生效,
        // 开着朗读时顺便念一句试听(几个字符的费用, 可立刻听出差别)
        {
            int vy0 = py + S(292.0f), vy1 = py + S(316.0f);
            int stX0 = px + S(150.0f), stX1 = px + S(250.0f);
            int tdX0 = px + S(260.0f), tdX1 = px + S(360.0f);
            const bool stellaSel = (strcmp(g_TtsVoice, "tide") != 0);
            const bool tideSel = !stellaSel;
            bool stHov = InRect(g_MouseX, g_MouseY, stX0, vy0, stX1, vy1);
            bool tdHov = InRect(g_MouseX, g_MouseY, tdX0, vy0, tdX1, vy1);
            DrawText(px + S(20.0f), vy0 + S(6.0f), {210, 210, 220, 255}, "Voice:");
            DrawRect(stX0, vy0, stX1, vy1, stellaSel ? mdlBd : idleBd);
            DrawRect(stX0 + S(2.0f), vy0 + S(2.0f), stX1 - S(2.0f), vy1 - S(2.0f), fieldBg);
            DrawText(stX0 + S(14.0f), vy0 + S(6.0f),
                     stellaSel ? mdlSel : (stHov ? mdlSel : mdlIdl), "Stella (F)");
            DrawRect(tdX0, vy0, tdX1, vy1, tideSel ? mdlBd : idleBd);
            DrawRect(tdX0 + S(2.0f), vy0 + S(2.0f), tdX1 - S(2.0f), vy1 - S(2.0f), fieldBg);
            DrawText(tdX0 + S(20.0f), vy0 + S(6.0f),
                     tideSel ? mdlSel : (tdHov ? mdlSel : mdlIdl), "Tide (M)");
        }

        // 说话热键绑定(v0.5.0, 2026-11-14 玩家要求): 点一下进入监听, 玩家按哪个键就绑哪个.
        // 按键名与命令串在 bind 里都带双引号(玩家提醒: 否则引擎可能拆错).
        // 2026-11-14 再改: 黑框宽度按文字实时收放(未绑定/已绑定/等待按键 三种),
        // 右侧加 Clear 按钮(清空绑定 = unbind "<键>"); 监听中变成 Cancel.
        {
            int ky0 = py + S(322.0f), ky1 = py + S(346.0f);
            char kLabel[64] = {0};
            int kx0 = 0, kx1 = 0, clrX0 = 0, clrX1 = 0;
            GetVoiceKeyRowGeometry(px, kLabel, sizeof(kLabel), kx0, kx1, clrX0, clrX1);
            const bool kHov = InRect(g_MouseX, g_MouseY, kx0, ky0, kx1, ky1);
            const bool clrHov = InRect(g_MouseX, g_MouseY, clrX0, ky0, clrX1, ky1);
            const bool clrActive = g_VoiceKeyListening || g_VoiceKey[0] != 0;
            DrawText(px + S(20.0f), ky0 + S(6.0f), {210, 210, 220, 255}, "Voice Key:");
            DrawRect(kx0, ky0, kx1, ky1, (g_VoiceKeyListening || kHov) ? mdlBd : idleBd);
            DrawRect(kx0 + S(2.0f), ky0 + S(2.0f), kx1 - S(2.0f), ky1 - S(2.0f), fieldBg);
            DrawText(kx0 + S(12.0f), ky0 + S(6.0f),
                     (g_VoiceKeyListening || kHov) ? mdlSel : mdlIdl, kLabel);
            // Clear / Cancel: 没有绑定也不在监听时变暗(点了也无事发生)
            DrawRect(clrX0, ky0, clrX1, ky1, (clrHov && clrActive) ? mdlBd : idleBd);
            DrawRect(clrX0 + S(2.0f), ky0 + S(2.0f), clrX1 - S(2.0f), ky1 - S(2.0f), fieldBg);
            DrawText(clrX0 + S(12.0f), ky0 + S(6.0f),
                     clrActive ? (clrHov ? mdlSel : mdlIdl) : Color{120, 122, 138, 255},
                     g_VoiceKeyListening ? "Cancel" : "Clear");
        }

        // DeepSeek 开放平台链接(点击浏览器打开)
        {
            int lx0 = px + S(20.0f), lx1 = px + S(430.0f);
            int ly0 = py + S(388.0f), ly1 = py + S(410.0f);   // v0.5.0: 再下移 30(让位给说话热键行)
            bool lhov = InRect(g_MouseX, g_MouseY, lx0, ly0, lx1, ly1);
            DrawText(px + S(20.0f), py + S(388.0f),
                     lhov ? Color{255, 255, 255, 255} : Color{110, 140, 255, 255},
                     "Open DeepSeek Platform (platform.deepseek.com)");
            if (lhov) {
                DrawRect(lx0, ly1 - S(2.0f), lx0 + S(376.0f), ly1, Color{110, 140, 255, 255});
            }
        }

        // Update Prompts 按钮(2026-08-21): 删除旧运行时提示词/关卡描述并重新释放内嵌版
        // (2026-08-22: 按钮加宽 300->440, 原宽度文字 "Update Prompts (refresh embedded
        // files)" 溢出按钮右缘)
        {
            int ux0 = px + S(20.0f), ux1 = px + S(440.0f);
            int uy0 = py + S(422.0f), uy1 = py + S(446.0f);   // v0.5.0: 再下移 30(让位给说话热键行)
            bool uhov = InRect(g_MouseX, g_MouseY, ux0, uy0, ux1, uy1);
            DrawRect(ux0, uy0, ux1, uy1,
                     uhov ? Color{123, 148, 255, 255} : Color{77, 107, 254, 255});
            DrawText(ux0 + S(12.0f), uy0 + S(6.0f), {255, 255, 255, 255},
                     "Update Prompts (refresh embedded files)");
        }

        // Test 连接测试按钮(Save 左侧); 测试中显示灰色禁用
        int tx0 = px + popW - S(250.0f), tx1 = px + popW - S(130.0f);
        int ty0 = py + popH - S(46.0f), ty1 = py + popH - S(20.0f);
        bool testHover = InRect(g_MouseX, g_MouseY, tx0, ty0, tx1, ty1);
        DrawRect(tx0, ty0, tx1, ty1,
                 testHover ? Color{123, 148, 255, 255}
                           : (g_TestState == 1 ? Color{70, 76, 110, 255}
                                               : Color{77, 107, 254, 255}));
        DrawText(tx0 + S(40.0f), ty0 + S(6.0f), {255, 255, 255, 255},
                 (g_TestState == 1) ? "Testing..." : "Test");

        // 连接测试反馈状态行
        if (g_TestState == 1) {
            DrawText(px + S(20.0f), py + S(356.0f), {255, 214, 102, 255},
                     "Testing connection to DeepSeek...");
        } else if (g_TestState == 2) {
            DrawText(px + S(20.0f), py + S(356.0f), {120, 220, 120, 255}, g_TestMessage);
        } else if (g_TestState == 3) {
            DrawText(px + S(20.0f), py + S(356.0f), {230, 100, 100, 255}, g_TestMessage);
        }

        int sx0 = px + popW - S(110.0f), sx1 = px + popW - S(20.0f);
        int sy0 = py + popH - S(46.0f), sy1 = py + popH - S(20.0f);
        bool hover = InRect(g_MouseX, g_MouseY, sx0, sy0, sx1, sy1);
        DrawRect(sx0, sy0, sx1, sy1, hover ? Color{123, 148, 255, 255}
                                           : Color{77, 107, 254, 255});
        DrawText(sx0 + S(30.0f), sy0 + S(6.0f), {255, 255, 255, 255}, "Save");

        // (2026-08-24: 原 "Pick a model..." 提示行已删除——它压在 AutoPlay 按钮
        //  区域上, 且这行说明没有必要)
        // 保存反馈(点击 Save / 回车 / 切换模型或模式开关后提示 3 秒)
        if (g_SaveFeedbackUntil > GetTickCount64()) {
            DrawText(px + S(20.0f), py + S(368.0f), {120, 220, 120, 255},
                     g_SaveFeedbackText);
        }
    }
}

// ============================================================================
// 每帧 UI 主流程(从绘制路径提取, Paint 每帧路径与面板回退路径共用):
// 分辨率/光标采样 + 输入处理 + 绘制. 调用频率由调用方决定——
// Paint 路径每帧一次(帧率多高就画多高), 面板回退路径 16ms 节流一次.
// 输入处理必须保持"每帧一次"语义: 边沿检测(KeyEdge/点击)在每面板遍历里
// 重复执行会被破坏, 因此它只能挂在单次调用的路径上.
// ============================================================================
void UiFrameTick() {
    if (GetScreenSize) {
        int w = 0, h = 0;
        GetScreenSize(nullptr, w, h);
        if (w > 0 && h > 0 && (w != g_ScrW || h != g_ScrH)) {
            // 分辨率变化: 重选字体与 UI 缩放, 并把菜单栏重新钳制进游戏窗口
            g_ScrW = w;
            g_ScrH = h;
            PickUiScale();
            const int barW = S(480.0f), barH = S(34.0f), popH = S(P2DS_POPUP_H);
            if (!g_BarXInited) {
                g_BarX = (g_ScrW - barW) / 2;
                g_BarXInited = true;
            }
            int maxBarX = g_ScrW - barW;
            if (maxBarX < 0) maxBarX = 0;
            if (g_BarX < 0) g_BarX = 0;
            if (g_BarX > maxBarX) g_BarX = maxBarX;
            int maxBarY = g_ScrH - barH - popH;
            if (maxBarY < 0) maxBarY = 0;
            if (g_BarY < 0) g_BarY = 0;
            if (g_BarY > maxBarY) g_BarY = maxBarY;
        }
    }
    if (GetCursorPosition) {
        GetCursorPosition(g_InputSystem, g_MouseX, g_MouseY);
    }
    // 输入处理: 交互 UI 只在按钮可见场景; 对话输入框任何状态都响应(游玩中也能提问)
    if (g_ScrW > 0 && g_ScrH > 0) {
        if (ButtonsVisible()) {
            ProcessInput();
        }
        PollChatInput();
    }

    if (g_ScrW <= 0 || g_ScrH <= 0) return;

    // 按钮可见场景: 完整交互 UI(含聊天按钮); 其余只画对话浮层
    if (ButtonsVisible()) {
        DrawCircleButton();
        DrawChatButton();   // 聊天开关按钮: 仅菜单场景/暂停(游玩中不显示, 2026-08-20 用户反馈)
        if (g_PopupOpen) {
            DrawMenuBar();
            DrawPopup();
        }
    }
    // 对话浮层: 任何状态都画(渐隐状态由内部处理)
    DrawChatOverlay();
    DrawAsrBox();               // 语音输入悬浮框(v0.5.0): 录音/识别/结果, 独立于聊天浮层
}

// ============================================================================
// IPanel::PaintTraverse 钩子(回退绘制 + 信号采集)
//
// 闪烁结构性主因: VGUI 面板重绘是脏标记驱动——静止菜单/暂停/控制台聚焦时
// 目标面板根本不被遍历, 面板驱动绘制必然时有时无(节流/阈值调参只能减轻).
// 治本由 IEngineVGui::Paint 钩子承担(引擎每帧必调), 本钩子平时只做信号采集:
//   面板名采样、目标面板识别、g_PauseSeenTick 刷新(IsPauseActive 的第二信号).
// 仅当 Paint 钩子未验证/被判坏(PaintPathActive()==false)时才走回退绘制路径.
// ============================================================================
void __fastcall Hooked_PaintTraverse(void* thisptr, void* /*edx*/,
                                     unsigned long panel,
                                     bool forceRepaint, bool allowForce) {
    if (OriginalPaintTraverse) {
        OriginalPaintTraverse(thisptr, panel, forceRepaint, allowForce);
    }

    if (!g_Surface) return;

    // 取证统计与回复轮询(无条件): 面板遍历驱动下静止场景遍历稀疏,
    // 回复轮询挂在无条件路径保证不饿死(PollChat 幂等, 与 GameFrame/Paint 路径多路轮询安全).
    StatsTick();
    ++g_StatTraverseHits;
    PollChat();

    // 场景判定(与绘制门控一致): 主菜单 / 暂停 / 游玩.
    // 暂停用 IsPauseActive()(simulating + 暂停面板出现双信号), 见函数注释.
    ULONGLONG nowHook = GetTickCount64();
    bool pauseActive = IsPauseActive();
    bool menuScene   = InMenuScene();

    // 识别目标面板: 只画在顶层/暂停菜单/主菜单这几个全屏面板上
    // (既保证置顶, 又避免在小面板的裁剪区域内画出残缺界面)
    bool isTarget = false;
    bool menuMatch = false;   // 当前面板属于主菜单面板族(mainmenu/background/gameui)
    if (panel == g_TopPanel || panel == g_PausePanel || panel == g_MenuPanel) {
        if (menuScene) {
            menuMatch = true;
        } else if (pauseActive) {
            isTarget = (panel == g_PausePanel);
            if (isTarget) g_PauseSeenTick = nowHook;
        } else {
            isTarget = (panel == g_TopPanel);
        }
    }
    if (!isTarget && !menuMatch && PanelGetName) {
        const char* name = PanelGetName(thisptr, panel);
        if (name) {
            // 记录最近面板名(诊断用)
            snprintf(g_PanelNames[g_PanelNameIdx % 8], 64, "%s", name);
            g_PanelNameIdx++;

            bool isTop   = NameContains(name, "MatSystemTopPanel");
            bool isPause = NameContains(name, "pause") || NameContains(name, "gamemenu");
            bool isMenu  = NameContains(name, "mainmenu") || NameContains(name, "background") ||
                           NameContains(name, "gameui");
            // 2026-08-21: 控制台面板可能名字里含 gameui 之类子串被误判为菜单面板,
            // 污染 stableTop -> 打开控制台时闪烁. 排除 console 名字的面板.
            if (NameContains(name, "console") || NameContains(name, "Console")) {
                isMenu = false;
            }
            if (isTop) g_TopPanel = panel;
            if (isPause) {
                g_PausePanel = panel;
                g_PauseSeenTick = nowHook;   // 暂停菜单面板正在绘制 = 暂停中(版本无关信号)
            }
            if (isMenu) g_MenuPanel = panel;

            if (menuScene && isMenu) {
                menuMatch = true;
            } else if (pauseActive) {
                isTarget = isPause;
            } else {
                isTarget = isTop;
            }
        }
    }

    if (menuMatch || isTarget) ++g_StatMatchHits;

    // 治本模式: IEngineVGui::Paint 钩子已验证 -> 绘制每帧在 Paint 路径完成,
    // 这里只做信号采集(面板识别/pause 信号刷新), 直接返回.
    if (PaintPathActive()) return;

    // ---- 回退绘制路径(仅在 Paint 钩子不可用时; 逻辑 = 原面板驱动绘制 + QPC 节流) ----
    long long nowUs = NowQpcUs();

    // 主菜单: 稳定双目标绘制(2026-08-20 终局; 2026-08-21 两处修正)——
    // ①帧边界判定用 QueryPerformanceCounter(GetTickCount 分辨率 15.6ms 与
    //   16ms 阈值几乎相等, 60fps 下隔帧漂移 -> 目标①时画时不画 -> 闪烁);
    // ②连续两帧相同的"最后匹配面板"(= 稳定顶层, 保证置顶显示; 悬停驱动的
    //   临时面板会破坏稳定性, 未连续两帧一致前不画它, 从根源消除闪烁).
    if (menuScene && menuMatch) {
        if (nowUs - g_MenuCycleQpc >= 16000) {   // 新帧边界(16ms, QPC 微秒稳定)
            g_MenuCycleQpc = nowUs;
            if (g_MenuLastSeen != 0 && g_MenuLastSeen == g_MenuPrevLast) {
                g_MenuStableTop = g_MenuLastSeen;
            }
            g_MenuPrevLast = g_MenuLastSeen;
            g_MenuLastSeen = panel;
            isTarget = true;                    // 目标 ①: 帧内第一个匹配面板
        } else {
            isTarget = (panel == g_MenuStableTop);   // 目标 ②: 稳定顶层面板
            g_MenuLastSeen = panel;
        }
    }

    // 暂停: 每 16ms 只画一次(暂停菜单有父面板 + 选项卡等子面板, 名字都含 pause,
    // 子面板带局部变换/裁剪, 在其上绘制会产生"残缺渲染进选项卡"). 主菜单已固定
    // 单一面板无需守卫. 节流判定 QPC 微秒(GetTickCount 分辨率陷阱, 见 12.7-13).
    if (isTarget && pauseActive && g_InLevel) {
        if (nowUs - g_LastDrawUs < 16000) {
            isTarget = false;
        } else {
            g_LastDrawUs = nowUs;
        }
    }

    if (!isTarget) {
        // 回退: 尚未识别出任何目标面板(或主菜单里始终匹配不到菜单面板)时,
        // 节流绘制每帧第一个面板——保证任何场景都至少有一处绘制.
        // (2026-08-22: 删除原"250ms 未见暂停面板就画 TopPanel"的消失帧分支——
        //  它只依据面板重绘节律触发, 暂停菜单静止时把 UI 画到被菜单盖住的底层,
        //  是"暂停+控制台"闪烁的消失帧制造者而非保护者; 暂停刚结束的短暂宽限期
        //  可见性由 IsPauseActive 600ms 宽限自身覆盖.)
        bool anyFound = (g_TopPanel != 0 || g_PausePanel != 0 || g_MenuPanel != 0);
        bool noMenuYet = (menuScene && g_MenuPanel == 0);
        if (anyFound && !noMenuYet) {
            ++g_StatDropped;
            return;
        }
    }

    // 每帧一次(节流, QPC 微秒): 取光标/屏幕尺寸 + 输入处理 + 绘制
    if (nowUs - g_LastInputUs < 16000) return;
    g_LastInputUs = nowUs;

    ++g_StatDraws;
    UiFrameTick();
}

// ============================================================================
// IEngineVGui::Paint 钩子(治本): 引擎每帧必调, 不依赖面板脏标记——
// 静止菜单/暂停/控制台聚焦时面板不再重绘, 面板遍历驱动的绘制必然时有时无;
// 只有每帧无条件回调能根治(与 SAR HUD 同源).
// 画在 OriginalPaint 之后 => UI 天然置顶(会盖住控制台, 这正是消除"开控制台
// 更闪"观感的行为变化; 若日后要求控制台打开时不画 UI 可在此加 console 门控,
// 每帧必调的钩子里做这种门控是稳定的).
// 受控实验结论(2026-08-22 用户实测): 不调 StartDrawing/FinishDrawing 直接绘制
// 在单人游戏内能显示(还有后续绘制周期冲刷 2D 批), 但主菜单没有后续周期,
// 绘制永远滞留在批里 -> 主菜单不显示. 已改为运行时解析该对函数并包住绘制
// (见 ResolveDrawBracket), 解析失败时退回直接绘制路径.
// ============================================================================
void __fastcall Hooked_EngineVGuiPaint(void* thisptr, void* /*edx*/, int mode) {
    if (g_OriginalEngineVGuiPaint) {
        g_OriginalEngineVGuiPaint(thisptr, mode);
    }

    if (!g_Surface) return;

    // 计数与槽位合理性验证: 合法模式只有 UIPANELS/INGAMEPANELS/CURSOR 三位,
    // 出现其他位 = 槽位拿到的不是 Paint(版本漂移) -> 永久回退面板绘制路径.
    ++g_PaintHookCalls;
    StatsTick();
    ++g_StatPaintCalls;
    if ((mode & ~PAINT_MODE_VALID_MASK) != 0) {
        if (!g_PaintHookBad) {
            g_PaintHookBad = true;
            ConsoleMsg("P2DS: WARNING: IEngineVGui::Paint hook got unexpected mode %d, "
                       "falling back to panel-driven drawing\n", mode);
        }
        return;
    }
    if (mode & PAINT_UIPANELS) {
        g_PaintHookSawUi = true;
    }
    if (!g_PaintVerified && g_PaintHookCalls >= 3 && g_PaintHookSawUi) {
        g_PaintVerified = true;
        ConsoleMsg("P2DS: IEngineVGui::Paint hook verified (%d calls), "
                   "per-frame drawing enabled\n", g_PaintHookCalls);
    }

    // 括号未解析时每 2 秒重试一次(与是否接管绘制无关; 此时绘制由 PaintTraverse
    // 面板路径兜底, 解析成功后会平滑切回 Paint 每帧路径)
    if (!g_BracketResolved) {
        long long us = NowQpcUs();
        if (us - g_LastResolveUs >= 2000000) {
            g_LastResolveUs = us;
            ResolveDrawBracket();
        }
    }

    if (!PaintPathActive()) return;          // 验证前/括号未解析/强制面板路径: PaintTraverse 负责绘制
    if (!(mode & PAINT_UIPANELS)) return;    // 只画 UI 面板阶段(每帧只画一次)

    // 分屏合作时 Paint 按视口多次调用: 每个视口各画一次(与面板路径在 TopPanel
    // 每视口各遍历一次的行为一致, 全屏坐标覆盖两个半屏; 半透明卡片叠加略深,
    // 与旧行为相同, 可接受). 不按 slot 过滤——避免多人客户端 GetLocalPlayer
    // 取值不确定时误伤大厅/合作场景的可见性.

    ++g_StatPaintDraws;
    if (g_BracketResolved && g_StartDrawing && g_FinishDrawing) {
        // SAR 同款括号: 我们的绘制立即提交, 不再依赖后续面板绘制周期冲刷
        // (主菜单只有 UIPANELS 一个绘制阶段 -> 不括号永远不显示).
        // SEH 保险: 版本差异导致这对函数签名不符而崩溃时, 永久禁用括号
        // 回退 PaintTraverse 面板路径(绝不因解析错误拖垮游戏).
        __try {
            g_StartDrawing(g_Surface);
            UiFrameTick();
            g_FinishDrawing();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            g_BracketResolved = false;
            g_BracketFailed = true;
            g_StartDrawing = nullptr;
            g_FinishDrawing = nullptr;
            ConsoleMsg("P2DS: WARNING: draw bracket faulted, disabled "
                       "(falling back to panel-driven drawing)\n");
        }
    } else {
        UiFrameTick();   // 仅 p2ds_paintmode 2 强制且括号未解析时走到这里(直接绘制)
    }
}

// ============================================================================
// 安装 / 卸载 PaintTraverse 钩子
// ============================================================================
bool HookPanelPaintTraverse() {
    if (!g_Panel) return false;

    g_PanelBase   = reinterpret_cast<uintptr_t**>(g_Panel);
    g_PanelVtable = *g_PanelBase;
    if (!g_PanelVtable) return false;

    int size = 0;
    while (g_PanelVtable[size]) ++size;
    g_PanelVtableSize = size;
    if (IDX_PANEL_PAINTTRAVERSE >= size) return false;

    g_PanelCopy = std::make_unique<uintptr_t[]>(size + 1);
    std::memcpy(g_PanelCopy.get(), g_PanelVtable - 1,
                sizeof(uintptr_t) * (size + 1));

    OriginalPaintTraverse = reinterpret_cast<FnPanelPaintTraverse>(
        g_PanelVtable[IDX_PANEL_PAINTTRAVERSE]);
    PanelGetName = reinterpret_cast<FnPanelGetName>(
        g_PanelVtable[IDX_PANEL_GETNAME]);

    g_PanelCopy[IDX_PANEL_PAINTTRAVERSE + 1] =
        reinterpret_cast<uintptr_t>(&Hooked_PaintTraverse);

    *g_PanelBase = g_PanelCopy.get() + 1;
    g_Hooked = true;
    return true;
}

void UnhookPanelPaintTraverse() {
    if (g_Hooked && g_PanelBase && g_PanelVtable) {
        *g_PanelBase = g_PanelVtable;
    }
    g_Hooked = false;
}

// ============================================================================
// 安装 / 卸载 IEngineVGui::Paint 钩子(SAR 同款: VEngineVGui001, 索引 14)
// ============================================================================
bool HookEngineVGuiPaint() {
    if (g_EngineVGuiHooked) return true;

    g_EngineVGui = GetInterface("engine.dll", "VEngineVGui001");
    if (!g_EngineVGui) {
        ConsoleMsg("P2DS: WARNING: IEngineVGui (VEngineVGui001) not found, "
                   "staying on panel-driven drawing\n");
        return false;
    }

    g_EngineVGuiBase   = reinterpret_cast<uintptr_t**>(g_EngineVGui);
    g_EngineVGuiVtable = *g_EngineVGuiBase;
    if (!g_EngineVGuiVtable) return false;

    int size = 0;
    while (g_EngineVGuiVtable[size]) ++size;
    if (IDX_ENGINEVGUI_PAINT >= size) return false;

    g_EngineVGuiCopy = std::make_unique<uintptr_t[]>(size + 1);
    std::memcpy(g_EngineVGuiCopy.get(), g_EngineVGuiVtable - 1,
                sizeof(uintptr_t) * (size + 1));

    g_OriginalEngineVGuiPaint = reinterpret_cast<FnEngineVGuiPaint>(
        g_EngineVGuiVtable[IDX_ENGINEVGUI_PAINT]);

    g_EngineVGuiCopy[IDX_ENGINEVGUI_PAINT + 1] =
        reinterpret_cast<uintptr_t>(&Hooked_EngineVGuiPaint);

    *g_EngineVGuiBase = g_EngineVGuiCopy.get() + 1;
    g_EngineVGuiHooked = true;
    ConsoleMsg("P2DS: IEngineVGui::Paint hook installed (index %d)\n",
               IDX_ENGINEVGUI_PAINT);
    return true;
}

void UnhookEngineVGuiPaint() {
    if (g_EngineVGuiHooked && g_EngineVGuiBase && g_EngineVGuiVtable) {
        *g_EngineVGuiBase = g_EngineVGuiVtable;
    }
    g_EngineVGuiHooked = false;
    g_EngineVGuiBase = nullptr;
    g_EngineVGuiVtable = nullptr;
    g_EngineVGuiCopy.reset();
    g_OriginalEngineVGuiPaint = nullptr;
    g_EngineVGui = nullptr;
}

// ============================================================================
// 字体与 UI 缩放
// ============================================================================
// 初始化 scheme/字体接口 + 基准字体(在 Init 第 6 步调用)
bool InitFonts() {
    g_SchemeMgr = GetInterface("vgui2.dll", "VGUI_Scheme010");
    if (g_SchemeMgr) {
        GetIScheme = VMT<FnGetIScheme>(g_SchemeMgr, IDX_GETISCHEME);
        g_Scheme = GetIScheme ? GetIScheme(g_SchemeMgr, 1) : nullptr;
        if (g_Scheme) {
            GetFont = VMT<FnGetFont>(g_Scheme, IDX_GETFONT);
        }
    }
    if (g_Surface) {
        GetFontTall = VMT<FnGetFontTall>(g_Surface, IDX_GETFONTTALL);
        // 引擎真实字符宽度(147, SAR 9568): 聊天输入框光标/折行/点击定位用
        uintptr_t kcw = VMT<uintptr_t>(g_Surface, IDX_GETKERNEDCHARWIDTH);
        if (kcw && IsExecutablePtr(reinterpret_cast<const void*>(kcw))) {
            GetKernedCharWidthFn = reinterpret_cast<FnGetKernedCharWidth>(kcw);
        }
    }
    g_FontDefault = FontByName("DefaultFixedOutline");
    g_Font = g_FontDefault;
    if (g_Font && GetFontTall) {
        g_FontBaseTall = GetFontTall(g_Surface, g_Font);
    }
    if (g_FontBaseTall <= 0) g_FontBaseTall = 24;   // 兜底
    g_UIScale = 1.0f;

    // 浮层字体: 优先 Tahoma/Verdana 系(中文 Windows 上会做 GDI 字体链接到宋体/雅黑;
    // 当前 DefaultFixedOutline = Lucida Console 不链接, 中文显示为 �)。探测失败退回 g_Font.
    g_ChatFont = g_Font;
    {
        const char* candidates[] = {
            "Default", "CloseCaption_Normal", "DefaultSmall", "MenuLarge", "Trebuchet24",
        };
        for (const char* n : candidates) {
            HFont f = FontByName(n);
            if (f) {
                g_ChatFont = f;
                break;
            }
        }
    }

    // (2026-08-19 已放弃: 曾用 SEH 探测 CreateFont/SetFontGlyphSet 动态建"微软雅黑"字体,
    // 但探测导致游戏崩溃——错误索引的调用污染了引擎字体管理器。中文渲染在进程内无解,
    // 浮层中文只能留给外部 overlay 方案; 当前请用英文系统提示词, 浮层渲染英文完全正常.)
    return g_Font != 0;
}

// ============================================================================
// 控制台命令回调
// ============================================================================
void CmdOpenUI(const CCommand& args) {
    TogglePopup();
    ConsoleMsg("P2DS: UI popup %s\n", g_PopupOpen ? "opened" : "closed");
}

void CmdStatus(const CCommand& args) {
    PrintStatus();
}

// 在引擎插件列表里找自己的编号(学 SAR: sar_exit 通过 CServerPlugin 内部结构扫描).
// 布局来源: SAR 的 Plugin.hpp / Utils/SDK/ServerPlugin.hpp(引擎插件系统, 跨版本稳定):
//   IServerPluginHelpers("ISERVERPLUGINHELPERS001", engine.dll) 指向 CServerPlugin;
//   +4  m_Plugins = CPlugin** 数组;  +16 m_Size = 插件数;
//   CPlugin: +0 m_szName[128](引擎用 GetPluginDescription 填充), +132 m_pPlugin.
// 匹配 m_szName == P2DS_DISPLAY_NAME(SAR 同款做法; 本项目 GetPluginDescription
// 返回的就是它). 全部游戏内存指针先过可读校验(项目铁律, 防版本布局漂移崩溃).
int FindSelfPluginIndex() {
    void* helpers = GetInterface("engine.dll", "ISERVERPLUGINHELPERS001");
    if (!helpers || !IsReadablePtr(helpers)) {
        ConsoleMsg("P2DS: p2ds_exit: no IServerPluginHelpers\n");
        return -1;
    }
    uintptr_t base = reinterpret_cast<uintptr_t>(helpers);
    int count = 0;
    const void* pCount = reinterpret_cast<const void*>(base + 16);   // CServerPlugin::m_Size
    if (!IsReadablePtr(pCount)) return -1;
    memcpy(&count, pCount, sizeof(count));
    if (count <= 0 || count > 64) return -1;   // 防护: 数量异常直接放弃
    uintptr_t plugins = 0;
    const void* pPlugins = reinterpret_cast<const void*>(base + 4);  // CServerPlugin::m_Plugins
    if (!IsReadablePtr(pPlugins)) return -1;
    memcpy(&plugins, pPlugins, sizeof(plugins));
    if (!plugins || !IsReadablePtr(reinterpret_cast<const void*>(plugins))) return -1;
    for (int i = 0; i < count; ++i) {
        uintptr_t entry = 0;
        const void* slot = reinterpret_cast<const void*>(
            plugins + (size_t)i * sizeof(uintptr_t));
        if (!IsReadablePtr(slot)) continue;
        memcpy(&entry, slot, sizeof(entry));
        if (!entry || !IsReadablePtr(reinterpret_cast<const void*>(entry))) continue;
        const char* name = reinterpret_cast<const char*>(entry);   // CPlugin::m_szName
        if (!IsReadablePtr(name)) continue;
        if (strncmp(name, P2DS_DISPLAY_NAME, 127) == 0) return i;
    }
    return -1;
}

// 解析引擎内部 Cbuf_AddText(2026-08-24, p2ds_exit 安全卸载用).
// 背景见 CmdExit 注释: ExecuteClientCmd 在部分版本同步执行, 从插件回调栈上
// 触发 plugin_unload 会在 FreeLibrary 后返回已卸载代码 = 崩溃. SAR 的解法是
// 直接调引擎命令缓冲 Cbuf_AddText(引擎帧循环异步执行); SAR 用 ClientCmd
// 函数体内固定字节偏移 46 读取该调用点(SAR 9568 实测).
// 这里学 ResolveDrawBracket 做 x86 线性扫描(版本无关), 但**不能只靠交集**:
// 用户版本实测 common=4/3 且哨兵 echo 未出现——交集选中的"两函数共同调用"
// 的函数不是 Cbuf_AddText(ExecuteClientCmd 里 Cbuf_AddText 可能被内联或经
// 虚表间接调用, 不产生 E8). 选择策略(2026-08-24 第四轮):
//   1) 交集候选里取"ClientCmd 调用点偏移最接近 SAR 46"的(±32 内);
//      教训(2026-08-24 第四轮): 曾取"第一个落在 ±32 内的交集候选", 结果
//      选中 57D1AD30(client+19)——正确目标 57DF8A40 在 client+45(与 SAR
//      +46 完全吻合)被跳过, 必须遍历全部交集取最优;
//   2) ClientCmd 候选里调用点偏移最接近 46 的(SAR 9568 实测提示; 同版本
//      二进制即使有更新, 函数入口附近的调用布局也高度稳定);
//   3) ExecuteClientCmd 第一个候选(低置信, 仅尝试);
//   4) 解析失败 -> 回退轮询路径.
// 全部候选(含偏移)打印到控制台, 便于报回核对.
FnCbufAddText ResolveCbufAddText() {
    uintptr_t msStart = 0, msEnd = 0;
    if (!GetModuleBounds("engine.dll", msStart, msEnd)) return nullptr;

    uintptr_t fns[2] = {0, 0};
    if (ClientCmd && IsExecutablePtr(ClientCmd)) {
        fns[0] = reinterpret_cast<uintptr_t>(ClientCmd);
    }
    if (ExecuteClientCmd && IsExecutablePtr(ExecuteClientCmd)) {
        fns[1] = reinterpret_cast<uintptr_t>(ExecuteClientCmd);
    }

    struct CbufCand { uintptr_t site; uintptr_t target; };
    CbufCand cands[2][8] = {};
    int cnt[2] = {0, 0};
    for (int fi = 0; fi < 2; ++fi) {
        if (!fns[fi]) continue;
        const uint8_t* p = reinterpret_cast<const uint8_t*>(fns[fi]);
        const uint8_t* limit = p + 512;   // 两个函数都是薄封装, 512 字节足够
        while (p < limit) {
            uint8_t op = *p;
            bool fnEnd = false;
            if (op == 0xCC) {
                fnEnd = true;
            } else if (op == 0xC3) {
                fnEnd = (p + 1 >= limit || p[1] == 0xCC);
            } else if (op == 0xC2) {
                fnEnd = (p + 3 >= limit || p[3] == 0xCC);
            }
            if (fnEnd) break;
            int len = X86InstrLen(p, limit);
            if (len <= 0) {
                // 2026-08-24 第三轮: 自写解码器遇到未知指令时不再整体放弃——
                // 提前 break 会把 Cbuf_AddText 调用点漏掉(它之前若有未知指令,
                // 候选为空 -> 回退错地址 -> 命令不执行且无提示, 用户实测).
                // 跳过 1 字节继续扫; E8 误判还需目标在 engine.dll 内 + 序言合法,
                // 风险可控(解析错了最坏是卸载命令不执行, 不会崩).
                p += 1;
                continue;
            }
            if (op == 0xE8 && p + 5 <= limit) {
                int rel = 0;
                memcpy(&rel, p + 1, 4);
                uintptr_t tgt = reinterpret_cast<uintptr_t>(p + 5)
                                + static_cast<intptr_t>(rel);
                if (tgt >= msStart && tgt < msEnd && LooksLikePrologue(tgt)) {
                    bool dup = false;
                    for (int i = 0; i < cnt[fi]; ++i) {
                        if (cands[fi][i].target == tgt) { dup = true; break; }
                    }
                    if (!dup && cnt[fi] < 8) {
                        cands[fi][cnt[fi]].site = reinterpret_cast<uintptr_t>(p);
                        cands[fi][cnt[fi]].target = tgt;
                        ++cnt[fi];
                    }
                }
            }
            p += len;
        }
    }

    // (2026-08-24: 候选清单逐行打印在定位完成后已移除, 保持简洁控制台;
    //   resolve 成功行保留——版本更新后可从控制台确认解析偏移是否漂移)
    // SAR 9568 实测: Cbuf_AddText 调用点在 ClientCmd+46(rel32 字段位置;
    // E8 指令本身在 +45, 差 1 在容差内)
    const int kSarOffset = 46;

    // 1) 交集候选里取"ClientCmd 调用点偏移最接近 SAR 46"的(2026-08-24
    //    第四轮教训: 之前取第一个落在 ±32 窗口内的交集候选, 选中了
    //    57D1AD30(client+19); 实际正确的 Cbuf_AddText 是 57DF8A40
    //    (client+45, 与 SAR +46 完全吻合)——必须遍历全部交集取最优)
    int bestI = -1, bestDiff = 0x7FFFFFFF;
    for (int i = 0; i < cnt[0]; ++i) {
        for (int j = 0; j < cnt[1]; ++j) {
            if (cands[0][i].target != cands[1][j].target) continue;
            int off = static_cast<int>(cands[0][i].site - fns[0]);
            int d = (off > kSarOffset) ? (off - kSarOffset) : (kSarOffset - off);
            if (d < bestDiff) {
                bestDiff = d;
                bestI = i;
            }
        }
    }
    if (bestI >= 0 && bestDiff <= 32) {
        ConsoleMsg("P2DS: cbuf resolve: common+46near(+%d, diff %d) -> %p\n",
                   static_cast<int>(cands[0][bestI].site - fns[0]), bestDiff,
                   cands[0][bestI].target);
        return reinterpret_cast<FnCbufAddText>(cands[0][bestI].target);
    }

    // 2) ClientCmd 候选里调用点偏移最接近 46 的(SAR 9568 实测提示)
    //    (变量名 best2/best2Diff: 与第 1 步的 bestI/bestDiff 区分, 2026-08-24)
    int best2 = -1, best2Diff = 0x7FFFFFFF;
    for (int i = 0; i < cnt[0]; ++i) {
        int off = static_cast<int>(cands[0][i].site - fns[0]);
        int d = (off > kSarOffset) ? (off - kSarOffset) : (kSarOffset - off);
        if (d < best2Diff) { best2Diff = d; best2 = i; }
    }
    if (best2 >= 0) {
        ConsoleMsg("P2DS: cbuf resolve: nearest46(+%d, diff %d) -> %p\n",
                   static_cast<int>(cands[0][best2].site - fns[0]), best2Diff,
                   cands[0][best2].target);
        return reinterpret_cast<FnCbufAddText>(cands[0][best2].target);
    }

    // 3) ExecuteClientCmd 第一个候选(低置信, 仅尝试)
    if (cnt[1] > 0) {
        ConsoleMsg("P2DS: WARNING: cbuf resolve: using exec[0] -> %p "
                   "(low confidence)\n", cands[1][0].target);
        return reinterpret_cast<FnCbufAddText>(cands[1][0].target);
    }

    ConsoleMsg("P2DS: WARNING: cbuf resolve failed, fall back to polling path\n");
    return nullptr;
}

// p2ds_exit -- 学 SAR 的 sar_exit: 还原全部 hook/命令并卸载插件本身.
// 实现要点(与 sar_exit 同思路):
//   - 回调内只做两件事: ① 在引擎插件列表里找到自己的编号; ② 记录延迟卸载状态;
//   - 真正的 plugin_unload 由 PollExitUnload 在若干毫秒后从轮询路径发出
//     (ExecuteClientCmd 只把命令排进引擎命令缓冲, 由引擎自己的命令循环执行),
//     延迟与 SAR 的 SAFE_UNLOAD_TICK_DELAY(33 tick ≈ 550ms)同量级——保证
//     命令回调栈完全退场, 引擎卸载 DLL 时我们不在自己的栈上.
void CmdExit(const CCommand& args) {
    if (g_ExitPending) {
        ConsoleMsg("P2DS: p2ds_exit: already pending, will unload in a moment\n");
        return;   // 防重复触发(命令在卸载前仍可被再次调用)
    }
    int idx = FindSelfPluginIndex();
    if (idx < 0) {
        ConsoleMsg("P2DS: p2ds_exit: cannot find self in engine plugin list"
                   " (check with plugin_print)\n");
        return;
    }
    // 预取消全部网络请求并等待线程退出(2026-08-24 修复"卡住后崩溃"第二轮):
    // 取消幂等; 等待保证 FreeLibrary 时没有任何本模块工作线程在跑——若线程未
    // 退出就卸载, 线程访问已卸载代码 = 崩溃.
    p2dsnet::CancelTestRequest();
    p2dsnet::CancelChatRequest();
    p2dsnet::CancelVisionRequest();
    ConsoleMsg("P2DS: p2ds_exit: waiting for network threads...\n");
    if (!p2dsnet::WaitAllThreads(3000)) {
        // 线程未退出就卸载 = 必崩; 安全优先: 取消本次卸载, 提示稍后重试
        ConsoleMsg("P2DS: p2ds_exit: CANCELLED - network thread still running, "
                   "try again in a moment\n");
        return;
    }

    char cmd[64];
    snprintf(cmd, sizeof(cmd), "plugin_unload %d", idx);
    // 优先走引擎命令缓冲 Cbuf_AddText(2026-08-24 第二轮修复): ExecuteClientCmd
    // 在部分版本同步执行——从插件回调栈(PollChat)上触发 plugin_unload 会在
    // FreeLibrary 后返回已卸载代码 = 崩溃(用户实测: 打印成功后卡住再崩溃).
    // Cbuf_AddText 只把文本写进引擎命令缓冲, 由引擎自己的帧循环执行, 栈上
    // 没有任何插件代码; tick 延迟让玩家命令回调栈彻底退场.
    if (g_CbufAddText) {
        ConsoleMsg("P2DS: p2ds_exit: %s (via engine command buffer, slot 0)\n", cmd);
        // (2026-08-24: 诊断哨兵 echo 已完成使命后移除——用户实测缓冲执行正常,
        //  且 Portal 2 无 echo 命令会刷 "Unknown command" 噪音)
        g_CbufAddText(0, cmd, 10);   // 延迟 10 tick(约 0.15s), 引擎帧循环执行
        g_ExitPending = true;        // 防重复触发(命令已排, 卸载前仍可被再次调用)
        g_ExitViaCbuf = true;
        g_ExitUnloadIndex = idx;     // 供 3 秒确认 WARNING 提示手动卸载
        g_ExitDeadlineUs = NowQpcUs() + 3000000;   // 3 秒确认窗口
        return;
    }
    // 回退: 轮询路径(200ms 后 ExecuteClientCmd; 仅 Cbuf_AddText 解析失败时使用)
    ConsoleMsg("P2DS: p2ds_exit: unloading in a moment (plugin index %d)...\n", idx);
    g_ExitPending = true;
    g_ExitUnloadIndex = idx;
    g_ExitDeadlineUs = NowQpcUs() + 200000;
}

// p2ds_wait <秒> <指令...> -- 延迟执行控制台指令(2026-08-24).
// 用法:
//   p2ds_wait 1.5 sv_cheats 1
//   p2ds_wait 0.3 echo hello world
//   p2ds_wait 1 bind "x" "say hello"
// - 秒可为小数(0.01~600, 越界钳制并提示);
// - 指令 = 原始参数字符串(ArgS)剥掉开头秒数 token 后的全部内容, **原样保留**,
//   因此带空格无需加引号, 用了引号也会被原样传下去(引擎分词信息不丢失);
// - 注意: Portal 2 没有原生 wait 命令(老版本 Source 引擎才有; SAR 是通过
//   sar_togglewait 把引擎内部被禁用的 m_bWaitEnabled 标志打开才"装"上 wait,
//   见 SAR Cheats.cpp)——p2ds_wait 完全不依赖 wait, 用 QPC 墙钟秒计时,
//   没装 SAR 也能用, 且不限制指令写法;
// - 到期由 PollWaitQueue 每帧轮询, ExecuteClientCmd 缓冲执行(不在回调栈里执行).
void CmdWait(const CCommand& args) {
    if (args.ArgC() < 3) {
        ConsoleMsg("P2DS: p2ds_wait <seconds> <command...> - run a console command"
                   " after N seconds (decimal ok, command may contain spaces"
                   " without quotes)\n");
        return;
    }
    float secs = static_cast<float>(atof(args.Arg(1)));
    if (secs < 0.01f) {
        secs = 0.01f;
        ConsoleMsg("P2DS: p2ds_wait: %s too small, clamped to 0.01s\n", args.Arg(1));
    } else if (secs > 600.0f) {
        secs = 600.0f;
        ConsoleMsg("P2DS: p2ds_wait: %s too large, clamped to 600s\n", args.Arg(1));
    }
    // 指令 = ArgS(原始参数流)去掉命令名与秒数 token.
    // 2026-08-24 用户实测教训: SDK 注释说 ArgS() 不含命令名, 但 Portal 2 的
    // m_pArgSBuffer **包含命令名**(实测: p2ds_wait 2 echo hello 排队的命令变成
    // "2 echo hello", 即只跳了命令名没跳秒数)——先比对 argv[0] 跳掉命令名
    // (两种引擎语义都兼容), 再跳秒数 token.
    const char* raw = args.ArgS();
    if (strncmp(raw, args.Arg(0), strlen(args.Arg(0))) == 0) {
        raw += strlen(args.Arg(0));                // 跳过命令名(实测 Portal 2 含)
        while (*raw == ' ' || *raw == '\t') ++raw;
    }
    const char* p = raw;
    while (*p && *p != ' ' && *p != '\t') ++p;   // 跳过秒数 token
    while (*p == ' ' || *p == '\t') ++p;         // 跳过空白
    if (!*p) {
        ConsoleMsg("P2DS: p2ds_wait: empty command\n");
        return;
    }
    if (g_WaitCount >= P2DS_WAIT_MAX) {
        ConsoleMsg("P2DS: p2ds_wait: queue full (%d), try again later\n", P2DS_WAIT_MAX);
        return;
    }
    PendingWait& w = g_WaitQueue[g_WaitCount++];
    w.deadlineUs = NowQpcUs() + static_cast<long long>(secs * 1000000.0);
    snprintf(w.cmd, sizeof(w.cmd), "%s", p);   // 超长自动截断(上限 512)
    ConsoleMsg("P2DS: p2ds_wait: %.2fs -> %s\n", secs, w.cmd);
}

// p2ds_hold <秒> <+/->命令 -- 持续一段游戏时间的按键状态(2026-08-24, 用户要求).
// 用法:
//   p2ds_hold 1 +forward    // 立即 +forward, 1 秒(游戏时间)后 -forward(向前走一秒)
//   p2ds_hold 0.5 forward   // 无符号自动补 '+': 同 +forward, 0.5 秒后 -forward
//   p2ds_hold 2 -forward    // 输入 '-' 则反过来: 立即 -forward, 2 秒后 +forward
// - 计时受暂停影响(见 PollHoldQueue: 只累计 g_Simulating 的墙钟时间);
// - 命令名只允许字母/数字/下划线(防注入), 单 token(如 +forward/+jump/+duck);
// - 同一命令已有挂起条目时拒绝(防 +- 交错时序混乱).
void CmdHold(const CCommand& args) {
    if (args.ArgC() < 3) {
        ConsoleMsg("P2DS: p2ds_hold <seconds> <+/->command - hold a +/- input "
                   "state for N game seconds (e.g. p2ds_hold 1 +forward; "
                   "auto-adds '+' if no sign; '-' reverses)\n");
        return;
    }
    float secs = static_cast<float>(atof(args.Arg(1)));
    if (secs < 0.05f) {
        secs = 0.05f;
        ConsoleMsg("P2DS: p2ds_hold: %s too small, clamped to 0.05s\n", args.Arg(1));
    } else if (secs > 600.0f) {
        secs = 600.0f;
        ConsoleMsg("P2DS: p2ds_hold: %s too large, clamped to 600s\n", args.Arg(1));
    }
    const char* rawCmd = args.Arg(2);
    const char* base = rawCmd;
    bool minus = false;
    if (*rawCmd == '+' || *rawCmd == '-') {
        minus = (*rawCmd == '-');
        ++base;
    }
    if (!base[0]) {
        ConsoleMsg("P2DS: p2ds_hold: empty command name\n");
        return;
    }
    for (const char* p = base; *p; ++p) {
        if (!isalnum(static_cast<unsigned char>(*p)) && *p != '_') {
            ConsoleMsg("P2DS: p2ds_hold: invalid command name '%s' "
                       "(alnum/underscore only)\n", rawCmd);
            return;
        }
    }
    if (strlen(base) > 63) {
        ConsoleMsg("P2DS: p2ds_hold: command name too long\n");
        return;
    }
    // 去重: 同命令已有挂起条目则拒绝(防 +- 交错把状态搞乱)
    for (int i = 0; i < g_HoldCount; ++i) {
        if (strcmp(g_HoldQueue[i].cmd, base) == 0) {
            ConsoleMsg("P2DS: p2ds_hold: '%s' already holding, ignored\n", base);
            return;
        }
    }
    if (g_HoldCount >= P2DS_HOLD_MAX) {
        ConsoleMsg("P2DS: p2ds_hold: queue full (%d), try again later\n", P2DS_HOLD_MAX);
        return;
    }
    PendingHold& h = g_HoldQueue[g_HoldCount++];
    h.elapsedUs = 0;
    h.durationUs = static_cast<long long>(secs * 1000000.0);
    snprintf(h.cmd, sizeof(h.cmd), "%s", base);
    h.releaseOnStart = minus;
    h.pressed = true;   // 2026-08-29: 上面已立即执行 first 命令, 标记已按下
                        // (防止 PollHoldQueue 的延迟按下逻辑重复执行 press)
    h.hasStartPos = false;   // 2026-08-29+: 撞墙检测基准坐标(下一帧记录)
    h.blocked = false;

    char first[80], later[80];
    snprintf(first, sizeof(first), "%c%s", minus ? '-' : '+', base);
    snprintf(later, sizeof(later), "%c%s", minus ? '+' : '-', base);
    if (ExecuteClientCmd && g_EngineClient) {
        ExecuteClientCmd(g_EngineClient, first);
        ConsoleMsg("P2DS: p2ds_hold: %.2fs %s -> %s later\n", secs, first, later);
    } else {
        ConsoleMsg("P2DS: p2ds_hold: exec channel not ready\n");
        --g_HoldCount;   // 没执行成功就撤销条目
    }
}

// 把 +xxx 输入命令挂到 hold 队列(2026-08-24, <<A:>> 动作与 p2ds_hold 共用):
// 立即执行 +xxx, secs 秒(游戏时间, 暂停冻结)后自动执行 -xxx 释放.
// allowDup=true(瞬时动作连写用, 2026-08-24+): 允许同命令重复入队, 新条目自动
// **串行延迟**到前面同命令条目全部结束之后(elapsedUs 从 -延迟 起计)——同批
// 同时按两条 +jump 只会触发一次起跳, 串行短按才有"按两次"的效果(如两条
// <<A:jump>>: 第二条在第一条 0.15s 结束后才按下).
// plusCmd 传空串 = 纯计时占位(<<A:wait>>, 2026-08-24+): 不入按键, 到期只出队;
// 观察循环把"hold 全部结束"当作截图时机, 使 wait 语义 = "等 N 毫秒后立即
// 截图回传"而非"无操作等静止 1.5 秒".
// 返回 false = 未入队(队列满 / 执行通道未就绪; allowDup 时不做同命令去重).
// (allowDup 默认值只在前向声明处给出, 见定义区上方; 默认参数不能重复出现)
bool QueueHold(const char* plusCmd, float secs, bool allowDup) {
    const char* base = plusCmd;
    if (*base == '+' || *base == '-') ++base;
    if (secs < 0.05f) secs = 0.05f;
    if (secs > 600.0f) secs = 600.0f;
    if (!allowDup) {
        // 去重: 同命令已有挂起条目则拒绝(防 +- 交错把状态搞乱, p2ds_hold 场景)
        for (int i = 0; i < g_HoldCount; ++i) {
            if (strcmp(g_HoldQueue[i].cmd, base) == 0) return false;
        }
    }
    if (g_HoldCount >= P2DS_HOLD_MAX) return false;
    long long startDelayUs = 0;
    if (allowDup) {
        // 串行排开: 新条目的开始时刻 = 队列中同命令条目的**最晚结束时刻**
        // (结束时刻 = -elapsedUs + durationUs; elapsedUs 为负表示还没开始)
        for (int i = 0; i < g_HoldCount; ++i) {
            if (strcmp(g_HoldQueue[i].cmd, base) == 0) {
                long long endUs = g_HoldQueue[i].durationUs - g_HoldQueue[i].elapsedUs;
                if (endUs > startDelayUs) startDelayUs = endUs;
            }
        }
    }
    PendingHold& h = g_HoldQueue[g_HoldCount++];
    h.elapsedUs = -startDelayUs;
    h.durationUs = static_cast<long long>(secs * 1000000.0);
    snprintf(h.cmd, sizeof(h.cmd), "%s", base);
    h.releaseOnStart = false;   // <<A:>> 语义: 先按下, 到期松开
    h.pressed = false;
    h.hasStartPos = false;   // 2026-08-29+: 撞墙检测基准坐标(生效时在 PollHoldQueue 记录)
    h.blocked = false;
    if (ExecuteClientCmd && g_EngineClient) {
        if (startDelayUs == 0 && base[0]) {
            // 无延迟条目: 立即按下(与旧行为一致), 标记已按下
            // (2026-08-29: 延迟条目必须等 PollHoldQueue 里 elapsedUs 从负到 0
            // 才按下, 否则串行连写的 +xxx 全在时刻 0 执行, 延迟失去意义)
            char first[80], later[80];
            snprintf(first, sizeof(first), "+%s", base);
            snprintf(later, sizeof(later), "-%s", base);
            ExecuteClientCmd(g_EngineClient, first);
            ConsoleMsg("P2DS: hold: %.2fs %s -> %s later\n", secs, first, later);
            h.pressed = true;
        } else if (base[0]) {
            ConsoleMsg("P2DS: hold: %.2fs %s (press delayed %.0fms)\n",
                       secs, base, startDelayUs / 1000.0);
        }
        return true;
    }
    --g_HoldCount;
    return false;
}

// 角度归一化到 (-180, 180](SAR Utils/Math.cpp AngleNormalize 同款):
// Source 引擎的 yaw 是任意度数但常规归一化到 ±180, 跨 ±180 边界时(如 179+90)
// 不归一化会导致元数据显示"跳变"(269 -> -91)让 AI 误判方向.
static float AngleNormalize(float a) {
    a = fmodf(a, 360.0f);
    if (a > 180.0f) a -= 360.0f;
    if (a < -180.0f) a += 360.0f;
    return a;
}

// 读本地玩家视角(QAngle = pitch,yaw,roll; 虚表 18, SAR 9568, 与 PlayerMeta 同源).
// <<A:look>> 相对转向 = 当前视角 + 增量 -> SetViewAngles 绝对设置(2026-08-24).
bool GetLocalViewAngles(float* pitch, float* yaw) {
    if (!g_EngineClient) return false;
    typedef int (__thiscall* FnGetViewAnglesLocal)(void*, float*);
    FnGetViewAnglesLocal fn = reinterpret_cast<FnGetViewAnglesLocal>(
        VMT<uintptr_t>(g_EngineClient, 18));
    if (!fn || !IsExecutablePtr(reinterpret_cast<const void*>(fn))) return false;
    float va[3] = {0, 0, 0};
    if (!fn(g_EngineClient, va)) return false;
    *pitch = va[0];
    *yaw = va[1];
    return true;
}

// 动作 token 精确匹配(W/jump/look 等后面必须是空白或结尾, 防 "jumpX" 误配)
static bool ActionToken(const char* cmd, const char* token) {
    size_t n = strlen(token);
    if (strncmp(cmd, token, n) != 0) return false;
    return cmd[n] == 0 || cmd[n] == ' ' || cmd[n] == '\t';
}

// 执行一条 <<A:>> 动作(2026-08-24, autoplay 方案 A): 移动/跳跃/蹲/传送门/使用经
// QueueHold(游戏时间); look = 当前视角+增量 -> script SetAngles(绝对, 合法非作弊);
// wait 入队纯计时占位(2026-08-24+): 到期出队后观察循环立即截图(见 QueueHold 注释).
// 结果追加到 result, 返回是否成功执行.
// 注意(2026-08-24): jump/use/attack/attack2 是**瞬时指令**(按下触发一次, 长按不
// 重复)——QueueHold 用 0.12~0.15s 短按即可; 需要重复就写多条动作, 不要长按.
// (2026-08-24+): 瞬时动作同批重复传 allowDup=true——QueueHold 去重会拒绝第二条
// (回传 (拒)), 提示词却教 AI "连续两条 jump = 跳两次", 实现上不可能;
// 现在重复条目自动串行短按(第二条在前一条松开后才按下), 不再被拒.
bool ExecuteAutoPlayAction(const char* cmd, char* result, size_t cap) {
    while (*cmd == ' ' || *cmd == '\t') ++cmd;
    if (!cmd[0]) return false;
    size_t used = strlen(result);
    char note[160];
    if ((cmd[0] == 'W' || cmd[0] == 'S' || cmd[0] == 'A' || cmd[0] == 'D') &&
        (cmd[1] == ' ' || cmd[1] == '\t' || cmd[1] == 0)) {
        int ms = 500;
        if (cmd[1]) ms = atoi(cmd + 1);
        if (ms < 50) ms = 50;
        if (ms > 10000) ms = 10000;
        const char* key = (cmd[0] == 'W') ? "+forward"
                        : (cmd[0] == 'S') ? "+back"
                        : (cmd[0] == 'A') ? "+moveleft" : "+moveright";
        const char* dir = (cmd[0] == 'W') ? "前进" : (cmd[0] == 'S') ? "后退"
                       : (cmd[0] == 'A') ? "左移" : "右移";
        bool ok = QueueHold(key, ms / 1000.0f);
        snprintf(note, sizeof(note), "[动作] %s%dms%s\n", dir, ms,
                 ok ? "" : "(拒)");
    } else if (ActionToken(cmd, "jump")) {
        bool ok = QueueHold("+jump", 0.15f, true);   // allowDup: 同批多条串行短按
        snprintf(note, sizeof(note), "[动作] 跳%s\n", ok ? "" : "(拒)");
    } else if (ActionToken(cmd, "duck")) {
        int ms = 300;
        if (cmd[4]) ms = atoi(cmd + 4);
        if (ms < 50) ms = 50;
        if (ms > 10000) ms = 10000;
        bool ok = QueueHold("+duck", ms / 1000.0f);
        snprintf(note, sizeof(note), "[动作] 蹲%dms%s\n", ms, ok ? "" : "(拒)");
    } else if (ActionToken(cmd, "look")) {
        float dp = 0, dy = 0;
        int n = sscanf(cmd + 4, "%f %f", &dp, &dy);
        if (n >= 1) {
            float cp = 0, cy = 0;
            if (GetLocalViewAngles(&cp, &cy)) {
                // 2026-08-24 修复: script GetPlayer().SetAngles 只改服务器实体角度,
                // **不影响客户端本地视角**(实测 ang 不变)——改用引擎官方接口
                // IVEngineClient::SetViewAngles(虚表 19, SAR 9568), SAR 转向同款
                typedef void (__thiscall* FnSetViewAngles)(void*, float*);
                FnSetViewAngles setVa = reinterpret_cast<FnSetViewAngles>(
                    VMT<uintptr_t>(g_EngineClient, 19));
                if (setVa && IsExecutablePtr(reinterpret_cast<const void*>(setVa))) {
                    // 2026-08-24 修复: yaw 必须归一化到 (-180,180](跨 ±180 边界时
                    // 如 179+90=269 会显示成 -91, AI 误判方向); pitch 按 Source
                    // 约定 clamp 到 ±89(超过会视角翻转/cl_pitchup 限制)
                    float pitch = cp + dp;
                    float yaw = AngleNormalize(cy + dy);
                    if (pitch > 89.0f) pitch = 89.0f;
                    if (pitch < -89.0f) pitch = -89.0f;
                    float va[3] = {pitch, yaw, 0};
                    setVa(g_EngineClient, va);
                    snprintf(note, sizeof(note),
                             "[动作] 转%.1f/%.1f->(%.1f,%.1f)\n",
                             dp, dy, pitch, yaw);
                } else {
                    snprintf(note, sizeof(note),
                             "[动作] look 失败(SetViewAngles 不可用)\n");
                }
            } else {
                snprintf(note, sizeof(note), "[动作] look 失败(读不到当前视角)\n");
            }
        } else {
            snprintf(note, sizeof(note), "[动作] look 参数缺失(应为: look 俯仰 水平)\n");
        }
    } else if (ActionToken(cmd, "face")) {
        // 2026-08-29+: 绝对转向——直接设定目标角度, 不依赖相对累加.
        // 背景: look 是"当前角度+增量", AI 发命令前引用的 ang 可能是几轮前的
        // (玩家手动转视角/Snap 期间角度已漂移), 增量结果与预期不符, devmode
        // 下又无执行回传, AI 只能瞎猜(用户实测: AI 以为在左转实际已右转).
        // face 从元数据 ang 直接写目标值: <<A:face yaw>>(只转水平, 俯仰保持)
        // 或 <<A:face pitch yaw>>(两个都设), 引擎侧归一化到 (-180,180].
        float ap = 0, ay = 0;
        int n = sscanf(cmd + 4, "%f %f", &ap, &ay);
        if (n >= 1) {
            float cp = 0, cy = 0;
            if (GetLocalViewAngles(&cp, &cy)) {
                typedef void (__thiscall* FnSetViewAngles)(void*, float*);
                FnSetViewAngles setVa = reinterpret_cast<FnSetViewAngles>(
                    VMT<uintptr_t>(g_EngineClient, 19));
                if (setVa && IsExecutablePtr(reinterpret_cast<const void*>(setVa))) {
                    // 2026-08-29 修复: 单参数时第一个数就是目标 yaw(如 face -90),
                    // pitch 保持当前; 双参数 = face 俯仰 水平. 此前误用 ay(sscanf
                    // 未写入, 恒 0)——导致任何 face 都转成 yaw=0, AI 四次 face 全
                    // 朝同一方向撞墙(用户实测日志: [动作] 面向(1.6,0.0) 重复 5 次)
                    float pitch = (n >= 2) ? ap : cp;   // 单参数 = 只转 yaw
                    float yaw = AngleNormalize((n >= 2) ? ay : ap);
                    if (pitch > 89.0f) pitch = 89.0f;
                    if (pitch < -89.0f) pitch = -89.0f;
                    float va[3] = {pitch, yaw, 0};
                    setVa(g_EngineClient, va);
                    snprintf(note, sizeof(note),
                             "[动作] 面向(%.1f,%.1f)\n", pitch, yaw);
                } else {
                    snprintf(note, sizeof(note),
                             "[动作] face 失败(SetViewAngles 不可用)\n");
                }
            } else {
                snprintf(note, sizeof(note), "[动作] face 失败(读不到当前视角)\n");
            }
        } else {
            snprintf(note, sizeof(note),
                     "[动作] face 参数缺失(应为: face 水平角 或 face 俯仰 水平)\n");
        }
    } else if (ActionToken(cmd, "turn")) {
        // 2026-08-29+: 相对转向——AI 只写"左转/右转多少度", 插件读真实当前
        // 角度计算绝对目标并归一化, AI 零心算. 背景: face 需要 AI 用元数据
        // ang 心算(右转90 = yaw-90 再归一化), flash-vision 心算符号/归一化
        // 常错(用户实测: 从 -93 "右转90" 算成 -3 而非 177, 连错两次)——turn
        // 把计算全部移进插件: <<A:turn 90>> = 左转90(正=左转, 与 yaw 约定一致),
        // <<A:turn -90>> = 右转90. 俯仰保持当前.
        float d = 0;
        if (sscanf(cmd + 4, "%f", &d) == 1) {
            float cp = 0, cy = 0;
            if (GetLocalViewAngles(&cp, &cy)) {
                typedef void (__thiscall* FnSetViewAngles)(void*, float*);
                FnSetViewAngles setVa = reinterpret_cast<FnSetViewAngles>(
                    VMT<uintptr_t>(g_EngineClient, 19));
                if (setVa && IsExecutablePtr(reinterpret_cast<const void*>(setVa))) {
                    float yaw = AngleNormalize(cy + d);
                    float va[3] = {cp, yaw, 0};
                    setVa(g_EngineClient, va);
                    snprintf(note, sizeof(note),
                             "[动作] 转%.1f->(%.1f,%.1f)\n", d, cp, yaw);
                } else {
                    snprintf(note, sizeof(note),
                             "[动作] turn 失败(SetViewAngles 不可用)\n");
                }
            } else {
                snprintf(note, sizeof(note), "[动作] turn 失败(读不到当前视角)\n");
            }
        } else {
            snprintf(note, sizeof(note),
                     "[动作] turn 参数缺失(应为: turn 左转角度, 负=右转)\n");
        }
    } else if (ActionToken(cmd, "portal1")) {
        bool ok = QueueHold("+attack", 0.12f, true);   // allowDup: 同批多条串行短按
        snprintf(note, sizeof(note), "[动作] 蓝门%s\n", ok ? "" : "(拒)");
    } else if (ActionToken(cmd, "portal2")) {
        bool ok = QueueHold("+attack2", 0.12f, true);   // allowDup: 同批多条串行短按
        snprintf(note, sizeof(note), "[动作] 橙门%s\n", ok ? "" : "(拒)");
    } else if (ActionToken(cmd, "use")) {
        bool ok = QueueHold("+use", 0.15f, true);   // allowDup: 同批多条串行短按
        snprintf(note, sizeof(note), "[动作] 使用%s\n", ok ? "" : "(拒)");
    } else if (ActionToken(cmd, "wait")) {
        int ms = 300;
        if (cmd[4]) ms = atoi(cmd + 4);
        if (ms < 50) ms = 50;
        if (ms > 60000) ms = 60000;
        // 2026-08-24+: wait 入队纯计时占位(空命令)——到期出队后观察循环检测到
        // hold 全部结束会**立即截图回传**, 语义 = "等 N 毫秒后看结果", 与提示词
        // 一致(旧实现"无操作"实际要等静止 1.5 秒, AI 感知的等待时长严重不符)
        bool ok = QueueHold("", ms / 1000.0f, true);
        snprintf(note, sizeof(note), "[动作] 等%dms%s\n", ms, ok ? "" : "(拒)");
    } else {
        return false;   // 未知动作: 不执行也不计数(整条回复按普通文本处理)
    }
    size_t n = strlen(note);
    if (used + n < cap) {
        memcpy(result + used, note, n + 1);
    }
    return true;
}

// 解析回复中的 <<A:...>> 动作命令(2026-08-24, autoplay 方案 A).
// 逐行匹配(与 FileAgent 同款: 单独成行); 执行结果追加进 result; 返回动作数
// (调用方并入 cmds, 让工具循环照常继续/对玩家透明).
int ProcessAutoPlayActions(const char* reply, char* result, size_t cap) {
    if (!reply || !reply[0]) return 0;
    int count = 0;
    const char* p = reply;
    while (*p) {
        const char* nl = strchr(p, '\n');
        size_t lineLen = nl ? static_cast<size_t>(nl - p) : strlen(p);
        if (lineLen > 4 && strncmp(p, "<<A:", 4) == 0) {
            char line[160] = {0};
            size_t n = lineLen;
            if (n >= sizeof(line)) n = sizeof(line) - 1;
            memcpy(line, p, n);
            line[n] = 0;
            char* end = strstr(line, ">>");
            if (end) *end = 0;
            if (ExecuteAutoPlayAction(line + 4, result, cap)) {
                ++count;
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    return count;
}

// 更新提示词(设置页按钮, 2026-08-21): 删除运行时系统提示词与关卡描述文件,
// 再重新释放内嵌版——用于 DLL 里内嵌的提示词/关卡描述更新后刷新游戏目录的旧文件.
// (老运行时文件"已存在则不覆盖"策略会让旧内容一直生效, 此功能强制重建.)
void UpdatePromptsFiles() {
    char path[MAX_PATH];
    int deleted = 0;
    snprintf(path, sizeof(path), "%s\\system_prompt.txt", g_ContentDir);
    if (DeleteFileA(path)) ++deleted;

    // 删除 level_description 下全部文件
    char pat[MAX_PATH];
    snprintf(pat, sizeof(pat), "%s\\level_description\\*", g_ContentDir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            snprintf(path, sizeof(path), "%s\\level_description\\%s",
                     g_ContentDir, fd.cFileName);
            if (DeleteFileA(path)) ++deleted;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }

    // 重新释放内嵌版: 关卡描述立即重写(同步——玩家点按钮等结果, 删除后必须
    // 马上重建, 不走后台分帧路径); 系统提示词下次聊天时 LoadSystemPrompt
    // 发现缺失会写回, 这里也直接写一份保持即时生效
    ReleaseLevelDescriptions(true);
    char* sysBuf = static_cast<char*>(malloc(65536));   // 堆(2026-08-29: 32768 不够, autoplay 提示词 41256 字节, 截断劈开 UTF-8 = HTTP 400)
    if (sysBuf) {
        LoadSystemPrompt(sysBuf, 65536, 0);   // mode=0: 强制主版(不管当前是否 autoplay)
        free(sysBuf);
    }
    ReleaseAutoplayPrompt();   // autoplay 提示词: 强制覆盖刷新(2026-08-24)

    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText),
             "Prompts updated (%d old files removed)", deleted);
    ConsoleMsg("P2DS: prompts refreshed: %d files deleted, embedded re-released\n", deleted);
}

// 用系统默认浏览器打开 DeepSeek 开放平台(shell32 ShellExecuteA 运行时获取, 不链接 shell32.lib)
void OpenDeepSeekPlatform() {
    typedef HINSTANCE (WINAPI* FnShellExecuteA)(HWND, const char*, const char*, const char*, const char*, int);
    static FnShellExecuteA pShell = nullptr;
    if (!pShell) {
        HMODULE h = LoadLibraryA("shell32.dll");
        if (h) pShell = reinterpret_cast<FnShellExecuteA>(GetProcAddress(h, "ShellExecuteA"));
    }
    if (pShell) {
        pShell(nullptr, "open", "https://platform.deepseek.com", nullptr, nullptr, 1 /*SW_SHOWNORMAL*/);
        ConsoleMsg("P2DS: opening DeepSeek platform in browser\n");
    } else {
        ConsoleMsg("P2DS: WARNING: shell32 unavailable, cannot open browser\n");
    }
}

// 读取运行时系统提示词(autoplay 模式用 autoplay 版, 2026-08-24);
// 不存在则写入内置默认并返回. mode: -1=按 g_AutoPlay, 0=强制主版, 1=强制 autoplay 版
void LoadSystemPrompt(char* out, size_t cap, int mode) {
    // 2026-08-24 修复: autoplay 模式必须加载 autoplay 提示词——此前始终加载
    // 主提示词, autoplay 开关开启后模型仍用普通提示词, 导致模型不知道
    // "自动游玩模式"身份与协议(用户实测: 问是否自动游玩模式答"否").
    bool useAuto = (mode == 1) || (mode == -1 && g_AutoPlay);
    const char* fileName = useAuto ? "system_prompt_autoplay.txt" : "system_prompt.txt";
    const char* embedded = useAuto ? kP2dsSystemPromptAutoplay : kP2dsSystemPrompt;
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\%s", g_ContentDir, fileName);
    FILE* f = fopen(path, "rb");
    if (f) {
        size_t n = fread(out, 1, cap - 1, f);
        fclose(f);
        out[n] = 0;
        if (n >= cap - 1) {
            // 2026-08-29: 提示词超出缓冲被截断, 截断点可能劈开 UTF-8 多字节字符
            // ——非法字节随请求发回服务端 = HTTP 400(用户实测: autoplay 提示词
            // 41256 字节超 32768 缓冲, 只有 autoplay 模式 400). 回退到最后一个
            // 合法字符边界并警告(根治 = 调用方给足缓冲)
            ConsoleMsg("P2DS: WARNING: system prompt truncated at %d bytes "
                       "(buffer too small), fixed UTF-8 tail\n",
                       static_cast<int>(cap - 1));
            size_t cut = n;
            while (cut > 0 && ((unsigned char)out[cut] & 0xC0) == 0x80) --cut;
            if (cut > 0 && ((unsigned char)out[cut - 1] & 0x80) != 0) --cut;
            out[cut] = 0;
        }
        return;
    }
    // 内置默认: 由 PreBuildEvent 调用 gen_prompt.ps1 在每次编译前从
    // assets\system_prompt.txt 自动生成 P2dsPromptData.hpp 并编译进 DLL(勿手改),
    // 写回文件是为了让用户可以就地修改运行时版本
    snprintf(out, cap, "%s", embedded);
    f = fopen(path, "wb");
    if (f) {
        fwrite(embedded, 1, strlen(embedded), f);
        fclose(f);
    }
}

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
int TextWidthFont(const char* text, int tall) {
    if (!text || !text[0]) return 0;
    const int safeTall = (tall > 0) ? tall : 16;
    float used = 0.0f;
    const char* s = text;
    const char* p = text;
    while (*p) {
        const int adv = Utf8CharBytes(static_cast<unsigned char>(*p));
        if (adv <= 0) break;
        float cw = 0.0f;
        const unsigned int cp = DecodeUtf8At(p);
        if (GetKernedCharWidthFn && g_Font && g_Surface && cp != 0 && cp <= 0xFFFF) {
            const char* q = p;             // 前一字符起点(跳过后续字节)
            while (q > s && (static_cast<unsigned char>(q[-1]) & 0xC0) == 0x80) --q;
            const unsigned int prevCp = (q > s) ? DecodeUtf8At(q - 1) : 0;
            const char* n = p + adv;
            const unsigned int nextCp = (*n) ? DecodeUtf8At(n) : 0;
            float wide = 0.0f, abcA = 0.0f, abcC = 0.0f;
            GetKernedCharWidthFn(g_Surface, g_Font, (wchar_t)cp, (wchar_t)prevCp,
                                 (wchar_t)nextCp, wide, abcA, abcC);
            cw = wide;
        }
        if (cw <= 0.0f) cw = static_cast<float>(CharW(p, safeTall));
        used += cw;
        p += adv;
    }
    return static_cast<int>(used + 0.5f);
}

// 说话热键文本框当前该显示什么(三种状态, 玩家要求各自适配宽度):
//   监听中 -> "Press a key..."     已绑定 -> "MOUSE3 (hold)"     未绑定 -> "Click to bind"
void VoiceKeyBoxLabel(char* out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    if (g_VoiceKeyListening) {
        snprintf(out, cap, "%s", "Press a key...");
        return;
    }
    if (!g_VoiceKey[0]) {
        snprintf(out, cap, "%s", "Click to bind");
        return;
    }
    char upper[24];
    size_t ui = 0;
    for (; g_VoiceKey[ui] && ui + 1 < sizeof(upper); ++ui) {
        const char c = g_VoiceKey[ui];
        upper[ui] = (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
    }
    upper[ui] = 0;
    snprintf(out, cap, "%s (hold)", upper);
}

// 说话热键行几何(px = 弹窗左边): 文本框宽 = 文字宽 + 左右内边距(实时收放),
// Clear 按钮紧贴文本框右侧(玩家要求"在旁边"), 整行右侧不越过弹窗右边距 S(460).
// 监听中按钮文字换成 Cancel(当下能做的就是退出监听), 其余时候是 Clear(清空绑定).
void GetVoiceKeyRowGeometry(int px, char* label, size_t cap,
                            int& boxX0, int& boxX1, int& clrX0, int& clrX1) {
    const int tall = (GetFontTall && g_Font && g_Surface)
                     ? GetFontTall(g_Surface, g_Font) : S(24.0f);
    const int padX = S(12.0f);          // 文本框左右内边距
    const int gap  = S(8.0f);           // 文本框与 Clear 按钮之间
    const char* clrText = g_VoiceKeyListening ? "Cancel" : "Clear";

    if (label && cap) VoiceKeyBoxLabel(label, cap);

    int clrW = TextWidthFont(clrText, tall) + padX * 2;
    if (clrW < S(56.0f)) clrW = S(56.0f);     // 太窄不像按钮

    boxX0 = px + S(150.0f);
    const int rowRight = px + S(460.0f);
    const int maxBoxW = rowRight - gap - clrW - boxX0;   // 给 Clear 留的位置

    int boxW = (label && cap) ? TextWidthFont(label, tall) + padX * 2 : S(120.0f);
    // 长键名(rightarrow 之类)先试试带 " (hold)", 放不下就只留键名
    if (label && cap && boxW > maxBoxW && !g_VoiceKeyListening && g_VoiceKey[0]) {
        char only[24];
        size_t ui = 0;
        for (; label[ui] && label[ui] != ' ' && ui + 1 < sizeof(only); ++ui) only[ui] = label[ui];
        only[ui] = 0;
        snprintf(label, cap, "%s", only);
        boxW = TextWidthFont(label, tall) + padX * 2;
    }
    if (boxW < S(80.0f)) boxW = S(80.0f);
    if (maxBoxW > S(20.0f) && boxW > maxBoxW) boxW = maxBoxW;
    if (boxW < S(20.0f)) boxW = S(20.0f);

    boxX1 = boxX0 + boxW;
    clrX0 = boxX1 + gap;
    clrX1 = clrX0 + clrW;
}

// 取 src 的第 lineIdx 个折行段文本(按 textW 宽度折行, UTF-8 字符感知, 不劈开多字节)
void GetWrappedLine(const char* src, int lineIdx, int textW, int tall,
                    char* out, size_t cap) {
    const char* p = src;
    for (int i = 0; i < lineIdx; ++i) {
        float used = 0;
        while (*p) {
            float cw = CharWRealF(src, p);
            if (cw <= 0) cw = static_cast<float>(CharW(p, tall));
            int adv = Utf8CharBytes((unsigned char)*p);
            if (used + cw > textW) break;
            used += cw;
            p += adv;
        }
        if (!*p) break;   // 源文本已走完(请求的行不存在)
    }
    const char* start = p;
    float used = 0;
    while (*p) {
        float cw = CharWRealF(src, p);
        if (cw <= 0) cw = static_cast<float>(CharW(p, tall));
        int adv = Utf8CharBytes((unsigned char)*p);
        if (used + cw > textW) break;
        used += cw;
        p += adv;
    }
    size_t n = static_cast<size_t>(p - start);
    if (n >= cap) n = cap - 1;
    memcpy(out, start, n);
    out[n] = 0;
}

void AddChatLine(bool fromUser, const char* text) {
    if (g_ChatLineCount == P2DS_CHAT_MAX_LINES) {
        memmove(&g_ChatLines[0], &g_ChatLines[1],
                sizeof(ChatLine) * (P2DS_CHAT_MAX_LINES - 1));
        g_ChatLineCount = P2DS_CHAT_MAX_LINES - 1;
    }
    ChatLine& line = g_ChatLines[g_ChatLineCount++];
    line.fromUser = fromUser;
    snprintf(line.text, sizeof(line.text), "%s", text ? text : "");
    g_LastChatTick = GetTickCount64();
    g_ChatScroll = -1;           // -1 = 钉在底部(新消息自动滚到最新; 见 DrawChatOverlay)
    g_ChatManualHidden = false;  // 新消息强制显示浮层(即使之前手动隐藏)
}

// ============================================================================
// 对话输入框辅助: UTF-16 -> UTF-8 追加(中文输入法合成字符与 WM_CHAR 都走这里)
// ============================================================================
void ChatInputAppendW(const wchar_t* wstr) {
    if (!wstr) return;
    char utf8[2048] = {0};
    int n = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, utf8, sizeof(utf8) - 1, nullptr, nullptr);
    if (n <= 1) return;
    size_t add = static_cast<size_t>(n - 1);   // 去掉结尾 \0
    size_t len = strlen(g_ChatInput);
    if (len + add >= sizeof(g_ChatInput)) return;
    if (g_ChatCursor > len) g_ChatCursor = len;
    // 在光标处插入(2026-08-20: 支持在已有文字中间插入)
    memmove(g_ChatInput + g_ChatCursor + add, g_ChatInput + g_ChatCursor,
            len - g_ChatCursor + 1);
    memcpy(g_ChatInput + g_ChatCursor, utf8, add);
    g_ChatCursor += add;
}

void ChatInputAppendChar(wchar_t ch) {
    wchar_t w[2] = { ch, 0 };
    ChatInputAppendW(w);
}

// IME 内联合成(2026-08-22): 用新串替换输入框里的合成段 [g_ImeCompStart,
// g_ImeCompStart+g_ImeCompLen), 光标保持在合成串末尾.
// 合成拼音(GCS_COMPSTR)与提交结果(GCS_RESULTSTR)共用本函数——提交就是
// "把合成段替换成真实字符", 与标准输入框行为一致.
void ReplaceImeSegment(const char* utf8) {
    size_t len = strlen(g_ChatInput);
    if (g_ImeCompStart > len) g_ImeCompStart = len;
    if (g_ImeCompLen > len - g_ImeCompStart) g_ImeCompLen = len - g_ImeCompStart;
    size_t add = strlen(utf8);
    if (len - g_ImeCompLen + add + 1 > sizeof(g_ChatInput)) return;   // 溢出保护
    memmove(g_ChatInput + g_ImeCompStart + add,
            g_ChatInput + g_ImeCompStart + g_ImeCompLen,
            len - g_ImeCompStart - g_ImeCompLen + 1);
    memcpy(g_ChatInput + g_ImeCompStart, utf8, add);
    g_ImeCompLen = add;
    g_ChatCursor = g_ImeCompStart + add;
    if (g_ChatViewFrom > g_ChatCursor) g_ChatViewFrom = g_ChatCursor;
}

// 前向声明: ImePoll 定义在 IME 段(imm32 函数指针全局声明之后, 见下方注释)
void ImePoll();

// ---- 光标操作(UTF-8 字节偏移, 始终落在字符边界) ----
// 前一个字符边界 / 后一个字符边界
size_t PrevCharBound(const char* s, size_t i) {
    if (i == 0) return 0;
    --i;
    while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) --i;
    return i;
}

size_t NextCharBound(const char* s, size_t i) {
    if (!s[i]) return i;
    return i + Utf8CharBytes((unsigned char)s[i]);
}

// UTF-8 字节偏移 -> UTF-16 字符索引(原生编辑框 EM_SETSEL/EM_GETSEL 用).
// 前提: byteOff 落在字符边界(PickCaret 保证). 4 字节 UTF-8(代理对)记 2 个 UTF-16 单元.
int Utf8BytesToWideIndex(const char* s, size_t byteOff) {
    int idx = 0;
    for (size_t i = 0; i < byteOff && s[i]; ) {
        int adv = Utf8CharBytes((unsigned char)s[i]);
        idx += (adv >= 4) ? 2 : 1;
        i += adv;
    }
    return idx;
}

// 从 0 到 end 的像素宽度(引擎真实度量优先, 浮点累积, 末尾一次取整——误差 <=0.5px)
int TextWidthUpTo(const char* s, size_t end, int tall) {
    float w = 0;
    for (size_t i = 0; i < end && s[i]; ) {
        float cw = CharWRealF(s, s + i);
        w += (cw > 0) ? cw : static_cast<float>(CharW(s + i, tall));
        i += Utf8CharBytes((unsigned char)s[i]);
    }
    return static_cast<int>(w + 0.5f);
}

// 按点击的像素偏移选最近的字符边界(与光标同一度量, 点击/光标一致)
size_t PickCaret(const char* s, int relX, int tall) {
    size_t len = strlen(s);
    size_t best = 0;
    int bestD = (relX < 0) ? -relX : relX;
    float w = 0;
    for (size_t i = 0; ; ) {
        int d = static_cast<int>(w + 0.5f) - relX;
        if (d < 0) d = -d;
        if (d < bestD) { bestD = d; best = i; }
        if (i >= len) break;
        float cw = CharWRealF(s, s + i);
        w += (cw > 0) ? cw : static_cast<float>(CharW(s + i, tall));
        i += Utf8CharBytes((unsigned char)s[i]);
    }
    return best;
}

// 粘贴到对话输入框(UTF-8, 跳过换行/制表)
void ChatPasteClipboard() {
    if (!OpenClipboard(nullptr)) return;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t* wstr = static_cast<const wchar_t*>(GlobalLock(h));
        if (wstr) {
            wchar_t clean[1024];
            size_t j = 0;
            for (size_t i = 0; wstr[i] && j + 1 < 1024; ++i) {
                if (wstr[i] == L'\n' || wstr[i] == L'\r' || wstr[i] == L'\t') continue;
                clean[j++] = wstr[i];
            }
            clean[j] = 0;
            ChatInputAppendW(clean);
            GlobalUnlock(h);
        }
    } else {
        h = GetClipboardData(CF_TEXT);
        if (h) {
            const char* str = static_cast<const char*>(GlobalLock(h));
            if (str) {
                size_t cur = strlen(g_ChatInput);
                for (size_t i = 0; str[i] && cur + 1 < sizeof(g_ChatInput); ++i) {
                    if (str[i] == '\n' || str[i] == '\r' || str[i] == '\t') continue;
                    g_ChatInput[cur++] = str[i];
                }
                g_ChatInput[cur] = 0;
                GlobalUnlock(h);
            }
        }
    }
    CloseClipboard();
}

// ============================================================================
// 鼠标滚轮: 子类化游戏窗口 WndProc 读 WM_MOUSEWHEEL(只影响游戏窗口自身;
// 之前的 WH_MOUSE_LL 全局低级钩子会让游戏失焦时全局鼠标移动卡顿, 已弃用)
// ============================================================================
// ============================================================================
// IME(中文输入法): imm32 运行时获取; 输入框聚焦时启用窗口 IME 上下文,
// 合成结果经 WM_IME_COMPOSITION(GCS_RESULTSTR)/WM_IME_CHAR 收取.
// ============================================================================
#ifndef GCS_RESULTSTR
#define GCS_RESULTSTR 0x0800
#endif
#ifndef GCS_COMPSTR
#define GCS_COMPSTR   0x0008   // 实时合成串(拼音)——imm.h 未随 windows.h 引入, 必须补定义(2026-08-22 漏定义导致内联合成不工作)
#endif
#ifndef IACE_DEFAULT
#define IACE_DEFAULT   0x0010
#endif

typedef BOOL (WINAPI* FnImmAssociateContextEx)(HWND, void*, DWORD);
typedef void* (WINAPI* FnImmGetContext)(HWND);
typedef BOOL (WINAPI* FnImmReleaseContext)(HWND, void*);
typedef LONG (WINAPI* FnImmGetCompositionStringW)(void*, DWORD, void*, DWORD);

FnImmAssociateContextEx    g_ImmAssociateContextEx = nullptr;
FnImmGetContext            g_ImmGetContext = nullptr;
FnImmReleaseContext        g_ImmReleaseContext = nullptr;
FnImmGetCompositionStringW g_ImmGetCompositionStringW = nullptr;

// 通道 B v2(2026-08-23, 搜狗实测类名猜测失败): 输入法自定义 UI 的窗口类名
// 各家不同且不公开——不再按类名找, 改为**拼音形态过滤**: 枚举本进程全部窗口,
// 凡窗口文字是"纯小写字母+撇号"(拼音形态, 如 nihao / ni'hao)即视为合成窗.
// 候选窗口(汉字)与游戏窗口("Portal 2" 含大写/空格/数字)都会被形态过滤掉.
static BOOL CALLBACK ImeFindPinyinWndProc(HWND hWnd, LPARAM lParam) {
    // 只枚举本进程窗口: 跨进程 WM_GETTEXT 不可靠且可能因对方挂起而阻塞
    unsigned long pid = 0;
    GetWindowThreadProcessId(hWnd, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    char text[256] = {0};
    int n = GetWindowTextA(hWnd, text, sizeof(text) - 1);
    if (n < 2 || n > 64) return TRUE;   // 拼音长度范围
    text[n] = 0;
    for (int i = 0; text[i]; ++i) {
        char c = text[i];
        if (!((c >= 'a' && c <= 'z') || c == '\'')) return TRUE;
    }
    snprintf(reinterpret_cast<char*>(lParam), 512, "%s", text);
    return FALSE;   // 找到即停
}

// 读输入法 UI 窗口里的合成拼音(通道 B): 桥接不提供 GCS_COMPSTR 时的内联来源;
// 读不到(自定义绘制窗口不响应 WM_GETTEXT 等)返回 false, 拼音留在浮动窗口
bool ImeReadUiText(char* out, size_t cap) {
    out[0] = 0;
    char found[512] = {0};
    EnumWindows(ImeFindPinyinWndProc, reinterpret_cast<LPARAM>(found));
    if (!found[0]) return false;
    snprintf(out, cap, "%s", found);
    return true;
}

// IME 轮询同步(2026-08-23, 每帧在 PollChatInput 里跑), 双通道取合成拼音:
//   通道 A(GCS_COMPSTR 桥接): 经典 IMM 输入法; 用户实测搜狗此处永远为空
//     (compstr=0/pollstr=0)——TSF 桥接型不镜像合成串, 见通道 B;
//   通道 B(读输入法 UI 窗口文字): 枚举本进程窗口按拼音形态过滤(见
//     ImeFindPinyinWndProc)——搜狗等自定义 UI 若响应 WM_GETTEXT 即可内联;
//     自定义绘制窗口读不到时, 拼音留在输入法浮动窗口, 退格保护依然有效.
// 教训(2026-08-23, 勿再犯): 绝不在这里清 g_ImeComposing——TSF 型输入法桥接
// 永远读空, 清掉它会把"退格让位"门控彻底废掉; 合成状态只以
// WM_IME_STARTCOMPOSITION/ENDCOMPOSITION 消息为准(用户实测两者可靠到达).
// 定义必须在本段(imm32 函数指针全局之后)——放在 ReplaceImeSegment 之后会因
// g_ImmGetContext 等未声明而编译失败(2026-08-23 教训).
void ImePoll() {
    if (!g_ImmGetContext || !g_ImmGetCompositionStringW ||
        !g_ImmReleaseContext || !s_GameWindow) return;
    void* hIMC = g_ImmGetContext(s_GameWindow);
    if (!hIMC) return;
    LONG clen = g_ImmGetCompositionStringW(hIMC, GCS_COMPSTR, nullptr, 0);
    if (clen > 0) {
        // 通道 A: 桥接提供了合成串(经典 IMM 输入法)
        wchar_t buf[1024];
        LONG bytes = clen;
        if (bytes > (LONG)(sizeof(buf) - 2)) bytes = (LONG)(sizeof(buf) - 2);
        LONG got = g_ImmGetCompositionStringW(hIMC, GCS_COMPSTR, buf, bytes);
        if (got > 0) {
            buf[got / sizeof(wchar_t)] = 0;
            char utf8[2048] = {0};
            int n = WideCharToMultiByte(CP_UTF8, 0, buf, -1, utf8, sizeof(utf8) - 1,
                                        nullptr, nullptr);
            if (n > 1 && strcmp(utf8, g_ImeCompCache) != 0) {
                snprintf(g_ImeCompCache, sizeof(g_ImeCompCache), "%s", utf8);
                if (g_ImeCompLen == 0) g_ImeCompStart = g_ChatCursor;
                ReplaceImeSegment(utf8);   // 拼音实时进输入框
                g_ImeGotResult = false;    // 继续合成, 允许下一次提交
            }
            g_ImeComposing = true;   // 兜底: 消息不可靠时, 段存在即合成中
            ++g_ImeStatPollStr;
        }
    } else if (g_ImeComposing) {
        // 通道 B: 桥接没有合成串(TSF 型)——尝试读输入法 UI 窗口的拼音
        char pinyin[512] = {0};
        if (ImeReadUiText(pinyin, sizeof(pinyin))) {
            if (strcmp(pinyin, g_ImeCompCache) != 0) {
                snprintf(g_ImeCompCache, sizeof(g_ImeCompCache), "%s", pinyin);
                if (g_ImeCompLen == 0) g_ImeCompStart = g_ChatCursor;
                ReplaceImeSegment(pinyin);
                g_ImeGotResult = false;
            }
            ++g_ImeStatPollStr;
        } else if (g_ImeCompLen > 0 && (g_ImeGotResult || !g_ImeComposing)) {
            // 提交后/合成结束后的收尾: 清掉输入框里的拼音段(读窗口瞬时失败时
            // 不清, 防止拼音被提前抹掉)
            ReplaceImeSegment("");
            g_ImeCompLen = 0;
        }
    } else if (g_ImeCompLen > 0 && g_ImeGotResult) {
        // 非合成状态下的提交收尾(部分提交型输入法)
        ReplaceImeSegment("");
        g_ImeCompLen = 0;
    }
    g_ImmReleaseContext(s_GameWindow, hIMC);
}

void InitIme() {
    if (g_ImmGetContext) return;
    HMODULE h = LoadLibraryA("imm32.dll");
    if (!h) return;
    g_ImmAssociateContextEx = reinterpret_cast<FnImmAssociateContextEx>(
        GetProcAddress(h, "ImmAssociateContextEx"));
    g_ImmGetContext = reinterpret_cast<FnImmGetContext>(GetProcAddress(h, "ImmGetContext"));
    g_ImmReleaseContext = reinterpret_cast<FnImmReleaseContext>(GetProcAddress(h, "ImmReleaseContext"));
    g_ImmGetCompositionStringW = reinterpret_cast<FnImmGetCompositionStringW>(
        GetProcAddress(h, "ImmGetCompositionStringW"));
}

// ============================================================================
// 原生输入框(方案 A, 2026-08-23): Windows EDIT 控件作为聊天输入的宿主
// ============================================================================

// 编辑框子类: 回车发送(思考中忽略但内容保留)、Esc 失焦; 其余交回原窗口过程
// (IME 内联合成/退格/Delete/方向键/Home/End/Ctrl+V/光标选择全部原生)
LRESULT CALLBACK ChatEditWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
        // 点击定位光标(2026-08-23): 编辑框字体(Tahoma)与镜像 vgui 字体宽度不一致,
        // 原生命中测试会把插入点带偏(前面字母/半角符号越多越偏左). 这里用镜像
        // 同款度量(PickCaret/CharWRealF)把点击像素换算成 UTF-8 字节偏移, 再转
        // UTF-16 索引 EM_SETSEL——点哪插哪, 镜像光标位置也一致.
        int tallI = (GetFontTall && g_ChatFont) ? GetFontTall(g_Surface, g_ChatFont) : 16;
        int relX = static_cast<int>(LOWORD(lParam)) - S(6.0f);   // 镜像文本左边距 ix0+S(6)
        if (relX < 0) relX = 0;
        size_t visOff = PickCaret(g_ChatInput + g_ChatViewFrom, relX, tallI);
        size_t bytePos = g_ChatViewFrom + visOff;
        int wIdx = Utf8BytesToWideIndex(g_ChatInput, bytePos);
        SendMessageW(hWnd, EM_SETSEL, static_cast<WPARAM>(wIdx), static_cast<LPARAM>(wIdx));
        return 0;   // 不交给原生(否则会按 Tahoma 度量重新命中)
    }
    if (msg == WM_MOUSEWHEEL) {
        // 编辑框覆盖输入条区域: 滚轮转发进全局累积, 卡片滚动照常工作
        g_WheelDelta += static_cast<long>(GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    }
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_RETURN) {
            if (ChatBusy()) return 0;   // AI 思考中/识图挂起: 忽略回车(输入内容保留, 与旧行为一致)
            wchar_t wq[1024] = {0};
            GetWindowTextW(hWnd, wq, 1023);
            char q[4096] = {0};
            WideCharToMultiByte(CP_UTF8, 0, wq, -1, q, sizeof(q) - 1, nullptr, nullptr);
            if (q[0]) {
                AskDeepSeek(q);
                SetWindowTextW(hWnd, L"");
            }
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            g_ChatInputFocused = false;
            if (s_GameWindow) SetFocus(s_GameWindow);
            return 0;
        }
    }
    if (g_OriginalEditProc) {
        return CallWindowProcA(g_OriginalEditProc, hWnd, msg, wParam, lParam);
    }
    return DefWindowProcA(hWnd, msg, wParam, lParam);
}

// 创建编辑框(游戏窗口子窗口, 初始隐藏; 输入框出现时由 SyncChatEdit 显示)
void CreateChatEdit() {
    if (g_ChatEdit || !s_GameWindow) return;
    // 2026-08-23: 必须用 CreateWindowExW 创建 Unicode 编辑框——ANSI 编辑框内部按
    // 系统代码页(中文系统=GBK)存文本, EM_GETSEL 返回 GBK 字节索引; 而 SyncChatEdit
    // 按 UTF-16 索引换算, 含中文时索引超界导致镜像光标恒在末尾
    g_ChatEdit = CreateWindowExW(0, L"EDIT", L"",
                                 WS_CHILD | ES_LEFT | ES_AUTOHSCROLL,
                                 0, 0, 100, 20, s_GameWindow, nullptr,
                                 GetModuleHandle(nullptr), nullptr);
    if (!g_ChatEdit) return;
    g_ChatEditFont = CreateFontA(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH | FF_DONTCARE, "Tahoma");
    if (g_ChatEditFont) {
        SendMessageA(g_ChatEdit, WM_SETFONT,
                     reinterpret_cast<WPARAM>(g_ChatEditFont), TRUE);
    }
    SendMessageA(g_ChatEdit, EM_SETLIMITTEXT, 1023, 0);   // 长度上限(与镜像缓冲一致)
    g_OriginalEditProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrA(g_ChatEdit, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(&ChatEditWndProc)));
    ShowWindow(g_ChatEdit, SW_HIDE);
}

// 销毁编辑框(卸载/重建前)
void DestroyChatEdit() {
    if (g_ChatEdit) {
        if (g_OriginalEditProc) {
            SetWindowLongPtrA(g_ChatEdit, GWLP_WNDPROC,
                              reinterpret_cast<LONG_PTR>(g_OriginalEditProc));
        }
        DestroyWindow(g_ChatEdit);
        g_ChatEdit = nullptr;
        g_OriginalEditProc = nullptr;
    }
    if (g_ChatEditFont) { DeleteObject(g_ChatEditFont); g_ChatEditFont = nullptr; }
    if (g_ChatEditBrush) { DeleteObject(g_ChatEditBrush); g_ChatEditBrush = nullptr; }
}

// 每帧同步编辑框(在 PollChatInput 开头调用): 显隐/位置/字体高度/空状态.
// 注意: 游戏切换全屏等场景会重建游戏窗口, 子编辑框随之销毁——每次先检查
// IsWindow, 失效则重建(防悬空句柄崩溃).
void SyncChatEdit() {
    if (g_ChatEdit && !IsWindow(g_ChatEdit)) {
        DestroyChatEdit();   // 悬空句柄: 清掉后重建
        g_ChatInputFocused = false;
    }
    if (!g_ChatEdit) CreateChatEdit();
    if (!g_ChatEdit) return;

    // 显示条件: 菜单/暂停场景 + 卡片未手动隐藏 + 未彻底淡出 + 卡片矩形有效
    // (autoplay 循环中不淡出, 2026-08-24)
    bool faded = !(g_AutoPlay && g_AutoPlayLoop) &&
                 (GetTickCount64() - g_LastChatTick) >
                 (P2DS_CHAT_FADE_AFTER + P2DS_CHAT_FADE_MS);
    bool show = InMenuOrPaused() && !g_ChatManualHidden && !faded &&
                g_ChatCardX1 > g_ChatCardX0 && g_ChatCardY1 > 0;
    if (!show) {
        if (g_ChatInputFocused) {
            g_ChatInputFocused = false;
            if (s_GameWindow) SetFocus(s_GameWindow);   // 焦点还给游戏窗口
        }
        ShowWindow(g_ChatEdit, SW_HIDE);
        return;
    }

    int tallI = (GetFontTall && g_ChatFont) ? GetFontTall(g_Surface, g_ChatFont) : 16;
    int ix0 = g_ChatCardX0 + S(10.0f);
    int ix1 = g_ChatCardX1 - S(10.0f);
    if (g_Vision) ix1 -= S(64.0f);   // 看图模式: 右侧给"截图并发送"按钮让位(2026-08-23)
    int iy0 = g_ChatCardY1 + S(6.0f);
    int iy1 = iy0 + tallI + S(12.0f);
    if (ix1 <= ix0) ix1 = ix0 + 100;
    if (iy1 <= iy0) iy1 = iy0 + 20;
    MoveWindow(g_ChatEdit, ix0, iy0, ix1 - ix0, iy1 - iy0, TRUE);
    ShowWindow(g_ChatEdit, SW_SHOW);

    // 字体高度跟随 UI 缩放(变化时重建, 低频)
    static int s_LastEditTall = 0;
    if (tallI != s_LastEditTall) {
        s_LastEditTall = tallI;
        if (g_ChatEditFont) DeleteObject(g_ChatEditFont);
        g_ChatEditFont = CreateFontA(-tallI, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                     CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                     DEFAULT_PITCH | FF_DONTCARE, "Tahoma");
        if (g_ChatEditFont) {
            SendMessageA(g_ChatEdit, WM_SETFONT,
                         reinterpret_cast<WPARAM>(g_ChatEditFont), TRUE);
        }
    }
    // 镜像读取(2026-08-23): 编辑框文本与光标——插件用 vgui 自绘文本/光标
    // (编辑框自身渲染已隐藏, 见 WM_CTLCOLOREDIT), 任意全屏模式都可见;
    // 搜狗合成中的拼音也包含在编辑框文本里, 等于内联拼音一并镜像
    wchar_t wbuf[1024] = {0};
    int wlen = GetWindowTextW(g_ChatEdit, wbuf, 1023);
    DWORD sel = static_cast<DWORD>(SendMessageA(g_ChatEdit, EM_GETSEL, 0, 0));
    int caretW = static_cast<int>(LOWORD(sel));
    if (caretW < 0) caretW = 0;
    if (caretW > wlen) caretW = wlen;
    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, wbuf, wlen,
                                      g_ChatInput, sizeof(g_ChatInput) - 1,
                                      nullptr, nullptr);
    g_ChatInput[(utf8Len > 0) ? utf8Len : 0] = 0;
    g_ChatCursor = (caretW <= 0) ? 0 : static_cast<size_t>(
        WideCharToMultiByte(CP_UTF8, 0, wbuf, caretW, nullptr, 0, nullptr, nullptr));
    g_ChatEditEmpty = (wlen <= 0);
}

LRESULT CALLBACK GameWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_CTLCOLOREDIT && g_ChatEdit &&
        reinterpret_cast<HWND>(lParam) == g_ChatEdit) {
        // 编辑框作"输入宿主"——自身渲染隐藏(文字与背景同色): 文本/光标由插件
        // 每帧镜像到 vgui 自绘(SyncChatEdit 读文本+EM_GETSEL, DrawChatOverlay
        // 绘制), 任意全屏模式(含独占全屏)下都可见(2026-08-23 用户实测:
        // 子控件渲染会被游戏画面盖住, 仅击键瞬间闪现)
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetBkMode(dc, OPAQUE);
        SetBkColor(dc, RGB(10, 12, 22));
        SetTextColor(dc, RGB(10, 12, 22));
        if (!g_ChatEditBrush) g_ChatEditBrush = CreateSolidBrush(RGB(10, 12, 22));
        return reinterpret_cast<LRESULT>(g_ChatEditBrush);
    }
    if (msg == WM_MOUSEWHEEL) {
        g_WheelDelta += static_cast<long>(GET_WHEEL_DELTA_WPARAM(wParam));
    } else if (msg == WM_IME_STARTCOMPOSITION && g_ChatInputFocused) {
        // 标准内联合成: 合成从当前光标位置开始, 拼音将实时显示在输入框里
        // (返回 1 声明由应用绘制合成串, 输入法不再显示自带浮动窗口)
        ++g_ImeStatStartMsg;
        g_ImeComposing = true;
        g_ImeGotResult = false;
        size_t lenNow = strlen(g_ChatInput);
        if (g_ChatCursor > lenNow) g_ChatCursor = lenNow;
        g_ImeCompStart = g_ChatCursor;
        g_ImeCompLen = 0;
        return 1;
    } else if (msg == WM_IME_COMPOSITION && g_ChatInputFocused) {
        ++g_ImeStatCompMsg;
        if (g_ImmGetContext && g_ImmGetCompositionStringW && g_ImmReleaseContext) {
            void* hIMC = g_ImmGetContext(hWnd);
            if (hIMC) {
                // 提交串(GCS_RESULTSTR): 用户确定候选, 用真实字符替换合成段.
                // 同一次合成只提交一次——部分输入法 RESULTSTR 与 WM_IME_CHAR
                // 双通道送达, 后者会被 g_ImeGotResult 挡住防重复
                if ((lParam & GCS_RESULTSTR) && !g_ImeGotResult) {
                    LONG len = g_ImmGetCompositionStringW(hIMC, GCS_RESULTSTR, nullptr, 0);
                    if (len > 0) {
                        wchar_t buf[1024];
                        LONG bytes = len;
                        if (bytes > (LONG)(sizeof(buf) - 2)) bytes = (LONG)(sizeof(buf) - 2);
                        LONG got = g_ImmGetCompositionStringW(hIMC, GCS_RESULTSTR, buf, bytes);
                        if (got > 0) {
                            buf[got / sizeof(wchar_t)] = 0;
                            char utf8[2048] = {0};
                            int n = WideCharToMultiByte(CP_UTF8, 0, buf, -1,
                                                        utf8, sizeof(utf8) - 1,
                                                        nullptr, nullptr);
                            if (n > 1) {
                                ReplaceImeSegment(utf8);
                                g_ImeGotResult = true;
                                ++g_ImeStatResult;
                                // 部分提交型输入法会继续合成: 下一段从当前光标开始
                                g_ImeCompStart = g_ChatCursor;
                                g_ImeCompLen = 0;
                            }
                        }
                    }
                }
                // 合成串(GCS_COMPSTR): 实时拼音, 替换合成段显示在输入框内
                if (lParam & GCS_COMPSTR) {
                    LONG len = g_ImmGetCompositionStringW(hIMC, GCS_COMPSTR, nullptr, 0);
                    wchar_t buf[1024];
                    if (len <= 0) {
                        ReplaceImeSegment("");
                        g_ImeGotResult = false;   // 清空后继续合成, 允许下一次提交
                    } else {
                        LONG bytes = len;
                        if (bytes > (LONG)(sizeof(buf) - 2)) bytes = (LONG)(sizeof(buf) - 2);
                        LONG got = g_ImmGetCompositionStringW(hIMC, GCS_COMPSTR, buf, bytes);
                        if (got > 0) {
                            buf[got / sizeof(wchar_t)] = 0;
                            char utf8[2048] = {0};
                            int n = WideCharToMultiByte(CP_UTF8, 0, buf, -1,
                                                        utf8, sizeof(utf8) - 1,
                                                        nullptr, nullptr);
                            if (n > 1) {
                                ReplaceImeSegment(utf8);
                                g_ImeGotResult = false;   // 合成继续, 允许下一次提交
                                ++g_ImeStatCompStr;
                            }
                        }
                    }
                }
                g_ImmReleaseContext(hWnd, hIMC);
            }
        }
        return 1;   // 声明已处理: 合成串由我们的输入框渲染
    } else if (msg == WM_IME_CHAR && g_ChatInputFocused) {
        // 旧式输入法不走 GCS_RESULTSTR, 直接发 WM_IME_CHAR 提交字符.
        // 合成中: 作为提交处理(ReplaceImeSegment); 非合成: 普通追加.
        // 已收到 RESULTSTR 的现代输入法这里忽略(防双通道重复提交)
        if (wParam >= 32) {
            if (!g_ImeComposing) {
                ChatInputAppendChar(static_cast<wchar_t>(wParam));
            } else if (!g_ImeGotResult) {
                wchar_t wc = static_cast<wchar_t>(wParam);
                char utf8[8] = {0};
                int n = WideCharToMultiByte(CP_UTF8, 0, &wc, 1, utf8, sizeof(utf8) - 1,
                                            nullptr, nullptr);
                if (n > 0) {
                    ReplaceImeSegment(utf8);
                    g_ImeGotResult = true;
                    g_ImeCompStart = g_ChatCursor;
                    g_ImeCompLen = 0;
                    ++g_ImeStatCharMsg;
                }
            }
        }
        return 0;   // 吞掉, 不进游戏
    } else if (msg == WM_CHAR && g_ChatInputFocused) {
        // 非合成(含输入法英文模式): 照常按字符追加.
        // 合成期间: TSF 桥接型输入法不走 RESULTSTR, 提交字符经 WM_CHAR 送达——
        // 当作提交处理(与 WM_IME_CHAR 同款, gotResult 防重复)
        wchar_t ch = static_cast<wchar_t>(wParam);
        if (ch >= 32 && ch != 127) {
            if (!g_ImeComposing) {
                ChatInputAppendChar(ch);
            } else if (!g_ImeGotResult) {
                char utf8[8] = {0};
                int n = WideCharToMultiByte(CP_UTF8, 0, &ch, 1, utf8, sizeof(utf8) - 1,
                                            nullptr, nullptr);
                if (n > 0) {
                    ReplaceImeSegment(utf8);
                    g_ImeGotResult = true;
                    g_ImeCompStart = g_ChatCursor;
                    g_ImeCompLen = 0;
                    ++g_ImeStatCharMsg;
                }
            }
        }
    } else if (msg == WM_IME_ENDCOMPOSITION) {
        ++g_ImeStatEndMsg;
        // 合成结束(输入法在失焦/取消/提交后都会发): 无论焦点如何都清状态,
        // 防陈旧合成状态影响后续输入
        g_ImeComposing = false;
        g_ImeGotResult = false;
        g_ImeCompLen = 0;
    }

    // 打字期间屏蔽游戏键盘响应(主菜单回车不再误开设置, 游戏内菜单键不误触发;
    // 游戏移动输入走 GetAsyncKeyState 物理轮询, 由 Hooked_GetButtonBits 另行屏蔽)
    if (g_ChatInputFocused) {
        if (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_CHAR ||
            msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP || msg == WM_IME_CHAR) {
            return 0;
        }
    }

    if (g_OriginalWndProc) {
        return CallWindowProcA(g_OriginalWndProc, hWnd, msg, wParam, lParam);
    }
    return DefWindowProcA(hWnd, msg, wParam, lParam);
}

// ============================================================================
// 游戏输入屏蔽(SAR 同款): hook CInput::GetButtonBits(虚表索引 2), 打字期间返回 0
// (移动/开火/跳跃等按钮位全清; 仍调用原函数保持其内部累积状态复位)
// ============================================================================
int __fastcall Hooked_GetButtonBits(void* thisptr, void* /*edx*/, bool bResetState) {
    int bits = 0;
    if (g_OriginalGetButtonBits) {
        bits = g_OriginalGetButtonBits(thisptr, bResetState);
    }
    if (g_ChatInputFocused) {
        return 0;
    }
    return bits;
}

// 经 IBaseClientDLL::IN_ActivateMouse(15) 函数体定位 CInput 对象并挂 GetButtonBits 钩子
void InstallInputBlock() {
    if (g_Input) return;
    void* clientDll = GetInterface("client.dll", "VClient016");
    if (!clientDll) return;
    FnINActivateMouse inActivate = VMT<FnINActivateMouse>(clientDll, 15);
    if (!inActivate) return;
    // g_Input 全局的绝对地址内嵌在 IN_ActivateMouse 函数体偏移 +2 处; 解引用得 CInput 对象
    uintptr_t addr = reinterpret_cast<uintptr_t>(inActivate) + 2;
    uintptr_t globalAddr = *reinterpret_cast<uintptr_t*>(addr);
    if (!globalAddr) return;
    void* inputObj = *reinterpret_cast<void**>(globalAddr);
    if (!inputObj) return;

    g_Input = inputObj;
    g_InputBase = reinterpret_cast<uintptr_t**>(inputObj);
    g_InputVtable = *g_InputBase;
    int size = 0;
    while (g_InputVtable[size]) ++size;
    if (2 >= size) return;
    g_InputCopy = std::make_unique<uintptr_t[]>(size + 1);
    std::memcpy(g_InputCopy.get(), g_InputVtable - 1, sizeof(uintptr_t) * (size + 1));
    g_OriginalGetButtonBits = reinterpret_cast<FnGetButtonBits>(g_InputVtable[2]);
    g_InputCopy[2 + 1] = reinterpret_cast<uintptr_t>(&Hooked_GetButtonBits);
    *g_InputBase = g_InputCopy.get() + 1;
    // (2026-08-22 简洁控制台: 安装成功的打印已移除)
}

void UninstallInputBlock() {
    if (g_InputBase && g_InputVtable) {
        *g_InputBase = g_InputVtable;
    }
    g_Input = nullptr;
    g_InputBase = nullptr;
    g_InputVtable = nullptr;
    g_InputCopy.reset();
    g_OriginalGetButtonBits = nullptr;
}

void InstallMouseHook() {
    if (g_OriginalWndProc || !s_GameWindow) return;
    g_OriginalWndProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrA(s_GameWindow, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(&GameWndProc)));
}

void UninstallMouseHook() {
    if (g_OriginalWndProc && s_GameWindow) {
        SetWindowLongPtrA(s_GameWindow, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(g_OriginalWndProc));
        g_OriginalWndProc = nullptr;
    }
}

// ============================================================================
// 关卡要点(v0.5.0, 2026-11-14; 顶部卡片已取消)
//
// 数据来源: 构建期内嵌的 assets\level_description\*.txt(kP2dsLevelFiles, 116 条,
// 由 gen_levels.ps1 生成). 每条固定格式: 第 1 行 [章节 标题] / 目标: / 关键机制: /
// 解法: ... / 注意事项: ...
// 只取前 3 行(标题 + 目标 + 关键机制): 解法交给 AI 按现场情况讲, 抢先把流程
// 全摊开反而抹掉了"AI 会自己看图推理"的价值.
// ============================================================================
// 按地图名找内嵌的关卡描述(带不带 .txt 都认, 大小写不敏感); 找不到返回 false
bool FindLevelDescContent(const char* level, const char** outDesc) {
    *outDesc = nullptr;
    if (!level || !level[0]) return false;
    char want[128];
    snprintf(want, sizeof(want), "%s", level);
    size_t wl = strlen(want);
    if (wl > 4 && _stricmp(want + wl - 4, ".txt") == 0) want[wl - 4] = 0;
    if (!want[0]) return false;
    for (int i = 0; i < kP2dsLevelFileCount; ++i) {
        char have[128];
        snprintf(have, sizeof(have), "%s", kP2dsLevelFiles[i].name);
        size_t hl = strlen(have);
        if (hl > 4 && _stricmp(have + hl - 4, ".txt") == 0) have[hl - 4] = 0;
        if (_stricmp(have, want) == 0) {
            *outDesc = kP2dsLevelFiles[i].content;
            return true;
        }
    }
    return false;
}

// 取关卡描述的前 maxLines 行拼成一个字符串(行间 '\n'), 返回行数(0 = 没描述).
// 行内按 cap 截断, 且**不劈开 UTF-8 多字节字符**(劈开会画出方块/乱码)
int LevelDescHead(const char* level, char* out, size_t cap, int maxLines) {
    if (!out || cap < 2) return 0;
    out[0] = 0;
    const char* desc = nullptr;
    if (!FindLevelDescContent(level, &desc) || !desc) return 0;
    size_t used = 0;
    int lines = 0;
    const char* p = desc;
    while (*p && lines < maxLines) {
        const char* nl = strchr(p, '\n');
        size_t len = nl ? static_cast<size_t>(nl - p) : strlen(p);
        while (len > 0) {
            const char c = p[len - 1];
            if (c != ' ' && c != '\t' && c != '\r') break;
            --len;
        }
        if (len > 0 && used + 2 < cap) {
            size_t room = cap - used - 1;            // 留结尾 '\0'
            if (lines > 0 && room > 0) room -= 1;    // 留行间 '\n'
            size_t take = (len < room) ? len : room;
            while (take > 0 && ((static_cast<unsigned char>(p[take]) & 0xC0) == 0x80)) --take;
            if (take > 0) {
                if (lines > 0) out[used++] = '\n';
                memcpy(out + used, p, take);
                used += take;
                ++lines;
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    out[used] = 0;
    return lines;
}

// 进关时把本关要点前三行打到控制台(2026-11-14: 顶部卡片取消, 屏幕上不再画任何
// 关卡文字; 玩家要细看就翻控制台, AI 侧的要点由 L2 在首问时附带).
void LogLevelDesc(const char* level) {
    if (!level || !level[0]) return;
    // 先记账再判断有没有描述: 本函数由每帧调用的 SetGameState 触发, 若在"没有描述"
    // 这条早退路径上不记名字, strcmp 永远不相等 -> 控制台被 "no description" 刷满
    // (2026-11-14 用户实测: bgmap 这类没有关卡描述的地图约 0.1 秒一条)
    snprintf(g_LevelLogLevel, sizeof(g_LevelLogLevel), "%s", level);
    char body[768] = {0};
    const int n = LevelDescHead(level, body, sizeof(body), 3);
    if (n <= 0) {
        ConsoleMsg("P2DS: level: no description for %s\n", level);
        return;
    }
    ConsoleMsg("P2DS: level %s\n", level);
    char* q = body;
    for (int i = 0; i < n && q && *q; ++i) {
        char* nl = strchr(q, '\n');
        if (nl) *nl = 0;
        ConsoleMsg("  | %s\n", q);
        if (!nl) break;
        q = nl + 1;
    }
}

// ============================================================================
// 语音输入悬浮框(v0.5.0, 2026-11-14 用户要求"单另弄个悬浮框")
// ----------------------------------------------------------------------------
// 为什么单独做一块: 聊天浮层只在菜单/暂停显示, 而语音输入是游玩中用的 ——
// 玩家说完话必须立刻在屏幕上看到"它听成了什么", 否则只能开控制台翻日志.
// 状态机在 PollAsrBox(), 绘制在 DrawAsrBox(), 状态切换统一走 AsrBoxSet().
// 文字用 ASCII 英文标签(引擎字体对中文的链接不可靠, 见 SetupFonts 的注记),
// 识别文本本身原样显示(中文能不能画出来取决于当前字体).
// ============================================================================
void DrawAsrBox() {
    if (!g_AsrBox || g_AsrBoxState == 0) return;
    // 截图窗口期绝对不画(否则会进 AI 看到的画面); 字体/画面没准备好也不画
    if (g_HideUiForShot || !g_ChatFont || !g_Surface) return;

    const ULONGLONG now = GetTickCount64();
    if ((g_AsrBoxState == 3 || g_AsrBoxState == 4) && g_AsrBoxUntil && now >= g_AsrBoxUntil) {
        g_AsrBoxState = 0;
        return;
    }

    int tall = GetFontTall ? GetFontTall(g_Surface, g_ChatFont) : 0;
    if (tall <= 0) tall = 16;
    const int lineH  = tall + S(6.0f);
    const int pad    = S(12.0f);
    const int margin = S(24.0f);
    int boxW = S(760.0f);
    if (boxW > g_ScrW - margin * 2) boxW = g_ScrW - margin * 2;
    if (boxW < S(200.0f)) return;            // 窗口太小就不画(免得糊成一团)
    const int textW = boxW - pad * 2;

    // ---- 标题 / 副标题按状态切换 ----
    char title[256] = {0};
    char note[256]  = {0};
    int  maxBody    = 0;
    Color bar = Color{150, 190, 255, 255};   // 左侧竖条颜色(状态色)

    if (g_AsrBoxState == 1) {
        const double sec = (now > g_AsrBoxRecStart)
                         ? static_cast<double>(now - g_AsrBoxRecStart) / 1000.0 : 0.0;
        const char* dot = ((now / 300) % 2) ? "[*]" : "[ ]";
        snprintf(title, sizeof(title), "%s RECORDING  %.1fs / %ds   (release to recognize)",
                 dot, sec, g_AsrMaxSec);
        snprintf(note, sizeof(note), "Speak clearly. On release the clip is uploaded and recognized.");
        bar = Color{255, 128, 128, 255};
    } else if (g_AsrBoxState == 2) {
        const double rec = (g_AsrBoxStopTick > g_AsrBoxRecStart)
                         ? static_cast<double>(g_AsrBoxStopTick - g_AsrBoxRecStart) / 1000.0 : 0.0;
        snprintf(title, sizeof(title), "RECOGNIZING ...   (audio %.1fs)", rec);
        snprintf(note, sizeof(note), "Uploading to /v1/tools/asr, usually 1-3 seconds.");
        bar = Color{150, 190, 255, 255};
    } else if (g_AsrBoxState == 3) {
        snprintf(title, sizeof(title), "RECOGNIZED   audio %.1fs   |   %.0f ms",
                 static_cast<double>(g_AsrBoxAudioMs) / 1000.0,
                 static_cast<double>(g_AsrBoxLatencyMs));
        snprintf(note, sizeof(note), "%s", g_AsrBoxNote);
        maxBody = 4;                          // 正文最多 4 行, 更长就只显示前 4 行
        bar = Color{150, 240, 170, 255};
    } else {
        snprintf(title, sizeof(title), "VOICE INPUT FAILED");
        snprintf(note, sizeof(note), "%s", g_AsrBoxNote);
        bar = Color{255, 170, 120, 255};
    }

    // ---- 正文折行(先数出行数, 才能把整块面板贴到底部居中)----
    int usedLines = 0;
    if (maxBody > 0 && g_AsrBoxText[0]) {
        char seg[1024];
        for (int i = 0; i < maxBody; ++i) {
            GetWrappedLine(g_AsrBoxText, i, textW, tall, seg, sizeof(seg));
            if (!seg[0]) break;
            usedLines = i + 1;
        }
    }

    const int rows = 1 + usedLines + (note[0] ? 1 : 0);
    const int boxH = rows * lineH + pad * 2;
    int y1 = g_ScrH - S(150.0f);              // 抬高一点, 避开底部圆形按钮
    if (y1 - boxH < margin) y1 = boxH + margin;
    const int y0 = y1 - boxH;
    const int x0 = (g_ScrW - boxW) / 2;

    // ---- 结果/错误最后 1 秒淡出, 不突兀 ----
    int alpha = 255;
    if ((g_AsrBoxState == 3 || g_AsrBoxState == 4) && g_AsrBoxUntil) {
        const ULONGLONG remain = (g_AsrBoxUntil > now) ? (g_AsrBoxUntil - now) : 0;
        if (remain < 1000) alpha = static_cast<int>(remain * 255 / 1000);
    }
    if (alpha < 0) alpha = 0;
    if (alpha > 255) alpha = 255;
    const unsigned char a8 = static_cast<unsigned char>(alpha);

    DrawRect(x0, y0, x0 + boxW, y0 + boxH,
             Color{12, 16, 30, static_cast<unsigned char>(225 * alpha / 255)});
    DrawRect(x0, y0, x0 + S(4.0f), y0 + boxH, Color{bar.r, bar.g, bar.b, a8});
    DrawRect(x0, y0, x0 + boxW, y0 + S(2.0f), Color{77, 107, 254, a8});
    DrawRect(x0, y0 + boxH - S(2.0f), x0 + boxW, y0 + boxH, Color{77, 107, 254, a8});

    int y = y0 + pad;
    DrawTextWith(g_ChatFont, x0 + pad, y, Color{bar.r, bar.g, bar.b, a8}, title);
    y += lineH;
    for (int i = 0; i < usedLines; ++i) {
        char seg[1024];
        GetWrappedLine(g_AsrBoxText, i, textW, tall, seg, sizeof(seg));
        DrawTextWith(g_ChatFont, x0 + pad, y, Color{240, 242, 250, a8}, seg);
        y += lineH;
    }
    if (note[0]) {
        DrawTextWith(g_ChatFont, x0 + pad, y, Color{170, 180, 205, a8}, note);
    }
}

// 语音输入悬浮框的状态推进: 每帧一次, 挂在 PollChat 里(PollAsrResult 之后).
// 成功路径由 PollAsrResult 直接置状态 3; 这里只负责"录音停了 / 失败 / 消失".
void PollAsrBox() {
    if (g_AsrBoxState == 0) return;
    const ULONGLONG now = GetTickCount64();

    if (g_AsrBoxState == 1) {
        // 录音已经停了: 正常松手, 或者到了 p2ds_asr_max_sec 上限被自动收尾
        if (!p2dsasr::IsRecording()) {
            if (g_AsrBoxStopTick == 0 || g_AsrBoxStopTick < g_AsrBoxRecStart) {
                g_AsrBoxStopTick = now;
            }
            g_AsrBoxState = 2;
        }
        return;
    }

    if (g_AsrBoxState == 2) {
        if (p2dsasr::IsBusy()) {
            // 兜底: 网络卡死时最多等 45 秒(音频本身就 ≤120 秒, 上传一般 1-3 秒)
            if (g_AsrBoxStopTick && now - g_AsrBoxStopTick > 45000) {
                AsrBoxSet(4, "upload timed out");
            }
            return;
        }
        // 工作线程已结束却还没被 PollAsrResult 接管 => 这次没识别出东西(失败)
        const char* err = p2dsasr::LastError();
        AsrBoxSet(4, (err && err[0]) ? err : "no speech recognized");
        return;
    }

    // 状态 3/4: 到点自动消失
    if (g_AsrBoxUntil && now >= g_AsrBoxUntil) {
        g_AsrBoxState = 0;
    }
}

void DrawChatOverlay() {
    g_ClearBtnX0 = g_ClearBtnY0 = g_ClearBtnX1 = g_ClearBtnY1 = 0;
    g_StopBtnX0 = g_StopBtnY0 = g_StopBtnX1 = g_StopBtnY1 = 0;
    g_ShotBtnX0 = g_ShotBtnY0 = g_ShotBtnX1 = g_ShotBtnY1 = 0;
    if (g_HideUiForShot) return;   // 截图窗口期: 不画聊天卡片/输入框(2026-08-23)
    // 2026-08-24: autoplay 工作循环(g_AutoPlayLoop)中**强制常显**——忽略手动隐藏,
    // 玩家可全程观察 AI 的动作过程(需求: 进入工作状态后聊天面板一直显示)
    if (!g_ChatFont || (g_ChatManualHidden && !(g_AutoPlay && g_AutoPlayLoop))) return;

    // 先算几何(悬停判定与渐隐冻结都需要卡片/输入框矩形)
    int tall = GetFontTall ? GetFontTall(g_Surface, g_ChatFont) : 16;
    if (tall <= 0) tall = 16;
    int lineH = tall + S(8.0f);
    int pad = S(10.0f);
    int margin = S(24.0f);
    // 暂停时收窄卡片(避开暂停菜单左侧边缘), 其余状态固定宽(2026-08-29: 520->640, 暂停 480->600)
    bool pausedNow = IsPauseActive();
    int cardW = pausedNow ? S(600.0f) : S(P2DS_CHAT_WIDTH);
    if (cardW > g_ScrW - margin * 2) cardW = g_ScrW - margin * 2;
    if (cardW <= 0) return;

    int maxLines = (g_ScrH - 2 * margin) / lineH - 1;
    if (maxLines < 1) return;
    int visibleLines = maxLines;
    if (visibleLines > P2DS_CHAT_FIXED_ROWS) visibleLines = P2DS_CHAT_FIXED_ROWS;
    int cardH = visibleLines * lineH + 2 * pad;
    int x0 = margin;
    int y0 = pausedNow ? S(148.0f) : margin;   // 暂停时下移避开选项卡横幅; 148 比 170 更贴横幅(用户要求上移消缝隙)

    // 悬停判定区域: 卡片 + 输入框(输入框仅菜单场景/暂停显示)
    bool inputShown = InMenuOrPaused();
    int hovIx0 = x0 + pad, hovIx1 = x0 + cardW - pad;
    int hovIy0 = y0 + cardH + S(6.0f);
    int hovIy1 = hovIy0 + tall + S(12.0f);
    bool hoverOnCard  = InRect(g_MouseX, g_MouseY, x0, y0, x0 + cardW, y0 + cardH);
    bool hoverOnInput = inputShown &&
                        InRect(g_MouseX, g_MouseY, hovIx0, hovIy0, hovIx1, hovIy1);

    ULONGLONG now = GetTickCount64();
    // 取消输入聚焦的瞬间重置停留计时(否则计时早已超时, 一失焦就立刻消失)
    if (g_ChatWasFocused && !g_ChatInputFocused) {
        g_LastChatTick = now;
    }
    g_ChatWasFocused = g_ChatInputFocused;

    // 渐隐: 最后一条消息后 P2DS_CHAT_FADE_AFTER 开始, P2DS_CHAT_FADE_MS 内淡出;
    // 输入框聚焦(打字中)或鼠标悬停在卡片/输入框上时冻结渐隐;
    // 完全消失后悬停不复活(只有 C 按钮能再显示).
    // autoplay 循环中冻结渐隐(2026-08-24): 面板全程显示
    ULONGLONG age = (g_AutoPlay && g_AutoPlayLoop)
        ? 0
        : (g_ChatInputFocused ? 0 : (now - g_LastChatTick));
    if (age > P2DS_CHAT_FADE_AFTER + P2DS_CHAT_FADE_MS) return;
    if (hoverOnCard || hoverOnInput) {
        g_LastChatTick = now;   // 悬停冻结渐隐
        age = 0;
    }
    int alpha = 255;
    if (age > P2DS_CHAT_FADE_AFTER) {
        ULONGLONG fade = age - P2DS_CHAT_FADE_AFTER;
        if (fade >= P2DS_CHAT_FADE_MS) return;
        alpha = 255 - (int)(255 * fade / P2DS_CHAT_FADE_MS);
    }

    // 名字前缀宽度(两条目共用同一前缀宽; 引擎真实度量)
    int nameW = 0;
    {
        char nameBuf[32];
        CopyText("DeepSeek: ", nameBuf, sizeof(nameBuf));
        for (const char* p = nameBuf; *p; ) {
            float cw = CharWRealF(nameBuf, p);
            nameW += (cw > 0) ? static_cast<int>(cw + 0.5f) : CharW(p, tall);
            p += Utf8CharBytes((unsigned char)*p);
        }
    }
    int textW = cardW - 2 * pad - nameW;
    if (textW < tall * 4) return;

    bool empty = (g_ChatLineCount <= 0);

    // 把每条消息按 textW 折行, 展平成"行"列表; 滚动以行为单位(长消息也能完整翻看)
    struct FlatLine {
        int entry;   // 条目索引
        int line;    // 条目内的行号(0 起)
    };
    FlatLine flatLines[P2DS_CHAT_MAX_LINES * P2DS_CHAT_ENTRY_MAXLINES];
    int flatCount = 0;
    for (int i = 0; i < g_ChatLineCount; ++i) {
        const char* p = g_ChatLines[i].text;
        int lineIdx = 0;
        while (*p && lineIdx < P2DS_CHAT_ENTRY_MAXLINES &&
               flatCount < static_cast<int>(sizeof(flatLines) / sizeof(flatLines[0]))) {
            flatLines[flatCount].entry = i;
            flatLines[flatCount].line = lineIdx;
            ++flatCount;
            float used = 0;
            while (*p) {
                float cw = CharWRealF(g_ChatLines[i].text, p);
                if (cw <= 0) cw = static_cast<float>(CharW(p, tall));
                int adv = Utf8CharBytes((unsigned char)*p);
                if (used + cw > textW) break;
                used += cw;
                p += adv;
            }
            ++lineIdx;
        }
    }

    // 滚动窗口(行): 内容不足固定行数时卡片也保持固定高度.
    // g_ChatScroll < 0 = 钉在底部(默认, 新消息自动滚到最新); 用户滚轮后为显式值.
    int totalLines = (flatCount > visibleLines) ? flatCount : visibleLines;
    int maxScroll = totalLines - visibleLines;
    if (maxScroll < 0) maxScroll = 0;
    if (g_ChatScroll < 0) g_ChatScroll = maxScroll;   // 底部
    if (g_ChatScroll > maxScroll) g_ChatScroll = maxScroll;

    // 左上列锚定; 暂停时下移避开暂停菜单顶部选项卡横幅(横幅横贯屏幕顶部,
    // 顶部位置会叠进选项卡造成"残缺渲染", 2026-08-20 修复; 若仍有重叠调这个偏移量)
    // (x0/y0/cardH 已在函数开头计算, 这里仅更新卡片矩形)
    g_ChatCardX0 = x0;
    g_ChatCardY0 = y0;
    g_ChatCardX1 = x0 + cardW;
    g_ChatCardY1 = y0 + cardH;

    // 滚轮滚动(鼠标悬停在卡片上时): 下滚 = 新消息(底部), 上滚 = 旧消息; 每次 3 行
    // (flatLines 按旧->新排列, 窗口起点 = g_ChatScroll; 越大越新)
    if (!empty && g_WheelDelta != 0) {
        bool overCard = InRect(g_MouseX, g_MouseY, x0, y0, x0 + cardW, y0 + cardH);
        if (overCard) {
            g_ChatScroll += (g_WheelDelta < 0) ? 3 : -3;
            if (g_ChatScroll < 0) g_ChatScroll = 0;
            if (g_ChatScroll > maxScroll) g_ChatScroll = maxScroll;
        }
    }
    g_WheelDelta = 0;

    // 卡片底 + 边框(DeepSeek 蓝)
    DrawRect(x0, y0, x0 + cardW, y0 + cardH,
             Color{16, 20, 36, (unsigned char)(230 * alpha / 255)});
    DrawRect(x0, y0, x0 + cardW, y0 + S(2.0f), Color{77, 107, 254, (unsigned char)alpha});
    DrawRect(x0, y0, x0 + S(2.0f), y0 + cardH, Color{77, 107, 254, (unsigned char)alpha});
    DrawRect(x0 + cardW - S(2.0f), y0, x0 + cardW, y0 + cardH,
             Color{77, 107, 254, (unsigned char)alpha});
    DrawRect(x0, y0 + cardH - S(2.0f), x0 + cardW, y0 + cardH,
             Color{77, 107, 254, (unsigned char)alpha});

    // 滚动条(内容多于卡片时): 右侧 4px 轨道 + 滑块
    if (!empty && flatCount > visibleLines) {
        int trackH = cardH - 2 * pad;
        int thumbH = trackH * visibleLines / flatCount;
        if (thumbH < S(12.0f)) thumbH = S(12.0f);
        int range = flatCount - visibleLines;
        if (range < 1) range = 1;
        int thumbY = y0 + pad + (trackH - thumbH) * g_ChatScroll / range;
        DrawRect(x0 + cardW - S(6.0f), y0 + pad, x0 + cardW - S(2.0f), y0 + pad + trackH,
                 Color{40, 46, 80, (unsigned char)(200 * alpha / 255)});
        DrawRect(x0 + cardW - S(6.0f), thumbY, x0 + cardW - S(2.0f), thumbY + thumbH,
                 Color{77, 107, 254, (unsigned char)alpha});
    }

    int y = y0 + pad;
    if (empty) {
        DrawTextWith(g_ChatFont, x0 + pad, y, {150, 155, 175, (unsigned char)alpha},
                     "No messages yet - type below to start");
    }
    for (int L = 0; L < visibleLines; ++L) {
        int idx = g_ChatScroll + L;
        if (idx >= flatCount) break;
        if (flatLines[idx].entry < 0 || flatLines[idx].entry >= g_ChatLineCount) break;   // 防御(2026-08-24 C6385)
        const ChatLine& line = g_ChatLines[flatLines[idx].entry];
        Color nameCol = line.fromUser
            ? Color{160, 165, 185, (unsigned char)alpha}
            : Color{77, 107, 254, (unsigned char)alpha};   // DeepSeek 深蓝
        Color textCol = Color{235, 238, 248, (unsigned char)alpha};

        // 名字前缀只画在每条消息的第一行; 续行缩进 nameW 对齐
        if (flatLines[idx].line == 0) {
            char nameBuf[32];
            CopyText(line.fromUser ? "You: " : "DeepSeek: ", nameBuf, sizeof(nameBuf));
            DrawTextWith(g_ChatFont, x0 + pad, y, nameCol, nameBuf);
        }
        char seg[P2DS_CHAT_LINE_LEN];
        GetWrappedLine(line.text, flatLines[idx].line, textW, tall, seg, sizeof(seg));
        DrawTextWith(g_ChatFont, x0 + pad + nameW, y, textCol, seg);
        y += lineH;
    }

    // ---- 清空上下文按钮(卡片右上角; 仅主菜单/暂停可点击, 见 PollChatInput) ----
    // 2026-08-23: 按钮画在聊天文本之后(否则长文本会把它盖住), 并略微上移(y0+4 -> y0+2)
    {
        const int cbX0 = x0 + cardW - S(64.0f), cbX1 = x0 + cardW - S(6.0f);
        const int cbY0 = y0 + S(2.0f), cbY1 = y0 + S(22.0f);
        g_ClearBtnX0 = cbX0;
        g_ClearBtnY0 = cbY0;
        g_ClearBtnX1 = cbX1;
        g_ClearBtnY1 = cbY1;
        bool hover = InRect(g_MouseX, g_MouseY, cbX0, cbY0, cbX1, cbY1);
        DrawRect(cbX0, cbY0, cbX1, cbY1,
                 hover ? Color{196, 62, 62, (unsigned char)alpha}
                       : Color{50, 56, 88, (unsigned char)(220 * alpha / 255)});
        DrawTextWith(g_ChatFont, cbX0 + S(12.0f), cbY0 + S(3.0f),
                     {255, 255, 255, (unsigned char)alpha}, "Clear");
    }

    // ---- Stop 按钮(卡片右上角, Clear 左侧; 2026-08-24 用户要求) ----
    // 模型工作中(思考/识图挂起/Snap 延迟发送 = ChatBusy)显示**红色**可点击,
    // 按下立即停止(同 Clear 的硬停, 但不清空历史/浮层/输入框);
    // 空闲显示**灰色**禁用(点击只提示, 不做任何事).
    {
        const int sbX0 = x0 + cardW - S(126.0f), sbX1 = x0 + cardW - S(70.0f);
        const int sbY0 = y0 + S(2.0f), sbY1 = y0 + S(22.0f);
        g_StopBtnX0 = sbX0;
        g_StopBtnY0 = sbY0;
        g_StopBtnX1 = sbX1;
        g_StopBtnY1 = sbY1;
        bool busy = ChatBusy();
        bool hover = InRect(g_MouseX, g_MouseY, sbX0, sbY0, sbX1, sbY1);
        if (busy) {
            // 输出中: 红色(悬停更亮), 白字
            DrawRect(sbX0, sbY0, sbX1, sbY1,
                     hover ? Color{222, 74, 74, (unsigned char)alpha}
                           : Color{196, 58, 58, (unsigned char)alpha});
            DrawTextWith(g_ChatFont, sbX0 + S(10.0f), sbY0 + S(3.0f),
                         {255, 255, 255, (unsigned char)alpha}, "Stop");
        } else {
            // 空闲: 灰色禁用
            DrawRect(sbX0, sbY0, sbX1, sbY1,
                     Color{44, 50, 74, (unsigned char)(200 * alpha / 255)});
            DrawTextWith(g_ChatFont, sbX0 + S(10.0f), sbY0 + S(3.0f),
                         {148, 153, 173, (unsigned char)alpha}, "Stop");
        }
    }

    // ---- 对话输入框(卡片正下方); 游玩中不显示(WASD 被游戏占用, 输入框会误吃按键) ----
    if (!InMenuOrPaused()) return;
    {
        bool thinking = ChatBusy();   // AI 思考中/识图挂起: 输入框禁用 + 提示(2026-08-21/23)
        int ix0 = x0 + pad;
        int ix1 = x0 + cardW - pad;
        if (g_Vision) ix1 -= S(64.0f);   // 看图模式: 右侧给"截图并发送"按钮让位(2026-08-23)
        int iy0 = y0 + cardH + S(6.0f);
        int iy1 = iy0 + tall + S(12.0f);
        Color border = thinking
            ? Color{232, 152, 60, (unsigned char)alpha}          // 思考中: 橙色边框
            : (g_ChatInputFocused
                ? Color{77, 107, 254, (unsigned char)alpha}
                : Color{70, 76, 110, (unsigned char)(200 * alpha / 255)});
        DrawRect(ix0, iy0, ix1, iy1, Color{10, 12, 22, (unsigned char)(230 * alpha / 255)});
        DrawRect(ix0, iy0, ix1, iy0 + S(2.0f), border);
        DrawRect(ix0, iy1 - S(2.0f), ix1, iy1, border);
        DrawRect(ix0, iy0, ix0 + S(2.0f), iy1, border);
        DrawRect(ix1 - S(2.0f), iy0, ix1, iy1, border);

        // 文本与光标: 插件镜像自绘(编辑框只是输入宿主, 自身渲染已隐藏——
        // 子控件渲染会被游戏画面盖住, 2026-08-23 用户实测). SyncChatEdit 每帧
        // 把编辑框文本/光标读进 g_ChatInput/g_ChatCursor, 这里与旧版同样的
        // 超宽左滑 + 截断逻辑渲染; 搜狗合成中的拼音也在编辑框文本里, 一并内联显示.
        int maxW = (ix1 - ix0) - S(24.0f);
        if (g_ChatInputFocused) {
            size_t lenNow = strlen(g_ChatInput);
            if (g_ChatCursor > lenNow) g_ChatCursor = lenNow;
            if (g_ChatViewFrom > g_ChatCursor) g_ChatViewFrom = g_ChatCursor;
            while (g_ChatViewFrom < g_ChatCursor &&
                   TextWidthUpTo(g_ChatInput + g_ChatViewFrom,
                                 g_ChatCursor - g_ChatViewFrom, tall) > maxW) {
                g_ChatViewFrom = NextCharBound(g_ChatInput, g_ChatViewFrom);
            }
        } else {
            g_ChatViewFrom = 0;
        }
        if (!g_ChatEditEmpty) {
            char disp[600];
            snprintf(disp, sizeof(disp), "%s", g_ChatInput + g_ChatViewFrom);
            float usedW = 0;
            size_t keep = 0;
            for (const char* p = disp; *p; ) {
                float cw = CharWRealF(disp, p);
                if (cw <= 0) cw = static_cast<float>(CharW(p, tall));
                int adv = Utf8CharBytes((unsigned char)*p);
                if (usedW + cw > maxW) break;
                usedW += cw;
                keep += adv;
                p += adv;
            }
            disp[keep] = 0;
            DrawTextWith(g_ChatFont, ix0 + S(6.0f), iy0 + S(5.0f),
                         thinking ? Color{120, 125, 145, (unsigned char)alpha}
                                  : Color{235, 238, 248, (unsigned char)alpha},
                         disp);
        } else {
            // 空输入: 占位提示(思考中显示禁用提示)
            const char* placeholder = thinking
                ? "AI thinking... (input disabled, wait a moment)"
                : "Type here (Enter send, Ctrl+V paste)";
            DrawTextWith(g_ChatFont, ix0 + S(6.0f), iy0 + S(5.0f),
                         Color{140, 145, 165, (unsigned char)alpha}, placeholder);
        }
        // 光标(聚焦且非思考中时闪烁): 位置 = 光标字节偏移 - 视窗起点的像素宽
        if (g_ChatInputFocused && !thinking && ((GetTickCount64() / 500) & 1)) {
            int cxW = TextWidthUpTo(g_ChatInput + g_ChatViewFrom,
                                    g_ChatCursor - g_ChatViewFrom, tall);
            int tx = ix0 + S(6.0f) + cxW;
            DrawRect(tx, iy0 + S(6.0f), tx + S(2.0f), iy1 - S(6.0f),
                     Color{235, 238, 248, (unsigned char)alpha});
        }

        // ---- "截图并发送"按钮(仅看图模式, 2026-08-23): 自动时间戳截图 ->
        // 系统提示词自动发送, AI 下一轮 <<SEE:>> 读取; 思考中/截图在途显示灰色禁用 ----
        if (g_Vision) {
            int sbX0 = ix1 + S(6.0f), sbX1 = x0 + cardW - pad;
            int sbY0 = iy0, sbY1 = iy1;
            g_ShotBtnX0 = sbX0;
            g_ShotBtnY0 = sbY0;
            g_ShotBtnX1 = sbX1;
            g_ShotBtnY1 = sbY1;
            bool sbHover = InRect(g_MouseX, g_MouseY, sbX0, sbY0, sbX1, sbY1);
            bool sbBusy = thinking || g_ScreenshotPending;
            Color sbBd = sbBusy ? Color{70, 76, 110, (unsigned char)(200 * alpha / 255)}
                                : (sbHover ? Color{123, 148, 255, 255}
                                           : Color{77, 107, 254, 255});
            DrawRect(sbX0, sbY0, sbX1, sbY1,
                     Color{10, 12, 22, (unsigned char)(230 * alpha / 255)});
            DrawRect(sbX0, sbY0, sbX1, sbY0 + S(2.0f), sbBd);
            DrawRect(sbX0, sbY1 - S(2.0f), sbX1, sbY1, sbBd);
            DrawRect(sbX0, sbY0, sbX0 + S(2.0f), sbY1, sbBd);
            DrawRect(sbX1 - S(2.0f), sbY0, sbX1, sbY1, sbBd);
            DrawTextWith(g_ChatFont, sbX0 + S(14.0f), sbY0 + S(5.0f),
                         {235, 238, 248, (unsigned char)alpha}, "Snap");
        }
    }
}

// ============================================================================
// 对话输入框交互(每帧运行): 点击聚焦原生编辑框 + 编辑框显隐/位置同步.
// 字符输入/IME 合成/退格/光标全部由原生 EDIT 控件处理(见 ChatEditWndProc),
// 插件不再轮询键盘——搜狗等 TSF 输入法在标准控件上内联合成, 天然正确.
// ============================================================================
void PollChatInput() {
    // 对话回复轮询: 主菜单里 GameFrame 不会跑, 必须在绘制路径里也轮询
    // (2026-08-20 用户反馈: 主菜单提问后收不到回复); 与 GameFrame 双路轮询幂等安全
    PollChat();

    // 编辑框显隐/位置/字体同步(含游戏窗口重建后的重建)
    SyncChatEdit();

    bool lbtn = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;

    // 游玩中: 无按钮、无输入框(WASD 被游戏占用, 输入框会误吃按键); 多人大厅按菜单场景保留
    if (!InMenuOrPaused()) {
        g_ChatInputFocused = false;
        s_ChatWasLBtn = lbtn;
        return;
    }

    // C 聊天开关按钮点击(主菜单/暂停)
    if (lbtn && !s_ChatWasLBtn) {
        const int chatR = S(16.0f);
        int ccx = g_ScrW - S(28.0f) - S(22.0f) - S(34.0f) - chatR;
        int ccy = g_ScrH - S(28.0f) - S(22.0f);
        int dx = g_MouseX - ccx;
        int dy = g_MouseY - ccy;
        if (dx * dx + dy * dy <= (chatR + S(4.0f)) * (chatR + S(4.0f))) {
            ToggleChatVisible();
        }
    }
    // Stop 按钮(2026-08-24, Clear 左侧): 工作中红色可点, 空闲灰色禁用
    if (lbtn && !s_ChatWasLBtn) {
        if (g_StopBtnX1 > g_StopBtnX0 &&
            InRect(g_MouseX, g_MouseY, g_StopBtnX0, g_StopBtnY0,
                   g_StopBtnX1, g_StopBtnY1)) {
            if (ChatBusy()) {
                // 2026-08-24: autoplay 循环中玩家手动 Stop = 结束自动游玩
                // (恢复模型/普通历史/解锁输入); 普通模式只停止当前输出
                if (g_AutoPlay) {
                    StopAutoPlay();
                } else {
                    StopChatNow();
                }
            } else if (p2dsvoice::IsBusy()) {
                // 2026-11-14: 模型已经说完, 只是朗读还在念 —— Stop 也必须能把它掐掉
                // (以前这里直接报 nothing to stop, 玩家得等它念完)
                p2dsvoice::Stop();
                ConsoleMsg("P2DS: stopped speaking\n");
            } else {
                ConsoleMsg("P2DS: nothing to stop (model is idle)\n");
            }
        } else if (g_ClearBtnX1 > g_ClearBtnX0 &&
                   InRect(g_MouseX, g_MouseY, g_ClearBtnX0, g_ClearBtnY0,
                          g_ClearBtnX1, g_ClearBtnY1)) {
            ClearChatContext();
        } else if (g_Vision && g_ShotBtnX1 > g_ShotBtnX0 &&
                   InRect(g_MouseX, g_MouseY, g_ShotBtnX0, g_ShotBtnY0,
                          g_ShotBtnX1, g_ShotBtnY1)) {
            SnapSendScreenshot();   // 看图模式: 截图并自动发送(2026-08-23)
        }
    }
    if (lbtn && !s_ChatWasLBtn) {
        // 点击聚焦判定: 点中输入框矩形 -> 聚焦原生编辑框; 点别处 -> 失焦
        int tallI = (GetFontTall && g_ChatFont) ? GetFontTall(g_Surface, g_ChatFont) : 16;
        int ix0 = g_ChatCardX0 + S(10.0f);
        int ix1 = g_ChatCardX1 - S(10.0f);
        int iy0 = g_ChatCardY1 + S(6.0f);
        int iy1 = iy0 + tallI + S(12.0f);
        bool cardVisible = (g_ChatCardX1 > g_ChatCardX0);
        bool clickedInput = cardVisible &&
                            InRect(g_MouseX, g_MouseY, ix0, iy0, ix1, iy1);
        if (clickedInput && g_ChatEdit) {
            g_FocusField = 0;   // 互斥: 别和设置页密钥框抢输入
            // 启用游戏窗口 IME 上下文(游戏可能禁用了 IME, 中文输入法需要)
            InitIme();
            if (g_ImmAssociateContextEx && s_GameWindow) {
                g_ImmAssociateContextEx(s_GameWindow, nullptr, IACE_DEFAULT);
            }
            SetFocus(g_ChatEdit);   // 焦点给编辑框: IME 合成/字符输入全部原生
            g_ChatInputFocused = true;
        } else if (g_ChatInputFocused) {
            // 点到输入框外: 失焦, 焦点还给游戏窗口
            g_ChatInputFocused = false;
            if (s_GameWindow) SetFocus(s_GameWindow);
        }
    }
    s_ChatWasLBtn = lbtn;
}

// 聊天开关按钮: 圆形按钮左侧(留足间距, 避免与圆形按钮命中区重叠导致双触发)
void DrawChatButton() {
    const int r = S(16.0f);
    const int margin = S(28.0f);
    const int gap = S(34.0f);
    int cx = g_ScrW - margin - S(22.0f) - gap - r;
    int cy = g_ScrH - margin - S(22.0f);
    bool hover = false;
    {
        int dx = g_MouseX - cx;
        int dy = g_MouseY - cy;
        hover = (dx * dx + dy * dy) <= (r + S(4.0f)) * (r + S(4.0f));
    }
    bool shown = !g_ChatManualHidden;   // 空历史状态下也能显示
    DrawFilledCircle(cx, cy, r,
                     hover ? Color{123, 148, 255, 255}
                           : (shown ? Color{77, 107, 254, 255} : Color{50, 56, 88, 255}));
    DrawColoredCircle(g_Surface, cx, cy, static_cast<float>(r),
                      255, 255, 255, shown ? 255 : 120);
    DrawText(cx - S(7.0f), cy - S(10.0f), {255, 255, 255, 255}, "C");
}

// 聊天按钮点击: 隐藏/渐隐中 -> 显示; 正常显示 -> 直接隐藏
void ToggleChatVisible() {
    if (g_AutoPlay && g_AutoPlayLoop) {
        // 2026-08-24: autoplay 工作循环中强制显示——C 按钮不可隐藏面板
        g_ChatManualHidden = false;
        g_LastChatTick = GetTickCount64();
        return;
    }
    ULONGLONG now = GetTickCount64();
    ULONGLONG age = now - g_LastChatTick;
    // 注意: 空历史时卡片也显示(空状态提示), 不能用 "行数<=0" 判断"已消失",
    // 否则空历史下永远走"显示"分支, C 按钮无法关闭卡片(2026-08-20 修复).
    bool fadedOut = (age > P2DS_CHAT_FADE_AFTER + P2DS_CHAT_FADE_MS);
    if (g_ChatManualHidden || fadedOut) {
        g_ChatManualHidden = false;
        g_LastChatTick = now;   // 空历史也重置停留计时, 否则立即被渐隐判定为消失
    } else {
        g_ChatManualHidden = true;
        g_ChatInputFocused = false;
    }
}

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
void SayChat(const char* text) {
    SpeakReply(text);   // 语音朗读(开关默认关, 关着直接返回)
    if (P2DS_USE_GAME_CHAT) {
        SayChatViaGame(text);
        return;
    }
    AddChatLine(false, text);
}

// 向 DeepSeek 提问(浮层输入框调用): 提问进浮层 + 后台请求.
// 发送顺序: 系统提示词 -> 历史轮次(每轮 = [元数据]用户发言 + 回复) -> 当前轮次(元数据 + 发言).
// 历史轮次内容在写入后永不改写(缓存友好); 当前轮次元数据在此刻冻结.
void AskDeepSeek(const char* user) {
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
    // 关卡要点(v0.5.0, L2): 本关**第一次**提问时把描述前 3 行附在提问尾部.
    // 为什么: 想知道这关怎么过, AI 得先 <<RL:地图名.txt>> 读文件, 那是整整一轮
    // 往返(首字延迟 + 一份输入 token); 附上就省了. 同一关只附一次, 之后模型已
    // 在历史里见过这段, 再附纯属重复计费.
    char  briefBuf[1024] = {0};
    const char* brief = nullptr;
    if (g_LevelBrief && g_InLevel && g_CurLevelName[0] &&
        strcmp(g_LevelBriefLevel, g_CurLevelName) != 0) {
        char body[768] = {0};
        if (LevelDescHead(g_CurLevelName, body, sizeof(body), 3) > 0) {
            snprintf(briefBuf, sizeof(briefBuf),
                     "\n\n[关卡要点 %s] (本关第一次提问自动附带, 不必再读关卡文件)\n%s",
                     g_CurLevelName, body);
            brief = briefBuf;
            ConsoleMsg("P2DS: levelbrief: attached %s description\n", g_CurLevelName);
        } else {
            ConsoleMsg("P2DS: levelbrief: no description for %s\n", g_CurLevelName);
        }
        // 有没有描述都记下来: 没描述的关每问都去查一遍纯属浪费
        snprintf(g_LevelBriefLevel, sizeof(g_LevelBriefLevel), "%s", g_CurLevelName);
    }
    // 提问正文(发言 + 可选关卡要点)一次拼好: 发出去的消息必须与存进历史的**逐字节
    // 一致**, 否则下一轮的前缀缓存全部落空
    const size_t userFullNeed = strlen(user) + (brief ? strlen(brief) : 0) + 1;
    char* userFull = static_cast<char*>(malloc(userFullNeed));
    if (!userFull) {
        ConsoleMsg("P2DS: out of memory for question text\n");
        return;
    }
    snprintf(userFull, userFullNeed, "%s%s", user, brief ? brief : "");
    // (2026-08-29: g_DevMode 已改为 p2ds_devmode 开关控制, 不再自动检测玩家名)

    char* sys = static_cast<char*>(malloc(65536));   // 堆: 提示词缓冲(2026-08-29: 32768 不够, autoplay 提示词 41256 字节; 截断会劈开 UTF-8 导致 HTTP 400)
    if (!sys) {
        ConsoleMsg("P2DS: out of memory for system prompt\n");
        return;
    }
    LoadSystemPrompt(sys, 65536);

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
    msgs[m].text = w;
    size_t sysLen = strlen(sys);
    memcpy(w, sys, sysLen + 1);
    w += sysLen + 1;
    ++m;
    for (int i = 0; i < history; ++i) {
        const p2dshist::Turn* t = p2dshist::GetTurn(i);
        msgs[m].role = "user";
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
        msgs[m].text = w;
        size_t alen = strlen(t->assistant);
        memcpy(w, t->assistant, alen + 1);
        w += alen + 1;
        ++m;
    }
    msgs[m].role = "user";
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
                                   msgs, m)) {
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
    ConsoleMsg("P2DS: asking DeepSeek (%s, %d history turns, level=%s)...\n",
               g_Model, history, metaLevel);
    // 2026-08-29: 每次发送的 user 消息内容上控制台(排查用——用户要求"每一次
    // 对话以及指令都发到控制台"; 换行压缩, 超长截断到 2KB, 防刷屏)
    {
        char oneLine[2048];
        size_t ul = strlen(user);
        size_t take = (ul < sizeof(oneLine) - 1) ? ul : sizeof(oneLine) - 1;
        memcpy(oneLine, user, take);
        oneLine[take] = 0;
        for (char* p = oneLine; *p; ++p) {
            if (*p == '\n' || *p == '\r') *p = ' ';
        }
        ConsoleMsg("P2DS: >> user: %s%s\n", oneLine, take < ul ? " ..." : "");
    }
    free(sys);
}

// (2026-08-22: p2ds_say_test 调试命令已移除——提问统一走浮层输入框, 简洁控制台)

// 清空上下文: 浮层 + 内存轮次 + 开新会话文件(旧会话文件保留为存档).
// UI 的 Clear 按钮与 p2ds_chat_clear 命令共用此入口.
// 2026-08-22 用户要求: Clear 必须"强迫停止"——按下后 AI 不得再输出任何内容:
//   1) 丢弃未决轮次(不落盘);
//   2) 硬停止进行中的网络请求(关闭 WinHTTP 请求句柄, 工作线程立即结束);
//   3) 复位聊天状态机——轮询门控直接忽略迟到的回复;
//   4) 迟到的网络终态由 PollChat 的空闲分支静默排空(否则状态机卡在终态,
//      下次 StartChatRequest 会误报"已有请求在跑").
void ClearChatContext() {
    // 2026-08-29+: autoplay 中 Clear = 同时结束自动游玩(解锁输入)——用户实测
    // "自动游玩中按 Clear 后聊天框仍锁定": ClearChatContext 只清对话, 不碰
    // g_AutoPlay/g_AutoPlayLoop, 而 ChatBusy 含 g_AutoPlayLoop, 输入框继续禁用.
    // 与 Stop 语义对齐: Clear = 退出 autoplay(恢复模型/普通历史) + 清空上下文.
    // (StopAutoPlay 内部已硬停请求并重载普通历史, 下面的 Clear 再清空一次,
    // 最终状态 = 普通模式 + 空历史 + 输入解锁, 与玩家预期一致)
    if (g_AutoPlay) {
        StopAutoPlay();
    }
    p2dshist::Clear();
    p2dshist::CancelPending();
    p2dsnet::CancelChatRequest();
    p2dsnet::CancelVisionRequest();   // 识图(<<SEE:>>)也一并硬停(2026-08-23)
    p2dsnet::CancelFetchRequest();    // 网页抓取(<<FETCH:>>)挂起一并硬停(v0.5.0)
    p2dsvoice::Stop();                // 语音朗读一并停(v0.4.0)
    g_ChatState = 0;
    g_WaitingVision = false;
    g_WaitingSeeName[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
    g_WaitingFetch = false;
    g_WaitingFetchUrl[0] = 0;
    g_SnapPendingSend = false;   // Snap 延迟发送一并取消(2026-08-23)
    g_HideUiForShot = false;
    g_InToolLoop = false;
    g_ChatLineCount = 0;
    g_ChatScroll = 0;
    g_ChatInput[0] = 0;
    g_ChatCursor = 0;
    g_ChatViewFrom = 0;
    if (g_ChatEdit && IsWindow(g_ChatEdit)) {
        SetWindowTextA(g_ChatEdit, "");   // 原生输入框同步清空(2026-08-23)
    }
    g_ChatInputFocused = false;
    g_ChatWasFocused = false;
    g_ImeComposing = false;   // 清空上下文时同步复位 IME 合成状态(防陈旧段)
    g_ImeGotResult = false;
    g_ImeCompStart = 0;
    g_ImeCompLen = 0;
    g_ImeCompCache[0] = 0;
    g_ToolRoundsLeft = P2DS_AGENT_MAX_ROUNDS;
    g_InToolLoop = false;
    g_ChatManualHidden = false;      // 让空状态卡片立即可见, 作为清空反馈
    g_LastChatTick = GetTickCount64();
    ConsoleMsg("P2DS: conversation context cleared (old session archived)\n");
}

// 立即停止模型输出(2026-08-24, Stop 按钮/用户要求):
// 与 ClearChatContext 的"硬停"部分完全一致(关闭 WinHTTP 请求句柄 -> 工作线程
// 快速失败 -> 忽略迟到回复), 但**不清空**历史轮次/浮层/输入框——区别:
//   Clear = 停止 + 清空上下文;  Stop = 只停止, 保留对话继续聊.
// 工具循环/识图挂起/Snap 延迟发送一并打断; 浮层加一行 [stopped] 作为反馈
// (不写入历史: 只有 CompleteTurn 才落盘).
void StopChatNow() {
    p2dsnet::CancelChatRequest();     // 关闭对话请求句柄, 阻塞中的 WinHTTP 立即失败
    p2dsnet::CancelVisionRequest();   // 识图(<<SEE:>>)挂起一并硬停
    p2dsnet::CancelFetchRequest();    // 网页抓取(<<FETCH:>>)挂起一并硬停(v0.5.0)
    p2dsvoice::Stop();                // 语音朗读一并停(v0.4.0: Stop = 立刻闭嘴)
    p2dshist::CancelPending();        // 未决轮次不落盘
    g_ChatState = 0;                  // 轮询门控忽略迟到回复
    g_WaitingVision = false;
    g_WaitingSeeName[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
    g_WaitingFetch = false;
    g_WaitingFetchUrl[0] = 0;
    g_SnapPendingSend = false;        // Snap 延迟发送取消
    g_HideUiForShot = false;          // 截图窗口期标志复位(恢复自绘 UI)
    g_InToolLoop = false;             // 打断工具循环(不再继续追问模型)
    g_ToolRoundsLeft = P2DS_AGENT_MAX_ROUNDS;
    g_LastChatTick = GetTickCount64();  // 重置渐隐计时(刚操作过卡片)
    AddChatLine(false, "[stopped by user]");
    ConsoleMsg("P2DS: output stopped by user\n");
}

// 开启自动游玩(2026-08-24, OnAutoPlayChanged 调用): 硬停当前输出 -> 记住原模型并
// 强制 Flash(不写 cfg, 退出时恢复) -> 清空历史 -> 切独立 conv_autoplay_* 会话 ->
// 清浮层 -> 等玩家发送第一句话(AskDeepSeek 里 g_AutoPlayLoop=true 后输入锁定).
void StartAutoPlay() {
    StopChatNow();
    g_NoAskAfterStop = false;   // 2026-08-24+: 新会话开始, 清掉停止标志残留
    snprintf(g_AutoPlayPrevModel, sizeof(g_AutoPlayPrevModel), "%s", g_Model);
    snprintf(g_Model, sizeof(g_Model), "%s", P2DS_MODEL_FLASH);   // 强制 Flash(它自带看图)
    g_Vision = true;                                              // 自动游玩必须能看屏幕
    g_AutoPlayLoop = false;              // 等玩家首句(发后锁定)
    p2dshist::Clear();                   // 开启后自动清空记录(内存)
    // (2026-08-29: 不再删除磁盘上的旧 conv_autoplay_* 会话文件——用户要求
    // "每次 autoplay 历史不被读取, 但也要保存下来": 删除 = 历史直接丢失;
    // 现在由 p2dshist::Init 的 forceNew=true 跳过加载, 旧文件保留为存档)
    p2dshist::Init(g_ConvDir, false, true, true);   // 独立 conv_autoplay_* 会话(全新, 不读旧档)
    g_ChatLineCount = 0;                 // 清浮层(与 Clear 一致)
    g_ChatScroll = 0;
    g_ChatManualHidden = false;          // 显示空卡片提示玩家输入
    g_LastChatTick = GetTickCount64();
    ConsoleMsg("P2DS: autoplay ON (Flash locked, independent history, "
               "send first message)\n");
}

// 结束自动游玩(2026-08-24): 硬停输出 -> 退出循环 -> 恢复原模型 -> 重载普通会话
// 历史 -> 解锁输入. 玩家 Stop 按钮 / p2ds_stop 命令 / 模型 <<C:p2ds_stop>> 共用.
void StopAutoPlay() {
    StopChatNow();
    g_AutoPlayLoop = false;
    g_AutoWatchPending = false;
    g_AutoWatchHoldSeen = false;
    g_AutoShotPending = false;
    g_AutoShotVision = false;
    if (g_AutoPlayPrevModel[0]) {
        snprintf(g_Model, sizeof(g_Model), "%s", g_AutoPlayPrevModel);
    }
    g_Vision = (strcmp(g_Model, P2DS_MODEL_FLASH) == 0);
    g_AutoPlay = false;
    SwitchHistoryMode(g_Vision);   // 重载普通模式历史(autoplay 会话文件保留存档)
    ConsoleMsg("P2DS: autoplay stopped, back to normal mode\n");
}

// p2ds_stop -- 停止输出; 自动游玩模式下同时结束自动游玩(2026-08-24).
// 玩家控制台手动执行, 或模型经 <<C:p2ds_stop>> 触发(autoplay 提示词已说明).
void CmdStop(const CCommand& args) {
    if (g_AutoPlay) {
        // 2026-08-24+: 若由模型回复里的 <<C:p2ds_stop>> 触发(PollChat 正在处理
        // 该回复), 置标志跳过本回复的后续追问——StopAutoPlay 后 autoLoop=false
        // 但工具轮次 >0, 不拦会多追问一轮(玩家看到停止后 AI 又回了一条);
        // 玩家手动/控制台触发时标志残留, 由下次玩家提问清除(见 AskDeepSeek)
        g_NoAskAfterStop = true;
        StopAutoPlay();
    } else {
        StopChatNow();
    }
}

// +p2ds_voice / -p2ds_voice -- 按住说话(语音输入 ASR, v0.5.0, 2026-11-14 用户要求).
// 用法: 控制台 bind v "+p2ds_voice"; 按住 v 说话, 松开自动上传识别.
// 命令名带 p2ds_ 前缀, 与官方的 +voicerecord(游戏内语音聊天)互不影响: 官方那个
// 是跟队友说话的语音聊天, 这个是把话变成文字发给 AI, 两者可以同时绑不同的键.
void CmdVoiceStart(const CCommand& args) {
    (void)args;
    if (!g_Asr) {
        ConsoleMsg("P2DS: voice input is off (p2ds_asr 0)\n");
        AsrBoxSet(4, "voice input is off (p2ds_asr 0)");   // 屏幕上也要给个理由
        return;
    }
    if (!g_Key[0]) {
        ConsoleMsg("P2DS: no API key set (use p2ds_key), cannot record\n");
        AsrBoxSet(4, "no API key set");
        return;
    }
    if (g_AsrHotkeyDown) return;   // 按住期间引擎可能重复触发, 只认第一次
    if (p2dsasr::IsBusy()) {
        ConsoleMsg("P2DS: voice input busy (%s)\n",
                   p2dsasr::IsRecording() ? "recording" : "recognizing");
        AsrBoxSet(4, "still busy with the previous clip");
        return;
    }
    // 2026-11-14 用户要求: 玩家一开口就立刻闭嘴 —— 否则话筒会把角色自己的朗读
    // 录进去, 识别结果变成 AI 自己说的话(上一句还在念的时候按住说话就会这样)
    p2dsvoice::Stop();
    g_AsrHotkeyDown = p2dsasr::BeginCapture(g_Key, g_AsrMaxSec);
    if (g_AsrHotkeyDown) {
        // 悬浮框进入录音态: 每次新录音都清掉上一句的文本与统计
        g_AsrBoxRecStart  = GetTickCount64();
        g_AsrBoxStopTick  = 0;
        g_AsrBoxText[0]   = 0;
        g_AsrBoxAudioMs   = 0;
        g_AsrBoxLatencyMs = 0;
        AsrBoxSet(1, nullptr);
    } else {
        const char* err = p2dsasr::LastError();
        AsrBoxSet(4, (err && err[0]) ? err : "cannot start recording");
    }
}

void CmdVoiceStop(const CCommand& args) {
    (void)args;
    g_AsrHotkeyDown = false;
    if (g_AsrBoxState == 1) g_AsrBoxStopTick = GetTickCount64();   // 悬浮框: 松手时刻(算识别耗时)
    p2dsasr::EndCapture();   // 不在录音状态时是空操作
}

// ---- 自动游玩观察回环(2026-08-24) ----
// 模型输出结束后启动: 记录起始本地玩家元数据; 若 p2ds_hold(含 wait 计时占位)
// 还在跑, 等它全部结束**立即**截图(用户要求"动作结束就截图"); 否则等 1.5 秒,
// 期间玩家(角色)移动则重置计时; 静止 1.5 秒 -> 自动截图(时间戳命名) -> 截图
// 完成(PollPendingScreenshot)后给 AI 发系统消息 -> AI 看图后继续操作 -> 循环,
// 直到 Stop/p2ds_stop.
// 静止判定只信**本地玩家**(BuildLocalMeta, 2026-08-24+): 合作模式下 BuildMeta
// 含远程玩家 pos, 队友一动计时就被无限重置, 自动游玩永远等不到截图(卡死).

// 观察截图失败/超时的统一通知(2026-08-24+): 把动作结果+失败原因回传 AI——
// 旧实现只清标志打日志, AI 永远等不到下一轮回传 = 静默卡死(只能玩家 Stop).
void NotifyAutoShotFailed(const char* reason) {
    if (!g_AutoPlay || !g_AutoPlayLoop) return;
    char msg[4096];
    snprintf(msg, sizeof(msg),
             "[自动游玩] 截图失败(%s). %s请重试或报告.\n",
             reason, g_WaitingToolResult);
    g_WaitingToolResult[0] = 0;
    AskDeepSeek(msg);
}

// 撞墙提示文案(2026-08-29+, 按累计次数分级, g_HoldBlockedCount 由
// AutoPlayWatchStart 每批清零): 1~2 次 = 换方向; >=3 次 = 判定卡死(角落/缝隙),
// 停止移动尝试、报告并保持静止等玩家(用户实测: AI 四向全撞墙后仍继续瞎转,
// 最终自己 p2ds_stop 退出——应改为卡住时等待玩家而不是退出)
static void AppendBlockedHint(char* buf, size_t cap) {
    if (g_HoldBlockedCount <= 0) return;
    if (g_HoldBlockedCount >= 3) {
        snprintf(buf, cap,
                 " [撞墙提示 x%d] 多次被挡, 已判定卡死(角落/缝隙)——停止一切移动尝试, "
                 "输出卡住报告并保持静止等待玩家指示(不要 p2ds_stop 退出)",
                 g_HoldBlockedCount);
    } else {
        snprintf(buf, cap,
                 " [撞墙提示] 移动被挡(位移不足), 立即换方向或绕行, "
                 "不要继续向该方向前进");
    }
}

void AutoPlayWatchStart() {
    // 2026-08-29: 开发者模式暂停自动观察(手动回合制)——调用方已过滤, 这里
    // 再挡一道防止未来新调用点漏判
    if (g_DevMode) return;
    g_HoldBlockedCmd[0] = 0;      // 2026-08-29+: 新一批动作开始, 清撞墙提示
    g_HoldBlockedCount = 0;       // 同上: 撞墙计数清零(每批重新计)
    g_AutoWatchPending = true;
    g_AutoWatchUs = NowQpcUs();
    g_AutoWatchHoldSeen = (g_HoldCount > 0);
    p2dmeta::BuildLocalMeta(g_AutoWatchMeta, sizeof(g_AutoWatchMeta));
}

void AutoPlayShot() {
    g_AutoWatchPending = false;
    g_AutoShotPending = true;
    if (!RequestScreenshot(nullptr)) {
        g_AutoShotPending = false;
        ConsoleMsg("P2DS: autoplay: screenshot request failed\n");
        NotifyAutoShotFailed("请求被拒, 可能上一张截图还在写");   // 2026-08-24+
    } else {
        // 2026-08-24: 截图窗口期隐藏自绘 UI(聊天卡片等), 防截进画面——
        // 视觉模型才能看清场景; PollPendingScreenshot 完成/失败时自动恢复
        g_HideUiForShot = true;
    }
}

void PollAutoPlayWatch() {
    if (!g_AutoPlayLoop || g_DevMode || !g_AutoWatchPending || g_AutoShotPending) return;
    // BuildMeta 有诊断节流日志(每 10 次打一行), 观察期间降低检查频率防刷屏
    static long long lastCheckUs = 0;
    long long now = NowQpcUs();
    if (now - lastCheckUs < 200000) return;
    lastCheckUs = now;
    // 2026-08-24+: 单人关卡暂停时**冻结观察计时**(墙钟不累计)——否则暂停菜单
    // 打开期间 1.5 秒墙钟照走, 自动截图会把暂停菜单截进画面(视觉模型分析一堆
    // 无关 UI); 恢复后重新计满 1.5 秒. 合作关卡 simulating 恒 false(12.7-17
    // 教训, 不可信), 用地图名前缀区分——合作菜单(选项悬浮)打开时游戏仍在
    // 模拟, 保持墙钟计时(截图截到悬浮菜单由画面描述自行消化, 可接受).
    bool coopLevel = (g_CurLevelName[0] == 'm' && g_CurLevelName[1] == 'p' &&
                      g_CurLevelName[2] == '_');
    if (g_InLevel && !g_Simulating && !coopLevel) {
        g_AutoWatchUs = now;   // 暂停: 计时基准刷新, 恢复后重新计 1.5 秒
        return;
    }
    if (g_HoldCount > 0) {
        g_AutoWatchHoldSeen = true;   // hold(含 wait 计时占位)还在跑: 等全部结束
        return;
    }
    if (g_AutoWatchHoldSeen) {
        AutoPlayShot();               // hold 全部结束 -> 立即截图
        return;
    }
    char meta[512];
    // 2026-08-24+: 静止判定用本地玩家 meta(BuildLocalMeta)而非 BuildMeta——
    // 见观察回环注释(合作模式队友移动不重置计时)
    p2dmeta::BuildLocalMeta(meta, sizeof(meta));
    if (strcmp(meta, g_AutoWatchMeta) != 0) {
        // 2026-08-24: 玩家(角色)在动 = 通常是 AI 动作正在生效——**重置 1.5 秒计时**
        // 而不是取消观察(autoplay 中玩家输入被锁, 动的只可能是 AI 的动作;
        // 取消会导致动作挂起轮永远等不到截图追问而卡死)
        snprintf(g_AutoWatchMeta, sizeof(g_AutoWatchMeta), "%s", meta);
        g_AutoWatchUs = NowQpcUs();
        return;
    }
    if (NowQpcUs() - g_AutoWatchUs >= 1500000) {
        AutoPlayShot();               // 静止 1.5 秒 -> 截图(2026-08-24 提速)
    }
}

// 看图/纯文本模式切换(2026-08-23 用户要求; 2026-11-14 起由模型决定):
// Flash(能看图)的对话独立成文件(conversations\conv_vision_*.txt), Pro 用 conv_*;
// 切换模式 = 切换读取/写入不同的历史文件.
// 流程: 硬停进行中的请求(防写进错误模式的文件) -> 清浮层 -> 重载新模式最新会话.
void SwitchHistoryMode(bool vision) {
    if (g_ChatState == 1) {          // 请求进行中: 与 Clear 同款硬停(不落盘)
        p2dsnet::CancelChatRequest();
        g_ChatState = 0;
    }
    p2dsnet::CancelVisionRequest();  // 挂起的识图请求一并硬停(2026-08-23)
    p2dsnet::CancelFetchRequest();   // 挂起的网页抓取一并硬停(v0.5.0)
    p2dsvoice::Stop();               // 切模式 = 换一份对话, 上一句朗读立刻停(2026-11-14)
    g_WaitingVision = false;
    g_WaitingSeeName[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
    g_WaitingFetch = false;
    g_WaitingFetchUrl[0] = 0;
    g_SnapPendingSend = false;   // Snap 延迟发送一并取消(2026-08-23)
    g_HideUiForShot = false;
    p2dshist::CancelPending();
    g_InToolLoop = false;
    g_ToolRoundsLeft = P2DS_AGENT_MAX_ROUNDS;
    g_ChatLineCount = 0;
    g_ChatScroll = 0;
    g_ChatInput[0] = 0;
    g_ChatCursor = 0;
    g_ChatViewFrom = 0;
    g_ChatInputFocused = false;
    g_ChatWasFocused = false;
    if (g_ChatEdit && IsWindow(g_ChatEdit)) SetWindowTextA(g_ChatEdit, "");
    g_ChatManualHidden = false;
    g_LastChatTick = GetTickCount64();

    p2dshist::Init(g_ConvDir, vision);   // 载入该模式最新会话(内部打印 loaded 行)
    for (int i = 0; i < p2dshist::TurnCount(); ++i) {
        const p2dshist::Turn* t = p2dshist::GetTurn(i);
        AddChatLine(true, t->user);
        AddChatLine(false, t->assistant);
    }
    ConsoleMsg("P2DS: switched to %s history (%d turns, session: %s)\n",
               vision ? "flash (vision)" : "pro (text only)",
               p2dshist::TurnCount(),
               p2dshist::SessionFile()[0] ? p2dshist::SessionFile() : "(none)");
}

void CmdChatClear(const CCommand& args) {
    ClearChatContext();
}

// 读取记忆: 打印当前上下文里的全部历史轮次(时间/关卡/发言/回复, 各截取前若干字符)
void CmdHistory(const CCommand& args) {
    int n = p2dshist::TurnCount();
    ConsoleMsg("P2DS: conversation memory (%d turns, session: %s)\n",
               n, p2dshist::SessionFile()[0] ? p2dshist::SessionFile() : "(none)");
    for (int i = 0; i < n; ++i) {
        const p2dshist::Turn* t = p2dshist::GetTurn(i);
        char u[161];
        char a[321];
        snprintf(u, sizeof(u), "%.160s", t->user);
        snprintf(a, sizeof(a), "%.320s", t->assistant);
        for (char* p = u; *p; ++p) if (*p < 32) *p = ' ';   // 换行换空格, 控制台排版
        for (char* p = a; *p; ++p) if (*p < 32) *p = ' ';
        ConsoleMsg("  [%d] %s | level=%s\n    you:      %s\n    DeepSeek: %s\n",
                   i + 1, t->time, t->level, u, a);
    }
    if (n == 0) {
        ConsoleMsg("  (empty - no conversation memory yet)\n");
    }
}

// ============================================================================
// 截图命令 p2ds_screenshot [name](2026-08-23, 方案 A: 引擎 jpeg + 移动到目标目录)
//
// 机制(调研结论): Portal 2(Source 2009)的截屏命令 jpeg <filename> <quality 1-100>
// 由引擎(engine.dll)实现, 输出到写目录(DEFAULT_WRITE_PATH = gameinfo.txt 首个 Game
// 目录, 默认 portal2\ 下的 screenshots\<filename>.jpg. 截屏是异步的(命令先排队,
// 渲染帧结束后才写文件), 因此这里在每帧轮询(挂在 PollChat 无条件路径, 幂等)等文件
// 出现后 MoveFile 到 p2ds_content\screenshots\ —— 只依赖已验证索引与 WinAPI,
// 不猜任何虚表槽位. 注意: jpeg 命令没有 FCVAR_CLIENTCMD_CAN_EXECUTE 标志,
// ClientCmd(虚表 7)执行会被引擎拒绝(2026-08-23 用户实测), 必须走
// ExecuteClientCmd(虚表 104, 无 FCVAR 检查, <<C:>> 同路径).
//
// 命名规范(用户要求):
//   - 给了名字 -> 净化: 路径分隔符/危险字符(: * ? " < > |)/控制字符/空格全部转
//     下划线并折叠, 去首尾空白与结尾点, 禁止 "." "..", 基础名限 48 字符;
//   - 没给名字 -> YYYYMMDD_HHMMSS(本地时间, 年月日时分秒);
//   - 重名(含同秒重复): 自动追加 _1/_2/_3... 后缀, 直到源/目标目录都无同名文件.
// ============================================================================
// 2026-11-14 (v0.5.0): 90 -> 78. 识图只做"看懂画面", 78 画质下模型识别率实测无差别,
// 但 base64 体积小约 40%——上传更快(base64 后仍远低于 8MB 上限)
#define P2DS_SCREENSHOT_QUALITY   78
#define P2DS_SCREENSHOT_WAIT_MS   5000
#define P2DS_SCREENSHOT_NAME_MAX  64
// (g_ScreenshotPending 等截图状态全局声明在聊天区全局处——2026-08-23 Snap 按钮
//  绘制(DrawChatOverlay)需要引用 g_ScreenshotPending, 声明必须早于绘制函数)

void SanitizeScreenshotName(const char* in, char* out, size_t outSize) {
    const size_t kBaseMax = 48;   // 基础名上限, 给 _NNN 后缀留空间
    char buf[P2DS_SCREENSHOT_NAME_MAX] = {0};
    size_t o = 0;
    char last = 0;
    for (const unsigned char* p = (const unsigned char*)in; *p && o < kBaseMax; ++p) {
        unsigned char c = *p;
        if (c < 32 || c == ' ' || c == '/' || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            c = '_';
        }
        if (c == '_' && last == '_') continue;   // 折叠连续下划线
        buf[o++] = (char)c;
        last = (char)c;
    }
    while (o > 0 && (buf[o - 1] == ' ' || buf[o - 1] == '.' || buf[o - 1] == '_')) --o;
    size_t s = 0;
    while (s < o && buf[s] == ' ') ++s;
    if (s > 0) memmove(buf, buf + s, o - s + 1);
    if (buf[0] == 0 || strcmp(buf, ".") == 0 || strcmp(buf, "..") == 0) {
        strcpy(buf, "shot");   // 净化后为空/危险名 -> 兜底名
    }
    snprintf(out, outSize, "%s", buf);
}

void MakeTimestampScreenshotName(char* out, size_t outSize) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    snprintf(out, outSize, "%04u%02u%02u_%02u%02u%02u",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

// 重名判定: 源目录(portal2\screenshots)或目标目录(p2ds_content\screenshots)
// 已存在 <name>.<ext> 即视为占用(同秒/同名都走 _1/_2 递增).
bool ScreenshotNameTaken(const char* srcDir, const char* dstDir, const char* name,
                         const char* ext) {
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\%s.%s", srcDir, name, ext);
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) return true;
    snprintf(path, sizeof(path), "%s\\%s.%s", dstDir, name, ext);
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

// 请求一张截图(2026-08-23 重构: 命令与"截图并发送"按钮共用).
// name = nullptr/空 -> 时间戳命名(YYYYMMDD_HHMMSS, 同秒自动 _1/_2, 永不冲突);
// name 非空 -> 净化后使用. 成功后 g_LastShotName = 实际文件名(可能带序号).
// 返回 false 时失败原因已打印.
bool RequestScreenshot(const char* name) {
    if (!ExecuteClientCmd || !g_EngineClient) {
        ConsoleMsg("P2DS: screenshot unavailable (engine client not ready)\n");
        return false;
    }
    if (g_ScreenshotPending) {
        ConsoleMsg("P2DS: a screenshot is already in progress, wait a moment\n");
        return false;
    }

    char exe[MAX_PATH] = {0};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    char* slash = strrchr(exe, '\\');
    if (slash) *(slash + 1) = 0;
    char srcDir[MAX_PATH], dstDir[MAX_PATH];
    snprintf(srcDir, sizeof(srcDir), "%sportal2\\screenshots", exe);
    snprintf(dstDir, sizeof(dstDir), "%sp2ds_content\\screenshots", exe);
    CreateDirectoryA(dstDir, nullptr);   // 目标目录不存在则创建(已存在忽略)

    // 2026-08-23 用户实测: jpeg 命令没有 FCVAR_CLIENTCMD_CAN_EXECUTE 标志,
    // ClientCmd(虚表 7)执行被引擎拒绝("FCVAR_CLIENTCMD_CAN_EXECUTE prevented..."),
    // 必须走 ExecuteClientCmd(虚表 104, 无 FCVAR 检查, 与 <<C:>> 同路径).
    // 另用 FindCommandBase 探测 jpeg 是否注册, 缺失时回退 screenshot(TGA, 尽力带名).
    bool jpegOk = FindCommandBase && FindCommandBase(g_pCVar, "jpeg") != nullptr;
    const char* ext = jpegOk ? "jpg" : "tga";
    if (!jpegOk) {
        ConsoleMsg("P2DS: jpeg command not found on this build, "
                   "falling back to screenshot (tga)\n");
    }

    char base[P2DS_SCREENSHOT_NAME_MAX];
    if (name && name[0]) {
        SanitizeScreenshotName(name, base, sizeof(base));
    } else {
        MakeTimestampScreenshotName(base, sizeof(base));
    }

    char unique[P2DS_SCREENSHOT_NAME_MAX + 8];
    int n = 0;
    for (;;) {
        if (n >= 999) {   // 上限保护, 防死循环
            ConsoleMsg("P2DS: WARNING: too many same-name screenshots, giving up\n");
            return false;
        }
        if (n == 0) snprintf(unique, sizeof(unique), "%s", base);
        else        snprintf(unique, sizeof(unique), "%s_%d", base, n);
        if (!ScreenshotNameTaken(srcDir, dstDir, unique, ext)) break;
        ++n;
    }

    snprintf(g_ScreenshotSrc, sizeof(g_ScreenshotSrc), "%s\\%s.%s", srcDir, unique, ext);
    snprintf(g_ScreenshotDst, sizeof(g_ScreenshotDst), "%s\\%s.%s", dstDir, unique, ext);
    snprintf(g_LastShotName, sizeof(g_LastShotName), "%s.%s", unique, ext);   // 供 FileAgent/按钮回传
    g_ScreenshotPending = true;
    g_ScreenshotStartTick = GetTickCount64();
    g_ScreenshotLast[0] = 0;

    char cmd[256];
    if (jpegOk) {
        snprintf(cmd, sizeof(cmd), "jpeg %s %d", unique, P2DS_SCREENSHOT_QUALITY);
    } else {
        snprintf(cmd, sizeof(cmd), "screenshot %s", unique);   // 部分版本支持文件名
    }
    ExecuteClientCmd(g_EngineClient, cmd);   // 虚表 104, 无 FCVAR 检查(7 会拦 jpeg)
    // (2026-08-29: "screenshot requested" 行已移除——screenshot saved/WARNING 足够排查)
    return true;
}

void CmdScreenshot(const CCommand& args) {
    RequestScreenshot((args.ArgC() >= 2 && args.Arg(1) && args.Arg(1)[0])
                          ? args.Arg(1)
                          : nullptr);
}

// p2ds_snap: 与 Snap 按钮同一入口(2026-08-23)——AI 可经 <<C:p2ds_snap>> 触发,
// 玩家也可在控制台手动触发; 仅看图模式有效, 忙(思考/识图挂起)时拒绝
void CmdSnap(const CCommand& args) {
    SnapSendScreenshot();
}

// p2ds_fetch <url>: 手动让 AI 读一个网页(v0.5.0, 2026-11-14).
// 抓取在服务端完成(POST /v1/tools/fetch), 正文回来后作为工具结果静默追问模型,
// 玩家看到的只有模型的总结; 抓不到时会明确说读不了(谷歌首页/搜索结果页/需登录站点
// 基本都是这种情况——它们靠 JS 渲染, 服务端只拿得到空正文).
void CmdFetch(const CCommand& args) {
    const char* url = (args.ArgC() > 1) ? args.Arg(1) : nullptr;
    if (!url || !url[0]) {
        ConsoleMsg("P2DS: usage: p2ds_fetch <url> - let the AI read a web page.\n");
        ConsoleMsg("P2DS:   e.g. p2ds_fetch https://example.com/a.html\n");
        return;
    }
    if (!g_Key[0]) {
        ConsoleMsg("P2DS: no API key set (use p2ds_key), cannot fetch\n");
        return;
    }
    if (ChatBusy()) {
        ConsoleMsg("P2DS: AI is busy (thinking or reading something), cannot fetch now\n");
        return;
    }
    if (!g_FetchEnabled) {
        ConsoleMsg("P2DS: fetch is disabled (p2ds_fetch 1 to enable)\n");
        return;
    }
    if (!p2dsnet::StartFetchRequest(g_Key, url)) {
        ConsoleMsg("P2DS: cannot start fetch (another fetch is already running)\n");
        return;
    }
    snprintf(g_WaitingFetchUrl, sizeof(g_WaitingFetchUrl), "%s", url);
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
    g_WaitingFetch = true;
    g_ToolRoundsLeft = P2DS_AGENT_MAX_ROUNDS;   // 玩家手动发起 = 人类提问, 重置工具轮次
    ConsoleMsg("P2DS: fetch: %s (page fetching)\n", url);
}

// 最近一次截图请求的实际文件名(供 FileAgent 的 p2ds_screenshot 结果附注用,
// 2026-08-23: 模型看不到控制台, 重名自动 _1/_2 后必须把真实名字告诉它)
const char* LastScreenshotName() {
    return g_LastShotName;
}

// 看图模式"截图并发送"按钮(2026-08-23, 用户设计): 自动时间戳截图(不重名) ->
// 把系统级提示词(带实际文件名)作为用户消息自动发送, AI 下一轮用 <<SEE:>> 读取.
// 输入框里有文字时一起发出去(提示词接在玩家话后面), 发完清空输入框.
// AI 自主截图(<<C:p2ds_screenshot>> + <<SEE:>>)不受影响.
void SnapSendScreenshot() {
    if (!g_Vision) {
        ConsoleMsg("P2DS: snap needs a vision-capable model (switch Model to Flash)\n");
        return;
    }
    if (ChatBusy()) {
        // 思考中/识图挂起/延迟发送中一律禁止再次触发(2026-08-23)
        ConsoleMsg("P2DS: AI is busy (thinking or reading screenshot), cannot send now\n");
        return;
    }
    // 2026-08-23 用户要求: 先锁输入 -> 取消暂停/关控制台 -> 0.2s 后再截图发送,
    // 防止截到控制台/暂停菜单. 输入锁定由 g_SnapPendingSend -> ChatBusy 立即生效.
    g_SnapPendingSend = true;
    g_SnapStartTick = GetTickCount64();
    g_HideUiForShot = true;   // 截图窗口期不画聊天卡片等自绘 UI(游玩中仍会画浮层)
    // 关控制台 + 关暂停菜单/合作选项菜单 + 解除引擎暂停.
    // 命令存在性已核实(engine.dll 字符串): hideconsole / gameui_hide / unpause
    if (ExecuteClientCmd && g_EngineClient) {
        ExecuteClientCmd(g_EngineClient, "hideconsole");
        ExecuteClientCmd(g_EngineClient, "gameui_hide");
        ExecuteClientCmd(g_EngineClient, "unpause");
    }
    ConsoleMsg("P2DS: snap preparing (input locked, unpause + 200ms)...\n");
}

// 截图已请求成功后: 拼系统标记提示词并自动发送(0.2s 延迟轮询里调用)
void SendSnapNote() {
    // 读输入框当前文字(以原生编辑框为准, 防镜像滞后一帧)
    char userText[1024] = {0};
    if (g_ChatEdit && IsWindow(g_ChatEdit)) {
        wchar_t wbuf[1024] = {0};
        GetWindowTextW(g_ChatEdit, wbuf, 1023);
        WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, userText, sizeof(userText) - 1,
                            nullptr, nullptr);
    } else {
        snprintf(userText, sizeof(userText), "%s", g_ChatInput);
    }
    char note[1152];
    if (userText[0]) {
        snprintf(note, sizeof(note),
                 "%s [系统截图: %s] 玩家已手动截图, 请用 <<SEE:%s>> 读取这张截图后回答",
                 userText, g_LastShotName, g_LastShotName);
    } else {
        snprintf(note, sizeof(note),
                 "[系统截图: %s] 玩家已手动截图, 请用 <<SEE:%s>> 读取这张截图后回答",
                 g_LastShotName, g_LastShotName);
    }
    // 已发送: 清空输入框(原生 + 镜像缓冲)
    if (g_ChatEdit && IsWindow(g_ChatEdit)) SetWindowTextW(g_ChatEdit, L"");
    g_ChatInput[0] = 0;
    g_ChatCursor = 0;
    g_ChatViewFrom = 0;
    ConsoleMsg("P2DS: snap-send: %s\n", g_LastShotName);
    AskDeepSeek(note);   // 自动发送(触发时机已由 PollSnapPendingSend 保证非忙)
}

// 每帧轮询: 按下 Snap 后等 0.2s(控制台/暂停菜单收起来、画面切回游戏), 再真正
// 截图并发送. 挂在 PollChat 无条件路径(与 PollPendingScreenshot 并列).
void PollSnapPendingSend() {
    if (!g_SnapPendingSend) return;
    if (GetTickCount64() - g_SnapStartTick < 200) return;
    g_SnapPendingSend = false;
    if (!RequestScreenshot(nullptr)) {
        g_HideUiForShot = false;
        ConsoleMsg("P2DS: snap screenshot failed\n");
        return;
    }
    SendSnapNote();   // 截图已排队(异步), 提示词立即发送——AI 回复时文件早已就位
}

// 每帧轮询: 引擎异步写出 jpg 后移到目标目录. 挂在 PollChat 无条件路径
// (GameFrame / PaintTraverse / PollChatInput 多路调用, PollChat 幂等, 安全).
// 失败重试: 文件已出现但 MoveFile 遇共享冲突(引擎可能仍在写入)时保持 pending
// 等下一帧, 直到超时保护兜底.
void PollPendingScreenshot() {
    if (!g_ScreenshotPending) return;
    if (GetFileAttributesA(g_ScreenshotSrc) != INVALID_FILE_ATTRIBUTES) {
        if (MoveFileA(g_ScreenshotSrc, g_ScreenshotDst)) {
            snprintf(g_ScreenshotLast, sizeof(g_ScreenshotLast), "%s", g_ScreenshotDst);
            ConsoleMsg("P2DS: screenshot saved: %s\n", g_ScreenshotDst);
            g_ScreenshotPending = false;
            g_HideUiForShot = false;   // 截图完成: 恢复自绘 UI(2026-08-23)
            // 2026-08-24 autoplay: 静止观察触发的截图完成后, 发系统消息给 AI,
            // 让它 <<SEE:>> 看图后决定下一步(继续 p2ds_hold 或 p2ds_stop 结束)
            if (g_AutoShotPending) {
                g_AutoShotPending = false;
                // 2026-08-24 加速: 截图完成后插件**自动识图**, 描述与动作结果一起
                // 回传 AI——省去"AI 先发 <<SEE:>> -> 视觉请求 -> 描述回传"的一轮
                // 对话往返(每轮约快 2~4 秒). 动作结果暂存在 g_WaitingToolResult,
                // 等 PollVisionStep 描述回来后拼装.
                if (g_Key[0] && p2dsnet::StartVisionRequest(
                        g_Key, P2DS_API_VISION, g_ScreenshotDst, P2DS_SEE_PROMPT)) {
                    g_WaitingVision = true;
                    g_AutoShotVision = true;
                    snprintf(g_WaitingSeeName, sizeof(g_WaitingSeeName), "%s",
                             g_LastShotName);   // 描述里显示真实文件名(2026-08-24)
                } else {
                    // 自动识图不可用(无 key/已有请求): 退回旧路径——让 AI 自己 SEE
                    // (消息极简: 固定行为说明在系统提示词 §6, 2026-08-24 token 优化)
                    char msg[4096];
                    char hint[160];
                    hint[0] = 0;
                    AppendBlockedHint(hint, sizeof(hint));   // 2026-08-29+: 撞墙提示分级
                    snprintf(msg, sizeof(msg),
                             "[自动游玩] 静止1.5秒(或动作结束), 截图: %s.%s\n请 <<SEE:%s>> 查看后继续.\n%s",
                             g_LastShotName, hint, g_LastShotName, g_WaitingToolResult);
                    g_WaitingToolResult[0] = 0;
                    AskDeepSeek(msg);
                }
            }
        } else {
            DWORD err = GetLastError();
            if (GetTickCount64() - g_ScreenshotStartTick > P2DS_SCREENSHOT_WAIT_MS) {
                snprintf(g_ScreenshotLast, sizeof(g_ScreenshotLast),
                         "move failed (err=%lu): %s", err, g_ScreenshotSrc);
                ConsoleMsg("P2DS: WARNING: screenshot move failed (err=%lu): %s\n",
                           err, g_ScreenshotSrc);
                g_ScreenshotPending = false;
                g_HideUiForShot = false;
                g_AutoShotPending = false;   // autoplay 等待中的截图失败: 放弃本次
                NotifyAutoShotFailed("移动失败");   // 2026-08-24+: 通知 AI 防静默卡死
            }
        }
        return;
    }
    if (GetTickCount64() - g_ScreenshotStartTick > P2DS_SCREENSHOT_WAIT_MS) {
        snprintf(g_ScreenshotLast, sizeof(g_ScreenshotLast),
                 "timed out, engine did not write: %s", g_ScreenshotSrc);
        ConsoleMsg("P2DS: WARNING: screenshot timed out, engine did not write %s\n",
                   g_ScreenshotSrc);
        g_ScreenshotPending = false;
        g_HideUiForShot = false;
        g_AutoShotPending = false;   // autoplay 等待中的截图超时: 放弃本次
        NotifyAutoShotFailed("超时, 引擎未写出");   // 2026-08-24+: 通知 AI 防静默卡死
    }
}

// ============================================================================
// ConVar 版 p2ds_model / p2ds_key
//
// 用 ConVar(而非 ConCommand)注册后, 引擎原生会在控制台命令列表里显示
// "p2ds_model deepseek-flash" 这种 "命令名 + 当前值" 的形式(sv_cheats 同款),
// 输入过程中即可看到当前值; p2ds_key 带 FCVAR_PROTECTED, 控制台显示
// ***PROTECTED*** 而非真实密钥.
//
// 模糊匹配: 设置值通过 change callback 归一化
// (flash/1 -> deepseek-flash, pro/2 -> deepseek-v4-pro, 旧的 vision/3 也并回 flash, 其他 -> flash).
// ============================================================================
typedef int  (__thiscall* FnConVarCreate)(ConVar*, const char*, const char*, int, const char*, bool, float, bool, float, FnChangeCallback_t);
typedef int  (__thiscall* FnConVarDtor)(ConVar*, char);
typedef void (__thiscall* FnInternalSetValue)(void*, const char*);

bool g_InVarCallback = false;
bool g_KeyInitDone   = false;   // p2ds_key 初始化同步期间屏蔽 change 回调(防默认空串清掉已加载密钥)
bool g_UiReady       = false;   // Init 完成标志: 运行中模型切换(含视觉模型)才允许切换会话历史
                                // (初始化阶段历史尚未加载, 切了也是白切)

// 通过引擎内部虚表设置 ConVar 字符串值(等价于控制台赋值)
void SetVarString(ConVar* v, const char* value) {
    if (!v || !g_RealConVarVTable) return;
    auto fn = VMT<FnInternalSetValue>(v, 12);   // SAR: InternalSetValue = 12 (Win)
    fn(v, value);
}

// 创建并注册 ConVar(偷取游戏真实 ConVar 虚表, SAR 同款)
bool CreateConVarObj(ConVar* v, FnChangeCallback_t cb) {
    if (!g_RealConVarVTable || !g_RealConVarVTable2) return false;
    *(void**)v = g_RealConVarVTable;
    v->ConVar_VTable = g_RealConVarVTable2;
    auto create = VMT<FnConVarCreate>(&g_RealConVarVTable2, 27);   // SAR: Create = 27 (Win)
    if (!create) return false;
    create(v, v->m_pszName, v->m_pszDefaultValue, v->m_nFlags, v->m_pszHelpString,
           v->m_bHasMin, v->m_fMinVal, v->m_bHasMax, v->m_fMaxVal, cb);
    return true;
}

void DestroyConVarObj(ConVar* v) {
    if (!v) return;
    if (g_pCVar && UnregisterConCommand) {
        UnregisterConCommand(g_pCVar, v);
    }
    if (g_RealConVarVTable2) {
        auto dtor = VMT<FnConVarDtor>(&g_RealConVarVTable2, 9);   // SAR: Dtor = 9 (Win)
        if (dtor) dtor(v, 0);
    }
    delete v;
}

// p2ds_model 变更回调: 模糊归一化 + 保存
void OnModelChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarModel) return;
    // 2026-08-24: 自动游玩期间模型锁定 Flash(它自带看图; 控制台赋值也被拒/强制回 Flash)
    if (g_AutoPlay) {
        const char* m = g_VarModel->m_pszString;
        if (m && strcmp(m, P2DS_MODEL_FLASH) != 0) {
            g_InVarCallback = true;
            SetVarString(g_VarModel, P2DS_MODEL_FLASH);
            g_InVarCallback = false;
            ConsoleMsg("P2DS: model locked to Flash while autoplay is on\n");
        }
        return;
    }
    const char* raw = g_VarModel->m_pszString;
    const char* canonical;
    // 2026-11-14: 只剩 flash / pro 两个真名. 旧名 "vision" / "3" /
    // "deepseek-v4-flash-vision-exp" 一律归一化成 Flash(它自带看图).
    if (raw && (strcmp(raw, "3") == 0 || NameContains(raw, "vision"))) {
        canonical = P2DS_MODEL_FLASH;
    } else if (raw && (strcmp(raw, "2") == 0 || NameContains(raw, "pro"))) {
        canonical = P2DS_MODEL_PRO;
    } else {
        canonical = P2DS_MODEL_FLASH;   // "1" / flash / 无效输入 -> 默认 Flash
    }
    if (raw && strcmp(raw, canonical) != 0) {
        g_InVarCallback = true;
        SetVarString(g_VarModel, canonical);
        g_InVarCallback = false;
    }
    bool wasVision = g_Vision;
    snprintf(g_Model, sizeof(g_Model), "%s", canonical);
    SaveSettings();
    // 2026-11-14: 看图能力 = 模型能力(Flash 有, Pro 没有), 切换时换独立会话历史;
    // 初始化阶段(g_UiReady=false)历史未加载, 不切
    g_Vision = (strcmp(canonical, P2DS_MODEL_FLASH) == 0);
    if (g_Vision != wasVision && g_UiReady) {
        SwitchHistoryMode(g_Vision);
    }
    // (2026-08-22 简洁控制台: 不再打印——加载同步设置与每次赋值都会触发回调,
    //  打印会刷屏; 设置界面有反馈, 真要看值用 p2ds_ui_status)
}

// p2ds_autoplay 变更回调(2026-08-24): 一键自动游玩开关.
// 开: StartAutoPlay(硬停 -> 记住原模型并强制 Flash -> 清空历史 -> 切独立
//     conv_autoplay_* 会话 -> 等玩家首句); 关: StopAutoPlay(完整退出).
void OnAutoPlayChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarAutoPlay || !g_KeyInitDone) return;
    bool v = IsTruthy(g_VarAutoPlay->m_pszString);
    if (v == g_AutoPlay) return;   // 值未变(含我们自己 SetVarString 的回写)
    g_AutoPlay = v;
    SaveSettings();
    if (v) {
        StartAutoPlay();
    } else {
        StopAutoPlay();
    }
}

// p2ds_devmode 变更回调(2026-08-29): 开发者手动回合制开关(运行时不持久化).
// 开: autoplay 的自动观察暂停(见 g_DevMode 注释); 关: 恢复自动观察闭环.
void OnDevModeChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarDevMode || !g_KeyInitDone) return;
    g_DevMode = IsTruthy(g_VarDevMode->m_pszString);
    ConsoleMsg("P2DS: dev mode (manual-turn autoplay) %s\n",
               g_DevMode ? "ON" : "OFF");
}

// p2ds_key 变更回调: 保存真实密钥, 并把 cvar 值替换为掩码
// (Portal 2 控制台不会用 FCVAR_PROTECTED 掩码显示, 必须自己把值换成掩码)
void OnKeyChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarKey || !g_KeyInitDone) return;
    const char* raw = g_VarKey->m_pszString;
    if (raw && strcmp(raw, P2DS_KEY_MASK) == 0) return;   // 掩码回写, 忽略
    snprintf(g_Key, sizeof(g_Key), "%s", raw ? raw : "");
    SaveSettings();   // cfg 中保存真实密钥(仅本地文件)
    g_InVarCallback = true;
    SetVarString(g_VarKey, g_Key[0] ? P2DS_KEY_MASK : "");
    g_InVarCallback = false;
}

// p2ds_thinking 变更回调: 归一化 0/1 并保存
void OnThinkingChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarThinking || !g_KeyInitDone) return;
    bool v = IsTruthy(g_VarThinking->m_pszString);
    g_Thinking = v;
    g_InVarCallback = true;
    SetVarString(g_VarThinking, v ? "1" : "0");
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_search 变更回调: 归一化 0/1 并保存
void OnSearchChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarSearch || !g_KeyInitDone) return;
    bool v = IsTruthy(g_VarSearch->m_pszString);
    g_Search = v;
    g_InVarCallback = true;
    SetVarString(g_VarSearch, v ? "1" : "0");
    g_InVarCallback = false;
    SaveSettings();
    // 2026-11-14: 控制台改 p2ds_search 也要留一行, 与设置页点击的
    // "P2DS: search mode = N" 对齐 —— 排查"界面显示开着但请求里 search=0"
    ConsoleMsg("P2DS: search mode = %d (from p2ds_search)\n", v ? 1 : 0);
}

// p2ds_fetch 变更回调: 归一化 0/1 并保存(v0.5.0 网页抓取开关)
void OnFetchChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarFetch || !g_KeyInitDone) return;
    const bool v = IsTruthy(g_VarFetch->m_pszString);
    g_FetchEnabled = v;
    g_InVarCallback = true;
    SetVarString(g_VarFetch, v ? "1" : "0");
    g_InVarCallback = false;
    SaveSettings();
    ConsoleMsg("P2DS: fetch mode = %d (AI may use <<FETCH:url>>)\n", v ? 1 : 0);
}

// p2ds_tts 变更回调: 归一化 0/1 并保存(v0.4.0 语音朗读开关)
void OnTtsChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarTts || !g_KeyInitDone) return;
    bool v = IsTruthy(g_VarTts->m_pszString);
    g_Tts = v;
    if (!v) p2dsvoice::Stop();   // 关掉立即闭嘴, 不等念完
    g_InVarCallback = true;
    SetVarString(g_VarTts, v ? "1" : "0");
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_tts_volume 变更回调: 钳制 0-100 并保存(v0.4.0)
void OnTtsVolumeChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarTtsVolume || !g_KeyInitDone) return;
    int v = g_VarTtsVolume->m_pszString ? atoi(g_VarTtsVolume->m_pszString) : g_TtsVolume;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    g_TtsVolume = v;
    p2dsvoice::SetVolume(v);
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", v);
    g_InVarCallback = true;
    SetVarString(g_VarTtsVolume, buf);
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_tts_voice 变更回调: 只认 stella/tide, 其它一律回落 stella 并保存(v0.4.0)
void OnTtsVoiceChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarTtsVoice || !g_KeyInitDone) return;
    const char* raw = g_VarTtsVoice->m_pszString;
    snprintf(g_TtsVoice, sizeof(g_TtsVoice), "%s",
             (raw && NameContains(raw, "tide")) ? "tide" : "stella");
    g_InVarCallback = true;
    SetVarString(g_VarTtsVoice, g_TtsVoice);
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_tts_max_chars 变更回调: 钳 50..4000 并保存(v0.5.0, 控制单次朗读花多少钱)
void OnTtsMaxCharsChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarTtsMaxChars || !g_KeyInitDone) return;
    int v = g_VarTtsMaxChars->m_pszString ? atoi(g_VarTtsMaxChars->m_pszString) : g_TtsMaxChars;
    if (v < 50) v = 50;
    if (v > P2DS_TTS_MAX_CHARS_LIMIT) v = P2DS_TTS_MAX_CHARS_LIMIT;
    g_TtsMaxChars = v;
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", v);
    g_InVarCallback = true;
    SetVarString(g_VarTtsMaxChars, buf);
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_asr 变更回调: 归一化 0/1 并保存(v0.5.0 语音输入总开关)
void OnAsrChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarAsr || !g_KeyInitDone) return;
    bool v = IsTruthy(g_VarAsr->m_pszString);
    g_Asr = v;
    if (!v) {
        // 关掉总开关: 正在录/正在识别的这一句直接作废, 不再发请求(省钱)
        p2dsasr::Cancel();
        g_AsrHotkeyDown = false;
        g_AsrBoxState = 0;              // 悬浮框一起收掉, 不留一块"识别中"卡在屏幕上
    }
    g_InVarCallback = true;
    SetVarString(g_VarAsr, v ? "1" : "0");
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_asr_send 变更回调: 归一化 0/1 并保存(v0.5.0)
void OnAsrSendChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarAsrSend || !g_KeyInitDone) return;
    bool v = IsTruthy(g_VarAsrSend->m_pszString);
    g_AsrSend = v;
    g_InVarCallback = true;
    SetVarString(g_VarAsrSend, v ? "1" : "0");
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_asr_max_sec 变更回调: 钳制 1-120(官方单段上限 120 秒)并保存(v0.5.0)
void OnAsrMaxSecChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarAsrMaxSec || !g_KeyInitDone) return;
    int v = g_VarAsrMaxSec->m_pszString ? atoi(g_VarAsrMaxSec->m_pszString) : g_AsrMaxSec;
    if (v < 1) v = 1;
    if (v > 120) v = 120;
    g_AsrMaxSec = v;
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", v);
    g_InVarCallback = true;
    SetVarString(g_VarAsrMaxSec, buf);
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_asrbox 变更回调: 归一化 0/1 并保存(v0.5.0 语音输入悬浮框开关)
void OnAsrBoxChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarAsrBox || !g_KeyInitDone) return;
    bool v = IsTruthy(g_VarAsrBox->m_pszString);
    g_AsrBox = v;
    if (!v) g_AsrBoxState = 0;          // 关掉时立刻收起面板
    g_InVarCallback = true;
    SetVarString(g_VarAsrBox, v ? "1" : "0");
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_voice_key 变更回调(v0.5.0 说话热键): 规范化键名 -> 内存 -> 引擎 bind -> 落盘.
// 控制台 p2ds_voice_key mouse3 与设置页点按钮走同一条路径(设置页只负责捕获键名).
// 键名只留 a-z/0-9(引擎键名: v / mouse3 / f5 / space ...), 空串 = 解绑.
void OnVoiceKeyChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarVoiceKey || !g_KeyInitDone) return;
    char key[24] = {0};
    size_t n = 0;
    const char* src = g_VarVoiceKey->m_pszString ? g_VarVoiceKey->m_pszString : "";
    for (size_t i = 0; src[i] && n + 1 < sizeof(key); ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') break;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) key[n++] = (char)c;
    }
    key[n] = 0;
    char oldKey[24];
    snprintf(oldKey, sizeof(oldKey), "%s", g_VoiceKey);
    snprintf(g_VoiceKey, sizeof(g_VoiceKey), "%s", key);
    g_InVarCallback = true;
    SetVarString(g_VarVoiceKey, g_VoiceKey);   // 归一化回写(玩家可能输入了 "MOUSE3")
    g_InVarCallback = false;
    ApplyVoiceKeyBind(oldKey[0] ? oldKey : nullptr, g_VoiceKey[0] ? g_VoiceKey : nullptr);
    SaveSettings();
    g_SaveFeedbackUntil = GetTickCount64() + 3000;
    if (g_VoiceKey[0]) {
        snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText),
                 "Voice key = %s (saved to settings.cfg)", g_VoiceKey);
    } else {
        snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
                 "Voice key cleared (saved to settings.cfg)");
    }
}


// p2ds_levelbrief 变更回调: 归一化 0/1 并保存(v0.5.0 首问附带关卡要点)
void OnLevelBriefChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarLevelBrief || !g_KeyInitDone) return;
    const bool v = IsTruthy(g_VarLevelBrief->m_pszString);
    g_LevelBrief = v;
    if (!v) g_LevelBriefLevel[0] = 0;   // 重新打开后允许再附一次
    g_InVarCallback = true;
    SetVarString(g_VarLevelBrief, v ? "1" : "0");
    g_InVarCallback = false;
    SaveSettings();
}

// p2ds_paintmode 变更回调: 归一化 0/1/2(绘制路径逃生阀, 诊断用, 不持久化)
void OnPaintModeChanged(void* var, const char* pOldValue, float flOldValue) {
    if (g_InVarCallback || !g_VarPaintMode) return;
    int v = 0;
    if (g_VarPaintMode->m_pszString) v = atoi(g_VarPaintMode->m_pszString);
    if (v < 0) v = 0;
    if (v > 2) v = 2;
    g_PaintMode = v;
    g_InVarCallback = true;
    SetVarString(g_VarPaintMode, v == 1 ? "1" : (v == 2 ? "2" : "0"));
    g_InVarCallback = false;
    ConsoleMsg("P2DS: paint mode = %d (%s)\n", v,
               v == 1 ? "panel-driven path"
                      : (v == 2 ? "forced per-frame Paint" : "auto"));
}

} // namespace (结束匿名命名空间)

// ============================================================================
// 对外接口
// ============================================================================
void TogglePopup() {
    g_PopupOpen = !g_PopupOpen;
}

bool IsPopupOpen() {
    return g_PopupOpen;
}

// 2026-08-29: 地图名统一剥掉 ".bsp" 后缀(LevelInit 的 pMapName 与 host_map
// 的值都可能带扩展名——用户实测 host_map = "sp_a1_intro1.bsp"). 若不剥:
// 元数据 level=sp_a1_intro1.bsp, AI 按元数据发 <<RL:sp_a1_intro1.bsp>> 会去
// 读 sp_a1_intro1.bsp.txt(不存在), 关卡描述永远读不到; 且 AI 判断换图/关卡
// 对照也会被后缀干扰.
static void StripBspSuffix(char* name, size_t cap) {
    if (!name || !name[0]) return;
    size_t len = strlen(name);
    if (len >= 5 && _stricmp(name + len - 4, ".bsp") == 0) {
        name[len - 4] = 0;
    }
}

void SetGameState(bool inLevel, bool simulating, const char* mapName) {
    if (inLevel != g_InLevel) {
        // 关卡状态切换时面板句柄会变化, 清空目标面板缓存,
        // 让钩子在新的界面场景里重新识别
        g_TopPanel = 0;
        g_PausePanel = 0;
        g_MenuPanel = 0;
        g_MenuCycleTick = 0;
        g_MenuCycleQpc = 0;
        g_MenuLastSeen = 0;
        g_MenuPrevLast = 0;
        g_MenuStableTop = 0;
        g_PauseSeenTick = 0;   // 旧地图的暂停面板信号作废
        g_CoopMenuOpen = false;   // 合作 Esc 菜单锁存复位(换图后旧句柄作废)
        g_CoopMenuPollUs = 0;
        if (!inLevel) {
            // 回到主菜单: 削减内容, 默认隐藏对话浮层(聊天按钮可再显示)
            g_ChatManualHidden = true;
            g_ChatInputFocused = false;
        }
    }
    g_InLevel = inLevel;
    g_Simulating = simulating;
    if (inLevel && mapName && mapName[0]) {
        snprintf(g_CurLevelName, sizeof(g_CurLevelName), "%s", mapName);
        StripBspSuffix(g_CurLevelName, sizeof(g_CurLevelName));   // 2026-08-29
        // 关卡要点回声(v0.5.0): 地图名真的变了才打一次 —— SetGameState 每帧都被调,
        // 不加这道比较会把同一关的要点刷满控制台
        if (strcmp(g_LevelLogLevel, g_CurLevelName) != 0) {
            LogLevelDesc(g_CurLevelName);
        }
    } else if (!inLevel) {
        g_CurLevelName[0] = 0;
        // 回主菜单: 清掉"本关"记录, 下次进同一关能再打一次控制台回声/再附一次要点
        g_LevelLogLevel[0] = 0;
        g_LevelBriefLevel[0] = 0;
    }
}

void PrintStatus() {
    ConsoleMsg("P2DS UI status:\n");
    ConsoleMsg("  panel hook: %d\n", g_Hooked);
    ConsoleMsg("  paint hook: hooked=%d verified=%d bad=%d calls=%d mode=%d\n",
               g_EngineVGuiHooked, g_PaintVerified, g_PaintHookBad,
               g_PaintHookCalls, g_PaintMode);
    ConsoleMsg("  draw bracket: resolved=%d failed=%d start=0x%X finish=0x%X code=%d starts=%d fins=%d\n",
               g_BracketResolved, g_BracketFailed,
               reinterpret_cast<uintptr_t>(g_StartDrawing),
               reinterpret_cast<uintptr_t>(g_FinishDrawing),
               g_ResolveFailCode, g_ResolveStarts, g_ResolveFins);
    ConsoleMsg("  surface: %d\n", g_Surface != nullptr);
    ConsoleMsg("  input system: %d\n", g_InputSystem != nullptr);
    ConsoleMsg("  font: %u tall=%d base=%d scale=%.2f\n",
               g_Font,
               (g_Font && GetFontTall) ? GetFontTall(g_Surface, g_Font) : 0,
               g_FontBaseTall,
               g_UIScale);
    ConsoleMsg("  screen: %dx%d\n", g_ScrW, g_ScrH);

    int iconValid = 0;
    if (g_Surface && IsTextureIDValid && g_IconTexture != -1) {
        iconValid = IsTextureIDValid(g_Surface, g_IconTexture);
    }
    int tw = 0, th = 0;
    if (g_Surface && DrawGetTextureSize && g_IconTexture != -1) {
        DrawGetTextureSize(g_Surface, g_IconTexture, tw, th);
    }
    ConsoleMsg("  icon texture: id=%d valid=%d size=%dx%d\n", g_IconTexture, iconValid, tw, th);
    ConsoleMsg("  panels: top=0x%X pause=0x%X menu=0x%X stableTop=0x%X\n",
               g_TopPanel, g_PausePanel, g_MenuPanel, g_MenuStableTop);
    for (int i = 0; i < 8; ++i) {
        if (g_PanelNames[i][0]) {
            ConsoleMsg("    recent panel: %s\n", g_PanelNames[i]);
        }
    }

    ConsoleMsg("  state: inLevel=%d simulating=%d visible=%d coop=%d engpaused=%d clpaused=%d menuopen=%d gameui=%d pauseslot=%d/%d/%d\n",
               g_InLevel, g_Simulating, InMenuOrPaused(),
               (g_CurLevelName[0] != 0 && strncmp(g_CurLevelName, "mp_", 3) == 0) ? 1 : 0,
               (IsPausedFn && g_EngineClient) ? (IsPausedFn(g_EngineClient) ? 1 : 0) : -1,
               (g_ClPausedVar && g_ClPausedVar->m_pszString &&
                strcmp(g_ClPausedVar->m_pszString, "1") == 0) ? 1 : 0,
               g_CoopMenuOpen ? 1 : 0,
               g_IsGameUIVisibleFn ? (g_IsGameUIVisibleFn(g_EngineVGui) ? 1 : 0) : -1,
               g_PauseSlotVerified ? 1 : 0, g_PauseSlotBad ? 1 : 0, g_PauseSlotSamples);
    ConsoleMsg("  popup: %s view=%d focus=%d\n",
               g_PopupOpen ? "open" : "closed", g_PopupView, g_FocusField);
    ConsoleMsg("  content dir: %s\n", g_ContentDir);
    ConsoleMsg("  model: %s (api: %s)\n", g_Model, ApiModelName(g_Model));
    ConsoleMsg("  key: %s (%d chars)\n",
               g_Key[0] ? "(set)" : "(empty)", (int)strlen(g_Key));
    ConsoleMsg("  commands: open=%d status=%d chat_clear=%d history=%d screenshot=%d snap=%d exit=%d wait=%d hold=%d stop=%d\n",
               g_CmdOpenUI && g_CmdOpenUI->m_bRegistered,
               g_CmdStatus && g_CmdStatus->m_bRegistered,
               g_CmdChatClear && g_CmdChatClear->m_bRegistered,
               g_CmdHistory && g_CmdHistory->m_bRegistered,
               g_CmdScreenshot && g_CmdScreenshot->m_bRegistered,
               g_CmdSnap && g_CmdSnap->m_bRegistered,
               g_CmdExit && g_CmdExit->m_bRegistered,
               g_CmdWait && g_CmdWait->m_bRegistered,
               g_CmdHold && g_CmdHold->m_bRegistered,
               g_CmdStop && g_CmdStop->m_bRegistered);
    ConsoleMsg("  screenshot: pending=%d last=%s\n", g_ScreenshotPending ? 1 : 0,
               g_ScreenshotLast[0] ? g_ScreenshotLast : "(none)");
    ConsoleMsg("  cvars: model=%d key=%d thinking=%d search=%d paintmode=%d autoplay=%d devmode=%d "
               "tts=%d tts_volume=%d tts_voice=%d tts_max_chars=%d asr=%d asr_send=%d asr_max_sec=%d asrbox=%d\n",
               g_VarModel != nullptr, g_VarKey != nullptr,
               g_VarThinking != nullptr, g_VarSearch != nullptr,
               g_VarPaintMode != nullptr, g_VarAutoPlay != nullptr,
               g_VarDevMode != nullptr,
               g_VarTts != nullptr, g_VarTtsVolume != nullptr, g_VarTtsVoice != nullptr,
               g_VarTtsMaxChars != nullptr,
               g_VarAsr != nullptr, g_VarAsrSend != nullptr, g_VarAsrMaxSec != nullptr,
               g_VarAsrBox != nullptr);
    ConsoleMsg("  cvar voice: voice_key=%d value=%s\n",
               g_VarVoiceKey != nullptr, g_VoiceKey[0] ? g_VoiceKey : "(none)");
    // v0.5.0 网页抓取(<<FETCH:url>>): cvar 存在性 / 开关 / 是否正在抓 / 抓哪个网址
    ConsoleMsg("  cvar fetch: fetch=%d enabled=%d waiting=%d url=%s\n",
               g_VarFetch != nullptr, g_FetchEnabled ? 1 : 0, g_WaitingFetch ? 1 : 0,
               g_WaitingFetchUrl[0] ? g_WaitingFetchUrl : "(none)");
    ConsoleMsg("  modes: thinking=%d search=%d vision=%d (model: %s api: %s)\n",
               g_Thinking ? 1 : 0, g_Search ? 1 : 0, g_Vision ? 1 : 0, g_Model,
               ApiModelName(g_Model));
    // v0.4.0 语音合成: 开关/音量/发音人/是否正在念
    ConsoleMsg("  tts: read-aloud=%d volume=%d voice=%s max_chars=%d busy=%d\n",
               g_Tts ? 1 : 0, g_TtsVolume, g_TtsVoice, g_TtsMaxChars,
               p2dsvoice::IsBusy() ? 1 : 0);
    // v0.5.0 语音输入(ASR): 开关 / 识别后是否直接发送 / 录音上限秒数 / 当前状态
    ConsoleMsg("  asr: enabled=%d send=%d max_sec=%d box=%d state=%s hotkey=%d key=%s listening=%d\n",
               g_Asr ? 1 : 0, g_AsrSend ? 1 : 0, g_AsrMaxSec, g_AsrBox ? 1 : 0,
               p2dsasr::IsRecording() ? "recording" : (p2dsasr::IsBusy() ? "recognizing" : "idle"),
               g_AsrHotkeyDown ? 1 : 0, g_VoiceKey[0] ? g_VoiceKey : "(none)",
               g_VoiceKeyListening ? 1 : 0);
    ConsoleMsg("  asr box: state=%d audio=%dms latency=%dms note=%.80s\n",
               g_AsrBoxState, g_AsrBoxAudioMs, g_AsrBoxLatencyMs,
               g_AsrBoxNote[0] ? g_AsrBoxNote : "-");
    ConsoleMsg("  level: name=%s brief=%d brief_sent_for=%s logged=%s\n",
               g_CurLevelName[0] ? g_CurLevelName : "-",
               g_LevelBrief ? 1 : 0,
               g_LevelBriefLevel[0] ? g_LevelBriefLevel : "-",
               g_LevelLogLevel[0] ? g_LevelLogLevel : "-");
    ConsoleMsg("  draw stats (current 1s): traverse=%d match=%d draw=%d dropped=%d paintcalls=%d paintdraws=%d\n",
               g_StatTraverseHits, g_StatMatchHits, g_StatDraws,
               g_StatDropped, g_StatPaintCalls, g_StatPaintDraws);
    ConsoleMsg("  ime: start=%d compmsg=%d compstr=%d result=%d end=%d char=%d pollstr=%d composing=%d\n",
               g_ImeStatStartMsg, g_ImeStatCompMsg, g_ImeStatCompStr,
               g_ImeStatResult, g_ImeStatEndMsg, g_ImeStatCharMsg,
               g_ImeStatPollStr, g_ImeComposing ? 1 : 0);
    ConsoleMsg("  say_test: state=%d\n", g_ChatState);
    ConsoleMsg("  chat overlay: lines=%d scroll=%d font=%u\n",
               g_ChatLineCount, g_ChatScroll, g_ChatFont);
    ConsoleMsg("  chat history: turns=%d session=%s\n",
               p2dshist::TurnCount(),
               p2dshist::SessionFile()[0] ? p2dshist::SessionFile() : "(none)");
    ConsoleMsg("  hud chat: %d\n", (g_HudChat && ChatPrintf) ? 1 : 0);
    ConsoleMsg("  engine server: %d\n",
               (g_EngineServer && UserMessageBegin && MessageEnd) ? 1 : 0);
}

// 每帧轮询 DeepSeek 对话请求; 成功后输出到自绘对话浮层(或游戏聊天旧路),
// 并把完整轮次(冻结的元数据 + 提问 + 回复)存入会话文件.
// 若回复含智能体文件命令(<<R:/<<RL:/<<W:), 执行并把结果作为新轮次继续提问
// (结果成为历史的一部分 => 追加式、前缀缓存稳定).
// p2ds_hold 持续状态轮询(每帧, 与 PollChat 同挂; QPC 时间制, 多路调用幂等).
// 受暂停影响的关键: g_HoldLastUs **每帧都更新**(暂停期间 Paint 路径也在跑),
// 但 elapsed 只在 g_Simulating 时累加——暂停/主菜单不计时, 恢复后接着走,
// 因此"真实游戏向前走 1 秒"在暂停时会被冻结.
// delta 防跳变: 暂停很久后第一帧 Paint 路径早已更新 last, 正常不会大;
// 兜底归零(>0.5s 视为异常, 不计入, 防卡顿后猛走).
// 2026-08-29+: 移动命令判定(撞墙检测只对移动做——jump/use/attack 瞬时,
// duck 无位移语义, wait 空命令无按键)
static bool IsMoveCmd(const char* cmd) {
    return cmd[0] && (strcmp(cmd, "forward") == 0 || strcmp(cmd, "back") == 0 ||
                      strcmp(cmd, "moveleft") == 0 || strcmp(cmd, "moveright") == 0);
}

void PollHoldQueue() {
    if (g_HoldCount <= 0) {
        g_HoldLastUs = NowQpcUs();
        return;
    }
    long long now = NowQpcUs();
    if (g_HoldLastUs == 0) {
        g_HoldLastUs = now;
        return;
    }
    long long delta = now - g_HoldLastUs;
    g_HoldLastUs = now;
    if (delta <= 0 || delta > 500000) delta = 0;   // 防跳变
    if (!g_Simulating) return;                     // 暂停不计时(受暂停影响)

    // 撞墙检测采样(2026-08-29 修复严重掉帧): GetLocalPos 内部走 datamap/
    // RecvTable 递归遍历(与 BuildMeta 同款重逻辑), 原实现每帧对每个移动条目
    // 调用, 用户实测游戏 300->9 fps(仅在移动命令按住期间)——改为**每 100ms
    // 采样一次本地坐标, 所有条目共享同一份**(400ms 判定窗口内至少 4 次采样,
    // 判定精度不受影响; 提前释放最多延迟 100ms, 可接受)
    static long long lastSampleUs = 0;
    float sampX = 0, sampY = 0, sampZ = 0;
    bool hasSample = false;
    if (now - lastSampleUs >= 100000) {
        lastSampleUs = now;
        hasSample = p2dmeta::GetLocalPos(&sampX, &sampY, &sampZ);
    }

    for (int i = 0; i < g_HoldCount; ++i) {
        PendingHold& h = g_HoldQueue[i];
        h.elapsedUs += delta;
        // 延迟开始(2026-08-29, 瞬时动作连写串行化): elapsedUs 从负到 0 的
        // 瞬间才真正按下——延迟条目的 +xxx 不能在入队时执行(那样所有串行
        // 条目都在时刻 0 按下, 延迟失去意义); 空命令(纯计时占位)跳过
        if (!h.pressed && h.elapsedUs >= 0 && h.cmd[0]) {
            h.pressed = true;
            char press[80];
            snprintf(press, sizeof(press), "%c%s",
                     h.releaseOnStart ? '-' : '+', h.cmd);
            if (ExecuteClientCmd && g_EngineClient) {
                ExecuteClientCmd(g_EngineClient, press);
                ConsoleMsg("P2DS: p2ds_hold: %s\n", press);
            }
        }
        // 撞墙检测基准(2026-08-29+): 条目生效(按下)后记录一次本地坐标——
        // 每批动作只发生几次(低频, 不做节流)
        if (!h.hasStartPos && h.pressed) {
            h.hasStartPos = p2dmeta::GetLocalPos(&h.sx, &h.sy, &h.sz);
        }
        // 撞墙检测(2026-08-29+, 用户实测: AI 总撞墙)——移动命令按住 >=400ms
        // 后位移仍 <12 单位 = 被障碍物挡住(顶墙): 提前释放(剩余时长不白等,
        // 观察循环立刻截图回传), 并记入 g_HoldBlockedCmd 让回传消息附加
        // [撞墙提示] 给 AI(视觉模型描述"太暗看不清"时这是唯一可靠反馈)
        // 坐标用上面的 100ms 节流采样(所有条目共享, 防掉帧)
        if (!h.blocked && h.hasStartPos && hasSample && h.elapsedUs >= 400000 &&
            IsMoveCmd(h.cmd)) {
            float dx = sampX - h.sx, dy = sampY - h.sy;
            float dist = sqrtf(dx * dx + dy * dy);
            if (dist < 12.0f) {
                h.blocked = true;
                snprintf(g_HoldBlockedCmd, sizeof(g_HoldBlockedCmd), "%s", h.cmd);
                ++g_HoldBlockedCount;   // 2026-08-29+: 连续计数(回传提示分级用)
                ConsoleMsg("P2DS: p2ds_hold: %s blocked (moved %.1f units, "
                           "blocked#%d), releasing early\n",
                           h.cmd, dist, g_HoldBlockedCount);
            }
        }
        if (!h.blocked && h.elapsedUs < h.durationUs) continue;
        // 到期或被挡: 执行相反符号命令(释放/按下); 空命令(纯计时占位)只出队不执行
        char rel[80];
        snprintf(rel, sizeof(rel), "%c%s",
                 h.releaseOnStart ? '+' : '-', h.cmd);
        if (h.cmd[0] && ExecuteClientCmd && g_EngineClient) {
            ExecuteClientCmd(g_EngineClient, rel);
            if (h.blocked) {
                ConsoleMsg("P2DS: p2ds_hold: %s (blocked, early release)\n", h.cmd);
            } else {
                ConsoleMsg("P2DS: p2ds_hold: %s\n", rel);
            }
        }
        memmove(&g_HoldQueue[i], &g_HoldQueue[i + 1],
                (size_t)(g_HoldCount - i - 1) * sizeof(PendingHold));
        --g_HoldCount;
        --i;   // 补位元素还要检查
    }
}

// p2ds_wait 到期轮询(每帧, 与 PollChat 同挂; 时间制, 多路调用幂等).
// 到期指令经 ExecuteClientCmd 缓冲执行, 不嵌套在命令回调栈里(与 p2ds_exit 同理).
// 已执行条目用 memmove 前移, 同帧到期的多条按排队顺序执行(先进先出).
void PollWaitQueue() {
    if (g_WaitCount <= 0) return;
    long long now = NowQpcUs();
    for (int i = 0; i < g_WaitCount; ++i) {
        if (now < g_WaitQueue[i].deadlineUs) continue;
        if (ExecuteClientCmd && g_EngineClient) {
            ConsoleMsg("P2DS: p2ds_wait: exec %s\n", g_WaitQueue[i].cmd);
            ExecuteClientCmd(g_EngineClient, g_WaitQueue[i].cmd);
        } else {
            ConsoleMsg("P2DS: p2ds_wait: cannot exec, channel not ready\n");
        }
        memmove(&g_WaitQueue[i], &g_WaitQueue[i + 1],
                (size_t)(g_WaitCount - i - 1) * sizeof(PendingWait));
        --g_WaitCount;
        --i;   // 补位元素还要检查
    }
}

// p2ds_exit 延迟卸载轮询(每帧, 与 PollChat 同挂: GameFrame + Paint 双路).
// 时间制(QPC 微秒): PaintTraverse 路径一帧可能多次调 PollChat, 帧计数会一帧走完;
// 到期后只执行一次(执行完清 g_ExitPending).
void PollExitUnload() {
    if (!g_ExitPending) return;
    if (g_ExitViaCbuf) {
        // 正常情况: 引擎下一帧执行 plugin_unload -> Unload -> Shutdown 会清掉
        // g_ExitPending(本函数从此不再跑). 3 秒后本函数还在跑 = 命令没生效
        // (缓冲没执行: slot 语义/解析目标不对), 打印诊断并提示手动卸载,
        // 不再自动重试(避免在插件回调栈上触发卸载崩溃).
        if (NowQpcUs() < g_ExitDeadlineUs) return;
        g_ExitPending = false;
        g_ExitViaCbuf = false;
        ConsoleMsg("P2DS: WARNING: plugin_unload did not take effect in 3s\n");
        ConsoleMsg("P2DS: manual fallback: run \"plugin_unload %d\" in the console\n",
                   g_ExitUnloadIndex);
        return;
    }
    if (NowQpcUs() < g_ExitDeadlineUs) return;
    g_ExitPending = false;
    if (g_ExitUnloadIndex >= 0 && ExecuteClientCmd && g_EngineClient) {
        char cmd[64];
        snprintf(cmd, sizeof(cmd), "plugin_unload %d", g_ExitUnloadIndex);
        ConsoleMsg("P2DS: p2ds_exit: %s\n", cmd);
        ExecuteClientCmd(g_EngineClient, cmd);   // 缓冲执行: 引擎侧调 Unload() -> Shutdown
    }
    g_ExitUnloadIndex = -1;
}

// 语音输入(ASR)结果轮询(v0.5.0, 2026-11-14): 录音/上传都在 P2dsAsr.cpp 的工作线程,
// 这里在主线程取走结果并落地(挂 PollChat 无条件链, 与 PollVisionStep 并列)。
// 为什么默认识别完直接发送: 游玩中对话浮层只在菜单/暂停可见, 只把文字填进输入框
// 玩家根本看不到; p2ds_asr_send 0 可改回"只填框不发送"。聊天正忙(ChatBusy)时也
// 只填框, 免得把上一轮回复/工具循环打断。
void PollAsrResult() {
    char text[4096] = {0};
    int durationMs = 0;
    if (!p2dsasr::TakeResult(text, sizeof(text), &durationMs)) {
        return;
    }
    // 首尾空白清掉(识别结果偶尔带前后空格)
    char* p = text;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    size_t len = strlen(p);
    while (len > 0) {
        const char c = p[len - 1];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') break;
        p[--len] = 0;
    }
    if (!p[0]) {
        ConsoleMsg("P2DS: asr: empty text, ignored\n");
        AsrBoxSet(4, "empty text - nothing recognized");
        return;
    }
    if (p != text) {
        memmove(text, p, len + 1);
    }
    ConsoleMsg("P2DS: asr: %d ms: %.300s\n", durationMs, text);

    // 输入框是 1024 字节的镜像缓冲(g_ChatInput), 而一口气说几十秒的识别文本可能更长:
    // 先按 UTF-8 安全截断到放得下, 保证"原生编辑框"与"镜像缓冲"内容**一致**——
    // 否则会出现框里显示一半、发出去的却是另一半的怪状态(截断不能劈多字节字符)
    bool cutOff = false;
    if (len >= sizeof(g_ChatInput)) {
        size_t cut = sizeof(g_ChatInput) - 1;
        while (cut > 0 && ((static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)) --cut;
        text[cut] = 0;
        len = cut;
        cutOff = true;
        ConsoleMsg("P2DS: asr: text truncated to %u bytes (input box limit)\n",
                   static_cast<unsigned>(cut));
    }

    // 悬浮框: 把识别文本 + 音频时长 + 识别耗时摆到屏幕上(游玩时也看得见);
    // 具体处置(直接发送/只填框/截断)在下面的各出口用 AsrBoxSet(3, ...) 补上
    g_AsrBoxAudioMs   = durationMs;
    g_AsrBoxLatencyMs = (g_AsrBoxStopTick && GetTickCount64() > g_AsrBoxStopTick)
                      ? static_cast<int>(GetTickCount64() - g_AsrBoxStopTick) : 0;
    snprintf(g_AsrBoxText, sizeof(g_AsrBoxText), "%s", text);

    // 原生编辑框(宽字符) + 镜像缓冲一起填, 与玩家自己打字后的状态一致
    if (g_ChatEdit && IsWindow(g_ChatEdit)) {
        wchar_t wbuf[1024] = {0};   // 1024 字节 UTF-8 最坏情况(全 ASCII)也是 1024 宽字符
        if (MultiByteToWideChar(CP_UTF8, 0, text, -1, wbuf, 1024) > 0) {
            SetWindowTextW(g_ChatEdit, wbuf);
        }
    }
    snprintf(g_ChatInput, sizeof(g_ChatInput), "%s", text);
    g_ChatCursor   = strlen(g_ChatInput);
    g_ChatViewFrom = 0;

    if (!g_AsrSend) {
        g_ChatInputFocused = true;
        ConsoleMsg("P2DS: asr: put in the input box (p2ds_asr_send 0)\n");
        AsrBoxSet(3, cutOff ? "put in the input box (truncated to fit)"
                            : "put in the input box (p2ds_asr_send 0)");
        return;
    }
    if (ChatBusy()) {
        g_ChatInputFocused = true;
        ConsoleMsg("P2DS: asr: chat is busy, text kept in the input box (press Enter to send)\n");
        AsrBoxSet(3, "AI is answering - text kept in the input box, press Enter");
        return;
    }

    // 直接发送: 清空输入框(原生 + 镜像缓冲), 与 SendSnapNote 同款; AskDeepSeek 自己
    // 会把玩家这一句加进浮层并落历史
    if (g_ChatEdit && IsWindow(g_ChatEdit)) SetWindowTextW(g_ChatEdit, L"");
    g_ChatInput[0] = 0;
    g_ChatCursor   = 0;
    g_ChatViewFrom = 0;
    g_ChatInputFocused = false;
    ConsoleMsg("P2DS: asr: sending as question\n");
    AsrBoxSet(3, cutOff ? "sent as a question (truncated to fit)" : "sent as a question");
    AskDeepSeek(text);
}

// ---- 网页抓取(<<FETCH:url>>, 2026-11-14, v0.5.0)的辅助函数 ----
// 大小写不敏感的子串查找(只用于 <<FETCH:>> 这种固定标记)
const char* NoCaseFind(const char* hay, const char* needle) {
    if (!hay || !needle || !needle[0]) return nullptr;
    const size_t nl = strlen(needle);
    for (const char* p = hay; *p; ++p) {
        size_t k = 0;
        while (k < nl && p[k] &&
               (((p[k] >= 'A' && p[k] <= 'Z') ? p[k] + 32 : p[k]) ==
                ((needle[k] >= 'A' && needle[k] <= 'Z') ? needle[k] + 32 : needle[k]))) {
            ++k;
        }
        if (k == nl) return p;
    }
    return nullptr;
}

// 从 AI 回复里取 <<FETCH:url>>(取第一个); 有就返回 true 并把网址写进 out.
// 标记本身留在回复里不影响显示——这一轮不会进浮层; 需要兜底显示时先用
// StripFetchMarker 抹掉, 否则玩家会看到一坨 <<FETCH:...>>
bool TakeFetchUrl(const char* reply, char* out, size_t cap) {
    const char* p = reply ? NoCaseFind(reply, "<<FETCH:") : nullptr;
    if (!p || !out || cap < 2) return false;
    p += 8;
    while (*p == ' ' || *p == '\t') ++p;
    const char* e = strstr(p, ">>");
    if (!e) return false;
    size_t len = static_cast<size_t>(e - p);
    while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) --len;
    if (len == 0) return false;
    if (len > cap - 1) len = cap - 1;
    memcpy(out, p, len);
    out[len] = 0;
    return out[0] != 0;
}

// 把 <<FETCH:...>> 从文本里抹掉(就地, 可能多个). 找不到原样不动.
void StripFetchMarker(char* text) {
    if (!text) return;
    for (;;) {
        char* p = const_cast<char*>(NoCaseFind(text, "<<FETCH:"));
        if (!p) return;
        char* e = strstr(p, ">>");
        if (!e) return;
        memmove(p, e + 2, strlen(e + 2) + 1);
    }
}

// 工具轮次继续(v0.5.0 抽出, 供网页抓取路径复用; 语义与 PollVisionStep 尾部一致):
// 还有轮次(或 autoplay 循环中)就静默追问模型(结果入史, 玩家无感); 轮次用尽就把
// 结果写进历史并显示原命令回复兜底——历史完整性优先, 后续请求前缀稳定缓存才命中.
void ContinueToolRound(char* toolResult, const char* origReply, const char* logTag) {
    const bool autoLoop = (g_AutoPlay && g_AutoPlayLoop);
    if (autoLoop || g_ToolRoundsLeft > 0) {
        if (!autoLoop) --g_ToolRoundsLeft;
        g_InToolLoop = true;
        AskDeepSeek(toolResult);
        g_InToolLoop = false;
        return;
    }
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
    p2dshist::RecordToolResult(metaTime, metaLevel, metaPlayer, toolResult);
    SayChat((origReply && origReply[0]) ? origReply : "(工具结果已记录)");
    ConsoleMsg("P2DS: agent round limit reached after %s (tool result recorded)\n", logTag);
}

void PollChat() {
    PollHoldQueue();
    PollWaitQueue();
    PollExitUnload();
    PollLevelWrite();      // 关卡描述后台补写(2026-08-29; 每帧最多 4 个, 幂等)
    PollAutoPlayWatch();
    PollPendingScreenshot();   // 截图异步写出轮询(无条件路径, 见 PollPendingScreenshot 注释)
    PollSnapPendingSend();     // Snap 延迟发送轮询(0.2s 后截图+发送, 2026-08-23)
    PollVisionStep();          // 识图(<<SEE:>>)结果轮询(无条件路径; 见 PollVisionStep 注释)
    PollFetchStep();           // 网页抓取(<<FETCH:>>)结果轮询(无条件路径, 见 PollFetchStep 注释)
    PollAsrResult();           // 语音输入识别结果轮询(v0.5.0; 无条件路径, 见 PollAsrResult 注释)
    PollAsrBox();              // 语音输入悬浮框状态推进(必须在 PollAsrResult 之后, 见其注释)
    // 说话热键(v0.5.0): 启动后一次性把 settings.cfg 里的键名 bind 进引擎.
    // 放在这里(而不是 Init)是因为 Init 阶段引擎命令缓冲还没就绪, bind 会被丢掉;
    // g_VoiceKeyBindApplied 保证只执行一次.
    if (!g_VoiceKeyBindApplied && g_KeyInitDone) {
        g_VoiceKeyBindApplied = true;
        if (g_VoiceKey[0]) ApplyVoiceKeyBind(nullptr, g_VoiceKey);
    }
    if (g_ChatState != 1) {
        // 空闲门控(2026-08-22): Clear 强制停止后, 迟到的网络终态静默排空并复位——
        // 否则 p2dsnet 状态机卡在终态, 下次 StartChatRequest 报"已有请求在跑";
        // PollChatState 读到终态(2/3)会自动复位回 0
        p2dsnet::PollChatState();
        return;
    }
    int s = p2dsnet::PollChatState();
    if (s == 1) return;
    g_ChatState = s;
    if (s == 2) {
        const char* reply = p2dsnet::GetChatReply();
        if (reply && reply[0]) {
            if (p2dshist::CompleteTurn(reply)) {
                // (2026-08-29: "turn stored" 每轮一条已移除——会话名加载时打过,
                // 排查看 << assistant 行即可)
            } else {
                ConsoleMsg("P2DS: WARNING: reply without pending turn (not stored)\n");
            }

            // 智能体文件命令: 执行文件读写, 结果作为新用户轮次自动追问模型.
            // 中间轮次(命令回复与工具结果)对用户透明: 只进历史不进浮层;
            // 最终回答(无命令)才显示.
            char* toolResult = static_cast<char*>(malloc(32768));   // 堆: 工具结果缓冲(2026-08-24, 防 32KB 栈)
            if (!toolResult) {
                SayChat(reply);
                ConsoleMsg("P2DS: out of memory for tool result\n");
                return;
            }
            int cmds = p2dsagent::ProcessCommands(reply, toolResult, 32768);
            // 2026-08-24: <<A:>> 动作协议(autoplay 方案 A)与 FileAgent 命令并列解析,
            // 结果追加在工具结果后面, 一起进入工具循环(对玩家透明)
            int actionCmds = ProcessAutoPlayActions(
                reply, toolResult + strlen(toolResult),
                32768 - static_cast<int>(strlen(toolResult)));
            cmds += actionCmds;
            // 网页抓取(2026-11-14): AI 想读某一页时输出 <<FETCH:url>>. 这一轮不进浮层,
            // 挂起工具循环; 正文回来后由 PollFetchStep 并进工具结果继续追问.
            char fetchUrl[1024] = {0};
            const bool fetchPending =
                g_FetchEnabled && TakeFetchUrl(reply, fetchUrl, sizeof(fetchUrl));
            // 2026-08-24+: 本回复若含 <<C:p2ds_stop>>, CmdStop 已执行
            // StopAutoPlay(标志已置)——停止流程已完成, 不再追问/显示/记录,
            // 否则停止后还多一轮对话(玩家看到多余回复)
            if (g_NoAskAfterStop) {
                g_NoAskAfterStop = false;
                free(toolResult);
                return;
            }
            if (fetchPending) {
                // 抓取期间工具循环挂起(与 <<SEE:>> 同款), 玩家无感
                if (g_Key[0] && p2dsnet::StartFetchRequest(g_Key, fetchUrl)) {
                    snprintf(g_WaitingFetchUrl, sizeof(g_WaitingFetchUrl), "%s", fetchUrl);
                    snprintf(g_WaitingToolResult, sizeof(g_WaitingToolResult), "%s",
                             toolResult);
                    snprintf(g_WaitingOrigReply, sizeof(g_WaitingOrigReply), "%s", reply);
                    StripFetchMarker(g_WaitingOrigReply);   // 兜底显示别把标记念给玩家
                    g_WaitingFetch = true;
                    g_ChatState = 0;   // 对话请求已结束, 挂起期间不占对话状态
                    ConsoleMsg("P2DS: <<FETCH:>> %s (page fetching, tool loop paused)\n",
                               fetchUrl);
                    free(toolResult);
                    return;
                }
                // 起不来(无 key / 已有抓取在跑): 把失败当工具结果继续问, 让 AI 换个办法
                size_t cur = strlen(toolResult);
                snprintf(toolResult + cur, 32768 - cur,
                         "[抓取失败] 抓不到 %s(API key 为空或已有抓取在进行)\n",
                         fetchUrl);
                char origCopy[4096];
                snprintf(origCopy, sizeof(origCopy), "%s", reply);
                StripFetchMarker(origCopy);
                ConsoleMsg("P2DS: WARNING: cannot start fetch: %s\n", fetchUrl);
                ContinueToolRound(toolResult, origCopy, "fetch");
                free(toolResult);
                return;
            }
            if (cmds > 0) {
                // <<SEE:>> 识图(2026-08-23): 图片→视觉模型是异步网络请求, 先把工具
                // 循环挂起; 描述回来后由 PollVisionStep 追加结果并继续追问(不进浮层)
                char seePath[MAX_PATH] = {0};
                char seeName[80] = {0};
                bool seePending = p2dsagent::TakePendingSee(seePath, sizeof(seePath),
                                                            seeName, sizeof(seeName));
                if (seePending && !g_Vision) {
                    // 2026-08-29: 不支持看图的模型拒绝 <<SEE:>>——主提示词已声明
                    // "看不了图就不要假装"; 插件端保持一致: 误发 <<SEE:>> 时不再白调
                    // 一次视觉 API, 结果入史让 AI 知道要请玩家把 Model 切到 Flash
                    // (2026-11-14: 识图模式并入 Flash, 只有 Pro 会走到这里)
                    size_t cur = strlen(toolResult);
                    snprintf(toolResult + cur, 32768 - cur,
                             "[识图失败] 当前模型(Pro)不接受图片输入, 看不了图. "
                             "请让玩家在设置里把 Model 切到 Flash 再让我看\n");
                    ConsoleMsg("P2DS: <<SEE:>> rejected (model has no vision)\n");
                    seePending = false;   // 挂起已由 TakePendingSee 取走清空, 此处仅跳过识别分支
                }
                if (seePending && g_Key[0] &&
                    p2dsnet::StartVisionRequest(g_Key, P2DS_API_VISION, seePath,
                                                P2DS_SEE_PROMPT)) {
                    snprintf(g_WaitingSeeName, sizeof(g_WaitingSeeName), "%s", seeName);
                    snprintf(g_WaitingToolResult, sizeof(g_WaitingToolResult), "%s",
                             toolResult);
                    snprintf(g_WaitingOrigReply, sizeof(g_WaitingOrigReply), "%s", reply);
                    g_WaitingVision = true;
                    g_ChatState = 0;   // 对话请求已结束, 挂起期间不占对话状态
                } else {
                    if (seePending) {
                        size_t cur = strlen(toolResult);
                        snprintf(toolResult + cur, 32768 - cur,
                                 "[识图失败] 视觉通道不可用(API key 为空或已有识图请求在跑)\n");
                    }
                    ConsoleMsg("P2DS: agent round: %d commands (silent)\n", cmds);
                    // (2026-08-29: 该行保留——工具轮计数对排查轮次消耗有用)
                    // 2026-08-24 autoplay 修复: 动作轮次不再"立即追问"——挂起观察
                    // (等 p2ds_hold 全部结束 / 1.5 秒静止 -> 截图 -> 拼动作结果回传),
                    // 否则工具 8 轮上限很快耗尽, AI 卡死在"[agent tool result
                    // recorded]"无人追问; autoplay 循环内轮次视为无限(防呆由
                    // 观察循环的卡住检测 + 玩家 Stop 承担).
                    bool autoLoop = (g_AutoPlay && g_AutoPlayLoop);
                    if (actionCmds > 0 && autoLoop && g_DevMode) {
                        // 2026-08-29: 开发者模式手动回合制——动作批执行后**不挂起
                        // 观察、不自动截图回传**, 把回复(含动作行)显示给开发者看,
                        // 等玩家发下一条消息驱动下一轮(玩家说"继续"即按计划行动)
                        g_WaitingToolResult[0] = 0;
                        SayChat(reply);
                        ConsoleMsg("P2DS: autoplay: dev mode - actions shown, "
                                   "waiting for player message (auto-watch paused)\n");
                    } else if (actionCmds > 0 && autoLoop) {
                        snprintf(g_WaitingToolResult, sizeof(g_WaitingToolResult),
                                 "%s", toolResult);   // 动作结果挂起, 截图完成后拼回
                        g_WaitingOrigReply[0] = 0;
                        g_WaitingSeeName[0] = 0;
                        // 2026-08-29: 诊断——动作轮回复的文字量. 回复字符数远大于
                        // 动作行本身 = AI 没遵守"动作轮零文字"(提示词 §5.2 纪律 7),
                        // 废话只会拖慢回合(用户实测每步 10~25 秒与输出过长强相关)
                        ConsoleMsg("P2DS: autoplay: action batch: %d actions, "
                                   "reply %d chars (text >> actions = verbose)\n",
                                   actionCmds, (int)strlen(reply));
                        AutoPlayWatchStart();
                    } else if (autoLoop || g_ToolRoundsLeft > 0) {
                        if (!autoLoop) --g_ToolRoundsLeft;
                        g_InToolLoop = true;
                        AskDeepSeek(toolResult);   // 结果进历史 + 继续问, 不进浮层
                        g_InToolLoop = false;
                    } else {
                    // 轮次上限: 工具结果也写入历史(防历史缺段), 但不再追问;
                    // 历史完整性 => 后续请求前缀稳定, 上下文缓存可命中.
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
                    p2dshist::RecordToolResult(metaTime, metaLevel, metaPlayer, toolResult);
                    SayChat(reply);   // 至少显示这条命令回复
                    ConsoleMsg("P2DS: agent round limit reached (tool result recorded)\n");
                }
                }   // 关闭 <<SEE:>> 挂起失败的 else 块
            } else {
                SayChat(reply);       // 最终回答(或普通回复)正常显示
                // 2026-08-24 autoplay: 模型输出结束 -> 启动静止观察(1.5 秒无移动
                // 或等 p2ds_hold 全部结束后自动截图给 AI, 见 PollAutoPlayWatch)
                // 2026-08-29: 开发者模式下不启动自动观察——回复已显示, 等玩家
                // 发消息驱动下一轮(手动回合制)
                if (g_AutoPlay && g_AutoPlayLoop && !g_DevMode &&
                    !g_AutoWatchPending) {
                    AutoPlayWatchStart();
                }
            }
            // 2026-08-29: AI 回复全文上控制台(排查用; 换行压缩, 超长截断到 2KB;
            // 原 "DeepSeek replied (N chars)" 行已并入本行)
            {
                char oneLine[2048];
                size_t rl = strlen(reply);
                size_t take = (rl < sizeof(oneLine) - 1) ? rl : sizeof(oneLine) - 1;
                memcpy(oneLine, reply, take);
                oneLine[take] = 0;
                for (char* p = oneLine; *p; ++p) {
                    if (*p == '\n' || *p == '\r') *p = ' ';
                }
                ConsoleMsg("P2DS: << assistant: %s%s\n", oneLine,
                           take < rl ? " ..." : "");
            }
            free(toolResult);
        } else {
            p2dshist::CancelPending();
            ConsoleMsg("P2DS: chat request returned empty reply\n");
        }
    } else {
        p2dshist::CancelPending();
        ConsoleMsg("P2DS: chat request failed: %s\n", p2dsnet::GetChatReply());
        // 2026-08-29+: autoplay 中请求失败 -> 结束自动游玩并把错误显示给玩家——
        // 旧版失败只打控制台, autoplay 输入框仍锁定(ChatBusy 含 g_AutoPlayLoop),
        // 玩家不知道失败、也无法操作, 只能按 Stop 猜; 现在自动退出并解锁,
        // 错误信息追加在重载的普通历史之后, 保证浮层可见
        if (g_AutoPlay) {
            char errMsg[640];
            snprintf(errMsg, sizeof(errMsg),
                     "[自动游玩] 请求失败: %s (已退出自动游玩, 输入已解锁)\n",
                     p2dsnet::GetChatReply());
            StopAutoPlay();
            AddChatLine(false, errMsg);
        }
    }
}

// 识图(<<SEE:>>)结果轮询(2026-08-23): 视觉请求完成后, 把描述文本追加进同轮的
// 工具结果(与 R/RL/W/C 的结果拼在一起), 继续被挂起的工具循环——结果入史 +
// 追问模型, 玩家只看到最终回答. 挂在 PollChat 无条件路径(PollChat 幂等, 安全).
// 2026-08-24 新增**autoplay 自动识图路径**(g_AutoShotVision): 观察循环截图完成后
// 插件直接调视觉模型, 描述回来后把"动作结果 + [自动游玩] 静止1.5秒... + 描述"
// 一次回传 AI——省去 AI 先发 <<SEE:>> 的一轮往返(token/时间双优化);
// 普通玩家 SEE 挂起仍走下方原逻辑(轮次判断 -> AskDeepSeek).
void PollVisionStep() {
    if (!g_WaitingVision) {
        p2dsnet::PollVisionState();   // 排空迟到终态(与 PollChatState 同款)
        return;
    }
    int s = p2dsnet::PollVisionState();
    if (s == 1) return;               // 请求中
    g_WaitingVision = false;

    char* toolResult = static_cast<char*>(malloc(32768));   // 堆(2026-08-24, 防 32KB 栈)
    if (!toolResult) {
        SayChat(g_WaitingOrigReply[0] ? g_WaitingOrigReply : "(识图结果处理失败)");
        ConsoleMsg("P2DS: out of memory for vision tool result\n");
        return;
    }
    snprintf(toolResult, 32768, "%s", g_WaitingToolResult);
    if (s == 2) {
        const char* desc = p2dsnet::GetVisionReply();
        size_t cur = strlen(toolResult);
        snprintf(toolResult + cur, 32768 - cur,
                 "[截图 %s 的描述]\n%s\n",
                 g_WaitingSeeName[0] ? g_WaitingSeeName : "(unnamed)",
                 (desc && desc[0]) ? desc : "(空描述)");
        ConsoleMsg("P2DS: vision result received (%d chars)\n",
                   static_cast<int>(desc ? strlen(desc) : 0));
    } else {
        const char* err = p2dsnet::GetVisionReply();
        size_t cur = strlen(toolResult);
        snprintf(toolResult + cur, 32768 - cur,
                 "[识图失败] 视觉模型未能读取图片: %s\n",
                 (err && err[0]) ? err : "unknown error");
    }

    // 2026-08-24: autoplay 自动识图分支——描述回来直接拼"动作结果+静止通知+描述"
    // 一起回传 AI(加速: 省去 AI 的 <<SEE:>> 往返); 普通 SEE 挂起走下方原逻辑
    if (g_AutoShotVision) {
        g_AutoShotVision = false;
        char msg[4096];
        // 2026-08-24 token 优化: 固定行为说明(继续动作/可 p2ds_stop/静止消息含义)
        // 已写入系统提示词 §6——回传只保留动态信息: 动作结果 + 极简静止通知(描述在 toolResult 尾部)
        // 2026-08-29+: 撞墙检测结果附加 [撞墙提示](按次数分级, 见 AppendBlockedHint)
        char hint[160];
        hint[0] = 0;
        AppendBlockedHint(hint, sizeof(hint));
        snprintf(msg, sizeof(msg),
                 "[自动游玩] 静止1.5秒(或动作结束), 截图: %s.%s\n%s",
                 g_LastShotName, hint, toolResult);
        g_WaitingToolResult[0] = 0;
        free(toolResult);
        AskDeepSeek(msg);
        return;
    }

    // 2026-08-24: autoplay 循环内轮次视为无限(识图描述回传后继续追问)
    bool autoLoopV = (g_AutoPlay && g_AutoPlayLoop);
    if (autoLoopV || g_ToolRoundsLeft > 0) {
        if (!autoLoopV) --g_ToolRoundsLeft;
        g_InToolLoop = true;
        AskDeepSeek(toolResult);   // 结果进历史 + 继续问, 不进浮层
        g_InToolLoop = false;
    } else {
        // 轮次上限: 工具结果也写入历史(防历史缺段), 并显示原命令回复兜底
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
        p2dshist::RecordToolResult(metaTime, metaLevel, metaPlayer, toolResult);
        SayChat(g_WaitingOrigReply[0] ? g_WaitingOrigReply : "(识图结果已记录)");
        ConsoleMsg("P2DS: agent round limit reached after vision (tool result recorded)\n");
    }
    g_WaitingSeeName[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
    free(toolResult);
}

// 网页抓取(<<FETCH:>>)结果轮询(v0.5.0, 2026-11-14): 与 PollVisionStep 同款——
// 页面正文回来后拼进同轮工具结果, 继续被挂起的工具循环(结果入史 + 静默追问模型),
// 玩家只看到最终回答. 挂在 PollChat 无条件路径(PollChat 幂等, 安全).
void PollFetchStep() {
    if (!g_WaitingFetch) {
        p2dsnet::PollFetchState();   // 排空迟到终态(与 PollChatState 同款)
        return;
    }
    const int s = p2dsnet::PollFetchState();
    if (s == 1) return;              // 请求中
    g_WaitingFetch = false;

    char* toolResult = static_cast<char*>(malloc(32768));   // 堆(正文最长 24 KB + 包装)
    if (!toolResult) {
        SayChat(g_WaitingOrigReply[0] ? g_WaitingOrigReply : "(网页抓取结果处理失败)");
        ConsoleMsg("P2DS: out of memory for fetch tool result\n");
        g_WaitingFetchUrl[0] = 0;
        return;
    }
    snprintf(toolResult, 32768, "%s", g_WaitingToolResult);
    if (s == 2) {
        const char* title = p2dsnet::GetFetchTitle();
        const char* body = p2dsnet::GetFetchBody();
        const size_t cur = strlen(toolResult);
        snprintf(toolResult + cur, 32768 - cur,
                 "[网页 %s]\n标题: %s\n正文(Markdown, 已截断):\n%s\n[/网页]\n",
                 g_WaitingFetchUrl, (title && title[0]) ? title : "(无标题)",
                 (body && body[0]) ? body : "(空正文)");
        ConsoleMsg("P2DS: fetch result received (%d chars)\n",
                   static_cast<int>(body ? strlen(body) : 0));
    } else {
        const char* err = p2dsnet::GetFetchError();
        const char* safeErr = (err && err[0]) ? err : "unknown error";
        const size_t cur = strlen(toolResult);
        snprintf(toolResult + cur, 32768 - cur,
                 "[抓取失败] 抓不到 %s: %s\n"
                 "(不要用同一个网址反复重试; 谷歌/搜索结果页/需要登录或靠 JS 渲染的站点"
                 "本来就抓不到, 直接告诉玩家读不了这一页)\n",
                 g_WaitingFetchUrl, safeErr);
        ConsoleMsg("P2DS: fetch failed: %s\n", safeErr);
    }
    ContinueToolRound(toolResult, g_WaitingOrigReply, "fetch");
    g_WaitingFetchUrl[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
    free(toolResult);
}

// ============================================================================
// 初始化 / 关闭 -- 对外接口(必须位于匿名命名空间之外)
// ============================================================================
bool Init(CreateInterfaceFn engineFactory) {
    if (g_Hooked) return true;

    // 0. 重置状态
    s_WasLButtonDown = false;
    for (int i = 0; i < 256; ++i) s_KeyPrev[i] = false;
    g_LastIconTryTick = 0;
    g_PopupOpen = false;
    g_PopupView = 0;
    g_FocusField = 0;
    g_Dragging = false;
    g_BarXInited = false;
    g_BarY = 18;
    g_InLevel = false;
    g_Simulating = false;
    g_TopPanel = 0;
    g_PausePanel = 0;
    g_MenuPanel = 0;
    g_MenuCycleTick = 0;
    g_MenuCycleQpc = 0;
    g_MenuLastSeen = 0;
    g_MenuPrevLast = 0;
    g_MenuStableTop = 0;
    g_PanelNameIdx = 0;
    g_KeyEdit[0] = 0;
    g_Thinking = true;       // 默认开(2026-08-22; 随后 LoadSettings 按 cfg 覆盖)
    g_Search = false;        // 默认关(2026-08-22; 随后 LoadSettings 按 cfg 覆盖)
    g_Vision = true;         // 默认 Flash 带看图(2026-11-14; 随后 LoadSettings 按 cfg 覆盖)
    g_AutoPlay = false;      // 自动游玩默认关(2026-08-24; 随后 LoadSettings 按 cfg 覆盖)
    g_AutoPlayLoop = false;
    g_AutoPlayPrevModel[0] = 0;
    g_DevMode = false;       // 开发者手动回合制默认关(2026-08-29; 运行时开关, 不持久化)
    g_AutoWatchPending = false;
    g_AutoWatchHoldSeen = false;
    g_AutoShotPending = false;
    g_AutoShotVision = false;
    g_UiReady = false;
    g_WaitingVision = false;   // <<SEE:>> 挂起复位
    g_WaitingSeeName[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
    g_WaitingFetch = false;
    g_WaitingFetchUrl[0] = 0;
    g_LastShotName[0] = 0;
    g_SnapPendingSend = false;
    g_SnapStartTick = 0;
    g_HideUiForShot = false;
    g_LastInputUs = 0;
    g_LastDrawUs = 0;
    g_PauseSeenTick = 0;
    g_PaintHookCalls = 0;
    g_PaintHookSawUi = false;
    g_PaintHookBad = false;
    g_PaintVerified = false;
    g_PaintMode = 0;
    g_StartDrawing = nullptr;
    g_FinishDrawing = nullptr;
    g_BracketResolved = false;
    g_BracketFailed = false;
    g_LastResolveUs = 0;
    g_ResolveFailCode = 0;
    g_ResolveStarts = 0;
    g_ResolveFins = 0;
    g_BracketCandsLogged = false;
    g_PauseSlotBad = false;      // IsPaused(86) 校准状态复位(每次加载重新校准)
    g_PauseSlotVerified = false;
    g_PauseSlotSamples = 0;
    g_PauseSlotMismatch = 0;
    g_ClPausedVar = nullptr;
    g_CoopMenuOpen = false;      // 合作 Esc 菜单锁存复位
    g_CoopMenuPollUs = 0;
    g_IsGameUIVisibleFn = nullptr;
    g_StatTraverseHits = 0;
    g_StatMatchHits = 0;
    g_StatDraws = 0;
    g_StatDropped = 0;
    g_StatPaintCalls = 0;
    g_StatPaintDraws = 0;
    g_StatRollUs = 0;
    g_TestState = 0;
    g_TestMessage[0] = 0;
    g_SaveFeedbackUntil = 0;
    g_SaveFeedbackText[0] = 0;
    g_ChatState = 0;
    g_ChatLineCount = 0;
    g_ChatScroll = 0;
    g_LastChatTick = 0;
    g_WheelDelta = 0;
    g_ChatInput[0] = 0;
    g_ChatCursor = 0;
    g_ChatViewFrom = 0;
    g_ChatInputFocused = false;
    g_ChatWasFocused = false;
    g_ImeComposing = false;   // IME 合成状态复位(防陈旧段)
    g_ImeGotResult = false;
    g_ImeCompStart = 0;
    g_ImeCompLen = 0;
    g_ImeCompCache[0] = 0;
    g_ImeStatStartMsg = 0;
    g_ImeStatCompMsg = 0;
    g_ImeStatCompStr = 0;
    g_ImeStatResult = 0;
    g_ImeStatEndMsg = 0;
    g_ImeStatCharMsg = 0;
    g_ImeStatPollStr = 0;
    g_ChatCardX0 = g_ChatCardY0 = g_ChatCardX1 = g_ChatCardY1 = 0;
    g_ClearBtnX0 = g_ClearBtnY0 = g_ClearBtnX1 = g_ClearBtnY1 = 0;
    g_StopBtnX0 = g_StopBtnY0 = g_StopBtnX1 = g_StopBtnY1 = 0;
    g_CurLevelName[0] = 0;

    // 1. 游戏窗口(点击焦点检查)
    s_GameWindow = FindWindowA("Valve001", nullptr);
    CreateChatEdit();   // 原生输入框宿主(2026-08-23 方案 A; 隐藏态, 输入框出现时显示)

    // 2. p2ds_content 目录 + 加载设置
    InitContentDir();
    LoadSettings();
    p2dsagent::Init(g_ContentDir);   // 智能体文件沙盒 p2ds_content\files 目录
    p2dsagent::SetScreenshotNameProvider(&LastScreenshotName);   // 截图实际文件名回传(2026-08-23)
    ReleaseLevelDescriptions();      // 释放内嵌关卡描述(缺失才写; 2026-08-29 起
                                     // 缺失文件后台分帧补写, 加载不被写盘阻塞)
    // 2.1 立即释放系统提示词到运行时目录(2026-08-22 用户要求): 插件一加载就写,
    //     不用等首次聊天; 与关卡描述同策略——文件已存在则不覆盖(尊重玩家自定义
    //     的 system_prompt.txt). LoadSystemPrompt 内部实现"缺失才写".
    {
        char* sysBuf = static_cast<char*>(malloc(65536));   // 堆(2026-08-29: 32768 不够, 见 LoadSystemPrompt 截断警告)
        if (sysBuf) {
            LoadSystemPrompt(sysBuf, 65536);
            free(sysBuf);
        }
    }
    // autoplay 提示词例外(2026-08-24 用户要求): **不检测是否存在, 每次加载
    // 都无条件覆盖刷新**(内嵌版总是最新; autoplay 是开发者功能, 不需要玩家
    // 自定义运行时版本), 见 ReleaseAutoplayPrompt.
    ReleaseAutoplayPrompt();
    // 2026-08-24: autoplay 不持久化, 载入时恒为普通模式(用户要求: 载入默认
    // 不开自动游玩, 防止误清历史/误切 conv_autoplay_* 会话导致加载错对话);
    // 玩家需要时手动开 p2ds_autoplay / 设置页 AutoPlay 按钮.
    g_ToolRoundsLeft = P2DS_AGENT_MAX_ROUNDS;
    g_InToolLoop = false;

    // 2.5 对话历史: 读取最新会话文件恢复上下文(轮次进内存, 全部进浮层显示).
    // 能看图的 Flash 读独立的 conv_vision_*.txt, 与纯文本的 Pro(conv_*) 历史隔离
    p2dshist::Init(g_ConvDir, g_Vision);
    for (int i = 0; i < p2dshist::TurnCount(); ++i) {
        const p2dshist::Turn* t = p2dshist::GetTurn(i);
        AddChatLine(true, t->user);
        AddChatLine(false, t->assistant);
    }

    // 3. ISurface
    g_Surface = GetInterface("vguimatsurface.dll", "VGUI_Surface031");
    if (g_Surface) {
        DrawSetColor       = VMT<FnDrawSetColor>(g_Surface, IDX_DRAWSETCOLOR);
        DrawFilledRect     = VMT<FnDrawFilledRect>(g_Surface, IDX_DRAWFILLEDRECT);
        DrawLine           = VMT<FnDrawLine>(g_Surface, IDX_DRAWLINE);
        DrawSetTextFont    = VMT<FnDrawSetTextFont>(g_Surface, IDX_DRAWSETTEXTFONT);
        DrawSetTextColor   = VMT<FnDrawSetTextColor>(g_Surface, IDX_DRAWSETTEXTCOLOR);
        DrawSetTextureRGBA = VMT<FnDrawSetTextureRGBA>(g_Surface, IDX_DRAWSETTEXTURERGBA);
        DrawSetTexture     = VMT<FnDrawSetTexture>(g_Surface, IDX_DRAWSETTEXTURE);
        DrawGetTextureSize = VMT<FnDrawGetTextureSize>(g_Surface, IDX_DRAWGETTEXTURESIZE);
        DrawTexturedRect   = VMT<FnDrawTexturedRect>(g_Surface, IDX_DRAWTEXTUREDRECT);
        IsTextureIDValid   = VMT<FnIsTextureIDValid>(g_Surface, IDX_ISTEXTUREIDVALID);
        CreateNewTextureID = VMT<FnCreateNewTextureID>(g_Surface, IDX_CREATENEWTEXTUREID);
        DrawColoredCircle  = VMT<FnDrawColoredCircle>(g_Surface, IDX_DRAWCOLOREDCIRCLE);
        DrawColoredText    = VMT<FnDrawColoredText>(g_Surface, IDX_DRAWCOLOREDTEXT);
    }

    // 4. IInputSystem
    g_InputSystem = GetInterface("inputsystem.dll", "InputSystemVersion001");
    if (g_InputSystem) {
        GetCursorPosition = VMT<FnGetCursorPosition>(g_InputSystem, IDX_GETCURSORPOSITION);
    }

    // 5. 屏幕尺寸(IVEngineClient)
    {
        void* engineClient = nullptr;
        if (engineFactory) {
            int ret = 0;
            engineClient = engineFactory("VEngineClient015", &ret);
            if (ret != 0) engineClient = nullptr;
        }
        if (!engineClient) {
            engineClient = GetInterface("engine.dll", "VEngineClient015");
        }
        if (engineClient) {
            g_EngineClient = engineClient;
            GetScreenSize = VMT<FnGetScreenSize>(engineClient, IDX_GETSCREENSIZE);
            ClientCmd = VMT<FnClientCmd>(engineClient, IDX_CLIENTCMD);   // say 聊天输出用
            ExecuteClientCmd = VMT<FnClientCmd>(engineClient, IDX_EXECUTECLIENTCMD);
            // 引擎命令缓冲函数(p2ds_exit 安全卸载用, 2026-08-24): 版本无关扫描,
            // 失败会打 WARNING 并回退轮询路径
            g_CbufAddText = ResolveCbufAddText();
            GetLocalPlayerFn = VMT<FnGetLocalPlayer>(engineClient, IDX_GETLOCALPLAYER);
            // IsPaused(86, SAR 9568): 引擎级暂停信号——合作关卡"暂停显示/游玩隐藏"
            // 的主判定用; 槽位经运行时校准(IsPauseActive)后才信任, 防漂移误报
            uintptr_t isPausedSlot = VMT<uintptr_t>(engineClient, IDX_ISPAUSED);
            if (isPausedSlot && IsExecutablePtr(reinterpret_cast<const void*>(isPausedSlot))) {
                IsPausedFn = reinterpret_cast<FnIsPaused>(isPausedSlot);
            }
            // 注入给 FileAgent: AI 可用 <<C:命令>> 执行游戏控制台命令
            p2dsagent::SetConsoleExec(engineClient, ClientCmd, ExecuteClientCmd);
            p2dmeta::Init(engineClient);   // 玩家名+坐标元数据(<<C:>> 同款注入)
        }
    }

    // 5.5 IEngineServer(SayText2 用户消息输出, P2:MM 实测接口版本 VEngineServer022)
    {
        void* engineServer = nullptr;
        if (engineFactory) {
            int ret = 0;
            engineServer = engineFactory("VEngineServer022", &ret);
            if (ret != 0) engineServer = nullptr;
        }
        if (!engineServer) {
            engineServer = GetInterface("engine.dll", "VEngineServer022");
        }
        if (engineServer) {
            g_EngineServer = engineServer;
            UserMessageBegin = VMT<FnUserMessageBegin>(engineServer, IDX_USERMESSAGEBEGIN);
            MessageEnd = VMT<FnMessageEnd>(engineServer, IDX_MESSAGEEND);
        }
    }

    // 6. 字体与 UI 缩放(基准字体 DefaultFixedOutline, 分辨率变化时在绘制循环里 PickUiScale)
    InitFonts();

    // 7. IPanel + PaintTraverse 钩子
    g_Panel = GetInterface("vgui2.dll", "VGUI_Panel009");
    bool hooked = HookPanelPaintTraverse();

    // 7.5 IEngineVGui::Paint 钩子(治本: 每帧绘制, 不依赖面板重绘; 索引 14 = SAR 9568 实测)
    bool paintHooked = HookEngineVGuiPaint();
    // 7.55 IsGameUIVisible(虚表 2, SAR 9568): 诊断用——观察它与合作 Esc 菜单的关系
    if (g_EngineVGui) {
        uintptr_t guiSlot = VMT<uintptr_t>(g_EngineVGui, 2);
        if (guiSlot && IsExecutablePtr(reinterpret_cast<const void*>(guiSlot))) {
            g_IsGameUIVisibleFn = reinterpret_cast<FnIsGameUIVisible>(guiSlot);
        }
    }

    // 7.6 运行时解析 StartDrawing/FinishDrawing(PaintTraverseEx 虚表 117 + 函数体
    // 线性扫描, 版本无关; 失败则保持"直接绘制"路径, Paint 钩子里每 2 秒重试).
    // 失败时把 failCode/starts/fins 打进日志——这是定位"主菜单不显示"的关键信息.
    if (!ResolveDrawBracket()) {
        ConsoleMsg("P2DS: WARNING: draw bracket not resolved "
                   "(code=%d starts=%d fins=%d), will retry every 2s\n",
                   g_ResolveFailCode, g_ResolveStarts, g_ResolveFins);
    }

    // 8. 预创建图标纹理 ID(像素已嵌入, 首次绘制时上传)
    if (g_Surface && g_IconTexture == -1) {
        g_IconTexture = CreateNewTextureID(g_Surface, true);
    }

    // 9. 注册控制台命令
    {
        void* cvar = nullptr;
        if (engineFactory) {
            int ret = 0;
            cvar = engineFactory("VEngineCvar007", &ret);
            if (ret != 0) cvar = nullptr;
        }
        if (!cvar) {
            cvar = GetInterface("vstdlib.dll", "VEngineCvar007");
        }
        if (cvar) {
            RegisterConCommand = VMT<FnRegisterConCommand>(cvar, 9);
            UnregisterConCommand = VMT<FnUnregisterConCommand>(cvar, 10);
            auto find = VMT<FnFindCommandBase>(cvar, 13);
            FindCommandBase = find;   // 供截图命令运行时探测 jpeg/screenshot 是否存在

            void* realCmd = find ? find(cvar, "listdemo") : nullptr;
            if (realCmd) {
                g_RealConCmdVTable = *(void**)realCmd;
            }

            if (g_RealConCmdVTable) {
                g_CmdOpenUI = new ConCommand("p2ds_openui", &CmdOpenUI,
                                             "p2ds_openui - toggle the P2DS UI popup",
                                             FCVAR_NONE);
                g_CmdStatus = new ConCommand("p2ds_ui_status", &CmdStatus,
                                             "p2ds_ui_status - print P2DS UI diagnostics",
                                             FCVAR_NONE);
                // (2026-08-22: p2ds_say_test 调试命令已移除, 简洁控制台)
                g_CmdChatClear = new ConCommand("p2ds_chat_clear", &CmdChatClear,
                                                "p2ds_chat_clear - clear chat history and start a new conversation context",
                                                FCVAR_NONE);
                g_CmdHistory = new ConCommand("p2ds_history", &CmdHistory,
                                              "p2ds_history - print the conversation memory (time/level/user/reply)",
                                              FCVAR_NONE);
                g_CmdScreenshot = new ConCommand("p2ds_screenshot", &CmdScreenshot,
                                                 "p2ds_screenshot [name] - take a screenshot to p2ds_content\\screenshots\\<name>.jpg (no name = YYYYMMDD_HHMMSS, auto _1/_2 on same-name)",
                                                 FCVAR_NONE);
                g_CmdSnap = new ConCommand("p2ds_snap", &CmdSnap,
                                           "p2ds_snap - Flash model only: timestamped screenshot + auto-send system prompt to AI (same as Snap button, 2026-08-23)",
                                           FCVAR_NONE);
                g_CmdExit = new ConCommand("p2ds_exit", &CmdExit,
                                           "p2ds_exit - restore all hooks/commands and unload the p2ds plugin itself (like SAR sar_exit, 2026-08-24)",
                                           FCVAR_NONE);
                g_CmdWait = new ConCommand("p2ds_wait", &CmdWait,
                                           "p2ds_wait <seconds> <command...> - run a console command after N seconds (decimal ok; command may contain spaces without quotes, 2026-08-24)",
                                           FCVAR_NONE);
                g_CmdHold = new ConCommand("p2ds_hold", &CmdHold,
                                           "p2ds_hold <seconds> <+/->command - hold a +/- input state for N game seconds (e.g. p2ds_hold 1 +forward; no sign auto-adds '+', '-' reverses; pause-freezes the timer, 2026-08-24)",
                                           FCVAR_NONE);
                g_CmdStop = new ConCommand("p2ds_stop", &CmdStop,
                                           "p2ds_stop - stop the current model output; in autoplay mode also exit autoplay (model may call it via <<C:p2ds_stop>>, 2026-08-24)",
                                           FCVAR_NONE);
                // 语音输入(2026-11-14): 一对 +/- 命令, 玩家自己 bind; 名字避开官方 +voicerecord
                g_CmdVoiceStart = new ConCommand("+p2ds_voice", &CmdVoiceStart,
                                                 "+p2ds_voice - hold to record speech (release = stop and recognize). Bind it, e.g. bind v \"+p2ds_voice\" (does not conflict with the game +voicerecord, 2026-11-14)",
                                                 FCVAR_NONE);
                g_CmdVoiceStop = new ConCommand("-p2ds_voice", &CmdVoiceStop,
                                                "-p2ds_voice - release the voice-input key: stop recording and upload to DeepSeek ASR",
                                                FCVAR_NONE);
                // v0.5.0 网页抓取(2026-11-14): 玩家手动让 AI 读一个网址(服务端 Fetch 接口)
                g_CmdFetch = new ConCommand("p2ds_fetch", &CmdFetch,
                                            "p2ds_fetch <url> - let the AI read a web page (server-side fetch: POST /v1/tools/fetch; 5 yuan / 1000 successful calls; JS-heavy pages such as google.com or search result pages cannot be read, 2026-11-14)",
                                            FCVAR_NONE);
                // 只注册 p2ds_screenshot 一个命令(2026-08-23 用户要求: 控制台命令
                // 列表不想看到别名; 曾试过 p2ds_screenshotr/p2ds_screenshots 均已取消)
                *(void**)g_CmdOpenUI = g_RealConCmdVTable;
                *(void**)g_CmdStatus = g_RealConCmdVTable;
                *(void**)g_CmdChatClear = g_RealConCmdVTable;
                *(void**)g_CmdHistory = g_RealConCmdVTable;
                *(void**)g_CmdScreenshot = g_RealConCmdVTable;
                *(void**)g_CmdSnap = g_RealConCmdVTable;
                *(void**)g_CmdExit = g_RealConCmdVTable;
                *(void**)g_CmdWait = g_RealConCmdVTable;
                *(void**)g_CmdHold = g_RealConCmdVTable;
                *(void**)g_CmdStop = g_RealConCmdVTable;
                *(void**)g_CmdVoiceStart = g_RealConCmdVTable;
                *(void**)g_CmdVoiceStop = g_RealConCmdVTable;
                *(void**)g_CmdFetch = g_RealConCmdVTable;
                if (RegisterConCommand) {
                    RegisterConCommand(cvar, g_CmdOpenUI);
                    RegisterConCommand(cvar, g_CmdStatus);
                    RegisterConCommand(cvar, g_CmdChatClear);
                    RegisterConCommand(cvar, g_CmdHistory);
                    RegisterConCommand(cvar, g_CmdScreenshot);
                    RegisterConCommand(cvar, g_CmdSnap);
                    RegisterConCommand(cvar, g_CmdExit);
                    RegisterConCommand(cvar, g_CmdWait);
                    RegisterConCommand(cvar, g_CmdHold);
                    RegisterConCommand(cvar, g_CmdStop);
                    RegisterConCommand(cvar, g_CmdVoiceStart);
                    RegisterConCommand(cvar, g_CmdVoiceStop);
                    RegisterConCommand(cvar, g_CmdFetch);
                }
            } else {
                ConsoleMsg("P2DS: WARNING: cannot find real ConCommand vtable\n");
            }

            // ConVar 版 p2ds_model / p2ds_key:
            // 引擎原生在命令列表里显示 "命令名 + 当前值"(sv_cheats 同款),
            // p2ds_key 带 FCVAR_PROTECTED => 控制台显示 ***PROTECTED***.
            void* svLan = find ? find(cvar, "sv_lan") : nullptr;
            if (svLan) {
                g_RealConVarVTable = *(void**)svLan;
                g_RealConVarVTable2 = ((ConVar*)svLan)->ConVar_VTable;
            }
            if (g_RealConVarVTable && g_RealConVarVTable2) {
                g_VarModel = new ConVar("p2ds_model", g_Model, FCVAR_NONE,
                                        "DeepSeek model: flash/1 = deepseek-flash (default, V4.1, 1M ctx, "
                                        "supports images: snap + <<SEE:>>), pro/2 = deepseek-v4-pro "
                                        "(stronger, no image input)",
                                        false, 0, false, 0);
                // 注意: 默认值必须为空串——引擎查询 ConVar(不带值)时会打印
                // ( def. "默认值" ), 默认值存真实密钥会从这一行泄露
                g_VarKey = new ConVar("p2ds_key", "", FCVAR_PROTECTED,
                                      "DeepSeek API key (protected)",
                                      false, 0, false, 0);
                // 默认值 2026-08-22 调整: 深度思考默认开、搜索默认关(用户要求)
                g_VarThinking = new ConVar("p2ds_thinking", "1", FCVAR_NONE,
                                           "Deep thinking mode: 1/on/true = enabled (default 1)",
                                           false, 0, false, 0);
                g_VarSearch = new ConVar("p2ds_search", "0", FCVAR_NONE,
                                         "Search mode: 1/on/true = server-side web search via deepseek_web_search (default 0)",
                                         false, 0, false, 0);
                // v0.4.0 语音合成(TTS)朗读: 开关 + 音量 + 发音人, 三项都持久化到 settings.cfg
                g_VarTts = new ConVar("p2ds_tts", "0", FCVAR_NONE,
                                      "Read replies aloud via DeepSeek TTS: 1/on/true = enabled (default 0)",
                                      false, 0, false, 0);
                g_VarTtsVolume = new ConVar("p2ds_tts_volume", "100", FCVAR_NONE,
                                            "TTS playback volume 0-100 (default 100)",
                                            false, 0, false, 0);
                g_VarTtsVoice = new ConVar("p2ds_tts_voice", "stella", FCVAR_NONE,
                                           "TTS voice: stella (female, default) / tide (male)",
                                           false, 0, false, 0);
                // v0.5.0: 单次朗读计费字符上限(汉字算 2), 控住花的钱
                g_VarTtsMaxChars = new ConVar("p2ds_tts_max_chars", "300", FCVAR_NONE,
                                              "Max charge units per spoken reply (CJK counts 2, 50-4000, default 300 ~ 35 s speech)",
                                              false, 0, false, 0);
                g_VarAsr = new ConVar("p2ds_asr", "1", FCVAR_NONE,
                                      "Voice input (ASR) master switch: 1/on/true = enabled (default 1). Bind a key to +p2ds_voice and hold it to talk (2026-11-14)",
                                      false, 0, false, 0);
                g_VarAsrSend = new ConVar("p2ds_asr_send", "1", FCVAR_NONE,
                                          "After speech recognition: 1 = send the text as a question right away (default), 0 = only put it in the input box",
                                          false, 0, false, 0);
                g_VarAsrMaxSec = new ConVar("p2ds_asr_max_sec", "60", FCVAR_NONE,
                                            "Max recording seconds per utterance, 1-120 (default 60; the API limit is 120)",
                                            false, 0, false, 0);
                g_VarAsrBox = new ConVar("p2ds_asrbox", "1", FCVAR_NONE,
                                         "Show the on-screen voice input panel (recording seconds, recognized text, latency): 1/on (default) = show, 0 = off (2026-11-14)",
                                         false, 0, false, 0);
                g_VarLevelBrief = new ConVar("p2ds_levelbrief", "1", FCVAR_NONE,
                                             "Attach the level brief to the first question after entering a map: 1/on (default) = attach, 0 = off",
                                             false, 0, false, 0);
                g_VarVoiceKey = new ConVar("p2ds_voice_key", "", FCVAR_NONE,
                                           "Key bound to +p2ds_voice for voice input (e.g. mouse3 / v / f5; empty = not bound). Set it from the settings page or here; the plugin binds it for you",
                                           false, 0, false, 0);
                // v0.5.0: AI 自己抓网页(<<FETCH:url>>)的总开关; 抓取走官方 POST /v1/tools/fetch,
                // 服务端完成抓取, 5 元/1000 次成功请求(失败不计费)
                g_VarFetch = new ConVar("p2ds_fetch", "1", FCVAR_NONE,
                                        "Allow the AI to read a web page itself via <<FETCH:url>> (server-side fetch, 5 yuan / 1000 successful calls): 1/on (default) = allow, 0 = off",
                                        false, 0, false, 0);
                g_KeyInitDone = false;   // Create 阶段引擎可能以默认值触发回调, 先屏蔽防误写
                if (CreateConVarObj(g_VarModel, &OnModelChanged) &&
                    CreateConVarObj(g_VarKey, &OnKeyChanged) &&
                    CreateConVarObj(g_VarThinking, &OnThinkingChanged) &&
                    CreateConVarObj(g_VarSearch, &OnSearchChanged) &&
                    CreateConVarObj(g_VarTts, &OnTtsChanged) &&
                    CreateConVarObj(g_VarTtsVolume, &OnTtsVolumeChanged) &&
                    CreateConVarObj(g_VarTtsVoice, &OnTtsVoiceChanged) &&
                    CreateConVarObj(g_VarTtsMaxChars, &OnTtsMaxCharsChanged) &&
                    CreateConVarObj(g_VarAsr, &OnAsrChanged) &&
                    CreateConVarObj(g_VarAsrSend, &OnAsrSendChanged) &&
                    CreateConVarObj(g_VarAsrMaxSec, &OnAsrMaxSecChanged) &&
                    CreateConVarObj(g_VarAsrBox, &OnAsrBoxChanged) &&
                    CreateConVarObj(g_VarLevelBrief, &OnLevelBriefChanged) &&
                    CreateConVarObj(g_VarVoiceKey, &OnVoiceKeyChanged) &&
                    CreateConVarObj(g_VarFetch, &OnFetchChanged)) {
                    // 把已加载的设置同步进 cvar(回调会归一化并保存)
                    SetVarString(g_VarModel, g_Model);
                    g_KeyInitDone = true;   // 同步真实密钥时让回调生效(存储 + 保存 + 回写掩码)
                    SetVarString(g_VarKey, g_Key);
                    // 显式回写掩码: 不依赖 InternalSetValue 是否触发回调, 保证 cvar 值永远是掩码
                    SetVarString(g_VarKey, g_Key[0] ? P2DS_KEY_MASK : "");
                    SetVarString(g_VarThinking, g_Thinking ? "1" : "0");
                    SetVarString(g_VarSearch, g_Search ? "1" : "0");
                    char ttsVol[8];
                    snprintf(ttsVol, sizeof(ttsVol), "%d", g_TtsVolume);
                    SetVarString(g_VarTts, g_Tts ? "1" : "0");
                    SetVarString(g_VarTtsVolume, ttsVol);
                    SetVarString(g_VarTtsVoice, g_TtsVoice);
                    char ttsMax[8];
                    snprintf(ttsMax, sizeof(ttsMax), "%d", g_TtsMaxChars);
                    SetVarString(g_VarTtsMaxChars, ttsMax);
                    char asrSec[8];
                    snprintf(asrSec, sizeof(asrSec), "%d", g_AsrMaxSec);
                    SetVarString(g_VarAsr, g_Asr ? "1" : "0");
                    SetVarString(g_VarAsrSend, g_AsrSend ? "1" : "0");
                    SetVarString(g_VarAsrMaxSec, asrSec);
                    SetVarString(g_VarAsrBox, g_AsrBox ? "1" : "0");
                    SetVarString(g_VarLevelBrief, g_LevelBrief ? "1" : "0");
                    SetVarString(g_VarFetch, g_FetchEnabled ? "1" : "0");
                    // 说话热键: Init 阶段屏蔽回调(引擎命令缓冲还没就绪, 绑了也不算数),
                    // 真正的 bind 由 PollChat 启动后一次性执行
                    {
                        const bool wasInCallback = g_InVarCallback;
                        g_InVarCallback = true;
                        SetVarString(g_VarVoiceKey, g_VoiceKey);
                        g_InVarCallback = wasInCallback;
                    }
                }
                g_KeyInitDone = true;
                // 启动提示(2026-11-14): 语音输入靠玩家自己 bind, 这里只报一句怎么用
                ConsoleMsg("P2DS: voice input ready - hold to talk, release to recognize. "
                           "Set the key in the settings page (Voice Key: click, then press the key) "
                           "or run: bind \"mouse3\" \"+p2ds_voice\"\n");
                // 2026-11-14: 启动时把关键开关打一遍 —— 设置页徽标 / cvar / 请求参数
                // 三方对齐, 一眼看出 cfg 到底载入了什么
                ConsoleMsg("P2DS: settings: search=%d thinking=%d tts=%d voice=%s vol=%d chars=%d asr=%d voice_key=%s\n",
                           g_Search ? 1 : 0, g_Thinking ? 1 : 0, g_Tts ? 1 : 0,
                           g_TtsVoice, g_TtsVolume, g_TtsMaxChars, g_Asr ? 1 : 0, g_VoiceKey);
            } else {
                ConsoleMsg("P2DS: WARNING: cannot find ConVar vtable\n");
            }

            // p2ds_paintmode: 绘制路径逃生阀(诊断用, 不进 settings.cfg).
            // 0=auto(验证后 Paint 每帧路径) 1=强制面板驱动路径 2=强制 Paint 路径.
            // 用途: 若 Paint 钩子在用户版本上异常(验证不通过/绘制不显示),
            // 控制台 p2ds_paintmode 1 可立即切回旧面板路径, 无需重编译.
            g_VarPaintMode = new ConVar("p2ds_paintmode", "0", FCVAR_NONE,
                                        "draw path: 0=auto, 1=panel-driven path, 2=force per-frame Paint",
                                        false, 0, false, 0);
            if (!CreateConVarObj(g_VarPaintMode, &OnPaintModeChanged)) {
                ConsoleMsg("P2DS: WARNING: cannot register p2ds_paintmode\n");
            }

            // p2ds_autoplay: 一键自动游玩开关(2026-08-24, 持久化到 settings.cfg).
            // 开启 = 强制 Flash 模型(自带看图) + 独立 conv_autoplay_* 会话(自动清空) +
            // 玩家首句后输入锁定 + 输出结束自动截图回环; 关闭/Stop 恢复普通模式.
            g_VarAutoPlay = new ConVar("p2ds_autoplay", "0", FCVAR_NONE,
                                       "Auto Play mode (runtime only, not persisted - plugin loads in normal mode): 1/on/true = AI plays the game itself (Flash model locked, independent history, input locked after first message, 2026-08-24)",
                                       false, 0, false, 0);
            if (!CreateConVarObj(g_VarAutoPlay, &OnAutoPlayChanged)) {
                ConsoleMsg("P2DS: WARNING: cannot register p2ds_autoplay\n");
            }

            // p2ds_devmode: 开发者手动回合制开关(2026-08-29, 运行时不持久化,
            // 默认 0=关). 开启后 autoplay 的自动观察暂停——AI 回复(含动作行)
            // 显示给玩家, 输入不锁定, 等玩家发消息驱动下一轮(逐步调试用).
            g_VarDevMode = new ConVar("p2ds_devmode", "0", FCVAR_NONE,
                                      "Developer manual-turn mode (runtime only, not persisted): 1/on/true = pause autoplay auto-watch, AI reply shown to player, wait for player message each turn (2026-08-29)",
                                      false, 0, false, 0);
            if (!CreateConVarObj(g_VarDevMode, &OnDevModeChanged)) {
                ConsoleMsg("P2DS: WARNING: cannot register p2ds_devmode\n");
            }

            g_pCVar = cvar;
            // 聊天面板(CHudChat): DeepSeek 角色发言用(失败则回复只打印控制台)
            InitHudChat(cvar);

            // 运行时载入插件(已错过 LevelInit 回调)时, 关卡名会是空 => 元数据
            // level=unknown. 从 host_map ConVar 兜底获取当前地图名(2026-08-21):
            // FindCommandBase(13, 已实测) 拿真实 ConVar, m_pszString(偏移 36) 读值.
            auto find2 = VMT<FnFindCommandBase>(cvar, 13);
            void* hm = find2 ? find2(cvar, "host_map") : nullptr;
            if (hm) {
                ConVar* hmc = reinterpret_cast<ConVar*>(hm);
                if (hmc->m_pszString && hmc->m_pszString[0]) {
                    snprintf(g_CurLevelName, sizeof(g_CurLevelName), "%s", hmc->m_pszString);
                    StripBspSuffix(g_CurLevelName, sizeof(g_CurLevelName));   // 2026-08-29
                    // (2026-08-22 简洁控制台: 不再打印; 元数据里本来就有 level)
                }
            }

            // cl_paused ConVar(合作暂停第三信号, 2026-08-23): 暂停菜单打开时引擎
            // 置 1、恢复置 0, 不依赖面板重绘——静止菜单也不会过期. 与 host_map
            // 同款取法(FindCommandBase + m_pszString 偏移 36), 指针先过可读校验
            void* clp = find2 ? find2(cvar, "cl_paused") : nullptr;
            if (clp) {
                ConVar* clpc = reinterpret_cast<ConVar*>(clp);
                if (IsReadablePtr(clpc) && IsReadablePtr(clpc->m_pszString)) {
                    g_ClPausedVar = clpc;
                }
            }
        } else {
            ConsoleMsg("P2DS: WARNING: ICvar not found\n");
        }
    }

    // 9.6 鼠标滚轮钩子(对话浮层滚动)
    InstallMouseHook();

    // 9.7 游戏输入屏蔽钩子(打字时 GetButtonBits 返回 0)
    InstallInputBlock();

    // 10. 诊断
    ConsoleMsg("P2DS: UI init: panel=%d surface=%d input=%d screensize=%d font=%u hooked=%d paint=%d\n",
               g_Panel != nullptr,
               g_Surface != nullptr,
               g_InputSystem != nullptr,
               GetScreenSize != nullptr,
               g_Font,
               hooked,
               paintHooked);
    // (2026-08-22 简洁控制台: content dir 一行已移除, 需要时看 p2ds_ui_status)

    g_UiReady = true;   // Init 完成: 此后模型切换(视觉模型)允许切换会话历史
    return hooked;
}

void Shutdown() {
    // 关卡描述后台补写未完成则放弃(2026-08-29): 剩余文件下次加载继续补
    // (幂等, 不影响任何已就绪功能; 卸载路径应快速返回, 不在这里补写)
    g_LevelWritePending = false;
    g_LevelWriteNext = 0;
    // 释放全部 p2ds_hold 挂起状态(2026-08-24): 否则 +xxx 的按键状态会一直
    // 保持(插件没了, 没人发 -xxx), 玩家会一直向前走/蹲着/开枪
    for (int i = 0; i < g_HoldCount; ++i) {
        char rel[80];
        snprintf(rel, sizeof(rel), "%c%s",
                 g_HoldQueue[i].releaseOnStart ? '+' : '-', g_HoldQueue[i].cmd);
        // 空命令 = 纯计时占位(<<A:wait>>, 2026-08-29): 无按键状态, 跳过
        if (g_HoldQueue[i].cmd[0] && ExecuteClientCmd && g_EngineClient) {
            ExecuteClientCmd(g_EngineClient, rel);
        }
    }
    g_HoldCount = 0;
    g_HoldLastUs = 0;

    // 等待连接测试/对话工作线程结束(防止 DLL 卸载时线程仍在执行本模块代码)
    p2dsnet::Shutdown();
    // 语音朗读必须先停再 Join 线程, 否则 DLL 卸载后线程仍会跑 P2dsVoice 代码(v0.4.0)
    p2dsvoice::Shutdown();
    p2dsasr::Shutdown();      // v0.5.0: 语音输入工作线程必须在 DLL 卸载前停掉
    UninstallMouseHook();
    UninstallInputBlock();
    DestroyChatEdit();   // 原生输入框宿主(2026-08-23)
    g_TestState = 0;
    g_ChatState = 0;
    g_WheelDelta = 0;

    if (g_pCVar && UnregisterConCommand) {
        if (g_CmdOpenUI) UnregisterConCommand(g_pCVar, g_CmdOpenUI);
        if (g_CmdStatus) UnregisterConCommand(g_pCVar, g_CmdStatus);
        if (g_CmdChatClear) UnregisterConCommand(g_pCVar, g_CmdChatClear);
        if (g_CmdHistory) UnregisterConCommand(g_pCVar, g_CmdHistory);
        if (g_CmdScreenshot) UnregisterConCommand(g_pCVar, g_CmdScreenshot);
        if (g_CmdSnap) UnregisterConCommand(g_pCVar, g_CmdSnap);
        if (g_CmdExit) UnregisterConCommand(g_pCVar, g_CmdExit);
        if (g_CmdWait) UnregisterConCommand(g_pCVar, g_CmdWait);
        if (g_CmdHold) UnregisterConCommand(g_pCVar, g_CmdHold);
        if (g_CmdStop) UnregisterConCommand(g_pCVar, g_CmdStop);
        if (g_CmdVoiceStart) UnregisterConCommand(g_pCVar, g_CmdVoiceStart);
        if (g_CmdVoiceStop) UnregisterConCommand(g_pCVar, g_CmdVoiceStop);
        if (g_CmdFetch) UnregisterConCommand(g_pCVar, g_CmdFetch);
    }
    delete g_CmdOpenUI;
    delete g_CmdStatus;
    delete g_CmdChatClear;
    delete g_CmdHistory;
    delete g_CmdScreenshot;
    delete g_CmdSnap;
    delete g_CmdExit;
    delete g_CmdWait;
    delete g_CmdHold;
    delete g_CmdStop;
    delete g_CmdVoiceStart;
    delete g_CmdVoiceStop;
    delete g_CmdFetch;
    g_CmdOpenUI = nullptr;
    g_CmdStatus = nullptr;
    g_CmdChatClear = nullptr;
    g_CmdHistory = nullptr;
    g_CmdScreenshot = nullptr;
    g_CmdSnap = nullptr;
    g_CmdExit = nullptr;
    g_CmdWait = nullptr;
    g_CmdHold = nullptr;
    g_CmdStop = nullptr;
    g_CmdVoiceStart = nullptr;
    g_CmdVoiceStop = nullptr;
    g_CmdFetch = nullptr;

    // 销毁 ConVar(注销 + 引擎析构 + 释放)
    DestroyConVarObj(g_VarModel);
    g_VarModel = nullptr;
    DestroyConVarObj(g_VarKey);
    g_VarKey = nullptr;
    DestroyConVarObj(g_VarThinking);
    g_VarThinking = nullptr;
    DestroyConVarObj(g_VarSearch);
    g_VarSearch = nullptr;
    DestroyConVarObj(g_VarTts);
    g_VarTts = nullptr;
    DestroyConVarObj(g_VarTtsVolume);
    g_VarTtsVolume = nullptr;
    DestroyConVarObj(g_VarTtsVoice);
    g_VarTtsVoice = nullptr;
    DestroyConVarObj(g_VarTtsMaxChars);
    g_VarTtsMaxChars = nullptr;
    DestroyConVarObj(g_VarAsr);
    g_VarAsr = nullptr;
    DestroyConVarObj(g_VarAsrSend);
    g_VarAsrSend = nullptr;
    DestroyConVarObj(g_VarAsrMaxSec);
    g_VarAsrMaxSec = nullptr;
    DestroyConVarObj(g_VarAsrBox);
    g_VarAsrBox = nullptr;
    DestroyConVarObj(g_VarLevelBrief);
    g_VarLevelBrief = nullptr;
    DestroyConVarObj(g_VarVoiceKey);
    g_VarVoiceKey = nullptr;
    DestroyConVarObj(g_VarFetch);
    g_VarFetch = nullptr;
    DestroyConVarObj(g_VarPaintMode);
    g_VarPaintMode = nullptr;
    DestroyConVarObj(g_VarAutoPlay);
    g_VarAutoPlay = nullptr;
    DestroyConVarObj(g_VarDevMode);
    g_VarDevMode = nullptr;
    g_DevMode = false;   // 2026-08-29: 卸载复位(载入默认关)
    g_Vision = true;
    g_UiReady = false;
    g_ExitPending = false;      // 若在到期前被其他方式卸载(手动 plugin_unload), 停止待卸载轮询
    g_ExitUnloadIndex = -1;
    g_ExitDeadlineUs = 0;
    g_ExitViaCbuf = false;
    g_CbufAddText = nullptr;
    g_AutoPlay = false;
    g_AutoPlayLoop = false;
    g_AutoPlayPrevModel[0] = 0;
    g_AutoWatchPending = false;
    g_AutoWatchHoldSeen = false;
    g_AutoShotPending = false;
    g_AutoShotVision = false;
    g_WaitCount = 0;      // 清空 p2ds_wait 队列(卸载时挂起指令不再执行)
    g_WaitingVision = false;
    g_WaitingSeeName[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
    g_WaitingFetch = false;
    g_WaitingFetchUrl[0] = 0;
    g_RealConVarVTable = nullptr;
    g_RealConVarVTable2 = nullptr;
    g_pCVar = nullptr;
    g_RealConCmdVTable = nullptr;
    RegisterConCommand = nullptr;
    UnregisterConCommand = nullptr;

    UnhookEngineVGuiPaint();
    UnhookPanelPaintTraverse();

    g_PaintHookCalls = 0;
    g_PaintHookSawUi = false;
    g_PaintHookBad = false;
    g_PaintVerified = false;
    g_PaintMode = 0;
    g_StartDrawing = nullptr;
    g_FinishDrawing = nullptr;
    g_BracketResolved = false;
    g_BracketFailed = false;
    g_LastResolveUs = 0;
    g_ResolveFailCode = 0;
    g_ResolveStarts = 0;
    g_ResolveFins = 0;
    g_BracketCandsLogged = false;
    g_PauseSlotBad = false;      // IsPaused(86) 校准状态复位(每次加载重新校准)
    g_PauseSlotVerified = false;
    g_PauseSlotSamples = 0;
    g_PauseSlotMismatch = 0;
    g_ClPausedVar = nullptr;
    g_CoopMenuOpen = false;      // 合作 Esc 菜单锁存复位
    g_CoopMenuPollUs = 0;
    g_IsGameUIVisibleFn = nullptr;
    g_StatTraverseHits = 0;
    g_StatMatchHits = 0;
    g_StatDraws = 0;
    g_StatDropped = 0;
    g_StatPaintCalls = 0;
    g_StatPaintDraws = 0;
    g_StatRollUs = 0;

    g_Surface         = nullptr;
    g_InputSystem     = nullptr;
    g_Panel           = nullptr;
    DrawSetColor       = nullptr;
    DrawFilledRect     = nullptr;
    DrawLine           = nullptr;
    DrawSetTextFont    = nullptr;
    DrawSetTextColor   = nullptr;
    DrawSetTextureRGBA = nullptr;
    DrawSetTexture     = nullptr;
    DrawGetTextureSize = nullptr;
    DrawTexturedRect   = nullptr;
    IsTextureIDValid   = nullptr;
    CreateNewTextureID = nullptr;
    DrawColoredCircle  = nullptr;
    DrawColoredText    = nullptr;
    GetCursorPosition  = nullptr;
    GetScreenSize      = nullptr;
    ClientCmd          = nullptr;
    ExecuteClientCmd   = nullptr;
    g_EngineClient     = nullptr;
    p2dmeta::Shutdown();   // 玩家元数据(函数指针清空)
    OriginalPaintTraverse = nullptr;
    PanelGetName       = nullptr;
    g_PanelBase        = nullptr;
    g_PanelVtable      = nullptr;
    g_PanelCopy.reset();
    g_PanelVtableSize  = 0;
    g_Font             = 0;
    g_FontDefault      = 0;
    g_ChatFont         = 0;
    GetKernedCharWidthFn = nullptr;   // 引擎真实字符宽度(147)
    g_FontBaseTall     = 0;
    g_UIScale          = 1.0f;
    g_SchemeMgr        = nullptr;
    g_Scheme           = nullptr;
    GetIScheme         = nullptr;
    GetFont            = nullptr;
    GetFontTall        = nullptr;
    ChatPrintf         = nullptr;
    g_HudChat          = nullptr;
    UserMessageBegin   = nullptr;
    MessageEnd         = nullptr;
    GetLocalPlayerFn   = nullptr;
    g_EngineServer     = nullptr;
    g_IconTexture      = -1;
    g_PopupOpen        = false;
    g_PopupView        = 0;
    g_FocusField       = 0;
    g_Dragging         = false;
    g_BarXInited       = false;
    g_InLevel          = false;
    g_Simulating       = false;
    g_TopPanel         = 0;
    g_PausePanel       = 0;
    g_MenuPanel        = 0;
    s_GameWindow       = nullptr;
    s_WasLButtonDown   = false;
}

} // namespace p2dsui
