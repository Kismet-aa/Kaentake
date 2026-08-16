#include "pch.h"
#include "hook.h"
#include "wvs/avatar.h"
#include "wvs/iteminfo.h"
#include "wvs/util.h"
#include "wvs/packet.h"
#include "ztl/ztl.h"
#include <map>
#include <excpt.h>
#include <cstdio>
#include <cstring>

#define AVATAR_OFFSET 0x88

// 动漫皮肤覆盖 ID（定义于本文件，美容院 beautyshop.cpp 已废弃、动漫皮肤逻辑迁入本文件）。
// 由 GetCharacterImgEntry hook 在“加载期”替换本机玩家帽子的 img，
// 不写回 AvatarLook 帽槽，因此服务器 updateCharLook 不会覆盖、也不会触发反作弊。
int g_nCurrentAnimeCapOverlay = 0;

// 应用/移除动漫皮肤到本机玩家：只设置覆盖 ID 并触发本地 Avatar 重建。
// animeId=0 表示移除覆盖。由商城“皮肤幻化”tab（cashshopwnd）应用/还原时调用，
// 以及登录时服务端主动下发（beauty::HandleResponse kResp_AnimeLogin）调用。
void ApplyAnimeToPlayerAvatar(int animeId) {
    g_nCurrentAnimeCapOverlay = animeId;
    // 触发本地 Avatar 重建（内部已做空指针与异常保护）
    RebuildLocalAvatar();
}

// 本地玩家加载标志：进入本机玩家 CAvatar 的 PrepareActionLayer 时置 true，退出时清 false。
// 仅用于标记“本机玩家”，驱动登录重新应用逻辑；替换门控已由 g_bAnimeOverlayActive 接管。
bool g_bLocalAvatarLoading = false;
// 动漫皮肤覆盖加载标志：仅在本机玩家(CUserLocal)的 CAvatar 加载期置位。
// 选人/预览界面本机玩家不在场，不置位，各角色显示自己服务端下发的动漫帽槽。
bool g_bAnimeOverlayActive = false;

// 动漫皮肤覆盖值 g_nCurrentAnimeCapOverlay 由服务端在登录时下发（kResp_AnimeLogin）或
// 美容院点“应用”时回写，来源为数据库 char_appearance，不再使用本地缓存文件，也不跟踪“重新登录”地址。


class CUser {
public:
    MEMBER_AT(CAvatar, AVATAR_OFFSET, m_CAvatar)

    inline int LoadLayer(Ztl_bstr_t bsUOL, int bLeft, USERLAYER& l, int* pnRepeatStartIndex) {
        return reinterpret_cast<int(__thiscall*)(CUser*, Ztl_bstr_t, int, USERLAYER&, int*)>(0x00941417)(this, bsUOL, bLeft, l, pnRepeatStartIndex);
    }
};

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

int __fastcall CItemInfo__IterateItemInfo_hook(CItemInfo* pThis, void* _EDX) {
    return CItemInfo__IterateItemInfo(pThis);
}


void UpdateItemEff(CUser* pUser) {
    if (!pUser) return;
    CAvatar* pAvatar = &pUser->m_CAvatar;
    if (!pAvatar->m_pCustomData) return; // m_pCustomData hijack m_bBlinking; native CAvatar 此字段为 0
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
// 加载期内 PrepareActionLayer_hook 会统一处理“帽槽临时写入”（含不戴帽子场景），
// 把帽槽 img 替换成动漫皮肤（未穿戴也强制显示）。
void RebuildLocalAvatar() {
    CAvatar* pAvatar = reinterpret_cast<CAvatar*>(GetLocalCAvatar());
    if (!pAvatar) return;
    __try {
        // 先清空已缓存动作层，确保下次 PrepareActionLayer 会下钻到 GetCharacterImgEntry 触发覆盖 hook
        CAvatar__ClearActionLayer(pAvatar, 0);
        // 应用后主动借道重绘一次本机角色：直接触发 CAvatar::PrepareActionLayer，
        // 等价于游戏自身“动一下”时所走的核心逻辑，使 anime 帽覆盖立即套用，无需手动移动。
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
    bool bLocal = (reinterpret_cast<uintptr_t>(pThis) == reinterpret_cast<uintptr_t>(GetLocalCAvatar()));
    // 动漫皮肤覆盖只套用在本机玩家(CUserLocal)的 CAvatar 上。
    // 选人/预览界面：本机玩家尚未创建(GetLocalCAvatar 为 null)，此时每个角色都应显示
    // 自己从服务端随外观下发的动漫帽槽(addCharEntry -> addCharLook(...,true) 已写入各自帽槽)，
    // 不能套用全局 g_nCurrentAnimeCapOverlay，否则会导致“同一账号下其他角色也显示本机皮肤”。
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
        CAvatar__PrepareActionLayer(pThis, a2, i, a4);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // 加载异常：吞掉，确保下方标志复位（不影响游戏继续运行）
    }
    g_bAnimeOverlayActive = false;
    if (bLocal) g_bLocalAvatarLoading = false;
    if (bTempSet) *pHat = nSavedHat; // 还原真实帽槽

    if (bLocal) {
        // 动漫皮肤覆盖由服务端在登录时主动下发（kResp_AnimeLogin，来源数据库 char_appearance），
        // 不再依赖本地缓存或客户端检测“重新登录”。此处仅刷新装备特效（伤害皮肤等）。
        void* pUserLocal = reinterpret_cast<char*>(pThis) - AVATAR_OFFSET;
        SafeUpdateItemEff(reinterpret_cast<CUser*>(pUserLocal));
    }
}

// 单一手术点（二）：GetCharacterImgEntry(this, pOut, a3) 的 a3 即装备 ID，
// 内部按 id 解析并加载 Character/Cap/xxx.img。本机玩家 + 帽子(100xxxx) + 动漫皮肤激活时，
// 把 a3 换成动漫皮肤帽子 ID，实现“未穿戴也强制显示该 img”。
void* __fastcall GetCharacterImgEntry_hook(void* pThis, void* _EDX, void* pOut, int a3) {
    if (g_bAnimeOverlayActive && a3 > 0 && (a3 / 10000) == 100 && g_nCurrentAnimeCapOverlay != 0) {
        // 诊断日志：确认 hook 命中且替换发生（区分“地址错 vs 逻辑错”）
        LOG_INFO("GetCharacterImgEntry_hook: hat %d -> anime %d (%s)", a3, g_nCurrentAnimeCapOverlay,
                 g_bLocalAvatarLoading ? "local" : "charselect/preview");
        a3 = g_nCurrentAnimeCapOverlay;
    }
    return CActionMan__GetCharacterImgEntry(pThis, pOut, a3);
}


void AttachItemEffectMod() {
    ATTACH_HOOK(CItemInfo__IterateItemInfo, CItemInfo__IterateItemInfo_hook);
    // 动漫皮肤：单一手术点——加载期替换帽槽 img，不再写回 AvatarLook 帽槽
    ATTACH_HOOK(CAvatar__PrepareActionLayer, CAvatar__PrepareActionLayer_hook);
    ATTACH_HOOK(CActionMan__GetCharacterImgEntry, GetCharacterImgEntry_hook);
}

// ===== 0x174 BEAUTY_RESULT 收包（PacketDispatcher 路由）=====
// 美容院独立窗口已废弃（功能融合进商城 cashshop），0x174 槽位数据（RESP_OPEN/RESP_DATA）
// 不再下发；仅保留 RESP_ANIME_LOGIN：登录时服务端主动下发动漫皮肤覆盖（来源 char_appearance）。
namespace beauty {
    // 安全读取器：按 +0x0C 的“声明长度”做边界检查，不用 CInPacket::CanRead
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
        pPacket->SetOffset(entryOff + 2);   // skip 2-byte opcode（与 PacketDispatcher 约定一致）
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
