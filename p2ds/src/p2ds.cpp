// ============================================================================
// p2ds -- Portal 2 + DeepSeek 插件主体
//
// 参考:上级目录 autobhop(最小示例)与 SourceAutoRecord(完整工程).
//
// 使用方式(编译由用户执行, AI 不编译):
//   1. 编译: VS 打开 p2ds.slnx -> Release|Win32 -> 生成 -> bin\p2ds.dll
//      (生成后事件会自动复制 p2ds.dll 到 Portal 2 游戏根目录)
//   2. 部署: 若自动复制未生效, 手动复制 p2ds.dll 到
//      D:\SteamLibrary\steamapps\common\Portal 2 目录
//   3. 加载: 游戏内控制台输入 plugin_load p2ds
//   4. 查看: plugin_print 列出插件与编号
//   5. 卸载: plugin_unload <编号>
//
// 设计要点:
//   - 本 DLL 不链接任何引擎库(lib\ 里的 x64 SDK 库与 32 位游戏不兼容,
//     详见项目总结 5.2 节).
//   - 控制台输出通过运行时动态获取 tier0.dll 导出的 Msg 实现.
//   - 引擎接口在 Load(interfaceFactory, ...) 中获取(后续功能在此扩展).
//
// 注意: 本文件为 UTF-8 编码(带 BOM), 工程同时启用了 /utf-8 编译选项,
//       请勿在注释中使用特殊符号(星号/箭头/全角标点等), 详见项目总结 9.2 节.
// ============================================================================

#include "pch.h"
#include "Exports.hpp"
#include "P2dsUI.hpp"
#include "Console.hpp"
#include "Version.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstring>

// ============================================================================
// 控制台输出 -- 运行时"借用" tier0.dll 的 Msg
//
// 本 DLL 不链接 tier0.lib, 无法使用编译期符号, 只能运行时 GetProcAddress.
// 游戏进程已经加载了 tier0.dll, 这里只是把 Msg 的函数指针取出来.
// ============================================================================
typedef void(__cdecl* ConsoleMsgFn)(const char* pMsg, ...);

// 注意: 非 static, 供其他 .cpp 通过 Console.hpp 调用
void ConsoleMsg(const char* fmt, ...) {
    static ConsoleMsgFn Msg = nullptr;

    // 第一次调用时才获取函数指针(懒初始化)
    if (!Msg) {
        HMODULE hTier0 = GetModuleHandleA("tier0.dll");
        if (hTier0) {
            Msg = reinterpret_cast<ConsoleMsgFn>(GetProcAddress(hTier0, "Msg"));
        }
        if (!Msg) {
            return;  // 理论上游戏进程必有 tier0.dll; 取不到则静默放弃
        }
    }

    // 先格式化为缓冲区, 再以 "%s" 转发, 避免 Msg 二次解析格式串
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    Msg("%s", buf);
}

// 当前地图名(对话元数据用; LevelInit 设置, LevelShutdown 清空).
// 注意: 必须定义在 P2DSPlugin 类之前, 类方法里要直接引用它.
static char g_CurMap[128] = {0};

// ============================================================================
// P2DSPlugin -- 插件主体, 实现全部 21 个回调
//
// 要添加新功能:
//   1. 在 Load() 里做初始化(可在此用 interfaceFactory 获取引擎接口)
//   2. 在 GameFrame() 里写每帧逻辑
//   3. 在 Unload() 里清理
// ============================================================================
class P2DSPlugin : public IServerPluginCallbacks {
public:
    // Load -- 插件被加载时调用一次; 返回 false 引擎会卸载插件
    bool Load(CreateInterfaceFn interfaceFactory,
              CreateInterfaceFn gameServerFactory) override {
        ConsoleMsg("================================\n");
        ConsoleMsg("  P2DS (Portal 2 + DeepSeek) ON\n");
        ConsoleMsg("  Version: " P2DS_VERSION_STR "\n");
        ConsoleMsg("  Developer: " P2DS_DEV_NAME_ASCII "\n");
        ConsoleMsg("================================\n");

        // 初始化游戏内 UI(右下角按钮 + 弹窗)
        if (!p2dsui::Init(interfaceFactory)) {
            ConsoleMsg("P2DS: WARNING: UI init failed (no button/popup)\n");
        }
        // (2026-08-22 简洁控制台: "UI initialized" 已移除, UI init 汇总行在 Init 内打印)

        return true;
    }

    // Unload -- 插件被卸载时调用, 清理 Load() 中分配的资源
    void Unload() override {
        p2dsui::Shutdown();
        ConsoleMsg("P2DS unloaded. Cya :)\n");
    }

    void Pause() override {}
    void UnPause() override {}

    // GetPluginDescription -- plugin_print 里显示的名字
    const char* GetPluginDescription() override {
        return P2DS_DISPLAY_NAME;
    }

    // LevelInit -- 进入新地图时调用
    void LevelInit(char const* pMapName) override {
        ConsoleMsg("P2DS: map started: %s\n", pMapName);
        snprintf(g_CurMap, sizeof(g_CurMap), "%s", pMapName ? pMapName : "");
        p2dsui::SetGameState(true, true, g_CurMap);
    }

    void ServerActivate(void* pEdictList, int edictCount, int clientMax) override {}

    // GameFrame -- 每帧调用; simulating 表示是否正在模拟游戏(暂停时 false)
    void GameFrame(bool simulating) override {
        p2dsui::SetGameState(true, simulating, g_CurMap);
        p2dsui::PollChat();   // 每帧轮询 DeepSeek 回复(与绘制路径双路轮询, 幂等)
    }

    void LevelShutdown() override {
        g_CurMap[0] = 0;
        p2dsui::SetGameState(false, false, nullptr);
    }

    void ClientFullyConnect(void* pEdict) override {}
    void ClientActive(void* pEntity) override {}
    void ClientDisconnect(void* pEntity) override {}
    void ClientPutInServer(void* pEntity, char const* playername) override {}
    void SetCommandClient(int index) override {}
    void ClientSettingsChanged(void* pEdict) override {}

    // 返回 0 = 允许连接, 非 0 = 拒绝
    int ClientConnect(bool* bAllowConnect, void* pEntity,
                      const char* pszName, const char* pszAddress,
                      char* reject, int maxrejectlen) override {
        return 0;
    }

    // 返回 0 = 未处理, 交给其他插件
    int ClientCommand(void* pEntity, const void*& args) override {
        return 0;
    }

    int NetworkIDValidated(const char* pszUserName,
                           const char* pszNetworkID) override {
        return 0;
    }

    void OnQueryCvarValueFinished(int iCookie, void* pPlayerEntity,
                                  int eStatus, const char* pCvarName,
                                  const char* pCvarValue) override {}
    void OnEdictAllocated(void* edict) override {}
    void OnEdictFreed(const void* edict) override {}
};

// ============================================================================
// DLL 导出部分 -- 这一部分不要随意修改
// ============================================================================

// 全局唯一插件实例
static P2DSPlugin g_Plugin;

// 无参工厂函数 -- InterfaceReg 注册时使用
static void* CreatePlugin() {
    return &g_Plugin;
}

// 接口注册链表的头指针(必须定义在全局作用域,
// 且必须位于任何 InterfaceReg 静态实例之前, 保证初始化顺序)
InterfaceReg* InterfaceReg::s_pInterfaceRegs = nullptr;

// 静态注册: 构造函数在 DLL 加载时把插件挂进全局接口链表,
// 引擎通过遍历该链表发现"这个 DLL 提供了 IServerPluginCallbacks".
static InterfaceReg g_PluginReg(CreatePlugin, P2DS_PLUGIN_INTERFACE_VERSION);

// ============================================================================
// CreateInterface -- DLL 唯一导出函数
//
// 调用关系:
//   游戏 plugin_load p2ds
//     -> LoadLibrary("p2ds.dll")
//     -> GetProcAddress(hModule, "CreateInterface")
//     -> CreateInterface("ISERVERPLUGINCALLBACKS002", &ret)   <- 你在这里
//     -> 返回 &g_Plugin 给引擎
//     -> 引擎调用 g_Plugin.Load(...)
//
// 必须 extern "C" 导出(x86 下默认 __cdecl 调用约定), 名字不能带修饰.
// ============================================================================
extern "C" __declspec(dllexport) void* CreateInterface(const char* pName,
                                                       int* pReturnCode) {
    // 路径 1: plugin_load 命令会直接以版本字符串查询
    if (pName && std::strcmp(pName, P2DS_PLUGIN_INTERFACE_VERSION) == 0) {
        if (pReturnCode) *pReturnCode = 0;
        return &g_Plugin;
    }

    // 路径 2: 遍历 InterfaceReg 链表(引擎内部扫描插件时走这条路)
    for (InterfaceReg* cur = InterfaceReg::s_pInterfaceRegs; cur;
         cur = cur->m_pNext) {
        if (pName && std::strcmp(cur->m_pName, pName) == 0) {
            if (pReturnCode) *pReturnCode = 0;
            return cur->m_CreateFn();
        }
    }

    // 不是引擎要找的接口
    if (pReturnCode) *pReturnCode = 1;
    return nullptr;
}

// ============================================================================
// DllMain -- Windows DLL 入口点(在 CreateInterface 之前触发)
// ============================================================================
BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call,
                      LPVOID lpReserved) {
    switch (ul_reason_for_call) {
    case DLL_PROCESS_ATTACH:
        break;  // 可在此做一次性全局初始化
    case DLL_PROCESS_DETACH:
        break;  // 可在此做清理
    case DLL_THREAD_ATTACH:
    case DLL_THREAD_DETACH:
        break;
    }
    return TRUE;
}
