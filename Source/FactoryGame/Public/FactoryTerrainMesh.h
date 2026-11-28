// world - S12.5 平滑地形网格 + S24 地形平滑改进（0.5 m 自适应细分 + Catmull-Rom）。
//
// 背景：S2.1 的 TerrainGenerator 早就是噪声/fBm 高度场（5 种 archetype + 河流/湖泊/台地），
// 但表现层一直在用「每 1 m 摆一个 Cube」的方式拼地形，所以画面看起来像 Minecraft。
// 本文件把「世界数据」与「画出来的表面」解耦：
//   - 世界数据仍只读 TerrainGenerator（SampleHeightCm / SampleBiomeWeights），不改高度算法；
//   - 表现层按 64×64 m 区块生成一张**连续高度场网格**；相邻区块共享边界顶点
//     （高度/法线/顶点色逐位一致），因此没有接缝、也没有方块边；
//   - **S24**：顶点间距改为按距离自适应 —— 玩家所在区块 0.5 m（每地块 2×2）、外圈 1 m，
//     3×3 窗口三角形只从 73,728 涨到 98,304（1.33×，仍在需求「≤2×」内）；
//   - **S24**：顶点高度不再直接取地块中心值 + 线性插值，而是对 4×4 个控制点做**双三次
//     Catmull-Rom 插值**（C1 连续，解析梯度）：台地量化的「台阶边」被摊成 S 形缓坡，
//     法线由解析梯度直接给出，区块之间没有光照接缝；
//   - 控制点先生成一次**高斯低通**（表现层 sigma 0.8 m，见 .cpp 的 SmoothingSigmaMeters；S24 的 2.0 m 注释已过时）：
//     S2.1 的沙漠/火山 5–6 m 台地量化只在网格高度上抹平，**世界数据（SampleHeightCm）
//     完全不动**，存档/矿脉/机器落地点仍用原始高度；
//   - 每个顶点写顶点色：R=草、G=沙、B=岩（和为 1），A=高度 0..1；M_Ground 用
//     R/G/B 混合草地/沙地/岩石（见 Content/Art/Materials/M_Ground）。
//
// 流送：UFactoryTerrainMeshComponent 只保留玩家周围 N×N 个 64 m 区块（默认 3×3 = 192 m），
// 玩家跨区块时增删；近处区块开复杂碰撞（complex-as-simple trimesh），远处关掉。
// 玩家跨区块时「中心区块升到 0.5 m / 旧中心降回 1 m」用同一组组件原地重建（不挖空洞）。
//
// 几何约定：顶点落在 tile 中心（tile+0.5 m），区块网格覆盖 [Start, Start+SizeTiles] 的
// SizeTiles+1 条边，所以 64 m 区块的边界顶点同时属于左右两个区块，接缝天然对齐。
// 0.5 m 细区块的外圈边点强制退回 1 m 线性插值（与相邻 1 m 区块的边完全重合），不会有裂缝。
#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "ProceduralMeshComponent.h"

#include "FactorySim/Core/World/TerrainGenerator.h"

#include <atomic>
#include <cstdint>

#include "FactoryTerrainMesh.generated.h"

class UMaterialInterface;

/** 一张地形网格的顶点数据（一个区块或一块照片地形）。 */
struct FACTORYGAME_API FFactoryTerrainMeshData
{
	TArray<FVector> Vertices;
	TArray<int32> Triangles;
	TArray<FVector> Normals;
	TArray<FVector2D> UV0;
	TArray<FLinearColor> VertexColors;
	TArray<FProcMeshTangent> Tangents;

	void Reset();
	int32 TriangleCount() const { return Triangles.Num() / 3; }
};

/**
 * 平滑地形网格生成器（纯数据，可在 -nullrhi 无头进程里跑）。
 *
 * S24 起支持按距离自适应：
 *  - Subdiv = 1：每地块 2 个顶点（1 m 间距，外圈区块）；
 *  - Subdiv = 2：每地块 3 个顶点（0.5 m 间距，玩家所在中心区块）。
 * 顶点高度 = 控制点（1 m 高度场经高斯低通后，再叠加 S24.1/S50 细节谱）的**双三次 Catmull-Rom 插值**；
 * 细区块的外圈边点强制退回 1 m 线性，保证与相邻粗区块逐位重合。
 */
class FACTORYGAME_API FFactoryTerrainMeshBuilder
{
public:
	/**
	 * 生成 SizeTiles×SizeTiles（地块）的平滑高度场。
	 * @param StartTileX/Y 网格左下角全局地块坐标（含）。
	 * @param StepTiles    控制点间距（1 = 1 控制点/米；照片地形用 2 省三角形）。
	 * @param Subdiv       每个控制区间的渲染顶点数：1 = 1 m 间距；2 = 0.5 m 间距。
	 * @param bCatmullRom  true = 双三次 Catmull-Rom（S24）；false = S12.5 线性 + 中心差分法线。
	 * @param ZOffsetCm    整体 Z 偏移（照片地形比 WorldView 低 2 cm 防 z-fighting）。
	 * @param SmoothingSigmaMeters 表现层高斯低通 sigma（世界数据不受影响）。
	 * @param SkirtSides   S45：需要向下拉裙边的边（位掩码，见 ESkirtSide）。相邻不同步长的
	 *                     LOD 环边界一定会在边界线上有 cm～m 级高度差（两套降采样对同一高度场
	 *                     的离散近似不同），裙边把竖直缝隙封住，避免「透光裂缝」。
	 * @param SkirtDepthCm 裙边下垂深度（cm）；0 = 不生成裙边。
	 */
	struct FBuildParams
	{
		int32 StartTileX = 0;
		int32 StartTileY = 0;
		int32 SizeTiles = 64;
		/** S45：矩形块的 Y 边长（0 = 与 SizeTiles 相同 = 正方形，旧调用不变）。 */
		int32 SizeTilesY = 0;
		int32 StepTiles = 1;
		int32 Subdiv = 1;
		bool bCatmullRom = true;
		float ZOffsetCm = 0.0f;
		/** E2c：表现层高斯低通 sigma（米）。运行时可被 cvar `world.terrain.sigma` 覆盖。 */
		float SmoothingSigmaMeters = 0.8f;
		int32 SkirtSides = 0;
		float SkirtDepthCm = 0.0f;
		/**
		 * E2c 台地立面限幅：1 = 格内四角高差 ≥220 cm 的「立面格」退回双线性（硬折边 + 1 格
		 * 倒角），其余格把 Catmull-Rom 的过冲裁到四角范围内；0 = 旧的 C-R（台阶会鼓成圆包）。
		 * cvar `world.terrain.riserclamp` 也能关（A/B 用）。
		 */
		bool bClampRisers = true;
		/**
		 * E2c 立面感知 LOD：1 = 近中景（步长 ≤16 m、单边 ≤96 格的块）若跨台地立面，步长自动
		 * 减半重建一次；踏面逐位常量，平地本来可以降密，但立面掉到粗步长会闪。cvar
		 * `world.terrain.riserlod`。
		 */
		bool bRiserLod = true;
	};

	static void BuildGrid(const World::WorldGen::TerrainGenerator& Terrain, const FBuildParams& Params,
	                      FFactoryTerrainMeshData& Out);

	/**
	 * S24 细节级别 → 生成参数（0 = legacy 1 m 线性/sigma1.5；1 = 1 m Catmull-Rom/sigmaEffective；
	 * 2 = 0.5 m Catmull-Rom/sigmaEffective）。区块生成与 `world.terrain seams` 自检共用。
	 * E2c：sigma 默认 0.8 m（cvar `world.terrain.sigma` 可覆盖），立面格退回双线性。
	 */
	static FBuildParams MakeDetailParams(int32 Detail, int32 StartTileX, int32 StartTileY,
	                                     int32 SizeTiles, int32 StepTiles = 1, float ZOffsetCm = 0.0f);

	/** 旧签名（照片地形用）：StepTiles 控制间距，S24 平滑 + Catmull-Rom。 */
	static void BuildGrid(const World::WorldGen::TerrainGenerator& Terrain, int32 StartTileX,
	                      int32 StartTileY, int32 SizeTiles, int32 StepTiles, float ZOffsetCm,
	                      FFactoryTerrainMeshData& Out);

	/** 网格专用高度平滑：按强度混合原始高度与高斯高度（强度由局部坡度决定）。 */
	static int32 SmoothRenderHeightCm(int32 OriginalHeightCm, int32 SmoothedHeightCm, float Strength);

	/**
	 * 顶点色（S16）：R=平原草、G=沙、B=森林，岩石权重 = 1-(R+G+B)（隐式，和恒为 1）。
	 * 草/沙/岩的含义沿用 S12.5（沙漠+海岸湿沙、火山+深海床、陡坡露岩），
	 * S16 把「森林」从草原里拆出来放进 B 通道，三个主群系的地表色因此可辨。
	 * v4 七群系映射：Alpine（高山露岩）→ 岩石；Lake（湖泊静水）→ 湿沙/深色岩，类比 Ocean。
	 * M_Ground 用 PlainsColor*R + SandColor*G + ForestColor*B + RockColor*(1-R-G-B)。
	 */
	static FLinearColor MakeVertexColor(const World::WorldGen::BiomeWeights& Weights, float NormalZ,
	                                    int32 HeightCm);

	/** 顶点色 A：高度归一化到 0..1（-40 m..78 m）。S12.5 用过；S16 起 A 不再承载权重。 */
	static float HeightToAlpha(int32 HeightCm);

	/**
	 * Z5：地形高度分带（沙滩 / 草甸 / 裸岩 / 雪线）的参数快照。
	 *
	 * 为什么在顶点色里做而不是新材质：M_GroundTerrain_S50 是 z3 的材料（不在本会话边界），
	 * 它把顶点色 R/G/B 解释成「草/沙/森林」三条权重、裸岩隐式 = 1-(R+G+B)。这正好够表达
	 * 高度分带的前三层，所以不需要动材质，P1 远眺就能看到「山脚绿 → 山腰裸岩」。
	 * 雪线只能进 A 通道（材质不读，z3 接雪层时再消费，world.z5.snowalpha 1 才写）。
	 *
	 * 阈值全部来自 world.z5.* CVar：z1 的世界高度分布还在变（v14→v15），编码期写死会过期。
	 */
	struct FZ5Bands
	{
		/** 沙滩带上沿（cm，海平面以上）。 */
		float BeachCm = 600.0f;
		/** 裸岩开始的高度（cm）。 */
		float RockCm = 12000.0f;
		/** 完全裸岩的高度（cm）。 */
		float RockFullCm = 20000.0f;
		/** 雪线（cm）。int16 地形高度上限 327 m，所以夹到 300 m 以内。 */
		float SnowCm = 22000.0f;
		/** 坡度（1-NormalZ）低于此值不出岩。 */
		float SlopeSoft = 0.10f;
		/** 坡度到此刻已是 100% 岩壁。 */
		float SlopeFull = 0.45f;
		/** 0 = 回退 S16 观感（A/B 对照）。 */
		bool bEnabled = true;
		/** 1 = 把雪权重写进顶点色 A（默认不写，A 保持 1，老材质不会改观感）。 */
		bool bSnowAlpha = false;
	};

	/** 从 world.z5.* CVar 读一次当前分带参数。 */
	static FZ5Bands ReadZ5Bands();

	/** 渲染高度：与 S5 方块一致把海床抬到 20 cm，避免被远景地面板（Z=+1 cm）盖住。 */
	static int32 RenderHeightCm(int32 HeightCm);
};

/**
 * S24：地形网格细节级别（`world.terrain.detail 0|1`，也写在 cvar `world.terrain.detail` 里）。
 * - 0 = Legacy：S12.5 行为（全窗口 1 m 线性插值、sigma 1.5 m 高斯），只用于 A/B 对照；
 * - 1 = Smooth（默认）：中心区块 0.5 m + 双三次 Catmull-Rom、外圈 1 m、sigma 0.8 m
 *   （S/E2c 从 2.0 m 降到 0.8 m；`world.terrain.sigma` 可运行时覆盖）。
 * 只影响网格表现；世界数据/存档/矿脉/机器落地点不变。
 */
enum class ETerrainMeshDetailLevel : int32
{
	Legacy = 0,
	Smooth = 1,
};

FACTORYGAME_API int32 GetTerrainMeshDetailLevel();
FACTORYGAME_API void SetTerrainMeshDetailLevel(int32 Level);

/**
 * S45：世界「无距离限制」的流送参数（全部走 cvar，可在运行时用 world.terrain 系命令观测）。
 *
 * - `world.terrain.window`（默认 5）：近景细节窗口 = N×N 个 64 m 区块（N 强制奇数，≥3）。
 *   5×5 = 320 m 见方：中心区块 0.5 m、外圈 1 m。
 * - `world.terrain.lod`（默认 1）：0 = 关掉中景/远场 LOD 环（回到 S24 的 3×3 + 远景平板）。
 * - `world.terrain.lod.farhole`（默认 2048 m）：远场 LOD 场的内洞半宽（锚定在 A 上，不随玩家
 *   逐米移动；玩家离开 A 超过 `world.terrain.lod.rebase` 米时整体重锚一次）。
 * - `world.terrain.lod.range`（默认 8192 m）：远场 LOD 场外半径（题目要求 ≥8 km）。
 * - `world.terrain.lod.farstep`（默认 32 m）：远场 16–32 m 步长（默认取 32，见 S45 报告实测）。
 * - `world.terrain.lod.horizon`（默认 1）：8–16 km 的「地平线裙环」（步长 128 m；只在地面
 *   看不到的范围内兜底航空视角）。
 */
FACTORYGAME_API int32 GetTerrainWindowChunksPerSide();
FACTORYGAME_API int32 GetTerrainLodFieldEnabled();
FACTORYGAME_API void SetTerrainLodFieldEnabled(int32 bEnabled);
FACTORYGAME_API int32 GetTerrainLodFarHoleTiles();
FACTORYGAME_API int32 GetTerrainLodRangeTiles();
FACTORYGAME_API int32 GetTerrainLodFarStepTiles();
FACTORYGAME_API int32 GetTerrainLodRebaseTiles();
FACTORYGAME_API int32 GetTerrainLodHorizonEnabled();

/** S45 v3：近景区块构建模式（0 = worker+分帧 upload 默认；1 = 同步构建，A/B 用）。 */
FACTORYGAME_API int32 GetTerrainNearSyncEnabled();

/**
 * Landscape migration switch (`world.terrain.landscape`, default 1).
 *
 * 1 = a real ULandscape is the ground: AFactoryWorldView does NOT build the procedural NEAR
 *     chunks (FactoryWorldView::UpdateTerrainStreaming skips StreamWindow and clears the
 *     component). The mid/far LOD rings + horizon skirt keep streaming unchanged, so the
 *     background beyond the landscape still has a horizon.
 * 0 = legacy procedural near chunks (S45 behaviour).
 *
 * Nothing gameplay-facing reads the near meshes: collision, machine placement, ore fields,
 * vegetation and water probes all sample TerrainGenerator / FSimRuntime::GroundHeightCm, so the
 * simulated ground is identical in both modes.
 */
FACTORYGAME_API int32 GetTerrainLandscapeEnabled();

/** S45：裙边边位掩码（与 FFactoryTerrainMeshBuilder::FBuildParams::SkirtSides 对应）。 */
enum class ETerrainSkirtSide : int32
{
	South = 1 << 0,
	East = 1 << 1,
	North = 1 << 2,
	West = 1 << 3,
	All = South | East | North | West,
};

/**
 * 一个区块的平滑地形（一个 UProceduralMeshComponent = 1 个 section = 1 次 draw call）。
 * 单独成组件是为了能按区块开关碰撞、按区块增删，而不重建整块地形。
 */
UCLASS(ClassGroup = (World), meta = (BlueprintSpawnableComponent))
class FACTORYGAME_API UFactoryTerrainChunkMesh : public UProceduralMeshComponent
{
	GENERATED_BODY()

public:
	UFactoryTerrainChunkMesh(const FObjectInitializer& ObjectInitializer);

	/**
	 * 生成一块区域。bCollision=true 时创建复杂碰撞（complex-as-simple trimesh）。
	 * @param Detail 0 = S12.5 legacy（1 m 线性）；1 = S24 1 m Catmull-Rom；2 = S24 0.5 m Catmull-Rom。
	 */
	void BuildRegion(const World::WorldGen::TerrainGenerator& Terrain, int32 StartTileX, int32 StartTileY,
	                 int32 SizeTiles, int32 StepTiles, bool bCollision, float ZOffsetCm = 0.0f,
	                 int32 Detail = 1);

	/** S45：中景/远场 LOD 环用完整参数重建（步长、裙边都由调用方给）。 */
	void BuildParams(const World::WorldGen::TerrainGenerator& Terrain,
	                 const FFactoryTerrainMeshBuilder::FBuildParams& Params, bool bCollision);

	/** S45 v2：直接用 worker 线程生成好的顶点数据建 section（远场重锚的 GT 侧只做 upload）。 */
	void BuildFromData(const FFactoryTerrainMeshData& Data, bool bCollision);

	int32 GetTriangleCount() const { return CachedTriangleCount; }
	int32 GetVertexCount() const { return CachedVertexCount; }
	int32 GetDetail() const { return CachedDetail; }
	double GetLastBuildMs() const { return LastBuildMs; }

private:
	int32 CachedTriangleCount = 0;
	int32 CachedVertexCount = 0;
	int32 CachedDetail = 1;
	double LastBuildMs = 0.0;
};

/**
 * 流式平滑地形：持有玩家周围 N×N 个 64 m 区块。
 *
 * - StreamWindow：把窗口对齐到 (CenterTileX,CenterTileY) 所在区块，删除窗口外区块、
 *   把缺少的区块排进 pending；bImmediate=true 时一次建完，否则由 PumpPending 按时间预算
 *   每帧建 1..N 个（避免跨区块时的一次性卡顿）。
 * - 碰撞半径：切比雪夫距离 <= CollisionRadiusChunks 的区块开复杂碰撞（默认 1 → 3×3
 *   全开；5×5 截图窗口只有中间 3×3 有碰撞，外圈关掉）。
 * - 材质：所有区块共用一份地形材质（MI_GroundTerrain）。
 */
UCLASS(ClassGroup = (World), meta = (BlueprintSpawnableComponent))
class FACTORYGAME_API UFactoryTerrainMeshComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	UFactoryTerrainMeshComponent();

	void SetTerrainMaterial(UMaterialInterface* Material);
	UMaterialInterface* GetTerrainMaterial() const { return TerrainMaterial; }

	void SetCollisionRadiusChunks(int32 InRadius);
	int32 GetCollisionRadiusChunks() const { return CollisionRadiusChunks; }

	/** 以 CenterTile 为中心流式生成 ChunksPerSide×ChunksPerSide 个区块（奇数更居中）。 */
	int32 StreamWindow(const World::WorldGen::TerrainGenerator& Terrain, int32 CenterTileX,
	                   int32 CenterTileY, int32 ChunksPerSide, bool bImmediate);

	/**
	 * 推进 pending 区块。bSync=true（瞬移/读档/自检）走原来的同步构建；bSync=false（正常走路）
	 * 走 S45 v3 的 worker 数据构建 + GT 分帧 upload。
	 */
	int32 PumpPending(const World::WorldGen::TerrainGenerator& Terrain, double BudgetMs,
	                  bool bSync = false);

	/** 销毁所有区块（切回方块 / 世界重建 / 角色销毁时用）。 */
	void ClearChunks();

	int32 GetChunkCount() const { return ChunkMeshes.Num(); }
	int32 GetPendingChunkCount() const { return PendingChunks.Num(); }
	int32 GetWindowChunksPerSide() const { return WindowChunksPerSide; }
	int32 GetCenterChunkX() const { return CenterChunkX; }
	int32 GetCenterChunkY() const { return CenterChunkY; }
	int32 GetCenterChunkDetail() const { return CenterChunkDetail; }
	int32 GetTriangleCount() const;
	int32 GetQuadCount() const { return GetTriangleCount() / 2; }
	int32 GetCollisionChunkCount() const;
	double GetLastStreamMs() const { return LastStreamMs; }
	int32 GetLastStreamBuiltChunks() const { return LastStreamBuiltChunks; }
	double GetLastChunkBuildMs() const { return LastChunkBuildMs; }
	double GetPeakChunkBuildMs() const { return PeakChunkBuildMs; }

	/** 一行统计（world.terrain / 日志用）。 */
	FString Describe() const;

	/**
	 * S45：逐区块打印碰撞状态（区块坐标 / CollisionEnabled / BodySetup / 三角形），
	 * 并给出一行汇总（collision=N/Total）。用于验证「玩家所在区块及 8 邻域都有复杂碰撞」。
	 */
	FString DescribeCollision();

	// ---- C2：地形编辑脏块重建（放置压平后只重建受影响的区块）----

	/**
	 * 把叠在 [X0..X1]×[Y0..Y1]（地块，闭区间）上的**已驻留**区块排进重建队列。
	 * 内部按 BuildGrid 的越界采样半径（2 + 高斯半径，默认 4 格）外扩，所以贴着区块边界
	 * 的一格编辑会把相邻区块一起排进来，接缝不会留在旧几何上。
	 * 返回本次新排队的区块数（已在队列里的不重复排）。
	 */
	int32 MarkEditedChunksDirty(int32 X0, int32 Y0, int32 X1, int32 Y1);

	/**
	 * 每帧调用：扫窗口内各区块的 `TerrainGenerator::GetTerrainEdits().GetEditedChunkVersion`，
	 * 和缓存比较，只把**版本变了的那一块**排进重建队列；然后（没有 worker 任务在飞时）
	 * 启动一块重建（worker 生成 + 下一帧 upload）。
	 * 返回本帧启动的重建数。
	 */
	int32 SyncEditedChunks(const World::WorldGen::TerrainGenerator& Terrain, double BudgetMs);

	int32 GetEditDirtyQueueCount() const { return EditDirtyChunks.Num(); }
	int32 GetEditRebuildCount() const { return EditRebuildCount; }
	double GetLastEditRebuildMs() const { return LastEditRebuildMs; }
	double GetPeakEditRebuildMs() const { return PeakEditRebuildMs; }
	/** worker 任务在飞 / 还有排队的编辑块（WorldView 用它决定要不要继续给 Pump 预算）。 */
	bool HasPendingEditRebuild() const { return NearJob.IsValid() || EditDirtyChunks.Num() > 0; }

	/**
	 * C2：读档/重开世界后作废「区块编辑版本」缓存，并把已驻留区块全部排进重建队列。
	 * 读档会把 TerrainEditStore 换成存档里的一份，版本号可能和旧缓存撞上（旧几何留在
	 * 屏幕上），所以这里无条件重建一次（异步，1 块/帧，25 块 ≈ 0.4 s 摊完）。
	 */
	void InvalidateEditVersions();

private:
	/**
	 * S45 v3：一个近景区块的 worker 构建任务。worker 只生成 FFactoryTerrainMeshData
	 * （与同步路径同一个 BuildGrid、同一份 TerrainGenerator 拷贝），GT 只做 upload。
	 */
	struct FNearBuildJob
	{
		/** TerrainGenerator 没有默认构造（只有 Seed/Settings 构造）。 */
		FNearBuildJob() : Terrain(0u) {}

		FFactoryTerrainMeshBuilder::FBuildParams Params;
		TSharedPtr<FFactoryTerrainMeshData> Data;
		World::WorldGen::TerrainGenerator Terrain;
		std::atomic<int32> bDone{0};
		TWeakObjectPtr<UFactoryTerrainChunkMesh> Mesh;
		int32 ChunkX = 0;
		int32 ChunkY = 0;
		int32 Detail = 1;
		bool bCollision = false;
		bool bSpawned = false;
		/** C2：这一块是「地形编辑」触发的重建（统计/日志用）。 */
		bool bEditRebuild = false;
		/** C2：入队时刻（FPlatformTime::Seconds），用于报告「放置→新网格可见」的总耗时。 */
		double QueuedSeconds = 0.0;
		double WorkMs = 0.0;
	};

	void StartChunkJob(const World::WorldGen::TerrainGenerator& Terrain, UFactoryTerrainChunkMesh* Mesh,
	                   int32 ChunkX, int32 ChunkY, int32 Detail, bool bCollision, bool bSpawned,
	                   bool bEditRebuild = false, double QueuedSeconds = 0.0);
	/** 把已完成的 job 数据 upload 成 section；返回 1（成功）/0（无 job 或未完成）。 */
	int32 UploadChunkJob();

	int32 FindChunkIndex(std::int64_t Key) const;
	bool IsNearCenter(int32 ChunkX, int32 ChunkY) const;
	int32 WantedDetailForChunk(int32 ChunkX, int32 ChunkY) const;
	/** S45：窗口最外圈的区块在朝外的那条边上生成裙边，和中景 LOD 环的边界封缝。 */
	int32 SkirtSidesForChunk(int32 ChunkX, int32 ChunkY) const;
	UFactoryTerrainChunkMesh* SpawnChunk(const World::WorldGen::TerrainGenerator& Terrain, int32 ChunkX,
	                                     int32 ChunkY, bool bCollision, bool bSync);
	void RebuildChunkAt(int32 Index, const World::WorldGen::TerrainGenerator& Terrain, int32 ChunkX,
	                    int32 ChunkY, bool bCollision, bool bSync, bool bEditRebuild = false,
	                    double QueuedSeconds = 0.0);
	void RemoveChunkAt(int32 Index, bool bDestroyComponent);

	/** 区块句柄：int64(uint32 X)<<32 | uint32 Y。 */
	static std::int64_t MakeChunkKey(int32 X, int32 Y);

	UPROPERTY(Transient)
	TArray<TObjectPtr<UFactoryTerrainChunkMesh>> ChunkMeshes;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> TerrainMaterial;

	/** S45 v3：组件池——窗口移动时复用 UFactoryTerrainChunkMesh，避免每跨区块创建/销毁 5 个组件
	 *  （实测其衍生 GC/渲染资源回收是 200–300 ms 帧尖峰的主要来源）。 */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UFactoryTerrainChunkMesh>> FreeChunkMeshes;

	/** 与 ChunkMeshes 平行的区块坐标键（非 UPROPERTY：纯 POD）。 */
	TArray<std::int64_t> ChunkKeys;

	/** 与 ChunkMeshes 平行的细节级别（0 legacy / 1 = 1 m CR / 2 = 0.5 m CR）。 */
	TArray<int32> ChunkDetails;

	/** 与 ChunkMeshes 平行的碰撞状态（1 = 已创建复杂碰撞）。中心移动时外圈区块要补/删碰撞。 */
	TArray<uint8> ChunkCollision;

	/** 待生成区块（x,y 为区块坐标；已加载但细节不符的区块也排进来重建）。 */
	TArray<FIntPoint> PendingChunks;

	int32 CenterChunkX = 0;
	int32 CenterChunkY = 0;
	int32 WindowChunksPerSide = 0;
	int32 CollisionRadiusChunks = 1;
	int32 CenterChunkDetail = 2;
	int32 LastStreamBuiltChunks = 0;
	double LastStreamMs = 0.0;
	double LastChunkBuildMs = 0.0;
	double PeakChunkBuildMs = 0.0;

	/** S45 v3：worker 数据构建 / GT upload 的分段耗时（归因用）。 */
	TSharedPtr<FNearBuildJob> NearJob;
	double LastWorkerMs = 0.0;
	double PeakWorkerMs = 0.0;
	double LastUploadMs = 0.0;
	double PeakUploadMs = 0.0;
	int32 AsyncChunksBuilt = 0;

	// ---- C2：地形编辑脏块重建 ----
	/** 待重建的编辑区块（区块坐标，FIFO）。 */
	TArray<FIntPoint> EditDirtyChunks;
	/** 上次见到的区块编辑版本（key = MakeChunkKey）——每帧只比这个数，不扫格子。 */
	TMap<std::int64_t, std::uint64_t> ChunkEditVersions;
	int32 EditRebuildCount = 0;
	double LastEditRebuildMs = 0.0;
	double PeakEditRebuildMs = 0.0;
	double EditQueueSeconds = 0.0;
};

/**
 * S45：中景 / 远场 LOD 场（近景 5×5 窗口之外的「无距离限制」部分）。
 *
 * 结构（全部是**世界对齐的矩形**，相邻层不重叠、只共边）：
 *   - 中景环（跟随玩家）：以玩家所在区块中心 P 为中心的方形环，半径按 2 倍递增
 *     （160→320→640→1280→2560→5120 m），步长 2/4/8/16/32 m；每个环切成 N/S/E/W 四块，
 *     再被**锚定方框 O = A ± FarHole** 裁掉外圈 —— 因此中景环的外边界永远精确落在 O 上，
 *     与远场 LOD 场的内边界逐米重合（远场不需要跟着玩家逐米重建）。
 *   - 远场 LOD 场（锚定）：O 之外到 A ± range 的方形环，步长 world.terrain.lod.farstep
 *     （默认 32 m），N/S 各切两段以守住 PMC 单 section 顶点上限。
 *   - 地平线裙环（锚定、可选）：range 之外到 16 km，步长 128 m，只兜航空视角。
 * 玩家离开锚点 A 超过 rebase 距离时整场重锚（默认 1.888 km 走一次，代价见 S45 报告）。
 *
 * 为什么锚定：远场 8 km、32 m 步长 ≈ 20 万 quad，逐米重建会让 60 fps 目标失守；锚定后
 * 只有中景环随玩家移动重建，且重建按 Pump 预算（≤2.5 ms/帧）摊到多帧。相邻层步长不同，
 * 边界顶点高度不可能逐位相同（同一高度场的不同降采样），所以每块都带下垂裙边封住竖缝。
 */
/**
 * S45 v2：远场/地平线重锚的后台构建任务。
 *
 * 重锚要重建 6 块远场（8 km、32 m 步长 ≈ 20 万 quad）+ 6 块地平线，实测约 0.5–1.0 s 的
 * CPU 采样时间。直接在游戏线程里做就会掉一整帧；这里把**顶点数据生成**放到 worker 线程
 * （TerrainGenerator 只有纯值 Settings、const 采样无共享可变状态），游戏线程每帧只 upload
 * 一块（≈3–5 ms），全部就绪后再一次性切换可见性。旧远场在切换前一直可见。
 */
struct FACTORYGAME_API FFactoryTerrainFarJob
{
	struct FTarget
	{
		int32 Id = 0;
		int32 StartX = 0;
		int32 StartY = 0;
		int32 SizeX = 0;
		int32 SizeY = 0;
		int32 Step = 32;
	};

	/** TerrainGenerator 没有默认构造（只有 Seed/Settings 构造），这里显式给一个占位种子。 */
	FFactoryTerrainFarJob() : Terrain(0u) {}

	TArray<FTarget> Targets;
	/** 与 Targets 平行：worker 一次只生成一块的数据（由 GT 的 BuildingIndex 指示）。 */
	TArray<TSharedPtr<FFactoryTerrainMeshData>> Data;
	/** 生成器拷贝（TerrainGenerator 只含 TerrainSettings，纯值；worker 线程只读采样）。 */
	World::WorldGen::TerrainGenerator Terrain;
	/** 当前在飞的那一块（GT 写；worker 只写 Data[BuildingIndex] 并置 BuildingDone=1）。 */
	std::atomic<int32> BuildingDone{0};
	int32 BuildingIndex = INDEX_NONE;
	int32 NextToBuild = 0;
	int32 UploadedCount = 0;
	int32 Generation = 0;
	int32 AnchorX = 0;
	int32 AnchorY = 0;
};

UCLASS(ClassGroup = (World), meta = (BlueprintSpawnableComponent))
class FACTORYGAME_API UFactoryTerrainLodComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	UFactoryTerrainLodComponent();

	void SetTerrainMaterial(UMaterialInterface* Material);
	UMaterialInterface* GetTerrainMaterial() const { return TerrainMaterial; }

	/**
	 * 重新计算目标 LOD 场并排队重建变化的块。
	 * @param NearChunksPerSide 近景窗口区块数（决定中景环内洞半宽 = Near/2*64 m）。
	 * @return 本次排队的块数。
	 */
	int32 Stream(const World::WorldGen::TerrainGenerator& Terrain, int32 CenterTileX, int32 CenterTileY,
	             int32 NearChunksPerSide, bool bImmediate);

	/** 按预算建 pending 块，返回本次建成数。 */
	int32 Pump(const World::WorldGen::TerrainGenerator& Terrain, double BudgetMs);

	void Clear();

	bool IsEnabled() const;
	int32 GetSlotCount() const { return Slots.Num(); }
	int32 GetBuiltSlotCount() const;
	int32 GetTriangleCount() const;
	int32 GetPendingCount() const { return PendingSlots.Num(); }
	int32 GetAnchorTileX() const { return AnchorX; }
	int32 GetAnchorTileY() const { return AnchorY; }
	int32 GetFarHoleTiles() const { return FarHoleTiles; }
	int32 GetRebaseCount() const { return RebaseCount; }
	/** S45 v2：当前可见远场所属代际（重锚完成 +1，用于验收「重锚窗口」）。 */
	int32 GetActiveFarGeneration() const { return ActiveFarGeneration; }
	/** S45 v2：重锚阶段（idle / building-async / uploading / ring-retrim）。 */
	const TCHAR* GetRebasePhaseText() const { return RebasePhaseText(); }
	/** S45 v2：后台构建 / 待切换 / re-clip 中有事要做（Tick 决定是否给 LOD 预算）。 */
	bool IsRebaseBusy() const { return FarJob.IsValid() || bFarSwapPending; }
	double GetLastStreamMs() const { return LastStreamMs; }
	double GetPeakBuildMs() const { return PeakBuildMs; }
	double GetLastPumpMs() const { return LastPumpMs; }
	double GetPeakPumpMs() const { return PeakPumpMs; }
	int32 GetLastRebaseBuilds() const { return LastRebaseBuilds; }
	int32 GetBuiltTrianglesByRing(int32 RingIndex) const;

	/** 一行统计（world.terrain / 日志用）。 */
	FString Describe() const;

	/**
	 * S45：相邻 LOD 层边界的几何自检（`world.terrain seams` 用）。
	 * 用与真实网格相同的 BuildGrid 参数在边界上各建一小块，报告：
	 * 公共点最大高度差（max_z）与中间顶点相对粗块弦线的最大偏离（chord）；裙边深度 > 两者即无裂缝。
	 */
	FString VerifySeams(const World::WorldGen::TerrainGenerator& Terrain, int32 CenterTileX,
	                    int32 CenterTileY) const;

	// ---- C2：地形编辑脏槽块重建 ----
	/**
	 * 把叠加在 [X0..X1]×[Y0..Y1]（地块）上的**已建**中景/远场槽块标脏并排进 PendingSlots，
	 * 由现有 Pump 预算分帧重建。近景放置时中景环通常不重叠（近景窗口 5×5 区块在外圈之内），
	 * 这个入口是给「远处地形编辑 / 玩家瞬移后放置」兜底的。
	 * 返回排队数。
	 */
	int32 MarkEditedSlotsDirty(int32 X0, int32 Y0, int32 X1, int32 Y1);
	int32 GetEditRebuildCount() const { return EditRebuildCount; }

private:
	/** C2：编辑触发重建的槽块数。 */
	int32 EditRebuildCount = 0;
	/** 一个矩形块（中景环的一边 / 远场的一块 / 地平线的一块）。 */
	struct FSlot
	{
		int32 Id = INDEX_NONE;
		/** 0..RingCount-1 = 中景环；FarRing = 远场；HorizonRing = 地平线裙环。 */
		int32 Kind = 0;
		int32 RingIndex = 0;
		int32 Side = 0;
		int32 Piece = 0;
		int32 StartX = 0;
		int32 StartY = 0;
		int32 SizeTiles = 0;
		int32 SizeTilesY = 0;
		int32 StepTiles = 0;
		int32 SkirtSides = 0;
		/** 远场/地平线槽块的代际（中景环忽略；旧代的槽块在 SwapFarField 里销毁）。 */
		int32 FarGeneration = 0;
		int32 BuiltStartX = 0;
		int32 BuiltStartY = 0;
		int32 BuiltSizeTiles = 0;
		int32 BuiltSizeTilesY = 0;
		int32 BuiltStepTiles = 0;
		bool bWanted = false;
		bool bBuilt = false;
		bool bDirty = false;
		TObjectPtr<UFactoryTerrainChunkMesh> Mesh;
	};

	/** 目标布局：把 Slots 的矩形/步长/是否想要算出来，返回需要重建的块数（bIncludeFar=false 时只管中景环）。 */
	int32 ComputeTargetLayout(int32 CenterTileX, int32 CenterTileY, int32 NearChunksPerSide,
	                          bool bIncludeFar);

	/** 启动远场重锚的后台构建（A_new = snap(P)，生成 6 远场 + 6 地平线的顶点数据）。 */
	void StartFarJob(const World::WorldGen::TerrainGenerator& Terrain, int32 CenterTileX,
	                 int32 CenterTileY);

	/** S45 v4：为 FarJob 的第 Index 块启动一个 worker 任务（同一时刻只有一块在飞，低优先级）。 */
	void LaunchFarBuild(int32 Index);

	/** 每帧 upload 一块后台远场数据（GT 侧 ≈3–5 ms）。返回 upload 数。 */
	int32 PumpFarJob(double BudgetMs);

	/** 后台远场全部就绪后：隐藏/销毁旧代、显示新代、切换到新锚点。 */
	void SwapFarField();

	/** 重锚进行到哪一步（Describe 用）。 */
	const TCHAR* RebasePhaseText() const;
	void MarkPlanChanged();
	int32 FindSlotIndex(int32 Id) const;
	UFactoryTerrainChunkMesh* GetOrCreateSlotMesh(FSlot& Slot);
	void DestroySlotMesh(FSlot& Slot);
	int32 BuildSlot(const World::WorldGen::TerrainGenerator& Terrain, FSlot& Slot);
	float SkirtDepthCmForStep(int32 StepTiles) const;

	/** 槽位网格的 GC 根（Slots 里的裸指针指向这里；组件注册在 Actor 上，Destroy 时同步移除）。 */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UFactoryTerrainChunkMesh>> SlotMeshRefs;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> TerrainMaterial;

	TArray<FSlot> Slots;
	TArray<int32> PendingSlots;

	/** S45 v2：重锚后台任务与代际。 */
	TSharedPtr<FFactoryTerrainFarJob> FarJob;
	int32 FarJobUploaded = 0;
	int32 ActiveFarGeneration = 0;
	int32 PendingFarGeneration = -1;
	int32 NewAnchorX = 0;
	int32 NewAnchorY = 0;
	bool bFarSwapPending = false;
	/** 最近一次 Stream 的中心（Pump 里完成 upload 后要立即按新锚点重排中景环）。 */
	int32 LastCenterTileX = 0;
	int32 LastCenterTileY = 0;
	int32 LastNearChunksPerSide = 0;
	/** 本帧/累计的重锚耗时统计。 */
	int32 RebaseJobCount = 0;
	double LastUploadMs = 0.0;
	double PeakUploadMs = 0.0;

	/** 中景环半径表（地块坐标；RingRadii[0] = 近景窗口半宽，RingCount = Num-1）。 */
	TArray<int32> RingRadii;

	int32 SlotMeshesSize = 0;
	int32 NearHalfExtentTiles = 160;
	int32 RingCount = 0;
	int32 FarHoleTiles = 2048;
	int32 RangeTiles = 8192;
	int32 FarStepTiles = 32;
	int32 RebaseTiles = 1888;
	int32 HorizonOuterTiles = 16384;
	int32 HorizonStepTiles = 128;
	int32 AnchorX = 0;
	int32 AnchorY = 0;
	bool bAnchorValid = false;
	int32 RebaseCount = 0;
	int32 LastRebaseBuilds = 0;
	int32 LastStreamQueued = 0;
	int32 LastBuiltSlotIndex = INDEX_NONE;
	double LastStreamMs = 0.0;
	double LastPumpMs = 0.0;
	double PeakPumpMs = 0.0;
	double PeakBuildMs = 0.0;
};
