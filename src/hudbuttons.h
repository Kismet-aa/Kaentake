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
