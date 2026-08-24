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

// 支持的模型: 仅此两个, 均支持 1M 上下文; 默认 flash
#define P2DS_MODEL_FLASH "deepseek-v4-flash"
#define P2DS_MODEL_PRO   "deepseek-v4-pro"
// 识图模式模型(2026-08-23): DeepSeek 官方多模态 Exp(视觉理解), 见
// api-docs.deepseek.com/guides/vision/; 文本对话仍用 flash/pro
#define P2DS_MODEL_VISION "deepseek-v4-flash-vision-exp"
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
unsigned long  g_LastIconTryTick = 0;   // 图标重传节流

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
ConVar*                   g_VarModel           = nullptr;
ConVar*                   g_VarKey             = nullptr;
ConVar*                   g_VarThinking        = nullptr;
ConVar*                   g_VarSearch          = nullptr;
ConVar*                   g_VarPaintMode       = nullptr;   // 绘制路径逃生阀(诊断用, 不持久化)
void*                     g_RealConVarVTable   = nullptr;   // 游戏真实 ConVar 主虚表
void*                     g_RealConVarVTable2  = nullptr;   // ConVar 内部 IConVar 虚表

// ---- 输入状态 ----
bool s_WasLButtonDown = false;
HWND s_GameWindow     = nullptr;

// ---- 游戏状态(由插件回调驱动) ----
bool g_InLevel    = false;   // 是否在关卡内
bool g_Simulating = false;   // 是否正在模拟(暂停 = false)
char g_CurLevelName[96] = {0};   // 当前地图名(对话元数据用; 主菜单为空)
unsigned long g_PauseSeenTick = 0;   // 最近一次绘制到暂停菜单面板的时刻(暂停判定辅助)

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
    bool panelFresh = (GetTickCount() - g_PauseSeenTick < 600);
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
bool g_Vision               = false;        // 识图模式(默认关, 2026-08-23): 走视觉模型 + 独立会话历史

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
#define P2DS_SEE_PROMPT "请用中文简要描述这张《传送门 2》游戏截图: 画面内容、当前场景或关卡线索、界面元素、值得注意的细节。看不清就直说, 不要编造。"
bool  g_WaitingVision = false;            // 视觉请求进行中, 工具循环挂起
char  g_WaitingSeeName[80] = {0};         // 图片显示名(去扩展名)
char  g_WaitingToolResult[32768] = {0};   // 与 SEE 同轮的其他命令结果, 描述回来后一并入史
char  g_WaitingOrigReply[2048] = {0};     // 原命令回复(轮次上限兜底显示用)
bool  g_SnapPendingSend = false;       // Snap 按下后延迟发送中(输入锁定, 2026-08-23)
unsigned long g_SnapStartTick = 0;
bool  g_HideUiForShot = false;         // 截图窗口期隐藏自绘 UI(聊天卡片), 防截进画面

// 聊天"忙"状态(2026-08-23): AI 思考中 或 识图(<<SEE:>>)挂起期间都锁输入。
// 之前识图挂起时 g_ChatState 被置 0 让位给视觉请求, 输入框短暂解锁,
// 用户可借空隙发送文本打断工具循环——所有"输入框禁用"判定必须走这里
bool ChatBusy() {
    return (g_ChatState == 1) || g_WaitingVision || g_SnapPendingSend;
}

// ---- DeepSeek 对话浮层(自绘聊天卡片, 替代游戏聊天) ----
#define P2DS_CHAT_MAX_LINES     10
#define P2DS_CHAT_WIDTH         520.0f
#define P2DS_CHAT_FADE_AFTER    12000   // 最后一条消息后多久开始渐隐(ms)
#define P2DS_CHAT_FADE_MS       3000    // 渐隐时长
#define P2DS_CHAT_LINE_LEN      2048    // 单条消息文本上限(完整回复, 不再 600 截断)
#define P2DS_CHAT_ENTRY_MAXLINES 32     // 单条消息最多显示行数(超长部分滚动可看, 不加省略号)
#define P2DS_CHAT_FIXED_ROWS    8       // 卡片固定行数(高度恒定, 不随消息数量/滚动变化)
struct ChatLine {
    bool fromUser;
    char text[P2DS_CHAT_LINE_LEN];      // UTF-8 原文
};
ChatLine      g_ChatLines[P2DS_CHAT_MAX_LINES];
int           g_ChatLineCount = 0;
int           g_ChatScroll    = 0;       // 滚轮滚动: 从最新条目向上滚的条数
unsigned long g_LastChatTick  = 0;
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
unsigned long g_ChatBackTick = 0;       // 退格连删节流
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
int   g_ShotBtnX0 = 0, g_ShotBtnY0 = 0, g_ShotBtnX1 = 0, g_ShotBtnY1 = 0;   // "截图并发送"按钮(仅看图模式)

// ---- 截图状态(2026-08-23 上移到聊天区全局: Snap 按钮绘制需要, 声明必须早于 DrawChatOverlay) ----
bool  g_ScreenshotPending = false;
char  g_ScreenshotSrc[MAX_PATH] = {0};   // 引擎写出的源文件 portal2\screenshots\<name>.jpg
char  g_ScreenshotDst[MAX_PATH] = {0};   // 目标文件 p2ds_content\screenshots\<name>.jpg
unsigned long g_ScreenshotStartTick = 0;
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
unsigned long g_LastKeyTick = 0;
unsigned long g_LastBackTick = 0;       // 退格长按连删节流

// ---- 保存反馈 ----
unsigned long g_SaveFeedbackUntil = 0;  // Save 后绿色提示显示截止 tick(0=不显示)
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
    if (GetTickCount() - g_PauseSeenTick < 600) {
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

// 弹窗位置: 锚定在菜单栏正下方(无缝衔接), 随菜单栏移动; 菜单栏加宽后两者同宽对齐
void CalcPopupPos(int& px, int& py) {
    const int popW = S(480.0f);
    px = g_BarX;
    if (px < 0) px = 0;
    if (px + popW > g_ScrW) px = g_ScrW - popW;
    const int popH = S(380.0f);
    py = g_BarY + S(34.0f);   // 菜单栏底边, 弹窗边框上移 2px 与之重叠 => 无缝(随菜单栏竖直移动)
    if (py + popH > g_ScrH) py = g_ScrH - popH;   // 兜底: 屏幕过小时保证弹窗完整可见
    if (py < 0) py = 0;
}

// 前向声明: ConVar 赋值函数(定义在后文的 ConVar 区块, 前面多处使用)
void SetVarString(ConVar* v, const char* value);

// 前向声明: 对话浮层与相关入口(定义在后文的聊天输出区块, 绘制钩子/输入处理使用)
void DrawChatOverlay();
void DrawChatButton();
void ToggleChatVisible();
void AskDeepSeek(const char* user);
void PollChatInput();          // 对话输入框交互(钩子节流块调用)
void ClearChatContext();       // 清空上下文(浮层 + 历史轮次 + 开新会话文件)
void AddChatLine(bool fromUser, const char* text);   // 聊天浮层加一行(定义在聊天输出区块)
void SwitchHistoryMode(bool vision);                 // 识图/文本模式切换历史(定义见 ClearChatContext 后)
void SnapSendScreenshot();        // 看图模式"截图并发送"按钮(定义见 RequestScreenshot 后)
// (PollVisionStep 声明在 P2dsUI.hpp 的 p2dsui 命名空间——定义在匿名命名空间之外,
//  与 PollChat 同作用域, 2026-08-23 曾因声明放错作用域导致 LNK2001)
void OpenDeepSeekPlatform();   // 设置页链接(ProcessInput 调用, 定义在命令回调区)
void UpdatePromptsFiles();     // 设置页按钮: 删旧运行时提示词/关卡描述并重新释放(2026-08-21)
void LoadSystemPrompt(char* out, size_t cap);   // 读运行时系统提示词, 缺失写内嵌版(UpdatePromptsFiles 用)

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
    unsigned long now = GetTickCount();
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
void ReleaseLevelDescriptions() {
    char dir[MAX_PATH];
    snprintf(dir, sizeof(dir), "%s\\level_description", g_ContentDir);
    CreateDirectoryA(dir, nullptr);
    ConsoleMsg("P2DS: releasing level descriptions to %s (%d embedded)\n",
               dir, kP2dsLevelFileCount);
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
            // vision 必须先于 flash 判断: "deepseek-v4-flash-vision-exp" 含 flash 子串
            if (strcmp(a, "3") == 0 || NameContains(a, "vision")) {
                snprintf(g_Model, sizeof(g_Model), "%s", P2DS_MODEL_VISION);
            } else if (strcmp(a, "1") == 0 || NameContains(a, "flash")) {
                snprintf(g_Model, sizeof(g_Model), "%s", P2DS_MODEL_FLASH);
            } else if (strcmp(a, "2") == 0 || NameContains(a, "pro")) {
                snprintf(g_Model, sizeof(g_Model), "%s", P2DS_MODEL_PRO);
            } else {
                snprintf(g_Model, sizeof(g_Model), "%s", P2DS_MODEL_FLASH);
            }
        } else if (strncmp(line, "p2ds_key ", 9) == 0) {
            snprintf(g_Key, sizeof(g_Key), "%s", line + 9);
        } else if (strncmp(line, "p2ds_thinking ", 14) == 0) {
            g_Thinking = IsTruthy(line + 14);
        } else if (strncmp(line, "p2ds_search ", 12) == 0) {
            g_Search = IsTruthy(line + 12);
        } else if (strncmp(line, "p2ds_vision ", 12) == 0) {
            legacyVision = IsTruthy(line + 12);   // 旧版独立开关, 仅做迁移(2026-08-23)
        }
    }
    fclose(f);
    // 2026-08-23 用户要求: 视觉模型放 Model 栏(Flash/Pro/Vision), 不再用独立开关.
    // 旧 settings.cfg 的 p2ds_vision 1 迁移为直接选视觉模型; 识图模式 = 选了视觉模型
    if (legacyVision && strcmp(g_Model, P2DS_MODEL_VISION) != 0) {
        snprintf(g_Model, sizeof(g_Model), "%s", P2DS_MODEL_VISION);
    }
    g_Vision = (strcmp(g_Model, P2DS_MODEL_VISION) == 0);
}

void SaveSettings() {
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\settings.cfg", g_ContentDir);
    FILE* f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "p2ds_model %s\np2ds_key %s\np2ds_thinking %d\np2ds_search %d\n",
            g_Model, g_Key, g_Thinking ? 1 : 0, g_Search ? 1 : 0);
    fclose(f);
}

// ============================================================================
// 保存入口(唯一持久化路径 = settings.cfg 的 cfg 文本; 直接写, 不依赖 change 回调)
// ============================================================================
void SaveKeyAndSync() {
    // 空密钥不覆盖已有密钥(聚焦会清空编辑缓冲, 直接保存会抹掉旧密钥)
    if (g_KeyEdit[0] == 0) {
        g_SaveFeedbackUntil = GetTickCount() + 3000;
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
    g_SaveFeedbackUntil = GetTickCount() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: settings saved (key %d chars)\n", (int)strlen(g_Key));
}

void SetModelAndSave(const char* canonical) {
    bool wasVision = g_Vision;
    snprintf(g_Model, sizeof(g_Model), "%s", canonical);
    SaveSettings();
    if (g_VarModel) SetVarString(g_VarModel, canonical);   // 同步 cvar 值(回调即使触发也只是重复保存, 无害)
    // 2026-08-23 用户要求: 视觉模型放 Model 栏(Flash/Pro/Vision), 不用独立开关.
    // 选了视觉模型 = 识图模式 -> 切换独立会话历史(conv_vision_*)
    g_Vision = (strcmp(canonical, P2DS_MODEL_VISION) == 0);
    if (g_Vision != wasVision) {
        SwitchHistoryMode(g_Vision);
    }
    g_SaveFeedbackUntil = GetTickCount() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: model = %s\n", g_Model);
}

// 深度思考 / 搜索模式开关(UI 按钮与 ConVar 共用保存路径)
void SetThinkingAndSave(bool on) {
    g_Thinking = on;
    SaveSettings();
    if (g_VarThinking) SetVarString(g_VarThinking, on ? "1" : "0");
    g_SaveFeedbackUntil = GetTickCount() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: thinking mode = %d\n", on ? 1 : 0);
}

void SetSearchAndSave(bool on) {
    g_Search = on;
    SaveSettings();
    if (g_VarSearch) SetVarString(g_VarSearch, on ? "1" : "0");
    g_SaveFeedbackUntil = GetTickCount() + 3000;
    snprintf(g_SaveFeedbackText, sizeof(g_SaveFeedbackText), "%s",
             "Settings saved to settings.cfg");
    ConsoleMsg("P2DS: search mode = %d\n", on ? 1 : 0);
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

    unsigned long now = GetTickCount();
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
        unsigned long nowTick = GetTickCount();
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

    const int popW = S(480.0f), popH = S(380.0f);
    int px = 0, py = 0;
    CalcPopupPos(px, py);
    int fieldX0 = px + S(150.0f), fieldX1 = px + popW - S(20.0f);
    int modelY0 = py + S(62.0f), modelY1 = py + S(90.0f);
    int flashX0 = px + S(150.0f), flashX1 = px + S(240.0f);
    int proX0 = px + S(250.0f), proX1 = px + S(340.0f);
    int keyY0 = py + S(104.0f), keyY1 = py + S(132.0f);
    int thinkX0 = px + S(150.0f), thinkX1 = px + S(230.0f);   // 深度思考开关按钮
    int thinkY0 = py + S(138.0f), thinkY1 = py + S(162.0f);
    int searchX0 = px + S(150.0f), searchX1 = px + S(230.0f); // 搜索开关按钮
    int searchY0 = py + S(168.0f), searchY1 = py + S(192.0f);
    int visionX0 = px + S(350.0f), visionX1 = px + S(440.0f); // Model 栏第三个按钮: 视觉模型(2026-08-23)
    int saveX0 = px + popW - S(110.0f), saveX1 = px + popW - S(20.0f);
    int saveY0 = py + popH - S(46.0f), saveY1 = py + popH - S(20.0f);
    int closeX0 = px + popW - S(30.0f), closeX1 = px + popW - S(8.0f);   // 右上角 X 关闭按钮
    int closeY0 = py + S(10.0f), closeY1 = py + S(32.0f);
    int testX0 = px + popW - S(250.0f), testX1 = px + popW - S(130.0f);  // Test 连接测试按钮(Save 左侧)
    int testY0 = py + popH - S(46.0f), testY1 = py + popH - S(20.0f);
    int linkX0 = px + S(20.0f), linkX1 = px + S(430.0f);   // DeepSeek 平台链接
    int linkY0 = py + S(258.0f), linkY1 = py + S(280.0f);
    int updX0 = px + S(20.0f), updX1 = px + S(440.0f);     // Update Prompts 按钮(与绘制区一致, 2026-08-22 加宽)
    int updY0 = py + S(292.0f), updY1 = py + S(316.0f);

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
            } else if (InRect(g_MouseX, g_MouseY, visionX0, modelY0, visionX1, modelY1)) {
                SetModelAndSave(P2DS_MODEL_VISION);   // 视觉模型 = 识图模式(2026-08-23)
            } else if (InRect(g_MouseX, g_MouseY, thinkX0, thinkY0, thinkX1, thinkY1)) {
                SetThinkingAndSave(!g_Thinking);   // 深度思考开关
            } else if (InRect(g_MouseX, g_MouseY, searchX0, searchY0, searchX1, searchY1)) {
                SetSearchAndSave(!g_Search);       // 搜索开关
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
    const int popW = S(480.0f), popH = S(380.0f);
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

        // 模型选择器: Flash / Pro / Vision 三个按钮(2026-08-23: 视觉模型放 Model 栏,
        // 选了 Vision = 识图模式, 会话历史独立 conv_vision_*, 不再用独立开关)
        bool flashSel = (strcmp(g_Model, P2DS_MODEL_FLASH) == 0);
        bool proSel   = (strcmp(g_Model, P2DS_MODEL_PRO) == 0);
        bool visSel   = (strcmp(g_Model, P2DS_MODEL_VISION) == 0);
        int fbX0 = px + S(150.0f), fbX1 = px + S(240.0f);
        int pbX0 = px + S(250.0f), pbX1 = px + S(340.0f);
        int vbX0 = px + S(350.0f), vbX1 = px + S(440.0f);
        DrawRect(fbX0, py + S(62.0f), fbX1, py + S(90.0f), flashSel ? focusBd : idleBd);
        DrawRect(fbX0 + S(2.0f), py + S(64.0f), fbX1 - S(2.0f), py + S(88.0f), fieldBg);
        DrawText(fbX0 + S(22.0f), py + S(70.0f), flashSel ? Color{255, 255, 255, 255}
                                                          : Color{210, 210, 220, 255}, "Flash");
        DrawRect(pbX0, py + S(62.0f), pbX1, py + S(90.0f), proSel ? focusBd : idleBd);
        DrawRect(pbX0 + S(2.0f), py + S(64.0f), pbX1 - S(2.0f), py + S(88.0f), fieldBg);
        DrawText(pbX0 + S(32.0f), py + S(70.0f), proSel ? Color{255, 255, 255, 255}
                                                        : Color{210, 210, 220, 255}, "Pro");
        DrawRect(vbX0, py + S(62.0f), vbX1, py + S(90.0f), visSel ? focusBd : idleBd);
        DrawRect(vbX0 + S(2.0f), py + S(64.0f), vbX1 - S(2.0f), py + S(88.0f), fieldBg);
        DrawText(vbX0 + S(22.0f), py + S(70.0f), visSel ? Color{255, 255, 255, 255}
                                                        : Color{210, 210, 220, 255}, "Vision");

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

        // DeepSeek 开放平台链接(点击浏览器打开)
        {
            int lx0 = px + S(20.0f), lx1 = px + S(430.0f);
            int ly0 = py + S(258.0f), ly1 = py + S(280.0f);
            bool lhov = InRect(g_MouseX, g_MouseY, lx0, ly0, lx1, ly1);
            DrawText(px + S(20.0f), py + S(258.0f),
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
            int uy0 = py + S(292.0f), uy1 = py + S(316.0f);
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
            DrawText(px + S(20.0f), py + S(226.0f), {255, 214, 102, 255},
                     "Testing connection to DeepSeek...");
        } else if (g_TestState == 2) {
            DrawText(px + S(20.0f), py + S(226.0f), {120, 220, 120, 255}, g_TestMessage);
        } else if (g_TestState == 3) {
            DrawText(px + S(20.0f), py + S(226.0f), {230, 100, 100, 255}, g_TestMessage);
        }

        int sx0 = px + popW - S(110.0f), sx1 = px + popW - S(20.0f);
        int sy0 = py + popH - S(46.0f), sy1 = py + popH - S(20.0f);
        bool hover = InRect(g_MouseX, g_MouseY, sx0, sy0, sx1, sy1);
        DrawRect(sx0, sy0, sx1, sy1, hover ? Color{123, 148, 255, 255}
                                           : Color{77, 107, 254, 255});
        DrawText(sx0 + S(30.0f), sy0 + S(6.0f), {255, 255, 255, 255}, "Save");

        DrawText(px + S(20.0f), py + S(210.0f), {150, 150, 160, 255},
                 "Pick a model, click the key field to edit it.");
        // 保存反馈(点击 Save / 回车 / 切换模型或模式开关后提示 3 秒)
        if (g_SaveFeedbackUntil > GetTickCount()) {
            DrawText(px + S(20.0f), py + S(236.0f), {120, 220, 120, 255},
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
            const int barW = S(480.0f), barH = S(34.0f), popH = S(380.0f);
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
    unsigned long nowHook = GetTickCount();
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

    // 重新释放内嵌版: 关卡描述立即重写; 系统提示词下次聊天时 LoadSystemPrompt
    // 发现缺失会写回, 这里也直接写一份保持即时生效
    ReleaseLevelDescriptions();
    char sysBuf[32768];   // 32768: 专业版系统提示词约 17KB, 与 AskDeepSeek 的 sys 缓冲同步(2026-08-22)
    LoadSystemPrompt(sysBuf, sizeof(sysBuf));

    g_SaveFeedbackUntil = GetTickCount() + 3000;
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

// 读取运行时系统提示词 p2ds_content\system_prompt.txt; 不存在则写入内置默认并返回
void LoadSystemPrompt(char* out, size_t cap) {
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\system_prompt.txt", g_ContentDir);
    FILE* f = fopen(path, "rb");
    if (f) {
        size_t n = fread(out, 1, cap - 1, f);
        fclose(f);
        out[n] = 0;
        return;
    }
    // 内置默认: 由 PreBuildEvent 调用 gen_prompt.ps1 在每次编译前从
    // assets\system_prompt.txt 自动生成 P2dsPromptData.hpp 并编译进 DLL(勿手改),
    // 写回文件是为了让用户可以就地修改运行时版本
    snprintf(out, cap, "%s", kP2dsSystemPrompt);
    f = fopen(path, "wb");
    if (f) {
        fwrite(kP2dsSystemPrompt, 1, strlen(kP2dsSystemPrompt), f);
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
    g_LastChatTick = GetTickCount();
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
    bool faded = (GetTickCount() - g_LastChatTick) >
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

void DrawChatOverlay() {
    g_ClearBtnX0 = g_ClearBtnY0 = g_ClearBtnX1 = g_ClearBtnY1 = 0;
    g_ShotBtnX0 = g_ShotBtnY0 = g_ShotBtnX1 = g_ShotBtnY1 = 0;
    if (g_HideUiForShot) return;   // 截图窗口期: 不画聊天卡片/输入框(2026-08-23)
    if (!g_ChatFont || g_ChatManualHidden) return;

    // 先算几何(悬停判定与渐隐冻结都需要卡片/输入框矩形)
    int tall = GetFontTall ? GetFontTall(g_Surface, g_ChatFont) : 16;
    if (tall <= 0) tall = 16;
    int lineH = tall + S(8.0f);
    int pad = S(10.0f);
    int margin = S(24.0f);
    // 暂停时收窄卡片(避开暂停菜单左侧边缘), 其余状态固定 520 宽
    bool pausedNow = IsPauseActive();
    int cardW = pausedNow ? S(480.0f) : S(P2DS_CHAT_WIDTH);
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

    unsigned long now = GetTickCount();
    // 取消输入聚焦的瞬间重置停留计时(否则计时早已超时, 一失焦就立刻消失)
    if (g_ChatWasFocused && !g_ChatInputFocused) {
        g_LastChatTick = now;
    }
    g_ChatWasFocused = g_ChatInputFocused;

    // 渐隐: 最后一条消息后 P2DS_CHAT_FADE_AFTER 开始, P2DS_CHAT_FADE_MS 内淡出;
    // 输入框聚焦(打字中)或鼠标悬停在卡片/输入框上时冻结渐隐;
    // 完全消失后悬停不复活(只有 C 按钮能再显示).
    unsigned long age = g_ChatInputFocused ? 0 : (now - g_LastChatTick);
    if (age > P2DS_CHAT_FADE_AFTER + P2DS_CHAT_FADE_MS) return;
    if (hoverOnCard || hoverOnInput) {
        g_LastChatTick = now;   // 悬停冻结渐隐
        age = 0;
    }
    int alpha = 255;
    if (age > P2DS_CHAT_FADE_AFTER) {
        unsigned long fade = age - P2DS_CHAT_FADE_AFTER;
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
        if (g_ChatInputFocused && !thinking && ((GetTickCount() / 500) & 1)) {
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
    // 清空上下文按钮(卡片可见且鼠标在按钮矩形内)
    if (lbtn && !s_ChatWasLBtn) {
        if (g_ClearBtnX1 > g_ClearBtnX0 &&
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
    unsigned long now = GetTickCount();
    unsigned long age = now - g_LastChatTick;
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

// DeepSeek 回复出口: 默认走自绘浮层; P2DS_USE_GAME_CHAT=true 时切回游戏聊天旧路
void SayChat(const char* text) {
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
    if (!g_Key[0]) {
        ConsoleMsg("P2DS: no API key set (use p2ds_key), cannot chat\n");
        return;
    }
    // 人类发起的提问重置工具轮次上限; 工具循环内的自动追问不重置
    if (!g_InToolLoop) {
        g_ToolRoundsLeft = P2DS_AGENT_MAX_ROUNDS;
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

    char sys[32768];   // 32768: 专业版系统提示词约 17KB(2026-08-22 加大)
    LoadSystemPrompt(sys, sizeof(sys));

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
                strlen(user) + 1;
    char* blob = static_cast<char*>(malloc(textNeed ? textNeed : 1));
    if (!msgs || !blob) {
        free(msgs);
        free(blob);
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
                                          metaTime, metaLevel, metaPlayer, user)) + 1;
    } else {
        w += static_cast<size_t>(snprintf(w, textNeed - static_cast<size_t>(w - blob),
                                          "[%s | level=%s] %s",
                                          metaTime, metaLevel, user)) + 1;
    }
    ++m;

    // 2026-08-23: 视觉模型放 Model 栏(Flash/Pro/Vision), g_Model 即请求模型;
    // 选 Vision = 识图模式, 会话历史独立(conv_vision_*, 见 SwitchHistoryMode)
    // 先冻结本轮元数据, 再发请求; 失败则取消冻结
    if (!p2dshist::BeginTurn(metaTime, metaLevel, metaPlayer, user) ||
        !p2dsnet::StartChatRequest(g_Key, g_Model, g_Thinking, g_Search, msgs, m)) {
        p2dshist::CancelPending();
        free(blob);
        free(msgs);
        ConsoleMsg("P2DS: a chat request is already running\n");
        return;
    }
    free(blob);
    free(msgs);

    g_ChatState = 1;
    if (!g_InToolLoop) {
        AddChatLine(true, user);   // 人类提问进浮层; 工具轮次的追问静默(用户无感)
    }
    ConsoleMsg("P2DS: asking DeepSeek (%s, %d history turns, level=%s)...\n",
               g_Model, history, metaLevel);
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
    p2dshist::Clear();
    p2dshist::CancelPending();
    p2dsnet::CancelChatRequest();
    p2dsnet::CancelVisionRequest();   // 识图(<<SEE:>>)也一并硬停(2026-08-23)
    g_ChatState = 0;
    g_WaitingVision = false;
    g_WaitingSeeName[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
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
    g_LastChatTick = GetTickCount();
    ConsoleMsg("P2DS: conversation context cleared (old session archived)\n");
}

// 识图/文本模式切换(2026-08-23 用户要求): 看图模式的对话独立成文件
// (conversations\conv_vision_*.txt), 切换模式 = 切换读取/写入不同的历史文件.
// 流程: 硬停进行中的请求(防写进错误模式的文件) -> 清浮层 -> 重载新模式最新会话.
void SwitchHistoryMode(bool vision) {
    if (g_ChatState == 1) {          // 请求进行中: 与 Clear 同款硬停(不落盘)
        p2dsnet::CancelChatRequest();
        g_ChatState = 0;
    }
    p2dsnet::CancelVisionRequest();  // 挂起的识图请求一并硬停(2026-08-23)
    g_WaitingVision = false;
    g_WaitingSeeName[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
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
    g_LastChatTick = GetTickCount();

    p2dshist::Init(g_ConvDir, vision);   // 载入该模式最新会话(内部打印 loaded 行)
    for (int i = 0; i < p2dshist::TurnCount(); ++i) {
        const p2dshist::Turn* t = p2dshist::GetTurn(i);
        AddChatLine(true, t->user);
        AddChatLine(false, t->assistant);
    }
    ConsoleMsg("P2DS: switched to %s history (%d turns, session: %s)\n",
               vision ? "vision" : "text",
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
#define P2DS_SCREENSHOT_QUALITY   90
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
    g_ScreenshotStartTick = GetTickCount();
    g_ScreenshotLast[0] = 0;

    char cmd[256];
    if (jpegOk) {
        snprintf(cmd, sizeof(cmd), "jpeg %s %d", unique, P2DS_SCREENSHOT_QUALITY);
    } else {
        snprintf(cmd, sizeof(cmd), "screenshot %s", unique);   // 部分版本支持文件名
    }
    ExecuteClientCmd(g_EngineClient, cmd);   // 虚表 104, 无 FCVAR 检查(7 会拦 jpeg)
    ConsoleMsg("P2DS: screenshot requested: %s.%s -> %s\n", unique, ext, dstDir);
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
        ConsoleMsg("P2DS: snap is only available in vision mode\n");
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
    g_SnapStartTick = GetTickCount();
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
    if (GetTickCount() - g_SnapStartTick < 200) return;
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
        } else {
            DWORD err = GetLastError();
            if (GetTickCount() - g_ScreenshotStartTick > P2DS_SCREENSHOT_WAIT_MS) {
                snprintf(g_ScreenshotLast, sizeof(g_ScreenshotLast),
                         "move failed (err=%lu): %s", err, g_ScreenshotSrc);
                ConsoleMsg("P2DS: WARNING: screenshot move failed (err=%lu): %s\n",
                           err, g_ScreenshotSrc);
                g_ScreenshotPending = false;
                g_HideUiForShot = false;
            }
        }
        return;
    }
    if (GetTickCount() - g_ScreenshotStartTick > P2DS_SCREENSHOT_WAIT_MS) {
        snprintf(g_ScreenshotLast, sizeof(g_ScreenshotLast),
                 "timed out, engine did not write: %s", g_ScreenshotSrc);
        ConsoleMsg("P2DS: WARNING: screenshot timed out, engine did not write %s\n",
                   g_ScreenshotSrc);
        g_ScreenshotPending = false;
        g_HideUiForShot = false;
    }
}

// ============================================================================
// ConVar 版 p2ds_model / p2ds_key
//
// 用 ConVar(而非 ConCommand)注册后, 引擎原生会在控制台命令列表里显示
// "p2ds_model deepseek-v4-flash" 这种 "命令名 + 当前值" 的形式(sv_cheats 同款),
// 输入过程中即可看到当前值; p2ds_key 带 FCVAR_PROTECTED, 控制台显示
// ***PROTECTED*** 而非真实密钥.
//
// 模糊匹配: 设置值通过 change callback 归一化
// (flash/1 -> deepseek-v4-flash, pro/2 -> deepseek-v4-pro, 其他 -> flash).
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
    const char* raw = g_VarModel->m_pszString;
    const char* canonical;
    // vision 必须先于 flash 判断: "deepseek-v4-flash-vision-exp" 含 flash 子串
    if (raw && (strcmp(raw, "3") == 0 || NameContains(raw, "vision"))) {
        canonical = P2DS_MODEL_VISION;
    } else if (raw && (strcmp(raw, "1") == 0 || NameContains(raw, "flash"))) {
        canonical = P2DS_MODEL_FLASH;
    } else if (raw && (strcmp(raw, "2") == 0 || NameContains(raw, "pro"))) {
        canonical = P2DS_MODEL_PRO;
    } else {
        canonical = P2DS_MODEL_FLASH;   // 无效输入回退默认 flash
    }
    if (raw && strcmp(raw, canonical) != 0) {
        g_InVarCallback = true;
        SetVarString(g_VarModel, canonical);
        g_InVarCallback = false;
    }
    bool wasVision = g_Vision;
    snprintf(g_Model, sizeof(g_Model), "%s", canonical);
    SaveSettings();
    // 2026-08-23: 视觉模型 = 识图模式(Model 栏选择), 切换时换独立会话历史;
    // 初始化阶段(g_UiReady=false)历史未加载, 不切
    g_Vision = (strcmp(canonical, P2DS_MODEL_VISION) == 0);
    if (g_Vision != wasVision && g_UiReady) {
        SwitchHistoryMode(g_Vision);
    }
    // (2026-08-22 简洁控制台: 不再打印——加载同步设置与每次赋值都会触发回调,
    //  打印会刷屏; 设置界面有反馈, 真要看值用 p2ds_ui_status)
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
    } else if (!inLevel) {
        g_CurLevelName[0] = 0;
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
    ConsoleMsg("  model: %s\n", g_Model);
    ConsoleMsg("  key: %s (%d chars)\n",
               g_Key[0] ? "(set)" : "(empty)", (int)strlen(g_Key));
    ConsoleMsg("  commands: open=%d status=%d chat_clear=%d history=%d screenshot=%d snap=%d\n",
               g_CmdOpenUI && g_CmdOpenUI->m_bRegistered,
               g_CmdStatus && g_CmdStatus->m_bRegistered,
               g_CmdChatClear && g_CmdChatClear->m_bRegistered,
               g_CmdHistory && g_CmdHistory->m_bRegistered,
               g_CmdScreenshot && g_CmdScreenshot->m_bRegistered,
               g_CmdSnap && g_CmdSnap->m_bRegistered);
    ConsoleMsg("  screenshot: pending=%d last=%s\n", g_ScreenshotPending ? 1 : 0,
               g_ScreenshotLast[0] ? g_ScreenshotLast : "(none)");
    ConsoleMsg("  cvars: model=%d key=%d thinking=%d search=%d paintmode=%d\n",
               g_VarModel != nullptr, g_VarKey != nullptr,
               g_VarThinking != nullptr, g_VarSearch != nullptr,
               g_VarPaintMode != nullptr);
    ConsoleMsg("  modes: thinking=%d search=%d vision=%d (model: %s)\n",
               g_Thinking ? 1 : 0, g_Search ? 1 : 0, g_Vision ? 1 : 0, g_Model);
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
void PollChat() {
    PollPendingScreenshot();   // 截图异步写出轮询(无条件路径, 见 PollPendingScreenshot 注释)
    PollSnapPendingSend();     // Snap 延迟发送轮询(0.2s 后截图+发送, 2026-08-23)
    PollVisionStep();          // 识图(<<SEE:>>)结果轮询(无条件路径; 见 PollVisionStep 注释)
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
                ConsoleMsg("P2DS: turn stored (session: %s)\n",
                           p2dshist::SessionFile());
            } else {
                ConsoleMsg("P2DS: WARNING: reply without pending turn (not stored)\n");
            }

            // 智能体文件命令: 执行文件读写, 结果作为新用户轮次自动追问模型.
            // 中间轮次(命令回复与工具结果)对用户透明: 只进历史不进浮层;
            // 最终回答(无命令)才显示.
            char toolResult[32768];   // 16KB 关卡描述 + 多个命令结果, 8192 不够
            int cmds = p2dsagent::ProcessCommands(reply, toolResult, sizeof(toolResult));
            if (cmds > 0) {
                // <<SEE:>> 识图(2026-08-23): 图片→视觉模型是异步网络请求, 先把工具
                // 循环挂起; 描述回来后由 PollVisionStep 追加结果并继续追问(不进浮层)
                char seePath[MAX_PATH] = {0};
                char seeName[80] = {0};
                bool seePending = p2dsagent::TakePendingSee(seePath, sizeof(seePath),
                                                            seeName, sizeof(seeName));
                if (seePending && g_Key[0] &&
                    p2dsnet::StartVisionRequest(g_Key, P2DS_MODEL_VISION, seePath,
                                                P2DS_SEE_PROMPT)) {
                    snprintf(g_WaitingSeeName, sizeof(g_WaitingSeeName), "%s", seeName);
                    snprintf(g_WaitingToolResult, sizeof(g_WaitingToolResult), "%s",
                             toolResult);
                    snprintf(g_WaitingOrigReply, sizeof(g_WaitingOrigReply), "%s", reply);
                    g_WaitingVision = true;
                    g_ChatState = 0;   // 对话请求已结束, 挂起期间不占对话状态
                    ConsoleMsg("P2DS: vision request started: %s (tool loop paused)\n",
                               seePath);
                } else {
                    if (seePending) {
                        size_t cur = strlen(toolResult);
                        snprintf(toolResult + cur, sizeof(toolResult) - cur,
                                 "[识图失败] 视觉通道不可用(API key 为空或已有识图请求在跑)\n");
                    }
                    ConsoleMsg("P2DS: agent round: %d commands (silent)\n", cmds);
                    if (g_ToolRoundsLeft > 0) {
                        --g_ToolRoundsLeft;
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
            }
            ConsoleMsg("P2DS: DeepSeek replied (%d chars)\n", (int)strlen(reply));
        } else {
            p2dshist::CancelPending();
            ConsoleMsg("P2DS: chat request returned empty reply\n");
        }
    } else {
        p2dshist::CancelPending();
        ConsoleMsg("P2DS: chat request failed: %s\n", p2dsnet::GetChatReply());
    }
}

// 识图(<<SEE:>>)结果轮询(2026-08-23): 视觉请求完成后, 把描述文本追加进同轮的
// 工具结果(与 R/RL/W/C 的结果拼在一起), 继续被挂起的工具循环——结果入史 +
// 追问模型, 玩家只看到最终回答. 挂在 PollChat 无条件路径(PollChat 幂等, 安全).
void PollVisionStep() {
    if (!g_WaitingVision) {
        p2dsnet::PollVisionState();   // 排空迟到终态(与 PollChatState 同款)
        return;
    }
    int s = p2dsnet::PollVisionState();
    if (s == 1) return;               // 请求中
    g_WaitingVision = false;

    char toolResult[32768];
    snprintf(toolResult, sizeof(toolResult), "%s", g_WaitingToolResult);
    if (s == 2) {
        const char* desc = p2dsnet::GetVisionReply();
        size_t cur = strlen(toolResult);
        snprintf(toolResult + cur, sizeof(toolResult) - cur,
                 "[截图 %s 的描述]\n%s\n",
                 g_WaitingSeeName[0] ? g_WaitingSeeName : "(unnamed)",
                 (desc && desc[0]) ? desc : "(空描述)");
        ConsoleMsg("P2DS: vision result received (%d chars)\n",
                   static_cast<int>(desc ? strlen(desc) : 0));
    } else {
        const char* err = p2dsnet::GetVisionReply();
        size_t cur = strlen(toolResult);
        snprintf(toolResult + cur, sizeof(toolResult) - cur,
                 "[识图失败] 视觉模型未能读取图片: %s\n",
                 (err && err[0]) ? err : "unknown error");
    }

    if (g_ToolRoundsLeft > 0) {
        --g_ToolRoundsLeft;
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
    g_Vision = false;        // 识图模式默认关(2026-08-23; 随后 LoadSettings 按 cfg 覆盖)
    g_UiReady = false;
    g_WaitingVision = false;   // <<SEE:>> 挂起复位
    g_WaitingSeeName[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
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
    g_CurLevelName[0] = 0;

    // 1. 游戏窗口(点击焦点检查)
    s_GameWindow = FindWindowA("Valve001", nullptr);
    CreateChatEdit();   // 原生输入框宿主(2026-08-23 方案 A; 隐藏态, 输入框出现时显示)

    // 2. p2ds_content 目录 + 加载设置
    InitContentDir();
    LoadSettings();
    p2dsagent::Init(g_ContentDir);   // 智能体文件沙盒 p2ds_content\files 目录
    p2dsagent::SetScreenshotNameProvider(&LastScreenshotName);   // 截图实际文件名回传(2026-08-23)
    ReleaseLevelDescriptions();      // 释放内嵌关卡描述到 level_description 目录(缺失才写)
    // 2.1 立即释放系统提示词到运行时目录(2026-08-22 用户要求): 插件一加载就写,
    //     不用等首次聊天; 与关卡描述同策略——文件已存在则不覆盖(尊重玩家自定义
    //     的 system_prompt.txt). LoadSystemPrompt 内部实现"缺失才写".
    {
        char sysBuf[32768];
        LoadSystemPrompt(sysBuf, sizeof(sysBuf));
    }
    g_ToolRoundsLeft = P2DS_AGENT_MAX_ROUNDS;
    g_InToolLoop = false;

    // 2.5 对话历史: 读取最新会话文件恢复上下文(轮次进内存, 全部进浮层显示).
    // 识图模式(2026-08-23)读独立的 conv_vision_*.txt, 与文本模式历史隔离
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
                                           "p2ds_snap - vision mode: timestamped screenshot + auto-send system prompt to AI (same as Snap button, 2026-08-23)",
                                           FCVAR_NONE);
                // 只注册 p2ds_screenshot 一个命令(2026-08-23 用户要求: 控制台命令
                // 列表不想看到别名; 曾试过 p2ds_screenshotr/p2ds_screenshots 均已取消)
                *(void**)g_CmdOpenUI = g_RealConCmdVTable;
                *(void**)g_CmdStatus = g_RealConCmdVTable;
                *(void**)g_CmdChatClear = g_RealConCmdVTable;
                *(void**)g_CmdHistory = g_RealConCmdVTable;
                *(void**)g_CmdScreenshot = g_RealConCmdVTable;
                *(void**)g_CmdSnap = g_RealConCmdVTable;
                if (RegisterConCommand) {
                    RegisterConCommand(cvar, g_CmdOpenUI);
                    RegisterConCommand(cvar, g_CmdStatus);
                    RegisterConCommand(cvar, g_CmdChatClear);
                    RegisterConCommand(cvar, g_CmdHistory);
                    RegisterConCommand(cvar, g_CmdScreenshot);
                    RegisterConCommand(cvar, g_CmdSnap);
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
                                        "DeepSeek model: flash/1 = deepseek-v4-flash (default), pro/2 = deepseek-v4-pro (1M context)",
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
                                         "Search mode: 1/on/true = enabled (default 0)",
                                         false, 0, false, 0);
                g_KeyInitDone = false;   // Create 阶段引擎可能以默认值触发回调, 先屏蔽防误写
                if (CreateConVarObj(g_VarModel, &OnModelChanged) &&
                    CreateConVarObj(g_VarKey, &OnKeyChanged) &&
                    CreateConVarObj(g_VarThinking, &OnThinkingChanged) &&
                    CreateConVarObj(g_VarSearch, &OnSearchChanged)) {
                    // 把已加载的设置同步进 cvar(回调会归一化并保存)
                    SetVarString(g_VarModel, g_Model);
                    g_KeyInitDone = true;   // 同步真实密钥时让回调生效(存储 + 保存 + 回写掩码)
                    SetVarString(g_VarKey, g_Key);
                    // 显式回写掩码: 不依赖 InternalSetValue 是否触发回调, 保证 cvar 值永远是掩码
                    SetVarString(g_VarKey, g_Key[0] ? P2DS_KEY_MASK : "");
                    SetVarString(g_VarThinking, g_Thinking ? "1" : "0");
                    SetVarString(g_VarSearch, g_Search ? "1" : "0");
                }
                g_KeyInitDone = true;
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
    // 等待连接测试/对话工作线程结束(防止 DLL 卸载时线程仍在执行本模块代码)
    p2dsnet::Shutdown();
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
    }
    delete g_CmdOpenUI;
    delete g_CmdStatus;
    delete g_CmdChatClear;
    delete g_CmdHistory;
    delete g_CmdScreenshot;
    delete g_CmdSnap;
    g_CmdOpenUI = nullptr;
    g_CmdStatus = nullptr;
    g_CmdChatClear = nullptr;
    g_CmdHistory = nullptr;
    g_CmdScreenshot = nullptr;
    g_CmdSnap = nullptr;

    // 销毁 ConVar(注销 + 引擎析构 + 释放)
    DestroyConVarObj(g_VarModel);
    g_VarModel = nullptr;
    DestroyConVarObj(g_VarKey);
    g_VarKey = nullptr;
    DestroyConVarObj(g_VarThinking);
    g_VarThinking = nullptr;
    DestroyConVarObj(g_VarSearch);
    g_VarSearch = nullptr;
    DestroyConVarObj(g_VarPaintMode);
    g_VarPaintMode = nullptr;
    g_Vision = false;
    g_UiReady = false;
    g_WaitingVision = false;
    g_WaitingSeeName[0] = 0;
    g_WaitingToolResult[0] = 0;
    g_WaitingOrigReply[0] = 0;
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
