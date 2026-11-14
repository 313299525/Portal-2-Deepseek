#include "pch.h"
#include "PlayerMeta.hpp"
#include "Console.hpp"

#include <cstdio>
#include <cstring>

// ============================================================================
// PlayerMeta 实现 -- 见 PlayerMeta.hpp 说明.
// 全部接口索引与结构布局取自 SAR Portal 2 9568 实测 + P2:MM SDK 头(布局可信).
// ============================================================================

namespace p2dmeta {
namespace {

// ---- 结构布局(P2:MM SDK 头, x86) ----

// datamap.h 布局
struct typedescription_min_t {
    int          fieldType;        // fieldtype_t
    const char*  fieldName;
    int          fieldOffset;
    unsigned short fieldSize;
    short        flags;
    const char*  externalName;
    void*        pSaveRestoreOps;
    void*        inputFunc;
    void*        td;               // datamap_t* (FIELD_EMBEDDED 嵌套)
    // 后面字段用不到
};

struct datamap_min_t {
    typedescription_min_t* dataDesc;
    int                    dataNumFields;
    const char*            dataClassName;
    datamap_min_t*         baseMap;
};

// 字段类型(fieldtype_t, P2:MM datamap.h; Portal 2 为 Source 2013 带 QUATERNION 版本)
enum {
    kFieldVoid = 0,
    kFieldFloat,          // 1
    kFieldString,         // 2
    kFieldVector,         // 3
    kFieldQuaternion,     // 4
    kFieldInteger,        // 5
    kFieldBoolean,        // 6
    kFieldShort,          // 7
    kFieldCharacter,      // 8
    kFieldColor32,        // 9
    kFieldEmbedded,       // 10
    kFieldCustom,         // 11
    kFieldClassptr,       // 12
    kFieldEHandle,        // 13
    kFieldEdict,          // 14
    kFieldPositionVector, // 15   // 世界坐标(跨关卡修正)——m_vecAbsOrigin 就是这个类型!
};

// ---- 网络表(RecvTable)布局, P2:MM dt_recv.h / client_class.h(x86) ----
// 第二条坐标路径: datamap 虚表索引(15/17)可能版本漂移, 网络表字段 m_vecOrigin[0]
// 是 CBasePlayer 的标准网络字段(任何地图都有), 布局取自官方头文件.
struct RecvPropMin {
    char*  m_pVarName;           // 0
    int    m_RecvType;           // 4   (SendPropType)
    int    m_Flags;              // 8
    int    m_StringBufferSize;   // 12
    bool   m_bInsideArray;       // 16
    // padding 17..19
    const void* m_pExtraData;    // 20
    void*  m_pArrayProp;         // 24
    void*  m_ArrayLengthProxy;   // 28
    void*  m_ProxyFn;            // 32
    void*  m_DataTableProxyFn;   // 36
    void*  m_pDataTable;         // 40
    int    m_Offset;             // 44
};

struct RecvTableMin {
    RecvPropMin* m_pProps;       // 0
    int          m_nProps;       // 4
    void*        m_pDecoder;     // 8
    char*        m_pNetTableName;// 12
};

struct ClientClassMin {
    char*  m_pNetworkName;       // 0
    void*  m_pCreateFn;          // 4
    void*  m_pCreateEventFn;     // 8
    RecvTableMin* m_pRecvTable;  // 12
    ClientClassMin* m_pNext;     // 16
    int    m_ClassID;            // 20
};

// SendPropType 取值(dt_common.h)
enum { kDPT_Int = 0, kDPT_Float, kDPT_Vector, kDPT_VectorXY, kDPT_String,
       kDPT_Array, kDPT_DataTable, kDPT_Quaternion, kDPT_Int64 };

// ---- 虚表函数指针 ----

// IVEngineClient (VEngineClient015)
typedef bool (__thiscall* FnGetPlayerInfo)(void*, int, void*);   // 索引 8
typedef int  (__thiscall* FnGetMaxClients)(void*);               // 索引 20
typedef int  (__thiscall* FnGetLocalPlayer)(void*);              // 索引 12
// GetViewAngles(虚表 18, SAR 9568, Win/Linux 均 18): 出参 QAngle(3 float), 2026-08-24 新增
typedef int  (__thiscall* FnGetViewAngles)(void*, float*);

// IClientEntityList (VClientEntityList003)
typedef void* (__thiscall* FnGetClientEntity)(void*, int);       // 索引 3

// 客户端实体主虚表 datamap 获取(SAR 9568: C_GetDataDescMap=15, GetPredDescMap=17, Win)
typedef void* (__thiscall* FnGetDataDescMap)(void*);

void* g_EngineClient  = nullptr;
void* g_EntityList    = nullptr;
FnGetPlayerInfo    GetPlayerInfoFn    = nullptr;
FnGetMaxClients    GetMaxClientsFn    = nullptr;
FnGetLocalPlayer   GetLocalPlayerFn   = nullptr;
FnGetViewAngles    GetViewAnglesFn    = nullptr;   // 视角角(2026-08-24)
FnGetClientEntity  GetClientEntityFn  = nullptr;
FnGetDataDescMap   GetDataDescMapFn   = nullptr;
FnGetDataDescMap   GetPredDescMapFn   = nullptr;

// 虚表槽位读取
void* VMT(void* obj, int idx) {
    if (!obj) return nullptr;
    void** vt = *reinterpret_cast<void***>(obj);
    if (!vt) return nullptr;
    return vt[idx];
}

// ---- 指针安全校验(2026-08-21 崩溃修复) ----
// datamap/RecvTable 虚表索引可能在用户游戏版本漂移, 槽位里拿到的"函数"可能
// 根本不是函数、返回的"结构"可能根本不是结构——调用/解引用前必须校验内存属性:
//   函数指针 -> VirtualQuery 确认落在可执行内存;
//   数据指针 -> VirtualQuery 确认落在可读(非 NOACCESS/GUARD)内存.
// 校验失败一律放弃该路径(坐标取不到也不崩溃), 并打日志.
bool IsExecutablePtr(const void* p) {
    if (!p) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(p, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    return (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                           PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

bool IsReadablePtr(const void* p) {
    if (!p) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(p, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    return true;
}

// 跨模块获取接口(与 P2dsUI 同款: CreateInterface + 版本串)
void* GetInterface(const char* module, const char* version) {
    HMODULE h = GetModuleHandleA(module);
    if (!h) return nullptr;
    auto create = reinterpret_cast<void*(__cdecl*)(const char*, int*)>(
        GetProcAddress(h, "CreateInterface"));
    if (!create) return nullptr;
    int ret = 0;
    void* iface = create(version, &ret);
    return (ret == 0) ? iface : nullptr;
}

// 在 datamap(含 baseMap 递归 + FIELD_EMBEDDED 嵌套)中找 FIELD_VECTOR 字段,
// 读实体偏移处的 float[3]. 所有指针先过可读校验(虚表索引漂移防崩溃).
bool FindVectorField(datamap_min_t* dm, const char* name, void* ent, float* out, int depth) {
    if (!dm || depth > 8) return false;
    if (!IsReadablePtr(dm)) return false;
    if (dm->dataNumFields <= 0 || dm->dataNumFields > 512) return false;
    if (!IsReadablePtr(dm->dataDesc)) return false;
    for (int i = 0; i < dm->dataNumFields; ++i) {
        typedescription_min_t* f = &dm->dataDesc[i];
        if (!IsReadablePtr(f)) return false;
        if (!f->fieldName || !IsReadablePtr(f->fieldName)) continue;
        if ((f->fieldType == kFieldVector || f->fieldType == kFieldPositionVector) &&
            strcmp(f->fieldName, name) == 0) {
            const float* v = reinterpret_cast<const float*>(
                reinterpret_cast<char*>(ent) + f->fieldOffset);
            if (!IsReadablePtr(v)) return false;
            out[0] = v[0];
            out[1] = v[1];
            out[2] = v[2];
            return true;
        }
        if (f->fieldType == kFieldEmbedded && f->td) {
            void* sub = reinterpret_cast<char*>(ent) + f->fieldOffset;
            if (FindVectorField(reinterpret_cast<datamap_min_t*>(f->td), name, sub, out,
                                depth + 1)) {
                return true;
            }
        }
    }
    return FindVectorField(dm->baseMap, name, ent, out, depth + 1);
}

// 诊断: 列出 datamap 全部字段名与类型(定位布局/指针问题; 只打前 40 个)
void DumpVectorFields(datamap_min_t* dm, int depth) {
    if (!dm || depth > 4) return;
    if (!IsReadablePtr(dm)) {
        ConsoleMsg("P2DS:   dm@%p NOT readable, stop\n", dm);
        return;
    }
    ConsoleMsg("P2DS:   dm@%p depth=%d className=%s fields=%d baseMap=%p\n",
               dm, depth,
               (dm->dataClassName && IsReadablePtr(dm->dataClassName))
                   ? dm->dataClassName : "(null)",
               dm->dataNumFields, dm->baseMap);
    if (dm->dataNumFields <= 0 || dm->dataNumFields > 512) return;   // 异常防护
    if (!IsReadablePtr(dm->dataDesc)) {
        ConsoleMsg("P2DS:   dataDesc NOT readable, stop\n");
        return;
    }
    int shown = 0;
    for (int i = 0; i < dm->dataNumFields && shown < 40; ++i) {
        typedescription_min_t* f = &dm->dataDesc[i];
        if (!IsReadablePtr(f)) break;
        if (!f->fieldName || !IsReadablePtr(f->fieldName)) continue;
        ++shown;
        ConsoleMsg("P2DS:     [%d] type=%d off=%d name=%s\n",
                   i, f->fieldType, f->fieldOffset, f->fieldName);
        if (f->fieldType == kFieldEmbedded && f->td) {
            DumpVectorFields(reinterpret_cast<datamap_min_t*>(f->td), depth + 1);
        }
    }
    DumpVectorFields(dm->baseMap, depth + 1);
}

// 诊断: 列出 RecvTable 全部 prop 名与类型(定位网络表字段真实名字; 前 40 个)
void DumpRecvTable(void* tablePtr, int depth) {
    if (!tablePtr || depth > 4) return;
    if (!IsReadablePtr(tablePtr)) {
        ConsoleMsg("P2DS:   rt@%p NOT readable, stop\n", tablePtr);
        return;
    }
    RecvTableMin* t = reinterpret_cast<RecvTableMin*>(tablePtr);
    ConsoleMsg("P2DS:   rt@%p depth=%d name=%s props=%d\n",
               t, depth,
               (t->m_pNetTableName && IsReadablePtr(t->m_pNetTableName))
                   ? t->m_pNetTableName : "(null)",
               t->m_nProps);
    if (t->m_nProps <= 0 || t->m_nProps > 4096) return;
    if (!IsReadablePtr(t->m_pProps)) {
        ConsoleMsg("P2DS:   props NOT readable, stop\n");
        return;
    }
    int shown = 0;
    for (int i = 0; i < t->m_nProps && shown < 40; ++i) {
        RecvPropMin* p = &t->m_pProps[i];
        if (!IsReadablePtr(p)) break;
        if (!p->m_pVarName || !IsReadablePtr(p->m_pVarName)) continue;
        ++shown;
        ConsoleMsg("P2DS:     [%d] type=%d off=%d name=%s\n",
                   i, p->m_RecvType, p->m_Offset, p->m_pVarName);
        if (p->m_RecvType == kDPT_DataTable && p->m_pDataTable) {
            DumpRecvTable(p->m_pDataTable, depth + 1);
        }
    }
}

// 网络表路径: 递归 RecvTable 找玩家 origin 字段, 读实体偏移处 float[3].
// Portal 2 实测(2026-08-21 诊断日志): 字段名为 "m_vecOrigin"(不带 [0] 后缀),
// 类型 DPT_VectorXY(3)——网络只同步 XY, Z 由本地物理维护在实体内存里
// (实体偏移处 3 个 float 都有效, 第 3 个是本地算的 Z). 匹配时名字与类型
// 都做双兼容(带不带 [0]、Vector/VectorXY), 防不同版本差异.
// GetClientClass 取法: SAR 实测客户端实体多重继承, 第二张子对象虚表的第 3 槽
// (即 ((void***)ent)[2][2], 与 SAR Entity.cpp 的 GetClientClass 一致).
bool FindVecOriginRecv(void* tablePtr, size_t off, void* ent, float* out, int depth) {
    if (!tablePtr || depth > 6) return false;
    if (!IsReadablePtr(tablePtr)) return false;
    RecvTableMin* t = reinterpret_cast<RecvTableMin*>(tablePtr);
    if (t->m_nProps <= 0 || t->m_nProps > 4096) return false;   // 防护
    if (!IsReadablePtr(t->m_pProps)) return false;
    for (int i = 0; i < t->m_nProps; ++i) {
        RecvPropMin* p = &t->m_pProps[i];
        if (!IsReadablePtr(p)) return false;
        if (!p->m_pVarName || !IsReadablePtr(p->m_pVarName)) continue;
        bool isName = (strcmp(p->m_pVarName, "m_vecOrigin") == 0 ||
                       strcmp(p->m_pVarName, "m_vecOrigin[0]") == 0);
        bool isType = (p->m_RecvType == kDPT_Vector || p->m_RecvType == kDPT_VectorXY);
        if (isName && isType) {
            const float* v = reinterpret_cast<const float*>(
                reinterpret_cast<char*>(ent) + off + p->m_Offset);
            if (!IsReadablePtr(v)) return false;
            out[0] = v[0];
            out[1] = v[1];
            out[2] = v[2];
            return true;
        }
        if (p->m_RecvType == kDPT_DataTable && p->m_pDataTable) {
            if (FindVecOriginRecv(p->m_pDataTable, off + p->m_Offset, ent, out, depth + 1)) {
                return true;
            }
        }
    }
    return false;
}

bool GetOriginViaRecvTable(void* ent, float* out, bool verbose) {
    if (!IsReadablePtr(ent)) {
        if (verbose) ConsoleMsg("P2DS:   recv path: entity NOT readable\n");
        return false;
    }
    void*** vtbl = reinterpret_cast<void***>(ent);
    void** vnet = vtbl[2];                          // 第二张子对象虚表(IClientNetworkable)
    if (!IsReadablePtr(vnet) || !vnet[2] || !IsExecutablePtr(vnet[2])) {
        if (verbose) ConsoleMsg("P2DS:   recv path: no valid IClientNetworkable GetClientClass\n");
        return false;
    }
    auto getClientClass = reinterpret_cast<void*(__thiscall*)(void*)>(vnet[2]);
    void* cc = getClientClass(ent);
    if (verbose) ConsoleMsg("P2DS:   recv path: clientclass=%p\n", cc);
    if (!cc || !IsReadablePtr(cc)) return false;
    ClientClassMin* ccm = reinterpret_cast<ClientClassMin*>(cc);
    if (verbose) ConsoleMsg("P2DS:   recv path: networkname=%s\n",
                            (ccm->m_pNetworkName && IsReadablePtr(ccm->m_pNetworkName))
                                ? ccm->m_pNetworkName : "(null)");
    RecvTableMin* rt = ccm->m_pRecvTable;
    if (verbose) ConsoleMsg("P2DS:   recv path: recvtable=%p\n", rt);
    if (!rt || !IsReadablePtr(rt)) return false;
    bool found = FindVecOriginRecv(rt, 0, ent, out, 0);
    if (!found && verbose) {
        ConsoleMsg("P2DS:   recv path: m_vecOrigin[0] not found; dumping recv table:\n");
        DumpRecvTable(rt, 0);
    }
    return found;
}

// 取单个玩家(entindex)的名字与坐标; 名字非空才算有效玩家.
// 注意: GetPlayerInfo 写入完整 player_info_t(约 140 字节), 缓冲必须够大(防越界).
bool GetOnePlayer(int entnum, char* nameOut, size_t nameCap, float* pos, bool* hasPos,
                  float* angOut, bool* hasAng, bool verbose) {
    char infoBuf[256];
    memset(infoBuf, 0, sizeof(infoBuf));
    *hasPos = false;
    *hasAng = false;
    nameOut[0] = 0;
    if (!GetPlayerInfoFn || !GetPlayerInfoFn(g_EngineClient, entnum, infoBuf)) {
        if (verbose) ConsoleMsg("P2DS: GetPlayerInfo(%d) failed\n", entnum);
        return false;
    }
    snprintf(nameOut, nameCap, "%s", infoBuf + 8);   // player_info_t: xuid(8) 后跟 name
    if (!nameOut[0]) {
        if (verbose) ConsoleMsg("P2DS: player %d has empty name\n", entnum);
        return false;
    }
    if (verbose) ConsoleMsg("P2DS: player %d name=%s\n", entnum, nameOut);

    if (GetClientEntityFn && g_EntityList) {
        void* ent = GetClientEntityFn(g_EntityList, entnum);
        if (verbose) ConsoleMsg("P2DS: player %d entity=%p\n", entnum, ent);
        if (ent && IsReadablePtr(ent)) {
            float v[3];
            bool found = false;
            // datamap 函数指针调用前校验落在可执行内存(虚表索引漂移会拿到
            // 数据/垃圾指针, 直接调用即崩溃——2026-08-21 崩溃根因)
            if (GetDataDescMapFn && IsExecutablePtr(GetDataDescMapFn)) {
                void* dm = GetDataDescMapFn(ent);
                if (verbose) ConsoleMsg("P2DS:   dataDescMap=%p\n", dm);
                found = FindVectorField(reinterpret_cast<datamap_min_t*>(dm),
                                        "m_vecAbsOrigin", ent, v, 0);
            } else if (verbose) {
                ConsoleMsg("P2DS:   dataDescMap fn invalid, skipped\n");
            }
            if (!found && GetPredDescMapFn && IsExecutablePtr(GetPredDescMapFn)) {
                void* dm = GetPredDescMapFn(ent);
                if (verbose) ConsoleMsg("P2DS:   predDescMap=%p\n", dm);
                found = FindVectorField(reinterpret_cast<datamap_min_t*>(dm),
                                        "m_vecAbsOrigin", ent, v, 0);
            } else if (!found && verbose) {
                ConsoleMsg("P2DS:   predDescMap fn invalid, skipped\n");
            }
            // 第二条路径: 网络表 m_vecOrigin[0](datamap 失败时的独立兜底)
            if (!found) {
                found = GetOriginViaRecvTable(ent, v, verbose);
            }
            if (found) {
                pos[0] = v[0];
                pos[1] = v[1];
                pos[2] = v[2];
                *hasPos = true;
                if (verbose) ConsoleMsg("P2DS:   origin=%.2f,%.2f,%.2f\n", v[0], v[1], v[2]);
            } else if (verbose) {
                ConsoleMsg("P2DS:   m_vecAbsOrigin NOT found; dumping vector fields:\n");
                if (GetDataDescMapFn && IsExecutablePtr(GetDataDescMapFn)) {
                    void* dm = GetDataDescMapFn(ent);
                    DumpVectorFields(reinterpret_cast<datamap_min_t*>(dm), 0);
                }
            }
        } else if (verbose) {
            ConsoleMsg("P2DS: player %d entity invalid, skipped\n", entnum);
        }
    }

    // 视角角(2026-08-24, autoplay 规划 <<A:look>> 用): 引擎 GetViewAngles
    // (虚表 18, SAR 9568, Win/Linux 均 18) 只返回本地玩家视角, QAngle 布局为
    // (pitch, yaw, roll) —— 输出 ang=(pitch,yaw) **符合 Source 引擎 QAngle
    // 规范(x=pitch 俯仰, y=yaw 水平)**. 曾输出 (yaw,pitch) 与规范相反, 已按
    // 用户要求改回规范顺序(2026-08-24). 仅当前玩家 == 本地玩家
    // (GetLocalPlayer 索引 12, 此前已取未用) 时才附加; 数值做 NaN/范围校验
    // 防垃圾值. 多人模式下远程玩家段不带 ang(引擎无此通道; 未来必要时走
    // RecvTable m_angEyeAngles 扩展, 与坐标同款网络表路径).
    if (GetLocalPlayerFn && GetViewAnglesFn && IsExecutablePtr(GetViewAnglesFn)) {
        int localIdx = GetLocalPlayerFn(g_EngineClient);
        if (localIdx == entnum) {
            float va[3] = {0, 0, 0};
            int ok = GetViewAnglesFn(g_EngineClient, va);
            // QAngle: va[0]=pitch, va[1]=yaw, va[2]=roll(引擎规范)
            if (ok && va[0] == va[0] && va[1] == va[1] &&
                va[0] > -180.0f && va[0] < 180.0f &&
                va[1] > -360.0f && va[1] < 360.0f) {
                angOut[0] = va[0];   // pitch(俯仰角, **正=下俯/低头, 负=上仰/抬头**, 0=水平)
                                     // —— Source QAngle 规范 x 位(2026-08-29 修正注释:
                                     // 曾误写"正=上仰", 与引擎相反, 提示词同步修过)
                angOut[1] = va[1];   // yaw(水平角, **正=左转/顺时针, 负=右转/逆时针**;
                                     // yaw=0 面向 x 增加, 90 面向 y 增加, 180 面向 x 减少,
                                     // -90 面向 y 减少——2026-08-29 用户实测) —— 规范 y 位
                *hasAng = true;
                if (verbose) {
                    ConsoleMsg("P2DS:   view pitch=%.2f yaw=%.2f\n", angOut[0], angOut[1]);
                }
            } else if (verbose) {
                ConsoleMsg("P2DS:   view angles invalid (ok=%d)\n", ok);
            }
        }
    }
    return true;
}

} // namespace

bool Init(void* engineClient) {
    g_EngineClient = engineClient;
    if (g_EngineClient) {
        GetPlayerInfoFn  = reinterpret_cast<FnGetPlayerInfo>(VMT(g_EngineClient, 8));
        GetMaxClientsFn  = reinterpret_cast<FnGetMaxClients>(VMT(g_EngineClient, 20));
        GetLocalPlayerFn = reinterpret_cast<FnGetLocalPlayer>(VMT(g_EngineClient, 12));
        // 视角角(2026-08-24): SAR 9568 GetViewAngles=18(Win/Linux 均 18);
        // 槽位先过可执行校验再存, 防版本漂移拿到垃圾指针(与 datamap 同款纪律)
        void* f18 = VMT(g_EngineClient, 18);
        if (IsExecutablePtr(f18)) {
            GetViewAnglesFn = reinterpret_cast<FnGetViewAngles>(f18);
        }
    }
    g_EntityList = GetInterface("client.dll", "VClientEntityList003");
    if (g_EntityList) {
        GetClientEntityFn = reinterpret_cast<FnGetClientEntity>(VMT(g_EntityList, 3));
    }
    // 实体主虚表 datamap 函数: 从任意一个玩家实体上取虚表槽位, 但实体只在
    // 关卡内存在; 延迟到 BuildMeta 每次取(若已取到则跳过)
    GetDataDescMapFn = nullptr;
    GetPredDescMapFn = nullptr;

    // (2026-08-22 简洁控制台: 初始化状态打印已移除; 需要时看 p2ds_ui_status 的
    //  player meta 相关输出或 BuildMeta 诊断)
    return GetPlayerInfoFn != nullptr;
}

void BuildMeta(char* out, size_t cap) {
    out[0] = 0;
    if (!g_EngineClient || !GetPlayerInfoFn || !GetMaxClientsFn) return;

    // 诊断节流: 只打印前 2 次(加载初期定位坐标问题用)——2026-08-29 起不再
    // 每 10 次刷屏(autoplay 每轮多次 BuildMeta, % 10 节流在长时间游玩时仍每
    // ~2 秒打一批, 控制台噪音大); 需要诊断时看 p2ds_ui_status 或临时加回
    static int metaCalls = 0;
    ++metaCalls;
    bool verbose = (metaCalls <= 2);
    if (verbose) ConsoleMsg("P2DS: BuildMeta #%d\n", metaCalls);

    // 本地玩家索引(单人取自己; 多人遍历 1..maxClients 收集所有有效玩家)
    int maxClients = GetMaxClientsFn(g_EngineClient);
    if (maxClients < 1) maxClients = 1;
    if (maxClients > 8) maxClients = 8;   // 防护
    if (verbose) ConsoleMsg("P2DS: maxClients=%d\n", maxClients);

    // 懒初始化 datamap 函数指针: 需要任意一个有效玩家实体.
    // 槽位值先过可执行校验再存(虚表索引漂移时槽位是数据/垃圾, 存了调用即崩).
    if (!GetDataDescMapFn || !GetPredDescMapFn) {
        for (int i = 1; i <= maxClients; ++i) {
            void* ent = (GetClientEntityFn && g_EntityList)
                ? GetClientEntityFn(g_EntityList, i) : nullptr;
            if (ent && IsReadablePtr(ent)) {
                void* f15 = VMT(ent, 15);
                void* f17 = VMT(ent, 17);
                if (IsExecutablePtr(f15)) GetDataDescMapFn = reinterpret_cast<FnGetDataDescMap>(f15);
                if (IsExecutablePtr(f17)) GetPredDescMapFn = reinterpret_cast<FnGetDataDescMap>(f17);
                if (verbose) {
                    ConsoleMsg("P2DS: datamap fns from ent %d: dataDesc=%p predDesc=%p\n",
                               i, GetDataDescMapFn, GetPredDescMapFn);
                }
                break;
            }
        }
        if (!GetDataDescMapFn && verbose) {
            ConsoleMsg("P2DS: no valid datamap fn found (vtable index drifted?)\n");
        }
    }

    char seg[256];
    size_t used = 0;
    for (int i = 1; i <= maxClients; ++i) {
        char pname[64];
        float pos[3];
        bool hasPos = false;
        float ang[2] = {0, 0};
        bool hasAng = false;
        if (!GetOnePlayer(i, pname, sizeof(pname), pos, &hasPos, ang, &hasAng,
                          verbose)) {
            continue;
        }
        if (used > 0 && used + 2 < cap) {
            out[used++] = ';';
            out[used++] = ' ';
        }
        // 坐标/角度保留两位小数(%.2f 自动四舍五入), 与系统提示词 §2 说明一致
        int n;
        if (hasPos && hasAng) {
            n = snprintf(seg, sizeof(seg),
                         "player=%s pos=(%.2f,%.2f,%.2f) ang=(%.2f,%.2f)",
                         pname, pos[0], pos[1], pos[2], ang[0], ang[1]);
        } else if (hasPos) {
            n = snprintf(seg, sizeof(seg), "player=%s pos=(%.2f,%.2f,%.2f)",
                         pname, pos[0], pos[1], pos[2]);
        } else if (hasAng) {
            n = snprintf(seg, sizeof(seg), "player=%s ang=(%.2f,%.2f)",
                         pname, ang[0], ang[1]);
        } else {
            n = snprintf(seg, sizeof(seg), "player=%s", pname);
        }
        if (n <= 0) continue;
        if (used + (size_t)n >= cap) break;
        memcpy(out + used, seg, (size_t)n + 1);
        used += (size_t)n;
    }
    if (verbose) ConsoleMsg("P2DS: meta result: [%s]\n", out);
}

// 仅本地玩家的元数据段(2026-08-24+, autoplay 静止观察专用, 见 PlayerMeta.hpp 注释):
// 复用 GetOnePlayer 但只取本地玩家——合作模式下 BuildMeta 的远程玩家段随网络
// 同步变化, 队友移动会导致 PollAutoPlayWatch 的 1.5 秒静止计时被无限重置.
// 调用前校验 GetLocalPlayerFn 可执行(虚表索引漂移防护, 与 datamap 同款纪律).
void BuildLocalMeta(char* out, size_t cap) {
    out[0] = 0;
    if (!g_EngineClient || !GetPlayerInfoFn || !GetLocalPlayerFn) return;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetLocalPlayerFn))) return;
    int localIdx = GetLocalPlayerFn(g_EngineClient);
    if (localIdx < 1) return;   // 主菜单/无本地玩家
    char pname[64];
    float pos[3];
    bool hasPos = false;
    float ang[2] = {0, 0};
    bool hasAng = false;
    if (!GetOnePlayer(localIdx, pname, sizeof(pname), pos, &hasPos, ang, &hasAng,
                      false)) {
        return;
    }
    if (hasPos && hasAng) {
        snprintf(out, cap, "player=%s pos=(%.2f,%.2f,%.2f) ang=(%.2f,%.2f)",
                 pname, pos[0], pos[1], pos[2], ang[0], ang[1]);
    } else if (hasPos) {
        snprintf(out, cap, "player=%s pos=(%.2f,%.2f,%.2f)",
                 pname, pos[0], pos[1], pos[2]);
    } else if (hasAng) {
        snprintf(out, cap, "player=%s ang=(%.2f,%.2f)", pname, ang[0], ang[1]);
    } else {
        snprintf(out, cap, "player=%s", pname);
    }
}

// 仅本地玩家的坐标(2026-08-29+, autoplay 撞墙检测用, 见 PlayerMeta.hpp 注释):
// 复用 GetOnePlayer 只取本地玩家; GetLocalPlayerFn 调用前校验可执行(同款纪律).
bool GetLocalPos(float* x, float* y, float* z) {
    if (!g_EngineClient || !GetPlayerInfoFn || !GetLocalPlayerFn) return false;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetLocalPlayerFn))) return false;
    int localIdx = GetLocalPlayerFn(g_EngineClient);
    if (localIdx < 1) return false;   // 主菜单/无本地玩家
    char pname[64];
    float pos[3];
    bool hasPos = false;
    float ang[2] = {0, 0};
    bool hasAng = false;
    if (!GetOnePlayer(localIdx, pname, sizeof(pname), pos, &hasPos, ang, &hasAng,
                      false)) {
        return false;
    }
    if (!hasPos) return false;
    *x = pos[0];
    *y = pos[1];
    *z = pos[2];
    return true;
}

void Shutdown() {
    g_EngineClient  = nullptr;
    g_EntityList    = nullptr;
    GetPlayerInfoFn = nullptr;
    GetMaxClientsFn = nullptr;
    GetLocalPlayerFn = nullptr;
    GetViewAnglesFn  = nullptr;
    GetClientEntityFn = nullptr;
    GetDataDescMapFn = nullptr;
    GetPredDescMapFn = nullptr;
}

} // namespace p2dmeta
