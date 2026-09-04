#include "pch.h"
#include "hook.h"
#include "SkillDispatchFix.h"
#include "wvs/avatar.h"
#include "wvs/iteminfo.h"
#include "wvs/util.h"
#include "wvs/packet.h"
#include "weather/hairsway.h"   // 头发摆动（合并自 hairswayhost.cpp，避免与同地址 PrepareActionLayer hook 冲突）
#include "ztl/ztl.h"
#include <map>
#include <excpt.h>
#include <cstdio>
#include <cstring>
#include <intrin.h>

#define AVATAR_OFFSET 0x88


// 动漫皮肤覆盖 ID（定义于本文件，美容院 beautyshop.cpp 已废弃、动漫皮肤逻辑迁入本文件）。
// 由 GetCharacterImgEntry hook 在"加载期"替换本机玩家帽子的 img，
// 不写回 AvatarLook 帽槽，因此服务器 updateCharLook 不会覆盖、也不会触发反作弊。
int g_nCurrentAnimeCapOverlay = 0;

// 应用/移除动漫皮肤到本机玩家：只设置覆盖 ID 并触发本地 Avatar 重建。
// animeId=0 表示移除覆盖。由商城"皮肤幻化"tab（cashshopwnd）应用/还原时调用，
// 以及登录时服务端主动下发（beauty::HandleResponse kResp_AnimeLogin）调用。
void ApplyAnimeToPlayerAvatar(int animeId) {
    g_nCurrentAnimeCapOverlay = animeId;
    // 触发本地 Avatar 重建（内部已做空指针与异常保护）
    RebuildLocalAvatar();
}

// 本地玩家加载标志：进入本机玩家 CAvatar 的 PrepareActionLayer 时置 true，退出时清 false。
// 仅用于标记"本机玩家"，驱动登录重新应用逻辑；替换门控已由 g_bAnimeOverlayActive 接管。
bool g_bLocalAvatarLoading = false;
// 动漫皮肤覆盖加载标志：仅在本机玩家(CUserLocal)的 CAvatar 加载期置位。
// 选人/预览版本玩家不在场，不置位，各角色显示自己服务端下发的动漫帽槽。
bool g_bAnimeOverlayActive = false;

// 动漫皮肤覆盖值 g_nCurrentAnimeCapOverlay 由服务端在登录时下发（kResp_AnimeLogin）或
// 美容院点"应用"时回写，来源为数据库 char_appearance，不再使用本地缓存文件，也不跟踪"重新登录"地址。


class CUser {
public:
    MEMBER_AT(CAvatar, AVATAR_OFFSET, m_CAvatar)

    inline int LoadLayer(Ztl_bstr_t bsUOL, int bLeft, USERLAYER& l, int* pnRepeatStartIndex) {
        return reinterpret_cast<int(__thiscall*)(CUser*, Ztl_bstr_t, int, USERLAYER&, int*)>(0x00941417)(this, bsUOL, bLeft, l, pnRepeatStartIndex);
    }
};

// 任务灯泡原生态（供左侧按钮读取，避免推导 ZArray）：
//   g_qaAnyQuest = 当前是否有任何可接/可交任务（对应头顶灯泡是否应出现）
//   g_qaReady    = 其中是否存在"可交"任务（图标用棕书而非白灯泡）
bool g_qaAnyQuest = false;
bool g_qaReady    = false;
volatile bool g_qaAppear = false;

// 禁掉原生"跟随玩家头顶的 QuestAlert 灯泡"：CUser::GetQuest 每次任务状态变化时把
// Effect/BasicEff.img/QuestAlert/appear（新出现）或 /default（常驻）通过 LoadLayer 挂到
// 玩家 CAvatar 头顶，导致灯泡跟随玩家移动。此处 hook LoadLayer，拦截 uol 含 "QuestAlert"
// 的调用，按真实 UOL（appear/default，末位是字母而非数字）取信号并直接返回，改由
// hudbuttons.cpp 的屏幕左侧固定任务按钮替代（点击 → CUserLocal::ShowAutoStartQuestList）。
//
// 原生状态机恢复：原生在 LoadLayer 成功(v40==0)后会写 this[3167]（appear→1 / default→0）作为
// "本图是否已 appear 过"标志；我们返回 0 会让原生跳过该置位，故此处手动按 UOL 写回，
// 否则每帧 GetQuest 都会误判为 appear（反复弹音效+横幅）。偏移 3167 为字节标志。
using t_CUser_LoadLayer = int(__thiscall*)(CUser*, Ztl_bstr_t, int, USERLAYER&, int*);
static t_CUser_LoadLayer CUser_LoadLayer_orig = reinterpret_cast<t_CUser_LoadLayer>(0x00941417);

int __fastcall CUser_LoadLayer_hook(CUser* pThis, void* /*edx*/, Ztl_bstr_t bsUOL, int bLeft, USERLAYER& l, int* pnRepeatStartIndex) {
    const wchar_t* bstr = bsUOL.GetBSTR();
    if (bstr && wcsstr(bstr, L"QuestAlert") != nullptr) {
        g_qaAnyQuest = true;
        if (wcsstr(bstr, L"appear") != nullptr) {
            g_qaAppear = true;   // 触发左侧按钮"弹出"脉冲一次
            *reinterpret_cast<char*>((char*)pThis + 3167) = 1;   // 恢复原生状态机（新出现标志置位）
        } else if (wcsstr(bstr, L"default") != nullptr) {
            *reinterpret_cast<char*>((char*)pThis + 3167) = 0;   // 恢复原生状态机（常驻时清标志）
        }
        return 0;   // 不挂 CAvatar 头顶图层，禁掉跟随灯泡
    }
    return CUser_LoadLayer_orig(pThis, bsUOL, bLeft, l, pnRepeatStartIndex);
}

// CUser::GetQuest（0x95CED9, void __thiscall(CUser*)）每次任务状态变化时重算头顶灯泡。
// 重算前清标志，trampoline 内对当前任务调 LoadLayer(QuestAlert) 时由上面 hook 重新置位，
// 使 g_qaAnyQuest/g_qaAppear 始终反映"最近一次 GetQuest"的结论（无需每帧、无需读 ZArray）。
// 可交信号(g_qaReady) 原生 UOL 不含（appear/default 同图），只能从任务计数取：
//   this[14236] = 可交(preComplete) 计数(dword)，this[14268] = 可接(autoStart) 计数(dword)。
using t_CUser_GetQuest = void(__thiscall*)(CUser*);
static t_CUser_GetQuest CUser_GetQuest_orig = reinterpret_cast<t_CUser_GetQuest>(0x0095CED9);

void __fastcall CUser_GetQuest_hook(CUser* pThis, void* /*edx*/) {
    g_qaAnyQuest = false;
    g_qaReady    = false;
    CUser_GetQuest_orig(pThis);
    // 可交任务计数在 this[14236]（dword 字节偏移）；LoadLayer hook 已按 appear/default 置 g_qaAnyQuest，
    // 此处补"可交"信号（原生 UOL 不含可交信息），>0 表示存在可交任务（图标用棕书）。
    int nPreComplete = *reinterpret_cast<int*>((char*)pThis + 14236);
    if (nPreComplete > 0) g_qaReady = true;
}

static std::map<int, IWzPropertyPtr> g_mPropItemEffect;

// 动漫皮肤：加载期替换所需的原始函数指针（ATTACH_HOOK 会改写为 trampoline）
static auto CItemInfo__IterateItemInfo = reinterpret_cast<int(__thiscall*)(CItemInfo*)>(0x005CA71C);
// CAvatar::PrepareActionLayer（0x453AD1，__thiscall，3 个参数）
static auto CAvatar__PrepareActionLayer = reinterpret_cast<void(__thiscall*)(CAvatar*, int, int, int)>(0x00453AD1);
// CAvatar::PrepareActionLayer 真实签名（__fastcall，含 this 共 5 个参数）：
//   void __fastcall PrepareActionLayer(CAvatar* this, int a2/*edx 槽, 函数内逻辑未使用*/, int i/*动作速度, 内部 clamp 到 [2,10]*/, int a4/*速度, clamp [70,140]*/, void* a5/*仅做非空判断, 从不解引用, 传 nullptr 安全*/)
// 动作码由函数内部 sub_451E4C 按 CAvatar 当前真实姿态自动计算，无需外部传入，故裸调时无需写死动作码。
static auto CAvatar__PrepareActionLayerEx = reinterpret_cast<void(__fastcall*)(CAvatar*, void*, int, int, void*)>(0x00453AD1);
// CAvatar::ClearActionLayer（0x453A29，__thiscall；参数为层标记/槽索引，0=全部）
// 必须先在 PrepareActionLayer 之前调用，否则会复用已缓存的 CAction，
// 不会下钻到 GetCharacterImgEntry，动漫皮肤 img 替换 hook 永不触发。
static auto CAvatar__ClearActionLayer = reinterpret_cast<void(__thiscall*)(CAvatar*, int)>(0x00453A29);
// CActionMan::GetCharacterImgEntry（0x40A2C7，__thiscall；a3=装备 ID）
static auto CActionMan__GetCharacterImgEntry = reinterpret_cast<void*(__thiscall*)(void*, void*, int)>(0x0040A2C7);

// [DB-katara diag] cache the img root (IWzProperty*) of the most recently resolved
// equip id, so the frame-node dump can inspect the tree without extra img loads.
static volatile int g_dbEntryItemId = 0;
static volatile void* g_dbEntryImgProp = nullptr;

int __fastcall CItemInfo__IterateItemInfo_hook(CItemInfo* pThis, void* _EDX) {
    return CItemInfo__IterateItemInfo(pThis);
}


void UpdateItemEff(CUser* pUser) {
    if (!pUser) return;
    CAvatar* pAvatar = &pUser->m_CAvatar;
    if (!pAvatar->m_pCustomData) return; // m_pCustomData hijack m_bBlinking; native CAvatar  m_pCustomData hijack m_bBlinking; native CAvatar 此字段为 0
    for (auto i = 0; i < 60; ++i) {
        int nItemID = pAvatar->m_avatarLook.anHairEquip[i];
        auto pItemEffectLayer = &pAvatar->m_pCustomData->aItemEffectLayer[i];
        if (auto search = g_mPropItemEffect.find(nItemID); search != g_mPropItemEffect.end()) {
            int bFlip = pAvatar->m_pLayerUnderFace->flip;
            int nAction = pAvatar->GetCurrentAction(nullptr);
            if (pItemEffectLayer->nItemID == nItemID && pItemEffectLayer->nAction == nAction &&
                (!pItemEffectLayer->l.bFixed && pItemEffectLayer->bFlip == bFlip)) {
                continue;
            }
            pItemEffectLayer->nItemID = nItemID;
            pItemEffectLayer->nAction = nAction;
            pItemEffectLayer->bFlip = bFlip;

            // resolve UOL
            Ztl_bstr_t sActionName;
            // get_action_name_from_code(&sActionName, nAction);
            reinterpret_cast<Ztl_bstr_t*(__cdecl*)(Ztl_bstr_t*, int)>(0x004A8CE6)(&sActionName, nAction);
            IWzPropertyPtr pEffect = search->second;
            Ztl_variant_t vAction = pEffect->item[sActionName];
            wchar_t sUOL[1024];
            swprintf(sUOL, 1024, L"Effect/ItemEff.img/%d/effect/%ls", nItemID, vAction.vt == VT_EMPTY ? L"default" : sActionName.GetBSTR());

            // load layer and animate
            if (pUser->LoadLayer(sUOL, bFlip, pItemEffectLayer->l, nullptr)) {
                pItemEffectLayer->l.pLayer->Animate(GA_REPEAT);
            }
        } else {
            pItemEffectLayer->Reset();
        }
    }
}

// SEH 外包壳：UpdateItemEff 内含 IWzPropertyPtr/Ztl_bstr_t 等有析构对象，不能内嵌 __try（C2712）。
// SafeUpdateItemEff 参数为 CUser* 原始指针（POD），在其作用域内用 __try 包裹调用，无 C2712 冲突。
static int LogUpdateItemEffCrash(EXCEPTION_POINTERS* ep) {
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    void* addr = ep->ExceptionRecord->ExceptionAddress;
    uintptr_t target = 0;
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2) {
        target = ep->ExceptionRecord->ExceptionInformation[1];
    }
    LOG_ERROR("UpdateItemEff crash swallowed: code=0x%08X addr=0x%08X target=0x%08X",
              static_cast<unsigned>(code),
              static_cast<unsigned>(reinterpret_cast<uintptr_t>(addr)),
              static_cast<unsigned>(target));
    return EXCEPTION_EXECUTE_HANDLER;
}

static void SafeUpdateItemEff(CUser* pUser) {
    __try {
        UpdateItemEff(pUser);
    } __except (LogUpdateItemEffCrash(GetExceptionInformation())) {
        // 吞掉异常，阻止进程崩溃
    }
}

// 取本机玩家 CAvatar 指针：CUserLocal 单例在 0x00BEBF98，其 CAvatar 位于 +0x88
static void* GetLocalCAvatar() {
    void* pUserLocal = nullptr;
    __try { pUserLocal = *reinterpret_cast<void**>(0x00BEBF98); } __except (EXCEPTION_EXECUTE_HANDLER) { pUserLocal = nullptr; }
    if (!pUserLocal) return nullptr;
    return reinterpret_cast<unsigned char*>(pUserLocal) + AVATAR_OFFSET;
}

// 触发本机玩家 Avatar 全量重建：清空已缓存动作层后调用 CAvatar::PrepareActionLayer。
// 加载期内 PrepareActionLayer_hook 会统一处理"帽槽临时写入"（含不戴帽子场景），
// 把帽槽 img 替换成动漫皮肤（未穿戴也强制显示）。
void RebuildLocalAvatar() {
    CAvatar* pAvatar = reinterpret_cast<CAvatar*>(GetLocalCAvatar());
    if (!pAvatar) return;
    __try {
        // 先清空已缓存动作层，确保下次 PrepareActionLayer 会下钻到 GetCharacterImgEntry 触发覆盖 hook
        CAvatar__ClearActionLayer(pAvatar, 0);
        // 应用后主动借道重绘一次本机角色：直接触发 CAvatar::PrepareActionLayer，
        // 等价于游戏自身"动一下"时所走的核心逻辑，使 anime 帽覆盖立即套用，无需手动移动。
        // 动作码由 CAvatar 当前姿态自动计算（非写死），调用约定 __fastcall 且参数安全。
        // 函数开头检查 *(CAvatar+312)==0 才重绘；临时置 0 借道一次后立即还原，不影响其它逻辑。
        int* pGate = reinterpret_cast<int*>(reinterpret_cast<unsigned char*>(pAvatar) + 312);
        int nSavedGate = *pGate;
        *pGate = 0;
        CAvatar__PrepareActionLayerEx(pAvatar, nullptr, 0, 0, nullptr);
        *pGate = nSavedGate;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}


void __fastcall CAvatar__PrepareActionLayer_hook(CAvatar* pThis, void* _EDX, int a2, int i, int a4) {
    // --- hair-sway（合并自 hairswayhost.cpp；本地址已被 itemeff 单独 hook，故不重复挂）---
    int hsHairId = 0;
    bool bHaveHair = false;
    __try { hsHairId = pThis->m_avatarLook.anHairEquip[0]; bHaveHair = true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { bHaveHair = false; }
    bool bSway = bHaveHair && HairSway_Applies(pThis, hsHairId);
    bool bLocal = (reinterpret_cast<uintptr_t>(pThis) == reinterpret_cast<uintptr_t>(GetLocalCAvatar()));
// 动漫皮肤覆盖加载标志：仅在本机玩家(CUserLocal)的 CAvatar 加载期置位。
    // 选人/预览界面：本机玩家尚未创建(GetLocalCAvatar 为 null)，此时每个角色都应显示
    // 自己从服务端随外观下发的动漫帽槽(addCharEntry -> addCharLook(...,true) 已写入各自帽槽)，
    // 不能套用全局 g_nCurrentAnimeCapOverlay，否则会导致"同一账号下其他角色也显示本机皮肤"。
    bool bApplyAnime = bLocal && (g_nCurrentAnimeCapOverlay != 0);

    bool bTempSet = false;
    int* pHat = nullptr;
    int nSavedHat = 0;
    if (bApplyAnime) {
        g_bAnimeOverlayActive = true;
        // 不戴帽子时游戏不会加载帽图层→GetCharacterImgEntry 不被调用→动漫皮肤不显示。
        // 这里临时把帽槽写成 anime 帽 ID，加载完还原（同步操作，不碰网络/不触发反作弊）。
        // 帽槽偏移 CAvatar+0x21（= m_avatarLook(0x4) + kAL_Hat(0x1D)）。
        pHat = reinterpret_cast<int*>(reinterpret_cast<unsigned char*>(pThis) + 0x21);
        nSavedHat = *pHat;
        if (nSavedHat == 0) {
            *pHat = g_nCurrentAnimeCapOverlay;
            bTempSet = true;
        }
    }

    if (bLocal) g_bLocalAvatarLoading = true;
    __try {
        // hair-sway：在原始调用前紧贴执行 BeginLayer（读取当前 WZ 树 canvas 弯曲成 pose bank）
        if (bSway) {
            __try { HairSway_BeginLayer(pThis, hsHairId); }
            __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        CAvatar__PrepareActionLayer(pThis, a2, i, a4);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // 吞掉异常，确保下方标志复位（不影响游戏继续运行）
    }
    g_bAnimeOverlayActive = false;
    if (bLocal) g_bLocalAvatarLoading = false;
    if (bTempSet) *pHat = nSavedHat; //  还原真实帽槽
    
    if (bLocal) {
        // 动漫皮肤覆盖由服务端在登录时主动下发（kResp_AnimeLogin，来源数据库 char_appearance），
        // 不再依赖本地缓存或客户端检测"重新登录"。此处仅刷新装备特效（伤害皮肤等）。
        void* pUserLocal = reinterpret_cast<char*>(pThis) - AVATAR_OFFSET;
        SafeUpdateItemEff(reinterpret_cast<CUser*>(pUserLocal));
    }
    // hair-sway：函数返回前结束弯曲层（原 HSScope RAII 析构逻辑，为规避 C2712 改为显式调用）
    if (bSway) HairSway_EndLayer();
}

// 单一手术点（二）：GetCharacterImgEntry(this, pOut, a3) 的 a3 即装备 ID，
// 内部按 id 解析并加载 Character/Cap/xxx.img。本机玩家 + 帽子(100xxxx) + 动漫皮肤激活时，
// 把 a3 换成动漫皮肤帽子 ID，实现"未穿戴也强制显示该 img"。
void* __fastcall GetCharacterImgEntry_hook(void* pThis, void* _EDX, void* pOut, int a3) {
    // [DB-katara diag] log dagger/katara img lookups while the local avatar layer is being built
    if (g_bLocalAvatarLoading && a3 > 0 && (a3 / 10000 == 133 || a3 / 10000 == 134)) {
        LOG_INFO("DB-katara diag: avatar item-img lookup itemId=%d", a3);
    }
    if (g_bAnimeOverlayActive && a3 > 0 && (a3 / 10000) == 100 && g_nCurrentAnimeCapOverlay != 0) {
        // 诊断日志：确认 hook 命中且替换发生（区分"地址错 vs 逻辑错"）
        LOG_INFO("GetCharacterImgEntry_hook: hat %d -> anime %d (%s)", a3, g_nCurrentAnimeCapOverlay,
                 g_bLocalAvatarLoading ? "local" : "charselect/preview");
        a3 = g_nCurrentAnimeCapOverlay;
    }
    void* pEntry = CActionMan__GetCharacterImgEntry(pThis, pOut, a3);
    if (a3 > 0) {
        g_dbEntryItemId = a3;
        if (pEntry)
            g_dbEntryImgProp = *reinterpret_cast<void**>(reinterpret_cast<char*>(pEntry) + 4);
        else
            g_dbEntryImgProp = nullptr;
    }
    return pEntry;
}

// ===== [DB-katara diag] count how many animation frames each item really contributes =====
// Path on local action switch: CAvatar::PrepareActionLayer -> ... ->
// CActionMan::load_character_action(0x41272C) -> load_item_action(0x412929, __cdecl),
// once per equipped slot per action. Args of load_item_action: a1 = action code,
// a3 = item id (133xxxx dagger main-hand, 134xxxx katara off-hand), a4 = out
// ZArray<CActionFrame> shared by all slots of that action. For every WZ frame node the
// item owns under that action the engine calls CActionFrame::Merge(0x402442) exactly once.
// Counting Merge calls while inside a (katara/dagger) load therefore tells us how many
// animation frames that item contributes -> decides "katara data has no/multi frames".
//
// [v2] besides the counter we also record WHICH frame index each Merge wrote to, and we
// independently enumerate every child node of <item img>.<action> (the real WZ tree, via
// the img root cached by the actual GetCharacterImgEntry call). Comparing the two lists
// shows whether any node in the img was skipped / misparsed by the v83 reader.
static void(__cdecl* DB_Real_load_item_action)(int, unsigned int, int, void*, int, void*, int) =
    reinterpret_cast<void(__cdecl*)(int, unsigned int, int, void*, int, void*, int)>(0x00412929);
static void(__thiscall* DB_Real_ActionFrameMerge)(int*, void*, void*, void*) =
    reinterpret_cast<void(__thiscall*)(int*, void*, void*, void*)>(0x00402442);

static volatile int g_dbDiagItemId = 0;   // item currently being frame-loaded (0 = n/a)
static volatile int g_dbDiagAction = 0;
static volatile int g_dbDiagMerges = 0;
static int* g_dbDiagZBase = nullptr;  // ZArray<CActionFrame> data base (arg a4)
static int g_dbDiagMergedIdx[128];
static int g_dbDiagMergedN = 0;
static volatile int g_dbNodeStep = 0;  // last completed step inside the WZ-node dump

// sub_406478: engine calls it right after every enumerator Next() to turn the
// yielded variant into a wide-string name (target string stored at pOutName,
// readable as wchar_t*). Hooking it shows EVERY node name the engine actually
// read inside load_item_action, including ones whose read later failed.
static void*(__cdecl* DB_Real_EnumNameConv)(wchar_t**, VARIANT*) =
    reinterpret_cast<void*(__cdecl*)(wchar_t**, VARIANT*)>(0x00406478);

void* __cdecl DB_EnumNameConv_hook(wchar_t** pOutName, VARIANT* pVarSrc) {
    // [2026-09-04] rname logging removed: *pOutName is NOT a plain wchar_t*
    // (sub_406478 writes a ZXStringData-based object, not a raw BSTR), so the
    // %ls read produced garbage -> vsnprintf_s emitted 300+ empty log lines.
    // Node names are now dumped properly by dbactiontrace.cpp [DBDump].
    return DB_Real_EnumNameConv(pOutName, pVarSrc);
}

static void DbDiag_LogFrameLoad(int nItem, int nAction, int nMerges, int nTotal) {
    Ztl_bstr_t bsName;
    reinterpret_cast<Ztl_bstr_t*(__cdecl*)(Ztl_bstr_t*, int)>(0x004A8CE6)(&bsName, nAction);
    const wchar_t* wsz = bsName.GetBSTR();
    LOG_ONCE_PER_ID(((long long)nItem << 12) + nAction,
        "DB-katara diag: item=%d action=%d(%ls) framesMerged=%d total=%d",
        nItem, nAction, wsz ? wsz : L"?", nMerges, nTotal);
}

// SEH 外壳：DbDiag_LogFrameLoad 内含 Ztl_bstr_t（有析构对象），不能内嵌 __try（C2712）。
// 外壳函数只收 POD int，安全包裹调用；命中异常时降级为不带对象的基础日志。
static void DbDiag_SafeLogFrameLoad(int nItem, int nAction, int nMerges, int nTotal) {
    __try { DbDiag_LogFrameLoad(nItem, nAction, nMerges, nTotal); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_INFO("DB-katara diag: item=%d action=%d framesMerged=%d total=%d",
                 nItem, nAction, nMerges, nTotal);
    }
}

static void DbDiag_LogMergeIdx(int nItem, int nAction) {
    wchar_t buf[1400];
    int o = 0;
    const int n = g_dbDiagMergedN < 128 ? g_dbDiagMergedN : 128;
    for (int i = 0; i < n; i++) {
        int w = swprintf(buf + o, 1400 - o, L"%ls%d", i == 0 ? L"" : L",", g_dbDiagMergedIdx[i]);
        if (w < 0) break;
        o += w;
        if (o > 1300) break;
    }
    if (g_dbDiagMergedN > n) {
        int w = swprintf(buf + o, 1400 - o, L",...(%d)", g_dbDiagMergedN);
        if (w > 0) o += w;
    }
    buf[o < 1400 ? o : 1399] = 0;
    LOG_ONCE_PER_ID(((long long)nItem << 12) + nAction + 0x4000,
        "DB-katara idx: item=%d action=%d mergedIdx=[%ls]",
        nItem, nAction, buf);
}

// Enumerate every direct child name of <item img root>.<action name> and log it.
// Reuses the img property cached by the real GetCharacterImgEntry call that the
// just finished load_item_action performed -> no extra image load, no ref leak.
// No __try inside (uses COM smart ptrs): wrapped by DbDiag_SafeLogFrameNodes.
static void DbDiag_LogFrameNodes(int nItem, int nAction) {
    g_dbNodeStep = 0;
    if (g_dbEntryItemId != nItem || !g_dbEntryImgProp) return;
    g_dbNodeStep = 1;
    Ztl_bstr_t bsName;
    reinterpret_cast<Ztl_bstr_t*(__cdecl*)(Ztl_bstr_t*, int)>(0x004A8CE6)(&bsName, nAction);
    const wchar_t* wszName = bsName.GetBSTR();
    IWzProperty* root = reinterpret_cast<IWzProperty*>(const_cast<void*>(g_dbEntryImgProp));
    Ztl_variant_t vAct = root->Getitem(bsName);
    g_dbNodeStep = 2;
    if (vAct.vt != VT_UNKNOWN && vAct.vt != VT_DISPATCH) {
        LOG_ONCE_PER_ID(((long long)nItem << 12) + nAction + 0x8000,
            "DB-katara nodes: item=%d action=%d(%ls) vt=%d <no child tree>",
            nItem, nAction, wszName ? wszName : L"?", (int)vAct.vt);
        return;
    }
    IUnknown* pNodeRaw = (vAct.vt == VT_UNKNOWN) ? vAct.punkVal : (IUnknown*)vAct.pdispVal;
    if (!pNodeRaw) return;
    IWzPropertyPtr pAct;
    HRESULT hrQI = pNodeRaw->QueryInterface(__uuidof(IWzProperty), reinterpret_cast<void**>(&pAct));
    g_dbNodeStep = 3;
    if (FAILED(hrQI) || !pAct) {
        LOG_ONCE_PER_ID(((long long)nItem << 12) + nAction + 0x8000,
            "DB-katara nodes: item=%d action=%d(%ls) <QI fail hr=0x%08X>",
            nItem, nAction, wszName ? wszName : L"?", (unsigned int)hrQI);
        return;
    }
    unsigned int dirCount = pAct->Getcount();
    g_dbNodeStep = 4;
    wchar_t names[1800];
    int o = swprintf(names, 1800, L"%u[", dirCount);
    if (o < 0) o = 0;
    IUnknownPtr pEnum = pAct->Get_NewEnum();
    g_dbNodeStep = 5;
    if (pEnum) {
        void* e = pEnum.GetInterfacePtr();
        typedef HRESULT(__stdcall* NextFn)(void*, ULONG, VARIANT*, ULONG*);
        NextFn next = *reinterpret_cast<NextFn*>(*reinterpret_cast<char**>(e) + 12);
        for (unsigned int k = 0; k < dirCount && o < 1600; k++) {
            VARIANT var;
            VariantInit(&var);
            ULONG got = 0;
            if (next(e, 1, &var, &got) != S_OK || got == 0) { VariantClear(&var); break; }
            // each child: "<name>:ok(<vt>)" - ok means the child resolves to an object,
            // which is exactly the check the engine performs before merging a frame.
            bool bReadable = false;
            int nVt = 0;
            if (var.vt == VT_BSTR && var.bstrVal) {
                Ztl_variant_t vChild = pAct->Getitem(Ztl_bstr_t(var.bstrVal));
                nVt = (int)vChild.vt;
                bReadable = (vChild.vt == VT_UNKNOWN || vChild.vt == VT_DISPATCH) &&
                            ((vChild.vt == VT_UNKNOWN) ? (vChild.punkVal != nullptr)
                                                       : (vChild.pdispVal != nullptr));
                int w = swprintf(names + o, 1800 - o, L"%ls%ls:%ls%d",
                                 o > 1 ? L"," : L"", var.bstrVal,
                                 bReadable ? L"ok(" : L"X(", nVt);
                if (w > 0) o += w;
                if (o > 1600) break;
                o += swprintf(names + o, 1800 - o, L")");
                if (o > 1650) break;
            } else {
                int w = swprintf(names + o, 1800 - o, L"%ls?vt%d",
                                 o > 1 ? L"," : L"", (int)var.vt);
                if (w > 0) o += w;
            }
            VariantClear(&var);
        }
    }
    o += swprintf(names + o, 1800 - o, L"]");
    names[o < 1800 ? o : 1799] = 0;
    LOG_ONCE_PER_ID(((long long)nItem << 12) + nAction + 0x8000,
        "DB-katara nodes: item=%d action=%d(%ls) dirCount=%d list=[%ls]",
        nItem, nAction, wszName ? wszName : L"?", (int)dirCount, names);
}

static void DbDiag_SafeLogFrameNodes(int nItem, int nAction) {
    __try { DbDiag_LogFrameNodes(nItem, nAction); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_INFO("DB-katara nodes: item=%d action=%d <exception code=0x%08X step=%d>",
                 nItem, nAction, (unsigned int)GetExceptionCode(), (int)g_dbNodeStep);
    }
}

void __cdecl DB_LoadItemAction_hook(int aAction, unsigned int a2, int aItemId, void* aFrames, int a5, void* a6, int a7) {
    const bool bWatch = (aItemId > 0 && (aItemId / 10000 == 133 || aItemId / 10000 == 134));
    if (bWatch) {
        g_dbDiagItemId = aItemId;
        g_dbDiagAction = aAction;
        g_dbDiagMerges = 0;
        g_dbDiagZBase = aFrames ? *reinterpret_cast<int**>(aFrames) : nullptr;
        g_dbDiagMergedN = 0;
    }
    DB_Real_load_item_action(aAction, a2, aItemId, aFrames, a5, a6, a7);
    if (bWatch) {
        const int nItem = g_dbDiagItemId;
        const int nAction = g_dbDiagAction;
        const int nMerges = g_dbDiagMerges;
        g_dbDiagItemId = 0;
        g_dbDiagZBase = nullptr;
        int nTotal = 0;
        __try {
            void* pData = aFrames ? *reinterpret_cast<void**>(aFrames) : nullptr;
            if (pData) nTotal = *reinterpret_cast<int*>(reinterpret_cast<char*>(pData) - 16);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            nTotal = 0;
        }
        DbDiag_SafeLogFrameLoad(nItem, nAction, nMerges, nTotal);
        DbDiag_LogMergeIdx(nItem, nAction);
        // [2026-09-04] DbDiag_SafeLogFrameNodes REMOVED: it calls Getitem on the
        // cached img property after the load has finished -- the property can be
        // stale/freed, so it fired hundreds of handled AVs per session and the
        // corrupted COM state eventually turned fatal (heap + CreateAfterimageLayer
        // throw). Node dumps are covered by dbactiontrace.cpp [DBDump].
    }
}

void __fastcall DB_ActionFrameMerge_hook(int* pFrame, void* /*edx*/, void* a2, void* a3, void* a4) {
    if (g_dbDiagItemId != 0) {
        ++g_dbDiagMerges;
        const int* base = g_dbDiagZBase;
        if (base && pFrame && g_dbDiagMergedN < 128) {
            const int off = (int)((const char*)pFrame - (const char*)base);
            if (off >= 0 && off % 100 == 0)
                g_dbDiagMergedIdx[g_dbDiagMergedN++] = off / 100;
        }
    }
    DB_Real_ActionFrameMerge(pFrame, a2, a3, a4);
}






void AttachItemEffectMod() {
    ATTACH_HOOK(CUser_LoadLayer_orig, CUser_LoadLayer_hook);   // 禁原生跟随头顶任务灯泡 + 记录任务态
    ATTACH_HOOK(CUser_GetQuest_orig, CUser_GetQuest_hook);     // 重算前清任务态
    ATTACH_HOOK(CItemInfo__IterateItemInfo, CItemInfo__IterateItemInfo_hook);
    // 动漫皮肤：单一手术点——加载期替换帽槽 img，不再写回 AvatarLook 帽槽
    ATTACH_HOOK(CAvatar__PrepareActionLayer, CAvatar__PrepareActionLayer_hook);
    ATTACH_HOOK(CActionMan__GetCharacterImgEntry, GetCharacterImgEntry_hook);
    // [DB-katara diag] per-item action frame counting (dual-blade off-hand anim diagnostic)
    ATTACH_HOOK(DB_Real_load_item_action, DB_LoadItemAction_hook);
    ATTACH_HOOK(DB_Real_ActionFrameMerge, DB_ActionFrameMerge_hook);
    ATTACH_HOOK(DB_Real_EnumNameConv, DB_EnumNameConv_hook);
}

// ===== 0x174 BEAUTY_RESULT 收包（PacketDispatcher 路由）=====
// 美容院独立窗口已废弃（功能融合进商城 cashshop），0x174 槽位数据（RESP_OPEN/RESP_DATA）
// 不再下发；仅保留 RESP_ANIME_LOGIN：登录时服务端主动下发动漫皮肤覆盖（来源 char_appearance）。
namespace beauty {
    // 安全读取器：按 +0x0C 的"声明长度"做边界检查，不用 CInPacket::CanRead
    // （其 m_uDataLen 偏移在该 build 上不可靠，damageskin.cpp/cashshopwnd.cpp 同款约定）。
    struct Reader {
        CInPacket* p;
        explicit Reader(CInPacket* pPacket) : p(pPacket) {}
        unsigned short GetTotalLength() const {
            unsigned char* base = reinterpret_cast<unsigned char*>(p);
            return *reinterpret_cast<unsigned short*>(base + 0xC);
        }
        bool CanRead(size_t n) const {
            return p->GetOffset() + n <= GetTotalLength();
        }
        unsigned char Decode1() {
            if (!CanRead(1)) return 0;
            return p->Decode<unsigned char>();
        }
        int Decode4() {
            if (!CanRead(4)) return 0;
            return p->Decode<int>();
        }
    };

    static constexpr int kResp_AnimeLogin = 2;
    void HandleResponse(CInPacket* pPacket) {
        if (!pPacket) return;
        size_t entryOff = pPacket->GetOffset();
        pPacket->SetOffset(entryOff + 2);   // skip 2-byte opcode skip 2-byte opcode（与 PacketDispatcher 约定一致）
        Reader r(pPacket);
        if (r.CanRead(1)) {
            unsigned char respType = r.Decode1();
            // 仅保留登录下发动漫皮肤覆盖：美容院窗口已废弃，RESP_OPEN/RESP_DATA 不再下发。
            if (respType == kResp_AnimeLogin && r.CanRead(4)) {
                int overlay = r.Decode4();
                ApplyAnimeToPlayerAvatar(overlay);
            }
        }
    }
}

