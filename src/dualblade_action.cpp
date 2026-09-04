// dualblade_action.cpp - 暗影双刀专属动作表(新动作码方案)
//
// 原理:
//   v83(Angel.exe) 动作表 s_aCharacterActionData 是编译期硬编码数组(162个动作),
//   不含双刀专属动作(tripleStab 等)。本文件用"影子动作表"方案扩展:
//   1. VirtualAlloc 分配一块内存作为影子表(162 旧元素 + 33 双刀新元素)
//   2. 把原数组 162 个元素拷贝进影子表, 填充 33 个双刀专属动作(动作码 162-194)
//   3. patch 所有引用原数组的立即数(特征码 20 C6 BE 00)重定向到影子表
//   4. patch get_action_code_from_name 的数组尾上限(0xBED550 -> 影子表尾)
//   5. patch CActionMan::Init 的循环上限(162 -> 195), 让新动作从形象img预载帧
//   6. hook get_action_code_from_name / get_action_name_from_code 识别双刀动作名
//
// 全部定位用特征码, 不写死 RVA(项目SOP)。GBK/ANSI 编码。

#include "hook.h"
#include "SkillDispatchFix.h"
#include "ztl/ztl.h"   // IWzPropertyPtr / Ztl_variant_t / Ztl_bstr_t (FillDualBladeFrameArray 用)
#include "wvs/util.h"  // get_rm() : IWzResMan* (直接从 WZ 加载身体 img)
#include "dualblade_common.h"  // DualBlade_GetShieldItemId() : 盾牌槽(10)副手 katara 的 itemid
#include <windows.h>
#include <wchar.h>
#include <cstring>
// [ShadowArray] 当前动作码, 由 PrepareActionLayer hook 更新, codecave 读取判断 162-194.
volatile int g_shadowCurAction = -1;

// [FillFrame] CActionMan 单例指针, 由 itemeff.cpp 的 GetCharacterImgEntry_hook 第一次调用时缓存.
// FillDualBladeFrameArray 需要 CActionMan* 来调 GetCharacterImgEntry(2000) 取双刀动作 img.
extern "C" void* g_pActionManSingleton;
// [2026-09-01 FIX] 显式声明影子层堆(定义在 SkillDispatchFix.cpp:192)。
// 此前本 TU 未声明, 719 处引用未正确解析到该全局 -> AttachShadowLayerUpdate 从未调用
// -> Update 入口 jge 未 NOP -> 双刀码 162-194 被 Update 整段跳过 -> 普攻帧不推进卡死。
extern unsigned char* g_pShadowLayers;

// [2026-08-28] FillDualBladeFrameArray 需要 g_pShadowTable / g_pGetActionCodeFromName /
//   g_dualActionNames, 把这几个全局放到匿名 namespace 外(变 external linkage), 让 itemeff.cpp
//   extern 调用. 其它变量(常量/bstr 数组/tpl hook 函数等)仍留匿名 namespace(file-static).
int g_dualActionBase = 162;          // 双刀动作码基址: 运行时扫描原生动作表取空闲原生槽(≤161), 使层画布缓冲 this+0x4F0+码*0x5DC 落在 this 原生区内, Draw 原生读出(无需影子缓冲/cave)
const int kNativeActionCount = 162;  // 原生动作表条目数(v83: 动作码 0-161)    // 新动作码起始
const int kDualActionCount = 33;    // 双刀专属动作数量
const int kNewActionCount = 195;    // 162 + 33

// [2026-08-30] 双刀影子层加载上下文标志：仅 ShadowPrepareActionLayer 调 pLoadCharacterAction
// 加载影子(162-194)动作期间为 true。帧节点源现已改为角色自身 img (FillDualBladeFrameArray 用传入的 body id),
// 不再写死 00002006/00012006; LoadItemAction_hook 按 nAction 162-194 直接判定, 普通攻击走 v83 原生。
// 定义在 dualblade_action.cpp（与 g_shadowCurAction 同 TU，避免多定义），itemeff.cpp / SkillDispatchFix.cpp extern。
volatile bool g_bShadowLoadContext = false;

// 双刀专属动作名(来自 gms-95 / gitImg-95 男基础形象 00002000.img)
static const char* g_dualActionNames[kDualActionCount] = {
    "tripleStab",          // 三连刺 4301001
    "fatalBlow",           // 致命一击 4311002
    "slashStorm1",         // 旋风斩1 4311003
    "slashStorm2",         // 旋风斩2
    "bloodyStorm",         // 血风暴 4331000
    "flashBang",           // 闪光弹 4321002
    "upperStab",           // 上挑刺 4331004
    "suddenRaid",          // 突袭 4341004
    "chainPull",           // 链刃拉
    "chainAttack",         // 链刃攻击 4341005
    "owlDead",             // 猫头鹰 4331003
    "monsterBombPrepare",  // 怪物炸弹准备
    "monsterBombThrow",    // 怪物炸弹投掷 4341003
    "finalCut",            // 最终切割 4341002
    "finalCutPrepare",     // 最终切割准备
    "flyingAssaulter",     // 飞行突袭 4331005
    "doubleJump",          // 二段跳
    "stabD1",              // 双刀突刺
    "swingD1",             // 双刀挥砍1
    "swingD2",             // 双刀挥砍2
    "tripleBlow",          // 三连击
    "quadBlow",            // 四连击
    "deathBlow",           // 死亡一击
    "finishBlow",          // 终结一击
    "finishAttack",        // 终结攻击
    "finishAttack_link",   // 终结攻击连
    "finishAttack_link2",  // 终结攻击连2
    "tornadoDash",         // 旋风冲刺
    "tornadoDashStop",     // 旋风冲刺停
    "tornadoRush",         // 旋风突进 4321001
    "cyclone",             // 龙卷风
    "cyclone_pre",         // 龙卷风准备
    "cyclone_after",       // 龙卷风收尾
};


// 游戏 Ztl_bstr_t::Data_t 布局(IDA 实证): { m_wstr(+0), m_str(+4), m_RefCount(+8) }
struct ZtlBstrData {
    wchar_t*     m_wstr;    // +0 COM BSTR(长度头在-4)
    char*        m_str;     // +4 字节串(游戏默认 NULL)
    volatile LONG m_ref;    // +8 引用计数
};

static ZtlBstrData* g_dualBstr[kDualActionCount] = { nullptr };
unsigned char* g_pShadowTable = nullptr;   // 影子动作表(VirtualAlloc) [2026-08-28] 全局化, 让 itemeff.cpp extern 访问
static DWORD g_dwShadowEnd = 0;            // 影子表尾(供上限比较)
static unsigned char* g_pShadowLayers = nullptr;  // 影子动作层堆(162-194 帧/状态, 不碰 CAvatar 对象)

typedef BSTR(__stdcall* SysAllocStringFn)(const OLECHAR*);
static SysAllocStringFn g_fnSysAllocString = nullptr;

// ---- 构造游戏布局的 bstr(双刀动作名) ----
static ZtlBstrData* MakeDualBstr(const char* name) {
    if (!g_fnSysAllocString) {
        return nullptr;
    }
    ZtlBstrData* d = (ZtlBstrData*)calloc(1, sizeof(ZtlBstrData));
    if (!d) {
        return nullptr;
    }
    int len = (int)strlen(name);
    if (len > 60) {
        len = 60;
    }
    wchar_t wbuf[64];
    for (int i = 0; i <= len; i++) {
        wbuf[i] = (wchar_t)(unsigned char)name[i];
    }
    d->m_wstr = g_fnSysAllocString(wbuf);
    d->m_str = nullptr;
    d->m_ref = 1;
    return d;
}

// ---- 从原生动作表消费点的 lea 指令读原数组基址(0xBEC620) ----
// get_action_code_from_name 函数头被 Detours 改写后, 原 `56 57 33 FF BE 20 C6 BE 00`
// 特征码不再存在于主模块(.text), 无法用它定位。但 6 个消费点(CAvatar::Update /
// PrepareActionLayer / load_item_action / LoadShadowPartnerAction / TryDoingMeleeAttack)
// 体内的 `lea eax,[reg*8 + 0xBEC620]` 在 PatchActionBaseRefsToShadow 之前仍指向原生表,
// 其 imm32 在指令偏移3, 直接读即可(不写死地址, 走特征码 + 读实际字节)。
static unsigned char* LocateOriginalActionTable() {
    const char* sigs[] = {
        "8D 04 C5 20 C6 BE 00",   // lea eax,[eax*8 + 0xBEC620] (多数消费点)
        "8D 3C C5 20 C6 BE 00",   // lea edi,[edi*8 + 0xBEC620] (TryDoingMeleeAttack)
        nullptr
    };
    for (int i = 0; sigs[i]; i++) {
        unsigned char* p = (unsigned char*)GetAddressByPatternQuiet(nullptr, sigs[i]);
        if (!p) continue;
        DWORD imm = *(DWORD*)(p + 3);  // `8D ?? C5 <imm32>` : imm32 在偏移3
        if (imm) return (unsigned char*)imm;
    }
    return nullptr;
}

// 缓存原动作表地址。Early hook get_action_code_from_name 会破坏其函数头特征码
// (Detours 改前 5 字节为跳转), 导致 LocateOriginalActionTable 之后定位失败。
// 因此必须在 hook 之前定位并缓存。
static unsigned char* g_pOrigActionTable = nullptr;

// ---- 初始化影子动作表 ----
// 返回 false 表示原动作表尚未被启动期动态初始化器填充(注入过早)或资源不足,
// 此时调用方必须跳过后续 patch/hook, 保持游戏原生动作逻辑。
// 扫描原生动作表 pOld(每条 24B) 找 want 个连续空闲槽(bsName 为空), 作为双刀基址。
// 双刀码落在 0-161 原生区间内 -> 层画布缓冲 this+0x4F0+码*0x5DC 有效 -> Draw 原生读出。
static int FindFreeDualBase(unsigned char* pOld, int want) {
    if (!pOld) return -1;
    for (int base = 0; base + want - 1 <= kNativeActionCount - 1; base++) {
        bool ok = true;
        for (int i = 0; i < want; i++) {
            DWORD bsName = *(DWORD*)(pOld + (base + i) * 24 + 0);
            if (bsName) {
                ZtlBstrData* b = (ZtlBstrData*)bsName;
                if (b->m_wstr && b->m_wstr[0] != 0) { ok = false; break; }
            }
        }
        if (ok) return base;
    }
    return -1;
}

static bool InitShadowActionTable() {
    // 优先用 Early 缓存的地址(hook 后 LocateOriginalActionTable 会因函数头被
    // Detours 改写而失败); 未缓存时兜底重定位。
    unsigned char* pOld = g_pOrigActionTable ? g_pOrigActionTable : LocateOriginalActionTable();
    if (!pOld || !g_pShadowTable) {
        LOG_WARN("[DualBladeAction] InitShadowTable: pOld=%p shadow=%p", pOld, g_pShadowTable);
        return false;
    }
    // 防御: 原数组首元素必须非零(bsName 已由游戏填充), 否则拷贝零元素会让旧动作码失效
    if (*(DWORD*)pOld == 0) {
        LOG_WARN("[DualBladeAction] InitShadowTable: orig bsName[0]=0 @%p, elem5+0x0C=%d",
            pOld, *(DWORD*)(pOld + 5 * 24 + 12));
        return false;
    }
    // 拷贝全部原生 162 元素(每元素 24 字节) — 双刀数据后续覆写空闲槽 g_dualActionBase..+32
    memcpy(g_pShadowTable, pOld, kNativeActionCount * 24);
    // ★速度字段模板: 原生动作码 5(type1 标准攻击动作) 的元素。
    // TryDoingMeleeAttack 0x9517E1 `idiv [edi+0Ch]` 用元素 +0xC 做除数,
    // +0x10 做 imul 乘数。新元素若为 0 -> 双刀专属动作施放即除零崩。
    // 复制 5 的 +8/+0xC/+0x10, 保证除数非 0、乘数合理。
    const unsigned char* tpl = pOld + 5 * 24;
    // 填充 33 个双刀新元素
    for (int i = 0; i < kDualActionCount; i++) {
        unsigned char* elem = g_pShadowTable + (g_dualActionBase + i) * 24;
        *(DWORD*)(elem + 0) = (DWORD)g_dualBstr[i];   // bsName
        *(DWORD*)(elem + 4) = 1;                       // 有效标志(模仿攻击动作)
        // [2026-08-28] +8 填非 0 -> load_item_action 路径 A 生效.
        // v83 复合动作 (引用 swingOF/stabOF 等基础动作的技能动作) 的 +8 != 0,
        // load_item_action 0x412968 `if (*(v166+8) != 0)` 走路径 A 处理"复合动作引用结构":
        //   遍历帧数组 -> get_action_name_from_code(action 码) -> GetItem(img, 基础动作名)
        //   -> 取对应 frame 的 canvas. +8 == 0 走路径 B 直接遍历子节点取 canvas
        //   (引用节点无 canvas -> 空帧 -> 卡死).
        // 165 (slashStorm2) 是引用结构 (action=swingOF/frame=3/delay=-120), 必须走路径 A.
        *(DWORD*)(elem + 8)  = 1;                       // 强制走路径 A (复合动作)
        *(DWORD*)(elem + 12) = *(DWORD*)(tpl + 12);   // idiv 除数(Init 预载后会更新为总delay, 非0)
        *(DWORD*)(elem + 16) = *(DWORD*)(tpl + 16);   // imul 乘数
        // +0x14: 帧数组 ZArray.pData 指针 (CActionMan::Init 预载时填帧元数据).
        // Init 用 sub_4167C2 构造 ZArray: Alloc(count*32+4), pData = raw+4,
        // *(pData-4) = count (size header). 我们为 162-194 分配 1KB 缓冲,
        // 初始清零 -> size header = 0 -> 路径 A `*(pData-1) >= v49` 立即 break (v49=0>=0).
        // 修复: pData 实际指向 buffer+4, size header 写在 buffer. FillDualBladeFrameArray
        // 懒加载时填 size header + 引用帧 (action 码/frame/delay).
        *(DWORD*)(elem + 20) = (DWORD)(g_pShadowTable + 0x3000 + i * 0x400 + 4);
    }
    return true;
}

// ---- 懒填充 162-194 元素的帧数组 (从 00002000.img 读 slashStorm1 等引用帧) ----
// v83 复合动作格式 (165 等): 动作节点 slashStorm1 子节点 0/1/2... 是引用帧
//   { action="swingOF", frame=3, delay=-120 }
// load_item_action 路径 A 需要帧数组 (elem+0x14) 含 { action 码, frame, delay, ... }.
// Init 已在游戏启动早期跑过, 不会重跑; 我们在 LoadItemAction 第一次命中 162-194 时
// 手动复刻 Init 的填充逻辑: 从 img 读引用帧 -> 转 action 码 -> 写帧数组项.
static bool FillDualBladeFrameArray(int code, int nCharImg) {
    if (code < g_dualActionBase || code >= g_dualActionBase + kDualActionCount) return false;
    if (!g_pShadowTable) return false;

    unsigned char* elem = g_pShadowTable + code * 24;
    int* pData = (int*)(*(DWORD*)(elem + 20));   // pData = elem+0x14 (已含 +4 偏移)
    if (!pData) return false;
    // 已填过? size header = *(pData-1) > 0 视为已填
    if (*(int*)((char*)pData - 4) > 0) return true;

    // 1. 取动作节点.
    //    [2026-09-01 一锤定音] 00002001.img 顶层节点枚举证实: 该体型只有 swingO*/swingT*/
    //    swingP*/stabO*/stabT*, 完全没有双刀 D 系列 (swingD1/swingD2/stabD1).
    //    双刀动画是 v95 才加进 Character.wz 的, v83 的具体体型 img 天然缺失 -> 原生
    //    load_item_action(147,2001) 返回 -1 是数据缺口, 不是 hook 逻辑错.
    //    但动作表里 146/147/148 = stabD1/swingD1/swingD2 是 Init 从**基础体型 00002000.img**
    //    建出来的 -> 00002000.img 应当含 D 系列. 故当前体型缺失时回退读 00002000.img.
    const char* name = g_dualActionNames[code - g_dualActionBase];

    IWzProperty* pActionNode = nullptr;
    IWzProperty* pSrcImg = nullptr;      // 命中动作节点的 img (用于引用帧越界检查)
    Ztl_variant_t vActionNode;   // 必须具名: 临时 variant 在表达式末尾析构会释放引用 -> 悬空
    int srcImg = 0;
    Ztl_variant_t vImg;          // hoisted out of loop: keep img object alive for whole fn (else pActionNode dangles)
    IWzProperty* pTry = nullptr;

    for (int attempt = 0; attempt < 2 && !pActionNode; ++attempt) {
        int useImg = (attempt == 0) ? nCharImg : 2000;
        if (attempt == 1 && useImg == nCharImg) break;   // 本来就是基础体型, 无需重试
        wchar_t imgPath[64];
        swprintf(imgPath, _countof(imgPath), L"Character/%08d.img", useImg);
        pTry = nullptr;
        try {
            vImg = get_rm()->GetObjectA(imgPath);
            pTry = (IWzProperty*)vImg.GetUnknown(false, false);
        } catch (...) { pTry = nullptr; }
        if (!pTry) {
            
            continue;
        }
        IWzProperty* pNode = nullptr;
        try {
            vActionNode = pTry->Getitem(Ztl_bstr_t(name));
            pNode = (IWzProperty*)vActionNode.GetUnknown(false, false);
        } catch (...) { pNode = nullptr; }
        
        if (pNode) { pActionNode = pNode; pSrcImg = pTry; srcImg = useImg; }
    }
    if (!pActionNode) {
        LOG_WARN("[DualBladeAction] FillFrame: 动作节点 '%s' 在 Character/%08d.img 与 00002000.img 均未找到 -> 无帧数据",
                 name ? name : "?", nCharImg);
        return false;
    }

    


    // 3. Getcount (wrapped: WZ node access may throw C++ exception that SEH misses)
    unsigned int count = 0;
    try { count = pActionNode->Getcount(); }
    catch (...) {  return false; }
    if (count == 0 || count > 64) {
        LOG_WARN("[DualBladeAction] FillFrame: code=%d(%s) img=%d 子节点数 count=%u 非法 -> 无帧数据",
                 code, name ? name : "?", srcImg, count);
        return false;
    }
    LOG_INFO("[DualBladeAction] FillFrame begin code=%d(%s) -> img=%d count=%u",
             code, name ? name : "?", srcImg, count);

    

    // 4. 构造 ZArray: 用游戏原版 sub_4167C2 (和 Init 0x406c4d 完全一致):
    //    ZAllocEx<Anon>::Alloc(count*32+4), pData = raw+4, *(pData-4) = count.
    //    不自己调 ZAllocEx (thiscall 需传单例 this), 复用 sub_4167C2 最稳.
    typedef void* (__thiscall* FnZArr)(void*, int, int);
    FnZArr fnZArr = (FnZArr)0x004167C2;
    fnZArr(elem + 0x14, (int)count, 0);
    int* pNewData = *(int**)(elem + 0x14);
    if (!pNewData) return false;
    
    memset(pNewData, 0, count * 32);

    // 5. 遍历子节点, 读 action/frame/delay
    for (unsigned int i = 0; i < count; i++) {
        char idxBuf[16];
        _itoa_s(i, idxBuf, sizeof(idxBuf), 10);
        Ztl_variant_t vRef = pActionNode->Getitem(Ztl_bstr_t(idxBuf));
        IWzProperty* pRef = (IWzProperty*)vRef.GetUnknown(false, true);
        if (!pRef) continue;

        // action -> 动作码: 自己遍历影子表前 162 项 (原动作表拷贝) 比较 bsName.
        // 不调游戏 get_action_code_from_name (期望游戏格式 Ztl_bstr_t, 且 hook 已挂).
        Ztl_variant_t vAct = pRef->Getitem(Ztl_bstr_t("action"));
        Ztl_bstr_t bstrAct;
        const wchar_t* wAction = nullptr;
        if (vAct.vt == VT_BSTR) {
            bstrAct = (Ztl_bstr_t)vAct;
            wAction = (const wchar_t*)bstrAct;
        }
        int actCode = -1;
        if (wAction && g_pShadowTable) {
            for (int c = 0; c < kNativeActionCount; c++) {
                ZtlBstrData* b = *(ZtlBstrData**)(g_pShadowTable + c * 24);
                if (b && b->m_wstr && wcscmp(b->m_wstr, wAction) == 0) {
                    actCode = c;
                    break;
                }
            }
        }

        // frame
        Ztl_variant_t vFrame = pRef->Getitem(Ztl_bstr_t("frame"));
        int frame = get_int32(vFrame, 0);

        // [2026-09-01] 引用帧越界检查。frame 是"被引用动作"里的帧索引，超出该动作
        // 实际帧数时末帧渲染不出内容 -> 挥刀砍到一半就断（"不完全"）。
        // 实测 147(swingD1) 末帧引用 swingOF frame=3，而 148 引用 frame=0，
        // 需确认 swingOF 实际帧数；越界则夹到最后一帧并打 WARN。
        if (pSrcImg && wAction) {
            try {
                Ztl_variant_t vDst = pSrcImg->Getitem(Ztl_bstr_t(wAction));
                IWzProperty* pDst = (IWzProperty*)vDst.GetUnknown(false, true);
                if (pDst) {
                    unsigned int dstCount = pDst->Getcount();
                    if (dstCount > 0 && (unsigned int)frame >= dstCount) {
                        
                        frame = (int)dstCount - 1;
                    } else {
                        
                    }
                }
            } catch (...) {}
        }

        // delay
        Ztl_variant_t vDelay = pRef->Getitem(Ztl_bstr_t("delay"));
        int delay = get_int32(vDelay, 0);

        // [2026-08-28] 写影子 delay 表（Update 0x452CCF 按帧索引读）-> 动画节奏对齐 WZ 帧 delay
        // 注: 该 delay 表及读取端已随 SkillFix 框架迁移出本 TU（ShadowSetFrameDelay 无定义），此处留空。

        // [2026-09-01] 读 WZ 真实脸锚点。日志实测: 原生动作表项的 [5]/[6] 恒为 0
        // (REF fields=...,0,0,0,0), 直接拷过去脸虽"出现"(field3=1 是可见性标志)但锚点=0
        // -> 脸被画到身体原点而非头上 -> "眼睛飞"。真实锚点在 WZ 里: 被引用动作(wAction)
        // 的第 frame 帧的 face 节点(x,y)。从 pSrcImg(如 00002000.img)读出填进 [5]/[6]。
        int faceX = 0, faceY = 0;
        bool bFaceFound = false;   // [2026-09-02] face 节点是否真的读到
        if (wAction && pSrcImg) {
            try {
                Ztl_variant_t vDst2 = pSrcImg->Getitem(Ztl_bstr_t(wAction));
                IWzProperty* pDst2 = (IWzProperty*)vDst2.GetUnknown(false, true);
                IWzProperty* pFrm = nullptr;
                if (pDst2) {
                    char fbuf[16];
                    _itoa_s((int)frame, fbuf, sizeof(fbuf), 10);
                    Ztl_variant_t vFrm = pDst2->Getitem(Ztl_bstr_t(fbuf));
                    pFrm = (IWzProperty*)vFrm.GetUnknown(false, true);
                }
                IWzProperty* pFace = nullptr;
                if (pFrm) {
                    Ztl_variant_t vFace = pFrm->Getitem(Ztl_bstr_t("face"));
                    pFace = (IWzProperty*)vFace.GetUnknown(false, true);
                }
                if (pFace) {
                    faceX = get_int32(pFace->Getitem(Ztl_bstr_t("x")), 0);
                    faceY = get_int32(pFace->Getitem(Ztl_bstr_t("y")), 0);
                    bFaceFound = true;
                }
            } catch (...) {
            }
        }



        pNewData[i*8 + 0] = actCode;
        pNewData[i*8 + 1] = frame;
        pNewData[i*8 + 2] = delay;

        // [2026-09-01] 复制引用帧的位姿/脸锚点字段: 身体原点(frameEntry[3])、头原点(4)、
        // 脸锚点(frameEntry[5]/[6])。v83 引擎里脸锚点不由 LoadCharacterAction 随引用帧
        // 自动解析, 必须由动作表项自带——之前只填 0/1/2 导致影子动作帧的 3..6 全 0 ->
        // 脸锚点=0 -> 攻击时脸被画到原点外"只剩一个头"。引用帧来自原生动作(actCode,
        // 如 swingO2=6/swingOF=8), 其帧数据由 CActionMan::Init 预载、含完整位姿, 按帧
        // 索引 frame 直接拷过来。
        if (actCode >= 0 && g_pShadowTable) {
            int* pRefData = *(int**)(g_pShadowTable + (size_t)actCode * 24 + 20);
            if (pRefData) {
                int* pRefFrame = pRefData + (size_t)frame * 8;
                // [diag 2026-09-01] 打印引用帧原生 8 字段: 确认 [5]/[6] 是否为小像素偏移
                // (真脸锚点)。若为大值(0x0xxxxxxx 量级)说明 [5]/[6] 不是锚点/字段布局假设
                // 错了 -> 拷过去会让脸"飞"。这是判定"脸锚点该拷什么"的决定性依据。
                
                for (int k = 3; k <= 6; ++k)
                    pNewData[i*8 + k] = pRefFrame[k];
            }
        }
        // [2026-09-02] 只在 WZ 真读到 face 节点时才覆盖 [5]/[6]。
        // 读不到却无脑写 0, 会把上面从原生引用帧拷来的锚点一起清掉 -> 脸回身体原点 -> "眼睛乱飞"。
        if (bFaceFound) {
            pNewData[i*8 + 5] = faceX;
            pNewData[i*8 + 6] = faceY;
        }
        // [2026-09-02] 逐帧诊断: 确认 actCode / 引用帧 / face 锚点是否真的取到。
        //   actCode<0: action 名不在 v83 原动作表 -> 身体动作取不到("动作不对/只有武器在动");
        //   face NOT_FOUND: 引用帧无 face 节点 -> 锚点只能靠拷贝(若原生也是 0 则脸会飞)。
        {
            char actNameA[64] = { 0 };
            if (wAction) {
                int nn = (int)wcslen(wAction);
                if (nn > 63) nn = 63;
                for (int q = 0; q < nn; ++q) actNameA[q] = (char)wAction[q];
                actNameA[nn] = 0;
            }
            LOG_INFO("[DualBladeAction] frame fill code=%d(%s) img=%d i=%u act=%d(%s) frame=%d delay=%d face=(%d,%d)%s [3..6]=%d,%d,%d,%d",
                     code, name ? name : "?", srcImg, i, actCode,
                     actNameA[0] ? actNameA : "?", frame, delay,
                     faceX, faceY, bFaceFound ? "" : " NOT_FOUND",
                     pNewData[i*8 + 3], pNewData[i*8 + 4],
                     pNewData[i*8 + 5], pNewData[i*8 + 6]);
        }


        // [2026-08-30] 打印 action 名->动作码映射结果。actCode<0 表示该 action 名
        // 不在 v83 原动作表(影子表前 162 项)里, 帧渲染取不到身体动作
        // (表现为"动作不对/只有武器在动")。双刀 WZ 帧的 action 多为 swingO2/
        // swingOF 等单手剑原名, v83 理应查得到 -> 这里用来确认。
        // FillFrame 对同一动作码只执行一次(已填过即返回), 日志量可控。
        
    }

    // 6. 写 elem+0x14 = pNewData (原 pData 缓冲保留作 fallback, 不 free)
    *(DWORD*)(elem + 20) = (DWORD)pNewData;
    return true;
}

// ---- SEH 保护: FillDualBladeFrameArray 内含 COM variant 操作 (Getitem/Getcount/GetUnknown),
//      可能因 img 节点缺失/异常抛 C++ 异常或访问冲突. 包一层 SEH 吞掉, 不让 LoadItemAction 崩游戏.
extern "C" const char* DualActionNameByCode(int code) {
    if (code < g_dualActionBase || code >= g_dualActionBase + kDualActionCount) return nullptr;
    return g_dualActionNames[code - g_dualActionBase];
}

extern "C" bool SafeFillDualBladeFrameArray(int code, int nCharImg) {
    try {
        return FillDualBladeFrameArray(code, nCharImg);
    } catch (...) {
        
        return false;
    }
}

// ---- [2026-08-28] 技能 -> 双刀动作码 兜底映射 (GRMA 用) ----
// 数据来源: 服务端 Skill.wz(430-434.img.xml) 的 action/0, 客户端 img 与之一致.
// 仅覆盖攻击类技能(施放走 melee 路径). 4311003 实测客户端 img 为 slashStorm2(165).
static const struct { int skillId; const char* action; } kDualSkillActions[] = {
    { 4301001, "tripleStab"       },
    { 4311002, "fatalBlow"        },
    { 4311003, "slashStorm2"      },
    { 4321001, "tornadoRush"      },
    { 4321002, "flashBang"        },
    { 4331000, "bloodyStorm"      },
    { 4331004, "upperStab"        },
    { 4331005, "flyingAssaulter"  },
    { 4341002, "finalCut"         },
    { 4341003, "monsterBombThrow" },
    { 4341004, "suddenRaid"       },
    { 4341005, "chainAttack"      },
};
extern "C" int GetDualSkillActionCode(int skillId) {
    const char* name = nullptr;
    for (int i = 0; i < (int)(sizeof(kDualSkillActions) / sizeof(kDualSkillActions[0])); i++) {
        if (kDualSkillActions[i].skillId == skillId) {
            name = kDualSkillActions[i].action;
            break;
        }
    }
    if (!name) return -1;
    for (int i = 0; i < kDualActionCount; i++) {
        if (g_dualActionNames[i] && strcmp(g_dualActionNames[i], name) == 0) {
            return g_dualActionBase + i;
        }
    }
    return -1;
}

// ---- [2026-08-30] 链路A: 查询 v83 原生动作表是否认识双刀基础动作 ----
// stabD1/swingD1/swingD2 若在 v83 编译期动作表(0-161)中, 说明其帧数据由
// CActionMan::Init 从 00002000.img 预载、命中矩形/速度走原生路径, 普攻可直接
// 返回原生动作码(零影子表依赖). 全部找到返回 1; 任一缺失返回 0(调用方回退
// 影子码 179/180/181). 结果按动作码缓存(只扫一次), 热路径不遍历表.
extern "C" int DualBlade_GetNativeSwingCodes(int* pStab, int* pSwing1, int* pSwing2) {
    static int s_stab = 0, s_sw1 = 0, s_sw2 = 0;
    static bool s_done = false;
    if (!s_done) {
        s_done = true;
        if (g_pShadowTable) {
            for (int c = 0; c < kNativeActionCount; c++) {
                ZtlBstrData* b = *(ZtlBstrData**)(g_pShadowTable + c * 24);
                if (!b || !b->m_wstr) continue;
                if (!s_stab && wcscmp(b->m_wstr, L"stabD1") == 0)  s_stab = c;
                if (!s_sw1 && wcscmp(b->m_wstr, L"swingD1") == 0)  s_sw1 = c;
                if (!s_sw2 && wcscmp(b->m_wstr, L"swingD2") == 0)  s_sw2 = c;
            }
        }
        LOG_INFO("[DualBladeAction] native swingD codes: stabD1=%d swingD1=%d swingD2=%d (0=not in v83 table)",
            s_stab, s_sw1, s_sw2);
    }
    if (pStab)   *pStab   = s_stab;
    if (pSwing1) *pSwing1 = s_sw1;
    if (pSwing2) *pSwing2 = s_sw2;
    return (s_stab != 0 && s_sw1 != 0 && s_sw2 != 0) ? 1 : 0;
}

// ---- [2026-09-03] Off-hand katara attack-action binding ----
// Native load_character_action iterates body-part layers 0..51; layer 10 = sub-weapon (shield
// slot), layer 11 = main weapon. Each layer calls load_item_action(a1=actionCode, a3=itemId)
// which loads frames from the weapon img by ACTION NAME. Dual-blade attack: main hand uses
// swingD1/D2/stabD1, but the katara img (Character/Weapon/01342000.img) has only
// swingO1/O2/O3/stabO1/O2 nodes (no swingD1) -> load_item_action looks up kataraImg["swingD1"]
// -> not found -> off-hand attack frames empty -> katara static/invisible during attack.
// Fix: when itemId is a katara (id/10000==134), remap a1 from swingDx/stabDx to the katara's
// own swingO/stabO node code, so layer 10 draws the off-hand swing frames in sync with main hand.
// Codes are resolved by scanning the native action table (0xBEC620, 24-byte entries, bsName@+0)
// by name -> no dependency on the disabled "name->code" hook or the shadow table.
// Native action table (0xBEC620): entry 24 bytes, bsName (Ztl_bstr_t*) at +0. Used ONLY to resolve
// the KATARA node codes (swingO1..stabO2), which ARE present. The body's attack action NAMES
// (swing1/swingD1..) are NOT in this table, so we never look them up here.
static int DB_FindActionCodeByName(const wchar_t* name) {
    for (int c = 0; c < 162; c++) {
        ZtlBstrData** pp = (ZtlBstrData**)(0x00BEC620 + (size_t)c * 24);
        ZtlBstrData* b = *pp;
        if (b && b->m_wstr && wcscmp(b->m_wstr, name) == 0) return c;
    }
    return -1;
}

// get_action_name_from_code @ 0x4A8CE6: fills a Ztl_bstr_t with the action name for a code, returns it.
// (Same call convention as itemeff.cpp:108-110, which uses sActionName.GetBSTR() to read the result.)
typedef Ztl_bstr_t* (__cdecl* GetActionNameFn)(Ztl_bstr_t*, int);
static const GetActionNameFn g_pGetActionNameFromCodeRaw = (GetActionNameFn)(0x004A8CE6);

// katara swing node codes (resolved lazily from the native action table)
static int s_kataraCode[5] = { -1, -1, -1, -1, -1 };   // swingO1, swingO2, swingO3, stabO1, stabO2
static bool s_bKataraCodesResolved = false;
static void DB_ResolveKataraCodes() {
    if (s_bKataraCodesResolved) return;
    s_bKataraCodesResolved = true;
    s_kataraCode[0] = DB_FindActionCodeByName(L"swingO1");
    s_kataraCode[1] = DB_FindActionCodeByName(L"swingO2");
    s_kataraCode[2] = DB_FindActionCodeByName(L"swingO3");
    s_kataraCode[3] = DB_FindActionCodeByName(L"stabO1");
    s_kataraCode[4] = DB_FindActionCodeByName(L"stabO2");
    LOG_INFO("[DualBladeOffhand] katara node codes: O1=%d O2=%d O3=%d stabO1=%d stabO2=%d",
        s_kataraCode[0], s_kataraCode[1], s_kataraCode[2], s_kataraCode[3], s_kataraCode[4]);
}

// map a body attack action NAME to the katara swing node code (or -1 if not an attack action).
// Handles both v83 native naming (swing1/swing2/swing3/stab1/stab2) and dual-blade custom
// naming (swingD1..swingD3/stabD1/stabD2).
static int DB_KataraCodeForBodyName(const wchar_t* name) {
    if (!name) return -1;
    DB_ResolveKataraCodes();
    if (wcsstr(name, L"swingD1") || wcsstr(name, L"swing1")) return s_kataraCode[0];
    if (wcsstr(name, L"swingD2") || wcsstr(name, L"swing2")) return s_kataraCode[1];
    if (wcsstr(name, L"swingD3") || wcsstr(name, L"swing3")) return s_kataraCode[2];
    if (wcsstr(name, L"stabD1")  || wcsstr(name, L"stab1"))  return s_kataraCode[3];
    if (wcsstr(name, L"stabD2")  || wcsstr(name, L"stab2"))  return s_kataraCode[4];
    if (wcsstr(name, L"swing")) return s_kataraCode[0];   // generic swing fallback
    if (wcsstr(name, L"stab"))  return s_kataraCode[3];   // generic stab fallback
    if (wcsstr(name, L"attack")) return s_kataraCode[0];  // generic attack fallback
    return -1;
}

// OFF 2026-09-03: mapping the body's attack action code onto the katara's swingO node set DOES make
// the off-hand draw, but the off-hand's screen position comes from the BODY action's per-frame
// sub-weapon anchor, while swingO frames were authored for a different origin convention -> the
// katara renders at a wrong offset on every frame -> off-hand flies around. Action-code remapping is
// the wrong layer to fix this. Keep OFF; the correct fix is data-side (give the katara img
// Character/Weapon/01342000.img its own swingD1/swingD2/swingD3/stabD1/stabD2 nodes aliasing the
// existing swingO1.. nodes), so load_item_action finds the native node and anchoring stays consistent.
static bool s_bKataraRemapEnabled = false;

// Resolve the body action's NAME at runtime and map it to a katara swing node code.
int DB_KataraRemapAction(int nCharAction) {
    if (!s_bKataraRemapEnabled) return -1;
    DB_ResolveKataraCodes();
    Ztl_bstr_t sName;
    g_pGetActionNameFromCodeRaw(&sName, nCharAction);
    return DB_KataraCodeForBodyName(sName.GetBSTR());
}

// ---- [OffhandAction] native dual-blade attack action remap (no shadow table) ----------------
// v83 natively knows the dual-blade attack action codes 146/147/148 = stabD1/swingD1/swingD2
// (they are real entries in the 0xBEC620 action table). When the body plays one of them,
// load_item_action is queried with "swingD1"/"stabD1" for EVERY equipped item -- so both the
// dagger img and the katara img must carry swingD1/D2/stabD1 nodes (v95 port) and the body img
// must have the matching swingD animations. When that data is present, the katara layer renders
// natively with consistent anchoring -- exactly the data-side fix recorded above.
//
// Hook point: the call to get_random_melee_attack_action @0x766031 (call site 0x950F11 in
// CUserLocal::TryDoingMeleeAttack, cdecl 5 args, caller cleans with add esp,0x14 @0x950F16).
// For the local dual blade on a NORMAL attack (arg3 skill == 0) we replace the picked action
// (5/6/7/16/17 swingO/stabO) with 147/148/146 so the whole native chain (body anim + weapon
// frames + katara layer) switches to the swingD family together.
typedef int (__cdecl* FnGetRandomMeleeAttackAction)(int, int, int, int, int);
static FnGetRandomMeleeAttackAction g_pGetRandomMeleeAttackAction = (FnGetRandomMeleeAttackAction)0x00766031;
static const DWORD kDBRandomActionBack = 0x00950F16;
static volatile int g_nDBSwingSeq = 0;
extern volatile int g_nDBTwoHit;   // dualblade.cpp: 1 = local player is dual blade holding katara

__declspec(naked) void DualBlade_RandomAction_cave() {
    __asm {
        pushad
        cmp dword ptr [g_nDBTwoHit], 0
        je dbra_orig
        mov eax, [esp+32+8]         // arg3 = skill (0 -> normal attack)
        test eax, eax
        jnz dbra_orig
        mov eax, g_nDBSwingSeq
        inc eax
        and eax, 3
        mov g_nDBSwingSeq, eax
        cmp eax, 1
        jne dbra_s2
        mov eax, 148                // swingD2
        jmp dbra_set
    dbra_s2:
        cmp eax, 2
        jne dbra_s3
        mov eax, 146                // stabD1
        jmp dbra_set
    dbra_s3:
        mov eax, 147                // swingD1
    dbra_set:
        mov [esp+28], eax           // write into pushad saved-eax slot
        popad
        jmp kDBRandomActionBack
    dbra_orig:
        popad
        call g_pGetRandomMeleeAttackAction
        jmp kDBRandomActionBack
    }
}

void AttachDualBladeOffhandAction() {
    // config.ini [dualblade] offhandaction=1 to enable. Requires the v95 data port:
    // body img + equipped dagger img + katara img (Weapon/01342000.img) all carry
    // swingD1/swingD2/stabD1(/stabD2) nodes; without them frame lookup fails and attacks hang.
    if (GetPrivateProfileIntA("dualblade", "offhandaction", 0, ".\\config.ini") == 0) {
        LOG_INFO("[DualBladeOffhand] offhandaction=0 (config.ini [dualblade]) - swingD remap disabled");
        return;
    }
    unsigned char* p = (unsigned char*)0x00950F11;
    if (p[0] != 0xE8) {   // must be `call get_random_melee_attack_action`
        LOG_WARN("[DualBladeOffhand] unexpected opcode @0x950F11 (0x%02X), skip", p[0]);
        return;
    }
    CodeCave((uintptr_t)p, &DualBlade_RandomAction_cave, 5);
    LOG_INFO("[DualBladeOffhand] random-action cave @0x950F11 (normal attack -> 146/147/148 swingD/stabD)");
}

void DB_InitKataraOffhand() {
    DB_ResolveKataraCodes();   // eager resolve + log node codes at attach time
    AttachDualBladeOffhandAction();
}


static int (__cdecl* g_pGetActionCodeFromName)(void*) = nullptr;
static int* (__cdecl* g_pGetActionNameFromCode)(int*, int) = nullptr;
static bool g_bActionNameHooksOn = false;

// fwd decls: hook functions are defined below AttachActionNameHooksOnce
static int __cdecl GetActionCodeFromName_hook(void* bstr);
static int* __cdecl GetActionNameFromCode_hook(int* out, int code);

static bool AttachActionNameHooksOnce() {
    if (g_bActionNameHooksOn) {
        return true;
    }
    ATTACH_HOOK(g_pGetActionCodeFromName, GetActionCodeFromName_hook);
    ATTACH_HOOK(g_pGetActionNameFromCode, GetActionNameFromCode_hook);
    g_bActionNameHooksOn = true;
    return true;
}

// ---- hook: 动作名 -> 动作码 ----
// [2026-08-28] skill 释放链路: CUser::SetActiveEffectItem(0x93B6A7) 在 0x93BC40 调本函数
//   解析 skill/effect img 里的动作名, 返回 <0 则动作码直接丢弃 (mov [eax],edi 前 `jl` 跳过)
//   -> 后面播放阶段拿不到动作码, 怎么改播放都没用. 因此必须让 v83 认识 95 的动作名.
//   ★ 加全量查询日志 (含 fallthrough 原函数返回值), 确认 4311003 释放时查询了哪些名字.
static int __cdecl GetActionCodeFromName_hook(void* bstr) {
    ZtlBstrData* b = (ZtlBstrData*)bstr;
    if (b && b->m_wstr) {
        // 1. ptr-hit: dual-blade's own bstr (code->name->code loop) -> keep dual code.
        for (int i = 0; i < kDualActionCount; i++) {
            if (b == g_dualBstr[i]) {
                return g_dualActionBase + i;
            }
        }
        // 2. str-hit: ask original FIRST. Names v83 already knows (swingD1/swingD2/
        //    stabD1/doubleJump are common basic actions) MUST NOT be hijacked, else
        //    normal jobs' same-named actions route into dual-code shadow path and
        //    crash (2026-08-28 "previously-working skills now crash").
        int r = g_pGetActionCodeFromName(bstr);
        if (r >= 0) return r;   // v83 knows this name -> original result
        // 3. v83 unknown -> check dual-blade exclusive names only.
        for (int i = 0; i < kDualActionCount; i++) {
            if (g_dualBstr[i] && g_dualBstr[i]->m_wstr &&
                wcscmp(b->m_wstr, g_dualBstr[i]->m_wstr) == 0) {
                return g_dualActionBase + i;
            }
        }
        return r;
    }
    return g_pGetActionCodeFromName(bstr);
}

// ---- hook: 动作码 -> 动作名 ----
static int* __cdecl GetActionNameFromCode_hook(int* out, int code) {
    // [2026-09-01 FIX] 之前这里手写 ZXString<char>(把字面量/BSTR 当 _m_pStr, 或令 _m_pNode=0),
    // 但游戏 ZXString 析构会 Release(_m_pStr-12): 字面量不是堆分配 -> 释放静态内存、污染
    // CRT 堆与 ZXString 全局链表 -> 退出时 0x6988A 闪退(此错与 offhand 裸写同源)。
    // imm32 补丁(log 140)已把原函数内部表基址指向影子表 0x3A230000, 原函数在双刀码
    // 162-194 上能正确从影子表读 bsName 并构造合法 ZXString。故直接委派原函数, 绝不手搓
    // ZXString。trampoline g_pGetActionNameFromCode 保留原调用约定, 不会递归。
    return g_pGetActionNameFromCode(out, code);
}

// [2026-08-27] 重构：物理 cave 全部废除（PrepareActionLayer/Update 入口被 hook 接管，
// 函数体内物理 cave 与 trampoline 冲突，曾致选人界面闪退）。影子层的读写重定向
// 全部收进 SkillDispatchFix 框架（RegisterShadowRange / ShadowPrepareActionLayer /
// AttachShadowLayerUpdate），本模块只负责双刀专属数据：动作名表、影子属性表、
// 名称<->码 hook、码段注册。
// ---- [2026-08-30] 动作表基址立即数消费点: 特征码定位表 ----
// 原实现把 6 个地址写死(0x4A8CF7/0x95176E/0x412959/0x4108FD/0x452842/0x45455A),
// 换端/重打包即指向虚空. 每条特征码均经 IDA (v83.i64, Angel.exe 同 build) 验证唯一命中:
//   get_action_name_from_code   : 8B 04 C5 20 C6 BE 00 85 C0      -> imm32 @+3 (0x4A8CF7)
//   TryDoingMeleeAttack         : 8D 3C C5 20 C6 BE 00 0F 84      -> imm32 @+3 (0x95176E)
//   load_item_action            : 8D 04 C5 20 C6 BE 00 89 45 C8   -> imm32 @+3 (0x412959)
//   LoadShadowPartnerAction     : 8D 04 C5 20 C6 BE 00 89 45 CC   -> imm32 @+3 (0x4108FD)
//   CAvatar::Update             : 8D 04 C5 20 C6 BE 00 89 45 F0   -> imm32 @+3 (0x452842)
//   CAvatar::PrepareActionLayer : 8D 04 C5 20 C6 BE 00 89 45 94   -> imm32 @+3 (0x45455A)
// 命中后先校验 imm32 原值 == 0x00BEC620(动作表基址) 再 patch: 误命中时宁可保持
// 原版(不 patch) 也不破坏无关代码. 未命中时回退写死地址兜底(当前 build 已验证),
// 保证扫描失败不丢功能.
struct ActionBaseRef {
    const char* name;
    const char* sig;
    int         immOff;
    DWORD       fallback;
};
static const ActionBaseRef kActionBaseRefs[] = {
    { "get_action_name_from_code",   "8B 04 C5 20 C6 BE 00 85 C0",    3, 0x004A8CF7 },
    { "TryDoingMeleeAttack",         "8D 3C C5 20 C6 BE 00 0F 84",    3, 0x0095176E },
    { "load_item_action",            "8D 04 C5 20 C6 BE 00 89 45 C8", 3, 0x00412959 },
    { "LoadShadowPartnerAction",     "8D 04 C5 20 C6 BE 00 89 45 CC", 3, 0x004108FD },
    { "CAvatar::Update",             "8D 04 C5 20 C6 BE 00 89 45 F0", 3, 0x00452842 },
    { "CAvatar::PrepareActionLayer", "8D 04 C5 20 C6 BE 00 89 45 94", 3, 0x0045455A },
};
static void PatchActionBaseRefsToShadow(DWORD dwShadow) {
    const int n = (int)(sizeof(kActionBaseRefs) / sizeof(kActionBaseRefs[0]));
    int nOk = 0, nSkip = 0, nFallback = 0;
    for (int i = 0; i < n; i++) {
        const ActionBaseRef& r = kActionBaseRefs[i];
        unsigned char* pInsn = (unsigned char*)GetAddressByPatternQuiet(nullptr, r.sig);
        if (!pInsn) {
            LOG_WARN("[DualBladeAction] %s: sig miss -> fallback 0x%08X", r.name, r.fallback);
            PatchMemory((void*)r.fallback, &dwShadow, 4);
            nFallback++;
            continue;
        }
        unsigned char* pImm = pInsn + r.immOff;
        const DWORD dwOrig = *(DWORD*)pImm;
        if (dwOrig != 0x00BEC620) {
            LOG_WARN("[DualBladeAction] %s: imm32=0x%08X @0x%p != 0xBEC620, skip (keep original)",
                r.name, dwOrig, pImm);
            nSkip++;
            continue;
        }
        PatchMemory((void*)pImm, &dwShadow, 4);
        nOk++;
        LOG_INFO("[DualBladeAction] %s: imm32 patched @0x%p -> shadow 0x%08X", r.name, pImm, dwShadow);
    }
    LOG_INFO("[DualBladeAction] action-table base refs: patched=%d fallback=%d skip=%d -> shadow 0x%08X",
        nOk, nFallback, nSkip, dwShadow);
}

// [2026-09-01] 影子伙伴(Shadow Partner / 影分身)动作层崩溃修复.
// 根因(crash_veh + IDA 反编译): CUser::PrepareActionLayer 进图渲染双刀角色时无条件调用
// CUser::PrepareShadowPartnerActionLayer(0x0092EFE9). 该函数 prologue 读 this+0x568(影子伙伴对象):
// 为 0 时调 vtable+8 虚函数取影子伙伴, 而 Angel.exe 原生对 job 430 该虚函数返回 NULL ->
// 随后 push [esi+0x434] 解空指针 -> ACCESS_VIOLATION @0x0092F01F. 属双刀 avatar 原生缺影子伙伴资源
// 的已知问题(记忆 ID 81063593).
// 修法: detour 钩子, this+0x568==0(无影子伙伴)时直接 return 跳过崩溃路径; 非 0 走原生(影分身正常渲染).
static auto CUser__PrepareShadowPartnerActionLayer = reinterpret_cast<void(__thiscall*)(void*)>(0x0092EFE9);
void __fastcall CUser__PrepareShadowPartnerActionLayer_hook(void* pThis, void* _EDX) {
    if (!pThis) return;
    int nShadow = *reinterpret_cast<int*>(reinterpret_cast<char*>(pThis) + 0x568);
    if (nShadow == 0) {
        // 无影子伙伴对象 -> 原生会解空指针崩溃. 跳过(双刀无影分身视觉, 但不崩).
        return;
    }
    CUser__PrepareShadowPartnerActionLayer(pThis);
}

void AttachDualBladeActionMod() {
    // 1. 特征码定位(必须在 patch 之前, 特征码含原数组地址字节)
    if (!g_pGetActionCodeFromName) {
        g_pGetActionCodeFromName = (int(__cdecl*)(void*))GetAddressByPatternQuiet(nullptr,
            "56 57 33 FF BE 20 C6 BE 00");
    }
    if (!g_pGetActionNameFromCode) {
        g_pGetActionNameFromCode = (int*(__cdecl*)(int*, int))GetAddressByPatternQuiet(nullptr,
            "55 8B EC 51 8B 45 0C 83 65 FC 00 8D 04 40 8B 04 C5 20 C6 BE 00");
    }
    void* pUpper = GetAddressByPatternQuiet(nullptr, "81 FE 50 D5 BE 00");
    void* pInitLimit = GetAddressByPatternQuiet(nullptr, "81 FE A2 00 00 00 89 75 C8");
    if (!g_pGetActionCodeFromName || !g_pGetActionNameFromCode ||
        !pUpper || !pInitLimit) {
        LOG_WARN("[DualBladeAction] pattern not found, skip");
        return;
    }

    // 2. 构造双刀动作名 bstr(运行时加载 oleaut32)
    if (!g_fnSysAllocString) {
        HMODULE hOle = LoadLibraryA("oleaut32.dll");
        if (hOle) {
            g_fnSysAllocString = (SysAllocStringFn)GetProcAddress(hOle, "SysAllocString");
        }
    }
    if (!g_fnSysAllocString) {
        LOG_WARN("[DualBladeAction] SysAllocString unavailable, skip");
        return;
    }
    if (!g_dualBstr[0]) {
        for (int i = 0; i < kDualActionCount; i++) {
            g_dualBstr[i] = MakeDualBstr(g_dualActionNames[i]);
        }
    }

    // 3. 分配影子动作表 + 33 个双刀元素帧数组缓冲区
    if (!g_pShadowTable) {
        g_pShadowTable = (unsigned char*)VirtualAlloc(nullptr, 0xC000,
            MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!g_pShadowTable) {
            LOG_WARN("[DualBladeAction] VirtualAlloc shadow table failed");
            return;
        }
        g_dwShadowEnd = (DWORD)g_pShadowTable + kNewActionCount * 24;
    }

    // 3b. [ShadowLayers] 影子堆仅用于承载 load_item_action 路径A 帧索引 cave（复合动作
    // slashStorm2 引用 swingOF 必需）。双刀动作码本身已挪到原生空闲槽 g_dualActionBase
    // (≤161)，层画布缓冲 this+0x4F0+码*0x5DC 落在 this 原生区内，Draw/Update 原生读出，
    // 不再需要把扩展码重定向到影子堆。故这里用一段【死区间 162-194】注册，目的只是：
    //   (1) 分配 g_pShadowLayers 堆（使框架不早退，路径A 帧索引 cave 能安装）；
    //   (2) 让 layer-base cave 因范围不匹配(双刀码是 40-72) 自动走原生，休眠失效。
    // 双刀码经 IsShadowActionCode(40-72) 判定为 false -> ShadowPrepareActionLayer/ClearActionLayer
    // 走原生，层数据落在 this 缓冲，Draw 原生渲染。
    // [2026-08-31] 运行时扫描原生动作表, 挑连续空闲原生槽当双刀基址(替代越界的 162-194)。
    // 空闲槽落在 0-161 内 -> 层画布 this+0x4F0+码*0x5DC 有效 -> Draw 原生渲染, 无需影子缓冲/cave。
    {
        if (!g_pOrigActionTable) g_pOrigActionTable = LocateOriginalActionTable();
        unsigned char* pScan = g_pOrigActionTable;
        int fb = FindFreeDualBase(pScan, kDualActionCount);
        if (fb >= 0) {
            g_dualActionBase = fb;
            LOG_INFO("[DualBladeAction] 双刀基址由扫描定为 %d (空闲原生槽, 共 %d 码)", g_dualActionBase, kDualActionCount);
        } else {
            // [2026-09-01 FIX] 兜底基址从 129 改为 162(影子区间)。
            // 129-161 会圈进原生双刀普攻码 146/147/148(stabD1/swingD1/swingD2),
            // 导致普攻被当成双刀技能码 -> FillDualBladeFrameArray 错位填充 + PAL3 裸写破坏
            // CAvatar -> 退出时 ZXString 全局链表(0x6988A)崩。162-194 与 RegisterShadowRange/
            // imm32 重定向一致, 且不含 146/147/148, 普攻走原生不被劫持。
            g_dualActionBase = 162;
            LOG_WARN("[DualBladeAction] 未找到连续空闲原生槽, 兜底基址 %d (影子区间, 普攻码 146-148 走原生)", g_dualActionBase);
        }
    }
    // RegisterShadowRange / AttachShadowLayerUpdate 已迁至 SkillFix 框架（本 TU 不再持有），留空。
    // RegisterShadowRange(162, 194, L"00002000.img");
    // [2026-08-31] 原生范围双刀码(≤161)不再需要影子层堆做动作层(层写 this 缓冲, Draw 原生读出,
    // caves 因范围不匹配 162-194 自动休眠走原生)。g_pShadowLayers 仅为路径A帧索引cave 占位用;
    // 分配失败也不阻断模块(数据欺骗层照常生效), 故不再早退。
    // [2026-09-01 FIX] 无条件安装 Update 帧推进 cave(含入口 jge NOP 放行 162-194)。
    // 之前用 g_pShadowLayers 判断, 本 TU 符号解析异常恒 null -> AttachShadowLayerUpdate
    // 从未调用 -> Update 对 162-194 整段跳过 -> 帧不推进 -> 卡死在攻击动作。
    
    // AttachShadowLayerUpdate();  // 已迁至 SkillFix 框架，留空

    // 4. 初始化影子表(失败=原表未填充/注入过早, 跳过整个模块保游戏原生)
    if (!InitShadowActionTable()) {
        return;
    }
    // [2026-08-30] 原"一次性 dump 原动作表 0-161 动作名"已整段删除(启动必崩的根因):
    //   它把 162 个动作名拼成 4096 字节再交给 LOG_INFO, 而 LogMessage 的格式化缓冲
    //   只有 2048 字节(debug.cpp) -> vsprintf_s 触发 invalid parameter handler ->
    //   抛 MSVC C++ 异常 -> 每次启动到此处必闪退(2026-08-30 实测, crash_veh 记录为
    //   MSVC_CPP_EXCEPTION @KERNELBASE RaiseException).
    //   该 dump 的数据已不再需要: DualBlade_GetNativeSwingCodes 的启动日志
    //   "native swingD codes: stabD1=? swingD1=? swingD2=?" 直接回答同一问题
    //   (非 0 即 v83 认识这些动作, 普攻走原生动作码分支).
    //   ★教训: 单条日志必须远小于 LogMessage 的 2048 字节缓冲, 禁止拼大字符串.

    // [2026-08-28] 动作表基址定向 patch：只 patch 两个消费动作表的函数，其余引用保持原版。
    //   get_action_name_from_code 0x4A8CF7 ("mov eax, s_aCharacterActionData[eax*8]" imm32):
    //       码->名 查影子表。0..161 命中影子表前162项(拷贝原表, 完全原版)；
    //       165-194 命中影子表双刀元素(bsName=g_dualBstr[i]) → load_item_action 拿到
    //       "slashStorm2" 等名字 → 从 00002000.img 取节点播放。无需 hook。
    //   TryDoingMeleeAttack 0x95176E ("lea edi, 0BEC620h[eax*8]" imm32):
    //       攻击参数查影子表。165 元素 +0xC 除数由 InitShadowActionTable 填为动作码5的非0值
    //       → 0x9517E1 idiv 不再除零。
    //   不 patch 其它任何 0xBEC620 引用 → 0..161 完全走原版路径，不会全职业透明。
    // [2026-08-30] 上面 6 处地址全部改由 PatchActionBaseRefsToShadow 按特征码定位(见
    //   kActionBaseRefs 表注释): patch 前校验 imm32 原值, 扫描失败回退写死地址兜底.
    DWORD dwShadowBase = (DWORD)g_pShadowTable;
    PatchActionBaseRefsToShadow(dwShadowBase);

    // [2026-08-28] load_item_action 0x412956 元素定位 (lea eax, ds:0BEC620h[eax*8]).
    //   var_38 = 原表基址 + nAction*24. 对 165 -> 0xBEC620+3960 = 0xBED598 (原表 162 项越界,
    //   后面是库存/其它全局) -> [esi+8] 读到垃圾 -> 165 走错路径(可能路径 B, 引用节点无 canvas)
    //   -> load_item_action 填不出帧 -> 技能卡死 (GetOneTimeAction 无限循环).
    //   ★ patch 立即数(0x412959)到影子表: 0..161 命中影子表前 162 项(=原表 memcpy, 完全一致,
    //   不影响其它职业); 162-194 命中影子表双刀区 (165 元素 +8=1 -> 路径 A 复合动作播放).
    //   ★ 只 patch 这一个引用, 不重开 PatchAllByPattern (那会让 get_action_code_from_name 的
    //   数组尾上限等其它 0xBEC620 引用错乱 -> 全职业透明).
    // [2026-08-28] 其余消费动作表的 lea 定位 (code*24 + 基址) 同样 patch 到影子表:
    //   0x4108FD  CActionMan::LoadShadowPartnerAction (影子伙伴/分身技能动作)
    //   0x452842  CAvatar::Update          (每帧更新定位元素, 165 越界会读垃圾 delay/帧数据)
    //   0x45455A  CAvatar::PrepareActionLayer (每帧准备动作层, 165 越界)
    //   它们都在 SkillFix codecave (0x4523A3/0x453B59) 之后, 对 162-194 仍会执行到这里的 lea.
    //   ★ 安全: 0..161 命中影子表前 162 项(=原表 memcpy, 完全一致); 162-194 命中影子表双刀区.
    //   ★ 不 patch 0x406C19 (CActionMan::Init 是"填充动作表"的一方, patch 会让 Init 写影子表
    //   而非原表 -> 原表保持未填充 -> 全职业透明. 这是之前 PatchAllByPattern 全量 patch 导致
    //   全职业透明的根因).
    // [Refactor] 删除全局动作表/名字表硬改(旧的全量基址 patch + 0xBEC568 重定向).
    // 这两个全局 patch 把所有职业的动作名/属性查表基址改成只含双刀的影子表 ->
    // 非双刀动作名查到 0/垃圾 -> 所有职业透明. 这是"又绕回去"的根因.
    // 双刀 162-194 的名字查找已由 GetActionNameFromCode_hook / GetActionCodeFromName_hook
    // (函数级, 局部处理 162-194, 其余走原版) 覆盖, 无需全局改基址.
    // [已删除] PrepareActionLayer / Update 的动作码上限 patch 属物理 cave 时代,
    // 已由 SkillFix 框架的 ShadowPrepareActionLayer / AttachShadowLayerUpdate 取代.

    // [已删除] 0x453B5C 跳板属物理 cave 时代, 已由 SkillFix 框架取代.

    // [已删除] ShadowLayer / EbxFix / B39D / ReloadB9E7 / CacheHit 等物理 cave
    // 属物理 cave 时代, 全部由 SkillFix 框架取代.

    // [已删除] 0x454557 ShadowTable 物理 cave 属物理 cave 时代, 已由 SkillFix 框架取代.

    // [已删除] Update 状态层/帧层 cave 与 0x4546F6 clamp 物理 cave 属物理 cave 时代,
    // Update 读端重定向已由 SkillFix 框架的 AttachShadowLayerUpdate 提供 (CodeCave 安装).

    // 6. [已删除] patch get_action_code_from_name 数组尾上限 -> 影子表尾。
    //    原 pUpper "cmp esi,0xBEC..." 是全局 s_aCharacterActionData 遍历上限，
    //    改成 g_pShadowTable+... 会让所有职业的动作表查表范围错乱 -> 进游戏全职业透明。
    //    双刀码的名字查找已由 GetActionCodeFromName_hook / GetActionNameFromCode_hook
    //    (函数级, 仅 162-194 特殊处理, 其余走原版) 覆盖, 无需改全局上限。

    // 7. [撤回] CActionMan::Init 循环上限 162 -> 195 不改.
    //    Init 预载循环 0x406C19 "lea ebx,0BEC620h[eax*8]" 写 0xBEC620+code*24,
    //    162-194 越界 -> 启动崩. 改为: 162-194 完全靠 InitShadowActionTable
    //    预填的影子表(含 +0x14 帧缓冲区指针 g_pShadowTable+0x3000+i*0x400),
    //    LoadCharacterAction 运行时从 00002000.img 填帧到该缓冲区. Init 不越界.
    //    (若 Init 在注入后已跑过, 此撤回不影响已填充的原表 0-161.)
    

    // 8. hook 动作名 <-> 动作码
    // [2026-08-28] 恢复。隔离测试已证明：透明元凶是 0x453B52 层基址物理 cave
    //   （已移除），而非动作名 hook。双刀 162-194 的 ACFN 名字映射依赖此 hook。
    AttachActionNameHooksOnce();
    // 影子伙伴崩溃防护(详见上方 hook 定义): 无影子伙伴对象时跳过 PrepareShadowPartnerActionLayer
    ATTACH_HOOK(CUser__PrepareShadowPartnerActionLayer, CUser__PrepareShadowPartnerActionLayer_hook);

    LOG_INFO("[DualBladeAction] shadow action table 162->%d @0x%08X, dual actions=%d",
        kNewActionCount, g_pShadowTable, kDualActionCount);
}



// [2026-09-01] 副手(katara)动作绑定: 别名副手帧 ZArray(+0x778) 到主手同动作帧
// 原生 off-hand 分支用 this+0x778 的副手帧 ZArray 做 Animate, v83 无 katara 挥砍帧
// (双刀是后加职业), +0x778 恒为空 -> off-hand Animate 解空 -> 进图闪退。
// 双刀副手本就镜像主手: 把 +0x778 的 pData 别名到主手同动作帧 ZArray 的 pData
// (this+(ota?0x5DC:0)+0x4F0+curAction*4 处的 ZArray 对象即 pData 指针), 副手随主手同步挥砍。
// 每帧重设(主手帧每帧重填, 别名跟随最新 pData, 无悬空)。崩点(若有)在原生 Animate, 不在本函数。
//
// ★ 2026-09-01 紧急回退(修闪退): 偏移 0x778 直接照搬自 gms-95 的 CAvatar 布局, 但 v83 的
// CAvatar 字段布局与 gms-95 不同(已多次证实武器 type/动作类型等都对不上)。盲写 CAvatar+0x778
