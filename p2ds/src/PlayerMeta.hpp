#pragma once

// ============================================================================
// PlayerMeta -- 对话元数据里的玩家信息: 玩家名 + 坐标(单人/多人)
//
// 数据来源(全部 SAR Portal 2 9568 实测, 禁止猜索引):
//   - IVEngineClient (VEngineClient015 / engine.dll):
//       GetLocalPlayer = 虚表 12 (返回本地玩家 entindex)
//       GetPlayerInfo   = 虚表 8  (填 player_info_t: xuid 后跟 name[32])
//       GetMaxClients   = 虚表 20 (玩家槽位数, 1=单人, 2=多人合作)
//   - IClientEntityList (VClientEntityList003 / client.dll):
//       GetClientEntity = 虚表 3  (entindex -> 客户端实体)
//   - 客户端实体 datamap(坐标): 实体主虚表 C_GetDataDescMap=15 / GetPredDescMap=17
//     (Win) 返回 datamap_t, 递归 baseMap 找 FIELD_VECTOR 的 "m_vecAbsOrigin";
//     结构布局取自 P2:MM SDK 头(datamap.h, 布局与活体一致)
//
// 输出: "player=名字 pos=(x,y,z)" (单人); 多人分号拼接两个玩家段.
// 主菜单/无效实体时输出空串(调用方自行省略该段).
// ============================================================================

namespace p2dmeta {

// 初始化: 传入 IVEngineClient(可空), 自行获取实体列表与虚表函数.
// 返回 false 表示玩家信息不可用(插件继续可用, 元数据退化为只有时间+关卡).
bool Init(void* engineClient);

// 生成玩家元数据段(不含前后空格): "player=xxx pos=(x,y,z)" 或多人分号拼接;
// 不可用时输出空串. out 建议 >= 256.
void BuildMeta(char* out, size_t cap);

// 关闭: 清空函数指针(插件卸载时调用)
void Shutdown();

} // namespace p2dmeta
