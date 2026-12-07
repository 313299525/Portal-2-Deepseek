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
//      菜单栏位置按归一化比例还原, 弹窗/聊天卡片/HUD/浮层各自钳进游戏窗口.
//      (v0.6.0 第六十二轮: 缩放系数=字体真实比例, 版面几何统一由 Get*Geom/
//       GetChatInputRect 提供, 绘制与命中判定不会漂; p2ds_ui_status 可自检)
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
//
// ---- 第七十七轮(2026-11-16)结构说明 ----------------------------------------
// 玩家 m08030 批准结构优化: 本文件原本 11215 行 / 581 KB 单文件, 现拆成
// 「本文件(骨架 100 行) + p2ds/src/ui/P2dsUi_*.inc 23 个片段」.
//
// 拆分手法是 #include 片段法 —— 同一个编译单元(TU), 片段按原顺序用 #include
// 拼回原来的 token 流, 因此编译结果与拆分前完全等价: 没有 extern, 没有跨 TU,
// 没有新的链接符号, 全局变量/静态函数/匿名命名空间一切照旧.
// 切分前后做过逐字节校验: 把 23 个片段按顺序内联回去, 与拆分前的原文件完全相同.
//
// 约定(改代码前必读):
//   1. 片段必须带 UTF-8 BOM. 工程是 MultiByte 字符集, 无 BOM 的 include 文件会被
//      按 ACP(GBK) 解释, 字符串字面量里的中文会变成乱码.
//   2. 片段之间不要互相 #include; 顺序由本文件决定, 片段里可以自由引用其它片段的
//      东西(同一 TU, 但顺序仍是"先定义后使用" —— 和拆分前一样).
//   3. 片段内的代码不要加 static 以外的可见性修饰(本来就是匿名命名空间/同一 TU).
//   4. 新功能请加在语义对应的片段里(精灵 -> 14_Sprite.inc, 绘制 -> 08_Draw.inc ...),
//      不要往 P2dsUI.cpp 这个骨架里堆代码.
//   5. 片段清单与各自职责见 docs/源码结构.md; 各片段也有自己的 banner 注释.
// ============================================================================

#include "pch.h"

#include "P2dsUI.hpp"
#include "P2dsIconData.hpp"
#include "P2dsPromptData.hpp"
#include "P2dsLevelData.hpp"
#include "P2dsSpriteData.hpp"
#include "ConCmd.hpp"
#include "Console.hpp"
#include "P2dsNet.hpp"
#include "P2dsVoice.hpp"
#include "P2dsAsr.hpp"
#include "ChatHistory.hpp"
#include "FileAgent.hpp"
#include "PlayerMeta.hpp"
#include "P2dsCrash.hpp"
#include "P2dsUnlock.hpp"
#include "P2dsGel.hpp"
#include "P2dsHeap.hpp"
#include "P2dsRules.hpp"
#include "P2dsVtf.hpp"
#include "Version.hpp"

#include <cmath>
#include <cctype>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

// ---------------------------------------------------------------------------
// 全局作用域前奏(不是 p2dsui 命名空间的一部分)
// ---------------------------------------------------------------------------
#include "ui/P2dsUi_00_Prelude.inc"

namespace p2dsui {
namespace {

// ---- 01 State ----
// 全局状态: 接口指针(g_Surface/g_InputSystem/g_Panel/g_EngineClient...),
//   开关, 位置, 缩放系数, 各种运行时缓存.
#include "ui/P2dsUi_01_State.inc"

// ---- 02 Utils ----
// 小工具: 字符串/像素/颜色/时间/日志等无状态辅助函数.
#include "ui/P2dsUi_02_Utils.inc"

// ---- 02b Lang ----
// 界面语言: Tr() 把屏幕上的英文换成当前语言(p2ds_lang 0 = English / 1 = 中文(默认) / 2 日本語 / 3 Русский 预留), UiFont() 给出该用的字体.
#include "ui/P2dsUi_02b_Lang.inc"

// ---- 03 Scale ----
// 缩放与版面: PickUiScale, S() 缩放系数, 字号选择, 分辨率变化响应.
#include "ui/P2dsUi_03_Scale.inc"

// ---- 04 Data ----
// 数据表: 地图列表 g_MapList, 关卡简介, 内嵌字符串表等.
#include "ui/P2dsUi_04_Data.inc"

// ---- 05 Settings ----
// settings.cfg 读写 + 设置面板各行的几何 (GetUiColorRowGeom/GetUiToneRowGeom/
//   GetModelRowGeom/GetTestButtonGeom ...), 绘制与命中判定共用一份几何.
#include "ui/P2dsUi_05_Settings.inc"

// ---- 06 Keybind ----
// 语音输入热键绑定: 虚拟键码 -> 引擎按键名, bind/unbind 下发.
#include "ui/P2dsUi_06_Keybind.inc"

// ---- 07 Input ----
// 输入处理: ProcessInput(每帧一次) —— 拖动菜单栏/点击按钮/设置页交互.
#include "ui/P2dsUi_07_Input.inc"

// ---- 08 Draw ----
// 绘制: 菜单栏, 弹窗主页/设置页, 按钮, 图标, 滑条, 文字.
#include "ui/P2dsUi_08_Draw.inc"

// ---- 09 Hooks ----
// 引擎钩子: Hooked_EngineVGuiPaint / Hooked_PaintTraverse + 安装与降级判断.
#include "ui/P2dsUi_09_Hooks.inc"

// ---- 10 Commands ----
// ConCommand 与 ConVar 回调主体: p2ds_ui_status, p2ds_color, p2ds_sprite,
//   p2ds_crashnow 等的实现.
#include "ui/P2dsUi_10_Commands.inc"

// ---- 11 HudChat ----
// HUD 与聊天卡片(浮层的几何与显示条件).
#include "ui/P2dsUi_11_HudChat.inc"

// ---- 12 ChatInput ----
// 聊天输入框: 光标/IME 候选窗位置/文本编辑与提交.
#include "ui/P2dsUi_12_ChatInput.inc"

// ---- 13 Level ----
// 关卡与语音识别相关的界面侧逻辑(关卡简介, ASR 状态展示).
#include "ui/P2dsUi_13_Level.inc"

// ---- 14 Sprite ----
// 世界精灵(第七十三~七十五轮): 世界坐标 -> 屏幕投影, VTF 自解码纹理,
//   p2ds_sprite 的 on/off/at/front/height/fov/mat/spawn/kill/probe/scan.
#include "ui/P2dsUi_14_Sprite.inc"

// ---- 14b PathEditor ----
// 路线编辑器(第百三十三轮, 玩家 m07894): 只在主菜单/暂停里开, 自己画 + 自己吃鼠标,
// 动作全部委托给 14 里的 SpritePathCommand. 必须紧跟 14(要用它的路线状态与文件函数).
#include "ui/P2dsUi_14b_PathEditor.inc"
#include "ui/P2dsUi_14c_Scene.inc"
#include "ui/P2dsUi_14d_ScenePanel.inc"
#include "ui/P2dsUi_14e_CrosshairPanel.inc"
// 第百七十八轮(玩家 m04421): p2ds_ent —— 实体数据探针(坐标/角度/flags/碰撞组)
#include "ui/P2dsUi_14f_EntityProbe.inc"
// 第两百二十四轮: 土豆枪的嘴部光 —— 材质代理 LightedMouth 只认 CMouthInfo.mouthopen,
// 这里让那个字节跟着 AI 的正文走(取 GetMouth 的槽位按形状认, 见模块头注释).
#include "ui/P2dsUi_14g_Potato.inc"

// ---- 15 Hud ----
// 自动游玩进度 HUD(DrawAutoHud)与其它屏幕顶部/底部提示.
#include "ui/P2dsUi_15_Hud.inc"

// ---- 16 ChatFlow ----
// 对话流程: 发送/接收/历史/浮层滚动与自动关闭.
#include "ui/P2dsUi_16_ChatFlow.inc"

// ---- 17 AutoPlay ----
// 自动游玩: 动作队列, 阶段进度, 思考计时, 插话与脱困.
#include "ui/P2dsUi_17_AutoPlay.inc"

// ---- 18 Screenshot ----
// 截图: p2ds_screenshot / p2ds_snap 的取图与落盘.
#include "ui/P2dsUi_18_Screenshot.inc"

// ---- 19 ConVars ----
// cvar 注册链与回调: 创建/SetVarString/On*Changed 归一化.
#include "ui/P2dsUi_19_ConVars.inc"

// ---- 19b Load guard ----
// 第两百二十轮之八: 把引擎 load 命令的回调换成我们的包装, 读档前还原凝胶补丁.
#include "ui/P2dsUi_19b_LoadGuard.inc"

} // namespace

// ---------------------------------------------------------------------------
// 命名空间级对外函数
// ---------------------------------------------------------------------------
// ---- 20 Public ----
// 命名空间级对外函数(匿名命名空间之外): Init/Shutdown 之外供 p2ds.cpp 调用的
//   接口, 例如 TickUi/PaintUi/ToggleUi/NotifyLevelInit 等.
#include "ui/P2dsUi_20_Public.inc"

// ---- 21 Init ----
// p2dsui::Init: 取接口, 注册 cvar/命令, 载入设置, 安装钩子, 装载素材.
#include "ui/P2dsUi_21_Init.inc"

// ---- 22 Shutdown ----
// p2dsui::Shutdown: 注销命令/cvar, 卸钩子, 断开线程, 复位全部全局状态.
#include "ui/P2dsUi_22_Shutdown.inc"

} // namespace p2dsui