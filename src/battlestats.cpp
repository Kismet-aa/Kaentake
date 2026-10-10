// ============================================================
// battlestats.cpp - 战斗统计 mini 面板
//
// 左侧按钮三态：等待开始 / 计时中 / 已停止（图标为可加载动态帧的序列帧）。
// 面板吸附在伤害统计面板(CUIDamageRank)底部，伤害统计关闭或最小化时面板隐藏、
// 并自动向服务端发一次"停止"（数据冻结保留，按钮回到等待开始）。
//
// WZ 路径（每帧节点带 delay 属性，帧号从 0 连续）：
//   按钮：现暂借签到按钮的 UI/UIWindow.img/DailyCheckin/btCheckin/normal/{1,2}；
//         专用图标做好后改成 UI/UIWindow.img/BattleStats/btBattle/normal/{0,1,2}
//   面板：UI/UIWindow.img/BattleStats/mini/backgrnd   背景整图 223x156（缺失则画深色兜底）
// ============================================================
#include "pch.h"
#include "battlestats.h"
#include "uiDamageRank.h"
#include "hudbuttons.h"   // hudbar: 左侧按钮容器栈式布局

#include "wvs/util.h"
#include "wvs/wndman.h"
#include "wvs/wnd.h"
#include "wvs/clientsocket.h"
#include "wvs/packet.h"
#include "ztl/ztl.h"
#include "debug.h"

#include <windows.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

// ---- 协议 ----
constexpr unsigned short kOpControl = 0x3713;
constexpr unsigned char kReqStart = 7;
constexpr unsigned char kReqStop = 8;
constexpr unsigned char kReqSnapshot = 9;

// ---- 面板 ----
constexpr int kPanelW = 223;
constexpr int kPanelH = 156;
constexpr int kPanelGap = 2;      // 与伤害统计面板的垂直间距
constexpr int kPanelZ = -1073343195;
constexpr int kValueRight = 204;  // 数值右对齐 x
constexpr int kEstY = 134;        // 升级预估行 y

// ---- 左侧按钮 ----
// 位置由 hudbuttons.cpp 的 hudbar 栈式布局统一分配（Slot 顺序：签到 → 商城 → 任务 → 战斗统计）
constexpr int kBtnSize = 36;         // 标称尺寸（注册进布局用；实际显示尺寸按帧图自适应）
constexpr int kBtnZ = -1073343400;
constexpr int kDefPadX = 10;

// ---- 引擎接口 ----
constexpr uintptr_t kAddrSetFont = 0x0046341A;
constexpr uintptr_t kAddrUiSound = 0x00989588;
auto PlayUiSound = reinterpret_cast<void(__cdecl*)(const wchar_t*)>(kAddrUiSound);

// ---- WZ 节点 ----
// 命名规则（与左侧签到/商城按钮同款）：节点名 + "/<动画组>"，动画组内再 "/<帧号>"，
// 每帧是一个画布节点、挂一个 delay 属性（毫秒）。代码从 <前缀>/0 开始逐帧读到缺失为止。
// 所以下面三段里的 0/1/2 是"动画组"编号，不是帧号；帧号在它们的下一级（如 .../normal/1/0）。
//
// ★ 按钮图标暂借签到按钮的三态序列帧（战斗统计专用图标做好后，把下面 3 行换成：
//   UI/UIWindow.img/BattleStats/btBattle/normal/0  = 等待开始
//   UI/UIWindow.img/BattleStats/btBattle/normal/1  = 计时中
//   UI/UIWindow.img/BattleStats/btBattle/normal/2  = 已停止
// 换路径即可，代码其它地方不用动（按钮尺寸按帧图自适应，居中锚点不变）。
//
// 按钮·等待开始：未统计 / 空闲态。点击 = 清空数据并开始计时（当前就是这一态）。
const wchar_t* kWzBtnWait = L"UI/UIWindow.img/DailyCheckin/btCheckin/normal/1";
// 按钮·计时中：统计进行中，组内多做几帧即为循环动画。
const wchar_t* kWzBtnRun = L"UI/UIWindow.img/DailyCheckin/btCheckin/normal/2";
// 按钮·已停止：已冻结并保留数据（再点一下 = 清空并重新开始计时）。
const wchar_t* kWzBtnStop = L"UI/UIWindow.img/DailyCheckin/btCheckin/normal/1";
// 面板背景整图：223x156。时长/总伤害/金币/经验/升级预估这些文字都由代码画在这张图上。
const wchar_t* kWzPanelBg = L"UI/UIWindow.img/BattleStats/backgrnd";

struct AnimClip {
    std::vector<IWzCanvasPtr> frames;
    std::vector<int> delays;
    bool Empty() const { return frames.empty(); }
};

struct Snapshot {
    bool got = false;
    bool active = false;
    long long elapsed = 0;
    int killed = 0;
    long long mesos = 0;
    long long exp = 0;
    long long damage = 0;
    long long remainExp = -1;
    int estKills = -1;
    int estSeconds = -1;
    DWORD recvTick = 0;
};

enum class BtnState { Wait, Run, Stop };

Snapshot s_snap;
AnimClip s_clipWait, s_clipRun, s_clipStop;
bool s_texTried = false;
int s_texRetry = 0;
bool s_fontsTried = false;
bool s_bgTried = false;
IWzCanvasPtr s_panelBg;
IWzFontPtr s_fontValue;
IWzFontPtr s_fontEst;

IWzGr2DLayerPtr s_btnLayer;
IWzCanvasPtr s_btnCanvas;
int s_btnCenterX = 0;
int s_btnCenterY = 0;
int s_btnW = kBtnSize;   // 实际显示尺寸（按帧图自适应，命中区同步）
int s_btnH = kBtnSize;
bool s_btnCreated = false;
bool s_btnHover = false;
bool s_btnDown = false;
AnimClip* s_btnClip = nullptr;
int s_btnFrame = 0;
DWORD s_btnFrameTick = 0;

IWzGr2DLayerPtr s_panelLayer;
bool s_panelCreated = false;
bool s_stopSentForHidden = false;
bool s_snapshotRequested = false;
DWORD s_lastDrawTick = 0;

// ---------------- WZ / 字体 ----------------
IWzCanvasPtr LoadCanvas(const wchar_t* path) {
    if (!path) return IWzCanvasPtr();
    try {
        return get_unknown(get_rm()->GetObjectA(path));
    } catch (...) {
        return IWzCanvasPtr();
    }
}

void LoadAnimFrames(const wchar_t* prefix, AnimClip& clip) {
    for (int i = 0; i < 64; ++i) {
        wchar_t path[160];
        swprintf(path, _countof(path), L"%s/%d", prefix, i);
        IWzCanvasPtr frame = LoadCanvas(path);
        if (!frame) break;
        clip.frames.push_back(frame);
        int delay = 100;
        try {
            IWzPropertyPtr prop = get_rm()->GetObjectA(path).GetUnknown();
            if (prop) {
                Ztl_variant_t v = prop->item[L"delay"];
                if (v.vt == VT_I4) delay = v.lVal;
                else if (v.vt == VT_I2) delay = v.iVal;
            }
        } catch (...) {}
        clip.delays.push_back(delay > 0 ? delay : 100);
    }
}

void EnsureTextures() {
    if (s_texTried) return;
    s_texTried = true;
    if (s_clipWait.Empty()) LoadAnimFrames(kWzBtnWait, s_clipWait);
    if (s_clipRun.Empty()) LoadAnimFrames(kWzBtnRun, s_clipRun);
    if (s_clipStop.Empty()) LoadAnimFrames(kWzBtnStop, s_clipStop);
    if (s_clipWait.Empty() || s_clipRun.Empty() || s_clipStop.Empty()) {
        if (++s_texRetry < 1800) {
            s_texTried = false;   // WZ 未就绪，下一帧重试（上限约 1 分钟）
        } else if (s_texRetry == 1800) {
            LOG_INFO("[BattleStats] button WZ missing: wait=%d run=%d stop=%d",
                     (int)s_clipWait.frames.size(), (int)s_clipRun.frames.size(), (int)s_clipStop.frames.size());
        }
    }
    if (!s_bgTried) {
        s_panelBg = LoadCanvas(kWzPanelBg);
        if (s_panelBg) s_bgTried = true;
    }
}

bool MakeFont(IWzFontPtr& out, unsigned long color, int size) {
    if (out) return true;
    try {
        PcCreateObject<IWzFontPtr>(L"Canvas#Font", out, nullptr);
        if (!out) return false;
        auto fn = reinterpret_cast<HRESULT(__thiscall*)(
            IWzFont*, Ztl_bstr_t, unsigned long, unsigned long, const Ztl_variant_t&)>(kAddrSetFont);
        return SUCCEEDED(fn(out, L"Dotum", size, color, Ztl_variant_t(L"B")));
    } catch (...) {
        return false;
    }
}

void EnsureFonts() {
    if (s_fontsTried) return;
    s_fontsTried = true;
    const bool a = MakeFont(s_fontValue, 0xFFFFFF00, 11);
    const bool b = MakeFont(s_fontEst, 0xFFB8D936, 9);
    if (!a || !b) s_fontsTried = false;
}

void BindHudOrigin(const IWzGr2DLayerPtr& layer) {
    if (!layer) return;
    try {
        if (!CWndMan::IsInstantiated()) return;
        auto wndMan = CWndMan::GetInstance();
        if (!wndMan) return;
        IUnknownPtr origin = wndMan->GetOrgWindowEx(CWnd::Origin_LT);
        if (origin) layer->origin = static_cast<IUnknown*>(origin);
    } catch (...) {}
}

// ---------------- 左侧三态按钮 ----------------
void SyncButtonSize(const AnimClip* clip);   // 定义在下方（按帧图尺寸自适应图层）

bool EnsureButtonCreated() {
    if (s_btnCreated) return true;
    EnsureTextures();
    if (s_clipWait.Empty()) return false;

    auto gr = get_gr();
    if (!gr) return false;

    // 注册进左侧按钮容器；中心由 hudbar 给出（不可见/未就绪时用屏幕中线兜底，下一帧重排会纠正）
    hudbar::Register(hudbar::kSlotBattleStats, kBtnSize, kBtnSize);
    hudbar::SetVisible(hudbar::kSlotBattleStats, true);
    s_btnCenterX = kDefPadX + kBtnSize / 2;
    s_btnCenterY = get_screen_height() / 2;
    hudbar::GetCenter(hudbar::kSlotBattleStats, s_btnCenterX, s_btnCenterY);

    try {
        s_btnLayer = gr->CreateLayer(0, 0, kBtnSize, kBtnSize, kBtnZ,
                                     static_cast<IUnknown*>(s_clipWait.frames[0]), vtMissing);
        if (!s_btnLayer) return false;
        BindHudOrigin(s_btnLayer);
        s_btnLayer->color = 0xFFFFFFFF;
        s_btnLayer->visible = 1;
        SyncButtonSize(&s_clipWait);
        s_btnCanvas = s_clipWait.frames[0];
        s_btnClip = nullptr;   // 让首次状态切换把帧装进去
        s_btnCreated = true;
        LOG_INFO("[BattleStats] button created; frames wait=%d run=%d stop=%d",
                 (int)s_clipWait.frames.size(), (int)s_clipRun.frames.size(), (int)s_clipStop.frames.size());
    } catch (...) {
        return false;
    }
    return true;
}

// 按当前帧图尺寸自适应图层大小（中心锚点不动），避免复用的图不是 36x36 时错位/裁切。
void SyncButtonSize(const AnimClip* clip) {
    int w = kBtnSize;
    int h = kBtnSize;
    if (clip && !clip->frames.empty()) {
        try {
            const int fw = static_cast<int>(clip->frames[0]->width);
            const int fh = static_cast<int>(clip->frames[0]->height);
            if (fw > 0 && fh > 0 && fw <= 128 && fh <= 128) {
                w = fw;
                h = fh;
            }
        } catch (...) {}
    }
    s_btnW = w;
    s_btnH = h;
    if (!s_btnLayer) return;
    try {
        s_btnLayer->width = w;
        s_btnLayer->height = h;
        s_btnLayer->RelMove(s_btnCenterX - w / 2, s_btnCenterY - h / 2);
    } catch (...) {}
}

void SetButtonClip(BtnState state) {
    AnimClip* clip = &s_clipWait;
    if (state == BtnState::Run) clip = &s_clipRun;
    else if (state == BtnState::Stop) clip = &s_clipStop;
    if (clip->Empty() || clip == s_btnClip) return;

    s_btnClip = clip;
    s_btnFrame = 0;
    s_btnFrameTick = GetTickCount();
    SyncButtonSize(clip);
    if (!s_btnLayer) return;
    try {
        s_btnLayer->RemoveCanvas(0);
        s_btnLayer->InsertCanvas(clip->frames[0], 0, 255, 255, 100, 100);
    } catch (...) {}
}

void AdvanceButtonAnim() {
    if (!s_btnLayer || !s_btnClip || s_btnClip->frames.size() < 2) return;
    const DWORD now = GetTickCount();
    int guard = 0;
    while (guard++ < 8) {
        const int delay = s_btnClip->delays[s_btnFrame];
        if (now - s_btnFrameTick < static_cast<DWORD>(delay)) break;
        s_btnFrameTick += delay;
        s_btnFrame = (s_btnFrame + 1) % static_cast<int>(s_btnClip->frames.size());
        try {
            s_btnLayer->RemoveCanvas(0);
            s_btnLayer->InsertCanvas(s_btnClip->frames[s_btnFrame], 0, 255, 255, 100, 100);
        } catch (...) {}
    }
}

// 位置由 hudbar 统一分配：其它按钮显隐或分辨率变化都会重排，这里每帧同步一次即可
void UpdateButtonPlacement() {
    hudbar::SetVisible(hudbar::kSlotBattleStats, true);   // 本按钮常驻
    int cx = 0, cy = 0;
    if (!hudbar::GetCenter(hudbar::kSlotBattleStats, cx, cy)) return;
    if (cx == s_btnCenterX && cy == s_btnCenterY) return;
    s_btnCenterX = cx;
    s_btnCenterY = cy;
    SyncButtonSize(s_btnClip ? s_btnClip : &s_clipWait);
}

bool ButtonHitTest(int screenX, int screenY) {
    if (!s_btnCreated || !s_btnLayer || s_btnLayer->visible != 1) return false;
    const int left = s_btnCenterX - s_btnW / 2;
    const int top = s_btnCenterY - s_btnH / 2;
    return screenX >= left && screenY >= top && screenX < left + s_btnW && screenY < top + s_btnH;
}

// ---------------- 面板 ----------------
bool PanelShouldShow() {
    auto& rank = CUIDamageRank::GetInstance();
    return rank.IsVisible() && !rank.IsMinimized();
}

bool EnsurePanelCreated() {
    if (s_panelCreated) return true;
    auto gr = get_gr();
    if (!gr) return false;

    IWzCanvasPtr blank;
    PcCreateObject<IWzCanvasPtr>(L"Canvas", blank, nullptr);
    if (!blank) return false;
    blank->Create(kPanelW, kPanelH, vtMissing, vtMissing);

    try {
        s_panelLayer = gr->CreateLayer(0, 0, kPanelW, kPanelH, kPanelZ,
                                       static_cast<IUnknown*>(blank), vtMissing);
        if (!s_panelLayer) return false;
        BindHudOrigin(s_panelLayer);
        s_panelLayer->width = kPanelW;
        s_panelLayer->height = kPanelH;
        s_panelLayer->color = 0xFFFFFFFF;
        s_panelLayer->visible = 0;
        s_panelCreated = true;
        LOG_INFO("[BattleStats] panel created (bg=%d)", s_panelBg ? 1 : 0);
    } catch (...) {
        return false;
    }
    return true;
}

std::string FormatComma(long long value) {
    if (value < 0) value = 0;
    char raw[32];
    std::snprintf(raw, sizeof(raw), "%lld", value);
    std::string out;
    const int len = static_cast<int>(strlen(raw));
    for (int i = 0; i < len; ++i) {
        if (i > 0 && ((len - i) % 3) == 0) out.push_back(',');
        out.push_back(raw[i]);
    }
    return out;
}

std::string FormatTime(long long seconds) {
    if (seconds < 0) seconds = 0;
    char out[32];
    std::snprintf(out, sizeof(out), "%02lld:%02lld:%02lld",
                  seconds / 3600, (seconds / 60) % 60, seconds % 60);
    return std::string(out);
}

void DrawRightText(IWzCanvasPtr canvas, IWzFontPtr font, int right, int y, const std::string& text) {
    if (!canvas || !font || text.empty()) return;
    try {
        const int width = static_cast<int>(font->CalcTextWidth(Ztl_bstr_t(text.c_str()), Ztl_variant_t()));
        canvas->DrawTextA(right - width, y, text.c_str(), font);
    } catch (...) {}
}

void DrawLeftText(IWzCanvasPtr canvas, IWzFontPtr font, int x, int y, const char* text) {
    if (!canvas || !font || !text || !*text) return;
    try {
        canvas->DrawTextA(x, y, text, font);
    } catch (...) {}
}

void DrawPanel() {
    if (!s_panelLayer) return;
    EnsureFonts();

    IWzCanvasPtr canvas;
    PcCreateObject<IWzCanvasPtr>(L"Canvas", canvas, nullptr);
    if (!canvas) return;
    canvas->Create(kPanelW, kPanelH, vtMissing, vtMissing);

    if (s_panelBg) {
        try { canvas->Copy(0, 0, s_panelBg); } catch (...) {}
    } else {
        try { canvas->DrawRectangle(0, 0, kPanelW, kPanelH, 0xD0101014); } catch (...) {}
    }

    long long elapsed = s_snap.elapsed;
    if (s_snap.active) elapsed += static_cast<long long>((GetTickCount() - s_snap.recvTick) / 1000);

    DrawRightText(canvas, s_fontValue, kValueRight, 47, FormatTime(elapsed));
    DrawRightText(canvas, s_fontValue, kValueRight, 70, FormatComma(s_snap.damage));
    DrawRightText(canvas, s_fontValue, kValueRight, 93, FormatComma(s_snap.mesos));
    DrawRightText(canvas, s_fontValue, kValueRight, 116, FormatComma(s_snap.exp));

    char line[160];
    if (s_snap.remainExp < 0) {
        std::snprintf(line, sizeof(line), "已满级");
    } else if (s_snap.estKills < 0) {
        std::snprintf(line, sizeof(line), "距离升级需击杀 -- 只怪物    --");
    } else if (s_snap.estSeconds < 0) {
        std::snprintf(line, sizeof(line), "距离升级需击杀 %s 只怪物    --", FormatComma(s_snap.estKills).c_str());
    } else {
        std::snprintf(line, sizeof(line), "距离升级需击杀 %s 只怪物    %lld 分钟",
                      FormatComma(s_snap.estKills).c_str(),
                      static_cast<long long>(s_snap.estSeconds) / 60);
    }
    DrawLeftText(canvas, s_fontEst, 10, kEstY, line);

    try {
        s_panelLayer->RemoveCanvas(0);
        s_panelLayer->InsertCanvas(canvas, 0, 255, 255, 100, 100);
    } catch (...) {}
}

// ---------------- 发包 ----------------
void SendRequest(unsigned char action) {
    COutPacket packet(kOpControl);
    packet.Encode1(action);
    CClientSocket::GetInstance()->SendPacket(packet);
    LOG_INFO("[BattleStats] request %u sent", (unsigned)action);
}

void OnButtonClicked() {
    PlayUiSound(L"BtMouseClick");
    if (s_snap.active) {
        SendRequest(kReqStop);
        s_snap.active = false;                 // 乐观更新，服务端快照回来会纠正
    } else {
        SendRequest(kReqStart);
        s_snap.active = true;
        s_snap.elapsed = 0;
        s_snap.recvTick = GetTickCount();
    }
    s_stopSentForHidden = false;
    s_lastDrawTick = 0;
}

// ---------------- 每帧 ----------------
void UpdatePanel() {
    if (!PanelShouldShow()) {
        if (s_snap.active && !s_stopSentForHidden) {
            SendRequest(kReqStop);             // 面板随伤害统计隐藏 -> 冻结保留
            s_snap.active = false;
            s_stopSentForHidden = true;
            s_lastDrawTick = 0;
        }
        if (s_panelCreated && s_panelLayer) {
            try { s_panelLayer->visible = 0; } catch (...) {}
        }
        return;
    }

    if (!s_snapshotRequested) {
        SendRequest(kReqSnapshot);
        s_snapshotRequested = true;
    }

    if (!EnsurePanelCreated()) return;

    auto& rank = CUIDamageRank::GetInstance();
    const int x = rank.GetScreenPosX();
    const int y = rank.GetScreenPosY() + rank.GetPanelHeight() + kPanelGap;
    try {
        s_panelLayer->width = kPanelW;
        s_panelLayer->height = kPanelH;
        s_panelLayer->RelMove(x, y);
        s_panelLayer->visible = 1;
    } catch (...) {}

    const DWORD now = GetTickCount();
    if (now - s_lastDrawTick >= 500) {
        s_lastDrawTick = now;
        DrawPanel();
    }
}

}  // namespace

// ---------------- 对外接口 ----------------
void BattleStats_Update() {
    EnsureButtonCreated();
    EnsureTextures();

    if (s_btnCreated) {
        UpdateButtonPlacement();
        BtnState state = BtnState::Wait;
        if (PanelShouldShow()) {
            if (s_snap.active) state = BtnState::Run;
            else if (s_snap.got) state = BtnState::Stop;
        }
        SetButtonClip(state);
        AdvanceButtonAnim();
    }

    UpdatePanel();
}

bool BattleStats_HandleMouseMessage(UINT msg, WPARAM /*wParam*/, LPARAM lParam, LRESULT* /*plResult*/) {
    if (!s_btnCreated || !HudBar_InGame()) return false;   // 非游戏场景一律不响应
    const int screenX = static_cast<short>(lParam & 0xFFFF);
    const int screenY = static_cast<short>((lParam >> 16) & 0xFFFF);

    if (msg == WM_MOUSEMOVE) {
        const bool inside = ButtonHitTest(screenX, screenY);
        if (inside && !s_btnHover) PlayUiSound(L"BtMouseOver");
        s_btnHover = inside;
        return false;
    }
    if (msg == WM_LBUTTONDOWN) {
        if (ButtonHitTest(screenX, screenY)) {
            s_btnDown = true;
            PlayUiSound(L"BtMouseClick");
        }
        return false;
    }
    if (msg == WM_LBUTTONUP) {
        if (s_btnDown && ButtonHitTest(screenX, screenY)) OnButtonClicked();
        s_btnDown = false;
        return false;
    }
    return false;
}

void BattleStats_HandleInbound(CInPacket* p) {
    if (!p) return;
    p->SetOffset(p->GetOffset() + 2);   // 跳过 2 字节 opcode

    Snapshot next;
    next.active = p->Decode<unsigned char>() != 0;
    next.elapsed = p->Decode<int>();
    next.killed = p->Decode<int>();
    next.mesos = p->Decode<long long>();
    next.exp = p->Decode<long long>();
    next.damage = p->Decode<long long>();
    next.remainExp = p->Decode<long long>();
    next.estKills = p->Decode<int>();
    next.estSeconds = p->Decode<int>();
    next.got = true;
    next.recvTick = GetTickCount();

    s_snap = next;
    if (s_snap.active) s_stopSentForHidden = false;   // 重新开始后允许再次自动冻结
    s_lastDrawTick = 0;                               // 立即重绘
    LOG_INFO("[BattleStats] snapshot active=%d t=%lld dmg=%lld kills=%d est=%d/%d",
             next.active ? 1 : 0, next.elapsed, next.damage, next.killed, next.estKills,
             next.estSeconds);
}

// 离开游戏场景：收起按钮交互态并从布局摘除（回游戏后 Update 会重新登记）
void BattleStats_OnLeaveGame() {
    s_btnHover = false;
    s_btnDown = false;
    hudbar::SetVisible(hudbar::kSlotBattleStats, false);
}
