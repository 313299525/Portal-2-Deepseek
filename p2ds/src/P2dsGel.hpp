// ============================================================================
// P2dsGel.hpp -- 第百八十六轮(2026-12-02): 放宽"这张图能不能喷凝胶"的开关
//
// 引擎只在地图实体串里出现 "paintinmap 1" 时才允许凝胶系统工作(源码
// portal2_src\engine\cmodel.cpp:296-313). 这个模块把那条判定强制成 1, 于是任何地图都能
// 被喷涂; 凝胶从哪来(刷涂料/刷地板)不归这里管, 由玩家自己解决.
//
// 注意: 改的是 engine.dll 里的机器码, 与游戏版本强绑定. 换 build 后特征码扫不到就只打日志,
// 一个字节都不动. 开关不持久化(每次启动都是关), 打开后**下一次进图**才生效.
// ============================================================================
#pragma once

namespace p2dsgel {

// 0 = 关(逐字节还原, 默认) / 1 = 每张图都当成声明了 paintinmap.
void Configure(int mode);

int Mode();

bool Enabled();

// 两条机器码补丁都打上了则 true.
bool Installed();

// 幂等: 未启用返回 false; 已装返回 true; 否则尝试安装(失败自动回滚并记日志).
bool InstallIfNeeded();

// 每进一张图调用一次: 只读引擎那个 bool 打一行日志(不改任何东西).
void OnLevelInit(const char* mapName);

// 第两百二十轮之八(玩家 m09168「那还是做一下防崩溃设计 或者拦截等」): 读档守门用的临时挂起.
// 不改玩家意图(Mode/Enabled 不变), 只把已经打进引擎的补丁逐字节还原, 让这一次 map 加载
// 按"这张图没声明 paintinmap"注册 —— 读旧档时就不会走颜料复原那条会申请 2 GiB 的路径.
void SuspendForLoad(const char* why);
void ResumeAfterLoad(const char* why);
bool Suspended();
// 每帧一次: 挂起之后迟迟没有进图(读档失败/取消)就自己恢复, 不让颜料悄悄停着.
void TickLoadGuard();

// 引擎那个 bool 的当前值(0/1); 还没定位到地址时返回 -1.
int EngineFlag();

// 还原全部改动(卸载时调用; 多次调用安全).
void Shutdown();

} // namespace p2dsgel
