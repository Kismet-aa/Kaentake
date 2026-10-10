#pragma once
#include "ztl/ztl.h"
#include <windows.h>

// 每日签到状态栏按钮 — 直接Gr2D图层（非CWnd），z=-500，低于聊天窗
//
// 贴图路径（需放入 UI.wz）：
//   UI/UIWindow.img/DailyCheckin/btCheckin/normal/0    默认状态
//   UI/UIWindow.img/DailyCheckin/btCheckin/mouseOver/0  鼠标悬停
//   UI/UIWindow.img/DailyCheckin/btCheckin/claimed/0    已签到状态
//
// 贴图大小建议：36×36，与按钮区域匹配。


// ---- 左侧按钮容器：栈式垂直布局 ----
// 按钮按 Slot 顺序从上到下排列，间距固定(kBtnGap)，整组在屏幕垂直居中；
// 某个按钮不可见（下架 / 无任务 / 未就绪）时自动从布局里摘除并重排，不留空隙。
// 用法：Register(标称尺寸) → SetVisible(真实显隐，每帧调即可) → GetCenter(取中心) → RelMove。
namespace hudbar {
enum Slot {
    kSlotSignin = 0,     // 签到（最上）
    kSlotCashShop,       // 商城
    kSlotQuestAlert,     // 任务灯泡
    kSlotBattleStats,    // 战斗统计（最下）
    kSlotCount,
};

void Register(Slot slot, int width, int height);
void SetVisible(Slot slot, bool visible);
bool GetCenter(Slot slot, int& outX, int& outY);
} // namespace hudbar

// ---- HUD 门禁：只有"游戏内"才显示/响应左侧按钮 ----
// 判据（实测）：登录界面 / 选人界面 / 原生现金商城 里三项全为空，游戏内三项都有值。
//   CUIStatusBar 单例(0x00BEC208) && CUserLocal 单例(0x00BEBF98) && get_field()(0x00437A0C)
// 由 bypass.cpp 每帧调 HudBar_Tick() 更新（离开游戏需连续若干帧确认，避免换图瞬间误判）。
bool HudBar_Tick();          // 每帧调一次；返回"当前是否在游戏内"
bool HudBar_InGame();        // 读最近一次 Tick 的结果（鼠标转发 / F12 用）
void HudBar_OnLeaveGame();   // 离开游戏场景时复位各按钮交互状态（Tick 内部调用）

bool CheckinButton_HandleMouseMessage(UINT msg, WPARAM wParam, LPARAM lParam,
                                      LRESULT* plResult);
void CheckinButton_SetVisible(bool v);  // 服务端下架/未开放时隐藏左侧按钮
void AttachCheckinBtnMod();

// 商城左侧按钮（实现合并在 hudbuttons.cpp，原 cashshopbtn.cpp）
// 点击打开商城窗口；悬停展开右侧浮窗（当前伤害皮肤图标）；点击浮窗跳伤害皮肤子页。
bool CashShopButton_HandleMouseMessage(UINT msg, WPARAM wParam, LPARAM lParam, LRESULT* plResult);
void CashShopButton_Update();
void AttachCashShopBtnMod();

// 任务灯泡左侧按钮（替代原生"跟随玩家头顶的 QuestAlert 图层"）。
// 点击 → CUserLocal::ShowAutoStartQuestList（弹可自动接取/可交任务列表）。
// 固定在屏幕左侧按钮容器内（容器第三位），不跟随玩家移动。
bool QuestAlertButton_HandleMouseMessage(UINT msg, WPARAM wParam, LPARAM lParam, LRESULT* plResult);
void QuestAlertButton_Update();
void QuestAlertButton_SetVisible(bool v);  // 服务端下架/无任务时隐藏
