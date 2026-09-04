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

