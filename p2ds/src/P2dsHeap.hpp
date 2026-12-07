// ============================================================================
// P2dsHeap.hpp -- 第百九十四轮(2026-12-03): 堆体检(给 0xc0000374 找写者)
//
// 堆破坏不会在越界写的那一刻报出来, 它在下一次堆操作校验块头时才炸, 而且炸在谁手里
// 纯看谁先动了那个堆(2026-12-03 21:21 那次炸在 sar.dll 里, 栈上看不到我们的写者).
// 这个模块在几个"阶段边界"主动校验进程堆, 第一次失败就把当时阶段记进黑匣子面包屑 ——
// 于是"写者落在哪两个阶段之间"变成可读的事实, 而不是猜.
//
// 开关: p2ds_heapcheck(**默认 1**, 不落盘; 玩家 m05219「不知道哪一次会崩溃, 先开着, 解决完再关」).
// 关着(p2ds_heapcheck 0)的时候这些调用几乎不花钱.
// ============================================================================
#pragma once

namespace p2dsheap {

// 0 = 关 / 1 = 开(默认 1). 由 p2ds_heapcheck 的变更回调调用.
void SetEnabled(bool on);

bool Enabled();

// 阶段边界体检: 整个进程堆 HeapValidate, 默认 2 秒最多一次(开销可见, 所以限频).
// 返回 false = 堆已经坏了(只报一次, 之后不再翻堆, 免得掩盖真现场).
bool CheckStage(const char* stage);

// 稀有事件用这个: 额外那次校验不受 2 秒限频约束 —— 换关那一秒里 LevelShutdown /
// LevelInit / 几条 overlay accessor 释放都要各结一次账, 限频会把中间几站全吃掉,
// 只剩一条 last good stage, 等于没夹住.
bool CheckStageNow(const char* stage);

// 第两百零三轮之二(玩家 m05449): 堆坏了要有一个"玩家看得见、找得到"的结论.
// 取走一条待显示的中文提示(取走即清空); 返回 false = 没有. 由绘制帧轮询后塞进聊天卡片.
bool TakeAlert(char* out, int cap);

// 自检(p2ds_heapcheck 2): 写一份"这是自检"的 heap_test.txt 并排队一条示例提示,
// 让玩家在没有真损坏的时候也能看到提示长什么样、文件在哪.
void SelfTest();

// 释放前的定点体检: 只查这一块(便宜). block 为空时直接返回 true.
bool CheckBlock(void* block, const char* what);

} // namespace p2dsheap
