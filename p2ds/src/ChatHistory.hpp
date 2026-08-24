#pragma once

// ============================================================================
// ChatHistory -- DeepSeek 对话历史(会话文件 + 内存轮次)
//
// 会话文件(append-only, 规范命名): p2ds_content\conversations\conv_YYYYMMDD_HHMMSS.txt
//   - 一次"上下文" = 一个会话文件; 清空上下文 = 开新会话文件(旧文件保留为存档);
//   - 每个完整问答追加一个 [turn] 块, 已写入的内容永不修改(保证发给 DeepSeek 的
//     前文逐字节不变, 前缀缓存可命中);
//   - 插件加载时读取最新的会话文件, 恢复最近轮次并继续追加.
// 识图模式(2026-08-23): visionMode=true 时读写 conv_vision_YYYYMMDD_HHMMSS.txt——
// 看图模式的对话独立成文件, 与普通文本对话互不混写; 切换模式 = 重载对应模式
// 的最新会话(普通模式只读 conv_*.txt 并排除 conv_vision_*).
//
// 文件格式(v1, 2026-08-21 增 player 行; 旧文件无此行, 解析为空):
//   [turn]
//   time=2026-08-20 18:30:05
//   level=sp_a1_intro1
//   player=player=名字 pos=(x,y,z)   <- 可选行, 玩家名+坐标(多人分号拼接)
//   [user]
//   <用户发言或智能体工具结果, 可多行; 按行写, 解析按行拼回>
//   [assistant]
//   <回复, 可多行; 按行写, 解析拼回>
//
// 元数据 = time(发言时间) + level(主菜单=mainmenu / 游戏中=地图名)
//          + player(玩家名/坐标, 2026-08-21),
// 在提问发生时冻结一次, 此后永不改写(缓存友好).
// 注意: user/assistant 内容里单独一行恰好等于 [turn]/[user]/[assistant]
//       会被误判为标记(格式固有限制, 关卡描述/回复含这种行概率极低).
// ============================================================================

#define P2DS_MAX_TURNS 40   // 内存/发送窗口的轮次上限(超出丢弃最旧, 旧轮次仍在文件里)

namespace p2dshist {

struct Turn {
    char time[32];       // "2026-08-20 18:30:05"
    char level[96];      // "mainmenu" 或地图名(如 "sp_a1_intro1")
    char player[256];    // 玩家名+坐标元数据段(如 "player=Chell pos=(1,2,3)"; 可空)
    char user[16384];    // 用户发言或智能体工具结果(UTF-8, 可多行; 16384 容纳
                         // "[关卡 地图名.txt 的描述]\n" 前缀 + 满 8KB 关卡描述)
    char assistant[2048];// DeepSeek 回复(UTF-8, 可多行)
};

// 初始化: 设置会话目录并加载最新会话的最后若干轮次. 失败返回 false(插件继续可用).
// visionMode = true 时使用独立的识图模式会话文件(conv_vision_*.txt, 2026-08-23).
bool Init(const char* convDir, bool visionMode = false);

// 当前内存中的轮次数(0 = 最旧)
int TurnCount();

// 按时间顺序取轮次
const Turn* GetTurn(int index);

// 开始一轮提问: 冻结元数据与用户发言(发请求前调用).
// metaPlayer = 玩家名+坐标段(可空; 见 BuildMeta). 元数据冻结后保持不变.
bool BeginTurn(const char* metaTime, const char* metaLevel, const char* metaPlayer,
               const char* user);

// 完成一轮: 存入内存并追加进会话文件(收到回复后调用). 无进行中的轮次时返回 false.
bool CompleteTurn(const char* assistant);

// 记录一条"工具结果轮次"(无模型回复; 用于工具轮次上限兜底):
// user = 工具结果(关卡描述等), assistant = 固定 ASCII 标记.
// 保证历史不缺段, 后续请求前缀逐字节稳定(上下文缓存可命中).
bool RecordToolResult(const char* metaTime, const char* metaLevel, const char* metaPlayer,
                      const char* toolResult);

// 取消进行中的轮次(请求失败/无回复时调用)
void CancelPending();

// 清空上下文: 清内存轮次, 下次写入时开新会话文件(旧文件保留为存档)
void Clear();

// 当前会话文件名(仅文件名, 不含目录); 尚未创建时返回 ""
const char* SessionFile();

} // namespace p2dshist
