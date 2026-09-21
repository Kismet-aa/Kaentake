# Build injector
add_library(injector SHARED
    injector.cpp
    system.cpp
    bypass.cpp
    inlink.cpp
    resman.cpp
    avatar.cpp
    itemeff.cpp
    resolution.cpp
    ClientConfig.cpp
    mobhptag.cpp
    tooltip.cpp
    itemicon.cpp
    tempstat.cpp
    stringpool.cpp
    debug.cpp
    hook.cpp
    worldmapinfo.cpp
    PacketDispatcher.cpp
    getwzinfo.cpp
    iconprovider.cpp
    quicklogin.cpp
    uiDamageRank.cpp
    F12test.cpp
    dailycheckin.cpp
    hudbuttons.cpp
    SetItemInfo.cpp
    cashshopwnd.cpp
    damageskin.cpp
    sixrings.cpp
    userinfodetail.cpp
    equipview.cpp
    dualblade.cpp
    # 技能白名单公共模块（每张表一个文件，新增表在此追加一行）
    skillgate/skillgate.cpp
    skillgate/skillgate_boundjump.cpp
    skillgate/skillgate_doublejump.cpp
    skillgate/skillgate_summon.cpp
    skillgate/skillgate_rushmove.cpp
    skillgate/skillgate_preparegate.cpp
    dualblade_tab.cpp
    SkillDispatchFix.cpp
    actiontable_expand.cpp
    dbactiontrace.cpp
    chatemoticon.cpp
    # 天气/昼夜系统（MapleMoon 移植；.inc 通过 #include 内联，无需单独列）
    weather/weather.cpp
    weather/lamps.cpp
    weather/weatheraccum.cpp
    weather/weathercanvas.cpp
    weather/weatherfx.cpp
    weather/weathermove.cpp
    weather/weatherpuddle.cpp
    weather/weathersound.cpp
    weather/weathersplash.cpp
    weather/weathersway.cpp
    weather/weatherwind.cpp
    weather/hairsway.cpp
    # 注意：weather/hairswayhost.cpp 不在此处 —— 其 PrepareActionLayer hook 已与
    # itemeff.cpp 同地址 hook 合并，避免重复挂接。
  )

target_precompile_headers(injector PRIVATE pch.h)

# 天气子目录(src/weather)下的源文件通过 #include "pch.h" 引用预编译头，
# 其自身目录里没有 pch.h，需把 src/ 加入包含路径才能在子目录中解析到 src/pch.h。
target_include_directories(injector PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

target_link_libraries(injector PRIVATE
    Detours
    WzLib
)

# 函数级链接 + 未用代码/数据剥离，缩小 Release DLL 体积
# (Detours 静态库含完整反汇编引擎，不开 /Gy+/OPT:REF 会全量编入)
target_compile_options(injector PRIVATE /Gy)
# /MAP 生成 kaentake.map，便于把运行时崩溃偏移(.dmp/crash_veh)映射到具体函数
target_link_options(injector PRIVATE /OPT:REF /OPT:ICF /MAP)

set_target_properties(injector PROPERTIES
    OUTPUT_NAME ${PROJECT_NAME}
)

add_custom_command(TARGET injector POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/Custom.wz"
        "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}"
    # 同步到客户端目录，防止测试时载入旧 DLL（路径按本机布局写死）
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:injector>"
        "D:/beidou083/BeiDou-Client-V15_fix/Kaentake.dll"
)


# Build launcher
add_executable(launcher WIN32
    launcher.manifest
    launcher.rc
    launcher.cpp
    debug.cpp
  )

target_link_options(launcher PRIVATE "/MANIFEST:NO")

target_link_libraries(launcher PRIVATE
    Detours
)

set_target_properties(launcher PROPERTIES
    OUTPUT_NAME ${PROJECT_NAME}
)