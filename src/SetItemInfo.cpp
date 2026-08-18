#include "pch.h"
#include "SetItemInfo.h"
#include "wvs/util.h"
#include "debug.h"
#include "hook.h"
#include <excpt.h>
#define PickerLog LOG_INFO   // forward to LOG_INFO (writes kaentake.log)
#include <unordered_map>
#include <sstream>
#include <algorithm>

// 服务端实时套装技能加成文本（0x176），由 damageskin.cpp 填充并下发（按 setId）。
// 当 WZ 的 incSkillLevel 为空（占位）时，setpanel::Draw 用这里的文字替换显示。
// 声明必须与 damageskin.cpp 中的全局定义一致（全局命名空间，非 setpanel 内）。
extern const std::string& GetSetItemSkillBonusText(int setId);
// =====================================================
// 全局套装数据库（原 setitem.cpp）
// =====================================================
static bool g_bLoaded = false;
static std::vector<SetItemData> g_sets;
static std::unordered_map<int, int> g_itemToSet; // itemId -> setId
// redraw cache (file scope) used by SetItem_RedrawActivePanel
static IWzCanvasPtr g_redrawCanvas;
static int g_redrawX = 0;
static int g_redrawHeight = 0;
static const SetItemData* g_redrawSet = nullptr;
static unsigned int g_redrawColor = 0;

// =====================================================
// WZ helper
// =====================================================
namespace wz_setitem {

inline IWzPropertyPtr GetNode(const wchar_t* path) {
    return get_rm()->GetObjectA(path).GetUnknown();
}

inline IWzPropertyPtr GetChild(IWzPropertyPtr parent, const wchar_t* key) {
    return parent ? parent->item[key].GetUnknown() : nullptr;
}

inline int GetInt(IWzPropertyPtr p, const wchar_t* key, int def = 0) {
    if (!p) return def;
    return get_int32(p->item[key], def);
}

inline std::string GetStr(IWzPropertyPtr p, const wchar_t* key, const char* def = "") {
    if (!p) return def;
    try {
        Ztl_variant_t v = p->item[key];
        if (v.vt == VT_BSTR)
            return (const char*)_bstr_t(v);
    } catch (...) {}
    return def;
}

} // namespace wz_setitem

// =====================================================
// 初始化
// =====================================================
void InitSetItemDatabase() {
    if (g_bLoaded) return;
    g_bLoaded = true;

    try {
        IWzPropertyPtr root = wz_setitem::GetNode(L"Etc/SetItemInfo.img");
        if (!root) {
            root = wz_setitem::GetNode(L"UI/SetItemInfo.img");
            if (!root) return;
        }

        IEnumVARIANTPtr pEnum = root->_NewEnum;
        if (!pEnum) return;

        while (true) {
            Ztl_variant_t vNext;
            ULONG uFetched = 0;
            if (FAILED(pEnum->Next(1, &vNext, &uFetched)) || uFetched == 0)
                break;

            Ztl_bstr_t sKey = V_BSTR(&vNext);
            IWzPropertyPtr setNode = root->item[sKey].GetUnknown();
            if (!setNode) continue;

            SetItemData set;
            set.setId = wcstol(sKey.GetBSTR(), nullptr, 10);
            set.name = wz_setitem::GetStr(setNode, L"setItemName", "Unknown Set");
            set.completeCount = wz_setitem::GetInt(setNode, L"completeCount", 0);
            set.description = wz_setitem::GetStr(setNode, L"desc", "");

            // 读取物品ID列表
            IWzPropertyPtr itemListNode = wz_setitem::GetChild(setNode, L"ItemID");
            if (itemListNode) {
                IEnumVARIANTPtr pItemEnum = itemListNode->_NewEnum;
                if (pItemEnum) {
                    while (true) {
                        Ztl_variant_t vItem;
                        ULONG uItemFetched = 0;
                        if (FAILED(pItemEnum->Next(1, &vItem, &uItemFetched)) || uItemFetched == 0)
                            break;

                        Ztl_bstr_t sItemKey = V_BSTR(&vItem);
                        int nItemId = wz_setitem::GetInt(itemListNode, sItemKey, 0);
                        if (nItemId > 0) {
                            set.itemIds.push_back(nItemId);
                            g_itemToSet[nItemId] = set.setId;
                        }
                    }
                }
            }

            // 读取各层级的加成数据
            IWzPropertyPtr effectNode = wz_setitem::GetChild(setNode, L"Effect");
            if (effectNode) {
                IEnumVARIANTPtr pEffEnum = effectNode->_NewEnum;
                if (pEffEnum) {
                    while (true) {
                        Ztl_variant_t vEff;
                        ULONG uEffFetched = 0;
                        if (FAILED(pEffEnum->Next(1, &vEff, &uEffFetched)) || uEffFetched == 0)
                            break;

                        Ztl_bstr_t sEffKey = V_BSTR(&vEff);
                        IWzPropertyPtr tierNode = effectNode->item[sEffKey].GetUnknown();
                        if (!tierNode) continue;

                        SetEffectTier tier;
                        tier.requiredCount = wcstol(sEffKey.GetBSTR(), nullptr, 10);
                        tier.incSTR = wz_setitem::GetInt(tierNode, L"incSTR");
                        tier.incDEX = wz_setitem::GetInt(tierNode, L"incDEX");
                        tier.incINT = wz_setitem::GetInt(tierNode, L"incINT");
                        tier.incLUK = wz_setitem::GetInt(tierNode, L"incLUK");
                        tier.incPAD = wz_setitem::GetInt(tierNode, L"incPAD");
                        tier.incMAD = wz_setitem::GetInt(tierNode, L"incMAD");
                        tier.incPDD = wz_setitem::GetInt(tierNode, L"incPDD");
                        tier.incMDD = wz_setitem::GetInt(tierNode, L"incMDD");
                        tier.incACC = wz_setitem::GetInt(tierNode, L"incACC");
                        tier.incEVA = wz_setitem::GetInt(tierNode, L"incEVA");
                        tier.incSpeed = wz_setitem::GetInt(tierNode, L"incSpeed");
                        tier.incJump = wz_setitem::GetInt(tierNode, L"incJump");
                        tier.incMHP = wz_setitem::GetInt(tierNode, L"incMHP");
                        tier.incMMP = wz_setitem::GetInt(tierNode, L"incMMP");
                        tier.incSkillLevel = wz_setitem::GetStr(tierNode, L"incSkillLevel");
                        {
                            Ztl_variant_t vSkill;
                            try { vSkill = tierNode->item[L"incSkillLevel"]; } catch (...) {}
                            tier.hasIncSkillLevel = (vSkill.vt != VT_EMPTY);
                        }
                        tier.incDamage = wz_setitem::GetInt(tierNode, L"incDamage");
                        {
                            Ztl_variant_t vDamage;
                            try { vDamage = tierNode->item[L"incDamage"]; } catch (...) {}
                            tier.hasIncDamage = (vDamage.vt != VT_EMPTY);
                        }

                        set.effects[tier.requiredCount] = tier;
                    }
                }
            }

            if (!set.itemIds.empty() && !set.effects.empty()) {
                g_sets.push_back(set);
            }
        }
    } catch (...) {
    }
}

// =====================================================
// 查询
// =====================================================
const SetItemData* GetSetByItemId(int itemId) {
    if (!g_bLoaded) InitSetItemDatabase();

    auto it = g_itemToSet.find(itemId);
    if (it == g_itemToSet.end()) return nullptr;

    int setId = it->second;
    for (const auto& set : g_sets) {
        if (set.setId == setId) return &set;
    }
    return nullptr;
}

// =====================================================
// 运行时装备数据（083 版本：通过 CWvsContext::IsEquipped 逐个检查）
// =====================================================
SetItemRuntimeData g_runtimeData;
int g_nHoveredItemId = 0;  // 当前悬停物品ID，由 tooltip 设置

// userinfodetail.cpp 提供：查看他人装备窗口打开时的判定与被查看者套装统计
bool UID_IsViewingOtherUser();
SetItemRuntimeData UID_GetTargetSetRuntime(const SetItemData* pSet);
int  UID_GetTargetSetCount(int setId);

static bool IsItemEquipped(int nItemID) {
    void* ctx = *reinterpret_cast<void**>(0x00BE7918);
    if (!ctx) return false;

    using IsEquippedFn = BOOL(__thiscall*)(void*, int);
    auto fn = reinterpret_cast<IsEquippedFn>(0xA2867C);
    return fn(ctx, nItemID) != FALSE;
}

SetItemRuntimeData GetSetItemRuntime(int setId) {
    SetItemRuntimeData rt;

    if (!g_bLoaded) InitSetItemDatabase();
    for (const auto& set : g_sets) {
        if (set.setId == setId) {
            rt.pSet = &set;
            break;
        }
    }
    if (!rt.pSet) return rt;

    // 查看他人装备窗口打开时：优先用服务端 0x3716 回包下发的套装件数（权威），
    // equippedItemIds 仍由 UID_GetTargetSetRuntime 尽力统计（用于物品列表高亮）。
    if (UID_IsViewingOtherUser()) {
        SetItemRuntimeData rt2 = UID_GetTargetSetRuntime(rt.pSet);
        int nServer = UID_GetTargetSetCount(setId);
        if (nServer >= 0) {
            rt2.nEquippedCount = nServer;
            LOG_INFO("[SetItem] GetSetItemRuntime set=%d viewOther serverCount=%d localCount=%d",
                     setId, nServer, rt2.nEquippedCount);
        }
        return rt2;
    }

    for (int itemId : rt.pSet->itemIds) {
        if (IsItemEquipped(itemId)) {
            rt.nEquippedCount++;
            rt.equippedItemIds.insert(itemId);
        }
    }

    return rt;
}

// SEH 保护的重算：GetSetItemRuntime 内部访问游戏内存（自己 0x00BE7918 /
// 被查看者 0x00BEDCCC），在绘制路径上可能 AV。__try 内不能有需要栈展开的
// C++ 对象，故把重算放到普通函数，__except 吞掉异常、保留旧值不中断绘制。
static void DoRecalcSetRuntime(int setId) {
    g_runtimeData = GetSetItemRuntime(setId);
}
void SafeRecalcSetRuntime(int setId) {
    __try {
        DoRecalcSetRuntime(setId);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// =====================================================
// 生成tooltip文本
// =====================================================
std::string GetSetItemTooltipText(int itemId) {
    if (!g_bLoaded) InitSetItemDatabase();

    const SetItemData* pSet = GetSetByItemId(itemId);
    if (!pSet) return "";

    std::ostringstream oss;
    oss << "套装：" << pSet->name;
    oss << " (" << pSet->completeCount << "件）";

    for (const auto& [count, tier] : pSet->effects) {
        oss << "\n  " << count << "件：";
        bool bFirst = true;

        auto addStat = [&](const char* name, int value) {
            if (value == 0) return;
            if (!bFirst) oss << ", ";
            bFirst = false;
            if (value > 0)
                oss << name << "+" << value;
            else
                oss << name << value;
        };

        addStat("力量", tier.incSTR);
        addStat("敏捷", tier.incDEX);
        addStat("智力", tier.incINT);
        addStat("运气", tier.incLUK);
        addStat("攻击力", tier.incPAD);
        addStat("魔法力", tier.incMAD);
        addStat("防御力", tier.incPDD);
        addStat("魔法防御力", tier.incMDD);
        addStat("最大HP", tier.incMHP);
        addStat("最大MP", tier.incMMP);
        addStat("命中率", tier.incACC);
        addStat("回避率", tier.incEVA);
        addStat("移动速度", tier.incSpeed);
        addStat("跳跃力", tier.incJump);

        // 技能加成文案以服务端 0x176 为准（WZ 仅占位，绝不在本地生效）
        std::string skillPreview = GetSetItemSkillBonusText(pSet->setId);
        if (!skillPreview.empty() && tier.hasIncSkillLevel) {
            if (!bFirst) oss << ", ";
            bFirst = false;
            oss << skillPreview;
        }
        if (tier.hasIncDamage && tier.incDamage != 0) {
            if (!bFirst) oss << ", ";
            bFirst = false;
            oss << "最终伤害" << (tier.incDamage > 0 ? "+" : "") << tier.incDamage << "%";
        }
    }

    return oss.str();
}

// =====================================================
// 套装面板绘制（原 SetItemInfo.cpp setpanel namespace）
// =====================================================

extern const SetItemData* g_pSetData;  // 定义在 tooltip.cpp

namespace setpanel {

const int PANEL_W  = 250;
const int SEP_GAP  = 3;

constexpr int LEFT_PAD = 12;
constexpr int LINE_H   = 16;
constexpr int TITLE_H  = 20;
constexpr int TOP_PAD  = 10;

// internal divider color + outer outline color (namespace-scope, shared by Draw & RedrawText)
const unsigned int FRAME   = 0xFF808080;
const unsigned int OUTLINE = 0xFFFFFF;

enum FontId {
    FONT_TITLE    = 0,  // 绿色 Arial 12 Bold 套装名称
    FONT_ACTIVE   = 1,  // 白色 已激活属性
    FONT_INACTIVE = 2,  // 灰色 未激活属性/物品
    FONT_SKL_ACT  = 3,  // 橙色 已激活技能/已装备物品
    FONT_SKL_INA  = 4,  // 深灰 未激活技能
    FONT_TIER_ACT = 5,  // 绿色 Arial 12 Bold 效果层级标签
    FONT_TIER_INA = 6,  // 灰色 Arial 12 Bold 效果层级标签
    FONT_FINAL_DMG = 7, // 橙色 最终伤害
    FONT_COUNT
};

static IWzFontPtr g_fonts[FONT_COUNT];
static bool g_fontsReady = false;

static bool CreateFont(IWzFontPtr& out, unsigned long color, int size,
                       const wchar_t* face = L"Dotum", const wchar_t* style = L"") {
    if (out) return true;
    PcCreateObject<IWzFontPtr>(L"Canvas#Font", out, nullptr);
    if (!out) return false;
    auto fn = reinterpret_cast<HRESULT(__thiscall*)(
        IWzFont*, Ztl_bstr_t, unsigned long, unsigned long, const Ztl_variant_t&)>(0x0046341A);
    return SUCCEEDED(fn(out, Ztl_bstr_t(face), size, color, Ztl_variant_t(style)));
}

static void EnsureFonts() {
    if (g_fontsReady) return;
    g_fontsReady = true;
    CreateFont(g_fonts[FONT_TITLE],    0xFF00CC00, 12, L"Arial", L"B"); // 加粗
    CreateFont(g_fonts[FONT_ACTIVE],   0xFFFFFFFF, 12);
    CreateFont(g_fonts[FONT_INACTIVE], 0xFF888888, 12);
    CreateFont(g_fonts[FONT_SKL_ACT],  0xFFFF8C00, 12);
    CreateFont(g_fonts[FONT_SKL_INA],  0xFF666666, 12);
    CreateFont(g_fonts[FONT_TIER_ACT], 0xFF00CC00, 12, L"Arial", L"B"); // 加粗
    CreateFont(g_fonts[FONT_TIER_INA], 0xFF888888, 12, L"Arial", L"B"); // 加粗
    CreateFont(g_fonts[FONT_FINAL_DMG], 0xFFFFA500, 12); // 橙色 最终伤害
}

// ---------- 物品名称/部位辅助 ----------
static std::unordered_map<int, std::string> g_itemNameCache;

static std::string GetItemName(int nItemID) {
    auto it = g_itemNameCache.find(nItemID);
    if (it != g_itemNameCache.end()) {
        return it->second;
    }

    std::string sResult = "#" + std::to_string(nItemID);
    std::wstring wsId = std::to_wstring(nItemID);
    Ztl_bstr_t sId = wsId.c_str();

    auto readName = [&](IWzPropertyPtr item) -> bool {
        if (!item) return false;
        try {
            Ztl_variant_t v = item->item[L"name"];
            if (v.vt == VT_BSTR) {
                sResult = (const char*)_bstr_t(v);
                return true;
            }
        } catch (...) {}
        return false;
    };

    auto tryFindInEqpRoot = [&](const wchar_t* rootPath) -> bool {
        try {
            IWzPropertyPtr eqpRoot = get_rm()->GetObjectA(rootPath).GetUnknown();
            if (!eqpRoot) return false;
            IEnumVARIANTPtr pEnum = eqpRoot->_NewEnum;
            if (!pEnum) return false;

            while (true) {
                Ztl_variant_t vNext;
                ULONG uFetched = 0;
                if (FAILED(pEnum->Next(1, &vNext, &uFetched)) || uFetched == 0)
                    break;
                if (vNext.vt != VT_BSTR) continue;

                Ztl_bstr_t sCat = V_BSTR(&vNext);
                try {
                    IWzPropertyPtr catNode = eqpRoot->item[sCat].GetUnknown();
                    if (!catNode) continue;
                    IWzPropertyPtr item = catNode->item[sId].GetUnknown();
                    if (readName(item)) return true;
                } catch (...) {}
            }
        } catch (...) {}
        return false;
    };

    try {
        if (!tryFindInEqpRoot(L"String/Eqp.img/Eqp")) {
            if (!tryFindInEqpRoot(L"String/Eqp.img/eqp")) {
                IWzPropertyPtr root = get_rm()->GetObjectA(L"String/Eqp.img").GetUnknown();
                if (root) {
                    readName(root->item[sId].GetUnknown());
                }
            }
        }
    } catch (...) {}

    g_itemNameCache[nItemID] = sResult;
    return sResult;
}

static std::unordered_map<int, std::string> g_itemSlotCache;

static std::string GetItemSlot(int nItemID) {
    // cached: this is called per item on the tooltip draw hot path (per frame);
    // the two game-side lookups below are otherwise re-run every frame.
    auto cached = g_itemSlotCache.find(nItemID);
    if (cached != g_itemSlotCache.end()) return cached->second;

    std::string sResult;
    try {
        ZXString<char> sCategory;
        reinterpret_cast<ZXString<char>*(__cdecl*)(ZXString<char>*, int)>(0x005C99FC)(&sCategory, nItemID);
        if (!sCategory.IsEmpty()) {
            sResult = (const char*)sCategory;
        } else {
            reinterpret_cast<ZXString<char>*(__cdecl*)(ZXString<char>*, int)>(0x005C9E61)(&sCategory, nItemID);
            if (!sCategory.IsEmpty())
                sResult = (const char*)sCategory;
        }
    } catch (...) {}

    g_itemSlotCache[nItemID] = sResult;
    return sResult;
}

// 中英混排估宽（零 COM / 零分配 / 零 map，热路径安全）：
// GBK 中文每字 2 字节，Arial 12 粗体中文约 12px、ASCII 约 7px。
static int EstimateTextWidth(const char* s) {
    if (!s) return 0;
    int w = 0;
    for (const unsigned char* p = (const unsigned char*)s; *p; ) {
        if (*p >= 0x81 && *p <= 0xFE) { w += 12; p += 2; } // GBK 中文
        else                           { w += 7;  ++p; }   // ASCII
    }
    return w;
}

void BlitCanvas(IWzCanvasPtr dst, IWzCanvasPtr src, int x, int y) {
    if (!dst || !src) return;
    try {
        dst->CopyEx(x, y, src, CANVAS_ALPHATYPE::CA_OVERWRITE, 0, 0, 0, 0, 0, 0);
    } catch (...) {}
}

// 计算 incSkillLevel 应显示的文字（服务端优先）：
//   WZ 不存在 incSkillLevel 节点 -> 不显示。
//   服务端 0x176 文本优先：服务端 buildSetSkillText 已按角色职业转换技能 id（convertSkillIdByJob），
//   多个技能也按当前职业匹配后拼接，下发即为对应职业的终文。
//   服务端未下发时回退 WZ 原文（首次悬停的临时展示）。
static std::string ResolveSkillBonusText(const SetEffectTier& tier, int setId) {
    // NOTE: this runs on the tooltip draw hot path (called per tier in both
    // CalculateHeight and Draw, potentially every frame). Do NOT log here --
    // per-frame disk I/O was the cause of the set-panel frame drops.
    if (!tier.hasIncSkillLevel) return std::string();            // WZ 无节点，不显示
    const std::string& srv = GetSetItemSkillBonusText(setId);     // 服务端（按职业转换后）优先
    if (!srv.empty()) return srv;
    return tier.incSkillLevel;                                   // 服务端未下发时回退 WZ 原文
}

int CalculateHeight(const SetItemData* pSet) {
    if (!pSet) return 0;

    int height = TOP_PAD;
    height += TITLE_H;
    height += 5;

    height += static_cast<int>(pSet->itemIds.size()) * LINE_H;
    height += 8;

    height += 1 + 8;

    for (const auto& [count, tier] : pSet->effects) {
        (void)count;
        height += LINE_H;          // 标题行
        height += LINE_H;          // 加成前后的空行（各半行，合计1行）
        int nStats = 0;
        auto addIf = [&](int v) { if (v != 0) nStats++; };
        addIf(tier.incSTR); addIf(tier.incDEX); addIf(tier.incINT); addIf(tier.incLUK);
        addIf(tier.incPAD); addIf(tier.incMAD); addIf(tier.incPDD); addIf(tier.incMDD);
        addIf(tier.incMHP); addIf(tier.incMMP); addIf(tier.incACC); addIf(tier.incEVA);
        addIf(tier.incSpeed); addIf(tier.incJump);
        height += nStats * LINE_H;
        std::string skillText = ResolveSkillBonusText(tier, pSet->setId);
        if (!skillText.empty()) height += LINE_H;
        if (tier.incDamage != 0) height += LINE_H;
    }

    if (!pSet->description.empty()) {
        height += 8;
        height += 1;
        height += 8;
        size_t nDescLen = pSet->description.length();
        int nDescLines = static_cast<int>((nDescLen + 29) / 30);
        if (nDescLines < 1) nDescLines = 1;
        height += nDescLines * LINE_H;
    }

    height += 10;
    return height;
}

void RedrawText(IWzCanvasPtr canvas, int xStart, int height, const SetItemData* pSet,
               unsigned int uColor) {
    EnsureFonts();
    if (!pSet || !canvas) return;
    const SetItemRuntimeData& rt = g_runtimeData;
    const int nEq = rt.nEquippedCount;
    const auto& eqIds = rt.equippedItemIds;

    int xText = xStart + LEFT_PAD;
    int y = TOP_PAD;

    // 套装名称（居中，绿色加粗）
    {
        const char* pName = pSet->name.c_str();
        // 纯算术估宽（零 COM / 零分配 / 零 map 查找，热路径安全）：
        // GBK 中文每字 2 字节，Arial 12 粗体中文约 12px、ASCII 约 7px。
        int approxW = 0;
        for (const char* p = pName; *p; ) {
            const unsigned char uc = (unsigned char)*p;
            if (uc >= 0x81 && uc <= 0xFE) { approxW += 12; p += 2; } // GBK 中文字符
            else                         { approxW += 7;  ++p; }     // ASCII
        }
        int x = xStart + PANEL_W / 2 - approxW / 2;
        canvas->DrawTextA(x, y, pName, g_fonts[FONT_TITLE]);
    }
    y += TITLE_H + 5;

    // ---------- 物品列表 ----------
    for (int itemId : pSet->itemIds) {
        bool bEquipped = (eqIds.find(itemId) != eqIds.end());
        bool bHovered  = (itemId == g_nHoveredItemId);
        IWzFontPtr itemFont = bHovered  ? g_fonts[FONT_SKL_ACT] :
                              bEquipped ? g_fonts[FONT_ACTIVE]    :
                                          g_fonts[FONT_INACTIVE];

        std::string sName = GetItemName(itemId);
        canvas->DrawTextA(xText, y, sName.c_str(), itemFont);

        std::string sSlot = GetItemSlot(itemId);
        if (!sSlot.empty()) {
            std::string sSlotText = "(" + sSlot + ")";
            int nSlotW = EstimateTextWidth(sSlotText.c_str());
            int xSlot = xStart + PANEL_W - LEFT_PAD - nSlotW;  // 右对齐到与名称相同的边距（去掉 -2）
            canvas->DrawTextA(xSlot, y, sSlotText.c_str(), itemFont);
        }
        y += LINE_H;
        if (y >= height - 10) break;
    }

    // ---------- 分隔线 ----------
    y += 2;
    canvas->DrawRectangle(xText - 2, y, PANEL_W - LEFT_PAD * 2 + 4, 1, 0xFFFFFFFF); // white divider
    y += 8;

    // ---------- 效果层级 ----------
    for (const auto& [count, tier] : pSet->effects) {
        bool bActive = (nEq >= count);

        std::string sSuffix = bActive ? "（已激活）"
            : "（" + std::to_string(nEq) + "/" + std::to_string(count) + "）";
        std::string sTier = std::to_string(count) + "件效果" + sSuffix;
        IWzFontPtr tierFont = bActive ? g_fonts[FONT_TIER_ACT] : g_fonts[FONT_TIER_INA];
        canvas->DrawTextA(xText, y, sTier.c_str(), tierFont);
        y += LINE_H;
        y += LINE_H / 2;

        IWzFontPtr statFont  = bActive ? g_fonts[FONT_ACTIVE]  : g_fonts[FONT_INACTIVE];
        IWzFontPtr skillFont = bActive ? g_fonts[FONT_SKL_ACT] : g_fonts[FONT_SKL_INA];

        auto drawStat = [&](const char* name, int value) {
            if (value == 0) return;
            std::string sVal;
            if (value > 0)
                sVal = std::string(name) + " : +" + std::to_string(value);
            else
                sVal = std::string(name) + " : " + std::to_string(value);
            canvas->DrawTextA(xText, y, sVal.c_str(), statFont);
            y += LINE_H;
        };

        drawStat("力量", tier.incSTR);
        drawStat("敏捷", tier.incDEX);
        drawStat("智力", tier.incINT);
        drawStat("运气", tier.incLUK);
        drawStat("攻击力", tier.incPAD);
        drawStat("魔法力", tier.incMAD);
        drawStat("防御力", tier.incPDD);
        drawStat("魔法防御力", tier.incMDD);
        drawStat("最大HP", tier.incMHP);
        drawStat("最大MP", tier.incMMP);
        drawStat("命中率", tier.incACC);
        drawStat("回避率", tier.incEVA);
        drawStat("速度", tier.incSpeed);
        drawStat("跳跃力", tier.incJump);

        std::string skillText = ResolveSkillBonusText(tier, pSet->setId);
        if (!skillText.empty()) {
            canvas->DrawTextA(xText, y, skillText.c_str(), skillFont);
            y += LINE_H;
        }
        if (tier.incDamage != 0) {
            std::string sFinalDmg = "最终伤害 : " +
                (tier.incDamage > 0 ? std::string("+") : std::string("")) +
                std::to_string(tier.incDamage) + "%";
            IWzFontPtr finalDmgFont = bActive ? g_fonts[FONT_FINAL_DMG] : g_fonts[FONT_INACTIVE];
            canvas->DrawTextA(xText, y, sFinalDmg.c_str(), finalDmgFont);
            y += LINE_H;
        }
        y += LINE_H / 2;
    }

    // ---------- 套装描述 ----------
    if (!pSet->description.empty()) {
        y += 8;
        canvas->DrawRectangle(xText - 2, y, PANEL_W - LEFT_PAD * 2 + 4, 1, 0xFFFFFFFF); // white divider
        y += 8;

        std::string sDesc = pSet->description;
        size_t nStart = 0;
        const size_t nCharsPerLine = 30;
        while (nStart < sDesc.length()) {
            size_t nLen = (sDesc.length() - nStart > nCharsPerLine) ? nCharsPerLine : (sDesc.length() - nStart);
            std::string sLine = sDesc.substr(nStart, nLen);
            canvas->DrawTextA(xText, y, sLine.c_str(), g_fonts[FONT_INACTIVE]);
            y += LINE_H;
            nStart += nLen;
            if (y >= height - 10) break;
        }
    }
}

void Draw(IWzCanvasPtr canvas, int xStart, int height, const SetItemData* pSet,
          unsigned int uColor) {
    EnsureFonts();
    if (!pSet || !canvas) return;
    // 不在此重算：g_runtimeData 由 SetToolTip 路径(SafeRecalcSetRuntime)稳定计算，
    // 绘制时刻的 UID_GetTargetSetRuntime 会提前 return(空 rt) 导致件数变 0，
    // 故此处只读 g_runtimeData（查看他人时=被查看者件数，自己时=自己件数）。
    // cache params for in-place redraw (after 0x177 response)
    g_redrawCanvas = canvas;
    g_redrawX = xStart;
    g_redrawHeight = height;
    g_redrawSet = pSet;
    g_redrawColor = uColor;
    // pull this set's bonus from server (disabled -> enabled=0 -> not drawn); deduped
    RequestSetItemBonus(pSet->setId);
    try {
        const SetItemRuntimeData& rt = g_runtimeData;
        const int nEq = rt.nEquippedCount;
        const auto& eqIds = rt.equippedItemIds;
        // 限流日志：确认绘制时刻的件数与查看对象（前 5 次悬停各打一次）
        static int s_drawDiag = 0;
        if (s_drawDiag < 5) {
            s_drawDiag++;
            LOG_INFO("[SetItem] Draw nEq=%d viewOther=%d set=%d",
                     nEq, UID_IsViewingOtherUser() ? 1 : 0, pSet->setId);
        }

        // 背景色比工具提示底色略深
        // int r = (uColor >> 16) & 0xFF;
        // int g = (uColor >> 8) & 0xFF;
        // int b = uColor & 0xFF;
        // r = (r > 20) ? r - 20 : 0;
        // g = (g > 20) ? g - 20 : 0;
        // b = (b > 20) ? b - 20 : 0;
        // unsigned int bgColor = (uColor & 0xFF000000) | (r << 16) | (g << 8) | b;
        // 0812 修: 每次 Draw 新建一块透明 canvas 画全部内容, 再 blit 回 game canvas,
        //   -> 重复 Redraw 不再叠加半透明底(不变重), 也清掉旧内容残影; 保留半透明观感.
        IWzCanvasPtr pDraw; PcCreateObject<IWzCanvasPtr>(L"Canvas", pDraw, nullptr);
        pDraw->Create(PANEL_W, height);
        const unsigned int bgColor = 0x90000040; // 0x90(约56%不透明) 让灰字可读, 介于原生0xA0与之前0x70之间 // 装备框底色调亮: 0x70(约44%不透明) 替代原生 0xA0, 更透
        // ====== pure-rect frame: match MakeLayer(0x8f3141) native draw ======
        const int OX = 0, OY = 0, OW = PANEL_W, OH = height;
        // 0) background fill (whole panel area)
        pDraw->DrawRectangle(OX, OY, OW, OH, bgColor);
        // 1) four 1x1 white corner dots
        pDraw->DrawRectangle(OX,        OY,        1, 1, OUTLINE);
        pDraw->DrawRectangle(OX+OW-1,   OY,        1, 1, OUTLINE);
        pDraw->DrawRectangle(OX,        OY+OH-1,   1, 1, OUTLINE);
        pDraw->DrawRectangle(OX+OW-1,   OY+OH-1,   1, 1, OUTLINE);
        // 2) outer white outline (a5!=0 branch: vertical lines y from 2, horizontal lines x from 2 -> 2x2 rounded corner)
        pDraw->DrawRectangle(OX+1,    OY+2,     1,     OH-4, OUTLINE); // left
        pDraw->DrawRectangle(OX+OW-2, OY+2,     1,     OH-4, OUTLINE); // right
        pDraw->DrawRectangle(OX+2,    OY+1,     OW-4, 1,    OUTLINE); // top
        pDraw->DrawRectangle(OX+2,    OY+OH-2,  OW-4, 1,    OUTLINE); // bottom


        RedrawText(pDraw, 0, height, pSet, uColor);
        // blit 面板 canvas 回 game canvas: 用 CA_OVERWRITE 原样覆盖(源 RGBA 整体写入, 含 alpha),
    //   -> 替换掉 g_redrawCanvas 上旧面板内容, 不再 CA_REMOVEALPHA 合成叠加(装备切换/多次0x177时不加深)
    canvas->CopyEx(xStart, 0, pDraw, CANVAS_ALPHATYPE::CA_OVERWRITE, 0, 0, 0, 0, 0, 0);
    } catch (...) {}
}

} // namespace setpanel
void SetItem_RedrawActivePanel() {
    if (!g_redrawCanvas || !g_redrawSet) return;
    // Problem 1 (delay): the server may flip a set to disabled while the tooltip
    // is already on screen. MakeLayer only rebuilds on the next hover, so if we
    // simply call Draw() here the OLD framed panel gets repainted and lingers.
    // Instead, when the set is KNOWN disabled, erase the panel rectangle with the
    // tooltip base colour (same bgColor Draw() uses) so the frame disappears at
    // once. Unknown state still repaints normally and self-corrects on 0x176.
    if (IsSetItemKnownDisabled(g_redrawSet->setId)) {
        int r = (g_redrawColor >> 16) & 0xFF;
        int g = (g_redrawColor >> 8) & 0xFF;
        int b = g_redrawColor & 0xFF;
        // 半透明同款 uColor 覆盖(单次路径, 不会叠加变重); 禁用面板淡出但仍盖住旧内容
        unsigned int bg = g_redrawColor;  // 同 Draw 的 uColor, 半透明
        g_redrawCanvas->DrawRectangle(g_redrawX, 0, setpanel::PANEL_W, g_redrawHeight, bg);
        return;
    }
    // 0x177 只改文字, 底框不变 -> 只重绘文字到已有 canvas, 不再整块 Draw(避免半透明底框重复叠加变深)
    setpanel::RedrawText(g_redrawCanvas, g_redrawX, g_redrawHeight, g_redrawSet, g_redrawColor);
}