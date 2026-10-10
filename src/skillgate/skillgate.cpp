#include "pch.h"

#include "hook.h"

#include "dualblade_common.h"   // DualBlade_GetCurrentJob (通用职业读取)

#include "skillgate.h"

// ============================================================
// 公共实现: 查表 / 定位 / 装 cave / 装 detour
// ============================================================

const SkillGateEntry* SkillGate_FindEntry(const SkillGateEntry* pTable, int nCount, int nSkillId) {
    for (int i = 0; i < nCount; ++i) {
        if (pTable[i].nSkillId == nSkillId) return &pTable[i];
    }
    return 0;
}

int SkillGate_FindJobSkill(const JobSkillEntry* pTable, int nCount, int nJob) {
    for (int i = 0; i < nCount; ++i) {
        if (pTable[i].nJob == nJob) return pTable[i].nSkillId;
    }
    return 0;
}

int SkillGate_GetCurrentJob(void) {
    return DualBlade_GetCurrentJob();
}

void* SkillGate_Find(const char* sTag, const char* sPattern,
                     const SkillGateByteCheck* pChecks, int nChecks) {
    unsigned char* p = (unsigned char*)GetAddressByPatternQuiet(NULL, sPattern);
    if (!p) {
        LOG_WARN("[SkillGate] %s: pattern not found, skip", sTag);
        return 0;
    }
    for (int i = 0; i < nChecks; ++i) {
        if (p[pChecks[i].nOffset] != pChecks[i].uValue) {
            LOG_WARN("[SkillGate] %s: unexpected bytes @0x%08X (+%d = 0x%02X, want 0x%02X), skip",
                     sTag, (unsigned)(uintptr_t)p, pChecks[i].nOffset,
                     (unsigned)p[pChecks[i].nOffset], (unsigned)pChecks[i].uValue);
            return 0;
        }
    }
    return p;
}

bool SkillGate_CaveAt(const char* sTag, void* pAddr,
                      const unsigned char* pOrig, size_t nOrig, void* pCave) {
    if (!pAddr) return false;
    if (memcmp(pAddr, pOrig, nOrig) != 0) {
        // [2026-09-23] 原来只报一句 "unexpected bytes", 定位不了是哪个字节 —— 于是出现
        //   "summon.gate 装不上但看不出原因"这种卡死(那次是 39 字节全量比对失败)。
        //   现在把【第一个不同字节】的位置/实际值/期望值一起打出来, 一次就能定案:
        //   若差异出现在 +0 就是特征码撞了别处; 出现在中段多为 IDB build 与实跑 exe 不同。
        const unsigned char* pA = (const unsigned char*)pAddr;
        size_t nBad = 0;
        while (nBad < nOrig && pA[nBad] == pOrig[nBad]) ++nBad;
        LOG_WARN("[SkillGate] %s: unexpected bytes @0x%08X, skip "
                 "(first diff @+%d: have 0x%02X want 0x%02X, len=%d)",
                 sTag, (unsigned)(uintptr_t)pAddr, (int)nBad,
                 nBad < nOrig ? (unsigned)pA[nBad] : 0u,
                 nBad < nOrig ? (unsigned)pOrig[nBad] : 0u, (int)nOrig);
        return false;
    }
    CodeCave((uintptr_t)pAddr, pCave, nOrig);
    LOG_INFO("[SkillGate] %s: cave @0x%08X", sTag, (unsigned)(uintptr_t)pAddr);
    return true;
}

// 注意: 本函数会 NOP 掉 pAddr 起的 nOrig 字节。调用方若要读这区域内的
//       立即数算跳转目标, 必须【在调用本函数之前】读完, 否则读到 0x90。
bool SkillGate_CheckTarget(const char* sTag, DWORD dwTgt) {
    unsigned char* pBase = (unsigned char*)GetModuleHandleA(NULL);
    if (!pBase) return true;                 // 拿不到基址就不校验(不阻塞安装)
    DWORD dwSize = 0;
    IMAGE_DOS_HEADER* pDos = (IMAGE_DOS_HEADER*)pBase;
    if (pDos->e_magic == IMAGE_DOS_SIGNATURE) {
        IMAGE_NT_HEADERS* pNt = (IMAGE_NT_HEADERS*)(pBase + pDos->e_lfanew);
        if (pNt->Signature == IMAGE_NT_SIGNATURE) {
            dwSize = pNt->OptionalHeader.SizeOfImage;
        }
    }
    if (dwSize == 0) return true;
    const DWORD dwLo = (DWORD)(uintptr_t)pBase;
    if (dwTgt < dwLo || dwTgt >= dwLo + dwSize) {
        LOG_WARN("[SkillGate] %s: target 0x%08X outside main module "
                 "(base=0x%08X size=0x%08X), skip install",
                 sTag, dwTgt, dwLo, dwSize);
        return false;
    }
    return true;
}

bool SkillGate_HookAt(const char* sTag, void* pAddr, void** ppTarget, void* pDetour) {
    if (!pAddr) return false;
    *ppTarget = pAddr;
    const bool ok = AttachHook(ppTarget, pDetour);
    if (ok) {
        LOG_INFO("[SkillGate] %s: detour @0x%08X", sTag, (unsigned)(uintptr_t)pAddr);
    } else {
        LOG_WARN("[SkillGate] %s: attach failed @0x%08X", sTag, (unsigned)(uintptr_t)pAddr);
    }
    return ok;
}

// 各子模块的安装入口 (每张表一个 .cpp)
void AttachSkillGateBoundJump();
void AttachSkillGateDoubleJump();
void AttachSkillGateSummon();
void AttachSkillGatePuppet();
void AttachSkillGatePuppetArt();   // L3 处理器: 召唤动作帧技能号重映射(4341006->3111002)
void AttachSkillGateRushMove();
void AttachSkillGatePrepareGate();
void AttachSkillGateFreeProbe();   // 诊断探针(纯日志, 不改行为)

void AttachSkillGateMod() {
    AttachSkillGateBoundJump();    // L3 处理器: BoundJump 技能 ID 白名单
    AttachSkillGateDoubleJump();   // L1 输入层: 双击跳跃 -> 二段跳
    AttachSkillGateSummon();       // L3 处理器: Summon 门禁+落点距离 (含 4341006 分身)
    AttachSkillGatePuppet();       // L3 处理器: 傀儡/召唤三处名单 (4341006)
    AttachSkillGatePuppetArt();    // L3 处理器: 傀儡动作帧重映射 (4341006 -> 3111002)
    AttachSkillGateRushMove();     // L4 攻击路径: 命中后前冲位移白名单
    AttachSkillGateDashMap();
    AttachSkillGatePrepareGate();  // L3 处理器 : 蓄力(Prepare)入口放行白名单
    AttachSkillGateFreeProbe();    // 诊断: 野 free 探针 (只在指针可疑时写日志)
}
