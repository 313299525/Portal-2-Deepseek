#pragma once

// ============================================================================
// p2ds 插件接口契约 -- Source 引擎 ServerPlugin 规范
//
// 参考:上级目录 autobhop(src\Exports.hpp, 最小示例)
//      与 SourceAutoRecord(src\Utils\SDK\ServerPlugin.hpp, SDK 权威定义)
//
// 要点:
//   1. 引擎加载 DLL 后, 只通过导出的 CreateInterface("ISERVERPLUGINCALLBACKS002")
//      获取插件实现的 IServerPluginCallbacks 接口.
//   2. IServerPluginCallbacks 的虚函数声明顺序 = 引擎按索引调用的 vtable 槽位
//      (0=Load, 1=Unload ... 20=OnEdictFreed), 顺序必须与引擎 SDK 完全一致;
//      若要扩展, 只能把新函数追加在末尾.
//   3. InterfaceReg 的静态实例在 DLL 加载时通过构造函数把自己挂入全局链表,
//      我们的 CreateInterface 遍历该链表响应引擎的接口查询.
//
// 注意: 本文件为 UTF-8 编码(带 BOM), 工程同时启用了 /utf-8 编译选项,
//       请勿在注释中使用特殊符号(星号/箭头/全角标点等), 详见项目总结 9.2 节.
// ============================================================================

// 引擎侧工厂函数形态(带参数)
typedef void* (*CreateInterfaceFn)(const char* pName, int* pReturnCode);
// 无参实例化函数 -- InterfaceReg 注册项使用的工厂
typedef void* (*InstantiateInterfaceFn)();

// Portal 2 服务端插件回调接口版本字符串
#define P2DS_PLUGIN_INTERFACE_VERSION "ISERVERPLUGINCALLBACKS002"

// ----------------------------------------------------------------------------
// InterfaceReg -- 接口注册节点
// 成员布局与引擎 SDK 一致(工厂 -> 名称 -> 下一节点).
// 每个静态实例代表一次接口注册, 构造函数把自己头插到全局链表.
// ----------------------------------------------------------------------------
class InterfaceReg {
public:
    InstantiateInterfaceFn m_CreateFn;
    const char*            m_pName;
    InterfaceReg*          m_pNext;

    InterfaceReg(InstantiateInterfaceFn fn, const char* pName)
        : m_CreateFn(fn)
        , m_pName(pName)
        , m_pNext(s_pInterfaceRegs) {
        s_pInterfaceRegs = this;
    }

    static InterfaceReg* s_pInterfaceRegs;  // 全局链表头, 在 p2ds.cpp 中定义
};

// ----------------------------------------------------------------------------
// IServerPluginCallbacks -- 引擎与插件之间的全部对话
// 21 个纯虚函数, 索引 0~20, 顺序不可变.
// ----------------------------------------------------------------------------
class IServerPluginCallbacks {
public:
    // -- 核心: 必须认真实现 --
    virtual bool        Load(CreateInterfaceFn interfaceFactory,
                             CreateInterfaceFn gameServerFactory) = 0;      // 0
    virtual void        Unload() = 0;                                        // 1
    virtual void        Pause() = 0;                                         // 2
    virtual void        UnPause() = 0;                                       // 3
    virtual const char* GetPluginDescription() = 0;                          // 4

    // -- 关卡生命周期 --
    virtual void        LevelInit(char const* pMapName) = 0;                 // 5
    virtual void        ServerActivate(void* pEdictList, int edictCount,
                                       int clientMax) = 0;                   // 6
    virtual void        GameFrame(bool simulating) = 0;                      // 7
    virtual void        LevelShutdown() = 0;                                 // 8

    // -- 客户端事件 --
    virtual void        ClientFullyConnect(void* pEdict) = 0;                // 9
    virtual void        ClientActive(void* pEntity) = 0;                     // 10
    virtual void        ClientDisconnect(void* pEntity) = 0;                 // 11
    virtual void        ClientPutInServer(void* pEntity,
                                          char const* playername) = 0;       // 12
    virtual void        SetCommandClient(int index) = 0;                     // 13
    virtual void        ClientSettingsChanged(void* pEdict) = 0;             // 14

    // -- 需要返回值的回调 --
    virtual int         ClientConnect(bool* bAllowConnect, void* pEntity,
                                      const char* pszName,
                                      const char* pszAddress,
                                      char* reject, int maxrejectlen) = 0;   // 15
    virtual int         ClientCommand(void* pEntity,
                                      const void*& args) = 0;                // 16
    virtual int         NetworkIDValidated(const char* pszUserName,
                                           const char* pszNetworkID) = 0;    // 17

    // -- 杂项 --
    virtual void        OnQueryCvarValueFinished(int iCookie,
                                                 void* pPlayerEntity,
                                                 int eStatus,
                                                 const char* pCvarName,
                                                 const char* pCvarValue) = 0; // 18
    virtual void        OnEdictAllocated(void* edict) = 0;                   // 19
    virtual void        OnEdictFreed(const void* edict) = 0;                 // 20
};
