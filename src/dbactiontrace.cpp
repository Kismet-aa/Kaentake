// Dual-blade alternating attack (v1) + load_item_action tracer + WZ structure dump.
//
// load_item_action @0x412929 (cdecl):
//   args: (nAction, gender, nImgID, ZArray* pFrames, a5, a6, a7)
//
// [DBDump] one-shot WZ structure dump: after the first melee load of a dual-blade
// weapon, dump the real node trees the engine resolves through its own ResMan:
//   - Character/00002003.img/zmap  + Character/00002000.img/zmap (layer order)
//   - Character/00002003.img/swingO1 + stand1/0 (body side anchors)
//   - Character/Weapon/01332000.img/swingO1 (main dagger)
//   - Character/Weapon/01342000.img/swingO1 (katara)
// Every child is logged with its resolved value so the WZ edit contract is
// derived from runtime truth, not guesses.

#include "pch.h"
#include "hook.h"
#include "ztl/ztl.h"
#include "wvs/util.h"
#include <map>
#include <string>
#include <utility>

typedef void(__cdecl* load_item_action_t)(int nAction, int a2, int nImgID,
                                          void* pFrames, int a5, int a6, int a7);

static load_item_action_t Real_LoadItemAction =
    reinterpret_cast<load_item_action_t>(0x412929);

typedef int(__thiscall* set_attack_action_t)(void* pUser, int nAction, int nSpeed,
                                             void* pSkillEntry, void* a5);

static set_attack_action_t Real_SetAttackAction =
    reinterpret_cast<set_attack_action_t>(0x92EDB2);

// parity: false = main-hand leads (katana follows body), true = off-hand leads
static bool g_dbAltParity = false;
static bool g_dbAltEnabled = true;
static bool g_dbDumpDone = false;
static bool g_dbFixEnabled = true;

static bool IsMeleePoolAction(int nAction) {
    return (nAction >= 5 && nAction <= 8) || (nAction >= 16 && nAction <= 18);
}

// Partner remap inside the same frame-count bucket:
//   3-frame swing pool: swingO1(5) / swingO2(6) / swingO3(7)
//   2-frame stab pool:  stabO1(16) / stabO2(17)
static int RemapPartnerAction(int nAction) {
    switch (nAction) {
        case 5:  return 7;
        case 6:  return 5;
        case 7:  return 6;
        default: return nAction;
    }
}

// ---------------- [DBDump] WZ structure dump ----------------

static void DbDump_Node(IWzPropertyPtr pNode, const std::wstring& path, int depth) {
    if (!pNode || depth > 5) return;
    try {
        unsigned int n = pNode->Getcount();
        IUnknownPtr pEnum = pNode->Get_NewEnum();
        if (!pEnum) return;
        IEnumVARIANTPtr pIt = pEnum;
        if (!pIt) return;

        for (unsigned int k = 0; k < n; ++k) {
            VARIANT var;
            VariantInit(&var);
            ULONG got = 0;
            if (pIt->Next(1, &var, &got) != S_OK || got == 0) {
                VariantClear(&var);
                break;
            }
            std::wstring name = L"?";
            if (var.vt == VT_BSTR && var.bstrVal) {
                name = var.bstrVal;
            }
            VariantClear(&var);

            std::wstring childPath = path + L"/" + name;
            try {
                Ztl_variant_t v = pNode->item[name.c_str()];
                if (v.vt == VT_UNKNOWN || v.vt == VT_DISPATCH) {
                    IUnknownPtr unk = (v.vt == VT_UNKNOWN) ? v.punkVal : v.pdispVal;
                    IWzPropertyPtr pChild;
                    bool bNode = false;
                    if (unk) {
                        try {
                            pChild = unk;
                            bNode = (pChild != nullptr);
                        } catch (...) {
                            bNode = false;
                        }
                    }
                    if (bNode) {
                        LOG_INFO("[DBDump] %ls <node>", childPath.c_str());
                        DbDump_Node(pChild, childPath, depth + 1);
                    } else {
                        // canvas: drill into its WZ property node (z/origin/map/head)
                        IWzCanvasPtr pCanvas;
                        bool bCanvas = false;
                        try {
                            if (unk && SUCCEEDED(unk.QueryInterface(__uuidof(IWzCanvas), &pCanvas)))
                                bCanvas = (pCanvas != nullptr);
                        } catch (...) {
                            bCanvas = false;
                        }
                        if (bCanvas) {
                            try {
                                IWzPropertyPtr pCProp = pCanvas->property;
                                if (pCProp) {
                                    LOG_INFO("[DBDump] %ls <canvas>", childPath.c_str());
                                    DbDump_Node(pCProp, childPath, depth + 1);
                                } else {
                                    LOG_INFO("[DBDump] %ls <canvas noprop>", childPath.c_str());
                                }
                            } catch (...) {
                                LOG_INFO("[DBDump] %ls <canvas propfail>", childPath.c_str());
                            }
                        } else {
                            LOG_INFO("[DBDump] %ls <unk>", childPath.c_str());
                        }
                    }
                } else if (v.vt == VT_BSTR && v.bstrVal) {
                    LOG_INFO("[DBDump] %ls = \"%ls\"", childPath.c_str(),
                             (const wchar_t*)_bstr_t(v));
                } else if (v.vt == VT_I4) {
                    LOG_INFO("[DBDump] %ls = %d", childPath.c_str(), (int)v.lVal);
                } else if (v.vt == VT_I2) {
                    LOG_INFO("[DBDump] %ls = %d", childPath.c_str(), (int)v.iVal);
                } else if (v.vt == VT_R4) {
                    LOG_INFO("[DBDump] %ls = %f", childPath.c_str(), (double)v.fltVal);
                } else {
                    LOG_INFO("[DBDump] %ls <vt=%d>", childPath.c_str(), (int)v.vt);
                }
            } catch (...) {
                LOG_INFO("[DBDump] %ls <getitem fail>", childPath.c_str());
            }
        }
    } catch (...) {
        LOG_INFO("[DBDump] %ls <enum fail>", path.c_str());
    }
}

static void DbDump_Tree(const wchar_t* sUol, int depth) {
    try {
        IWzPropertyPtr pRoot = get_rm()->GetObjectA(sUol).GetUnknown();
        if (!pRoot) {
            LOG_INFO("[DBDump] %ls <ABSENT>", sUol);
            return;
        }
        LOG_INFO("[DBDump] ===== %ls =====", sUol);
        DbDump_Node(pRoot, sUol, 1);
    } catch (...) {
        LOG_INFO("[DBDump] %ls <resolve fail>", sUol);
    }
}

// zmap dump: log the ordered z-name list of a body img (root child "zmap")
static void DbDump_Zmap(const wchar_t* sImg) {
    try {
        IWzPropertyPtr pRoot = get_rm()->GetObjectA(sImg).GetUnknown();
        if (!pRoot) {
            LOG_INFO("[DBDump] %ls <img ABSENT>", sImg);
            return;
        }
        Ztl_variant_t v = pRoot->item[L"zmap"];
        if (v.vt != VT_UNKNOWN && v.vt != VT_DISPATCH) {
            LOG_INFO("[DBDump] %ls/zmap <NO zmap node> (vt=%d)", sImg, (int)v.vt);
            return;
        }
        IWzPropertyPtr pZmap = (v.vt == VT_UNKNOWN) ? v.punkVal : v.pdispVal;
        if (!pZmap) {
            LOG_INFO("[DBDump] %ls/zmap <null>", sImg);
            return;
        }
        unsigned int n = pZmap->Getcount();
        wchar_t buf[4096];
        int o = swprintf(buf, 4096, L"count=%u [", n);
        IUnknownPtr pEnum = pZmap->Get_NewEnum();
        IEnumVARIANTPtr pIt = pEnum;
        if (pIt) {
            for (unsigned int k = 0; k < n && o < 3800; ++k) {
                VARIANT var;
                VariantInit(&var);
                ULONG got = 0;
                if (pIt->Next(1, &var, &got) != S_OK || got == 0) {
                    VariantClear(&var);
                    break;
                }
                if (var.vt == VT_BSTR && var.bstrVal) {
                    int w = swprintf(buf + o, 4096 - o, L"%ls%ls",
                                     o > 9 ? L"," : L"", var.bstrVal);
                    if (w > 0) o += w;
                }
                VariantClear(&var);
            }
        }
        o += swprintf(buf + o, 4096 - o, L"]");
        buf[o < 4096 ? o : 4095] = 0;
        LOG_INFO("[DBDump] %ls/zmap %ls", sImg, buf);
    } catch (...) {
        LOG_INFO("[DBDump] %ls/zmap <exception>", sImg);
    }
}

static void DbDump_RunOnce(int nBodyImg, int nMainItem, int nOffItem) {
    LOG_INFO("[DBDump] ============ RUN START ============");
    wchar_t uol[64];
    // zmap of the actual body img + vanilla reference body
    swprintf(uol, 64, L"Character/%08d.img", nBodyImg);
    DbDump_Zmap(uol);
    DbDump_Zmap(L"Character/00002000.img");
    // body attack action tree + a stand frame (working off-hand reference)
    swprintf(uol, 64, L"Character/%08d.img/swingO1", nBodyImg);
    DbDump_Tree(uol, 4);
    swprintf(uol, 64, L"Character/%08d.img/stand1/0", nBodyImg);
    DbDump_Tree(uol, 3);
    // both weapons
    swprintf(uol, 64, L"Character/Weapon/%08d.img/swingO1", nMainItem);
    DbDump_Tree(uol, 4);
    swprintf(uol, 64, L"Character/Weapon/%08d.img/swingO1", nOffItem);
    DbDump_Tree(uol, 4);
    // afterimage img used by the dual-blade redirect (v95 port)
    DbDump_Tree(L"Character/Afterimage/swordOL.img", 3);
    LOG_INFO("[DBDump] ============ RUN END ============");
}

// ---------------- [DBFix] in-memory WZ z-name rewrite ----------------
//
// The katara (134xxxx) ships with high-version z names ("weaponOverArmBelowHead")
// that v83's layer-order table does not know -> the off-hand canvas cannot be
// ranked and floats away. Instead of hand-editing every node in HaRepacker, we
// rewrite the z string directly on the cached WZ property object the first time
// that weapon img is used. Same technique as inlink.cpp (_inlink rewrite).

static const wchar_t* DbFix_MapZ(const std::wstring& z) {
    if (z == L"weaponOverArmBelowHead") return L"weapon";
    return nullptr;
}

static void DbFix_Node(IWzPropertyPtr pNode, const std::wstring& path, int depth,
                       int& nVisited, int& nChanged) {
    if (!pNode || depth > 6 || nVisited > 20000) return;
    try {
        const unsigned int n = pNode->Getcount();
        IEnumVARIANTPtr pIt = pNode->Get_NewEnum();
        if (!pIt) return;
        for (unsigned int k = 0; k < n; ++k) {
            VARIANT var;
            VariantInit(&var);
            ULONG got = 0;
            if (pIt->Next(1, &var, &got) != S_OK || got == 0) {
                VariantClear(&var);
                break;
            }
            std::wstring name = (var.vt == VT_BSTR && var.bstrVal) ? var.bstrVal : L"?";
            VariantClear(&var);
            ++nVisited;
            std::wstring childPath = path + L"/" + name;

            try {
                Ztl_variant_t v = pNode->item[name.c_str()];
                if (v.vt != VT_UNKNOWN && v.vt != VT_DISPATCH) continue;
                IUnknownPtr unk = (v.vt == VT_UNKNOWN) ? v.punkVal : v.pdispVal;
                if (!unk) continue;

                IWzCanvasPtr pCanvas;
                if (SUCCEEDED(unk.QueryInterface(__uuidof(IWzCanvas), &pCanvas)) && pCanvas) {
                    try {
                        IWzPropertyPtr pProp = pCanvas->property;
                        if (pProp) {
                            Ztl_variant_t vz = pProp->item[L"z"];
                            if (vz.vt == VT_BSTR && vz.bstrVal) {
                                std::wstring z = vz.bstrVal;
                                const wchar_t* pNew = DbFix_MapZ(z);
                                if (pNew) {
                                    pProp->item[L"z"] = pNew;
                                    ++nChanged;
                                    LOG_ONCE_PER_ID(nVisited + (nChanged << 20),
                                        "[DBFix] z \"%ls\" -> \"%ls\" @ %ls",
                                        z.c_str(), pNew, childPath.c_str());
                                }
                            }
                        }
                    } catch (...) {
                    }
                    continue;
                }

                IWzPropertyPtr pChild = unk;
                if (pChild) DbFix_Node(pChild, childPath, depth + 1, nVisited, nChanged);
            } catch (...) {
                // unreadable child -> skip
            }
        }
    } catch (...) {
    }
}

static void DbFix_WeaponImg(int nItemId) {
    try {
        wchar_t uol[64];
        swprintf(uol, 64, L"Character/Weapon/%08d.img", nItemId);
        IWzPropertyPtr pRoot = get_rm()->GetObjectA(uol).GetUnknown();
        if (!pRoot) {
            LOG_INFO("[DBFix] %ls <ABSENT>", uol);
            return;
        }
        int nVisited = 0, nChanged = 0;
        DbFix_Node(pRoot, uol, 0, nVisited, nChanged);
        LOG_INFO("[DBFix] %ls scanned=%d zRewritten=%d", uol, nVisited, nChanged);
    } catch (...) {
        LOG_INFO("[DBFix] item=%d <exception>", nItemId);
    }
}

// ---------------- [DBOffset] off-hand frame delay (plan A, mirrors how v95 looks) ----
//
// v95 plays ONE action per attack; the "main cut then off-hand cut" feel comes
// from the katana's own frames being a beat behind the main weapon's. Instead of
// hand-editing every katara img, shift the off-hand's merged frame index by N
// frames at compositing time. The merge target is CActionFrame::Merge@0x402442
// (this = destination frame; frames live in a 100-byte-stride array shared by
// all parts of the action).
typedef void(__thiscall* action_frame_merge_t)(int* pFrame, void* a2, void* a3, void* a4);
static action_frame_merge_t Real_ActionFrameMerge =
    reinterpret_cast<action_frame_merge_t>(0x402442);

static bool  g_dbOffsetEnabled = true;
static int   g_dbOffsetFrames = 1;      // how many frames the off-hand lags
static bool  g_loadingOffhand = false;  // inside a 134xxxx load_item_action
static char* g_offBase = nullptr;       // frames array base for that load
static int   g_offCount = 0;

// ---------------- hooks ----------------

static void __cdecl LoadItemAction_hook(int nAction, int a2, int nImgID,
                                        void* pFrames, int a5, int a6, int a7) {
    int nActionOut = nAction;
    int nKind = nImgID / 10000;

    // [DBFix] rewrite illegal (high-version) z names on first use of a weapon img
    if (g_dbFixEnabled && (nKind == 133 || nKind == 134)) {
        static std::map<int, bool> s_fixed;
        if (s_fixed.find(nImgID) == s_fixed.end()) {
            s_fixed[nImgID] = true;
            DbFix_WeaponImg(nImgID);
        }
    }

    bool bWeaponLoad = (nKind == 133 || nKind == 134) && IsMeleePoolAction(nAction);

    // [DBOffset] capture the shared frame array while the off-hand is loading
    // (attack actions only -- shifting walk/stand made the blade lag visibly)
    if (g_dbOffsetEnabled && nKind == 134 && IsMeleePoolAction(nAction)) {
        g_offBase = nullptr;
        g_offCount = 0;
        if (pFrames) {
            void* pData = *reinterpret_cast<void**>(pFrames);
            if (pData) {
                g_offBase = reinterpret_cast<char*>(pData);
                int n = *reinterpret_cast<int*>(reinterpret_cast<char*>(pData) - 4);
                if (n > 0 && n < 999) g_offCount = n;
            }
        }
        g_loadingOffhand = true;
    }
    if (g_dbAltEnabled && bWeaponLoad) {
        if (g_dbAltParity && nKind == 134) {
            nActionOut = RemapPartnerAction(nAction);
        } else if (!g_dbAltParity && nKind == 133) {
            nActionOut = RemapPartnerAction(nAction);
        }
        // unconditional (once per key) remap decision trace -- no throttle
        LOG_ONCE_PER_ID(((long long)nImgID << 12) + nAction,
            "[DB-Alt] decide imgID=%d action=%d out=%d parity=%d",
            nImgID, nAction, nActionOut, g_dbAltParity ? 1 : 0);
    }
    Real_LoadItemAction(nActionOut, a2, nImgID, pFrames, a5, a6, a7);
    if (g_loadingOffhand) {
        g_loadingOffhand = false;
        g_offBase = nullptr;
    }

    if (bWeaponLoad) {
        static int s_seenMain = 0, s_seenOff = 0, s_bodyImg = 0;
        if (nKind == 134) {
            s_seenOff = nImgID;
            s_bodyImg = 2000 + a2;
        } else {
            s_seenMain = nImgID;
        }
        if (!g_dbDumpDone && s_seenOff && s_seenMain) {
            g_dbDumpDone = true;
            DbDump_RunOnce(s_bodyImg, s_seenMain, s_seenOff);
        }
    }

    // ZArray<CActionFrame>*: data ptr at offset 0, element count at data[-4]
    int nFrames = -1;
    if (pFrames) {
        void* pData = *reinterpret_cast<void**>(pFrames);
        if (pData) {
            int n = *reinterpret_cast<int*>(reinterpret_cast<char*>(pData) - 4);
            if (n >= 0 && n < 999) {
                nFrames = n;
            }
        }
    }

    static std::map<std::pair<int, int>, DWORD> s_lastLog;
    DWORD now = GetTickCount();
    std::pair<int, int> key(nAction, nImgID);
    std::map<std::pair<int, int>, DWORD>::iterator it = s_lastLog.find(key);
    if (it != s_lastLog.end() && now - it->second < 500) {
        return;  // throttled
    }
    s_lastLog[key] = now;

    if (nActionOut != nAction) {
        LOG_INFO("[DB-Alt] remap action %d -> %d imgID=%d frames=%d parity=%d",
                 nAction, nActionOut, nImgID, nFrames, g_dbAltParity ? 1 : 0);
    } else {
        LOG_INFO("[LoadItemAction] action=%d imgID=%d frames=%d a2=%d a5=%d",
                 nAction, nImgID, nFrames, a2, a5);
    }
}

// ---- [DBOffset] merge hook (declarations hoisted above the hooks section) ----
static void __fastcall ActionFrameMerge_hook(int* pFrame, void* /*edx*/, void* a2,
                                             void* a3, void* a4) {
    if (g_dbOffsetEnabled && g_loadingOffhand && g_offBase && pFrame) {
        const int off = (int)((char*)pFrame - g_offBase);
        if (off >= 0 && off % 100 == 0) {
            int k = off / 100;
            int nk = k - g_dbOffsetFrames;
            if (nk < 0) {
                // no clamp: shifting past frame 0 means this canvas is simply not
                // drawn for that body frame (clamping duplicated canvases and
                // produced ghosting / a never-completing swing)
                return;
            }
            if (nk < g_offCount) {
                int* pTarget = reinterpret_cast<int*>(g_offBase + 100 * nk);
                LOG_ONCE_PER_ID(k + (g_offCount << 8),
                    "[DBOffset] katana frame %d -> %d (of %d)", k, nk, g_offCount);
                Real_ActionFrameMerge(pTarget, a2, a3, a4);
                return;
            }
            return;  // beyond the end -> drop as well
        }
    }
    Real_ActionFrameMerge(pFrame, a2, a3, a4);
}

// ---- two-stage swing: one key press = main cut then off-hand cut ----
// Stage 1 plays the action the engine picked; when its duration elapses we call
// CUser::SetAttackAction again with the partner action, which makes the avatar
// play a second, different swing without any extra packet (damage stays the
// single 2-segment packet produced by the existing v292 caveat).
// Duration mirrors the engine's own formula in TryDoingNormalAttack:
//     dur = *(24*action + 0xBEA560 + 16) * *(user+352) / *(24*action + 0xBEA560 + 12)
typedef void(__thiscall* user_update_t)(void* pUser);
static user_update_t Real_UserUpdate = reinterpret_cast<user_update_t>(0x930B27);

struct Stage2 {
    bool     bPending = false;
    DWORD    dwDue = 0;
    void*    pUser = nullptr;
    int      nAction = 0;
    int      nSpeed = 0;
};
static Stage2 g_stage2;
static bool g_stage2InProgress = false;
// plan B (two full actions per press) - OFF by default: v95 only plays ONE
// action per attack, the dual-blade feel comes from the off-hand frame offset.
static bool g_dbTwoStageEnabled = false;

static int GetAttackDuration(void* pUser, int nAction) {
    uintptr_t base = 0xBEA560 + 24 * nAction;
    int nDel = *reinterpret_cast<int*>(base + 16);
    int nDiv = *reinterpret_cast<int*>(base + 12);
    if (nDiv <= 0) return 0;
    int nSpeed = 0;
    if (pUser) {
        __try {
            nSpeed = *reinterpret_cast<int*>(reinterpret_cast<char*>(pUser) + 352 * 4);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            nSpeed = 0;
        }
    }
    if (nSpeed <= 0) nSpeed = 6;
    return nDel * nSpeed / nDiv;
}

static int __fastcall SetAttackAction_hook(void* pUser, void* /*edx*/, int nAction,
                                           int nSpeed, void* pSkillEntry, void* a5) {
    int ret = Real_SetAttackAction(pUser, nAction, nSpeed, pSkillEntry, a5);
    if (g_dbAltEnabled && IsMeleePoolAction(nAction) && ret == 1 && !g_stage2InProgress) {
        g_dbAltParity = !g_dbAltParity;
    }
    if (g_dbTwoStageEnabled && IsMeleePoolAction(nAction) && ret == 1 &&
        !g_stage2InProgress && pUser) {
        int nDur = GetAttackDuration(pUser, nAction);
        if (nDur > 0) {
            g_stage2.bPending = true;
            g_stage2.dwDue = GetTickCount() + (DWORD)(nDur * 55 / 100);
            g_stage2.pUser = pUser;
            g_stage2.nAction = RemapPartnerAction(nAction);
            g_stage2.nSpeed = nSpeed;
            LOG_INFO("[DB2Swing] stage1 action=%d dur=%d -> stage2 action=%d at +%d",
                     nAction, nDur, g_stage2.nAction, nDur * 55 / 100);
        } else {
            LOG_INFO("[DB2Swing] stage1 action=%d <no duration>", nAction);
        }
    }
    return ret;
}

// SEH net: CUser::Update can throw (CreateAfterimageLayer -> _com_issue_errorex)
// when WZ data is missing; an uncaught throw here terminates the process.
static void SafeCallUserUpdate(void* pUser) {
    __try {
        Real_UserUpdate(pUser);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_INFO("[DB2Swing] CUser::Update raised 0x%08X (suppressed)",
                 (unsigned)GetExceptionCode());
    }
}

static void __fastcall UserUpdate_hook(void* pUser, void* /*edx*/) {
    if (g_stage2.bPending && pUser == g_stage2.pUser &&
        (long)(GetTickCount() - g_stage2.dwDue) >= 0) {
        g_stage2.bPending = false;
        g_stage2InProgress = true;
        Real_SetAttackAction(pUser, g_stage2.nAction, g_stage2.nSpeed, nullptr, nullptr);
        g_stage2InProgress = false;
        LOG_INFO("[DB2Swing] stage2 fired action=%d", g_stage2.nAction);
    }
    SafeCallUserUpdate(pUser);
}

// v83 get_weapon_type rejects 34 (katara) while v95 accepts it -> align with 95
typedef int(__cdecl* get_weapon_type_t)(int nItemID);
static get_weapon_type_t Real_GetWeaponType =
    reinterpret_cast<get_weapon_type_t>(0x460AA0);

static int __cdecl GetWeaponType_hook(int nItemID) {
    int ret = Real_GetWeaponType(nItemID);
    if (ret == 0) {
        if (nItemID / 1000000 == 1 && nItemID / 10000 % 100 == 34) return 34;
    }
    return ret;
}

void AttachLoadItemActionTrace() {
    ATTACH_HOOK(Real_SetAttackAction, SetAttackAction_hook);
    ATTACH_HOOK(Real_LoadItemAction, LoadItemAction_hook);
    ATTACH_HOOK(Real_UserUpdate, UserUpdate_hook);
    ATTACH_HOOK(Real_ActionFrameMerge, ActionFrameMerge_hook);
    ATTACH_HOOK(Real_GetWeaponType, GetWeaponType_hook);
}
