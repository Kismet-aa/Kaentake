#pragma once



#include "ztl/ztl.h"

#include <string>

#include <vector>

#include <map>

#include <unordered_map>

#include <set>



// =====================================================

// 套装数据结构（原 setitem.h）

// =====================================================



// 单个套装层级的加成数据

struct SetEffectTier {

    int requiredCount = 0;

    int incSTR = 0, incDEX = 0, incINT = 0, incLUK = 0;

    int incPAD = 0, incMAD = 0;

    int incPDD = 0, incMDD = 0;

    int incACC = 0, incEVA = 0;

    int incSpeed = 0, incJump = 0;

    int incMHP = 0, incMMP = 0;

    std::string incSkillLevel;

    bool hasIncSkillLevel = false;   // WZ 中是否存在 incSkillLevel 节点（占位档）

    int incDamage = 0;               // final damage %, WZ node stores a plain number

    bool hasIncDamage = false;       // whether incDamage node exists in WZ

};



// 完整套装数据

struct SetItemData {

    int setId = 0;

    std::string name;

    int completeCount = 0;

    std::vector<int> itemIds;

    std::map<int, SetEffectTier> effects;

    std::string description;

};



// GMS95 CharacterData::m_mEquippedSetItem 的 ZMap value 类型 (12 bytes)

// 注：083 无此字段，改用 CWvsContext::IsEquipped 逐个检查，此结构仅作参考留档。

struct EQUIPPED_SETITEM {

    int nSetItemID;

    int nPartsCount;

};



// 运行时：套装静态数据 + 装备状态

struct SetItemRuntimeData {

    const SetItemData* pSet = nullptr;

    int nEquippedCount = 0;

    std::set<int> equippedItemIds;

};



// 初始化套装数据库（从WZ加载）

void InitSetItemDatabase();



// 根据物品ID查找所属套装

const SetItemData* GetSetByItemId(int itemId);



// 生成装备提示框中的套装描述文本

std::string GetSetItemTooltipText(int itemId);



// 读取当前角色已装备的套装数据

SetItemRuntimeData GetSetItemRuntime(int setId);

// SEH 保护地重算 g_runtimeData（绘制路径用，AV 不中断绘制）

void SafeRecalcSetRuntime(int setId);



// 全局运行时数据

extern SetItemRuntimeData g_runtimeData;
extern int g_nHoveredItemId;



// =====================================================

// 套装面板绘制（原 SetItemInfo.h）

// =====================================================



namespace setpanel {



    extern const int PANEL_W;

    extern const int SEP_GAP;



    int  CalculateHeight(const SetItemData* pSet);

    void Draw(IWzCanvasPtr canvas, int xStart, int height, const SetItemData* pSet, unsigned int uColor);

    void BlitCanvas(IWzCanvasPtr dst, IWzCanvasPtr src, int x, int y);



} // namespace setpanel

