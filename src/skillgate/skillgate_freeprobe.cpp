#include "pch.h"

#include <intrin.h>          // _AddressOfReturnAddress

#include "hook.h"

#include "skillgate.h"

// ============================================================
// [2026-09-23] FreeProbe -- "who deletes a pointer that is NOT a ZAlloc block?"
//
// 【为什么需要它�?
//   傀�?4341006)施放瞬间闪退, 三次 dump 完全一�?
//     [FATAL] VEH: ACCESS_VIOLATION addr=0x004031FE(MapleStory.exe+0x31FE)
//             eipbytes = 8B 43 FC 85 C0 ...      (mov eax,[ebx-4])
//             ebx = 0x04F779C8   ecx = 0x00BF0B00
//   �?IDB 反查:
//     · 崩溃函数 = ZAllocEx<ZAllocAnonSelector>::Free(void*)  @0x4031ED (eip=+0x11)
//       -> 它在读块�?[p-4] �?AV: 说明 p 根本不是这个分配器给的块
//     · 调用�?0x9F2522 = 客户端自己的 operator delete thunk:
//          0x9F2514  push dword ptr [esp+4]
//          0x9F2518  mov  ecx, offset ZAllocEx<ZAllocAnonSelector>::_s_alloc
//          0x9F251D  call ZAllocEx<ZAllocAnonSelector>::Free
//          (紧邻�?0x9F2503 是它�?operator new)
//   => 真正的病因是【某�?delete 了一个不属于该分配器的指针�?野指�?重复释放)�?
//   �?VEH 的栈扫描拿不�?caller �?只扫�?0x9F2522), 所以要直接�?delete thunk
//   本身挂起�? �?指针可疑"时记�?caller 与指�?—�?这样日志极少但点名精确�?
//
// 【判据】ZAlloc 块在 p-4 �?size, 且该地址必须可读; 于是:
//   不可�?/ 未提�?/ PAGE_NOACCESS|GUARD / size==0 / size > 64MB  => 可疑
//
// 【它不改行为】只 LOG_WARN, 然后照常转调原函数�?
// ============================================================

static constexpr bool kEnableFreeProbe = false;   // [2026-09-23] ͣ��: �о��м�����, ���ѹ���(����: �� v83 �ٻ���·��ȱ, ����ĳ�ű�)

// 客户�?operator delete thunk:  void __thiscall(bool_t this=&_s_alloc, void* p)
typedef void (__thiscall* ClientDeleteFn)(void* pThis, void* p);

static ClientDeleteFn s_fnClientDelete = 0;

static bool LooksLikeZAllocBlock(void* p) {
    if (!p) return true;                                  // delete nullptr 合法
    const uintptr_t u = (uintptr_t)p;
    if (u < 0x00100000u || u >= 0x80000000u) return false; // 显然不是用户区指�?
    if ((u & 3u) != 0) return false;                       // ZAlloc �?4 字节对齐
    unsigned char* q = (unsigned char*)p - 4;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(q, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if ((mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) return false;
    const unsigned int nSize = *(const unsigned int*)q;    // ZAlloc 块头 = size
    return nSize != 0 && nSize <= (64u * 1024u * 1024u);
}

static void __fastcall ClientDelete_Hook(void* pThis, void* /*edx*/, void* p) {
    // �� [2026-09-23 �ڶ���] ��һ��ÿ�ο����ͷŶ�дһ�� -> һ�μ���ˢ�� 2316 ��, ����
    //   "caller �����ĸ�ģ��/�ĸ� RVA" ���ÿ��� DLL ��ַ(�ҵ�һ�־Ͳ´�������һ��)��
    //   ����: ÿ�� caller ֻ��һ��, ��ֱ���� VirtualQuery + GetModuleFileNameA ���
    //   ��ģ���� + RVA��, һ�仰���ܶ�λ��Դ��(��� build/Release/Kaentake.map)��
    if (kEnableFreeProbe && !LooksLikeZAllocBlock(p)) {
        void* pCaller = *reinterpret_cast<void**>(_AddressOfReturnAddress());
        static void* s_apSeen[16] = {};
        static int   s_nSeen = 0;
        bool bFirstTime = true;
        for (int i = 0; i < s_nSeen; ++i) {
            if (s_apSeen[i] == pCaller) { bFirstTime = false; break; }
        }
        if (bFirstTime && s_nSeen < 16) {
            s_apSeen[s_nSeen] = pCaller;
            ++s_nSeen;
            char szMod[MAX_PATH] = "?";
            uintptr_t uMod = 0;
            MEMORY_BASIC_INFORMATION mbi = {};
            if (VirtualQuery(pCaller, &mbi, sizeof(mbi)) && mbi.AllocationBase) {
                uMod = reinterpret_cast<uintptr_t>(mbi.AllocationBase);
                if (!GetModuleFileNameA(reinterpret_cast<HMODULE>(uMod), szMod, MAX_PATH)) {
                    szMod[0] = '?';
                    szMod[1] = 0;
                }
                char* pName = strrchr(szMod, '\\');
                if (pName) {
                    memmove(szMod, pName + 1, strlen(pName + 1) + 1);
                }
            }
            LOG_WARN("[FreeProbe] #%d first bad free: p=0x%08X caller=0x%08X (%s+0x%X)",
                     s_nSeen, (unsigned)(uintptr_t)p, (unsigned)(uintptr_t)pCaller,
                     szMod, (unsigned)((uintptr_t)pCaller - uMod));
        }
    }
    s_fnClientDelete(pThis, p);
}

void AttachSkillGateFreeProbe() {
    if (!kEnableFreeProbe) return;

    // 特征�? 前一�?thunk �?retn 4 (C2 04 00) + operator delete thunk
    //   0x9F2503: FF 74 24 04 B9 00 0B BF 00 E8 54 0B A1 FF C2 04 00   (= operator new, Alloc@0x403065)
    //   0x9F2514: FF 74 24 04 B9 00 0B BF 00 E8 CB 0C A1 FF C2 04 00   (= operator delete, Free@0x4031ED)  <- 要这�?
    //   两个形状完全相同, 只有 call 目标不同; �?前面紧跟上一�?thunk �?C2 04 00"唯一锁定 delete 那个�?
    //   注意: 匹配点从 C2 04 00 起算, 所�?thunk 起点�?p+3, 各偏移都 +3�?
    static const SkillGateByteCheck kChecks[] = {
        { 0, 0xC2 }, { 1, 0x04 }, { 2, 0x00 },
        { 3, 0xFF }, { 4, 0x74 }, { 5, 0x24 }, { 6, 0x04 }, { 7, 0xB9 },
        { 12, 0xE8 }, { 17, 0xC2 }, { 18, 0x04 }, { 19, 0x00 },
    };
    // B9 的立即数直接写成字面�?&_s_alloc = 0x00BF0B00): 上一版把它当通配,
    // 结果命中到另一�?delete thunk(0x79704D, +10 = 0x03)�?skip。字面值化�?
    // 只会命中 ZAlloc 这一�? 且天然排除其他分配器�?
    unsigned char* p = (unsigned char*)SkillGate_Find("freeprobe.delete",
        "C2 04 00 FF 74 24 04 B9 00 0B BF 00 E8 ?? ?? ?? ?? C2 04 00",
        kChecks, (int)(sizeof(kChecks) / sizeof(kChecks[0])));
    if (!p) return;
    p += 3;   // the anchor is the previous thunk's retn 4; p now = delete thunk entry

    // B9 的立即数必须就是 ZAlloc 单例(&_s_alloc = ZALLOCEX 绑定�?0x00BF0B00),
    // 否则说明撞到别的 delete/别的分配�?-> 放弃安装(绝不误挂)�?
    const unsigned int uAlloc = *(const unsigned int*)(p + 5);
    if (uAlloc != 0x00BF0B00u) {
        LOG_WARN("[FreeProbe] _s_alloc is 0x%08X (want 0x00BF0B00), skip", uAlloc);
        return;
    }

    SkillGate_HookAt("freeprobe.delete", p, (void**)&s_fnClientDelete,
                     CastHook(&ClientDelete_Hook));
}
