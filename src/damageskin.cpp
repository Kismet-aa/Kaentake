// ============================================================
// damageskin.cpp ?? ????????Damage Skin????? + ????? + ????
//
// ????? shanghai-Client-v83 ???????? mod????????????????????
// IDA ????? exe???? shanghai ??????????????????????
//
// ?????Âß??????????????????????????????????????
//   * ????????????? hook CClientSocket::ProcessPacket??????????
//     PacketDispatcher.cpp ?? switch ?Ëü??????????????Ë∑????????
//   * ????????????????? CInPacket::Decode<T>() / COutPacket / ???
//     CClientSocket::GetInstance()->SendPacket()?????????????
//   * ???????????????? PatchJmp / Patch1 / PatchCall ??
//   * ??????????Ë∑???????????????????Gr2D ?????????????????????? 5910000??
//   * ? damageskin.h / damageskinpicker.cpp ???????????????????
//     file-scope??????????????
//
// ??????? PacketDispatcher ??????handler ??????? offset ????? opcode
// ????Peek2Public ?????????????? handler ?? SetOffset(GetOffset()+2)??
// ============================================================

#include "pch.h"
#include "hook.h"
#include "debug.h"
#include "wvs/packet.h"
#include "wvs/util.h"
#include <set>
#include "wvs/clientsocket.h"
#include "wvs/wnd.h"
#include "wvs/wndman.h"
#include "WzLib/IWzProperty.h"
#include "ztl/ztl.h"

#include <atomic>
#include <map>
#include <vector>
#include <unordered_map>
#include <string>
#include <cstdarg>
#include <cstdio>

// forward PickerLog to LOG_INFO so it is actually written to kaentake.log
#define PickerLog LOG_INFO

// ???Êé????????????????????Â∞??????????????????????????????????????????? hook ????
static void DSBtn_EnsureCreated();

namespace {

// ?????????CUIDamageSkinPicker ???????????line ~782????‰Ω?????????????????
// ????????????????????Ê∏???????????????????????????????????????????????????????
class CUIDamageSkinPicker;
void CloseDamageSkinPickerInstance();   // ??Ë¥???????????
void RefreshDamageSkinPicker();         // ????Êñ???????????????


// ---------------------------------------------------------------------------
// v83 ????????? IDA ???Ê§?
// ---------------------------------------------------------------------------

// Effect_HP ??? splice?????????? lColorType==0 ???bCriticalAttack ?Ë∞????/??????
static constexpr uintptr_t kSplice_Normal_Site = 0x00437DA2;
static constexpr uintptr_t kSplice_Crit_Site  = 0x00437D8C;
static constexpr uintptr_t kSplice_MergeRet    = 0x00437DB6;

// 0x00438166 ?? 6 ??? `jz 0x4382F6` ???????? Effect ????Ê§??ÂÜ?
// `jmp 0x4382F6 + nop`???? Effect_HP ?????????Ê§??? WZ ???? NoCri1/Effect????
static constexpr uintptr_t kPatch_SkipEffect_Site = 0x00438166;
static constexpr uintptr_t kPatch_SkipEffect_Tgt  = 0x004382F6;

// ???????Áú????? imm8????????? / blit Y Èî?? / ???????????????????
static constexpr uintptr_t kPatch_CanvasH_Addr   = 0x0043805F;
static constexpr uint8_t  kPatch_CanvasH_Val     = 0x7F;
static constexpr uintptr_t kPatch_BlitAnchor_Addr = 0x00438355;
static constexpr uint8_t  kPatch_BlitAnchor_Val  = 0x64;
static constexpr uintptr_t kPatch_ScreenOfs_Addr  = 0x004383F6;
static constexpr uint8_t  kPatch_ScreenOfs_Val   = 0xA6;

// Effect_Miss ???????? 6 ??? `mov eax,[esi+0x170]`???????????? NoRed0??
static constexpr uintptr_t kSplice_Miss_Site = 0x00438A51;
static constexpr uintptr_t kSplice_Miss_Ret  = 0x00438A57;

// CAnimationDisplayer ?? sprite ?????????? this??
static constexpr uintptr_t kOff_No0    = 0x170; // ???Â∞?
static constexpr uintptr_t kOff_No1    = 0x174; // ?????
static constexpr uintptr_t kOff_NoCri0 = 0x188; // ????Â∞?
static constexpr uintptr_t kOff_NoCri1 = 0x18C; // ??????

// _com_ptr_t::operator=(IUnknown*) ???? ???? AddRef + ??????? Release Êú????????
static auto SmartPtrAssign =
    reinterpret_cast<void(__thiscall*)(void* /*pDest*/, IUnknown* /*pSrc*/)>(0x004027BE);

// CMob::OnHit???????? char id ??????Âç?
static constexpr uintptr_t kAddr_CMob_OnHit         = 0x00668B83;
static constexpr uintptr_t kAddr_CUserLocal_Instance = 0x00BEBF98;
static constexpr uintptr_t kOff_UserLocal_CharId    = 1130 * 4; // 0x11A8

// ?????????????????????????Ë∑???????????????????????Ë∑????????
static constexpr uintptr_t kAddr_CWndMan_ProcessKey = 0x009E40F1;

// ???? CUIToolTip ??
static auto pTT_Ctor      = reinterpret_cast<void*(__thiscall*)(void*)>(0x008E49B5);
static auto pTT_Dtor      = reinterpret_cast<void(__thiscall*)(void*)>(0x008E6BA3);
static auto pTT_SetString = reinterpret_cast<void(__thiscall*)(void*, int, int, const char*)>(0x008E6E7D);
static auto pTT_Clear     = reinterpret_cast<void(__thiscall*)(void*)>(0x008E6E23);

// ????????????
typedef int(__cdecl* t_CUtilDlg_Notice)(ZXString<char>, const wchar_t*, void*, int, int);
static auto CUtilDlg_Notice = reinterpret_cast<t_CUtilDlg_Notice>(0x009929DD);
typedef int(__cdecl* t_CUtilDlg_YesNo)(ZXString<char>, const wchar_t*, void*, int, int);
static auto CUtilDlg_YesNo = reinterpret_cast<t_CUtilDlg_YesNo>(0x00992BFD);

// ???? / ??Êï?
static auto get_basic_font =
    reinterpret_cast<IWzFontPtr*(__cdecl*)(IWzFontPtr*, int)>(0x0098A707);
static auto play_ui_sound =
    reinterpret_cast<void(__cdecl*)(const wchar_t*)>(0x00989588);

// ESC ?????????Áë?? dailycheckin.cpp ????
static constexpr uintptr_t kAddr_CWvsContext_Instance = 0x00BE7918;
static constexpr uintptr_t kAddr_ProcessBasicUIKey   = 0x00A07431;
static void* GetWvsContext() { return *reinterpret_cast<void**>(kAddr_CWvsContext_Instance); }

// ZXString::Format??0x00437DFB ???? call ???
typedef void(__cdecl* t_ZXStringFormat)(ZXString<char>*, const char*, int);
static auto RealZXStringFormat = reinterpret_cast<t_ZXStringFormat>(0x00445B4B);

// ---------------------------------------------------------------------------
// ??????
// ---------------------------------------------------------------------------

struct DamageSkinProp {
    IWzPropertyPtr pNoRed0;
    IWzPropertyPtr pNoRed1;
    IWzPropertyPtr pNoCri0;
    IWzPropertyPtr pNoCri1;

    // ??? unit-damage ???Âç?NoCustom ???
    IWzPropertyPtr pNoCustomRed0;
    IWzPropertyPtr pNoCustomCri0;
    bool bHasCustom = false;

    // unit-damage ?????????????????? DLL ??????????
    void* pWrapNormal = nullptr;
    void* pWrapCrit   = nullptr;
};

std::map<int, DamageSkinProp> g_mDamageSkinProp;
std::vector<int>               g_vSkinIds;
int                            g_nDamageSkin = 0;

// ???????????? 0x175/0x176 ????????/????? hook ?????
static int  g_nSetFinalDamage   = 0;   // ??????????%?????????????????
static int  g_nSetBonusSkin     = 0;   // ?????????????? id??0=Êú?????
static int  g_nSetBonusPrevSkin = 0;   // ???????????????????????????
// ??????????????setId -> ??????Ë∑??????????????? 0x176 ??????Ë∑???
// ?? WZ ?? incSkillLevel ?????‰Ω?????SetItemInfo.cpp ?????Â©?????
static std::map<int, std::string> g_mSetSkillBonusText;
static std::map<int, bool> g_mSetEnabled;   // setId -> enabled (from server 0x176)

// ??????????????skillId -> ????????? 0x179 ?Ë∑????????????? ?????(+x)??
// ?????v83 ??? CUISkill::Draw ?? GetSkillLevel(??Êï? > sub_761690(????) ??? "(+x)"??
// ?????????????(updateSkill) + ?????????????? hook ??????? GetSkillLevel????????????? (+x)??
static std::map<int, int> g_mSetSkillLevelBonus;

// CSkillInfo::GetSkillLevel (0x7616F6)????Êï?????? = ???? + ???(?????)???? cap ?? maxLevel??
typedef int (__thiscall* fnGetSkillLevel)(void* pThis, const void* a2, int skillId, const void** a4);
static fnGetSkillLevel g_pOrigGetSkillLevel = (fnGetSkillLevel)0x7616F6;
// sub_4FB30C (0x4FB30C)??SKILLENTRY::GetMaxLevel??????Áú?????????????? cap????
typedef int (__thiscall* fnGetSkillMax)(const void* pSkill);
static fnGetSkillMax g_pGetSkillMax = (fnGetSkillMax)0x4FB30C;

static int __fastcall GetSkillLevel_hook(void* pThis, void* /*edx*/, const void* a2, int skillId, const void** a4) {
    int lvl = g_pOrigGetSkillLevel(pThis, a2, skillId, a4);
    auto it = g_mSetSkillLevelBonus.find(skillId);
    if (it != g_mSetSkillLevelBonus.end() && it->second > 0) {
        int newLvl = lvl + it->second;
        if (a4 && *a4) {
            int maxLvl = g_pGetSkillMax(*a4);
            if (maxLvl > 0 && newLvl > maxLvl) newLvl = maxLvl;
        }
        lvl = newLvl;
    }
    return lvl;
}

void SetActiveDamageSkin(int nID) { g_nDamageSkin = nID; }

// ??????
struct DamageSkinCatalogEntry {
    int       nID;
    long long llPrice;
};
std::vector<DamageSkinCatalogEntry> g_vShopCatalog;
std::vector<int>                    g_vOwnedSkins;
int                                 g_nLocalCharId = 0;
std::unordered_map<int, int>        g_mCharIdToSkin;

int GetSkinForChar(int nCharId) {
    auto it = g_mCharIdToSkin.find(nCharId);
    return it == g_mCharIdToSkin.end() ? 0 : it->second;
}
void SetSkinForChar(int nCharId, int nSkinId) {
    if (nSkinId == 0)
        g_mCharIdToSkin.erase(nCharId);
    else
        g_mCharIdToSkin[nCharId] = nSkinId;
}

// ?????????OnPacket_* ??????????RefreshDamageSkinPicker ?? picker ?Âç?
static void RefreshDamageSkinPicker();
static void AttachUnitDamageRendering();

// ---------------------------------------------------------------------------
// WZ ????
// ---------------------------------------------------------------------------

static bool g_bLoaded = false;

static void LoadDamageSkin() {
    if (g_bLoaded)
        return;
    g_bLoaded = true;

    Ztl_variant_t vEmpty;
    Ztl_variant_t vDamageSkin;
    HRESULT hr = S_OK;
    try {
        hr = get_rm()->raw_GetObject(
            const_cast<wchar_t*>(L"Effect/BasicEff.img/damageSkin"),
            vEmpty, vEmpty, &vDamageSkin);
    } catch (...) {
        return;
    }
    if (FAILED(hr) || vDamageSkin.vt != VT_UNKNOWN)
        return;

    IWzPropertyPtr pDamageSkin(vDamageSkin.GetUnknown(false, false));
    if (!pDamageSkin)
        return;

    IUnknownPtr pEnumUnknown;
    if (FAILED(pDamageSkin->get__NewEnum(&pEnumUnknown)))
        return;
    IEnumVARIANTPtr pEnum(pEnumUnknown);
    if (!pEnum)
        return;

    while (true) {
        VARIANT rgVar[1];
        ULONG uFetched = 0;
        if (FAILED(pEnum->Next(1, rgVar, &uFetched)) || uFetched == 0)
            break;
        if (rgVar[0].vt != VT_BSTR || !rgVar[0].bstrVal)
            continue;

        int nID = wcstol(rgVar[0].bstrVal, nullptr, 10);
        Ztl_variant_t vProp;
        if (FAILED(pDamageSkin->get_item(rgVar[0].bstrVal, &vProp)))
            continue;
        IWzPropertyPtr pProp(vProp.GetUnknown(false, false));
        if (!pProp)
            continue;

        DamageSkinProp prop;
        Ztl_variant_t vNoRed0, vNoRed1, vNoCri0, vNoCri1;
        if (SUCCEEDED(pProp->get_item(const_cast<wchar_t*>(L"NoRed0"), &vNoRed0)))
            prop.pNoRed0 = IWzPropertyPtr(vNoRed0.GetUnknown(false, false));
        if (SUCCEEDED(pProp->get_item(const_cast<wchar_t*>(L"NoRed1"), &vNoRed1)))
            prop.pNoRed1 = IWzPropertyPtr(vNoRed1.GetUnknown(false, false));
        if (SUCCEEDED(pProp->get_item(const_cast<wchar_t*>(L"NoCri0"), &vNoCri0)))
            prop.pNoCri0 = IWzPropertyPtr(vNoCri0.GetUnknown(false, false));
        if (SUCCEEDED(pProp->get_item(const_cast<wchar_t*>(L"NoCri1"), &vNoCri1)))
            prop.pNoCri1 = IWzPropertyPtr(vNoCri1.GetUnknown(false, false));

        // ??? unit-damage ???Âç????? NoCustom/customType == L"glUnit"??
        Ztl_variant_t vCustom;
        if (SUCCEEDED(pProp->get_item(const_cast<wchar_t*>(L"NoCustom"), &vCustom))) {
            IWzPropertyPtr pCustom(vCustom.GetUnknown(false, false));
            if (pCustom) {
                bool bIsGlUnit = false;
                Ztl_variant_t vType;
                if (SUCCEEDED(pCustom->get_item(const_cast<wchar_t*>(L"customType"), &vType)) &&
                    vType.vt == VT_BSTR && vType.bstrVal) {
                    bIsGlUnit = (wcscmp(vType.bstrVal, L"glUnit") == 0);
                }
                if (bIsGlUnit) {
                    Ztl_variant_t vCR0, vCC0;
                    if (SUCCEEDED(pCustom->get_item(const_cast<wchar_t*>(L"NoRed0"), &vCR0)))
                        prop.pNoCustomRed0 = IWzPropertyPtr(vCR0.GetUnknown(false, false));
                    if (SUCCEEDED(pCustom->get_item(const_cast<wchar_t*>(L"NoCri0"), &vCC0)))
                        prop.pNoCustomCri0 = IWzPropertyPtr(vCC0.GetUnknown(false, false));
                    prop.bHasCustom = prop.pNoCustomRed0 && prop.pNoCustomCri0;
                }
            }
        }

        if (prop.pNoRed0 && prop.pNoRed1 && prop.pNoCri0 && prop.pNoCri1) {
            g_mDamageSkinProp[nID] = prop;
            g_vSkinIds.push_back(nID);
        }
    }

    AttachUnitDamageRendering();
}

// ---------------------------------------------------------------------------
// ??? splice helper
// ---------------------------------------------------------------------------

struct SpritePair {
    IWzProperty* pLarge;
    IWzProperty* pSmall;
};

static inline SpritePair PickNormal(void* pDisp) {
    if (g_nDamageSkin != 0) {
        auto it = g_mDamageSkinProp.find(g_nDamageSkin);
        if (it != g_mDamageSkinProp.end()) {
            if (it->second.bHasCustom && it->second.pWrapNormal) {
                auto* w = static_cast<IWzProperty*>(it->second.pWrapNormal);
                return { w, w };
            }
            return { it->second.pNoRed1, it->second.pNoRed0 };
        }
    }
    auto fields = reinterpret_cast<char*>(pDisp);
    return {
        *reinterpret_cast<IWzProperty**>(fields + kOff_No1),
        *reinterpret_cast<IWzProperty**>(fields + kOff_No0),
    };
}

static inline SpritePair PickCrit(void* pDisp) {
    if (g_nDamageSkin != 0) {
        auto it = g_mDamageSkinProp.find(g_nDamageSkin);
        if (it != g_mDamageSkinProp.end()) {
            if (it->second.bHasCustom && it->second.pWrapCrit) {
                auto* w = static_cast<IWzProperty*>(it->second.pWrapCrit);
                return { w, w };
            }
            return { it->second.pNoCri1, it->second.pNoCri0 };
        }
    }
    auto fields = reinterpret_cast<char*>(pDisp);
    return {
        *reinterpret_cast<IWzProperty**>(fields + kOff_NoCri1),
        *reinterpret_cast<IWzProperty**>(fields + kOff_NoCri0),
    };
}

// ??????helper ??? unit wrapper ???‰Ω??Format hook ??????????
static volatile LONG g_bSpliceWrapperActive = 0;

static IWzProperty* __stdcall Normal_helper(void* pDisp, void* pVar18) {
    __try {
        LoadDamageSkin();
        SpritePair sp = PickNormal(pDisp);

        bool bIsWrapper = false;
        if (g_nDamageSkin != 0) {
            auto it = g_mDamageSkinProp.find(g_nDamageSkin);
            if (it != g_mDamageSkinProp.end() && it->second.bHasCustom &&
                sp.pSmall == it->second.pWrapNormal) {
                bIsWrapper = true;
            }
        }
        InterlockedExchange(&g_bSpliceWrapperActive, bIsWrapper ? 1 : 0);

        SmartPtrAssign(pVar18, sp.pLarge);
        return sp.pSmall;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        InterlockedExchange(&g_bSpliceWrapperActive, 0);
        return nullptr;
    }
}

static IWzProperty* __stdcall Crit_helper(void* pDisp, void* pVar18) {
    __try {
        LoadDamageSkin();
        SpritePair sp = PickCrit(pDisp);

        bool bIsWrapper = false;
        if (g_nDamageSkin != 0) {
            auto it = g_mDamageSkinProp.find(g_nDamageSkin);
            if (it != g_mDamageSkinProp.end() && it->second.bHasCustom &&
                sp.pSmall == it->second.pWrapCrit) {
                bIsWrapper = true;
            }
        }
        InterlockedExchange(&g_bSpliceWrapperActive, bIsWrapper ? 1 : 0);

        SmartPtrAssign(pVar18, sp.pLarge);
        return sp.pSmall;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        InterlockedExchange(&g_bSpliceWrapperActive, 0);
        return nullptr;
    }
}

static IWzProperty* __stdcall Miss_helper(void* pDisp) {
    __try {
        LoadDamageSkin();
        if (g_nDamageSkin != 0) {
            auto it = g_mDamageSkinProp.find(g_nDamageSkin);
            if (it != g_mDamageSkinProp.end() && it->second.pNoRed0)
                return it->second.pNoRed0;
        }
        return *reinterpret_cast<IWzProperty**>(
            reinterpret_cast<char*>(pDisp) + kOff_No0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

static void __declspec(naked) Normal_splice_hook() {
    __asm {
        lea     eax, [ ebp - 0x18 ]
        push    eax
        push    esi
        call    Normal_helper
        push    eax
        jmp     [ kSplice_MergeRet ]
    }
}

static void __declspec(naked) Crit_splice_hook() {
    __asm {
        lea     eax, [ ebp - 0x18 ]
        push    eax
        push    esi
        call    Crit_helper
        push    eax
        jmp     [ kSplice_MergeRet ]
    }
}

static void __declspec(naked) Miss_splice_hook() {
    __asm {
        push    esi
        call    Miss_helper
        jmp     [ kSplice_Miss_Ret ]
    }
}

// ---------------------------------------------------------------------------
// ??????
// ---------------------------------------------------------------------------

static void PatchSkipEffectBlock() {
    // 6 ??? jz rel32 -> jmp rel32 + nop??PatchJmp ÂÜ?5 ?????? 6 ???? nop??
    PatchJmp(kPatch_SkipEffect_Site, kPatch_SkipEffect_Tgt);
    Patch1(kPatch_SkipEffect_Site + 5, 0x90);
}

static void PatchDamageCanvas() {
    Patch1(kPatch_CanvasH_Addr,    kPatch_CanvasH_Val);
    Patch1(kPatch_BlitAnchor_Addr, kPatch_BlitAnchor_Val);
    Patch1(kPatch_ScreenOfs_Addr,  kPatch_ScreenOfs_Val);
}

// ---------------------------------------------------------------------------
// ???Á∫????????? ???????? COutPacket / CClientSocket
// ---------------------------------------------------------------------------

static void Send_DamageSkinApply(int nSkinId) {
    COutPacket p(0x110);
    p.Encode4(static_cast<unsigned int>(nSkinId));
    CClientSocket::GetInstance()->SendPacket(p);
}

static void Send_DamageSkinPurchase(int nSkinId) {
    COutPacket p(0x111);
    p.Encode4(static_cast<unsigned int>(nSkinId));
    CClientSocket::GetInstance()->SendPacket(p);
}

// ??? handlers??????? offset ???? opcode ?????????? 2 ????
static void OnPacket_Catalog(CInPacket* p) {
    p->SetOffset(p->GetOffset() + 2);
    uint16_t n = p->Decode<unsigned short>();
    g_vShopCatalog.clear();
    g_vShopCatalog.reserve(n);
    for (uint16_t i = 0; i < n; ++i) {
        DamageSkinCatalogEntry e;
        e.nID     = (int)p->Decode<unsigned int>();
        e.llPrice = (long long)p->Decode<unsigned long long>();
        g_vShopCatalog.push_back(e);
    }
    RefreshDamageSkinPicker();
}

static void OnPacket_Inventory(CInPacket* p) {
    p->SetOffset(p->GetOffset() + 2);
    int nActive = (int)p->Decode<unsigned int>();
    uint16_t n = p->Decode<unsigned short>();
    g_vOwnedSkins.clear();
    g_vOwnedSkins.reserve(n);
    for (uint16_t i = 0; i < n; ++i) {
        int sid = (int)p->Decode<unsigned int>();
        bool dup = false;
        for (int e : g_vOwnedSkins) if (e == sid) { dup = true; break; }
        if (!dup) g_vOwnedSkins.push_back(sid);
    }
    g_nDamageSkin = nActive;
    RefreshDamageSkinPicker();
}

static void OnPacket_Result(CInPacket* p) {
    p->SetOffset(p->GetOffset() + 2);
    uint8_t op = p->Decode<unsigned char>();
    uint8_t ok = p->Decode<unsigned char>();
    int sid    = (int)p->Decode<unsigned int>();
    (void)p->Decode<unsigned int>(); // mesos ??Âç?????????
    if (!ok)
        return;

    if (op == 1 /*apply*/) {
        g_nDamageSkin = sid;
        try {
            ZXString<char> zmsg("…À∫¶∆§∑Ù“—”¶”√");//Êê¥ÊóÇÊï§Èé¥ÊÑ?ÂßõÈçöÂ∫£ÊÆëÈéªÊÑÆ„Å?
            CUtilDlg_Notice(zmsg, nullptr, nullptr, 0, 0);
        } catch (...) {
        }
        // ??Ë¥???????????????????
        CloseDamageSkinPickerInstance();
    } else if (op == 2 /*purchase*/) {
        bool found = false;
        for (int id : g_vOwnedSkins)
            if (id == sid) { found = true; break; }
        if (!found)
            g_vOwnedSkins.push_back(sid);
        RefreshDamageSkinPicker();
    }
}

static void OnPacket_Broadcast(CInPacket* p) {
    p->SetOffset(p->GetOffset() + 2);
    int charId = (int)p->Decode<unsigned int>();
    int skinId = (int)p->Decode<unsigned int>();
    SetSkinForChar(charId, skinId);
    if (charId == g_nLocalCharId)
        g_nDamageSkin = skinId;
}

// ---------------------------------------------------------------------------
// ??????????0x175 ???????%+?????0x176 ???????
// ---------------------------------------------------------------------------

// ????short???? + ??????????????????? writeString / ????? EncodeStr ??????
// ????????????????????? GBK???????????? DrawTextA ?????
static std::string DecodePacketStr(CInPacket* p) {
    uint16_t n = p->Decode<unsigned short>();
    if (n == 0) return std::string();
    // Total data length lives at offset 0xC (same as beautyshop's GetTotalLength).
    // CInPacket::m_uDataLen used by CanRead() can sit at a wrong offset and reject valid
    // strings, so clamp against the proven 0xC length instead of relying on CanRead().
    unsigned char* base = reinterpret_cast<unsigned char*>(p);
    unsigned short totalLen = *reinterpret_cast<unsigned short*>(base + 0xC);
    size_t avail = (p->GetOffset() > totalLen) ? 0 : (size_t)(totalLen - p->GetOffset());
    if (n > avail) n = (uint16_t)avail;
    if (n == 0) return std::string();
    const unsigned char* pBuf = p->CurrentPublic();
    std::string s(reinterpret_cast<const char*>(pBuf), n);
    p->SetOffset(p->GetOffset() + n);
    return s;
}

// 0x175?????????%?????????????????????+ ????????????????
// skinId!=0 ?????????????skinId==0 ????????????????????????
static void OnPacket_SetFinalDamageBonus(CInPacket* p) {
    p->SetOffset(p->GetOffset() + 2);
    g_nSetFinalDamage = (int)p->Decode<unsigned short>();   // +x%
    int skinId = (int)p->Decode<unsigned int>();           // ?????? id??0=??????
    if (skinId != 0) {
        if (g_nSetBonusSkin == 0)
            g_nSetBonusPrevSkin = g_nDamageSkin;            // ?????????????
        g_nSetBonusSkin = skinId;
        g_nDamageSkin   = skinId;                            // ??????????
        PickerLog("[SetItem] finalDmg=%d skin=%d", g_nSetFinalDamage, skinId);
    } else if (g_nSetBonusSkin != 0) {
        g_nSetBonusSkin = 0;
        g_nDamageSkin   = g_nSetBonusPrevSkin;              // ???????????
        PickerLog("[SetItem] finalDmg reset, skin restored=%d", g_nSetBonusPrevSkin);
    }
}

    // 0x176?????????????????????? setId ?Ë∑????????????????
    // ???? g_mSetSkillBonusText??setId -> ???????
    // ????? SetItemInfo.cpp ?? setpanel::Draw ?? incSkillLevel ?????Â©?????
static void OnPacket_SetItemSkillBonus(CInPacket* p) {
    p->SetOffset(p->GetOffset() + 2);
    unsigned char mode = p->Decode<unsigned char>();
    if (mode == 1) {
        int setId = (int)p->Decode<unsigned int>();
        int enabled = (int)p->Decode<unsigned char>();
        std::string text = DecodePacketStr(p);
        if (enabled) {
            g_mSetEnabled[setId] = true;
            if (!text.empty()) g_mSetSkillBonusText[setId] = std::move(text);
            else g_mSetSkillBonusText.erase(setId);
        } else {
            g_mSetEnabled[setId] = false;
            g_mSetSkillBonusText.erase(setId);
        }
        SetItem_RedrawActivePanel();
        return;
    }
    uint16_t nSets = p->Decode<unsigned short>();
    g_mSetSkillBonusText.clear();
    g_mSetEnabled.clear();
    for (uint16_t i = 0; i < nSets; ++i) {
        int setId = (int)p->Decode<unsigned int>();
        int enabled = (int)p->Decode<unsigned char>();
        std::string text = DecodePacketStr(p);
        PickerLog("[SetItem] skillBonus(set) setId=%d enabled=%d text=%s", setId, enabled, text.c_str());
        if (enabled) {
        if (!text.empty())
            g_mSetSkillBonusText[setId] = std::move(text);
        }
    }
    PickerLog("[SetItem] skillBonus sets=%d", (int)nSets);
    SetItem_RedrawActivePanel();
}

// 0x179????????????????????????Ë∑? Map<skillId, ?????>??????????Áú??????? (+x)??
static void OnPacket_SetSkillBonus(CInPacket* p) {
    p->SetOffset(p->GetOffset() + 2);   // skip opcode
    uint16_t nSkills = p->Decode<unsigned short>();
    g_mSetSkillLevelBonus.clear();
    for (uint16_t i = 0; i < nSkills; ++i) {
        int skillId = (int)p->Decode<unsigned int>();
        int bonus = (int)p->Decode<unsigned short>();
        if (skillId != 0 && bonus > 0)
            g_mSetSkillLevelBonus[skillId] = bonus;
    }
    PickerLog("[SetItem] skillBonus skills=%d", (int)nSkills);
}

// ---------------------------------------------------------------------------
// CMob::OnHit ???? ?? g_nDamageSkin ????????????????
// ---------------------------------------------------------------------------

typedef void(__thiscall* t_CMob_OnHit)(
    void*, unsigned int, int, int, int, int, int, int, int,
    int, int, int, int, int);
static t_CMob_OnHit CMob_OnHit_orig =
    reinterpret_cast<t_CMob_OnHit>(kAddr_CMob_OnHit);

static int ReadLocalCharId() {
    auto pUser = *reinterpret_cast<char**>(kAddr_CUserLocal_Instance);
    if (!pUser)
        return 0;
    __try {
        return *reinterpret_cast<int*>(pUser + kOff_UserLocal_CharId);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static void __fastcall CMob_OnHit_hook(
    void* pThis, void* /*edx*/,
    unsigned int attackerCid,
    int a3, int a4, int a5, int a6, int a7, int a8, int a9, int a10,
    int a11, int a12, int a13, int a14)
{
    int saved = g_nDamageSkin;
    int localId = ReadLocalCharId();
    if (localId)
        g_nLocalCharId = localId;

    // ÈèàÓÑÄÊπ¥Èêú‚ïÅÓÜçÈë∑ÓÅÑÁπÅÈê®Âã?Êø?ÁÄπÁ?πÁ¥∞Èê©Â≠òÂ∏¥Êµ£Ë∑®Ê??g_nDamageSkinÈîõÂ±ΩÁï†ÈèÑÓàõÊπ∞Èç¶ÊâÆÊïìÈèÅÂ†¢ÊØäÈë?
    // ÈîõÂ†¢Êï±Êê¥ÊóÇÊï§ÁºÅÊí¥ÁÅ?x172/Èë≥Â±ΩÂØ?x171/ÊøÇÊ?ÑÓ??x175 ÁºÅÂ≠òÂß¢ÈîõÂ§õÁ¥ùÊ∂ìÂ∂àÓõ¶Èèå?g_mCharIdToSkin Áêõ„Ñ£‚Ç?
    // ÈçöÔπÄÂû?Êê¥ÊóÇÊï§ÈèÇÊâ?ÊØäÈë≤„ÇÖÊÇóÈîõÂ≤É„ÄÉÈñ≤Â±ºÁ≤õÈèÑÓàõÊ£?Èê?ÓÜøÂÅÜÈîõÂ±ºÁ¨ÖÂ®Ü‚ÑÉÊïæÈçëË?≥Á¥∞Èé??g_nDamageSkin ÁëïÂóôÊ¥äÈç•ÁÇ¥Ê£´Èê?ÓÜøÂÅÜÈî??
    // ËπáÂë¥„ÄèÈñ≤Â∂á‚îõÁëÅÂë≠Óò?ÁëôÔπÄÂΩÇÈ™ûÊåéÊå±ÈéµÂ∂áÊïìÈèÅÂ†?Á¥ôÈçóÊñ•‚Ç¨ÊªÉÁ∞≤Èê?„Ñ•ÊÇóÈóá‚Ç¨Èñ≤Â∂á‚îõÁîØËóâÁìôÈéµÂ∂áÊïìÈèÅÂ†ö‚Ç¨ÊøàÊÆëBUGÈîõÂ?à‚??
    // Êù©ÊªÖ‚ñºÈèÄËØ≤ÂöÆÈë∞ÂíÉÁ¥∞Êµ£Ë∑®Êï§ÈèàÂ∂ÖÂßüÈç£„Ñ•ÁÆçÈéæÓÖ°ÁπÉÈèâ„ÉßÊÆëÈê?ÓÜøÂÅÜÈîõÂùì_mCharIdToSkinÈîõÂ?à‚??
    if ((int)attackerCid != g_nLocalCharId) {
        g_nDamageSkin = GetSkinForChar((int)attackerCid);
    }

    CMob_OnHit_orig(pThis, attackerCid, a3, a4, a5, a6, a7, a8, a9, a10,
                    a11, a12, a13, a14);
    g_nDamageSkin = saved;
}

// ---------------------------------------------------------------------------
// unit-damage ?????NoCustom??
// ---------------------------------------------------------------------------

class CUnitPropertyWrapper : public IWzProperty {
public:
    CUnitPropertyWrapper(int nSkinId, bool bCrit)
        : m_nSkinId(nSkinId), m_bCrit(bCrit) { m_nRef.store(1); }

    HRESULT __stdcall QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown ||
            riid == __uuidof(IWzSerialize) ||
            riid == __uuidof(IWzProperty)) {
            *ppv = static_cast<IWzProperty*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG __stdcall AddRef() override { return (ULONG)(++m_nRef); }
    ULONG __stdcall Release() override {
        long n = --m_nRef;
        if (n <= 0) { m_nRef.store(1); n = 1; }
        return (ULONG)n;
    }

    HRESULT __stdcall get_persistentUOL(BSTR*) override { return E_NOTIMPL; }
    HRESULT __stdcall raw_Serialize(IWzArchive*) override { return E_NOTIMPL; }

    HRESULT __stdcall get_item(BSTR sPath, VARIANT* pvValue) override {
        __try {
            return DoResolve(m_nSkinId, m_bCrit, sPath, pvValue);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            if (pvValue) VariantInit(pvValue);
            return E_FAIL;
        }
    }
    HRESULT __stdcall put_item(BSTR, VARIANT) override { return E_NOTIMPL; }
    HRESULT __stdcall get__NewEnum(IUnknown**) override { return E_NOTIMPL; }
    HRESULT __stdcall get_count(unsigned int* p) override {
        if (p) *p = 0;
        return S_OK;
    }
    HRESULT __stdcall raw_Add(BSTR, VARIANT, VARIANT) override { return E_NOTIMPL; }
    HRESULT __stdcall raw_Remove(BSTR) override { return E_NOTIMPL; }
    HRESULT __stdcall raw_Import(BSTR) override { return E_NOTIMPL; }

private:
    static HRESULT DoResolve(int nSkinId, bool bCrit, BSTR sPath, VARIANT* pvValue) {
        if (!pvValue) return E_POINTER;
        VariantInit(pvValue);
        if (!sPath) return E_INVALIDARG;

        const wchar_t* sheet = bCrit ? L"NoCri0" : L"NoRed0";
        wchar_t uol[192];

        if (sPath[0] == L'1' && sPath[1] >= L'0' && sPath[1] <= L'3' && sPath[2] == 0) {
            _snwprintf_s(uol, _countof(uol), _TRUNCATE,
                L"Effect/BasicEff.img/damageSkin/%d/NoCustom/%ls/%c",
                nSkinId, sheet, (wchar_t)sPath[1]);
        } else {
            _snwprintf_s(uol, _countof(uol), _TRUNCATE,
                L"Effect/BasicEff.img/damageSkin/%d/%ls/%ls",
                nSkinId, sheet, (const wchar_t*)sPath);
        }

        Ztl_variant_t vEmpty;
        Ztl_variant_t vResult;
        HRESULT hr = get_rm()->raw_GetObject(uol, vEmpty, vEmpty, &vResult);
        if (FAILED(hr) || vResult.vt != VT_UNKNOWN || !vResult.punkVal)
            return E_FAIL;

        pvValue->vt = vResult.vt;
        pvValue->punkVal = vResult.punkVal;
        vResult.vt = VT_EMPTY;
        vResult.punkVal = nullptr;
        return S_OK;
    }

    int m_nSkinId;
    bool m_bCrit;
    std::atomic<long> m_nRef;
};

static void BuildUnitWrappers() {
    for (auto& kv : g_mDamageSkinProp) {
        DamageSkinProp& prop = kv.second;
        if (!prop.bHasCustom) continue;
        if (prop.pWrapNormal || prop.pWrapCrit) continue;
        prop.pWrapNormal = new CUnitPropertyWrapper(kv.first, false);
        prop.pWrapCrit   = new CUnitPropertyWrapper(kv.first, true);
    }
}

static bool ShouldRenderUnit(int damage) {
    if (damage < 1000) return false;
    if (g_nDamageSkin == 0) return false;
    auto it = g_mDamageSkinProp.find(g_nDamageSkin);
    return it != g_mDamageSkinProp.end() && it->second.bHasCustom;
}

static void FormatUnitDamage(long long damage, char* out, size_t cap) {
    long long abs = damage < 0 ? -damage : damage;
    char unitByte = 0;
    long long divisor = 1;
    if (abs >= 1000000000LL)      { unitByte = '='; divisor = 1000000000LL; }
    else if (abs >= 1000000LL)    { unitByte = '<'; divisor = 1000000LL; }
    else                          { unitByte = ';'; divisor = 1000LL; }

    long long whole     = abs / divisor;
    long long remainder = abs - whole * divisor;
    long long tenths    = (remainder * 10) / divisor;

    if (tenths == 0)
        _snprintf_s(out, cap, _TRUNCATE, "%lld%c", whole, unitByte);
    else
        _snprintf_s(out, cap, _TRUNCATE, "%lld:%lld%c", whole, tenths, unitByte);
}

static bool OverwriteZXString(ZXString<char>* pZStr, const char* newStr) {
    if (!pZStr) return false;
    char* pBuf = *reinterpret_cast<char**>(pZStr);
    if (!pBuf) return false;
    int* pCap     = reinterpret_cast<int*>(pBuf - 8);
    int* pByteLen = reinterpret_cast<int*>(pBuf - 4);
    int  newLen   = (int)strlen(newStr);
    if (newLen + 1 > *pCap) return false;
    memcpy(pBuf, newStr, newLen + 1);
    *pByteLen = newLen;
    return true;
}

static void __cdecl ZXStringFormat_hook(ZXString<char>* pRet, const char* fmt, int damage) {
    LONG bWrapperActive = InterlockedExchange(&g_bSpliceWrapperActive, 0);

    __try {
        RealZXStringFormat(pRet, fmt, damage);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }

    if (!bWrapperActive) return;

    __try {
        if (!ShouldRenderUnit(damage)) return;
        char unitStr[32];
        FormatUnitDamage((long long)damage, unitStr, sizeof(unitStr));
        OverwriteZXString(pRet, unitStr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static void PatchEffectHPFormatCall() {
    PatchCall(0x00437DFB, &ZXStringFormat_hook);
}

static void AttachUnitDamageRendering() {
    BuildUnitWrappers();
    PatchEffectHPFormatCall();
}

// ===========================================================================
// ????? UI??CUIDamageSkinPicker??
// ===========================================================================

static constexpr int kWndW = 430;
static constexpr int kWndH = 360;

static constexpr int kGridW      = 40;
static constexpr int kGridH      = 44;
static constexpr int kGridPerPage = 9;

// ?????????????????????Ê¢??????????????????????Â∞??Êñ??????
static constexpr int kDefaultDamageSkinId = 208;

static constexpr int kMyGrid[9][2] = {   // ????Ê†?????????????
    {232, 150}, {299, 150}, {367, 150},
    {232, 199}, {300, 199}, {367, 199},
    {232, 248}, {299, 248}, {367, 248},
};
static constexpr int kShopGrid[9][2] = { // ???????????????
    { 23, 150}, { 91, 150}, {157, 150},
    { 23, 199}, { 91, 199}, {157, 199},
    { 23, 248}, { 91, 248}, {157, 248},
};

static int s_iColorDist(unsigned c) {
    int r = (c >> 16) & 0xFF;
    int g = (c >> 8)  & 0xFF;
    int b =  c        & 0xFF;
    return r * r + g * g + b * b;
}

static IWzFontPtr g_pBlackFont;
static bool       g_bBlackFontTried = false;

static IWzFont* GetBlackFont() {
    if (g_bBlackFontTried) return g_pBlackFont;
    g_bBlackFontTried = true;

    try {
        PcCreateObject<IWzFontPtr>(L"GDIFont", g_pBlackFont, nullptr);
        if (g_pBlackFont) {
            g_pBlackFont->Create(Ztl_bstr_t(L"Dotum"), 12, 0xFF000000, Ztl_variant_t());
            int col = g_pBlackFont->Getcolor();
            if ((col & 0xFFFFFF) == 0x000000) return g_pBlackFont;
            g_pBlackFont = nullptr;
        }
    } catch (...) {
        g_pBlackFont = nullptr;
    }

    int bestIdx = -1;
    int bestDist = INT_MAX;
    for (int i = 0; i < 10; ++i) {
        try {
            IWzFontPtr f;
            get_basic_font(std::addressof(f), i);
            if (!f) continue;
            int col = f->Getcolor();
            int d = s_iColorDist((unsigned)col);
            if (d < bestDist) {
                bestDist = d;
                bestIdx = i;
                g_pBlackFont = f;
            }
        } catch (...) {}
    }
    return g_pBlackFont;
}

class CUIDamageSkinPicker : public CWnd {
public:
    inline static CUIDamageSkinPicker* ms_pInstance = nullptr;
    inline static CRTTI ms_RTTI{&ms_RTTI_CWnd};

    virtual const CRTTI* GetRTTI() const override { return &ms_RTTI; }
    virtual int IsKindOf(const CRTTI* p) const override { return ms_RTTI.IsKindOf(p); }

    CUIDamageSkinPicker();
    virtual ~CUIDamageSkinPicker() override;

    virtual void Draw(const RECT* pRect) override;
    virtual void OnMouseButton(unsigned int msg, unsigned int wParam, int rx, int ry) override;
    virtual int  OnMouseMove(int rx, int ry) override;
    virtual int  OnMouseWheel(int rx, int ry, int nWheel) override;
    virtual int  OnSetFocus(int bFocus) override;
    virtual void OnKey(unsigned int wParam, unsigned int lParam) override;
    virtual void OnDestroy() override;
    virtual void Update() override { InvalidateRect(nullptr); }

    bool HandleKey(int vk);
    int  InputFocus() const { return m_nInputFocus; }
    void RefreshLists();

private:
    static IWzCanvasPtr LoadSprite(const wchar_t* sPath);
    static void BlitAt(IWzCanvasPtr pCanvas, IWzCanvasPtr pSprite, int x, int y);

    void LoadSprites();
    void ComputeHitRects();

    void DrawPreview(IWzCanvasPtr pCanvas);
    void DrawSkinGrid(IWzCanvasPtr pCanvas, const int (*cells)[2],
                      const std::vector<int>& list, int scroll, int selected);
    int  HitTestGrid(const int (*cells)[2], int rx, int ry);
    int  ConfirmBuy(int id);
    void DrawText(IWzCanvasPtr pCanvas, int x, int y, const wchar_t* text);

    IWzCanvasPtr m_pBg;
    IWzCanvasPtr m_pBtClose[4];
    IWzCanvasPtr m_pBtApply[4];
    IWzCanvasPtr m_pBtPurchase[4];
    IWzCanvasPtr m_pBtGo[4];
    IWzCanvasPtr m_pPagePrev[3];
    IWzCanvasPtr m_pPageNext[3];
    IWzCanvasPtr m_pPagePrevD;
    IWzCanvasPtr m_pPageNextD;
    IWzCanvasPtr m_pPreviewBg[3];
    int m_nPreviewBg = 0;
    IWzCanvasPtr m_pCheck[2];
    IWzCanvasPtr m_pMesoIcon;
    bool m_bShowCrit = false;

    std::vector<int> m_vMyList;
    std::vector<int> m_vShopList;
    int m_nMyScroll = 0;
    int m_nMySel = -1;
    int m_nShopScroll = 0;
    int m_nShopSel = -1;
    int m_nPreviewSide = 0;
    int m_nShopHoverCell = -1;
    int m_nMyHoverCell = -1;
    int m_nLastHoverSide = -1;
    int m_nLastHoverCell = -1;
    int m_nMouseX = 0, m_nMouseY = 0;
    int m_nDownSide = -1, m_nDownIdx = -1;   // ??????????????????(?????????????/????)
    DWORD m_dwLastRClickTick = 0;            // ?????????????????(GetTickCount)

    RECT m_rcClose, m_rcApply, m_rcPurchase, m_rcMyGo, m_rcShopGo;
    RECT m_rcMyPrev, m_rcMyNext, m_rcShopPrev, m_rcShopNext;
    RECT m_rcMyList, m_rcShopList, m_rcPreview;
    RECT m_rcPrevBgArrow, m_rcNextBgArrow, m_rcCheck;
    RECT m_rcMyCustomCheck, m_rcShopCustomCheck;
    bool m_bMyCustomFilter = false;
    bool m_bShopCustomFilter = false;
    RECT m_rcTitleBar;

    RECT m_rcMyPageText, m_rcShopPageText, m_rcMyPageInput, m_rcShopPageInput;
    std::wstring m_sMyInput, m_sShopInput;
    int m_nInputFocus = 0;

    int m_nPressedBtn = 0;
    int m_nHoveredBtn = 0;
    bool m_bDragging = false;
    int m_nDragAnchorX = 0, m_nDragAnchorY = 0;

    alignas(8) unsigned char m_ttBuf[0x600];
    bool m_bTtInit = false;
    int  m_nTtShownCell = -1;

    int m_nWndX = 0, m_nWndY = 0;

    void EnsureTooltip();
    void TooltipShow(int screenX, int screenY, const char* text);
    void TooltipHide();
};

IWzCanvasPtr CUIDamageSkinPicker::LoadSprite(const wchar_t* sPath) {
    IWzCanvasPtr pCanvas;
    try {
        pCanvas = get_unknown(get_rm()->GetObjectA(const_cast<wchar_t*>(sPath)));
    } catch (...) {}
    return pCanvas;
}

void CUIDamageSkinPicker::BlitAt(IWzCanvasPtr pCanvas, IWzCanvasPtr pSprite, int x, int y) {
    if (!pCanvas || !pSprite) return;
    pCanvas->CopyEx(x, y, pSprite, CANVAS_ALPHATYPE::CA_REMOVEALPHA, 0, 0, 0, 0, 0, 0);
}

void CUIDamageSkinPicker::LoadSprites() {
    m_pBg        = LoadSprite(L"UI/UIWindow.img/DamageSkin/backgrnd");
    m_pBtClose[0] = LoadSprite(L"UI/UIWindow.img/DamageSkin/BtClose/normal/0");
    m_pBtClose[1] = LoadSprite(L"UI/UIWindow.img/DamageSkin/BtClose/pressed/0");
    m_pBtClose[2] = LoadSprite(L"UI/UIWindow.img/DamageSkin/BtClose/disabled/0");
    m_pBtClose[3] = LoadSprite(L"UI/UIWindow.img/DamageSkin/BtClose/mouseOver/0");
    m_pBtApply[0] = LoadSprite(L"UI/UIWindow.img/DamageSkin/BtApply/normal/0");
    m_pBtApply[1] = LoadSprite(L"UI/UIWindow.img/DamageSkin/BtApply/pressed/0");
    m_pBtApply[2] = LoadSprite(L"UI/UIWindow.img/DamageSkin/BtApply/disabled/0");
    m_pBtApply[3] = LoadSprite(L"UI/UIWindow.img/DamageSkin/BtApply/mouseOver/0");
    m_pBtPurchase[0] = LoadSprite(L"UI/UIWindow.img/DamageSkin/BtBuy/normal/0");
    m_pBtPurchase[1] = LoadSprite(L"UI/UIWindow.img/DamageSkin/BtBuy/pressed/0");
    m_pBtPurchase[2] = LoadSprite(L"UI/UIWindow.img/DamageSkin/BtBuy/disabled/0");
    m_pBtPurchase[3] = LoadSprite(L"UI/UIWindow.img/DamageSkin/BtBuy/mouseOver/0");
    m_pBtGo[0] = LoadSprite(L"UI/UIWindow.img/DamageSkin/BtGo/normal/0");
    m_pBtGo[1] = LoadSprite(L"UI/UIWindow.img/DamageSkin/BtGo/pressed/0");
    m_pBtGo[2] = LoadSprite(L"UI/UIWindow.img/DamageSkin/BtGo/disabled/0");
    m_pBtGo[3] = LoadSprite(L"UI/UIWindow.img/DamageSkin/BtGo/mouseOver/0");
    m_pPagePrev[0] = LoadSprite(L"UI/UIWindow.img/DamageSkin/PageArrow/enabled/prev0");
    m_pPagePrev[1] = LoadSprite(L"UI/UIWindow.img/DamageSkin/PageArrow/enabled/prev1");
    m_pPagePrev[2] = LoadSprite(L"UI/UIWindow.img/DamageSkin/PageArrow/enabled/prev2");
    m_pPageNext[0] = LoadSprite(L"UI/UIWindow.img/DamageSkin/PageArrow/enabled/next0");
    m_pPageNext[1] = LoadSprite(L"UI/UIWindow.img/DamageSkin/PageArrow/enabled/next1");
    m_pPageNext[2] = LoadSprite(L"UI/UIWindow.img/DamageSkin/PageArrow/enabled/next2");
    m_pPagePrevD = LoadSprite(L"UI/UIWindow.img/DamageSkin/PageArrow/disabled/prev");
    m_pPageNextD = LoadSprite(L"UI/UIWindow.img/DamageSkin/PageArrow/disabled/next");
    m_pPreviewBg[0] = LoadSprite(L"UI/UIWindow.img/DamageSkin/PreviewBackground/0");
    m_pPreviewBg[1] = LoadSprite(L"UI/UIWindow.img/DamageSkin/PreviewBackground/1");
    m_pPreviewBg[2] = LoadSprite(L"UI/UIWindow.img/DamageSkin/PreviewBackground/2");
    m_pCheck[0] = LoadSprite(L"UI/UIWindow.img/DamageSkin/check0");
    m_pCheck[1] = LoadSprite(L"UI/UIWindow.img/DamageSkin/check1");
    m_pMesoIcon = LoadSprite(L"UI/UIWindow.img/Shop/meso");
}

void CUIDamageSkinPicker::ComputeHitRects() {
    m_rcTitleBar  = { 0, 0, kWndW - 20, 28 };
    m_rcClose     = { 411, 9, 411 + 12, 9 + 12 };
    m_rcPreview   = { 22, 70, 408, 170 };
    m_rcPrevBgArrow = { 169, 37, 169 + 13, 37 + 15 };
    m_rcNextBgArrow = { 251, 37, 251 + 13, 37 + 15 };
    m_rcCheck       = { 45, 41, 45 + 14, 41 + 14 };
    m_rcMyCustomCheck   = { 404, 311, 416, 323 };   // ?????(??)
    m_rcShopCustomCheck = { 192, 311, 204, 323 };   // ???(??)
    m_rcMyList    = { 225, 150, 408, 290 };         // ?????(??)
    m_rcShopList  = { 17, 150, 210, 290 };          // ???(??)
    m_rcMyPrev    = { 297, 311, 297 + 13, 311 + 15 };
    m_rcMyNext    = { 356, 311, 356 + 13, 311 + 15 };
    m_rcMyGo      = { 219, 330, 219 + 31, 330 + 17 };
    m_rcApply     = { 311, 330, 311 + 44, 330 + 16 };
    m_rcShopPrev  = {  85, 311,  85 + 13, 311 + 15 };
    m_rcShopNext  = { 146, 311, 146 + 13, 311 + 15 };
    m_rcShopGo    = {  10, 330,  10 + 31, 330 + 17 };
    m_rcPurchase  = { 100, 330, 100 + 44, 330 + 16 };

    m_rcMyPageText   = { 309, 312, 309 + 24, 312 + 14 };
    m_rcShopPageText = { 101, 312, 101 + 24, 312 + 14 };
    m_rcMyPageInput   = { 224, 312, 224 + 28, 312 + 14 };
    m_rcShopPageInput = {  16, 312,  16 + 28, 312 + 14 };
}

CUIDamageSkinPicker::CUIDamageSkinPicker()
    : m_nPreviewBg(0), m_bShowCrit(false),
      m_nMyScroll(0), m_nMySel(-1),
      m_nShopScroll(0), m_nShopSel(-1),
      m_nPreviewSide(0), m_nShopHoverCell(-1), m_nMouseX(0), m_nMouseY(0),
      m_nInputFocus(0), m_nPressedBtn(0), m_nHoveredBtn(0),
      m_bDragging(false), m_nDragAnchorX(0), m_nDragAnchorY(0),
      m_bTtInit(false), m_nTtShownCell(-1), m_nWndX(0), m_nWndY(0), m_nDownSide(-1), m_nDownIdx(-1)
{
    ms_pInstance = this;
    memset(m_ttBuf, 0, sizeof(m_ttBuf));

    int x = (get_screen_width()  - kWndW) / 2;
    int y = (get_screen_height() - kWndH) / 2;
    m_nWndX = x; m_nWndY = y;
    CWnd::CreateWnd(this, x, y, kWndW, kWndH, 10, 1, nullptr, 1);

    play_ui_sound(L"MenuUp");
    LoadSprites();
    ComputeHitRects();
    LoadDamageSkin();
    RefreshLists();

    if (g_nDamageSkin != 0) {
        for (size_t i = 0; i < m_vMyList.size(); ++i)
            if (m_vMyList[i] == g_nDamageSkin) { m_nMySel = (int)i; break; }
    }
    if (m_nMySel < 0 && !m_vMyList.empty())
        m_nMySel = 0;   // ?????Ê¢????(?????????,?????),??? APPLY ????????
}

int CUIDamageSkinPicker::ConfirmBuy(int id) {
    bool alreadyOwned = false;
    for (int oid : g_vOwnedSkins)
        if (oid == id) { alreadyOwned = true; break; }
    if (alreadyOwned) {
        TooltipHide();
        play_ui_sound(L"BtMouseClick");
        ZXString<char> zmsg("ƒ„“—”µ”–’‚∏ˆ∆§∑Ù");
        try { CUtilDlg_Notice(zmsg, nullptr, nullptr, 0, 0); } catch (...) {}
        return 0;
    }

    long long price = 10000000LL;
    for (const auto& e : g_vShopCatalog)
        if (e.nID == id) { price = e.llPrice; break; }

    char priceStr[32]; char digits[24];
    int n = 0;
    long long tmp = price <= 0 ? 0 : price;
    if (tmp == 0) digits[n++] = '0';
    while (tmp > 0 && n < 23) { digits[n++] = (char)('0' + (tmp % 10)); tmp /= 10; }
    int w = 0;
    for (int k = 0; k < n && w < 30; ++k) {
        priceStr[w++] = digits[n - 1 - k];
        int left = n - 1 - k;
        if (left > 0 && left % 3 == 0 && w < 30) priceStr[w++] = ',';
    }
    priceStr[w] = 0;

    char msg[128];
    _snprintf_s(msg, sizeof(msg), _TRUNCATE,
        "»∑»œ“™π∫¬Ú’‚∏ˆ…À∫¶∆§∑Ù¬£ø\r\n–Ë“™ª®∑— %s Ω±“", priceStr);

    TooltipHide();
    play_ui_sound(L"BtMouseClick");
    ZXString<char> zmsg(msg);
    int r = 0;
    try { r = CUtilDlg_YesNo(zmsg, nullptr, nullptr, 0, 0); } catch (...) { r = 0; }
    if (r == 6) Send_DamageSkinPurchase(id);
    return r;
}

void CUIDamageSkinPicker::RefreshLists() {
    auto keep = [](int id, bool filterUnitOnly) {
        if (!filterUnitOnly) return true;
        auto it = g_mDamageSkinProp.find(id);
        return it != g_mDamageSkinProp.end() && it->second.bHasCustom;
    };

    // ÈçòÁÜ∑ÓùêÈê®ÓÜøÂÅÜÈç•ÂìÑÁïæÈèÑÂâß„ÅöÈç¶„Ñ¢‚Ç?ÊªÑÂûúÈê®Âã®‚Ç?ÊøÜÂû™Áê?ÈçôËúÇÁ∂ÖÈîõÂ†ùÂá°Èé∑„É¶ÊπÅÈîõÂ±ºÁ≤éÊµ£ÊªÉÁùçÁªÄ?Èñ?Â§ãÂ?®Èîõ?
    int defId = kDefaultDamageSkinId;
    std::set<int> seen;

    m_vMyList.clear();
    if (defId != 0 && g_mDamageSkinProp.find(defId) != g_mDamageSkinProp.end()) {
        m_vMyList.push_back(defId);
        seen.insert(defId);
    }
    for (int id : g_vOwnedSkins) {
        if (id == 0) continue;
        if (seen.count(id)) continue;
        if (!keep(id, m_bMyCustomFilter)) continue;
        m_vMyList.push_back(id);
        seen.insert(id);
    }

    m_vShopList.clear();
    seen.clear();
    // ÈçòÁÜ∑ÓùêÈê®ÓÜøÂÅÜÈçöÂ±æÁâ±Èç•ÂìÑÁïæÈç¶„Ñ•Êô¢Êê¥Ê•?Âû?Áê??ÈçôËúÇÁ∂ÖÈîõÊ∂òÂá°Èé∑„É¶ÊπÅÈèÅÂë?Á¨ÅÊ∂ìÓÅÖÂØúÈñΩÓÜΩÊ£§ÈèÅÂ†?Á¥ùÈê©ÓÜºÁ∂çÈñ≤Â±ΩÊÇ?id Èë∑ÓÅÑÂß©Áí∫ÂÆ†ÁπÉÈñ?Âû?Âé§Èñ≤Â∂ÖÓò≤
    if (defId != 0 && g_mDamageSkinProp.find(defId) != g_mDamageSkinProp.end()) {
        // default skin removed from shop list; keep it in seen so the fallback list skips it
        seen.insert(defId);
    }
    for (const auto& e : g_vShopCatalog) {
        if (e.nID == 0) continue;
        if (seen.count(e.nID)) continue;
        if (g_mDamageSkinProp.find(e.nID) == g_mDamageSkinProp.end()) continue;
        if (!keep(e.nID, m_bShopCustomFilter)) continue;
        m_vShopList.push_back(e.nID);
        seen.insert(e.nID);
    }
    if (m_vShopList.empty() && g_vShopCatalog.empty()) {
        for (int id : g_vSkinIds) {
            if (id == 0) continue;
            if (seen.count(id)) continue;
            if (!keep(id, m_bShopCustomFilter)) continue;
            m_vShopList.push_back(id);
            seen.insert(id);
        }
    }

    if (m_nMySel   >= (int)m_vMyList.size())   m_nMySel   = -1;
    if (m_nShopSel >= (int)m_vShopList.size()) m_nShopSel = -1;
    if (m_nMyScroll   >= (int)m_vMyList.size())   m_nMyScroll   = 0;
    if (m_nShopScroll >= (int)m_vShopList.size()) m_nShopScroll = 0;


    InvalidateRect(nullptr);
}

void CUIDamageSkinPicker::OnDestroy() {
    if (m_bTtInit) {
        try { pTT_Clear(m_ttBuf); } catch (...) {}
    }
    if (ms_pInstance == this) ms_pInstance = nullptr;
    CWnd::OnDestroy();
}

CUIDamageSkinPicker::~CUIDamageSkinPicker() {
    if (m_bTtInit) {
        try { pTT_Clear(m_ttBuf); } catch (...) {}
        try { pTT_Dtor(m_ttBuf);  } catch (...) {}
        m_bTtInit = false;
    }
    if (ms_pInstance == this) ms_pInstance = nullptr;
}

void CUIDamageSkinPicker::DrawText(IWzCanvasPtr pCanvas, int x, int y, const wchar_t* text) {
    try {
        IWzFont* pFont = GetBlackFont();
        IWzFontPtr pBasic;
        if (!pFont) {
            get_basic_font(std::addressof(pBasic), 0);
            pFont = pBasic;
        }
        if (pFont)
            pCanvas->DrawTextA(x, y, Ztl_bstr_t(text), pFont, Ztl_variant_t(), Ztl_variant_t());
    } catch (...) {}
}

void CUIDamageSkinPicker::DrawPreview(IWzCanvasPtr pCanvas) {
    int skinId = 0;
    if (m_nPreviewSide == 1 && m_nShopSel >= 0 && m_nShopSel < (int)m_vShopList.size())
        skinId = m_vShopList[m_nShopSel];
    else if (m_nMySel >= 0 && m_nMySel < (int)m_vMyList.size())
        skinId = m_vMyList[m_nMySel];
    else
        skinId = g_nDamageSkin;
    if (skinId == 0) return;
    auto it = g_mDamageSkinProp.find(skinId);
    if (it == g_mDamageSkinProp.end()) return;

    bool unitOnly = (m_nPreviewSide == 1) ? m_bShopCustomFilter : m_bMyCustomFilter;

    IWzPropertyPtr pSheet = m_bShowCrit ? it->second.pNoCri0 : it->second.pNoRed0;
    if (!pSheet) pSheet = it->second.pNoRed0;
    if (!pSheet) return;

    auto fetch = [](IWzPropertyPtr p, const wchar_t* name) -> IWzCanvasPtr {
        if (!p) return nullptr;
        try {
            Ztl_variant_t v;
            if (SUCCEEDED(p->get_item(const_cast<wchar_t*>(name), &v)) && v.vt == VT_UNKNOWN)
                return IWzCanvasPtr(v.GetUnknown(false, false));
        } catch (...) {}
        return nullptr;
    };

    struct Glyph { IWzCanvasPtr pC; int w, h; };
    std::vector<Glyph> glyphs;
    int totalW = 0, maxH = 0;

    if (unitOnly && it->second.bHasCustom) {
        IWzPropertyPtr pUnit = m_bShowCrit ? it->second.pNoCustomCri0 : it->second.pNoCustomRed0;
        if (!pUnit) pUnit = it->second.pNoCustomRed0;
        struct Piece { IWzPropertyPtr src; const wchar_t* name; };
        Piece pieces[] = {
            { pSheet, L"1" }, { pUnit, L"0" }, { pSheet, L"8" }, { pUnit, L"1" },
        };
        for (auto& p : pieces) {
            IWzCanvasPtr pC = fetch(p.src, p.name);
            if (!pC) continue;
            UINT w = 0, h = 0;
            pC->get_width(&w); pC->get_height(&h);
            glyphs.push_back({ pC, (int)w, (int)h });
            totalW += (int)w + 1;
            if ((int)h > maxH) maxH = (int)h;
        }
    } else {
        for (wchar_t d : std::wstring(L"12345")) {
            wchar_t name[2] = { d, 0 };
            IWzCanvasPtr pC = fetch(pSheet, name);
            if (!pC) continue;
            UINT w = 0, h = 0;
            pC->get_width(&w); pC->get_height(&h);
            glyphs.push_back({ pC, (int)w, (int)h });
            totalW += (int)w + 1;
            if ((int)h > maxH) maxH = (int)h;
        }
    }

    if (glyphs.empty()) return;
    int cx = (m_rcPreview.left + m_rcPreview.right) / 2;
    int cy = (m_rcPreview.top + m_rcPreview.bottom) / 2;
    int px = cx - totalW / 2;
    int py = cy - maxH / 2 - 31;
    for (auto& g : glyphs) {
        BlitAt(pCanvas, g.pC, px, py);
        px += g.w + 1;
    }
}

void CUIDamageSkinPicker::EnsureTooltip() {
    if (m_bTtInit) return;
    try {
        pTT_Ctor(m_ttBuf);
        m_bTtInit = true;
    } catch (...) {
        m_bTtInit = false;
    }
}

void CUIDamageSkinPicker::TooltipShow(int screenX, int screenY, const char* text) {
    EnsureTooltip();
    if (!m_bTtInit) return;
    try {
        char padded[96];
        _snprintf_s(padded, sizeof(padded), _TRUNCATE, "      %s", text);
        pTT_SetString(m_ttBuf, screenX, screenY, padded);
        if (m_pMesoIcon) {
            IWzGr2DLayer* pLayer = *reinterpret_cast<IWzGr2DLayer**>(m_ttBuf + 0x10);
            if (pLayer) {
                IWzCanvasPtr pTTCanvas = pLayer->Getcanvas(Ztl_variant_t());
                if (pTTCanvas)
                    pTTCanvas->CopyEx(3, 1, m_pMesoIcon, CANVAS_ALPHATYPE::CA_REMOVEALPHA,
                                      0, 0, 0, 0, 0, 0, Ztl_variant_t());
            }
        }
    } catch (...) {}
}

void CUIDamageSkinPicker::TooltipHide() {
    if (!m_bTtInit) return;
    try { pTT_Clear(m_ttBuf); } catch (...) {}
    m_nTtShownCell = -1;
}

void CUIDamageSkinPicker::DrawSkinGrid(IWzCanvasPtr pCanvas, const int (*cells)[2],
                                       const std::vector<int>& list, int scroll, int selected)
{
    for (int i = 0; i < kGridPerPage; ++i) {
        int idx = scroll + i;
        if (idx < 0 || idx >= (int)list.size()) break;
        int x = cells[i][0], y = cells[i][1];
        int skinId = list[idx];
        auto it = g_mDamageSkinProp.find(skinId);
        if (it == g_mDamageSkinProp.end() || !it->second.pNoRed0) continue;
        try {
            Ztl_variant_t v;
            if (FAILED(it->second.pNoRed0->get_item(const_cast<wchar_t*>(L"8"), &v))) continue;
            if (v.vt != VT_UNKNOWN) continue;
            IWzCanvasPtr pThumb(v.GetUnknown(false, false));
            if (!pThumb) continue;
            UINT tw = 0, th = 0;
            pThumb->get_width(&tw); pThumb->get_height(&th);
            if (tw == 0 || th == 0) continue;

            constexpr int kPad = 2;
            int usableW = kGridW - kPad, usableH = kGridH - kPad;
            double sx = (double)usableW / (double)tw;
            double sy = (double)usableH / (double)th;
            double s  = (sx < sy) ? sx : sy;
            if (s > 1.0) s = 1.0;
            int drawW = (int)((double)tw * s + 0.5);
            int drawH = (int)((double)th * s + 0.5);
            int dstX = x + (kGridW - drawW) / 2;
            int dstY = y + (kGridH - drawH) / 2;

            if (idx == selected) {
                constexpr int      kSelW = 39, kSelH = 37;
                constexpr unsigned kSelCol = 0x804499E8;
                int hx = dstX + drawW / 2 - kSelW / 2;
                int hy = dstY + drawH / 2 - kSelH / 2;
                pCanvas->DrawRectangle(hx, hy, kSelW, kSelH, kSelCol);
            }
            pCanvas->CopyEx(dstX, dstY, pThumb, CANVAS_ALPHATYPE::CA_REMOVEALPHA,
                            drawW, drawH, 0, 0, (int)tw, (int)th, Ztl_variant_t());
        } catch (...) {}
    }
}

int CUIDamageSkinPicker::HitTestGrid(const int (*cells)[2], int rx, int ry) {
    for (int i = 0; i < kGridPerPage; ++i) {
        RECT r{ cells[i][0], cells[i][1], cells[i][0] + kGridW, cells[i][1] + kGridH };
        POINT pt{ rx, ry };
        if (PtInRect(&r, pt)) return i;
    }
    return -1;
}

void CUIDamageSkinPicker::Draw(const RECT* pRect) {
    if (this != ms_pInstance) return;
    CWnd::Draw(pRect);
    IWzCanvasPtr pCanvas = GetCanvas();
    if (!pCanvas) return;

    BlitAt(pCanvas, m_pBg, 0, 0);
    if (m_pPreviewBg[m_nPreviewBg])
        BlitAt(pCanvas, m_pPreviewBg[m_nPreviewBg], 13, 56);

    try { DrawPreview(pCanvas); } catch (...) {}

    BlitAt(pCanvas, m_bShowCrit ? m_pCheck[1] : m_pCheck[0], m_rcCheck.left, m_rcCheck.top);
    BlitAt(pCanvas, m_bMyCustomFilter ? m_pCheck[1] : m_pCheck[0], m_rcMyCustomCheck.left, m_rcMyCustomCheck.top);
    BlitAt(pCanvas, m_bShopCustomFilter ? m_pCheck[1] : m_pCheck[0], m_rcShopCustomCheck.left, m_rcShopCustomCheck.top);

    auto pickArrow = [](IWzCanvasPtr* frames, bool pressed, bool hover) {
        if (pressed && frames[2]) return frames[2];
        if (hover   && frames[1]) return frames[1];
        return frames[0];
    };
    BlitAt(pCanvas, pickArrow(m_pPagePrev, m_nPressedBtn == 10, m_nHoveredBtn == 10), m_rcPrevBgArrow.left, m_rcPrevBgArrow.top);
    BlitAt(pCanvas, pickArrow(m_pPageNext, m_nPressedBtn == 11, m_nHoveredBtn == 11), m_rcNextBgArrow.left, m_rcNextBgArrow.top);

    DrawSkinGrid(pCanvas, kMyGrid,   m_vMyList,   m_nMyScroll,   m_nMySel);
    DrawSkinGrid(pCanvas, kShopGrid, m_vShopList, m_nShopScroll, m_nShopSel);

    bool myAtStart = m_nMyScroll <= 0;
    bool myAtEnd   = m_nMyScroll + kGridPerPage >= (int)m_vMyList.size();
    BlitAt(pCanvas, myAtStart ? m_pPagePrevD : m_pPagePrev[0], m_rcMyPrev.left, m_rcMyPrev.top);
    BlitAt(pCanvas, myAtEnd   ? m_pPageNextD : m_pPageNext[0], m_rcMyNext.left, m_rcMyNext.top);
    bool shopAtStart = m_nShopScroll <= 0;
    bool shopAtEnd   = m_nShopScroll + kGridPerPage >= (int)m_vShopList.size();
    BlitAt(pCanvas, shopAtStart ? m_pPagePrevD : m_pPagePrev[0], m_rcShopPrev.left, m_rcShopPrev.top);
    BlitAt(pCanvas, shopAtEnd   ? m_pPageNextD : m_pPageNext[0], m_rcShopNext.left, m_rcShopNext.top);

    auto pickBt = [](IWzCanvasPtr n, IWzCanvasPtr p, IWzCanvasPtr m, bool pressed, bool hover) -> IWzCanvasPtr {
        if (pressed && p) return p;
        if (hover && m)   return m;
        return n;
    };
    BlitAt(pCanvas, pickBt(m_pBtGo[0], m_pBtGo[1], m_pBtGo[3], m_nPressedBtn == 8, m_nHoveredBtn == 8), m_rcMyGo.left, m_rcMyGo.top);
    BlitAt(pCanvas, pickBt(m_pBtGo[0], m_pBtGo[1], m_pBtGo[3], m_nPressedBtn == 9, m_nHoveredBtn == 9), m_rcShopGo.left, m_rcShopGo.top);
    BlitAt(pCanvas, pickBt(m_pBtApply[0], m_pBtApply[1], m_pBtApply[3], m_nPressedBtn == 1, m_nHoveredBtn == 1), m_rcApply.left, m_rcApply.top);
    BlitAt(pCanvas, pickBt(m_pBtPurchase[0], m_pBtPurchase[1], m_pBtPurchase[3], m_nPressedBtn == 2, m_nHoveredBtn == 2), m_rcPurchase.left, m_rcPurchase.top);
    BlitAt(pCanvas, pickBt(m_pBtClose[0], m_pBtClose[1], m_pBtClose[3], m_nPressedBtn == 3, m_nHoveredBtn == 3), m_rcClose.left, m_rcClose.top);




    auto drawPage = [&](const RECT& rcPrev, const RECT& rcNext, int scroll, int total) {
        int totalPages = (total + kGridPerPage - 1) / kGridPerPage;
        if (totalPages < 1) totalPages = 1;
        int curPage = (scroll / kGridPerPage) + 1;
        wchar_t buf[24];
        _snwprintf_s(buf, _countof(buf), _TRUNCATE, L"%d/%d", curPage, totalPages);

        IWzFontPtr pShadow, pWhite;
        get_basic_font(std::addressof(pShadow), 2);
        get_basic_font(std::addressof(pWhite),  0);

        int textW = 0;
        if (pShadow) textW = (int)pShadow->CalcTextWidth(Ztl_bstr_t(buf), Ztl_variant_t());
        int midX = ((rcPrev.left + rcPrev.right) + (rcNext.left + rcNext.right)) / 4;
        int midY = (rcPrev.top + rcPrev.bottom) / 2;
        int x = midX - textW / 2;
        int y = midY - 7;

        if (pShadow) {
            for (int dx = -1; dx <= 1; ++dx)
                for (int dy = -1; dy <= 1; ++dy) {
                    if (dx == 0 && dy == 0) continue;
                    pCanvas->DrawTextA(x + dx, y + dy, Ztl_bstr_t(buf), pShadow, Ztl_variant_t(), Ztl_variant_t());
                }
        }
        if (pWhite)
            pCanvas->DrawTextA(x, y, Ztl_bstr_t(buf), pWhite, Ztl_variant_t(), Ztl_variant_t());
    };
    drawPage(m_rcMyPrev,   m_rcMyNext,   m_nMyScroll,   (int)m_vMyList.size());
    drawPage(m_rcShopPrev, m_rcShopNext, m_nShopScroll, (int)m_vShopList.size());

    bool caretOn = (GetTickCount() / 500u) & 1u;
    auto drawInput = [&](const RECT& r, const std::wstring& txt, bool focused) {
        constexpr int kTextLeftPad = 2;
        if (!txt.empty())
            DrawText(pCanvas, r.left + kTextLeftPad, r.top + 1, txt.c_str());
        if (focused && caretOn) {
            int textW = 0;
            if (!txt.empty()) {
                IWzFont* pFont = GetBlackFont();
                if (pFont)
                    textW = (int)pFont->CalcTextWidth(Ztl_bstr_t(txt.c_str()), Ztl_variant_t());
            }
            int cx = r.left + kTextLeftPad + textW;
            int cy = r.top + 2;
            int ch = (r.bottom - r.top) - 3;
            pCanvas->DrawRectangle(cx, cy, 1, ch, 0xFF000000);
        }
    };
    drawInput(m_rcMyPageInput,   m_sMyInput,   m_nInputFocus == 1);
    drawInput(m_rcShopPageInput, m_sShopInput, m_nInputFocus == 2);
}

int CUIDamageSkinPicker::OnMouseMove(int rx, int ry) {
    POINT pt{ rx, ry };

    if (m_bDragging && m_pLayer) {
        int dx = rx - m_nDragAnchorX, dy = ry - m_nDragAnchorY;
        if (dx || dy) {
            m_pLayer->RelOffset(dx, dy, Ztl_variant_t(), Ztl_variant_t());
            m_nWndX += dx; m_nWndY += dy;
            TooltipHide();
        }
        return 1;
    }

    int nNow = 0;
    if      (PtInRect(&m_rcClose,       pt)) nNow = 3;
    else if (PtInRect(&m_rcApply,       pt)) nNow = 1;
    else if (PtInRect(&m_rcPurchase,    pt)) nNow = 2;
    else if (PtInRect(&m_rcMyPrev,      pt)) nNow = 4;
    else if (PtInRect(&m_rcMyNext,      pt)) nNow = 5;
    else if (PtInRect(&m_rcShopPrev,    pt)) nNow = 6;
    else if (PtInRect(&m_rcShopNext,    pt)) nNow = 7;
    else if (PtInRect(&m_rcMyGo,        pt)) nNow = 8;
    else if (PtInRect(&m_rcShopGo,      pt)) nNow = 9;
    else if (PtInRect(&m_rcPrevBgArrow, pt)) nNow = 10;
    else if (PtInRect(&m_rcNextBgArrow, pt)) nNow = 11;


    bool disabled =
        (nNow == 4 && m_nMyScroll   <= 0) ||
        (nNow == 5 && m_nMyScroll   + kGridPerPage >= (int)m_vMyList.size()) ||
        (nNow == 6 && m_nShopScroll <= 0) ||
        (nNow == 7 && m_nShopScroll + kGridPerPage >= (int)m_vShopList.size());
    if (disabled) nNow = 0;

    if (nNow != m_nHoveredBtn) {
        if (nNow != 0) play_ui_sound(L"BtMouseOver");
        m_nHoveredBtn = nNow;
    }

    m_nMouseX = rx; m_nMouseY = ry;
    int myCell   = HitTestGrid(kMyGrid, rx, ry);
    int shopCell = HitTestGrid(kShopGrid, rx, ry);
    m_nMyHoverCell = myCell;
    m_nShopHoverCell = shopCell;

    // ??????????????????Êï????????????????????Âç?
    int hovSide = -1, hovCell = -1;
    if (myCell >= 0)        { hovSide = 0; hovCell = myCell; }
    else if (shopCell >= 0) { hovSide = 1; hovCell = shopCell; }
    if (hovSide != m_nLastHoverSide || hovCell != m_nLastHoverCell) {
        bool bPlay = (hovSide != -1);
        if (bPlay) {
            // ????????‰Ω???????(???)?????????/?????‰Ω??????
            int total  = (hovSide == 0) ? (int)m_vMyList.size()   : (int)m_vShopList.size();
            int scroll = (hovSide == 0) ? m_nMyScroll             : m_nShopScroll;
            int idx = scroll + hovCell;
            if (idx < 0 || idx >= total) bPlay = false;
        }
        if (bPlay) play_ui_sound(L"BtMouseOver");
        m_nLastHoverSide = hovSide;
        m_nLastHoverCell = hovCell;
    }

    if (shopCell >= 0) {
        int idx = m_nShopScroll + shopCell;
        if (idx >= 0 && idx < (int)m_vShopList.size()) {
            if (idx != m_nTtShownCell) {
                int skinId = m_vShopList[idx];
                long long price = 10000000LL;
                for (const auto& e : g_vShopCatalog)
                    if (e.nID == skinId) { price = e.llPrice; break; }

                char formatted[32]; char digits[24];
                int n = 0;
                long long tmp = price <= 0 ? 0 : price;
                if (tmp == 0) digits[n++] = '0';
                while (tmp > 0 && n < 23) { digits[n++] = (char)('0' + (tmp % 10)); tmp /= 10; }
                int w = 0;
                for (int k = 0; k < n && w < 30; ++k) {
                    formatted[w++] = digits[n - 1 - k];
                    int left = n - 1 - k;
                    if (left > 0 && left % 3 == 0 && w < 30) formatted[w++] = ',';
                }
                formatted[w] = 0;

                int sx = m_nWndX + rx + 16;
                int sy = m_nWndY + ry + 20;
                TooltipShow(sx, sy, formatted);
                m_nTtShownCell = idx;
            }
            return 0;
        }
    }
    TooltipHide();
    return 0;
}

void CUIDamageSkinPicker::OnMouseButton(unsigned int msg, unsigned int /*wParam*/, int rx, int ry) {
    POINT pt{ rx, ry };

    // ??????????????????Êú????????????????ËÉ???????
    // ??? 250ms?????????????????DOWN+UP?????????Âç?????????ÂÆ???????????
    if (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP) {
        DWORD now = GetTickCount();
        if (now - m_dwLastRClickTick > 250) {
            m_dwLastRClickTick = now;
            int cell = HitTestGrid(kShopGrid, rx, ry);
            if (cell >= 0) {
                int idx = m_nShopScroll + cell;
                if (idx >= 0 && idx < (int)m_vShopList.size()) {
                    m_nShopSel = idx; m_nPreviewSide = 1;
                    play_ui_sound(L"BtMouseClick");
                    int tid = m_vShopList[idx];
                    bool owned = false;
                    for (int o : g_vOwnedSkins) if (o == tid) { owned = true; break; }
                    // ÈçüÂóóÁ∞µÈçñÁå¥Á¥∞ÂÆ∏ÂèâÂ´¢ÈèàÂ§åÊÆëÈê?ÓÜøÂÅÜÈçôÊäΩÊï?ÈèÉÁä≥Êô•ÈîõÂ†úÁ≤éÈñ?Â§âË??Ê£∞ÂãÆÓùçÈîõÂ§õÁ¥ùÊ∂ìÂ∂àÂñòÊ∂îÈ¢ÅÁØÉÊ∂ìÂ∂àÓóäÊæ∂?
                    if (!owned) {
                        ConfirmBuy(tid);
                    }
                }
            } else {
                int cell2 = HitTestGrid(kMyGrid, rx, ry);
                if (cell2 >= 0) {
                    int idx = m_nMyScroll + cell2;
                    if (idx >= 0 && idx < (int)m_vMyList.size()) {
                        m_nMySel = idx; m_nPreviewSide = 0;
                        play_ui_sound(L"BtMouseClick");
                    }
                }
            }
        }
        InvalidateRect(nullptr);
        return;
    }

    if (msg == WM_LBUTTONDOWN) {
        auto press = [this](int id, bool enabled = true) {
            if (!enabled) return;
            m_nPressedBtn = id;
            play_ui_sound(L"BtMouseClick");
            InvalidateRect(nullptr);
        };
        bool myPrevOn   = m_nMyScroll   > 0;
        bool myNextOn   = m_nMyScroll   + kGridPerPage < (int)m_vMyList.size();
        bool shopPrevOn = m_nShopScroll > 0;
        bool shopNextOn = m_nShopScroll + kGridPerPage < (int)m_vShopList.size();

        if (PtInRect(&m_rcCheck, pt)) {
            m_bShowCrit = !m_bShowCrit;
            play_ui_sound(L"BtMouseClick");
            InvalidateRect(nullptr);
            return;
        }
        if (PtInRect(&m_rcMyCustomCheck, pt)) {
            m_bMyCustomFilter = !m_bMyCustomFilter;
            play_ui_sound(L"BtMouseClick");
            m_nMyScroll = 0; m_nMySel = -1;
            RefreshLists();
            return;
        }
        if (PtInRect(&m_rcShopCustomCheck, pt)) {
            m_bShopCustomFilter = !m_bShopCustomFilter;
            play_ui_sound(L"BtMouseClick");
            m_nShopScroll = 0; m_nShopSel = -1;
            RefreshLists();
            return;
        }
        if (PtInRect(&m_rcPrevBgArrow, pt)) { press(10); return; }
        if (PtInRect(&m_rcNextBgArrow, pt)) { press(11); return; }
        if (PtInRect(&m_rcClose,       pt)) { press(3);  return; }
        if (PtInRect(&m_rcApply,       pt)) { press(1);  return; }
        if (PtInRect(&m_rcPurchase,    pt)) { press(2);  return; }

        if (PtInRect(&m_rcMyPrev,      pt)) { press(4, myPrevOn);   return; }
        if (PtInRect(&m_rcMyNext,      pt)) { press(5, myNextOn);   return; }
        if (PtInRect(&m_rcShopPrev,    pt)) { press(6, shopPrevOn); return; }
        if (PtInRect(&m_rcShopNext,    pt)) { press(7, shopNextOn); return; }
        if (PtInRect(&m_rcMyGo,        pt)) { press(8);  return; }
        if (PtInRect(&m_rcShopGo,      pt)) { press(9);  return; }

        if (PtInRect(&m_rcMyPageInput,   pt)) { m_nInputFocus = 1; InvalidateRect(nullptr); return; }
        if (PtInRect(&m_rcShopPageInput, pt)) { m_nInputFocus = 2; InvalidateRect(nullptr); return; }
        m_nInputFocus = 0;

        int cell = HitTestGrid(kMyGrid, rx, ry);
        if (cell >= 0) {
            int idx = m_nMyScroll + cell;
            if (idx >= 0 && idx < (int)m_vMyList.size()) {
                m_nMySel = idx; m_nPreviewSide = 0;
                m_nDownSide = 0; m_nDownIdx = idx;
                play_ui_sound(L"BtMouseClick");
            }
            InvalidateRect(nullptr);
            return;
        }
        cell = HitTestGrid(kShopGrid, rx, ry);
        if (cell >= 0) {
            int idx = m_nShopScroll + cell;
            if (idx >= 0 && idx < (int)m_vShopList.size()) {
                // ???????????ËÉ????????????????????????
                m_nShopSel = idx; m_nPreviewSide = 1;
                m_nDownSide = 1; m_nDownIdx = idx;
                play_ui_sound(L"BtMouseClick");
            }
            InvalidateRect(nullptr);
            return;
        }
        m_nDownSide = -1; m_nDownIdx = -1;
        if (PtInRect(&m_rcTitleBar, pt)) {
            m_bDragging = true;
            m_nDragAnchorX = rx; m_nDragAnchorY = ry;
            return;
        }
    }
    else if (msg == WM_LBUTTONUP) {
        m_bDragging = false;
        int pressed = m_nPressedBtn;
        m_nPressedBtn = 0;

        if (pressed == 3 && PtInRect(&m_rcClose, pt)) {
            play_ui_sound(L"MenuDown");
            Destroy();
            return;
        }
        if (pressed == 1 && PtInRect(&m_rcApply, pt)) {
            int targetId = -1; bool bOwned = false;
            if (m_nPreviewSide == 1 && m_nShopSel >= 0 && m_nShopSel < (int)m_vShopList.size()) {
                targetId = m_vShopList[m_nShopSel];
                for (int o : g_vOwnedSkins) if (o == targetId) { bOwned = true; break; }
                if (bOwned) {
                    // ÈçüÂóóÁ∞µÈçñÂìÑÂá°Èé∑„É¶Êπ?-> Ê∂ìÂ?âÈáúÈé∏Â?êÊå≥ÈçßÂõ®Ê£§ÈèÅÂ†?Á¥ùÊ∂ìÂ∂Ö‰ªõÊµ†Ë?≥Á∂çÈéøÂ∂ÑÁ∂?
                    InvalidateRect(nullptr);
                    return;
                }
                // not owned -> ask to buy, yes -> purchase logic popup
                char msg[128];
                _snprintf_s(msg, sizeof(msg), _TRUNCATE, "‘› ±√ª”–ªÒµ√’‚∏ˆ∆§∑Ù£¨ «∑ÒΩ¯––π∫¬Ú£ø");
                TooltipHide();
                play_ui_sound(L"BtMouseClick");
                ZXString<char> zmsg(msg);
                int r = 0;
                try { r = CUtilDlg_YesNo(zmsg, nullptr, nullptr, 0, 0); } catch (...) { r = 0; }
                if (r == 6) ConfirmBuy(targetId);
                InvalidateRect(nullptr);
                return;
            }
            if (m_nMySel >= 0 && m_nMySel < (int)m_vMyList.size()) {
                targetId = m_vMyList[m_nMySel]; bOwned = true;
            } else if (m_nShopSel >= 0 && m_nShopSel < (int)m_vShopList.size()) {
                targetId = m_vShopList[m_nShopSel];
                for (int o : g_vOwnedSkins) if (o == targetId) { bOwned = true; break; }
            }
            if (targetId >= 0 && bOwned) {
                if (targetId != g_nDamageSkin) {
                    Send_DamageSkinApply(targetId); play_ui_sound(L"anvil");
                }
            }
            InvalidateRect(nullptr);
            return;
        }
        if (pressed == 2 && PtInRect(&m_rcPurchase, pt)) {
            if (m_nShopSel >= 0 && m_nShopSel < (int)m_vShopList.size()) {
                int tid = m_vShopList[m_nShopSel];
                bool owned = false;
                for (int o : g_vOwnedSkins) if (o == tid) { owned = true; break; }
                // ÈçüÂóóÁ∞µÈçñÂìÑÂá°Èé∑„É¶Êπ?-> ÁíêÓÖùÊã±Èé∏Â§êÊå≥ÈèÉÁä≥Êô?
                if (!owned) ConfirmBuy(tid);
            }
            InvalidateRect(nullptr);
            return;
        }

        // ??????????????????????????????? WM_LBUTTONDOWN ???Âç?????
        if (pressed == 0 && m_nDownSide >= 0) {
            m_nDownSide = -1; m_nDownIdx = -1;
        }

        constexpr int kRows = kGridPerPage;
        if (pressed == 4 && PtInRect(&m_rcMyPrev, pt)) {
            m_nMyScroll = (std::max)(0, m_nMyScroll - kRows);
            InvalidateRect(nullptr); return;
        }
        if (pressed == 5 && PtInRect(&m_rcMyNext, pt)) {
            int next = m_nMyScroll + kRows;
            if (next < (int)m_vMyList.size()) m_nMyScroll = next;
            InvalidateRect(nullptr); return;
        }
        if (pressed == 6 && PtInRect(&m_rcShopPrev, pt)) {
            m_nShopScroll = (std::max)(0, m_nShopScroll - kRows);
            InvalidateRect(nullptr); return;
        }
        if (pressed == 7 && PtInRect(&m_rcShopNext, pt)) {
            int next = m_nShopScroll + kRows;
            if (next < (int)m_vShopList.size()) m_nShopScroll = next;
            InvalidateRect(nullptr); return;
        }
        // ???????????Ë∞????????????????????????Êñ?
        if (pressed == 10 && PtInRect(&m_rcPrevBgArrow, pt)) {
            m_nPreviewBg = (m_nPreviewBg + 2) % 3;   // ?????????
            InvalidateRect(nullptr); return;
        }
        if (pressed == 11 && PtInRect(&m_rcNextBgArrow, pt)) {
            m_nPreviewBg = (m_nPreviewBg + 1) % 3;   // ?????????
            InvalidateRect(nullptr); return;
        }
        auto jump = [this](std::wstring& buf, int& scroll, int total) {
            if (buf.empty()) return;
            int n = _wtoi(buf.c_str());
            if (n <= 0) { buf.clear(); return; }
            int totalPages = (total + kGridPerPage - 1) / kGridPerPage;
            if (n > totalPages) n = totalPages;
            scroll = (n - 1) * kGridPerPage;
            buf.clear();
        };
        if (pressed == 8 && PtInRect(&m_rcMyGo, pt)) {
            jump(m_sMyInput, m_nMyScroll, (int)m_vMyList.size());
            InvalidateRect(nullptr); return;
        }
        if (pressed == 9 && PtInRect(&m_rcShopGo, pt)) {
            jump(m_sShopInput, m_nShopScroll, (int)m_vShopList.size());
            InvalidateRect(nullptr); return;
        }
    }
}

// ???? tooltip??CUIToolTip?????? ???? ????????????Ê¶???ÂØ???
// ?????Â®?????????????????????????? beautyshop.cpp ??????

void RefreshDamageSkinPicker() {
    if (CUIDamageSkinPicker::ms_pInstance)
        CUIDamageSkinPicker::ms_pInstance->RefreshLists();
}

void CloseDamageSkinPickerInstance() {
    if (CUIDamageSkinPicker::ms_pInstance) {
        CUIDamageSkinPicker::ms_pInstance->Destroy();
        CUIDamageSkinPicker::ms_pInstance = nullptr;
    }
}


int CUIDamageSkinPicker::OnMouseWheel(int rx, int ry, int nWheel) {
    POINT pt{ rx, ry };
    // ???????? nWheel>0 ??????????????<0 ??????????????
    // ???????? = ????(scroll ????)??????? = ????(scroll ??Â∞???
    int step = (nWheel > 0) ? kGridPerPage : -kGridPerPage;
    auto page = [&](int& scroll, int total) -> bool {
        if (total <= kGridPerPage) { scroll = 0; return false; }
        int maxScroll = ((total - 1) / kGridPerPage) * kGridPerPage;  // align to last whole page start
        int next = scroll + step;
        if (next < 0) next = 0;
        if (next > maxScroll) next = maxScroll;
        if (next == scroll) return false;
        scroll = next;
        InvalidateRect(nullptr);          // ??????Â¶????????????Ë∑????????????Â®?????????
        return true;
    };
    if (PtInRect(&m_rcMyList, pt))   { page(m_nMyScroll,   (int)m_vMyList.size());   return 1; }
    if (PtInRect(&m_rcShopList, pt)) { page(m_nShopScroll, (int)m_vShopList.size()); return 1; }
    return 1;   // ???????????????????????? UI / ????
}

int CUIDamageSkinPicker::OnSetFocus(int /*bFocus*/) {
    return 1;   // ???????? ESC ??Ë∑??? OnKey
}

void CUIDamageSkinPicker::OnKey(unsigned int wParam, unsigned int lParam) {
    if (wParam == VK_ESCAPE) {
        play_ui_sound(L"MenuDown");
        Destroy();
        return;
    }
    void* ctx = GetWvsContext();
    if (ctx) {
        try {
            reinterpret_cast<int(__thiscall*)(void*, unsigned int, unsigned int)>(
                kAddr_ProcessBasicUIKey)(ctx, wParam, lParam);
        } catch (...) {}
    }
}

bool CUIDamageSkinPicker::HandleKey(int vk) {
    if (m_nInputFocus == 0) return false;
    std::wstring& buf = (m_nInputFocus == 1) ? m_sMyInput : m_sShopInput;
    int& scr = (m_nInputFocus == 1) ? m_nMyScroll : m_nShopScroll;
    int  sz  = (m_nInputFocus == 1) ? (int)m_vMyList.size() : (int)m_vShopList.size();

    auto appendDigit = [&](wchar_t c) { if (buf.length() < 2) buf += c; };

    if (vk >= '0' && vk <= '9') { appendDigit((wchar_t)vk); InvalidateRect(nullptr); return true; }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) { appendDigit((wchar_t)('0' + vk - VK_NUMPAD0)); InvalidateRect(nullptr); return true; }
    if (vk == VK_BACK) { if (!buf.empty()) buf.pop_back(); InvalidateRect(nullptr); return true; }
    if (vk == VK_RETURN) {
        if (!buf.empty()) {
            int n = _wtoi(buf.c_str());
            int totalPages = (sz + kGridPerPage - 1) / kGridPerPage;
            if (n > totalPages) n = totalPages;
            if (n > 0) scr = (n - 1) * kGridPerPage;
            buf.clear();
        }
        InvalidateRect(nullptr); return true;
    }
    if (vk == VK_ESCAPE) { m_nInputFocus = 0; InvalidateRect(nullptr); return true; }
    return false;
}

// ---------------------------------------------------------------------------
// ????????????????????Ë∑???????????????????????Ë∑????????
// ?????????????? 5910000 ????Ë∞?
// ---------------------------------------------------------------------------

static auto CWndMan__ProcessKey =
    reinterpret_cast<int(__thiscall*)(void*, unsigned, unsigned, int)>(kAddr_CWndMan_ProcessKey);

int __fastcall CWndMan__ProcessKey_hook(void* pThis, void* /*edx*/, unsigned a2, unsigned a3, int a4) {
    bool keydown = (a4 & 0x80000000u) == 0;
    if (keydown && CUIDamageSkinPicker::ms_pInstance) {
        if (CUIDamageSkinPicker::ms_pInstance->HandleKey((int)a3))
            return 0;
    }
    return CWndMan__ProcessKey(pThis, a2, a3, a4);
}

// ???Êé??????DSBtn_EnsureCreated ?????????????????????????????Â∞????
// ??????????? HUD???????????????????????????? HUD Êú???????
// ????? Gr2D ?????????????????????? StatusBarOnCreate ????????????
// ??AttachCheckinBtnMod ?????????????? orig ?????? detour???????????Ê†???
using t_DSStatusBarOnCreate = void(__thiscall*)(void*, void*);
static t_DSStatusBarOnCreate DSStatusBarOnCreate_orig =
    reinterpret_cast<t_DSStatusBarOnCreate>(0x008D01B2);

void __fastcall DSStatusBarOnCreate_hook(void* pThis, void* /*edx*/, void* pData) {
    DSStatusBarOnCreate_orig(pThis, pData);   // ??????????????????????? detour
    DSBtn_EnsureCreated();
}

static void AttachDamageSkinPickerMod() {
    ATTACH_HOOK(CWndMan__ProcessKey, CWndMan__ProcessKey_hook);
    ATTACH_HOOK(DSStatusBarOnCreate_orig, DSStatusBarOnCreate_hook);  // ????????????????Êé??
}

} // namespace

// ===========================================================================
// ???????hook.h ??????PacketDispatcher.cpp ?????
// ===========================================================================

// ????????????0x170..0x173 ?? PacketDispatcher Ë∑???????
void DamageSkin_HandleInbound(CInPacket* p) {
    if (!p) return;
    // offset ????? opcode ????Peek2Public ??????????? handler ????????? opcode ?????
    unsigned short op = p->Peek2Public();
    switch (op) {
        case 0x170: OnPacket_Catalog(p);   break;
        case 0x171: OnPacket_Inventory(p); break;
        case 0x172: OnPacket_Result(p);    break;
        case 0x173: OnPacket_Broadcast(p); break;
        default: break;
    }
}

// ????????????0x175/0x176??handler ??????????????????????????????????Ë∞?
void RequestSetItemBonus(int setId) {
    if (setId <= 0) return;
    CClientSocket* pSock = CClientSocket::GetInstance();
    if (!pSock) return;
    DWORD now = GetTickCount();
    static std::map<int, DWORD> s_reqTime;
    auto it = s_reqTime.find(setId);
    if (it != s_reqTime.end() && (now - it->second) < 3000) return;  // dedup 3s
    s_reqTime[setId] = now;
    COutPacket p(0x177);
    p.Encode4(static_cast<unsigned int>(setId));
    pSock->SendPacket(p);
}
bool IsSetItemEnabled(int setId) {
    auto it = g_mSetEnabled.find(setId);
    return it != g_mSetEnabled.end() && it->second;
}
// KNOWN disabled = we have received a server state for this set AND it is off.
// Unknown state (no entry yet) is NOT treated as disabled, so the panel still
// shows on first hover and self-corrects once the 0x176 response arrives.
bool IsSetItemKnownDisabled(int setId) {
    auto it = g_mSetEnabled.find(setId);
    return it != g_mSetEnabled.end() && !it->second;
}
void SetItem_HandleInbound(CInPacket* p) {
    if (!p) return;
    unsigned short op = p->Peek2Public();
    switch (op) {
        case 0x175: OnPacket_SetFinalDamageBonus(p); break;
        case 0x176: OnPacket_SetItemSkillBonus(p);    break;

        case 0x179: OnPacket_SetSkillBonus(p);        break;
        default: break;
    }
}

int GetSetItemFinalDamage() {
    return g_nSetFinalDamage;
}

int GetSetBonusDamageSkin() {
    return g_nSetBonusSkin;
}

const std::string& GetSetItemSkillBonusText(int setId) {
    static const std::string s_empty;
    auto it = g_mSetSkillBonusText.find(setId);
    if (it == g_mSetSkillBonusText.end())
        return s_empty;
    return it->second;
}

void AttachDamageSkinMod() {
    PatchJmp(kSplice_Normal_Site, &Normal_splice_hook);
    PatchJmp(kSplice_Crit_Site,  &Crit_splice_hook);
    PatchJmp(kSplice_Miss_Site,  &Miss_splice_hook);
    PatchSkipEffectBlock();
    PatchDamageCanvas();
    AttachUnitDamageRendering();           // Format hook + unit wrappers

    ATTACH_HOOK(CMob_OnHit_orig, CMob_OnHit_hook);
    AttachDamageSkinPickerMod();
    ATTACH_HOOK(g_pOrigGetSkillLevel, GetSkillLevel_hook);   // ?????????????????? ?????(+x)
}

// ===========================================================================
// ???Ë∑????????????????Gr2D ??????z=-500???????????????
//
// ??? -> ??/?????????????????????????? 5910000 ??????????
// ???????È≠? WZ ???????????????????????????????
// ===========================================================================

static int s_dsBtnW = 36;   // ??????????Â®??????????????Â∞?
static int s_dsBtnH = 36;   // ?????
// Below statusbar layer z 0xC00615D0 (-1073343024) so the expanded chat
// panel draws over this button; still inside native UI z band (above world).
static constexpr int kDSLayerZ  = -1073343500;
static constexpr int kDSPadX    = 10;
static constexpr int kDSAboveCheckin = 50;   // ?????????‰Ω??????????? 50px????2???????

static IWzGr2DLayerPtr s_dsLayer;
static IWzCanvasPtr     s_dsCanvas;
static int  s_dsPosX    = 0;
static int  s_dsPosY    = 0;
static bool s_dsVisible = true;
static bool s_dsHover   = false;
static bool s_dsDown    = false;
static bool s_dsCreated = false;

static IWzCanvasPtr DSBtn_BuildCanvas() {
    IWzCanvasPtr canvas;
    PcCreateObject<IWzCanvasPtr>(L"Canvas", canvas, nullptr);
    if (!canvas) return IWzCanvasPtr();

    // ??????????????? icon??NoRed0 ?? 8 ??????????????? img ????Â∞??
    IWzCanvasPtr pThumb;
    int defW = 36, defH = 36;   // ?????????????
    try {
        LoadDamageSkin();   // ????????????????? WZ
        // default state (g_nDamageSkin==0) maps to the default skin id so the
        // status-bar icon shows the default damage skin instead of the fallback.
        int effId = (g_nDamageSkin != 0) ? g_nDamageSkin : kDefaultDamageSkinId;
        auto it = g_mDamageSkinProp.find(effId);
        if (it != g_mDamageSkinProp.end() && it->second.pNoRed0) {
            Ztl_variant_t v;
            if (SUCCEEDED(it->second.pNoRed0->get_item(const_cast<wchar_t*>(L"8"), &v)) &&
                v.vt == VT_UNKNOWN)
                pThumb = IWzCanvasPtr(v.GetUnknown(false, false));
        }
    } catch (...) {}

    // ??????????????? img ??Â∞???????????????Á∫?
    int w = defW, h = defH;
    if (pThumb) {
        UINT tw = 0, th = 0;
        pThumb->get_width(&tw); pThumb->get_height(&th);
        if (tw > 0 && th > 0) { w = (int)tw; h = (int)th; }
    }
    s_dsBtnW = w; s_dsBtnH = h;
    canvas->Create(w, h, vtMissing, vtMissing);

    bool drawn = false;
    if (pThumb) {
        try {
            canvas->CopyEx(0, 0, pThumb, CANVAS_ALPHATYPE::CA_REMOVEALPHA,
                           w, h, 0, 0, w, h, Ztl_variant_t());
            drawn = true;
        } catch (...) {}
    }

    if (!drawn) {
        // ???????????????????????????
        int cx = w / 2, cy = h / 2;
        canvas->DrawRectangle(cx - 7, cy - 7, 14, 14, 0xFFE09020u);
        canvas->DrawRectangle(cx - 5, cy - 5, 10, 10, 0xFF202020u);
    }
    return canvas;
}

static void DSBtn_Redraw() {
    if (!s_dsLayer) return;
    IWzCanvasPtr canvas = DSBtn_BuildCanvas();
    if (!canvas) return;
    s_dsLayer->RemoveCanvas(0);
    s_dsLayer->InsertCanvas(canvas, 0, 255, 255, 100, 100);
    s_dsLayer->width  = s_dsBtnW;
    s_dsLayer->height = s_dsBtnH;
    s_dsCanvas = canvas;
}

static void DSBtn_EnsureCreated() {
    if (s_dsCreated) return;
    auto gr = get_gr();
    if (!gr || !CWndMan::IsInstantiated()) return;
    int sw = get_screen_width(), sh = get_screen_height();
    s_dsPosX = kDSPadX;
    s_dsPosY = sh / 2 + 75 - kDSAboveCheckin;

    IWzCanvasPtr initial = DSBtn_BuildCanvas();
    if (!initial) return;
    s_dsLayer = gr->CreateLayer(0, 0, s_dsBtnW, s_dsBtnH, kDSLayerZ,
                                static_cast<IUnknown*>(initial), vtMissing);
    if (!s_dsLayer) return;
    {
        IUnknownPtr hudOrigin;
        auto wndMan = CWndMan::GetInstance();
        if (wndMan)
            hudOrigin = static_cast<IUnknown*>(wndMan->GetOrgWindowEx(CWnd::Origin_LT));
        if (hudOrigin) s_dsLayer->origin = static_cast<IUnknown*>(hudOrigin);
    }
    s_dsLayer->width   = s_dsBtnW;
    s_dsLayer->height  = s_dsBtnH;
    s_dsLayer->color   = 0xFFFFFFFF;
    s_dsLayer->visible = 1;
    s_dsLayer->RelMove(s_dsPosX, s_dsPosY);
    s_dsCanvas  = initial;
    s_dsCreated = true;
    play_ui_sound(L"BtMouseOver");
}

static bool DSBtn_HitTest(int x, int y) {
    if (!s_dsVisible || !s_dsLayer) return false;
    if (x < s_dsPosX || y < s_dsPosY ||
        x >= s_dsPosX + s_dsBtnW || y >= s_dsPosY + s_dsBtnH)
        return false;
    return true;
}

void DamageSkinButton_HandleMouseMessage(UINT msg, WPARAM wParam, LPARAM lParam, LRESULT* /*plResult*/) {
    if (!s_dsCreated || !s_dsVisible) return;
    int x = static_cast<short>(lParam & 0xFFFF);
    int y = static_cast<short>((lParam >> 16) & 0xFFFF);
    if (msg == WM_MOUSEMOVE) {
        bool inside = DSBtn_HitTest(x, y);
        if (inside != s_dsHover) {
            s_dsHover = inside;
            if (inside) play_ui_sound(L"BtMouseOver");
            DSBtn_Redraw();
        }
        return;
    }
    if (msg == WM_LBUTTONDOWN) {
        if (DSBtn_HitTest(x, y)) { s_dsDown = true; DSBtn_Redraw(); }
        return;
    }
    if (msg == WM_LBUTTONUP) {
        if (s_dsDown && DSBtn_HitTest(x, y)) {
            // ?Ë∞????????????????????????????????????
            if (CUIDamageSkinPicker::ms_pInstance) {
                CUIDamageSkinPicker::ms_pInstance->Destroy();
                CUIDamageSkinPicker::ms_pInstance = nullptr;
            } else {
                new CUIDamageSkinPicker();
            }
        }
        s_dsDown = false;
        DSBtn_Redraw();
    }
}

void DamageSkinButton_Update() {
    if (!s_dsCreated || !s_dsVisible) return;
    int sw = get_screen_width(), sh = get_screen_height();
    static int lastSW = 0, lastSH = 0;
    if (sw != lastSW || sh != lastSH) {
        lastSW = sw; lastSH = sh;
        s_dsPosX = kDSPadX;
        s_dsPosY = sh / 2 + 75 - kDSAboveCheckin;
        if (s_dsLayer) s_dsLayer->RelMove(s_dsPosX, s_dsPosY);
    }
    // ?????????????Êµ???Êé????????/?Ë∞????????????Êï??
    static int lastSkin = -2;
    if (g_nDamageSkin != lastSkin) {
        lastSkin = g_nDamageSkin;
        DSBtn_Redraw();
    }
}