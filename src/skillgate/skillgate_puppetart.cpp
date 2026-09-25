#include "pch.h"

#include "hook.h"

#include "skillgate.h"

// ============================================================
// [2026-09-23] 傀儡 4341006 的"召唤动作帧"重映射
//
// 【根因 (v83 IDB 反编译确证)】
//   CSummoned::PrepareActionLayer @0x7A3ACB:
//       CurrentAction = GetCurrentAction(this, &v33);
//       slot = *(this+61) + 20*CurrentAction;
//       if (*(slot+8) == 0) {                       // 该动作帧没加载出来
//           CActionMan::LoadSummonedAction(dword_BE78D4,
//                                          *(this+45) /*技能id*/,
//                                          *(this+47), CurrentAction, slot);
//           if (*(slot+8) == 0) {                   // 兜底动作也取不到
//               v7 = (*(this+49)==3 || ==4) ? 2 : 0;
//               LoadSummonedAction(..., v7, slot);
//               if (*(slot+8) == 0)
//                   _CxxThrowException(&v35, &_TI3_AVCTerminateException__);   // ★ 抛!
//           }
//       }
//   而客户端 WZ 里 4341006 的 summon 节点只有 effect0 / effect / repeat / repeat0,
//   没有任何 summon/frame 动作帧 (原生傀儡 3111002 有 summoned/stand/... 共 164 个画布)。
//   => LoadSummonedAction 两次都取不到 => 抛 CTerminateException => 施放傀儡即崩。
//   之后客户端状态被破坏, 还会连带出另外两条 AV (ZAllocEx::Free 野指针 / foothold 遍历)。
//
//   ★ 旁证: 本机 434.img.xml 里 338 个 canvas **全部没有 width/height**(= 没有图像数据),
//     而 311.img.xml 是 164/164 全有 —— 也就是说 434.img 是"只有结构、没有图像"的
//     导入残件(照搬 95 时丢了图像)。这属于资源问题, 但不必等资源补齐:
//
// 【本模块的做法】
//   只重映射"取召唤动作帧/属性"时用的技能号: 4341006 -> 3111002。
//   CActionMan::LoadSummonedAction @0x40FE2B  (arg_0 = 技能号, 见 [ebp+8])
//   这样它会去读原生傀儡 3111002 的动作帧 => 加载成功 => 不再抛异常。
//   代价: 傀儡的外观用原生木桩帧(而不是暗影双刀自己的克隆体)。
//   等以后把 434.img 的图像数据补齐, 把 kEnablePuppetArtRemap 关掉即可恢复原生外观。
// ============================================================

static constexpr bool kEnablePuppetArtRemap = true;

static constexpr int kPuppetSkill     = 4341006;   // 暗影双刀 傀儡召唤
static constexpr int kPuppetArtDonor  = 3111002;   // 原生傀儡(动作帧齐全)

// CActionMan::LoadSummonedAction(int nSkillId, int a4, int nAction, ZList& out)
//   __thiscall(ecx=this) + 4 个栈参数
typedef void (__thiscall* LoadSummonedActionFn)(void* pThis, int nSkillId,
                                                int a4, int nAction, void* pOut);

static LoadSummonedActionFn s_fnLoadSummonedAction = 0;

static void __fastcall LoadSummonedAction_Hook(void* pThis, void* /*edx*/,
                                               int nSkillId, int a4, int nAction, void* pOut) {
    if (kEnablePuppetArtRemap && nSkillId == kPuppetSkill) {
        LOG_ONCE_PER_ID(4341006,
                        "[SkillGate] puppet.art: summon action %d -> %d (no frames in 434.img)",
                        nSkillId, kPuppetArtDonor);
        nSkillId = kPuppetArtDonor;
    }
    s_fnLoadSummonedAction(pThis, nSkillId, a4, nAction, pOut);
}

void AttachSkillGatePuppetArt() {
    if (!kEnablePuppetArtRemap) return;

    // 特征码 = 函数头: mov eax, offset ... ; call __EH_prolog ; sub esp, 0E8h ;
    //            and [ebp-28h],0 ; push ebx ; mov ebx,[ebp+0Ch] ; push esi ; mov esi,[ebp+10h]
    // (其中前两个 imm/rel32 随 build 变化 -> 用 ?? )
    void* p = SkillGate_Find("puppet.art",
        "B8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 81 EC E8 00 00 00 83 65 D8 00 53 8B 5D 0C 56 8B 75 10 57 8B 7D 08");
    if (!p) return;

    SkillGate_HookAt("puppet.art", p, (void**)&s_fnLoadSummonedAction,
                     CastHook(&LoadSummonedAction_Hook));
}
