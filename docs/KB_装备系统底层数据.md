# BeiDou / Angel.exe 装备系统底层数据知识库

> **定位**：本文件是**数据反馈的真实记录**。它不为任何单一功能服务，仅沉淀 IDA 实测得到的原始事实与用户反馈，
> 作为后续多个功能（肩饰槽、多戒指、装备窗改造、属性系统改造等）可反复调用的基础数据弹药。
>
> **纪律**：
> 1. 本文只记录**实测坐实**的事实，每条尽量附验证方式（反编译 / 反汇编 / 字节读取 / 交叉印证）。
> 2. 推论与事实分区标注。凡标注 `[推论]` 的条目未经实测，不得直接当作依据落地。
> 3. **本文中的所有 RVA 仅供侦察对照，严禁写死进代码。** 落地一律用 `GetAddressByPattern` 特征码定位。
> 4. 被推翻的旧结论保留在「§9 勘误与假阳性」，防止重复踩坑。
>
> 最后更新：2026-08-02 · 数据来源：Angel.exe（IDA Pro MCP 实测）

---

## §0 术语与通用约定

| 术语 | 含义 |
|---|---|
| `bodyPart` (bp) | 装备槽身份编号，1-based。槽位身份**由 bp 决定**，不由 category 决定 |
| `category` | `itemId / 10000`。如 111xxxx → 111（戒指） |
| `slot` / `pos` | 负数表示已装备位。普通装备 `-bp`；Cash 装备 `-(100+bp)`；宠物 `-1000..-1003` |
| `ZRef<T>` | 8 字节智能指针。`[+0]` = 引用计数相关，`[+4]` = 对象指针。判空看 `[+4]` |
| `_ZtlSecureFuse` / `_ZtlSecureTear` | 加密字段读写。存储为「值 + 密钥」两份，**间距 8 字节** |
| 「扩展开关」 | `CWvsContext + 0x387C`，服务端 opcode 121 (0x79) 下发；镜像到 `CUIEquip + 0x5E8` |

---

## §1 坐标表（.data 段）

### 1.1 表清单（实测：字节读取）

| 地址 | 结构 | 内容 |
|---|---|---|
| `0xBE2240` | `POINT[4]` | `(6,55) (39,88) (72,55) (105,88)` — 宠物装备槽 1000..1003 |
| **`0xBE2260`** | `POINT[51]` | **表A / 真实数组基址**，idx 0..50 ↔ bodyPart 1..51 |
| `0xBE23F0` | = `0xBE2260 + 50*8` | **表B**，与表A逐字节相同 |
| `0xBE2580` | = `0xBE2260 + 100*8` | **表C**（扩展布局） |
| `0xBE2748` | `RECT[]` | **非装备窗**（sub_808FFB 家族 UI），已排除 |

`POINT` = `struct { int x; int y; }`，8 字节。

### 1.2 表A 实测样本

```
idx 0 = (38, 35)     bp 1  帽子
idx 1 = (38, 68)     bp 2
idx 2 = (71,101)     bp 3
idx 3 = (137,101)    bp 4
...
```

### 1.3 表C 与表A 的差异（实测逐元素比对）

- 前 23 个元素非零，`idx 23` 及之后**全为 0**
- `idx 3 / 9 / 10 / 11 / 12 / 14 / 15` 的 **x 坐标 +33**
- `idx 13 / 20 / 21 / 22` 内容被整体替换

> **关键事实**：早前「男/女双表」的推断被数据否定 —— 表A 与表B **逐字节相同**。
> 真正的二选一是 **表B（常规布局）vs 表C（扩展布局）**，由扩展开关切换。

### 1.4 容量边界（重要）

表C 起点 `0xBE2580`，其后 `idx 23+` 为 0 填充，一直延伸到约 `0xBE2708`，
再往后 `0xBE2738` 起是 `dd 190h` / RECT 等**其他 UI 的结构**。

> **可用空间结论**：坐标表尾部**没有安全的空闲追加区**。任何"在表尾追加 POINT"的方案都会
> 撞上相邻结构。新槽位坐标必须由 **hook 返回**（见 §3.3 `sub_7FEFEA`），不能靠扩表。

---

## §2 CharacterData 内存布局

### 2.1 布局总表（由 `GetItem` @ `0x4282F7` 公式反推，实测反编译）

| 区域 | 寻址公式 | 起点偏移 | 容量 |
|---|---|---|---|
| BasicStat 加密区 | `+0x33/0x39/0x41/0x49/0x51/0x59/0x9D`（值+密钥间距 8） | `+0x00` | — |
| **普通装备 ZRef[]** | `this + 8*|pos| + 235` | **`+0xF3`** | 52 |
| **Cash 装备 ZRef[]** | `this + 8*|pos| - 149` | **`+0x293`** | 52 |
| **装备到期 FILETIME[]** | 随 bp 递增，步长 8 | **`+0x2CF`** | 见 §2.3 |
| **宠物装备 ZRef[]** | `this + 8*|pos| - 6933` | **`+0x42B`** | 4 |
| 背包 type1 | — | `+0x44B` | 动态 |
| 背包 type2 | — | `+0x44F` | 动态 |
| 背包 type3 | — | `+0x453` | 动态 |
| 背包 type4 | — | `+0x457` | 动态 |
| 背包 type5 | — | `+0x45B` | 动态 |

### 2.2 GetItem 反编译原文（关键片段）

```c
int __thiscall CharacterData::GetItem(int this, int a2, signed int a3, int a4)
{
  if ( a3 >= 1 && a3 <= 5 ) {
    if ( a3 == 1 ) {
      if ( a4 < 0 ) {
        if ( -a4 >= 1000 && -a4 < 1004 ) {          // 宠物装备
          v5 = *(this - 8 * a4 - 6933);  goto LABEL_20;
        }
      }
      if ( !v4 && (a4 >= -51 || a4 < -100) ) {       // ★ 边界闸门
        v6 = *(this + 1099);                          // +0x44B 背包 type1
        if ( v6 != 0 ) v6 = *(v6 - 4);
        if ( a4 <= v6 - 1 && a4 >= -151 ) {
          if ( a4 < -100 ) { v5 = *(this - 8*a4 - 149); goto LABEL_20; }  // Cash
          if ( a4 < 0 )    { v5 = *(this - 8*a4 + 235); goto LABEL_20; }  // 普通
          ...
```

### 2.3 装备到期 FILETIME 数组 `+0x2CF`（本轮重点攻克）

**性质：数组，非单一字段。** 元素 8 字节（`FILETIME`），随 bodyPart 递增。

`sub_77EC9F` 反编译原文：

```c
lpFileTime1 = (a2 + 719);              // 719 = 0x2CF，a2 = CharacterData*，类型 FILETIME*
do {
  ...
  && (v20 != 51 || CompareFileTime(lpFileTime1, &FileTime2) >= 0)
  ...
  ++v97; ++v84; ++lpFileTime1;         // FILETIME* 自增 = +8 字节
} while ( v20 <= 102 );
```

`v20 == 51` 时已递增 50 次 → `0x2CF + 50*8 = 0x2CF + 0x190 = ` **`0x45F`**

**双路交叉印证**（`CUIEquip::Draw` @ `sub_7FEC81`）：

```c
v18 = CharacterData + 659;             // 659 = 0x293（Cash 数组起点）
v45 = (v49 == 51) && CompareFileTime(v18 + 60, &now) < 0;   // +60 = +0x3C
v18 += 8;                              // 步进 8
```

`v49 == 51` 时 `v18 = 0x293 + 50*8 = 0x423`，`+0x3C` → **`0x45F`**

> ✅ 两条独立代码路径算出**同一地址 `0x45F`**，`+0x2CF` 数组性质坐实。

---

## §3 装备窗渲染

### 3.1 `CUIEquip::Draw` = `sub_7FEC81`（虚表 `0xB389E8` 槽 11）

反编译核心循环（实测原文）：

```c
v18 = v45 + 659;                        // CharacterData + 0x293
v43 = v45 + 659;
do {
  if ( v49 != 14 && (v49 <= 20 || v49 > 48) ) {      // ★ 跳过 14 与 21..48
    v19 = *(v18 - 416);                 // -416 = -0x1A0 → +0xF3 普通装备
    v20 = *v18;                         // Cash 装备
    v45 = v49 == 51 && CompareFileTime((v18 + 60), &FileTime2) < 0;
    if ( v20 != 0 ) { v21 = v42;  v44 = *(v46 + v42) != 0; }   // Cash 优先
    else            { v21 = v46;  v20 = v19;  v44 = *v46 != 0; }
    ...
    v31 = *(sub_7FEFEA(v17, v49 - 1) + 4) + 32;      // ★ 坐标 y
    v30 = *sub_7FEFEA(v17, v49 - 1);                 // ★ 坐标 x
    sub_5D6458(...);                                  // 画图标
  }
LABEL_40:
  ++v49;  v46 += 2;  v18 = v43 + 8;  v43 += 8;
  v26 = *v17 == 0;
} while ( v49 <= !v26 + 50 );            // ★ 上界 = 50 或 51
```

### 3.2 循环控制（实测反汇编 `0x7FEFA5`）

```
7fefa5  mov ecx, [ebp+var_20]     ; Cash 游标（起点 +0x293）
7fefa8  inc [ebp+arg_0]           ; bodyPart++
7fefab  add [ebp+var_14], 8       ; 图标游标 +8
7fefb1  add ecx, 8                ; Cash 游标 +8
7fefb4  cmp [ebx], eax            ; ebx = CUIEquip+0x5E8（扩展开关）
7fefb9  setnz al
7fefbc  add eax, 32h              ; ★ 上界 = 50 + (开关?1:0)
7fefbf  cmp [ebp+arg_0], eax
7fefc2  jle loc_7FEE79
```

**`0x7FEFBC` 实测字节：`83 C0 32 39 45 08`** → `add eax,32h` 的立即数在 **`0x7FEFBE`**。

### 3.3 扩展开关的三重作用

`*(CUIEquip + 0x5E8)`（源自 `CWvsContext + 0x387C`，服务端 opcode 121 下发）：

| 开关 | 坐标表 | 窗口宽 | 循环上界 |
|---|---|---|---|
| `== 0` | 表B `0xBE23F0` | 175 | **50** |
| `!= 0` | 表C `0xBE2580` | 208 | **51** |

背景图由 `sub_7FE422` 依同一开关选 `SP_5183` / `SP_5184`。

> **bodyPart 51 = 第二吊坠（限时）** —— 是扩展开关唯一新增的槽位，且它是**唯一**做到期检查的槽。

### 3.4 坐标提供函数 `sub_7FEFEA`

签名：`Coord2D* __thiscall sub_7FEFEA(void* pCtx, int bpIndex)`，`bpIndex = bodyPart - 1`（0-based）。

> **这是新增槽位坐标的唯一正确注入点**（因 §1.4 坐标表无空闲尾部空间）。

### 3.5 跳过区间 `21..48` 的归属

`CUIEquip::Draw` 跳过 bp 14 与 21..48，因为这些是**宠物装备槽**，由 `CUIPetEquip` 处理：

- `CUIPetEquip::Draw` = `sub_801474`（虚表 `0xB38A70` 槽 11），遍历表A 51 元素
- `this + 0x5A0` 三态（0/1/2）切换宠物 1/2/3
- `sub_8011FA` 命中测试，三态映射 bp `{14,21..29,46}` / `{30..37,47}` / `{38..45,48}`

> **可用槽位结论**：bp 21..48 **已被宠物装备占用**，不可挪用。

---

## §4 属性累加 `sub_77EC9F`

### 4.1 签名与循环

`int __thiscall sub_77EC9F(BasicStat* this, CharacterData* a2, _DWORD* a3, FILETIME* a4, int a5, int a6, int a7, int a8, int a9)`

```c
lpFileTime1 = (a2 + 719);          // CharacterData + 0x2CF
v84 = a4 + 1;                      // 普通装备数组 +8（跳过 idx0）
v97 = (a5 - 400);                  // Cash 数组 -0x190
v20 = 1;
do {
  v21 = (v20 <= 51) ? v84 : v97;   // ★ bp<=51 走普通，>51 走 Cash
  if ( v21->dwHighDateTime != 0    // ZRef[+4] 非空
    && (v20 != 51 || CompareFileTime(lpFileTime1, &FileTime2) >= 0)   // bp51 到期检查
    && v20 != 30 && v20 != 38 && v20 != 31
    && v20 != 39 && v20 != 32 && v20 != 40 )      // ★ 跳过宠物本体位
  {
      累加 STR / DEX / INT / LUK / MaxHP / MaxMP
  }
  ++v97; ++v84; ++lpFileTime1;
  v82 = ++v20;
} while ( v20 <= 102 );            // ★ 边界 102
```

### 4.2 循环上界字节（实测）

**`0x77E48D` 实测字节：`83 7D C4 33 0F 8E 08 FF FF FF`**

→ `cmp [ebp+var_3C], 33h` 的立即数 `33h` 在 **`0x77E490`**，`jle` 在 `0x77E491`。
（此为 `get_real_equip` 内的 bp 1..51 循环，非 `sub_77EC9F` 的 102 边界，勿混淆）

### 4.3 属性字段偏移（源物品 `GW_ItemSlotEquip`）

| 属性 | 偏移（DWORD 索引） |
|---|---|
| STR | `v22 + 13` |
| INT | `v22 + 15` |
| DEX | `v22 + 17` |
| LUK | `v22 + 19` |
| MaxHP | `v22 + 21` |
| MaxMP | `v22 + 23` |

（皆为 `_ZtlSecureFuse<short>`，值与密钥间距 8）

### 4.4 HP/MP 上限

```c
if ( _ZtlSecureFuse<long>(this + 24, ...) > 30000 )   // 0x7530
    *(this + 26) = _ZtlSecureTear<long>(30000, this + 24);
```

**MaxHP / MaxMP 硬上限 = 30000**，百分比加成后钳制。

### 4.5 宠物循环为死代码

```c
v98 = (a2 - 7289);                 // FILETIME* 运算
v92 = -1000;
do {
  if ( *v35 != 0 && (v92 != 51 || CompareFileTime(v98, &FileTime2) >= 0) )
  ...
  --v98; --v92;
} while ( v92 > -1004 );
```

`v92` 从 -1000 递减，**恒不等于 51** → `CompareFileTime` 分支永不执行，是模板展开残留。

### 4.6 调用方（4 个）

`CCashShop::OnGiftMateInfoResult` / `GetOffEquipItem` / `WearEquipItem` / `ValidateStat`

---

## §5 容量常量 52（多点硬编码一致）

| 位置 | 证据 |
|---|---|
| `CWvsContext` 构造 `sub_A01CE5` | `push 34h; push 8` ×2 → 数组A `+0x30D0`[52]、数组B `+0x3270`[52]、数组C `+0x3410`[4] |
| `get_real_equip` `0x77E227` 三处调用方栈帧 | `0x1A0 = 416 = 52 × 8` |
| `GetSetItemEffect` `0x5D925D` | `int v15[52]`、`i < 52` |
| `get_equipped_from_item` `0x4E7CD0` | `anBodyPart[52]` |

> **⚠ 勘误**：旧记录称「104 个 ZRef 槽」有误 —— 是**每数组 52 个**，
> 普通 + Cash 两数组**合计** 104 个槽位。

> **扩容代价**：52 这个数字散布在 **6+ 个互不相邻的位置**（含 3 处调用方栈帧 `sub esp`
> 与全部 `lea` 偏移）。改任何一处而不同步其余 = 栈溢出 / 越界写。

---

## §6 category → bodyPart 映射

### 6.1 `is_correct_bodypart` @ `0x460358`

`bool __cdecl is_correct_bodypart(int itemId, int bodyPart, int gender)`

| category | bodyPart |
|---|---|
| 100 | 1（帽子） |
| 101 | 2 |
| 102 | 3 |
| 103 | 4 |
| 104 | 5 |
| 105 | 5（整套） |
| 106 | 6 |
| 107 | 7 |
| 108 | 8 |
| 109 | 9（盾） |
| 110 | 10（披风） |
| **111** | **12 / 13 / 15 / 16（戒指 ×4）** |
| 112 | 17 / 51（吊坠，51 需扩展开关） |
| 113 | 18 |
| 114 | 19 |
| **115** | **⛔ 无（落 default → 返回 0）** |
| 119 | 10 |
| 130–179 | 11（武器） |
| 180 | 14 / 30 / 38（宠物本体） |
| 181/182/183 | 宠物装备 |
| 192 | 20（机械师 Android） |

### 6.2 `get_bodypart_from_item` @ `0x4606A0`

`int __cdecl get_bodypart_from_item(int itemId, int gender, int* pOutSlots, int maxSlots)`

与前者同构，写 `pOutSlots[]` 并返回槽数：

- category **111（戒指）→ 返回 4**，写 `pOutSlots[0..3] = {12, 13, 15, 16}`
- category 112（吊坠）→ 返回 2
- category 180/181/182/183 → 返回 3

> **已知客户端 BUG**：`case 1812007` 跳过 `a3[2]` 直接写 `a3[3]`。

### 6.3 default 分支逻辑

两函数 default 均为：`v4/10 ∈ {13,14,16,17}` 才有效，否则返回 0。
category 115（肩饰）`115/10 = 11` ∉ 集合 → **无效**。

---

## §7 装备条件校验 `IsAbleToEquip` @ `0x4F2CEE`

`EQUIPITEM` 需求字段偏移（值与密钥间距 8）：

| 字段 | 偏移 |
|---|---|
| reqSTR | +24 |
| reqINT | +36 |
| reqDEX | +48 |
| reqLUK | +60 |
| reqPOP | +72 |
| reqJob | +84 |
| reqLevel | +96 |

- 职业掩码：`v13 = job % 1000 / 100`
- 性别 `2` = 通用
- `v13 == 8 || v13 == 9` → 绕过职业校验
- 宠物装备（`is_correct_bodypart(item, 14, gender)`）用**宠物等级**替换角色等级

---

## §8 其他已坐实事实

| 项 | 事实 |
|---|---|
| `CWvsContext` 单例 | `dword_BE7918` |
| 装备窗技能等级开关 | `dword_BE78DC`（被 100+ 处共用，勿动） |
| 图标绘制 | `sub_5D6458`（10 参数） |
| 取当前时间 | `sub_7B8F35()` → 返回 `FILETIME` |
| 装备窗背景选择 | `sub_7FE422`，依 `this+0x5E8` 选 SP_5183 / SP_5184 |
| SP_5183/5184 文本 | exe 内无字符串，WZ 运行时加载 —— **数据边界，无法再挖** |
| `get_equipped_from_item` `0x4E7CD0` | `anBodyPart[52]`，用 `GetItem(type=1, pos=-bodyPart)` 反查 |
| `sub_7FD6F3` / `sub_7FDD0D` | 使用 `0xBE2240` 4 元素宠物表 |

---

## §9 勘误与假阳性（防重复踩坑）

### 9.1 已推翻的结论

| 旧结论 | 实测真相 |
|---|---|
| `0xBE2580` / `0xBE23F0` 是「男/女双表」 | ❌ 表A 与表B **逐字节相同**；真正区分是「常规 vs 扩展」布局 |
| `0xBE2580` 是数组基址 | ❌ 真实基址是 `0xBE2260`，`0xBE2580` = 基址 + 100 元素 |
| 每装备数组 104 个 ZRef 槽 | ❌ 每数组 **52** 个；普通 + Cash 合计 104 |
| `CharacterData + 0x2CF` 是 bp51 单一到期字段 | ❌ 是**数组**（`++lpFileTime1` 每轮 +8）；bp51 时游标为 `+0x45F` |
| `0xBE2748` 是 POINT 数组 | ❌ 是 RECT 数组，属 `sub_808FFB` 家族 UI |

### 9.2 假阳性字节（搜索立即数时必排除）

| 地址 | 字节 | 真相 |
|---|---|---|
| `0x44A7D3` | `CF 02 00 00` | 实为 `E8 CF 02 00 00` = `call rel32` 位移。`sub_44A7A2` 是 CRT 静态初始化器链（`byte_BF6AD0` 一次性标志），与 CharacterData 无关 |
| `0x893E2C` | `CF 02 00 00` | 同上，`call` 位移 |

> **方法论教训**：读汇编 `lea eax,[edi+2CFh]` 时若漏看循环内的 `++lpFileTime1`，
> 会把**数组基址**误判为**固定字段**。凡涉及循环内指针，必须确认是否有自增。

---

## §10 关键地址速查（⚠ 仅供侦察对照，严禁写死）

| 符号 | RVA | 说明 |
|---|---|---|
| `CharacterData::GetItem` | `0x4282F7` | 槽位寻址总入口 |
| `is_correct_bodypart` | `0x460358` | category → bp 校验 |
| `get_bodypart_from_item` | `0x4606A0` | category → bp 列表 |
| `get_real_equip` | `0x77E227` | 装备快照收集 |
| `sub_77EC9F` | `0x77EC9F` | 属性累加 |
| `IsAbleToEquip` | `0x4F2CEE` | 装备条件校验 |
| `CUIEquip::Draw` | `0x7FEC81` | 装备窗绘制（虚表 `0xB389E8` 槽 11） |
| `sub_7FEFEA` | `0x7FEFEA` | 槽位坐标提供 |
| `CUIPetEquip::Draw` | `0x801474` | 宠物窗绘制（虚表 `0xB38A70` 槽 11） |
| `sub_8011FA` | `0x8011FA` | 宠物窗命中测试 |
| `sub_5D6458` | `0x5D6458` | 图标绘制 |
| `sub_7B8F35` | `0x7B8F35` | 取当前 FILETIME |
| `GetSetItemEffect` | `0x5D925D` | 套装效果 |
| `get_equipped_from_item` | `0x4E7CD0` | 反查已装备 |
| `CWvsContext` 构造 | `0xA01CE5` | 三数组初始化 |

### 关键偏移速查

| 偏移 | 归属 | 含义 |
|---|---|---|
| `+0xF3` | CharacterData | 普通装备 ZRef[52] |
| `+0x293` | CharacterData | Cash 装备 ZRef[52] |
| `+0x2CF` | CharacterData | 装备到期 FILETIME[] |
| `+0x42B` | CharacterData | 宠物装备 ZRef[4] |
| `+0x44B` | CharacterData | 背包 type1 |
| `+0x45F` | CharacterData | bp51 到期时间（= `0x2CF + 50*8`） |
| `+0x30D0` | CWvsContext | 装备数组 A[52] |
| `+0x3270` | CWvsContext | 装备数组 B[52] |
| `+0x3410` | CWvsContext | 宠物数组 C[4] |
| `+0x387C` | CWvsContext | 扩展开关（opcode 121） |
| `+0x5E8` | CUIEquip | 扩展开关镜像 |
| `+0x5A0` | CUIPetEquip | 宠物页三态 |

---

## §11 落地约束（项目 SOP，适用于所有基于本 KB 的功能）

1. **严禁写死 RVA。** IDA 的 IDB build 与用户实跑 exe 可能不一致，写死地址会指向虚空。
   一律 `GetAddressByPattern` / `GetAddressByPatternQuiet` 特征码定位。
2. **主模块传 NULL。** `GetAddressByPattern(NULL, pattern)` 才是当前进程 EXE；
   传 `"maplestory.exe"` 在 Angel.exe 上返回 NULL → hook 静默失效。
3. **patch 前必做 sanity-check**，打印实际 Dump 字节，区分「地址错」vs「逻辑错」。
4. **职责边界**：面板 / 属性加成一律服务端算好下发；客户端只管命中、路由、渲染形态。
5. **源码编码 GBK(ANSI)**，中文注释，编辑前先探测真实编码，写回用原子替换并校验 `valid_gbk=True`。
6. **编译由用户手动执行**，AI 不调用任何构建命令。

---

## §12 用户反馈记录

| 日期 | 反馈 |
|---|---|
| 2026-08-02 | 「全部深挖 先不要下任何结论 只看数据的真实反馈」 |
| 2026-08-02 | 「继续挖 不用问我，挖到你任何东西都挖不出来位置」 |
| 2026-07-31 | 即便侦察验证 Angel.exe 同源、地址逐字节对上，落地也**绝对不能写死 RVA** |

---

## §13 侦察完成度声明

所有偏移、容量、映射、循环边界均已**双路或多路交叉验证闭合**。
最后一个悬空点 `CharacterData + 0x2CF` 已解决（并纠正了漏看 `++lpFileTime1` 导致的误判）。

**已知数据边界（无法再挖）**：
- SP_5183 / SP_5184 字符串内容 —— 在 WZ 中运行时加载，exe 内不存在
- 表C `idx 23+` 全零区的原设计意图 —— 无代码引用，无法反推

无剩余未解数据点。
