// ============================================================================
// P2dsRules.hpp -- 第两百零一轮(2026-12-04, 玩家 m04534): 把两条游戏规则做成插件变量
//
// 1) 回血: 引擎每 tick 在 CBasePlayer::PostThink 里按
//      GlobalEntity_GetState("player_regenerates_health") != GLOBAL_OFF
//      且 curtime > m_fTimeLastHurt + sv_regeneration_wait_time
//    给玩家 +1 HP(portal2_src\game\server\player.cpp:4546-4560). 地图初始化时把那个全局
//    实体设成 ON(portal_gamerules.cpp:106-109 / paint_sp_gamerules.cpp:98-101 等).
//    这里只读写引擎自己的两个 cvar:
//      sv_regeneration_wait_time(等待秒数, 引擎默认 1.0)
//      sv_regeneration_force_on(FCVAR_CHEAT, 带 change 回调 —— 回调里按值把全局实体设成
//        ON/OFF, singleplay_gamerules.cpp:28-38)
//    不写任何引擎结构, 也不开 sv_cheats(回调是被我们的 SetString 触发的, 命令层的
//    cheat 检查根本不在这条路上).
//
// 2) 摔落伤害: Portal 的规则类把 FlPlayerFallDamage 恒返回 0(portal_gamerules.h:61 /
//    paint_sp_gamerules.h:53), 所以摔不死. 引擎那条路本身是完整的:
//    movehelper_server.cpp:383-388 一拿到 >0 的数就 TakeDamage(DMG_FALL) + 播
//    "Player.FallDamage" + 死了放黑屏. 这里把规则对象虚表里那一槽换成只吐一个 float 的
//    函数, 伤害/音效/死亡全交给引擎. 槽位 62(0xF8/4)与 g_pGameRules 的地址都来自
//    server.dll 里 PlayerFallingDamage 的指令串:
//      8B 0D <g_pGameRules>  8B 73 04  8B 01  8B 90 F8 00 00 00  56 FF D2
//    特征码唯一命中才动手, 扫不到/原函数不是 `return 0.0f`(D9 EE C3) 就一个字节都不改.
//    落地速度不用服务端结构偏移: 客户端每帧记玩家速度与 FL_ONGROUND(PlayerMeta),
//    钩子在服务端落地那一刻读"最近一次离地向下速度".
// ============================================================================
#pragma once

namespace p2dsrules {

// 引擎 ICvar(VEngineCvar007), 由 UI 初始化时交进来; 可空(那时还没法找 cvar).
void SetCvarInterface(void* cvar);

// 回血: enabled=1 回血开(引擎原样), 0 = 关掉(全局实体压成 OFF); waitSeconds = 受伤后
// 多少秒开始回血. 返回 false = server.dll 还没起来 / 找不到那两个 cvar(进图后再调一次).
bool ApplyRegen(bool enabled, float waitSeconds);

// 摔伤: 装上则 true. safeSpeed = 安全落地速度(u/s, 引擎 580), damageScale = 超出部分每
// 1 u/s 造成多少伤害(引擎 100/(1024-580) ≈ 0.2252). 失败会写 FallNote 并一个字节不改.
bool InstallFallDamage(float safeSpeed, float damageScale);
void RemoveFallDamage();
bool FallDamageInstalled();
void SetFallParams(float safeSpeed, float damageScale);

// 每帧(服务器 GameFrame)调用一次: 记下落速度. 摔伤关着时是个空函数.
void Tick();

// 状态行/日志用的最近一次结果(总是可打印的短句).
const char* RegenNote();
const char* FallNote();

// 卸载: 还原虚表槽 + 把 sv_regeneration_wait_time 写回 1.0(全局实体状态留给引擎自己).
void Shutdown();

} // namespace p2dsrules
