# FactorySave AUR1 存档格式（S4）

> 本文件是 `Source/FactorySave/Core/` 的格式与迁移契约。实现是纯 C++20，不 include 任何
> Unreal 头文件；机器/传送带/科技/统计直接使用 S3 `WorldSnapshot`，区块地形直接使用 S2
> `TileDiff`，玩家容器由 S5 游戏层填充。
>
> - 当前写出版本：`SaveVersion = 5`（C1 地形可编辑；本文档 §1–§7 里写 v2/v3 的地方是历史
>   版本说明，块布局以 `SaveFormat.h` 为准）
> - 兼容读入版本：`1`、`2`、`3`、`4`、`5`（v1/v2/v3/v4 只在内存中逐级向上迁移，不重写原文件）
> - v3 起物流是管道（`Pipes` 块），旧 `Belts` 块读档时映射成等效管道
> - v5 新增 `TerrainEdits` 块（C1 地形高度覆盖层，见 §8）；地表数据版本
>   `CurrentTerrainDataVersion = 8`，所以 v8/v9 档读入**不重建地表**
> - 文件头 magic：`AUR1`（4 字节 ASCII）
> - 校验：CRC-32/IEEE（反射多项式 `0xEDB88320`，初值与结果均 XOR `0xFFFFFFFF`）
> - 字节序：全部 Little-Endian；不写裸结构体内存，逐字段显式序列化

---

## 1. 文件总体布局（v2）

```text
+------------------------------+
| Header (56 B, 自身 CRC)      |
+------------------------------+
| Block (20 B 头 + 负载)       |  DataDictionary
| Block                        |  Metadata
| Block                        |  World
| Block                        |  Machines
| Block                        |  Belts       （v3 起 0 条或迁移前旧档）
| Block                        |  Pipes       （v3 新增：管道节点 + 边）
| Block                        |  Chunks
| Block                        |  Player
| End Block (20 B, 无负载)     |  Type = 0xFFFFFFFF
+------------------------------+
```

- `BlockCount`（文件头）包含 End 块；读档要求解析出的块数 + 1 == `BlockCount`。
- End 之后不允许有任何字节；否则 `ReadContainer` 报 `trailing bytes`。
- 已知块类型不允许重复；未知块类型在 CRC 校验后跳过（前向兼容），读档器不解释。
- 每块独立 CRC；读档先验证 CRC 再解 RLE，坏块不会进入解析器。

常量（`SaveFormat.h`）：

| 名称 | 值 | 说明 |
|---|---:|---|
| `SaveVersionV1` | 1 | S4 之前的旧原型 |
| `CurrentSaveVersion` | 2 | 当前写出版本 |
| `CurrentSaveBuildNumber` | 1 | Build 号；S5 接构建系统后可替换 |
| `CurrentWorldGenVersion` | 2 | S2.1 地形原型算法；直接引用 `World::WorldGen::WorldGenVersion` |
| `MaxSaveFileBytes` | 512 MiB | 读文件硬上限 |
| `MaxBlockPayloadBytes` | 128 MiB | 单块解压后硬上限 |
| `MaxSaveBlocks` | 4096 | 块数硬上限 |
| `MaxEntitySlots` | 100000 | 机器/传送带槽位上限 |
| `MaxMachineRecords` / `MaxBeltRecords` | 100000 | 存活记录上限 |
| `MaxChunkRecords` | 262144 | 区块记录上限 |
| `MaxPlayerSlots` | 18 | 背包格 |
| `MaxPlayerHealth` / `MaxPlayerPower` | 3 / 100 | 玩家生命/电量上限 |

---

## 2. 文件头

### 2.1 v2（当前，56 字节）

| 偏移 | 大小 | 字段 | 说明 |
|---:|---:|---|---|
| 0 | 4 | `Magic` | `"AUR1"` |
| 4 | 2 | `SaveVersion` | `2` |
| 6 | 2 | `HeaderSize` | `56` |
| 8 | 4 | `SimApiVersion` | 必须等于 S3 `SimApiVersion`（v3 起 = 2；v2 文件写 1，迁移升 2） |
| 12 | 4 | `DataSchemaVersion` | S1 `DataSchemaVersion`（当前 1） |
| 16 | 4 | `WorldGenVersion` | 写 `CurrentWorldGenVersion` |
| 20 | 4 | `SaveFlags` | bit0 = 文件中至少有一个 RLE 块 |
| 24 | 4 | `Seed` | 世界种子 |
| 28 | 8 | `Tick` | 存档时的模拟 tick |
| 36 | 8 | `PlaytimeSeconds` | 游戏时长（秒） |
| 44 | 4 | `BuildNumber` | 构建号 |
| 48 | 4 | `BlockCount` | 含 End 块 |
| 52 | 4 | `HeaderCRC` | 前 52 字节的 CRC-32 |

### 2.2 v1（只读，44 字节）

| 偏移 | 大小 | 字段 |
|---:|---:|---|
| 0 | 4 | `Magic` |
| 4 | 2 | `SaveVersion = 1` |
| 6 | 2 | `HeaderSize = 44` |
| 8 | 4 | `DataSchemaVersion` |
| 12 | 4 | `BuildNumber` |
| 16 | 4 | `Seed` |
| 20 | 8 | `Tick` |
| 28 | 8 | `PlaytimeSeconds` |
| 36 | 4 | `BlockCount` |
| 40 | 4 | `HeaderCRC`（前 40 字节） |

v1 没有 `SimApiVersion`、`WorldGenVersion`、`SaveFlags`。读入时由迁移函数补：
`SimApiVersion = 1`、`WorldGenVersion = 0`（未知/旧地形）。

### 2.3 块头（20 字节）

| 偏移 | 大小 | 字段 | 说明 |
|---:|---:|---|---|
| 0 | 4 | `Type` | 见下表 |
| 4 | 2 | `FormatVersion` | 当前 1 |
| 6 | 2 | `Flags` | bit0 = 负载是 RLE 压缩后的字节 |
| 8 | 4 | `UncompressedSize` | 解压后大小 |
| 12 | 4 | `StoredSize` | 落盘大小 |
| 16 | 4 | `PayloadCRC` | **落盘字节**（压缩后）的 CRC-32 |
| 20 | `StoredSize` | `Payload` | 可能被 RLE 压缩 |

| Type | 名称 | 必需 |
|---:|---|---|
| 1 | `DataDictionary` | v2 必需；v1 禁止出现 |
| 2 | `Metadata` | 必需 |
| 3 | `World` | 必需 |
| 4 | `Machines` | 必需（可为 0 条记录） |
| 5 | `Belts` | v3 起仅遗留/迁移用（新档 0 条）；v1/v2 必需 |
| 8 | `Pipes` | v3 必需（可为 0 条记录，旧 Belt 迁移后非空） |
| 6 | `Chunks` | 必需（可为 0 个区块） |
| 7 | `Player` | 必需 |
| `0xFFFFFFFF` | `End` | 必需，自动追加 |

---

## 3. RLE（仅块负载）

`RleCodec` 是 PackBits 风格：

```text
control 0x00..0x7F : 后面跟 (control + 1) 个原样字节（1..128）
control 0x80..0xFF : 后面跟 1 个字节，重复 ((control & 0x7F) + 3) 次（3..130）
```

- 写档时如果压缩后**严格更小**才使用 RLE，并置 `Flags.bit0`；否则存原样。
- 读档严格要求：输入被恰好消费、输出长度 == `UncompressedSize`。
- 区块内部不再套一层本 RLE：S2 `TileDiff` 已有自己的 4096 值 RLE。

---

## 4. 块负载

### 4.1 DataDictionary（v2）

```text
u16 itemCount;      itemCount    × (u16 byteLen + UTF-8 key)
u16 machineCount;   machineCount × (u16 byteLen + UTF-8 key)
u16 recipeCount;    recipeCount  × (u16 byteLen + UTF-8 key)
u16 techCount;      techCount    × (u16 byteLen + UTF-8 key)
```

- Key 来自 S1 生成表 `Data::*Def::Key`（稳定字符串），不是 JSON 数组下标。
- 文件内所有 `DefId/RecipeId/ItemId/TechId` 都是**本字典下标**。
- 读档时按 Key 查回当前编译进程序的 `Data::*Def::Id`；任何 Key 找不到就拒绝整份存档，
  不会静默丢弃机器。
- 写档时按 Key 反查；同一个 Key 重复、Key 缺失、当前 ID 重复都会报错。
- 这正是「数据表顺序变化不得让旧存档错位」的实现：
  `SaveWriter` 可传入自定义顺序的字典（测试 `save.dictionary_reorder` 用倒序验证），
  记录写的是字典下标，读档按 Key 重映射。

### 4.2 Metadata

```text
u16 buildNameLen + UTF-8 buildName
u16 saveNameLen  + UTF-8 saveName
u64 createdUnixSeconds
```

### 4.3 World（v2）

```text
u64 Tick
u32 Seed
u64 RngState
u32 TechPoints
u16 CurrentTech        // 字典下标或 0xFFFF
u16 TechCount          // == 字典 techCount
u8  TechBits[ceil(TechCount / 8)]  // bit i = 字典第 i 个科技已研究
u64 ItemsProduced
u64 ItemsConsumed
u64 BeltTransfers
u64 PipeTransfers   // v3 新增；v2 文件没有
u64 CommandsApplied
u64 CommandsRejected
u64 SnapshotChecksum   // 仅供调试/回归，读档不做强校验
```

v1 相同，但少了 `CommandsApplied / CommandsRejected`，迁移补 0。

`SimStats.MachineCount/BeltCount/BeltItemCount`、`PowerSummary` 不落盘，由
`SimWorld::ApplySnapshot` 重算；`StepAccumulatorUs`、命令队列、事件、地块索引、
`BeltTickOrder` 等瞬态一律不写。

### 4.4 Machines（v2）

```text
u32 SlotCount      // 机器 vector 长度（含尾部空槽）
u32 RecordCount    // 存活机器数
record × RecordCount:
  u32 Slot
  u16 DefId        // 字典下标
  u16 RecipeId     // 字典下标或 0xFFFF
  i32 X, i32 Y     // 全局地块坐标（脚点）
  u8  Rotation     // 0..3
  u8  Status       // MachineStatus 0..8
  u8  SupplyPercent// 0..100
  u8  InputCount   // 0..4
  u8  OutputCount  // 0..4
  u8  StorageCount // 0..32
  u8  SwingPhase   // 0..2
  u8  SwingProgress
  u8  bFuelActive  // 0/1
  u8  Reserved     // 必须 0
  u16 OutputItemId // 采矿机产物；字典下标或 0xFFFF
  u16 HeldItem     // 机械臂手持；字典下标或 0xFFFF
  u16 HeldCount
  i32 Progress
  i32 Duration
  i32 FuelTicks
  InputCount  × (u16 item, u16 count)
  OutputCount × (u16 item, u16 count)
  StorageCount× (u16 item, u16 count)
```

固定 44 字节 + 4 字节/物品栈。**只写存活机器**；`SlotCount` 保留尾部空槽，
读档后 vector 长度与原世界一致，`EntityId` 不漂移。

v1 记录（无 `SlotCount`，无 `SwingProgress/bFuelActive/Reserved`）：

```text
u32 RecordCount
record:
  u32 Slot
  u16 DefId, u16 RecipeId          // 直接 S1 ID，不是字典下标
  i32 X, i32 Y
  u8  Rotation, Status, SupplyPercent, InputCount, OutputCount, StorageCount, SwingPhase
  u16 OutputItemId, HeldItem, HeldCount
  i32 Progress, Duration, FuelTicks
  stacks ...
```

固定 41 字节 + 4 字节/物品栈。v1 丢失尾部空槽（老格式限制）。

### 4.5 Belts（v2）

```text
u32 SlotCount
u32 RecordCount
record × RecordCount:
  u32 Slot
  i32 X, i32 Y
  u8  Direction   // 0..3
  u8  Tier        // 1..3
  u8  Count       // 0..4
  u8  Reserved    // 必须 0
  Count × (u16 item 字典下标, u16 Progress 0..1000)
```

固定 16 字节 + 4 字节/物品。`SpeedPerSecond/ProgressPerTick` 由 Tier 重算，不落盘。
v1 无 `SlotCount`，其余相同；同样丢失尾部空槽。

### 4.5b Pipes（v3，S13.3）

```text
u32 NodeSlotCount      // 管道节点 vector 长度（含尾部空槽）
u32 NodeRecordCount    // 存活节点数
record × NodeRecordCount:   // 固定 26 字节
  u32 Slot
  u16 DefId            // 字典下标（必须是 kind=pipe：pipe_t1/2/3 或 pipe_pump）
  i32 X, i32 Y
  u8  Rotation         // 0..3 流向
  u8  Tier             // 1..3（读档按 DefId 重算，写档带上是校验用）
  u8  Kind             // 0=joint 1=machine_port 2=pump（读档按拓扑重算）
  u8  Reserved         // 必须 0
  u16 Count            // 节点缓冲件数（0..4；泵 0..8）
  u16 ItemId           // 字典下标或 0xFFFF；Count=0 时必须 0xFFFF
  u16 FlowPerSecond    // 10/20/40（读档按 DefId 重算）
  u16 Reserved2        // 必须 0
u32 EdgeCount
record × EdgeCount:     // 固定 12 字节
  u32 From, u32 To     // 节点槽位
  u16 FlowPerSecond
  u16 Reserved         // 必须 0
```

- 管道只保存 **节点缓冲件数**，不保存逐件物品位置；物品也不再有渲染实例。
- `Edges` 由节点朝向 + 地块索引推导（读档时重算并与文件里的记录逐条比对，防止坏档改拓扑）。
- 旧存档的 `Belts` 块在 `SaveVersion 2 → 3` 迁移里按 tier 映射成 `pipe_t1/2/3` 节点：
  位置/朝向/件数搬进节点缓冲（容量 4，混合物品时取带尾最前一件的类型），随后清空 `Belts`。
- 运行期 `SimWorld` 仍接受内存里的遗留 `Belt`（旧测试/旧对照实验），但新存档不再产生传送带实体。

### 4.6 Chunks（v2）

```text
u32 Count
record × Count:
  i32 ChunkX
  i32 ChunkY
  u16 EditCount       // 0..4096
  u32 RleSize
  u8  Rle[RleSize]    // S2 TileDiff::EncodeRle 的输出
```

- 区块坐标按 `(Y, X)` 升序写；重复坐标拒绝。
- `EditCount` 必须等于解码后的 `TileDiff::ModifiedCount()`。
- 只存相对程序化地形的差分；地形本身由 Seed + Coord 重算。
- 空差分写成 3 字节 RLE（count=4096, value=0），读档保持原区块记录数量。

v1 区块存完整 64×64 地块数组：

```text
u32 Count
record:
  i32 X, i32 Y
  u32 TileBytes       // 必须 4096
  u8  Tiles[4096]     // 0..255 的完整地块值
```

迁移时 `TileDiff::FromTiles` 转成稀疏差分。

### 4.7 Player（v2）

```text
i32 TileX
i32 TileY
u16 SubTileXMilli   // 0..999
u16 SubTileYMilli   // 0..999
u16 YawDegrees      // 0..359
u8  Health          // 0..3
u8  Power           // 0..100
u32 Flags
u8  SlotCount       // 0..18
u8  Reserved[3]     // 必须 0
18 × (u16 item 字典下标或 0xFFFF, u16 count)
```

固定 96 字节。

> S3 的 `SimWorld` 不拥有玩家。`PlayerSave` 是 S5 游戏层使用的存档容器，
> 不是复制模拟器状态；`WorldSnapshot` 仍是机器/传送带/科技的唯一来源。

v1 玩家（82 字节）：

```text
i32 TileX, i32 TileY
u8  SlotCount
u8  Reserved
18 × (u16 item 直接 S1 ID, u16 count)
```

v1 没有生命/电量/子格/朝向/Flags；迁移补 `Health=3`、`Power=100`，其余 0。

### 4.8b Space（v4，S23）

只在 v4 文件里出现；v3 及更早没有该块（迁移占位：太空层为空）。

```text
u32 ApiVersion      // World::Space::SpaceApiVersion；0 只允许出现在空太空层
u64 Tick
u64 Checksum        // 写档时的模拟层校验和（调试/回归，读档不强制校验）
u64 Stats[9]        // CommandsApplied/CommandsRejected/NodesAdded/LinksAdded/Launches/
                    // DronesSent/ItemsDelivered/ItemsConsumedByMegastructure/SolarPowerGenerated
u32 NodeCount       // ≤ 256
  NodeCount × {
    u16 Id                  // 必须等于数组下标
    u8  Kind                // 0..6（OrbitCore/Asteroid/ElevatorTop/LaunchSite/SolarSatellite/DronePort/RestartArray）
    i32 X, i32 Y
    u16 Orbit               // 0..3
    u16 SolarPanels         // 0..64
    i32 PowerStored         // 0..PowerCapacity
    i32 PowerCapacity       // 0..1,000,000
    u8  StorageCount        // 0..4
    i32 Progress            // ≥ 0
    i32 ProgressTarget      // ≥ 0（RestartArray 用）
    u16 FeedItem            // 字典下标或 0xFFFF
    u8  bCompleted          // 0/1；1 时必须 Progress ≥ ProgressTarget
    StorageCount × (u16 item 字典下标, u16 count 1..200)
  }
u32 LinkCount       // ≤ 512
  LinkCount × {
    u16 Id                  // 必须等于数组下标
    u16 From, u16 To        // 节点 Id，必须存在且不相等
    u16 Capacity            // 1..200
    u16 TravelTicks         // 1..10000
    u16 Progress            // ≤ TravelTicks
    u16 CargoItem           // 字典下标或 0xFFFF
    u16 CargoCount          // 在飞时 1..Capacity；空闲时 0
    u8  bInFlight           // 0/1
  }
```

**航班进度必须存**（`Progress/CargoItem/CargoCount/bInFlight`），否则读档丢货。
节点/链接的 `Id` 必须等于数组下标；读档时 `SpaceWorld::ApplySnapshot` 会做完整校验
（Id 连续、Kind 范围、库存 ≤ 4×200 且无重复、`Progress ≤ ProgressTarget`、端点存在、
`Progress ≤ TravelTicks`、在飞必有货、空闲必须无货），失败不修改当前世界。

`FactorySave` 不 include `FactoryGame/Core/Space`：`SpaceSave` 只是值字段，
`SpaceWorld` ↔ `SpaceSave` 的转换在 `Source/FactoryGame/Core/Space/SpaceSave.{h,cpp}`。

### 4.8 End

```text
Type = 0xFFFFFFFF
FormatVersion = 1
Flags = 0
UncompressedSize = 0
StoredSize = 0
PayloadCRC = 0   // 空字节流的 CRC-32
```

---

## 5. 数据字典与稳定 ID

- v2 文件内所有引用的数据 ID 都是字典下标；字典里是 S1 稳定 Key。
- 读档：`SaveReadIdMap` 把「字典下标 → 当前 Data::*Def::Id」；写档：`SaveWriteIdMap`
  把「当前 ID → 字典下标」。科技位图也逐位重映射。
- 数据表顺序变化、追加新条目不会让旧存档错位；Key 被删除/改名则整份存档拒绝。
- v1 没有字典，直接使用当时的 S1 数字 ID；因此 v1 只在
  `DataSchemaVersion == 1` 时允许读入（迁移函数会检查）。
- 不合法的字典（空 Key、重复 Key、数量为 0、超过 4096 条）直接拒绝。

---

## 6. 原子写与三份备份

`WriteFileWithRotation` 的顺序：

1. 目标目录不存在则创建；`<main>.tmp` 先删除旧残留；
2. 把完整字节写入 `<main>.tmp`，`fflush` + `fsync`（Windows 用 `_commit`）；
3. 如果主文件存在：
   - 默认先用 `SaveReader::VerifyFile` 验证主文件（头/块 CRC/End）；
   - 验证失败：**跳过轮转**，保留旧备份链，直接用新文件替换主文件；
   - 验证成功：`main → bak1`、`bak1 → bak2`、`bak2 → bak3`，旧 `bak3` 删除；
4. `tmp` 原子替换主文件：
   - Windows：`MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH)`；
   - 其他平台：`std::filesystem::rename`（POSIX 覆盖语义）。
5. 任一步失败都清理 tmp；如果主文件已被轮转成 bak1 而替换失败，尽力把 bak1 恢复回 main。

备份命名：

```text
<main>
<main>.bak1   # 最近一份旧主文件
<main>.bak2
<main>.bak3   # 最旧
```

读档候选顺序：`main → bak1 → bak2 → bak3`。主文件不存在或 CRC 损坏时自动回退；
`SaveLoadReport.bUsedBackup/BackupIndex` 告诉 UI 用了哪一份。

---

## 7. 版本迁移

- **只向上逐级迁移**：`Migration::Migrate(Game, From, To)`；`From > To` 直接返回 false。
- 当前写出的永远是 v4；v1/v2/v3 只在内存里逐级升级后交给 `ApplySnapshot`。
- v1 → v2 的具体内容：

| 位置 | v1 | v2 迁移后 |
|---|---|---|
| 文件头 | 无 SimApi/WorldGen/SaveFlags | `SimApiVersion=1`、`WorldGenVersion=0`、`SaveFlags=0` |
| World | 无 CommandsApplied/Rejected | 补 0 |
| Machine | 无 SwingProgress / bFuelActive | 补 0（下一 tick 重新算燃料/相位） |
| Player | 无 Health/Power/子格/朝向/Flags | 3 / 100 / 0 / 0 / 0 |
| Chunks | 4096 字节完整数组 | 转成 TileDiff + v2 RLE |
| DataDictionary | 无（直接 S1 ID） | 无（v1 仅在 schema 1 下读入并当作当前 ID） |

- 未来版本（`SaveVersion > CurrentSaveVersion`）拒绝读取，提示升级游戏。
- 任何改变字段语义的修改都必须 `CurrentSaveVersion + 1`，并在 `Migration.cpp` 增加
  `vN → vN+1` 函数与回归测试；不得改写旧迁移函数。
- `SimApiVersion` 改变（S3 快照语义变化）同样需要迁移或拒绝；S4 不静默猜测。

v2 → v3（S13.3）的具体内容：

| 位置 | v2 | v3 迁移后 |
|---|---|---|
| 文件头 | `SaveVersion=2`、`SimApiVersion=1`、56 B | `SaveVersion=3`、`SimApiVersion=2`、同布局 |
| World | 无 PipeTransfers | 补 0（v3 的 World 块多一个 u64） |
| Belts | 传送带记录 | 每格按 tier 映射成 `pipe_t1/2/3` 节点（位置/朝向/件数保留），清空 Belts |
| Pipes | 无 | 由迁移生成；ApplySnapshot 重算边并校验 |
| 其他块 | 不变 | 不变（字典/机器/区块/玩家） |

v1 回归文件由 `Migration::WriteLegacyV1File` 生成（只给测试/迁移工具）；
v2 回归文件由 `SaveWriteOptions::bWriteLegacyV2 = true` 生成（无 Pipes 块、World 无
PipeTransfers、头 SimApiVersion=1）。
`tests/save_test.cpp` 的 `save.migration_v1_to_v2` 与 `save.migration_v2_belts_to_pipes`
分别覆盖旧格式字段补齐、Belt→Pipe 映射与校验和一致性。

v3 → v4（S23）的具体内容：

| 位置 | v3 | v4 迁移后 |
|---|---|---|
| 文件头 | `SaveVersion=3`、56 B | `SaveVersion=4`、同布局 |
| Space | 无该块 | 迁移占位：太空层为空（`Space.ApiVersion=0`、0 节点/0 链接） |
| 其他块 | 不变 | 不变 |

v3 回归文件由 `SaveWriteOptions::bWriteLegacyV3 = true` 生成（有 Pipes、无 Space），
只给迁移回归测试/工具；带太空内容的存档不允许写成 v3。
`tests/space_s23_test.cpp` 的 `space23.migration_v3_to_v4_placeholder` 覆盖该占位迁移。

---

## 8. 读写 API 示例

```cpp
using namespace World::Save;

SaveGame Game;
Game.World = SimWorld.BuildSnapshot();      // S3 快照（机器/传送带/科技/统计/RNG）
Game.Player = ...;                          // S5 游戏层
Game.Chunks = ...;                          // S2 TileDiff（只放有改动的区块）
Game.Meta.SaveName = "slot-1";
Game.Meta.BuildName = "dev";
Game.Meta.PlaytimeSeconds = 3600;

const SaveIoResult Written = SaveWriter::WriteFile("Saves/slot-1.aur1", Game);
if (!Written.bOk) { /* Written.Error */ }

SaveGame Loaded;
SaveLoadReport Report;
if (!SaveReader::LoadWithBackup("Saves/slot-1.aur1", Loaded, &Report))
{
    // Report.Attempts 里有每个候选文件的失败原因
}

const char* Error = nullptr;
if (!SimWorld.ApplySnapshot(Loaded.World, &Error))
{
    // 理论上 Reader 已经用临时 SimWorld 验证过；这里仍是最终权威
}
// 读档后 PowerSummary 要等下一 Step 才刷新（R-S3-12）；S5 可先跑一步或等 HUD 刷新。
```

- `SaveReader::LoadFile` 在返回前会用临时 `SimWorld::ApplySnapshot` 做一次完整校验，
  所以调用者拿到的 `World` 基本可直接 `ApplySnapshot`；失败不会覆盖 `OutGame`。
- `SaveReader::ReadHeader` 只读头部，给存档列表/UI 用。
- `SaveReader::VerifyFile` 只校验容器/CRC，不解析语义；写档轮转前用它判断旧主文件是否完好。
- `SaveWriter::Validate` 可直接检查一个 `SaveGame` 能否写出。

---

## 9. 体积与耗时（本机实测）

环境：MinGW g++ 16.2.0（UCRT）、CMake 4.4.4、Ninja、**Debug**；
`core_tests.exe --bench save`：

- 100 个区块（每块 256 条稀疏差分）
- 1005 台机器（1000 台组装机/发电机/电线杆 + 5 台示例机器）
- 2000 格传送带、5000 件物品
- 18 格玩家背包

```text
[save] bench setup: 100 chunks (256 edits each), 1005 machines, 2000 belt tiles, 5000 items, 18 player slots, 6.6 ms build
[save] bench write: 245174 bytes, 8 blocks (4 RLE), raw payload 256958 bytes, 16.23 ms, 0.162 ms/chunk, 14.4 MB/s, 1005 machines/2000 belts/100 chunks
[save] bench write+rotate: 17.11 ms (verify old + 3 backups + atomic replace), file 239.43 KiB
[save] bench read: 9.52 ms, 0.095 ms/chunk, 24.6 MB/s, 8 blocks, migrate=no, checksum 99c075d70a3e6ae3
```

- 该样本 239.43 KiB；按 100 小时目标 < 20 MB，还有很大余量（地形不落盘、只存差分）。
- 写档包含 `SaveWriter::Validate`（在临时 `SimWorld` 上 `ApplySnapshot`）与一次完整序列化；
  自动存档 5 分钟一次，Debug 16 ms 可接受；Release 会明显更快。
- 读档包含 CRC/解压/解析/语义校验；坏主文件时还要多试一份备份。

Release 对照（同机、同数据）：

```text
[save] bench setup: 100 chunks (256 edits each), 1005 machines, 2000 belt tiles, 5000 items, 18 player slots, 1.8 ms build
[save] bench write: 245174 bytes, 8 blocks (4 RLE), raw payload 256958 bytes, 4.15 ms, 0.041 ms/chunk, 56.4 MB/s, 1005 machines/2000 belts/100 chunks
[save] bench write+rotate: 4.95 ms (verify old + 3 backups + atomic replace), file 239.43 KiB
[save] bench read: 2.23 ms, 0.022 ms/chunk, 104.8 MB/s, 8 blocks, migrate=no, checksum 99c075d70a3e6ae3
```

Debug 与 Release 的校验和一致（`99c075d70a3e6ae3`），说明序列化/迁移路径不依赖优化级别或未定义行为。

> 注：这是 **Debug + MinGW** 的本机数字，不是 UE 运行时数字；S5 首次 MSVC/UE
> 编译后应复跑 `--bench save` 并记录。

---

## 10. 修改约定 / 已知限制

1. **不要改字段语义而不升版本**。新增可选块可以不改版本（读档跳过未知块）；
   修改现有块字段必须 `CurrentSaveVersion + 1` + 迁移 + 回归测试。
2. 数据 Key 是稳定 ID；不要用 JSON 数组下标、不要改已有 Key 的拼写。
3. `MaxEntitySlots = 100000` 是 S4 的安全上限；S3 的 10,000,000 上限是内存契约。
   超出时写档/读档都会拒绝，不会静默截断。
4. v1 的区块是完整 4096 字节数组，且没有数据字典；只在 `DataSchemaVersion == 1` 时读入。
5. `WorldGenVersion` 从 S2.1 起 = 2（S2.1 地形原型算法），由 `SaveFormat.h` 直接引用
   `World::WorldGen::WorldGenVersion` 并有 `static_assert`。旧档（0/1）表示 S2 单一 fBm 地形，
   区块差分与当前地形不对应：读档允许打开，但应提示「地形版本过期」并按空差分重建区块。
6. 不做压缩以外的编码、不加密、不做云同步；RLE 只对重复度高的块有效，区块本身已有 RLE。
7. 存档只应在 tick 边界做；不保存 `StepAccumulatorUs`、命令队列、事件。
8. 玩家状态归 S5 游戏层；S4 只定义 `PlayerSave` 的持久化布局，不把它塞进 `SimWorld`。

---

## 8. C1（v5）：`TerrainEdits` 块与地形可编辑

### 8.1 块位置与顺序

写出顺序（v5）：

```text
Dictionary / Metadata / World / Machines / Belts / [Pipes] / Chunks / TerrainEdits / Player / [Space]
```

- 放在 `Chunks`（地表类型差分 `TileDiff`）之后、`Player` 之前；
- v2/v3 文件没有该块，**v4 也没有**（`SaveWriteOptions::bWriteLegacyV4` 用来写这种档做回归）；
- 读档器对 `SaveVersion >= 5` **要求**该块存在（写档永远写，哪怕 0 条记录 = 4 字节）；
- `Pipes` 只存在于 v3+，`Space` 只存在于 v4+，与本块独立。

### 8.2 负载布局（小端，无块内版本头 —— 用块头 `FormatVersion`）

```text
u32  ChunkCount                 // <= MaxTerrainEditChunkRecords (= MaxChunkRecords)
ChunkCount × {
    i32 X                       // 区块坐标（|X| <= MaxChunkCoordinate）
    i32 Y
    u16 EditCount               // 1..MaxTerrainEditsPerChunk (= 1024)
    EditCount × {
        u16 Tile                // 区块内线性下标 0..4095，**严格升序**
        i16 HeightCm            // 绝对高度（cm），按位模式读写（C++20 补码语义）
    }
}
```

- 只写**有编辑的 chunk**，chunk 记录按 `(Y, X)` 严格升序 → 同一编辑序列写出**逐字节相同**的文件；
- 一格 4 字节；空编辑层 = `u32 0` = 4 字节；
- 一个 chunk 上限 1024 格（全块的 1/4，防爆存档）；超限的写入在运行期就被
  `TerrainEditStore` 拒绝并计数，不会走到写档；
- 高度是**绝对值**而不是增量：读档不依赖生成算法，也不随 `WorldGenVersion` 漂移。

### 8.3 与 `Chunks` 块（TileDiff）的关系

两层互不替代：

| 块 | 内容 | 用在哪 |
| --- | --- | --- |
| `Chunks`（v2+） | 地块**地表类型**差分（1 字节，RLE） | 铺路/挖空等材质覆盖 |
| `TerrainEdits`（v5） | 地块**绝对高度**（int16 cm） | 放置建筑时压平、挖掘、碰撞/网格高度 |

### 8.4 版本与迁移

| 项 | 值 |
| --- | --- |
| `SaveVersion` | 4 → **5**（新增块；v4 读入 → `UpgradeV4ToV5` 只推进版本，编辑层为空） |
| `WorldGenVersion` | 8 → **9**（`terrain-editable-v9`） |
| `CurrentTerrainDataVersion` | **8**（v9 不改生成算法 → v8 档不重建地表） |
| `NeedsTerrainRebuild(v)` | `v < 8`（v8/v9 都为 false；v1..v7 仍走地表重建） |

- 旧档（v1..v4）读入：编辑层为空 =「这块地从来没有被改过」，**不需要**重建地形；
- v7 及更早的档：`RebuildTerrainForWorldGen` 除了丢弃 `Chunks` 差分，现在**也丢弃**
  `TerrainEdits`（旧地表上的绝对高度在新地形上没有意义），计数在
  `TerrainRebuildReport::ClearedTerrainEdits`；
- 把 v5 档写到 v4 及更早的格式会被**拒绝**（`a pre-v5 save format cannot store terrain edits`），
  而不是静默丢编辑。

### 8.5 规模

| 场景 | 实测/估算 |
| --- | --- |
| 0 编辑 | +4 字节（负载）/ 文件大小与 v4 相同 |
| 1000 编辑格（5 chunk） | 负载 4054 字节；整份存档实测 +4052 字节（块级 RLE 小幅压缩） |
| 100 脏块 × 200 格 | 负载 = 4 + 100 × 10 + 20000 × 4 ≈ 81 KB |
| 单 chunk 上限 | 1024 格 → 4 KB |
