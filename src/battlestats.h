#pragma once

#include <windows.h>

class CInPacket;   // 前置声明：wvs/packet.h 里是 class CInPacket（头文件只需指针类型）

// 战斗统计 mini 面板（吸附在伤害统计面板底部）+ 左侧三态按钮。
// 发包 0x3713 sub=7(开始)/8(停止)/9(拉快照)；收包 0x3719 快照。
// 面板/按钮均为 Gr2D 图层（非 CWnd，不抢键盘焦点）；鼠标由 bypass.cpp 转发。
void BattleStats_Update();
bool BattleStats_HandleMouseMessage(UINT msg, WPARAM wParam, LPARAM lParam, LRESULT* plResult);
void BattleStats_HandleInbound(CInPacket* p);
void BattleStats_OnLeaveGame();   // 离开游戏场景：收起按钮态（由 hudbuttons 的门禁调用）
