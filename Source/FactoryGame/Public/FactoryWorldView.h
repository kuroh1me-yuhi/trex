// world - S5 表现层：把 SimWorld 快照画成实例化静态网格。
//
// 一台机器/一格传送带都不是 Actor：它们只是 SimWorld 数组里的一条数据。
// 本 Actor 用一组 UHierarchicalInstancedStaticMeshComponent（HISM）批量画：
//   MachineBuckets          - S41：每台机器由 1..3 个真实 CC0 资产零件拼成，每个零件
//                             一个桶（下标 = DefId * 3 + PartIndex），资产从
//                             /Game/Art/Machines/S41 与 /Game/S40c/Machines 懒加载
//   BeltBuckets             - 传送带，按等级分 3 个桶（Kenney conveyor 三种皮带面）
//   TerrainInstances        - 地形方块（Cube，按 S2 高度采样）
//   FallbackMachine/Inserter/Belt - 美术资产缺失时的 /Engine/BasicShapes 占位
//   SceneContent（S10.8）   - 资源节点 SM_Node_*（S2 矿脉）+ 群系道具 SM_Prop_*，
//                             由 UFactorySceneContentView 子组件持有 6+8 个 HISM 桶
//
// S5 用的是 BasicShapes 占位；S7.5 曾用 Blender 程序化低模，S41 起换成「真实 CC0 资产
// 零件组合」（Poly Haven / ambientCG / Kenney，见 Tools/art/make_s41_table.py），
// bFallbackBoxes 打开时整机退回 BasicShapes 占位盒做 A/B 对比。
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "SimRuntime.h"

#include <cstdint>

#include "FactoryWorldView.generated.h"

class UDirectionalLightComponent;
class UFactoryFixedMapTerrain;
class UFactoryPoiView;
class UFactorySceneContentView;
class UFactoryTerrainMeshComponent;
class UFactoryTerrainLodComponent;
class UHierarchicalInstancedStaticMeshComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class USceneComponent;
class USkyLightComponent;
class UStaticMesh;

/**
 * S12.5：地形表现方式。
 * - Mesh（默认）：UFactoryTerrainMeshComponent 的平滑高度场网格（S24：中心区块 0.5 m、
 *   外圈 1 m，双三次 Catmull-Rom + smooth normal）；
 * - Cubes：S5 的 1 m Cube HISM 方块（保留为 fallback，`world.terrain cubes` 可切回）。
 */
UENUM()
enum class EFactoryTerrainRenderMode : uint8
{
	Mesh = 0,
	Cubes = 1,
};

UCLASS()
class FACTORYGAME_API AFactoryWorldView : public AActor
{
	GENERATED_BODY()

public:
	AFactoryWorldView();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	/** 重建地形块 + 机器/传送带实例（自测、读档、GameMode 开局都用它）。 */
	void SyncFromRuntime(const World::Game::FSimRuntime& Runtime);

	/** 只按快照重建机器/传送带/机械臂实例，不碰地形。 */
	void SyncEntities(const World::Sim::WorldSnapshot& Snapshot);

	/**
	 * S6 增量同步：先算「结构签名」（存活实体的 Id/坐标/Def/朝向），签名没变就跳过
	 * ClearInstances + AddInstances。机器/传送带不会移动，tick 变化只影响配方/物品，
	 * 所以 10 Hz 全量重建是纯浪费（S5 R-S5-2）。
	 * 返回 true 表示本次真的重建了实例。
	 */
	bool SyncEntitiesIfChanged(const World::Game::FSimRuntime& Runtime);

	/** 结构签名：实体集合（Id/坐标/Def/朝向）的 FNV-1a；只读，不做拷贝。 */
	static std::uint64_t ComputeStructureSignature(const World::Sim::SimWorld& World);

	// ---- S6 同步耗时（压测报告用）----
	double GetLastSyncMs() const { return LastSyncMs; }
	double GetPeakSyncMs() const { return PeakSyncMs; }
	int32 GetSyncRebuilds() const { return SyncRebuilds; }
	int32 GetSyncSkips() const { return SyncSkips; }

	/** 按 S2 地形采样重建地形块；TilesPerSide 是可见范围边长（Mesh 模式下按 64 m 区块换算）。 */
	void RebuildTerrain(const World::WorldGen::TerrainGenerator& Terrain, int32 TilesPerSide,
	                    int32 CenterTileX = 0, int32 CenterTileY = 0);

	/**
	 * S12.5：切换地形表现方式（`world.terrain mesh|cubes`）。
	 * Mesh = 平滑网格（默认）；Cubes = S5 的方块 HISM（fallback）。切换会立刻重建当前窗口。
	 */
	void SetTerrainRenderMode(EFactoryTerrainRenderMode NewMode);
	EFactoryTerrainRenderMode GetTerrainRenderMode() const { return TerrainRenderMode; }

	/** 当前平滑地形三角形数（Mesh 模式；Cubes 模式返回 0）。 */
	int32 GetTerrainTriangleCount() const;

	/** S21：平滑地形组件（无头预检检查碰撞半径/材质用；Cubes 模式下可能为空）。 */
	UFactoryTerrainMeshComponent* GetTerrainMeshComponent() const { return TerrainMesh; }

	/** S45：中景/远场 LOD 场组件（无距离限制；`world.terrain.lod 0` 时清空）。 */
	UFactoryTerrainLodComponent* GetTerrainLodComponent() const { return TerrainLod; }

	/** 方案 B：固定大地图地形（`world.terrain.fixedmap 1` 时由它接管地面，见 FactoryFixedTerrain.h）。 */
	UFactoryFixedMapTerrain* GetFixedTerrainComponent() const { return FixedTerrain; }

	/** S45：当前地形流送中心（地块坐标；LOD 边界自检/截图日志用）。 */
	int32 GetTerrainCenterTileX() const { return TerrainCenterTileX; }
	int32 GetTerrainCenterTileY() const { return TerrainCenterTileY; }

	// ---- C2：放置压平后的地形网格脏块重建 ----
	/**
	 * 把 [X0..X1]×[Y0..Y1]（地块，闭区间）的地形编辑通知近景区块网格与中景 LOD 槽块：
	 * 只有**叠在这个矩形上的、已驻留的**块会被排进重建队列，不整窗重建。
	 * 返回近景排队块数（中景排队数见 GetTerrainLodComponent()->GetEditRebuildCount()）。
	 */
	int32 NotifyTerrainTilesEdited(int32 X0, int32 Y0, int32 X1, int32 Y1,
	                               int32* OutLodQueued = nullptr);

	/** C2：编辑触发的近景重建块数 / 最近一次「编辑→新网格 upload」总耗时（ms）。 */
	int32 GetTerrainEditRebuildCount() const;
	double GetLastTerrainEditRebuildMs() const;

	/** 打印地形模式/区块/三角形/碰撞统计（world.terrain 无参数时调用）。 */
	void LogTerrainStats() const;

	/**
	 * S7：地形块跟随玩家（每移动超过 TerrainFollowThreshold 格重建一次）。
	 * 否则建到 48×48 可视范围外就只剩天空（S5 R-S5-4）。
	 */
	void SetTerrainCenter(int32 TileX, int32 TileY);

	UPROPERTY(EditDefaultsOnly, Category = "World|View")
	int32 TerrainFollowThreshold = 12;

	/** 设置地面高度来源（通常就是当前 FSimRuntime）。
	 * 无头自测里没有 USimSubsystem，必须显式喂进来，机器才会站在地形上。
	 */
	void SetGroundProvider(const World::Game::FSimRuntime* Runtime) { GroundRuntime = Runtime; }

	/**
	 * S10.1：地形/地面材质。默认在 BeginPlay 里加载 /Game/Art/Materials/MI_Ground，
	 * 把「引擎默认灰格」换成深色混凝土；材质缺失时保持占位（不会崩）。
	 */
	void SetTerrainMaterial(UMaterialInterface* Material);

	/** S10.1：地形桶当前是否已经用上地面材质（自测/日志用）。 */
	bool HasTerrainMaterial() const { return TerrainMaterial != nullptr; }

	/**
	 * S12.5：平滑地形网格专用材质（MI_GroundTerrain，M_Ground 的实例，开顶点色混合）。
	 * 方块 fallback / 远景地面板继续用 MI_Ground，互不影响。
	 */
	void SetTerrainMeshMaterial(UMaterialInterface* Material);
	bool HasTerrainMeshMaterial() const { return TerrainMeshMaterial != nullptr; }

	// ---- 计数（无头验证/调试用）----
	int32 GetMachineInstanceCount() const;
	int32 GetBeltInstanceCount() const;
	int32 GetInserterInstanceCount() const;
	int32 GetTerrainInstanceCount() const;
	int32 GetTotalInstanceCount() const;

	// ---- S13.3 管道渲染（物品不再逐件渲染）----
	/** S13.3：管道段 + 接头 + 泵的实例总数。 */
	int32 GetPipeInstanceCount() const;
	int32 GetPipeJointInstanceCount() const;
	/** 物品逐件渲染实例数：S13.3 起恒为 0（管道只渲染流动纹理，验收证据）。 */
	int32 GetBeltItemInstanceCount() const;
	int32 GetLastSyncedPipes() const { return LastSyncedPipes; }
	int32 GetLastSyncedPipeJoints() const { return LastSyncedPipeJoints; }
	/** 开关管道渲染（world.pipes；旧存档/对照实验可关掉）。 */
	void SetPipeRenderEnabled(bool bEnabled);
	bool IsPipeRenderEnabled() const { return bRenderPipes; }

	// ---- S35 管内纸箱（纯表现层；不写 sim/存档）----
	/** 当前管内纸箱实例数（world.pipeitems 的验收字段）。 */
	int32 GetPipeItemInstanceCount() const { return LastSyncedPipeItems; }
	/** 有物品的管道节点数（实例数 ≤ 节点头数 × 每节点 4 件）。 */
	int32 GetPipeItemNodeCount() const { return LastSyncedPipeItemNodes; }
	/** 开关管内纸箱（world.pipeitems on|off；关掉后管道只剩流动纹理）。 */
	void SetPipeItemRenderEnabled(bool bEnabled);
	bool IsPipeItemRenderEnabled() const { return bRenderPipeItems; }
	/** 纸箱实例硬上限与剔除距离的只读访问（world.pipeitems 日志用）。 */
	int32 GetPipeItemInstanceCap() const { return MaxPipeItemInstances; }
	float GetPipeItemCullDistanceCm() const { return PipeItemCullDistance; }
	/** 按当前 runtime 重建一次纸箱实例（world.pipeitems 强制同步用）。 */
	void RefreshPipeItemInstances(const World::Game::FSimRuntime& Runtime);

	/** S7.5：成功加载的正式美术网格数（0 = 还在用 BasicShapes 占位）。 */
	int32 GetLoadedArtMeshCount() const;

	/**
	 * S41：一台机器由「真实 CC0 资产」的 1..MachineArtMaxParts 个零件拼成，每个零件一个
	 * HISM 桶。下标 = DefIndex * MachineArtMaxParts + PartIndex（零件连续，遇到 nullptr 截断）。
	 * 公开给匿名 namespace 里的资产表当数组维度用。
	 */
	static constexpr int32 MachineArtMaxParts = 3;

	/** S41：机器 DefId 的第 PartIndex 个零件用了几个零件（0 = 回退占位盒）。 */
	int32 GetMachinePartCount(int32 DefId) const;
	void LogMachineInstances();

	/**
	 * S10.3：把「DefId → ArtStaging 正式网格」的映射和当前实例数打到日志
	 * （`world.artmap` 命令调用；截图/验收时用来证明 30 种资产已接入、N 种 DefId 有网格）。
	 */
	void LogArtMapping() const;

	/**
	 * S10.3：当前画面里机器/传送带实例的世界包围盒（中心 + XY 跨度 cm），
	 * `world.artshots` 用它算近景/全景两个机位。没有实例返回 false。
	 */
	bool GetArtSceneBounds(FVector& OutCenter, float& OutSpanCm) const;

	// ---- S10.8 场景内容（资源节点 / 群系道具）-------------------------------

	/** 场景内容子组件（自带 6 个节点桶 + 8 个道具桶）。可能为空（老蓝图）。 */
	UFactorySceneContentView* GetSceneContent() const;

	/**
	 * 按当前地形窗口重建场景内容（节点/道具）。
	 * bImmediate=true 时把待生成区块一次做完（开局/截图/验收）。
	 */
	bool RefreshSceneContent(bool bImmediate = false);

	/** S10.8：矿脉耗尽后隐藏节点，返回新隐藏的实例数（Tick 里低频调用）。 */
	int32 PollSceneContentDepletion();

	int32 GetNodeInstanceCount() const;
	int32 GetPropInstanceCount() const;

	/** S10.8：节点/道具/区块缓存/耗尽的统计 + 逐节点明细 + OreField 交叉校验。 */
	void LogSceneContent() const;

	/** S10.8：场景内容每帧开销（稳态应当接近 0）与重建次数，日志/验收用。 */
	double GetSceneContentTickAvgMs() const;
	double GetSceneContentTickPeakMs() const;
	std::uint64_t GetSceneContentTickSamples() const { return SceneContentTickSamples; }
	int32 GetSceneContentTickRebuilds() const;

	/** S10.8：截图取景（森林/沙漠），返回是否有可用焦点。 */
	bool GetSceneContentShotFocus(int32 Mode, FVector& OutFocus, FString& OutDetail) const;

	// ---- S16 群系 POI（坠毁探测器 / 遗迹 / 阵营营地）----------------------------

	/** POI 子组件（9 个手工模板 → HISM）。可能为空（老蓝图）。 */
	UFactoryPoiView* GetPoiView() const;

	/** 按当前地形窗口重建 POI（窗口 = max(地形窗口, 320 m)）。 */
	bool RefreshPoi(bool bImmediate = false);

	int32 GetPoiInstanceCount() const;
	int32 GetPoiCount() const;

	/** 搜刮玩家附近 6 m 的 POI（占位奖励）；返回是否成功。 */
	bool TryLootNearestPoi(const FVector& PlayerLocation, FString& OutToast, std::uint16_t& OutItemId,
	                       std::int32_t& OutItemCount, FString& OutLogLine);

	/** S16：POI 窗口/实例/模板/群系统计 + 逐 POI 明细。 */
	void LogPoi() const;

	/** S16：POI 每帧开销与重建次数（稳态应接近 0）。 */
	double GetPoiTickAvgMs() const;
	double GetPoiTickPeakMs() const;
	std::uint64_t GetPoiTickSamples() const { return PoiTickSamples; }
	int32 GetPoiTickRebuilds() const { return PoiTickRebuilds; }

	/** 最后一次同步的快照统计，HUD/日志用。 */
	uint64 GetLastSyncedTick() const { return LastSyncedTick; }
	int32 GetLastSyncedMachines() const { return LastSyncedMachines; }
	int32 GetLastSyncedBelts() const { return LastSyncedBelts; }

	UPROPERTY(EditDefaultsOnly, Category = "World|View")
	bool bAutoSyncFromSubsystem = true;

	/** S7：地形块是否跟随玩家（L_Perf 静态相机不受影响）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|View")
	bool bTerrainFollow = true;

	UPROPERTY(EditDefaultsOnly, Category = "World|View")
	int32 TerrainTilesPerSide = 48;

	/** S12.5：地形表现方式。默认 Mesh（平滑网格）；Cubes 保留为 fallback。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|View")
	EFactoryTerrainRenderMode TerrainRenderMode = EFactoryTerrainRenderMode::Mesh;

	UPROPERTY(EditDefaultsOnly, Category = "World|View")
	float MachineHeightCm = 180.0f;

	/** S14：碰撞盒实例数（机器 + 管道；日志/验收用）。 */
	int32 GetBlockerInstanceCount() const;

	// ---- S18：准心交互（只读查询，不改模拟）--------------------------------

	/**
	 * 机器格对应的渲染网格 + 世界变换（与 SyncEntities 完全同一套换算：
	 * 占地中心、地面高度、方向 yaw）。找不到机器或没有网格返回 false。
	 */
	bool GetMachineRenderInfo(int32 TileX, int32 TileY, UStaticMesh*& OutMesh,
	                          FTransform& OutTransform);

	/** 命中点落在哪台机器的碰撞盒里（侧喷/斜边命中时比"命中格"更准）。 */
	bool FindMachineAtWorldLocation(const FVector& WorldLocation, int32& OutTileX,
	                                int32& OutTileY) const;

	/** 命中点附近的 POI（默认 3 m）：中心/显示名/包围盒。 */
	bool FindPoiNearLocation(const FVector& WorldLocation, float RadiusCm, FVector& OutCenter,
	                         FString& OutName, FVector& OutExtent) const;

protected:
	UStaticMesh* GetCubeMesh();
	UStaticMesh* GetCylinderMesh();

	/** S5 方块地形（fallback）。 */
	void RebuildTerrainCubes(const World::WorldGen::TerrainGenerator& Terrain, int32 TilesPerSide,
	                         int32 CenterTileX, int32 CenterTileY);

	/** S12.5 平滑地形：按 TerrainTilesPerSide 换算窗口（至少 3×3 个 64 m 区块）。 */
	void RebuildTerrainMesh(const World::WorldGen::TerrainGenerator& Terrain, int32 TilesPerSide,
	                        int32 CenterTileX, int32 CenterTileY);

	/** 流式窗口：bImmediate=true 一次建完；false 时只排队，Tick 里按预算建。 */
	void UpdateTerrainStreaming(const World::WorldGen::TerrainGenerator& Terrain, int32 CenterTileX,
	                            int32 CenterTileY, bool bImmediate);

	int32 GetWantedChunksPerSide() const;

	/**
	 * S41：按 Data::Machines 下标懒加载第 PartIndex 个零件（真实 CC0 资产）。
	 * 零件表里没有 / 资产缺失返回 nullptr（只尝试一次，之后走占位盒）。
	 */
	UStaticMesh* ResolveMachinePart(int32 DefIndex, int32 PartIndex);

	/** S41：传送带按等级（1..3）懒加载 Kenney 传送带件。 */
	UStaticMesh* ResolveBeltMesh(int32 Tier);

	/** S13.3：管道材质（S35 起优先 MI_PipePlastic：半透明流动塑料；回退 MI_Pipe / MI_Metal）。 */
	UMaterialInterface* ResolvePipeMaterial();

	/** S35：管内纸箱母材质（/Game/Art/Materials/M_PipeItemBox）；缺失返回 nullptr。 */
	UMaterialInterface* ResolvePipeItemBoxMaterial();
	/** S37：纸箱变体母材质（/Game/Art/Materials/MI_PipeItemBox_Cardboard002）；缺失返回 nullptr。 */
	UMaterialInterface* ResolvePipeItemBoxVariantMaterial();
	/** S35：按 ItemId 取一个 MID（每桶一个，切 ItemIcon 纹理；缓存，不每帧新建）。 */
	UMaterialInstanceDynamic* ResolvePipeItemMaterial(std::uint16_t ItemId);
	/** S35：把纸箱桶按 bRenderPipeItems 显隐。 */
	void UpdatePipeItemVisibility();

	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<USceneComponent> SceneRoot;

	/**
	 * S10.8：资源节点（S2 矿脉）+ 群系道具。6 个节点桶 + 8 个道具桶都在组件内部，
	 * 本 Actor 只负责驱动它（窗口/世界序号变化才重建，稳态零开销）。
	 */
	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<UFactorySceneContentView> SceneContent;

	/**
	 * S16：群系 POI（坠毁探测器/遗迹/阵营营地，9 个手工模板）。组件内部 12 个零件桶；
	 * 本 Actor 只负责驱动它（窗口/世界序号变化才重建，稳态零开销）。
	 */
	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<UFactoryPoiView> PoiView;

	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>> MachineBuckets;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMesh>> MachineBucketMeshes;

	/**
	 * S41：回退开关。true = 机器一律画 BasicShapes 占位盒（Cube/Cylinder），用来做
	 * 「真实资产 vs 占位」的 A/B 对比与美术缺失兜底；在关卡里的 WorldView 实例 Details
	 * 里勾选即可，不需要改代码（默认 false = 用真实资产）。
	 */
	UPROPERTY(EditDefaultsOnly, Category = "World|View")
	bool bFallbackBoxes = false;

	/** S7.5：传送带按等级分桶（下标 0..2 = tier 1..3）。 */
	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>> BeltBuckets;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMesh>> BeltBucketMeshes;

	/** 美术资产缺失时的占位桶（保持 S5 的 Cube/Cylinder 观感）。 */
	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> FallbackMachineInstances;

	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> FallbackInserterInstances;

	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> FallbackBeltInstances;

	// ---- S13.3 管道：segment / joint / pump 三个桶（共享流动材质）----
	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> PipeSegmentInstances;

	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> PipeJointInstances;

	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> PipePumpInstances;

	/**
	 * S14：机器 / 管道 / 墙的碰撞盒（不可见 Cube HISM）。
	 * 美术网格本身不一定带简单碰撞，这里用统一的方块保证「机器/管道/墙 Block」，
	 * 不参与渲染计数（GetMachineInstanceCount 等保持不变）。
	 */
	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> CollisionBlockers;

	/**
	 * S18：准心交互专用命中盒（不可见 Cube HISM）。
	 * 只 Block ECC_Visibility，忽略 Pawn —— 机器美术有 2–3 m 高，而 S14 的
	 * CollisionBlockers 只有 1 m（不放玩家），7 m 外的视线会从机器顶部擦过去。
	 * 这个盒不参与渲染/玩家物理/Sim 计数。
	 */
	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> InteractionHitboxes;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> PipeMaterial;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> PipeFlowMaterial;

	/** S13.3：管道渲染开关（world.pipes 0/1）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|View")
	bool bRenderPipes = true;

	// ---- S35 管内纸箱：按 ItemId 分桶（一个 HISM 只能有一种材质，所以每种物品一桶）----
	/** 桶数上限：前 12 种进入管道的物品分到桶；更多种类不再新建组件（纯表现层丢弃）。 */
	static constexpr int32 PipeItemBucketCount = 12;

	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>> PipeItemBuckets;

	/** 桶下标 → ItemId（World::Data::InvalidId = 空闲；首见即占位，不回收）。 */
	TArray<std::uint16_t> PipeItemBucketItemIds;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> PipeItemMaterials;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> PipeItemBoxMaterial;

	/** S37：第二张纸板（Cardboard002）的实例材质，只换 Albedo，shader 与母材质相同。 */
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> PipeItemBoxVariantMaterial;
	/** S37：变体材质只尝试加载一次（缺失时不要每个 ItemId 重复 LoadObject）。 */
	bool bPipeItemVariantResolved = false;

	/** S35：纸箱总量上限（超出直接不画；1000 机器/2000 管道下实测远低于此）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|View")
	int32 MaxPipeItemInstances = 2000;

	/** S35：纸箱距玩家的可见半径（cm）；0 = 不按距离剔除（自测用）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|View")
	float PipeItemCullDistance = 6000.0f;

	/** S35：管内纸箱开关（world.pipeitems on|off）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|View")
	bool bRenderPipeItems = true;

	int32 LastSyncedPipeItems = 0;
	int32 LastSyncedPipeItemNodes = 0;

	int32 LastSyncedPipes = 0;
	int32 LastSyncedPipeJoints = 0;
	/** 物品逐件渲染实例数（恒 0；保留字段作为验收证据）。 */
	int32 LastSyncedBeltItems = 0;

	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> TerrainInstances;

	/** S12.5：平滑地形网格（玩家周围 N×N 个 64 m 区块，随移动流式增删）。 */
	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<UFactoryTerrainMeshComponent> TerrainMesh;

	/** S45：中景环 + 远场 LOD 场（近景窗口之外到 8 km；锚定的远场场见 FactoryTerrainMesh.h）。 */
	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<UFactoryTerrainLodComponent> TerrainLod;

	/**
	 * 方案 B：固定大地图地面（16×16 × 504 m，多级 LOD，缓存到 Saved/TerrainCache/）。
	 * 由 `world.terrain.fixedmap` 切换；接管时 TerrainMesh / TerrainLod 保持空，不再流送。
	 */
	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<UFactoryFixedMapTerrain> FixedTerrain;

	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<UDirectionalLightComponent> SunLight;

	/** S7.5：不投影的补光灯。没有 SkyAtmosphere 时天光贡献为 0，背光面会全黑。 */
	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<UDirectionalLightComponent> FillLight;

	UPROPERTY(VisibleAnywhere, Category = "World|View")
	TObjectPtr<USkyLightComponent> SkyLight;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> CubeMesh;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> CylinderMesh;

	/** S10.1：地面材质（/Game/Art/Materials/MI_Ground），地形桶 + 远景地面板共用。 */
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> TerrainMaterial;

	/** S12.5：平滑网格材质（MI_GroundTerrain；缺失时回退 TerrainMaterial）。 */
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> TerrainMeshMaterial;

	/** S12.5：地形流式统计（report/日志用）。 */
	double TerrainLastStreamMs = 0.0;
	double TerrainPeakStreamMs = 0.0;
	int32 TerrainStreamEvents = 0;

	/** S45：每帧近景+LOD 流送泵耗时（共用 2.5 ms 预算；峰值进报告）。 */
	double TerrainTickPumpMs = 0.0;
	double TerrainPeakTickPumpMs = 0.0;

	uint64 LastSyncedTick = 0;
	int32 LastSyncedMachines = 0;
	int32 LastSyncedBelts = 0;
	uint32 LastSyncedTerrainSeed = 0;
	int32 LastTerrainTiles = 0;
	int32 TerrainCenterTileX = 0;
	int32 TerrainCenterTileY = 0;
	bool bTerrainCentered = false;
	/**
	 * Landscape migration (`world.terrain.landscape`): true once the far LOD field has been
	 * streamed for the current centre while the near chunks are off. In that mode
	 * TerrainMesh->GetChunkCount() is permanently 0, so the legacy "chunks == 0 means first
	 * stream" test would rebuild the LOD field every tick; this flag replaces it.
	 */
	bool bTerrainLandscapePrimed = false;

	/** S41：每个 DefId 实际摆了几个零件（0 = 该 DefId 走占位盒）。 */
	TArray<int32> MachineToPartCount;
	/** 下标 = DefId（不是零件桶下标）。 */
	TArray<bool> MachineBucketIsInserter;
	/** 已经尝试过加载网格的桶（下标 = DefId * 3 + Part），避免每帧 LoadObject 失败重试。 */
	TArray<bool> MachineBucketMeshTried;
	TArray<bool> BeltBucketMeshTried;
	/** S7.5：成功加载的正式美术网格数（0 = 仍全是 BasicShapes 占位）。 */
	int32 LoadedArtMeshes = 0;

	/** S10.3：映射/实例数日志只在第一次同步后打一次。 */
	bool bLoggedArtMapping = false;

	// ---- S6：增量同步 ----
	std::uint64_t LastStructureSignature = 0;
	std::uint32_t LastWorldSerial = 0;
	double LastSyncMs = 0.0;
	double PeakSyncMs = 0.0;
	int32 SyncRebuilds = 0;
	int32 SyncSkips = 0;

	// ---- S10.8：场景内容每帧开销（稳态接近 0，验收日志直接读）----
	double SceneContentTickTotalMs = 0.0;
	double SceneContentTickPeakMs = 0.0;
	std::uint64_t SceneContentTickSamples = 0;
	int32 SceneContentTickRebuilds = 0;
	int32 SceneContentPolls = 0;
	double SceneContentPollAccumulator = 0.0;
	double SceneContentLastLogSeconds = 0.0;
	/** S10.8：机器/传送带结构变化后，道具/节点的避让要重算（不是每帧）。 */
	bool bSceneContentStructureDirty = false;

	// ---- S16：POI 每帧开销 / 提示轮询（稳态接近 0）----
	double PoiTickTotalMs = 0.0;
	double PoiTickPeakMs = 0.0;
	std::uint64_t PoiTickSamples = 0;
	int32 PoiTickRebuilds = 0;
	int32 PoiDiscoveries = 0;
	double PoiPollAccumulator = 0.0;
	double PoiLastLogSeconds = 0.0;

	const World::Game::FSimRuntime* GroundRuntime = nullptr;
};
