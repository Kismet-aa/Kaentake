#pragma once
// 商城窗口内嵌子页接入桥接（不改动美发/动漫内部逻辑）。
// 这些符号由 beautyshop.cpp 实现，供 cashshopwnd.cpp 的动漫/美发 Tab 调用。
#ifdef __cplusplus
extern "C" {
#endif
    // 应用动漫皮肤：本地预览（设置 g_nCurrentAnimeCapOverlay）+ 上报服务端。
    void ApplyAnimeSkin(int id);
    // 打开美发沙龙窗口（入口从商城 Tab 触发，逻辑不变）。
    void OpenBeautyShopWindow();
#ifdef __cplusplus
}
#endif
