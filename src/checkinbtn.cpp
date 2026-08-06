// ============================================================
// checkinbtn.cpp  —  签到按钮（Gr2D直建图层版本）
//
// 不使用 CWnd，直接创建 Gr2D 图层，z=-500。
// 优先从 Wz 加载贴图（Copy 方式，参考 tempstat.cpp），
// 贴图不存在则回退到程序化绘制。
// ============================================================

#include "pch.h"
#include "checkinbtn.h"
#include "hook.h"
#include "wvs/util.h"
#include "wvs/clientsocket.h"
#include "wvs/wndman.h"
#include "wvs/wnd.h"
#include "ztl/ztl.h"

#include <windows.h>
#include <cmath>

// ---- 引擎 UI 音效（0x00989588，与 dailycheckin.cpp / uiDamageRank.cpp 一致） ----
static auto play_ui_sound = reinterpret_cast<void(__cdecl*)(const wchar_t*)>(0x00989588);

// ------------------------------------------------------------------
static constexpr int kBtnW        = 36;
static constexpr int kBtnH        = 36;
// Below statusbar layer z 0xC00615D0 (-1073343024) so the expanded chat
// panel draws over this button; still inside native UI z band (above world).
static constexpr int kLayerZ      = -1073343500;
static constexpr int kDefPadX     = 10;
static constexpr int kAnimPeriod  = 1200;

static constexpr unsigned int COL_BG_NORMAL  = 0xD0202020;
static constexpr unsigned int COL_BG_HOVER   = 0xD8303038;
static constexpr unsigned int COL_BG_GLOW    = 0xD0E09020;
static constexpr unsigned int COL_BG_HOVERHI = 0xE0F0A828;
static constexpr unsigned int COL_BORDER     = 0xFF606060;
static constexpr unsigned int COL_BORDER_HI  = 0xFFFFD200;
static constexpr unsigned int COL_BORDER_G2  = 0xFFFFE873;
static constexpr unsigned int COL_CHECK      = 0xFF3FB24A;

// ---- WZ 贴图缓存 ----
static IWzCanvasPtr s_texNormal;
static IWzCanvasPtr s_texHover;
static IWzCanvasPtr s_texClaimed;
static bool s_texTried = false;

// ---- 图层 / 状态 ----
static IWzGr2DLayerPtr s_layer;
static IWzCanvasPtr     s_canvas;
static int  s_posX       = 0;
static int  s_posY       = 0;
static bool s_visible    = true;
static bool s_hover      = false;
static bool s_mouseDown  = false;
static bool s_created    = false;
static bool s_statusBarReady = false;   // 状态栏就绪后才允许出框（避免过早创建）

// ---- WZ 贴图加载 ----
static bool LoadCanvasByUol(const char* uol, IWzCanvasPtr& outCanvas) {
    outCanvas = IWzCanvasPtr();
    auto rm = get_rm();
    if (!rm || !uol || !*uol) return false;
    try {
        Ztl_variant_t v1(vtMissing), v2(vtMissing);
        Ztl_variant_t obj = rm->GetObjectA(Ztl_bstr_t(uol), v1, v2);
        IUnknown* unk = obj.GetUnknown(false, false);
        if (!unk) return false;
        IWzCanvas* raw = nullptr;
        HRESULT hr = unk->QueryInterface(__uuidof(IWzCanvas),
                                         reinterpret_cast<void**>(&raw));
        if (FAILED(hr) || !raw) return false;
        outCanvas = raw;
        raw->Release();
        return (outCanvas != nullptr);
    } catch (...) {
        return false;
    }
}

static void EnsureTextures() {
    if (s_texTried) return;
    s_texTried = true;
    s_texNormal  = IWzCanvasPtr();
    s_texHover   = IWzCanvasPtr();
    s_texClaimed = IWzCanvasPtr();
    LoadCanvasByUol("UI/UIWindow.img/DailyCheckin/btCheckin/normal/0",    s_texNormal);
    LoadCanvasByUol("UI/UIWindow.img/DailyCheckin/btCheckin/mouseOver/0", s_texHover);
    LoadCanvasByUol("UI/UIWindow.img/DailyCheckin/btCheckin/claimed/0",   s_texClaimed);
    if (!s_texNormal && !s_texHover && !s_texClaimed)
        s_texTried = false; // 全部失败，允许下次重试
}

// ---- 程序化绘制辅助 ----
static void FillRounded(IWzCanvasPtr c, int x, int y, int w, int h,
                        unsigned int color, int r) {
    if (!c || w <= 0 || h <= 0) return;
    if (r < 1 || w < 2 * r || h < 2 * r) {
        try { c->DrawRectangle(x, y, w, h, color); } catch (...) {}
        return;
    }
    try {
        for (int i = 0; i < r; ++i) {
            int in = r - 1 - i;
            c->DrawRectangle(x + in, y + i, w - 2 * in, 1, color);
        }
        c->DrawRectangle(x, y + r, w, h - 2 * r, color);
        for (int i = 0; i < r; ++i) {
            int in = r - 1 - i;
            c->DrawRectangle(x + in, y + h - 1 - i, w - 2 * in, 1, color);
        }
    } catch (...) {}
}

static void StrokeRounded(IWzCanvasPtr c, int x, int y, int w, int h,
                          unsigned int color, int r) {
    if (!c || w <= 0 || h <= 0) return;
    if (r < 1 || w < 2 * r || h < 2 * r) {
        try {
            c->DrawRectangle(x, y, w, 1, color);
            c->DrawRectangle(x, y + h - 1, w, 1, color);
            c->DrawRectangle(x, y, 1, h, color);
            c->DrawRectangle(x + w - 1, y, 1, h, color);
        } catch (...) {}
        return;
    }
    try {
        c->DrawRectangle(x + r, y,           w - 2 * r, 1, color);
        c->DrawRectangle(x + r, y + h - 1,   w - 2 * r, 1, color);
        c->DrawRectangle(x,     y + r,       1, h - 2 * r, color);
        c->DrawRectangle(x + w - 1, y + r,   1, h - 2 * r, color);
        for (int i = 0; i < r; ++i) {
            int in = r - 1 - i;
            c->DrawRectangle(x + in,         y + i,         1, 1, color);
            c->DrawRectangle(x + w - 1 - in, y + i,         1, 1, color);
            c->DrawRectangle(x + in,         y + h - 1 - i, 1, 1, color);
            c->DrawRectangle(x + w - 1 - in, y + h - 1 - i, 1, 1, color);
        }
    } catch (...) {}
}

static void DrawCheckMark(IWzCanvasPtr c, int x, int y, unsigned int col) {
    if (!c) return;
    try {
        for (int row = 0; row < 3; ++row) {
            int x0 = 1 + row * 2;
            int y0 = 2 + row * 2;
            c->DrawRectangle(x + x0, y + y0, 2, 2, col);
        }
        c->DrawRectangle(x + 7, y + 4, 2, 2, col);
        c->DrawRectangle(x + 9, y + 2, 2, 2, col);
    } catch (...) {}
}

static void DrawGiftIcon(IWzCanvasPtr c, int x, int y,
                         unsigned int bodyCol, unsigned int ribbonCol,
                         unsigned int borderCol) {
    if (!c) return;
    try {
        c->DrawRectangle(x - 5, y - 1, 10, 9, bodyCol);
        c->DrawRectangle(x - 5, y - 1, 10, 1, borderCol);
        c->DrawRectangle(x - 5, y + 7, 10, 1, borderCol);
        c->DrawRectangle(x - 5, y - 1, 1,  9, borderCol);
        c->DrawRectangle(x + 4, y - 1, 1,  9, borderCol);
        c->DrawRectangle(x - 3, y - 4, 6, 4, ribbonCol);
        c->DrawRectangle(x - 5, y - 1, 10, 2, ribbonCol);
    } catch (...) {}
}

// ---- 主绘制：WZ 贴图优先，程序化回退 ----
static IWzCanvasPtr BuildCanvas() {
    bool claimable;
    {
        int cd = GetDailyCheckinClaimableDay();
        claimable = (cd >= 1);
    }
    bool ready = IsDailyCheckinReady();
    bool blinkOn = ((GetTickCount() / 400) & 1) == 0;

    // 选出当前 WZ 贴图
    IWzCanvasPtr tex;
    if (ready && claimable) {
        tex = (s_hover && s_texHover) ? s_texHover : s_texNormal;
    } else if (ready && !claimable) {
        tex = s_texClaimed;
    }

    // 创建正式 canvas
    IWzCanvasPtr canvas;
    PcCreateObject<IWzCanvasPtr>(L"Canvas", canvas, nullptr);
    if (!canvas) return IWzCanvasPtr();

    // ---- WZ 贴图路径（Copy 方式，参考 tempstat.cpp） ----
    if (tex) {
        canvas->Create(kBtnW, kBtnH, vtMissing, vtMissing);
        try {
            canvas->Copy(0, 0, tex);
            return canvas;
        } catch (...) {}
    }

    // ---- 程序化回退 ----
    canvas->Create(kBtnW, kBtnH, vtMissing, vtMissing);

    float breath = 1.0f;
    if (ready && claimable) {
        float t = (float)(GetTickCount() % kAnimPeriod) / (float)kAnimPeriod;
        breath = 0.7f + 0.3f * (float)sin(t * 2.0 * 3.14159);
    }

    unsigned int bgCol, borderCol;
    if (!ready) {
        bgCol = 0x80101010;
        borderCol = 0x80404040;
    } else if (claimable) {
        unsigned int base = s_hover ? COL_BG_HOVERHI : COL_BG_GLOW;
        unsigned int a = (unsigned int)((float)((base >> 24) & 0xFF) * breath);
        unsigned int r = (unsigned int)((float)((base >> 16) & 0xFF) * breath);
        unsigned int g = (unsigned int)((float)((base >> 8)  & 0xFF) * breath);
        unsigned int b = (unsigned int)((float)((base)       & 0xFF) * breath);
        if (a > 255) a = 255; if (r > 255) r = 255;
        if (g > 255) g = 255; if (b > 255) b = 255;
        bgCol = (a << 24) | (r << 16) | (g << 8) | b;
        borderCol = blinkOn ? COL_BORDER_HI : COL_BORDER_G2;
    } else {
        bgCol = s_hover ? COL_BG_HOVER : COL_BG_NORMAL;
        borderCol = COL_BORDER;
    }

    int rr = 4;
    FillRounded(canvas, 0, 0, kBtnW, kBtnH, bgCol, rr);
    StrokeRounded(canvas, 0, 0, kBtnW, kBtnH, borderCol, rr);

    int cx = kBtnW / 2, cy = kBtnH / 2;
    if (!ready) {
        canvas->DrawRectangle(cx - 1, cy - 1, 2, 2, 0x80505050);
    } else if (claimable) {
        DrawGiftIcon(canvas, cx, cy,
                     blinkOn ? 0xFFFFE060 : 0xFFFFD040,
                     0xFFF04040, 0xFFC08000);
    } else {
        DrawCheckMark(canvas, cx - 5, cy - 4, COL_CHECK);
    }

    return canvas;
}

// ---- 图层操作 ----
static void Redraw() {
    if (!s_layer) return;
    IWzCanvasPtr canvas = BuildCanvas();
    if (!canvas) return;
    s_layer->RemoveCanvas(0);
    s_layer->InsertCanvas(canvas, 0, 255, 255, 100, 100);
    s_canvas = canvas;
}

static void EnsureCreated() {
    if (s_created) return;

    EnsureTextures();

    auto gr = get_gr();
    if (!gr) return;

    int sw = get_screen_width(), sh = get_screen_height();
    s_posX = kDefPadX;
    s_posY = sh / 2 + 75;

    IWzCanvasPtr initialCanvas = BuildCanvas();
    if (!initialCanvas) return;

    s_layer = gr->CreateLayer(0, 0, kBtnW, kBtnH, kLayerZ,
                              static_cast<IUnknown*>(initialCanvas),
                              vtMissing);
    if (!s_layer) return;

    // 绑定 HUD origin — Gr2D 必须设置 origin 才能渲染
    {
        IUnknownPtr hudOrigin;
        if (CWndMan::IsInstantiated()) {
            auto wndMan = CWndMan::GetInstance();
            if (wndMan) {
                hudOrigin = static_cast<IUnknown*>(wndMan->GetOrgWindowEx(CWnd::Origin_LT));
            }
        }
        if (hudOrigin) {
            s_layer->origin = static_cast<IUnknown*>(hudOrigin);
        }
    }
    s_layer->width   = kBtnW;
    s_layer->height  = kBtnH;
    s_layer->color   = 0xFFFFFFFF;
    s_layer->visible = 1;
    s_layer->RelMove(s_posX, s_posY);

    s_canvas  = initialCanvas;
    s_created = true;

    // 预热引擎音效缓存：首次调用会从 Sound.wz 加载到内存，之后 hover 时零延迟
    // 初始化时播放一次无法避免，但之后每次鼠标滑入都是直接从缓存取出
    play_ui_sound(L"BtMouseOver");
}

// ---- 输入处理 ----
static bool HitTest(int screenX, int screenY) {
    if (!s_visible || !s_layer) return false;
    if (screenX < s_posX || screenY < s_posY ||
        screenX >= s_posX + kBtnW || screenY >= s_posY + kBtnH)
        return false;
    return true;
}

bool CheckinButton_HandleMouseMessage(UINT msg, WPARAM wParam, LPARAM lParam,
                                      LRESULT* /*plResult*/) {
    if (!s_created || !s_visible || !s_layer || s_layer->visible != 1) return false;

    int screenX = static_cast<short>(lParam & 0xFFFF);
    int screenY = static_cast<short>((lParam >> 16) & 0xFFFF);

    if (msg == WM_MOUSEMOVE) {
        bool inside = HitTest(screenX, screenY);
        if (inside != s_hover) {
            s_hover = inside;
            if (inside) play_ui_sound(L"BtMouseOver");  // 鼠标进入按钮 → 悬停音效
            Redraw();
        }
        return false;
    }
    if (msg == WM_LBUTTONDOWN) {
        if (HitTest(screenX, screenY)) {
            s_mouseDown = true;
            Redraw();
        }
        return false;
    }
    if (msg == WM_LBUTTONUP) {
        if (s_mouseDown && HitTest(screenX, screenY)) {
            ToggleDailyCheckinWindow();
        }
        s_mouseDown = false;
        Redraw();
        return false;
    }
    return false;
}

// ---- 更新循环 ----
void CheckinButton_Update() {
    if (!s_visible || !s_statusBarReady) return;

    EnsureTextures();

    {
        static int lastSW = 0, lastSH = 0;
        int sw = get_screen_width(), sh = get_screen_height();
        if (sw != lastSW || sh != lastSH) {
            lastSW = sw;  lastSH = sh;
            s_posX = kDefPadX;
            s_posY = sh / 2 + 75;
            if (s_layer) s_layer->RelMove(s_posX, s_posY);
        }
    }

    // 只有「服务端已配置 + 等级达标 + 当前有可签到天数」时才出框；否则连框都不要有。
    // ready 由服务端快照置位，而服务端已对「未上架 / 低等级」拦截发包，故 ready 即代表已通过服务端校验。
    bool show = IsDailyCheckinReady() && (GetDailyCheckinClaimableDay() >= 1);
    if (!show) {
        if (s_layer) s_layer->visible = 0;   // 隐藏整个图层，不画任何框
        return;
    }

    if (!s_created) EnsureCreated();
    if (s_layer && s_layer->visible != 1) s_layer->visible = 1;

    static DWORD lastTick = 0;
    DWORD now = GetTickCount();
    if (now - lastTick < 400) return;
    lastTick = now;

    Redraw();
}

// ---- 初始化 Hook ----
static void OnStatusBarReady() {
    if (s_statusBarReady) return;
    s_statusBarReady = true;
    EnsureTextures();   // 仅预热贴图；真正的图层交由 CheckinButton_Update 在判定「有可签到」时才创建
}

using t_StatusBarOnCreate = void(__thiscall*)(void*, void*);
static t_StatusBarOnCreate StatusBarOnCreate_orig =
    reinterpret_cast<t_StatusBarOnCreate>(0x008D01B2);

void __fastcall StatusBarOnCreate_hook(void* pThis, void* /*edx*/, void* pData) {
    StatusBarOnCreate_orig(pThis, pData);
    OnStatusBarReady();
}

void AttachCheckinBtnMod() {
    ATTACH_HOOK(StatusBarOnCreate_orig, StatusBarOnCreate_hook);
}
