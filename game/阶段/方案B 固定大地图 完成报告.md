# 方案 B · 固定 8.064 km 程序化大地图 完成报告

日期：2026-11-28 16:35
分支状态：代码未提交（工作区有并行会话的未跟踪改动）

## 1. 做了什么

按 `build/lead/NEXT_SESSION.md` 的方案 B：运行时烘焙一张 **固定尺寸** 的程序化地形网格，不再做 rebase，也不再按玩家位置开流送窗口。

| 项 | 实现 |
|---|---|
| 尺寸 | 16×16 块 × 504 m = **8.064 km / 边**（±4.032 km） |
| 网格 | 每块 504×504 格，`Subdiv=1`、Catmull-Rom、裙边 400 cm |
| LOD | 步长 4 / 8 / 14 m（1.0 / 0.5 / 0.25 密度）；`radius0=1`（3×3 高精 + 碰撞）、`radius1=4`（9×9 中精），其余远景档 |
| 缓存 | `Saved/TerrainCache/seed_<Seed>/blocks_16/block_<x>_<y>_lod<step>.bin`，头 `FTB1` + 版本 + 指纹 + 参数；**790 文件 / 325 MB**，二次启动 256 块全命中（2 s 内建满） |
| 组件 | `UFactoryFixedMapTerrain`（新增，250 + 1089 行）；块复用 `UFactoryTerrainChunkMesh`（自检 raycast 与 `FRenderedTerrainSampler` 都按 `IsA<>` 过滤） |
| 命令 | `world.terrain.fixedmap` / `.stats` / `.rebuild` / `.flush` |

### 关键取舍
- **步长 4/8/14 而非 4/8/16**：`BuildGrid` 里 `QuadsX = SizeTiles / StepTiles` 是整数除法，504 除不尽 16 会留缝；14 能整除 504（36 段）且最接近 4×。
- **只有 radius0 的 3×3 开复杂碰撞**：504 m 块约 3 万三角形，256 块全开会把 Chaos broadphase 撑爆。

## 2. 本轮修掉的 6 个具体缺陷

1. `FactoryFixedTerrain.cpp(178/205)` **C2679**：`FArchive::operator<<` 只接非 const 的 `FVector` / `FProcMeshTangent`，`TArray` 迭代变量是 const → 逐元素拷局部再写；读侧同步改。
2. `BuildNow` 原来只把任务排进 worker，首帧 Tick 还没跑，**只建出 3/9 块** → 改成 `BuildBlockImmediate` 在调用线程同步建（缓存命中只读盘）。实测 **built=9 / collisionBlocks=9 / 659 ms**。
3. 自检前置条件仍按老的 `TerrainMesh->GetCollisionChunkCount()` 判 → 固定地图下恒 0、卡满 60 s FAIL；已改看 `FixedTerrain->GetCollisionBlockCount()`。
4. `world.terrain.fixedmap` 默认值被写成 **0**（回退旧流送）→ 改回 **1**（方案 B 是默认世界）。
5. 植被锚点 auto 跟着 fixedmap 走 → 钉在地图中心，**玩家出生点 (488,-821) 周围没有任何草/树/石**；改为 auto = 跟随相机（地形是纯函数，不会引起流送副作用）。
6. 雾密度 0.0050 在 300–500 m 就吃满 → 8 km 地图完全看不到远景；本轮 0.0050 → 0.0012 → **0.00035**（夜 0.0007），地平线恢复层次。

## 3. 验证（2026-11-28 16:20–16:32）

| 项 | 结果 |
|---|---|
| 编译 | `Result: Succeeded`（WorldEditor Win64 Development） |
| 自检（编辑器） | `SELFCHECK: PASS (8/8)` |
| 自检（包内） | `SELFCHECK: PASS (8/8)` |
| 打包 | `dist/Windows` **6.6 GB**，`BuildCookRun` ExitCode=0 |
| 帧时间（1600×900，出生点） | `[PERF] fps=103.9 frame_ms=9.62` / `fps~99 frame_ms=10.09` |
| 地形三角形 | 256 块合计 **1,502,424** |
| 缓存 | `hits=256 miss=3`（第二次启动）|

截图：
- `Saved/Screenshots/S24/fx2_spawn.png`（出生点草甸：树/草/花齐全）
- `Saved/Screenshots/S45/fx_corner.png`（海岸 + 起伏山丘 + 远景，LOD 分档可见）
- `dist/Windows/World/Saved/Screenshots/S24/pkg_fx_spawn.png`（**包内**：天空积云已恢复）

## 4. 仍未解决（按严重度）

1. **出生点一片平**：v15 出生地大陆架（±1.5 km 强制陆地且压平）让首屏看不到起伏。建议：把出生点移到有地形的内陆，或把大陆架改成「缓丘」而不是平。
2. **地面贴图重复感**：近景草地有明显 tile 边界（2–4 m 周期），与地形材质的多尺度 UV 有关；未做随机偏移/宏变化。
3. **地平线灰带**：3 km 外只剩轮廓，是「雾 + 天空地平线色」叠加；需要再做一次空气透视调参（或给远景层单独配色）。
4. **地图边界**：±4.032 km 外是空的，走到边缘会看到地形被切断。需要一圈远景裙环/海平面延伸来盖住。
5. **水面摩尔纹**：大面积海面有规则编织纹（法线贴图平铺 + 远距离 mip 不足）。
6. **并行会话冲突**：`Source/FactoryGame/Private/FactoryMenuWidget.cpp` 在 16:13 处于半截编辑状态（两处 `UE_LOG` 被截断），整个工程编不过；我按最小改动补回两行 `UE_LOG(LogTemp, ...)` 才能构建，**需要该会话复核**。

## 5. 复现命令

```bash
# 编译
"D:/ue/UE_5.8/Engine/Build/BatchFiles/Build.bat" WorldEditor Win64 Development \
  -Project="E:\gameset\World.uproject" -WaitMutex -FromMsBuild -NoUBA

# 自检
bash build/lead/run_shot_res.sh sc "world.newgame 20261122, world.time 12.4, world.timepause 1, world.selfcheck 1 60" 1280 720

# 截图（注意 s24shot 参数顺序：tileX tileY name pitch yaw fov delay tiles）
bash build/lead/run_shot_res.sh shot "world.newgame 20261122, world.time 12.4, world.timepause 1, world.s24shot 488 -821 fx_spawn 25 -16 35 12 320" 1600 900

# 缓存统计
world.terrain.fixedmap.stats
```
