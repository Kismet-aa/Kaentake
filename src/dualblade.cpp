#include "pch.h"

#include "hook.h"

#include "SkillDispatchFix.h"   // 公共新技能施放路由（绕过硬编码分类）

#include "WzLib/IWzCanvas.h"   // IWzCanvasPtr

#include "wvs/util.h"

#include "dualblade_common.h"   // 双刀统一职业判断入口

#include "WzLib/IWzVector2D.h"        // get_rm / get_unknown

#include <cstring>   // strstr / memcpy

#include <cwchar>    // wcsstr

#include <intrin.h>   // _rotr / _ReturnAddress (ZSF DIAG)

// ---- [DualBlade two-hit] definitions --------------------------------------
// avatar.cpp CUser::Update_hook calls DB_RefreshDualAttackState() each frame; it
// recomputes "local player is dual blade && holding katara" into g_nDBTwoHit.
volatile int g_nDBTwoHit = 0;

void DB_RefreshDualAttackState() {
    g_nDBTwoHit = (DualBlade_IsDualBladeJob(DualBlade_GetCurrentJob()) && DualBlade_HasKatara()) ? 1 : 0;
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
void AttachDualBladeNormalAttack();   // fwd decl (defined below; PATCH H 双刀普攻二段)

void AttachDualBladeNormalAttack();  // fwd decl (defined below; 普攻两段攻击 cave)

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

    // 1转/2转

    RegisterSkillDispatch(4301001, kDispMelee);  // 三段刺击 tripleStab

    RegisterSkillDispatch(4301002, kDispBuff);   // 双刀加速 alert2

    RegisterSkillDispatch(4311001, kDispBuff);   // alert2

    RegisterSkillDispatch(4311002, kDispMelee);  // fatalBlow

    RegisterSkillDispatch(4311003, kDispMelee);  // slashStorm1

    // 3转

    RegisterSkillDispatch(4321001, kDispMelee);  // damage(weapon33)

    RegisterSkillDispatch(4321002, kDispMelee);  // tornadoRush

    RegisterSkillDispatch(4321003, kDispSummon); // flashBang + mob

    // 4转

    RegisterSkillDispatch(4331000, kDispMelee);  // bloodyStorm (weapon33)

    RegisterSkillDispatch(4331002, kDispBuff);   // alert

    RegisterSkillDispatch(4331003, kDispBuff);   // owlDead

    RegisterSkillDispatch(4331004, kDispMelee);  // upperStab

    RegisterSkillDispatch(4331005, kDispSummon); // flyingAssaulter + mob

    // 5转

    RegisterSkillDispatch(4341000, kDispBuff);   // alert3

    RegisterSkillDispatch(4341002, kDispMelee);  // finalCut

    RegisterSkillDispatch(4341003, kDispSummon); // monsterBombThrow + mob

    RegisterSkillDispatch(4341004, kDispMelee);  // suddenRaid

    RegisterSkillDispatch(4341005, kDispMelee);  // chainAttack

    RegisterSkillDispatch(4341006, kDispSummon); // summon

    RegisterSkillDispatch(4341007, kDispBuff);   // alert3

    RegisterSkillDispatch(4341008, kDispBuff);   // 英雄之意志（无动作，纯 buff）

}



void AttachDualBladeMod() {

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
    AttachDualBladeNormalAttack();   // PATCH H: 双刀普攻二段伤害（主刀+副刀双包，启动期挂载）

    RegisterDualBladeSkillDispatch();   // 双刀技能注册到公共施放路由（绕硬编码分类）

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

static DWORD kDualBladeCloneBack = 0;   // 0x615A6B (cave + 6)

static void* g_pRaceSelectWnd = nullptr; // 创建界面窗口实例(clone-aran cave 里 ebx=this)



__declspec(naked) void DualBlade_CloneAran_cave() {

    __asm {

        // --- record the race-select window instance (this=ebx) ---

        // 每次进入创建界面 OnCreate 都更新；RaceBtnDrawHook 用它识别创建界面按钮

        // （按钮 parent@+0x24 == g_pRaceSelectWnd），避免误伤区服/ESC 等同 id 按钮。

        mov dword ptr [g_pRaceSelectWnd], ebx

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

        push 27Bh                           // x = 635

        push 3ECh                           // id = 1004

        push ebx                            // parent

        call dword ptr [eax+20h]            // CCtrlButton::CreateCtrl (vtable slot 8)

        // 关键：覆盖 sub_4BFFFB 把 hit 矩形 (btn+0x5C/0x60) 写成 0 的结果——

        // 双刀 hit 矩形缩小到 130x144（与 65% 缩放后的图大小一致），这样:

        //   - hit 不超出画面 (x=670 + 130 = 800)

        //   - 图与 hit 大小匹配，不被裁

        //   - 不必再改任何原生按钮位置，4 个按钮 hit 矩形 (3 原生 200x222 + 双刀 130x144) 都 < 800

        mov dword ptr [esi+5Ch], 130         ; btn+0x5C = hit_w

        mov dword ptr [esi+60h], 144         ; btn+0x60 = hit_h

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

    if ((g_bWantDualBlade || g_bLastWasDualBlade) && path &&

        wcsstr(path, L"RaceSelect") && wcsstr(path, L"Animation") && wcsstr(path, L"Normal")) {

        wcscpy(localPath, path);

        wchar_t* p = wcsstr(localPath, L"Normal");

        if (p) {

            p[0] = L'd'; p[1] = L'u'; p[2] = L'a'; p[3] = L'l'; p[4] = L'd'; p[5] = L'e';

            path = localPath;

            LOG_INFO("[DualBlade] highlight -> dualde path");

        }

    }

    return g_pAnimCreate(a1, path, a3, a4, a5, a6, a7, a8, a9, a10);

}



void AttachDualBladeHighlight() {

    unsigned char* p = (unsigned char*)GetAddressByPatternQuiet(NULL, kHighlightPattern);

    unsigned char* pOn = (unsigned char*)GetAddressByPatternQuiet(NULL, kHighlightOnPattern);

    if (!p || !pOn) {

        LOG_WARN("[DualBlade] highlight pattern not found, dual-blade highlight skipped");

        return;

    }

    kHighlightBack = (DWORD)(p + 7);        // 0x6165AE (OFF-clear cave)

    CodeCave((uintptr_t)p, &DualBlade_Highlight_cave, 7);

    LOG_INFO("[DualBlade] highlight cave @0x%08X (back=%08X)",

             (uintptr_t)p, kHighlightBack);

    kHighlightOnBack = (DWORD)(pOn + 7);    // 0x616D95 (ON-draw cave)

    CodeCave((uintptr_t)pOn, &DualBlade_HighlightOn_cave, 7);

    LOG_INFO("[DualBlade] highlight-ON cave @0x%08X (back=%08X)",

             (uintptr_t)pOn, kHighlightOnBack);

    // race0/race2 highlight coords must follow the re-layout too: race0 button now

    // sits at x=0 (native highlight x=104) and race2 at x=300 (native x=511). These

    // are plain immediate patches (no CodeCave - race0/race2 never re-route for dual

    // blade). imm8 for race0 sits at site+3, imm32 for race2 at site+3 (verified

    // against bytes above; sigs unique in .text).

    unsigned char* pR0Off = (unsigned char*)GetAddressByPatternQuiet(NULL, kHighlightR0OffPattern);

    unsigned char* pR0On = (unsigned char*)GetAddressByPatternQuiet(NULL, kHighlightR0OnPattern);

    if (pR0Off && pR0On) {

        Patch1((uintptr_t)pR0Off + 3, 0x0F);   // x 104 -> 15

        Patch1((uintptr_t)pR0On + 3, 0x0F);   // x 104 -> 15

        LOG_INFO("[DualBlade] highlight race0 x->0 @0x%08X/0x%08X",

                 (uintptr_t)pR0Off, (uintptr_t)pR0On);

    } else {

        LOG_WARN("[DualBlade] highlight race0 pattern not found, race0 highlight not moved");

    }

    unsigned char* pR2Off = (unsigned char*)GetAddressByPatternQuiet(NULL, kHighlightR2OffPattern);

    unsigned char* pR2On = (unsigned char*)GetAddressByPatternQuiet(NULL, kHighlightR2OnPattern);

    if (pR2Off && pR2On) {

        Patch4((uintptr_t)pR2Off + 3, 355);    // x 511 -> 355

        Patch4((uintptr_t)pR2On + 3, 355);    // x 511 -> 355

        LOG_INFO("[DualBlade] highlight race2 x->300 @0x%08X/0x%08X",

                 (uintptr_t)pR2Off, (uintptr_t)pR2On);

    } else {

        LOG_WARN("[DualBlade] highlight race2 pattern not found, race2 highlight not moved");

    }

    // 双刀高亮引用用户自己的 WZ（RaceSelect/dualde/On|OffAnimation）。

    // sub_43E86F 是全局动画/文字创建入口，此处仅做路径字符串替换（不动渲染）。

    void* pAnim = GetAddressByPatternQuiet(NULL, kAnimCreatePattern);

    if (pAnim) {

        g_pAnimCreate = (AnimCreateFn)pAnim;

        AttachHook((void**)&g_pAnimCreate, CastHook(&AnimCreate_Hook));

        LOG_INFO("[DualBlade] anim-create hook (dual-blade highlight ref) @0x%08X",

                 (uintptr_t)pAnim);

    } else {

        LOG_WARN("[DualBlade] anim-create pattern not found, dual-blade highlight ref skipped");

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

    // 纯算术, 无指针解引用, 不需要 __try/__except.

    // SEH in a detour trampoline on the attack-cast path is unsafe

    // (crash at kaentake.dll+0x62C1A / 0x6517A), same rule as IsCorrectWeaponType_DualFix.

    if (itemID / 1000000 != 1) return 0;           // must be a weapon (1xxxxxx)

    const int wt = (itemID / 10000) % 100;          // item family

    if (wt == 34) return 34;                        // katara (134xxxx) valid

    if (wt < 30 || wt > 33 && (wt <= 36 || wt > 49)) return 0;

    return wt;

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





// --- PATCH E: get_random_melee_attack_action (0x766031) -----------------------

// int __cdecl get_random_melee_attack_action(int a1, int a2, char **a3, int a4, unsigned int a5)

//   a1=攻击速度等级(1-9), a2=weapon_type, a3=SKILLENTRY*, a4=LevelData, a5=random

// 动作表扩展(方案A)注入后，双刀技能走原生动作选择：

//   IsCorrectWeaponType(PATCH B 放行 43xxxx) -> IsActionAppointed(a3,a4)

//   -> GetRandomAppointedAction 读技能 WZ 的 action(tripleStab 等)

//   -> get_action_code_from_name(hook) 解析为专属动作码 162-194。

// 历史：旧实现直接 return 5(普通挥砍)绕过动作选择，代价是双刀技能无专属动作；

//       且动作码 0 非法(合法范围 5-27)，sub_96B3FB 内 imul/idiv 会除零闪退。

typedef int(__cdecl* fnGetRandomMeleeAction)(int a1, int a2, char** a3, int a4, unsigned int a5);

static fnGetRandomMeleeAction g_origGetRandomMeleeAction = nullptr;

// [2026-09-01] 双刀普攻走原生双刀挥砍码 stabD1/swingD1/swingD2 (146/147/148)，不替换影子码
//   (179/180/181 合成帧锚点为 0，会导致眼睛错位到脚)。帧数据由引擎从 WZ 真实加载。



extern "C" int GetDualSkillActionCode(int skillId);   // dualblade_action.cpp

extern "C" int DualBlade_GetNativeSwingCodes(int* pStab, int* pSwing1, int* pSwing2);  // dualblade_action.cpp



extern int g_dualActionBase;  // 双刀动作码基址(dualblade_action.cpp 运行时扫描确定, 落在 0-161)


// ============================================================
// PATCH H: 双刀普攻 = 主刀一段伤害 + 副刀一段伤害 (GMS095 还原, H2 双包方案)
//   玩家普攻真实入口 = CUserLocal::TryDoingMeleeAttack(this, SKILLENTRY*=0)，
//   由 HandleCtrlKeyDown(0x94e256) 调用。本 patch 在该入口拦截：
//     主刀: 走原生 TryDoingMeleeAttack(随机主刀挥砍码, 由 PATCH E 经原生 swingD 表给)，发 1 段伤害包；
//     副刀: 主刀成功后调度，g_nDualSubDelay ms 后由 CUserLocal::Update 驱动再发一次
//            (g_bDualSubSwing=true 时 PATCH E 返回 swingD2 副刀挥砍码)，发第 2 段伤害包。
//   两段伤害均由客户端按面板 PAD 计算(katara 仅加面板)，服务端按 2 个普攻包放行。
//   注意: NormalAttack_DualBlade_cave(行3256) 只改 field 脚本版 TryDoingNormalAttack 的
//         attackCount，不影响玩家普攻路径，与本 patch 不冲突。
// ============================================================
static bool g_bDualSubSwing    = false;   // true: PATCH E 返回副刀挥砍码(swingD2)
static bool g_bDualAtkPending  = false;   // 副刀攻击待发
static DWORD g_dwDualSubAtkTime = 0;     // 副刀触发时间戳(GetTickCount)
static void* g_pDualSubThis    = nullptr; // CUserLocal* (主刀攻击时捕获)
static int  g_nDualSubDelay    = 250;     // 主刀后间隔 ms (需 > 主刀挥砍动画锁定时长, 实测微调)


typedef int(__thiscall* fnTryDoingMeleeAttack)(void* pThis, const void* pSkill, int* a3, int a4, void* a5, LONG i, int* a1, void* StringW);
static fnTryDoingMeleeAttack g_origTryDoingMeleeAttack = nullptr;

static int __fastcall TryDoingMeleeAttack_DualFix(void* pThis, void* /*edx*/,
                                                   const void* pSkill, int* a3, int a4,
                                                   void* a5, LONG i, int* a1, void* StringW) {
    // a2==0 即普攻(无 SKILLENTRY)。副刀调用时已置 g_bDualSubSwing，跳过调度直接执行。
    if (pSkill == 0 && !g_bDualSubSwing) {
        if (DualBlade_IsDualBladeJob(DualBlade_GetCurrentJob()) && DualBlade_HasKatara()) {
            int r = g_origTryDoingMeleeAttack(pThis, pSkill, a3, a4, a5, i, a1, StringW);
            if (r >= 0) {   // 主刀成功才调度副刀
                g_pDualSubThis     = pThis;
                g_dwDualSubAtkTime = GetTickCount() + g_nDualSubDelay;
                g_bDualAtkPending  = true;
                LOG_INFO("[DualBlade] normal atk -> schedule sub (this=0x%08X, delay=%dms)", (uintptr_t)pThis, g_nDualSubDelay);
            }
            return r;
        }
    }
    return g_origTryDoingMeleeAttack(pThis, pSkill, a3, a4, a5, i, a1, StringW);
}


typedef void(__thiscall* fnCUserLocalUpdate)(void* pThis);
static fnCUserLocalUpdate g_origUpdate = nullptr;

static void __fastcall Update_DualFix(void* pThis, void* /*edx*/) {
    if (g_bDualAtkPending && GetTickCount() >= g_dwDualSubAtkTime) {
        g_bDualAtkPending = false;
        g_bDualSubSwing   = true;
        // 副刀攻击: 与 HandleCtrlKeyDown 普攻相同参数(SKILLENTRY*=0, 其余 0)
        g_origTryDoingMeleeAttack(g_pDualSubThis, 0, 0, 0, 0, 0, 0, 0);
        g_bDualSubSwing = false;
        LOG_INFO("[DualBlade] sub atk fired (this=0x%08X)", (uintptr_t)g_pDualSubThis);
    }
    g_origUpdate(pThis);
}


void AttachDualBladeNormalAttackDual() {
    if (!g_origTryDoingMeleeAttack) {
        void* pT = GetAddressByPatternQuiet(NULL,
            "B8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 81 EC 14 0C 00 00 53 56 33 F6 F6 05 CC F1 2B 00 01 57 8B D9");
        if (pT) {
            g_origTryDoingMeleeAttack = (fnTryDoingMeleeAttack)pT;
            AttachHook((void**)&g_origTryDoingMeleeAttack, CastHook(&TryDoingMeleeAttack_DualFix));
            LOG_INFO("[DualBlade] TryDoingMeleeAttack dual-hook @0x%08X", (uintptr_t)pT);
        } else {
            LOG_WARN("[DualBlade] TryDoingMeleeAttack pattern not found, PATCH H skipped");
        }
    }
    if (!g_origUpdate) {
        void* pU = GetAddressByPatternQuiet(NULL,
            "B8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 81 EC 90 07 00 00 A1 18 E7 2B 00 53 56 8B D9 57 8D 88 3C 20 00 00");
        if (pU) {
            g_origUpdate = (fnCUserLocalUpdate)pU;
            AttachHook((void**)&g_origUpdate, CastHook(&Update_DualFix));
            LOG_INFO("[DualBlade] CUserLocal::Update dual-hook @0x%08X", (uintptr_t)pU);
        } else {
            LOG_WARN("[DualBlade] CUserLocal::Update pattern not found, PATCH H scheduler skipped");
        }
    }
}


static int __cdecl GetRandomMeleeAction_DualFix(int a1, int a2, char** a3, int a4, unsigned int a5) {

    int skillId = 0;

    if (a3) skillId = *reinterpret_cast<int*>(a3);

    const bool bDual = DualBlade_IsDualBladeSkill(skillId);



    // [2026-09-02] 普攻(skillId==0 / a3==0)不再替换动作码 —— 完全交给 v83 原生。
    //   原生 get_random_melee_attack_action 按武器类型(主手短剑 type33 -> nAttack=1)
    //   取 type1 行 {5,6,7,16,17}; 引擎从 WZ 真实加载身体帧/脸锚点/头锚点,
    //   katara(134) 武器 img 自带身体动作。用户 WZ 完整 -> 不需要影子码/合成帧/任何兜底。
    // 历史(两条弯路, 均已废弃):
    //   ① 硬编码 146/147/148 当作 stabD1/swingD1/swingD2 —— 实为臆断; 实测 v83 动作表里
    //      这三个名字全是 0("native swingD codes: stabD1=0 swingD1=0 swingD2=0"),
    //      化身按该码找不到动作帧 -> "有伤害没动作"。
    //   ② 回退影子码 179/180/181 —— 帧由 FillDualBladeFrameArray 合成, 脸/头锚点填错
    //      -> "动作错误 眼睛乱飞"。
    //   两条路都是在替引擎造轮子, 现已全部撤除: 动作码 -> 动作名 -> WZ 帧, 全部原生。




    if (bDual) {

        char* e = (char*)a3;

        int* actArr = e ? *(int**)(e + 0x18) : nullptr;

        int actSize = actArr ? *(int*)((char*)actArr - 4) : 0;

        // [2026-08-28] SKILLENTRY action 数组空(非原生技能, 服务端同步未填) →

        // 用技能->动作码兜底映射, 让攻击技能走专属动画而非普通攻击.

        if (actSize <= 0) {

            int code = GetDualSkillActionCode(skillId);

            if (code > 0) {

                return code;

            }

        }

    }

    int ret = g_origGetRandomMeleeAction(a1, a2, a3, a4, a5);

    return ret;

}



// --- PATCH F: is_correct_normal_attack / is_correct_magic_attack -------------

// V83 基础攻击校验表(dword_BDAFD8, 只含 1-9)不含双刀专属动作码 162-194,

// SetAttackAction 用 is_correct_normal/magic_attack 校验 -> 拒绝 -> 播放不发生 -> 卡住.

// [2026-08-30] 改用 CodeCave 物理 patch(不再 Detours): 162-194 直接返回 1 放行.

// 命中地址: normal@0x7665B1(唯一调用者=SetAttackAction@0x92EDB2), magic@0x766525.

// prologue: normal = 55 8B EC FF 75 18 (跳回+6), magic = 55 8B EC 56 57 8B 7D 08 (跳回+8).

static DWORD g_dwICNBack = 0;

static DWORD g_dwICMBack = 0;

__declspec(naked) static void ICNBound_cave() {

    __asm {

        mov eax, [esp+0xC]      // a3 = nAction (cdecl: a1=[esp+4], a2=[esp+8], a3=[esp+C])

        cmp eax, [g_dualActionBase]

        jb  orig

        cmp eax, [g_dualActionBase+32]

        ja  orig

        mov eax, 1              // 放行 162-194

        ret                     // __cdecl caller 清理参数

    orig:

        push ebp

        mov ebp, esp

        push dword ptr [ebp+18h]

        jmp dword ptr [g_dwICNBack]

    }

}

__declspec(naked) static void ICMBound_cave() {

    __asm {

        mov eax, [esp+4]        // a1 = 动作码

        cmp eax, [g_dualActionBase]

        jb  orig

        cmp eax, [g_dualActionBase+32]

        ja  orig

        mov eax, 1              // 放行 162-194

        ret

    orig:

        push ebp

        mov ebp, esp

        push esi

        push edi

        mov edi, [ebp+8]

        jmp dword ptr [g_dwICMBack]

    }

}



// --- PATCH G: CActionMan::GetMeleeAttackRange (0x414440) ----------------------

// 客户端普攻锁定距离 = 主手武器映像 afterimage 表[动作码] 的命中矩形

// (GetMeleeAttackRange 内 *(WeaponAfterImage+16) + 48*nAction)。

// v83 的 arcRange 表只填充动作码 0-161 (GetWeaponAfterImage do-while v74<7776,

// 48*162=7776), 双刀专属动作码 162-194 不在表内 -> 越界读垃圾矩形。

// [2026-08-30] 正面实现: 162-194 查 DLL 双刀命中矩形影子表 g_dualHitRect

// (dualblade_action.cpp, 每动作码独立矩形, 默认值待 95 katara afterimage WZ 填充),

// 不再映射普通短剑挥砍(9), 不再填单一固定矩形. 日志反馈数据源状态.

// 调用约定: __thiscall (this, sAfterimageUOL, nAction, rc) = 1 this + 3 栈参,

// hook 必须声明 5 参 __fastcall (pThis, edx, sUOL, nAction, rc)。



// [2026-08-30] CodeCave 物理 patch(不再 Detours): 162-194 直接填默认矩形返回,

// 不调 GetWeaponAfterImage(避免读缺失的 katara WZ -> _com_issue_error 抛异常 -> SEH 错乱崩).

// 调用点后续 SetAttackAction 仍用原始 180 播双刀动画.

// [2026-09-02] 双刀普攻必须一并拦截原生动作码 146/147/148 (stabD1/swingD1/swingD2, v83 原生已知).
// 日志 [DualBladeAction] 未找到连续空闲原生槽, 兜底基址 162 -> "普攻码 146-148 走原生";
// 而 PATCH G cave 原先只拦 162-194, 146-148 落进 orig 走原生体 -> 原生体按 afterimage UOL 解析
// katara WZ(缺失) -> _com_issue_error(0xE06D7363) 抛异常 -> 闪退(本轮 crash_veh 复现:
// #02 004144E3 = GetMeleeAttackRange+0xA3 -> #01 004165AA -> _CxxThrowException).
// 修法: 双刀+katara 时对 146-148 一并拦截, 复用影子表同逻辑动作矩形
// (179 stabD1 / 180 swingD1 / 181 swingD2), 跳过会崩的原生体.
// 注意 146-148 也是其它职业的通用基础动作(dualblade_action.cpp: swingD1/swingD2/stabD1 禁止劫持),
// 故必须加 IsDualBladeKataraArmed() 守卫: 只有双刀+katara 才拦, 其余职业放行原生体.
static DWORD g_dwGMARBack    = 0;
static int   g_gmarDualArmed = 0;

extern "C" int  IsDualBladeKataraArmed();
extern "C" int* GetDualHitRectTable();

extern "C" void GMARBound_Log(int nAction) {

}

__declspec(naked) static void GMARBound_cave() {
    __asm {
        mov eax, [esp+8]                // nAction (thiscall: this=ecx, [esp+4]=sUOL, [esp+8]=nAction, [esp+0xC]=rc)

        cmp eax, [g_dualActionBase]     // 162
        jb  chk_native
        cmp eax, [g_dualActionBase+32]  // 194
        ja  chk_native

        // 162-194: 双刀影子动作码 -> 查影子命中矩形表(每码独立)
        pushad
        push eax
        call GMARBound_Log
        add esp, 4
        popad
        mov eax, [esp+8]                // nAction
        sub eax, [g_dualActionBase]     // idx = nAction - 162
        jmp fill

    chk_native:
        // 双刀普攻原生码 146/147/148: 仅双刀+katara 拦截(此时原生体会解析缺失的 katara WZ 而崩).
        cmp eax, 146
        jb  orig
        cmp eax, 148
        ja  orig
        pushad
        call IsDualBladeKataraArmed
        mov dword ptr [g_gmarDualArmed], eax
        popad
        cmp dword ptr [g_gmarDualArmed], 0
        je  orig
        mov eax, [esp+8]                // nAction
        sub eax, 146
        add eax, 179                    // 影子表 stabD1 动作码(179), swingD1=180, swingD2=181
        sub eax, [g_dualActionBase]     // -> 影子表下标 (162 -> 17/18/19)

    fill:
        mov ecx, [esp+0xC]              // rc
        push ecx
        imul eax, eax, 16               // idx * sizeof(DualHitRect{int l,t,r,b})
        push eax
        call GetDualHitRectTable
        pop edx                         // offset
        add eax, edx                    // &rect
        pop ecx                         // rc
        mov edx, [eax]
        mov [ecx], edx
        mov edx, [eax+4]
        mov [ecx+4], edx
        mov edx, [eax+8]
        mov [ecx+8], edx
        mov edx, [eax+12]
        mov [ecx+12], edx
        ret 0xC                         // __thiscall: 清理 3 栈参 (sUOL/nAction/rc)

    orig:
        mov eax, 0A7783Ch               // 重放原 prologue: mov eax, 0xA7783C
        jmp dword ptr [g_dwGMARBack]
    }
}




// [2026-08-30] DIAG: SetAttackAction 入口日志(162-194) — 确认动画播放前崩溃.

static DWORD g_dwSAABack = 0;

extern "C" void SAABound_Log(int nAction) {

    

}

__declspec(naked) static void SAABound_cave() {

    __asm {

        mov eax, [esp+4]        // a2 = nAction (thiscall: a2=[esp+4])

        cmp eax, [g_dualActionBase]

        jb  orig

        cmp eax, [g_dualActionBase+32]

        ja  orig

        pushad

        push eax                // nAction

        call SAABound_Log

        add esp, 4

        popad

    orig:

        mov eax, 0ADB788h       // 重放原 prologue: mov eax, offset loc_ADB788

        jmp dword ptr [g_dwSAABack]

    }

}



// [2026-08-30 → 2026-09-02] GetWeaponAfterImage@0x40AC78 Detours 钩子(原 CodeCave 设计已废弃).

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
static void*             g_pSafeAfterimage         = nullptr;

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

static void* __fastcall GetWeaponAfterImage_DualFix(void* pThis, void* /*edx*/, void* arg1) {
    // 双刀持 katara 且已有合法缓存: 直接复用主手短剑 afterimage, 跳过原生(避免 katara 缺失 WZ 再崩).
    // 返回合法 dagger afterimage 而非 0 —— 实测返回 0 会让 SetAttackAction 攻击初始化中止(没动作没伤害).
    if (g_pSafeAfterimage && IsDualBladeKataraArmed()) {
        static volatile bool s_logged = false;
        if (!s_logged) { s_logged = true; LOG_INFO("[DualBlade][WA] katara 普攻 -> 复用缓存合法 afterimage 0x%08X (绕过缺失 WZ)", (DWORD)(DWORD_PTR)g_pSafeAfterimage); }
        return g_pSafeAfterimage;
    }
    // 其它情况(非双刀 / 缓存未就绪): 调原生; 成功则缓存(主手短剑 afterimage 在 avatar 初始化时即算好).
    // 原生对 katara 缺失 WZ 会 AV/抛异常 -> 由 SafeCall 捕获返回空, 不污染 SEH 链.
    void* p = SafeCallGetWeaponAfterImage(pThis, arg1);
    if (p) g_pSafeAfterimage = p;   // 缓存最近一次合法 afterimage(含主手短剑)
    return p;
}



// [2026-08-30] sub_764AFE@0x764AFE 技能等级查询兜底(CodeCave).

// sub_764795(攻击速度/武器判定) 对 wt=33 调 sub_764AFE(0x401640=4200000)

// -> GetSkillLevel -> CSkillInfo::GetSkill -> Skill.wz 读取.

// 若 Skill.wz 缺 4200000 或数据损坏, 查询过程 CANVAS.DLL 崩(本次闪退根因,

// crash_veh: TryDoingMeleeAttack 0x950F16 -> CANVAS.DLL, 野 EIP 0x1B2).

// 兜底: a2==0x401640 时直接返回 0(跳过 Skill.wz 查询), 其它技能 ID 走原生.

// prologue: push ebp/mov ebp,esp/push ecx/mov ecx,dword_BE78DC (10字节) -> 跳回 pSLG+10 = 0x764B08.

//   ★ 2016-08-30 crash_veh 铁证: 原代码 pSLG+6(0x764B04) 落在 mov ecx 指令中间,

//     残留字节 DC 78 BE 00 被当指令执行 -> fdivr [eax-66] -> 访问野地址 AV 闪退.

//     非 4200000 参数调用(进游戏读技能数据)必崩, 4200000 走 skip 分支不触发.

static DWORD g_dwSkillLevelGuardBack = 0;

extern "C" void SkillLevelGuard_Log() {

    static volatile bool s_logged = false;

    if (!s_logged) {

        s_logged = true;

        

    }

}

__declspec(naked) static void SkillLevelGuard_cave() {

    __asm {

        mov eax, [esp+8]            // a2 = skillId (cdecl: [esp+4]=a1, [esp+8]=a2, [esp+C]=a3)

        cmp eax, 401640h            // 0x401640 = 4200000 (狂剑士技能, 客户端 Skill.wz 数据异常)

        jne orig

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



static int __fastcall RegisterAfterimage_DualFix(void* pThis, void* /*edx*/, int a2, int a3, int a4, void* a5, int a6, int a7) {

    // [2026-08-30] 关键修复: 不再把 162-194 映射到 9.

    // 映射到 9 会让 CUser::Update -> CreateAfterimageLayer(9) 走正常路径

    // (9<162, AfterimageBound_cave 不跳过) -> 读残影层/GetWeaponAfterImage

    // -> katara WZ 缺失时 _com_issue_error 抛异常 -> SEH 错乱 -> kaentake.dll 崩

    // (crash_veh MSVC_CPP_EXCEPTION + kaentake.dll+0x6788A).

    // 保持 162-194 原样 -> CreateAfterimageLayer(>=162) -> AfterimageBound_cave 跳过 -> 安全.

    if (a4 >= 162 && a4 <= 194) {

        

    }

    return g_origRegisterAfterimage(pThis, a2, a3, a4, a5, a6, a7);

}



// ============================================================

// PATCH H: attack-speed table out-of-range guard.

// Dual-blade action codes 162-194 index the attack-speed table (0xbec620,

// runtime-filled for 0-161 only): entry = table + code*24 -> 179*24 is

// out of range -> entry bytes are all zero ->

// `imul eax,[entry+0x10]; cdq; idiv [entry+0xC]` divides by zero

// (crash_veh DIVIDE_BY_ZERO @0x9517E1, the source of the SEH-thunk storm).

// v83 has 4 identical divide sites, patched by signature:

//   edi: 0F AF 47 10 99 F7 7F 0C  @0x9517DC(TryDoingMeleeAttack)/0x96B689/0x96D557

//   ecx: 0F AF 41 10 99 F7 79 0C  @0x9576A5(TryDoingNormalAttack)

// Fix: when divisor==0 fall back to the normal dagger swing (action 9) speed

// entry; the dual-blade animation (179/180/181) is preserved.

static DWORD g_attackParamTableBase = 0;



static int __fastcall AttackSpeedEntry_Fix(int entry) {

    if (entry != 0 && g_attackParamTableBase &&

        *(volatile int*)(entry + 0xC) == 0) {

        // [2026-08-30] 影子表已为双刀动作填非0速度(+0xC 除数). 此路径仅当

        // 影子表数据缺失/未初始化时兜底, 并反馈数据源状态.

        

        return (int)(g_attackParamTableBase + 9 * 24);  // normal dagger swing (9)

    }

    return entry;

}



static DWORD g_ediDivBack1 = 0;

__declspec(naked) static void AttackSpeedDivFix_Edi1() {

    __asm {

        push eax

        mov ecx, edi

        call AttackSpeedEntry_Fix

        mov edi, eax

        pop eax

        imul eax, dword ptr [edi + 0x10]

        cdq

        idiv dword ptr [edi + 0xC]

        jmp dword ptr [g_ediDivBack1]

    }

}



static DWORD g_ediDivBack2 = 0;

__declspec(naked) static void AttackSpeedDivFix_Edi2() {

    __asm {

        push eax

        mov ecx, edi

        call AttackSpeedEntry_Fix

        mov edi, eax

        pop eax

        imul eax, dword ptr [edi + 0x10]

        cdq

        idiv dword ptr [edi + 0xC]

        jmp dword ptr [g_ediDivBack2]

    }

}



static DWORD g_ediDivBack3 = 0;

__declspec(naked) static void AttackSpeedDivFix_Edi3() {

    __asm {

        push eax

        mov ecx, edi

        call AttackSpeedEntry_Fix

        mov edi, eax

        pop eax

        imul eax, dword ptr [edi + 0x10]

        cdq

        idiv dword ptr [edi + 0xC]

        jmp dword ptr [g_ediDivBack3]

    }

}



static DWORD g_ecxDivBack1 = 0;

__declspec(naked) static void AttackSpeedDivFix_Ecx1() {

    __asm {

        push eax

        call AttackSpeedEntry_Fix   // ecx already holds the entry (__fastcall)

        mov ecx, eax

        pop eax

        imul eax, dword ptr [ecx + 0x10]

        cdq

        idiv dword ptr [ecx + 0xC]

        jmp dword ptr [g_ecxDivBack1]

    }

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

    // --- PATCH E: get_random_melee_attack_action (0x766031) ---

    static const char* kGRMAPattern = "55 8B EC 56 57 8B 7D 08 83 FF 01 7C 71 83 FF 09 7F 6C 8B 75 10 85 F6 74";

    void* pGRMA = GetAddressByPatternQuiet(NULL, kGRMAPattern);

    if (!pGRMA) { LOG_WARN("[DualBlade] get_random_melee_action pattern not found, PATCH E skipped"); }

    else {

        g_origGetRandomMeleeAction = (fnGetRandomMeleeAction)pGRMA;

        AttachHook((void**)&g_origGetRandomMeleeAction, CastHook(&GetRandomMeleeAction_DualFix));

    }



    // --- PATCH F: is_correct_normal/magic_attack (CodeCave 物理 patch, 162-194 放行) ---

    static const char* kICNAPattern = "55 8B EC FF 75 18 FF 75 14 FF 75 10 FF 75 0C FF 75 08 E8";

    unsigned char* pICNA = (unsigned char*)GetAddressByPatternQuiet(NULL, kICNAPattern);

    if (!pICNA) { LOG_WARN("[DualBlade] is_correct_normal_attack pattern not found, PATCH F(normal) skipped"); }

    else {

        g_dwICNBack = (DWORD)(DWORD_PTR)(pICNA + 6);

        CodeCave(pICNA, &ICNBound_cave, 6);

        if (*(unsigned char*)pICNA != 0xE9) { PatchJmp(pICNA, &ICNBound_cave); LOG_WARN("[DualBlade] PATCH F(normal) was NOT jmp, re-patched"); }

        LOG_INFO("[DualBlade] PATCH F normal cave @0x%08X (back=%X)", (DWORD)(DWORD_PTR)pICNA, g_dwICNBack);

    }

    static const char* kICMAPattern = "55 8B EC 56 57 8B 7D 08 83 FF 01 7C 74 83 FF 09 7F 6F";

    unsigned char* pICMA = (unsigned char*)GetAddressByPatternQuiet(NULL, kICMAPattern);

    if (!pICMA) { LOG_WARN("[DualBlade] is_correct_magic_attack pattern not found, PATCH F(magic) skipped"); }

    else {

        g_dwICMBack = (DWORD)(DWORD_PTR)(pICMA + 8);

        CodeCave(pICMA, &ICMBound_cave, 8);

        if (*(unsigned char*)pICMA != 0xE9) { PatchJmp(pICMA, &ICMBound_cave); LOG_WARN("[DualBlade] PATCH F(magic) was NOT jmp, re-patched"); }

        LOG_INFO("[DualBlade] PATCH F magic cave @0x%08X (back=%X)", (DWORD)(DWORD_PTR)pICMA, g_dwICMBack);

    }



    // --- PATCH G: GetMeleeAttackRange (CodeCave 物理 patch, 162-194 -> nAction=9) ---

    // 双刀专属动作码 162-194 不在 arcRange 表(仅0-161) -> 越界读垃圾命中框,

    // 栈上 nAction 替换为 9(普通短剑挥砍矩形), 调用点 SetAttackAction 仍用原始 180.

    static const char* kGMARPattern = "B8 3C 78 A7 00 E8 4E C7 64 00 53 56 57 8B D9";

    unsigned char* pGMAR = (unsigned char*)GetAddressByPatternQuiet(NULL, kGMARPattern);

    if (!pGMAR) { LOG_WARN("[DualBlade] GetMeleeAttackRange pattern not found, PATCH G skipped"); }

    else {
        // [2026-09-02] 用户定线: 不干预命中框, 走原生(用户 WZ 完整)。
        //   GetMeleeAttackRange 原生体按 afterimage UOL 读 WZ 算矩形, 不再短路。
        //   旧行为(拦 162-194 / 146-148 并填 g_dualHitRect 影子矩形)已废弃 ——
        //   那是拿手工矩形替引擎造轮子, 且会连带跳过原生体的正常初始化。
        LOG_INFO("[DualBlade] PATCH G disabled (原生命中框, 不做矩形兜底) @0x%08X", (DWORD)(DWORD_PTR)pGMAR);
    }




    // [2026-09-02] GetWeaponAfterImage 双刀+katara 兜底(Detours 钩子, 见 GetWeaponAfterImage_DualFix):
    // 双刀+katara 普攻时直接返回已缓存的合法 afterimage 指针, 绕过 katara 缺失 WZ 读取导致的 _com_issue_error.
    static const char* kWAPattern = "B8 10 63 A7 00 E8 ?? ?? ?? ?? 81 EC F0 00 00 00 53 56 57 8B F1";

    unsigned char* pWA = (unsigned char*)GetAddressByPatternQuiet(NULL, kWAPattern);

    if (!pWA) {
        LOG_WARN("[DualBlade] GetWeaponAfterImage pattern not found (WA guard 已废弃, 无影响)");
    } else {
        // [2026-09-02] 用户定线: 不干预, 原生读 WZ(用户 WZ 完整, 含 katara afterimage)。
        //   旧 WA 守卫(双刀+katara 时复用主手 afterimage 以绕过"缺失 WZ")是对未证实假设的
        //   兜底 —— 当初的 AV@0x40B32E 实为**我们自己把首参当整数改成 33** 造成的,
        //   并非 WZ 缺失。现已全部撤除, 交给原生。
        LOG_INFO("[DualBlade] PATCH WA disabled (原生 afterimage, 不做兜底) @0x%08X", (DWORD)(DWORD_PTR)pWA);
    }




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



    // [2026-08-30] DIAG: SetAttackAction 入口 cave(162-194 日志) — 定位动画播放前崩溃

    static const char* kSAAPattern = "B8 88 B7 AD 00 E8 ?? ?? ?? ?? 53 56 8B F1 57";

    unsigned char* pSAA = (unsigned char*)GetAddressByPatternQuiet(NULL, kSAAPattern);

    if (!pSAA) { LOG_WARN("[DualBlade] SetAttackAction pattern not found, DIAG skipped"); }

    else {

        g_dwSAABack = (DWORD)(DWORD_PTR)(pSAA + 5);

        CodeCave(pSAA, &SAABound_cave, 5);

        if (*(unsigned char*)pSAA != 0xE9) { PatchJmp(pSAA, &SAABound_cave); }

        LOG_INFO("[DualBlade] SetAttackAction cave @0x%08X (back=%X)", (DWORD)(DWORD_PTR)pSAA, g_dwSAABack);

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



    // --- PATCH H: attack-speed table out-of-range guard (dual codes 162-194) ---

    {

        void* pLea = GetAddressByPatternQuiet(NULL, "8D 04 C5 20 C6 BE 00");

        if (!pLea) pLea = GetAddressByPatternQuiet(NULL, "8D 3C C5 20 C6 BE 00");

        if (!pLea) pLea = GetAddressByPatternQuiet(NULL, "8D 34 C5 20 C6 BE 00");

        if (pLea) g_attackParamTableBase = *(DWORD*)((BYTE*)pLea + 3);

        HMODULE hMain = GetModuleHandleA(NULL);

        IMAGE_DOS_HEADER* pDos = (IMAGE_DOS_HEADER*)hMain;

        IMAGE_NT_HEADERS* pNt = (IMAGE_NT_HEADERS*)((BYTE*)hMain + pDos->e_lfanew);

        DWORD dwBase = (DWORD)hMain;

        DWORD dwEnd = dwBase + pNt->OptionalHeader.SizeOfImage;

        static const unsigned char kEdiDiv[8] = {0x0F, 0xAF, 0x47, 0x10, 0x99, 0xF7, 0x7F, 0x0C};

        static const unsigned char kEcxDiv[8] = {0x0F, 0xAF, 0x41, 0x10, 0x99, 0xF7, 0x79, 0x0C};

        // [2026-08-30] 归属校验: IDA (v83.i64, Angel.exe 同 build) 实测这两个特征码在整个

        // 主模块恰好命中 3 处 (0x9517DC TryDoingMeleeAttack / 0x96B689 / 0x96D557) 和 1 处

        // (0x9576A5 TryDoingNormalAttack). 先全量计数再 patch: 计数与预期不符说明换端/

        // 重打包后特征码不再唯一, 此时仍按原逻辑保功能(不 patch 会除零崩), 但打 ERROR

        // 明确告警, 避免换端后静默误 patch 无关代码.

        const int kExpectEdi = 3, kExpectEcx = 1;

        int nEdiTotal = 0, nEcxTotal = 0;

        DWORD vScan = dwBase;

        while ((vScan = FindBytesVa(vScan, dwEnd, kEdiDiv, sizeof(kEdiDiv))) != 0) { nEdiTotal++; vScan += 8; }

        vScan = dwBase;

        while ((vScan = FindBytesVa(vScan, dwEnd, kEcxDiv, sizeof(kEcxDiv))) != 0) { nEcxTotal++; vScan += 8; }

        int nEdi = 0;

        DWORD va = dwBase;

        while (nEdi < 3) {

            va = FindBytesVa(va, dwEnd, kEdiDiv, sizeof(kEdiDiv));

            if (!va) break;

            nEdi++;

            if (nEdi == 1) { g_ediDivBack1 = va + 8; PatchJmp((BYTE*)va, AttackSpeedDivFix_Edi1); }

            else if (nEdi == 2) { g_ediDivBack2 = va + 8; PatchJmp((BYTE*)va, AttackSpeedDivFix_Edi2); }

            else { g_ediDivBack3 = va + 8; PatchJmp((BYTE*)va, AttackSpeedDivFix_Edi3); }

            va += 8;

        }

        DWORD vaE = FindBytesVa(dwBase, dwEnd, kEcxDiv, sizeof(kEcxDiv));

        if (vaE) { g_ecxDivBack1 = vaE + 8; PatchJmp((BYTE*)vaE, AttackSpeedDivFix_Ecx1); }

        if (nEdiTotal != kExpectEdi || nEcxTotal != kExpectEcx) {

            LOG_ERROR("[DualBlade][PATCH H] signature match count mismatch: expected edi=%d ecx=%d, got edi=%d ecx=%d "

                      "(patched first N sites anyway; VERIFY they belong to attack-speed code)",

                      kExpectEdi, kExpectEcx, nEdiTotal, nEcxTotal);

        } else {

            LOG_INFO("[DualBlade][PATCH H] attack-table base=0x%08X edi=%d ecx=%d (sig verified: %d/%d sites)",

                     g_attackParamTableBase, nEdi, vaE ? 1 : 0, nEdiTotal, nEcxTotal);

        }

    }





    LOG_INFO("[DualBlade] weapon-fix hooks installed (gwt=%p icwt=%p grma=%p gmar=%p)",

             pGWT, pICWT, pGRMA, pGMAR);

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

static const int kRaceScalePct    = 80;   // 等比缩放百分比

static const int kRaceBtnW        = 200 * kRaceScalePct / 100;  // 160

static const int kRaceBtnH        = 222 * kRaceScalePct / 100;  // 177

static const int kRaceCount       = 4;    // 骑士/冒险家/阿兰/双刀

static const int kRaceLeftMargin  = 15;   // 画布左边距

static const int kRaceGap         = 10;   // 按钮间距

static const int kRaceNewY        = 79;   // 按钮顶部 y（对齐原生）

// x_i = kRaceLeftMargin + i*(kRaceBtnW+kRaceGap) => {15,185,355,525}

static const int kRaceNewX[kRaceCount] = {

    kRaceLeftMargin,

    kRaceLeftMargin + (kRaceBtnW + kRaceGap),

    kRaceLeftMargin + 2 * (kRaceBtnW + kRaceGap),

    kRaceLeftMargin + 3 * (kRaceBtnW + kRaceGap),

};



// 双刀创建按钮（id 1004）独立 art（方案 A）：默认按钮克隆自战神（aran/BtAran），

// 图是阿兰的。要给双刀换独立图，把 kDualBladeBtnArtRoot 改成客户端

// Data/UI/Login.img（HaSuite 编辑）里新增的节点根路径，结构仿照 aran/BtAran：

//   RaceSelect/dualde/BtDualBlade/

//     normal/0  mouseOver/0  pressed/0  disabled/0  keyFocused/0

// 绘制时按按钮当前状态（this[13]: 0=normal..4=keyFocused）与帧号（this[14]）

// 取对应 canvas；加载不到任何图就回退按钮自带的战神图。只影响 id==1004。

static const wchar_t* kDualBladeBtnArtRoot =

    L"UI/Login.img/RaceSelect/DualBlade/BtDualBlade";   // 改成你的实际节点路径



static const wchar_t* kDualBladeBtnStates[5] = {

    L"normal", L"pressed", L"disabled", L"mouseOver", L"keyFocused"

};



// 从双刀独立 art 根节点按当前状态/帧号加载 canvas；失败返回空。

static IWzCanvasPtr LoadDualBladeBtnFrame(void* self) {

    int state = *(int*)((char*)self + 0x34);   // this[13]

    int frame = *(int*)((char*)self + 0x38);   // this[14]

    if (state < 0 || state > 4) state = 0;

    if (frame < 0) frame = 0;

    wchar_t path[256];

    _snwprintf_s(path, _countof(path), _TRUNCATE,

                 L"%s/%s/%d", kDualBladeBtnArtRoot, kDualBladeBtnStates[state], frame);

    try {

        return get_unknown(get_rm()->GetObjectA(const_cast<wchar_t*>(path)));

    } catch (...) {

        return IWzCanvasPtr();

    }

}



typedef int (__thiscall* RaceBtnDrawFn)(void* self, int x, int y, int a4);

typedef void (__thiscall* CCtrlGetCanvasFn)(void* self, IWzCanvas** ret, int a2);

typedef void (__thiscall* GetBtnFrameFn)(void* self, IWzCanvas** ret);



static RaceBtnDrawFn g_origRaceBtnDraw = nullptr;

static CCtrlGetCanvasFn g_pBtnGetCanvas = nullptr;

static GetBtnFrameFn g_pBtnGetFrame = nullptr;



int __fastcall RaceBtnDrawHook(void* self, void* /*edx*/, int x, int y, int a4) {

    if (!g_pBtnGetCanvas || !g_pBtnGetFrame)

        return g_origRaceBtnDraw(self, x, y, a4);

    int id = *(int*)((char*)self + 0x14);

    // 只处理创建界面（CUINewCharRaceSelect）的 4 个种族按钮：id 1000/1001/1002/1004。

    // 1003 是"下一步"按钮（RaceSelect/btSelect），不参与并排。

    if (id != 1000 && id != 1001 && id != 1002 && id != 1004)

        return g_origRaceBtnDraw(self, x, y, a4);

    // 父窗口必须是创建界面窗口：按钮的 parent 指针由 CWnd 创建时写在 self+0x24

    // （sub_4DFBFE: *(this+9)=a2，a2=CreateCtrl 的 parent 参数）。clone-aran cave

    // 每次创建界面 OnCreate 时把窗口实例记录到 g_pRaceSelectWnd。

    // 区服 UI / ESC 菜单等同 id 按钮的 parent 是别的窗口，绝不误伤。

    // 之前 y==0 / UOL 过滤均不可靠：区服按钮绘制 y 也是 0；UOL（self+0x84）

    // 在加载 canvas 后会被清空，绘制时是 NULL（实测铁证）。

    void* parent = *(void**)((char*)self + 0x24);

    if (parent != g_pRaceSelectWnd)

        return g_origRaceBtnDraw(self, x, y, a4);



    // 使用统一布局表：id 1000/1001/1002/1004 -> race0/1/2/3 -> kRaceNewX[idx]。

    // 边界设计：80% 后按钮 kRaceBtnW x kRaceBtnH，等距排开，完整落在 700 画布内。

    int idx = (id == 1004) ? (kRaceCount - 1) : (id - 1000);

    int newX = kRaceNewX[idx];

    IWzVector2D* pv = *(IWzVector2D**)((char*)self + 0x18);

    if (pv) { pv->put_rx(newX); pv->put_ry(y); }

    // hit 区与缩放后图尺寸一致 (80% of ~200x222 -> 160x177)，等距不重叠。

    *(int*)((char*)self + 0x5C) = kRaceBtnW;   // white-backdrop flag + hit w

    *(int*)((char*)self + 0x60) = kRaceBtnH;   // hit h

    *(int*)((char*)self + 0x1C) = kRaceBtnW;   // size w (hit test + backdrop)

    *(int*)((char*)self + 0x20) = kRaceBtnH;   // size h



    IWzCanvas* pDst = nullptr;

    IWzCanvas* pSrc = nullptr;

    g_pBtnGetCanvas(self, &pDst, 0);

    // 双刀（id 1004）优先用独立 art（kDualBladeBtnArtRoot），失败回退按钮自带图（克隆战神图）。

    IWzCanvasPtr dualArt;

    if (id == 1004)

        dualArt = LoadDualBladeBtnFrame(self);

    if (dualArt)

        pSrc = dualArt.GetInterfacePtr();

    else

        g_pBtnGetFrame(self, &pSrc);

    if (!pDst || !pSrc)

        return g_origRaceBtnDraw(self, x, y, a4);

    IWzCanvasPtr dst(pDst);

    IWzCanvasPtr src(pSrc);

    try {

        // 原生逻辑：this[23]（btn+0x5C）非零时先画白色底。

        if (*(int*)((char*)self + 0x5C)) {

            int w = *(int*)((char*)self + 0x1C);

            int h = *(int*)((char*)self + 0x20);

            dst->DrawRectangle(newX, y, w, h, 0xFFFFFF);

        }

        int sw = src->Getwidth();

        int sh = src->Getheight();

        int dw = sw * kRaceScalePct / 100;

        int dh = sh * kRaceScalePct / 100;

        if (dw > 0 && dh > 0) {

            // 边界设计：CopyEx 起点 = 按钮左上角 (newX, y)，不做中心偏移，

            // 保证完整矩形落在 700 画布内（原 hack 用中心偏移导致越界被裁）。

            dst->CopyEx(newX, y, src,

                        CANVAS_ALPHATYPE::CA_OVERWRITE, dw, dh, 0, 0, sw, sh,

                        Ztl_variant_t());

        }

    } catch (...) {

        return 0;

    }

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

    LOG_INFO("[DualBlade] race-btn shrink detour @0x%08X", (uintptr_t)p);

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



bool DualBlade_HasKatara(void) {

    void* pUser = *reinterpret_cast<void**>(0x00BEBF98);   // CUserLocal 单例 ms_pInstance

    if (!pUser) return false;

    const int mainId = *reinterpret_cast<int*>(reinterpret_cast<char*>(pUser) + 0x4EC);  // main-hand itemid

    if (mainId / 10000 == 134) return true;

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

// 双刀普攻两段攻击（复刻 95 单包 attackCount=2 机制）

// 95：TryDoingNormalAttack 发包 Encode1((m_nAttackActionType==10)+1)；双刀(m_nAttackActionType=10，由 katara 副手映像 nAttack 覆盖)时攻击次数=2

//    = 单包两段伤害（主手一段 + 副手一段），动画串接由 get_random_melee_attack_action type3 行{9,11} 呈现（主手挥完副手才挥，非同时砍）

// v83：普攻 TryDoingNormalAttack 发包 Encode1(1) @0x95775F(push 1) 硬编码，缺双刀两段

// 复刻：双刀(IsDualBladeJob() && HasKatara())普攻时把攻击次数改为 2，服务端按 attackCount 结算两段伤害

// 用 code cave 覆盖 push 1 处，重放 push nCount; lea ecx; call Encode1 后跳回，不写死 RVA（特征码定位）

// ============================================================

static DWORD g_dwEncode1 = 0;

static DWORD g_dwNormalAttackBack = 0;

// Disambiguate overloads: __asm cannot resolve DualBlade_IsDualBladeJob(void)/(int) by bare name,
// so take function pointers (explicit static_cast picks the (void) overload) and call indirectly.
static bool (* const k_fnIsDualBladeJob)(void) =
    static_cast<bool (*)(void)>(&DualBlade_IsDualBladeJob);
static bool (* const k_fnHasKatara)(void) =
    static_cast<bool (*)(void)>(&DualBlade_HasKatara);



__declspec(naked) void NormalAttack_DualBlade_cave() {

    __asm {

        pushfd

        pushad

        call dword ptr [k_fnIsDualBladeJob]

        test eax, eax

        jz short lbl_single

        call dword ptr [k_fnHasKatara]

        test eax, eax

        jz short lbl_single

        mov eax, 2

        jmp short lbl_done

    lbl_single:

        mov eax, 1

    lbl_done:

        mov [esp+1Ch], eax        // 覆盖 pushad 保存的 EAX 槽([esp]=EDI,[esp+1Ch]=EAX)，恢复后 eax = 攻击次数

        popad

        popfd

        push eax                  // push nCount（重放原生 push 1，值变为 2 或 1）

        lea ecx, [ebp-44h]        // ecx = &oPacket（重放原生 lea ecx,[ebp+var_44]）

        call dword ptr [g_dwEncode1]   // 重放原生 call Encode1(0x957764)

        jmp dword ptr [g_dwNormalAttackBack]  // 跳回 0x957769(push 0)

    }

}



void AttachDualBladeNormalAttack() {

    // [2026-09-02] 用户定线: 两段伤害走 **单包 attackCount=2**(v95 原版机制), 不再用
    //   PATCH H 双包(主刀一次 + 250ms 后副刀一次)。故不再挂载 AttachDualBladeNormalAttackDual()
    //   —— 两套若同时生效会变成 4 段伤害。

    // Encode1 地址: 不再单独找符号。旧特征码
    //   "56 8B CE 6A 01 E8 ?? ?? ?? ?? 8B 4E 08 8B 46 04" 在本 exe 匹配不到
    //   (日志 "Encode1 pattern not found"), 而且它定位的是**调用点**, 并不是 Encode1 本身 ——
    //   就算匹配上了, 把它当 Encode1 入口 call 过去也是错的(旧代码 g_dwEncode1 = 特征码地址)。
    // 改为直接从下面的 call 指令解析 Encode1 真实入口:
    //   p+0 : 6A 01        push 1
    //   p+2 : 8D 4D BC     lea ecx,[ebp-44h]   (= &oPacket)
    //   p+5 : E8 rel32     call Encode1        -> 目标 = (p+10) + rel32
    //   p+10: 68 00000000  push 0              <- cave 跳回处
    unsigned char* p = (unsigned char*)GetAddressByPatternQuiet(NULL,
        "6A 01 8D 4D BC E8 ?? ?? ?? ?? 68 00 00 00 00");

    if (!p) {
        // 放宽: 只匹配 push 1; lea ecx,[ebp-44h]; call rel32
        p = (unsigned char*)GetAddressByPatternQuiet(NULL,
            "6A 01 8D 4D BC E8 ?? ?? ?? ??");
        if (p) {
            LOG_INFO("[DualBlade] NormalAttack: 放宽特征码命中 push1/lea/call @0x%08X", (uintptr_t)p);
        }
    }

    if (!p) {
        LOG_WARN("[DualBlade] NormalAttack Encode1(1) pattern not found, skip");
        return;
    }

    const DWORD rel32 = *(const DWORD*)(p + 6);
    g_dwEncode1          = (DWORD)(DWORD_PTR)(p + 10) + rel32;  // Encode1 真实入口
    g_dwNormalAttackBack = (DWORD)(DWORD_PTR)(p + 0x0A);        // 跳回 call 之后 (push 0, v83 @0x957769)

    CodeCave(p, &NormalAttack_DualBlade_cave, 5);   // 覆盖 push 1 + lea ecx (5 字节)

    LOG_INFO("[DualBlade] NormalAttack dual-blade attackCount cave @0x%08X (Encode1@0x%08X, back=%08X)",
             (uintptr_t)p, g_dwEncode1, g_dwNormalAttackBack);


}

