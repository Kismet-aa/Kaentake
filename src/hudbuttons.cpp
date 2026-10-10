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
#include "wvs/userlocal.h"
#include "ztl/ztl.h"
#include "cashshopwnd.h"
#include "damageskin_share.h"

extern void BattleStats_OnLeaveGame();   // battlestats.cpp（门禁离开时复位按钮态）


#include <windows.h>
#include <cmath>
#include <algorithm>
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
// ---- 左侧按钮容器：栈式垂直布局（hudbar）----
// 所有左侧按钮挂靠同一个容器：x 固定左侧(kDefPadX)，按 Slot 顺序从上到下排列，
// 间距固定 kBtnGap，整组在屏幕垂直居中。某个按钮不可见时从布局摘除、其余自动补位（不留空隙）。
// 各按钮只需：Register(标称尺寸) + SetVisible(真实显隐) + 每帧 GetCenter 后 RelMove。
static constexpr int kCSBtnW     = 45;              // 商城按钮尺寸
static constexpr int kCSBtnH     = 45;
static constexpr int kQABtnW     = 36;              // 任务灯泡按钮尺寸
static constexpr int kQABtnH     = 36;
static constexpr int kBarPadY    = 5;               // 容器上下内边距
static constexpr int kBtnGap     = 8;               // 按钮间固定间距（不随分辨率变化）
static constexpr int kBarOff     = 22;              // 整组相对屏幕中线的额外偏移（正=下移）
// ↑ 22 = 新增按钮占位(36+8)的一半：容器从 3 个按钮变 4 个后整组若居中，原有按钮会上移 22px；
//   这里 +22 抵消掉，使签到/商城/任务三个按钮的位置与重构前完全一致（新按钮落在任务下方）。
//   若希望四个按钮整组重新居中，把 22 改成 0 即可。

namespace {
struct BarEntry {
    int w = 0;
    int h = 0;
    bool visible = false;
    int cx = 0;
    int cy = 0;
};

BarEntry g_barEntries[hudbar::kSlotCount];
bool g_barDirty = true;
int g_barLastW = 0;
int g_barLastH = 0;

// 重排：总高 = 上下内边距 + 各可见按钮高 + 间距×(可见数-1)，整组垂直居中
void RelayoutBar() {
    int total = kBarPadY * 2;
    int count = 0;
    for (int i = 0; i < hudbar::kSlotCount; ++i) {
        const BarEntry& e = g_barEntries[i];
        if (!e.visible || e.h <= 0) continue;
        total += e.h;
        ++count;
    }
    if (count > 1) total += kBtnGap * (count - 1);

    int y = get_screen_height() / 2 - total / 2 + kBarPadY + kBarOff;
    int placed = 0;
    for (int i = 0; i < hudbar::kSlotCount; ++i) {
        BarEntry& e = g_barEntries[i];
        if (!e.visible || e.h <= 0) {
            e.cx = 0;
            e.cy = 0;
            continue;
        }
        if (placed > 0) y += kBtnGap;
        e.cx = kDefPadX + e.w / 2;
        e.cy = y + e.h / 2;
        y += e.h;
        ++placed;
    }
}
}  // namespace

namespace hudbar {

void Register(Slot slot, int width, int height) {
    if (slot < 0 || slot >= kSlotCount) return;
    BarEntry& e = g_barEntries[slot];
    if (e.w == width && e.h == height) return;
    e.w = width;
    e.h = height;
    g_barDirty = true;
}

void SetVisible(Slot slot, bool visible) {
    if (slot < 0 || slot >= kSlotCount) return;
    BarEntry& e = g_barEntries[slot];
    if (e.visible == visible) return;
    e.visible = visible;
    g_barDirty = true;
}

bool GetCenter(Slot slot, int& outX, int& outY) {
    if (slot < 0 || slot >= kSlotCount) return false;
    const int w = get_screen_width();
    const int h = get_screen_height();
    if (w != g_barLastW || h != g_barLastH) {
        g_barLastW = w;
        g_barLastH = h;
        g_barDirty = true;          // 分辨率变化也重排
    }
    if (g_barDirty) {
        RelayoutBar();
        g_barDirty = false;
    }
    const BarEntry& e = g_barEntries[slot];
    if (!e.visible || e.h <= 0) return false;
    outX = e.cx;
    outY = e.cy;
    return true;
}

}  // namespace hudbar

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
    // 容器栈式布局：注册尺寸 + 入列，中心由 hudbar 统一给出（不可见时自动不占位）
    hudbar::Register(hudbar::kSlotSignin, kBtnW, kBtnH);
    hudbar::SetVisible(hudbar::kSlotSignin, s_visible && s_statusBarReady);
    s_centerX = kDefPadX + kBtnW / 2;
    s_centerY = sh / 2;
    hudbar::GetCenter(hudbar::kSlotSignin, s_centerX, s_centerY);
    s_posY = s_centerY - kBtnH / 2;
    LOG_INFO("[HUD] signin center=(%d,%d)", s_centerX, s_centerY);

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
    // 未就绪 / 被下架时退出布局，让下面的按钮自动上移补位
    hudbar::SetVisible(hudbar::kSlotSignin, s_visible && s_statusBarReady);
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

    // 容器重排后同步自己的中心（其它按钮显隐变化 / 分辨率变化都会触发）
    {
        int cx = 0, cy = 0;
        if (hudbar::GetCenter(hudbar::kSlotSignin, cx, cy) && (cx != s_centerX || cy != s_centerY)) {
            s_centerX = cx;
            s_centerY = cy;
            s_posX = kDefPadX;
            s_posY = cy - kBtnH / 2;
            if (s_layer) RelMoveCentered(s_btnW, s_btnH);   // 以中心为锚点，保持当前画布尺寸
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

// --- QuestAlert 任务列表开关：hook CDialog::DoModal 捕获 CUtilDlgEx 窗口指针 ---
static void* g_pQAListDlg = nullptr;     // currently-topmost task dialog (CUtilDlgEx*) captured via DoModal hook
static void* g_pQAListDlgPrev = nullptr; // previous top (for nested DoModal, e.g. task detail opened from list)
static bool  g_bQAOpening = false;      // true only while ShowAutoStartQuestList's DoModal chain is running
// [2026-09-23] 键盘焦点自愈用：无条件跟踪"当前最上层模态对话框"。
//   与 g_pQAListDlg 的区别：那一对只在灯泡流程(g_bQAOpening)期间记账；这一对任何时候都记账，
//   供 bypass.cpp 的按键投递修正判断"现在正开着一个模态对话框，键盘本该归它"。
static void* g_pTopModalDlg = nullptr;
static void* g_pTopModalDlgPrev = nullptr;
typedef int (__thiscall* t_DoModal)(void*);
static t_DoModal DoModal_orig = (t_DoModal)0x4EDBA1;
static int __fastcall DoModal_hook(void* pThis, void* /*edx*/) {
    g_pTopModalDlgPrev = g_pTopModalDlg;
    g_pTopModalDlg = pThis;
    if (g_bQAOpening) {                  // push: track the currently-topmost task dialog
        g_pQAListDlgPrev = g_pQAListDlg;
        g_pQAListDlg = pThis;
    }
    int r = DoModal_orig(pThis);
    if (g_bQAOpening)                     // pop: restore to the previous (or none) on close
        g_pQAListDlg = g_pQAListDlgPrev;
    g_pTopModalDlg = g_pTopModalDlgPrev;
    return r;
}

// [2026-09-23] 当前最上层模态对话框(CDialog*/CWnd*)；没有则为 nullptr。
//   调用方只做"比较 + 空判"，不直接解引用（见 bypass.cpp 的 LooksLikeLiveWnd 校验）。
void* QuestAlert_TopModalDialog() {
    return g_pTopModalDlg;
}

void AttachCheckinBtnMod() {
    ATTACH_HOOK(StatusBarOnCreate_orig, StatusBarOnCreate_hook);
    ATTACH_HOOK(DoModal_orig, DoModal_hook);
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

// 商城按钮专属常量（尺寸 kCSBtnW/H 由上面的容器常量定义，位置由 hudbar 栈式布局统一分配）
static constexpr int kCSPanelWDef = 150;             // 面板固定宽（由您指定）
static constexpr int kCSPanelHDef = 38;              // 面板固定高
static constexpr DWORD kCSAnimMs  = 340;              // 缓动时长(ms)，稍慢一点的滑出
static constexpr DWORD kCSHoverDelayMs = 1000;         // 悬停 1s 后才弹出浮窗
static constexpr int kCSPanelZ = kLayerZ - 100;        // 浮窗 z 比按钮更低，渲染在按钮图层之下
static const wchar_t* kCSBtnWzPrefix   = L"UI/CashShop.img/Base/btCheckin/normal/1"; // 按钮序列帧根（同每日签到机制）
static const wchar_t* kCSPanelBgPath   = L"UI/CashShop.img/Base/btCheckin/backgrnd"; // 悬停弹出区域背景（静态贴图）

// 商城按钮状态（cs_ 前缀，避免与签到按钮同名静态变量冲突）
static IWzGr2DLayerPtr cs_btnLayer;
static IWzCanvasPtr     cs_btnCanvas;
static IWzGr2DLayerPtr cs_panelLayer;
static IWzCanvasPtr     cs_panelCanvas;
static IUnknown*        cs_hudOrigin = nullptr;   // HUD origin，按钮/面板/子按钮共用
static int  cs_centerX = 0, cs_centerY = 0;
static int  cs_posX = 0, cs_posY = 0;
static int  cs_panelW = kCSPanelWDef;   // 面板实际宽度（取 backgrnd 贴图宽，失败回退默认）
static int  cs_panelH = kCSPanelHDef;   // 面板实际高度
static bool cs_created = false;
static bool cs_visible = true;
static bool cs_hover = false;
static bool cs_panelShownLog = false;
static bool cs_mouseDown = false;
static DWORD cs_hoverStart = 0;                       // 进入按钮的时间戳（用于 1s 延迟）

// 商城按钮序列帧动画（与每日签到同一套 WZ 加载机制）
static AnimClip  cs_clip;            // 原始序列帧
static AnimClip  cs_clipCentered;    // 每帧重绘到 45x45 居中后的播放用 clip
static bool      cs_animTried = false;
static int       cs_animRetry = 0;
static int       cs_playFrame = 0;
static DWORD     cs_playFrameTick = 0;

// 浮窗动画：cs_panelAnim 0..1，目标可见性 cs_panelTarget
static bool  cs_panelTarget = false;
static float cs_panelAnim = 0.0f;
static bool  cs_panelBuilt = false;
static int   cs_panelCurX = 0;        // 面板当前实际 x（动画滑动中实时更新，命中测试用）
static int   cs_panelTopY = 0;        // 面板顶部 y（与商城按钮底边对齐）
static int   cs_panelSkin = -1;

// ---- 面板上的子按钮（配置表；坐标相对面板左上角） ----
// action: 点击后执行的行为标识
enum class CSBtnAction : int {
    None = 0,
    OpenDamageSkin = 1,   // 打开商城并跳伤害皮肤页
    // 其余功能按钮的行为在此扩展
};
struct CSPanelBtn {
    int   x = 0, y = 0, w = 0, h = 0;   // 相对面板左上角
    const wchar_t* wzNormal = nullptr;  // 常态贴图（WZ canvas 路径）
    const wchar_t* wzOver   = nullptr;  // 悬停贴图（可为空）
    CSBtnAction   action   = CSBtnAction::None;
    bool  hover = false;
    IWzGr2DLayerPtr layer;              // 子按钮图层（叠在面板上）
    IWzCanvasPtr   canvasNormal;
    IWzCanvasPtr   canvasOver;
};
static std::vector<CSPanelBtn> cs_panelBtns;
static bool cs_panelBtnsBuilt = false;

// 当前已知的子按钮（含"选择"→跳伤害皮肤页）。坐标/尺寸待您提供后填写，
// 此处先放占位（0,0,0,0 不会命中，不影响弹出效果）。
static void CSInitPanelBtns() {
    cs_panelBtns.clear();
    CSPanelBtn sel;
    sel.x = 0; sel.y = 0; sel.w = 0; sel.h = 0;
    sel.wzNormal = L"UI/CashShop.img/Base/btCheckin/btSelect/normal/0"; // TODO: 由您确认实际路径
    sel.wzOver   = L"UI/CashShop.img/Base/btCheckin/btSelect/mouseOver/0";
    sel.action   = CSBtnAction::OpenDamageSkin;
    cs_panelBtns.push_back(sel);
    cs_panelBtnsBuilt = true;
}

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

// ---- 商城按钮序列帧：与每日签到同一套 WZ 加载机制（normal/{0,1,2..} 逐帧 + delay） ----
static void CSEnsureTextures() {
    if (cs_animTried) return;
    cs_animTried = true;

    LoadAnimFrames(kCSBtnWzPrefix, cs_clip);
    // 把每帧重绘到 45x45 画布并居中（帧图可能比 45 大，等比缩到 45 内）
    if (!cs_clip.empty() && cs_clipCentered.empty()) {
        for (size_t i = 0; i < cs_clip.frames.size(); ++i) {
            IWzCanvasPtr src = cs_clip.frames[i];
            IWzCanvasPtr dst;
            PcCreateObject<IWzCanvasPtr>(L"Canvas", dst, nullptr);
            if (!dst) { cs_clipCentered = AnimClip(); break; }
            dst->Create(kCSBtnW, kCSBtnH, vtMissing, vtMissing);
            UINT sw = 0, sh = 0;
            try { sw = src->width; sh = src->height; } catch (...) {}
            if (sw > 0 && sh > 0) {
                int nw = (int)sw, nh = (int)sh;
                if (nw > kCSBtnW || nh > kCSBtnH) {
                    double r = (double)kCSBtnW / (nw >= nh ? nw : nh);
                    nw = (int)(nw * r); nh = (int)(nh * r);
                }
                int ox = (kCSBtnW - nw) / 2;
                int oy = (kCSBtnH - nh) / 2;
                try {
                    dst->CopyEx(ox, oy, src, CANVAS_ALPHATYPE::CA_REMOVEALPHA,
                                nw, nh, 0, 0, (int)sw, (int)sh, vtMissing);
                } catch (...) {}
            }
            cs_clipCentered.frames.push_back(dst);
            cs_clipCentered.delays.push_back(cs_clip.delays[i]);
        }
    }

    // WZ 可能尚未就绪：若序列帧为空，允许下一帧重试（最多 600 次）
    if (cs_clipCentered.empty() && cs_animRetry < 600) {
        cs_animTried = false;
        ++cs_animRetry;
    }
}

// WZ 序列帧全失败时使用的程序化回退（金币）
static IWzCanvasPtr CSBuildFallbackCanvas() {
    IWzCanvasPtr canvas;
    PcCreateObject<IWzCanvasPtr>(L"Canvas", canvas, nullptr);
    if (!canvas) return IWzCanvasPtr();
    canvas->Create(kCSBtnW, kCSBtnH, vtMissing, vtMissing);
    try {
        CSFillRounded(canvas, 0, 0, kCSBtnW, kCSBtnH, 0xCC3A3A3A, 6);   // 深灰底
        CSDrawDisc(canvas, 9, 8, 9, 9, 0xFFE0B020);          // 金币外圈
        CSDrawDisc(canvas, 11, 10, 5, 5, 0xFFF4D860);        // 金币内亮
    } catch (...) {}
    return canvas;
}

// 按 delay 推进帧（循环播放）
static void CSAdvancePlayback() {
    AnimClip* clip = cs_clipCentered.empty() ? nullptr : &cs_clipCentered;
    if (!cs_btnLayer || !clip || clip->empty()) return;
    DWORD now = GetTickCount();
    bool changed = false;
    while (true) {
        int d = clip->delays[cs_playFrame];
        DWORD elapsed = now - cs_playFrameTick;
        if (elapsed < (DWORD)d) break;
        cs_playFrameTick += d;
        if (cs_playFrame + 1 < (int)clip->frames.size())
            cs_playFrame++;
        else
            cs_playFrame = 0;   // 循环
        changed = true;
    }
    if (changed) {
        try {
            cs_btnLayer->RemoveCanvas(0);
            cs_btnLayer->InsertCanvas(clip->frames[cs_playFrame], 0, 255, 255, 100, 100);
        } catch (...) {}
    }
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

// 从 WZ 取一张 canvas（与 LoadAnimFrames 同款取图方式）
static IWzCanvasPtr CSLoadCanvas(const wchar_t* path) {
    if (!path) return IWzCanvasPtr();
    try { return get_unknown(get_rm()->GetObjectA(path)); } catch (...) { return IWzCanvasPtr(); }
}

// 构建浮窗面板：以 backgrnd 贴图作背景，并在其上摆放子按钮图层
static void CSBuildPanelCanvas() {
    if (!cs_panelBtnsBuilt) CSInitPanelBtns();

    // 加载背景贴图；面板尺寸固定为 150x38，不随贴图变化
    IWzCanvasPtr bg = CSLoadCanvas(kCSPanelBgPath);
    cs_panelW = kCSPanelWDef;
    cs_panelH = kCSPanelHDef;

    // 面板画布：贴背景图（无背景则留空，由子图层兜底）
    PcCreateObject<IWzCanvasPtr>(L"Canvas", cs_panelCanvas, nullptr);
    if (!cs_panelCanvas) return;
    cs_panelCanvas->Create(cs_panelW, cs_panelH, vtMissing, vtMissing);
    if (bg) {
        // 等比缩放贴图完整塞进 150x38 框内并居中
        int sw = 0, sh = 0;
        try { sw = (int)bg->width; sh = (int)bg->height; } catch (...) {}
        if (sw > 0 && sh > 0) {
            double scale = (std::min)((double)cs_panelW / sw, (double)cs_panelH / sh);
            int dw = (int)(sw * scale + 0.5);
            int dh = (int)(sh * scale + 0.5);
            int dx = (cs_panelW - dw) / 2;
            int dy = (cs_panelH - dh) / 2;
            try {
                cs_panelCanvas->CopyEx(dx, dy, bg, CA_REMOVEALPHA, dw, dh, 0, 0, sw, sh);
            } catch (...) {}
        }
    }

    // 重新挂到浮窗图层（画布对象已替换）
    if (cs_panelLayer) {
        try {
            cs_panelLayer->RemoveCanvas(0);
            cs_panelLayer->InsertCanvas(cs_panelCanvas, 0, 255, 255, 100, 100);
        } catch (...) {}
        // 面板尺寸随贴图
        try { cs_panelLayer->width = cs_panelW; cs_panelLayer->height = cs_panelH; } catch (...) {}
    }

    // 子按钮图层（每个独立 Gr2D 层，叠在面板之上，命中由我们手动分发）
    auto gr = get_gr();
    if (gr) {
        for (auto& b : cs_panelBtns) {
            b.canvasNormal = CSLoadCanvas(b.wzNormal);
            b.canvasOver   = CSLoadCanvas(b.wzOver);
            int bw2 = b.w, bh2 = b.h;
            if (!bw2 && b.canvasNormal) { try { bw2 = (int)b.canvasNormal->width; } catch (...) {} }
            if (!bh2 && b.canvasNormal) { try { bh2 = (int)b.canvasNormal->height; } catch (...) {} }
            b.w = bw2; b.h = bh2;
            // 尺寸非法（未配置或贴图缺失）则不创建图层，避免残留 1x1 像素
            if (b.w <= 0 || b.h <= 0) { b.layer = nullptr; continue; }
            try {
                b.layer = gr->CreateLayer(0, 0, b.w, b.h,
                                          kCSPanelZ + 10, vtMissing, vtMissing);
            } catch (...) { b.layer = nullptr; }
            if (b.layer) {
                if (cs_hudOrigin) b.layer->origin = cs_hudOrigin;
                b.layer->color = 0xFFFFFFFF;
                b.layer->visible = 0;
                IWzCanvasPtr c = b.canvasNormal ? b.canvasNormal : b.canvasOver;
                if (c) {
                    try { b.layer->InsertCanvas(c, 0, 255, 255, 100, 100); } catch (...) {}
                }
                // 子按钮相对面板左上角定位
                int px = cs_panelCurX + b.x;
                int py = cs_panelTopY + b.y;
                try { b.layer->RelMove(px, py); } catch (...) {}
            }
        }
    }
    cs_panelBuilt = true;
}

// 命中面板上某个子按钮（返回其索引，未命中返回 -1）
static int CSHitTestPanelBtn(int x, int y) {
    int px0 = cs_panelCurX;
    int py0 = cs_panelTopY;
    for (size_t i = 0; i < cs_panelBtns.size(); ++i) {
        const auto& b = cs_panelBtns[i];
        if (b.w <= 0 || b.h <= 0) continue;
        int bx = px0 + b.x, by = py0 + b.y;
        if (x >= bx && y >= by && x < bx + b.w && y < by + b.h) return (int)i;
    }
    return -1;
}

static bool CSEnsureCreated() {
    if (cs_created) return true;

    auto gr = get_gr();
    if (!gr) return false;

    int sh = get_screen_height();
    // 容器栈式布局：注册尺寸 + 入列（商城按钮默认常驻显示）
    hudbar::Register(hudbar::kSlotCashShop, kCSBtnW, kCSBtnH);
    hudbar::SetVisible(hudbar::kSlotCashShop, true);
    cs_centerX = kDefPadX + kCSBtnW / 2;
    cs_centerY = sh / 2;
    hudbar::GetCenter(hudbar::kSlotCashShop, cs_centerX, cs_centerY);
    cs_posX = cs_centerX - kCSBtnW / 2;
    cs_posY = cs_centerY - kCSBtnH / 2;
    cs_panelCurX = cs_posX + kCSBtnW;   // 面板默认落在按钮右缘
    cs_panelTopY = cs_posY + kCSBtnH - cs_panelH - 2;  // 面板底边与商城按钮底边对齐，再上提2px

    CSEnsureTextures();

    // 按钮首帧：优先序列帧首帧（居中 45x45），全失败则用程序化回退
    IWzCanvasPtr firstCanvas;
    if (!cs_clipCentered.empty()) firstCanvas = cs_clipCentered.frames[0];
    if (!firstCanvas) firstCanvas = CSBuildFallbackCanvas();
    if (!firstCanvas) return false;

    try {
        cs_btnLayer = gr->CreateLayer(0, 0, kCSBtnW, kCSBtnH, kLayerZ, vtMissing, vtMissing);
    } catch (...) { cs_btnLayer = nullptr; }
    if (!cs_btnLayer) return false;
    cs_btnCanvas = firstCanvas;
    cs_playFrame = 0;
    cs_playFrameTick = GetTickCount();

    // 获取 HUD origin（Gr2D 图层必须设置 origin 才能渲染），按钮与浮窗共用
    IUnknownPtr hudOrigin;
    if (CWndMan::IsInstantiated()) {
        auto wndMan = CWndMan::GetInstance();
        if (wndMan) hudOrigin = static_cast<IUnknown*>(wndMan->GetOrgWindowEx(CWnd::Origin_LT));
    }
    if (hudOrigin) {
        cs_hudOrigin = static_cast<IUnknown*>(hudOrigin);
        cs_btnLayer->origin = static_cast<IUnknown*>(hudOrigin);
    } else {
        cs_hudOrigin = nullptr;
    }
    cs_btnLayer->width = kCSBtnW;
    cs_btnLayer->height = kCSBtnH;
    cs_btnLayer->color = 0xFFFFFFFF;
    cs_btnLayer->visible = 1;
    try { cs_btnLayer->InsertCanvas(firstCanvas, 0, 255, 255, 100, 100); } catch (...) {}
    try { cs_btnLayer->RelMove(cs_posX, cs_posY); } catch (...) {}

    // 浮窗图层（默认隐藏，尺寸极小，待悬停再展开）。z 低于按钮图层，渲染在按钮之下。
    // 面板尺寸先给默认占位，CSBuildPanelCanvas 加载 backgrnd 后会按贴图真实宽高修正。
    try {
        cs_panelLayer = gr->CreateLayer(0, 0, 1, kCSPanelHDef, kCSPanelZ, vtMissing, vtMissing);
    } catch (...) { cs_panelLayer = nullptr; }
    if (cs_panelLayer) {
        // 同样必须绑定 HUD origin，否则图层不会渲染（按钮图层已绑，浮窗之前漏绑导致悬停不显示）
        if (hudOrigin) cs_panelLayer->origin = static_cast<IUnknown*>(hudOrigin);
        cs_panelLayer->width = 1;
        cs_panelLayer->height = kCSPanelHDef;
        cs_panelLayer->color = 0xFFFFFFFF;
        cs_panelLayer->visible = 0;
        int px = cs_posX + kCSBtnW;
        int py = cs_panelTopY;
        try { cs_panelLayer->RelMove(px, py); } catch (...) {}
    }

    cs_created = true;
    play_ui_sound(L"BtMouseOver");   // 预热音效缓存
    return true;
}

// ---- 命中 ----
static bool CSHitTestButton(int x, int y) {
    if (!cs_visible || !cs_btnLayer) return false;
    int left = cs_centerX - kCSBtnW / 2;
    int top  = cs_centerY - kCSBtnH / 2;
    if (x < left || y < top || x >= left + kCSBtnW || y >= top + kCSBtnH) return false;
    return true;
}
// 浮窗命中区按“当前已展开宽度”计算（动画途中只命中已展开部分）
static bool CSHitTestPanel(int x, int y) {
    if (!cs_panelLayer || cs_panelLayer->visible != 1) return false;
    int px = cs_panelCurX;
    int py = cs_panelTopY;
    int pw = (int)cs_panelLayer->width;
    if (x < px || y < py || x >= px + pw || y >= py + cs_panelH) return false;
    return true;
}

// ---- 每帧 ----
void CashShopButton_Update() {
    // 不可见时立刻退出布局（早退也要先登记，否则下面的按钮不会补位）
    hudbar::SetVisible(hudbar::kSlotCashShop, cs_visible);
    if (!cs_visible) return;
    if (!CSEnsureCreated()) return;

    // 分辨率变化时重定位商城按钮/面板（与签到按钮的 lastSW/lastSH 检测一致），
    // 保证两按钮上下顺序、间距固定，且整组随分辨率一起移动。
    {
        hudbar::SetVisible(hudbar::kSlotCashShop, cs_visible);
        int cx = 0, cy = 0;
        if (hudbar::GetCenter(hudbar::kSlotCashShop, cx, cy) && (cx != cs_centerX || cy != cs_centerY)) {
            cs_centerX = cx;
            cs_centerY = cy;
            cs_posX = cx - kCSBtnW / 2;
            cs_posY = cy - kCSBtnH / 2;
            cs_panelCurX = cs_posX + kCSBtnW;
            cs_panelTopY = cs_posY + kCSBtnH - cs_panelH - 2;  // 面板底边对齐商城按钮底边，再上提2px
            try { cs_btnLayer->RelMove(cs_posX, cs_posY); } catch (...) {}
        }
    }

    // 悬停检测轮询：TranslateMessage 链路在地图上可能收不到 MOUSEMOVE，
    // 改为每帧读游戏光标主动命中；进入按钮 1s 后才弹出浮窗。
    {
        POINT pt{};
        if (CSGetGameCursor(pt)) {
            const bool inside = CSHitTestButton(pt.x, pt.y) || CSHitTestPanel(pt.x, pt.y);
            if (inside) {
                if (!cs_hover) {
                    cs_hover = true;
                    cs_hoverStart = GetTickCount();
                    play_ui_sound(L"BtMouseOver");
                }
                // 悬停满 1s 才触发浮窗弹出
                if (!cs_panelTarget && GetTickCount() - cs_hoverStart >= kCSHoverDelayMs)
                    cs_panelTarget = true;
            } else if (cs_hover) {
                cs_hover = false;
                cs_hoverStart = 0;
                cs_panelTarget = false;
            }
        }
    }

    // 序列帧纹理可能晚于创建就绪，每帧尝试补全（最多重试若干次）
    CSEnsureTextures();

    // 按 delay 循环推进按钮序列帧动画
    CSAdvancePlayback();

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
        // 整块淡入 + 向右滑出：起点藏在按钮右缘以内(kSlidePx)，
        // 终点滑到按钮右缘右侧(cs_posX+kCSBtnW)，e:0→1 时 x 由内向外滑出
        constexpr int kSlidePx = 24;
        int panelX = cs_posX + kCSBtnW + (int)((1.0f - e) * -kSlidePx);  // 起点=右缘-24，终点=右缘+0
        cs_panelCurX = panelX;   // 记录实际 x，供命中测试使用
        if (!cs_panelBuilt) CSBuildPanelCanvas();
        try {
            cs_panelLayer->width = cs_panelW;
            cs_panelLayer->RelMove(panelX, cs_panelTopY);
            if (!cs_panelShownLog) {
                LOG_INFO("[HUD] panel pos=(%d,%d) btnBottom=%d", panelX, cs_panelTopY, cs_posY + kCSBtnH);
            }
            // 整体透明度随缓动淡入
            unsigned int a = (unsigned int)(e * 255.0f);
            cs_panelLayer->color = (a << 24) | 0x00FFFFFF;
        } catch (...) {}
        cs_panelLayer->visible = 1;

        // 子按钮图层随面板可见；按光标位置切换 normal/over 贴图
        POINT pt{};
        bool haveCursor = CSGetGameCursor(pt);
        int hitBtn = haveCursor ? CSHitTestPanelBtn(pt.x, pt.y) : -1;
        int px0 = panelX;
        int py0 = cs_panelTopY;
        for (size_t i = 0; i < cs_panelBtns.size(); ++i) {
            auto& b = cs_panelBtns[i];
            if (!b.layer) continue;
            // 子按钮图层随面板整体同步滑动（相对面板左上角偏移 b.x/b.y）
            try { b.layer->RelMove(panelX + b.x, cs_panelTopY + b.y); } catch (...) {}
            b.layer->visible = 1;
            bool hov = ((int)i == hitBtn);
            if (hov != b.hover) {
                b.hover = hov;
                IWzCanvasPtr c = (hov && b.canvasOver) ? b.canvasOver
                                : (b.canvasNormal ? b.canvasNormal : b.canvasOver);
                if (c) {
                    try { b.layer->RemoveCanvas(0); b.layer->InsertCanvas(c, 0, 255, 255, 100, 100); } catch (...) {}
                }
                if (hov) play_ui_sound(L"BtMouseOver");
            }
        }
        if (!cs_panelShownLog) {
            cs_panelShownLog = true;
            LOG_INFO("[HUD] panel VISIBLE w=%d anim=%.2f", cs_panelW, cs_panelAnim);
        }
    } else {
        cs_panelLayer->visible = 0;
        for (auto& b : cs_panelBtns) {
            if (b.layer) { b.layer->visible = 0; b.hover = false; }
        }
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
        if (inside) {
            if (!cs_hover) {
                cs_hover = true;
                cs_hoverStart = GetTickCount();
                play_ui_sound(L"BtMouseOver");
            }
            if (!cs_panelTarget && GetTickCount() - cs_hoverStart >= kCSHoverDelayMs)
                cs_panelTarget = true;
        } else if (cs_hover) {
            cs_hover = false;
            cs_hoverStart = 0;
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
            // 优先判定面板上的子按钮
            int btn = CSHitTestPanelBtn(screenX, screenY);
            if (btn >= 0) {
                switch (cs_panelBtns[btn].action) {
                case CSBtnAction::OpenDamageSkin:
                    OpenToDamageSkin();          // 直接打开并跳伤害皮肤子页
                    break;
                default:
                    break;   // 其余 action 待扩展
                }
            } else if (CSHitTestButton(screenX, screenY)) {
                CashShopWnd::SendOpenRequest();      // 打开商城（默认页）
            }
            // 命中面板空白区：不动作（不再整块跳页）
        }
        return false;
    }
    return false;
}

void AttachCashShopBtnMod() {
    // 无需状态栏 hook：按钮图层在 CashShopButton_Update 中按需创建
    // （Gr2D 设备就绪后再建，避免过早创建失败）。
}

// ============================================================
// 任务灯泡左侧按钮（替代原生"跟随玩家头顶的 QuestAlert 图层"）
//
// 原生行为：CUser::GetQuest 每帧把 Effect/BasicEff.img/QuestAlert/{0~3}
// 通过 CUser::LoadLayer 挂到玩家 CAvatar 头顶图层 → 跟随移动。
// 这里改为屏幕左侧固定按钮（挂靠容器第三位），点击直接弹可自动接取/
// 可交任务列表（CUserLocal::ShowAutoStartQuestList），不再跟随。
//
// 贴图路径：优先用客户端原生节点（无需自建 wz）：
//   Effect/BasicEff.img/QuestAlert/default = 常驻灯泡动画（可接/可交通用显示）
//   Effect/BasicEff.img/QuestAlert/appear  = 新出现动画（弹出态优先播放）
//   Effect/BasicEff.img/QuestAlert/normal/2 = 可交棕书（可选，用户自建；缺失则回退 default）
//   多帧节点按 default/0, default/1… 加载；若节点为单帧图则单帧回退。
//   原生节点均缺失时回退 UI/UIWindow.img/QuestIcon 静态图。
// ============================================================
// 原生任务态（由 itemeff.cpp 维护：CUser::LoadLayer hook 拦掉头顶跟随灯泡；
// CWvsContext::UpdateAutoQuestAlertIcon hook 每帧读"任务三表"，任务清空时按钮立即消失）
extern bool g_qaAnyQuest;   // 任一任务表非空（可自动接取 / 进行中 / 可交）
extern bool g_qaReady;      // 可交任务表非空（图标用棕书；表在 CWvsContext+0x37B0）
extern volatile bool g_qaAppear;   // 一次性"弹出"事件（新任务出现，原生 GetQuest 走 appear 分支）

static IWzGr2DLayerPtr qa_layer;
static AnimClip qa_clip[4];     // QuestAlert/{0,1,2,3} 原始序列帧
static AnimClip qa_clipC[4];    // 重绘到 kQABtnW×kQABtnH 居中的播放用 clip
static AnimClip* qa_appliedClip = nullptr;  // 当前播放的 clip（避免每帧重插）
static int      qa_playFrame = 0;
static DWORD    qa_playFrameTick = 0;
static int  qa_centerX = 0, qa_centerY = 0;
static int  qa_posX = kDefPadX, qa_posY = 0;
static bool qa_created = false;
static bool qa_visible = true;   // 整体开关（如服务端下架）
static bool qa_hover = false;
static bool qa_mouseDown = false;
static bool qa_animTried = false;
static int  qa_animRetry = 0;
static DWORD qa_appearUntil = 0;   // 弹出脉冲结束时刻（GetTickCount 基准）
static int   qa_mag = 100;         // 当前 InsertCanvas 缩放(mag%)，弹出期间放大到 140

// ============================================================
// 图标源配置（开放可调，后续改图标只动这里或对应 wz，无需改其它逻辑）
//   优先级：用户自定义节点(kQAIcon*) > 原生回退节点(kQANative*)。
//   想自定义左侧任务按钮图标：在 wz 里按 kQAIcon* 路径建动画帧即可覆盖；
//   或直接改这几个常量指向你自己的 wz 路径。多帧节点按 X/0, X/1… 加载，
//   单帧图自动回退单帧。原生节点均缺失时再回退 UI/UIWindow.img/QuestIcon。
// ------------------------------------------------------------
static const wchar_t* kQAIconIdle   = L"Effect/BasicEff.img/QuestAlert/Default"; // 可接/常驻
static const wchar_t* kQAIconReady  = L"Effect/BasicEff.img/QuestAlert/normal/2"; // 可交（棕书）
static const wchar_t* kQAIconAppear = L"Effect/BasicEff.img/QuestAlert/Appear"; // 弹出动画
static const wchar_t* kQANativeDefault = L"Effect/BasicEff.img/QuestAlert/default"; // 原生回退：常驻灯泡
static const wchar_t* kQANativeAppear  = L"Effect/BasicEff.img/QuestAlert/appear";  // 原生回退：新出现动画

// 把每套帧重绘到 36x36 居中（帧图可能大于 36，等比缩到 36 内）
static void QAMakeCentered(int idx) {
    AnimClip& src = qa_clip[idx];
    AnimClip& dst = qa_clipC[idx];
    if (src.empty() || !dst.empty()) return;
    for (size_t i = 0; i < src.frames.size(); ++i) {
        IWzCanvasPtr s = src.frames[i];
        IWzCanvasPtr c;
        PcCreateObject<IWzCanvasPtr>(L"Canvas", c, nullptr);
        if (!c) { dst = AnimClip(); break; }
        c->Create(kQABtnW, kQABtnH, vtMissing, vtMissing);
        UINT sw = 0, sh = 0;
        try { sw = s->width; sh = s->height; } catch (...) {}
        if (sw > 0 && sh > 0) {
            int nw = (int)sw, nh = (int)sh;
            if (nw > kQABtnW || nh > kQABtnH) {
                double r = (double)kQABtnW / (nw >= nh ? nw : nh);
                nw = (int)(nw * r); nh = (int)(nh * r);
            }
            int ox = (kQABtnW - nw) / 2, oy = (kQABtnH - nh) / 2;
            try {
                c->CopyEx(ox, oy, s, CANVAS_ALPHATYPE::CA_REMOVEALPHA,
                          nw, nh, 0, 0, (int)sw, (int)sh, vtMissing);
            } catch (...) {}
        }
        dst.frames.push_back(c);
        dst.delays.push_back(src.delays[i]);
    }
}

// 预加载动态帧（与每日签到 btCheckin/normal 同格式：多帧 X/0, X/1… 每帧带 delay）。
// ---- wz 节点树规格（按此结构建即可覆盖原生；路径见顶部 kQAIcon* 常量）----
//   Effect/BasicEff.img/QuestAlert/normal
//          ├─ 0/   可接/常驻动效  → 逐帧 0/0, 0/1, 0/2 ...（覆盖 kQAIconIdle）
//          ├─ 2/   可交任务动效   → 逐帧 2/0, 2/1, 2/2 ...（覆盖 kQAIconReady，棕书）
//          └─ 3/   弹出动画       → 逐帧 3/0, 3/1, 3/2 ...（覆盖 kQAIconAppear）
//   帧路径即 normal/N/{i}；每帧 canvas 下属 item "delay"（毫秒），缺失默认 100ms。
//   用户未建上述节点时自动回退客户端原生 QuestAlert/default(常驻) 与 /appear(弹出)。
static void QA_EnsureTextures() {
    if (qa_animTried) return;
    qa_animTried = true;
    // 优先用户自定义节点（kQAIcon*），缺失则回退原生（kQANative*）。
    auto LoadOne = [](const wchar_t* prefix, int idx) {
        LoadAnimFrames(prefix, qa_clip[idx]);
        if (qa_clip[idx].empty()) {
            try {
                IWzCanvasPtr c = get_unknown(get_rm()->GetObjectA(prefix));
                if (c) { qa_clip[idx].frames.push_back(c); qa_clip[idx].delays.push_back(150); }
            } catch (...) {}
        }
    };
    auto LoadChain = [&](const wchar_t* userPath, const wchar_t* nativePath, int idx) {
        LoadOne(userPath, idx);
        if (qa_clip[idx].empty()) LoadOne(nativePath, idx);
    };
    LoadChain(kQAIconIdle,    kQANativeDefault, 0); // 可接/常驻
    LoadChain(kQAIconIdle,    kQANativeDefault, 1); // 进行中（复用 idle）
    LoadChain(kQAIconReady,   kQANativeDefault, 2); // 可交（棕书，缺失→回退 default）
    LoadChain(kQAIconAppear,  kQANativeAppear,  3); // 弹出（用户节点或回退原生 appear）
    for (int i = 0; i < 4; ++i) QAMakeCentered(i);
    bool any = false;
    for (int i = 0; i < 4; ++i) if (!qa_clipC[i].empty()) { any = true; break; }
    if (!any && qa_animRetry < 600) { qa_animTried = false; ++qa_animRetry; }
}

// 动态帧缺失时的静态回退：用原 UI/UIWindow.img/QuestIcon 单图填充对应 clip，
// 保证左侧按钮至少有图标（玩家补完 Effect/BasicEff.img/QuestAlert 动态帧后自动覆盖）。
static void QAFillStatic(int idx, const wchar_t* p) {
    if (!qa_clipC[idx].empty()) return;
    try {
        IWzCanvasPtr c = get_unknown(get_rm()->GetObjectA(p));
        if (c) { qa_clipC[idx].frames.push_back(c); qa_clipC[idx].delays.push_back(120); }
    } catch (...) {}
}

// 按 delay 循环推进帧
static void QAAdvancePlayback() {
    if (!qa_layer || !qa_appliedClip || qa_appliedClip->empty()) return;
    DWORD now = GetTickCount();
    bool changed = false;
    while (true) {
        int d = qa_appliedClip->delays[qa_playFrame];
        DWORD el = now - qa_playFrameTick;
        if (el < (DWORD)d) break;
        qa_playFrameTick += d;
        if (qa_playFrame + 1 < (int)qa_appliedClip->frames.size()) qa_playFrame++;
        else qa_playFrame = 0;
        changed = true;
    }
    if (changed) {
        try {
            qa_layer->RemoveCanvas(0);
            qa_layer->InsertCanvas(qa_appliedClip->frames[qa_playFrame], 0, 255, 255, qa_mag, qa_mag);
        } catch (...) {}
    }
}

static void QAEnsureCreated() {
    if (qa_created) return;
    QA_EnsureTextures();
    // 动态帧缺失时回退到原 QuestIcon 静态图，保证左侧有图标
    QAFillStatic(0, L"UI/UIWindow.img/QuestIcon/0/0");
    QAFillStatic(2, L"UI/UIWindow.img/QuestIcon/2/0");
    LOG_INFO("[QA] dynClip0=%d dynClip2=%d anyQuest=%d ready=%d",
             (int)qa_clipC[0].frames.size(), (int)qa_clipC[2].frames.size(),
             (int)g_qaAnyQuest, (int)g_qaReady);
    // 至少要有可接/可交其中一套才建图层（连回退都失败才放弃）
    if (qa_clipC[0].empty() && qa_clipC[2].empty()) return;
    auto gr = get_gr();
    if (!gr) return;
    int sh = get_screen_height();
    // 容器栈式布局：注册尺寸 + 入列（无任务时 SetVisible(false)，其它按钮自动补位）
    hudbar::Register(hudbar::kSlotQuestAlert, kQABtnW, kQABtnH);
    hudbar::SetVisible(hudbar::kSlotQuestAlert, qa_visible && g_qaAnyQuest);
    qa_posX = kDefPadX;
    qa_centerX = kDefPadX + kQABtnW / 2;
    qa_centerY = sh / 2;
    hudbar::GetCenter(hudbar::kSlotQuestAlert, qa_centerX, qa_centerY);
    qa_posY = qa_centerY - kQABtnH / 2;

    // 初始帧：优先可接 /0，缺失则用可交 /2
    AnimClip* first = qa_clipC[0].empty() ? &qa_clipC[2] : &qa_clipC[0];
    qa_appliedClip = first;
    qa_playFrame = 0;
    qa_playFrameTick = GetTickCount();

    try {
        qa_layer = gr->CreateLayer(0, 0, kQABtnW, kQABtnH, kLayerZ, vtMissing, vtMissing);
    } catch (...) { qa_layer = nullptr; }
    if (!qa_layer) return;

    IUnknownPtr hudOrigin;
    if (CWndMan::IsInstantiated()) {
        auto wndMan = CWndMan::GetInstance();
        if (wndMan) hudOrigin = static_cast<IUnknown*>(wndMan->GetOrgWindowEx(CWnd::Origin_LT));
    }
    if (hudOrigin) qa_layer->origin = static_cast<IUnknown*>(hudOrigin);
    qa_layer->width = kQABtnW;
    qa_layer->height = kQABtnH;
    qa_layer->color = 0xFFFFFFFF;
    qa_layer->visible = 1;
    try {
        qa_layer->InsertCanvas(qa_appliedClip->frames[0], 0, 255, 255, qa_mag, qa_mag);
        qa_layer->RelMove(qa_posX, qa_posY);
    } catch (...) {}
    qa_created = true;
    play_ui_sound(L"BtMouseOver");   // 预热音效缓存
}

static bool QAHitTest(int x, int y) {
    if (!qa_visible || !qa_layer) return false;
    if (qa_layer->visible != 1) return false;   // 动态隐藏（当前无任务）
    // 4px 命中容差，避免回退静态图视觉比 36 框大、点偏边缘时漏掉
    int left   = qa_centerX - kQABtnW / 2 - 4;
    int top    = qa_centerY - kQABtnH / 2 - 4;
    int right  = left + kQABtnW + 8;
    int bottom = top + kQABtnH + 8;
    return !(x < left || y < top || x >= right || y >= bottom);
}

void QuestAlertButton_Update() {
    // 不可见 / 无任务时立刻退出布局（早退也要先登记，否则下面的按钮不会补位）
    hudbar::SetVisible(hudbar::kSlotQuestAlert, qa_visible && g_qaAnyQuest);
    if (!qa_visible) return;
    if (!qa_created) QAEnsureCreated();
    if (!qa_layer) return;

    // 消费"弹出"事件：原生 GetQuest 走 appear 分支（新任务出现）时由 LoadLayer hook 置位，
    // 此处标记一次脉冲放大窗口（约 1.2s），由下方 qa_mag 驱动 InsertCanvas 缩放。
    if (g_qaAppear) {
        g_qaAppear = false;
        qa_appearUntil = GetTickCount() + 1200;
    }

    // 容器重排后同步位置（无任务时退出布局，其它按钮自动补位）
    hudbar::SetVisible(hudbar::kSlotQuestAlert, qa_visible && g_qaAnyQuest);
    {
        int cx = 0, cy = 0;
        if (hudbar::GetCenter(hudbar::kSlotQuestAlert, cx, cy) && (cx != qa_centerX || cy != qa_centerY)) {
            qa_centerX = cx;
            qa_centerY = cy;
            qa_posX = kDefPadX;
            qa_posY = cy - kQABtnH / 2;
            try { qa_layer->RelMove(qa_posX, qa_posY); } catch (...) {}
        }
    }

    // 动态态：依原生任务判定（g_qaAnyQuest/g_qaReady 由 itemeff.cpp 维护）
    // 有可接/可交任务才显示；有可交任务用 /2 棕书动效，否则 /0 原生灯泡动效；
    // 弹出窗口内优先播 /3 appear 动画（更贴近原生"新任务出现"），并放大放大强调。
    bool show = g_qaAnyQuest;
    bool appearing = (GetTickCount() < qa_appearUntil);
    AnimClip* want = nullptr;
    if (show) {
        if (appearing && !qa_clipC[3].empty()) want = &qa_clipC[3];      // 弹出动画优先
        else if (g_qaReady && !qa_clipC[2].empty()) want = &qa_clipC[2]; // 可交棕书
        else if (!qa_clipC[0].empty())         want = &qa_clipC[0];      // 常驻原生灯泡
        else if (!qa_clipC[2].empty())         want = &qa_clipC[2];      // 兜底：仅 /2 存在
    }

    if (qa_layer->visible != (show ? 1 : 0)) {
        try { qa_layer->visible = show ? 1 : 0; } catch (...) {}
    }
    // 切换动画 clip（可接<->可交）时重插首帧
    if (show && want && qa_appliedClip != want) {
        qa_appliedClip = want;
        qa_playFrame = 0;
        qa_playFrameTick = GetTickCount();
        try {
            qa_layer->RemoveCanvas(0);
            qa_layer->InsertCanvas(want->frames[0], 0, 255, 255, qa_mag, qa_mag);
        } catch (...) {}
    }
    // 弹出脉冲窗口内放大显示（mag 140），否则原始尺寸（mag 100）
    qa_mag = appearing ? 140 : 100;
    // 按 delay 循环推进当前动画帧
    if (show && qa_appliedClip) QAAdvancePlayback();

    // 无任务时不参与命中/悬停
    if (!show) { qa_hover = false; qa_mouseDown = false; return; }

    // 悬停轮询（地图上 MOUSEMOVE 可能不到达，主动读游戏光标）
    POINT pt{};
    if (CSGetGameCursor(pt)) {
        bool inside = QAHitTest(pt.x, pt.y);
        if (inside && !qa_hover) { qa_hover = true; play_ui_sound(L"BtMouseOver"); }
        else if (!inside && qa_hover) qa_hover = false;
    }
}

bool QuestAlertButton_HandleMouseMessage(UINT msg, WPARAM wParam, LPARAM lParam, LRESULT* /*plResult*/) {
    if (!qa_created || !qa_visible || !qa_layer || qa_layer->visible != 1) return false;
    int sx = static_cast<short>(lParam & 0xFFFF);
    int sy = static_cast<short>((lParam >> 16) & 0xFFFF);
    if (msg == WM_MOUSEMOVE) {
        bool inside = QAHitTest(sx, sy);
        if (inside && !qa_hover) { qa_hover = true; play_ui_sound(L"BtMouseOver"); }
        else if (!inside && qa_hover) qa_hover = false;
        return false;
    }
    if (msg == WM_LBUTTONDOWN) {
        bool hit = QAHitTest(sx, sy);
        LOG_INFO("[QA] DOWN sx=%d sy=%d cx=%d cy=%d hit=%d", sx, sy, qa_centerX, qa_centerY, (int)hit);
        if (hit && !qa_mouseDown) {            // 开关：按下即弹；窗口已开时再按则关闭（结束对话）
            qa_mouseDown = true;
            play_ui_sound(L"BtMouseClick");
            if (g_pQAListDlg) {
                // 关闭当前最顶层任务对话框（等价点“结束对话”）；指针由 DoModal hook 在窗口关闭时自动逐层还原/清空
                typedef void (__thiscall* t_SetRet)(void*, int);
                ((t_SetRet)0x9AB50A)(g_pQAListDlg, 2);
            } else {
                auto* pUser = CUserLocal::GetInstance();
                LOG_INFO("[QA] call ShowAutoStartQuestList pUser=%p", (void*)pUser);
                if (pUser) {
                    g_bQAOpening = true;            // 让 DoModal hook 捕获窗口指针
                    pUser->ShowAutoStartQuestList();   // 弹可自动接取/可交任务列表（模态阻塞）
                    g_bQAOpening = false;
                }
            }
        }
        return false;
    }
    if (msg == WM_LBUTTONUP) {
        bool hit = QAHitTest(sx, sy);
        LOG_INFO("[QA] UP sx=%d sy=%d hit=%d qa_mouseDown=%d", sx, sy, (int)hit, (int)qa_mouseDown);
        qa_mouseDown = false;   // 复位，允许下次按下再弹
        return false;
    }
    return false;
}

void QuestAlertButton_SetVisible(bool v) {
    qa_visible = v;
    if (qa_layer) { try { qa_layer->visible = v ? 1 : 0; } catch (...) {} }
}

// ============================================================
// HUD 门禁（跨场景）：登录界面 / 选人界面 / 原生现金商城 里左侧按钮不可见也不可点
//
// 实测判据（2026-09-28 日志）：上述场景里 CUIStatusBar / CUserLocal / get_field() 三项全为空，
// 游戏内三项都有值 —— 所以"三项都非空"即"在游戏地图里"。
// 离开游戏需连续 kLeaveConfirmFrames 帧确认：换图 / 进出商城的那一瞬间会有过渡帧（部分为空），
// 不确认会让按钮闪一下。进入游戏不做确认（立即恢复）。
// ============================================================
static bool ProbeInGame() {
    bool ok = false;
    __try {
        void* pStatusBar = *reinterpret_cast<void**>(0x00BEC208);          // CUIStatusBar 单例
        void* pUserLocal = *reinterpret_cast<void**>(0x00BEBF98);          // CUserLocal 单例
        void* pField = reinterpret_cast<void*(__cdecl*)()>(0x00437A0C)();  // get_field()
        ok = (pStatusBar != nullptr) && (pUserLocal != nullptr) && (pField != nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    return ok;
}

static bool g_hudInGame = false;

void HudBar_OnLeaveGame();   // 定义在本文件末尾

bool HudBar_Tick() {
    static int s_leaveFrames = 0;
    const int kLeaveConfirmFrames = 15;   // 约 0.5 秒

    if (ProbeInGame()) {
        s_leaveFrames = 0;
        g_hudInGame = true;
    } else if (g_hudInGame && ++s_leaveFrames >= kLeaveConfirmFrames) {
        s_leaveFrames = 0;
        g_hudInGame = false;
        HudBar_OnLeaveGame();
    }
    return g_hudInGame;
}

bool HudBar_InGame() {
    return g_hudInGame;
}

// 离开游戏时复位：不做的话，商城按钮"悬停 1 秒弹浮窗"的计时会被带进下一次进游戏，
// 任务灯泡的"新任务出现"放大动画也会在回游戏瞬间重播。
void HudBar_OnLeaveGame() {
    s_hover = false;
    s_mouseDown = false;

    cs_hover = false;
    cs_mouseDown = false;
    cs_hoverStart = 0;
    cs_panelTarget = false;
    cs_panelAnim = 0.0f;
    cs_panelShownLog = false;

    qa_hover = false;
    qa_mouseDown = false;
    qa_appearUntil = 0;

    // 退出布局：回游戏后由各按钮 Update 重新登记尺寸并重排
    hudbar::SetVisible(hudbar::kSlotSignin, false);
    hudbar::SetVisible(hudbar::kSlotCashShop, false);
    hudbar::SetVisible(hudbar::kSlotQuestAlert, false);
    hudbar::SetVisible(hudbar::kSlotBattleStats, false);

    BattleStats_OnLeaveGame();

    LOG_INFO("[HUD] left game scene: left-side buttons masked");
}
