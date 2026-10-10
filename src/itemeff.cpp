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
// 原生状态机恢复（两点缺一不可，否则"任务到达"聊天栏提示会每帧重复刷屏）：
//   1) 原生 CUser::GetQuest(0x95CED9) 只在 LoadLayer 成功(返回非 0)时才写"本图已 appear"标志
//      this[3167]——注意 3167 是 dword 下标，实际字节偏移为 0x317C（appear→1 / default→0；
//      disasm 实证: mov dword ptr [eax+317Ch], 1）。我们 return 0 会让原生跳过该置位，故按 UOL 手动写回。
//      （旧代码把 dword 下标 3167 当字节偏移用，实际写到 CUser+0xC5F 的无关内存，本次修正。）
//   2) 原生同一成功分支还会清 CWvsContext+0x379C / +0x37BC 两个"任务通知待提示"标志。
//      这两个标志正是 GetQuest 发聊天提示的判据（A 路径条件 = pCtx[0x30B0]==0 且两者之一非零，
//      命中即 CHATLOG_ADD + play_game_sound）；我们 return 0 让原生提前 return，标志永不清零
//      → 每帧 UpdateAutoQuestAlertIcon→GetQuest 都重发提示（聊天栏刷屏）。此处复刻原生清理。
using t_CUser_LoadLayer = int(__thiscall*)(CUser*, Ztl_bstr_t, int, USERLAYER&, int*);
static t_CUser_LoadLayer CUser_LoadLayer_orig = reinterpret_cast<t_CUser_LoadLayer>(0x00941417);

// CWvsContext 单例指针变量（与 addr_common.h 的 kAddr_CWvsContext_Instance 同值）。
static const unsigned int kAddr_CWvsContext    = 0x00BE7918;
// CWvsContext 内两个"任务通知待提示"标志（GetQuest A 路径判据 / LABEL_21 清零点，disasm 实证）。
static const int kOffCtx_QuestNotifyA          = 0x379C;
static const int kOffCtx_QuestNotifyB          = 0x37BC;
// CUser 内"本图已 appear"标志（dword）。
static const int kOffUser_QuestAppeared        = 0x317C;

int __fastcall CUser_LoadLayer_hook(CUser* pThis, void* /*edx*/, Ztl_bstr_t bsUOL, int bLeft, USERLAYER& l, int* pnRepeatStartIndex) {
    const wchar_t* bstr = bsUOL.GetBSTR();
    // [2026-09-24 诊断 14] 按用户要求：打印【角色层实际加载的 img UOL】（这就是"用了哪个 img"）。
    //   只读；前 8 条必打，之后每 300ms 最多一条，上限 80 条；只用 IsBadStringPtrW 护栏。
    if (bstr && !IsBadStringPtrW(bstr, 512)) {
        static int   s_nUolLog = 0;
        static DWORD s_dwUolLast = 0;
        const DWORD dwNow = GetTickCount();
        if (s_nUolLog < 8 || (s_nUolLog < 80 && dwNow - s_dwUolLast > 300)) {
            s_dwUolLast = dwNow;
            ++s_nUolLog;
        }
    }
    if (bstr && wcsstr(bstr, L"QuestAlert") != nullptr) {
        g_qaAnyQuest = true;   // 兜底信号（UAAI hook 缺失时用）；正常由 UAAI hook 按三表覆盖
        if (wcsstr(bstr, L"appear") != nullptr) {
            g_qaAppear = true;   // 触发左侧按钮"弹出"脉冲一次
            // 诊断：统计 appear 触发节奏（原生只在"新任务到达"时走这里；限流 1 秒 1 条）
            {
                static int   s_appearCount = 0;
                static DWORD s_appearLogTick = 0;
                ++s_appearCount;
                const DWORD dwNow = GetTickCount();
                if (s_appearCount <= 3 || dwNow - s_appearLogTick > 1000) {
                    s_appearLogTick = dwNow;
                    LOG_INFO("[QA] appear #%d tick=%u", s_appearCount, dwNow);
                }
            }
            *reinterpret_cast<int*>((char*)pThis + kOffUser_QuestAppeared) = 1;   // 复刻原生：本图已 appear
            // 复刻原生成功分支的收尾：清掉"待提示"标志，否则聊天栏提示 + 音效每帧重复。
            int* pCtx = *reinterpret_cast<int**>(kAddr_CWvsContext);
            if (pCtx) {
                int* pNotifyA = reinterpret_cast<int*>((char*)pCtx + kOffCtx_QuestNotifyA);
                int* pNotifyB = reinterpret_cast<int*>((char*)pCtx + kOffCtx_QuestNotifyB);
                if (*pNotifyA != 0 || *pNotifyB != 0) { *pNotifyA = 0; *pNotifyB = 0; }
            }
        } else if (wcsstr(bstr, L"default") != nullptr) {
            *reinterpret_cast<int*>((char*)pThis + kOffUser_QuestAppeared) = 0;   // 常驻时清"已 appear"标志
        }
        return 0;   // 不挂 CAvatar 头顶图层，禁掉跟随灯泡
    }
    return CUser_LoadLayer_orig(pThis, bsUOL, bLeft, l, pnRepeatStartIndex);
}

// 任务三表状态（CWvsContext 成员；AddQuestList 的三个分组，语义由其后缀字符串实证）：
//   0x3760 = 可自动接取任务（AddQuestList a4=0）
//   0x3790 = 进行中任务（a4=1，标题后缀 "In Progress"）
//   0x37B0 = 可交任务（a4=2，标题后缀 "Pre-Completion Enabled"）★ 棕书图标信号
static const int kOffCtx_QuestListAutoStart   = 0x3760;
static const int kOffCtx_QuestListInProgress  = 0x3790;
static const int kOffCtx_QuestListPreComplete = 0x37B0;

// 任务表快照（提示闸门比较用；必须每帧刷新，见 UpdateAutoQuestAlertIcon_hook）
static int s_prevQuestListAutoStart   = -1;
static int s_prevQuestListPreComplete = -1;

// CWvsContext::UpdateAutoQuestAlertIcon(0xA08D30) 每帧由 CUserLocal::Update 调用，原生据
// "三表是否非空"决定头顶灯泡。这里 hook 它，直接读三表把状态同步给左侧固定按钮：
//   g_qaAnyQuest = 任一表非空；g_qaReady = 可交表(0x37B0)非空。
// 取代旧实现（从 GetQuest/LoadLayer 间接推导，并误读 CUser+14236）：更准确，
// 且任务全部清空时也能立刻让按钮消失（旧实现只在 GetQuest 被调用时才更新）。
// 定位用特征码（全二进制唯一命中 0xA08D30）；失败则跳过，按钮状态退回 LoadLayer 兜底信号。
using t_UpdateAutoQuestAlertIcon = void(__thiscall*)(void*);
static t_UpdateAutoQuestAlertIcon UpdateAutoQuestAlertIcon_orig = nullptr;

void __fastcall UpdateAutoQuestAlertIcon_hook(void* pThis, void* /*edx*/) {
    if (UpdateAutoQuestAlertIcon_orig) UpdateAutoQuestAlertIcon_orig(pThis);
    if (!pThis) return;
    const char* ctx = reinterpret_cast<const char*>(pThis);
    const int nPre  = *reinterpret_cast<const int*>(ctx + kOffCtx_QuestListPreComplete);
    const int nAuto = *reinterpret_cast<const int*>(ctx + kOffCtx_QuestListAutoStart);
    const bool bReady = (nPre != 0);
    const bool bAny   = bReady
                     || (*reinterpret_cast<const int*>(ctx + kOffCtx_QuestListInProgress) != 0)
                     || (nAuto != 0);
    g_qaReady    = bReady;
    g_qaAnyQuest = bAny;
    // 任务表快照：每帧在本 hook（orig 之后）刷新。GetQuest hook 读它做"本帧 vs 上一帧"比较，
    // 因此必须在 GetQuest 之后写，否则闸门永远判不出增长。
    s_prevQuestListAutoStart   = nAuto;
    s_prevQuestListPreComplete = nPre;
}

// ============================================================
// 任务到达提示闸门（根治聊天栏刷屏）
// ------------------------------------------------------------
// 原生 A 路径只看 "待提示标志" 非零就发提示(SP_4065)+音效，其"只提示一次"依赖
// LoadLayer 成功挂图层的分支（被本插件拦截后不成立）；而这两个标志还会被
// CUserLocal::Update 每 10 秒一次的 sub_A08C3C -> sub_A08C7E 反复置位。
// 因此这里不再被动依赖清标志，而是主动判定"是否真的有新任务到达"：
//   可接表(CWvsContext+0x3760) 或 可交表(CWvsContext+0x37B0) 数值变大 → 放行一次提示；
//   其余时刻清掉待提示标志(0x379C/0x37BC)，使原生 A 路径不进入。
// ============================================================
using t_CUser_GetQuest = void(__thiscall*)(CUser*);
static t_CUser_GetQuest CUser_GetQuest_orig = reinterpret_cast<t_CUser_GetQuest>(0x0095CED9);

void __fastcall CUser_GetQuest_hook(CUser* pThis, void* /*edx*/) {
    int* pCtx = *reinterpret_cast<int**>(kAddr_CWvsContext);
    if (pCtx) {
        char* ctx = reinterpret_cast<char*>(pCtx);
        const int nAuto    = *reinterpret_cast<int*>(ctx + kOffCtx_QuestListAutoStart);
        const int nPre     = *reinterpret_cast<int*>(ctx + kOffCtx_QuestListPreComplete);
        const int nNotifyA = *reinterpret_cast<int*>(ctx + kOffCtx_QuestNotifyA);
        const int nNotifyB = *reinterpret_cast<int*>(ctx + kOffCtx_QuestNotifyB);
        // 快照由 UpdateAutoQuestAlertIcon_hook 每帧刷新；此处只做"本帧 vs 上一帧"比较
        const bool bNew = (nAuto > s_prevQuestListAutoStart)
                       || (nPre  > s_prevQuestListPreComplete);
        if (!bNew && (nNotifyA != 0 || nNotifyB != 0)) {
            // 不是新任务到达：清标志 → 原生 A 路径不进入 → 不提示（防刷屏）
            *reinterpret_cast<int*>(ctx + kOffCtx_QuestNotifyA) = 0;
            *reinterpret_cast<int*>(ctx + kOffCtx_QuestNotifyB) = 0;
        }
        if (bNew || nNotifyA != 0 || nNotifyB != 0) {
            // 限流：最多 1 秒 1 条（new=1 必打），避免高频屏蔽时刷爆日志
            static DWORD s_notifyLogTick = 0;
            const DWORD dwLogNow = GetTickCount();
            if (bNew || dwLogNow - s_notifyLogTick > 1000) {
                s_notifyLogTick = dwLogNow;
                LOG_INFO("[QA] notify auto=%d pre=%d a=%d b=%d new=%d",
                         nAuto, nPre, nNotifyA, nNotifyB, (int)bNew);
            }
        }
    }
    CUser_GetQuest_orig(pThis);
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
    // ★★ [2026-09-24 收窄保护套] 原来这里的 __try/__except 把【整个原生
    //    CAvatar::PrepareActionLayer】包住，并对所有角色吞掉异常 ——
    //    等于把"所有角色动作层准备"的失败静默掉（动作层停在半成品、日志无痕）。
    //    现在只保护【我们自己加的两段】：hair-sway 的 BeginLayer（自带小保护），
    //    原生调用一律外露（它该抛就抛）。
    //    "复位自己的标志"这个原始目的改用 __finally：正常返回和异常退出都会复位，
    //    但【不吞】异常 —— 两者兼得。
    __try {
        // hair-sway：在原始调用前紧贴执行 BeginLayer（读取当前 WZ 树 canvas 弯曲成 pose bank）
        if (bSway) {
            __try { HairSway_BeginLayer(pThis, hsHairId); }
            __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        CAvatar__PrepareActionLayer(pThis, a2, i, a4);   // 原生：外露，不吞异常
    } __finally {
        g_bAnimeOverlayActive = false;
        if (bLocal) g_bLocalAvatarLoading = false;
        if (bTempSet) *pHat = nSavedHat; //  还原真实帽槽
    }
    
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
    if (g_bAnimeOverlayActive && a3 > 0 && (a3 / 10000) == 100 && g_nCurrentAnimeCapOverlay != 0) {
        a3 = g_nCurrentAnimeCapOverlay;
    }
    return CActionMan__GetCharacterImgEntry(pThis, pOut, a3);
}

// ============================================================================
void AttachItemEffectMod() {
    ATTACH_HOOK(CUser_LoadLayer_orig, CUser_LoadLayer_hook);   // 禁原生跟随头顶任务灯泡 + 记录任务态
    ATTACH_HOOK(CUser_GetQuest_orig, CUser_GetQuest_hook);     // 任务到达提示闸门（防刷屏）
    // 任务三表状态 → 左侧任务按钮（每帧刷新；特征码定位，失败则只用 LoadLayer 兜底信号）
    {
        static const char* kPattern =
            "8B C1 8B 0D ?? ?? ?? ?? 33 D2 3B CA 74 ?? 39 90 60 37 00 00";
        void* pUpdate = GetAddressByPatternQuiet(nullptr, kPattern);
        if (pUpdate) {
            UpdateAutoQuestAlertIcon_orig = reinterpret_cast<t_UpdateAutoQuestAlertIcon>(pUpdate);
            ATTACH_HOOK(UpdateAutoQuestAlertIcon_orig, UpdateAutoQuestAlertIcon_hook);
        } else {
            LOG_WARN("[QA] UpdateAutoQuestAlertIcon pattern not found; using LoadLayer signal only", 0);
        }
    }
    ATTACH_HOOK(CItemInfo__IterateItemInfo, CItemInfo__IterateItemInfo_hook);
    // 动漫皮肤：单一手术点——加载期替换帽槽 img，不再写回 AvatarLook 帽槽
    ATTACH_HOOK(CAvatar__PrepareActionLayer, CAvatar__PrepareActionLayer_hook);
    // [2026-09-27] 三点槽位探针已撤（Decode/SetAvatarLook hook 与安装点均移除）。
    ATTACH_HOOK(CActionMan__GetCharacterImgEntry, GetCharacterImgEntry_hook);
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

