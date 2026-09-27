#include "pch.h"

#include "hook.h"

#include "SkillDispatchFix.h"   // 公共新技能施放路由（绕过硬编码分类）

#include "WzLib/IWzCanvas.h"   // IWzCanvasPtr

#include "wvs/util.h"
#include "wvs/wnd.h"      // CWnd::GetCanvas() for the create-screen row paint
#include "wvs/clientsocket.h"   // [2026-09-22] 镜像份额上报(0x3713 sub=6): COutPacket / CClientSocket

#include "dualblade_common.h"

#include "WzLib/IWzVector2D.h"        // get_rm / get_unknown

// ★★★★★ [2026-09-21] 镜像分身建层用它 —— 让编译器生成 IWzGr2D::CreateLayer 的正确 ABI。
//   同时把 IWzGr2DLayer 的完整接口(origin/overlay/color/flip/visible/RelMove/z/size)带进来,
//   从此不再手搓 vtable 槽位 + 自编 ABI。
#include "WzLib/IWzGr2D.h"

// ★ 斜坡修正用: foothold 读取器 (weather 模块为了把灯立在地面上写的, 同一套数据)
#include "wvs/field.h"
#include "weather/lamps.h"

#include <cstring>   // strstr / memcpy

#include <cwchar>    // wcsstr

#include <intrin.h>   // _rotr / _ReturnAddress (ZSF DIAG)

// ---- [DualBlade two-hit] definitions --------------------------------------
// avatar.cpp CUser::Update_hook calls DB_RefreshDualAttackState() each frame; it
// recomputes "local player is dual blade && holding katara" into g_nDBTwoHit.
volatile int g_nDBTwoHit = 0;

// ---- [DualBlade mirror-image] 影子追打 -------------------------------------
// v83 的近战攻击 (CUserLocal::TryDoingMeleeAttack) 从不读 SHADOWPARTNER ---- 只有
// shoot attack 才在"有影子"时把伤害条目 x2 (TryDoingShootAttack var_34=2 /
// CUserRemote::OnShootAttack var_3C=2)。双刀是纯近战, 所以 v83 客户端给不了影子追打。
// 处理办法: 每帧缓存"本地玩家是否处于 SHADOWPARTNER 状态", 由 melee 的 code cave
// 读取, 把段数再 x2。同一个值会喂给 CalcDamage::PDamage(它本来就会把后半段按
// 影子技能 4111002/14111000 的等级算)、伤害数字显示、以及攻击包编码器;
// 服务端那边因为持有 SHADOWPARTNER 会把段数上限 maxattack x2, 正好配套。
//
// ★ 顶层入口 (DB_RefreshDualAttackState 每帧算):
//     g_nDBTwoHit        = job 43x && SI 134(katara)   ---- 双刀本人
//     g_nDBShadowPartner = g_nDBTwoHit && SHADOWPARTNER ---- 才允许影子追打
//     g_nDBShadowSkillId = 上面成立 ? 4331002 : 4111002 ---- 影子段比例来源
//   三个都只对"双刀+katara+挂镜像分身"成立, 其它职业/其它影分身一律不碰。
volatile int g_nDBShadowPartner = 0;

// ★ [2026-09-21 按 95] 从 SecondaryStat+0x438 读出的**真实影子技能 ID** (v95 是 +0x4B0)。
//   95 的镜像显示条件是"必须 == 4331002(镜像分身)", 不是这个值就拆掉影子。
volatile int g_nDBShadowSkillFromClient = 0;

// 定义在文件后半(PDamage cave 旁边): 影子段用哪个技能的比例
extern int   g_nDBShadowSkillId;

// ---- [DualBlade 镜像分身] "等 buff 动画播完才出现" ---------------------------
// v95 用 CUser+0x3A90 = "影子可显示时刻" 做这件事(反汇编出处见文件后半
// DB_MIRROR_DELAY_MS 那段注释块)。DB_RefreshDualAttackState 在影子状态变化的
// 当帧盖章, DB_UpdateMirrorLayers 读它 -> 到点前不建层不刷内容(看不见分身)。
#define DB_MIRROR_DELAY_MS  1000        // 95: 0x3E8
static volatile unsigned g_dwDBMirrorReadyTick = 0;   // 0 = 不等待(已就绪)

// [2026-09-23] 首击预载（定义在文件后半的 AttachDualBladeMod 之前）
void DB_PrewarmAttackResources();

extern "C" int IsRealDualBladeArmed(void);   // 定义在本文件后半（三条件判定）

void DB_RefreshDualAttackState() {
    // ★★ [2026-09-24 收口] 这里原来只判 job 43x + katara（无 subJob），而下面 9~10 个
    //    行为入口（两段伤害 / 影子段数 / 副刀行延迟 / 残影动作名 / 镜像层 / 影子包 /
    //    影子门）全部挂在 g_nDBTwoHit 上 —— 等于"一个 43x+katara 但 subJob≠1 的号
    //    照样会被改行为"。现在统一收成唯一判定 IsRealDualBladeArmed()：
    //        job ∈ 430..434  &&  盾位 img 类别 = 134  &&  subJob == 1
    //    日志同时打出旧判定值，便于一旦某人被关掉时立刻看出差在哪个条件。
    const int vOld = (DualBlade_IsDualBladeJob(DualBlade_GetCurrentJob())
                      && DualBlade_HasKatara()) ? 1 : 0;
    const int v = IsRealDualBladeArmed() ? 1 : 0;
    if (v != vOld) {
        static bool s_bLoggedDiff = false;
        if (!s_bLoggedDiff) {
            s_bLoggedDiff = true;
            LOG_INFO("[DualBlade] twohit gate tightened: job+katara=%d -> tri-cond=%d",
                     vOld, v);
        }
    }
    static int s_last = -1;
    if (v != s_last) {
        s_last = v;
        LOG_INFO("[DualBlade] twohit state -> %d", v);
        if (v != 0) {
            // ★ 状态刚成立 = 登录/换图后第一刀之前，把"第一刀才做的一次性 WZ 载入"提前做掉
            DB_PrewarmAttackResources();
        }
    }
    g_nDBTwoHit = v;

    // SHADOWPARTNER: SecondaryStat+0x42C 是一个 ZtlSecureTear 结构(8字节:
    // [+0x42C]=at / [+0x430]=cs2), 而 [+0x434] 是 fuse 的第三个参数(校验值)。
    // ★ 千万别自己写 at ^ cs ---- 那是错的! 原生 v83 的 _ZtlSecureFuse@J 真身
    //   (0x00416563) 做的是:
    //       value = __rotl(*(at+4), 5) ^ *at          ; 解密
    //       chk   = __rotr(*at ^ 0xBAADF00D, 5) + *(at+4);
    //       if (chk != cs) throw ZException(5);       ; 校验不过就抛
    //   所以这里直接调原生 fuse, 与 PrepareShadowPartnerActionLayer(0x92F02F) 完全同路。
    typedef int (__cdecl *fnZtlSecureFuseJ)(const void* pValue, unsigned nCheck);
    static fnZtlSecureFuseJ const k_fnFuseJ =
        reinterpret_cast<fnZtlSecureFuseJ>(0x00416563);

    int shadow = 0;
    unsigned atSh = 0, cs2Sh = 0, csSh = 0;
    int fuseVal = 0;
    // ★★ [2026-09-21 按 95] 从客户端读**真实的影子技能 ID**。
    //   v95 的 PrepareMirrorActionLayer 用它做显示条件:
    //       008DF8B1  call _ZtlSecureFuse
    //       008DF8B9  cmp  eax, 4215FAh        ; == 4331002(镜像分身)?
    //       008DF8BE  jnz  $LN146_15           ; ★ 不是 -> 拆掉影子
    //   95 读的是 SecondaryStat+0x4B0(值)/+0x4B8(校验), 与状态字段 +0x4A4/+0x4AC 相差 0xC。
    //   v83 我们已知状态在 +0x42C/+0x434(同样相差 8), 按同样的字段间距, 技能 ID 就在 +0x438/+0x440。
    int skillFromClient = 0;
    __try {
        void* pLocal = *reinterpret_cast<void**>(0x00BEBF98);
        if (pLocal) {
            typedef void* (__fastcall *fnGetSecondaryStat)(void* self, void* edx);
            void** vtbl = *reinterpret_cast<void***>(pLocal);
            void* pSS = reinterpret_cast<fnGetSecondaryStat>(vtbl[2])(pLocal, nullptr);
            if (pSS) {
                const char* pTear = reinterpret_cast<const char*>(pSS) + 0x42C;
                atSh = *reinterpret_cast<const unsigned*>(pTear);
                cs2Sh = *reinterpret_cast<const unsigned*>(pTear + 4);
                csSh = *reinterpret_cast<const unsigned*>(reinterpret_cast<const char*>(pSS) + 0x434);
                fuseVal = k_fnFuseJ(pTear, csSh);
                shadow = (fuseVal != 0) ? 1 : 0;

                const char* pTearSk = reinterpret_cast<const char*>(pSS) + 0x438;
                const unsigned csSk = *reinterpret_cast<const unsigned*>(
                        reinterpret_cast<const char*>(pSS) + 0x440);
                skillFromClient = k_fnFuseJ(pTearSk, csSk);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        shadow = 0;
        fuseVal = -1;
        skillFromClient = 0;
    }
    //   只有读出来正好是 4331002 才认; 读不到(0/垃圾)时退回"不因此拆除", 免得误伤。
    g_nDBShadowSkillFromClient = skillFromClient;
    static int s_lastShadow = -1;
    static int s_lastFuse = 0x7FFFFFFF;
    if (shadow != s_lastShadow || fuseVal != s_lastFuse) {
        s_lastShadow = shadow;
        s_lastFuse = fuseVal;
        LOG_INFO("[DualBlade] shadow-partner state -> %d (fuse=%d at=%08X cs2=%08X chk=%08X)",
                 shadow, fuseVal, atSh, cs2Sh, csSh);

        // ★★ [2026-09-22 按 95] 影子状态一变 => 盖一个"1 秒后才允许显示分身"的时间戳。
        //   95 是在 CUser::OnTemporaryStatChanged 里盖的(00902868 add eax,3E8h /
        //   0090286D mov [this+3A90h],eax), 我们每帧轮询同一个 SecondaryStat,
        //   用"值变化"等价实现; 读它的地方在 DB_UpdateMirrorLayers。
        //   出处与两段反汇编见 DB_MIRROR_DELAY_MS 的注释。
        if (shadow != 0) {
            g_dwDBMirrorReadyTick = GetTickCount() + DB_MIRROR_DELAY_MS;
            LOG_INFO("[DBMirror] shadow ready in %d ms (buff anim)", DB_MIRROR_DELAY_MS);
        } else {
            g_dwDBMirrorReadyTick = 0;
        }
    }
    // ★ 顶层入口: 只有"双刀(job=43x) + katara(SI=134)"才允许影子追打。
    //   别的职业(隐士/夜行者/侠盗)挂着 SHADOWPARTNER 时 shadow 一样是 1,
    //   但 v 为 0 ---- 这里必须与 v 合并, 否则会去动别人的近战段数。
    g_nDBShadowPartner = (v != 0 && shadow != 0) ? 1 : 0;

    // 影子段比例来源: 双刀+katara 挂镜像分身 -> 4331002(镜像分身自己的 x%);
    // 其它带 SHADOWPARTNER 的职业(隐士/夜行者)保持原生 4111002, 一个字都不改。
    const int nShadowSkill = (v != 0 && shadow != 0) ? 4331002 : 4111002;
    if (nShadowSkill != g_nDBShadowSkillId) {
        g_nDBShadowSkillId = nShadowSkill;
        LOG_INFO("[DualBlade] shadow ratio source -> %d", nShadowSkill);
    }
}

// [2026-09-24] 严格身份判定（job 431..434 + katara 134 + subJob 1），定义在文件后段
extern "C" int IsRealDualBladeArmed(void);

// [2026-09-24] 记录被我们覆盖掉的"攻击动作类型"原值（1..9），供非双刀时还原。
//   背景见下面 DB_ApplyWeaponAttackType 里的注释：这个字段残留 10 会让后续角色
//   的普攻直接变成 32(proneStab 趴地)，且该分支绕过我们的选码钩子（日志无痕）。
static int s_nSavedAttackType = -1;

// 主手武器 id（定义在本文件靠后；此处提前声明）
static int DualBlade_GetMainWeaponItemId(void);

// ★ [2026-09-24] 按【引擎自己的语义】取"攻击动作类型"：主手武器 img 的 info/attack。
//   用途：非真双刀时把被我们写坏的 CUserLocal+0x4F8 还原成正确值 —— 不能靠猜，
//   否则等于用错的类型查武器动作行（取到别的武器的动作码）。
//   引擎写这个字段的来源就是武器 info/attack（v95 里 katara 的 info/attack = 10
//   才让类型变 10；v83 不读副手，所以由我们补）。
static int DB_GetEngineAttackTypeFromWeapon(void) {
    const int nId = DualBlade_GetMainWeaponItemId();
    if (nId <= 0) {
        return -1;
    }
    wchar_t szPath[128];
    _snwprintf_s(szPath, _countof(szPath), _TRUNCATE,
                 L"Character/Weapon/%08d.img/info", nId);
    try {
        IWzPropertyPtr pInfo = get_rm()->GetObjectA(szPath).GetUnknown();
        if (pInfo) {
            Ztl_variant_t vA = pInfo->item[L"attack"];
            if (vA.vt == VT_I4 || vA.vt == VT_I2 || vA.vt == VT_UI4 || vA.vt == VT_UI2) {
                const int nType = static_cast<int>(vA);
                if (nType >= 1 && nType <= 9) {
                    return nType;
                }
            }
        }
    } catch (...) {
    }
    return -1;
}

// ★ [2026-09-25] 只读：某武器 img 里某动作节点有几帧（-1 = 节点取不到）。
//   用途：证明"身体层有、武器层没有"这一类缺口 —— 码 17(stabO2) 被抽中后 4 秒即崩
//   （00:35:55 抽 17 → 00:35:59 崩 0x4031FE），若这把武器的 stabO2 取不到，
//   缺口就在武器数据这侧，用 imgpatch --copyfrom 从同族武器补。
static int DB_ProbeWeaponFrames(int nWeaponId, const wchar_t* pName) {
    if (nWeaponId <= 0 || !pName) {
        return -1;
    }
    wchar_t szPath[192];
    _snwprintf_s(szPath, _countof(szPath), _TRUNCATE,
                 L"Character/Weapon/%08d.img/%ls", nWeaponId, pName);
    try {
        IWzPropertyPtr pNode = get_rm()->GetObjectA(szPath).GetUnknown();
        if (!pNode) {
            return -1;
        }
        int n = 0;
        for (int i = 0; i < 64; ++i) {
            wchar_t szF[16];
            _snwprintf_s(szF, _countof(szF), _TRUNCATE, L"%d", i);
            if (!pNode->item[szF].GetUnknown()) {
                break;
            }
            ++n;
        }
        return n;
    } catch (...) {
        return -1;
    }
}

// ---- [武器攻击动作类型] CUserLocal+0x4F8 -----------------------------------
// IDA(v83) 实证：普攻入口 TryDoingNormalAttack @0x95735B `mov ecx,[esi+4F8h]`
//   -> get_random_melee_attack_action(type, nWT, NULL, 0, rand)
// 引擎按 type 查"武器攻击动作表"（原生只有 18 行 = 类型 1..9；
// actiontable_expand 已把三张表搬到自己的缓冲、容量扩到 kWeaponAttackTypeMax，
// 并按配置填了 type 10 = 双刀/katara 的行）。
// v83 的类型只由主手推出，没有"副手覆盖"这条路径（95 才有：katara 的 nAttack），
// 这里补上它 ---- 普攻于是取到 D 系列动作，且不需要 hook 任何选码函数。
void DB_ApplyWeaponAttackType(void* pUser) {
    if (!pUser) {
        return;
    }
    // 只对本机 CUserLocal 生效（本 hook 挂在 CUser 上，远程玩家对象不碰）
    if (pUser != *reinterpret_cast<void**>(0x00BEBF98)) {
        return;
    }
    // ★ [2026-09-25] 换装/类型变化时才打（最多 8 行）：攻击类型 + 主手武器 id + 该武器 O 族帧数。
    {
        static int s_lastType = -999, s_lastWpn = -999;
        static int s_nLines = 0;
        const int nType = *reinterpret_cast<int*>(reinterpret_cast<char*>(pUser) + 0x4F8);
        const int nWpn = DualBlade_GetMainWeaponItemId();
        if (s_nLines < 8 && (nType != s_lastType || nWpn != s_lastWpn)) {
            s_lastType = nType;
            s_lastWpn = nWpn;
            ++s_nLines;
            LOG_INFO("[Look] attackType=%d weapon=%d frames swingO1=%d swingO2=%d stabO1=%d stabO2=%d",
                     nType, nWpn,
                     DB_ProbeWeaponFrames(nWpn, L"swingO1"),
                     DB_ProbeWeaponFrames(nWpn, L"swingO2"),
                     DB_ProbeWeaponFrames(nWpn, L"stabO1"),
                     DB_ProbeWeaponFrames(nWpn, L"stabO2"));
        }
    }
    // ★ [2026-09-25] 数据契约校验（只读）—— 把"隐式约定"变成运行时可见。
    //
    //   约定（D 系普攻打法成立的前提）：
    //     · 身体 00002000.img 必须有 swingD1/swingD2/stabD1 的【引用帧】（缺 → 注册整体中止，另见 ActionTable）
    //     · 【武器 img 必须有同名节点的真帧，且帧序与身体 D 引用表 1:1】
    //         swingD1 = swingO2/0, swingO2/2, swingO2/1, swingOF/3
    //         swingD2 = swingO2/0, swingO2/2, swingO2/1, swingOF/0
    //         stabD1  = stabO1/0, stabO1/1, swingO3/2, stabT1/2
    //       缺节点 → 武器层空画布（MCS 整单拦截，刀消失）；帧序不符 → 主刀/副刀脱手。
    //       （0133*/0134* 全族已用 `imgpatch --makeact` 铺好；这里只是每次换装核一遍。）
    {
        static int s_lastChkW = -999, s_lastChkS = -999, s_nChk = 0;
        int DualBlade_GetShieldItemId(void);        // 定义在本文件后半（副手/盾位）
        int nShield = 0;
        int nWpn2 = 0;
        __try {
            nWpn2 = DualBlade_GetMainWeaponItemId();
            nShield = DualBlade_GetShieldItemId();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            nWpn2 = 0;
            nShield = 0;
        }
        if (s_nChk < 12 && (nWpn2 != s_lastChkW || nShield != s_lastChkS)) {
            s_lastChkW = nWpn2;
            s_lastChkS = nShield;
            ++s_nChk;
            const int aW[3] = { DB_ProbeWeaponFrames(nWpn2, L"swingD1"),
                                DB_ProbeWeaponFrames(nWpn2, L"swingD2"),
                                DB_ProbeWeaponFrames(nWpn2, L"stabD1") };
            const int aK[3] = { DB_ProbeWeaponFrames(nShield, L"swingD1"),
                                DB_ProbeWeaponFrames(nShield, L"swingD2"),
                                DB_ProbeWeaponFrames(nShield, L"stabD1") };
            const bool bMainOk = (aW[0] == 4 && aW[1] == 4 && aW[2] == 4);
            const bool bKatOk = (nShield <= 0)
                             || (aK[0] == 4 && aK[1] == 4 && aK[2] == 4);
            if (bMainOk && bKatOk) {
                LOG_INFO("[WpnContract] OK main=%d(katara=%d) D-frames 4/4/4",
                         nWpn2, nShield);
            } else {
                LOG_WARN("[WpnContract] D real-frames MISSING/mismatched! "
                         "main=%d(%d/%d/%d) katara=%d(%d/%d/%d) expect 4/4/4 "
                         "-> 主刀/副刀会脱手，用 imgpatch --makeact 补",
                         nWpn2, aW[0], aW[1], aW[2], nShield, aK[0], aK[1], aK[2]);
            }
        }
    }
    // [2026-09-27] 双刀诊断探针群（诊断 11/12/15：AtkFld/RealAct/肤色签名）已撤。
    // ★★ [2026-09-24 修复：动作码 32(proneStab) 导致"头在地上"]
    //   IDA(CUserLocal::TryDoingNormalAttack) 实证有一条特殊分支：
    //       v17 = *(this + 348) & 0xFFFFFFFE;
    //       if (v17 == 10) random_melee_attack_action = v15 ? 32 : -1;   // 32 = proneStab
    //   即"攻击动作类型 = 10"时，引擎【不调用选码函数】，直接用 32(趴地)。
    //   而我们下面会把 +0x4F8 写成 10；一旦切到别的角色（同一进程），这个 10 会残留
    //   -> 那个角色普攻就变成"趴地动作"（头在地上、身体还在挥），且绕过了我们的钩子
    //      （所以日志里看不到任何痕迹）。
    //   修法：写入前把原值记下来；非真双刀时把它还回去。
    int* pType = reinterpret_cast<int*>(reinterpret_cast<char*>(pUser) + 0x4F8);
    if (!IsRealDualBladeArmed()) {
        // ★★ [2026-09-24 修复] 非真双刀：只要字段是 10（我们写过的值）就必须还原。
        //   病因（本文件上面的 IDA 注释已写明）：引擎在 type==10 时【不调用选码函数】，
        //   直接用 32(proneStab) —— 表现就是"多出一套动作 / 动作不对 / 立刻立正"，
        //   而且日志里看不到任何选码痕迹（因为压根没走选码）。
        //   旧代码只在"手上有保存值(1..9)"时还原一次：一旦切过角色，s_nSavedAttackType
        //   已被消费(-1)或属于上一个角色 -> 残留的 10 会永久留在字段里（新手也中招）。
        //   现在：每帧检查；优先用同角色的保存值，否则按【武器自己 info/attack】还原
        //   （这就是引擎填这个字段的语义来源），还原后打一行日志。
        if (*pType == kDualBladeAttackType) {
            int nBack = -1;
            if (s_nSavedAttackType >= 1 && s_nSavedAttackType <= 9) {
                nBack = s_nSavedAttackType;
            } else {
                nBack = DB_GetEngineAttackTypeFromWeapon();
            }
            s_nSavedAttackType = -1;
            if (nBack >= 1 && nBack <= 9) {
                *pType = nBack;
                LOG_INFO("[DualBlade] stale attack-type 10 -> %d (not armed; from weapon info/attack)",
                         nBack);
            } else {
                static bool s_bWarnedStale = false;
                if (!s_bWarnedStale) {
                    s_bWarnedStale = true;
                    LOG_WARN("[DualBlade] stale attack-type 10 but weapon info/attack unavailable; "
                             "left as is (engine will play proneStab)", 0);
                }
            }
        }
        return;
    }
    const int nCur = *pType;
    if (nCur == kDualBladeAttackType) {
        return;   // 已经是我们要的类型（上一次写进去的），无需再写
    }
    // ★ 自校验：这是"攻击动作类型"，正常值必然落在 1..9（引擎原本的合法区间）。
    //   注意要【排除我们自己写入的 kDualBladeAttackType】----否则第二帧起就会把
    //   自己写进去的值当成"认错字段"（曾经这样误报过一次）。
    //   观测到 1..9 之外的值才说明字段认错了 ---- 宁可不改（只警告一次，便于回退）。
    if (nCur < 1 || nCur > 9) {
        static bool s_bWarned = false;
        if (!s_bWarned) {
            s_bWarned = true;
            LOG_WARN("[DualBlade] attack-type field @+0x4F8 = %d (expect 1..9), override disabled",
                     nCur);
        }
        return;
    }
    // ★ [2026-09-24] 覆盖前先记下原值：切到别的角色（非真双刀）时要还回去，
    //   否则残留的 10 会让那个角色的普攻变成 32(proneStab 趴地)。
    s_nSavedAttackType = nCur;
    *pType = kDualBladeAttackType;
    LOG_INFO("[DualBlade] weapon attack type %d -> %d (katara equipped)",
             nCur, kDualBladeAttackType);
}




// Set when the user picks the dual-blade entry; cleared at create-packet send time.

// The UI always runs with race=0 (adventurer) so its canvas is valid; only the

// wire race value is rewritten to 8 (server case 8 -> DualBladeCreator).

static bool g_bWantDualBlade = false;

// Tracks the LAST selected race button (true = dual blade). The OFF-animation cave

// reads this so it can clear the dual-blade highlight at (635,80) when the user

// switches to another race; g_bWantDualBlade (this-click intent) is consumed at

// create-packet send time, so it cannot drive the OFF clearing.

static bool g_bLastWasDualBlade = false;



// ZAllocEx<ZAllocAnonSelector>::Alloc selector instance; read from the B8 immediate at

// the ZAlloc call site at attach time (never hard-code, build-independent).

static unsigned int g_nZAllocPool = 0;



// ============================================================

// Dual Blade - character creation entry unlock

//

// Reverse-engineering (Angel.exe v83):

//   sub_6182E9 = CLogin job-select OnButtonClicked. The 9th job slot (v4 == 8, dual

//     blade) natively only toggles the lock byte CLogin+0x564 (0->1, 1->0). It NEVER

//     writes CLogin+0x532 (the race value).

//   sub_5F7E7A = create-character send packet (confirmed via IDA): COutPacket(22);

//     EncodeStr(name); Encode4(*(this+0x532))[=race]; 8x Encode4(appearance);

//     Encode1(*(this+0x564)); SendRequest.

//   => natively the race the server receives is always 0/1/2, so a dual blade char

//      can never be made.

//

// CRASH FIX (verified): writing race = 8 into CLogin+0x532 makes the client try to

//   draw a non-existent dual-blade UI canvas (race=8 has no WZ art). GetCanvas returns

//   NULL and the client crashes at exe+0x61FBA2 (`push [esi+0x35]` on a null canvas).

//   Reference: gms-95 dual blade uses race=1 (adventurer family) + subJob=1; the UI

//   stays on the adventurer canvas and only the wire value distinguishes dual blade.

//

// This patch (per 95 logic): the dual-blade entry only sets g_bWantDualBlade and keeps

//   race = 0 (adventurer) so the UI canvas is valid. AttachDualBladeSendPatch then

//   rewrites the Encode4(race) argument to 8 at send time, so the packet carries

//   race = 8 -> server CreateCharHandler case 8 -> DualBladeCreator.

//

// All address-free: located by signature, never hard-coded RVA.

// ============================================================





void AttachDualBladeRaceEntry();   // fwd decl (defined below)

void AttachDualBladeButton();      // fwd decl (defined below)

void AttachDualBladeSendPatch();   // fwd decl (defined below)

void AttachDualBladeClone();       // fwd decl (defined below)

void AttachDualBladeHighlight();    // fwd decl (defined below)

void AttachDualBladeJobName();     // fwd decl (defined below)

void AttachCUIStatJobText();      // fwd decl (defined below)

void AttachDualBladeTabFix();      // fwd decl (defined below)

void AttachDualBladeWeaponFix();   // fwd decl (defined below; PATCH A/B weapon fix)
void AttachDualBladeAttackRectFix();  // PATCH R: 攻击范围RECT解密安全闸(防ZException闪退)



void AttachRaceBtnShrink();       // fwd decl (defined below)



// ============================================================

// 暗影双刀技能 -> 公共施放路由注册（SkillDispatchFix）

// 每个技能按类型注册到客户端原生施放路径（melee/buff/summon），

// 绕开 v83 DoActiveSkill 的硬编码分类。类型依据 Skill.wz 数据判定：

//   melee  = 有 weapon=33(主手刀)+subWeapon=34(katara) + 攻击动作 + damage

//   buff   = action=alert* / skillType=2，有持续 time

//   summon = 有 summon/mob 子节点（召唤物）

// ============================================================

void RegisterDualBladeSkillDispatch() {

    // 路由依据：95 DoActiveSkill 分发树逆向 + kinoko(95服务端) Thief.java 权威技能表
    //   melee     = 95 里 case -> DoActiveSkill_MeleeAttack
    //   buffSelf  = statChange flag=1（自身）
    //   buffParty = statChange flag=2（组队，FindParty）
    //   prepare   = 蓄力技能（finalCut/monsterBomb）
    //   jump      = BoundJump（二段跳）
    //   summon    = 召唤物（包 91）

    // 1转/2转

    RegisterSkillDispatch(4301001, kDispMelee);     // 三段刺击 TRIPLE_STAB

    RegisterSkillDispatch(4301002, kDispBuffSelf);  // 双刀狂化 KATARA_BOOSTER（95 为双武器 booster，暂走自身 buff）

    RegisterSkillDispatch(4311001, kDispBuffSelf);  // 自我敏捷 SELF_HASTE（自身 buff）

    RegisterSkillDispatch(4311002, kDispMelee);     // fatalBlow

    RegisterSkillDispatch(4311003, kDispMelee);     // slashStorm1

    // 3转

    RegisterSkillDispatch(4321000, kDispBuffSelf);  // 旋风 TORNADO_SPIN（自身 buff，95 另带客户端计时器）

    RegisterSkillDispatch(4321001, kDispMelee);     // 旋风攻击 TORNADO_SPIN_ATTACK

    RegisterSkillDispatch(4321002, kDispMelee);     // 闪光弹 FLASHBANG

    RegisterSkillDispatch(4321003, kDispJump);      // ★二段跳 FLASH_JUMP_DB（BoundJump；此前误注册 Summon 导致无效）

    // 4转

    RegisterSkillDispatch(4331000, kDispMelee);     // bloodyStorm

    RegisterSkillDispatch(4331002, kDispBuffSelf);  // ★镜像分身 MIRROR_IMAGE（自身 buff，rShadowPartner==4331002）

    RegisterSkillDispatch(4331003, kDispMelee);     // ★猫头鹰之灵 OWL_SPIRIT（95 走 MeleeAttack，owlDead 为命中动作；此前误注册 Buff 导致无效）

    RegisterSkillDispatch(4331004, kDispMelee);     // upperStab

    RegisterSkillDispatch(4331005, kDispMelee);     // ★俯冲突击 FLYING_ASSAULTER（95 走 MeleeAttack；此前误注册 Summon 导致无效）

    // 5转

    RegisterSkillDispatch(4341000, kDispBuffParty); // 勇士 MAPLE_WARRIOR_DB（组队 buff）

    RegisterSkillDispatch(4341002, kDispPrepare);   // 终极斩 FINAL_CUT（95 走蓄力 Prepare）

    RegisterSkillDispatch(4341003, kDispPrepare);   // 怪物炸弹 MONSTER_BOMB（此前误注册 Summon 导致无效）
    RegisterPrepareRelease(4341002, kPrepMelee);  // 终极斩蓄满 -> 近战结算（发包 + 伤害）
    RegisterPrepareRelease(4341003, kPrepMelee);  // 怪物炸弹蓄满 -> 投掷结算（v83 无投掷处理器，投掷物命中亦回调 TryDoingMeleeAttack）

    RegisterSkillDispatch(4341004, kDispMelee);     // 突袭 SUDDEN_RAID（95 带 m_rush 冲刺）

    RegisterSkillDispatch(4341005, kDispMelee);     // 地狱锁链 CHAINS_OF_HELL（95 需暗处+拉拽，暂按近战放）

    RegisterSkillDispatch(4341006, kDispSummon);    // 镜像目标 MIRRORED_TARGET（召唤分身，需镜像分身 buff 先激活）

    RegisterSkillDispatch(4341007, kDispBuffParty); // 荆棘 THORNS（95 flag=2）

    RegisterSkillDispatch(4341008, kDispBuffSelf);  // 英雄之意志
}

// ============================================================
// PATCH TRD：双刀普攻两段伤害错开显示（客户端本地显示延迟）[2026-09-20]
//
// 95 机制：TryDoingMeleeAttack 对普攻(type10 双持)每怪产生 2 行伤害，
// 显示注册 CMob::AddDamageInfo 的时间戳带行延迟
//   v569 = (行号 % 2 != 0) ? 240ms : 0        // 副刀行延后 240ms
// ---- 即"主刀命中帧出第一段，副刀命中帧出第二段"。
//
// v83 对应点：TryDoingMeleeAttack @0x952780 起的显示注册调用链
//   952780  push dword ptr [esi+90h]
//   95277D  mov  eax, [esi+10h]        ; 时间基
//   952786  add  eax, [ebp-30h]        ; + v302
//   952789  push [ebp+18h]             ; 行号 i
//   95278C  add  eax, [ebp-5Ch]        ; + v121[4]  ← 原生行延迟字段
//   9527A0  push eax                   ; tDelayedProcess
//   9527AC  call sub_66B05E            ; 伤害数字显示注册
// 各行时间戳相同 -> 两段同帧弹出。
//
// v83 原生已具备行延迟机制（无需另造）：
//   - v121[4] per-row 字段（@0x95278C 参与时间戳）
//   - 先例：loc_4DD5CB(5102003) 用 "i != 1 ? 80 : 350" 两段错开
//   - sub_942A5E(skillId, i, attackCount) 按行返回延迟（仅 3 个技能 ID 生效）
//   - dword_B3D1A8[i] * (攻速+10) / 16 行延迟表（与 95 同款公式）
//
// 本 cave 在时间戳求和处按行号追加 240ms，复用原生机制：
//   条件 = 行号 i != 0（副刀行）&& skillId == 0（普攻）&& attackCount == 2（两段）
// 仅影响本地显示，发出的伤害包与服务端结算完全不变。
// ============================================================
static const unsigned char kRowDelayOrig[12] = {
    0xFF, 0xB6, 0x90, 0x00, 0x00, 0x00,   // push dword ptr [esi+90h]
    0x03, 0x45, 0xD0,                      // add eax, [ebp-30h]
    0xFF, 0x75, 0x18,                      // push [ebp+18h]  (行号 i)
};
static const DWORD kRowDelayBack = 0x0095278C;   // 原 add eax, [ebp-5Ch]

__declspec(naked) void DualBlade_RowDelay_cave() {
    __asm {
        push    dword ptr [esi+90h]      // 重放被接管的第 1 条
        add     eax, [ebp-30h]           // 重放被接管的第 2 条
        // ★ 顶层入口: 双刀(job 43x) + katara(SI 134)。
        //   下面三条(i!=0 / skillId==0 / attackCount==2)是"行延迟"的形状条件,
        //   任何别的来源凑出"普攻+两段"都会被连带延迟, 所以这里必须先过职业门禁。
        cmp     dword ptr [g_nDBTwoHit], 0
        je      no_delay
        cmp     dword ptr [ebp-10h], 0   // skillId == 0 -> 普攻
        jne     no_delay
        // ★ 副刀行 = 奇数行。原来还卡了 `attackCount == 2`, 但挂上镜像分身后
        //   段数会 x2(双持 2 -> 4), 那个条件永远不成立 -> 副刀行的 240ms 延迟
        //   整个失效(实测"主副刀间隔没了")。这里改成只看行号奇偶, 对 2 段和
        //   4 段都成立, 影子段也保持同样的节奏。
        test    byte ptr [ebp+18h], 1
        jz      no_delay
        add     eax, 0F0h                // 副刀行 +240ms
no_delay:
        push    [ebp+18h]                // 重放被接管的第 3 条
        jmp     kRowDelayBack
    }
}

void AttachDualBladeRowDelay() {
    static const char* kPattern =
        "FF B6 90 00 00 00 03 45 D0 FF 75 18";
    unsigned char* p = (unsigned char*)GetAddressByPatternQuiet(NULL, kPattern);
    if (!p) {
        LOG_WARN("[DualBlade] row-delay pattern not found, skip");
        return;
    }
    if (memcmp(p, kRowDelayOrig, sizeof(kRowDelayOrig)) != 0) {
        LOG_WARN("[DualBlade] row-delay unexpected bytes @0x%08X, skip",
                 (unsigned)(uintptr_t)p);
        return;
    }
    CodeCave((uintptr_t)p, &DualBlade_RowDelay_cave, sizeof(kRowDelayOrig));
    LOG_INFO("[DualBlade] row-delay cave @0x%08X (second row +240ms)",
             (unsigned)(uintptr_t)p);
}




void AttachDualBladeTwoHitDamage();   // RESTORED [2026-09-05]: v292 1->2 two-hit (defined below)

void AttachDualBladeAfterimageLayerGuard();   // [2026-09-19] PATCH S: 残影表越界兜底 (code>=162 skip)
void AttachDualBladeShadowPartnerGuard();   // PATCH SP: 4331002 影子层渲染保护(越界动作码 AV)
// void AttachDualBladeShadowRes();  // [2026-09-22 删除] PATCH SPX, 见文件尾的结论说明
void AttachDualBladeShadowSegments();  // [2026-09-21] 镜像分身段数追加 (95 factor)
void AttachDualBladeBoundJumpPath();   // [2026-09-21] 双刀二段跳接对应技能特效
void AttachDualBladeShadowSkillId();   // [2026-09-21] 影子比例来源技能切换
void AttachDualBladeMirrorReport();    // [2026-09-22] 镜像分身: 影子份额上报服务端(0x3713 sub=6)
static void AttachDualBladeShadowGate();   // [2026-09-22] 镜像分身: PDamage 影子分支开关(定义在后)

// [2026-09-23] 前置声明：本函数用到的三个符号定义在文件后半，必须先声明
extern int ActionTableExpand_FindNewActionCode(const wchar_t* pName);
static const wchar_t* DualBlade_GetMainAfterImage(void);
static const wchar_t* DualBlade_GetKataraAfterImage();

// ============================================================================
// [2026-09-23] 首击预载 —— 修"每次登录游戏后的第一下攻击短暂卡屏"
// ----------------------------------------------------------------------------
// 病因：第一刀才会第一次去 wz 取这些东西（GetObjectA 会真的解包 .img）：
//   * 主手武器的 Character/Weapon/<id>.img/info       (DualBlade_GetMainAfterImage)
//   * 副手 katara 的 Character/Weapon/<id>.img/info   (DualBlade_GetKataraAfterImage)
//   * 残影节点       Character/Afterimage/<名>/0       (RegisterAfterimage 重定向后要的)
// 提前到"双刀+katara 状态刚成立"那一帧取一遍，缓存就热了，第一刀不再卡。
// 只做一次；任何异常都吞掉（预载失败不影响战斗逻辑）。
// ============================================================================
static void DB_PrewarmAttackResourcesInner() {
    const wchar_t* pMain = DualBlade_GetMainAfterImage();
    const wchar_t* pKat  = DualBlade_GetKataraAfterImage();
    try {
        wchar_t szUol[128];
        if (pMain) {
            _snwprintf_s(szUol, _countof(szUol), _TRUNCATE,
                         L"Character/Afterimage/%ls/0", pMain);
            get_rm()->GetObjectA(szUol);
        }
        if (pKat) {
            _snwprintf_s(szUol, _countof(szUol), _TRUNCATE,
                         L"Character/Afterimage/%ls/0", pKat);
            get_rm()->GetObjectA(szUol);
        }
        // 普攻行(type 10)用到的三个自定义动作码，顺手把查表缓存热起来
        ActionTableExpand_FindNewActionCode(L"swingD1");
        ActionTableExpand_FindNewActionCode(L"swingD2");
        ActionTableExpand_FindNewActionCode(L"stabD1");
    } catch (...) {
    }
    // ★ 日志名要避开 debug.cpp 的静音表(含 "fterimage"/"main weapon")，否则这行永远看不到
    LOG_INFO("[DualBlade] attack-res preload: main=%ls katara=%ls",
             pMain ? pMain : L"-", pKat ? pKat : L"-");
}

void DB_PrewarmAttackResources() {
    static bool s_bPrewarmed = false;
    if (s_bPrewarmed) {
        return;
    }
    s_bPrewarmed = true;
    __try {
        DB_PrewarmAttackResourcesInner();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_WARN("[DualBlade] prewarm threw code=0x%08X (ignored)", (unsigned)GetExceptionCode());
    }
}

// [2026-09-27] 二分开关：KAENTAKE_NO_DUALBLADE=1 时跳过双刀全部 hook/cave 安装
// （身份判定函数仍可用，只是不再挂钩子）。用于定位闪退来源。
static bool DualBladeMod_DisabledByEnv() {
    char sBuf[8] = {};
    return GetEnvironmentVariableA("KAENTAKE_NO_DUALBLADE", sBuf, sizeof(sBuf)) > 0
        && sBuf[0] == '1';
}

void AttachDualBladeMod() {
    if (DualBladeMod_DisabledByEnv()) {
        LOG_WARN("[DualBlade] DISABLED by KAENTAKE_NO_DUALBLADE (binary search)");
        return;
    }

    // v83 real create flow (IDA-verified): char-select -> click "create" button ->

    // 3-popup (Adventurer id=1000 / Cygnus id=1001 / Aran id=1002 / Back id=1003,

    // sub_61747F -> sub_616283(race)) -> create screen (name/appearance) -> final

    // confirm -> sub_5F7E7A sends {name, race@CLogin+0x214, 8xappearance, +0x234}.

    // Dual blade = 4th popup entry (id=1004). Clicking it routes through the NATIVE

    // adventurer flow (race=0, valid UI canvas) and sets g_bWantDualBlade; the create

    // packet's wire race is then rewritten to 8 (server case 8 -> DualBladeCreator).

    // NOTE: the earlier create-screen slot-8 hijack is DISABLED - it made normal

    // creation send race=8 -> server built a 430 char -> client crashed rendering it.

    AttachDualBladeRaceEntry();   // 三个种群界面点击处理（id=1004 -> 走冒险家 + 设标志）

    AttachDualBladeButton();      // 三个种群界面加第4个"双刀"按钮（复用冒险家 UOL/图）

    AttachDualBladeSendPatch();   // 发包时把 race 改写为 8（服务端 case 8 建双刀）

    AttachDualBladeHighlight();   // 选中指示画到双刀按钮位置（点双刀高亮双刀）

    AttachDualBladeJobName();     // 底部状态栏职业名（get_job_name 430-434 返回双刀名）

    AttachCUIStatJobText();      // 能力值面板职业名（430-434 走 get_job_name 文字，绕开 canvas 崩）

    AttachDualBladeTabFix();   // 技能窗口(K) tab 图片/上限（43x 用 I/II/II+/III/III+/IV）

    AttachDualBladeWeaponFix();// PATCH A/B: katara(34) 识别 + 双刀技能武器校验放行
    AttachDualBladeAttackRectFix();   // PATCH R: 攻击范围RECT解密安全闸 + GetWeaponAfterImage SEH

    AttachDualBladeAfterimageLayerGuard();   // PATCH S: 残影表越界兜底 (技能扩展动作码 166 崩点)
    AttachDualBladeShadowPartnerGuard();   // PATCH SP: 镜像分身影子层渲染保护
    // [2026-09-22 删除] PATCH SPX(影子帧资源改用 4331002) —— 从未启用且已证伪,
    //   代码已删, 结论与锚点见文件尾的说明块。
    AttachDualBladeTwoHitDamage();   // RESTORED [2026-09-05]: 普攻二段伤害（v292 1->2，原本生效的机制）
    AttachDualBladeShadowSegments(); // [2026-09-21] 镜像分身: 有 SHADOWPARTNER 时对段数追加一份(95 factor)
    // AttachDualBladeShadowFlag();  // [2026-09-22 停用] 在 PDamage 调用点把 `push esi` 换成
    //   `push 1`, 想打开 arg_2C —— 实测没落到 PDamage 读的 [ebp+0x34]: 影子分支从未进入
    //   ([DBMIRROR-RATIO] 一条都没打出来), 后半段就是又独立 roll 了一遍本体伤害。
    //   开关改到 PDamage 内部判据处: AttachDualBladeShadowGate @0x7901DD。
    AttachDualBladeShadowGate();      // [2026-09-22] 镜像分身: PDamage 影子分支开关(翻段时才开)
    AttachDualBladeBoundJumpPath();  // [2026-09-21] 双刀二段跳: 接上对应技能的特效路径
    AttachDualBladeShadowSkillId();  // [2026-09-21] 镜像分身: 影子段比例取自 4331002 (95 PDamage 分叉)
    AttachDualBladeMirrorReport();   // [2026-09-22] 镜像分身: 影子份额上报服务端(0x3713 sub=6)

    RegisterDualBladeSkillDispatch();   // 双刀技能注册到公共施放路由（绕硬编码分类）
    // 前冲位移白名单已迁入 src/skillgate/（AttachSkillGateMod -> AttachSkillGateRushMove）
    AttachDualBladeRowDelay();          // 普攻两段伤害按行错开显示（副刀行 +240ms）
    // 二段跳白名单 / 双击跳跃已迁入公共模块 src/skillgate/（AttachSkillGateMod）

    AttachRaceBtnShrink();       // 创建界面 4 个种族按钮图缩小并排

}



// ============================================================



// ============================================================

// Dual Blade - race-select entry (4th race button).

//   sub_61747F = race-select OnButtonClicked: if-else chain over button ids

//     1000 -> sub_616283(this,0)  (adventurer)

//     1001 -> sub_616283(this,1)  (cygnus)

//     1002 -> sub_616283(this,2)  (aran)

//     1003 -> CLogin::ChangeStep(-1)

//   sub_616283(this, race) writes CLogin+0x532 = race (and plays the race-select sfx).

//   We detour the click handler so button 1004 (dual blade) runs the NATIVE adventurer

//   handler (a2=1000) to keep the UI on race=0, then sets g_bWantDualBlade for the send patch.

// ============================================================



static const char* kRaceClickPattern =

    "8B 44 24 04 2D E8 03 00 00 56 8B F1 74 ?? 48 74 ?? 48 74 ?? 48 75 ?? 8B 4E 6C"; // sub_61747F

static const char* kRaceSetPattern =

    "B8 A4 A8 A9 00 E8 ?? ?? ?? ?? 81 EC 28 01 00 00 53 8B D9 8B 43 70";              // sub_616283



typedef void (__thiscall* RaceClickFn)(void* thisptr, int a2);

typedef void (__thiscall* RaceSetFn)(void* thisptr, int race);

static RaceClickFn g_origRaceClick = nullptr;

static RaceSetFn g_pRaceSet = nullptr;



void __fastcall RaceClickHook(void* thisptr, void* /*edx*/, int a2) {

    if (a2 == 1004) {                       // dual blade button

        // IMPORTANT (IDA sub_61747F/sub_616283 verified): native button id -> race is

        //   id=1000 -> race 0 -> server case 0 = NoblesseCreator (Knight/Cygnus)

        //   id=1001 -> race 1 -> server case 1 = BeginnerCreator  (Adventurer)

        //   id=1002 -> race 2 -> server case 2 = LegendCreator     (Aran)

        // Dual blade is an adventurer-family subjob, so re-route to id=1001 (race 1 =

        // Adventurer UI). The create packet's wire race is later flipped to 8 by

        // DualBlade_SendPatch_cave (g_bWantDualBlade flag) -> server case 8 -> DualBladeCreator.

        // sub_616283 early-returns when the current race (this+28) already equals a2,

        // so a single forward to 1001 would be a no-op if race is already 1 (the ON

        // highlight would not move to the dual blade button). Forward 1000 first:

        // it runs the OFF-clear for the previous race (and, when g_bLastWasDualBlade

        // is set, clears the dual-blade highlight at (635,80)); then forward 1001 so

        // the ON animation runs and the ON cave re-routes it to (635,80).

        g_bWantDualBlade = true;

        g_origRaceClick(thisptr, 1000);     // clear previous ON highlight (incl. dual blade)

        g_origRaceClick(thisptr, 1001);     // draw ON highlight -> cave re-routes to dual blade

        g_bLastWasDualBlade = true;

        LOG_INFO("[DualBlade] click id=1004 -> native adventurer handler (id=1001, race=1)");

        return;

    }

    if (a2 >= 1000 && a2 <= 1002) {         // real race-switch buttons 1000/1001/1002

        // Switching to another race cancels the dual-blade intent. The OFF cave must

        // still run while g_bLastWasDualBlade is true so it clears the dual-blade

        // highlight, hence forward 1000 first (forces the OFF-clear path), then the

        // real target. Update the last-state flag only after the natives have run.

        g_bWantDualBlade = false;           // switching race cancels the dual-blade intent

        if (g_bLastWasDualBlade)

            g_origRaceClick(thisptr, 1000); // OFF-clear the dual-blade highlight

        g_origRaceClick(thisptr, a2);

        g_bLastWasDualBlade = false;

        return;

    }

    // Other buttons (e.g. 1003 "next step" -> ChangeStep into the create screen) must

    // NOT cancel the dual-blade intent: doing so made the send-patch cave push the

    // native race (1 = adventurer) and the server created a Beginner instead of the

    // dual blade. Forward natively and keep the flag.

    LOG_INFO("[DualBlade] click id=%d keep intent=%d", a2, g_bWantDualBlade ? 1 : 0);

    g_origRaceClick(thisptr, a2);

}



void AttachDualBladeRaceEntry() {

    g_pRaceSet = (RaceSetFn)GetAddressByPatternQuiet(NULL, kRaceSetPattern);

    void* pClick = GetAddressByPatternQuiet(NULL, kRaceClickPattern);

    if (!g_pRaceSet || !pClick) {

        LOG_WARN("[DualBlade] race-entry pattern not found, skip");

        return;

    }

    g_origRaceClick = (RaceClickFn)pClick;

    AttachHook((void**)&g_origRaceClick, CastHook(&RaceClickHook));

    LOG_INFO("[DualBlade] race-entry click hook @0x%08X", (uintptr_t)pClick);

}



// ============================================================

// Dual Blade - create a 4th "dual blade" button on the race-select screen.

//   sub_6157C9 = race-select OnCreate (creates 3 race buttons + "next job" button).

//   Each button is created as: ZAlloc(1448) -> CCtrlButton ctor -> vtable ->

//     CCtrlButton::CreateCtrl (vtable slot 8 @0x4C142A) -> (parent, id, x, y, 0, &init).

//   We detour OnCreate, call the original, then create an extra button id 1004

//   (clicked -> RaceClickHook handles id 1004 -> native adventurer handler + g_bWantDualBlade).

//   ZAlloc pool (_s_alloc) and CCtrlButton class vtable are fixed data addresses

//   for this build; the function pointers themselves are located by signature.

// ============================================================



// sub_6157C9 = race-select window (vtable 0xAF736C) OnCreate. Creates the 3 race

// buttons (1000/1001/1002). Hooked so the 4th "dual blade" button (id=1004) is added

// every time this window is (re)created -> visible as soon as the user enters the screen.

// (kOnCreatePattern removed: we no longer hook sub_6157C9; the CodeCave clone

//  inside the Aran creation segment covers button creation natively.)

static const char* kZAllocPattern =

    "B8 44 53 A7 00 E8 ?? ?? ?? ?? 83 EC 0C 53";     // ZAllocEx::Alloc

// ZAllocEx factory call site (e.g. sub_61FB87): `push 18h; mov ecx, offset _s_alloc; call Alloc`.

// The `mov ecx, imm32` right after `push 18h` is the pool (_s_alloc) instance address.

// NOTE: do NOT read the pool from kZAllocPattern's `B8 imm32` - that imm32 is the

// function's EH-frame descriptor (loc_A75344), not the allocator pool.

static const char* kZAllocFactoryPattern =

    "6A 18 B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 33 C9 3B C1"; // push 18h (short), mov ecx, pool; call Alloc

static const char* kCCtrlCtorPattern =

    "B8 93 88 A7 00 E8 ?? ?? ?? ?? 51 56 8B F1";     // CCtrlButton ctor

// ZXString::operator= (D=char at 0x4181c9, G=unsigned short at 0x41cf93; bodies identical,

// refcount logic shared, so either instance behaves the same). UOL is ZXString<unsigned short>.

static const char* kZXStrAssignPattern =

    "8B 44 24 04 56 8B F1 3B F0 75 04 8B C6 EB 77 8B 00 85 C0 57 74 05 8D 78";





typedef void* (__thiscall* ZAllocFn)(void* pool, unsigned int size);

typedef void (__thiscall* CCtrlCtorFn)(void* self);

typedef void* (__thiscall* ZXStrAssignFn)(void* self, const void* other); // ZXString::operator=

typedef int (__thiscall* CreateCtrlFn)(void* btn, void* parent, int id, int x, int y, int flag, const void* init);



static ZAllocFn g_pZAllocFn = nullptr;

static CCtrlCtorFn g_pCCtrlCtorFn = nullptr;

static ZXStrAssignFn g_pZXStrAssign = nullptr;



// The three race buttons are stored at race-select window slots (OnCreate sub_6157C9):

//   adventurer id=1000 -> this+0x84 (win[33]), cygnus id=1001 -> this+0x94 (win[37]),

//   aran id=1002 -> this+0xA4 (win[41]).

// We clone the ARAN button (win[41]) as our source: it was just created, so its UOL

// (btn+0x84, the WZ path string used to load button art) is still valid.  The

// adventurer button's +0x84 is NULL (its art text is set later via sub_428712), so

// copying from it made createCtrl call GetObjectA with an empty UOL -> crash.

// The button's artwork UOL (WZ path string) lives at button+0x84 as a

// ZXString<unsigned short>. CCtrlButton::CreateCtrl (vtable slot8 @sub_4C142A) forwards

// to sub_4BFFFB which reads init+0x0/0x4/0x8 into btn+0x28/0x5C/0x60 and init+0xC as a

// ZXString UOL into btn+0x84.  The init struct must therefore be 16 bytes

// {dword, dword, dword, ZXString<unsigned short>}.  Passing a bare DWORD[3] made

// sub_4BFFFB read init+0xC (stack garbage) as a ZXString -> ZXString::operator= crash.

#pragma pack(push, 1)

struct DualBladeBtnInit {

    DWORD dw0;   // -> btn+0x28

    DWORD dw1;   // -> btn+0x5C

    DWORD dw2;   // -> btn+0x60

    void* uol;   // ZXString<unsigned short>::_m_pStr -> btn+0x84

};

#pragma pack(pop)



// ============================================================

// FINAL FIX (CodeCave clone of the Aran button-creation segment):

//   Calling CCtrlButton::CreateCtrl from C++ (createCtrl(btn, parent, ...)) ALWAYS

//   crashes. sub_4C01FF (inside CreateCtrl, loads button art) reads [ebp+arg_0] (BYTE),

//   which is the CALLER's stack residue = low byte of the &init address.  Native code

//   passes &var_40 (a stack local of OnCreate sub_6157C9); our C++ stack address

//   differs -> wrong arg_0 -> GetObjectA on a bad bstr -> crash.

//   So instead we patch native OnCreate at the Aran-segment CreateCtrl + 3 (0x615A65,

//   bytes 8D 45 D8 50 8B CB) with a CodeCave.  The cave runs INSIDE the native OnCreate

//   stack frame (ebp = OnCreate ebp, ebx = this, edi = 0), reuses the native init

//   [ebp-40h] (whose UOL = StringPool[0x1416], loaded by sub_4C01FF), and creates a 4th

//   button (id=1004, x=635, y=80).  No store-slot needed: CreateCtrl attaches the

//   button to the window child tree; RaceClickHook dispatches id=1004.

// ============================================================



// Aran-button segment signature (unique): push 1FFh; push 3EAh; push ebx;

// call [eax+20h]; lea eax,[ebp+var_28]; push eax; mov ecx,ebx  @0x615A57

static const char* kAranCreatePattern =

    "68 FF 01 00 00 68 EA 03 00 00 53 FF 50 20 8D 45 D8 50 8B CB";

// [2026-09-27] 登录体系闸门：建角色界面 OnCreate 置 1，离开登录阶段（进场景/中转）清零。
// 见 RedrawInvalidatedWindows_RaceHook 处的完整成因说明（花屏+崩溃修复）。
static int g_bRaceStageLive = 0;

static DWORD kDualBladeCloneBack = 0;   // 0x615A6B (cave + 6)

static void* g_pRaceSelectWnd = nullptr; // 创建界面窗口实例(clone-aran cave 里 ebx=this)



__declspec(naked) void DualBlade_CloneAran_cave() {

    __asm {

        // --- record the race-select window instance (this=ebx) ---

        // 每次进入创建界面 OnCreate 都更新；RaceBtnDrawHook 用它识别创建界面按钮

        // （按钮 parent@+0x24 == g_pRaceSelectWnd），避免误伤区服/ESC 等同 id 按钮。

        mov dword ptr [g_pRaceSelectWnd], ebx

        mov dword ptr [g_bRaceStageLive], 1

        // --- replay the 6 covered bytes (615A65..615A6A) ---

        lea eax, [ebp-28h]          // lea eax,[ebp+var_28]

        push eax                    // push eax

        mov ecx, ebx                // mov ecx, ebx

        // --- preserve regs the native GetLayer tail may rely on ---

        push esi

        push edi

        // --- create the 4th "dual blade" button (id=1004, x=635, y=80) ---

        push 5A8h                   // CCtrlButton size

        mov ecx, dword ptr [g_nZAllocPool]

        call dword ptr [g_pZAllocFn]        // eax = btn

        mov esi, eax

        test esi, esi

        jz clone_done

        mov ecx, esi

        call dword ptr [g_pCCtrlCtorFn]     // CCtrlButton::CCtrlButton

        // vtable clone from the Aran button (this+0xA4 = win[41])

        mov eax, dword ptr [ebx+0A4h]

        test eax, eax

        jz clone_done

        mov edx, dword ptr [eax]

        mov dword ptr [esi], edx

        mov edx, dword ptr [eax+4]

        mov dword ptr [esi+4], edx

        mov edx, dword ptr [eax+8]

        mov dword ptr [esi+8], edx

        // CreateCtrl(btn=esi, parent=ebx, id=1004, x=635, y=80, flag=edi=0, init=[ebp-40h])

        mov ecx, esi

        mov eax, dword ptr [ecx]            // vtable

        lea edx, [ebp-40h]                  // native init (UOL = StringPool[0x1416])

        push edx

        push edi                            // flag (edi = 0)

        push 50h                            // y = 80

        push 210h                           // x = 528 (slot 3, center-aligned)

        push 3ECh                           // id = 1004

        push ebx                            // parent

        call dword ptr [eax+20h]            // CCtrlButton::CreateCtrl (vtable slot 8)

        // 关键：覆盖 sub_4BFFFB 把 hit 矩形 (btn+0x5C/0x60) 写成 0 的结果----

        // 双刀 hit 矩形缩小到 130x144（与 65% 缩放后的图大小一致），这样:

        //   - hit 不超出画面 (x=670 + 130 = 800)

        //   - 图与 hit 大小匹配，不被裁

        //   - 不必再改任何原生按钮位置，4 个按钮 hit 矩形 (3 原生 200x222 + 双刀 130x144) 都 < 800

        mov dword ptr [esi+5Ch], 169         ; btn+0x5C = hit_w

        mov dword ptr [esi+60h], 183         ; btn+0x60 = hit_h

clone_done:

        // Native code at 615A6B does `call CWnd::GetLayer` with this=ebx (set by the

        // replayed `mov ecx,ebx` at 615A69). Our cave clobbered ecx (ZAlloc/ctor/

        // CreateCtrl), so restore ecx=ebx before jumping back, otherwise GetLayer

        // receives a garbage this -> vtable access crash (kaentake.dll+0x6251A).

        mov ecx, ebx

        pop edi

        pop esi

        jmp dword ptr [kDualBladeCloneBack]

    }

}



void AttachDualBladeClone() {

    unsigned char* p = (unsigned char*)GetAddressByPatternQuiet(NULL, kAranCreatePattern);

    if (!p) {

        LOG_WARN("[DualBlade] aran-create segment not found, dual-blade button skipped");

        return;

    }

    // p points at 0x615A57 (push 1FFh). Cave site = p + 14 (0x615A65: lea/push/mov).

    unsigned char* pSite = p + 14;

    kDualBladeCloneBack = (DWORD)(pSite + 6);   // 0x615A6B (continue native GetLayer)

    CodeCave((uintptr_t)pSite, &DualBlade_CloneAran_cave, 6);

    LOG_INFO("[DualBlade] clone-aran cave @0x%08X (back=%08X)",

             (uintptr_t)pSite, kDualBladeCloneBack);

}



// ============================================================

// A-plan: highlight. sub_616283 draws the "selected" indicator to the race button

// that matches the clicked race. race=1 (id=1001) draws it to the knight position

// (293,79). When g_bWantDualBlade is set, re-route those coordinates to the dual

// blade button (635,80) so clicking the 4th button highlights IT, not the knight.

//   covered bytes (0x6165A7): 6A 4F 68 25 01 00 00  (push 79; push 293)

//   cave pushes y then x; back = 0x6165AE (push ecx)

// ============================================================

static const char* kHighlightPattern =

    "6A 4F 68 25 01 00 00 51 8D 45 AC";

static DWORD kHighlightBack = 0;    // 0x6165AE



__declspec(naked) void DualBlade_Highlight_cave() {

    __asm {

        // OFF animation: clears the PREVIOUS selection. Read g_bLastWasDualBlade

        // (last state), not g_bWantDualBlade (this-click intent): when the user

        // switches away from dual blade, the flag must still say "dual blade was

        // selected" so this cave clears (600,80) instead of the native (150,79).

        cmp byte ptr [g_bLastWasDualBlade], 1

        jne native_y

        push 50h                // y = 80 (dual blade)

        jmp pick_x

    native_y:

        push 4Fh                // y = 79 (adventurer)

    pick_x:

        cmp byte ptr [g_bLastWasDualBlade], 1

        jne native_x

        push 20Dh               // x = 525 (dual blade, unified layout)

        jmp highlight_done

    native_x:

        push 0B9h               // x = 185 (adventurer, unified layout)

    highlight_done:

        jmp dword ptr [kHighlightBack]

    }

}



// ============================================================

// B-plan highlight: the "selected" ON animation (the highlight the user sees).

//   sub_616283(this, a2) with a2==1 draws the adventurer ON animation at (293,79)

//   (0x616D8E: push 4Fh; push 125h; push ecx; lea eax,[ebp-9Ch]). When the dual blade

//   button was clicked we re-route those coordinates to the dual blade button

//   (600,80) so the ON highlight appears there instead of on the adventurer slot.

//   This ON segment is the REAL highlight draw path; the OFF segment above only

//   clears the previous selection and was previously patched alone, which is why

//   clicking dual blade highlighted the adventurer button (the ON segment at

//   0x616D8E still pushed the native (293,79) coordinates).

//   covered bytes (0x616D8E): 6A 4F 68 25 01 00 00  (push 79; push 293)

//   cave pushes y then x; back = 0x616D95 (push ecx)

//

// 2026-08-23 re-layout fix: the race buttons were spread to kNewX={0,150,300,450,600}

//   (RaceBtnDrawHook). sub_616283 draws all 6 highlight positions from hard-coded

//   natives: race0 (104,79), race1 (293,79), race2 (511,80), each OFF+ON. Only the

//   race1 pair was CodeCave'd for the dual-blade re-route; race0/race2 pairs were

//   left at native coords, so clicking Aran (now at x=300) highlighted (511,80) /

//   the highlight no longer sat under the re-laid-out button. Fix: cave native

//   branch 293->150 (and dual-blade 635->600), plus immediate patches race0 x=104->0

//   and race2 x=511->300. All six sigs verified unique in .text (IDA 2026-08-23).

// ============================================================

static const char* kHighlightOnPattern =

    "6A 4F 68 25 01 00 00 51 8D 45 9C";

// race0 (Knight/Cygnus) highlight pair - native x=104 (push 68h), new x=0.

//   0x61683F OFF: 6A 4F 6A 68 51 8D 45 D0   (push 79; push 104)

//   0x617089 ON : 6A 4F 6A 68 51 8D 45 98

static const char* kHighlightR0OffPattern =

    "6A 4F 6A 68 51 8D 45 D0";

static const char* kHighlightR0OnPattern =

    "6A 4F 6A 68 51 8D 45 98";

// race2 (Aran) highlight pair - native x=511 (push 1FFh), new x=300.

//   0x61630B OFF: 6A 50 68 FF 01 00 00 51 8D 45 A8

//   0x616B03 ON : 6A 50 68 FF 01 00 00 51 8D 45 B0

static const char* kHighlightR2OffPattern =

    "6A 50 68 FF 01 00 00 51 8D 45 A8";

static const char* kHighlightR2OnPattern =

    "6A 50 68 FF 01 00 00 51 8D 45 B0";

static DWORD kHighlightOnBack = 0;    // 0x616D95



__declspec(naked) void DualBlade_HighlightOn_cave() {

    __asm {

        cmp byte ptr [g_bWantDualBlade], 1

        jne on_native_y

        push 50h                // y = 80 (dual blade)

        jmp on_pick_x

    on_native_y:

        push 4Fh                // y = 79 (adventurer)

    on_pick_x:

        cmp byte ptr [g_bWantDualBlade], 1

        jne on_native_x

        push 20Dh               // x = 525 (dual blade, unified layout)

        jmp on_done

    on_native_x:

        push 0B9h               // x = 185 (adventurer, unified layout)

    on_done:

        jmp dword ptr [kHighlightOnBack]

    }

}



// ============================================================

// Dual Blade - reference the user's own highlight WZ (dualde/On|OffAnimation).

//   sub_43E86F(a1, a2=path, ...) is the generic animation/text-layer factory

//   (cdecl). The native race-select highlight (sub_616283) drives race=1 via the

//   "Normal" path (UI/Login.img/RaceSelect/Normal/On|OffAnimation). When a

//   dual-blade selection is active (g_bWantDualBlade || g_bLastWasDualBlade)

//   we re-point that path to the user's dual-blade WZ:

//     UI/Login.img/RaceSelect/dualde/On|OffAnimation

//   "Normal" and "dualde" are both 6 chars, so we build a stack copy and

//   overwrite in place (keep the trailing '/'), then pass the copy through.

//   The user's dualde WZ is already the correct size, so no scaling is done.

//   This only swaps the string pointer for the synchronous load - it does NOT

//   touch rendering, so there is no cross-UI impact.

// ============================================================

static const char* kAnimCreatePattern =

    "B8 C3 A8 A7 00 E8 1F 23 62 00 83 EC 40";     // sub_43E86F entry (cdecl factory)

typedef void* (__cdecl* AnimCreateFn)(void* a1, wchar_t* path, int a3, int a4, int a5, int a6, int a7, int a8, int a9, int a10);

static AnimCreateFn g_pAnimCreate = nullptr;



static void* __cdecl AnimCreate_Hook(void* a1, wchar_t* path, int a3, int a4, int a5, int a6, int a7, int a8, int a9, int a10) {

    wchar_t localPath[192];

    wchar_t* pUse = path;

    // 路径改写: 只在种族选择高亮那一条上动手, 且整段都在 SEH 里(传来的 path 未必可信)
    // [create screen] Neutralise the native race-select highlight: every
    // ".../OnAnimation" is re-pointed at ".../OffAnimation", which is a 1x1 empty
    // frame in this WZ. The visible highlight is then painted by RaceBtnDrawHook
    // with the same scale as the (scaled) button art, so it always lines up.
    // (The old code replaced "Normal" in place with a 6-char name, which corrupted
    //  the trailing "/OnAnimation" because the real node is "DualBlade".)
    {
        wchar_t pathHL[192];
        __try {
            if (wcsstr(path, L"RaceSelect") && wcsstr(path, L"OnAnimation")) {
                const wchar_t* pOn = wcsstr(path, L"OnAnimation");
                const int nPre = static_cast<int>(pOn - path);
                _snwprintf_s(pathHL, _countof(pathHL), _TRUNCATE, L"%.*s%s",
                             nPre, path, L"OffAnimation");
                pUse = pathHL;
            }
            // NOTE: the race description (RaceSelect/<race>/text) is left to the
            // natives on purpose. It is an opaque panel that overlaps the BtSelect
            // button, and the natives draw BtSelect after it -- painting it from
            // our own pass (which runs last) erased that button.
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            pUse = path;
        }
    }


    if (g_nDBTwoHit && path) {

        __try {

            const wchar_t* pFly = wcsstr(path, L"Flying");

            if (pFly && wcsstr(path, L"BasicEff")) {

                const int nTail = static_cast<int>(wcslen(pFly + 6));

                const bool bExact = (nTail == 0);      // 只认 "Flying", 不收 "Flying1"/"Flying2"

                if (bExact) {

                    const size_t nPre = static_cast<size_t>(pFly - path);

                    _snwprintf_s(localPath, _countof(localPath), _TRUNCATE, L"%.*s%s",

                                 static_cast<int>(nPre), path, L"Flying2");

                    pUse = localPath;

                    static int s_nBJDual = 0;

                    if (s_nBJDual < 6) {

                        ++s_nBJDual;

                        LOG_INFO("[DualBlade] boundjump effect: \"%ls\" -> \"%ls\"", path, localPath);

                    }

                }

            }

        } __except (EXCEPTION_EXECUTE_HANDLER) {

            pUse = path;

        }

    }

    // [2026-09-21] sub_43E86F 是全局动画/特效工厂: CAnimationDisplayer::Effect_General
    // 也走它。按二段跳(DoActiveSkill_BoundJump 0x96C166 -> Effect_General 0x4397A3)
    // 时它会去加载一个 v83 没有的 effect 资源, 原生在 IWzResMan::GetObjectA
    // (RESMAN.DLL+0x38C0, cmp [eax],bx / eax=0) 直接空指针 AV ---- crash_veh 实测:
    //   DoActiveSkill_BoundJump -> Effect_General -> sub_43E86F -> GetObjectA -> AV
    //
    // ★ 兜底必须按原生语义来: 该函数的 arg_0 是"输出对象指针"(pOut), 原生在
    //   0x43E9F5 `and dword ptr [esi],0` 写清零、末尾 0x43EA2F `mov eax,esi` 返回它。
    //   崩在 GetObjectA 时这一步还没执行, 若我们返回 null, 上层 Effect_General 会拿
    //   那个**未初始化的 _com_ptr** 继续用 -> 卡死 / 再崩。所以这里手动把 *pOut 清零
    //   并原样返回 pOut, 等价于"这张动画创建失败、对象为空"的正常结果。
    __try {

        return g_pAnimCreate(a1, pUse, a3, a4, a5, a6, a7, a8, a9, a10);

    } __except (EXCEPTION_EXECUTE_HANDLER) {

        static int s_nThrew = 0;

        if (s_nThrew < 5) {

            ++s_nThrew;

            LOG_WARN("[DualBlade] anim-create threw (missing WZ?) -> zero-out pOut", 0);

        }

        if (a1) {

            __try {

                *reinterpret_cast<unsigned*>(a1) = 0u;   // 原生失败路径: *pOut = 0

            } __except (EXCEPTION_EXECUTE_HANDLER) {

            }

        }

        return a1;                                       // 原生返回的也是 arg_0

    }

}



void AttachDualBladeHighlight() {
    // Coordinate patches of the native highlight are gone: the native highlight
    // objects are neutralised in AnimCreate_Hook (On -> 1x1 Off frame) and the
    // visible highlight is painted by RaceBtnDrawHook from the shared layout table.

    // Dual-blade highlight / description reference the user's own WZ nodes
    // (RaceSelect/DualBlade/{OnAnimation,text}). sub_43E86F is the generic
    // animation/text factory; only the path string is swapped here.
    void* pAnim = GetAddressByPatternQuiet(NULL, kAnimCreatePattern);
    if (pAnim) {
        g_pAnimCreate = (AnimCreateFn)pAnim;
        AttachHook((void**)&g_pAnimCreate, CastHook(&AnimCreate_Hook));
        LOG_INFO("[DualBlade] anim-create hook (race-select art) @0x%08X",
                 (uintptr_t)pAnim);
    } else {
        LOG_WARN("[DualBlade] anim-create pattern not found, race-select art skipped");
    }
}

void AttachDualBladeButton() {

    g_pZAllocFn = (ZAllocFn)GetAddressByPatternQuiet(NULL, kZAllocPattern);

    // Read the real ZAlloc pool (_s_alloc) from a factory call site (`mov ecx, imm32`

    // right after `push 18h`), NOT from kZAllocPattern's `B8 imm32` (EH-frame descriptor).

    const unsigned char* pFactory = (const unsigned char*)GetAddressByPatternQuiet(NULL, kZAllocFactoryPattern);

    if (pFactory && pFactory[0] == 0x6A && pFactory[1] == 0x18 && pFactory[2] == 0xB9) {

        g_nZAllocPool = *(const unsigned int*)(pFactory + 3);

        LOG_INFO("[DualBlade] ZAlloc pool from factory call site = %08X", g_nZAllocPool);

    } else if (!pFactory) {

        LOG_WARN("[DualBlade] ZAlloc factory pattern not found, pool stays 0");

    }

    g_pCCtrlCtorFn = (CCtrlCtorFn)GetAddressByPatternQuiet(NULL, kCCtrlCtorPattern);

    g_pZXStrAssign = (ZXStrAssignFn)GetAddressByPatternQuiet(NULL, kZXStrAssignPattern);

    if (!g_pZAllocFn || !g_pCCtrlCtorFn || !g_pZXStrAssign) {

        LOG_WARN("[DualBlade] button-create pattern not found, skip");

        return;

    }

    // CodeCave clone of the Aran button-creation segment (inside native OnCreate).

    // The 4th button appears as soon as the race-select window is created - no click

    // needed. See DualBlade_CloneAran_cave for the root-cause rationale.

    AttachDualBladeClone();

}



// ============================================================

// Dual Blade - rewrite the wire race to 8 only at create-packet send time.

//   sub_5F7E7A = create-character send packet (confirmed via IDA):

//     COutPacket(22); EncodeStr(name); Encode4(*(this+0x532))[=race];

//     8 x Encode4(appearance from sub_5F7F84); Encode1(*(this+0x564)); SendRequest.

//   race field = this+0x532 = this+0x214h (same offset, confirmed).

//   The UI must keep race = 0 (adventurer) so its canvas is valid; writing 8

//   makes the client draw a non-existent dual-blade canvas -> GetCanvas NULL -> crash

//   at exe+0x61FBA2. So the race button only sets g_bWantDualBlade; here we swap the

//   Encode4(race) value to 8 right before it is pushed, then clear the flag.

//   Target instruction (unique in the binary): push dword ptr [esi+214h]

// ============================================================



static const char* kSendPatchPattern =

    "FF B6 14 02 00 00";   // push dword ptr [esi+214h]  (Encode4(*(this+0x532)) argument)

static DWORD kDualBladeSendPatchBack = 0;



static void DualBlade_SendPatch_Trace(int wireRace) {

    LOG_INFO("[DualBlade] send-patch: wire race=%d", wireRace);

}



__declspec(naked) void DualBlade_SendPatch_cave() {

    __asm {

        pushad

        cmp byte ptr [g_bWantDualBlade], 0

        je  trace_native

        push 8

        call DualBlade_SendPatch_Trace

        add esp, 4

        popad

        mov eax, 8                         // dual blade race on the wire

        mov byte ptr [g_bWantDualBlade], 0 // consume the flag

        jmp lbl_push

    trace_native:

        push dword ptr [esi + 214h]        // native race value

        call DualBlade_SendPatch_Trace

        add esp, 4

        popad

        mov eax, [esi + 214h]              // native: load current race (adventurer=0)

    lbl_push:

        push eax                          // replicate original `push [esi+214h]`

        jmp kDualBladeSendPatchBack

    }

}



void AttachDualBladeSendPatch() {

    void* pSite = GetAddressByPatternQuiet(NULL, kSendPatchPattern);

    if (!pSite) {

        LOG_WARN("[DualBlade] send-patch pattern not found, dual blade will create as adventurer");

        return;

    }

    kDualBladeSendPatchBack = (DWORD)pSite + 6;  // length of `push dword ptr [esi+214h]` (FF B6 + 4-byte disp32)

    CodeCave((uintptr_t)pSite, DualBlade_SendPatch_cave, 6);

    LOG_INFO("[DualBlade] send-patch cave @0x%08X", (uintptr_t)pSite);

}



// ============================================================

// Bottom status-bar job name (blood-bar left). get_job_name returns

// the exe-embedded StringPool job name as const char* (verified by

// IDA: CUIStatusBar::SetStatusValue @0x8d8375 calls get_job_name then

// ZXString::GetBuffer(&local, ret, 0xFFFFFFFF) which strlen+memcpy's

// it into a local ZXString, then DrawTextA(87,545)). The v83 table

// has no 430-434 entry, so a dual-blade character's bottom job name

// was blank. We detour get_job_name (entry located by signature: EH

// prolog "B8 imm32 / E8 rel32 / 83 EC 14 / 56 57 / 83 CF FF", unique

// at file offset 0xA77EF), returning a dual-blade name for 430-434

// and forwarding everything else. Side effect (positive): the skill

// tree loader get_skill_root_from_job only uses get_job_name() as a

// non-null gate (nodes are computed from the numeric job id), so the

// 430 skill tree gate now opens too.

// ============================================================

static const char* g_szDualJobNames[] = {

    "见习刀客", // 430

    "双刀客",   // 431

    "双刀侠",   // 432

    "血刀",     // 433

    "暗影双刀", // 434

};

static DWORD g_dwGetJobNameBack = 0;



__declspec(naked) void GetJobName_DualBlade_cave() {

    __asm {

        mov eax, [esp + 4]          // job (cdecl arg)

        cmp eax, 430

        jl native

        cmp eax, 434

        jg native

        sub eax, 430

        mov ecx, offset g_szDualJobNames

        mov eax, [ecx + eax * 4]    // eax = dual-blade job name (const char*)

        ret

    native:

        jmp dword ptr [g_dwGetJobNameBack]

    }

}



void AttachDualBladeJobName() {

    // get_job_name entry (EH prolog): B8 imm32 / E8 rel32 / 83 EC 14 / 56 57 / 83 CF FF

    static const char* kJobNamePattern =

        "B8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 EC 14 56 57 83 CF FF";

    unsigned char* p = (unsigned char*)GetAddressByPatternQuiet(NULL, kJobNamePattern);

    if (!p) {

        LOG_WARN("[DualBlade] get_job_name pattern not found, job-name patch skipped");

        return;

    }

    g_dwGetJobNameBack = (DWORD)(p + 5);   // back = after `mov eax, imm32` (call __EH_prolog)

    CodeCave((uintptr_t)p, &GetJobName_DualBlade_cave, 5);

    LOG_INFO("[DualBlade] get_job_name cave @0x%08X (back=%08X)",

             (uintptr_t)p, g_dwGetJobNameBack);

}



// ============================================================

// Ability-value (CUIStat) panel job-name display. CUIStat::Draw branches:

//   job/1000 == 2 -> get_job_name text drawn at (61,55)

//   else          -> sub_8C7FB6(this,62,53,job,canvas): reads the job icon

//                    from UI.wz UIWindow.img/Stat/job ("su"/"ma"/"4"/"430"

//                    canvas). v83 has no 430-434 entries -> GetItem("430")

//                    is empty -> Draw crashes ("S" panel crash).

// We patch that branch (located by signature, the jne rel32 form) so jobs

// 430-434 take the text branch: get_job_name is already hooked to return

// the dual-blade job name, so the panel shows "双刀客" etc instead of a

// missing canvas. Ordinary jobs are untouched (native canvas icons).

// Covered bytes (0x8c5a7d): 99 B9 E8 03 00 00 F7 F9 83 F8 02 0F 85 rel32

//   text branch = p + 0x11 (fallthrough), else branch = jne target.

// ============================================================

static DWORD g_dwCUIStatTextBranch = 0;   // p + 0x11

static DWORD g_dwCUIStatElseBranch = 0;   // jne target



__declspec(naked) void CUIStat_JobBranch_cave() {

    __asm {

        cmp eax, 430

        jl  cuistat_normal

        cmp eax, 434

        jg  cuistat_normal

        // dual blade 430-434 -> text branch (get_job_name)

        jmp dword ptr [g_dwCUIStatTextBranch]

    cuistat_normal:

        cdq

        mov ecx, 3E8h

        idiv ecx

        cmp eax, 2

        jne cuistat_else

        // job/1000 == 2 -> text branch (native)

        jmp dword ptr [g_dwCUIStatTextBranch]

    cuistat_else:

        // -> canvas branch (sub_8C7FB6)

        jmp dword ptr [g_dwCUIStatElseBranch]

    }

}



void AttachCUIStatJobText() {

    // cdq / mov ecx,3E8h / idiv ecx / cmp eax,2 / jne rel32  (CUIStat::Draw)

    static const char* kCUIStatJobPattern =

        "99 B9 E8 03 00 00 F7 F9 83 F8 02 0F 85 ?? ?? ?? ??";

    unsigned char* p = (unsigned char*)GetAddressByPatternQuiet(NULL, kCUIStatJobPattern);

    if (!p) {

        LOG_WARN("[DualBlade] CUIStat job-branch pattern not found, stat-panel text patch skipped");

        return;

    }

    g_dwCUIStatTextBranch = (DWORD)(p + 0x11);                          // fallthrough -> text

    g_dwCUIStatElseBranch  = (DWORD)(p + 0x11 + *(int*)(p + 0xD));      // jne target -> canvas

    CodeCave((uintptr_t)p, &CUIStat_JobBranch_cave, 16);

    LOG_INFO("[DualBlade] CUIStat job-branch cave @0x%08X (text=%08X else=%08X)",

             (uintptr_t)p, g_dwCUIStatTextBranch, g_dwCUIStatElseBranch);

}



// ============================================================

// Dual Blade - skill-cast weapon fix (PATCH A + PATCH B).

//

// Root cause (IDA-verified vs gms-95): v83 client does NOT recognize katara:

//   * get_weapon_type(0x460AA0) rejects item-family 34 (katara, 134xxxx) ->

//     it returns 0, so the equip UI gives katara no slot (user: "找不到能穿的槽位").

//     gms-95 (0x46F660) includes `case 34`.

//   * SKILLENTRY::IsCorrectWeaponType(0x766157) has NO sub-weapon concept: it only

//     compares the main-hand weapon type (a2 == this->nWeapon). gms-95 has a

//     dual-hand check (4301002: nWT==33 && nSubWT==34).

//   * is_correct_bodypart(0x460358) LABEL_67: katara(134) is only allowed into the

//     WEAPON slot(11) which is already taken by the main-hand kukri, so the equip UI

//     reports "no available slot". Dual-blade needs the katara in the SHIELD slot(10).

//

// Fix (all sig-located, no hard-coded RVA):

//   PATCH A : detour get_weapon_type -> let katara(34) be a valid weapon type.

//   PATCH B : detour IsCorrectWeaponType -> dual-blade skills (43xxxx) always pass,

//             because v83 has no sub-hand logic and the server is the authority for

//             dual-wield bonuses (it computes & sends them).

//   PATCH C : detour is_correct_bodypart -> katara(134) may use SHIELD(10) OR WEAPON(11).

//   DIAG    : DoActiveSkill logging kept minimal (dual-blade only) for observation.

//

// Reverse-engineering (IDA Angel.exe v83):

//   get_weapon_type        0x460AA0  int __cdecl get_weapon_type(int itemID)

//   IsCorrectWeaponType    0x766157  int __thiscall SKILLENTRY::IsCorrectWeaponType(SKILLENTRY*, int nWT, int)

//   DoActiveSkill          0x966F7A  int __thiscall CUserLocal::DoActiveSkill(void*, int skillID, uint scanCode, int*)

//   SKILLENTRY layout: [0]=skillID, [5]=required weapon type

// ============================================================



// --- PATCH A: get_weapon_type (0x460AA0) -------------------------------------

// v83: rejects 34; we let katara(134 -> type 34) through.

typedef int(__cdecl* fnGetWeaponType)(int itemID);

static fnGetWeaponType g_origGetWeaponType = nullptr;



static int __cdecl GetWeaponType_DualFix(int itemID) {

    // ★★ [2026-09-24 收口] 原来这里把 get_weapon_type 整个重写了一遍
    //    （自算 wt 并直接 return，**从不调用原函数**）—— 等于把"所有武器、所有职业"
    //    的 get_weapon_type 都改了。本补丁的本意只有一条：v83 不认 katara(134)=34。
    //    所以改成：先走原生，原生已认就原样返回；只有原生返回 0 且确实是 katara 时补 34。
    //    注意：纯算术/无指针解引用，不需要 __try（attack-cast 路径上的 trampoline SEH
    //    不安全，曾崩在 kaentake.dll+0x62C1A / 0x6517A）。

    const int nNative = g_origGetWeaponType ? g_origGetWeaponType(itemID) : 0;

    if (nNative != 0) {

        return nNative;                 // 原生已认 -> 行为不变

    }

    if (itemID / 1000000 == 1 && (itemID / 10000) % 100 == 34) {

        return 34;                      // katara：补上原生不认的那一档

    }

    return 0;                           // 其余保持原生结果

}



// --- PATCH B: SKILLENTRY::IsCorrectWeaponType (0x766157) ---------------------

typedef int(__thiscall* fnIsCorrectWeaponType)(void* pThis, int nWT);

static fnIsCorrectWeaponType g_origIsCorrectWeaponType = nullptr;



static int __fastcall IsCorrectWeaponType_DualFix(void* pThis, void* /*edx*/, int nWT) {

    // ★调用约定铁律: 原生 IsCorrectWeaponType 是 __thiscall, 仅 1 个栈参

    // (0x766157 retn 4, 调用点只 push weapon_type 一次)。hook 必须声明 3 参

    // __fastcall (pThis, edx, nWT) = 1 栈参 -> retn 4, 与原函数栈清理完全一致。

    // 曾错用 4 参 __fastcall (2 栈参 retn 8): 返回后 esp 多 4 字节, 破坏

    // get_random_melee_attack_action 栈 -> GetLevelData this 变成垃圾 -> 闪退。

    // NO __try/__except: SEH inside a detour trampoline on the hot skill-cast

    // path is unsafe (crash at kaentake.dll+0x62C1A). skillId 直接从 SKILLENTRY 读。

    if (pThis) {

        const int skillId = *reinterpret_cast<int*>(pThis);

        if (DualBlade_IsDualBladeSkill(skillId)) {

            return 1;    // 43xxxx -> allow

        }

    }

    return g_origIsCorrectWeaponType(pThis, nWT);

}












// [2026-08-30 -> 2026-09-02] GetWeaponAfterImage@0x40AC78 Detours 钩子(原 CodeCave 设计已废弃).

// 双刀+katara 时复用缓存的合法主手 afterimage, 彻底绕开 katara afterimage WZ 读取.

// (原生在 WZ 缺失时 sub_40B32B 对坏名字解引用 -> AV@0x40B32E(0xC0000005 硬件异常,

//  必须用 SEH __except 接住) 或抛 _com_issue_error; 异常若未捕获会污染调用方 SEH 链 -> 野 EIP 崩.

// 实测: 返回 0 会让 SetAttackAction 攻击初始化中止(没动作没伤害), 故必须返回合法 afterimage 而非 0.

extern "C" int IsDualBladeKataraArmed();

// [2026-09-02] GetWeaponAfterImage 双刀+katara 崩溃修复(Detours 钩子).
// 根因(IDA 反编译 0x40AC78 确认): 函数签名
//   CActionMan::GetWeaponAfterImage(this, Ztl_bstr_t arg1) -> MELEEATTACKAFTERIMAGE*
// 内部按 afterimage 名字(arg1, 如 "0134"=katara)在 CActionMan 的 afterimage 数组 /
// Afterimage.wz 里查找; 找不到就一路抛 _com_issue_error(0xE06D7363) -> 普攻崩. 之前把首参
// 当整数改 33 会把它当对象指针解引用(AV@0x40B32E), 所以首参是字符串对象, 不是武器类型整数.
// 修法: 缓存任意一个合法 afterimage 指针(双刀主手短剑的 afterimage 在 avatar 初始化时已由
//   原生 GetWeaponAfterImage 成功算出并缓存); 双刀+katara 普攻时直接返回缓存指针, 完全绕过
//   对 katara 名字的缺失 WZ 读取. 缓存指针落在 CActionMan afterimage 数组(载入即固定, 稳定).
typedef void* (__thiscall* fnGetWeaponAfterImage)(void* pThis, void* arg1);
static fnGetWeaponAfterImage g_origGetWeaponAfterImage = nullptr;

// 安全调用原生 GetWeaponAfterImage: katara 缺失 WZ 时原生会 AV@0x40B32E(坏名字解引用)或抛 _com_issue_error.
// 用 SEH __try/__except 捕获(硬件 AV 是 SEH 异常, 必须用 __except 才能接住, try/catch 接不住),
// 返回 nullptr, 不让异常污染调用方 SEH 链(否则野 EIP 崩). 此函数不得含 C++ 对象(__try 受限), 故不放 LOG.
static void* SafeCallGetWeaponAfterImage(void* pThis, void* arg1) {
    void* p = nullptr;
    __try {
        p = g_origGetWeaponAfterImage(pThis, arg1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        p = nullptr;
    }
    return p;
}

// 最近一次 GetWeaponAfterImage 返回的 afterimage 里，*(tab+12) 那张表的容量。
// CreateAfterimageLayer 按【动作码】索引这张表；注入的 162..179 一旦超出容量就会
// 越界取到垃圾指针 -> AV@0x414350。PATCH S2 用它决定能否安全创建残影。
static int g_nLastAfterimageArrCount = -1;

// ============================================================
//  ★真正的修复（不是跳过）：把 afterimage 里"按动作码索引"的数组扩容到 180
//
//  原生 sub_416864(field, 162) 的做法（IDA 实证）：
//     块 = ZAlloc(4*N + 4);  data = 块 + 4;  *(data - 4) = count;
//     每项由 sub_41EA97(pItem) 构造（cdecl，调用者清栈）。
//  这里按【同一布局】重建一张 180 项的表替换上去：
//     * 用同一个 ZAlloc pool -> 原生析构时能正常释放，堆不混用
//     * 旧项浅拷贝；旧数组故意不释放（一次性泄漏，规模 = afterimage 条数）
//       ---- 若释放旧数组会让已构造的旧项失效，反而更危险
//     * 新增项交给原生构造函数初始化，结构与原生完全一致
//  扩容后 CreateAfterimageLayer 索引 162..179 不再越界：残影照常创建。
// ============================================================
// ★ 2026-09-20：改为 0 = 【关闭扩容】。残影现在改用原生兄弟码索引
//   （见 MapDualToNativeAction / CreateAfterimageLayer_CodeGuard），永远不会索引到
//   162+，所以这张表保持引擎原样最安全 ---- 扩容需要"猜出来的构造函数"逐项初始化，
//   正是"残影偶尔不生效 + 渲染时跳野地址崩溃"的来源。
constexpr int kAfterimageNeedCap = 0;
typedef void(__cdecl* fnAfterimageItemCtor)(void* pItem);
static fnAfterimageItemCtor g_fnAfterimageItemCtor = nullptr;   // sub_41EA97 @0x41EA97

static bool ExpandAfterimageActionArray(void* pAfterimage, int nNeed) {
    if (!pAfterimage || nNeed <= 0 || !g_pZAllocFn || !g_nZAllocPool) {
        return false;
    }
    void** pField = reinterpret_cast<void**>(static_cast<char*>(pAfterimage) + 12);
    void* pOldData = *pField;
    int nOld = 0;
    if (pOldData) {
        nOld = *reinterpret_cast<const int*>(static_cast<const char*>(pOldData) - 4);
        if (nOld < 0 || nOld > 4096) {
            return false;                 // 来源不可信，不动它
        }
    }
    if (nOld >= nNeed) {
        return true;                      // 已够大（扩表 patch 已生效），无需重建
    }
    const unsigned cb = 4u * static_cast<unsigned>(nNeed) + 4u;
    unsigned char* pBlk = static_cast<unsigned char*>(
        g_pZAllocFn(reinterpret_cast<void*>(g_nZAllocPool), cb));
    if (!pBlk) {
        return false;
    }
    *reinterpret_cast<unsigned*>(pBlk) = static_cast<unsigned>(nNeed);   // ZArray count
    unsigned char* pData = pBlk + 4;
    std::memset(pData, 0, 4u * static_cast<unsigned>(nNeed));
    if (pOldData && nOld > 0) {
        std::memcpy(pData, pOldData, 4u * static_cast<unsigned>(nOld));
    }
    if (g_fnAfterimageItemCtor) {
        for (int i = (nOld > 0 ? nOld : 0); i < nNeed; ++i) {
            g_fnAfterimageItemCtor(pData + 4 * i);
        }
    }
    *pField = pData;      // 换上新表（此后原生按同一 allocator 管理它）
    return true;
}

// ============================================================================
// [2026-09-24 诊断 8] 只读探针：这把武器用的 afterimage UOL + 槽 10 里真实存在的动作名。
//   目的：判定"攻击闪一下残影 / 动作错位 / 立刻立正"是否与残影数据缺节点有关
//   （与 00002000.img 缺 stabO2 属同类数据问题）。只读、按名字只记一次、最多 6 条。
//   SafeBstrText 单独抽出来用 __try（本函数内无 C++ 对象，不触发 C2712）。
// ============================================================================
static bool WzNodeExists(const wchar_t* pPath);   // 定义在本文件靠后处

static const wchar_t* SafeBstrText(void* pBstr) {
    const wchar_t* p = nullptr;
    __try {
        if (pBstr && !IsBadReadPtr(pBstr, 4)) {
            p = static_cast<const wchar_t*>(*reinterpret_cast<Ztl_bstr_t*>(pBstr));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        p = nullptr;
    }
    if (p && IsBadStringPtrW(p, 64)) {
        p = nullptr;
    }
    return p;
}

static void AIProbeSlot10(void* pBstrName) {
    static wchar_t s_sLast[64] = L"";
    static int s_nLogged = 0;
    static int s_nCalls = 0;
    ++s_nCalls;
    // [2026-09-24 修正] 上一版在"名字读不到"时静默返回，结果一条都没打 ->
    //   无法区分"钩子没被调用"与"名字为空/不可读"。这里前 8 次调用无条件打一行。
    const wchar_t* pUol = SafeBstrText(pBstrName);
    if (s_nCalls <= 8) {
    }
    if (s_nLogged >= 6) {
        return;
    }
    if (!pUol || !*pUol || wcscmp(pUol, s_sLast) == 0) {
        return;
    }
    wcscpy_s(s_sLast, pUol);
    ++s_nLogged;
    static const wchar_t* const kNames[11] = {
        L"swingO1", L"swingO2", L"swingO3", L"swingOF", L"stabO1", L"stabO2",
        L"stabOF", L"proneStab", L"swingD1", L"swingD2", L"stabD1"
    };
    wchar_t sFound[320] = L"";
    for (int i = 0; i < 11; ++i) {
        wchar_t szPath[192];
        _snwprintf_s(szPath, _countof(szPath), _TRUNCATE,
                     L"Character/Afterimage/%ls.img/10/%ls", pUol, kNames[i]);
        if (WzNodeExists(szPath)) {
            wcsncat_s(sFound, _countof(sFound), kNames[i], _TRUNCATE);
            wcsncat_s(sFound, _countof(sFound), L",", _TRUNCATE);
        }
    }
}

static void* __fastcall GetWeaponAfterImage_DualFix(void* pThis, void* /*edx*/, void* arg1) {
    // ★★ [2026-09-24 用户硬要求：别影响其他职业]
    //   下面 SafeCall 那层 SEH 的存在理由只跟双刀有关（v83 缺 katara 自己的
    //   afterimage/img 时原生会抛）。对其它职业它属于"静默吞异常"= 改别人行为。
    //   所以：非真双刀一律裸调原生（不吞异常、不做容量读取/扩容），一行都不插手。
    if (!IsRealDualBladeArmed()) {
        // ★★ [2026-09-24 移除：这就是"动作错乱/立刻立正"的来源]
        //   VEH 记录到异常发生在 kaentake.dll+0x63BEB = 本函数内（map 已核实）。
        //   GetWeaponAfterImage 是【每次普攻】的必经之路（GetMeleeAttackRange 调它），
        //   这里抛异常 -> 攻击初始化当场中断 -> 动作只闪一下/立刻立正；
        //   而且异常在我们钩子里、引擎侧无日志，所以此前一直查不到痕迹。
        //   原先这里调用的 AIProbeSlot10 是只读诊断，但它本身就是那个异常源（连一行
        //   日志都没打出来就出错）。诊断已无价值，整块移除，恢复正常直调。
        // AIProbeSlot10(arg1);
        return g_origGetWeaponAfterImage(pThis, arg1);
    }
    // [2026-09-15] 移除"双刀+katara 直接复用主手 afterimage"的兜底: 它会让 katara 永远显示主手残影,
    // 且该兜底基于未证实的"katara afterimage WZ 缺失"假设(见原 PATCH WA 注释)。现在只保留 SEH 保护,
    // 让原生按武器名解析 katara 自己的 afterimage, 专属残影才能显示。
    void* p = SafeCallGetWeaponAfterImage(pThis, arg1);
    // [2026-09-19] 读出本次 afterimage 里"按动作码索引的那张表"(*(tab+12)) 的容量。
    //   表是 ZArray 布局（count 在 data-4）。★必须每次都算：CreateAfterimageLayer
    //   紧接着就要用它判断注入动作码会不会越界（见 PATCH S2）。
    {
        int nCnt = -1;      // 外层 afterimage 数组容量（实测 32）
        int nArr = -1;      // ★崩点用的那张表：*(tab+12)，4 字节/项
        void* pArr = nullptr;
        if (p) {
            __try {
                nCnt = *reinterpret_cast<const int*>(static_cast<const char*>(p) - 4);
                pArr = *reinterpret_cast<void**>(static_cast<char*>(p) + 12);
                if (pArr) {
                    nArr = *reinterpret_cast<const int*>(static_cast<const char*>(pArr) - 4);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                nCnt = -2;
            }
        }
        // ★真正的修复：容量不足就按原生布局重建为 180 项
        //   重建后 CreateAfterimageLayer 索引 162..179 不再越界 -> 不用跳过残影
        if (p && nArr < kAfterimageNeedCap) {
            __try {
                if (ExpandAfterimageActionArray(p, kAfterimageNeedCap)) {
                    void* pNew = *reinterpret_cast<void**>(static_cast<char*>(p) + 12);
                    pArr = pNew;
                    nArr = pNew ? *reinterpret_cast<const int*>(
                                       static_cast<const char*>(pNew) - 4) : -1;
                    static int s_nExp = 0;
                    if (s_nExp < 6) {
                        ++s_nExp;
                        LOG_INFO("[DualBlade] afterimage action array expanded -> count=%d", nArr);
                    }
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                LOG_WARN("[DualBlade] afterimage action array expand threw", 0);
            }
        }
        g_nLastAfterimageArrCount = nArr;
    }
    return p;
}
// ============================================================
// PATCH R: 攻击范围 RECT 解密安全闸 (sub_4144D4, __cdecl, FPO)
//
// 闪退链 (crash_veh 2026-09-16 实证, 全部地址 IDA 确认):
//   TryDoingMeleeAttack @0x9513E6
//     -> CActionMan::GetMeleeAttackRange(0x414440)
//       -> sub_4144D4 @0x4144E3 call _ZtlSecureFuse<long>(0x416563)
//         -> checksum 校验失败 -> __CxxThrowException(_TI1_AVZException__)
//         -> 0xE06D7363 反复异常 -> GR2D_DX8 渲染层 AV 闪退
//
// 根因: GetWeaponAfterImage 按 afterimage 名惰性建表(162动作x48B 加密RECT,
//   memset 只清 2592B=前54项, 其余靠 WZ 数据写入)。v83 没有 AfterImage/katara.img,
//   双刀主手 katara 查到的表项全零/未初始化 -> 读即炸。技能扩展动作码(163+)
//   更是直接越界读表外堆内存。
//
// 三字格式(IDA _ZtlSecureFuse<long> 实证): {lo, hi, chk}
//   val = lo ^ rotl(hi,5);  合法条件: chk == hi + rotr(lo ^ 0xBAADF00D, 5)
//
// 修法: hook 整个解密函数, 4 组三字全部合法才走原逻辑;
//   任一非法 -> 填默认攻击范围(-40..40)并返回, 不写任何内存, 永不 throw。
//   该函数有 37 个调用点(本地三系/远程玩家/怪物/龙/召唤兽/宠物),
//   原生合法数据零影响, 一处防护全部攻击路径。
// ============================================================

typedef RECT* (__cdecl* fnDecryptRect_t)(RECT* rc, void* src48);
static fnDecryptRect_t g_fnDecryptRect = nullptr;

static __forceinline bool SecTripleValid(const unsigned int* p3) {
    unsigned int x = p3[0] ^ 0xBAADF00Du;               // lo ^ magic
    return (p3[1] + ((x >> 5) | (x << 27))) == p3[2];   // hi + rotr(x,5) == chk
}

// ============================================================================
// ★★ [2026-09-24 用户指令：这种兜底坚决杜绝]
//   此处原有 DecryptRect_SafeGate：非法三字 -> 默认 ±40 范围。
//   它会【实质改变所有实体（本地/远程/怪物/龙/召唤兽/宠物）的攻击与技能判定范围】，
//   属掩盖数据问题。已整块删除，恢复原生行为（原生该抛就抛）。
//   扩展动作码(162+) 的真实 rect 走 GetMeleeAttackRange_CodeMap 映射到原生兄弟码 ——
//   那是"取到正确数据"，不是兜底；真正数据非法的情况后续做专项处理。
//   SecTripleValid 保留在此，供专项处理时复用（未使用的 inline 不产生告警）。
// ============================================================================

// ============================================================================
// [2026-09-24 修复] 扩展动作码(162+) 的攻击范围 rect
// ----------------------------------------------------------------------------
// CActionMan::GetMeleeAttackRange(0x414440) 用
//     *(pAfterImage + 16) + 48 * nAction
// 索引"每动作的 rect 三字表"。该表只有 162 项：nAction >= 162 时读到表外/未初始化，
// 三字校验必然失败 -> DecryptRect_SafeGate 只能回退 ±40（日志里那 5 条
// "attack-rect: bad TSecType triple"）。
// 修法：在这层把扩展码映射成它【第一段引用】的那个原生动作码再往下传，
//   用原生动作的真实 rect（与残影/帧同理：扩展动作本来就是原生帧的重排）。
//   映射不到（没有引用）时原样传下去，仍由 SafeGate 兜底，不会崩。
// ============================================================================
extern int ActionTable_FindNativeSource(int nCode);
extern const wchar_t* ActionTable_StockName(int nCode);

typedef int* (__thiscall* fnGetMeleeAttackRange)(void* pThis, int sAfterimageUOL,
                                                 int nAction, int* rc);
static fnGetMeleeAttackRange g_origGetMeleeAttackRange = nullptr;

static int* __fastcall GetMeleeAttackRange_CodeMap(void* pThis, void* /*edx*/,
                                                   int sAfterimageUOL, int nAction,
                                                   int* rc) {
    int nUse = nAction;
    if (nAction >= 162) {                       // 162 = kStockCount（扩展动作码起点）
        const int nSrc = ActionTable_FindNativeSource(nAction);
        if (nSrc > 0) {
            nUse = nSrc;
            static int s_nMapLogged = 0;
            if (s_nMapLogged < 24) {
                ++s_nMapLogged;
                const wchar_t* pSrcName = ActionTable_StockName(nSrc);
                LOG_INFO("[DualBlade] attack-rect code map: %d -> native %d(\"%ls\")",
                         nAction, nSrc, pSrcName ? pSrcName : L"?");
            }
        }
    }
    return g_origGetMeleeAttackRange(pThis, sAfterimageUOL, nUse, rc);
}

void AttachDualBladeAttackRectFix() {
    // CActionMan::GetMeleeAttackRange @0x414440
    //   B8 3C 78 A7 00 E8 4E C7 64 00 53 56 57 8B D9 8B 7D 0C
    static const char* kGetMeleeRangePattern =
        "B8 3C 78 A7 00 E8 4E C7 64 00 53 56 57 8B D9 8B 7D 0C";
    void* pGMR = GetAddressByPatternQuiet(NULL, kGetMeleeRangePattern);
    if (!pGMR) {
        LOG_WARN("[DualBlade] GetMeleeAttackRange pattern not found, rect code map skipped");
    } else {
        g_origGetMeleeAttackRange = (fnGetMeleeAttackRange)pGMR;
        AttachHook((void**)&g_origGetMeleeAttackRange, CastHook(&GetMeleeAttackRange_CodeMap));
        LOG_INFO("[DualBlade] melee-range code map @0x%08X", (unsigned)(size_t)pGMR);
    }

    // sub_4144D4: push esi / mov esi,[esp+C] / push edi / push [esi+8] / push esi / call fuse
    static const char* kDecryptRectPattern =
        "56 8B 74 24 0C 57 FF 76 08 56 E8 80 20 00 00 8B 7C 24 14";
    void* pDR = GetAddressByPatternQuiet(NULL, kDecryptRectPattern);
    if (!pDR) {
        LOG_WARN("[DualBlade] sub_4144D4 pattern not found, attack-rect gate skipped");
    } else {
        g_fnDecryptRect = (fnDecryptRect_t)pDR;
            // ★ [2026-09-24] 不再挂钩：兜底已删除，一律走原生解密（见上方说明）。
            // AttachHook((void**)&g_fnDecryptRect, CastHook(&DecryptRect_SafeGate));
        LOG_INFO("[DualBlade] attack-rect gate @0x%08X", (unsigned)(size_t)pDR);
    }

    // GetWeaponAfterImage (0x40AC78): mov eax,0xA76310 / call __chkstk / sub esp,0xF0
    // SEH 包装: v83 缺 AfterImage/katara.img 时原生建表路径 AV/com_error throw -> 返回 null,
    // GetMeleeAttackRange 走原生 else 分支(默认 rect), 不炸。
    if (!g_origGetWeaponAfterImage) {
        static const char* kGetWeaponAfterImagePattern =
            "B8 10 63 A7 00 E8 16 5F 65 00 81 EC F0 00 00 00";
        void* pGWA = GetAddressByPatternQuiet(NULL, kGetWeaponAfterImagePattern);
        if (!pGWA) {
            LOG_WARN("[DualBlade] GetWeaponAfterImage pattern not found, SEH wrap skipped");
        } else {
            g_origGetWeaponAfterImage = (fnGetWeaponAfterImage)pGWA;
            AttachHook((void**)&g_origGetWeaponAfterImage, CastHook(&GetWeaponAfterImage_DualFix));
            LOG_INFO("[DualBlade] GetWeaponAfterImage SEH wrap @0x%08X", (unsigned)(size_t)pGWA);
        }
    }
}





// [2026-08-30] sub_764AFE@0x764AFE 技能等级查询兜底(CodeCave).

// sub_764795(按武器类型查"精通技能"的技能值；喂 CalcDamage::PDamage / 出手流程 / 属性面板)
//   wt=33(短刀) 分支原本写死 4200000(v83 的 420=侠盗 -> 匕首精通)，你们数据里没有 -> 读它即崩。
//   [2026-09-24] 已把该处 imm32 改指 4300000(双刀精通)；本 cave 改为盯 4300000。

// -> GetSkillLevel -> CSkillInfo::GetSkill -> Skill.wz 读取.

// 若 Skill.wz 缺该技能数据或损坏, 查询过程 CANVAS.DLL 崩(本次闪退根因,

// crash_veh: TryDoingMeleeAttack 0x950F16 -> CANVAS.DLL, 野 EIP 0x1B2).

// 兜底: a2==0x401640 时直接返回 0(跳过 Skill.wz 查询), 其它技能 ID 走原生.
//   它在【数据缺失】时才会触发并明确报警；一旦日志证明 4300000 的数据存在，本段即可整条删除。

// prologue: push ebp/mov ebp,esp/push ecx/mov ecx,dword_BE78DC (10字节) -> 跳回 pSLG+10 = 0x764B08.

//   ★ 2016-08-30 crash_veh 铁证: 原代码 pSLG+6(0x764B04) 落在 mov ecx 指令中间,

//     残留字节 DC 78 BE 00 被当指令执行 -> fdivr [eax-66] -> 访问野地址 AV 闪退.

//     非 4200000 参数调用(进游戏读技能数据)必崩, 4200000 走 skip 分支不触发.

static DWORD g_dwSkillLevelGuardBack = 0;

// ★★ [2026-09-24 用户口径：别影响其他职业]
//   这条兜底的本来目的只是"双刀拿短刀时别去读 4200000 那条不存在的数据"；
//   但短路条件写成"任何职业查 4200000 都返回 0" -> 把【侠盗】自己的匕首精通也归零了。
//   现在改成：只有真双刀（job ∈ 430..434 && 盾位 134 && subJob==1 && 主武器 133）才短路。
//   其它职业（含侠盗）一律走引擎原生：它们该拿到自己的精通值，一行都不插手。
extern "C" int SkillLevelGuard_ShouldSkip() {
    return IsRealDualBladeArmed() ? 1 : 0;
}

extern "C" void SkillLevelGuard_Log() {

    static volatile bool s_logged = false;

    if (!s_logged) {

        s_logged = true;

        // 只报一次：说明 4200000（短刀那格指向的侠盗匕首精通）的数据读不到 —— 双刀拿短刀时会撞上它。
        // 攻速不受影响（攻速走 get_attack_speed_degree 那条链）；
        // 受影响的是"精通那一档技能值"（伤害计算/属性面板里用到）。
        LOG_WARN("[DualBlade] skill 4200000 (dagger mastery lookup, hit by dual blade) short-circuited: "
                 "Skill.wz data missing -> this tier value is treated as 0. "
                 "(attack speed unaffected; supply the skill data to drop this safety net)", 0);

    }

}

__declspec(naked) static void SkillLevelGuard_cave() {

    __asm {

        mov eax, [esp+8]            // a2 = skillId (cdecl: [esp+4]=a1, [esp+8]=a2, [esp+C]=a3)

        cmp eax, 401640h            // 0x401640 = 4200000（v83: wt=33 短刀 -> 侠盗匕首精通）

        jne orig

        // ★ [2026-09-24] 只有双刀才短路；其它职业（含侠盗）原样调用引擎。

        pushad

        call SkillLevelGuard_ShouldSkip

        test eax, eax

        popad                       // popad 不改标志位 -> 用 ZF 判断

        jz orig

        pushad

        call SkillLevelGuard_Log

        popad

        xor eax, eax                // 返回 0 (跳过 GetSkillLevel/Skill.wz 查询)

        ret                         // __cdecl: caller 清理 3 参

    orig:

        push ebp

        mov ebp, esp

        push ecx

        mov ecx, dword ptr ds:[0x00BE78DC]   // 重放 prologue: mov ecx, dword_BE78DC

        jmp dword ptr [g_dwSkillLevelGuardBack]   // -> 0x764B08

    }

}





// ============================================================

// PATCH I: CUser::RegisterAfterimage (0x92FB41) 残影数组越界兜底.

// 双刀普攻 PATCH E 返回 swingD 专属动作码 162-194 (179/180/181),

// 但残影层数组由 GetWeaponAfterImage 只按动作码 0-161 构建

// (do-while v74<7776, 48*162=7776) -> CreateAfterimageLayer 里

// *(*(WA+12) + 4*179) 越界读垃圾指针 -> 崩溃 (crash_veh target=0x0C9371D2).

// 此处把 162-194 映射到普通短剑挥砍(9): 残影索引合法不越界,

// 双刀 swingD 动作本身(SetAttackAction)不受影响.

// 调用约定: __thiscall (this, a2, a3, nAction, sAfterimageBSTR, a6, a7)

// = 1 this + 6 栈参, hook 必须声明 8 参 __fastcall (pThis, edx, ...).

typedef int(__thiscall* fnRegisterAfterimage)(void* pThis, int a2, int a3, int a4, void* a5, int a6, int a7);

static fnRegisterAfterimage g_origRegisterAfterimage = nullptr;

// actiontable_expand.cpp 导出：按名字取我们注册的自定义动作码（未注册返回 -1）
extern int ActionTableExpand_FindNewActionCode(const wchar_t* pName);

// 副手残影名缓存（Ztl_bstr_t，静态保活；PATCH I 里直接把它内部的 Data_t* 传下去）
// [2026-09-20] 主手式残影名（定义在本文件靠后、紧挨 DualBlade_GetShieldItemId，
//   那里才有装备槽/TSec 解码）。AI-diag 实证：主手式传来的 UOL 是
//   "Character/Afterimage/swordOL/0"（挂了 katara 的名）-> 主手式没残影。
static const wchar_t* DualBlade_GetMainAfterImage(void);

// [2026-09-20] 诊断辅助：安全读一个 bstr 的宽字符串（定义在残影守卫一节）。
static const wchar_t* SafeReadBstrW(void* pData);

static Ztl_bstr_t s_bstrKataraAfterImage;

// 读 katara 的 info/afterImage（官方双刀在类型 10 下用的残影名，如 "swordOL"）。
// 只读一次并缓存；读不到返回 nullptr（此时不替换，保持原行为）。
static const wchar_t* DualBlade_GetKataraAfterImage() {

    static wchar_t s_szName[64] = { 0 };
    // [2026-09-23] 只缓存成功结果：旧实现用 s_bTried 连"读不到"也一起缓存了 ——
    //   若首次调用早于装备数据就绪(登录后立刻出手)，残影名会被永久钉成 nullptr，
    //   本局再也换不了残影。现在读不到就下次再试，不影响正确性。
    if (s_szName[0]) {
        return s_szName;
    }
    const int nId = DualBlade_GetShieldItemId();

    if (nId <= 0) {

        return nullptr;

    }

    wchar_t szPath[128];

    _snwprintf_s(szPath, _countof(szPath), _TRUNCATE,

                 L"Character/Weapon/%08d.img/info", nId);

    try {

        IWzPropertyPtr pInfo = get_rm()->GetObjectA(szPath).GetUnknown();

        if (pInfo) {

            Ztl_variant_t v = pInfo->item[L"afterImage"];

            if (v.vt == VT_BSTR && v.bstrVal && v.bstrVal[0]) {

                wcsncpy_s(s_szName, _countof(s_szName), v.bstrVal, _TRUNCATE);

                LOG_INFO("[DualBlade] katara(%d) afterimage name = \"%ls\"", nId, s_szName);

            }

        }

    } catch (...) {

    }

    return s_szName[0] ? s_szName : nullptr;

}



static int __fastcall RegisterAfterimage_DualFix(void* pThis, void* /*edx*/, int a2, int a3, int a4, void* a5, int a6, int a7) {

    // [2026-08-30] 保持 162-194 原样传下去（162..179 的越界由 CreateAfterimageLayer

    // 守卫 + 残影表扩容处理，见 PATCH S2）。

    // ★★ 2026-09-20 副手残影名修正：

    //   残影名来自 CAvatar+0x464（由 NotifyAvatarModified 从"当前攻击武器"写），

    //   v83 里攻击类型是我们手动置 10 的，客户端并不知道"katara 才是攻击武器"，

    //   所以这个字段一直是主手短剑的 info/afterImage("swordOS")。

    //   结果：播副手那一式(swingD1)时画出来的刀光仍是主手的 -> "主刀进行了两次"。

    //   官方做法：katara 的 info/attack=10 -> 客户端以 katara 为攻击武器 -> 残影名 swordOL。

    //   这里补上：副手挥砍/突刺这两式改用 katara 的 info/afterImage。

    if (DualBlade_IsDualBladeJob(DualBlade_GetCurrentJob()) && DualBlade_HasKatara()) {

        // ★★ 2026-09-20 主手式(179=swingD2)残影名修正：
        //   引擎原生传来的 UOL 是【路径】形式 "Character/Afterimage/swordOL/0"
        //   （挂的是 katara 的名）-> 主手式没残影。14:45 版改成"纯名字"后引擎连
        //   残影层都不建了 -> 引擎对主手式要的就是【路径形式】，只把名字换对：
        //   Character/Afterimage/<主手武器的 info/afterImage>/0
        const int nSwingD2 = ActionTableExpand_FindNewActionCode(L"swingD2");
        if (a4 == nSwingD2) {
            const wchar_t* pMain = DualBlade_GetMainAfterImage();
            if (pMain) {
                wchar_t szUol[96];
                _snwprintf_s(szUol, _countof(szUol), _TRUNCATE,
                             L"Character/Afterimage/%ls/0", pMain);
                static Ztl_bstr_t* s_pMainName = nullptr;
                if (!s_pMainName) {
                    s_pMainName = new Ztl_bstr_t(szUol);
                }
                void* pMainRef = *reinterpret_cast<void**>(s_pMainName);
                if (pMainRef) {
                    _InterlockedIncrement(reinterpret_cast<volatile long*>(
                        static_cast<char*>(pMainRef) + 8));
                }
                static int s_nMainSubst = 0;
                if (s_nMainSubst < 4) {
                    ++s_nMainSubst;
                    LOG_INFO("[DualBlade] afterimage uol -> \"%ls\" for main-hand action %d",
                             szUol, a4);
                }
                return g_origRegisterAfterimage(pThis, a2, a3, a4, pMainRef, a6, a7);
            }
        }

        const int nSwingD1 = ActionTableExpand_FindNewActionCode(L"swingD1");

        const int nStabD1  = ActionTableExpand_FindNewActionCode(L"stabD1");

        if (a4 == nSwingD1 || a4 == nStabD1) {

            const wchar_t* pKat = DualBlade_GetKataraAfterImage();

            if (pKat) {

                // ★★ 2026-09-20 所有权修正：改成 new 常驻 + 每次 AddRef。
                //   原来每次调用都 `s_bstrKataraAfterImage = Ztl_bstr_t(pKat)`：
                //   释放旧的 Data_t 又建新的，而引擎侧（残影信息结构）持有的是同一个
                //   Data_t ---- 引用计数一旦被打到 0，残影信息里就是【悬空指针】，
                //   轻则残影不出现，重则渲染时虚调用跳野地址崩溃。
                // Build the full UOL PATH, identical in form to what the native
                // engine passes for the main-hand action (see the 179 branch above:
                // "Character/Afterimage/swordOS/0"). GetWeaponAfterImage parses the
                // afterimage name out of that path; passing the bare name "swordOL"
                // makes it return NULL -> the off-hand afterimage layer is never
                // built (only the main-hand 179 had one). The WZ data itself exists
                // (AI-diag resolves swordOL.img/10/stabD1), so this is purely a
                // remap-format bug, not a missing-data bug.
                wchar_t szKatUol[96];
                _snwprintf_s(szKatUol, _countof(szKatUol), _TRUNCATE,
                             L"Character/Afterimage/%ls/0", pKat);
                static Ztl_bstr_t* s_pKataraName = nullptr;
                if (!s_pKataraName) {
                    s_pKataraName = new Ztl_bstr_t(szKatUol);
                }
                void* pNameRef = *reinterpret_cast<void**>(s_pKataraName);
                if (pNameRef) {
                    _InterlockedIncrement(reinterpret_cast<volatile long*>(
                        static_cast<char*>(pNameRef) + 8));
                }

                static int s_nSubst = 0;

                if (s_nSubst < 4) {

                    ++s_nSubst;

                    LOG_INFO("[DualBlade] afterimage uol -> \"%ls\" for off-hand action %d", szKatUol, a4);

                }

                return g_origRegisterAfterimage(

                    pThis, a2, a3, a4,

                    pNameRef, a6, a7);

            }

        }

    }

    return g_origRegisterAfterimage(pThis, a2, a3, a4, a5, a6, a7);

}




static DWORD FindBytesVa(DWORD startVa, DWORD endVa, const unsigned char* pat, size_t len) {

    for (DWORD va = startVa; va + len <= endVa; va++) {

        if (memcmp((const void*)va, pat, len) == 0) return va;

    }

    return 0;

}









void AttachDualBladeWeaponFix() {

    // --- PATCH A: get_weapon_type (0x460AA0) ---

    static const char* kGWTPattern =

        "8B 44 24 04 99 B9 40 42 0F 00 F7 F9 83 F8 01 75 ?? 8B 44 24 04 99 B9 10 27 00 00 F7 F9 6A 64 59 99 F7 F9 8B C2";

    void* pGWT = GetAddressByPatternQuiet(NULL, kGWTPattern);

    if (!pGWT) { LOG_WARN("[DualBlade] get_weapon_type pattern not found, PATCH A skipped"); }

    else {

        g_origGetWeaponType = (fnGetWeaponType)pGWT;

        AttachHook((void**)&g_origGetWeaponType, CastHook(&GetWeaponType_DualFix));

    }



    // --- PATCH B: IsCorrectWeaponType (0x766157) ---

    static const char* kICWTPattern =

        "55 8B EC 8B 01 BA 8E A5 B8 00 3B C2 0F 8F 82 00 00 00 0F 84 EC 00 00 00";

    void* pICWT = GetAddressByPatternQuiet(NULL, kICWTPattern);

    if (!pICWT) { LOG_WARN("[DualBlade] IsCorrectWeaponType pattern not found, PATCH B skipped"); }

    else {

        g_origIsCorrectWeaponType = (fnIsCorrectWeaponType)pICWT;

        AttachHook((void**)&g_origIsCorrectWeaponType, CastHook(&IsCorrectWeaponType_DualFix));

    }





    // --- PATCH C/D (is_correct_bodypart / get_bodypart_from_item) ---

    // NOTE: these two functions are ALREADY hooked by sixrings.cpp (AttachSixRingsMod)

    // for the ring slots. Dual-blade katara(134) handling is added inside sixrings.cpp

    // hooks instead of re-detouring here, to avoid a second detour on the same address.












    // ★★ [2026-09-24 已撤回] 曾把 sub_764795 里 wt=33 那格 push 4200000 改成 push 4300000
    //   （双刀精通）。撤回原因（用户口径）：
    //     · 服里有【侠盗】也拿短刀，同一个查询会被他们一起改到 —— 不能影响其它原生职业；
    //     · 而且"熟练度/精通那一档到底对哪里加多少"尚未查清（已知它紧跟在 GetPAD 之后
    //       进 PDamage 的浮点因子，但字段语义未定），不该盲改。
    //   正确做法（待定）：挂 sub_764795，按职业挑 id（双刀 -> 4300000，其它 -> 原样），
    //   保持"非双刀一行不插手"。
    // [2026-08-30] sub_764AFE 技能查询兜底(0x401640/4200000 -> 0)

    static const char* kSLGPattern = "55 8B EC 51 8B 0D DC 78 BE 00 83 65 FC 00 56 57 8D 45 FC";

    unsigned char* pSLG = (unsigned char*)GetAddressByPatternQuiet(NULL, kSLGPattern);

    if (!pSLG) { LOG_WARN("[DualBlade] sub_764AFE pattern not found, SkillLevel guard skipped"); }

    else {

        // 命中 2 处 (0x764AFE/0x78DEA6); GetAddressByPatternQuiet 返回第一个 = 0x764AFE.

        // cave 内 a2==0x401640 检查确保只跳过 4200000 查询, 其它调用(含 0x78DEA6)走原生.

        g_dwSkillLevelGuardBack = (DWORD)(DWORD_PTR)(pSLG + 10);   // 0x764B08 (mov ecx 完整指令之后)

        CodeCave(pSLG, &SkillLevelGuard_cave, 6);

        if (*(unsigned char*)pSLG != 0xE9) { PatchJmp(pSLG, &SkillLevelGuard_cave); }

        LOG_INFO("[DualBlade] PATCH SLG cave @0x%08X (back=%X)", (DWORD)(DWORD_PTR)pSLG, g_dwSkillLevelGuardBack);

    }



    // --- PATCH I: RegisterAfterimage 残影索引兜底 (0x92FB41) ---

    static const char* kRegisterAfterimagePattern =

        "B8 94 B8 AD 00 E8 ?? ?? ?? ?? 51 51 53 57 8B F9 8B 45 14 33 DB 3B C3 89 5D FC";

    void* pRegAI = GetAddressByPatternQuiet(NULL, kRegisterAfterimagePattern);

    if (!pRegAI) { LOG_WARN("[DualBlade] RegisterAfterimage pattern not found, PATCH I skipped"); }

    else {

        g_origRegisterAfterimage = (fnRegisterAfterimage)pRegAI;

        AttachHook((void**)&g_origRegisterAfterimage, CastHook(&RegisterAfterimage_DualFix));

        LOG_INFO("[DualBlade] RegisterAfterimage hook @%p (PATCH I)", pRegAI);

    }




    }







// ============================================================

// Race-select 按钮缩小并排（创建界面 4 个种族按钮）。

// 按钮图由 CCtrlButton 绘制核心 sub_4C0579 1:1 画出（raw_Copy 当前帧 canvas）。

// 我们 detour 该函数：对创建界面的 4 个种族按钮（id 1000/1001/1002/1004）

// 改用 IWzCanvas::CopyEx 按 kRaceBtnScalePct 缩放绘制，并重排成水平并排

// （kNewX 步长 150，缩小图约 130 宽，间距 20），同时改写按钮自身 IWzVector2D

// 位置与命中矩形（self+0x5C/0x60），让"绘制"与"点击命中区"对齐。

// 识别：id 落在 [1000,1004] 且绘制坐标 y==0。实跑确认创建界面种族按钮 y==0；

// ESC 菜单等同 id(1000-1004)按钮 y=128，用 y==0 排除，绝不误伤其它 UI。

// 其余所有按钮（包括其它界面 id 恰好也是 1000-1004 的按钮）走原生路径。

// ============================================================



static const char* kRaceBtnDrawPattern =

    "B8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 EC 1C 53 56 57 33 DB 53 8D 45 F0 8B F1 50 E8";



// ============================================================

// 统一布局表：创建界面 4 个种族按钮的唯一坐标/缩放数据源。

// 画布 = CUINewCharRaceSelect 的 layer，700x460（CreateWnd -372,-2128,700,460）。

// 所有元素（按钮图/文字/高亮）引用本表，确保完整落在 700 宽画布内（边界设计）。

// 缩放 80%：按钮原图约 200x222 -> 160x177。

// kRaceNewX[i] = kRaceLeftMargin + i*(kRaceBtnW+kRaceGap) => {15,185,355,525}，

//   最右右缘 = 525+160 = 685 <= 690（700 画布内留 10px 边距）。

// ============================================================

static const int kRaceScalePct    = 71;   // code-side scale (WZ art keeps its own size)
static const int kRaceCount       = 4;    // knight / adventurer / aran / dual blade
static const int kRaceCanvasW     = 700;  // CUINewCharRaceSelect layer (CreateWnd 700x460)
static const int kRaceNewY        = 79;   // button top y (native)

// The slots are spread inside this band rather than across the whole canvas: the
// sidebar panels on the left are drawn by another window ON TOP of the create
// screen, so anything further left gets covered. Tune these two to move the row.
static const int kRaceRowLeft     = 152;  // left edge of the row (canvas coords)
static const int kRaceRowRight    = 696;  // right edge of the row

// Slot centers are evenly spread over the canvas:
//   c_i = 700*(2i+1)/8 -> 87 / 262 / 437 / 612
// Every element (button art / highlight / description) is placed from its own
// center, so buttons of different source widths stay visually centered.
static int RaceSlotCenterX(int i) {
    if (i < 0) i = 0;
    if (i >= kRaceCount) i = kRaceCount - 1;
    return kRaceRowLeft + (kRaceRowRight - kRaceRowLeft) * (2 * i + 1) / (2 * kRaceCount);
}



// 双刀创建按钮（id 1004）独立 art（方案 A）：默认按钮克隆自战神（aran/BtAran），

// 图是阿兰的。要给双刀换独立图，把 kDualBladeBtnArtRoot 改成客户端

// Data/UI/Login.img（HaSuite 编辑）里新增的节点根路径，结构仿照 aran/BtAran：

//   RaceSelect/dualde/BtDualBlade/

//     normal/0  mouseOver/0  pressed/0  disabled/0  keyFocused/0

// 绘制时按按钮当前状态（this[13]: 0=normal..4=keyFocused）与帧号（this[14]）

// 取对应 canvas；加载不到任何图就回退按钮自带的战神图。只影响 id==1004。

// Art roots of the 4 race slots, under UI/Login.img/RaceSelect/<dir>/
//   <dir>/<btn>/{normal,mouseOver,pressed,disabled}/<frame>  -> button art
//   <dir>/OnAnimation/<frame>                                -> selection highlight
//   <dir>/text/<frame>                                       -> race description
// srcW/srcH are the native WZ sizes (reference only): drawing always reads the
// real canvas size and scales it by kRaceScalePct, so no WZ edit is needed.
struct RaceSlotArt {
    const wchar_t* dir;
    const wchar_t* btn;
    int srcW;
    int srcH;
};

static const RaceSlotArt kRaceSlots[kRaceCount] = {
    { L"knight",    L"BtKnight",    209, 219 },
    { L"normal",    L"BtNormal",    223, 221 },
    { L"aran",      L"BtAran",      181, 222 },
    { L"DualBlade", L"BtDualBlade", 199, 215 },
};

// CCtrlButton state index -> WZ child name. keyFocused has no node in this WZ,
// so it falls back to normal.
static const wchar_t* kRaceBtnStates[5] = {
    L"normal", L"mouseOver", L"pressed", L"disabled", L"normal"
};

// CUINewCharRaceSelect::ctor does `*a1 = &off_AF7360` (IDA 0x615596), so this
// vtable identifies the race-select window without relying on cached pointers.
static const uintptr_t kRaceWndVtable = 0x00AF7360;

// CWnd::InvalidateRect (0x9E04C9) only marks the window dirty; the repaint happens
// on the next UI pass. Native button hover relies on exactly this, so calling it
// with a NULL rect is the supported way to force our rescaled buttons to be
// re-composited with their current position/size.
typedef void (__thiscall* CWndInvalidateRectFn)(void* self, const void* pRect);
static const CWndInvalidateRectFn g_fnWndInvalidateRect =
    reinterpret_cast<CWndInvalidateRectFn>(0x009E04C9);

// Button instances, captured while drawing. A button owns a cached layer and only
// repaints when it is marked dirty, so g_pRaceBtns is used to mark all four dirty
// once per frame from an independent point in the UI pass (see CLogin_Update_RaceBtns).
static void* g_pRaceBtns[kRaceCount] = { nullptr, nullptr, nullptr, nullptr };
// [2026-09-27] 时效保护：按钮是堆对象，离开建角色界面后被销毁，而本模块历史上
// "只记录不清理"，曾在后续 UI 重绘里对已销毁按钮写 0x1C/0x20/0x5C/0x60 属性，
// 踩坏堆上相邻对象（WzFlashRenderer 动画列表项 -> NULL -> 渲染循环 ecx=0 崩溃）。
// 现在：按钮只在"被绘制后的 g_kRaceBtnFreshMs 窗口内"使用，窗口外整批作废。
static const DWORD g_kRaceBtnFreshMs = 5000;
static DWORD g_lastRaceBtnTick = 0;
static void* g_raceBtnVtbl[kRaceCount] = { nullptr, nullptr, nullptr, nullptr };



// 从双刀独立 art 根节点按当前状态/帧号加载 canvas；失败返回空。

// Load one canvas of a race slot. Returns empty on any failure.
//   node  : "BtKnight" / "OnAnimation" / "text"
//   state : button state name, or NULL for single-frame nodes (OnAnimation, text)
static IWzCanvasPtr LoadRaceSlotCanvas(int idx, const wchar_t* node,
                                      const wchar_t* state, int frame) {
    if (idx < 0 || idx >= kRaceCount || !node)
        return IWzCanvasPtr();

    wchar_t path[256];
    if (state && *state)
        _snwprintf_s(path, _countof(path), _TRUNCATE,
                     L"UI/Login.img/RaceSelect/%s/%s/%s/%d",
                     kRaceSlots[idx].dir, node, state, frame);
    else
        _snwprintf_s(path, _countof(path), _TRUNCATE,
                     L"UI/Login.img/RaceSelect/%s/%s/%d",
                     kRaceSlots[idx].dir, node, frame);

    try {
        return get_unknown(get_rm()->GetObjectA(const_cast<wchar_t*>(path)));
    } catch (...) {
        return IWzCanvasPtr();
    }
}

// Currently selected slot: 0..2 from CLogin+0x214 (race), 3 = dual blade.
// The race-select window stores the CLogin instance at wnd+0x6C (ctor: *(a1+27) = CLogin),
// and CLogin+0x214 is the race value written by sub_616283.
static int GetSelectedRaceSlot(void* pRaceWnd) {
    if (g_bWantDualBlade)
        return kRaceCount - 1;

    int race = 1;
    if (pRaceWnd) {
        void* pLogin = *reinterpret_cast<void**>(static_cast<char*>(pRaceWnd) + 0x6C);
        if (pLogin)
            race = *reinterpret_cast<int*>(static_cast<char*>(pLogin) + 0x214);
    }
    if (race < 0 || race > 2)
        race = 1;
    return race;
}
typedef int (__thiscall* RaceBtnDrawFn)(void* self, int x, int y, int a4);

typedef void (__thiscall* CCtrlGetCanvasFn)(void* self, IWzCanvas** ret, int a2);

typedef void (__thiscall* GetBtnFrameFn)(void* self, IWzCanvas** ret);



static RaceBtnDrawFn g_origRaceBtnDraw = nullptr;

static CCtrlGetCanvasFn g_pBtnGetCanvas = nullptr;

static GetBtnFrameFn g_pBtnGetFrame = nullptr;



// ---------------------------------------------------------------- row painting
// Cached canvases: the row is repainted every frame, so never hit the WZ twice.
static IWzCanvasPtr g_raceArt[kRaceCount][5];
static IWzCanvasPtr g_raceHl[kRaceCount];
static IWzCanvasPtr g_raceText[kRaceCount];

static IWzCanvasPtr& RaceSlotArt(int idx, int state, int frame) {
    if (idx < 0) idx = 0;
    if (idx >= kRaceCount) idx = kRaceCount - 1;
    if (state < 0 || state > 4) state = 0;
    if (frame < 0) frame = 0;
    IWzCanvasPtr& c = g_raceArt[idx][state];
    if (!c)
        c = LoadRaceSlotCanvas(idx, kRaceSlots[idx].btn, kRaceBtnStates[state], frame);
    return c;
}

// Paint buttons + highlight + description onto the window canvas (canvas coords).
static void DrawRaceSelectRow(void* wnd, IWzCanvas* dst) {
    if (!wnd || !dst)
        return;

    for (int i = 0; i < kRaceCount; ++i) {
        void* btn = g_pRaceBtns[i];
        if (!btn)
            continue;
        // [2026-09-27] vtable 核对：首字段不符 => 内存已被复用/对象已销毁。
        if (*reinterpret_cast<void**>(btn) != g_raceBtnVtbl[i]) {
            g_pRaceBtns[i] = nullptr;
            continue;
        }

        int state = *(int*)((char*)btn + 0x34);   // this[13]
        int frame = *(int*)((char*)btn + 0x38);   // this[14]
        IWzCanvasPtr art = RaceSlotArt(i, state, frame);
        if (!art)
            continue;

        const int sw = art->Getwidth();
        const int sh = art->Getheight();
        const int dw = sw * kRaceScalePct / 100;
        const int dh = sh * kRaceScalePct / 100;
        if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0)
            continue;

        const int dx = RaceSlotCenterX(i) - dw / 2;
        const int dy = kRaceNewY;

        dst->CopyEx(dx, dy, art.GetInterfacePtr(),
                    CANVAS_ALPHATYPE::CA_OVERWRITE, dw, dh, 0, 0, sw, sh,
                    Ztl_variant_t());

        // Layout + hit box must match what is drawn:
        //   0x1C/0x20 = control size, 0x5C/0x60 = hit box (0 makes it unclickable),
        //   0x18      = IWzVector2D position used for the control's own draw call.
        *(int*)((char*)btn + 0x1C) = dw;
        *(int*)((char*)btn + 0x20) = dh;
        *(int*)((char*)btn + 0x5C) = dw;
        *(int*)((char*)btn + 0x60) = dh;
        IWzVector2D* pv = *(IWzVector2D**)((char*)btn + 0x18);
        if (pv) { pv->put_rx(dx); pv->put_ry(dy); }
    }

    const int sel = GetSelectedRaceSlot(wnd);
    if (sel < 0 || sel >= kRaceCount)
        return;

    // Selection highlight, clipped to the button-art rect and top-left aligned so
    // a later button repaint always covers the previous one.
    IWzCanvasPtr hl;
    if (!g_raceHl[sel])
        g_raceHl[sel] = LoadRaceSlotCanvas(sel, L"OnAnimation", nullptr, 0);
    hl = g_raceHl[sel];

    void* selBtn = g_pRaceBtns[sel];
    IWzCanvasPtr bsrc = selBtn
        ? RaceSlotArt(sel, *(int*)((char*)selBtn + 0x34), 0)
        : IWzCanvasPtr();
    if (hl && bsrc) {
        const int bsw = bsrc->Getwidth();
        const int bsh = bsrc->Getheight();
        const int hsw = hl->Getwidth();
        const int hsh = hl->Getheight();
        const int cw = (hsw < bsw) ? hsw : bsw;
        const int ch = (hsh < bsh) ? hsh : bsh;
        const int bw = bsw * kRaceScalePct / 100;
        const int hw = cw * kRaceScalePct / 100;
        const int hh = ch * kRaceScalePct / 100;
        if (hw > 0 && hh > 0)
            dst->CopyEx(RaceSlotCenterX(sel) - bw / 2, kRaceNewY,
                        hl.GetInterfacePtr(),
                        CANVAS_ALPHATYPE::CA_OVERWRITE, hw, hh, 0, 0, cw, ch,
                        Ztl_variant_t());
    }

}

// ============================================================
// [2026-09-27] race-row 缓存生命周期（花屏+崩溃修复）
//   症状：查看他人详细装备时花屏/卡顿后崩溃；VEH 落点
//     RedrawInvalidatedWindows+0x21A（本 hook 的原生函数内部）与 GR2D_DX8。
//   根因：g_pRaceSelectWnd/g_pRaceBtns/g_raceArt/g_raceHl/g_raceText 只写不清，
//     离开建角色界面后全局 UI 重绘仍走本 hook：对已释放窗口调用 GetCanvas()，
//     再把 CopyEx 写进野画布 —— 图形内存被踩（花屏），随后原生重绘在 +0x21A
//     处 call 到被踩的指针（eip=0）。旧守卫 "*wnd == kRaceWndVtable" 不可靠：
//     堆释放不清零，vtable 字通常原样匹配。
//   修法：a) 阶段闸门（CloneAran 开、set_stage 离开登录体系时关）；
//         b) 异常即退役：第一次踩中只丢一帧并清空全部缓存；
//         c) SEH 兜底，意外不再掀掉客户端。
// ============================================================
static void DualBlade_RaceCachesRetire(const char* sWhy) {
    // [2026-09-27] 只在"确实有东西要清"时打日志：此前每帧 Retire 刷 2516 条。
    const bool bHadState = (g_bRaceStageLive != 0) || (g_pRaceSelectWnd != nullptr);
    g_bRaceStageLive = 0;
    g_pRaceSelectWnd = nullptr;
    for (int i = 0; i < kRaceCount; ++i) {
        g_pRaceBtns[i] = nullptr;
        g_raceBtnVtbl[i] = nullptr;
        g_lastRaceBtnTick = 0;
        // [2026-09-27] 只 Detach（放弃引用、绝不 Release）。
        // 退役可能在"异常路径"中执行，此时 WZ 资源状态未知：Release 存在"提前
        // 释放/引用计数错"的风险（set_stage 那版闪退即由此而来，已回滚）。
        // 进程结束前泄漏几个引用无害，安全优先。
        g_raceHl[i].Detach();
        g_raceText[i].Detach();
        for (int s = 0; s < 5; ++s) {
            g_raceArt[i][s].Detach();
        }
    }
    if (bHadState) {
        LOG_INFO("[DBRaceDraw] caches retired (%s)", sWhy ? sWhy : "?");
    }
}

// resolution.cpp 的 set_stage_hook 调用：进入登录体系=1，进入场景/中转=0。
void DualBlade_RaceStageSet(bool bLoginFamily) {
    if (bLoginFamily) {
        g_bRaceStageLive = 1;
    } else if (g_bRaceStageLive || g_pRaceSelectWnd) {
        DualBlade_RaceCachesRetire("stage leave");
    }
}


typedef int (__cdecl* RedrawInvalidatedWindowsFn)();
static RedrawInvalidatedWindowsFn g_origRedrawInvalidatedWindows = nullptr;

// [2026-09-27] C2712 规避：__try 所在函数内不得有"需要对象展开"的局部对象，
// 而 GetCanvas() 返回的 IWzCanvasPtr（_com_ptr_t）正是其中之一。把"取画布 + 绘制"
// 整体搬进本函数（这里没有 __try，可以自由使用 RAII），__try 只负责调用与兜底。
// [2026-09-27] 异常兜底（独立函数：避免在含 __try 的函数里展开任何对象/临时量）。
// [2026-09-27] 环境变量开关 KAENTAKE_NO_RACEHOOK=1：完全禁用 race-row 补画。
// 用途：一次编译、两次运行，二分判断闪退是否来自本 hook（对照实验）。
static bool DualBlade_RaceHookDisabled() {
    static int s_state = -1;
    if (s_state < 0) {
        char sBuf[8] = {};
        const DWORD n = GetEnvironmentVariableA("KAENTAKE_NO_RACEHOOK", sBuf, sizeof(sBuf));
        s_state = (n > 0 && sBuf[0] == '1') ? 1 : 0;
        LOG_INFO("[DBRaceDraw] race-row hook %s", (s_state != 0) ? "DISABLED (env)" : "enabled");
    }
    return s_state != 0;
}

static void DualBlade_RacePaintFaultedEx(unsigned int uCode, unsigned int uWhere, unsigned int uAddr) {
    // [2026-09-27] 限流：每帧崩时只打前 20 条（此前实测 1 秒刷 1258 条，日志本身成了灾难）。
    static int s_logs = 0;
    if (s_logs < 20) {
        ++s_logs;
        LOG_WARN("[DBRaceDraw] row paint fault code=0x%08X where=%s eip=0x%08X - caches retired",
                 uCode, (uWhere == 1) ? "native" : "paint", uAddr);
    }
    DualBlade_RaceCachesRetire("paint fault");
}

static void DualBlade_RacePaintInner() {
    void* wnd = g_pRaceSelectWnd;
    if (wnd && *reinterpret_cast<void**>(wnd) == reinterpret_cast<void*>(kRaceWndVtable)) {
        // [2026-09-27] 时效闸：按钮缓存只在"最近被绘制过"的窗口内有效；
        // 过期说明界面已离开（按钮已销毁），整批作废、本次不补画。
        if (g_lastRaceBtnTick == 0 ||
            GetTickCount() - g_lastRaceBtnTick > g_kRaceBtnFreshMs) {
            for (int i = 0; i < kRaceCount; ++i) {
                g_pRaceBtns[i] = nullptr;
                g_raceBtnVtbl[i] = nullptr;
            }
            g_lastRaceBtnTick = 0;
            return;
        }
        IWzCanvasPtr canvas = reinterpret_cast<CWnd*>(wnd)->GetCanvas();
        if (canvas) {
            DrawRaceSelectRow(wnd, canvas.GetInterfacePtr());
        }
    }
}

int __cdecl RedrawInvalidatedWindows_RaceHook() {
    // [2026-09-27] 诊断开关：KAENTAKE_NO_RACEHOOK=1 时本 hook 完全空转（二分定位用）。
    if (DualBlade_RaceHookDisabled()) {
        return g_origRedrawInvalidatedWindows();
    }

    // [2026-09-27] 崩溃修复（第二轮）：把"原生调用"也纳入 SEH。
    // 实测崩溃点落在原生函数内部（RedrawInvalidatedWindows+0x21A 处 call 到被踩的
    // 指针，eip=0），而首版只保护了补画 —— 原生崩 = 直接闪退。现在两侧任一出问题
    // 都只丢一帧：记日志 + 退役全部 race 缓存。本函数内只用 POD，满足 C2712。
    unsigned int uFault = 0;
    unsigned int uWhere = 0;   // [2026-09-27] 1 = 原生重绘崩, 2 = 补画崩
    unsigned int uAddr = 0;    // 崩溃 eip（区分真凶用）
    int r = 0;
    // [2026-09-27] 原生与补画分开包 SEH：此前只记 code，无法区分"原生已坏"还是"补画自己错"。
    __try {
        r = g_origRedrawInvalidatedWindows();
    } __except (uFault = static_cast<unsigned int>(GetExceptionCode()),
                uAddr = static_cast<unsigned int>(reinterpret_cast<uintptr_t>(
                           GetExceptionInformation()->ExceptionRecord->ExceptionAddress)),
                uWhere = 1,
                EXCEPTION_EXECUTE_HANDLER) {
        r = 0;
    }
    if (uFault == 0 && g_bRaceStageLive) {
        __try {
            DualBlade_RacePaintInner();
        } __except (uFault = static_cast<unsigned int>(GetExceptionCode()),
                    uAddr = static_cast<unsigned int>(reinterpret_cast<uintptr_t>(
                               GetExceptionInformation()->ExceptionRecord->ExceptionAddress)),
                    uWhere = 2,
                    EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    if (uFault != 0) {
        DualBlade_RacePaintFaultedEx(uFault, uWhere, uAddr);
    }
    return r;
}

int __fastcall RaceBtnDrawHook(void* self, void* /*edx*/, int x, int y, int a4) {
    // [2026-09-27] 诊断开关（与补画共用 KAENTAKE_NO_RACEHOOK=1）：置 1 时连"拦截按钮原生
    // 绘制"也跳过，race-row 功能整体静默 —— 用于二分判断"建角色界面闪退是否来自本模块"。
    if (DualBlade_RaceHookDisabled()) {
        return g_origRaceBtnDraw(self, x, y, a4);
    }

    // Identify the 4 race buttons of the create screen. 1003 ("next",
    // RaceSelect/BtSelect) and same-id buttons of other windows keep native drawing.
    int id = *(int*)((char*)self + 0x14);
    if (id != 1000 && id != 1001 && id != 1002 && id != 1004)
        return g_origRaceBtnDraw(self, x, y, a4);

    void* parent = *(void**)((char*)self + 0x24);
    if (!parent)
        return g_origRaceBtnDraw(self, x, y, a4);
    const void* parentVtbl = *reinterpret_cast<void**>(parent);
    // [2026-09-27] 悬空指针退路收紧：g_pRaceSelectWnd 在窗口销毁后可能被堆复用，
    // 游戏内窗口若恰好复用同址会被误认 -> 持续刷新时效 -> 对已销毁按钮补画踩内存
    // （日志实锤 paint fault）。现在"指针退路"仅在登录体系闸门有效时才可用。
    const bool bByPtr = (g_bRaceStageLive != 0) && (parent == g_pRaceSelectWnd);
    if (parentVtbl != reinterpret_cast<const void*>(kRaceWndVtable) && !bByPtr) {
        // [2026-09-27] 探针已撤（原 skip 日志）。
        return g_origRaceBtnDraw(self, x, y, a4);
    }

    const int idx = (id == 1004) ? (kRaceCount - 1) : (id - 1000);
    g_pRaceBtns[idx] = self;
    g_raceBtnVtbl[idx] = *reinterpret_cast<void**>(self);
    g_lastRaceBtnTick = GetTickCount();

    // [2026-09-27] 探针已撤（原 seen 日志）。

    // No painting here: this runs while the window itself is being repainted, so
    // anything drawn is wiped immediately. The whole row is painted once per frame
    // in RedrawInvalidatedWindows_RaceHook (after the natives).
    return 0;
}


void AttachRaceBtnShrink() {

    unsigned char* p = (unsigned char*)GetAddressByPatternQuiet(NULL, kRaceBtnDrawPattern);

    if (!p) {

        LOG_WARN("[DualBlade] race-btn draw core not found, shrink skipped");

        return;

    }

    // 从绘制核心内部的两个 call 读取目标（构建无关）：

    //   GetCanvas       @ p+0x19 : call rel32

    //   取当前帧 canvas @ p+0x27 : call rel32

    g_pBtnGetCanvas = (CCtrlGetCanvasFn)(p + 0x19 + 5 + *(int*)(p + 0x19 + 1));

    g_pBtnGetFrame  = (GetBtnFrameFn)(p + 0x27 + 5 + *(int*)(p + 0x27 + 1));

    g_origRaceBtnDraw = (RaceBtnDrawFn)p;

    AttachHook((void**)&g_origRaceBtnDraw, CastHook(&RaceBtnDrawHook));

    LOG_INFO("[DualBlade] race-btn draw detour @0x%08X", (uintptr_t)p);

    // Paint the race row right after the native window repaint pass.
    g_origRedrawInvalidatedWindows = reinterpret_cast<RedrawInvalidatedWindowsFn>(0x009E4547);
    AttachHook(reinterpret_cast<void**>(&g_origRedrawInvalidatedWindows),
               CastHook(&RedrawInvalidatedWindows_RaceHook));
    LOG_INFO("[DualBlade] race-row paint hook @0x%08X", (uintptr_t)0x009E4547);

    // [2026-09-27] 窗口析构 hook 方案已废弃并删除（v[0] 实测非析构函数）。生命周期由 RaceStageSet 承担。


}



// ============================================================

// 暗影双刀统一职业判断入口（dualblade_common.h 实现）

// 注意：热路径(攻击施放 detour)禁用 __try/__except(SEH 在 detour

// trampoline 上不安全，见 IsCorrectWeaponType_DualFix 注释)。

// 故 GetCurrentJob / HasKatara 仅做指针判空，不包 SEH。

// ============================================================

static unsigned int DualBlade_Ror32(unsigned int v, int n) {

    return (v >> n) | (v << (32 - n));

}



int DualBlade_GetCurrentJob(void) {

    void* pCtx = *reinterpret_cast<void**>(0x00BE7918);   // CWvsContext 单例

    if (!pCtx) return 0;

    void* pCD = *reinterpret_cast<void**>(reinterpret_cast<char*>(pCtx) + 0x20B8);  // CharacterData

    if (!pCD) return 0;

    const unsigned char* b = reinterpret_cast<const unsigned char*>(pCD) + 0x39;    // 加密 job 数据

    const unsigned int key = *reinterpret_cast<const unsigned int*>(reinterpret_cast<char*>(pCD) + 0x3D);

    unsigned int v = 0xBAADF00D;

    const unsigned char d0 = static_cast<unsigned char>(b[0] ^ b[2]);

    v = DualBlade_Ror32(static_cast<unsigned int>(b[0]) ^ v, 5) + b[2];

    const unsigned char d1 = static_cast<unsigned char>(b[1] ^ b[3]);

    v = DualBlade_Ror32(static_cast<unsigned int>(b[1]) ^ v, 5) + b[3];

    if (v != key) return 0;

    return static_cast<int>(static_cast<short>(d0 | (d1 << 8)));

}



bool DualBlade_IsDualBladeJob(void) {

    return DualBlade_IsDualBladeJob(DualBlade_GetCurrentJob());

}



bool DualBlade_IsDualBladeJob(int job) {

    return job >= 430 && job <= 434;

}



bool DualBlade_IsDualBladeSkill(int skillId) {

    const int c = skillId / 10000;

    return c >= 430 && c <= 434;

}



// TSecType<long>::GetData @0x42873D  (encrypted stat/id -> plain)

// sig: 55 8B EC 83 EC 10 8B 41 08 8A 50 04 53 56 57 89 4D F0

// [2026-08-30] IDA 反编译(0x42873D)确认真实约定:

//   int __usercall TSecType<long>::GetData@<eax>(_BYTE* a1@<ecx>, int a2@<ebx>)

//   -> a1 走 ecx, a2 走 ebx, 无任何栈参数 (a2 只被函数当临时变量使用).

//   旧代码按 __thiscall(2 参) 直接调用: push 了 4 字节而函数 ret 0 不清理

//   -> 栈不平衡 +4, 且 ebx 传的是垃圾值 -> 返回调用链后栈错位 -> ret 跳野 EIP

//   (crash_veh 野 EIP 0x1B2 / MSVC_CPP_EXCEPTION).

//   普攻路径 GRMA -> HasKatara -> 此处; 技能路径 WA cave -> IsDualBladeKataraArmed

//   -> HasKatara -> 同一处. 两条路径都崩, 根因是这一个调用约定错误.

typedef int(__thiscall* fnTSecGetData)(void* pSec, int a2);

static fnTSecGetData g_fnTSecGetData = nullptr;



// 按寄存器约定调用: ecx = pSec, ebx = a2(0), 不 push 任何栈参数.

static int CallTSecGetData(void* pSec) {

    int out = 0;

    __asm {

        push ebx                        // ebx 是 callee-saved(函数内部也保存, 双保险)

        mov  ecx, pSec

        xor  ebx, ebx                   // a2 = 0 (仅作临时变量, 初值无关)

        call dword ptr [g_fnTSecGetData]

        mov  out, eax

        pop  ebx

    }

    return out;

}



// [2026-09-01] 取消 static: dualblade_action.cpp 的副手动作探针需要读盾牌槽(10)的 itemid.

int DualBlade_GetShieldItemId(void) {

    // CharacterData GetItem slot is a ZRef<GW_ItemSlotBase>: [CD - 8*slot + 0xEB]

    // holds a GW_ItemSlotBase* object pointer (NOT a plain item id). The item id

    // lives at object+0x0C encrypted as TSecType<long>; decode it with GetData.

    void* pCtx = *reinterpret_cast<void**>(0x00BE7918);

    if (!pCtx) return 0;

    void* pCD = *reinterpret_cast<void**>(reinterpret_cast<char*>(pCtx) + 0x20B8);

    if (!pCD) return 0;

    void* pObj = *reinterpret_cast<void**>(reinterpret_cast<char*>(pCD) + 10 * 8 + 0xEB); // shield(10)

    if (!pObj) return 0;

    if (!g_fnTSecGetData) {

        g_fnTSecGetData = (fnTSecGetData)GetAddressByPatternQuiet(

            NULL, "55 8B EC 83 EC 10 8B 41 08 8A 50 04 53 56 57 89 4D F0");

        if (!g_fnTSecGetData) return 0;

    }

    return CallTSecGetData(reinterpret_cast<char*>(pObj) + 0x0C);

}



// [2026-09-20] 主手武器 itemid：CharacterData 装备槽 11（与上面盾牌槽(10)同构）。
// ★ 注意：CUserLocal+0x4EC 不是主手 id（实测读到 1332080，而 DBTDM 显示主手 1332007）。
static int DualBlade_GetMainWeaponItemId(void) {
    void* pCtx = *reinterpret_cast<void**>(0x00BE7918);
    if (!pCtx) return 0;
    void* pCD = *reinterpret_cast<void**>(reinterpret_cast<char*>(pCtx) + 0x20B8);
    if (!pCD) return 0;
    void* pObj = *reinterpret_cast<void**>(reinterpret_cast<char*>(pCD) + 11 * 8 + 0xEB); // weapon(11)
    if (!pObj) return 0;
    if (!g_fnTSecGetData) {
        g_fnTSecGetData = (fnTSecGetData)GetAddressByPatternQuiet(
            NULL, "55 8B EC 83 EC 10 8B 41 08 8A 50 04 53 56 57 89 4D F0");
        if (!g_fnTSecGetData) return 0;
    }
    return CallTSecGetData(reinterpret_cast<char*>(pObj) + 0x0C);
}

// [2026-09-20] 主手武器的 info/afterImage（主手式残影名，如 "swordOS"）。只读一次并缓存。
// ★ [2026-09-25] 对外暴露"本机主手武器 item id" —— actiontable_expand 的 [Pick] 日志要用它
//   去探测"这一击的武器层有几帧"(身体层帧数相同、武器层短了就是崩溃/动作不对的根源)。
extern "C" int DualBlade_GetMainWeaponIdPublic(void) {
    __try {
        return DualBlade_GetMainWeaponItemId();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static const wchar_t* DualBlade_GetMainAfterImage(void) {
    static wchar_t s_szName[64] = { 0 };
    // [2026-09-23] 只缓存成功结果：旧实现用 s_bTried 连"读不到"也一起缓存了 ——
    //   若首次调用早于装备数据就绪(登录后立刻出手)，残影名会被永久钉成 nullptr，
    //   本局再也换不了残影。现在读不到就下次再试，不影响正确性。
    if (s_szName[0]) {
        return s_szName;
    }
    const int nId = DualBlade_GetMainWeaponItemId();
    if (nId <= 0) {
        return nullptr;
    }
    wchar_t szPath[128];
    _snwprintf_s(szPath, _countof(szPath), _TRUNCATE,
                 L"Character/Weapon/%08d.img/info", nId);
    try {
        IWzPropertyPtr pInfo = get_rm()->GetObjectA(szPath).GetUnknown();
        if (pInfo) {
            Ztl_variant_t v = pInfo->item[L"afterImage"];
            if (v.vt == VT_BSTR && v.bstrVal && v.bstrVal[0]) {
                wcsncpy_s(s_szName, _countof(s_szName), v.bstrVal, _TRUNCATE);
                LOG_INFO("[DualBlade] main weapon(%d) afterimage name = \"%ls\"", nId, s_szName);
            }
        }
    } catch (...) {
    }
    return s_szName[0] ? s_szName : nullptr;
}

bool DualBlade_HasKatara(void) {

    void* pUser = *reinterpret_cast<void**>(0x00BEBF98);   // CUserLocal 单例 ms_pInstance

    if (!pUser) return false;

    // [2026-09-21] 删掉原先的 `CUserLocal+0x4EC / 10000 == 134` 那条:
    //   实测该字段不是主手 itemid(读到 1332080, 而主手是 1332007), 留着只会
    //   在它恰好命中 134xxxx 时产生假阳性。副手(盾牌槽 10)才是 katara 的权威来源。

    return DualBlade_GetShieldItemId() / 10000 == 134;

}



// [2026-08-30] GetWeaponAfterImage 兜底判定: 双刀职业 + 装备 katara.

// 复用公共入口(均带空指针保护), 供 GetWeaponAfterImage_DualFix 调用.

extern "C" int IsDualBladeKataraArmed(void) {

    const int job = DualBlade_GetCurrentJob();

    if (!DualBlade_IsDualBladeJob(job)) return 0;

    return DualBlade_HasKatara() ? 1 : 0;

}

// ============================================================
// [2026-09-24] 双刀身份判定（用户口径，用于所有【普攻相关】改造）
//   点1 职业 job ∈ 430..434
//   点2 副手/盾位 img 类别 = 134（katara 已装备）
//   点3 职业标识 subJob == 1
//       来源 quest_subjob.cpp 的 g_nLocalSubJob（角色属性包里的 nSubJob）。
//       依据：v95 双刀 = adventurer family + subJob 1（见本文件头部注释）。
//   这三套改造(动作类型字段 + 武器动作名 D->O 重映射)只对双刀成立；漏到别的
//   号上时，武器 img 没有 D 节点 -> 武器层空画布 -> MCS 拦截/剔帧 -> 普攻"一下变两下"。
//   ★ 诊断：每换一个角色/任一输入变化就打一行，含【角色名】——切号核对 subJob 用。
// ============================================================
extern "C" unsigned short GetLocalSubJobFlag(void);   // quest_subjob.cpp

// ============================================================
// [2026-09-24 根因修复] 此处原有一个 DualBlade_PeekCharName()：把
//   CWvsContext@0x00BE7918 -> +0x20B8 -> +4 当作 ZXString<char> 取本机角色名，
//   纯粹为了让日志打一行 char="姓名"。crash_veh 的符号解析把它钉死了：
//     eip      = DualBlade_PeekCharName+0x76   （逐字节拷贝循环，edi = cb = 32）
//     #00      = IsRealDualBladeArmed+0xB2     （调用它）
//     #01      = LoadItemAction_Remap+0xCB     （每次物品动作加载）
//     源指针   = 0xF3B4A1B0（跨局完全一致、本局 158 次，每帧重复）
//   => 那条链里 +4 读出来的根本不是字符串指针，而是别人的一个数据字段；
//      身份判定没有任何理由去 deref 未经验证的结构。已删除该函数，
//      判定只用 job / 盾位 img 类别 / subJob 三个字段（都是直读角色属性）。
//   要把角色名加回日志，先得在 IDA 里把这条链真正核实一遍——
//   "+4 取出来是野值" 这件事本身就是它没核实过的证据。
// ============================================================
// ★★ [2026-09-24 用户口径] 134(katara) 能否【穿戴】的三轮校验：
//        job/10 == 43   &&   主武器类别 == 133   &&   subJob == 1
//   ★ 关键：这里【绝不能】用 IsRealDualBladeArmed() —— 它的第 2 条查"盾位是否已是 134"，
//     而穿戴合法性判定发生在 katara【还没穿上】的那一刻，用它就会自锁（永远穿不上）。
//   所以穿戴判定必须用"主武器 + 职业 + subJob"这组，而不是"盾位已是 katara"。
extern "C" int DualBlade_CanWearKatara(void) {
    __try {
        const int nJob = DualBlade_GetCurrentJob();
        const int nWeapon = DualBlade_GetMainWeaponItemId();
        const int nSub = static_cast<int>(GetLocalSubJobFlag());
        return ((nJob / 10 == 43) && (nWeapon / 10000 == 133) && (nSub == 1)) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

extern "C" int IsRealDualBladeArmed(void) {
    int nJob = 0;
    int nCls = 0;
    int nSub = 0;
    int nWpn = 0;
    __try {
        nJob = DualBlade_GetCurrentJob();
        const int nShield = DualBlade_GetShieldItemId();
        nCls = (nShield > 0) ? (nShield / 10000) : 0;
        nSub = static_cast<int>(GetLocalSubJobFlag());
        // ★ 三轮之"主武器 = 133"：防止"43x + 盾位 134 + 主手不是 133"被认成双刀。
        nWpn = DualBlade_GetMainWeaponItemId() / 10000;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    // 四条件（用户口径的三轮 + 盾位已是 katara）：
    //   job ∈ 430..434  &&  盾位 = 134  &&  subJob == 1  &&  主武器 = 133
    const bool bOk = (nJob >= 430 && nJob <= 434) && (nCls == 134) && (nSub == 1)
                     && (nWpn == 133);

    // ★ [2026-09-24] subJob 单点故障探测：
    //   subJob 的唯一来源是 quest_subjob.cpp 里那个"角色属性包多读一个 WORD"的全局协议
    //   cave（服务端必须同版本）。服务端不发该 WORD / 字段顺序不符 -> g_nLocalSubJob 恒 0
    //   -> 本判定永远 false -> 整条双刀链（动作类型字段/武器名重映射/MCS/两段伤害/影子）
    //   全部保持原生 = "看起来改了什么都没生效"，且不报错。见到就明确报一次。
    if (!bOk && (nJob >= 430 && nJob <= 434) && (nCls == 134) && (nSub != 1)) {
        static bool s_bLoggedSubJobFail = false;
        if (!s_bLoggedSubJobFail) {
            s_bLoggedSubJobFail = true;
            LOG_WARN("[DualBlade] gate not satisfied: job=%d katara(134)=%d subJob=%d "
                     "mainWeapon=%d (need job 43x, katara, subJob=1, mainWeapon 133) -> ALL "
                     "dual-blade paths stay native (silent no-op, not a crash)",
                     nJob, nCls, nSub, nWpn);
        }
    }

    // ★ 诊断日志：角色名 + 三个输入，换号或任一值变化时打一行
    static int s_nLastJob = -2;
    static int s_nLastCls = -2;
    static int s_nLastSub = -2;
    if (nJob != s_nLastJob || nCls != s_nLastCls || nSub != s_nLastSub) {
        s_nLastJob = nJob;
        s_nLastCls = nCls;
        s_nLastSub = nSub;
        LOG_INFO("[DualBlade] identity: job=%d si=%d subJob=%d -> %s",
                 nJob, nCls, nSub,
                 bOk ? "ARMED (D-actions + remap on)" : "off (native attack)");
    }
    return bOk ? 1 : 0;
}





// ============================================================

// 双刀普攻两段攻击（复刻 95 单包 attackCount=2 机制）

// 95：TryDoingNormalAttack 发包 Encode1((m_nAttackActionType==10)+1)；双刀(m_nAttackActionType=10，由 katara 副手映像 nAttack 覆盖)时攻击次数=2

//    = 单包两段伤害（主手一段 + 副手一段），动画串接由 get_random_melee_attack_action type3 行{9,11} 呈现（主手挥完副手才挥，非同时砍）

// v83：普攻 TryDoingNormalAttack 发包 Encode1(1) @0x95775F(push 1) 硬编码，缺双刀两段

// 复刻：双刀(IsDualBladeJob() && HasKatara())普攻时把攻击次数改为 2，服务端按 attackCount 结算两段伤害

// 用 code cave 覆盖 push 1 处，重放 push nCount; lea ecx; call Encode1 后跳回，不写死 RVA（特征码定位）

// ============================================================



// Disambiguate overloads: __asm cannot resolve DualBlade_IsDualBladeJob(void)/(int) by bare name,
// so take function pointers (explicit static_cast picks the (void) overload) and call indirectly.
static bool (* const k_fnIsDualBladeJob)(void) =
    static_cast<bool (*)(void)>(&DualBlade_IsDualBladeJob);
static bool (* const k_fnHasKatara)(void) =
    static_cast<bool (*)(void)>(&DualBlade_HasKatara);


// ---- [2026-09-05] RESTORED two-hit implementation -------------------------
// This is the mechanism that originally produced two damage segments: it patches the
// attackCount VARIABLE (v292) inside CUserLocal::TryDoingMeleeAttack, so the same value
// feeds CalcDamage::PDamage, the damage-number display loop and the packet encoder.
// Layout @CUserLocal::TryDoingMeleeAttack (raw bytes verified in this exe):
//   0x951BFD: 8B 45 18   mov eax,[ebp+18h]      ; i (=1 for normal attack)
//   0x951C00: 89 45 A8   mov [ebp-58h],eax      ; v292 = i     <-- cave 5 bytes here
//   0x951C03: EB 03      jmp 0x951C08
//   0x951C05: 89 75 A8   mov [ebp-58h],esi      ; left intact
// Do NOT combine with the disabled push-1 cave (0x95775F) or the count doubles.
static const DWORD kDBTwoHitBack = 0x00951C08;

__declspec(naked) void DualBlade_TwoHit_cave() {
    __asm {
        cmp dword ptr [g_nDBTwoHit], 0
        je db2_orig
        cmp eax, 1
        jne db2_orig
        cmp dword ptr [ebp+0Ch], 0      // SKILLENTRY* == 0 -> normal attack only
        jne db2_orig
        mov eax, 2
    db2_orig:
        mov dword ptr [ebp-58h], eax    // original instruction: v292 = eax
        jmp kDBTwoHitBack
    }
}

// ============================================================
// 镜像分身(4331002) 影子追打 ---- 段数追加
// ------------------------------------------------------------
// v95 的做法(TryDoingMeleeAttack, VA 0x921511..0x921567):
//     factor = 1;
//     if (bShadowPartner != 0 && !is_mirror_excepted_skill(nSkillID))
//         factor = 2;                                  // 0x92152D
//     nSeg = min(attackCount * factor, 15);            // 0x921557 imul / 0x92155F clamp
//   is_mirror_excepted_skill(0x720AA0) 的表: 4331003 / 4321002 / [4341003..4341004]
//
// v83 的对应位置: 段数在 0x951C00/0x951C05 定稿后写入 [ebp-58h](=v292, 见上),
// 之后才被 PDamage / 伤害数字 / 攻击包 Encode4 循环消费。所以"追加"就补在
// 0x951C08 ---- 定稿之后、消费之前, 与原生 clamp 上限 15 保持一致。
// 不开 buff 时 factor=1, 一个字节都不动。
// ============================================================
static const DWORD kDBShadowBack  = 0x00951C12;   // clamp 之后继续
static const DWORD kDBShadowSkip  = 0x00951CA2;   // 原 jle 目标 (var_14 <= 0)

extern "C" int __cdecl DualBlade_ShadowFactor(void* pSkillEntry);
extern "C" int __cdecl DualBlade_ShadowSegments(int nSeg, int nFactor);

// ---- [2026-09-22] 镜像分身"影子份额"上报的共享状态 --------------------------
// 累加器: 攻击包逐段写出去时由 DualBlade_MirrorSegAcc_cave 累加影子那半段;
// g_dbMirrorDoubled / g_dbMirrorShadowStart 在下面这个 cave(段数定稿处)写死。
volatile unsigned int g_dbMirrorShadowAccLo = 0;
volatile unsigned int g_dbMirrorShadowAccHi = 0;
volatile unsigned int g_dbMirrorBodyAccLo  = 0;   // 本体那半段合计(只对账用, 不上报)
volatile unsigned int g_dbMirrorBodyAccHi  = 0;
volatile int g_dbMirrorSegTotal    = 0;   // 本次段数(翻倍后的 v292)
volatile int g_dbMirrorDoubled     = 0;   // 本次攻击是否真的追加了影子段
volatile int g_dbMirrorShadowStart = 0;   // 影子段起始下标(翻倍后 nSeg/2, 与 PDamage 的 nHalf 同一个数)

extern "C" void __cdecl DualBlade_ResetMirrorShadowAcc(void);

__declspec(naked) void DualBlade_ShadowSeg_cave() {
    __asm {
        // ★ 每次近战攻击的必经点(段数在这里定稿), 顺手把上报状态清零 ——
        //   必须在攻击包构建之前, 否则会把上一次的残值报出去。
        pushad
        call    DualBlade_ResetMirrorShadowAcc
        popad

        push    ecx
        push    edx
        push    [ebp+8]                   // arg_0 = SKILLENTRY* (0 = 普攻, 原生 0x951BBD 就试它)
        call    DualBlade_ShadowFactor    // eax = factor (1 或 2)
        add     esp, 4
        cmp     eax, 1
        jle     sf_done
        push    eax                       // factor
        push    dword ptr [ebp-58h]       // 当前段数 v292
        call    DualBlade_ShadowSegments  // eax = min(v292 * factor, 15)
        add     esp, 8
        mov     [ebp-58h], eax
        // ★ 翻倍了 => 后半段就是影子。记下"有效"和起点, 供累加/上报使用。
        //   例外技能(4331003/4321002/4341003..4341004)factor=1 走不到这里,
        //   所以它们**不会**被误报成有影子 —— 这正是不再让服务端去猜的关键。
        mov     dword ptr [g_dbMirrorDoubled], 1
        mov     dword ptr [g_dbMirrorSegTotal], eax
        mov     ecx, eax
        sar     ecx, 1                    // 起点 = nSeg/2
        mov     dword ptr [g_dbMirrorShadowStart], ecx
    sf_done:
        pop     edx
        pop     ecx
        cmp     dword ptr [ebp-14h], 0    // 原指令: cmp [ebp+var_14], 0
        jle     sf_skip
        jmp     kDBShadowBack
    sf_skip:
        jmp     kDBShadowSkip
    }
}

// factor: 1 = 不动, 2 = 影子追打。95 的 is_mirror_excepted_skill 表照搬。
// 顶层入口 g_nDBShadowPartner = 双刀(job 43x) && katara(SI 134) && SHADOWPARTNER,
// 由 DB_RefreshDualAttackState 每帧算好; 任一不成立这里直接返回 1, 原生 eax 分毫不动。
extern "C" int __cdecl DualBlade_ShadowFactor(void* pSkillEntry) {
    if (g_nDBTwoHit == 0 || g_nDBShadowPartner == 0) {
        return 1;                       // 非双刀/无 katara/无影子 -> 一个字节都不动
    }
    if (pSkillEntry) {
        __try {
            // SKILLENTRY 首字段 = nSkillID (95 用 [ebp-0x1B0] 传的就是它)
            const int nSkillId = *reinterpret_cast<const int*>(pSkillEntry);
            static int s_nLastLogged = 0;
            if (nSkillId != s_nLastLogged) {
                s_nLastLogged = nSkillId;
                LOG_INFO("[DualBlade] shadow-seg: active skill=%d", nSkillId);
            }
            // 95: is_mirror_excepted_skill @0x720AA0
            if (nSkillId == 4331003 || nSkillId == 4321002 ||
                (nSkillId >= 4341003 && nSkillId <= 4341004)) {
                return 1;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return 1;
        }
    }
    return 2;
}

extern "C" int __cdecl DualBlade_ShadowSegments(int nSeg, int nFactor) {
    int n = nSeg * nFactor;
    if (n > 15) {
        n = 15;                         // 与原生 clamp (mov esi,0Fh) 一致
    }
    return n;
}

// ============================================================
// 镜像分身(4331002) 影子数值 ---- 百分比跟着 4331002 走
// ------------------------------------------------------------
// v95 的 CalcDamage::PDamage(VA 0x731CCE..0x731D31):
//     if (SecondaryStat::_ZtlSecureGet_nShadowPartner_() == 0) goto 普通;
//     rOpt = SecondaryStat::_ZtlSecureGet_rShadowPartner_();
//     if (rOpt != 4331002) goto 普通;                    // 0x731CEF jnz
//     if (is_mirror_excepted_skill(...)) ...;            // 0x731D09
//     GetSkillLevel(cd, 4331002, &s_pMirrorImaging);     // 0x731D31  ★
//   -> 影子段的伤害比例取自 4331002 自己的 level data(x), 不是隐士的 4111002。
// v83 的 PDamage 只会写死 push 4111002(0x78DFE1); 这里把这 10 字节换成动态取值:
// 双刀且挂着镜像分身时喂 4331002, 其它情况原样 4111002 ---- 隐士/夜行者不受影响。
// ============================================================
int   g_nDBShadowSkillId = 4111002;

static const DWORD kDBShadowSkillBack = 0x0078DFE6;

__declspec(naked) void DualBlade_ShadowSkillId_cave() {
    __asm {
        // ★ 输出槽必须继续用原生的 dword_BF005C: 就在 5 条指令之后,
        //   0x78DFEF `mov eax, dword_BF005C` 是硬编码读这个槽拿 SKILLENTRY* 的
        //   (0x78DFFA -> [ebp+var_74] -> 影子比例)。GetSkillLevel 刚写完就读,
        //   中间没有任何插入点, 所以不存在串味问题; 用别的槽反而会让它读到旧值。
        // 非双刀(或没挂镜像分身) -> 只把技能 ID 换回原生的 4111002。
        cmp     dword ptr [g_nDBShadowSkillId], 4215FAh   ; 4331002 = 镜像分身
        jne     use_native
        push    0BF005Ch                 ; 原生槽: push offset dword_BF005C
        push    4215FAh                  ; ★ 4331002 -> 影子比例取自镜像分身自己
        jmp     kDBShadowSkillBack
use_native:
        push    0BF005Ch
        push    3EBA9Ah                  ; 4111002 (隐士影分身, 原生行为)
        jmp     kDBShadowSkillBack
    }
}

void AttachDualBladeShadowSkillId() {
    unsigned char* p = (unsigned char*)0x0078DFDC;
    // 0x78DFDC: push offset dword_BF005C  (68 5C 00 BF 00)
    // 0x78DFE1: push 3EBA9Ah              (68 9A BA 3E 00)
    if (p[0] != 0x68 || p[1] != 0x5C || p[2] != 0x00 || p[3] != 0xBF || p[4] != 0x00 ||
        p[5] != 0x68 || p[6] != 0x9A || p[7] != 0xBA || p[8] != 0x3E || p[9] != 0x00) {
        LOG_WARN("[DualBlade] shadow-skillid: unexpected bytes @0x78DFDC (%02X %02X %02X %02X %02X), skip",
                 p[0], p[1], p[2], p[3], p[4]);
        return;
    }
    CodeCave((uintptr_t)p, &DualBlade_ShadowSkillId_cave, 10);
    LOG_INFO("[DualBlade] shadow-skillid cave @0x78DFDC (PDamage shadow ratio <- mirror skill)");
}

// ============================================================
// 镜像分身(4331002) 影子半段开关 ---- 让 PDamage 真的去算"影子那一半"
// ------------------------------------------------------------
// v83 CalcDamage::PDamage(0x7901DD 起) 本来就有完整的影子半段:
//     if (arg_2C == 0) goto 本体_only;          // 0x7901E1   ★ 这个开关
//     if (skill == 4121003) goto 本体_only;     // 0x7901EE   排除技能
//     nHalf = nSeg / 2;                         // 0x7901FF sar edi,1
//     if (i < nHalf) goto 本体_only;            // 0x790203   前半 = 本体
//     ratio = GetLevelData(shadowSkill, lv).x;  // 0x79021A fuse(LevelData+0x148)
//     dmg[i] = dmg[i-nHalf] * ratio / 100;      // 0x79023C imul / idiv 100  ★ 影子那一半
// 其中 shadowSkill 就是 0x78DFDC 那个 GetSkillLevel(cd, 4111002/4331002) 取到的技能。
//
// 两个调用点的实测参数对齐(call 前倒数第 10 个 push = [ebp+0x2C]):
//   TryDoingShootAttack 0x954CBD : push 1                  <- 有影子, 打开开关
//   TryDoingMeleeAttack 0x951E22 : push esi (恒为 0)       <- 从没打开过 ★
// 所以 v83 的双刀近战永远只有本体那半段; 这里把它接上。
//
// ★ 语义天然就是"追加": 段数 x2 之后前半是本体(原伤害)、后半是影子(比例伤害),
//   不是把伤害平摊, 也不是额外插一段。
// ============================================================
// [2026-09-22 删除] 原 AttachDualBladeShadowFlag: 在 PDamage 调用点(0x951E22)把
//   `push esi` 换成 `push 1`, 想打开 arg_2C —— 实测那个槽不是 PDamage 读的
//   [ebp+0x34], 影子分支从未进入(加了取值点日志后一条都没打出来)。
//   开关改到 PDamage 内部判据处: AttachDualBladeShadowGate @0x7901DD。

// ============================================================
// 双刀二段跳(4321003) 的技能特效 ---- 接上对应技能的特效路径
// ------------------------------------------------------------
// v83 CUserLocal::DoActiveSkill_BoundJump(0x96BE38) 硬编码了三个能出特效的二段跳:
//     0096BF04  cmp eax, 0A9634Dh   ; 11101005 骑士团·破风使者 -> StringPool[0x13EC]
//     0096BF0B  cmp eax, 0D72A0Ch   ; 14101004 夜行者        -> StringPool[0xAA9]
//     0096BEF8  mov ebx, 3EBA9Eh    ; 4111006  隐士          -> StringPool[0xAA8]
//   路径选择在 0x96C056..0x96C073:
//     0096C052  and [ebp+var_14], 0       ; 先清空
//     0096C056  cmp [ebp+var_10], ebx     ; == 4111006 -> 0x96C0D4 (0xAA8)
//     0096C067  cmp [ebp+var_10], ebx     ; == 11101005 -> 0x96C0A4 (0x13EC)
//     0096C06C  cmp [ebp+var_10], D72A0Ch ; == 14101004 -> 0x96C079 (0xAA9)
//     0096C073  jnz loc_96C107            ; ★ 其余(含双刀 4321003) -> 空路径, 没特效
//   var_14 随后喂给 CAnimationDisplayer::Effect_General。
//
// 双刀的二段跳在 v95 的技能数据里没有 effect 节点(只有 icon/level), 它属于盗贼系,
// 二段跳的视觉与隐士同源, 所以这里让 4321003 复用隐士那条路径(0xAA8)。
// 只动"选路径"这一段, 不碰 [ebp+var_10] 本身(它还决定二段跳位移, 动不得)。
// ============================================================
static const DWORD kBoundJumpAA8   = 0x0096C0D4;   // StringPool[0xAA8] 分支
static const DWORD kBoundJumpAA9   = 0x0096C079;   // StringPool[0xAA9] 分支
static const DWORD kBoundJumpEmpty = 0x0096C107;   // 空路径 (原生 fall-through)

__declspec(naked) void DualBlade_BoundJumpPath_cave() {
    __asm {
        cmp     dword ptr [ebp-10h], 0D72A0Ch    // 重放原指令: 夜行者 14101004
        jz      bj_aa9
        // ★ 4321003(双刀) -> 0x96C0D4, 拿到 StringPool[0xAA8] = "BasicEff.img/Flying"
        //   (飞侠二段跳的翅膀)。这只是"给个有内容的路径", 真正的特效由
        //   AnimCreate_Hook 把 Flying 换成 DoubleJump ---- v83 的 StringPool 里
        //   没有 DoubleJump 这个索引(那是 95 新增的节点), 只能在这一层换。
        cmp     dword ptr [ebp-10h], 41EEEBh     // 4321003
        jz      bj_aa8
        jmp     kBoundJumpEmpty
    bj_aa9:
        jmp     kBoundJumpAA9
    bj_aa8:
        jmp     kBoundJumpAA8
    }
}

void AttachDualBladeBoundJumpPath() {
    unsigned char* p = (unsigned char*)0x0096C06C;
    // 0x96C06C: 81 7D F0 0C 2A D7 00   cmp dword ptr [ebp-10h], 0D72A0Ch
    // 0x96C073: 0F 85 8E 00 00 00      jnz loc_96C107
    const unsigned char kOrig[7] = { 0x81, 0x7D, 0xF0, 0x0C, 0x2A, 0xD7, 0x00 };
    if (memcmp(p, kOrig, sizeof(kOrig)) != 0 || p[7] != 0x0F || p[8] != 0x85) {
        LOG_WARN("[DualBlade] boundjump-path: unexpected bytes @0x96C06C (%02X %02X %02X %02X %02X), skip",
                 p[0], p[1], p[2], p[3], p[4]);
        return;
    }
    CodeCave((uintptr_t)p, &DualBlade_BoundJumpPath_cave, 13);
    LOG_INFO("[DualBlade] boundjump-path cave @0x96C06C (4321003 -> 0xAA8 path, then Flying->DoubleJump in AnimCreate)");
}

void AttachDualBladeShadowSegments() {
    unsigned char* p = (unsigned char*)0x00951C08;
    // 0x951C08: 83 7D EC 00        cmp dword ptr [ebp-14h], 0
    // 0x951C0C: 0F 8E xx xx xx xx  jle loc_951CA2
    if (p[0] != 0x83 || p[1] != 0x7D || p[2] != 0xEC || p[3] != 0x00 ||
        p[4] != 0x0F || p[5] != 0x8E) {
        LOG_WARN("[DualBlade] shadow-seg: unexpected bytes @0x951C08 (%02X %02X %02X %02X %02X %02X), skip",
                 p[0], p[1], p[2], p[3], p[4], p[5]);
        return;
    }
    CodeCave((uintptr_t)p, &DualBlade_ShadowSeg_cave, 10);
    LOG_INFO("[DualBlade] shadow-seg cave @0x951C08 (SHADOWPARTNER -> segment x2, 95-style factor)");
}

// ============================================================
// 镜像分身伤害上报 (客户端 -> 服务端, 自定义包 0x3713 sub=6)   [2026-09-22]
// ------------------------------------------------------------
// 目的: 让"镜像分身的伤害"在伤害统计里作为独立技能(4331002)统计, 而不是并进攻击技能。
//
// 为什么必须由客户端报, 服务端自己拆不出来:
//   服务端手里只有攻击包里的段值, 它能做的只有"取后半段"这种**猜测**, 而这个猜测在
//   双刀的段数规则下不成立:
//     * 例外技能(4331003/4321002/4341003..4341004)客户端**不翻段** -> 后半段其实是本体,
//       服务端照切 -> 本体行只剩一半 + 凭空多一行镜像分身
//     * 段数 min(2N,15) 撞到 15 时是奇数 -> 服务端 `%2==0` 护栏整段跳过 -> 一点都不拆
//   段值是谁算的, 就只有谁知道 —— 所以在这里直接算给它。
//
// 为什么要**先发上报包、再发攻击包**:
//   同一个 TCP 流按序处理, 攻击包到达 dealDamage 时服务端才拿得到这个数。
//   所以不能等攻击包发完再报 —— 必须在攻击包 send 之前把上报包塞进去。
//
// 取数点 = 攻击包逐段写出去的那个循环(v83 本 exe 实测反汇编):
//   0x952B0C  39 75 A8        cmp  [ebp-58h], esi      ; v292 = 段数(插件翻过倍的那个)
//   0x952B11  8D 47 18        lea  eax, [edi+18h]      ; 段值数组 = 怪物记录 + 24
//   0x952B14  89 45 10        mov  [ebp+10h], eax      ; a4 = 数组指针
//   0x952B1A  89 45 1C        mov  [ebp+1Ch], eax(v292); a1 = 剩余段数
//   0x952B1D  8B 45 10        mov  eax, [ebp+10h]  <┐  cave A 挂这里
//   0x952B20  FF 30           push dword ptr [eax] ┘
//   0x952B22  8D 8D 78FF FFFF lea  ecx, [ebp-88h]     ; COutPacket
//   0x952B28  E8 79 3A ABFF  call 0x4065A0           ; COutPacket::Encode4
//   0x952B2D  83 45 10 04     add  [ebp+10h], 4
//   0x952B31  FF 4D 1C        dec  [ebp+1Ch]
//   0x952B34  75 E7           jnz  0x952B1D
//   ...
//   0x952BCD  E8 0FC4BDFF     call 0x52EFE1      <──── cave B 挂这里(攻击包 send)
//
// 段序号 i = v292 - a1, 所以"属于影子那半段" <=> a1 <= g_dbMirrorShadowStart。
// 全部状态都在 ebp 上, 不需要猜任何寄存器。
// ============================================================
static const DWORD kDBMirrorSegBack  = 0x00952B22;   // 原指令 2 之后
static const DWORD kDBMirrorSendBack = 0x00952BD2;   // 原 call 之后

extern "C" void DualBlade_ResetMirrorShadowAcc(void) {
    g_dbMirrorShadowAccLo = 0;
    g_dbMirrorShadowAccHi = 0;
    g_dbMirrorBodyAccLo = 0;
    g_dbMirrorBodyAccHi = 0;
    g_dbMirrorSegTotal = 0;
    g_dbMirrorDoubled = 0;
    g_dbMirrorShadowStart = 0;
}

// 上报: 0x3713 sub=6 { u8 有效标志, u32 lo, u32 hi }
//   —— 小端序, 与服务端 readLong() 一致(COutPacket 没有 Encode8, 两个 Encode4 的
//      字节序列就是一个小端 u64)。
//   标志=1: 本次攻击追加过影子段, lo/hi = 镜像分身实际打出的伤害。
//   标志=0: 本次攻击没有影子(例外技能 / 没挂 buff)。**这种情况也要发** ——
//           服务端要能把"影子=0"和"客户端没上报"分开, 否则一退回猜测,
//           例外技能又会被它误切一半。
extern "C" void DualBlade_FlushMirrorShadowReport(void) {
    const int nDoubled = g_dbMirrorDoubled;
    const unsigned int lo = g_dbMirrorShadowAccLo;
    const unsigned int hi = g_dbMirrorShadowAccHi;
    const unsigned int bLo = g_dbMirrorBodyAccLo;
    const unsigned int bHi = g_dbMirrorBodyAccHi;
    const int nSeg = g_dbMirrorSegTotal;
    const int nHalf = g_dbMirrorShadowStart;

    // ★ 对账日志: 一次攻击里"本体/影子/总共"三个数全部打出来。
    //   影子 = 本体 x ratio/100, ratio <= 100(4331002 最高 80), 所以影子**不可能**比本体大。
    //   一旦看到 shadow > body, 就是比例那一步取错值了。
    static int s_nDmgLogged = 0;
    if (s_nDmgLogged < 60) {
        ++s_nDmgLogged;
        LOG_INFO("[DBMIRROR-DMG] seg=%d half=%d doubled=%d | body=%u shadow=%u total=%u | bHi=%u sHi=%u",
                 nSeg, nHalf, nDoubled ? 1 : 0, bLo, lo, (unsigned int)((unsigned long long)bLo + lo),
                 bHi, hi);
    }

    g_dbMirrorShadowAccLo = 0;
    g_dbMirrorShadowAccHi = 0;
    g_dbMirrorBodyAccLo = 0;
    g_dbMirrorBodyAccHi = 0;
    g_dbMirrorSegTotal = 0;
    g_dbMirrorDoubled = 0;
    g_dbMirrorShadowStart = 0;

    // 本端压根没影子、也没累加到东西 -> 不必浪费一个包(其它职业 / 其它攻击路径)。
    // 双刀挂着影子时(g_nDBShadowPartner != 0)每次攻击都要报, 哪怕份额是 0。
    if (g_nDBShadowPartner == 0 && nDoubled == 0 && lo == 0 && hi == 0) {
        return;
    }

    if (!CClientSocket::IsInstantiated()) {
        return;
    }

    COutPacket packet(0x3713);          // CUSTOM_PACKET
    packet.Encode1(6);                  // sub = MIRROR_SHADOW_REPORT
    packet.Encode1(static_cast<unsigned char>(nDoubled ? 1 : 0));
    packet.Encode4(lo);
    packet.Encode4(hi);
    CClientSocket::GetInstance()->SendPacket(packet);

    static int s_nLogged = 0;
    if (s_nLogged < 30) {
        ++s_nLogged;
        LOG_INFO("[DualBlade] mirror report: valid=%d shadow=%u hi=%u -> 0x3713 sub=6",
                 nDoubled ? 1 : 0, lo, hi);
    }
}

// cave A: 逐段写包时, 把影子那半段累加起来
__declspec(naked) void DualBlade_MirrorSegAcc_cave() {
    __asm {
        push    eax
        push    ecx
        push    edx

        // ★ 每一段都取出来: 先判断它是本体段还是影子段, 然后**分别累加**。
        //   这样 flush 时才能一眼看清"本体是多少 / 影子是多少 / 总共是多少",
        //   而不是只有一个影子的数(那个数看不出对错)。
        mov     edx, [ebp+10h]              // a4 = 段值指针
        mov     edx, [edx]                  // 本段最终值
        test    edx, edx
        jns     acc_pos
        add     edx, 7FFFFFFFh              // 暴击编码解码(与服务端 dptDecode 一致)
    acc_pos:

        cmp     dword ptr [g_dbMirrorDoubled], 0
        je      acc_body                    // 本次没翻段 -> 全是本体

        mov     ecx, dword ptr [g_dbMirrorShadowStart]
        cmp     [ebp+1Ch], ecx              // 剩余段数 <= 影子起点 ?
        jg      acc_body                    //   还在本体段

        add     dword ptr [g_dbMirrorShadowAccLo], edx
        adc     dword ptr [g_dbMirrorShadowAccHi], 0
        jmp     acc_skip

    acc_body:
        add     dword ptr [g_dbMirrorBodyAccLo], edx
        adc     dword ptr [g_dbMirrorBodyAccHi], 0

    acc_skip:
        pop     edx
        pop     ecx
        pop     eax
        mov     eax, [ebp+10h]              // 原指令 1
        push    dword ptr [eax]             // 原指令 2
        jmp     kDBMirrorSegBack
    }
}

// cave B: 攻击包 send 之前, 先把上报包发出去
__declspec(naked) void DualBlade_MirrorReport_cave() {
    __asm {
        pushad
        call    DualBlade_FlushMirrorShadowReport   // __cdecl 无参
        popad
        mov     eax, 052EFE1h                       // 原 call 0x52EFE1 (绝对化, 不能用相对)
        call    eax
        jmp     kDBMirrorSendBack
    }
}

// ============================================================
// [2026-09-22] 影子分支开关 ---- 在 PDamage 内部直接开, 不再靠参数槽对齐
// ------------------------------------------------------------
// 原来是在 TryDoingMeleeAttack 的 PDamage 调用点把 `push esi` 换成 `push 1`
// (AttachDualBladeShadowFlag @0x951E22)。日志证明那一下**没落到 PDamage 读的
// arg_2C**([ebp+0x34]): [DBMIRROR-RATIO] 一条都没打出来, 也就是影子分支从未进入,
// 后半段就是又独立 roll 了一遍本体伤害 -> 影子≈本体(实测 98.5%), 随机还会超过本体。
//
// 这里改成直接在判据处接管, 不再猜参数位置:
//     007901DD  83 7D 34 00        cmp  [ebp+arg_2C], 0      ; arg_2C = [ebp+0x34]
//     007901E1  0F 84 A8 00 00 00  jz   loc_79028F           ; ★ 跳过整个影子分支
//     007901E7  81 7D ?? 3EE1ABh   cmp  [ebp+var_28], 3EE1ABh
// 两处目标: 0x7901E7 = 继续走影子分支, 0x79028F = 原生跳过。
//
// ★ 判据必须是"本次攻击真的翻了段"(g_dbMirrorDoubled), 不能只看 buff:
//   例外技能(4331003/4321002/4341003..4341004) factor=1, 段数没翻倍 ——
//   这时后一半**全是本体段**, 再让 PDamage 按比例覆盖就把本体打没了。
// ============================================================
static const DWORD kDBShadowGateGo   = 0x007901E7;   // 继续原生 -> 走影子分支
static const DWORD kDBShadowGateSkip = 0x0079028F;   // 原生跳过

__declspec(naked) void DualBlade_ShadowGate_cave() {
    __asm {
        cmp     dword ptr [g_dbMirrorDoubled], 0
        je      short gate_skip
        jmp     kDBShadowGateGo
    gate_skip:
        jmp     kDBShadowGateSkip
    }
}

static void AttachDualBladeShadowGate() {
    const unsigned char kWant[10] = {
        0x83, 0x7D, 0x34, 0x00,                 // cmp dword ptr [ebp+34h], 0
        0x0F, 0x84, 0xA8, 0x00, 0x00, 0x00      // jz  loc_79028F
    };
    unsigned char* p = (unsigned char*)0x007901DD;
    if (memcmp(p, kWant, sizeof(kWant)) != 0) {
        LOG_WARN("[DualBlade] shadow-gate: unexpected bytes @0x7901DD (%02X %02X %02X %02X %02X), skip",
                 p[0], p[1], p[2], p[3], p[4]);
        return;
    }
    CodeCave((uintptr_t)p, &DualBlade_ShadowGate_cave, 10);
    LOG_INFO("[DualBlade] shadow-gate cave @0x7901DD (PDamage 影子分支: 只有翻段时才开)");
}

// ============================================================
// [2026-09-22 删除] 影子比例取值点的诊断钩子(0x79022D / 0x790265)。
//   它完成了使命: 实测 ratio = 70, 取自 levelData +0x13C(arg_30 == 0 那条分支),
//   影子 = 本体 x 70 / 100, 与 [DBMIRROR-DMG] 的 shadow/body 完全对得上。
//   取值点备忘(以后要看再照这个挂):
//     00790215  call  SKILLENTRY::GetLevelData(影子技能, 等级)
//     00790226  call  ZtlSecureFuse<J>          ; eax = ratio
//     0079022D  mov   edx, eax                  ; +0x148 那条路
//     00790265  mov   edx, eax                  ; +0x13C 那条路
//   两处原始 5 字节都是: 8B D0 8B 45 40
// ============================================================

void AttachDualBladeMirrorReport() {
    // ---- cave A: 段值累加 ----
    unsigned char* pA = (unsigned char*)0x00952B1D;
    // 0x952B1D: 8B 45 10   mov  eax, [ebp+10h]
    // 0x952B20: FF 30      push dword ptr [eax]
    if (pA[0] != 0x8B || pA[1] != 0x45 || pA[2] != 0x10 ||
        pA[3] != 0xFF || pA[4] != 0x30) {
        LOG_WARN("[DualBlade] mirror-report: unexpected bytes @0x952B1D (%02X %02X %02X %02X %02X), skip",
                 pA[0], pA[1], pA[2], pA[3], pA[4]);
        return;
    }
    CodeCave((uintptr_t)pA, &DualBlade_MirrorSegAcc_cave, 5);
    LOG_INFO("[DualBlade] mirror-report cave A @0x952B1D (shadow half accumulated)");

    // ---- cave B: 发包前上报 ----
    unsigned char* pB = (unsigned char*)0x00952BCD;
    // 0x952BCD: E8 0F C4 BD FF   call 0x52EFE1
    if (pB[0] != 0xE8 ||
        pB[1] != 0x0F || pB[2] != 0xC4 || pB[3] != 0xBD || pB[4] != 0xFF) {
        LOG_WARN("[DualBlade] mirror-report: unexpected bytes @0x952BCD (%02X %02X %02X %02X %02X), skip",
                 pB[0], pB[1], pB[2], pB[3], pB[4]);
        return;
    }
    CodeCave((uintptr_t)pB, &DualBlade_MirrorReport_cave, 5);
    LOG_INFO("[DualBlade] mirror-report cave B @0x952BCD (report 0x3713 sub=6 before attack packet)");
}

void AttachDualBladeTwoHitDamage() {
    unsigned char* p = (unsigned char*)0x00951C00;
    if (p[0] != 0x89 || p[1] != 0x45 || p[2] != 0xA8 || p[3] != 0xEB || p[4] != 0x03) {
        LOG_WARN("[DualBlade] two-hit: unexpected bytes @0x951C00 (%02X %02X %02X %02X %02X), skip",
                 p[0], p[1], p[2], p[3], p[4]);
        return;
    }
    CodeCave((uintptr_t)p, &DualBlade_TwoHit_cave, 5);
    LOG_INFO("[DualBlade] two-hit cave @0x951C00 (normal attack v292 1->2)");
}

// ============================================================
// PATCH S: 残影表扩表（162 -> 180）+ 全量清零  [2026-09-19]
//
// ★ 真修复，不是兜底。
// 根因（CActionMan::GetWeaponAfterImage @0x40AC78，IDA 反编译实证）：
//   sub_416864(162) / sub_416942(162)：按参数分配。sub_416864 内部是
//     ZAllocEx<ZAllocAnonSelector>::Alloc(4*a2 + 4) ---- 每项 4 字节的指针数组，
//     count 存在 data-4，每项由 sub_41EA97 初始化。
//   memset(*(v76 + 16), 0, 2592)：只清 2592 字节 = 54 项x48，其余项仍是未初始化堆内存。
//   while (v74 < 7776)：162x48 的填充循环。
//   => 动作表扩表后新增的【动作码 162..179】索引这张残影表时越界，把表后面的堆数据
//      当成指针解引用 ---- CreateAfterimageLayer 的 mov edi,[eax-4] 崩
//      （crash 0x414350，ecx=0xA6=166）。
//
// 修法: 像动作表那样给残影表"扩表" ---- 三处硬编码改成 180 / 8640：
//   0x40ACDA  mov esi, 0A2h             (BE A2 00 00 00) -> 0B4h   容量 162 -> 180
//             （esi 同时传给 sub_416864 与 sub_416942，改一处两个表都扩）
//   0x40ACFE  push 0A20h (2592)         (68 20 0A 00 00) -> 21C0h  清零覆盖全部 180 项
//   0x40B2A2  cmp [ebp+var_30], 1E60h (7776)             -> 21C0h  填充循环覆盖全部
// ============================================================
static bool PatchCodeBytes(void* pAddr, const unsigned char* pNew, size_t nLen) {
    if (!pAddr || !pNew || nLen == 0) {
        return false;
    }
    DWORD flOld = 0;
    if (!VirtualProtect(pAddr, nLen, PAGE_EXECUTE_READWRITE, &flOld)) {
        return false;
    }
    std::memcpy(pAddr, pNew, nLen);
    DWORD flDummy = 0;
    VirtualProtect(pAddr, nLen, flOld, &flDummy);
    return true;
}

// ============================================================
//  PATCH S2：CreateAfterimageLayer 对"注入动作码(>=162)"跳过残影创建
//
//  崩点实证（crash_veh 2026-09-19 19:17，IDA 核实）：
//    CActionMan::CreateAfterimageLayer @0x4141E8（size 0x1DE）
//      v13 = *(*(afterimage + 12) + 4 * nActionCode);   // 按动作码索引，4 字节/项
//      v14 = *(v13 - 4);                                // ← AV @0x414350, ecx=0xA6(=166)
//  该表容量由 GetWeaponAfterImage 内 sub_416864(esi) 决定（原生 162）。
//  上面的扩表 patch 只对"patch 之后新建"的表生效；一旦用到的是旧表(162)，
//  注入的 162..179 仍会越界取到垃圾指针 -> AV。
//
//  v83 本就没有双刀的 Afterimage.wz：双刀残影在 v83 里本来就不存在。
//  所以对注入动作码直接不创建残影层 ---- 既不越界，也符合 v83 原生表现。
// ============================================================
typedef void(__thiscall* fnCreateAfterimageLayer)(void* pThis, void* argBstr, int nActionCode, void* pLayer);
static fnCreateAfterimageLayer g_origCreateAfterimageLayer = nullptr;

// ★★ 2026-09-20 撤销"换成 O 系列兄弟码"的做法（画蛇添足）：
//   残影是【武器驱动】的：Afterimage/<武器残影名>/<攻击类型槽>/<动作名>。
//   引擎侧残影表的容量/清零/填充已在 AttachDualBladeAfterimageLayerGuard 的
//   1)~3) 扩到 273 ---- 自定义码 179/180/181 的残影项由【引擎自己按动作名】建，
//   攻击类型槽 10 里就是 swingD1/swingD2/stabD1 的官方数据 -> 原样传码即可，
//   不做任何系列替换。
//   之前"残影偶尔不生效 + 渲染崩溃 + 退出崩溃"的真正根因是【副手残影名 bstr 的
//   所有权】（每次调用重赋值静态 bstr，引擎持有的 Data_t 被提前释放）----
//   已另行修复：new 常驻 + 交给引擎前 AddRef，与动作码无关。
// ---- 残影诊断辅助（SEH 与 C++ EH 不能同函数混用 C2712/C2713，故拆开）----
static const wchar_t* SafeReadBstrW(void* pData) {
    const wchar_t* p = nullptr;
    __try {
        p = pData ? *reinterpret_cast<const wchar_t**>(pData) : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        p = nullptr;
    }
    return p;
}

static bool WzNodeExists(const wchar_t* pPath) {
    bool bOk = false;
    try {
        IWzPropertyPtr pInfo = get_rm()->GetObjectA(pPath).GetUnknown();
        bOk = (pInfo != nullptr);
    } catch (...) {
        bOk = false;
    }
    return bOk;
}

static void __fastcall CreateAfterimageLayer_CodeGuard(void* pThis, void* /*edx*/,
                                                      void* argBstr, int nActionCode, void* pLayer) {
    // ★★ 2026-09-20 诊断：武器驱动链路的最后一环 ----
    //   Afterimage/<武器残影名>/<攻击类型槽>/<动作名> 在【引擎自己的 WZ 管理器】里
    //   是否解析得到（工具读文件可能和游戏运行时读到的不一致，以引擎为准）。
    //   对双刀三式各做一次：报告 1..16 哪些槽下有该动作名。
    static int s_nDiag = 0;
    if (s_nDiag < 6) {
        static int s_nD1 = -2;
        static int s_nD2 = -2;
        static int s_nStab = -2;
        if (s_nD1 == -2) {
            s_nD1   = ActionTableExpand_FindNewActionCode(L"swingD1");
            s_nD2   = ActionTableExpand_FindNewActionCode(L"swingD2");
            s_nStab = ActionTableExpand_FindNewActionCode(L"stabD1");
        }
        const wchar_t* pAct = nullptr;
        if (nActionCode == s_nD1) {
            pAct = L"swingD1";
        } else if (nActionCode == s_nD2) {
            pAct = L"swingD2";
        } else if (nActionCode == s_nStab) {
            pAct = L"stabD1";
        }
        if (pAct) {
            ++s_nDiag;
            const wchar_t* pUol = SafeReadBstrW(argBstr);
            int nUolLen = 0;
            if (pUol) {
                while (nUolLen < 32 && pUol[nUolLen]) {
                    ++nUolLen;
                }
            }
            int nSlot = 0;
            {
                void* pUser = *reinterpret_cast<void**>(0x00BEBF98);
                if (pUser) {
                    nSlot = *reinterpret_cast<int*>(static_cast<char*>(pUser) + 0x4F8);
                }
            }
            wchar_t szFound[128] = L"";
            for (int s = 1; s <= 16; ++s) {
                wchar_t szPath[192];
                _snwprintf_s(szPath, _countof(szPath), _TRUNCATE,
                             L"Character/Afterimage/%ls.img/%d/%ls",
                             (pUol && nUolLen) ? pUol : L"?", s, pAct);
                if (WzNodeExists(szPath)) {
                    wchar_t szOne[16];
                    _snwprintf_s(szOne, _countof(szOne), _TRUNCATE, L"%d,", s);
                    wcsncat_s(szFound, _countof(szFound), szOne, _TRUNCATE);
                }
            }
            LOG_INFO("[DualBlade] AI-diag code=%d uol=%ls act=%ls slot=%d found=[%ls]",
                     nActionCode, (pUol && nUolLen) ? pUol : L"?", pAct, nSlot, szFound);
        }
    }
    if (nActionCode >= 162) {
        const int nCap = g_nLastAfterimageArrCount;
        if (nCap > nActionCode) {
            // 表容量足够（扩表 180 生效）-> 索引合法，照常创建残影，不砍功能
            static int s_nPass = 0;
            if (s_nPass < 4) {
                ++s_nPass;
                LOG_INFO("[DualBlade] CreateAfterimageLayer: code=%d within capacity=%d -> native",
                         nActionCode, nCap);
            }
            if (g_origCreateAfterimageLayer) {
                g_origCreateAfterimageLayer(pThis, argBstr, nActionCode, pLayer);
            }
            return;
        }
        // 容量不足（旧表 162）-> 索引会越界，只能跳过，否则 AV@0x414350
        static int s_nSkip = 0;
        if (s_nSkip < 8) {
            ++s_nSkip;
            LOG_WARN("[DualBlade] CreateAfterimageLayer: code=%d beyond afterimage capacity=%d "
                     "-> skip (would be AV@0x414350)", nActionCode, nCap);
        }
        return;
    }
    if (g_origCreateAfterimageLayer) {
        g_origCreateAfterimageLayer(pThis, argBstr, nActionCode, pLayer);
    }
}

void AttachDualBladeAfterimageLayerGuard() {
    // 0) 每项构造函数（cdecl，sub_41EA97@0x41EA97）：重建"按动作码索引"的数组时
    //    用它逐个初始化新增项。ZAlloc 依赖 AttachDualBladeButton() 已解析好的
    //    g_pZAllocFn / g_nZAllocPool（本文件调用序里 Button 更早，已保证）。
    g_fnAfterimageItemCtor = (fnAfterimageItemCtor)0x0041EA97;
    // ★★ 上限统一对齐 95 的 273（不再只扩到 180）
    //   95 的 ACTIONINFO 数组容量 = 273，残影表按动作码索引，容量必须同步 >=273，
    //   否则动作码 180..272 索引残影表仍会越界。
    //     容量   162 -> 273   (0x111)
    //     清零   2592 -> 13104 (273 x 48 = 0x3330)
    //     填充   7776 -> 13104
    // 1) 表容量 162 -> 273
    {
        unsigned char* p = (unsigned char*)0x0040ACDA;
        if (p[0] == 0xBE && p[1] == 0xA2 && p[2] == 0x00 && p[3] == 0x00 && p[4] == 0x00) {
            static const unsigned char nb[5] = { 0xBE, 0x11, 0x01, 0x00, 0x00 };
            if (PatchCodeBytes(p, nb, 5)) {
                LOG_INFO("[DualBlade] afterimage table expand: capacity 162 -> 273 @0x40ACDA");
            }
        } else {
            LOG_WARN("[DualBlade] afterimage capacity: unexpected bytes @0x40ACDA (%02X %02X %02X %02X %02X)",
                     p[0], p[1], p[2], p[3], p[4]);
        }
    }
    // 2) 清零大小 2592 -> 13104（273 x 48）
    {
        unsigned char* p = (unsigned char*)0x0040ACFE;
        if (p[0] == 0x68 && p[1] == 0x20 && p[2] == 0x0A && p[3] == 0x00 && p[4] == 0x00) {
            static const unsigned char nb[5] = { 0x68, 0x30, 0x33, 0x00, 0x00 };
            if (PatchCodeBytes(p, nb, 5)) {
                LOG_INFO("[DualBlade] afterimage table expand: memset 2592 -> 13104 @0x40ACFE");
            }
        } else {
            LOG_WARN("[DualBlade] afterimage memset: unexpected bytes @0x40ACFE (%02X %02X %02X %02X %02X)",
                     p[0], p[1], p[2], p[3], p[4]);
        }
    }
    // 3) 填充循环上限 7776 -> 13104（imm32 位于指令第 4..7 字节）
    {
        unsigned char* p = (unsigned char*)0x0040B2A2;
        if (p[0] == 0x81 && p[1] == 0x7D && p[3] == 0x60 && p[4] == 0x1E && p[5] == 0x00 && p[6] == 0x00) {
            static const unsigned char nb[4] = { 0x30, 0x33, 0x00, 0x00 };
            if (PatchCodeBytes(p + 3, nb, 4)) {
                LOG_INFO("[DualBlade] afterimage table expand: fill loop 7776 -> 13104 @0x40B2A2");
            }
        } else {
            LOG_WARN("[DualBlade] afterimage loop: unexpected bytes @0x40B2A2 (%02X %02X %02X %02X %02X %02X %02X)",
                     p[0], p[1], p[2], p[3], p[4], p[5], p[6]);
        }
    }
    // 4) CreateAfterimageLayer: 注入动作码(>=162) 跳过残影创建（止 AV@0x414350）
    if (!g_origCreateAfterimageLayer) {
        void* pCAL = (void*)0x004141E8;
        bool bOk = false;
        __try {
            if (!IsBadReadPtr(pCAL, 8)) {
                g_origCreateAfterimageLayer = (fnCreateAfterimageLayer)pCAL;
                AttachHook((void**)&g_origCreateAfterimageLayer,
                           CastHook(&CreateAfterimageLayer_CodeGuard));
                LOG_INFO("[DualBlade] CreateAfterimageLayer guard @0x004141E8");
                bOk = true;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            bOk = false;
        }
        if (!bOk) {
            LOG_WARN("[DualBlade] CreateAfterimageLayer guard NOT installed @0x004141E8");
        }
    }
}


// ============================================================
// PATCH SP: 镜像分身(4331002) 影子层分流 ---- 双刀直接摘出隐士影子层
//
// 崩溃链(crash_veh.txt 2026-09-21 12:50 + v83 IDA 实证):
//   MapleStory.exe+0x52EFCB  CUser::PrepareActionLayer
//     -> PrepareShadowPartnerActionLayer @0x92EFE9
//        -> 0x92F468 call IWzGr2DLayer::Animate(...)   返回点 0x92F46D = 崩溃栈 #03
//           -> GR2D_DX8.DLL+0xAC1A -> MapleStory.exe+0x26C10 -> GR2D_DX8.DLL+0x7998
//              mov eax,[esi]  AV, esi=0x54698965 (野指针)
//
// 起因(v83 IDA 逐条确认):
//   0x92F307  lea esi,[ebx+88h]          ; CAvatar
//   0x92F31F  lea eax,[edi+edi*4]        ; eax = 5 * 当前动作码
//   0x92F323  imul ecx,5DCh              ; idx(0/1) * 0x5DC
//   0x92F328  mov ecx,[ecx+esi+0AC8h]    ; 影子帧表基址 = CAvatar+0xAC8 + idx*0x5DC
//   0x92F32F  cmp [ecx+eax*4+8],0        ; 表项 +8 = 帧链表
//   0x92F33D  call [eax+40h]             ; GetJobCode()
//   0x92F346  idiv 3E8h                  ; job/1000 (仅区分骑士团)
//   0x92F350  dec/neg/sbb; and 0FF676982h; add 0D75118h   ; 非骑士团恒为 4111002(隐士)
//   0x92F360  call CActionMan::LoadShadowPartnerAction
//   0x92F383  __CxxThrowException(CTerminateException)    ; 加载失败抛异常
//   双刀技能用扩展动作码(日志: skill 4301001 -> action code 162), 表项越界
//   => 读到非 0 野帧链表 => Animate 收到野 canvas 指针 => AV。
//   同时 [DBTDM] DB-skill melee cast threw 0xC0000005 - swallowed(ret 0),
//   技能释放被打断 => 只有一段伤害。
//
// v95 对照(IDA: GMS_v95.0_U_DEVM.i64):
//   CUser::PrepareShadowPartnerActionLayer @0x8E1730 首行即
//     cmp eax,2Bh / jz  -> GetJobCode()/10 == 43(双刀 430-434) 直接跳过整个函数;
//   双刀改由 CUser::PrepareMirrorActionLayer @0x8DF7E0 渲染:
//     循环 5 次 GetMirrorSrcLayer(i) 取玩家自身 5 个外观层
//     (UnderCharacter/OverCharacter/UnderFace/Face/OverFace),
//     CreateLayer(nZ=-2) + Putcolor(0xD0808080) + Putoverlay + RelMove(±50,50),
//   完全不加载 Skill.wz 的影子帧 ---- 所以 4331002 没有 special 节点也不影响。
//   v83 没有这套机制, 双刀必须从这里摘出去, 否则必然越界 AV。
//
// 本补丁: 进入 hook 后先取 GetJobCode(), job/10 == 43 直接 return 0
//         (不建影子层、不进原生代码、不抛异常); 其余职业原样调用。
//         段数翻倍由 SHADOWPARTNER 状态(SecondaryStat+0x42C)在攻击与伤害侧决定,
//         与影子层渲染无关 ---- 这里只负责不再打断技能释放。
// 注意: 与已删除的 PATCH SM(4341006 召唤物)、已停用的 PATCH SPX(资源ID改 4331002)无关。
// ============================================================

// ============================================================
// PATCH MI: 镜像分身(4331002) 外观 ---- 复刻 v95 CUser::PrepareMirrorActionLayer(0x8DF7E0)
//
// v95 做法(逐条对照):
//     if (fuse(nShadowPartner) == 0 || fuse(rShadowPartner) != 4331002 || ...) 释放 5 个镜像层
//     else for (i = 0; i < 5; ++i) {
//             pSrc = GetMirrorSrcLayer(i)        // 玩家自身的一个外观层
//             CreateLayer(nZ = -2) -> mirror[i]
//             Putoverlay(m_pLayerUnderFace)      // 层内容跟随玩家层
//             Putcolor(0xD0808080)               // 半透明灰 = "自己的样子"
//             Putorigin(源层 origin)             // 对齐
//             RelMove(±50, 50, time+200)         // 错开位置
//             Putflip(源层 flip)
//          }
//   全程不加载任何 Skill.wz 帧 ---- 所以 4331002 没有 special 节点也照样有分身。
//
// v83 落地(IDB 实证):
//    g_gr(IWzGr2D*)        = dword_BF14EC
//    IWzGr2D::CreateLayer  = 0x00426C7E  (thiscall: ecx=g_gr, 栈参 &ret,left,top,w,h,z,&vCanvas,&dwFilter)
//    CAvatar               = CUser + 0x88
//    SecondaryStat         = CUser::GetSecondaryStat() = vtable[2] (= 0x92F00B call [eax+8])
//    nShadowPartner        = SecondaryStat+0x42C (at) / +0x434 (CS)
//    玩家外观层(CAvatar)   = 0x10CC / 0x10C0 / 0x10C4 / 0x10C8(UnderFace) / 0x10D4 / 0x10D0 / 0x10D8
//                            (CAvatar::Init 的 CreateLayer nZ 依次: -2 / 1 / 2 / 0 / -1 / 0 / 0)
//    COM vtable 索引(v83 与 v95 一致, 由 v83 自身 0x92F091[+0xE0]=put_color /
//                    0x92F2F1[+0xD8]=put_flip 交叉验证):
//        get_currentTime +0x58 / get_origin +0x60 / put_origin +0x64 / rel_move +0x90
//        get_flip +0xD4 / put_flip +0xD8 / put_color +0xE0 / put_overlay +0xFC
//
// 只对本地玩家生效; 远程玩家不碰(保持原生行为)。
// ============================================================

// ★★★ [2026-09-21 实测结论] Gr2D 全局用回 0xBF14EC。
//
//   日志实证 (19:34:42):
//       708  gr probe: new(0x00BDF430)=0x5010B840  legacy(0x00BF14EC)=0x03E95EAC
//       709  pass: ... gr=0x5010B840 -> building 1 layers
//       710  [WARN] [DualBlade] mirror layer #0 create AV swallowed     <- 访问违例
//       716  [WARN] [DualBlade] mirror layer #0 create AV swallowed     <- 每帧都崩
//
//   0xBDF430 指向的 0x5010B840 **不是 IWzGr2D**(建层立刻 AV, 每帧一次);
//   而 0xBF14EC 指向的 0x03E95EAC 建出的层对象完全健康 —— 尺寸/z/origin/overlay/color
//   五个接口全部 hr=0, 对象 vtable 落在 Gr2D_DX8.dll 里(0x5042E3F0)。
//   所以 src/wvs/weather_shared.h:68 那句 "verified" 在这里是误导, 以实测为准。
//
//   顺带纠正一个更根本的东西: **全项目六个模块 (weather/hairsway/hudbuttons/uiDamageRank/
//   cashshopwnd/weathersway) 用的都是 `get_gr()->CreateLayer(...)` —— vtable 调用**,
//   而 IWZGR2D_CREATELAYER = 0x00426C7E 只出现在注释里, 没人直接调过那个地址。
//   我们却一直 `reinterpret_cast<fn...>(0x426C7E)(pGr, ...)` 直接调它。
//   本轮改成走 vtable (见 DbCreateLayer), 并把槽位值打出来跟 0x426C7E 对照。
#define V83_G_GR_ADDR           0x00BF14ECu     // 实测能建层的那一个
#define V83_G_GR_ADDR_ALT       0x00BDF430u     // weather_shared.h 那个(实测不可用), 留作对照
#define V83_CREATE_LAYER_ADDR   0x00426C7Eu     // 仅用于日志对照, 不再直接调用
#define V83_LOCAL_USER_ADDR     0x00BEBF98u
#define V83_CUSER_CAVATAR_OFF   0x88
#define V83_CAVATAR_UNDERFACE   0x10C8      // CAvatar::GetLayerUnderFace (wvs/avatar.h + 0x00451E7E)
#define V83_CAVATAR_BODYORIGIN  0x10B8      // CAvatar::m_pBodyOrigin  (wvs/avatar.h)
// ★ CUser 里那条"影子层"指针 = CUser + 0x1154 = CAvatar + 0x10CC(与 UnderFace 0x10C8 相邻)。
//   客户端自己按 CActionMan::LoadShadowPartnerAction 的动作节点建它, **是活的**(跟本体同步动作)。
//   我们只改它的颜色, 不复刻。
#define V83_CUSER_SHADOWLAYER   0x1154
#define V83_SS_N_SHADOWPARTNER  0x42C
#define V83_SS_N_SHADOWPARTNER_CS 0x434

// ★★★ 客户端工厂 CreateAnimLayer ---- 唯一能把层真正画进世界的路径。
//
//   三处独立注释都写明了同一件事 (cashshopwnd.cpp:362 / hairsway.cpp:49 /
//   weathersplash.cpp:49, 都是项目里跑得通的功能):
//
//     "The client factory is important here: it inserts the result into the same
//      world/camera compositor used by avatar-attached effects.  CreateLayer alone
//      only allocates a sibling object and is not enough to make an avatar child draw."
//
//   我们的实测完全对上: CreateLayer 建出来的层, 尺寸/z/origin/overlay/color 全部 hr=0,
//   get_count()=1, 可把调色改成**不透明品红**之后屏幕上依然一片空白 ---- 因为它没进绘制树。
//   所以必须换成这个工厂。
//
//   ABI (cashshopwnd.cpp:381):
//     void** __cdecl CreateAnimLayer(void** ppRet, IWzProperty* pNode, int bFlip,
//                                    IWzVector2D* pOrigin, int x, int y,
//                                    IWzGr2DLayer* pOverlay, int nZ, int nAlpha, int n);
//   被调者会 RELEASE pNode / pOrigin / pOverlay (0x43EEB5/EEC6/EED7), 所以每个都要先 AddRef;
//   输出槽接收一个 owned 引用且**不会释放原值**, 每次调用前必须清零。
#define V83_CREATE_ANIM_LAYER_ADDR 0x0043EA3Eu
typedef void** (__cdecl *fnCreateAnimLayer)(void**, void*, int, void*, int, int, void*, int, int, int);

// 16 字节 VARIANT(自带定义, 不依赖 oleauto.h)
struct DbVar16 {
    unsigned short vt;
    unsigned short r1;
    unsigned short r2;
    unsigned short r3;
    union {
        long          lVal;
        unsigned long ulVal;
        void*         p;
        double        dbl;    // 撑满 8 字节(保证 sizeof == 16)
    };
};
static_assert(sizeof(DbVar16) == 16, "DbVar16 must be 16 bytes");

enum {
    DB_VT_I4      = 3,
    DB_VT_ERROR   = 10,     // VT_ERROR: ATL 的 "参数缺失" 占位
    DB_VT_UNKNOWN = 13,
};
// ATL Missing() 的值: VT_ERROR + DISP_E_PARAMNOTFOUND
#define DB_VAR_MISSING_SCODE  ((int)0x80020004)

static void DbVarInit(DbVar16* v) { v->vt = 0; v->r1 = v->r2 = v->r3 = 0; v->ulVal = 0; v->dbl = 0.0; }

// ★ 用客户端工厂 CreateAnimLayer 建一个"锚在人物身上"的层。
//
//   抽成独立函数有两个原因:
//     1) 它持有 IWzPropertyPtr (_com_ptr_t, 非 POD) ---- 含 __try 的函数不允许存在
//        需要对象展开的对象 (C2712), 所以建层这段不能写在调用者的 __try 里;
//     2) AddRef 的所有权约定集中在一处, 不容易漏。
//
//   约定 (cashshopwnd.cpp:375): 被调者 RELEASE pNode / pOrigin / pOverlay,
//   所以三者各带一份引用进去; 输出槽接收一个 owned 引用。
static void* DbMakeAvatarAnimLayer(char* pAvatar, int nZ, int nFlip) {
    IWzPropertyPtr node;
    PcCreateObject<IWzPropertyPtr>(L"Property", node, nullptr);
    if (!node) {
        return nullptr;
    }

    void* pRawNode   = node.GetInterfacePtr();
    void* pBodyOrig  = *reinterpret_cast<void**>(pAvatar + V83_CAVATAR_BODYORIGIN);
    void* pUnderFace = *reinterpret_cast<void**>(pAvatar + V83_CAVATAR_UNDERFACE);

    // 被调者会 RELEASE 这三个 (0x43EEB5/EEC6/EED7), 每个都要自带一份引用
    reinterpret_cast<IUnknown*>(pRawNode)->AddRef();
    if (pBodyOrig) {
        reinterpret_cast<IUnknown*>(pBodyOrig)->AddRef();
    }
    if (pUnderFace) {
        reinterpret_cast<IUnknown*>(pUnderFace)->AddRef();
    }

    void* pLayer = nullptr;
    reinterpret_cast<fnCreateAnimLayer>(V83_CREATE_ANIM_LAYER_ADDR)(
            &pLayer, pRawNode, nFlip, pBodyOrig, 0, 0, pUnderFace, nZ, 255, 0);
    return pLayer;
}

// CAvatar 的渲染层指针表(相对于 CAvatar = CUser+0x88)。
// ★ 0x10CC 被移除了: CUser+0x88+0x10CC == CUser+0x1154, 那就是**影子层本身**
//   (PrepareShadowPartnerActionLayer 操作的那个)。把它当源层复刻, 等于把黑剪影
//   也一并复制过去 ---- 日志里 mirror #0 src 恒等于影子层地址, 就是这个问题。
// ★★★ [2026-09-21 按 95 定死] 源层只有一个, 不再"6 个源层各复刻一份"。
//
// ★★★★★ [2026-09-21 定死] 镜像层要插 **5 个部件层**的画布, 不是一个。
//
//   我前几轮只用了 0x10C8 一层, 结果玩家看到的是"没有眼睛、没有头发"的半个身体。
//   95 的做法是把 5 个源层的画布**全部插进同一个镜像层**:
//
//      008FF16D  call CUser::GetMirrorSrcLayer(i)     ; ★ i = 0..4, 循环 5 次
//      008FF227  call IWzGr2DLayer::Getcanvas({VT_I4, 0})
//                call IWzGr2DLayer::InsertCanvas(canvas, Missing×5)
//
//   GetMirrorSrcLayer 的 5 个 case (v95 0x8DF410 的跳转表):
//      case 0 -> [CUser+0x196C]   case 1 -> [CUser+0x1968]   case 2 -> [CUser+0x1960]
//      case 3 -> [CUser+0x1958]   case 4 -> [CUser+0x195C]
//
//   ★ 对齐依据: v95 的这组偏移里 0x1964 是**原生黑剪影层**
//     (PrepareShadowPartnerActionLayer: `lea edi,[ebp+1964h]` -> Putcolor),
//     而 v83 的黑剪影层我们已经确认是 CUser+0x1154 = CAvatar+0x10CC ----
//     所以整组按位对齐如下:
//
//        v95 0x1958  0x195C  0x1960  0x1964(黑剪影)  0x1968  0x196C
//        v83 0x10C0  0x10C4  0x10C8  0x10CC(黑剪影)  0x10D0  0x10D4
//
//     其中 0x1960/0x10C8 正是 put_overlay 的来源(cashshopwnd.cpp:369 写着
//     "Nesting the effect into the AVATAR'S overlay layer (CAvatar+0x10C8)").
//
//   所以镜像要插的 5 个源层 = 0x10C0, 0x10C4, 0x10C8, 0x10D0, 0x10D4
//   (跳过 0x10CC ---- 那是被我们隐藏掉的黑剪影层本身)。
// ★★★★★★★★★★★★ [2026-09-21 定案] v95 `CUser::PrepareMirrorActionLayer` 的**逐字复刻**。
//
//   **它不是"拼装"。** 建层循环 (008DF914..008DFB9B) 每一步是:
//
//     008DF91C  pSrcLayer = GetMirrorSrcLayer(i)     ; 第 i 个部件层
//     008DF960  mirror[i]  = CreateLayer(0,0,0,0,-2, VT_I4(0), VT_I4(0))
//     008DFA23  mirror[i]->Putoverlay([CUser+0x1960])   ; ★ 5 个层共用同一个 overlay 宿主
//     008DFA47  mirror[i]->Putcolor(0xD0808080)
//     008DFAA6  vOrigin = pSrcLayer->Getorigin()        ; ★ 用它【自己那层】的 origin
//     008DFAC1  mirror[i]->Putorigin(vOrigin)
//     008DFB28  mirror[i]->RelMove(nX, nY, ...)         ; 见下
//     008DFB54  nFlip = [CUser+0x1960]->Getflip()       ; ★ flip 来自【覆盖层】, 不是部件层
//     008DFB63  mirror[i]->Putflip(nFlip)
//     008DFB90  inc edi / 008DFB91 add esi,4 / cmp 5 / jl 008DF914
//
//   ★ 所以"拼接"的真相是: **每个 mirror[i] 1:1 复制一个"客户端已经摆好位置的部件层"**,
//     连它的 origin 一起搬过来 ---- 相对关系天然正确, 不需要自己算。
//     我之前的错就是"搬了画布、丢了 origin、再自己套一个共同偏移"。
//
//   RelMove 的实参 (008DFA4C..008DFA92):
//      is_back_action(nAction, morphed) ?  (nX=0,   nY=50)
//                                       :  (nX=(flag&1)? +50 : -50,  nY=0)
//      其中 flag = [CUser+0x640] & 1 = CAvatar+0x5B8 = move action 的奇偶 = 朝向
//      v83 同源证据: actiontable_expand.cpp:1473  `*pnDir = nMA & 1;`
//                    itemeff.cpp:233            `bFlip = m_pLayerUnderFace->flip;`
//      => 朝向就是 CAvatar+0x10C8 的 flip, nX = flip ? +50 : -50 (影子落在本体**背面**)
//
//   源层映射 (v95 -> v83, 用"0x1964 是黑剪影层 = v83 0x10CC = CUser+0x1154"锚定):
//        v95  0x1958  0x195C  0x1960  0x1964(黑剪影)  0x1968  0x196C
//        v83  0x10C0  0x10C4  0x10C8  0x10CC(黑剪影)  0x10D0  0x10D4
//   GetMirrorSrcLayer 的 5 个 case: 0->0x196C  1->0x1968  2->0x1960  3->0x1958  4->0x195C
//   => v83 源层 = { 0x10D4, 0x10D0, 0x10C8, 0x10C0, 0x10C4 }  (overlay 宿主固定在 0x10C8)
static const int kMirrorSrcLayerOffs[] = { 0x10D4, 0x10D0, 0x10C8, 0x10C0, 0x10C4 };
static const int kMirrorSrcLayerCount = (int)(sizeof(kMirrorSrcLayerOffs) / sizeof(kMirrorSrcLayerOffs[0]));

// ★★★★★★★★★★ [2026-09-21 定死] **每个部件层配一个自己的镜像层**, 共 5 个。
//
//   我上一版把 5 个部件层的画布全插进了同一个层, 玩家看到"只有一个眼睛、身体没了"。
//   原因是 InsertCanvas 加的是**动画帧队列**, 不是图形叠加 ----
//   5 张画布塞进一层 = 一个 5 帧动画, 再被 RemoveCanvas 清成一张, 屏幕上就只剩最后一个元素。
//
//   95 的真实结构 (CUser+0x3A94 是**数组**):
//       008FF147  add ebp, 3A94h                  ; ebp = &mirror[0]
//       008FF150  cmp dword ptr [ebp+0], 0        ; 第 i 个镜像层存在?
//       008FF16D  call GetMirrorSrcLayer(i)       ; 第 i 个部件层
//       008FF1AE  call RemoveCanvas({VT_I4,-2})   ; 清 mirror[i] 的上一帧
//       008FF227  call Getcanvas({VT_I4,0})       ; 取部件层 i 的当前画布
//                 call InsertCanvas(c, Missing×5)  ; 插进 **mirror[i]**
//       008FF5DF  call Putflip                    ; mirror[i]->Putflip(src[i]->flip)
//       008FF610  inc eax / 008FF611 add ebp, 4   ; ★ i++ 且指针 +4 -> 5 个独立的层
//       008FF614  cmp eax, 5 / jl loc_8FF150
#define V83_CUSER_SHADOW_LAYER  0x1154                 // 原生影子层(黑剪影), 95 在 +0x1964 处设透明
static const int kMirrorLayerCount = kMirrorSrcLayerCount;   // 5

static void*    g_apMirrorLayer[kMirrorLayerCount] = { nullptr };
static void*    g_pMirrorOwner = nullptr;
// 上次建层时用的人物朝向 (-1 = 还没建)。变了就整层重建, 见 DbRebuildMirrorLayers。
static int      g_nMirrorFlip = -1;
// 影子层颜色。v95 原值 0xD0808080(半透明灰) ---- 高字节是 alpha, 之前用 0x00FFFFFF
// 相当于 alpha=0(全透明), 层里有内容也看不见, 这就是"分身没特效"的直接原因。
// 分身层颜色: 0xD0 = alpha 208(半透明) + RGB 全白(不变色) => "原色半透明自身副本"。
// 注意 put_color 的 RGB 是乘性混合: 给灰值会让分身整体变暗, 给白值才是原色。
// ★★ [2026-09-21 定案] v95 的镜像层调用的是 put_color(layer, -1) 即 0xFFFFFFFF。
//   反汇编实证 (v95 CUser::PrepareMirrorActionLayer):
//     008E1F89  mov  eax, [edi]          ; edi = 新建的镜像层
//     008E1F8B  mov  ecx, [eax+0xE0]     ; IWzGr2DLayer::put_color
//     008E1F91  push -1                  ; 0xFFFFFFFF
//     008E1F94  call ecx
//   put_color 的高字节是 alpha(0x00FFFFFF = alpha 0 全透明, 原生用它隐藏影子层),
//   所以 -1 = alpha 255 + RGB 全 1.0 = "不调色、不透明"。
//
// ★ [2026-09-22 定案] 真正决定"透明感"的是高字节 alpha, 不是 RGB。
//
//   ARGB 分解: A=高字节(透明度), RGB=低三字节(乘性调色)。
//   实测两条:
//     · 上一版 0xD0FFFFFF (alpha 0xD0 = 208 ≈82%) + RGB 全白 -> 等于**原色、几乎不透明**
//       的第二个自己, 屏幕上看就是"实心分身"。
//     · 再上一版 0xD0808080 的"半透明感"其实主要来自 RGB 压暗(x0.5), alpha 同样是 0xD0。
//   所以要把分身做透, 只能动 alpha: 现在取 0x80 = 128 = 50%。
//
//   v95 `CUser::PrepareMirrorActionLayer` 的原值 = 0xD0808080
//     (008DFA39 push 0D0808080h / 008DFA47 call IWzGr2DLayer::Putcolor,
//      整段镜像机制里唯一一处上色, 没有每帧 alpha 动画)。
//
//   调法(只改下面这一行的最高字节):
//     0xD0808080u  回 95 原样(暗色, 82%)
//     0x80C0C0C0u  半透明 + 微微压暗, 最像"影子"
//     0x80FFFFFFu  半透明原色(当前值)
//     0x60FFFFFFu  更透 ≈38%
//     0xA0FFFFFFu  更实 ≈63%
#define DB_MIRROR_COLOR  0x80FFFFFFu
static unsigned g_dwMirrorColor = DB_MIRROR_COLOR;

// 镜像相对源层的偏移 ---- 95 的真实取值: y = 0x32 = 50, x = ±30
//   (008DFA79 mov ebx, 0x32 = 背面动作; 008DFA92 是 (CUser+0x640 & 1) ? +100 : -50)
// 我上一轮擅自把 y 改成 0 是错的, 现在改回 95 的值。
#define DB_MIRROR_DX  50       // 95: (CUser+0x640 & 1) ? +50 : -50
#define DB_MIRROR_DY  0        // ★ 我上一版这里是 50(注释写 0 却没改值) => 分身掉在脚下。
                               //   同高、只左右错开才是"另一个自己"; 想还原 95 的脚下效果改 50。

// ============================================================
// ★★ [2026-09-22 按 95] **分身等 buff 动画播完才出现** ----
//   v95 用 CUser+0x3A90 = "影子可显示时刻" 做这件事, 两处:
//
//   (1) CUser::OnTemporaryStatChanged (0x900CB0, ShadowPartner 状态变化那一支,
//       掩码 CTS_ShadowPartner 命中后):
//         00902836  call _ZtlSecureFuse<long>(&SS+4B0, SS+4B8)
//         0090283E  cmp  eax, 4215FAh        ; rShadowPartner == 4331002(镜像分身)?
//         00902843  jnz  loc_902873
//         00902853  call _ZtlSecureFuse<long>(&SS+4A4, SS+4AC)
//         0090285B  test eax, eax / jz loc_902873   ; nShadowPartner != 0?
//         0090285F  call get_update_time
//         00902868  add  eax, 3E8h           ; ★ +1000 ms
//         0090286D  mov  [this+3A90h], eax   ; 影子可显示时刻 = 现在 + 1 秒
//
//   (2) CUser::Update (0x8FB8D0) 每帧的镜像刷新块开头:
//         008FF123  mov  eax, [ebp+3A90h]
//         008FF129  test eax, eax
//         008FF12B  jz   short loc_8FF137    ; 0 -> 不等待, 直接刷
//         008FF12D  cmp  [esp+..+tCur], eax
//         008FF131  jle  loc_8FF621          ; ★ tCur <= 时刻 -> 整段跳过(不插画布)
//         008FF13B  xor  eax, eax
//         008FF13D  mov  [ebp+3A90h], eax    ; 到点 -> 清零, 之后不再拦
//
//   效果: buff 生效后 1 秒内镜像层里**没有画布** => 屏幕上看不见分身;
//   1 秒(≈施法动作时长)一到, 一次性出现。之前我们一挂上 buff 就建层刷内容,
//   所以"分身出来太早"。
//   DB_RefreshDualAttackState 在影子状态发生变化的当帧盖章(定义见文件开头),
//   DB_UpdateMirrorLayers 读它。
// ============================================================

typedef int           (__stdcall *fnVtColor)  (void* self, unsigned color);
typedef int           (__stdcall *fnVtIntOut)(void* self, int* pOut);
typedef int           (__stdcall *fnVtInt)    (void* self, int v);
typedef int           (__stdcall *fnVtVarOut)(void* self, DbVar16* pOut);
typedef int           (__stdcall *fnVtVar)    (void* self, DbVar16 v);
typedef int           (__stdcall *fnVtMove)   (void* self, int dx, int dy, DbVar16 t, DbVar16 type);
typedef unsigned long (__stdcall *fnComRelease)(void* self);
typedef unsigned long (__stdcall *fnComAddRef)(void* self);
// ★★ IWzGr2D::CreateLayer ---- 签名照抄 src/wvs/weather_shared.h:72 (verified) 与全项目
//    六个模块的一致用法 (hudbuttons.cpp:273 / uiDamageRank.cpp:1822 / weathersway.cpp:578 /
//    hairsway.cpp:541 / cashshopwnd.cpp / weather):
//
//        layer = gr->CreateLayer(nLeft, nTop, uWidth, uHeight, z, vCanvas, dwFilter);
//
//    返回 IWzGr2DLayerPtr(4 字节 COM 指针, 走 eax 返回), 共 7 个参数 + this = ret 0x20。
//
//    我原来写成 (self, ppRet, left, top, w, h, z, &vCanvas, &vFilter) ---- 把"输出指针"插在
//    参数 1, 于是真实的 nLeft 收到 ppRet、nTop/uWidth/uHeight/z 全收到 0、vCanvas 收到 0:
//    层确实建出来了, 但它是个 0x0 的空壳 ---- 这正是日志里 size=0x0 / count=0 的来源,
//    不是 overlay 语义问题。
// ★★ 最后一个参数是 ppRet ---- 这不是我编的, 而是 ABI 决定的:
//    IWzGr2DLayerPtr = _com_ptr_t<> 是**非 POD**(有析构/AddRef), MSVC 对"非 POD 类类型
//    返回值"一律改用**隐藏的第一个参数**接收, 所以接口层面的
//        layer = gr->CreateLayer(nLeft, nTop, uWidth, uHeight, z, canvas, filter)
//    在机器码层面是
//        CreateLayer(&out, nLeft, nTop, uWidth, uHeight, z, canvas, filter)   // ret 0x20
//    这也解释了日志: 上一版把 ppRet 删掉后, 全部实参前移一格, 6 个层全部返回 null
//    (只有 building 6 layers 那一行, 后面一行日志都没有)。
// ★★★ [2026-09-21 按 95 定死] 建层的真实 ABI 就是这 8 个参数 ---- 出处是 95 的调用现场:
//
//     008E1E16  push edx              ; VAR_B (Missing)
//     008E1E1B  push eax              ; VAR_A (Missing)
//     008E1E1C  push ebx x5           ; 5 个 0    ← 尺寸**不是**在这里传的
//     008E1E25  push edx (esp+0x30)   ; out
//     008E1E26  call 0x42A3D0         ; -> vtbl[0x68]  (v83 在 0x426C7E -> vtbl[0x64])
//
//   我中途照 src/wvs/weather_shared.h:72 那个"7 参数"版本改过一次 ---- 那是**接口层**
//   的签名(隐藏了非 POD 返回值的 out), 结果 6 个层尺寸全变 0x0、count 从 1 掉到 0。
//   接口层写法 gr->CreateLayer(0,0,w,h,z,canvas,filter) 编译出来正是下面这个 8 参形状,
//   只是 out 由编译器隐式补在最前面。
typedef void*         (__thiscall *fnCreateLayer83)(void* self, void** ppRet, int a, int b,
                                                   int c, int d, int e,
                                                   const DbVar16* vA, const DbVar16* vB);

static inline void** DbVtbl(void* p) { return *reinterpret_cast<void***>(p); }

static void DualBlade_FreeMirrorLayers()
{
    for (int i = 0; i < kMirrorLayerCount; ++i) {
        void* p = g_apMirrorLayer[i];
        if (p) {
            g_apMirrorLayer[i] = nullptr;
            __try {
                reinterpret_cast<fnComRelease>(DbVtbl(p)[2])(p);   // IUnknown::Release
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
    g_pMirrorOwner = nullptr;
}

// ============================================================
//  建立单个镜像层 ---- 独立成一个不带 __try 的函数。
//
//  两个必须这么做的理由:
//   1) MSVC C2712: 用了 __try/__except 的函数里不能有"需要对象展开"(带析构)的局部对象,
//      而 IWzGr2DLayerPtr / Ztl_variant_t 都是。所以 SEH 留在外面, C++ 对象留在里面,
//      里面这层用 try/catch 兜 (WzLib 的接口在 HRESULT 失败时会 throw _com_error)。
//   2) ★ 返回值必须 **Detach() 交出所有权**: _com_ptr_t 退出作用域会 Release, 层当场就没了。
//
//  调用方式 = 项目里两个能正常显示的功能的原样组合:
//     hudbuttons.cpp:273/278   gr->CreateLayer(0,0,w,h,z, canvas, vtMissing); layer->origin = ..
//     hairsway.cpp:541/548     made = get_gr()->CreateLayer(..); made->origin/overlay/flip/RelMove
//
//  返回 **已持有引用的** 裸层指针(调用方负责 Release), 失败返回 nullptr。
// ============================================================
// ============================================================
//  ★★★★★ [2026-09-21] 斜坡修正 ---- **95 完全没有处理这件事**, 这里补上。
//
//   影子只是把本体的画布水平平移 ±DX。可地面在斜坡上是有高低的:
//     本体脚下在 groundY(x), 而影子落在 x±DX 处的地面是 groundY(x±DX),
//     两者之差就是"影子悬空"的量。95 什么都不查, 所以它在斜坡上永远悬着。
//
//   工具直接用 weather 模块现成的那套 (lamps.cpp 为了把灯立在地面上早就写好了):
//     FHSEG / Lamps_CollectFootholds  (weather/lamps.h)
//     GroundYAt                       (lamps.cpp:1144, static -> 这里复刻一份)
// ============================================================
// [2026-09-23] Same reason as g_targetSetCounts in userinfodetail.cpp: this one sits right next
//   to it in the same block of static init/teardown thunks (map at +0x98470, this at +0x98480),
//   so its destructor runs on the same fatal DLL_PROCESS_DETACH path. Leaked on purpose: no
//   teardown at exit, identical behaviour while the game runs.
static std::vector<FHSEG>& g_vFhSegs = *new std::vector<FHSEG>();
static IWzProperty*       g_pFhProp = nullptr;

// 取当前地图的 field 属性节点 (back/obj/tile/foothold/life 都挂在它下面)。
// 单独成一个函数: 里面只有裸指针, 可以安全地用 __try。
static IWzProperty* DbFieldProp()
{
    __try {
        CField* pF = get_field();
        if (!pF) { return nullptr; }
        return pF->m_pPropField.GetInterfacePtr();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

// GroundYAt ---- 逐字复刻 lamps.cpp:1144:
//   "Ground height at world x, preferring the floor nearest yHint so a lamp stays on the
//    street rather than snapping to a rooftop that happens to span the same column."
static bool DbGroundYAt(const std::vector<FHSEG>& segs, long x, long yHint, long* pOutY)
{
    bool bFound = false;
    long lBest = yHint, lBestDist = 0x7FFFFFFF;
    for (size_t i = 0; i < segs.size(); ++i) {
        const FHSEG& s = segs[i];
        if (s.x1 == s.x2) { continue; }                   // 竖线是墙, 不是地面
        const long lLo = (s.x1 < s.x2) ? s.x1 : s.x2;
        const long lHi = (s.x1 < s.x2) ? s.x2 : s.x1;
        if (x < lLo || x > lHi) { continue; }
        const long y = s.y1 + (long)((double)(s.y2 - s.y1) *
                       (double)(x - s.x1) / (double)(s.x2 - s.x1));
        const long d = (y > yHint) ? (y - yHint) : (yHint - y);
        if (d < lBestDist) { lBestDist = d; lBest = y; bFound = true; }
    }
    if (bFound) { *pOutY = lBest; }
    return bFound;
}

// 返回影子应该**额外下移**多少 (地面在 x+dx 处比 x 处低多少)。
static int DbSlopeDy(long rx, long ry, int nDx)
{
    // 本函数不能有 __try (要构造 IWzPropertyPtr), field 的读取已经隔离在 DbFieldProp 里
    try {
        if (nDx == 0) { return 0; }
        IWzProperty* pPropRaw = DbFieldProp();
        if (!pPropRaw) { return 0; }

        if (g_pFhProp != pPropRaw) {                     // 换图了 -> 重新收集 foothold
            g_vFhSegs.clear();
            IWzPropertyPtr spProp(pPropRaw);
            Lamps_CollectFootholds(spProp, g_vFhSegs);
            g_pFhProp = pPropRaw;
            LOG_INFO("[DBMirror] foothold collected: %d segs (prop=0x%08X)",
                     (int)g_vFhSegs.size(), (unsigned)(uintptr_t)pPropRaw);
        }
        if (g_vFhSegs.empty()) { return 0; }

        long gHere = ry, gThere = ry;
        const bool b0 = DbGroundYAt(g_vFhSegs, rx,       ry, &gHere);
        const bool b1 = DbGroundYAt(g_vFhSegs, rx + nDx, ry, &gThere);
        if (!b0 || !b1) { return 0; }
        return (int)(gThere - gHere);
    } catch (...) {
        return 0;
    }
}

static void* DbCreateMirrorLayer(void* pAvatar, int nOffs, unsigned dwColor, int nFlip)
{
    // ★ 这里**一个 __try 都不能有** ---- 只要函数里同时出现"带析构的局部对象"和 __try,
    //   MSVC 就报 C2712。可能的访问违例(读 pUser+0x570)已经提到调用方的 __try 里去了,
    //   剩下 WzLib 接口的失败走 C++ 异常, 由下面这层 catch 兜住。
    try {
        IWzGr2DPtr gr = get_gr();
        if (!gr) { return nullptr; }

        // overlay 来源 = CAvatar+0x10C8 (m_pLayerUnderFace)。
        //   cashshopwnd.cpp:369 写着: "Nesting the effect into the AVATAR'S overlay layer
        //   (CAvatar+0x10C8)" ---- 这就是"人物覆盖层", 95 的 put_overlay 也是指向它。
        // ★ [2026-09-24 根因修复] 这里原来把"裸指针位模式"塞进 _com_ptr_t：
        //   绕过构造(不 AddRef) 但析构照常 Release -> 每帧给这一层减一次引用计数，
        //   减到 0 引擎就销毁它，之后 g_apMirrorLayer/pAvatar 里全是悬空指针
        //   （每帧固定地址野读 0xF3B4A1B0、部件层被拆 = 头和手臂跑到脚）。
        //   改成正常构造：AddRef 与析构 Release 收支平衡，净零。
        IWzGr2DLayerPtr src = *reinterpret_cast<IWzGr2DLayer**>(
                reinterpret_cast<char*>(pAvatar) + nOffs);
        if (!src) { return nullptr; }

        // ★★★★★ [2026-09-21 修正] origin 必须用 **这一层自己的** ----
        //   5 个部件层各有各的 origin(眼睛那层 26x16 和身体层 68x66 的锚点不同),
        //   全设成同一个 origin 就会出现玩家看到的"眼睛错位严重"。
        //   (我上一版用的是 CAvatar+0x10B8 / m_pBodyOrigin, 5 个层共用 -> 全错位)
        const Ztl_variant_t vOrigin = src->origin;

        // 朝向: 95 取自 [CUser+0x1960](人物覆盖层) 的 flip (008DFB47)。
        //   nFlip < 0 表示"自己去读" —— 不能在 __try 里构造 IWzGr2DLayerPtr(C2712),
        //   所以由这里读而不是调用方。
        if (nFlip < 0) {
            IWzGr2DLayerPtr pOv = *reinterpret_cast<IWzGr2DLayer**>(
                    reinterpret_cast<char*>(pAvatar) + V83_CAVATAR_UNDERFACE);
            nFlip = pOv ? pOv->flip : 0;
            g_nMirrorFlip = nFlip;
        }
        //   008DFA80..A92: nX = ([CUser+0x640] & 1) ? +50 : -50
        //   v83 的 [CUser+0x640] 等价物就是 CAvatar+0x10C8 的 flip (见上面的证据)。
        //   ★ 极性按实测定: flip=0(朝左, 默认精灵朝向) 时影子在 -50 会跑到**面前**,
        //     所以背面 = +50。即 nFlip ? -50 : +50。
        const int dx = nFlip ? -DB_MIRROR_DX : DB_MIRROR_DX;

        // ★★★★★★★★★★ 以下是 v95 `CUser::PrepareMirrorActionLayer` (0x8DF7E0) 的**逐字复刻**。
        //   95 里双刀的镜像分身就是这一个函数干的, 和 PrepareShadowPartnerActionLayer
        //   (那个进门 job/10 != 43 就 return) 完全是两码事。
        //
        //   建层调用 008DF9A1..008DF9B6 的 7 个实参, 一个不改地抄下来:
        //       008DF9B0  push ebx            ; nLeft   = 0
        //       008DF9AF  push ebx            ; nTop    = 0
        //       008DF9AE  push ebx            ; uWidth  = 0     ← 不是层的宽!
        //       008DF9AD  push ebx            ; uHeight = 0
        //       008DF9AB  push 0FFFFFFFEh     ; nZ      = -2    ← 不是 0!
        //       008DF9AA  push &vCanvas       ; VARIANT{ vt=VT_I4(3), val=0 }  ← 不是空/Missing!
        //       008DF9A5  push &dwFilter      ; VARIANT{ vt=VT_I4(3), val=0 }
        //   (vCanvas / dwFilter 的 vt 在 008DF975/008DF982 写成 3=VT_I4, 值在 +8 处写 0)
        IWzGr2DLayerPtr made = gr->CreateLayer(0, 0, 0, 0, -2,
                                               Ztl_variant_t((long)0),   // VT_I4 = 0
                                               Ztl_variant_t((long)0));  // VT_I4 = 0
        if (!made) {
            LOG_WARN("[DBMirror] CreateLayer null");
            return nullptr;
        }

        //   008DFA23  Putoverlay([CUser+0x1960])   vt=VT_UNKNOWN(0Dh) + AddRef
        //            ---- 95 对 5 个镜像层设的都是**同一个** overlay 源, 即人物的覆盖层。
        //            v83 对应 = CAvatar+0x10C8 (cashshopwnd.cpp:369 称它 "the AVATAR'S
        //            overlay layer")。这里固定用它, 不要用各部件层自己。
        {
            IWzGr2DLayerPtr pOver = *reinterpret_cast<IWzGr2DLayer**>(
                    reinterpret_cast<char*>(pAvatar) + V83_CAVATAR_UNDERFACE);
            if (pOver) {
                made->overlay = static_cast<IUnknown*>(pOver);
            }
        }

        //   008DFA47  Putcolor(0xD0808080)
        //            ---- alpha 0xD0(82%) + RGB 0x80(乘 0.5 变暗) = "半透明的暗色自己"
        made->color = dwColor;

        //   008DFAC1  Putorigin(GetMirrorSrcLayer(i)->Getorigin())
        //            ---- 用**这一层自己的** origin, 5 个部件层各自对齐
        made->origin = vOrigin;

        //   008DFB28  RelMove(nX, nY, nTime, nType)   ---- 建层时偏一次。
        //   RelMove 是**相对**位移, 反复调会累加, 所以人物转身时**整层重建**而不是重调
        //   (这正是 95 在 008DF960 的做法: flip 一变就重建)。
        //   ★ 斜坡修正: 影子落在 x±dx 处的地面可能比脚下低/高, 用 foothold 插值算出差值补上。
        //     (95 不做这件事, 所以在斜坡上影子永远悬空。)
        const long rx = (long)src->rx;
        const long ry = (long)src->ry;
        const int  dySlope = DbSlopeDy(rx, ry, dx);
        made->RelMove(dx, DB_MIRROR_DY + dySlope, Ztl_variant_t(), Ztl_variant_t());

        made->flip    = nFlip;
        made->visible = 1;

        // ★★ [2026-09-21 补 95 没做的事] z 跟源层对齐, 让地形能正常遮挡影子。
        //   95 建层用的是 nZ = -2 (008DF9AB push 0FFFFFFFEh) ---- 那是个固定在合成器里的 z,
        //   不在人物的绘制带里, 所以地形前景盖不住它, 玩家看到的就是"影子穿模"。
        //   源层自己的 z(日志里是 1 / 2 / 3)才是人物所在的绘制带, 对齐后就和本体一样受地形限制。
        //   (本函数已经整块包在 try/catch 里, 接口失败会抛 _com_error, 由外层 catch 接住)
        made->z = src->z;

        void* pRaw = made.Detach();                     // ★ 交出所有权
        LOG_INFO("[DBMirror] created layer=0x%08X offs=0x%X src=0x%08X flip=%d dx=%d",
                 (unsigned)(uintptr_t)pRaw, nOffs,
                 (unsigned)(uintptr_t)src.GetInterfacePtr(), nFlip, dx);
        return pRaw;
    } catch (...) {
        LOG_WARN("[DBMirror] create threw");
        return nullptr;
    }
}

// ============================================================
//  ★★★★★ 影子换边 ---- 人物转身时把影子挪到"背面那一侧"。
//
//  95 的做法 (PrepareMirrorActionLayer 循环首尾):
//     008DF936  [ebp+1960h]->Getflip()          ; 人物覆盖层当前朝向
//     008DF94C  [esi]->Getflip()                ; mirror[i] 现有朝向
//     008DF95A  jz  loc_8DFB75                  ; 相同 -> 什么都不做
//     008DF960  ★ 不同 -> **整个层重建**(CreateLayer + Putorigin + RelMove + Putflip)
//
//  ★ 为什么必须重建而不是重新 RelMove: IWzVector2D::RelMove 是**相对**位移,
//    反复调会累加, 且 flip 一变层的镜像坐标系也跟着变 ---- 我上一版就是"只补差值",
//    结果玩家看到"转身以后全部错位"。这里照 95 整层重建。
//
//  g_nMirrorFlip = 上次建层时用的人物朝向, 声明在文件上方
// ============================================================
// ★ pUser 要一起传进来: DualBlade_FreeMirrorLayers 会把 g_pMirrorOwner 置空,
//   不补回来 "owner 对不上" 的判断就会每帧都拆一次。
static void DbRebuildMirrorLayers(void* pAvatar, int nFlip, void* pUser)
{
    DualBlade_FreeMirrorLayers();          // 先释放旧的
    g_nMirrorFlip = nFlip;
    for (int i = 0; i < kMirrorLayerCount; ++i) {
        g_apMirrorLayer[i] = DbCreateMirrorLayer(pAvatar, kMirrorSrcLayerOffs[i],
                                                 g_dwMirrorColor, nFlip);
    }
    g_pMirrorOwner = pUser;
    static int s_nRebuildLog = 0;
    if (s_nRebuildLog < 12) {
        ++s_nRebuildLog;
        LOG_INFO("[DBMirror] rebuild for flip=%d -> dx=%d (layers=%d)",
                 nFlip, nFlip ? -DB_MIRROR_DX : DB_MIRROR_DX, kMirrorLayerCount);
    }
}

// ============================================================
//  每帧刷新镜像层的内容 ---- 复刻 v95 `CUser::Update` (0x8FBC0E 附近, 同步点在 0x8FF16D)。
//
//  ★ 这是整套机制里最关键的一步, 我之前完全没有:
//    镜像层**不是**靠 overlay 自动活的。95 每帧做的是:
//
//      008FF16D  pSrc = CUser::GetMirrorSrcLayer(i)        ; i = 0..4
//      008FF1A4  mirror->RemoveCanvas(VARIANT{VT_I4, -2})  ; 清掉上一帧
//      008FF227  c = pSrc->Getcanvas(VARIANT{VT_I4, 0})    ; ★ 源层【当前】那一帧
//      008FF2A3  ZComVariantCopy(vtMissing) × N
//                mirror->InsertCanvas(c, Missing × 5)       ; 刷进镜像层
//
//    也就是说: 每帧把源层当前的画布取出来重新插一遍。源层是活的 => 镜像就跟着动,
//    攻击/走路/跳跃全都有动作。overlay 只负责"贴到源层所在的合成位置"。
//
//  调用方负责 SEH, 这里只用 try/catch (C2712 限制同 DbCreateMirrorLayer)。
// ============================================================
static void DbRefreshMirrorLayer(void* pRawLayer, void* pAvatar, int nOffs)
{
    try {
        if (!pRawLayer) { return; }

        IWzGr2DLayerPtr mirror = reinterpret_cast<IWzGr2DLayer*>(pRawLayer);
        IWzGr2DLayerPtr src    = *reinterpret_cast<IWzGr2DLayer**>(
                reinterpret_cast<char*>(pAvatar) + nOffs);
        if (!mirror || !src) { return; }

        // 两个特殊索引, 和 95 的 VARIANT 完全一致
        const Ztl_variant_t vIdxMinus2((long)-2);    // RemoveCanvas 用
        const Ztl_variant_t vIdxZero  ((long) 0);    // Getcanvas   用
        // ATL 的 Missing 占位 (VT_ERROR + DISP_E_PARAMNOTFOUND)
        const Ztl_variant_t vMissing((long)0x80020004, VT_ERROR);

        // ★ mirror[i] 只放**它自己那个部件层**的当前画布 ---- 和 95 的循环一一对应。
        //   5 个部件层的画布绝不能塞进同一个层: InsertCanvas 加的是动画帧队列而非叠加。
        mirror->RemoveCanvas(vIdxMinus2);            // 清掉上一帧

        IWzCanvasPtr c = src->Getcanvas(vIdxZero);   // 部件层当前帧
        if (!c) { return; }
        mirror->InsertCanvas(c.GetInterfacePtr(),
                             vMissing, vMissing, vMissing, vMissing, vMissing);

        //   008FF5DF  mirror[i]->Putflip(src[i]->Getflip())  ← 95 在循环里也做这一步
        mirror->flip = src->flip;
    } catch (...) {
        // 接口失败(_com_error)在每帧路径上不能外抛; 单帧丢失无所谓, 下一帧还会刷
    }
}

// ★ 每帧刷新入口 ---- 由 avatar.cpp 的 CUser::Update_hook 调用。
//   对应 v95 `CUser::Update` 里那段 GetMirrorSrcLayer/RemoveCanvas/Getcanvas/InsertCanvas。
//   独立函数, 因为它要 C++ 对象(智能指针), 不能和 __try 共存 (C2712)。
static void DbUpdateMirrorFrame(void* pAvatar, void* pUser)
{
    // ★ 人物覆盖层的当前朝向 ---- 95 的 flip 就是从这里读的
    //   (008DFB47 lea this,[ebp+1960h] -> Getflip() -> mirror[i]->Putflip())
    int nFlip = 0;
    try {
        IWzGr2DLayerPtr ov = *reinterpret_cast<IWzGr2DLayer**>(
                reinterpret_cast<char*>(pAvatar) + V83_CAVATAR_UNDERFACE);
        if (!ov) { return; }
        nFlip = ov->flip;
    } catch (...) {
        return;
    }

    // ★ 朝向变了 -> 整层重建 (95 的 008DF960 同款)。不能只 RelMove: 它是相对位移会累加,
    //   而且 flip 一变镜像坐标系也跟着变 ---- 上一版"只补差值"就是玩家看到的"转身全错位"。
    if (g_nMirrorFlip != nFlip || !g_apMirrorLayer[0]) {
        DbRebuildMirrorLayers(pAvatar, nFlip, pUser);
    }

    // 内容每帧从本体压平画布刷一遍
    for (int i = 0; i < kMirrorLayerCount; ++i) {
        if (!g_apMirrorLayer[i]) { continue; }
        DbRefreshMirrorLayer(g_apMirrorLayer[i], pAvatar, kMirrorSrcLayerOffs[i]);
    }
}

void DB_UpdateMirrorLayers(void* pUser)
{
    if (!pUser) { return; }
    if (pUser != *reinterpret_cast<void**>(V83_LOCAL_USER_ADDR)) { return; }   // 只管本机

    // ★★★★★ [2026-09-21 按 95] 拆除条件逐条对齐 `CUser::PrepareMirrorActionLayer`
    //   (跳转目标 `$LN146_15` = 0x8DFBC2, 那里做的是 "5 个 ZRef 置空 + Release"):
    //
    //     008DF89D  jz  $LN146_15   ; buff 状态 == 0        -> 拆
    //     008DF8BE  jnz $LN146_15   ; 技能 != 4331002       -> 拆
    //     008DF8CD  jnz $LN146_15   ; 骑着坐骑              -> 拆
    //     008DF902  jz  $LN146_15   ; nAction == 0x30       -> 拆
    //     (另外还有 is_back_action / is_alert_back_action 两条, v83 没有对应判定, 略过)
    //
    //   ★ 之前这里只有 `if (!g_nDBShadowPartner) return;` ---- 一 return 就没人销毁,
    //     所以"清掉 buff 之后分身还挂着"。拆除必须挂在这个每帧入口上。
    bool bKeep = (g_nDBShadowPartner != 0);

    // 技能 ID: 只有读出来正好是 4331002 才留; 读不到(0)时不动它, 免得误伤。
    if (bKeep && g_nDBShadowSkillFromClient != 0 && g_nDBShadowSkillFromClient != 4331002) {
        bKeep = false;
    }

    __try {
        const char* pAv = reinterpret_cast<const char*>(pUser) + V83_CUSER_CAVATAR_OFF;
        if (*reinterpret_cast<const int*>(pAv + 0x4BC) != 0) { bKeep = false; }   // m_nRidingVehicleID
        typedef int (__thiscall *fnGetCurAction)(void* self, int* pnDir);
        const int nAction = reinterpret_cast<fnGetCurAction>(0x00451E4C)(
                const_cast<char*>(pAv), nullptr);
        //   008DF902  jz  $LN146_15   ; nAction == 0x30
        if (nAction == 0x30) { bKeep = false; }

        // ★★ [2026-09-21] 梯 / 绳 ---- **95 没有做这件事**, 这里补上一刀。
        //
        //   95 的 `PrepareMirrorActionLayer` 全部 15 个 call 目标里没有一个跟梯绳有关;
        //   `CUser::Update` 的每帧镜像块也只有 GetMirrorSrcLayer / RemoveCanvas / Getcanvas /
        //   InsertCanvas 五个。95 确实有梯绳代码, 但那在 `CUser::SetLayerZ`(0x8DFC10):
        //   它 `call _ZtlSecureFuse<CLadderOrRope*>` 之后重设 `CAvatar::SetLayerZ`,
        //   只管"人物 vs 梯子"的 z 序 ---- 该函数里**一个镜像数组(0x3A90/0x3A94/0x3A98)
        //   的引用都没有**。所以 95 的镜像在梯子上就是"照抄爬梯姿势 + 固定 ±50 横偏
        //   + z 固定 -2", 一样飘在梯子旁边。
        //   动作码出处: cashshopwnd.cpp:194/269 (字节级确认过的客户端固有枚举)
        //       31=heal 32=proneStab 33=prone 34=fly 35=jump 36=ladder 37=rope 38=dead 39=sit
        if (nAction == 36 || nAction == 37) { bKeep = false; }   // ladder / rope
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }

    if (!bKeep || (g_pMirrorOwner && g_pMirrorOwner != pUser)) {
        if (g_pMirrorOwner || g_apMirrorLayer[0]) {
            __try {
                DualBlade_FreeMirrorLayers();
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
            g_nMirrorFlip = -1;        // 下次要建时按新朝向重新算
            LOG_INFO("[DBMirror] mirror removed (95 teardown: buff/skill/riding/action)");
        }
        return;
    }

    // ★★ [2026-09-22 按 95] **等 buff 动画播完** ----
    //   v95 CUser::Update 008FF123..008FF131: [this+3A90] 非 0 且 tCur <= 它 -> 整段跳过
    //   (= 不 RemoveCanvas / 不 Getcanvas / 不 InsertCanvas), 层里没画布就看不见;
    //   到点后 008FF13D 把 3A90 清零, 之后再也不会拦。时间戳来源见 DB_MIRROR_DELAY_MS。
    if (g_dwDBMirrorReadyTick != 0) {
        if ((int)(GetTickCount() - g_dwDBMirrorReadyTick) <= 0) {
            // 还没到点: 这一帧不建层也不刷内容。万一有残留(重挂 buff 等), 一并拆掉,
            // 免得留一个"定格"的旧分身。
            if (g_pMirrorOwner || g_apMirrorLayer[0]) {
                __try {
                    DualBlade_FreeMirrorLayers();
                } __except (EXCEPTION_EXECUTE_HANDLER) {
                }
                g_nMirrorFlip = -1;
            }
            return;
        }
        g_dwDBMirrorReadyTick = 0;     // 到点 -> 清零(95 同款)
    }

    __try {
        DbUpdateMirrorFrame(reinterpret_cast<char*>(pUser) + V83_CUSER_CAVATAR_OFF, pUser);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}


typedef int (__thiscall *fnShadowPartnerPAL)(void* self);

static fnShadowPartnerPAL g_origShadowPAL = 0;
static int g_nShadowPALSwallow = 0;

static int __fastcall ShadowPartnerPAL_Guard(void* self, void* edx)
{
    if (!g_origShadowPAL) { return 0; }

    // ★★ [2026-09-24 用户指令：绝对不能影响其它职业的影分身]
    //   先只读地判一次职业（小 SEH 只保护这次读取）：
    //     非 43x -> 直接裸调原生：不吞它的异常、不动它的层颜色、不做诊断写入。
    //   只有 43x（双刀）才进入下面"隐藏原生黑剪影 + 诊断"那套逻辑。
    {
        int nJobDiv = 0;
        __try {
            void** vtbl = *reinterpret_cast<void***>(self);
            typedef int (__fastcall *fnGetJobCode)(void* self, void* edx);
            nJobDiv = reinterpret_cast<fnGetJobCode>(vtbl[0x40 / 4])(self, nullptr) / 10;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            nJobDiv = 0;
        }
        if (nJobDiv != 43) {
            return g_origShadowPAL(self);      // 其它职业：纯原生
        }
    }

    // ★ 双刀: 把原生那条"隐士黑剪影"隐藏掉, 自己那套镜像由 DB_UpdateMirrorLayers 每帧维护
    //   (avatar.cpp 的 CUser::Update_hook 调用, 对应 v95 CUser::Update)。
    //   v95 的同款处理在 PrepareShadowPartnerActionLayer 的 008E1C5B:
    //     008E1805  cmp eax, 0x4215fa     ; == 4331002(镜像分身)?
    //     008E180A  je  0x8E1C5B          ; 是 -> 跳过黑剪影逻辑
    //     008E1CC5  put_color(层, 0x00FFFFFF)
    //   判定必须**当场**做(不能用 g_nDBShadowPartner 那个每帧缓存): buff 生效的第一帧缓存还是 0,
    //   放行原生就会先冒出个黑剪影再消失。
    __try {
        void** vtbl = *reinterpret_cast<void***>(self);
        typedef int (__fastcall *fnGetJobCode)(void* self, void* edx);
        if (reinterpret_cast<fnGetJobCode>(vtbl[0x40 / 4])(self, nullptr) / 10 == 43) {
            typedef void* (__fastcall *fnGetSS)(void* self, void* edx);
            typedef int   (__cdecl   *fnFuseJ)(const void* pValue, unsigned nCheck);
            void* pSS = reinterpret_cast<fnGetSS>(vtbl[2])(self, nullptr);
            if (pSS) {
                const char* pTear = reinterpret_cast<const char*>(pSS) + V83_SS_N_SHADOWPARTNER;
                const unsigned chk = *reinterpret_cast<const unsigned*>(
                        reinterpret_cast<const char*>(pSS) + V83_SS_N_SHADOWPARTNER_CS);
                if (reinterpret_cast<fnFuseJ>(0x00416563)(pTear, chk) != 0) {
                    void* pOld = *reinterpret_cast<void**>(
                            reinterpret_cast<char*>(self) + V83_CUSER_SHADOWLAYER);
                    if (pOld) {
                        reinterpret_cast<fnVtColor>(DbVtbl(pOld)[0xE0 / 4])(pOld, 0x00FFFFFFu);
                    }
                    return 0;                        // 不走原生的黑剪影
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }

    int nRet = 0;
    bool bOk = false;
    __try {
        nRet = g_origShadowPAL(self);
        bOk = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (g_nShadowPALSwallow < 30) {
            ++g_nShadowPALSwallow;
            LOG_WARN("[DualBlade] shadow-partner layer AV swallowed (n=%d)", g_nShadowPALSwallow);
        }
    }

    // ★ 不要再自己 put_color! 原生的调色逻辑必须原样放行 ---- 它管三件事:
    //   CUser::PrepareShadowPartnerActionLayer 0x92EFE9:
    //     cmp [ebx+568h],0  -> 非0 直接 return            ; 层已就绪
    //     fuse = _ZtlSecureFuse(&SecondaryStat+0x42C, [SecondaryStat+0x434])
    //     if (fuse == 0)  goto 0x92F526                   ; 没 buff
    //     if (动作 == 0x26) goto 0x92F526                 ; 特定动作不显示
    //     if (0x8C4633(SecondaryStat) != 0)               ; 隐身术(暗器/隐身)中
    //         put_color(layer, 0x00FFFFFF)  -> alpha=0 隐藏
    //     else
    //         put_color(layer, 0xFFFFFFFF)  -> 不透明 显示
    //   0x92F526 (无 buff / 动作0x26):
    //     if ((get_color(layer) & 0xFF000000) != 0)       ; 层还残留不透明
    //         put_color(layer, 0x00FFFFFF)  -> 复位成隐藏 ★
    // 我们原来无条件 put_color(0xD0808080)
    //   (a) 无 buff 时: 原生刚在 0x92F526 把层复位成透明, 我们立刻调回不透明
    //       => 症状"进游戏就有影子跟着跑"
    //   (b) 有 buff 且隐身时: 原生的隐藏被覆盖 => 隐身时影子还在
    //   (c) get_color 与 0x92F526 的判据脱节 => 反复 hide/show, 症状"闪啊闪"
    // 因此这里只做诊断读取, 颜色一律交给原生; 需要改色时改 g_dwMirrorColor 的用途,
    // 不要恢复无条件写入。
    __try {
        void** vtbl = *reinterpret_cast<void***>(self);
        typedef int (__fastcall *fnGetJobCode)(void* self, void* edx);
        const int nJob = reinterpret_cast<fnGetJobCode>(vtbl[0x40 / 4])(self, nullptr);
        if (nJob / 10 == 43) {
            void* pLayer = *reinterpret_cast<void**>(reinterpret_cast<char*>(self) + 0x1154);
            if (pLayer) {
                void** lvt = *reinterpret_cast<void***>(pLayer);
                typedef int (__stdcall *fnIntOut)(void* self, int* out);

                unsigned nCount = 0u, dwCur = 0u;
                int nZ = 0, nVisible = -1, nAlpha = -1;
                reinterpret_cast<fnIntOut>(lvt[0x1C / 4])(pLayer, reinterpret_cast<int*>(&nCount));
                reinterpret_cast<fnIntOut>(lvt[0xB0 / 4])(pLayer, &nZ);
                reinterpret_cast<fnIntOut>(lvt[0xDC / 4])(pLayer, reinterpret_cast<int*>(&dwCur));
                reinterpret_cast<fnIntOut>(lvt[0xE4 / 4])(pLayer, &nAlpha);
                reinterpret_cast<fnIntOut>(lvt[0x118 / 4])(pLayer, &nVisible);

                static int s_nColorLog = 0;
                if (s_nColorLog < 12) {
                    ++s_nColorLog;
                    LOG_INFO("[DualBlade] mirror layer: ptr=0x%08X count=%u visible=%d z=%d alpha=%d color=0x%08X (native-driven)",
                             (unsigned)(uintptr_t)pLayer, nCount, nVisible, nZ, nAlpha, dwCur);
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }

    return bOk ? nRet : 0;
}

void AttachDualBladeShadowPartnerGuard()
{
    // CUser::PrepareShadowPartnerActionLayer 入口:
    //   mov eax,offset loc_ADB86F / call __EH_prolog / sub esp,7Ch
    //   push ebx / push esi / push edi / mov ebx,ecx / xor edi,edi
    //   cmp [ebx+568h],edi
    static const char* kPattern =
        "B8 6F B8 AD 00 E8 ?? ?? ?? ?? 83 EC 7C 53 56 57 8B D9 33 FF 39 BB 68 05 00 00";

    void* pHit = GetAddressByPatternQuiet(NULL, kPattern);
    if (!pHit) {
        LOG_WARN("[DualBlade] PrepareShadowPartnerActionLayer pattern not found, PATCH SP skipped");
        return;
    }

    g_origShadowPAL = (fnShadowPartnerPAL)pHit;
    AttachHook((void**)&g_origShadowPAL, CastHook(&ShadowPartnerPAL_Guard));
    LOG_INFO("[DualBlade] PATCH SP shadow-partner layer guard @0x%08X",
             (DWORD)(DWORD_PTR)g_origShadowPAL);
}


// ============================================================
// [2026-09-22 删除] PATCH SPX: 影子帧资源改用 4331002。
//   停用原因(保留结论): 4331002 没有 specialUOL 节点, 把资源 ID 换成 4331002 会让
//   LoadShadowPartnerAction 拿不到资源 -> 影子直接消失。v83 的影分身资源写死走
//   4111002(隐士)/14111000(骑士团), 这条路在 v83 上行不通。
//   以后要再试, 锚点是 CUser::PrepareShadowPartnerActionLayer 内 0x0092F350 那 15 字节:
//       48 F7 D8 1B C0 25 82 69 67 FF 05 18 51 D7 00 50
//   (dec eax / neg eax / sbb eax,eax / and eax,0FF676982h / add eax,0D75118h / push eax)
// ============================================================
