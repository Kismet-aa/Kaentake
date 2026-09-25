// dualblade_common.h
// 暗影双刀统一职业判断入口。
// 所有"双刀专属"代码统一走本头声明的入口判断 当前角色job / 技能 / 装备，
// 避免各文件各自维护 job 读取逻辑（曾重复实现于 dualblade_tab.cpp）。
// 说明：全局修改但不会影响其他职业的功能（按技能ID/动作码范围局部判断的）
// 不需要调用本入口；只有需要"当前角色是否双刀"语义的点才调用。
#pragma once

// 当前角色 job（CWvsContext 单例@0xBE7918 -> CharacterData@+0x20B8 ->
// _ZtlSecureFuse<short> 加密，数据@CD+0x39 key@CD+0x3D）。
// 解密失败 / 不在游戏内返回 0。★热路径(攻击施放 detour)可用，无 SEH。
int  DualBlade_GetCurrentJob(void);

// 当前角色是否双刀（job 430-434）。
bool DualBlade_IsDualBladeJob(void);

// 指定 job 是否双刀（430-434）。
bool DualBlade_IsDualBladeJob(int job);

// 指定技能 ID 是否双刀技能（43xxxx）。
bool DualBlade_IsDualBladeSkill(int skillId);

// 当前角色是否装备 katara（主手 itemid/10000==134，或盾牌位 bodyPart10==134）。
// 供普攻动作覆盖等需要装备态判断的点使用；非必需时优先用 job 判断。
bool DualBlade_HasKatara(void);

// [2026-09-01] 读盾牌槽(10)的 itemid（双刀的副手 katara 装在这里）。
int DualBlade_GetShieldItemId(void);

// ★ 武器攻击动作类型：双刀（装备 katara）在 v83 引擎里使用的类型码。
//   对应 actiontable_expand.cpp 的 kExtraWeaponAttacks 里 type=10 那一行
//   （普攻动作集 = D 系列动作）。引擎原本把类型卡在 1..9，
//   已由"武器攻击动作表扩容"抬到 kWeaponAttackTypeMax。
constexpr int kDualBladeAttackType = 10;

// 每帧把【本机】CUserLocal+0x4F8（攻击动作类型）置成 kDualBladeAttackType。
// v83 的类型只由主手武器推出，没有"副手覆盖"这条路径（95 才有：katara 的 nAttack），
// 这里补上 —— 于是普攻会走 type 10 那一行（我们扩表时填的 D 系列）。
// 调用点：CUser::Update_hook（与 DB_RefreshDualAttackState 同一处）。
void DB_ApplyWeaponAttackType(void* pUser);

// ★ [2026-09-21] 镜像分身的**每帧刷新**入口。调用点：CUser::Update_hook（每帧）。
//
//   v95 的 CUser::Update (0x8FF16D) 就是在每帧循环里做这件事:
//       for i in 0..4: pSrc = GetMirrorSrcLayer(i)
//                      mirror->RemoveCanvas({VT_I4,-2})
//                      c = pSrc->Getcanvas({VT_I4,0})
//                      mirror->InsertCanvas(c, Missing×5)
//   没有这一步, 镜像层里就只有建层那一刻的内容 => "不跟本体同步、攻击没动作"。
//
//   非本地玩家 / 非双刀 / 没挂影子技能时内部直接返回。可每帧无条件调用。
void DB_UpdateMirrorLayers(void* pUser);

