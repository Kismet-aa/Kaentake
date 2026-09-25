// dbactiontrace.cpp - 双刀相关"运行日志已确认生效"的最小钩子集合。
//
// [2026-09-06 清理] 以下内容全部删除, 从头重做:
//   - 双刀专属动作码方案(162-194 影子码 / 146-148 宿主码): v83 动作表 162 槽启动即填满,
//     FindFreeDualBase 结构性失败; 且 IDA 初始化器实证 146=superMagicmissile /
//     147=illusion / 148=magicFlare, 与"swingD1/swingD2/stabD1"无关 -> 整套从未生效。
//   - 普攻两段式编排 / 副手帧偏移 / 动作名替换(override) / 帧探针: 依赖上面的死方案。
//   - DbItemActionFallback(147->5 等): 前提(146/147/148 是双刀码)已被证伪。
//
// 保留(日志确认生效):
//   1. GetWeaponType_hook : v83 get_weapon_type 不认 34(katara), 补返回 34。
//   2. 双刀技能施放异常隔离(DoActiveSkill / play_skill_sound / TryDoingMeleeAttack):
//      v83 无 43xxxx 技能 WZ 数据, 施放时抛 0xE06D7363, 不隔离会导致人物卡死。

#include "pch.h"
#include "hook.h"
#include "dualblade_common.h"   // DualBlade_IsDualBladeJob / DualBlade_GetCurrentJob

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

// ---- play_skill_sound 异常隔离 ----
// 双刀技能(43xxxx)施放时 DoActiveSkill 调 play_skill_sound 播技能音效, v83 客户端
// 无对应 Sound 数据 -> 抛 C++ 异常(0xE06D7363) -> 技能流程中断 = 人物卡死。
typedef int(__cdecl* pss_t)(int a1, int a2);
static pss_t Real_PlaySkillSound = reinterpret_cast<pss_t>(0x00989729);
static volatile long g_pssSwallowed = 0;

static int __cdecl PlaySkillSound_hook(int a1, int a2) {
    __try {
        return Real_PlaySkillSound(a1, a2);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (!InterlockedExchange(&g_pssSwallowed, 1)) {
            LOG_INFO("[DBSound] play_skill_sound threw code=0x%08X - swallowed (ret 0)",
                static_cast<unsigned>(GetExceptionCode()));
        }
        return 0;
    }
}

// ---- DoActiveSkill SEH guard ----
typedef int(__thiscall* fnDoActiveSkill)(void* t, int a1, unsigned skill, void* p);
static fnDoActiveSkill Real_DoActiveSkill = reinterpret_cast<fnDoActiveSkill>(0x00966F7A);
static volatile long g_dasSwallowed = 0;

static int __fastcall DoActiveSkill_Guard(void* t, void* /*edx*/, int a1, unsigned skill, void* p) {
    const bool bDual = (skill >= 4300000u && skill < 4350000u);
    if (!bDual)
        return Real_DoActiveSkill(t, a1, skill, p);
    __try {
        return Real_DoActiveSkill(t, a1, skill, p);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (!InterlockedExchange(&g_dasSwallowed, 1)) {
            LOG_INFO("[DBDoActive] skill=%u threw code=0x%08X - swallowed (ret 0)", skill,
                static_cast<unsigned>(GetExceptionCode()));
        }
        return 0;
    }
}

// ---- TryDoingMeleeAttack 异常隔离(双刀 melee 技能) ----
typedef int(__thiscall* tdm_t)(void*, void*, void*, int, void*, int, void*, void*);
static tdm_t Real_TDM = reinterpret_cast<tdm_t>(0x00950921);

// ============================================================================
// [2026-09-24 诊断] 普攻"多打"定位 —— 纯只读，不改任何参数/返回值。
//   hook CUserLocal::TryDoingNormalAttack：引擎每一次"出手开始"都会走它。
//   打印三个数：
//     dt    = 与上一次出手的间隔(ms)
//     delay = 引擎给这一刀算出的动作时长(ms)（*pDelay，见 0x9576B0 那条公式）
//     spd   = 动作时长公式里用到的两个速度系数字段
//   判读：dt 很小而 delay 正常 -> 这一刀被【重复触发】；delay 本身就很小 -> 时长被算短。
// ============================================================================
typedef int (__fastcall* fnTryNormalAttackDiag)(void* pThis, void* /*edx*/,
                                                void* arcArea, int* pDelay, int bHitReactor);
static fnTryNormalAttackDiag g_origTryNormalAttackDiag = nullptr;

static int __fastcall TryNormalAttack_Diag(void* pThis, void* /*edx*/,
                                           void* arcArea, int* pDelay, int bHitReactor) {
    const int r = g_origTryNormalAttackDiag(pThis, nullptr, arcArea, pDelay, bHitReactor);
    static int   s_nLog  = 0;
    static DWORD s_dwLast = 0;
    if (pDelay && s_nLog < 150) {
        ++s_nLog;
        const DWORD dwNow = GetTickCount();
        const DWORD dt = s_dwLast ? (dwNow - s_dwLast) : 0;
        s_dwLast = dwNow;
        int nCode = -1, nSpd1 = -1, nSpd2 = -1;
        __try {
            nCode = *reinterpret_cast<int*>(static_cast<char*>(pThis) + 136 + 0x4E8) >> 1;
            nSpd1 = *reinterpret_cast<int*>(static_cast<char*>(pThis) + 1408);
            nSpd2 = *reinterpret_cast<int*>(static_cast<char*>(pThis) + 2908);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    return r;
}

static volatile long g_tdmSwallowed = 0;

// [2026-09-16 诊断] 攻击/技能无伤害:
//   日志实测 TryDoingMeleeAttack 内部抛 0xE06D7363(MSVC C++ 异常), 被下面的 __except
//   吞掉后返回 0 -> 攻击包根本没发出 -> 没有伤害(这比闪退更隐蔽)。
//   这里把抛出点(RVA)打出来, 用于定位是哪个函数按动作码索引越界。
static volatile long g_tdmCount = 0;
// [DIAG 2026-09-17] limited-run melee acceptance probe
static int g_tdmDiag = 0;

// 返回地址所属模块的文件名(如 KERNELBASE.dll / Angel.exe), 失败返回 "(none)" / "?"
static const char* TDM_ModNameOf(const void* pAddr, char* pBuf, size_t nBuf) {
    if (!pAddr) return "?";
    HMODULE hM = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
            | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(pAddr), &hM) || !hM) {
        return "(none)";
    }
    char sFull[MAX_PATH] = "";
    if (!GetModuleFileNameA(hM, sFull, MAX_PATH) || !sFull[0]) return "?";
    const char* pN = strrchr(sFull, '\\');
    pN = pN ? pN + 1 : sFull;
    size_t i = 0;
    for (; i + 1 < nBuf && pN[i]; ++i) pBuf[i] = pN[i];
    pBuf[i] = 0;
    return pBuf;
}

static int __cdecl TDM_DBFilter(PEXCEPTION_POINTERS pEP, void* pSkill) {
    unsigned code = 0;
    DWORD rva = 0;
    if (pEP && pEP->ExceptionRecord) {
        code = static_cast<unsigned>(pEP->ExceptionRecord->ExceptionCode);
        void* pAddr = pEP->ExceptionRecord->ExceptionAddress;
        HMODULE hMod = GetModuleHandleA(nullptr);
        if (pAddr && hMod) {
            rva = static_cast<DWORD>(reinterpret_cast<uintptr_t>(pAddr)
                - reinterpret_cast<uintptr_t>(hMod));
        }
    }
    int sid = -1;
    if (pSkill) {
        if (IsBadReadPtr(pSkill, 4)) return 0;
        sid = *reinterpret_cast<int*>(pSkill);
    }
    const long n = InterlockedIncrement(&g_tdmCount);
    if (n <= 20) {
        LOG_INFO("[DBTDM] XCPT #%d code=0x%08X rva=0x%08X skill=%d",
            static_cast<int>(n), code, rva, sid);
        // 0xE06D7363 的 ExceptionAddress 通常只是 CRT 的 _CxxThrowException /
        // RaiseException, 不含业务信息 -> 打印它所在模块 + 绝对地址确认。
        if (pEP && pEP->ExceptionRecord) {
            char sM[64] = "?";
            LOG_INFO("[DBTDM]   xcpt in %s abs=0x%08X",
                TDM_ModNameOf(pEP->ExceptionRecord->ExceptionAddress, sM, sizeof(sM)),
                static_cast<unsigned>(reinterpret_cast<uintptr_t>(
                    pEP->ExceptionRecord->ExceptionAddress)));
        }
        // 栈回溯: 过滤表达式在异常发生的栈上下文中执行, 回溯可拿到真正的 throw 链。
        // 打绝对地址(IDA 可直接查) + RVA + 模块名; 第 1 次异常打 32 帧
        // (要能看到 TryDoingMeleeAttack 0x950921 那一帧), 之后只打 8 帧省日志。
        typedef unsigned short (__stdcall* fnRCBT)(unsigned long, unsigned long,
                                                   void**, unsigned long*);
        HMODULE hNt = GetModuleHandleA("ntdll.dll");
        fnRCBT pRCBT = hNt ? reinterpret_cast<fnRCBT>(
            GetProcAddress(hNt, "RtlCaptureStackBackTrace")) : 0;
        if (pRCBT) {
            void* bt[40] = {};
            const unsigned short nBt = pRCBT(0, 40, bt, 0);
            HMODULE hMain = GetModuleHandleA(nullptr);
            const uintptr_t uMain = reinterpret_cast<uintptr_t>(hMain);
            const unsigned short nMax = (n == 1) ? 32u : 8u;
            for (unsigned short i = 0; i < nBt && i < nMax; ++i) {
                const uintptr_t a = reinterpret_cast<uintptr_t>(bt[i]);
                char sM[64] = "?";
                DWORD r = 0;
                if (hMain && a >= uMain && a < uMain + 0x02000000u) {
                    r = static_cast<DWORD>(a - uMain);
                }
                LOG_INFO("[DBTDM]   frame %d abs=0x%08X rva=0x%08X %s",
                    static_cast<int>(i), static_cast<unsigned>(a), r,
                    TDM_ModNameOf(bt[i], sM, sizeof(sM)));
            }
        }
        // 栈扫描: EBP 链回溯会穿过 hook trampoline 断链(读到幽灵帧),
        // 改为直接扫异常点栈上方 24KB, 收集落在主模块代码段的潜在返回地址。
        // ★[2026-09-23] 默认关闭：它是"登录后第一下攻击卡屏"的嫌疑人之一
        //   （VirtualQuery + 扫异常栈上方 24KB + 最多 80 行日志）。要深挖时改回 true。
        static const bool kTdmDeepStackScan = false;
        if (kTdmDeepStackScan && pEP && pEP->ContextRecord && n <= 3) {
            const uintptr_t esp = (uintptr_t)pEP->ContextRecord->Esp;
            HMODULE hMain2 = GetModuleHandleA(nullptr);
            const uintptr_t lo = (uintptr_t)hMain2 + 0x1000;
            const uintptr_t hi = (uintptr_t)hMain2 + 0xa95000;
            MEMORY_BASIC_INFORMATION mbi;
            if (hMain2 && VirtualQuery((LPCVOID)esp, &mbi, sizeof(mbi))) {
                uintptr_t end = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
                if (end > esp + 0x6000) end = esp + 0x6000;
                int nPrint = 0;
                uintptr_t vPrev = 0;
                for (uintptr_t pScan = esp; pScan + 4 <= end && nPrint < 80; pScan += 4) {
                    const uintptr_t v = *(uintptr_t*)pScan;
                    if (v >= lo && v < hi && v != vPrev) {
                        vPrev = v;
                        LOG_INFO("[DBTDM]   scan @+0x%04X val=0x%08X (rva=0x%08X)",
                            static_cast<unsigned>(pScan - esp),
                            static_cast<unsigned>(v),
                            static_cast<unsigned>(v - (uintptr_t)hMain2));
                        ++nPrint;
                    }
                }
            }
        }
    }
    if (!pSkill) {
        // [2026-09-16 修复] 普攻(无 SKILLENTRY)同样会因 v83 缺双刀数据抛 0xE06D7363。
        // 原来的 `return 0` 表示"不吞"，异常继续上抛 -> 一打普攻就闪退。
        // 仅当本机是双刀职业时才吞，避免误伤其它职业的普通攻击。
        return DualBlade_IsDualBladeJob() ? 1 : 0;
    }
    return (sid >= 4300000 && sid < 4350000) ? 1 : 0;
}

static int __fastcall TryDoingMeleeAttack_hook(void* pUser, void* /*edx*/, void* pSkill,
    void* a3, int a4, void* a5, int a6,
    void* a7, void* a8) {
    // ============================================================================================
    // [DbgBuff] 攻速实测探针: 每次近战出手记录时间戳, 打印"相邻两次出手间隔"的 8 次均值。
    //   攻速生效 => 间隔变小(单位 ms); 对比"开/关 booster"两次日志即可判定, 不再靠感觉。
    //   只在 2 秒内最多打一条日志, 不影响战斗逻辑; 用完删掉这一段即可。
    // ★ [2026-09-24 口径豁免] 它在职业判定之前跑 —— 按本项目定下的口径 (B) 豁免：
    //   零引擎写 + 2 秒节流 + 只读静态计数；且"攻速基线"必须在所有出手上采样，
    //   下移到判定之后会恰好丢掉非双刀基线数据（探针本意就是判断门有没有误伤）。
    // ============================================================================================
    {
        static unsigned s_dwLastAtk = 0;
        static unsigned s_aInt[8] = {};
        static int      s_nIntCnt = 0;
        const unsigned dwNow = GetTickCount();
        if (s_dwLastAtk != 0) {
            const unsigned d = dwNow - s_dwLastAtk;
            if (d > 0 && d < 5000) {
                s_aInt[s_nIntCnt & 7] = d;
                ++s_nIntCnt;
                const int n = (s_nIntCnt < 8) ? s_nIntCnt : 8;
                unsigned sum = 0;
                for (int i = 0; i < n; ++i) {
                    sum += s_aInt[i];
                }
                static unsigned s_dwLastLog = 0;
                if (s_dwLastLog == 0 || dwNow - s_dwLastLog >= 2000) {
                    s_dwLastLog = dwNow;
                }
            }
        }
        s_dwLastAtk = dwNow;
    }

    int r = 0;
    // [DIAG] is the attack accepted, and does the avatar action code change?
    const bool bDiag = (g_tdmDiag < 20);
    int nBefore = -2, nAfter = -2, nAAT = -2, nMain = -2;
    if (bDiag) {
        ++g_tdmDiag;
        if (pUser && !IsBadReadPtr(pUser, 0x600)) {
            nMain   = *reinterpret_cast<int*>(static_cast<char*>(pUser) + 0x4EC);  // main-hand itemid
            nAAT    = *reinterpret_cast<int*>(static_cast<char*>(pUser) + 0x4F8);  // m_nAttackActionType
            nBefore = *reinterpret_cast<int*>(static_cast<char*>(pUser) + 0x574);  // avatar+0x4EC action code
        }
    }
    __try {
        r = Real_TDM(pUser, pSkill, a3, a4, a5, a6, a7, a8);
    } __except (TDM_DBFilter(GetExceptionInformation(), pSkill)) {
        if (!InterlockedExchange(&g_tdmSwallowed, 1)) {
            LOG_INFO("[DBTDM] DB-skill melee cast threw code=0x%08X - swallowed (ret 0)",
                static_cast<unsigned>(GetExceptionCode()));
        }
    }
    if (bDiag) {
        if (pUser && !IsBadReadPtr(pUser, 0x600)) {
            nAfter = *reinterpret_cast<int*>(static_cast<char*>(pUser) + 0x574);
        }
        int nSid = -1;
        if (pSkill && !IsBadReadPtr(pSkill, 4)) {
            nSid = *reinterpret_cast<int*>(pSkill);
        }
        LOG_INFO("[DBTDM] TDM ret=%d skill=%d main=%d aat=%d actBefore=%d actAfter=%d",
                 r, nSid, nMain, nAAT, nBefore, nAfter);
    }
    return r;
}


void AttachLoadItemActionTrace() {
    // ★ [2026-09-24 用户指令：撤掉全局吞异常] 不再挂 play_skill_sound 的 SEH 包装：
    //   它对所有职业/所有技能静默吞异常。双刀技能(43xxxx)的异常已由 DoActiveSkill_Guard
    //   按技能码精确接住，不需要这层全局兜底。
    // ATTACH_HOOK(Real_PlaySkillSound, PlaySkillSound_hook);
    ATTACH_HOOK(Real_DoActiveSkill, DoActiveSkill_Guard);
    // ★ [2026-09-24 收口] 撤掉：0x460AA0 get_weapon_type 已由 dualblade.cpp 的
    //   GetWeaponType_DualFix 挂钩（且那个已改为"先走原生、只补 katara"）。
    //   同一地址双重 Detour 会让行为依赖安装顺序，这里不再重复挂。
    // ATTACH_HOOK(Real_GetWeaponType, GetWeaponType_hook);
    ATTACH_HOOK(Real_TDM, TryDoingMeleeAttack_hook);
}
