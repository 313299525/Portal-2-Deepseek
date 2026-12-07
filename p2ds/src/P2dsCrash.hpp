// ============================================================================
// P2dsCrash.hpp -- 崩溃黑匣子(第六十九轮 2026-11-15; 第七十轮 v2 加第一次机会异常)
//
// 目的: 玩家实机出现"载入地图后不到 1 秒崩溃 / AI 用 map 进图大概率崩",
// 而 SAR 的崩溃日志没有可用符号(portal2.exe(LauncherMain+0x6f9a90e0) 这种
// 偏移不可能是真的, 0x77xxxxxx 各帧也认不出模块), 光靠它无法定位.
//
// v1 只装 SetUnhandledExceptionFilter, 实机一次都没写出来 -- SAR 在 autoexec.cfg
// 里后才 plugin_load(比命令行上的 p2ds 晚), 顶层过滤器只认最后安装的那个.
// v2 改成三层: AddVectoredExceptionHandler(第一次机会, 抢先) +
//               SetUnhandledExceptionFilter(未处理) +
//               std::set_terminate(terminate/abort),
// 另外 Rearm() 把顶层过滤器周期性抢回来.
//
// 输出(全部在 contentDir\crash\): box.txt 时间线 / last_notes.txt 面包屑快照 /
// crash_<时间>_<pid>_<kind>.txt 文本报告 / 同名 .dmp minidump.
//
// 用法: Init 里一次 Install(g_ContentDir), Unload 里 Shutdown();
//       热路径只调 SetStage/Note, 都是几百纳秒级的定长格式化, 不分配内存;
//       低频事件(换关/执行命令)再调 Mark, 会追加一行到 box.txt.
//
// 注意: 本文件为 UTF-8 编码(带 BOM), 工程启用 /utf-8; 注释只用半角标点.
// ============================================================================
#pragma once

namespace p2dscrash {

// 安装三层异常处理器并准备输出目录(contentDir = ...\p2ds_content).
void Install(const char* contentDir);

// 卸载时恢复先前安装的处理器(尽力而为; 已写出的转储文件保留).
void Shutdown();

// 诊断(第两百一十八轮, 玩家 m08439「退出p2ds时游戏崩溃」): 把本 DLL 钉在进程里, 并让
// Shutdown() 保留三层处理器 —— 只有这样才能抓到"插件卸载之后"的崩溃, 那时 handler 代码
// 本来会随 DLL 一起消失. 一次性开关: 钉住之后引擎的 FreeLibrary 不再真正卸载, 热重载会二次
// 初始化, 所以查完必须重开游戏.
void SetPinMode(bool on);
bool PinMode();

// 把顶层未处理异常过滤器重新装回最顶层(被别的插件顶掉后抢回来).
// 返回 true = 确实发现被别人顶掉并抢了回来(建议打一行日志).
bool Rearm();

// 给"当前线程"起个身份名(server / paint / net-chat / voice / asr ...).
void SetThreadTag(const char* tag);

// 记录"当前线程此刻正在做什么"(热路径可用, 定长拷贝).
void SetStage(const char* fmt, ...);

// 往面包屑环形缓冲里记一条(低频事件: 换关/执行命令/请求起落), 并节流落盘.
void Note(const char* fmt, ...);

// 追加一行到 crash\box.txt(低频里程碑: 装载/换关/重装过滤器), 进程静默死掉也能看.
void Mark(const char* fmt, ...);

// 立刻按当前状态写一份报告 + minidump(kind=manual), 不需要真的崩溃.
// 用途: 验证黑匣子管道(输出目录/dbghelp/模块解析)是否打通.
void Snapshot(const char* why);

// 当前线程身份(未设置时 "unknown"), 供普通日志打线程名用.
const char* ThreadTag();

// 输出目录(未 Install 时为空串).
const char* Dir();

} // namespace p2dscrash
