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
    battlestats.cpp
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
skillgate/skillgate_dashmap.cpp
skillgate/skillgate_cycloneafter.cpp
    skillgate/skillgate_puppet.cpp
    skillgate/skillgate_puppetart.cpp
    skillgate/skillgate_freeprobe.cpp
    # v95 avatar-type summoned objects: a summon carrying an AvatarLook is drawn as
    # a clone of its caster (Dark Blade puppet 4341006) instead of Skill.wz frames.
    summoned/summoned_avatar.cpp
    dualblade_tab.cpp
    quest_subjob.cpp
    SkillDispatchFix.cpp
    # 双刀投掷类技能（闪光弹 4321002 / 怪物炸弹 4341003）：接入 v83 原生"弹体技能"通道
    bombthrow.cpp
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
target_compile_options(injector PRIVATE /Gy /Zi)
# /MAP 生成 kaentake.map(可把崩溃偏移映射到函数) + /DEBUG 生成 kaentake.pdb
#   ★[2026-09-23] 只有 map 时, 落在"无 public 符号"的代码区(模板/局部静态初始化等)只能靠偏移猜;
#     带上 PDB 后任何崩溃都能直接定格到函数与行号。
target_link_options(injector PRIVATE /OPT:REF /OPT:ICF /MAP /DEBUG)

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
    # ★ [2026-09-22] 实际在跑的客户端是 D:/beidou083/clientASM（有 maplestory.exe + WZ），
    #   这里一并同步，免得又出现"改了 DLL 但客户端加载的是旧文件"。
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:injector>"
        "D:/beidou083/clientASM/Kaentake.dll"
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