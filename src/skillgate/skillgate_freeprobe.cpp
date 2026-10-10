#include "pch.h"

#include <intrin.h>          // _AddressOfReturnAddress

#include "hook.h"

#include "skillgate.h"

// ============================================================
// [2026-09-23] FreeProbe -- "who deletes a pointer that is NOT a ZAlloc block?"
//
// ã€ä¸ºä»€ä¹ˆéœ€è¦å®ƒã€?
//   å‚€å„?4341006)æ–½æ”¾çž¬é—´é—ªé€€, ä¸‰æ¬¡ dump å®Œå…¨ä¸€è‡?
//     [FATAL] VEH: ACCESS_VIOLATION addr=0x004031FE(MapleStory.exe+0x31FE)
//             eipbytes = 8B 43 FC 85 C0 ...      (mov eax,[ebx-4])
//             ebx = 0x04F779C8   ecx = 0x00BF0B00
//   æŒ?IDB åæŸ¥:
//     ¡¤ ±ÀÀ£º¯Êý = ZAllocEx<ZAllocAnonSelector>::Free(void*)  @0x4031ED (eip=+0x11)
//       -> ËüÔÚ¶Á¿éÍ· [p-4] Ê± AV: ËµÃ÷ p ¸ù±¾²»ÊÇÕâ¸ö·ÖÅäÆ÷¸øµÄ¿é
//     Â· è°ƒç”¨è€?0x9F2522 = å®¢æˆ·ç«¯è‡ªå·±çš„ operator delete thunk:
//          0x9F2514  push dword ptr [esp+4]
//          0x9F2518  mov  ecx, offset ZAllocEx<ZAllocAnonSelector>::_s_alloc
//          0x9F251D  call ZAllocEx<ZAllocAnonSelector>::Free
//          (ç´§é‚»çš?0x9F2503 æ˜¯å®ƒçš?operator new)
//   => çœŸæ­£çš„ç—…å› æ˜¯ã€æŸå¤?delete äº†ä¸€ä¸ªä¸å±žäºŽè¯¥åˆ†é…å™¨çš„æŒ‡é’ˆã€?é‡ŽæŒ‡é’?é‡å¤é‡Šæ”¾)ã€?
//   è€?VEH çš„æ ˆæ‰«ææ‹¿ä¸åˆ?caller å¸?åªæ‰«åˆ?0x9F2522), æ‰€ä»¥è¦ç›´æŽ¥æŠ?delete thunk
//   æœ¬èº«æŒ‚èµ·æ? åœ?æŒ‡é’ˆå¯ç–‘"æ—¶è®°å½?caller ä¸ŽæŒ‡é’?â€”â€?è¿™æ ·æ—¥å¿—æžå°‘ä½†ç‚¹åç²¾ç¡®ã€?
//
// ã€åˆ¤æ®ã€‘ZAlloc å—åœ¨ p-4 å­?size, ä¸”è¯¥åœ°å€å¿…é¡»å¯è¯»; äºŽæ˜¯:
//   ä¸å¯è¯?/ æœªæäº?/ PAGE_NOACCESS|GUARD / size==0 / size > 64MB  => å¯ç–‘
//
// ã€å®ƒä¸æ”¹è¡Œä¸ºã€‘åª LOG_WARN, ç„¶åŽç…§å¸¸è½¬è°ƒåŽŸå‡½æ•°ã€?
// ============================================================

static constexpr bool kEnableFreeProbe = false;   // [2026-09-23] Í£ÓÃ: ÅÐ¾ÝÓÐ¼ÙÑôÐÔ, ÇÒÒÑ¹»ÓÃ(½áÂÛ: ÊÇ v83 ÕÙ»½Á´Â·²ÐÈ±, ²»ÊÇÄ³ÕÅ±í)

// å®¢æˆ·ç«?operator delete thunk:  void __thiscall(bool_t this=&_s_alloc, void* p)
typedef void (__thiscall* ClientDeleteFn)(void* pThis, void* p);

static ClientDeleteFn s_fnClientDelete = 0;

static bool LooksLikeZAllocBlock(void* p) {
    if (!p) return true;                                  // delete nullptr ºÏ·¨
    const uintptr_t u = (uintptr_t)p;
if (u < 0x00100000u || u >= 0x80000000u) return false;  // ÏÔÈ»²»ÊÇÓÃ»§ÇøÖ¸Õë
    if ((u & 3u) != 0) return false;                       // ZAlloc å?4 å­—èŠ‚å¯¹é½
    unsigned char* q = (unsigned char*)p - 4;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(q, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if ((mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) return false;
    const unsigned int nSize = *(const unsigned int*)q;    // ZAlloc ¿éÍ· = size
    return nSize != 0 && nSize <= (64u * 1024u * 1024u);
}

static void __fastcall ClientDelete_Hook(void* pThis, void* /*edx*/, void* p) {
    // ¡ï [2026-09-23 µÚ¶þ°æ] ÉÏÒ»°æÃ¿´Î¿ÉÒÉÊÍ·Å¶¼Ð´Ò»ÐÐ -> Ò»´Î¼ÓÔØË¢ÁË 2316 ÐÐ, ¶øÇÒ
    //   "caller ÊôÓÚÄÄ¸öÄ£¿é/ÄÄ¸ö RVA" »¹µÃ¿¿²Â DLL »ùÖ·(ÎÒµÚÒ»ÂÖ¾Í²Â´í¡¢°×ÅÜÒ»´Î)¡£
    //   ÏÖÔÚ: Ã¿¸ö caller Ö»±¨Ò»´Î, ²¢Ö±½ÓÓÃ VirtualQuery + GetModuleFileNameA ´ò³ö
    //   ¡¾Ä£¿éÃû + RVA¡¿, Ò»¾ä»°¾ÍÄÜ¶¨Î»µ½Ô´Âë(ÅäºÏ build/Release/Kaentake.map)¡£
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

    // ÌØÕ÷Âë: Ç°Ò»¸ö thunk µÄ retn 4 (C2 04 00) + operator delete thunk
    //   0x9F2503: FF 74 24 04 B9 00 0B BF 00 E8 54 0B A1 FF C2 04 00   (= operator new, Alloc@0x403065)
    //   0x9F2514: FF 74 24 04 B9 00 0B BF 00 E8 CB 0C A1 FF C2 04 00   (= operator delete, Free@0x4031ED)  <- ÒªÕâ¸ö
    //   ä¸¤ä¸ªå½¢çŠ¶å®Œå…¨ç›¸åŒ, åªæœ‰ call ç›®æ ‡ä¸åŒ; ç”?å‰é¢ç´§è·Ÿä¸Šä¸€ä¸?thunk çš?C2 04 00"å”¯ä¸€é”å®š delete é‚£ä¸ªã€?
    //   æ³¨æ„: åŒ¹é…ç‚¹ä»Ž C2 04 00 èµ·ç®—, æ‰€ä»?thunk èµ·ç‚¹æ˜?p+3, å„åç§»éƒ½ +3ã€?
    static const SkillGateByteCheck kChecks[] = {
        { 0, 0xC2 }, { 1, 0x04 }, { 2, 0x00 },
        { 3, 0xFF }, { 4, 0x74 }, { 5, 0x24 }, { 6, 0x04 }, { 7, 0xB9 },
        { 12, 0xE8 }, { 17, 0xC2 }, { 18, 0x04 }, { 19, 0x00 },
    };
    // B9 µÄÁ¢¼´ÊýÖ±½ÓÐ´³É×ÖÃæÖµ(&_s_alloc = 0x00BF0B00): ÉÏÒ»°æ°ÑËüµ±Í¨Åä,
    // ç»“æžœå‘½ä¸­åˆ°å¦ä¸€ä¸?delete thunk(0x79704D, +10 = 0x03)è¢?skipã€‚å­—é¢å€¼åŒ–å?
    // åªä¼šå‘½ä¸­ ZAlloc è¿™ä¸€ä¸? ä¸”å¤©ç„¶æŽ’é™¤å…¶ä»–åˆ†é…å™¨ã€?
    unsigned char* p = (unsigned char*)SkillGate_Find("freeprobe.delete",
        "C2 04 00 FF 74 24 04 B9 00 0B BF 00 E8 ?? ?? ?? ?? C2 04 00",
        kChecks, (int)(sizeof(kChecks) / sizeof(kChecks[0])));
    if (!p) return;
    p += 3;   // the anchor is the previous thunk's retn 4; p now = delete thunk entry

    // B9 µÄÁ¢¼´Êý±ØÐë¾ÍÊÇ ZAlloc µ¥Àý(&_s_alloc = ZALLOCEX °ó¶¨µÄ 0x00BF0B00),
    // å¦åˆ™è¯´æ˜Žæ’žåˆ°åˆ«çš„ delete/åˆ«çš„åˆ†é…å™?-> æ”¾å¼ƒå®‰è£…(ç»ä¸è¯¯æŒ‚)ã€?
    const unsigned int uAlloc = *(const unsigned int*)(p + 5);
    if (uAlloc != 0x00BF0B00u) {
        LOG_WARN("[FreeProbe] _s_alloc is 0x%08X (want 0x00BF0B00), skip", uAlloc);
        return;
    }

    SkillGate_HookAt("freeprobe.delete", p, (void**)&s_fnClientDelete,
                     CastHook(&ClientDelete_Hook));
}
