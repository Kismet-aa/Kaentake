# kaentake 项目知识库（记忆体导出）

> 本文件由 AI 记忆体导出，用于换电脑后快速恢复长期经验/架构规则。
> 更新日期：2026-08-06。与 `docs/conversations/`（逐日对话流水）互补。
> 新电脑上的 AI 接手前，先通读本文件，再按需翻阅 conversations。

---

## 一、项目目录与约定

- **BeiDou MapleStory v83 私有服项目目录（务必用绝对路径，不要混淆）**：
  - 客户端插件源码（kaentake，C++，含 damageskin.cpp 等客户端改造）：`F:\master\kaentake`
  - 服务端源码（Java/GMS）：`F:\master\BeiDou-Server-1.10.1\BeiDou-Server-1.10.1\gms-server`
  - 服务端 UI 源码（前端 gms-ui）：`F:\master\BeiDou-Server-1.10.1\BeiDou-Server-1.10.1\gms-ui`
  - 游戏客户端目录（Angel.exe 仿官端）：`F:\BaiduNetdiskDownload\北斗GMS083_v1.10_ASM版仿官端\beidou083\BeiDou-Client-V15_fix`
- 约定：用户说"插件源码"=kaentake；"服务端"=gms-server；"客户端"=游戏目录/插件；"服务端UI"=gms-ui。做客户端伤害/皮肤相关改动时优先看 kaentake 插件而非通用 v83 IDB。
- 原始未修改插件（对照用）：`D:\kaentake`。

## 二、编译/构建与编码约定

- **用户明确约定：涉及 kaentake 插件（及本项目相关）的编译/构建动作，一律由用户手动执行，AI 不要再调用任何编译/构建命令（cmake/msbuild/ninja 等）。只负责改代码、转码(原子写入)、备份，编译验证交给用户。** (ID: 91364449)
- **kaentake 客户端插件源码（C++，`src\*.cpp` / `*.h`）目标编码 GBK(ANSI)，注释一律用中文，代码标识符用英文。** (ID: 93507012)
  - 【致命教训1·转码必须原子写入】beautyshop.cpp 曾被"就地 open(path,'w')"一行转码脚本清零两次(0字节)。强制 SOP：①绝不就地 open('w') 源文件；②先读全部 bytes 到内存→转码→写 path.tmp→校验 tmp>0 且能正确 decode→os.replace(tmp,path) 原子替换，任何一步失败源文件原封不动；③批量转码前先整目录备份(Copy-Item src/*.cpp,*.h 到 F:\master\bak\kaentake_src_时间戳)；④PowerShell 不用 cd /d、不用带副作用列表推导式。
  - 【致命教训2·编辑前必须先探测真实编码，别假设 GBK】先 Python 分别试 raw.decode('utf-8') 和 raw.decode('gbk')，看各自 FAIL@位置。read_file/replace_in_file 工具按 UTF-8 显示 GBK 文件会乱码，这是显示问题不代表文件错——判断编码要用 Python 字节级校验而非看工具显示。
  - 【CRLF 注意】文件是 CRLF，脚本里用 \n 的 old_str 匹配会 0 命中，替换前把 old/new 的 \n 按文件实际换行符归一化为 \r\n。
  - SOP：1)编辑前探测编码，非 UTF-8 则按真实编码读；2)注释用中文、标识符英文；3)编辑后原子转回 GBK(ANSI) 校验 valid_gbk=True。
- **对话记录约定（用户 2026-08-03 明确要求）**：每个对话内容写出一份文件存 `F:\master\kaentake\docs\conversations\`，文件名 `YYYY-MM-DD.md`（同一天多轮追加，不覆盖）。内容标注日期 + 当天要点/指令/改动/未决事项，用中文。每次用户发完一轮有实质内容的对话后顺手追加。该文件仅作回顾，编码 UTF-8（与插件 GBK SOP 无关，独立文档目录）。与记忆体互补：记忆体存长期经验/架构，conversations 存逐日对话流水。(ID: 82749739)

## 三、服务端约定

- **用户对"不改服务端"的明确定义**：指不改 *.java 类文件（如 AbstractDealDamageHandler、Character 等游戏逻辑）。服务端 WZ / 数据资源文件（如技能 WZ 的 mobCount、套装 WZ 等）属于数据资源，可改，不算违反约束。不要再把"改 WZ"当成改服务端去问用户。(ID: 72415953)
- **数据库 SQL 改动约定**：一律提供"手动执行版" SQL 文件（放 `gms-server/src/main/resources/db/manual/` 下），不要改 Flyway migration 自动升级方案（如 V1.x.x__xxx.sql）。用户会自己手动跑这些 SQL。原因：用户库常从旧备份恢复，flyway_schema_history 可能已标记某版本"成功"但实际表没建出，手动建表（IF NOT EXISTS 幂等）最稳。set_item 套装表手动建表脚本已位于 `gms-server/src/main/resources/db/manual/create_set_item_manual.sql`，字段：id/set_id/set_name/complete_count/item_ids/enabled/sort_order/remark/tiers_json(JSON 数组,SetItemTierDTO)/create_time/update_time，唯一键 uq_set_id(set_id)。(ID: 52283555)
- **前端 gms-ui 打包步骤**（PowerShell，Windows，用户要求后续涉及前端打包必须发给他）：
  ```
  # 类型检查报错就用: npx vite build --config ./config/vite.config.prod.ts
  # 覆盖静态资源
  Copy-Item -Path "F:\master\BeiDou-Server-1.10.1\BeiDou-Server-1.10.1\gms-ui\dist\*" -Destination "F:\master\BeiDou-Server-1.10.1\BeiDou-Server-1.10.1\gms-server\src\main\resources\static" -Recurse -Force
  ```
  项目路径：BeiDou-Server-1.10.1，前端 gms-ui，后端 gms-server，前端构建产物在 gms-ui/dist，需覆盖到 gms-server/src/main/resources/static 才能打进 BeiDou.jar。(ID: 28295890)

## 四、套装/角色面板加成架构硬规则（用户反复强调）

- ①所有套装加成(属性 STR/DEX/INT/LUK、攻击 PAD、魔攻 MAD、HP/MP、技能等级、最终伤害%)必须由服务端在 Character 类里算好并直接下发给角色面板，客户端/插件绝对不能按 WZ 本地重算或本地生效任何加成；
- ②SetItemInfo.wz 仅作"显示占位/展示效果"用途（如 incSkillLevel 空节点占位让 0x176 文字填进去），WZ 里的属性数值绝不允许本地生效，一切以服务端为准；
- ③刷新链路：登录(PlayerLoggedinHandler)、换装(equipChanged→refreshSetBonus→updateSingleStat/updateSingleStat)、热重载(SetItemManager)统一走 refreshSetBonus 单点维护；
- ④套装区只加 pad/mad/maxHp/maxMp，属性由 getStr()/getDex() 等返回 attrX+套装值、初始化即含，避免双重叠加；
- ⑤绝不在插件里改面板，绝不发外观广播触发客户端按 WZ 重算面板（用户已明确否决）。
- 【按需拉取架构 2026-07-09】套装展示封包(0x175 最终伤害%+皮肤、0x176 技能加成文字)改为客户端"按需拉取"：悬停套装装备、绘制套装框前由客户端发 0x177 请求(RecvOpcode.SET_ITEM_BONUS_REQUEST,去重防刷)，服务端 SetItemBonusRequestHandler 回 0x175+0x176(仅回请求的 setId,用 SetItemManager.buildSetSkillText 拼装,含未激活预览)；Character.sendSetBonusPackets 已清空不再主动推送。客户端响应到达后 SetItem_RedrawActivePanel 原地重绘套装框(缓存 g_mSetSkillBonusText 按 setId,0x176 按条目更新/空则清除)。技能等级仍由 refreshSetBonus 经 updateSkill 主动下发，与展示解耦。插件最终伤害行用橙色字体 FONT_FINAL_DMG(0xFFFFA500)。(ID: 82361337)

## 五、技能修改核心经验（客户端 kaentake 插件 + 服务端 gms-server）

- ①客户端代码 patch 绝对不要写死 RVA——IDA 分析的 IDB build 几乎必然与用户实跑的客户端 exe 不一致，写死地址会指向虚空。正确做法：DLL 注入后用特征码扫描定位（如多目标白名单 gate=连续 `cmp eax,imm32`/`jz rel32` 且共享跳转目标=AoE 入口，用 `FF 75 0C 8B 4D 08` 校验）。
- ②patch 前必做 sanity-check 并打印实际 Dump 字节，一眼区分"地址错 vs 逻辑错"。
- ③先用 IDA 坐实"比较的是什么值"。
- ④stub 里 call 日志前必须 push eax/call/pop eax 保护技能 ID 寄存器。
- ⑤职责边界：面板/加成（STR/DEX/PAD/MAD/HP/MP/最终伤害%/技能等级）一律服务端算好下发，客户端绝不按 WZ 本地重算；命中/路由/形态（多目标 AoE、矩形框选）是客户端逻辑，在插件改。
- ⑥代码路由 ≠ WZ 数据：AoE 矩形尺寸来自 WZ 当前等级 lt/rb/mobCount，路由通了若 WZ 缺字段仍只打 1 只，且 WZ 必须 HaSuite 导出到 Data/Skill/xxx.img 真正被读取。
- ⑦日志三路分流：没装上 / 装了但矩形空 / WZ 没导出。
- ⑧插件源码必须 GBK(ANSI)，编辑工具会翻 UTF-8，改完用脚本转回校验 valid_gbk=True，尽量用纯 ASCII 注释。(ID: 21137901)

### 火焰箭群攻（2101004）多目标 —— 已实现 (ID: 99315810)
- 在 `kaentake/src/multitarget.cpp` 实现（特征码扫描，不写死 RVA）。gate 是 `sub_766722(int skillId)` 多目标白名单闸门，特征码 `8B 44 24 04 B9 90 AA 4F 00 3B C1 7F 70` 全二进制唯一（1 处，0x766722）。detour 让 2101004 返回 TRUE，路由进矩形 AoE 路径 sub_678476。
- 【关键坑·已修】GetAddressByPattern 用 GetModuleHandleA(sModuleName)，主模块(EXE)必须传 NULL（=当前进程 EXE），不能传写死的 "maplestory.exe"——用户跑的是 Angel.exe。项目里其它 GetAddressByPattern 调用都针对 DLL(CANVAS.DLL/GR2D_DX8.DLL)，主模块传 NULL 是正确做法。
- 【WZ 条件·必须】AoE 路径用技能 WZ 的 mobCount 封顶。已把服务端 gms-server/wz/Skill.wz/210.img.xml 的 2101004 全部等级 mobCount 由 1 改为 6（数据资源非 java，符合约定）。客户端 Data/Skill/210.img 的 2101004 mobCount 也必须用 HaSuite 改成 6，否则客户端 AoE 仍按 1 封顶且服务端 MOB_COUNT 反作弊会对不上而 ban 人。改完重启/热重载服务端。

## 六、heifengye.dll 转发壳（已记录，未落地）

- heifengye.dll 是"转发壳"：读游戏内存用 sub_10010044C75(ReadProcessMemory)，但所有写/patch 走 sub_10002858 RPC 转发给 hfy 层（驱动/登录器），DLL 自身不调 WriteProcessMemory/VirtualProtect。6 个 hack 开关由 sub_1000AD0F 驱动，读 6 开关(unk_10115801/05/09/0D, "095", "099")，分别调 sub_1000AF19/AFAA/B03B/B0CC/B1A7/B282(1启用/0停用)；每个 enabler 构造 RPC 命令 sub_10005B8D(a1=客户端偏移, a2=payload)，patch 字节经 hfy 写游戏。
- 6 个真实 patch 站点（heifengye 目标 build，base+offset）：①sub_1000AF19→0x89850A 原7C(JL)→EB(JMP)；②sub_1000AFAA→0x95C072 原7C→EB；③sub_1000B03B→0xA963F2 原7C→EB；④sub_1000B0CC("095")→0xA2B828 原40(INC EAX)→90(NOP)；⑤sub_1000B1A7→0x9536E0 原7E(JLE)→EB(JMP)；⑥sub_1000B282("099")→0xAD85D8 原40→90(NOP)。停用 payload 存原字节，双向可逆已确认。语义：JMP型=条件分支改无条件(绕过客户端检查)；NOP型=NOP掉 INC EAX(取消计数/状态)。配置来自外部"黑风叶方程式.mdb"。用户勾选4功能：跳跃攻击、火焰箭群攻、去掉升级祝贺、去掉移动攻击（是6开关中的4个，偏移↔功能映射未确认）。
- 实现计划：火焰箭群攻用户明确说"根本没实现"（纠正 multitarget.cpp 已落地记忆），需用特征码重做；其余3个为绕过检查类应对应 JMP 型 patch。**严禁写死 RVA，遵守 GBK/ANSI+特征码 SOP**。偏移是 heifengye 目标 build 硬编码，与用户实跑客户端可能不同，必须特征码扫描等价函数。(ID: 20614500)

## 七、六戒（戒5/6，BP52/53）相关

### 1. 面板四维不生效根因与修法（2026-08-05 定案，kaentake/sixrings.cpp）(ID: 50085136)
- 【架构真相】角色面板四维的装备累加走 `CWvsContext::ValidateStat`(0xa0843c) → `sub_77EC9F`(0x77ec9f, 把装备属性累加到 this+11788) → `sub_77F4C9` → `CUIStat::ResetInfo`(刷新面板)。**get_real_equip(0x77E227) 只做 IsAbleToEquip 装备验证，累加器是局部的，不参与面板显示**——所以之前 patch get_real_equip 循环上限/GetItem shadow 都没用（图标能显示是因为 Draw shadow hook 走 get_real_equip 同链路，与面板累加是两条独立路径）。
- 【sub_77EC9F 结构】循环遍历装备数组（ebx=1..102，`cmp ebx,66h`），对槽位 52/53 无 bodyPart 限制（`jg loc_77EDFA` 直接累加），但数组项检查 `cmp [eax+4],0; jz 跳过`——原生数组 52/53 项空 → 跳过 → 四维不涨。修复 = 在 0x77EDEF 处 patch，ebx==52/53 时从 shadow ZRef 读。
- 【特征码（关键，曾写错导致 0 命中装不上）】正确特征码 `83 FB 33 8B 45 10 7F 03 8B 45 FC`（唯一命中 0x77EDEF：cmp ebx,33h / mov eax,[ebp+10h] / jg +3 / mov eax,[ebp-4]）。注意：native_path 移位指令必须和实际字节一致（+0x10/-0x4），原代码写的 +0x34/-0x50 全错；CodeCave 覆盖长度用 8（含 jg 完整指令）。安装成功日志：`[SixRings] sub_77EC9F ring-shadow cave @0x0077EDEF`。
- 【通用经验】排查"装备属性不生效"：先确认面板显示/属性累加的真实链路（看 ValidateStat 这类刷新总入口的调用链），别被"图标能显示/能穿"误导——图标/穿脱/验证和面板属性累加是不同代码路径。特征码写错时往往 native_path 移位指令也凭记忆写错，务必 get_bytes 读实际字节核对。

### 2. get_real_equip 循环上限扩展（后续替代方案，已落地 sixrings.cpp）(ID: 84624245)
- 【现象】接入六戒后，戒5(槽52)/戒6(槽53) 装备上去了，但角色面板不累加它们的属性。
- 【真根因（IDA 坐实 get_real_equip @0x77E227）】get_real_equip 是角色面板属性累加总入口。它遍历普通装备用的是 `CharacterData::GetItem(a1, v156, 1, v177)`，v177 从 -1 递减到 -51（循环计数 v163 从 1 到 51，循环条件 @0x77E48D `cmp [ebp-3Ch],33h; jge loc_77E39F`）。BP52/53 对应 bodyPart -52/-53，**不在 -1..-51 遍历范围内** → 永远不调 GetItem(-52/-53) → 属性不累加。本 build 的 get_real_equip 直接调 GetItem 取装备，**不读调用方栈数组**，单纯抬循环上限不溢出。
- 【修法（已落地 sixrings.cpp）】只把循环1 边界立即数 51(0x33) 改 53(0x35)：特征码 @0x77E48D：`83 7D C4 33 0F 8E 08 FF FF`（cmp [ebp-3Ch],33h; jge）→ Patch1(addr+3, 0x35)。GetItem/SetItem 的 addr cave 已能把 -52/-53 重定向到 DLL 影子 ZRef(bound 抬到 -53)，所以遍历到 -52/-53 时 GetItem 返回影子装备，属性自动累加。循环体对 v163=52/53 的跳过判断(30/38/14/20/48) 均不挡；0x77E411 边界 `cmp eax,33h; jl/jg` 对 52/53 走 jg 到累加（不过期检查），正确累加。不动 cash 循环2（独立判断 0x77E58B，不同特征码）。
- 【血泪教训·第一版失败（Sub77EC9F_ShadowTake）】曾试图在 sub_77EC9F 内部取数点(0x77EDFA) 做 code cave 把 v20==52/53 重定向到影子 ZRef。失败原因：①接回地址 kSub77EC9F_Back=0x77EE01 写错(应为特征码命中+5=0x77EDF4，且跳回 0x77EDEF 已是被 jmp 覆盖区会死循环)；②写死 RVA 违反 SOP。结果进游戏闪退。该方案已删除，改用更干净的 get_real_equip 循环上限扩展。
- 【SOP 补充】改 sixrings.cpp 前先探测真实编码：本文件头部注释区本就是 UTF-8 中文(历史混合)，replace_in_file 写中文会变成 UTF-8 引入新混合。修法：用 Python 字节级定位新增段落(找 `// ============ 面板属性累加` UTF-8 起始到 `\n}\n`)，整体 utf-8 decode → gbk encode → 原子 os.replace，校验 MY_NEW_SEGMENT_GBK_OK + bare_lf=0。

### 3. 双击背包戒指"强制替换1号位"根因与修法（2026-08-06 定案，kaentake/sixrings.cpp）(ID: 64542276)
- 【现象】穿戴1个戒指时双击背包新戒指，客户端找空槽逻辑(CDraggableItem::OnDoubleClicked @0x4EFD25)遍历 bodyParts 找第一个"空槽"再 WearEquipItem，但永远选中 1号位(bodyPart12)替换。
- 【真根因·原生代码错位】0x4F0B72 的槽位占用检查 `cmp [esi+edx*8+28Bh],0` 有两个错：①esi=var_1C 不是 CharacterData（OnDoubleClicked 里 var_1C 被赋成物品ID等，0x4F03B5 mov var_1C,GetData结果）；②偏移 0x28B 比 GetItem 装备数组正确起点 0xEB 错位 52*8=0x1A0。GetItem(CD,1,-N) 读 `CD - 8*(-N) + 235` = `CD+8N+0xEB`（GetItem_ExtraRingAddr_cave 的 mov ecx,[ecx+0xEB] 已证实）。所以戒指槽(12/13/15/16/52/53)的检查地址全落在"无效槽"区→全判空→用 bodyParts[0]=12→强制替换1号。单槽装备(帽子 edi=1)因 `cmp edi,1;jle` 不遍历所以"正常"，多槽装备(戒指/脸饰 17,51)全中招。
- 【修法】改 site2(DblClick_OccBp53_cave @sixrings.cpp) native_occ：用 GetRingCharData()（CWvsContext单例 @0xBE7918 → CharacterData @+0x20B8，偏移同 beautyshop.cpp kOff_CharacterDataInCtx）取真 CD，检查 `[CD + bodyPart*8 + 0xEB]`（GetItem 数组槽占用）。push eax/ecx/edx 保存现场→call GetRingCharData→test eax(CD null则判空兜底)→mov esi,CD→mov ecx,edx; shl ecx,3→cmp [esi+ecx+0xEB],0→空则 kDblOccSkip(0x4F0B89 用此槽) 非空则 kDblOccNative(0x4F0B7A 继续)。52/53 仍走 ShadowZRefForBp 影子检查。效果：双击按 {12,13,15,16,52,53} 顺序找第一个空槽（1号满去2号...），脸饰等多槽装备也正确。
- 【关键地址】CD=*(void**)(*(void**)0x00BE7918 + 0x20B8)；GetItem 数组起点 CD+0xEB（负槽-N 在 CD+8N+0xEB）；bodyPart 12/13/15/16/52/53 ↔ 负槽 -12/-13/-15/-16/-52/-53。全满时走 site3(DblClick_RingFullRotate_cave) 轮转替换（保留）。

### 4. 装备窗槽位坐标表 0xBE2580 完整结构（侦察参考，落地须特征码不写死 RVA）(ID: 65381600)
- 【0xBE2580 本体】数据段起始，是 POINT 数组：每元素 8 字节 = {x:DWORD(小端), y:DWORD}，按 bodyPart 索引（idx 0 对应 bp1）。元素示例：[0]=(0x26,0x23)=38,35; [1]=(38,68); [2]=(71,101); [3]=(137,101)... 全为 v83 装备窗 800x600 布局坐标。长度约 52 个有效 POINT（bp1..~51），之后填 0 直到约 0xBE2708，再接零散结构(0xBE2738 dd 190h / RECT 等，属 CUIEventAlarm 等其他 UI)。配套表 0xBE23F0：同结构 POINT 数组，元素值整体更靠左上。两表由 sub_7FF006 内 [esi](角色性别标志, 来自 CWvsContext) 选：非0→0xBE2580(男)，0→0xBE23F0(女)。即男/女装备窗坐标表。
- 【访问链路】sub_7FF006(0x7ff006)：eax=arg_4-1(bodyPart 1-based)；if([esi]!=0) ecx=0BE2580h[eax*8] else ecx=0BE23F0h[eax*8]；取 [ecx](x), [ecx+4](y)；末尾调 sub_7FF071 → IWzCanvas::Draw([eax+8Ch], 0x40FF0000, 0x20,0x20, x,y) 把 32x32 图标画到(x,y)。sub_7FEC81(0x7fec81)：CUIEquip 的 CWnd::Draw override（vtable 位于 0xb38a14 处存 0x007fec81）。逻辑：GetCharacterData → 主循环 for i in 0..50(51槽, ecx=[var_14]+0x5E8, cmp ecx,50 jl)：每槽调 sub_7FF006 取坐标画图标；按 itemId/100000==14 或 /10000==105(category) 走不同图标分支；loc_7FEE79 用 CompareFileTime 比对 [ecx-1A0h]/[ecx](FILETIME 装备到期) 画过期框；dword_BE78DC(全局开关)为真时走 GetSkillLevel 分支画熟练度/等级数字。
- 【关键符号】dword_BE7918 = CWvsContext 单例(所有UI经它 GetCharacterData)。dword_BE78DC = 全局开关(控制装备窗是否画技能等级)，被100+处共用。sub_7FF071(0x7ff071)：COM 封装，call [eax+8Ch] 即 IWzCanvas::Draw(__GUID_7600dc6c...)，参数(0x40FF0000, 0x20,0x20, x, y)。
- 【复用价值】要改装备窗加槽位，必须：①在 0xBE2580/0xBE23F0 两数组按对应性别追加 POINT(且数组后面要留空位，当前 bp51 后已填0但容量有限)；②改 sub_7FEC81 主循环上限(当前硬0..50)；③改 get_real_equip 栈数组。三者任一漏改都会错位或溢出。

### 5. 装备窗左上角"红框"根因与修法（2026-08-04 定案，kaentake/sixrings.cpp）(ID: 22388606)
- 【现象】打开装备窗，左上角有一个红色/图标占位框（约 32x32，紧贴左上角），"介入六戒后才有"，之前正常。
- 【真根因】红框不是 BP1 帽子格，而是 **BP51** 被绘制到 (0,0)。根因链：①`PatchEquipDrawLoop` 把装备窗绘制主循环 sub_7FEC81 的循环上限从 50 扩到 53（为了让戒5/6 的 BP52/53 能被绘制）。六戒前循环只到 BP50，BP51 不绘制所以没红框；六戒后 BP51 被"顺带"绘制。②BP51 是 112 类物品的辅助槽（`get_bodypart_from_item` case 'p' -> BP17+BP51），槽位有装备且触发 v45（过期/无效标志）。绘制主循环 `0x7FEE93` 处原生有 `cmp [ebp+8],0x33`（BP51 过期检查 -> v45=1）。③BP51 的 g_slotXY_M[50] = {0,0}（PatchRingSlotXYTables 用 DLL 表，BP51 不在六戒规划内所以坐标 0）-> sub_5D6458 画图标 + sub_7FF006 画红色(0x40FF0000) 都画到左上角 (0,0) -> 红框。
- 【修法（正确版）】改 patch 点到**绘制主循环入口 0x7FEE89**（`cmp [ebp+8],0x30; jle loc_7FEFA5`，特征码 `83 7D 08 30 0F 8E 12 01 00 00` 唯一）。cave：BP==51 时跳 LABEL_40 (0x7FEFA5) **完全跳过 BP51 绘制**（不画 sub_5D6458 图标 + sub_7FF006 红色）；其它 BP 还原原生继续。红框彻底消失，戒5/6（BP52/53）和其它槽位不受影响。
- 【血泪教训·第一版失败原因】曾在 0x7FEF8C（画红色 sub_7FF006 的入口）patch 只跳过 sub_7FF006，结果红框仍在——因为该入口在 **sub_5D6458（画图标）之后**，BP51 走 v45 分支时 sub_5D6458 已把图标画到 (0,0)，只跳 sub_7FF006 不够。**要隐藏某槽位的"框/图标"，必须在绘制主循环入口（sub_5D6458 之前）完全跳过该 BP，而不是在画红框入口只跳红色。**
- 【与皮肤幻化的关系】皮肤幻化（动漫帽子）走 CAvatar 渲染路径（itemeff.cpp 的 CAvatar__PrepareActionLayer_hook + GetCharacterImgEntry_hook），与装备窗 CUIEquip 绘制（sub_7FEC81）是两套独立系统。红框不影响皮肤幻化外观，修复红框也不影响皮肤幻化。
- 【编码注意】sixrings.cpp 是 GBK+CRLF，改文件用 Python 字节级脚本（decode gbk -> 替换 -> encode gbk -> 原子 os.replace），改完校验 valid_gbk + 纯 CRLF。

## 八、肩饰槽（Shoulder Slot）完整正确实现方法（依据帖子"Shoulder Slot in v83 (client kentakae)"，作者 Aufheben）

- 【硬约束·用户 2026-07-31 明确】即便侦察时验证 Angel.exe 同源、地址逐字节对上，落地代码也**绝对不能写死 RVA**——必须按项目 SOP 用特征码扫描定位后打补丁。
- 【侦察已验证·Angel.exe 同源，仅作特征码设计参考，不写死】7 个关键地址/字节：
  - 0x005C94A1 get_equip_data_path（idiv 0x2710 算 category）
  - 0x005C973A = 83 F8 72（cmp eax,114；改 114→115 放开 category 115 边界；立即数在 +2）
  - 0x00460358 is_correct_bodypart（switch 100–114/120+ → bodyPart，category 115 默认无效）
  - 0x004606A0...（同结构 switch）
  - 0x005D6458 DrawItemIconForSlot（视觉重定向肩饰图标到真实肩位 0x89,0x85）
  - 0x007FEC32 EquipHitTest（函数头 33 D2 B9 64 22，WriteJump 覆盖前5字节）
  - 0x0077F988 = 83 7D 0C EC（cmp [ebp+0Ch],0xEC；+3 处即 EC，改 EC→7F 让肩饰吃 ATT/MAGIC/DEF）
- 【开槽机制】槽位身份=bodyPart 编号；category=ItemID/10000。category 115 当前不在 is_correct_bodypart/get_bodypart_from_item 任何分支→无效。bodyPart 20(0x14) 在 v83 本就存在（category 192 机械师/Android 映射它），肩饰复用 20 号位、不改装备窗布局。
- 【服务端 Java 3 文件改动】EquipSlot.java：枚举加 SHOULDER("Sh", -20)（SADDLE 与 MEDAL 之间）；EquipType.java：类型加 SHOULDER(115)（id=115）；ItemInformationProvider.java：物品 ID 范围补 (itemId >= 1152000 && itemId < 1153000)。
- 【客户端注入器 4 hook + 新文件】Hook.h 声明 AttachShoulderSlotsFix/AttachIsCorrectBodyPartFix/AttachGetBodyPartFromItemFix/AttachShoulderDraw 并在 AttachClientHooks 挂接；stringpool.cpp 加 REPLACE_STRING(3810,"SHOULDER")；CMakeLists 编入 shoulderslots/iscorrectbodypart/getbodypartfromitem/shoulderdraw 四文件。shoulderslots.cpp：get_equip_data_path 的 cmp eax,114 → 115；iscorrectbodypart.cpp：detour is_correct_bodypart，category 115 → bodyPart 20；getbodypartfromitem.cpp：detour get_bodypart_from_item，category 115 → bodyPart 20；shoulderdraw.cpp：①WriteJump DrawItemIconForSlot 把肩饰图标从 Mob Equip 位重定向到真实肩位(0x89,0x85)；②WriteJump EquipHitTest 让悬停 tooltip 解析为 BodyPart 20。
- 【回复 3 坑·必处理】1. 属性不生效：普通肩饰只有 STR/DEX/INT/LUK 生效，其余(ATT/MAGIC/DEF等)不生效；绕法=做成 Cash 道具，或打 0x0077F988 补丁(cmp [ebp+0Ch],0xEC→0x7F，新文件 shoulders.cpp，AttachShoulderStatsFix/Patch1)。2. tooltip 位置 v2 修复：旧版肩饰 tooltip 显示在 Mob Equip 位；更新 EquipHitTest_ShoulderAsBodyPart20：旧遗留矩形(x 0x47–0x66, y 0xE9–0x108)强制返回"无槽位"避免重复 tooltip；新矩形(x 0x89–0xA8, y 0x65–0x84)才返回 BodyPart 20。3. 剩余属性补丁：新增 shoulders.cpp，kCombatStatFilter_imm=0x0077F988+3，Patch1(...,0x7F)。
- 【WZ】Accessory 文件夹加肩饰装备，ID 1152000–1153000，配 strings。
- 【落地顺序建议】服务端Java+WZ(数据/展示) → 客户端特征码定位4hook+视觉+属性补丁(全特征码SOP) → 实测。所有客户端地址动手前必须用 GetAddressByPattern 实测特征码唯一性。(ID: 43049896)

## 九、装备查看复选框（CCtrlCheckBox / equipview）最终实现（2026-08-06 定案，equipview.cpp + ctrlwnd.h）

### 崩溃根因·最终版（ID: 13006723 纠正版）
- 原始未修改插件 `D:\kaentake` 里【根本没有 CCtrlCheckBox 类】——src/wvs/ctrlwnd.h 只有 CCtrlWnd/CCtrlButton/CCtrlComboBox。之前会话在 F:\master 新增了 CCtrlCheckBox 及其 CREATEPARAM（含 ZXString<char> sDefault），才引入该崩溃。
- 崩溃机制精确说法：不是"指针被写坏"，而是【编译器为 ZXString<char> 成员自动生成析构】→ ~ZXString 实现是 if(_m_pStr) _Release(_GetData())（不认识游戏 ctor 0x46A2CF 设的 -1 特殊标记，-1≠0 就当真指针）→ _Release(-1-12=0xFFFFFFF3) → 访问未映射地址崩。而游戏自己的 dtor 0x46BA38 认识 -1 会跳过，安全。所以根因=编译器生成的 ~ZXString 对 -1 标记做了【错误/重复释放】。
- 修复：ctrlwnd.h 里 sDefault 改 char sDefaultRaw[4]（原始字节，编译器不再生成 ctor/dtor），~CREATEPARAM() 只显式调游戏 dtor 0x46BA38。ABI 不变（+4 处 4 字节），sizeof 仍 0x30。
- 对比参照：CCtrlButton::CREATEPARAM 也用 ZXString<wchar_t> sUOL，但全项目从不实例化它，所以从不出问题；若将来要实例化必须同样改原始字节。

### sub_4739BA 真实调用约定（曾误传 this 反复崩）
- thiscall：this(ecx)=槽位=CUIGameOpt+0x84（原生 lea ecx,[ebx+84h], ebx=OnCreate的this），栈参数 a2=checkbox 指针（原生 push eax），retn 4=callee 清理栈参数，call 后不可 add esp。函数把 槽位[1](parent+0x88) 设为 checkbox 并返回 this。绝不可把 checkbox 当 this 传（sub_473E31 会 Release pCheck+4=全局常量 off_AF1DA4 → 解引用只读段崩）。必须 inline asm：`push pCheck; mov ecx,pParent; add ecx,0x84; call`（C++ __thiscall/__stdcall 都表达不了 thiscall+retn4 混合）。

### CreateCtrl 用 vtable[8] 调
- checkbox 主 vtable=off_AF1DF0（ctor 0x46A367 设 [esi]），vtable[7]=0x4C1A83=Draw，vtable[8]=0x4C15B8=CreateCtrl(this,parent,id,x,y,&cp)。运行时从 `*(void***)pCheck` 读 vtable 再取 [8]，不依赖 C++ 虚表布局。注意 get_int MCP 读数据段有 bug（0xAF1DF0 读成 0x46A5E6 实为 0x46A3E6），要用 get_bytes。

### 创建序列
- ZAlloc(0x6C)→placement new CCtrlCheckBox()(调0x46A367)→sub_4739BA(槽位,cb)→vtable[8]CreateCtrl(cb,parent,1013,128,249,&cp)。已确认 step1-5 全通，崩在 cp 析构 double-free。
- 【调试手段】游戏目录 crash_veh.txt（Angel.exe 同目录）记录 VEH 崩溃 addr+module+RVA+target；Kaentake.dll Release 版无 PDB，用 capstone 按 RVA 反汇编 .text（.text vaddr=0x1000 rawptr=0x400）定位崩溃函数。(ID: 84501884)

## 十、装备 tooltip 属性显示两遍根因与修法（2026-08-06，kaentake/src/tooltip.cpp）

- 【根因】CUIToolTip::SetToolTip_Equip_Basic_hook(tooltip.cpp 135) 先调原生 SetToolTip_Equip_Basic(0x8ECA0C)（画一遍装备属性：分类/STR/DEX/INT/LUK/HP/MP/攻击/魔攻/物防/魔防/命中/回避/手技/速度/跳跃/击退/防滑/抗寒/升级次数，IDA 反编译确认），然后 SafeSetToolTipEquip→DoSetToolTipEquip(59-124) 又用中文标签把这套属性完整画了一遍（AddInfoEx"装备分类:"/PrintValueEx"力量:"等，PT_INC 显示潜能/强化括号值）→ 装备 tooltip 属性显示两遍。
- 【修复】SetToolTip_Equip_Basic_hook 不再调用原生 SetToolTip_Equip_Basic（注释掉 CUIToolTip::SetToolTip_Equip_Basic(this, pe)），只走 DoSetToolTipEquip 中文增强版（完整覆盖原生内容，含潜能括号值）。套装面板仍由 resolution.cpp MakeLayer_hook 在 tooltip 右侧绘制（DoSetToolTipEquip 116-123 只设 g_pSetData/g_nHoveredItemId/g_runtimeData）。
- 【关键】原生 SetToolTip_Equip_Basic(0x8ECA0C) 画的分类标签是 SP_5530_CATEGORY_（"分类:"），增强画"装备分类:"/"武器分类:"（更细）。增强 PT_INC 显示"魔力:+25(2+23)"（基础+潜能），原生 PrintValue 只显示单值。用户看到的"装备分类:戒指/魔力:+25"即增强版。DoSetToolTipEquip 不碰 tooltip 文本列表（不重复），MakeLayer_hook 的 DoMakeLayerPostProcess 只 BlitCanvas 一次原 canvas + 画套装面板（不重复装备属性）。
- 【验证链路】角色展示界面（双击他人 → CUIUserInfoDetail 窗）悬停装备 → userinfodetail.cpp 的 _CUIToolTip_Show(0x8F5B20) → CUIToolTip::ShowItemToolTip(0x8F5B20) → SetToolTip_Equip(0x8E8252)（callees 明确含 0x8ECA0C）→ SetToolTip_Equip_Basic(0x8ECA0C) ← 修复的 hook 挂载点。即"角色展示界面查看装备详情属性"正是该 hook 引入的两遍绘制。
- 【编码】tooltip.cpp 是 GBK(CRLF)，改文件用 Python 字节级（gbk decode→replace→gbk encode→原子 os.replace，校验 roundtrip）。注意原文件中文注释里 138 行用 ASCII 直引号"..."（非弯引号），匹配 old_str 要用 ASCII 引号。(ID: 93199839)

## 十一、伤害皮肤仓库（damageskin.cpp）交互逻辑

- 代码位置 `F:\master\kaentake\src\damageskin.cpp`：OnMouseButton(右键 ~1617、LBUTTONUP 的 APPLY ~1735、Purchase ~1770)、RefreshLists(~1161)、drawPage(~1458)、OnMouseWheel(~1853)。
- 【列表/分页】RefreshLists 用 std::set<int> seen 去重；默认皮肤 kDefaultDamageSkinId(208) 固定钉在"我的"列表 AND "商店"列表的 1 号位(m_vMyList/m_vShopList 各自 push_back(defId) 后 seen.insert)，目录/回退列表里同 id 经 seen.count 跳过。drawPage 数学(curPage=scroll/9+1, totalPages=(total+8)/9, kGridPerPage=9)正确；按钮翻页 next=±kGridPerPage 且判 next<size，跳页 (n-1)*9，均正确。
- 【关键·"跨页重复/页码不变"的真根因是滚轮 clamp 写错，不是去重】OnMouseWheel 旧 maxScroll=total-kGridPerPage 对"末页不满9格"算错(如 size=11→夹到2)，使滚轮只偏移2格→半页错位(看似8、9跑到第二页1、2)+页码卡1。已修正为 maxScroll=((total-1)/kGridPerPage)*kGridPerPage(末页整页对齐，与按钮边界一致)。
- 【商店区三个按钮对"已拥有"皮肤一律无效】商店区(右键/购买/APPLY)命中已拥有皮肤(g_vOwnedSkins 含该 id) → 三个按钮均不做任何操作(仅可选中+预览)。右键(~1617) owned → 仅 m_nShopSel/预览，不调 ConfirmBuy；APPLY(~1735) 第一分支(预览侧==1) owned → 直接 InvalidateRect+return；Purchase(~1770) owned → 不调 ConfirmBuy。商店区未拥有皮肤：三按钮都走 ConfirmBuy(targetId)(显示金币花费, CUtilDlg_YesNo 确认后才 Send_DamageSkinPurchase)。APPLY 对未拥有先弹"暂时没有获得这个皮肤，是否进行购买？"(是→ConfirmBuy)。
- 【我的区域(右侧/已拥有区)保持原逻辑】右键(kMyGrid)仅预览；APPLY：targetId==g_nDamageSkin(已装备)→无反应，否则 Send_DamageSkinApply+播 anvil。
- 对话框约定：CUtilDlg_YesNo 位于 0x00992BFD，返回 kYesNo_Yes=6 表"是"。ConfirmBuy 内置 alreadyOwned 守卫。(ID: 19209233)

## 十二、伤害统计（damage rank）相关

### 1. 鼠标输入方案（必须用 hook，禁止 CWnd 子类化）(ID: 27668314)
- 必须用 bypass.cpp 的 CWndMan::TranslateMessage_hook 调用 DamageRank_HandleMouseMessage()（该函数直接吃屏幕坐标，不创建任何 CWnd、不抢键盘焦点，内部用 IsScreenPointInside 做边界保护，对游戏原生 UI 透明）。
- 【致命教训·"字面 CWnd hit shell 子类化"已两次失败，禁止再用】
  - 失败时①（抢焦点）：CreateWnd 第 7 参数传 1(=bSetFocus)，shell 创建即夺走键盘焦点，导致 ESC/NPC 对话失效、须点一下游戏才恢复控制。
  - 失败时②（2026-07-29 实测）：命中矩形被钉死在 CreateWnd 首次调用时的原点——首次 Sync 时 m_posX/m_posY 往往仍为 0，而 MapleStory 的 CWnd 命中测试用的是 CWnd 自身 m_rc 而非 m_pLayer，SetHitRect 只改 m_pLayer/base+0x24/0x28 无法移动 m_rc。后果：shell 永久挡在左上/左侧，遮住左侧游戏按钮，且伤害统计窗口本体区域收不到点击。
  - 修复：回退到 hook 方案——bypass.cpp 恢复 DamageRank_HandleMouseMessage 调用；uiDamageRank.cpp 的 SyncDamageRankHitShell 改回空函数（不创建 CWnd 的禁用态）。
- 【现状】F12test.cpp 原本还有 CField::OnMouseButton/OnMouseMove/CWnd::OnMouseWheel 三个鼠标 hook（与 bypass 一并转发到 DamageRank_HandleMouseMessage），2026-07-29 回退时被移除，目前仅靠 bypass.cpp 的 TranslateMessage 层转发。若实测发现"在地图上点伤害统计无反应"或"悬停/拖拽不刷新"，才需补回 CField 层 hook（原代码已丢失，需凭 IDA 重建，地址/签名不确定）。

### 2. 角色名+伤害数字被白框盖住根因与修法（2026-07-29）(ID: 36531146)
- 【根因】uiDamageRank.cpp 里角色名/伤害原本做成 m_layer 的 overlay 子层(nameText/damageText, z=kLayerZ+30)，而 backgrndcenter 是 BlitCanvas 到 m_layer 主画布(纯白/不透明行底图)。WzGr2D 渲染时该主画布(base)把后面的 overlay 文字盖住，表现就是"白框挡住名字和数字"——且只有文字被盖、gauge 条正常。
- 【修法】把角色名/伤害改为直接在 DrawTiledBackground 里、backgrndcenter 平铺循环之后用 DrawOutlinedText 画到主画布 canvas 上（与背景同一画布、绘制顺序在后=绝对在最上层），彻底绕开 overlay 子层。同步删除 SyncPlayerGaugeLayers 里 nameText/damageText 的 CreateChildLayerFromCanvas/UpdateTextLayerCanvas/RelMove 动画代码，并补回被误删的 damageWidth 定义。gauge 条保留 overlay。
- 【验证点】所有滚动路径(Prev/Next/Thumb/滚轮/HandleTrackerPacket)都调 Redraw()→BuildCanvas→DrawTiledBackground，文字用 m_playerScrollOffset 重画，故滚动时文字随行正确跟随。
- 【SOP】改此文件用 Python 字节级脚本(先 decode('gbk') 归一 \r\n→\n 匹配，写回再 \n→\r\n，atomic os.replace，校验 valid_gbk)。禁用 replace_in_file 直接改(曾把 GBK 误转 UTF-8 触发 C2001/C2146)。备份在 F:\master\bak\kaentake_src_*。

### 3. 左侧 HUD 按钮（伤害皮肤/签到）「点不到」根因与修法（2026-07-29 定案）(ID: 34618093)
- 【根因】两按钮都是裸图层（z=-1073343500，位于所有原生窗口之下），点击靠 bypass.cpp 的 CWndMan::TranslateMessage_hook 转发 DamageSkinButton_HandleMouseMessage / CheckinButton_HandleMouseMessage 处理。其命中函数 DSBtn_HitTest / 签到 HitTest 里曾有一句守卫：`if (CWndMan::IsCursorOverNativeWnd()) return false;`。IsCursorOverNativeWnd() 用 GetCursorPosUI 取光标坐标再 GetHandlerFromPoint(pt.x,pt.y)，返回非 null 则按钮让出点击。但 GetHandlerFromPoint 对按钮所在的左侧/边缘区域会返回根/底层 CWnd（覆盖整屏 800x600），于是该守卫永远为 true→按钮永远被误判成「被原生窗口盖住」而 return false→点不到。
- 【佐证·对称性】伤害统计(damage rank)的命中逻辑没有这个守卫→它能点；伤害皮肤/签到有守卫→点不到。
- 【修法】直接删除两处 `if (CWndMan::IsCursorOverNativeWnd()) return false;` 及其上方注释。原生窗口本来就通过 hook 末尾的 CWndMan::TranslateMessage 正常收到点击，去掉守卫不破坏原生交互。
- 【注意】CWndMan::IsCursorOverNativeWnd / GetCursorPosUI / GetHandlerFromPoint（wndman.h，硬编码 0x009E311B / 0x009E42B2）因此变未使用，但它们是类内 static 成员不会触发未使用告警，保留无害，勿删以免误伤。以后排查「HUD 裸图层按钮点不到」优先看命中函数里有无 IsCursorOverNativeWnd 之类误判守卫（与伤害统计对照）。

## 十三、mobhptag.cpp（血条增强）(ID: 46991091)

- 含两个并存功能，均 hook CField::ShowMobHPTag(0x005336CA，已 IDA 确认=Angel 真实入口)：①绝对值 cur/max 白字（canvas 宽居中，cy=1）；②图标下方百分比（draw_text_by_image @0x0098812C 画 xx.x%，backgrnd 用 pCanvas->Copy(0,37,...) 垫底，绘于 (nRatioLeft,42)）。GetHeight_hook 经 PatchCall(0x00533AFD, sub_40B947 算层高那次调用) 把血条 layer 高度扩到"原生层高+16"给百分比留空间。
- 【关键·层高绝不能写死】0x00533AFD 调 sub_40B947(0x40B947) 返回 backgrnd 画布原生高度，该高度随分辨率变化（高分辨率下原生层高可能>54）。曾把 GetHeight_hook 写死 return 54，结果高分辨率下把原生更大层高裁成 54 → 血条被"截短"。现为 return s_fnGetHeight(pThis)+16（保留原生随分辨率高度，仅+16 预留百分比）。
- 【关键·全屏宽分辨率功能=PatchBossHPBar】resolution.cpp:826 调 PatchBossHPBar(nScreenWidth)（"keep boss HP bar aligned to screen width"），把背景层宽常量 800（CreateLayer 参数 uWidth=800-[ebp+var_44]）与血条宽常量 793（a3=793-[ebp+var_44]-backgrnd宽）改成 nScreenWidth/nScreenWidth-7，实现"血条随分辨率改变"。这是用户确认已有的、能用的功能，绝不可禁用。
- 【关键·正确特征码（已 IDA 实测唯一命中，2026-07-12 修过一次写错）】
  - 背景层宽 800：Angel 机器码 `mov eax,320h / sub eax,[ebp+var_44]` → 特征码 `B8 20 03 00 00 2B 45 BC`，命中 0x533b03，imm32 在 +1，Patch4(addr+1, nScreenWidth)。
  - 血条宽 793：Angel 机器码 `mov ecx,319h / sub ecx,[ebp+var_44]` → 特征码 `B9 19 03 00 00 2B 4D BC`，命中 0x534370，imm32 在 +1，Patch4(addr+1, nScreenWidth-7)。
  - 错误写法（曾导致血条变窄、全屏宽失效）：`FF 50 B8 ?? ?? ?? ?? 2B 45 BC`（开头多出 call [eax+B8h]）+ 偏移 +3；及 `DB 45 14 B9 ...` + 偏移 +4。
- Scan 走 GetAddressByPatternQuiet（传 NULL 扫主模块 Angel.exe），找不到特征码只 LOG_WARN 跳过、不弹框。

## 十四、高分辨率 UI 相关

### 1. 底部状态栏提示框垂直上移·真正根因（2026-07-22 定案，替代此前 SetCursorPos 误诊）(ID: 80629491)
- 【真根因】set_screen_resolution() 里 `g_nAdjustCenterY = (g_nScreenHeight - 600) / 2`。1024x768 是 4:3，本应原生铺满、无需居中，却算出 84。该值经 CWzGr2D__AdjustCenterY_hook(`nCenterY -= g_nAdjustCenterY`)、SetCursorVectorPos_hook(光标Y-=adjCY)、CMapLoadable__MakeGrid_hook 三处作用在【整个渲染场景】，把画面(含状态栏+提示框UI)整体上移 84px；而鼠标坐标不平移，于是提示框相对光标/状态栏上移 84px。800x600 时 adjCY=0→正常, 故「只有高分辨率才偏」。
- 【修法(已写入 F:/master/kaentake/src/resolution.cpp set_screen_resolution)】4:3 分辨率(宽*600==高*800, 含 800x600/1024x768)令 g_nAdjustCenterY=0, 原生铺满无偏移; 宽屏(16:9 等)保留 (H-600)/2 把 4:3 游戏区垂直居中。
- 【重要·此前误诊路径已撤销】SetCursorPos_hook 全屏分支写回逻辑光标(记忆92605792)对提示框无效(用户实测"没有变化"), 因为提示框位置依赖鼠标消息坐标 a2.Hi 而非逻辑光标。不要在 SetCursorPos/逻辑光标/提示框MakeLayer 上再加补丁。诊断用的 MakeLayer/OnMouseMove 日志块、MEMBER_HOOK、ATTACH_HOOK 均已清理移除。

### 2. 底部状态栏提示框垂直上移·先前的 SetCursorPos 修法（2026-07-22，已被上一条替代）(ID: 92605792)
- 【真正根因(已 IDA 坐实, 用户点破)】不是提示框定位逻辑，而是「滚轮/UI 光标飘移」修复里的 CInputSystem::SetCursorPos_hook(resolution.cpp) 全屏分支写错了。原版 SetCursorPos(0x59A887) 全屏分支会写回逻辑光标: `*(this+590)=clamp(x,0,800); *(this+591)=clamp(y,0,600);` 然后才 SetCursorVectorPos。之前的 hook 全屏分支只调了 SetCursorVectorPos_hook(物理坐标, 修精灵光标锁左半屏)，却跳过了这两行逻辑光标存储 -> 全屏下逻辑光标永远停在初始(0,0)。提示框 nTop=windowTop+a2.Hi-128 里的 a2.Hi 就是逻辑光标 Y，恒为0 -> 提示框被锁在顶部，表现即「垂直上移」。
- 【修法(已写入 resolution.cpp 的 SetCursorPos_hook 全屏分支)】全屏分支照原版写回逻辑光标，再单独用物理坐标驱动精灵：
  `*(reinterpret_cast<int*>(this)+590)=nLogX; *(reinterpret_cast<int*>(this)+591)=nLogY; SetCursorVectorPos_hook(nPhysX, nPhysY); return 1;`
  窗口分支(*(this+3)==0)不变, 直接 return SetCursorPos(this,x,y)。
- 【重要教训·不要走提示框路径】曾误在 CUIToolTip::MakeLayer_hook 加 nTop delta 修正、OnMouseMove 计数标记 g_nInStatusBarOnMouseMove，用户实测"毫无变化/仍偏"，已全部撤销。逻辑光标恢复正常后提示框自然正确，无需任何提示框侧补丁。

## 十五、动漫皮肤美容院 UI（beautyshop.cpp）

- issue 3：应用皮肤后整个槽位变金色、删除键与名称虽仍在但被盖住。用户 2026-07-20 明确说"没有想好优化方向，但先记录下来"。当前临时修复（在 F:/master/kaentake/src/beautyshop.cpp 的 CBeautyShop::Draw）：把原 DrawRectangle 整槽填充改成四边金色描边(2px)，且画在删除键/名称之前，使按钮与名称不再被遮挡。这只是 interim，最终样式（去掉高亮/换色/换位置）待用户决定。注意 beautyshop.cpp 曾因转码脚本清空为 0 字节，已从 pre-anime 备份 + anime 设计重建，临时文件 _bb_a/b/c.tmp 已删。(ID: 16582622)

---

## 附：通用调试手段

- **崩溃捕获**：游戏目录（Angel.exe 同目录）`crash_veh.txt`，由插件 system.cpp 的 CrashVectoredHandler 写入，格式 `[FATAL] VEH: ACCESS_VIOLATION addr=0xXXXX(module+RVA) target=0xXXXX`。
- **Kaentake.dll Release 无 PDB**：用 Python + capstone 按 RVA 反汇编 .text（.text vaddr=0x1000 rawptr=0x400）定位崩溃函数。
- **IDA MCP 注意**：`get_int` 读数据段有 bug（会读错地址/解析错基数），要用 `get_bytes` 读原始字节核对。
- **GetAddressByPattern 主模块**：扫主模块 EXE 必须传 NULL（用户跑的是 Angel.exe，不是 maplestory.exe）。
- **备份位置**：`F:\master\bak\kaentake_src_<时间戳>`（转码前整目录备份）、`F:\master\bak\kaentake_cleanup_*`（清理备份）。
