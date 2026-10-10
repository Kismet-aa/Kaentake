#include "pch.h"
#include "hook.h"
#include "skillgate.h"

// v83 的同一条工厂: CAnimationDisplayer::LoadLayer 等价物
// (签名与引用计数规则实证见 cashshopwnd.cpp:362-383)
#include "wvs/util.h"
#include "wvs/avatar.h"
#include "WzLib/IWzVector2D.h"
#include "WzLib/IWzGr2D.h"

// ============================================================
//  龙卷风冲刺【收尾】 —— v95 CUser::TryDoingCycloneAfter 的等价实现
//
//  v95 原文 (IDA: GMS_v95.0_U_DEVM.exe, CUser::TryDoingCycloneAfter @0x008F4380):
//
//      SKILLENTRY* pSkill = CSkillInfo::GetSkill(32121003);
//      layer = CAnimationDisplayer::LoadLayer(
//                  pSkill->GetFinishUOL(),        // 技能 img 里的"收尾"节点
//                  0, this->m_pRawOrigin, 0, 0,
//                  this->m_pLayerOverCharacter,   // overlay
//                  0, 255, 0);
//      this->m_pLayerCyclone = layer;
//      layer->Animate(GA_STOP);                   // 一次性播完
//      this->m_nOneTimeAction = 206;              // 收尾动作
//      this->PrepareActionLayer(6, 100, 0);       // 用一次性动作层播它
//
//  调用点: CUser::UpdateAffectedSkillList @0x009003F1
//          —— "龙卷风状态离开状态列表"的那一刻(即冲刺结束)
//
//  v83 没有 GetFinishUOL / rCyclone / TryDoingCycloneAfter 这一整套，
//  所以按它的做法照抄:
//    特效 -> 技能 img 自己的收尾节点 Skill/432.img/skill/4321000/stopEffect,
//            用 v83 的同一条建层工厂 (0x0043EA3E) + Animate(GA_STOP)
//    动作 -> tornadoDashStop(动作码由动作表扩表注册), 走 CUser 的一次性动作机制
//            (对应 v95 的 m_nOneTimeAction + PrepareActionLayer)
//    触发 -> 冲刺状态 1->0 的那一帧 (skillgate_dashmap.cpp 每帧查 CUser::IsDashing)
// ============================================================

static const int      kCycloneSkill     = 4321000;
static const wchar_t* kCycloneFinishUol = L"Skill/432.img/skill/4321000/stopEffect";

static const uintptr_t kAddrUserGetVecCtrl = 0x004AD42B;   // CUser::GetVecCtrl() (chatemoticon.cpp 同款)
static const uintptr_t kAddr_CreateAnimLayer = 0x0043EA3E;
typedef void** (__cdecl* t_CreateAnimLayer)(void**, void*, int, void*, int, int,
                                            void*, int, int, int);

extern int  ActionTableExpand_FindNewActionCode(const wchar_t* pName);
extern void ActionTableExpand_MarkPendingAction(int nActionCode);

static void* g_pAfterLayer = nullptr;
static DWORD g_dwAfterAt   = 0;
static int   g_nAfterLog   = 0;

// COM 与 __try 不能同函数(C2712), 建层单独出来
static void* CycloneAfter_LoadCxx(void* pUser, void* pAvatar, void* pOverlay) {
    try {
        // ---- 锚点 ----
        // v95: LoadLayer(..., this->m_pRawOrigin, ...)  = 角色【位置向量】
        // v83 对应物: CUser::GetVecCtrl()  —— v83 原生冲刺段 @0x931130 也是
        //            mov ecx,ebx; call CUser::GetVecCtrl 再喂同一个工厂
        // (CAvatar+0x10B8 的 m_pBodyOrigin 是"身体绘制原点", 比脚下高一个身位,
        //  用它就会整体偏上 —— dualblade.cpp:5213 记过这个教训)
        // 按 ABI 直呼: CUser::GetVecCtrl 按值返回 com_ptr ->
        // 隐藏返回指针占栈上第一个参数, 返回 eax 也是同一个指针
        void* pVec = nullptr;
        if (pUser != nullptr) {
            typedef void* (__thiscall* tGetVecCtrl)(void*, void**);
            void* pOut = nullptr;
            reinterpret_cast<tGetVecCtrl>(kAddrUserGetVecCtrl)(pUser, &pOut);
            pVec = pOut;
        }
        void* pBody = nullptr;
        if (pAvatar != nullptr) {
            pBody = *reinterpret_cast<void**>(reinterpret_cast<char*>(pAvatar) + 0x10B8);
        }
        void* pOrigin = (pVec != nullptr) ? pVec : pBody;
        IWzPropertyPtr node = get_unknown(get_rm()->GetObjectA(kCycloneFinishUol));
        if (!node || !pOrigin) return nullptr;

        void* pNodeRaw = node.GetInterfacePtr();
        // 被调方会 Release pNode / pOrigin / pOverlay -> 调用前各自 AddRef
        reinterpret_cast<IUnknown*>(pNodeRaw)->AddRef();
        reinterpret_cast<IUnknown*>(pOrigin)->AddRef();
        if (pOverlay) reinterpret_cast<IUnknown*>(pOverlay)->AddRef();

        void* pLayer = nullptr;
        reinterpret_cast<t_CreateAnimLayer>(kAddr_CreateAnimLayer)(
                &pLayer, pNodeRaw, 0, pOrigin, 0, 0, pOverlay, 0, 255, 0);
        if (!pLayer) return nullptr;

        IWzGr2DLayer* p = reinterpret_cast<IWzGr2DLayer*>(pLayer);
        p->Animate(GA_STOP);
        p->visible = 1;
        return pLayer;
    } catch (...) {
        return nullptr;
    }
}

static void CycloneAfter_ReleaseCxx(void* pLayer) {
    try {
        reinterpret_cast<IUnknown*>(pLayer)->Release();
    } catch (...) {
    }
}

static void CycloneAfter_Release(void* pLayer) {
    if (!pLayer) return;
    __try {
        reinterpret_cast<IWzGr2DLayer*>(pLayer)->visible = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    CycloneAfter_ReleaseCxx(pLayer);
}

// 一次性层不会自己消失, 到点收掉; 由 skillgate_dashmap.cpp 的每帧 tick 调用
extern "C" void SkillGate_CycloneAfter_Tick(void) {
    if (g_pAfterLayer != nullptr && (int)(GetTickCount() - g_dwAfterAt) >= 0) {
        CycloneAfter_Release(g_pAfterLayer);
        g_pAfterLayer = nullptr;
    }
}

// 冲刺结束那一帧: 收尾动作 + 收尾特效 (对照 v95 TryDoingCycloneAfter)
//
// overlay 用"角色身上那层":
//   v95 = CUser::m_pLayerOverCharacter
//   v83 = CUser+0x1150 —— 实证: v83 原生冲刺段(CUser::Update @0x931148)
//         也是 lea ecx,[ebx+1150h] -> sub_4281FB -> GetFlip -> 同一个建层工厂,
//         用法与 v95 的 m_pLayerOverCharacter 完全一致。
//   取不到时退回 CAvatar+0x10C8 (m_pLayerUnderFace), 不会没得画。
extern "C" void SkillGate_CycloneAfter(void* pUser) {

    if (g_pAfterLayer != nullptr) {          // 上一次的残留先收掉
        CycloneAfter_Release(g_pAfterLayer);
        g_pAfterLayer = nullptr;
    }

    // ---- 动作: 对应 v95 的 m_nOneTimeAction + PrepareActionLayer ----
    const int nCode = ActionTableExpand_FindNewActionCode(L"tornadoDashStop");
    if (nCode > 0) {
        ActionTableExpand_MarkPendingAction(nCode);
    }

    // ---- 特效: 对应 v95 的 LoadLayer(GetFinishUOL(), ...) + Animate(GA_STOP) ----
    __try {
        void* pLocal = *reinterpret_cast<void**>(0x00BEBF98);            // CUserLocal*
        void* pOwner = (pUser != nullptr) ? pUser : pLocal;
        if (pLocal != nullptr) {
            // CAvatar 是【嵌在】CUserLocal+0x88 里, 不是指针成员
            void* pAvatar  = reinterpret_cast<char*>(pLocal) + 0x88;
            void* pOverlay = nullptr;
            if (pOwner != nullptr) {
                pOverlay = *reinterpret_cast<void**>(reinterpret_cast<char*>(pOwner) + 0x1150);
            }
            if (pOverlay == nullptr) {          // 退回脸下层, 保证有得画
                pOverlay = *reinterpret_cast<void**>(reinterpret_cast<char*>(pAvatar) + 0x10C8);
            }
            g_pAfterLayer = CycloneAfter_LoadCxx(pOwner, pAvatar, pOverlay);
            g_dwAfterAt   = GetTickCount() + 1600;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_pAfterLayer = nullptr;
    }

    if (g_nAfterLog < 8) {
        ++g_nAfterLog;
        LOG_INFO("[CycloneAfter] skill=%d action=%d layer=%p", kCycloneSkill, nCode, g_pAfterLayer);
    }
}
