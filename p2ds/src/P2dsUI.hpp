#pragma once

// ============================================================================
// P2dsUI -- 游戏内 UI(右下角圆形按钮 + 点击弹出弹窗 + 控制台命令)
//
// 用法: 在插件的 Load 回调中调用 p2dsui::Init(interfaceFactory),
//       在 Unload 中调用 p2dsui::Shutdown().
// ============================================================================

namespace p2dsui {

// 引擎工厂函数类型(与 Exports.hpp 中的 CreateInterfaceFn 一致)
typedef void* (*CreateInterfaceFn)(const char* pName, int* pReturnCode);

// 初始化: 获取 VGUI 接口, 安装 IEngineVGui::Paint(索引 14, 每帧绘制主路径)与
// IPanel::PaintTraverse(回退绘制 + 信号采集)钩子, 注册控制台命令
// (p2ds_openui / p2ds_ui_status).
// 返回 false 表示 UI 不可用(插件仍可继续加载, 只是没有 UI).
bool Init(CreateInterfaceFn engineFactory);

// 卸载: 注销命令, 还原钩子, 释放状态.
void Shutdown();

// 第百二十六轮: 引擎不一定调用 Unload 就卸掉本 DLL. DllMain(DLL_PROCESS_DETACH) 里
// 调这个把引擎单例(IPanel / IEngineVGui)的 vptr 还原成原始虚表 —— 只写指针 + VirtualQuery,
// 不打印不分配, 加载器锁里也安全. 补丁块本身留在进程内存里, 下次 Init 靠 magic 复用.
void RestoreEngineHooksOnDetach();

// 切换弹窗开/关(控制台命令 p2ds_openui 使用)
void TogglePopup();

// 弹窗当前是否打开
bool IsPopupOpen();

// 设置游戏状态(由插件回调驱动):
//   inLevel     - 当前是否在关卡内
//   simulating  - 是否正在模拟(暂停时为 false)
//   mapName     - 当前地图名(对话元数据用; 主菜单传 nullptr)
// UI 只在主菜单(!inLevel)或暂停(inLevel && !simulating)时显示.
void SetGameState(bool inLevel, bool simulating, const char* mapName = nullptr);

// 打印 UI 各环节诊断信息(控制台命令 p2ds_ui_status 使用)
void PrintStatus();

// 每帧轮询 DeepSeek 对话请求的异步回复;
// 成功时把回复输出到自绘对话浮层. 由插件 GameFrame 回调调用.
void PollChat();

// 情境系统(p2ds_scene_*): 在服务器帧求值条件并把动作排进命令通道(暂停时整轮跳过).
// 必须在 p2dsagent::DrainConsoleCmds 之前调用, 动作才能在同一帧执行.
void SceneTick(bool simulating);
void SpriteRvProbeTick();

// 识图(<<SEE:>>)结果轮询: 视觉模型描述回来后继续被挂起的工具循环(2026-08-23);
// autoplay 观察循环的自动识图(截图后插件直调视觉模型)也走这里回传(2026-08-24)
void PollVisionStep();

// 网页抓取(<<FETCH:>>)结果轮询: 抓到的网页正文并回同轮工具结果、继续被挂起的工具循环
// (2026-11-14; 定义在匿名命名空间之外, 与 PollVisionStep 同处 p2dsui 作用域)
void PollFetchStep();

// 关卡加载时调用(第七十八轮): 复位世界精灵的坐标/接口/缓存(换图后旧值全部作废).
// 第百五十七轮: 带上地图名 —— 同一张图读档时坐标仍然有效, 不再把它清成"没摆过".
void SpriteOnLevelInit(const char* mapName);

// 第百五十八轮(玩家 m01108): 每次进图(含读档、含从菜单回到同一张图)都让情境的运行时重新计时 ——
// 否则 "when map + warp + maxTriggers=1" 这种 "进图摆一次" 的情境在同一张图上只会触发第一次.
void SceneOnLevelInit();

// 第两百零一轮(玩家 m04534): 回血 / 摔落伤害做成插件变量(实现见 P2dsRules.cpp).
// 换图时规则类会把 player_regenerates_health 重新设成 ON(引擎源码 portal_gamerules.cpp:106-109),
// 所以每次进图都要把"关回血"再压一次; 摔伤那边规则对象是新换的, 也顺手重装钩子.
void RulesOnLevelInit();

} // namespace p2dsui
