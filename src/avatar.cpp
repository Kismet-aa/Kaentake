#include "pch.h"
#include "hook.h"
#include "debug.h"
#include "wvs/avatar.h"
#include "wvs/wvsapp.h"
#include "wvs/iteminfo.h"
#include "wvs/util.h"
#include "ztl/ztl.h"
#include <windows.h>

// Driven from dualblade.cpp: recomputes (in a safe C++ context) whether the local player is a dual
// blade holding a katara, and writes the result into g_nDBTwoHit which the attack cave reads.
extern void DB_RefreshDualAttackState();
// ★ 武器攻击动作类型：双刀+katara 时把 CUserLocal+0x4F8 置 10，
//   让引擎查到我们扩容出来的 type 10 行（普攻 = D 系列动作集）。
extern void DB_ApplyWeaponAttackType(void* pUser);
// ★ 镜像分身的每帧刷新（dualblade.cpp）。v95 在 CUser::Update 里做同一件事。
extern void DB_UpdateMirrorLayers(void* pUser);

// Change tamingMob ID from 1983XXX -> 1939XXX
#define TAMINGMOB_ID_PREFIX 1939


void CAvatar::Constructor_hook() {
    CAvatar::Constructor(this);
    auto p = new CustomData{};
    m_pCustomData = p;
}

void CAvatar::Destructor_hook() {
    delete m_pCustomData;
    CAvatar::Destructor(this);
}

void CAvatar::RegisterNextBlink_hook() {
    m_pCustomData->bBlinking = 0;
    m_tNextBlink = CWvsApp::GetInstance()->m_tUpdateTime + (rand() % 3000) + 2000;
}

static auto CAvatar__Update_jmp1 = 0x004534CC;
static auto CAvatar__Update_ret1 = 0x004534D2;
void __declspec(naked) CAvatar__Update_hook1() {
    __asm {
        mov     ecx, [ ebx + 0x484 ]
        cmp     [ ecx ], edi
        jmp     [ CAvatar__Update_ret1 ]
    }
}

static auto CAvatar__Update_jmp2 = 0x00453612;
static auto CAvatar__Update_ret2 = 0x0045361C;
void __declspec(naked) CAvatar__Update_hook2() {
    __asm {
        mov     eax, [ ebx + 0x484 ]
        mov     [ eax ], 1
        jmp     [ CAvatar__Update_ret2 ]
    }
}


void CAvatar::SetRidingVehicle_hook(int nVehicleID) {
    if (!m_bForcingAppearance) {
        // CAvatar::ClearActionLayer(this, 0);
        reinterpret_cast<void(__thiscall*)(CAvatar*, int)>(0x00453A29)(this, 0);
        // Handle tamingMob chair
        m_nRidingVehicleID = nVehicleID;
        if (!nVehicleID && m_pCustomData->nRidingChairID) {
            m_nRidingVehicleID = m_pCustomData->nRidingChairID;
        }
        PrepareActionLayer(6, 100, 0);
    }
}

static auto load_tamingmob_action = reinterpret_cast<void(__cdecl*)(int, int, int, void*)>(0x00413A43);
void __cdecl load_tamingmob_action_hook(int nAction, int nMobBodyID, int nID, void* aFrame) {
    if (nMobBodyID / 1000 == TAMINGMOB_ID_PREFIX) {
        nAction = 39; // ACT_SIT
    }
    load_tamingmob_action(nAction, nMobBodyID, nID, aFrame);
}


class CUser {
public:
    // CAvatar 是抽象类（含纯虚函数），不能用 MEMBER_AT 按值内嵌成员。
    // 改用普通 inline 成员函数返回指针：运行时 CUser+0x88 处确实是完整 CAvatar 实例。
    CAvatar* GetAvatar() const {
        return reinterpret_cast<CAvatar*>(reinterpret_cast<uintptr_t>(this) + 0x88);
    }

    MEMBER_HOOK(void, 0x00930B27, Update)
    MEMBER_HOOK(void, 0x0093C7C3, SetActivePortableChair, int nItemID)
};

void CUser::Update_hook() {
    CUser::Update(this);
    // ★ [2026-09-25] 症状"头在地上、身子前挥"的第一嫌疑就在这里：
    //   RelMove 是【相对移动】，每帧无条件调用就会一直累积 ? 身体/头一路滑到地上。
    //   正常角色 ptBodyRelMove 应为 {0,0}（只有坐带 bodyRelMove 的椅子才被赋值），
    //   但如果 m_pCustomData 是空/野指针（构造钩子没覆盖到的 avatar），
    //   这里就会读到垃圾值并按它每帧挪 —— 而且这是【按 avatar 实例】发生的，
    //   所以只会命中某一个角色。先记日志取证，再决定怎么修。
    CAvatar* pAv = GetAvatar();
    if (!pAv || !pAv->m_pCustomData) {
        static int s_nNull = 0;
        if (s_nNull < 20) {
            ++s_nNull;
            LOG_WARN("[BodyRelMove] avatar=0x%08X has NO CustomData -> skip (would read garbage)",
                     reinterpret_cast<unsigned>(pAv));
        }
        return;    // ★ 判空后再谈：没有数据就绝不动原点
    }
    POINT p = pAv->m_pCustomData->ptBodyRelMove;
    static int s_nLog = 0;
    if (s_nLog < 20) {
        ++s_nLog;
        LOG_INFO("[BodyRelMove] avatar=0x%08X p=(%d,%d) bodyOrigin=%p",
                 reinterpret_cast<unsigned>(pAv), p.x, p.y, pAv->m_pBodyOrigin);
    }
    if ((p.x || p.y) && pAv->m_pBodyOrigin) {
        pAv->m_pBodyOrigin->RelMove(p.x, p.y);
    }
    // [dual-blade two-hit] refresh the per-frame dual-blade flag the attack cave reads (safe context)
    DB_RefreshDualAttackState();

    // [dual-blade mirror] ★ 镜像分身的每帧刷新。
    //   对应 v95 `CUser::Update` (0x8FF16D) 里那一段:
    //       GetMirrorSrcLayer(i) -> RemoveCanvas({VT_I4,-2}) -> Getcanvas({VT_I4,0}) -> InsertCanvas
    //   这是"镜像跟着本体动、攻击有动作"的唯一来源。只在这里(真正每帧)调才有效果 ——
    //   放在 PrepareShadowPartnerActionLayer 的 guard 里只在**动作变化**时触发。
    DB_UpdateMirrorLayers(this);
    // ★ 武器攻击动作类型：双刀+katara → CUserLocal+0x4F8 = 10
    //   （引擎据此查"武器攻击动作表"，走我们扩容并填好的 type 10 行 = D 系列普攻动作）
    DB_ApplyWeaponAttackType(this);
}

void CUser::SetActivePortableChair_hook(int nItemID) {
    CUser::SetActivePortableChair(this, nItemID);
    if (nItemID == 0) {
        GetAvatar()->m_pCustomData->ptBodyRelMove = { 0, 0 };
        if (GetAvatar()->m_nRidingVehicleID / 1000 == TAMINGMOB_ID_PREFIX) {
            GetAvatar()->m_pCustomData->nRidingChairID = 0;
            GetAvatar()->SetRidingVehicle_hook(0);
        }
        return;
    }
    IWzPropertyPtr pInfo = CItemInfo::GetInstance()->GetItemInfo(nItemID);
    if (!pInfo) {
        return;
    }
    // Resolve tamingMob property
    int nTamingMob = get_int32(pInfo->item[L"tamingMob"], 0);
    if (nTamingMob && nTamingMob / 1000 == TAMINGMOB_ID_PREFIX) {
        GetAvatar()->m_pCustomData->nRidingChairID = nTamingMob;
        GetAvatar()->SetRidingVehicle_hook(nTamingMob);
    }
    // Resolve bodyRelMove offsets
    IWzVector2DPtr pVector;
    IUnknownPtr pUnknown = pInfo->item[L"bodyRelMove"].GetUnknown();
    if (FAILED(pUnknown.QueryInterface(__uuidof(IWzVector2D), &pVector))) {
        return;
    }
    // Store to CAvatar->m_pCustomData struct
    GetAvatar()->m_pCustomData->ptBodyRelMove = { pVector->x, pVector->y };
}


void AttachAvatarDataMod() {
    // Inject CAvatar::CustomData struct to CAvatar
    ATTACH_HOOK(CAvatar::Constructor, CAvatar::Constructor_hook);
    ATTACH_HOOK(CAvatar::Destructor, CAvatar::Destructor_hook);
    ATTACH_HOOK(CAvatar::RegisterNextBlink, CAvatar::RegisterNextBlink_hook);
    PatchJmp(CAvatar__Update_jmp1, CAvatar__Update_hook1);
    PatchJmp(CAvatar__Update_jmp2, CAvatar__Update_hook2);

    // Implement tamingMob
    ATTACH_HOOK(CAvatar::SetRidingVehicle, CAvatar::SetRidingVehicle_hook);
    PatchCall(0x00413A31, &load_tamingmob_action_hook); // CActionMan::LoadTamingMobAction

    // Implement bodyRelMove
    ATTACH_HOOK(CUser::Update, CUser::Update_hook);
    ATTACH_HOOK(CUser::SetActivePortableChair, CUser::SetActivePortableChair_hook);
}