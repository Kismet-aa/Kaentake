// chatemoticon.cpp —— 聊天表情包（GMS083 Kaentake 移植到北斗客户端）
//
// 功能：
//   1) 聊天输入框右侧 14x14 表情按钮（normal / mouseOver / pressed 三态），点击开合选择面板。
//   2) 表情面板 384x314：4 个分类页签、4x4=16 宫格、滚动条、悬停高亮、关闭、ESC 关闭。
//   3) 宫格预览策略（用户定案）：
//        - 常态：只画动画第一帧的静态图（effect/0），不加载后续帧、不做逐帧重绘。
//        - 悬停：鼠标停在某一格时才为该表情加载整段帧序列，并从第一帧起按 delay 循环播放。
//        - 移开：立即停止播放并释放该格的整段帧序列，只保留第一帧，回到静态显示。
//        - 释放点：悬停换格 / 鼠标移开 / 切页签 / 滚动翻页 / 关窗；同一时刻只有 1 份完整帧序列。
//   4) 选中表情发包 -> 服务端转播 -> 同地图角色头顶叠加气泡 + 表情动画，约 3 秒后自动消失。
//
// 约定：
//   - 所有引擎调用均用 SEH / try-catch 包裹，资源缺失只降级为「不显示 + 一条日志」，绝不崩溃。
//   - 窗口渲染是 dirty-based：悬停播放期间必须每帧 InvalidateRect，静态态不重绘。
//   - CreateWnd 第 7 参传 0（不抢键盘焦点），否则 ESC / NPC 对话会失效。

#include "pch.h"

#include "hook.h"
#include "debug.h"

#include "wvs/packet.h"
#include "wvs/util.h"
#include "wvs/wnd.h"
#include "wvs/wndman.h"
#include "wvs/userlocal.h"
#include "wvs/clientsocket.h"
#include "ztl/ztl.h"

#include <cstdio>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ChatEmoticon {
namespace {

// ---------------------------------------------------------------------------
// 本机地址与 opcode
// ---------------------------------------------------------------------------
constexpr uintptr_t kAddrStatusBarInstance = 0x00BEC208;      // CUIStatusBar 单例
constexpr uintptr_t kAddrUserPoolInstance = 0x00BEBFA8;       // CUserPool 单例（头顶动画定位用）
constexpr uintptr_t kAddrPlayUiSound = 0x00989588;            // 与 addr_common.h 一致
constexpr uintptr_t kAddrUserPoolGetUser = 0x009716ED;        // CUserPool::GetUser(dwCharacterId)
constexpr uintptr_t kAddrUserGetVecCtrl = 0x004AD42B;         // CUser::GetVecCtrl()
constexpr uintptr_t kAddrCreateAnimLayer = 0x0043EA3E;        // 与 cashshopwnd.cpp 同一封装语义

constexpr unsigned short kSendOpcodeChatEmoticon = 0x3732;    // C -> S

// ---------------------------------------------------------------------------
// 面板几何（与移植包一致）
// ---------------------------------------------------------------------------
constexpr int kButtonSize = 14;
constexpr int kWindowWidth = 384;
constexpr int kWindowHeight = 314;
constexpr int kGridLeft = 9;
constexpr int kGridTop = 51;
constexpr int kCellWidth = 85;
constexpr int kCellHeight = 60;
constexpr int kColumns = 4;
constexpr int kVisibleRows = 4;
constexpr int kTabLeft = 4;
constexpr int kTabTop = 24;
constexpr int kTabWidth = 34;
constexpr int kTabHeight = 19;
constexpr int kScrollLeft = 364;
constexpr int kScrollTop = 47;
constexpr int kScrollLength = 253;
constexpr int kScrollArrow = 12;
constexpr int kCloseLeft = 366;
constexpr int kCloseTop = 5;
constexpr int kCloseSize = 14;
constexpr int kButtonOffsetX = 520;         // UIWindow.img/ChatExpression/lbBtOpenOffset
constexpr int kButtonOffsetFromBottom = -60;
constexpr int kStatusBarNativeWidth = 800;
constexpr int kStatusBarNativeHeight = 600;

// 帧播放参数
constexpr int kDefaultFrameMs = 120;   // delay 缺失时的默认单帧时长
constexpr int kMinFrameMs = 16;        // 单帧时长下限，防除零 / 过快
constexpr int kMaxFrames = 64;         // 单表情最大帧数，防畸形节点无限枚举
constexpr int kMaxCachedEntries = 192; // 首帧缓存上限，长会话不会无限增长

// 头顶表现
constexpr DWORD kEmoteDurationMs = 3000;
constexpr DWORD kTickIntervalMs = 200;   // Tick 执行间隔：状态栏位置不需要每帧检查

// ---------------------------------------------------------------------------
// 表情分类与 ID 表（与服务端 ChatEmoticonHandler 的白名单一致）
// ---------------------------------------------------------------------------
constexpr int kDynamic0[] = {
    100001, 100002, 100003, 100004, 100005, 100006, 100007, 100008,
    100009, 100010, 101001, 101002, 101003, 101004, 101005, 101006,
    101007, 101008, 101009, 101010, 102001, 102002, 102003, 102004,
    102005, 102006, 102007, 102008, 102009, 102010, 102011, 102012,
    102013, 102014, 102015, 102016, 102017, 102018, 102019, 102020,
    102021, 102022, 102023, 102024, 103001, 103002, 103003, 103004,
    103005, 103006, 103007, 104001, 104002, 104003, 104004, 104005,
    105001, 105002, 105003, 105004, 106001, 106002, 106003, 106004,
    106005, 106006, 107001, 107002, 107003, 107004, 107005, 107006,
    108000, 108001, 108002, 108003, 108004, 108005, 108006, 108007,
    108008, 108009, 108010, 108011, 108012, 108013, 108014, 108015,
    108016, 108017, 108018, 108019, 108020, 108021, 108022, 108023,
    108024, 108027, 108025, 108026
};

constexpr int kDynamic1[] = {
    200001, 200002, 200003, 200004, 200005, 201001, 201002, 201003,
    201004, 202001, 202002, 202003, 202004, 203001, 203002, 203003,
    203004, 203005, 203006, 204001, 204002, 204003, 204004, 204005,
    204006, 205001, 205002, 205003, 205004, 205005, 205006, 206001,
    206002, 206003, 206004, 206005, 206006, 207001, 207002, 207003,
    207004, 207005, 207006, 208000, 208001, 208002, 208003
};

constexpr int kDynamic2[] = {
    300120, 300001, 300002, 300003, 300004, 300005, 300006, 300007,
    300008, 300009, 300010, 300011, 300012, 300013, 300014, 300015,
    300016, 300017, 300018, 300019, 300020, 300021, 300022, 300023,
    300024, 300025, 300026, 300027, 300028, 300029, 300030, 300031,
    300032, 300033, 300034, 300035, 300036, 300037, 300038, 300039,
    300040, 300041, 300042, 300043, 300044, 300045, 300046, 300047,
    300048, 300049, 300050, 300051, 300052, 300053, 300054, 300055,
    300056, 300057, 300058, 300059, 300060, 300061, 300062, 300063,
    300064, 300065, 300066, 300067, 300068, 300069, 300070, 300071,
    300072, 300073, 300074, 300075, 300076, 300077, 300078, 300079,
    300080, 300081, 300082, 300083, 300084, 300085, 300086, 300087,
    300088, 300089, 300090, 300091, 300092, 300093, 300094, 300095,
    300096, 300097, 300098, 300099, 300100, 300101, 300102, 300103,
    300104, 300105, 300106, 300107, 300108, 300109, 300110, 300111,
    300112, 300113, 300114, 300115, 300116, 300117, 300118, 300119
};

constexpr int kDynamic3[] = {301000, 301001, 301002};

struct IdView {
    const int* data = nullptr;
    int size = 0;
};

IdView CategoryIds(int category) {
    switch (category) {
    case 0: return {kDynamic0, _countof(kDynamic0)};
    case 1: return {kDynamic1, _countof(kDynamic1)};
    case 2: return {kDynamic2, _countof(kDynamic2)};
    case 3: return {kDynamic3, _countof(kDynamic3)};
    default: return {};
    }
}

int CategoryForId(int id) {
    if (id >= 100000 && id < 200000) return 0;
    if (id >= 200000 && id < 300000) return 1;
    if (id >= 300001 && id <= 300120) return 2;
    if (id >= 301000 && id <= 301002) return 3;
    return -1;
}

bool IsKnownId(int id) {
    const int category = CategoryForId(id);
    const IdView ids = CategoryIds(category);
    for (int i = 0; i < ids.size; ++i) {
        if (ids.data[i] == id) {
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// 资源读取
// ---------------------------------------------------------------------------
IWzCanvasPtr LoadUiCanvas(const wchar_t* path) {
    IWzCanvasPtr canvas;
    if (!path || !get_rm()) {
        return canvas;
    }
    try {
        canvas = get_unknown(get_rm()->GetObjectA(const_cast<wchar_t*>(path)));
    }
    catch (...) {
    }
    return canvas;
}

void BuildFramePath(wchar_t* buffer, size_t count, int category, int id, int frame) {
    if (!buffer || count == 0) {
        return;
    }
    _snwprintf_s(buffer, count, _TRUNCATE, L"Effect/ChatEmoticon.img/Dynamic%d/%d/effect/%d",
                 category, id, frame);
}

IWzCanvasPtr LoadFrameCanvas(int category, int id, int frame) {
    if (category < 0 || category > 3) {
        return nullptr;
    }
    wchar_t path[160] = {};
    BuildFramePath(path, _countof(path), category, id, frame);
    return LoadUiCanvas(path);
}

void BlitAt(IWzCanvas* destination, const IWzCanvasPtr& source, int x, int y) {
    if (!destination || !source) {
        return;
    }
    try {
        destination->CopyEx(x, y, source, CANVAS_ALPHATYPE::CA_REMOVEALPHA, 0, 0, 0, 0, 0, 0);
    }
    catch (...) {
    }
}

// sourceWidth/sourceHeight > 0 时直接用缓存尺寸，省掉每帧的 COM 属性调用
void BlitCentered(IWzCanvas* destination, const IWzCanvasPtr& source, int left, int top,
                  int width, int height, int sourceWidth = 0, int sourceHeight = 0) {
    if (!destination || !source) {
        return;
    }
    if (sourceWidth <= 0 || sourceHeight <= 0) {
        try {
            sourceWidth = static_cast<int>(source->width);
            sourceHeight = static_cast<int>(source->height);
        }
        catch (...) {
            return;
        }
    }
    BlitAt(destination, source, left + (width - sourceWidth) / 2, top + (height - sourceHeight) / 2);
}

// ---------------------------------------------------------------------------
// 运行时开关与本机调用
// ---------------------------------------------------------------------------
bool g_bOverheadEnabled = true;   // 头顶表现开关（地址 sanity-check 失败时降级关闭）
bool g_bOverheadWarned = false;
bool g_bPoolResolved = false;     // CUserPool 单例是否已解析成功（进图后才有）

void* g_pBoundStatusBar = nullptr;  // 已绑定的状态栏；状态栏重建时同步重建按钮
DWORD g_lastTickMs = 0;            // Tick 上次执行时刻（降频用）


// 函数地址体检：首字节是 0x00 / 0xFF / 0xCC（未映射 / 全一 / int3）就认为地址无效
bool LooksLikeCode(uintptr_t address) {
    if (!address) {
        return false;
    }
    unsigned char first = 0x00;
    __try {
        first = *reinterpret_cast<unsigned char*>(address);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return first != 0x00 && first != 0xFF && first != 0xCC;
}

void PlaySound(const wchar_t* name) {
    if (!name) {
        return;
    }
    __try {
        reinterpret_cast<void(__cdecl*)(const wchar_t*)>(kAddrPlayUiSound)(name);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// 发包统一走项目封装 CClientSocket::GetInstance()->SendPacket（内部即 0x0049637B），
// 单例地址由 wvs/clientsocket.h 的 TSingleton 维护，不再裸读地址。

void SendRequest(int id) {
    if (!IsKnownId(id) || !CClientSocket::IsInstantiated() || !CClientSocket::GetInstance()) {
        return;
    }
    COutPacket packet(kSendOpcodeChatEmoticon);
    packet.Encode4(static_cast<unsigned int>(id));
    try {
        CClientSocket::GetInstance()->SendPacket(packet);
    }
    catch (...) {
    }
}

void* GetUserById(unsigned int dwCharacterId) {
    if (!g_bOverheadEnabled) {
        return nullptr;
    }
    void* user_pool = nullptr;
    __try {
        user_pool = *reinterpret_cast<void**>(kAddrUserPoolInstance);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        user_pool = nullptr;
    }
    if (!user_pool) {
        return nullptr;
    }
    void* user = nullptr;
    __try {
        user = reinterpret_cast<void* (__thiscall*)(void*, unsigned int)>(kAddrUserPoolGetUser)(user_pool, dwCharacterId);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        user = nullptr;
    }
    return user;
}

// 头顶表现的可用性必须「惰性检测」：DLL 附加 / 登录界面时 CUserPool 还没创建，
// 那时读单例必然是 null（实跑日志 pool=00000000(null) overhead=0 就是这个原因），
// 绝不能据此一次性永久禁用。改成第一次真的要显示表情时才解析，成功就记住。
bool EnsureOverheadReady() {
    if (g_bPoolResolved) {
        return g_bOverheadEnabled;
    }
    void* userPool = nullptr;
    __try {
        userPool = *reinterpret_cast<void**>(kAddrUserPoolInstance);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        userPool = nullptr;
    }
    if (!userPool) {
        return false;   // 还没进图 / 地址不对，下次收包再试
    }
    g_bPoolResolved = true;
    g_bOverheadEnabled = LooksLikeCode(kAddrUserPoolGetUser) && LooksLikeCode(kAddrUserGetVecCtrl) &&
                         LooksLikeCode(kAddrCreateAnimLayer);
    return g_bOverheadEnabled;
}

// CUser::GetVecCtrl 返回 IWzVector2DPtr*，头顶图层挂到它上面即可跟随角色移动
bool GetUserVecCtrl(void* user, IWzVector2DPtr& result) {
    if (!user || !g_bOverheadEnabled) {
        return false;
    }
    bool ok = false;
    __try {
        // _com_ptr_t::operator& 返回的是裸接口指针(IWzVector2D**)，这里要的是智能指针对象自身的地址，
        // 让被调者把结果直接写进 result（与 CWndMan::GetOrgWindow 的写法一致）
        IWzVector2DPtr* pResult = reinterpret_cast<IWzVector2DPtr*>(&reinterpret_cast<unsigned char&>(result));
        ok = reinterpret_cast<IWzVector2DPtr* (__thiscall*)(void*, IWzVector2DPtr*)>(kAddrUserGetVecCtrl)(
                 user, pResult) != nullptr;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    return ok && result;
}

// void** __cdecl CreateAnimLayer(void** ppRet, IWzProperty* pNode, int bFlip,
//                                IWzVector2D* pOrigin, int x, int y,
//                                IWzGr2DLayer* pOverlay, int nZ, int nAlpha, int n)
// 被调者会 Release pNode / pOrigin / pOverlay，调用前必须各自 AddRef（与 cashshopwnd.cpp 一致）。
void* SehCallCreateAnimLayer(void* pNode, void* pPosition, int x, int y, int z) {
    void* raw = nullptr;
    __try {
        reinterpret_cast<void** (__cdecl*)(void**, void*, int, void*, int, int, void*, int, int, int)>(
            kAddrCreateAnimLayer)(&raw, pNode, 0, pPosition, x, y, nullptr, z, 255, 0);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        raw = nullptr;
    }
    return raw;
}

IWzGr2DLayerPtr CreateEmoticonLayer(const IWzPropertyPtr& node, const IWzVector2DPtr& position,
                                    int x, int y, int z, GR2D_ANITYPE animation) {
    IWzGr2DLayerPtr result;
    if (!node || !position) {
        return result;
    }
    node->AddRef();
    position->AddRef();
    void* raw = SehCallCreateAnimLayer(node.GetInterfacePtr(), position.GetInterfacePtr(), x, y, z);
    // ZRef::operator=(T*) 不 AddRef，正好接住工厂返回的唯一一份引用
    result = reinterpret_cast<IWzGr2DLayer*>(raw);
    if (!result) {
        return result;
    }
    try {
        result->Animate(animation);
        result->visible = 1;
    }
    catch (...) {
        result = nullptr;
    }
    return result;
}

// ---------------------------------------------------------------------------
// 帧缓存：first 首帧常驻（静态显示），frames 仅悬停时持有（移开即释放）
// ---------------------------------------------------------------------------
struct EmoticonEntry {
    IWzCanvasPtr first;               // effect/0，常驻，静态显示用
    std::vector<IWzCanvasPtr> frames; // 悬停时才填充的整段帧序列
    std::vector<int> delays;          // 每帧时长（毫秒）
    int width = 0;                    // 首帧尺寸：居中绘制时不再逐帧查 COM 属性
    int height = 0;
    DWORD totalMs = 0;                // 帧序列总时长：加载时算好，播放时不再逐帧累加
    DWORD playStart = 0;              // 悬停起始时刻，0 表示未在播放
};

// 悬停进入时加载整段帧序列（含每帧 delay）；上限 kMaxFrames 防畸形节点
void LoadFullFrames(EmoticonEntry& entry, int category, int id) {
    entry.frames.clear();
    entry.delays.clear();
    entry.playStart = 0;

    for (int frame = 0; frame < kMaxFrames; ++frame) {
        wchar_t path[160] = {};
        BuildFramePath(path, _countof(path), category, id, frame);
        IWzCanvasPtr canvas;
        int delay = kDefaultFrameMs;
        try {
            // 帧节点同时是 canvas 与 property：一次 WZ 查询即可拿到画布和 delay
            Ztl_variant_t obj = get_rm()->GetObjectA(path);
            canvas = get_unknown(obj);
            IWzPropertyPtr prop = obj.GetUnknown();
            if (prop) {
                delay = get_int32(prop->item[L"delay"], delay);
            }
        }
        catch (...) {
        }
        if (!canvas) {
            break;
        }
        if (delay < kMinFrameMs) {
            delay = kMinFrameMs;
        }
        entry.frames.push_back(canvas);
        entry.delays.push_back(delay);
    }

    // 只有一帧（或取不到帧）时按静态处理，直接释放整段帧序列
    if (entry.frames.size() <= 1) {
        entry.frames.clear();
        entry.delays.clear();
        entry.totalMs = 0;
        return;
    }

    const size_t count = entry.frames.size() < entry.delays.size()
                             ? entry.frames.size() : entry.delays.size();
    DWORD total = 0;
    for (size_t i = 0; i < count; ++i) {
        total += static_cast<DWORD>(entry.delays[i]);
    }
    entry.totalMs = total ? total : static_cast<DWORD>(kDefaultFrameMs * count);
}

// 当前应显示的帧下标；未播放 / 帧序列为空时返回 -1（走静态首帧）
int FrameIndexAt(const EmoticonEntry& entry, DWORD now) {
    if (entry.playStart == 0 || entry.frames.empty() || entry.totalMs == 0) {
        return -1;
    }
    const size_t count = entry.frames.size() < entry.delays.size() ? entry.frames.size() : entry.delays.size();

    DWORD elapsed = (now - entry.playStart) % entry.totalMs;
    for (size_t i = 0; i < count; ++i) {
        const DWORD step = static_cast<DWORD>(entry.delays[i]);
        if (elapsed < step) {
            return static_cast<int>(i);
        }
        elapsed -= step;
    }
    return 0;
}

// ---------------------------------------------------------------------------
// 头顶气泡 + 表情动画
// ---------------------------------------------------------------------------
struct LiveEmoticon {
    IWzGr2DLayerPtr bubble;
    IWzGr2DLayerPtr sticker;
    DWORD expires = 0;
};

std::unordered_map<unsigned int, LiveEmoticon> g_liveEmoticons;

void HideLiveEmoticon(LiveEmoticon& live) {
    try {
        if (live.bubble) {
            live.bubble->visible = 0;
        }
        if (live.sticker) {
            live.sticker->visible = 0;
        }
    }
    catch (...) {
    }
    live.bubble = nullptr;
    live.sticker = nullptr;
}

void ClearOverheadEffects() {
    for (auto& item : g_liveEmoticons) {
        HideLiveEmoticon(item.second);
    }
    g_liveEmoticons.clear();
}

void SweepOverheadEffects() {
    if (g_liveEmoticons.empty()) {
        return;
    }
    const DWORD now = ::GetTickCount();
    for (auto it = g_liveEmoticons.begin(); it != g_liveEmoticons.end();) {
        if (static_cast<LONG>(now - it->second.expires) < 0) {
            ++it;
            continue;
        }
        HideLiveEmoticon(it->second);
        it = g_liveEmoticons.erase(it);
    }
}

void ShowOverheadEffect(unsigned int dwCharacterId, int nEmoticonId) {
    if (!EnsureOverheadReady()) {
        return;
    }
    const int category = CategoryForId(nEmoticonId);
    if (category < 0 || !IsKnownId(nEmoticonId)) {
        return;
    }

    void* user = GetUserById(dwCharacterId);
    if (!user) {
        return;
    }
    IWzVector2DPtr position;
    if (!GetUserVecCtrl(user, position)) {
        return;
    }

    try {
        IWzCanvasPtr bubble_canvas = LoadUiCanvas(L"UI/UIWindow.img/ChatExpression/DialogBox");
        if (!bubble_canvas) {
            if (!g_bOverheadWarned) {
                g_bOverheadWarned = true;
                LOG_WARN("[ChatEmoticon] overhead: DialogBox resource missing");
            }
            return;
        }
        IWzPropertyPtr bubble_node;
        PcCreateObject<IWzPropertyPtr>(L"Property", bubble_node, nullptr);
        if (!bubble_node) {
            return;
        }
        bubble_node->item[L"0"] = static_cast<IUnknown*>(bubble_canvas);

        wchar_t path[160] = {};
        _snwprintf_s(path, _countof(path), _TRUNCATE,
                     L"Effect/ChatEmoticon.img/Dynamic%d/%d/effect", category, nEmoticonId);
        IWzPropertyPtr sticker_node = get_rm()->GetObjectA(path).GetUnknown();
        if (!sticker_node || !sticker_node->item[L"0"].GetUnknown()) {
            return;
        }

        LiveEmoticon live;
        live.bubble = CreateEmoticonLayer(bubble_node, position, 0, -62, 2, GA_STOP);
        live.sticker = CreateEmoticonLayer(sticker_node, position, 5, -113, 3, GA_REPEAT);
        if (!live.bubble || !live.sticker) {
            HideLiveEmoticon(live);
            if (!g_bOverheadWarned) {
                g_bOverheadWarned = true;
                // 图层建不出来多半是本机地址/节点结构与预期不符，直接停用头顶表现，避免每帧刷日志
                g_bOverheadEnabled = false;
                LOG_WARN("[ChatEmoticon] overhead disabled: anim layer unavailable (id=%d)", nEmoticonId);
            }
            return;
        }
        live.expires = ::GetTickCount() + kEmoteDurationMs;

        auto it = g_liveEmoticons.find(dwCharacterId);
        if (it != g_liveEmoticons.end()) {
            HideLiveEmoticon(it->second);   // 同一角色换新表情，先回收旧图层
        }
        g_liveEmoticons[dwCharacterId] = live;
    }
    catch (...) {
        LOG_WARN("[ChatEmoticon] overhead effect failed: cid=%u id=%d", dwCharacterId, nEmoticonId);
    }
}

// ---------------------------------------------------------------------------
// 表情按钮（聊天框右侧 14x14 三态精灵）
// ---------------------------------------------------------------------------
class CUIChatEmoticon;

void TogglePicker();

class CUIChatEmoticonButton final : public CWnd {
public:
    ZALLOC_GLOBAL

    inline static CUIChatEmoticonButton* ms_pInstance = nullptr;
    inline static CRTTI ms_RTTI{&ms_RTTI_CWnd};

    CUIChatEmoticonButton(int left, int top) {
        ms_pInstance = this;
        m_nLeft = left;
        m_nTop = top;
        m_bHover = false;
        m_bPressed = false;
        m_sprites[0] = LoadUiCanvas(L"UI/UIWindow.img/ChatExpression/open/normal/0");
        m_sprites[1] = LoadUiCanvas(L"UI/UIWindow.img/ChatExpression/open/mouseOver/0");
        m_sprites[2] = LoadUiCanvas(L"UI/UIWindow.img/ChatExpression/open/pressed/0");
        // 第 7 参 bSetFocus = 0：绝不抢键盘焦点
        CWnd::CreateWnd(this, left, top, kButtonSize, kButtonSize, 31, 1, nullptr, 0);
    }

    void Draw(const RECT* pRect) override {
        CWnd::Draw(pRect);
        IWzCanvasPtr canvas = GetCanvas();
        if (!canvas) {
            return;
        }
        IWzCanvasPtr sprite = m_sprites[m_bPressed ? 2 : (m_bHover ? 1 : 0)];
        BlitAt(canvas.GetInterfacePtr(), sprite, 0, 0);
    }

    void OnMouseButton(unsigned int message, unsigned int, int rx, int ry) override;

    int OnMouseMove(int rx, int ry) override {
        const bool hover = rx >= 0 && ry >= 0 && rx < kButtonSize && ry < kButtonSize;
        if (hover != m_bHover) {
            m_bHover = hover;
            InvalidateRect(nullptr);
        }
        return 1;
    }

    void OnMouseEnter(int bEnter) override {
        CWnd::OnMouseEnter(bEnter);
        if (!bEnter && (m_bHover || m_bPressed)) {
            m_bHover = false;
            m_bPressed = false;
            InvalidateRect(nullptr);
        }
    }

    void OnDestroy() override {
        m_sprites[0] = nullptr;
        m_sprites[1] = nullptr;
        m_sprites[2] = nullptr;
        if (ms_pInstance == this) {
            ms_pInstance = nullptr;
        }
        CWnd::OnDestroy();
    }

    const CRTTI* GetRTTI() const override {
        return &ms_RTTI;
    }

    int IsKindOf(const CRTTI* pRTTI) const override {
        return ms_RTTI.IsKindOf(pRTTI);
    }

    int OnSetFocus(int) override {
        return 0;
    }

    int m_nLeft;
    int m_nTop;

private:
    bool m_bHover;
    bool m_bPressed;
    IWzCanvasPtr m_sprites[3];
};

// ---------------------------------------------------------------------------
// 表情选择面板
// ---------------------------------------------------------------------------
class CUIChatEmoticon final : public CWnd {
public:
    ZALLOC_GLOBAL

    inline static CUIChatEmoticon* ms_pInstance = nullptr;
    inline static CRTTI ms_RTTI{&ms_RTTI_CWnd};

    CUIChatEmoticon(int left, int top) {
        ms_pInstance = this;
        m_nCategory = 0;
        m_nScrollRow = 0;
        m_nHoverIndex = -1;
        m_bCloseHover = false;
        m_bClosePressed = false;

        m_pBackground = LoadUiCanvas(L"UI/UIWindow.img/ChatExpression/backgrnd");
        for (int tab = 0; tab < 4; ++tab) {
            wchar_t path[160] = {};
            _snwprintf_s(path, _countof(path), _TRUNCATE,
                         L"UI/UIWindow.img/ChatExpression/Tab/enabled/%d", tab);
            m_pTabEnabled[tab] = LoadUiCanvas(path);
            _snwprintf_s(path, _countof(path), _TRUNCATE,
                         L"UI/UIWindow.img/ChatExpression/Tab/disabled/%d", tab);
            m_pTabDisabled[tab] = LoadUiCanvas(path);
        }
        static const wchar_t* const kCloseStates[] = {L"normal", L"mouseOver", L"pressed"};
        for (int state = 0; state < 3; ++state) {
            wchar_t path[128] = {};
            _snwprintf_s(path, _countof(path), _TRUNCATE,
                         L"UI/Basic.img/BtClose2/%s/0", kCloseStates[state]);
            m_pClose[state] = LoadUiCanvas(path);
        }
        LoadScrollSprites();

        CWnd::CreateWnd(this, left, top, kWindowWidth, kWindowHeight, 30, 1, nullptr, 0);
        PlaySound(L"MenuUp");
    }

    void Draw(const RECT* pRect) override {
        CWnd::Draw(pRect);
        IWzCanvasPtr canvas = GetCanvas();
        if (!canvas) {
            return;
        }
        BlitAt(canvas.GetInterfacePtr(), m_pBackground, 0, 0);
        BlitAt(canvas.GetInterfacePtr(), m_pClose[m_bClosePressed ? 2 : (m_bCloseHover ? 1 : 0)],
               kCloseLeft, kCloseTop);
        for (int tab = 0; tab < 4; ++tab) {
            BlitAt(canvas.GetInterfacePtr(), tab == m_nCategory ? m_pTabEnabled[tab] : m_pTabDisabled[tab],
                   kTabLeft + tab * kTabWidth, kTabTop);
        }

        const IdView ids = CategoryIds(m_nCategory);
        const int first = m_nScrollRow * kColumns;
        const DWORD now = ::GetTickCount();

        for (int visible = 0; visible < kColumns * kVisibleRows; ++visible) {
            const int index = first + visible;
            if (index >= ids.size) {
                break;
            }
            const int column = visible % kColumns;
            const int row = visible / kColumns;
            const int x = kGridLeft + column * kCellWidth;
            const int y = kGridTop + row * kCellHeight;

            if (index == m_nHoverIndex) {
                DrawHoverFrame(canvas.GetInterfacePtr(), x, y);
            }

            const int id = ids.data[index];
            EmoticonEntry& entry = Entry(m_nCategory, id);

            // 只有当前悬停的这一格走动态分支，其余一律画静态首帧
            IWzCanvasPtr frame = entry.first;
            if (index == m_nHoverIndex) {
                const int frameIndex = FrameIndexAt(entry, now);
                if (frameIndex >= 0 && frameIndex < static_cast<int>(entry.frames.size())) {
                    frame = entry.frames[frameIndex];
                }
            }
            BlitCentered(canvas.GetInterfacePtr(), frame, x, y, kCellWidth, kCellHeight,
                         entry.width, entry.height);
        }

        DrawScrollBar(canvas.GetInterfacePtr());
    }

    void OnMouseButton(unsigned int message, unsigned int, int rx, int ry) override {
        if (message == WM_LBUTTONDOWN) {
            if (InClose(rx, ry)) {
                m_bClosePressed = true;
                InvalidateRect(nullptr);
                return;
            }
            if (ry >= kTabTop && ry < kTabTop + kTabHeight && rx >= kTabLeft) {
                const int tab = (rx - kTabLeft) / kTabWidth;
                if (tab >= 0 && tab < 4 && tab != m_nCategory) {
                    ClearHover();              // 切页签：先释放整段帧序列
                    m_nCategory = tab;
                    m_nScrollRow = 0;
                    PlaySound(L"BtMouseClick");
                    InvalidateRect(nullptr);
                }
                return;
            }
            if (InScroll(rx, ry)) {
                const int maxRow = MaxScrollRow();
                if (ry < kScrollTop + kScrollArrow) {
                    SetScrollRow(m_nScrollRow - 1);
                }
                else if (ry >= kScrollTop + kScrollLength - kScrollArrow) {
                    SetScrollRow(m_nScrollRow + 1);
                }
                else if (maxRow > 0) {
                    const int position = ry - (kScrollTop + kScrollArrow);
                    SetScrollRow(position * maxRow / (kScrollLength - 2 * kScrollArrow));
                }
                PlaySound(L"BtMouseClick");
                InvalidateRect(nullptr);
                return;
            }
            const int index = HitGrid(rx, ry);
            if (index >= 0) {
                const IdView ids = CategoryIds(m_nCategory);
                if (index < ids.size) {
                    // 资源缺失只影响预览显示，绝不能挡住发包
                    const int id = ids.data[index];
                    ClearHover();              // 关窗前释放帧序列
                    SendRequest(id);
                    PlaySound(L"BtMouseClick");
                    Destroy();
                }
                return;
            }
        }
        else if (message == WM_LBUTTONUP) {
            const bool close = m_bClosePressed && InClose(rx, ry);
            m_bClosePressed = false;
            if (close) {
                PlaySound(L"MenuDown");
                Destroy();
                return;
            }
            InvalidateRect(nullptr);
        }
        CWnd::OnMouseButton(message, 0, rx, ry);
    }

    int OnMouseMove(int rx, int ry) override {
        const bool close = InClose(rx, ry);
        const int hover = HitGrid(rx, ry);
        if (close != m_bCloseHover) {
            m_bCloseHover = close;
            InvalidateRect(nullptr);
        }
        if (hover != m_nHoverIndex) {
            SetHover(hover);   // 换格：释放旧格的整段帧序列，并为新格加载
            InvalidateRect(nullptr);
        }
        return 1;
    }

    int OnMouseWheel(int, int, int nWheel) override {
        if (nWheel < 0) {
            SetScrollRow(m_nScrollRow - 1);
        }
        else if (nWheel > 0) {
            SetScrollRow(m_nScrollRow + 1);
        }
        InvalidateRect(nullptr);
        return 1;
    }

    void OnMouseEnter(int bEnter) override {
        CWnd::OnMouseEnter(bEnter);
        if (!bEnter) {
            // 鼠标移出窗口：立即停止播放并释放帧序列，避免动画继续跑、帧数据不释放
            ClearHover();
            m_bCloseHover = false;
            m_bClosePressed = false;
        }
    }

    void OnKey(unsigned int nKey, unsigned int) override {
        if (nKey == VK_ESCAPE) {
            PlaySound(L"MenuDown");
            Destroy();
        }
    }

    void OnDestroy() override {
        // 关窗释放全部帧缓存（首帧 + 可能仍在播放的整段帧序列）
        m_nHoverIndex = -1;
        m_entries.clear();
        m_pBackground = nullptr;
        for (int i = 0; i < 4; ++i) {
            m_pTabEnabled[i] = nullptr;
            m_pTabDisabled[i] = nullptr;
        }
        for (int i = 0; i < 3; ++i) {
            m_pClose[i] = nullptr;
        }
        for (int i = 0; i < 4; ++i) {
            m_pScroll[i] = nullptr;
        }
        if (ms_pInstance == this) {
            ms_pInstance = nullptr;
        }
        CWnd::OnDestroy();
    }

    const CRTTI* GetRTTI() const override {
        return &ms_RTTI;
    }

    int IsKindOf(const CRTTI* pRTTI) const override {
        return ms_RTTI.IsKindOf(pRTTI);
    }

    int OnSetFocus(int) override {
        return 0;
    }

    // 每帧 tick：只有悬停播放时才让窗口失效（静态首帧不需要重绘）
    void Update() override {
        if (m_nHoverIndex >= 0) {
            InvalidateRect(nullptr);
        }
    }

private:
    static bool InClose(int x, int y) {
        return x >= kCloseLeft && x < kCloseLeft + kCloseSize &&
               y >= kCloseTop && y < kCloseTop + kCloseSize;
    }

    static bool InScroll(int x, int y) {
        return x >= kScrollLeft && x < kScrollLeft + kScrollArrow &&
               y >= kScrollTop && y < kScrollTop + kScrollLength;
    }

    int HitGrid(int x, int y) const {
        if (x < kGridLeft || x >= kGridLeft + kColumns * kCellWidth ||
            y < kGridTop || y >= kGridTop + kVisibleRows * kCellHeight) {
            return -1;
        }
        const int column = (x - kGridLeft) / kCellWidth;
        const int row = (y - kGridTop) / kCellHeight;
        const int index = (m_nScrollRow + row) * kColumns + column;
        return index < CategoryIds(m_nCategory).size ? index : -1;
    }

    int MaxScrollRow() const {
        const IdView ids = CategoryIds(m_nCategory);
        const int rows = (ids.size + kColumns - 1) / kColumns;
        return rows > kVisibleRows ? rows - kVisibleRows : 0;
    }

    void SetScrollRow(int row) {
        const int clamped = row < 0 ? 0 : (row > MaxScrollRow() ? MaxScrollRow() : row);
        if (clamped == m_nScrollRow) {
            return;
        }
        ClearHover();          // 翻页：释放当前悬停格的整段帧序列
        m_nScrollRow = clamped;
    }

    // 取（分类, 表情）的缓存项；首帧按需加载并常驻，缓存超上限时整体清空
    EmoticonEntry& Entry(int category, int id) {
        if (m_entries.size() >= kMaxCachedEntries) {
            m_nHoverIndex = -1;
            m_entries.clear();
        }
        const int key = category * 1000000 + id;
        auto found = m_entries.find(key);
        if (found != m_entries.end()) {
            return found->second;
        }
        EmoticonEntry entry;
        entry.first = LoadFrameCanvas(category, id, 0);
        if (entry.first) {
            try {
                entry.width = static_cast<int>(entry.first->width);
                entry.height = static_cast<int>(entry.first->height);
            }
            catch (...) {
            }
        }
        auto result = m_entries.emplace(key, std::move(entry));
        return result.first->second;
    }

    // 设置悬停格：先释放上一格的整段帧序列，再为新格加载
    void SetHover(int index) {
        if (m_nHoverIndex == index) {
            return;
        }
        ReleaseHoverFrames();
        m_nHoverIndex = index;
        if (index < 0) {
            return;
        }
        const IdView ids = CategoryIds(m_nCategory);
        if (index >= ids.size) {
            return;
        }
        const int id = ids.data[index];
        EmoticonEntry& entry = Entry(m_nCategory, id);
        LoadFullFrames(entry, m_nCategory, id);
        if (!entry.frames.empty()) {
            entry.playStart = ::GetTickCount();
        }
    }

    // 释放当前悬停格的整段帧序列（只保留首帧），回到静态显示
    void ReleaseHoverFrames() {
        if (m_nHoverIndex < 0) {
            return;
        }
        const IdView ids = CategoryIds(m_nCategory);
        if (m_nHoverIndex < ids.size) {
            const int key = m_nCategory * 1000000 + ids.data[m_nHoverIndex];
            auto found = m_entries.find(key);
            if (found != m_entries.end()) {
                found->second.frames.clear();
                found->second.delays.clear();
                found->second.playStart = 0;
            }
        }
        m_nHoverIndex = -1;
    }

    // 清空悬停：SetHover 负责释放整段帧序列，这里只补一次重绘把末帧刷回首帧
    void ClearHover() {
        SetHover(-1);
        InvalidateRect(nullptr);
    }

    static void DrawHoverFrame(IWzCanvas* canvas, int x, int y) {
        if (!canvas) {
            return;
        }
        const unsigned long color = 0xFFB6D9EF;
        try {
            canvas->DrawRectangle(x, y, kCellWidth, 1, color);
            canvas->DrawRectangle(x, y + kCellHeight - 1, kCellWidth, 1, color);
            canvas->DrawRectangle(x, y, 1, kCellHeight, color);
            canvas->DrawRectangle(x + kCellWidth - 1, y, 1, kCellHeight, color);
        }
        catch (...) {
        }
    }

    void LoadScrollSprites() {
        static const wchar_t* const kNames[] = {L"prev0", L"next0", L"base", L"thumb0"};
        for (int i = 0; i < 4; ++i) {
            wchar_t path[128] = {};
            _snwprintf_s(path, _countof(path), _TRUNCATE, L"UI/Basic.img/VScr/enabled/%s", kNames[i]);
            m_pScroll[i] = LoadUiCanvas(path);
        }
    }

    void DrawScrollBar(IWzCanvas* canvas) const {
        if (!canvas) {
            return;
        }
        const int maxRow = MaxScrollRow();
        const int travel = kScrollLength - 3 * kScrollArrow;
        const int thumbY = kScrollTop + kScrollArrow +
                           (maxRow ? travel * m_nScrollRow / maxRow : 0);

        if (m_pScroll[0] && m_pScroll[1] && m_pScroll[2] && m_pScroll[3]) {
            BlitAt(canvas, m_pScroll[0], kScrollLeft, kScrollTop);
            BlitAt(canvas, m_pScroll[1], kScrollLeft, kScrollTop + kScrollLength - kScrollArrow);
            for (int y = kScrollTop + kScrollArrow; y < kScrollTop + kScrollLength - kScrollArrow; y += kScrollArrow) {
                BlitAt(canvas, m_pScroll[2], kScrollLeft, y);
            }
            BlitAt(canvas, m_pScroll[3], kScrollLeft, thumbY);
            return;
        }
        // 资源缺失时用矩形兜底，滚动功能不受影响
        try {
            canvas->DrawRectangle(kScrollLeft, kScrollTop, kScrollArrow, kScrollLength, 0xFF303030);
            canvas->DrawRectangle(kScrollLeft, thumbY, kScrollArrow, kScrollArrow, 0xFF9AA6B2);
        }
        catch (...) {
        }
    }

    int m_nCategory;
    int m_nScrollRow;
    int m_nHoverIndex;
    bool m_bCloseHover;
    bool m_bClosePressed;
    IWzCanvasPtr m_pBackground;
    IWzCanvasPtr m_pTabEnabled[4];
    IWzCanvasPtr m_pTabDisabled[4];
    IWzCanvasPtr m_pClose[3];
    IWzCanvasPtr m_pScroll[4];
    std::unordered_map<int, EmoticonEntry> m_entries;
};

void CUIChatEmoticonButton::OnMouseButton(unsigned int message, unsigned int, int rx, int ry) {
    const bool inside = rx >= 0 && ry >= 0 && rx < kButtonSize && ry < kButtonSize;
    if (message == WM_LBUTTONDOWN) {
        if (inside) {
            m_bPressed = true;
            InvalidateRect(nullptr);
        }
        return;
    }
    if (message == WM_LBUTTONUP) {
        const bool clicked = m_bPressed && inside;
        m_bPressed = false;
        InvalidateRect(nullptr);
        if (clicked) {
            PlaySound(L"BtMouseClick");
            TogglePicker();
        }
        return;
    }
    CWnd::OnMouseButton(message, 0, rx, ry);
}

void DestroyUi() {
    if (CUIChatEmoticon::ms_pInstance) {
        CUIChatEmoticon::ms_pInstance->Destroy();
    }
    if (CUIChatEmoticonButton::ms_pInstance) {
        CUIChatEmoticonButton::ms_pInstance->Destroy();
    }
}

void TogglePicker() {
    if (CUIChatEmoticon::ms_pInstance) {
        PlaySound(L"MenuDown");
        CUIChatEmoticon::ms_pInstance->Destroy();
        return;
    }
    CUIChatEmoticonButton* pButton = CUIChatEmoticonButton::ms_pInstance;
    if (!pButton || !pButton->GetLayer()) {
        return;
    }
    int x = 0;
    int y = 0;
    try {
        x = static_cast<int>(pButton->GetLayer()->Getrx()) - 347;
        y = static_cast<int>(pButton->GetLayer()->Getry()) - 322;
    }
    catch (...) {
        x = pButton->m_nLeft - 347;
        y = pButton->m_nTop - 322;
    }
    if (x < 0) {
        x = 0;
    }
    if (y < 0) {
        y = 0;
    }
    const int limitX = get_screen_width() - kWindowWidth;
    const int limitY = get_screen_height() - kWindowHeight;
    if (x > limitX) {
        x = limitX;
    }
    if (y > limitY) {
        y = limitY;
    }
    new CUIChatEmoticon(x, y);
}

// 状态栏原点在 CWnd 坐标系里的位置。
// CWnd::CreateWnd 用的坐标系 = CWndMan 主原点(m_pOrgWindow)，而状态栏挂在
// ms_pOrgStatusBar(= UIOrigin_LB / UIOrigin_CB) 下，两者差值就是状态栏原点，
// 这样无论分辨率怎么切、状态栏是贴左(LB)还是居中(CB)，按钮都跟着聊天框走。
// 读不到就按 CWndMan::ResetOrgWindow 的公式回退（与原生行为一致）。
bool ReadStatusBarOrigin(int& originX, int& originY) {
    originX = 0;
    originY = 0;
    if (!CWndMan::IsInstantiated()) {
        return false;
    }
    CWndMan* pMan = CWndMan::GetInstance();
    if (!pMan) {
        return false;
    }
    // 本函数有智能指针对象，不能用 __try（MSVC C2712），用 C++ 异常捕获
    try {
        const CWnd::UIOrigin org = CONSTANTS_CENTER_STATUSBAR ? CWnd::Origin_CB : CWnd::Origin_LB;
        IWzVector2DPtr pStatusBarOrigin = pMan->GetOrgWindowEx(org);
        IWzVector2DPtr pWindowOrigin = pMan->m_pOrgWindow;
        if (!pStatusBarOrigin || !pWindowOrigin) {
            return false;
        }
        originX = static_cast<int>(pStatusBarOrigin->x) - static_cast<int>(pWindowOrigin->x);
        originY = static_cast<int>(pStatusBarOrigin->y) - static_cast<int>(pWindowOrigin->y);
        return true;
    }
    catch (...) {
        return false;
    }
}

bool ComputeButtonPosition(int& x, int& y) {
    int originX = 0;
    int originY = 0;
    if (!ReadStatusBarOrigin(originX, originY)) {
        originX = CONSTANTS_CENTER_STATUSBAR ? (get_screen_width() - kStatusBarNativeWidth) / 2 : 0;
        originY = get_screen_height() - kStatusBarNativeHeight;
    }
    x = originX + kButtonOffsetX;
    y = originY + kStatusBarNativeHeight + kButtonOffsetFromBottom;
    if (x < 0) {
        x = 0;
    }
    if (y < 0) {
        y = 0;
    }
    const int limitX = get_screen_width() - kButtonSize;
    const int limitY = get_screen_height() - kButtonSize;
    if (x > limitX) {
        x = limitX;
    }
    if (y > limitY) {
        y = limitY;
    }
    return true;
}

// 同上：读单例的 SEH 必须放在没有局部对象的函数里
void* GetStatusBarInstance() {
    void* status_bar = nullptr;
    __try {
        status_bar = *reinterpret_cast<void**>(kAddrStatusBarInstance);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        status_bar = nullptr;
    }
    return status_bar;
}

void Tick() {
    // 状态栏原点查询是 COM 调用，位置只在切分辨率/重建状态栏时变化，没必要每帧算
    const DWORD now = ::GetTickCount();
    if (now - g_lastTickMs < kTickIntervalMs) {
        return;
    }
    g_lastTickMs = now;

    SweepOverheadEffects();

    void* pStatusBar = GetStatusBarInstance();
    void* pLocalUser = CUserLocal::GetInstance();
    if (!pStatusBar || !pLocalUser) {
        ClearOverheadEffects();   // 不在地图里（标题界面 / 切角色）立即清理
        DestroyUi();
        g_pBoundStatusBar = nullptr;
        return;
    }

    int x = 0;
    int y = 0;
    if (!ComputeButtonPosition(x, y)) {
        return;
    }

    if (g_pBoundStatusBar != pStatusBar) {
        DestroyUi();              // 状态栏重建：按钮跟着重建
        g_pBoundStatusBar = pStatusBar;
    }

    if (!CUIChatEmoticonButton::ms_pInstance) {
        new CUIChatEmoticonButton(x, y);
        return;
    }

    // 分辨率变化时重建按钮：CWnd 命中矩形钉在首次创建的位置，MoveWnd 改不动
    IWzGr2DLayerPtr layer = CUIChatEmoticonButton::ms_pInstance->GetLayer();
    if (layer) {
        // 本函数存在需要析构的对象(layer)，不能用 __try（C2712），改用 C++ 异常捕获
        try {
            const int rx = static_cast<int>(layer->Getrx());
            const int ry = static_cast<int>(layer->Getry());
            if (rx != x || ry != y) {
                DestroyUi();
            }
        }
        catch (...) {
        }
    }
}

}  // namespace
}  // namespace ChatEmoticon

// ---------------------------------------------------------------------------
// 对外接口
// ---------------------------------------------------------------------------
void AttachChatEmoticonMod() {
    // 无需一次性初始化：地址体检与表情资源全部惰性处理（第一次用到时才解析）
}

void ChatEmoticon_HandleInbound(CInPacket* pPacket) {
    if (!pPacket) {
        return;
    }
    unsigned int dwCharacterId = 0;
    unsigned int uEmoticonId = 0;
    __try {
        const size_t nEntry = pPacket->GetOffset();
        pPacket->SetOffset(nEntry + 2);
        // 直接按 payload 起点读 8 字节：CInPacket::Decode 的 CanRead 判界会把第二个 int 判成越界
        const unsigned char* p = pPacket->CurrentPublic();
        memcpy(&dwCharacterId, p, 4);
        memcpy(&uEmoticonId, p + 4, 4);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    ChatEmoticon::ShowOverheadEffect(dwCharacterId, static_cast<int>(uEmoticonId));
}

void ChatEmoticon_Update() {
    ChatEmoticon::Tick();
}
