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
    dualblade_tab.cpp
    dualblade_action.cpp
    SkillDispatchFix.cpp
  )

target_precompile_headers(injector PRIVATE pch.h)

target_link_libraries(injector PRIVATE
    Detours
    WzLib
)

# 函数级链接 + 未用代码/数据剥离，缩小 Release DLL 体积
# (Detours 静态库含完整反汇编引擎，不开 /Gy+/OPT:REF 会全量编入)
target_compile_options(injector PRIVATE /Gy)
target_link_options(injector PRIVATE /OPT:REF /OPT:ICF)

set_target_properties(injector PROPERTIES
    OUTPUT_NAME ${PROJECT_NAME}
)

add_custom_command(TARGET injector POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/Custom.wz"
        "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}"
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