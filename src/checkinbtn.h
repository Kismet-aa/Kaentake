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
