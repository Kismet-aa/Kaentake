// ============================================================
// hudbuttons.cpp  —  签到按钮（Gr2D直建图层版本）
//
// 不使用 CWnd，直接创建 Gr2D 图层，z=-500。
// 优先从 Wz 加载贴图（Copy 方式，参考 tempstat.cpp），
// 贴图不存在则回退到程序化绘制。
// ============================================================

#include "pch.h"
#include "hudbuttons.h"
#include "hook.h"
#include "wvs/util.h"
#include "wvs/clientsocket.h"
#include "wvs/wndman.h"
#include "wvs/wnd.h"
#include "ztl/ztl.h"
#include "cashshopwnd.h"
#include "damageskin_share.h"


#include <windows.h>
#include <cmath>
#include <vector>

// ---- 引擎 UI 音效（0x00989588，与 dailycheckin.cpp / uiDamageRank.cpp 一致） ----
static auto play_ui_sound = reinterpret_cast<void(__cdecl*)(const wchar_t*)>(0x00989588);

// ------------------------------------------------------------------
static constexpr int kBtnW        = 36;
static constexpr int kBtnH        = 36;
// normal/0 升级开场用 136x136 大画布（图片居中显示），播完后缩回 36x36 常态按钮
static constexpr int kLvUpW       = 136;
static constexpr int kLvUpH       = 136;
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

// ---- WZ 动画：预加载每套 Animation 的所有单帧 canvas + 每帧 delay ----
// normal/{0,1,2} 下每帧 normal/{a}/{i} 是单张 canvas，get_unknown 可取；
// 逐帧 InsertCanvas 到 s_layer 主层，按 WZ delay 手动推进（不依赖 CreateAnimLayer overlay）。
struct AnimClip {
    std::vector<IWzCanvasPtr> frames;
    std::vector<int>          delays; // 每帧 delay(ms)
    bool empty() const { return frames.empty(); }
};
static AnimClip s_clipLvUp;   // normal/0 升级开场，播放一次
static AnimClip s_clipIdle;   // normal/1 常驻循环
static AnimClip s_clipReady;  // normal/2 可签到循环
// normal/0 帧图重绘到 136x136 画布（图片居中），用于开场放大显示
static AnimClip s_clipLvUpCentered;
static bool     s_animTried = false;
static bool     s_levelReadyNotified = false; // 升级开场是否已播过
static DWORD    s_lvUpStartTick = 0;          // 开场动画起始 tick
static constexpr DWORD kLvUpMaxMs = 3000;     // 开场动画时长兜底(按 normal/0 delay 总和调整)

// 当前播放状态
static AnimClip* s_playClip   = nullptr;
static int       s_playFrame  = 0;
static DWORD     s_playFrameTick = 0;
static bool      s_playRepeat = true;

// ---- 图层 / 状态 ----
static IWzGr2DLayerPtr s_layer;
static IWzCanvasPtr     s_canvas;
static int  s_posX       = 0;   // 图层左上角（由中心推导，仅作落点记录）
static int  s_posY       = 0;
static int  s_centerX    = 0;    // 按钮几何中心（缩放锚点，136?36 切换时不动）
static int  s_centerY    = 0;
static int  s_btnW       = 36;   // 实际按钮尺寸（按帧图自适应，用于命中区）
static int  s_btnH       = 36;
static bool s_visible    = true;
static bool s_hover      = false;
static bool s_mouseDown  = false;
static bool s_created    = false;
static bool s_statusBarReady = false;   // 状态栏就绪后才允许出框（避免过早创建）

// ---- WZ 逐帧加载 ----
static void LoadAnimFrames(const wchar_t* prefix, AnimClip& clip) {
    for (int i = 0; i < 64; ++i) {
        wchar_t path[160];
        swprintf(path, _countof(path), L"%s/%d", prefix, i);
        IWzCanvasPtr c;
        try { c = get_unknown(get_rm()->GetObjectA(path)); } catch (...) { c = nullptr; }
        if (!c) break;
        clip.frames.push_back(c);
        int d = 100;
        try {
            IWzPropertyPtr fp = get_rm()->GetObjectA(path).GetUnknown();
            if (fp) {
                Ztl_variant_t v = fp->item[L"delay"];
                if (v.vt == VT_I4) d = v.lVal;
                else if (v.vt == VT_I2) d = v.iVal;
            }
        } catch (...) {}
        clip.delays.push_back(d > 0 ? d : 100);
    }
}

static void EnsureTextures() {
    if (s_animTried) return;
    static int s_animRetry = 0;
    s_animTried = true;
    LoadAnimFrames(L"UI/UIWindow.img/DailyCheckin/btCheckin/normal/0", s_clipLvUp);
    LoadAnimFrames(L"UI/UIWindow.img/DailyCheckin/btCheckin/normal/1", s_clipIdle);
    LoadAnimFrames(L"UI/UIWindow.img/DailyCheckin/btCheckin/normal/2", s_clipReady);
    // if any clip is still empty and retries not exhausted (WZ may not be ready yet), allow retry next frame;
    // stop only when all three succeed or retry cap hit, so normal/0 early failure does not permanently kill lv-up intro.
    if ((s_clipLvUp.empty() || s_clipIdle.empty() || s_clipReady.empty()) && s_animRetry < 600) {
        s_animTried = false;
        ++s_animRetry;
    }
    // 把 normal/0 各帧重绘到 136x136 画布并居中（若帧图比 136 大则等比缩到 136 内）
    if (!s_clipLvUp.empty() && s_clipLvUpCentered.empty()) {
        for (size_t i = 0; i < s_clipLvUp.frames.size(); ++i) {
            IWzCanvasPtr src = s_clipLvUp.frames[i];
            IWzCanvasPtr dst;
            PcCreateObject<IWzCanvasPtr>(L"Canvas", dst, nullptr);
            if (!dst) { s_clipLvUpCentered = AnimClip(); break; }
            dst->Create(kLvUpW, kLvUpH, vtMissing, vtMissing);
            UINT sw = 0, sh = 0;
            try { sw = src->width; sh = src->height; } catch (...) {}
            if (sw > 0 && sh > 0) {
                // 等比缩放使最长边不超过 136，然后居中
                int nw = (int)sw, nh = (int)sh;
                if (nw > kLvUpW || nh > kLvUpH) {
                    double r = (double)kLvUpW / (nw >= nh ? nw : nh);
                    nw = (int)(nw * r); nh = (int)(nh * r);
                }
                int ox = (kLvUpW - nw) / 2;
                int oy = (kLvUpH - nh) / 2;
                try {
                    dst->CopyEx(ox, oy, src, CANVAS_ALPHATYPE::CA_REMOVEALPHA,
                                nw, nh, 0, 0, (int)sw, (int)sh, vtMissing);
                } catch (...) {}
            }
            s_clipLvUpCentered.frames.push_back(dst);
            s_clipLvUpCentered.delays.push_back(s_clipLvUp.delays[i]);
        }
    }
}

// 当前开场/常态播放时图层应使用的尺寸
static inline int PlayCanvasW(AnimClip* clip) {
    return (clip == &s_clipLvUp || clip == &s_clipLvUpCentered) ? kLvUpW : kBtnW;
}
static inline int PlayCanvasH(AnimClip* clip) {
    return (clip == &s_clipLvUp || clip == &s_clipLvUpCentered) ? kLvUpH : kBtnH;
}
static inline bool IsPlayingIntro() {
    return s_playClip == &s_clipLvUp || s_playClip == &s_clipLvUpCentered;
}

// ---- 极简回退：三套动画都加载失败时才画占位方块 ----
static IWzCanvasPtr BuildFallbackCanvas() {
    IWzCanvasPtr canvas;
    PcCreateObject<IWzCanvasPtr>(L"Canvas", canvas, nullptr);
    if (!canvas) return IWzCanvasPtr();
    canvas->Create(kBtnW, kBtnH, vtMissing, vtMissing);
    try { canvas->DrawRectangle(0, 0, kBtnW, kBtnH, COL_BG_NORMAL); } catch (...) {}
    return canvas;
}

// ---- 以按钮中心为锚点重定位图层：保持 s_centerX/Y 几何中心不动，缩放时原地放大/缩小 ----
static void RelMoveCentered(int pw, int ph) {
    if (!s_layer) return;
    s_posX = s_centerX - pw / 2;
    s_posY = s_centerY - ph / 2;
    try { s_layer->RelMove(s_posX, s_posY); } catch (...) {}
}

// ---- 播放控制：切换动画 clip（repeat=false=GA_FIRST 播到末帧停） ----
static void PlayAnim(AnimClip* clip, bool repeat) {
    if (!s_layer || !clip || clip->empty()) return;
    // 开场动画使用 136x136 居中版本
    AnimClip* useClip = clip;
    if (clip == &s_clipLvUp && !s_clipLvUpCentered.empty()) useClip = &s_clipLvUpCentered;
    if (useClip == s_playClip && s_playRepeat == repeat) return; // 同 clip 不重启
    s_playClip    = useClip;
    s_playRepeat  = repeat;
    s_playFrame   = 0;
    s_playFrameTick = GetTickCount();
    try {
        s_layer->RemoveCanvas(0);
        s_layer->InsertCanvas(useClip->frames[0], 0, 255, 255, 100, 100);
        // 图层尺寸贴合当前播放画布（开场 136x136，常态 36x36）；
        // 以按钮中心为锚点重定位，使 136->36 切换时中心不动（消除"向左上缩"的移动感）。
        int pw = PlayCanvasW(useClip), ph = PlayCanvasH(useClip);
        s_btnW = pw; s_btnH = ph;
        s_layer->width = pw; s_layer->height = ph;
        RelMoveCentered(pw, ph);
    } catch (...) {}
}

// ---- 按 delay 推进帧（每帧 Update 调一次，仅在 delay 到期时换 InsertCanvas） ----
static void AdvancePlayback() {
    if (!s_layer || !s_playClip || s_playClip->empty()) return;
    DWORD now = GetTickCount();
    bool changed = false;
    while (true) {
        int d = s_playClip->delays[s_playFrame];
        DWORD elapsed = now - s_playFrameTick;
        if (elapsed < (DWORD)d) break;
        s_playFrameTick += d;
        if (s_playFrame + 1 < (int)s_playClip->frames.size()) {
            s_playFrame++;
        } else {
            if (s_playRepeat) s_playFrame = 0;          // 循环
            else { s_playFrame = (int)s_playClip->frames.size() - 1; break; } // GA_FIRST 停末帧
        }
        changed = true;
    }
    if (changed) {
        try {
            s_layer->RemoveCanvas(0);
            s_layer->InsertCanvas(s_playClip->frames[s_playFrame], 0, 255, 255, 100, 100);
        } catch (...) {}
    }
}

static void EnsureCreated() {
    if (s_created) return;

    EnsureTextures();

    auto gr = get_gr();
    if (!gr) return;

    int sw = get_screen_width(), sh = get_screen_height();
    s_posX = kDefPadX;
    s_posY = sh / 2 + 50;
    // 按钮几何中心：以 36x36 常态按钮的中心为固定锚点，136->36 缩放时中心不动
    s_centerX = kDefPadX + kBtnW / 2;
    s_centerY = sh / 2 + 50 + kBtnH / 2;

    // 初始画面优先用常态 idle 第一帧（正常按钮图标），避免未 ready 时露出黑框占位；
    // 若动画尚未加载（异常兜底）才保留黑框。
    IWzCanvasPtr initialCanvas;
    if (!s_clipIdle.empty()) initialCanvas = s_clipIdle.frames[0];
    else initialCanvas = BuildFallbackCanvas();
    if (!initialCanvas) return;

    s_layer = gr->CreateLayer(0, 0, s_btnW, s_btnH, kLayerZ,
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
    s_layer->width   = s_btnW;
    s_layer->height  = s_btnH;
    s_layer->color   = 0xFFFFFFFF;
    s_layer->visible = 1;
    RelMoveCentered(s_btnW, s_btnH);

    s_canvas  = initialCanvas;
    s_created = true;

    // 预热引擎音效缓存：首次调用会从 Sound.wz 加载到内存，之后 hover 时零延迟
    // 初始化时播放一次无法避免，但之后每次鼠标滑入都是直接从缓存取出
    play_ui_sound(L"BtMouseOver");
}

// ---- 光标轮询（不依赖 TranslateMessage 消息链路；地图上 MOUSEMOVE 不到达按钮） ----
static bool CSGetGameCursor(POINT& pt) {
    void* pInput = *reinterpret_cast<void**>(0x00BEC33C);
    if (!pInput) return false;
    using GetCursorPosFn = void(__thiscall*)(void*, POINT*);
    auto fnGetCursorPos = reinterpret_cast<GetCursorPosFn>(0x0059A388);
    pt.x = 0; pt.y = 0;
    fnGetCursorPos(pInput, &pt);
    return true;
}

// ---- 输入处理 ----
static bool HitTest(int screenX, int screenY) {
    if (!s_visible || !s_layer) return false;
    // 以按钮中心为锚点判定命中区（与 RelMoveCentered 一致）
    int left   = s_centerX - s_btnW / 2;
    int top    = s_centerY - s_btnH / 2;
    if (screenX < left  || screenY < top ||
        screenX >= left + s_btnW || screenY >= top + s_btnH)
        return false;
    return true;
}

bool CheckinButton_HandleMouseMessage(UINT msg, WPARAM wParam, LPARAM lParam,
                                      LRESULT* /*plResult*/) {
    if (!s_created || !s_visible || !s_layer || s_layer->visible != 1) return false;

    int screenX = static_cast<short>(lParam & 0xFFFF);
    int screenY = static_cast<short>((lParam >> 16) & 0xFFFF);

    // 方案 B：hover 不换动画，仅播放悬停音效，不触发 Redraw（避免重启循环动画）
    if (msg == WM_MOUSEMOVE) {
        bool inside = HitTest(screenX, screenY);
        if (inside && !s_hover) play_ui_sound(L"BtMouseOver");
        s_hover = inside;
        return false;
    }
    if (msg == WM_LBUTTONDOWN) {
        if (HitTest(screenX, screenY)) {
            s_mouseDown = true;
            play_ui_sound(L"BtMouseClick");
        }
        return false;
    }
    if (msg == WM_LBUTTONUP) {
        if (s_mouseDown && HitTest(screenX, screenY)) {
            ToggleDailyCheckinWindow();
        }
        s_mouseDown = false;
        return false;
    }
    return false;
}

// ---- 更新循环 ----
// 由服务端 dailyCheckinClose 包调用：下架/未开放时隐藏左侧按钮（与 ready 解耦，纯显隐）。
void CheckinButton_SetVisible(bool v) {
    s_visible = v;
    if (s_layer) { try { s_layer->visible = v ? 1 : 0; } catch (...) {} }
}
void CheckinButton_Update() {
    if (!s_visible || !s_statusBarReady) return;

    EnsureTextures();

    // 悬停音效轮询：TranslateMessage 链路在地图上可能收不到 MOUSEMOVE
    {
        POINT pt{};
        if (CSGetGameCursor(pt)) {
            const bool inside = HitTest(pt.x, pt.y);
            if (inside && !s_hover) play_ui_sound(L"BtMouseOver");
            s_hover = inside;
        }
    }

    {
        static int lastSW = 0, lastSH = 0;
        int sw = get_screen_width(), sh = get_screen_height();
        if (sw != lastSW || sh != lastSH) {
            lastSW = sw;  lastSH = sh;
            s_posX = kDefPadX;
            s_posY = sh / 2 + 50;
            // 按钮几何中心随分辨率更新（以 36x36 常态按钮中心为锚点）
            s_centerX = kDefPadX + kBtnW / 2;
            s_centerY = sh / 2 + 50 + kBtnH / 2;
            // 以中心为锚点重定位（保持当前播放画布尺寸，中心不动）
            if (s_layer) RelMoveCentered(s_btnW, s_btnH);
        }
    }

    bool ready = IsDailyCheckinReady();
    bool claimable = (GetDailyCheckinClaimableDay() >= 1);

    // 先确保图层已创建并可见。ready=false（未收到快照/未到开启等级）时仍保持可见可点，
    // 点击发 OPEN 请求去探测快照；否则会陷入「不显示->点不到->发不出 OPEN->收不到快照->永不 ready」死锁。
    // 状态栏就绪后按钮即始终可见，ready 仅控制常态动画(idle/ready)与 claimable，不再决定是否显示。
    if (!s_created) EnsureCreated();
    if (!s_layer) return;
    if (s_layer->visible != 1) s_layer->visible = 1;

    // 未收到快照（ready=false）：用常态 idle 图标显示（替代黑框占位），保持图层可见可点；
    // 玩家点击会发 OPEN 请求探测快照，收到快照后 ready 变 true 再播开场/常态。不隐藏。
    if (!ready) {
        s_levelReadyNotified = false;
        if (!s_clipIdle.empty() && s_playClip != &s_clipIdle) {
            PlayAnim(&s_clipIdle, true); // 常态常驻动画
        }
        AdvancePlayback();
        return;
    }

    // 升级开场：ready 首次成立时播放 normal/0 一次(GA_FIRST)
    if (!s_levelReadyNotified) {
        s_levelReadyNotified = true;
        if (!s_clipLvUp.empty()) {
            PlayAnim(&s_clipLvUp, false);
            s_lvUpStartTick = GetTickCount();
            AdvancePlayback();
            return; // 开场期间不处理常态切换
        }
        // 无开场动画则直接进入常态
    }

    // 开场动画进行中：播完末帧（GA_FIRST 停末帧）或超时(兜底)后按可领与否分流
    if (IsPlayingIntro()) {
        DWORD now = GetTickCount();
        bool introDone = (s_playFrame >= (int)s_playClip->frames.size() - 1)
                         || (now - s_lvUpStartTick >= kLvUpMaxMs);
        if (introDone) {
            AnimClip* t = claimable ? &s_clipReady : &s_clipIdle;
            if (!t->empty()) PlayAnim(t, true); // GA_REPEAT，图层缩回 36x36，坐标不动
        }
        AdvancePlayback();
        return; // 开场期间锁定，不响应常态切换
    }

    // 常态：按 claimable 在 normal/2(可领) 与 normal/1(常驻) 间切换
    // 签到完成后 claimable 变 false 会自动切回 normal/1
    AnimClip* t = claimable ? &s_clipReady : &s_clipIdle;
    if (!t->empty() && t != s_playClip) PlayAnim(t, true); // GA_REPEAT
    AdvancePlayback();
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
// ============================================================
// 商城左侧按钮（合并自 cashshopbtn.cpp）
//
// 不使用 CWnd，直接创建 Gr2D 图层，由 bypass.cpp 的
// CWndMan::TranslateMessage_hook 转发鼠标，绝不抢键盘焦点。
// 行为：
//  1. 屏幕左侧固定一个按钮；点击打开商城窗口(SendOpenRequest)。
//  2. 鼠标悬停按钮时，在按钮右侧展开一个灰色半透明圆角矩形浮窗，
//     浮窗内绘制“当前已应用伤害皮肤”的图标；浮窗带缓动(从宽+淡入)。
//  3. 点击浮窗内的皮肤图标，直接打开商城并跳到“伤害皮肤”子页(tab99/cat1)。
// ============================================================

// 商城按钮专属常量（不与签到按钮同名静态量冲突）
static constexpr int kCSBtnCYOff  = 50 + kBtnH + 8;   // 位于签到按钮正下方
static constexpr int kCSPanelW    = 170;
static constexpr int kCSPanelH    = 56;
static constexpr int kCSPanelGap  = 6;                // 浮窗到按钮右侧的间距
static constexpr unsigned int kCSPanelCol = 0xAA202028; // 深色半透明圆角面板
static constexpr int kCSPanelR    = 8;                // 圆角半径
static constexpr DWORD kCSAnimMs  = 220;              // 缓动时长(ms)
static constexpr int kCSIconPad   = 4;                // 图标内边距

// 商城按钮状态（cs_ 前缀，避免与签到按钮同名静态变量冲突）
static IWzGr2DLayerPtr cs_btnLayer;
static IWzCanvasPtr     cs_btnCanvas;
static IWzGr2DLayerPtr cs_panelLayer;
static IWzCanvasPtr     cs_panelCanvas;
static int  cs_centerX = 0, cs_centerY = 0;
static int  cs_posX = 0, cs_posY = 0;
static bool cs_created = false;
static bool cs_visible = true;
static bool cs_hover = false;
static bool cs_panelShownLog = false;
static bool cs_mouseDown = false;

// 浮窗动画：cs_panelAnim 0..1，目标可见性 cs_panelTarget
static bool  cs_panelTarget = false;
static float cs_panelAnim = 0.0f;
static bool  cs_panelBuilt = false;
static int   cs_panelSkin = -1;

// 圆角矩形填充（逐行画，四角留透明）
// solid ellipse fill (row by row; IWzCanvas has no DrawEllipse)
static void CSDrawDisc(IWzCanvasPtr c, int x, int y, int w, int h, unsigned int color) {
    if (!c || w <= 0 || h <= 0) return;
    int cx = x + w / 2, cy = y + h / 2;
    int rx = w / 2, ry = h / 2;
    for (int dy = -ry; dy <= ry; ++dy) {
        int yy = cy + dy;
        long long t = (long long)ry * ry - (long long)dy * dy;
        if (t < 0) continue;
        int hx = (int)((double)rx * std::sqrt((double)t) / ry + 0.5);
        c->DrawRectangle(cx - hx, yy, hx * 2 + 1, 1, color);
    }
}

static void CSFillRounded(IWzCanvasPtr c, int x0, int y0, int x1, int y1, unsigned int color, int r) {
    if (!c) return;
    int w = x1 - x0, h = y1 - y0;
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r <= 0) { c->DrawRectangle(x0, y0, w, h, color); return; }
    // 三条直边
    c->DrawRectangle(x0 + r, y0, w - 2 * r, r, color);
    c->DrawRectangle(x0, y0 + r, w, h - 2 * r, color);
    c->DrawRectangle(x0 + r, y1 - r, w - 2 * r, r, color);
    // 四个圆角：逐行画中间段
    for (int i = 0; i < r; ++i) {
        int len = (int)(r - std::sqrt((double)(r * r - (i + 0.5) * (i + 0.5))));
        c->DrawRectangle(x0 + len, y0 + i, w - 2 * len, 1, color);
        c->DrawRectangle(x0 + len, y1 - 1 - i, w - 2 * len, 1, color);
    }
}

// 程序化绘制按钮：优先显示当前伤害皮肤缩略图，无图时回退金币
static IWzCanvasPtr CSBuildButtonCanvas() {
    IWzCanvasPtr canvas;
    PcCreateObject<IWzCanvasPtr>(L"Canvas", canvas, nullptr);
    if (!canvas) return IWzCanvasPtr();
    canvas->Create(kBtnW, kBtnH, vtMissing, vtMissing);
    bool drew = false;
    try {
        const int skinId = DamageSkinShare::GetActiveSkin();
        if (skinId != 0)
            drew = DamageSkinShare::DrawThumb(canvas, skinId, 2, 2, kBtnW - 4, kBtnH - 4);
    } catch (...) {}
    if (!drew) {
        try {
            CSFillRounded(canvas, 0, 0, kBtnW, kBtnH, 0xCC3A3A3A, 6);   // 深灰底
            CSDrawDisc(canvas, 9, 8, 9, 9, 0xFFE0B020);          // 金币外圈
            CSDrawDisc(canvas, 11, 10, 5, 5, 0xFFF4D860);        // 金币内亮
        } catch (...) {}
    }
    return canvas;
}

// ---- 面板字体 ----
static IWzFontPtr cs_fontTitle;   // 金色标题
static IWzFontPtr cs_fontBody;    // 白色正文
static constexpr uintptr_t kCSAddr_SetFont = 0x0046341A;  // IWzFont::SetFont(name,size,color,..)
static bool CSMakeFont(IWzFontPtr& out, unsigned long color, int size) {
    if (out) return true;
    try {
        PcCreateObject<IWzFontPtr>(L"Canvas#Font", out, nullptr);
        if (!out) return false;
        auto fn = reinterpret_cast<HRESULT(__thiscall*)(
            IWzFont*, Ztl_bstr_t, unsigned long, unsigned long, const Ztl_variant_t&)>(kCSAddr_SetFont);
        return SUCCEEDED(fn(out, L"Dotum", size, color, Ztl_variant_t(L"B")));
    } catch (...) { return false; }
}
static void CSEnsureFonts() {
    CSMakeFont(cs_fontTitle, 0xFFFFD45A, 11);
    CSMakeFont(cs_fontBody,  0xFFFFFFFF, 11);
}

// 构建浮窗面板：左侧当前皮肤缩略图 + 右侧两行提示文字
static void CSBuildPanelCanvas(int skinId) {
    // 重建画布以清空上一帧内容（避免圆角矩形 alpha 叠加累积）
    PcCreateObject<IWzCanvasPtr>(L"Canvas", cs_panelCanvas, nullptr);
    if (!cs_panelCanvas) return;
    cs_panelCanvas->Create(kCSPanelW, kCSPanelH, vtMissing, vtMissing);
    try {
        CSFillRounded(cs_panelCanvas, 0, 0, kCSPanelW, kCSPanelH, kCSPanelCol, kCSPanelR);
        // 左侧：当前皮肤缩略图（约 48x48，垂直居中）
        int thumb = kCSPanelH - 2 * kCSIconPad;
        int bx = kCSIconPad;
        int by = (kCSPanelH - thumb) / 2;
        if (thumb > 0)
            DamageSkinShare::DrawThumb(cs_panelCanvas, skinId, bx, by, thumb, thumb);
        // 右侧：标题 + 提示
        CSEnsureFonts();
        int tx = bx + thumb + 8;
        if (cs_fontTitle && cs_fontBody) {
            try {
                cs_panelCanvas->DrawTextA(tx, 12, Ztl_bstr_t("伤害皮肤"), cs_fontTitle,
                                          Ztl_variant_t(), Ztl_variant_t());
                cs_panelCanvas->DrawTextA(tx, 30, Ztl_bstr_t("点击进入选择"), cs_fontBody,
                                          Ztl_variant_t(), Ztl_variant_t());
            } catch (...) {}
        }
    } catch (...) {}
    // 重新挂到浮窗图层（画布对象已替换）
    if (cs_panelLayer) {
        try {
            cs_panelLayer->RemoveCanvas(0);
            cs_panelLayer->InsertCanvas(cs_panelCanvas, 0, 255, 255, 100, 100);
        } catch (...) {}
    }
    cs_panelBuilt = true;
    cs_panelSkin = skinId;
}

static bool CSEnsureCreated() {
    if (cs_created) return true;

    auto gr = get_gr();
    if (!gr) return false;

    int sh = get_screen_height();
    cs_posX = kDefPadX;
    cs_posY = sh / 2 + kCSBtnCYOff;
    cs_centerX = kDefPadX + kBtnW / 2;
    cs_centerY = cs_posY + kBtnH / 2;

    cs_btnCanvas = CSBuildButtonCanvas();
    if (!cs_btnCanvas) return false;

    try {
        cs_btnLayer = gr->CreateLayer(0, 0, kBtnW, kBtnH, kLayerZ,
                                       static_cast<IUnknown*>(cs_btnCanvas), vtMissing);
    } catch (...) { cs_btnLayer = nullptr; }
    if (!cs_btnLayer) return false;

    // 绑定 HUD origin（Gr2D 必须设置 origin 才能渲染）
    {
        IUnknownPtr hudOrigin;
        if (CWndMan::IsInstantiated()) {
            auto wndMan = CWndMan::GetInstance();
            if (wndMan) hudOrigin = static_cast<IUnknown*>(wndMan->GetOrgWindowEx(CWnd::Origin_LT));
        }
        if (hudOrigin) cs_btnLayer->origin = static_cast<IUnknown*>(hudOrigin);
    }
    cs_btnLayer->width = kBtnW;
    cs_btnLayer->height = kBtnH;
    cs_btnLayer->color = 0xFFFFFFFF;
    cs_btnLayer->visible = 1;
    try { cs_btnLayer->RelMove(cs_posX, cs_posY); } catch (...) {}

    // 浮窗图层（默认隐藏，尺寸极小，待悬停再展开）
    try {
        cs_panelLayer = gr->CreateLayer(0, 0, 1, kCSPanelH, kLayerZ, vtMissing, vtMissing);
    } catch (...) { cs_panelLayer = nullptr; }
    if (cs_panelLayer) {
        cs_panelLayer->width = 1;
        cs_panelLayer->height = kCSPanelH;
        cs_panelLayer->color = 0xFFFFFFFF;
        cs_panelLayer->visible = 0;
        int px = cs_posX + kBtnW + kCSPanelGap;
        int py = cs_centerY - kCSPanelH / 2;
        try { cs_panelLayer->RelMove(px, py); } catch (...) {}
    }

    cs_created = true;
    play_ui_sound(L"BtMouseOver");   // 预热音效缓存
    return true;
}

// ---- 命中 ----
static bool CSHitTestButton(int x, int y) {
    if (!cs_visible || !cs_btnLayer) return false;
    int left = cs_centerX - kBtnW / 2;
    int top  = cs_centerY - kBtnH / 2;
    if (x < left || y < top || x >= left + kBtnW || y >= top + kBtnH) return false;
    return true;
}
// 浮窗命中区按“当前已展开宽度”计算（动画途中只命中已展开部分）
static bool CSHitTestPanel(int x, int y) {
    if (!cs_panelLayer || cs_panelLayer->visible != 1) return false;
    int px = cs_posX + kBtnW + kCSPanelGap;
    int py = cs_centerY - kCSPanelH / 2;
    int pw = (int)cs_panelLayer->width;
    if (x < px || y < py || x >= px + pw || y >= py + kCSPanelH) return false;
    return true;
}

// ---- 每帧 ----
void CashShopButton_Update() {
    if (!cs_visible) return;
    if (!CSEnsureCreated()) return;

    // 悬停检测轮询：TranslateMessage 链路在地图上可能收不到 MOUSEMOVE，
    // 改为每帧读游戏光标主动命中，确保面板能展开。
    {
        POINT pt{};
        if (CSGetGameCursor(pt)) {
            LOG_INFO("[HUD] cursor=(%d,%d) btnPos=(%d,%d) center=(%d,%d)",
                     pt.x, pt.y, cs_posX, cs_posY, cs_centerX, cs_centerY);
            const bool inside = CSHitTestButton(pt.x, pt.y) || CSHitTestPanel(pt.x, pt.y);
            if (inside && !cs_hover) {
                cs_hover = true;
                cs_panelTarget = true;
                play_ui_sound(L"BtMouseOver");
                LOG_INFO("[HUD] panel target=ON (cursor hit)");
            } else if (!inside && cs_hover) {
                cs_hover = false;
                cs_panelTarget = false;
                LOG_INFO("[HUD] panel target=OFF");
            }
        }
    }

    // 当前伤害皮肤变更时刷新按钮图标
    {
        static int s_lastBtnSkin = -1;
        const int skin = DamageSkinShare::GetActiveSkin();
        if (skin != s_lastBtnSkin) {
            s_lastBtnSkin = skin;
            IWzCanvasPtr c = CSBuildButtonCanvas();
            if (c && cs_btnLayer) {
                try {
                    cs_btnLayer->RemoveCanvas(0);
                    cs_btnLayer->InsertCanvas(c, 0, 255, 255, 100, 100);
                } catch (...) {}
            }
        }
    }

    DWORD now = GetTickCount();
    static DWORD s_lastTick = 0;
    DWORD dt = s_lastTick ? (now - s_lastTick) : 16;
    s_lastTick = now;
    if (dt > 100) dt = 100;

    // 缓动进度推进
    if (cs_panelTarget && cs_panelAnim < 1.0f) {
        cs_panelAnim += (float)dt / (float)kCSAnimMs;
        if (cs_panelAnim > 1.0f) cs_panelAnim = 1.0f;
    } else if (!cs_panelTarget && cs_panelAnim > 0.0f) {
        cs_panelAnim -= (float)dt / (float)kCSAnimMs;
        if (cs_panelAnim < 0.0f) cs_panelAnim = 0.0f;
    }

    if (!cs_panelLayer) return;
    if (cs_panelAnim > 0.001f) {
        // ease-out cubic
        float e = 1.0f - (1.0f - cs_panelAnim) * (1.0f - cs_panelAnim) * (1.0f - cs_panelAnim);
        int w = (int)((float)kCSPanelW * e);
        if (w < 1) w = 1;
        // 皮肤图标变更则重建画布
        int curSkin = DamageSkinShare::GetActiveSkin();
        if (!cs_panelBuilt || curSkin != cs_panelSkin) CSBuildPanelCanvas(curSkin);
        try {
            cs_panelLayer->width = w;
            // 整体透明度随缓动淡入
            unsigned int a = (unsigned int)(e * 255.0f);
            cs_panelLayer->color = (a << 24) | 0x00FFFFFF;
        } catch (...) {}
        cs_panelLayer->visible = 1;
        if (!cs_panelShownLog) {
            cs_panelShownLog = true;
            LOG_INFO("[HUD] panel VISIBLE w=%d anim=%.2f", w, cs_panelAnim);
        }
    } else {
        cs_panelLayer->visible = 0;
        cs_panelShownLog = false;
    }
}

// ---- 鼠标 ----
bool CashShopButton_HandleMouseMessage(UINT msg, WPARAM wParam, LPARAM lParam, LRESULT* /*plResult*/) {
    if (!cs_created || !cs_visible || !cs_btnLayer || cs_btnLayer->visible != 1) return false;

    int screenX = static_cast<short>(lParam & 0xFFFF);
    int screenY = static_cast<short>((lParam >> 16) & 0xFFFF);

    if (msg == WM_MOUSEMOVE) {
        bool inside = CSHitTestButton(screenX, screenY) || CSHitTestPanel(screenX, screenY);
        if (inside && !cs_hover) {
            cs_hover = true;
            cs_panelTarget = true;
            play_ui_sound(L"BtMouseOver");
        } else if (!inside && cs_hover) {
            cs_hover = false;
            cs_panelTarget = false;
        }
        return false;   // 不拦截，原生 UI 照常收点击
    }
    if (msg == WM_LBUTTONDOWN) {
        if (CSHitTestButton(screenX, screenY) || CSHitTestPanel(screenX, screenY))
            cs_mouseDown = true;
        return false;
    }
    if (msg == WM_LBUTTONUP) {
        if (cs_mouseDown) {
            cs_mouseDown = false;
            if (CSHitTestPanel(screenX, screenY)) {
                OpenToDamageSkin();          // 直接打开并跳伤害皮肤子页
            } else if (CSHitTestButton(screenX, screenY)) {
                CashShopWnd::SendOpenRequest(); // 打开商城（默认页）
            }
        }
        return false;
    }
    return false;
}

void AttachCashShopBtnMod() {
    // 无需状态栏 hook：按钮图层在 CashShopButton_Update 中按需创建
    // （Gr2D 设备就绪后再建，避免过早创建失败）。
}
