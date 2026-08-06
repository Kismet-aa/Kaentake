// ============================================================
// mobhptag.cpp —— Boss 血条数值显示 + 血条位置对齐
//
// 需求（已与用户确认）：
//   * 仅 Boss 血条上显示数值（ShowMobHPTag 本身就是 boss 宽血条渲染器，
//     普通怪不会走到这里，故无需额外读模板做过滤）
//   * 格式 "当前血量 / 最大血量"
//   * 固定白色
//   * 用游戏原生文字绘制，生命周期绑定血条：每帧随血条重绘一次
//   * 相对血条长度自动居中（用血条 layer 的 canvas 宽度居中，不写死屏宽）
//
// 实现：hook 引擎 CField::ShowMobHPTag(0x005336CA)。先调用原函数画出
// 原生血条，同时原函数会把本帧血条 layer 写入 CField+0x1E4（IDA 反汇编
// 确认：lea esi,[ecx+1E4h] / add eax,1E4h）。随后取该 layer 的 canvas，
// 在其上居中绘制白色 "cur / max"。
//   - curHp<=0 时（引擎用 -1 调用表示清除血条）不绘制。
//   - canvas 本地原点(0,0) 即血条左缘，canvas 宽 = 血条宽 = 800-左边距，
//     因此按 canvas 宽度居中天然随血条长度自适应、跨分辨率无需改动。
// 所有地址均来自 IDA 对当前 exe 的核验。
// ============================================================

#include "pch.h"
#include "hook.h"
#include "debug.h"
#include "wvs/wnd.h"
#include "wvs/wndman.h"
#include "wvs/util.h"
#include "WzLib/IWzProperty.h"
#include "ztl/ztl.h"
#include <cstdio>
#include <cwchar>
#include <string>

namespace {

// CField::ShowMobHPTag：__thiscall，名字修饰 ?ShowMobHPTag@CField@@QAEXKJJJJ@Z
// 参数 (this, mobId(K=unsigned long), a3(J), a4(J), curHp=a5(J), maxHp=a6(J))
using ShowMobHPTag_t = void(__thiscall*)(void*, unsigned long, int, int, int, int);
static ShowMobHPTag_t CField_ShowMobHPTag =
    reinterpret_cast<ShowMobHPTag_t>(0x005336CA);

// 血条 layer 在 CField 内的字节偏移（IDA: lea esi,[ecx+1E4h] 存 CreateLayer 结果）
static constexpr uintptr_t kOff_CField_HpBarLayer = 0x1E4;

// 引擎字体 Create：IWzFont::Create(face, size, color, style)（同 uiDamageRank 用法）
using FontCreate_t = HRESULT(__thiscall*)(IWzFont*, Ztl_bstr_t, unsigned long, unsigned long, const Ztl_variant_t&);
static FontCreate_t g_fnFontCreate = reinterpret_cast<FontCreate_t>(0x0046341A);

static IWzFontPtr g_pHpFont;      // 白色字体，惰性创建一次并复用
static bool       g_bFontTried = false;

// 图标下方百分比：原生数字贴图绘制（UI/UIWindow.img/MobHPRatioInfo）
using DrawTextByImage_t = int(__cdecl*)(IWzCanvasPtr, int, int, ZXString<char>, IWzPropertyPtr, int);
static DrawTextByImage_t draw_text_by_image =
    reinterpret_cast<DrawTextByImage_t>(0x0098812C);

static IWzCanvasPtr   g_pCanvasHpBack;   // MobHPRatioInfo/mob/0/backgrnd 底图
static IWzPropertyPtr g_pPropHpNum;     // MobHPRatioInfo/num 数字贴图属性

// 惰性创建白色字体（Arial 12，纯白 0xFFFFFFFF，加粗便于在血条上辨认）
IWzFontPtr GetHpFont() {
    if (g_bFontTried) return g_pHpFont;
    g_bFontTried = true;
    PcCreateObject<IWzFontPtr>(L"Canvas#Font", g_pHpFont, nullptr);
    if (g_pHpFont) {
        Ztl_variant_t style = L"B";
        g_fnFontCreate(g_pHpFont, Ztl_bstr_t(L"Arial"), 12, 0xFFFFFFFF, style);
    }
    return g_pHpFont;
}

// hook：用 __fastcall 捕获 ecx=this，edx 为占位；其余栈参依次对应原
// __thiscall 的栈参（this 在 ecx、其余全在栈上，故对齐正确）。
void __fastcall ShowMobHPTag_hook(void* pThis, void* /*edx*/,
                                  unsigned long mobId, int a3, int a4, int curHp, int maxHp) {
    // 先让原函数画出原生血条，并把本帧血条 layer 写入 CField+0x1E4
    CField_ShowMobHPTag(pThis, mobId, a3, a4, curHp, maxHp);

    // 引擎用 curHp<=0（-1）表示清除血条，此时不绘制数值
    if (curHp <= 0 || maxHp <= 0) return;

    // 取本帧血条 layer（原函数刚写入的成员）
    IWzGr2DLayer* pRawLayer =
        *reinterpret_cast<IWzGr2DLayer**>(reinterpret_cast<uintptr_t>(pThis) + kOff_CField_HpBarLayer);
    if (!pRawLayer) return;
    IWzGr2DLayerPtr pLayer(pRawLayer);   // 包成 com_ptr（AddRef，作用域结束自动 Release）

    IWzCanvasPtr pCanvas = pLayer->Getcanvas(Ztl_variant_t((long)0));
    if (!pCanvas) return;

    IWzFontPtr pFont = GetHpFont();
    if (!pFont) return;

    wchar_t buf[64];
    _snwprintf_s(buf, _countof(buf), _TRUNCATE, L"%d / %d", curHp, maxHp);
    Ztl_bstr_t text(buf);

    // 水平：相对血条长度居中（canvas 宽=血条宽，本地原点(0,0)即血条左缘）
    // 竖直：血条画在 layer 顶部(y=0)，贴顶即可落在条上；
    //       不依赖 Getheight()——它对本 layer 常返回整层/窗口高度，会令数字偏下。
    int  textW = pFont->CalcTextWidth(text);
    UINT barW  = pCanvas->Getwidth();
    int  cx = (static_cast<int>(barW) - textW) / 2;
    int  cy = 1;   // 紧贴血条顶部约 1px 即落在条上（条约 14px 高，12px 字近似居中）
    if (cx < 0) cx = 0;

    pCanvas->DrawTextA(cx, cy, text, pFont);

    // ===== 图标下方百分比（原生数字贴图，xx.x%）=====
    if (!g_pCanvasHpBack) {
        g_pCanvasHpBack = get_unknown(get_rm()->GetObjectA(L"UI/UIWindow.img/MobHPRatioInfo/mob/0/backgrnd"));
    }
    if (g_pCanvasHpBack) {
        pCanvas->Copy(0, 37, g_pCanvasHpBack);
    }

    if (!g_pPropHpNum) {
        g_pPropHpNum = get_rm()->GetObjectA(L"UI/UIWindow.img/MobHPRatioInfo/num").GetUnknown();
    }
    if (g_pPropHpNum) {
        char sRatio[20];
        float fRatio = static_cast<float>(curHp) / static_cast<float>(maxHp);
        if (fRatio > 0.99f) {
            sprintf_s(sRatio, _countof(sRatio), "100%%");
        } else {
            sprintf_s(sRatio, _countof(sRatio), "%.1f%%", fRatio * 100.0f);
        }
        int nRatioLeft = fRatio > 0.99f ? 7 : (fRatio >= 0.1f ? 5 : 11);
        draw_text_by_image(pCanvas, nRatioLeft, 42, sRatio, g_pPropHpNum, 1);
    }
}


} // namespace

// 扩展血条 layer 高度，给图标下方百分比（xx.x%）预留空间。
// sub_40B947(v207) 返回 backgrnd 图的高，仅喂给 CreateLayer 的 uHeight（层高），
// 与层宽(uWidth)无关，不会干扰全宽血条补丁。+16 让 y=37/42 的百分比不被裁掉。
using GetHeight_t = unsigned int(__thiscall*)(IWzCanvas*);
static GetHeight_t s_fnGetHeight = reinterpret_cast<GetHeight_t>(0x40B947);

unsigned int __fastcall GetHeight_hook(IWzCanvas* pThis, void* /*_EDX*/) {
    unsigned int uOrig = s_fnGetHeight(pThis);
    return uOrig + 16;
}


// 全宽血条拉伸：让 Boss 血条随分辨率对齐到屏幕宽度（即“血条随分辨率改变”的功能）。
// 特征码命中背景层宽常量 800 / 血条宽常量 793，改成 nScreenWidth / nScreenWidth-7。
// 这两个常量在 Angel 里是设计基准宽度，改全屏宽后由游戏自身的居中/边距逻辑处理，跨分辨率正确。
// 使用安静扫描 GetAddressByPatternQuiet：特征码找不到时仅跳过（不弹框），不影响其它功能。
// 首次 patch 把 800 改成当前分辨率后，内存里不再有 800，
// 下次切分辨率再扫 B8 20 03 00 00 会找不到。缓存地址后直接 Patch4。
static uintptr_t g_uBossBgAddr   = 0;
static uintptr_t g_uBossFillAddr = 0;

void PatchBossHPBar(int nScreenWidth) {
    LOG_INFO("[BossHP] PatchBossHPBar called, nScreenWidth=%d", nScreenWidth);
    if (!g_uBossBgAddr || !g_uBossFillAddr) {
        void* pBg   = GetAddressByPatternQuiet(NULL, "B8 20 03 00 00 2B 45 BC");
        void* pFill = GetAddressByPatternQuiet(NULL, "B9 19 03 00 00 2B 4D BC");
        if (!pBg || !pFill) {
            LOG_WARN("[BossHP] 血条宽度特征码未命中，跳过全宽血条补丁");
            return;
        }
        g_uBossBgAddr   = reinterpret_cast<uintptr_t>(pBg) + 1;
        g_uBossFillAddr = reinterpret_cast<uintptr_t>(pFill) + 1;
        LOG_INFO("[BossHP] 首次扫描成功 bg=0x%08X fill=0x%08X", g_uBossBgAddr, g_uBossFillAddr);
    }
    Patch4(g_uBossBgAddr,   nScreenWidth);
    Patch4(g_uBossFillAddr, nScreenWidth - 7);
}

// 挂载 ShowMobHPTag 钩子（Boss 血条数值显示）
void AttachMobHpTagMod() {
    if (AttachHook(reinterpret_cast<void**>(&CField_ShowMobHPTag), CastHook(&ShowMobHPTag_hook)))
        LOG_INFO("[BossHP] ShowMobHPTag hook attached (0x005336CA)");
    else
        LOG_ERROR("[BossHP] ShowMobHPTag hook attach failed");

    PatchCall(0x00533AFD, &GetHeight_hook);   // 层高 +16，给百分比留空间（仅层高，不碰层宽）
    LOG_INFO("[BossHP] HP bar layer height +16 hooked (0x00533AFD)");
}
