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
// 输出: "player=名字 pos=(x,y,z) ang=(pitch,yaw)" (单人); 坐标与角度保留两位小数(四舍五入);
//   ang=本地玩家视角角(**俯仰角 pitch 在前 / 水平角 yaw 在后**, 单位度;
//   2026-08-24 新增, autoplay 规划 look 用; **顺序符合 Source QAngle 规范
//   x=pitch/y=yaw**, 曾输出 (yaw,pitch) 与规范相反已改回; 引擎 GetViewAngles
//   只给本地玩家, 多人仅本地段带 ang).
// 多人分号拼接两个玩家段; 主菜单/无效实体时输出空串(调用方自行省略该段).
// ============================================================================

namespace p2dmeta {

// 初始化: 传入 IVEngineClient(可空), 自行获取实体列表与虚表函数.
// 返回 false 表示玩家信息不可用(插件继续可用, 元数据退化为只有时间+关卡).
bool Init(void* engineClient);

// 生成玩家元数据段(不含前后空格): "player=xxx pos=(x,y,z)" 或多人分号拼接;
// 不可用时输出空串. out 建议 >= 256.
void BuildMeta(char* out, size_t cap);

// 仅本地玩家的元数据段(2026-08-24+, autoplay 静止观察判定专用):
// BuildMeta 在合作模式会拼上远程玩家的 pos, 队友移动会让观察计时被无限重置
// (自动游玩永远等不到截图而卡死)——观察判定只信本地玩家自己动不动.
// 主菜单/无本地玩家时输出空串. out 建议 >= 256.
void BuildLocalMeta(char* out, size_t cap);

// 仅本地玩家的坐标(2026-08-29+, autoplay 撞墙检测用): 返回 false = 拿不到
// (主菜单/无本地玩家/坐标获取失败). 与 BuildLocalMeta 同源(GetOnePlayer).
bool GetLocalPos(float* x, float* y, float* z);

// 仅本地玩家的视角角(第七十三轮, 世界精灵投影用): pitch 在前 / yaw 在后
// (度, 同 QAngle); 返回 false = 拿不到(主菜单/无本地玩家/引擎 GetViewAngles 没取到).
bool GetLocalAng(float* pitch, float* yaw);

// 一次遍历同时给出本地玩家的位置与视角角(第八十二轮): GetLocalPos / GetLocalAng
// 各自都要走一遍 GetOnePlayer(datamap/RecvTable 递归, 单次约 2~4 ms), 而世界精灵
// 每帧两个都要 -> 每帧两次重遍历, 玩家实测 990 -> 200 fps. 新代码一律调这一个.
// pos = 3 个 float(x,y,z), ang = 2 个 float(pitch, yaw, 度).
// 返回 false = 位置或角度有一项拿不到(主菜单/无本地玩家/GetViewAngles 没取到).
bool GetLocalView(float* pos, float* ang);
// 本地玩家的眼睛离地高度(第九十四轮, 精灵手工投影用): out[0..2] = m_vecViewOffset,
// 站立 (0,0,64) / 蹲下 z 约 40. 不在 datamap 里, 走网络表 RecvProp 读, 偏移首次解析后缓存.
// 返回 false = 拿不到(主菜单/无本地玩家/该 build 网络表里没有这个字段).
bool GetLocalViewOffset(float* out);
// 第百二十一轮: 实体指针(世界精灵的实体遮挡用).
void* GetLocalEntity();
// 第百三十三轮(玩家 m08419/m08453/m08469): 引擎给的本帧速度(客户端实体 m_vecAbsVelocity),
// 单位 u/s, 与 sar_hud_velang 显示的同一个量. 偏移不写死: 在 client.dll 的 dataDesc 表里
// 按名字反查(表项 +0 类型 / +4 名字 / +8 偏移), 首次解析后缓存.
// 返回 false = 这个 build 里没找到 / 没有本地玩家 / 读到的不是数字(调用方退回自己推速度).
bool GetLocalVelocity(float* out);
int   GetPlayerEntities(void** out, int cap);
// 第百零六轮: 这一刻脚有没有碰到地 —— 1 站地, 0 空中, -1 还不知道(读的是 m_fFlags 的
// FL_ONGROUND, 与 FL_DUCKING 同一个 int). 空中按蹲不下沉就靠它, 精灵的蹲下曲线也用它闸住.
int GetLocalOnGround();
// 第百九十七轮(玩家 m03591): 本地玩家手上有没有东西 —— 读游戏自己的 m_bIsHoldingSomething
// (服务端每帧更新并同步到客户端, 是引擎给的真值, 不是我们猜的).
// 返回 false = 拿不到(主菜单/无本地玩家/这个 build 的网络表里没有该字段), *out 不动.
bool IsHoldingSomething(bool* out);
// 第百零三轮: 上面那个高度是从哪条路来的 —— 0 未知 1 m_vecViewOffset(精确)
// 2 蹲下状态模型(m_bDucked/m_bDucking 推 400/200 ms 曲线) 3 FL_DUCKING 兜底(蹲到底才跳).
int GetEyeHeightSource();
// 第百零八轮: 引擎真实的缩放状态(+zoom 是切换语义, 猜按键必错).
// iFov = 网络字段 m_iFOV(0 = 没缩放, 45 = 缩放中), iFovStart = 过渡起点, fovRate = 过渡秒数
// (m_Local.m_flFOVRate, 读不到时写 0 = 由调用方用默认值). 返回 false = 读不到.
bool GetLocalFovState(int* iFov, int* iFovStart, float* fovRate);

// 第百一十一轮: 按关键词把本地玩家 datamap(pred 优先)里字段的**绝对偏移**打到控制台,
// 用来确认 m_iFOV / m_bDucking 这类字段在这个 build 里到底叫什么、在哪.
bool DumpPlayerFields(const char* needle);

// 第百零一轮: 坐标快速路径是否就绪 —— m_vecAbsOrigin 的实体偏移缓存好之后,
// GetLocalPos / GetLocalView 每拍只剩几个 float 的读, 可以每帧采样(精灵的相机位置用).
// 返回 false 说明每拍仍要整表递归(2~4 ms), 调用方应把采样频率压回 30 Hz 以下.
bool OriginFastPathReady();


// 扫描客户端实体表, 统计类名(诊断用: 确认 ent_create 的实体到底建出来没有).
// needle 非空时只统计类名含该子串的; out 写入形如 "C_EnvSprite x1, C_World x1".
// 返回不同类名个数, -1 = 实体表接口不可用.
int ScanEntityClasses(const char* needle, char* out, size_t cap);

// 第百七十八轮(玩家 m04421): 实体数据导出 —— 一条命令看清"这个实体到底是什么".
// 全部只读: IClientEntityList + 实体的网络表(RecvTable), 字段按名字递归找绝对偏移;
// 这个 build 里没有的字段打印 n/a, 读崩了有 SEH 兜底, 不会带走游戏.
// spec 规则(DumpEntity / ResolveEntityIndex 共用):
//   "" / nullptr        本地玩家
//   "123"               实体下标(0..2047)
//   "near" / "near:600" 离本地玩家最近的实体(可给半径, 单位 u)
//   "floor_button"      客户端类名子串(不区分大小写, 取第一个匹配)
// allFields = true 时遍历整棵网络表(最多 300 行).
int   DumpEntity(const char* spec, bool allFields);
int   ResolveEntityIndex(const char* spec);
void* GetEntityByIndex(int index);
bool  ReadEntityOrigin(void* ent, float* out3);   // m_vecOrigin, 世界坐标
bool  ReadEntityAngles(void* ent, float* out3);   // m_angRotation(pitch yaw roll), 不是视线角
void  GetEntityClassName(void* ent, char* out, size_t cap);
// 第百八十轮: 只读探针 —— 量 RecvProp 结构在这个 build 里的真实步长与字段位置(不改任何东西).
void  EntDumpRecvLayout(const char* spec);
bool  EntOverlayProbe(const char* spec);                              // 第百八十三轮: 只读核对引擎虚表槽位
bool  EntOverlayClear(const char* spec, const char* slotText);        // 清掉该盖层的绑定指针, 之后 ent_remove 不崩
// 第百八十四轮(玩家 m05152): 盖层访问器的自动修补 —— 钩住实体的 IClientNetworkable::Release
// (删实体唯一出口 engine/cl_ents_parse.cpp:117 -> :133 pNet->Release()), 销毁前自己清绑定指针,
// 谁直接 ent_remove 也不会崩. 默认开; 关掉后回到「先手工 p2ds_ent overlay clear <spec> 111」.
bool  OverlayGuardTick();                                             // 每帧调, 内部每帧只扫 128 个实体槽(整轮 16 帧), 不睡
void  OverlayGuardOnLevelInit();                                      // 进图把切片游标拨回 0: 新 accessor 最坏 16 帧内挂上钩
void  OverlayGuardSetEnabled(bool on);
bool  OverlayGuardEnabled();
int   OverlayGuardCount();                                            // 装上钩子的次数(诊断)
int   OverlayGuardClears();                                           // 累计清掉的绑定数(诊断)
void  OverlayGuardShutdown();                                          // 退出前还原还活着的实例

// 关闭: 清空函数指针(插件卸载时调用)
void Shutdown();

} // namespace p2dmeta
