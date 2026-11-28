// world - S12.5 平滑地形网格实现（S24：0.5 m 自适应细分 + 双三次 Catmull-Rom）。
#include "FactoryTerrainMesh.h"

#include "FactoryPlayerController.h"
#include "FactorySceneLighting.h"
#include "FactoryWorldView.h"
#include "SimSubsystem.h"

#include "Components/CapsuleComponent.h"
#include "Tasks/Task.h"
#include "Containers/Ticker.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Materials/MaterialInterface.h"
#include "Math/UnrealMathUtility.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

DEFINE_LOG_CATEGORY_STATIC(LogFactoryTerrainMesh, Log, All);

namespace
{
/** 渲染高度下限：与 S5 方块一致（海床抬到 20 cm，否则会被 Z=+1 cm 的远景地面板盖住）。 */
constexpr int32 TerrainRenderFloorCm = 20;

/** 顶点色 A（高度）的映射范围：-40 m..78 m。 */
constexpr float HeightAlphaMinCm = -4000.0f;
constexpr float HeightAlphaMaxCm = 7800.0f;

/**
 * 网格专用高度平滑（表现层；世界数据只读）：
 * S2.1 的沙漠/火山 archetype 会把高度量化成 5 m / 6 m 台地。世界数据必须保留（存档/玩法/
 * 碰撞查询都依赖 SampleHeightCm），但直接画出来就是「一层层 5 m 台阶」。这里只在**表现层**
 * 对 1 m 控制点做一次高斯低通，台阶被摊成自然缓坡；平坦区域的高斯均值等于自身，所以
 * 平原/台地顶面的高度与机器落地点基本不变。
 *
 * S24：sigma 从 1.5 m 提到 2.0 m（台地边缘从约 3–5 m 坡放宽到约 5–7 m），并在控制点上
 * 叠加双三次 Catmull-Rom 插值；Legacy 级别仍用 1.5 m（`world.terrain.detail 0` 的 A/B 对照）。
 *
 * E2c：sigma 2.0 → 0.8。S49 的结论是「波浪感的第二个来源是表现层」—— 2.0 m 高斯把 3–8 m 的
 * 微起伏（±16 cm）和 v5 新做的 4–5.7 m 台地立面一起磨平了。0.8 m 下的 10%–90% 过渡宽度
 * 约 2.0 m（2.0 m 时约 5.1 m），台地立面从「缓坡」变回「立面 + 1 格倒角」；踏面逐位常量，
 * 所以平地看不出区别。0.8 与 1.0 的同机位 A/B 见图 build/e2c/terrain_30m_sigma10.png
 * 与 terrain_30m.png（取更锐的 0.8；1.0 作为 `world.terrain.sigma 1.0` 随时可切回）。
 * A/B 用 cvar `world.terrain.sigma`（0 = 用本默认值），改完 `world.terrain detail 1` 重建。
 * S50 核对：实际生效的默认 sigma 是 0.8 m（本常量 + FBuildParams 默认 0.8f + EffectiveSmoothingSigmaMeters），
 * 头文件里「S24 sigma=2.0 m」的注释已过时。S50 不改 sigma：2.0 m 高斯会把 4–6 m 台地立面和 8 m 微地形一起抹成
 * 「光滑沙丘」（S24.1 的用户反馈），也是 S49 要去掉的「波浪感」来源。平滑感改由细节谱完成（见 TerrainDetailNoiseCm）。
 */
constexpr float SmoothingSigmaMeters = 0.8f;   // turn 30: back to 0.8 - 1.6 m made the rendered surface drift away from the sim height (pawn sank into the ground)
constexpr float LegacySmoothingSigmaMeters = 1.5f;
constexpr float SmoothingStrength = 1.0f;

/**
 * E2c 台地立面判定（1 m 控制格）：S49 的 v5 把立面做成「**1 格内 4–6 m 跳变**」，踏面是逐位
 * 常量。双三次 Catmull-Rom 在这种格上会过冲（台阶顶/底各鼓出一个圆包）—— 所以先把这种格
 * 标成「立面格」，格内退回双线性（= 两个踏面之间的一条直线斜坡，折边 + 1 格倒角），
 * 其余格把 C-R 的过冲裁到四角高度范围内。开关 `world.terrain.riserclamp`。
 */
constexpr float RiserCellSpreadCm = 220.0f;

/** E2c 立面感知 LOD：粗块跨立面时把步长减半（只在近中景、格数受限的块上做）。 */
constexpr int32 RiserLodMaxStepTiles = 16;
constexpr int32 RiserLodMaxCellsPerSide = 96;
constexpr float RiserLodDetectCm = 300.0f;

/**
 * S24.1 写实化：表现层细节噪声（只加在 1 m 控制点上）。
 *
 * S24 的 sigma 2.0 m 低通把台地抹成了「光滑沙丘」，远看像塑料/黏土。真实地表在
 * 坡面上有大量 1–40 m 尺度的起伏（岩层、冲沟、碎石坡），平地才相对平整。这里用
 * 确定性 value noise（40 / 13 / 4.2 / 1.4 m 四个倍频）给**控制点**加
 * 高度扰动，并把振幅按坡度门控：平地约 ±7 cm、陡坡约 ±55 cm。
 *
 * 关键约束：
 *   - 世界数据（TerrainGenerator/SampleHeightCm）完全不动，存档/矿脉/落地点仍用原高度；
 *   - 噪声是世界坐标的纯函数，相邻区块在共享控制点上算出**完全相同**的值 → 接缝不变；
 *   - 只加到 1 m 控制点，0.5 m 细网格用 Catmull-Rom 插值，边界仍按 1 m 线性对齐。
 */
uint32 DetailHash(int32 X, int32 Y, uint32 Salt)
{
	uint32 H = static_cast<uint32>(X) * 0x8DA6B343u;
	H ^= static_cast<uint32>(Y) * 0xD8163841u;
	H ^= Salt * 0xCB1AB31Fu;
	H ^= H >> 13;
	H *= 0x9E3779B1u;
	H ^= H >> 16;
	return H;
}

float DetailRand01(int32 X, int32 Y, uint32 Salt)
{
	return static_cast<float>(DetailHash(X, Y, Salt) & 0x00FFFFFFu) * (1.0f / 16777215.0f);
}

/** 平滑 value noise（quintic 插值），返回 0..1。 */
float DetailNoise01(float X, float Y, uint32 Salt)
{
	const int32 X0 = FMath::FloorToInt(X);
	const int32 Y0 = FMath::FloorToInt(Y);
	const float TX = X - static_cast<float>(X0);
	const float TY = Y - static_cast<float>(Y0);
	const float SX = TX * TX * TX * (TX * (TX * 6.0f - 15.0f) + 10.0f);
	const float SY = TY * TY * TY * (TY * (TY * 6.0f - 15.0f) + 10.0f);
	const float V00 = DetailRand01(X0, Y0, Salt);
	const float V10 = DetailRand01(X0 + 1, Y0, Salt);
	const float V01 = DetailRand01(X0, Y0 + 1, Salt);
	const float V11 = DetailRand01(X0 + 1, Y0 + 1, Salt);
	return FMath::Lerp(FMath::Lerp(V00, V10, SX), FMath::Lerp(V01, V11, SX), SY);
}

/**
 * S50 表现层细节谱（只加在 1 m 控制点上；世界数据不动）。
 *
 * 用户要求「噪声更高、也更平滑」。S24.2 的谱 40/13/4.2/1.4 m = 0.32/0.34/0.22/0.12，峰值增益 18 cm。
 * 其中 1.4 m 八度在 1 m 控制格上欠采样（0.71 cycles/m 高于奈奎斯特 0.5），会混叠成约 3.5 m 的抖动；
 * 4.2 m 八度是坡面「砂纸颗粒」的主要来源。S50 把能量从 1.4/4.2 m 挪到 13/40 m 的大起伏，峰值增益 18 → 30 cm：
 *   峰值（门控 = 1）：40 m 5.76 → 12.0 cm，13 m 6.12 → 12.6 cm，4.2 m 3.96 → 3.6 cm，1.4 m 2.16 → 0；
 *   合计峰值 18.0 → 28.2 cm（+57%）；频段 RMS 9.5 → 17.8 cm（+86%）；坡度 RMS（幅度/波长）1.87 → 1.33（−29%）。
 * A/B：world.terrain.noiseamp（增益，默认 30；18 = S24.2 增益）、world.terrain.noisesmooth
 * （0 = S24.2 旧谱，1 = S50 平滑谱，中间值线性混合）。改完 `world.terrain detail 1` 重建。
 */
struct FTerrainDetailSpectrum
{
	float GainCm = 30.0f;
	float Large = 0.40f;  // 40 m
	float Mid = 0.42f;    // 13 m
	float Fine = 0.12f;   // 4.2 m
	float Finest = 0.0f;  // 1.4 m（S50 平滑谱关闭；仅 Step<=1 的中心/近景块使用）
};

constexpr float DetailGainCmNew = 18.0f;   // turn 34: calmer terrain noise
constexpr float DetailLargeWeightOld = 0.32f;
constexpr float DetailLargeWeightNew = 0.40f;
constexpr float DetailMidWeightOld = 0.34f;
constexpr float DetailMidWeightNew = 0.42f;
constexpr float DetailFineWeightOld = 0.22f;
constexpr float DetailFineWeightNew = 0.12f;
constexpr float DetailFinestWeightOld = 0.12f;
constexpr float DetailFinestWeightNew = 0.0f;

/** S50 细节增益（cm；坡度门控 = 1 时的合计峰值 ≈ 增益 × 0.94，S24.2 = 18）。 */
TAutoConsoleVariable<float> CVarTerrainNoiseAmp(
	TEXT("world.terrain.noiseamp"), DetailGainCmNew,
	TEXT("S50: presentation detail-noise gain (cm, steep-slope peak reference). Default 30; ")
		TEXT("S24.2 used 18. Applies on the next chunk rebuild (world.terrain detail 1)."),
	ECVF_Default);

/** S50 细节谱平滑度：0 = S24.2 旧谱，1 = S50 平滑谱（默认）。 */
TAutoConsoleVariable<float> CVarTerrainNoiseSmooth(
	TEXT("world.terrain.noisesmooth"), 1.0f,
	TEXT("S50: detail spectrum blend 0..1 (0 = S24.2 spectrum 0.32/0.34/0.22/0.12, ")
		TEXT("1 = S50 smooth spectrum 0.40/0.42/0.12/0). Applies on the next chunk rebuild (world.terrain detail 1)."),
	ECVF_Default);

/** 读取 CVar 生成本次构建的细节谱（BuildGrid 每次调用一次，不在逐点循环里读 CVar）。 */
FTerrainDetailSpectrum MakeTerrainDetailSpectrum()
{
	const float Smooth = FMath::Clamp(CVarTerrainNoiseSmooth.GetValueOnAnyThread(), 0.0f, 1.0f);
	FTerrainDetailSpectrum Spec;
	Spec.GainCm = FMath::Max(0.0f, CVarTerrainNoiseAmp.GetValueOnAnyThread());
	Spec.Large = FMath::Lerp(DetailLargeWeightOld, DetailLargeWeightNew, Smooth);
	Spec.Mid = FMath::Lerp(DetailMidWeightOld, DetailMidWeightNew, Smooth);
	Spec.Fine = FMath::Lerp(DetailFineWeightOld, DetailFineWeightNew, Smooth);
	Spec.Finest = FMath::Lerp(DetailFinestWeightOld, DetailFinestWeightNew, Smooth);
	return Spec;
}

float TerrainDetailNoiseCm(const FTerrainDetailSpectrum& Spec, std::int64_t WorldTileX, std::int64_t WorldTileY, float Slope,
                           bool bFinestOctave)
{
	// S24.2：整体平滑回调（用户「改的平滑一点」）。坡面细节从 ±55 cm 降到 ±18 cm，
	// 平地从 ±7 cm 降到 ±2 cm；只保留少量起伏打破「完美平面」，不追求碎石/冲沟的粗粝感。
	const float GateT = FMath::Clamp((Slope - 0.06f) / 0.44f, 0.0f, 1.0f);
	const float Gate = 0.10f + 0.90f * (GateT * GateT * (3.0f - 2.0f * GateT));

	const float X = static_cast<float>(WorldTileX);
	const float Y = static_cast<float>(WorldTileY);
	float N = (DetailNoise01(X / 40.0f, Y / 40.0f, 11u) - 0.5f) * Spec.Large;   // 大起伏
	N += (DetailNoise01(X / 13.0f, Y / 13.0f, 23u) - 0.5f) * Spec.Mid;        // 中尺度
	N += (DetailNoise01(X / 4.2f, Y / 4.2f, 37u) - 0.5f) * Spec.Fine;          // 细起伏
	if (bFinestOctave && Spec.Finest > 0.0f)
	{
		N += (DetailNoise01(X / 1.4f, Y / 1.4f, 53u) - 0.5f) * Spec.Finest;       // 颗粒
	}
	return N * 2.0f * Spec.GainCm * Gate;
}

/** PMC 单 section 的安全上限（16 位索引；留余量）。 */
constexpr int32 MaxSectionVertices = 60000;

/**
 * S24 地形细节级别（控制台变量，world.terrain detail 0|1 的同名开关）：
 * 0 = S12.5 legacy（1 m 线性、sigma 1.5 m）；1 = S24（中心区块 0.5 m + Catmull-Rom、sigma 0.8 m）。
 */
TAutoConsoleVariable<int32> CVarTerrainMeshDetailLevel(
    TEXT("world.terrain.detail"), 1,
    TEXT("S24: terrain mesh detail. 0 = S12.5 legacy (1 m linear, sigma 1.5 m); ")
        TEXT("1 = S/E2c (0.5 m center chunk + Catmull-Rom, sigma 0.8 m; world.terrain.sigma overrides)."),
    ECVF_Default);

/**
 * E2c 表现层 sigma（米，运行时 A/B 用）。0 = 用编译期默认（SmoothingSigmaMeters）。
 * 改完要重建当前窗口才生效：`world.terrain.sigma 0.8` → `world.terrain detail 1`。
 * 只影响网格表现；世界数据（SampleHeightCm）/存档/落地点都不变。
 */
TAutoConsoleVariable<float> CVarTerrainSigma(
    TEXT("world.terrain.sigma"), 0.0f,
    TEXT("E2c: presentation-only gaussian sigma (m) of the terrain mesh; 0 = built-in default ")
        TEXT("(0.8 m). Applies on the next chunk rebuild (world.terrain detail 1)."),
    ECVF_Default);

/** E2c 台地立面限幅：1 = 立面格退回双线性（硬边 + 微倒角）；0 = 旧的 C-R 过冲（A/B 对照）。 */
TAutoConsoleVariable<int32> CVarTerrainRiserClamp(
    TEXT("world.terrain.riserclamp"), 1,
    TEXT("E2c: 1 = clamp Catmull-Rom at terrace risers (linear cell = hard edge + micro bevel); ")
        TEXT("0 = legacy overshoot (A/B only)."),
    ECVF_Default);

/** E2c 立面感知 LOD：1 = 跨立面的近中景块步长减半；0 = 关（A/B 对照）。 */
TAutoConsoleVariable<int32> CVarTerrainRiserLod(
    TEXT("world.terrain.riserlod"), 1,
    TEXT("E2c: 1 = halve the step of near/mid LOD blocks that straddle a terrace riser; 0 = off."),
    ECVF_Default);

/** 当前生效的表现层 sigma（米）：cvar 覆盖 > 0 时用它，否则用编译期默认。 */
float EffectiveSmoothingSigmaMeters()
{
	const float Override = CVarTerrainSigma.GetValueOnAnyThread();
	return Override > 0.0f ? Override : SmoothingSigmaMeters;
}

bool IsTerrainRiserClampEnabled()
{
	return CVarTerrainRiserClamp.GetValueOnAnyThread() != 0;
}

bool IsTerrainRiserLodEnabled()
{
	return CVarTerrainRiserLod.GetValueOnAnyThread() != 0;
}

float SmoothStep01(float Edge0, float Edge1, float Value)
{
	const float T = FMath::Clamp((Value - Edge0) / FMath::Max(1.0e-4f, Edge1 - Edge0), 0.0f, 1.0f);
	return T * T * (3.0f - 2.0f * T);
}

void BuildSmoothNormal(float Dx, float Dy, FVector& OutNormal, FVector& OutTangentX)
{
	OutNormal = FVector(-Dx, -Dy, 1.0f).GetSafeNormal();
	OutTangentX = FVector(1.0f, 0.0f, Dx).GetSafeNormal();
}

/**
 * 均匀 Catmull-Rom 基函数（张力 0.5）的 4 个权重，以及它们对 t 的导数。
 * 权重和为 1；t=0/1 时分别精确等于 P1/P2（插值性），一阶导在节点两侧相等（C1）。
 */
void CatmullRomWeights(float T, float (&OutW)[4])
{
	const float T2 = T * T;
	const float T3 = T2 * T;
	OutW[0] = 0.5f * (-T + 2.0f * T2 - T3);
	OutW[1] = 0.5f * (2.0f - 5.0f * T2 + 3.0f * T3);
	OutW[2] = 0.5f * (T + 4.0f * T2 - 3.0f * T3);
	OutW[3] = 0.5f * (-T2 + T3);
}

void CatmullRomWeightDerivatives(float T, float (&OutD)[4])
{
	const float T2 = T * T;
	OutD[0] = 0.5f * (-1.0f + 4.0f * T - 3.0f * T2);
	OutD[1] = 0.5f * (-10.0f * T + 9.0f * T2);
	OutD[2] = 0.5f * (1.0f + 8.0f * T - 9.0f * T2);
	OutD[3] = 0.5f * (-2.0f * T + 3.0f * T2);
}

/** 一个渲染顶点由 Catmull-Rom 曲面求出的高度（cm）与两个方向的梯度（cm / 控制点间距）。 */
struct FSurfaceSample
{
	float HeightCm = 0.0f;
	float GradientX = 0.0f;
	float GradientY = 0.0f;
};
} // namespace

int32 GetTerrainMeshDetailLevel()
{
	return CVarTerrainMeshDetailLevel.GetValueOnGameThread() != 0 ? 1 : 0;
}

void SetTerrainMeshDetailLevel(int32 Level)
{
	CVarTerrainMeshDetailLevel->Set(Level != 0 ? 1 : 0, ECVF_SetByConsole);
}

// ---------------------------------------------------------------------------
// S45：无距离限制 —— 近景窗口 / 中景环 / 远场 LOD 场的参数（全部可 cvar 调，报告里有实测依据）
// ---------------------------------------------------------------------------

namespace
{
/** 近景细节窗口：N×N 个 64 m 区块（5 → 320 m 见方；题目要求 ≥5）。 */
TAutoConsoleVariable<int32> CVarTerrainWindow(
    TEXT("world.terrain.window"), 5,
    TEXT("S45: near-field detail window in 64 m chunks (odd, >=3; 5 = 320 m square)."),
    ECVF_Default);

/** 中景/远场 LOD 场开关（0 = 回到 S24：只有 3×3/5×5 近景 + 远景平板）。 */
TAutoConsoleVariable<int32> CVarTerrainLod(
    TEXT("world.terrain.lod"), 1,
    TEXT("S45: 0 = disable the mid/far LOD field (S24 fallback); 1 = enabled."), ECVF_Default);

/** 远场 LOD 场内洞半宽（米，锚定在 A 上；中景环外边界精确落在这里）。 */
TAutoConsoleVariable<int32> CVarTerrainLodFarHole(
    TEXT("world.terrain.lod.farhole"), 2048,
    TEXT("S45: far LOD field hole half-extent in meters (anchored, multiple of 32)."), ECVF_Default);

/** 远场 LOD 场外半径（米）。 */
TAutoConsoleVariable<int32> CVarTerrainLodRange(
    TEXT("world.terrain.lod.range"), 8192,
    TEXT("S45: far LOD field outer radius in meters (>= 8192)."), ECVF_Default);

/** 远场步长（米）。 */
TAutoConsoleVariable<int32> CVarTerrainLodFarStep(
    TEXT("world.terrain.lod.farstep"), 32,
    TEXT("S45: far LOD sampling step in meters (16..32; 32 default)."), ECVF_Default);

/**
 * 重锚距离（米）：玩家离锚点超过这个距离时整场重锚一次。必须 < FarHole-160，
 * 否则近景窗口会跑出远场内洞、与远场 32 m 地形重叠。默认 1600 对 2048 内洞留 288 m 余量。
 */
TAutoConsoleVariable<int32> CVarTerrainLodRebase(
    TEXT("world.terrain.lod.rebase"), 4096,   // turn 51: no re-anchoring - the world is a fixed large map
    TEXT("S45: re-anchor the far LOD field when the player is farther than this (meters)."),
    ECVF_Default);

/** 8 km 之外的地平线裙环（航空视角兜底；地面看不到）。 */
TAutoConsoleVariable<int32> CVarTerrainLodHorizon(
    TEXT("world.terrain.lod.horizon"), 1,
    TEXT("S45: 1 = add a 8..16 km horizon apron (128 m step) so high cameras never see the edge."),
    ECVF_Default);

int32 ClampOddWindow(int32 Value)
{
	const int32 Clamped = FMath::Clamp(Value, 3, 9);
	return (Clamped % 2 == 0) ? Clamped - 1 : Clamped;
}

int32 RoundToMultiple(int32 Value, int32 Multiple)
{
	const int32 SafeMultiple = FMath::Max(1, Multiple);
	return FMath::RoundToInt(static_cast<float>(Value) / static_cast<float>(SafeMultiple)) * SafeMultiple;
}
} // namespace

int32 GetTerrainWindowChunksPerSide()
{
	return ClampOddWindow(CVarTerrainWindow.GetValueOnGameThread());
}

int32 GetTerrainLodFieldEnabled()
{
	return CVarTerrainLod.GetValueOnGameThread() != 0 ? 1 : 0;
}

void SetTerrainLodFieldEnabled(int32 bEnabled)
{
	CVarTerrainLod->Set(bEnabled != 0 ? 1 : 0, ECVF_SetByConsole);
}

int32 GetTerrainLodFarHoleTiles()
{
	const int32 Tiles = FMath::Clamp(CVarTerrainLodFarHole.GetValueOnGameThread(), 256, 8192);
	return RoundToMultiple(Tiles, 32);
}

int32 GetTerrainLodRangeTiles()
{
	const int32 Tiles = FMath::Clamp(CVarTerrainLodRange.GetValueOnGameThread(), 4096, 32768);
	return RoundToMultiple(Tiles, 32);
}

int32 GetTerrainLodFarStepTiles()
{
	return FMath::Clamp(CVarTerrainLodFarStep.GetValueOnGameThread(), 8, 128);
}

int32 GetTerrainLodRebaseTiles()
{
	const int32 Tiles = FMath::Clamp(CVarTerrainLodRebase.GetValueOnGameThread(), 256, 4096);
	return RoundToMultiple(Tiles, 32);
}

int32 GetTerrainLodHorizonEnabled()
{
	return CVarTerrainLodHorizon.GetValueOnGameThread() != 0 ? 1 : 0;
}

// S45 v3：A/B 开关——0（默认）= 近景区块 worker 生成 + GT 分帧 upload；1 = 回到 v2 的同步构建。
namespace
{
TAutoConsoleVariable<int32> CVarTerrainNearSync(
    TEXT("world.terrain.nearsync"), 1,
    TEXT("S45 v3: 1 = synchronous near-chunk BuildGrid (v2 A/B), 0 = worker build + budgeted upload."),
    ECVF_Default);
} // namespace

int32 GetTerrainNearSyncEnabled()
{
	return CVarTerrainNearSync.GetValueOnGameThread() != 0 ? 1 : 0;
}

// Landscape migration: 1 (default) = the ground is a real ULandscape, so the procedural NEAR
// chunks are not built at all; 0 = the legacy procedural near window. The mid/far LOD rings stay
// on in both modes (they are the horizon beyond the 8 km landscape). Ground collision and every
// gameplay query (FSimRuntime::GroundHeightCm) read TerrainGenerator, never the chunk meshes, so
// flipping this does not move the simulated ground.
namespace
{
TAutoConsoleVariable<int32> CVarTerrainLandscape(
    TEXT("world.terrain.landscape"), 0,   // turn 52: 0 until a Landscape actor exists (creation is editor-manual)
    TEXT("Landscape migration: 1 = ULandscape is the ground (procedural near chunks off, far LOD "
         "rings stay on); 0 = legacy procedural near chunks. Applies on the next terrain stream "
         "(toggle and walk one chunk, or world.terrain detail 1)."),
    ECVF_Default);
} // namespace

int32 GetTerrainLandscapeEnabled()
{
	return CVarTerrainLandscape.GetValueOnGameThread() != 0 ? 1 : 0;
}

// S45 v3：近景 3×3 区块的复杂碰撞开关。默认 1；只在归因实验里关掉（world.terrain.nearcollision 0）
// 用来分离「碰撞 cook/收尾」与「几何/上传」对帧时间的贡献。
namespace
{
TAutoConsoleVariable<int32> CVarTerrainNearCollision(
    TEXT("world.terrain.nearcollision"), 1,
    TEXT("S45 v3: near-window complex collision (default 1; 0 only for frame-time attribution)."),
    ECVF_Default);
} // namespace

static int32 GetTerrainNearCollisionEnabled()
{
	return CVarTerrainNearCollision.GetValueOnGameThread() != 0 ? 1 : 0;
}

void FFactoryTerrainMeshData::Reset()
{
	Vertices.Reset();
	Triangles.Reset();
	Normals.Reset();
	UV0.Reset();
	VertexColors.Reset();
	Tangents.Reset();
}

int32 FFactoryTerrainMeshBuilder::RenderHeightCm(int32 HeightCm)
{
	return FMath::Max(HeightCm, TerrainRenderFloorCm);
}

int32 FFactoryTerrainMeshBuilder::SmoothRenderHeightCm(int32 OriginalHeightCm, int32 SmoothedHeightCm,
                                                       float Strength)
{
	const int32 Blended = FMath::RoundToInt(
	    FMath::Lerp(static_cast<float>(OriginalHeightCm), static_cast<float>(SmoothedHeightCm),
	                FMath::Clamp(Strength, 0.0f, 1.0f)));
	return RenderHeightCm(Blended);
}

float FFactoryTerrainMeshBuilder::HeightToAlpha(int32 HeightCm)
{
	return FMath::Clamp((static_cast<float>(HeightCm) - HeightAlphaMinCm) /
	                        (HeightAlphaMaxCm - HeightAlphaMinCm),
	                    0.0f, 1.0f);
}

// ---------------------------------------------------------------------------------------
// Z5：地形分带（沙滩 / 草甸 / 裸岩 / 雪线）。
//
// 原来的地表颜色只有一个维度：群系（平原/森林/沙漠→绿、海洋/湖泊→沙、火山/高山→岩）
// 再加一条陡坡露岩。旷野之息的远景观感靠的是**高度分带**——同一座山从下到上是草甸、
// 裸岩、雪，而跟群系无关。所以 MakeVertexColor 增加高度 + 坡度两个维度，阈值对齐 z1 的
// 世界档案（build/z1/o1_profile.json：land p50 24 m / p90 56 m / p99 233 m，alpine 峰 300 m）。
//
// 通道契约不能改（M_GroundTerrain_S50 是 z3 的材料，不在本会话边界）：
//   R = 草甸(平原)  G = 沙滩  B = 草甸(森林)  裸岩 = 1-(R+G+B)（隐式）
//   A = 雪权重，默认不写（保持 1）；world.z5.snowalpha 1 才写，留给 z3 的雪层消费。
//
// 阈值全部 CVar：z1 的世界生成还在迭代（v14→v15 高度分布每次都会动），编码期写死会立刻过期。
// world.z5.band 0 回退 S16 观感，用于 A/B 与归因。
// ---------------------------------------------------------------------------------------
namespace
{
TAutoConsoleVariable<int32> CVarZ5Band(
    TEXT("world.z5.band"), 1,
    TEXT("Z5 terrain banding: 1 = height/slope bands (beach/meadow/rock/snow); 0 = legacy S16 colors."),
    ECVF_Cheat);
TAutoConsoleVariable<float> CVarZ5BeachCm(
    TEXT("world.z5.beach"), 600.0f,
    TEXT("Z5: beach band top height above sea level (cm)."), ECVF_Cheat);
TAutoConsoleVariable<float> CVarZ5RockCm(
    TEXT("world.z5.rock"), 12000.0f,
    TEXT("Z5: bare-rock band starts at this height (cm)."), ECVF_Cheat);
TAutoConsoleVariable<float> CVarZ5RockFullCm(
    TEXT("world.z5.rockfull"), 20000.0f,
    TEXT("Z5: height (cm) where the ground is 100% bare rock."), ECVF_Cheat);
TAutoConsoleVariable<float> CVarZ5SnowCm(
    TEXT("world.z5.snow"), 22000.0f,
    TEXT("Z5: snowline (cm). Clamped to 30000: FTerrainSample::HeightCm is int16 (327 m ceiling)."),
    ECVF_Cheat);
TAutoConsoleVariable<float> CVarZ5SlopeSoft(
    TEXT("world.z5.slopesoft"), 0.10f,
    TEXT("Z5: slope (1-NormalZ) below which no rock appears."), ECVF_Cheat);
TAutoConsoleVariable<float> CVarZ5SlopeFull(
    TEXT("world.z5.slopefull"), 0.45f,
    TEXT("Z5: slope (1-NormalZ) that is fully bare rock."), ECVF_Cheat);
TAutoConsoleVariable<int32> CVarZ5SnowAlpha(
    TEXT("world.z5.snowalpha"), 0,
    TEXT("Z5: 1 = write the snow weight into vertex color A (for z3's snow layer); 0 = keep A = 1."),
    ECVF_Cheat);
} // namespace

FFactoryTerrainMeshBuilder::FZ5Bands FFactoryTerrainMeshBuilder::ReadZ5Bands()
{
	FZ5Bands Bands;
	Bands.bEnabled = CVarZ5Band.GetValueOnGameThread() != 0;
	Bands.BeachCm = FMath::Clamp(CVarZ5BeachCm.GetValueOnGameThread(), 0.0f, 4000.0f);
	Bands.RockCm = FMath::Clamp(CVarZ5RockCm.GetValueOnGameThread(), 0.0f, 30000.0f);
	Bands.RockFullCm = FMath::Clamp(CVarZ5RockFullCm.GetValueOnGameThread(), Bands.RockCm, 32700.0f);
	Bands.SnowCm = FMath::Clamp(CVarZ5SnowCm.GetValueOnGameThread(), 0.0f, 30000.0f);
	Bands.SlopeSoft = FMath::Clamp(CVarZ5SlopeSoft.GetValueOnGameThread(), 0.0f, 1.0f);
	Bands.SlopeFull = FMath::Clamp(CVarZ5SlopeFull.GetValueOnGameThread(), Bands.SlopeSoft, 1.0f);
	Bands.bSnowAlpha = CVarZ5SnowAlpha.GetValueOnGameThread() != 0;
	return Bands;
}

namespace
{
/**
 * 每帧一份 CVar 快照：一个 320 地块的区块有 ~12 万顶点，每个顶点读 8 个 CVar 就是 1 ms 级
 * 的浪费。thread_local（worker 线程也会跑 BuildGrid），按 GFrameCounter 失效。
 */
const FFactoryTerrainMeshBuilder::FZ5Bands& CachedZ5Bands()
{
	thread_local FFactoryTerrainMeshBuilder::FZ5Bands Cached;
	thread_local std::uint64_t CachedFrame = ~static_cast<std::uint64_t>(0);
	if (CachedFrame != GFrameCounter)
	{
		Cached = FFactoryTerrainMeshBuilder::ReadZ5Bands();
		CachedFrame = GFrameCounter;
	}
	return Cached;
}
} // namespace

FLinearColor FFactoryTerrainMeshBuilder::MakeVertexColor(const World::WorldGen::BiomeWeights& Weights,
                                                         float NormalZ, int32 HeightCm)
{
	const float Plains = static_cast<float>(Weights[World::WorldGen::Biome::Plains]) / 255.0f;
	const float Forest = static_cast<float>(Weights[World::WorldGen::Biome::Forest]) / 255.0f;
	const float Desert = static_cast<float>(Weights[World::WorldGen::Biome::Desert]) / 255.0f;
	const float Volcano = static_cast<float>(Weights[World::WorldGen::Biome::Volcano]) / 255.0f;
	const float Ocean = static_cast<float>(Weights[World::WorldGen::Biome::Ocean]) / 255.0f;
	const float Alpine = static_cast<float>(Weights[World::WorldGen::Biome::Alpine]) / 255.0f;
	const float Lake = static_cast<float>(Weights[World::WorldGen::Biome::Lake]) / 255.0f;

	// S16：三个主群系各有自己的地表色，由顶点色三通道 + 隐式岩石权重表达：
	//   R = 平原草（浅黄绿）  G = 沙（暖沙色）  B = 森林（深绿）
	//   岩石权重 = 1 - (R+G+B)（火山/深海床/陡坡），M_Ground 用
	//   FinalColor = Plains*R + Sand*G + Forest*B + Rock*(1-R-G-B) 混合。
	// 四类权重仍然和恒为 1，所以过渡带（权重连续变化）是一段连续的色彩梯度。
	// v4 新群系映射：Alpine（高山露岩）计入 Rock；Lake（湖泊静水）类比 Ocean 计入 Sand+Rock。
	// turn 4: 黄色地表（沙）只在靠近水的地方出现：沙 = 海洋/湖泊权重，沙漠并入绿色。
	float Green = Plains + Forest + Desert;
	float Sand = Ocean + Lake;
	float Rock = Volcano + Alpine;

	// 陡坡露岩：法线越平（NormalZ 越小）越像岩壁。台地/火山口的 5–6 m 台阶因此会有
	// 岩石色，而不是给整块台地刷上草色。S16：露岩从「绿色」里按比例扣，通道和仍是 1。
	const float Slope = FMath::Clamp(1.0f - NormalZ, 0.0f, 1.0f);
	const FZ5Bands Bands = CachedZ5Bands();

	if (!Bands.bEnabled)
	{
		// ---- S16 legacy（world.z5.band 0）：逐位保持原观感，用于 A/B 与归因 ----
		const float SlopeRock = SmoothStep01(0.12f, 0.50f, Slope);
		const float GreenLegacy = Green;
		Rock += Green * SlopeRock;
		Green *= (1.0f - SlopeRock);

		float Sum = Green + Sand + Rock;
		if (Sum <= 1.0e-4f)
		{
			Green = 1.0f;
			Sand = 0.0f;
			Rock = 0.0f;
			Sum = 1.0f;
		}
		Green /= Sum;
		Sand /= Sum;
		Rock /= Sum;

		const float ForestShare =
		    GreenLegacy > 1.0e-4f ? FMath::Clamp(Forest / GreenLegacy, 0.0f, 1.0f) : 0.0f;
		return FLinearColor(Green * (1.0f - ForestShare), Sand, Green * ForestShare, 1.0f);
	}

	// ---- Z5：高度 + 坡度分带 ----
	const float Height = static_cast<float>(HeightCm);
	const float GreenBefore = Green;

	// 1) 沙滩：贴着水线的一圈（低海拔 + 海洋/湖泊群系权重，两者天然同向）。
	const float BeachByHeight = 1.0f - SmoothStep01(Bands.BeachCm * 0.45f, Bands.BeachCm, Height);
	float Beach = FMath::Max(BeachByHeight, Sand);

	// 2) 裸岩：高度带与坡度带取大值。缓坡的高处是裸岩台地，陡壁是岩壁，两种都进岩层
	//    （材质那边还有一条 slope 权重，会把岩壁再压一层纹理，见 M_GroundTerrain_S50）。
	const float RockByHeight = SmoothStep01(Bands.RockCm, Bands.RockFullCm, Height);
	const float RockBySlope = SmoothStep01(Bands.SlopeSoft, Bands.SlopeFull, Slope);
	float RockW = FMath::Max(RockByHeight, RockBySlope * 0.92f);
	RockW = FMath::Max(RockW, Rock); // 火山 / 高山群系本身就是露岩

	// 3) 雪：雪线上下各一段过渡；陡壁挂不住雪（保留裸岩），雪线才不会糊成一片白。
	const float SnowBandCm = FMath::Max(Bands.SnowCm * 0.06f, 200.0f);
	const float SnowByHeight = SmoothStep01(Bands.SnowCm - SnowBandCm, Bands.SnowCm + SnowBandCm, Height);
	const float SnowW = SnowByHeight * (1.0f - 0.65f * SmoothStep01(0.45f, 0.70f, Slope));

	// 4) 合成：雪盖岩、岩压沙、沙压草（高处优先），四条带权重归一到 1。
	RockW *= (1.0f - SnowW * 0.85f);
	Beach *= (1.0f - FMath::Max(RockW, SnowW));
	float Grass = FMath::Max(0.0f, 1.0f - Beach - RockW - SnowW);
	float Total = Grass + Beach + RockW + SnowW;
	if (Total <= 1.0e-4f)
	{
		Grass = 1.0f;
		Beach = 0.0f;
		Total = 1.0f;
	}
	Grass /= Total;
	Beach /= Total;
	const float SnowFrac = FMath::Clamp(SnowW / Total, 0.0f, 1.0f);

	// 森林在草甸里的占比沿用群系权重；群系全是水/岩时给个默认值，避免草甸整体偏暗。
	const float ForestShare = GreenBefore > 1.0e-4f ? FMath::Clamp(Forest / GreenBefore, 0.0f, 1.0f) : 0.35f;

	// 5) 抖动：顶点色走 FColor(8-bit) 存储，分带权重在缓坡上是**连续**变化的（每米 ~0.01），
	//    于是量化台阶会沿三角形边连成等高线，近景看起来就是一层 1–1.5 m 的对角交叉网
	//    （A/B 实测：world.z5.band 0 时消失）。用 ±1.5 LSB 的哈希抖动把这些等高线打散成噪声，
	//    视觉上不可见，但台阶没了。哈希源是高度(cm)与法线Z，相邻顶点天然去相关。
	FLinearColor Result(Grass * (1.0f - ForestShare), Beach, Grass * ForestShare,
	                    Bands.bSnowAlpha ? SnowFrac : 1.0f);
	if (Bands.bEnabled)
	{
		uint32 H = static_cast<uint32>(HeightCm) * 2654435761u;
		H ^= static_cast<uint32>(FMath::Clamp(NormalZ, -1.0f, 1.0f) * 65535.0f) * 2246822519u;
		H ^= H >> 13;
		const float D0 = (static_cast<float>((H >> 0) & 255u) / 255.0f - 0.5f) * 3.0f / 255.0f;
		const float D1 = (static_cast<float>((H >> 8) & 255u) / 255.0f - 0.5f) * 3.0f / 255.0f;
		const float D2 = (static_cast<float>((H >> 16) & 255u) / 255.0f - 0.5f) * 3.0f / 255.0f;
		Result = FLinearColor(Result.R + D0, Result.G + D1, Result.B + D2, Result.A);
	}
	return Result;
}

// S45 的新 BuildGrid：把 X/Y 分开，支持矩形块（中景环的一条边不是正方形）。
// 旧版是 SizeTiles 正方形；现在 SizeTilesY=0 时退回正方形，旧调用完全不变。
namespace
{
} // namespace

void FFactoryTerrainMeshBuilder::BuildGrid(const World::WorldGen::TerrainGenerator& Terrain,
                                           const FBuildParams& Params, FFactoryTerrainMeshData& Out)
{
	Out.Reset();

	// S45：远场 LOD 块可以很大（8 km 环、32 m 步长），所以上限从 1024/8 放宽到 16384/128。
	const int32 SizeX = FMath::Clamp(Params.SizeTiles, 1, 16384);
	const int32 SizeY = FMath::Clamp(Params.SizeTilesY > 0 ? Params.SizeTilesY : Params.SizeTiles, 1, 16384);
	const int32 Step = FMath::Clamp(Params.StepTiles, 1, 128);
	const int32 Subdiv = FMath::Clamp(Params.Subdiv, 1, 4);
	const int32 QuadsX = FMath::Max(1, SizeX / Step);
	const int32 QuadsY = FMath::Max(1, SizeY / Step);

	// ---- 0. E2c 立面感知 LOD ----
	// 踏面是逐位常量，平地本来可以降密；但**立面/悬崖必须留在细步长**，否则台阶边界在相邻
	// LOD 环重建时会闪。这里在粗块（步长 2..16 m、单边 ≤96 格）上先用同样的步长栅格扫一遍
	// 邻格高差，发现跨立面就把步长减半重建一次（只降一级，避免无限递归）。
	{
		const int32 NewStep = Step / 2;
		if (Params.bRiserLod && IsTerrainRiserLodEnabled() && Step >= 2 &&
		    Step <= RiserLodMaxStepTiles && QuadsX <= RiserLodMaxCellsPerSide &&
		    QuadsY <= RiserLodMaxCellsPerSide && NewStep >= 1 && SizeX % NewStep == 0 &&
		    SizeY % NewStep == 0)
		{
			// 隔一个栅格采样（≤ ~48×48 次），足以发现「跨立面」—— 立面本身是 1 格跳变。
			int32 RiserHits = 0;
			int32 PreviousRow[64] = {0};
			int32 PreviousRowValid = 0;
			const int32 SampleCountX = FMath::Min(QuadsX, 48);
			const int32 SampleCountY = FMath::Min(QuadsY, 48);
			const int32 SampleStrideX = FMath::Max(1, QuadsX / FMath::Max(1, SampleCountX));
			const int32 SampleStrideY = FMath::Max(1, QuadsY / FMath::Max(1, SampleCountY));
			for (int32 SampleY = 0; SampleY <= SampleCountY && RiserHits < 2; ++SampleY)
			{
				int32 CurrentRow[64] = {0};
				int32 CurrentRowValid = 0;
				for (int32 SampleX = 0; SampleX <= SampleCountX; ++SampleX)
				{
					const std::int64_t WorldX = static_cast<std::int64_t>(Params.StartTileX) +
					                            static_cast<std::int64_t>(SampleX) * SampleStrideX * Step;
					const std::int64_t WorldY = static_cast<std::int64_t>(Params.StartTileY) +
					                            static_cast<std::int64_t>(SampleY) * SampleStrideY * Step;
					const int32 Height = static_cast<int32>(Terrain.SampleHeightCm(WorldX, WorldY));
					if (SampleX < 64)
					{
						CurrentRow[SampleX] = Height;
						++CurrentRowValid;
					}
					if (SampleX > 0 && SampleX - 1 < 64 &&
					    FMath::Abs(Height - CurrentRow[SampleX - 1]) >=
					        FMath::RoundToInt(RiserLodDetectCm))
					{
						++RiserHits;
					}
					if (PreviousRowValid > 0 && SampleX < PreviousRowValid &&
					    FMath::Abs(Height - PreviousRow[SampleX]) >=
					        FMath::RoundToInt(RiserLodDetectCm))
					{
						++RiserHits;
					}
				}
				for (int32 Index = 0; Index < CurrentRowValid && Index < 64; ++Index)
				{
					PreviousRow[Index] = CurrentRow[Index];
				}
				PreviousRowValid = CurrentRowValid;
			}
			if (RiserHits >= 2)
			{
				FBuildParams Refined = Params;
				Refined.StepTiles = NewStep;
				Refined.bRiserLod = false; // 只降一级
				UE_LOG(LogFactoryTerrainMesh, Verbose,
				       TEXT("[E2c] riser-lod: block (%d,%d) size=%dx%d step=%d -> %d (%d riser hits)"),
				       Params.StartTileX, Params.StartTileY, SizeX, SizeY, Step, NewStep, RiserHits);
				BuildGrid(Terrain, Refined, Out);
				return;
			}
		}
	}

	const FTerrainDetailSpectrum DetailSpec = MakeTerrainDetailSpectrum(); // S50：本次构建的细节谱（CVar 一次读取）
	const int32 VertsPerSideX = QuadsX * Subdiv + 1;
	const int32 VertsPerSideY = QuadsY * Subdiv + 1;
	const int32 ControlPerSideX = QuadsX + 1;
	const int32 ControlPerSideY = QuadsY + 1;

	const float TileSize = static_cast<float>(World::WorldGen::TileSizeCm);
	const float SampleSpacingCm = static_cast<float>(Step) * TileSize;
	const float StepMeters = static_cast<float>(Step);
	const float SigmaMeters = FMath::Max(0.0f, Params.SmoothingSigmaMeters);
	const int32 SmoothRadius =
	    FMath::Max(1, FMath::CeilToInt(2.2f * SigmaMeters / FMath::Max(1.0f, StepMeters)));

	// ---- 1. 原始高度场：X/Y 各覆盖 [-2-R .. Quads+2+R]（高斯、Catmull-Rom、法线都要越界）----
	const int32 OrigLow = -2 - SmoothRadius;
	const int32 OrigHighX = QuadsX + 2 + SmoothRadius;
	const int32 OrigHighY = QuadsY + 2 + SmoothRadius;
	const int32 OrigCountX = OrigHighX - OrigLow + 1;
	const int32 OrigCountY = OrigHighY - OrigLow + 1;
	TArray<int32> OrigHeights;
	OrigHeights.SetNumUninitialized(OrigCountX * OrigCountY);
	for (int32 LocalY = OrigLow; LocalY <= OrigHighY; ++LocalY)
	{
		for (int32 LocalX = OrigLow; LocalX <= OrigHighX; ++LocalX)
		{
			const std::int64_t WorldX = static_cast<std::int64_t>(Params.StartTileX) + LocalX * Step;
			const std::int64_t WorldY = static_cast<std::int64_t>(Params.StartTileY) + LocalY * Step;
			OrigHeights[(LocalY - OrigLow) * OrigCountX + (LocalX - OrigLow)] =
			    RenderHeightCm(static_cast<int32>(Terrain.SampleHeightCm(WorldX, WorldY)));
		}
	}
	auto OrigHeightAt = [&OrigHeights, OrigLow, OrigCountX](int32 LocalX, int32 LocalY) -> int32
	{
		return OrigHeights[(LocalY - OrigLow) * OrigCountX + (LocalX - OrigLow)];
	};

	// ---- 2. 高斯核（sigma 以米给，Step=2 的照片地形核更小）----
	const float SigmaSamples = FMath::Max(0.25f, SigmaMeters / FMath::Max(1.0f, StepMeters));
	TArray<float> Weights;
	Weights.SetNumUninitialized(2 * SmoothRadius + 1);
	float WeightSum = 0.0f;
	for (int32 Offset = -SmoothRadius; Offset <= SmoothRadius; ++Offset)
	{
		const float W = FMath::Exp(-static_cast<float>(Offset * Offset) /
		                           (2.0f * SigmaSamples * SigmaSamples));
		Weights[Offset + SmoothRadius] = W;
		WeightSum += W;
	}

	// ---- 3. 高斯平滑场 S（[-2..QuadsX+2] × [-2..QuadsY+2]）----
	const int32 SmoothStride = QuadsX + 5;
	const int32 SmoothStrideY = QuadsY + 5;
	TArray<int32> SmoothedHeights;
	SmoothedHeights.SetNumUninitialized(SmoothStride * SmoothStrideY);
	for (int32 LocalY = -2; LocalY <= QuadsY + 2; ++LocalY)
	{
		for (int32 LocalX = -2; LocalX <= QuadsX + 2; ++LocalX)
		{
			float Accumulated = 0.0f;
			for (int32 OffsetY = -SmoothRadius; OffsetY <= SmoothRadius; ++OffsetY)
			{
				const float WY = Weights[OffsetY + SmoothRadius];
				for (int32 OffsetX = -SmoothRadius; OffsetX <= SmoothRadius; ++OffsetX)
				{
					Accumulated += WY * Weights[OffsetX + SmoothRadius] *
					               static_cast<float>(OrigHeightAt(LocalX + OffsetX, LocalY + OffsetY));
				}
			}
			SmoothedHeights[(LocalY + 2) * SmoothStride + (LocalX + 2)] = FMath::RoundToInt(
			    WeightSum > 0.0f ? Accumulated / (WeightSum * WeightSum) : 0.0f);
		}
	}
	auto SmoothedHeightAt = [&SmoothedHeights, SmoothStride](int32 LocalX, int32 LocalY) -> int32
	{
		return SmoothedHeights[(LocalY + 2) * SmoothStride + (LocalX + 2)];
	};

	// ---- 4. 控制点（1 m 高度场）= 原始高度与高斯场的混合 ----
	// 台地量化只在表现层抹平：世界数据（SampleHeightCm）保持 5–6 m 台阶，存档/玩法/矿脉
	// 全用它；网格的控制点把台阶摊成自然缓坡，再由 Catmull-Rom 变成 C1 连续曲面。
	constexpr int32 ControlLow = -2;
	const int32 ControlStride = QuadsX + 5;
	const int32 ControlStrideY = QuadsY + 5;
	TArray<int32> ControlHeights;
	ControlHeights.SetNumUninitialized(ControlStride * ControlStrideY);
	for (int32 LocalY = ControlLow; LocalY <= QuadsY + 2; ++LocalY)
	{
		for (int32 LocalX = ControlLow; LocalX <= QuadsX + 2; ++LocalX)
		{
			ControlHeights[(LocalY - ControlLow) * ControlStride + (LocalX - ControlLow)] =
			    SmoothRenderHeightCm(OrigHeightAt(LocalX, LocalY), SmoothedHeightAt(LocalX, LocalY),
			                         SmoothingStrength);
		}
	}
	auto ControlAt = [&ControlHeights, ControlStride, ControlLow, QuadsX, QuadsY](int32 LocalX,
	                                                                            int32 LocalY) -> int32
	{
		const int32 ClampedX = FMath::Clamp(LocalX, ControlLow, QuadsX + 2);
		const int32 ClampedY = FMath::Clamp(LocalY, ControlLow, QuadsY + 2);
		return ControlHeights[(ClampedY - ControlLow) * ControlStride + (ClampedX - ControlLow)];
	};
	auto ControlRawAt = [&ControlHeights, ControlStride, ControlLow](int32 LocalX, int32 LocalY) -> int32
	{
		return ControlHeights[(LocalY - ControlLow) * ControlStride + (LocalX - ControlLow)];
	};

	// ---- 4b. S24.1 写实细节：给控制点加「坡度门控」的确定性噪声 ----
	// 只影响网格表现（世界数据/存档/落地点/碰撞查询都不变）。噪声是世界坐标的纯函数，
	// 相邻区块在同一控制点算出逐位相同的结果；先把偏移算完再统一写入，避免迭代顺序
	// 导致相邻区块的坡度输入不同。
	const int32 ControlHighX = QuadsX + 2;
	const int32 ControlHighY = QuadsY + 2;
	TArray<int32> DetailOffsets;
	DetailOffsets.SetNumUninitialized(ControlStride * ControlStrideY);
	for (int32 LocalY = ControlLow; LocalY <= ControlHighY; ++LocalY)
	{
		for (int32 LocalX = ControlLow; LocalX <= ControlHighX; ++LocalX)
		{
			const int32 XMinus = FMath::Max(ControlLow, LocalX - 1);
			const int32 XPlus = FMath::Min(ControlHighX, LocalX + 1);
			const int32 YMinus = FMath::Max(ControlLow, LocalY - 1);
			const int32 YPlus = FMath::Min(ControlHighY, LocalY + 1);
			const float Dx = static_cast<float>(ControlRawAt(XPlus, LocalY) -
			                                    ControlRawAt(XMinus, LocalY)) /
			                 (2.0f * SampleSpacingCm);
			const float Dy = static_cast<float>(ControlRawAt(LocalX, YPlus) -
			                                    ControlRawAt(LocalX, YMinus)) /
			                 (2.0f * SampleSpacingCm);
			const float NormalZ = 1.0f / FMath::Sqrt(1.0f + Dx * Dx + Dy * Dy);
			const float Slope = 1.0f - NormalZ;
			const std::int64_t WorldTileX =
			    static_cast<std::int64_t>(Params.StartTileX) + LocalX * Step;
			const std::int64_t WorldTileY =
			    static_cast<std::int64_t>(Params.StartTileY) + LocalY * Step;
			DetailOffsets[(LocalY - ControlLow) * ControlStride + (LocalX - ControlLow)] =
			    Params.bCatmullRom
			        ? FMath::RoundToInt(TerrainDetailNoiseCm(DetailSpec, WorldTileX, WorldTileY, Slope, Step <= 1))
			        : 0;
		}
	}
	for (int32 LocalY = ControlLow; LocalY <= ControlHighY; ++LocalY)
	{
		for (int32 LocalX = ControlLow; LocalX <= ControlHighX; ++LocalX)
		{
			const int32 Index = (LocalY - ControlLow) * ControlStride + (LocalX - ControlLow);
			ControlHeights[Index] += DetailOffsets[Index];
		}
	}

	// ---- 4c. E2c 台地立面格识别 ----
	// v5 的台地踏面是逐位常量，立面是「1 格内 4–6 m 跳变」。Catmull-Rom 在每个 1 m 格上
	// 拟合三次曲面，遇到这种格会在台阶顶/底各鼓出一个圆包（S49 §7.2）。所以：
	//   立面格（四角高差 ≥ RiserCellSpreadCm）→ 退回双线性：两个踏面之间一条直线斜坡，
	//   台阶边缘恢复成「硬折边 + 1 格（1 m）微倒角」，不再有圆包；
	//   其余格 → C-R，但把高度裁到四角范围内（平滑场上过冲只有 cm 级）。
	// 只依赖控制点，仍是世界坐标的纯函数 → 相邻区块共享控制点逐位一致，接缝不变。
	const bool bClampRisers = Params.bClampRisers && IsTerrainRiserClampEnabled();
	TArray<uint8> RiserCells;
	RiserCells.SetNumZeroed(QuadsX * QuadsY);
	if (bClampRisers)
	{
		const int32 RiserThresholdCm = FMath::RoundToInt(RiserCellSpreadCm);
		for (int32 CellY = 0; CellY < QuadsY; ++CellY)
		{
			for (int32 CellX = 0; CellX < QuadsX; ++CellX)
			{
				const int32 H00 = ControlRawAt(CellX, CellY);
				const int32 H10 = ControlRawAt(CellX + 1, CellY);
				const int32 H01 = ControlRawAt(CellX, CellY + 1);
				const int32 H11 = ControlRawAt(CellX + 1, CellY + 1);
				const int32 MinH = FMath::Min(FMath::Min(H00, H10), FMath::Min(H01, H11));
				const int32 MaxH = FMath::Max(FMath::Max(H00, H10), FMath::Max(H01, H11));
				if (MaxH - MinH >= RiserThresholdCm)
				{
					RiserCells[CellY * QuadsX + CellX] = 1;
				}
			}
		}
	}
	const TFunction<bool(int32, int32)> IsRiserCell = [&RiserCells, QuadsX](int32 CellX, int32 CellY) -> bool
	{
		if (RiserCells.Num() == 0)
		{
			return false;
		}
		const int32 ClampedX = FMath::Clamp(CellX, 0, FMath::Max(0, QuadsX - 1));
		const int32 ClampedY = FMath::Clamp(CellY, 0, FMath::Max(0, (RiserCells.Num() / FMath::Max(1, QuadsX)) - 1));
		return RiserCells[ClampedY * QuadsX + ClampedX] != 0;
	};

	// ---- 5. 控制点法线/切线与顶点色 ----
	TArray<FVector> ControlNormals;
	TArray<FVector> ControlTangents;
	TArray<FLinearColor> ControlColors;
	ControlNormals.SetNumUninitialized(ControlPerSideX * ControlPerSideY);
	ControlTangents.SetNumUninitialized(ControlPerSideX * ControlPerSideY);
	ControlColors.SetNumUninitialized(ControlPerSideX * ControlPerSideY);
	for (int32 ControlY = 0; ControlY <= QuadsY; ++ControlY)
	{
		for (int32 ControlX = 0; ControlX <= QuadsX; ++ControlX)
		{
			const int32 Index = ControlY * ControlPerSideX + ControlX;
			const int32 HeightCm = ControlAt(ControlX, ControlY);
			// 中心差分（= 均匀 Catmull-Rom 在控制点处的解析梯度），跨区块也采样邻点。
			const float Dx = static_cast<float>(ControlAt(ControlX + 1, ControlY) -
			                                    ControlAt(ControlX - 1, ControlY)) /
			                 (2.0f * SampleSpacingCm);
			const float Dy = static_cast<float>(ControlAt(ControlX, ControlY + 1) -
			                                    ControlAt(ControlX, ControlY - 1)) /
			                 (2.0f * SampleSpacingCm);
			FVector Normal;
			FVector TangentX;
			BuildSmoothNormal(Dx, Dy, Normal, TangentX);
			ControlNormals[Index] = Normal;
			ControlTangents[Index] = TangentX;

			const std::int64_t WorldX =
			    static_cast<std::int64_t>(Params.StartTileX) + ControlX * Step;
			const std::int64_t WorldY =
			    static_cast<std::int64_t>(Params.StartTileY) + ControlY * Step;
			const World::WorldGen::BiomeWeights BiomeWeights =
			    Terrain.SampleBiomeWeights(WorldX, WorldY);
			ControlColors[Index] = MakeVertexColor(BiomeWeights, Normal.Z, HeightCm);
		}
	}
	auto ControlColorAt = [&ControlColors, ControlPerSideX](int32 ControlX, int32 ControlY) -> FLinearColor
	{
		const int32 ClampedX = FMath::Clamp(ControlX, 0, ControlPerSideX - 1);
		const int32 ClampedY = FMath::Clamp(ControlY, 0, ControlPerSideX - 1);
		return ControlColors[ClampedY * ControlPerSideX + ClampedX];
	};

	// 双三次 Catmull-Rom：给 (U,V)（控制点坐标，0..Quads）返回高度与梯度。
	// E2c：立面格退回双线性；其余格把 C-R 的过冲裁到四角范围内（见 §4c）。
	auto EvaluateSurface = [&ControlAt, &IsRiserCell, QuadsX, QuadsY, SampleSpacingCm,
	                        bClampRisers](float U, float V, FSurfaceSample& Sample)
	{
		const int32 CellX = FMath::Clamp(FMath::FloorToInt(U), 0, FMath::Max(0, QuadsX - 1));
		const int32 CellY = FMath::Clamp(FMath::FloorToInt(V), 0, FMath::Max(0, QuadsY - 1));
		const float TX = FMath::Clamp(U - static_cast<float>(CellX), 0.0f, 1.0f);
		const float TY = FMath::Clamp(V - static_cast<float>(CellY), 0.0f, 1.0f);

		if (bClampRisers && IsRiserCell(CellX, CellY))
		{
			// 台地立面格：双线性 = 两个踏面之间的一条直线斜坡（硬折边 + 1 m 倒角）。
			const float H00 = static_cast<float>(ControlAt(CellX, CellY));
			const float H10 = static_cast<float>(ControlAt(CellX + 1, CellY));
			const float H01 = static_cast<float>(ControlAt(CellX, CellY + 1));
			const float H11 = static_cast<float>(ControlAt(CellX + 1, CellY + 1));
			const float W00 = (1.0f - TX) * (1.0f - TY);
			const float W10 = TX * (1.0f - TY);
			const float W01 = (1.0f - TX) * TY;
			const float W11 = TX * TY;
			Sample.HeightCm = H00 * W00 + H10 * W10 + H01 * W01 + H11 * W11;
			Sample.GradientX = ((H10 - H00) * (1.0f - TY) + (H11 - H01) * TY) / SampleSpacingCm;
			Sample.GradientY = ((H01 - H00) * (1.0f - TX) + (H11 - H10) * TX) / SampleSpacingCm;
			return;
		}

		float WX[4];
		float WY[4];
		float DX[4];
		float DY[4];
		CatmullRomWeights(TX, WX);
		CatmullRomWeights(TY, WY);
		CatmullRomWeightDerivatives(TX, DX);
		CatmullRomWeightDerivatives(TY, DY);

		float RowValue[4] = {0.0f, 0.0f, 0.0f, 0.0f};
		float RowGradientX[4] = {0.0f, 0.0f, 0.0f, 0.0f};
		for (int32 Row = 0; Row < 4; ++Row)
		{
			const int32 ControlY = CellY + Row - 1;
			for (int32 Column = 0; Column < 4; ++Column)
			{
				const float Value =
				    static_cast<float>(ControlAt(CellX + Column - 1, ControlY));
				RowValue[Row] += WX[Column] * Value;
				RowGradientX[Row] += DX[Column] * Value;
			}
		}

		float Height = 0.0f;
		float GradientX = 0.0f;
		float GradientY = 0.0f;
		for (int32 Row = 0; Row < 4; ++Row)
		{
			Height += WY[Row] * RowValue[Row];
			GradientX += WY[Row] * RowGradientX[Row];
			GradientY += DY[Row] * RowValue[Row];
		}
		if (bClampRisers)
		{
			// 平滑场里 C-R 的格内过冲通常只有 cm 级，但跨立面边缘时会鼓出十几 cm 的圆肩。
			const float H00 = static_cast<float>(ControlAt(CellX, CellY));
			const float H10 = static_cast<float>(ControlAt(CellX + 1, CellY));
			const float H01 = static_cast<float>(ControlAt(CellX, CellY + 1));
			const float H11 = static_cast<float>(ControlAt(CellX + 1, CellY + 1));
			const float MinH = FMath::Min(FMath::Min(H00, H10), FMath::Min(H01, H11));
			const float MaxH = FMath::Max(FMath::Max(H00, H10), FMath::Max(H01, H11));
			Height = FMath::Clamp(Height, MinH, MaxH);
		}
		Sample.HeightCm = Height;
		Sample.GradientX = GradientX / SampleSpacingCm;
		Sample.GradientY = GradientY / SampleSpacingCm;
	};

	const int32 QuadsPerSideX = QuadsX * Subdiv;
	const int32 QuadsPerSideY = QuadsY * Subdiv;
	const int32 VertexCount = VertsPerSideX * VertsPerSideY;
	Out.Vertices.Reserve(VertexCount);
	Out.Normals.Reserve(VertexCount);
	Out.VertexColors.Reserve(VertexCount);
	Out.Tangents.Reserve(VertexCount);
	Out.UV0.Reserve(VertexCount);
	Out.Triangles.Reserve(QuadsPerSideX * QuadsPerSideY * 6);

	// ---- 6. 顶点 / 法线 / 顶点色 ----
	for (int32 VertexY = 0; VertexY < VertsPerSideY; ++VertexY)
	{
		for (int32 VertexX = 0; VertexX < VertsPerSideX; ++VertexX)
		{
			const float U = static_cast<float>(VertexX) / static_cast<float>(Subdiv);
			const float V = static_cast<float>(VertexY) / static_cast<float>(Subdiv);
			const bool bOnLattice = (VertexX % Subdiv == 0) && (VertexY % Subdiv == 0);
			const bool bOnBorder = VertexX == 0 || VertexX == VertsPerSideX - 1 || VertexY == 0 ||
			                       VertexY == VertsPerSideY - 1;

			// S24：顶点高度保留 float（Catmull-Rom 曲面值 / 边点中点值），不再取整 ——
			// 细区块边点与相邻 1 m 区块的边因此逐位重合（没有 0.5 cm 级的缝）。
			float HeightCmValue = 0.0f;
			FVector Normal;
			FVector TangentX;

			if (!Params.bCatmullRom)
			{
				// S12.5 legacy：顶点就在 1 m 控制点上，线性插值 + 中心差分法线（A/B 对照用）。
				HeightCmValue = static_cast<float>(ControlAt(VertexX, VertexY));
				const int32 Index = VertexY * ControlPerSideX + VertexX;
				Normal = ControlNormals[Index];
				TangentX = ControlTangents[Index];
			}
			else if (bOnBorder && !bOnLattice && Subdiv > 1)
			{
				// 细区块外圈边点：放弃 0.5 m 细节，退回 1 m 线性（高度/法线/顶点色都按端点插值）。
				// 相邻 1 m 区块的边就是这两个端点之间的直线，因此接缝逐位重合、没有裂缝。
				int32 ControlX0 = 0;
				int32 ControlY0 = 0;
				int32 ControlX1 = 0;
				int32 ControlY1 = 0;
				if (VertexX % Subdiv != 0)
				{
					ControlX0 = (VertexX - 1) / Subdiv;
					ControlX1 = (VertexX + 1) / Subdiv;
					ControlY0 = VertexY / Subdiv;
					ControlY1 = ControlY0;
				}
				else
				{
					ControlX0 = VertexX / Subdiv;
					ControlX1 = ControlX0;
					ControlY0 = (VertexY - 1) / Subdiv;
					ControlY1 = (VertexY + 1) / Subdiv;
				}
				const int32 HeightA = ControlAt(ControlX0, ControlY0);
				const int32 HeightB = ControlAt(ControlX1, ControlY1);
				HeightCmValue = 0.5f * static_cast<float>(HeightA + HeightB);

				const FVector NormalA = ControlNormals[ControlY0 * ControlPerSideX + ControlX0];
				const FVector NormalB = ControlNormals[ControlY1 * ControlPerSideX + ControlX1];
				Normal = (NormalA + NormalB).GetSafeNormal();
				const FVector TangentA = ControlTangents[ControlY0 * ControlPerSideX + ControlX0];
				const FVector TangentB = ControlTangents[ControlY1 * ControlPerSideX + ControlX1];
				TangentX = (TangentA + TangentB).GetSafeNormal();
			}
			else
			{
				// S24 主路径：双三次 Catmull-Rom（C1）+ 解析梯度法线。
				FSurfaceSample Sample;
				EvaluateSurface(U, V, Sample);
				HeightCmValue = Sample.HeightCm;
				BuildSmoothNormal(Sample.GradientX, Sample.GradientY, Normal, TangentX);
			}

			// 顶点色：控制点色双线性插值（细网格边界点因此与 1 m 相邻区块的边一致）。
			FLinearColor Color;
			if (bOnLattice)
			{
				Color = ControlColorAt(VertexX / Subdiv, VertexY / Subdiv);
			}
			else
			{
				const int32 CellX = FMath::Clamp(FMath::FloorToInt(U), 0, FMath::Max(0, QuadsX - 1));
				const int32 CellY = FMath::Clamp(FMath::FloorToInt(V), 0, FMath::Max(0, QuadsY - 1));
				const float FX = FMath::Clamp(U - static_cast<float>(CellX), 0.0f, 1.0f);
				const float FY = FMath::Clamp(V - static_cast<float>(CellY), 0.0f, 1.0f);
				const FLinearColor Color00 = ControlColorAt(CellX, CellY);
				const FLinearColor Color10 = ControlColorAt(CellX + 1, CellY);
				const FLinearColor Color01 = ControlColorAt(CellX, CellY + 1);
				const FLinearColor Color11 = ControlColorAt(CellX + 1, CellY + 1);
				Color = FMath::Lerp(FMath::Lerp(Color00, Color10, FX),
				                    FMath::Lerp(Color01, Color11, FX), FY);
			}

			const float WorldTileX = static_cast<float>(Params.StartTileX) +
			                         static_cast<float>(VertexX) * static_cast<float>(Step) /
			                             static_cast<float>(Subdiv);
			const float WorldTileY = static_cast<float>(Params.StartTileY) +
			                         static_cast<float>(VertexY) * static_cast<float>(Step) /
			                             static_cast<float>(Subdiv);
			// 顶点落在 tile 中心（+0.5 m）：机器按 SampleHeightCm(tile) 站上去时正好贴合表面
			// （平地；台地边缘只有“台阶→缓坡”的表现层平滑，见文件头）。
			Out.Vertices.Add(FVector((WorldTileX + 0.5f) * TileSize, (WorldTileY + 0.5f) * TileSize,
			                         HeightCmValue + Params.ZOffsetCm));
			Out.Normals.Add(Normal);
			Out.Tangents.Add(FProcMeshTangent(TangentX, false));
			Out.VertexColors.Add(Color);
			Out.UV0.Add(FVector2D(WorldTileX + 0.5f, WorldTileY + 0.5f));
		}
	}

	// ---- 7. 三角形：顺序与 UKismetProceduralMeshLibrary::CreateGridMeshWelded 一致，
	//         保证正面朝上（UE 的正面 = 顺时针绕序 / cross(B-A,C-A) = -N）----
	for (int32 LocalY = 0; LocalY < QuadsPerSideY; ++LocalY)
	{
		for (int32 LocalX = 0; LocalX < QuadsPerSideX; ++LocalX)
		{
			const int32 A = LocalY * VertsPerSideX + LocalX;
			const int32 B = A + VertsPerSideX;
			const int32 C = A + 1;
			const int32 D = B + 1;
			Out.Triangles.Add(A);
			Out.Triangles.Add(B);
			Out.Triangles.Add(C);
			Out.Triangles.Add(C);
			Out.Triangles.Add(B);
			Out.Triangles.Add(D);
		}
	}

	// ---- 8. S45 裙边：沿指定边把边界顶点向下复制一份，用竖直四边形把相邻 LOD 的高度差封住 ----
	// 不同步长的两块在同一高度场上采样出的边界高度不会逐位相同（相邻环步长差 2 倍时实测差
	// 几 cm～几十 cm，远场 16→32 m 更大），边界因此会出现一条「透光竖缝」。裙边是行业标准
	// 兜底：它挂在边界下面，从任何角度看都只是把缝填成一段几乎看不见的竖面，不改变地表高度。
	if (Params.SkirtSides != 0 && Params.SkirtDepthCm > 0.0f && VertsPerSideX > 1 && VertsPerSideY > 1)
	{
		const float DepthCm = Params.SkirtDepthCm;
		auto AppendSkirtSide = [&Out, DepthCm](const TArray<int32>& Boundary)
		{
			const int32 FirstSkirtVertex = Out.Vertices.Num();
			for (int32 I = 0; I < Boundary.Num(); ++I)
			{
				// 先取值再 Add：Add 可能扩数组，直接传 Out.Vertices[SourceIndex] 会在扩容后
				// 引用已释放的旧缓冲（UE 的 TArray 调试检查会直接断言）。
				const int32 SourceIndex = Boundary[I];
				const FVector SourcePosition = Out.Vertices[SourceIndex];
				const FVector SourceNormal = Out.Normals[SourceIndex];
				const FProcMeshTangent SourceTangent = Out.Tangents[SourceIndex];
				const FLinearColor SourceColor = Out.VertexColors[SourceIndex];
				const FVector2D SourceUv = Out.UV0[SourceIndex];
				Out.Vertices.Add(SourcePosition - FVector(0.0f, 0.0f, DepthCm));
				Out.Normals.Add(SourceNormal);
				Out.Tangents.Add(SourceTangent);
				Out.VertexColors.Add(SourceColor);
				Out.UV0.Add(SourceUv);
			}
			// 正反两套绕序：裙边只当保险用，材质是否双面不该成为「漏缝」的开关。
			for (int32 I = 0; I + 1 < Boundary.Num(); ++I)
			{
				const int32 TopA = Boundary[I];
				const int32 TopB = Boundary[I + 1];
				const int32 BottomA = FirstSkirtVertex + I;
				const int32 BottomB = FirstSkirtVertex + I + 1;
				Out.Triangles.Add(TopA);
				Out.Triangles.Add(TopB);
				Out.Triangles.Add(BottomB);
				Out.Triangles.Add(TopA);
				Out.Triangles.Add(BottomB);
				Out.Triangles.Add(BottomA);
				Out.Triangles.Add(TopA);
				Out.Triangles.Add(BottomB);
				Out.Triangles.Add(TopB);
				Out.Triangles.Add(TopA);
				Out.Triangles.Add(BottomA);
				Out.Triangles.Add(BottomB);
			}
		};

		TArray<int32> Boundary;
		// South (y=0) / North (y=last)
		for (int32 SideIndex = 0; SideIndex < 4; ++SideIndex)
		{
			const int32 SideMask = 1 << SideIndex;
			if ((Params.SkirtSides & SideMask) == 0)
			{
				continue;
			}
			Boundary.Reset();
			const bool bHorizontal = SideIndex == 0 || SideIndex == 2;
			const int32 Count = bHorizontal ? VertsPerSideX : VertsPerSideY;
			for (int32 I = 0; I < Count; ++I)
			{
				int32 Index = 0;
				switch (SideIndex)
				{
				case 0: // South
					Index = I;
					break;
				case 1: // East
					Index = I * VertsPerSideX + (VertsPerSideX - 1);
					break;
				case 2: // North
					Index = (VertsPerSideY - 1) * VertsPerSideX + I;
					break;
				default: // West
					Index = I * VertsPerSideX;
					break;
				}
				Boundary.Add(Index);
			}
			AppendSkirtSide(Boundary);
		}
	}
}


FFactoryTerrainMeshBuilder::FBuildParams FFactoryTerrainMeshBuilder::MakeDetailParams(
    int32 Detail, int32 StartTileX, int32 StartTileY, int32 SizeTiles, int32 StepTiles, float ZOffsetCm)
{
	FBuildParams Params;
	Params.StartTileX = StartTileX;
	Params.StartTileY = StartTileY;
	Params.SizeTiles = SizeTiles;
	Params.StepTiles = StepTiles;
	Params.ZOffsetCm = ZOffsetCm;
	switch (Detail)
	{
	case 0:
		// S12.5 legacy：1 m 线性 + 中心差分法线 + sigma 1.5 m（A/B 对照）。
		Params.Subdiv = 1;
		Params.bCatmullRom = false;
		Params.SmoothingSigmaMeters = LegacySmoothingSigmaMeters;
		break;
	case 2:
		// S24：0.5 m 细分 + 双三次 Catmull-Rom（玩家所在区块）。
		Params.Subdiv = 2;
		Params.bCatmullRom = true;
		Params.SmoothingSigmaMeters = EffectiveSmoothingSigmaMeters();
		break;
	default:
		// S24：1 m + 双三次 Catmull-Rom（外圈区块）。
		Params.Subdiv = 1;
		Params.bCatmullRom = true;
		Params.SmoothingSigmaMeters = EffectiveSmoothingSigmaMeters();
		break;
	}
	return Params;
}

void FFactoryTerrainMeshBuilder::BuildGrid(const World::WorldGen::TerrainGenerator& Terrain,
                                           int32 StartTileX, int32 StartTileY, int32 SizeTiles,
                                           int32 StepTiles, float ZOffsetCm, FFactoryTerrainMeshData& Out)
{
	BuildGrid(Terrain, MakeDetailParams(1, StartTileX, StartTileY, SizeTiles, StepTiles, ZOffsetCm), Out);
}

// ---------------------------------------------------------------------------
// UFactoryTerrainChunkMesh
// ---------------------------------------------------------------------------

UFactoryTerrainChunkMesh::UFactoryTerrainChunkMesh(const FObjectInitializer& ObjectInitializer)
    : Super(ObjectInitializer)
{
	PrimaryComponentTick.bCanEverTick = false;
	SetMobility(EComponentMobility::Movable);
	SetCollisionProfileName(TEXT("BlockAll"));
	SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SetGenerateOverlapEvents(false);
	SetCastShadow(true);
	bUseComplexAsSimpleCollision = true;
	// S45 v2：保留 async cooking（同步 cook 会把 32k 三角的中心区块从 20.7 ms 抬到 32.8 ms）。
	// 「建完但物理场景还没刷新」的窗口由 world.selfcheck 的 readiness 用**真实向下射线**等掉：
	// 射线能命中才判定地形碰撞就绪（见 FactoryS21Commands.cpp）。
	bUseAsyncCooking = true;
}

void UFactoryTerrainChunkMesh::BuildRegion(const World::WorldGen::TerrainGenerator& Terrain,
                                           int32 StartTileX, int32 StartTileY, int32 SizeTiles,
                                           int32 StepTiles, bool bCollision, float ZOffsetCm, int32 Detail)
{
	FFactoryTerrainMeshBuilder::FBuildParams Params = FFactoryTerrainMeshBuilder::MakeDetailParams(
	    Detail, StartTileX, StartTileY, SizeTiles, StepTiles, ZOffsetCm);
	BuildParams(Terrain, Params, bCollision);
}

void UFactoryTerrainChunkMesh::BuildParams(const World::WorldGen::TerrainGenerator& Terrain,
                                           const FFactoryTerrainMeshBuilder::FBuildParams& Params,
                                           bool bCollision)
{
	const double StartSeconds = FPlatformTime::Seconds();

	FFactoryTerrainMeshData Data;
	FFactoryTerrainMeshBuilder::BuildGrid(Terrain, Params, Data);

	CachedTriangleCount = Data.TriangleCount();
	CachedVertexCount = Data.Vertices.Num();
	CachedDetail = Params.StepTiles <= 1 ? 1 : 2;
	if (CachedTriangleCount == 0)
	{
		return;
	}
	if (CachedVertexCount > MaxSectionVertices)
	{
		UE_LOG(LogFactoryTerrainMesh, Warning,
		       TEXT("[S45] chunk at (%d,%d) size=%d step=%d has %d vertices (section limit %d); "
		            "geometry clipped"),
		       Params.StartTileX, Params.StartTileY, Params.SizeTiles, Params.StepTiles,
		       CachedVertexCount, MaxSectionVertices);
		return;
	}

	ClearAllMeshSections();
	CreateMeshSection_LinearColor(/*SectionIndex=*/0, Data.Vertices, Data.Triangles, Data.Normals, Data.UV0,
	                              Data.VertexColors, Data.Tangents, /*bCreateCollision=*/bCollision);

	// CreateMeshSection 可能重置材质槽；材质由 UFactoryTerrainMeshComponent 在生成后按一次。
	SetCollisionEnabled(bCollision ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision);
	SetCollisionObjectType(ECC_WorldStatic);
	SetCollisionResponseToAllChannels(ECR_Block);
	SetGenerateOverlapEvents(false);
	SetCanEverAffectNavigation(false);
	SetCastShadow(true);

	LastBuildMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
}

void UFactoryTerrainChunkMesh::BuildFromData(const FFactoryTerrainMeshData& Data, bool bCollision)
{
	const double StartSeconds = FPlatformTime::Seconds();
	CachedTriangleCount = Data.TriangleCount();
	CachedVertexCount = Data.Vertices.Num();
	if (CachedTriangleCount == 0 || CachedVertexCount > MaxSectionVertices)
	{
		return;
	}
	ClearAllMeshSections();
	CreateMeshSection_LinearColor(/*SectionIndex=*/0, Data.Vertices, Data.Triangles, Data.Normals, Data.UV0,
	                              Data.VertexColors, Data.Tangents, /*bCreateCollision=*/bCollision);
	SetCollisionEnabled(bCollision ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision);
	SetCollisionObjectType(ECC_WorldStatic);
	SetCollisionResponseToAllChannels(ECR_Block);
	SetGenerateOverlapEvents(false);
	SetCanEverAffectNavigation(false);
	SetCastShadow(true);
	SetVisibility(false, true);
	LastBuildMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
}

// ---------------------------------------------------------------------------
// UFactoryTerrainMeshComponent
// ---------------------------------------------------------------------------

UFactoryTerrainMeshComponent::UFactoryTerrainMeshComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetMobility(EComponentMobility::Movable);
}

void UFactoryTerrainMeshComponent::SetTerrainMaterial(UMaterialInterface* Material)
{
	TerrainMaterial = Material;
	for (UFactoryTerrainChunkMesh* Mesh : ChunkMeshes)
	{
		if (Mesh != nullptr)
		{
			Mesh->SetMaterial(0, Material);
		}
	}
}

void UFactoryTerrainMeshComponent::SetCollisionRadiusChunks(int32 InRadius)
{
	CollisionRadiusChunks = FMath::Max(0, InRadius);
}

std::int64_t UFactoryTerrainMeshComponent::MakeChunkKey(int32 X, int32 Y)
{
	return (static_cast<std::int64_t>(static_cast<std::uint32_t>(X)) << 32) |
	       static_cast<std::int64_t>(static_cast<std::uint32_t>(Y));
}

int32 UFactoryTerrainMeshComponent::FindChunkIndex(std::int64_t Key) const
{
	for (int32 Index = 0; Index < ChunkKeys.Num(); ++Index)
	{
		if (ChunkKeys[Index] == Key)
		{
			return Index;
		}
	}
	return INDEX_NONE;
}

bool UFactoryTerrainMeshComponent::IsNearCenter(int32 ChunkX, int32 ChunkY) const
{
	return FMath::Max(FMath::Abs(ChunkX - CenterChunkX), FMath::Abs(ChunkY - CenterChunkY)) <=
	       CollisionRadiusChunks;
}

int32 UFactoryTerrainMeshComponent::WantedDetailForChunk(int32 ChunkX, int32 ChunkY) const
{
	// S24：legacy 级别全窗口 1 m 线性（A/B 对照）；Smooth 级别玩家所在区块 0.5 m + Catmull-Rom，
	// 外圈保持 1 m —— 3×3 窗口三角形 73,728 → 98,304（1.33×），仍小于需求的 2× 上限。
	if (GetTerrainMeshDetailLevel() == 0)
	{
		return 0;
	}
	return (ChunkX == CenterChunkX && ChunkY == CenterChunkY) ? 2 : 1;
}

int32 UFactoryTerrainMeshComponent::SkirtSidesForChunk(int32 ChunkX, int32 ChunkY) const
{
	if (WindowChunksPerSide <= 0)
	{
		return 0;
	}
	const int32 Half = WindowChunksPerSide / 2;
	int32 Sides = 0;
	if (ChunkY <= CenterChunkY - Half)
	{
		Sides |= static_cast<int32>(ETerrainSkirtSide::South);
	}
	if (ChunkY >= CenterChunkY + Half)
	{
		Sides |= static_cast<int32>(ETerrainSkirtSide::North);
	}
	if (ChunkX <= CenterChunkX - Half)
	{
		Sides |= static_cast<int32>(ETerrainSkirtSide::West);
	}
	if (ChunkX >= CenterChunkX + Half)
	{
		Sides |= static_cast<int32>(ETerrainSkirtSide::East);
	}
	return Sides;
}

void UFactoryTerrainMeshComponent::StartChunkJob(const World::WorldGen::TerrainGenerator& Terrain,
                                                 UFactoryTerrainChunkMesh* Mesh, int32 ChunkX, int32 ChunkY,
                                                 int32 Detail, bool bCollision, bool bSpawned,
                                                 bool bEditRebuild, double QueuedSeconds)
{
	if (NearJob.IsValid() || Mesh == nullptr)
	{
		return;
	}
	TSharedRef<FNearBuildJob> Job = MakeShared<FNearBuildJob>();
	Job->Terrain = Terrain; // 拷贝（TerrainGenerator 只含纯值 Settings）
	Job->Mesh = Mesh;
	Job->ChunkX = ChunkX;
	Job->ChunkY = ChunkY;
	Job->Detail = Detail;
	Job->bCollision = bCollision;
	Job->bSpawned = bSpawned;
	Job->bEditRebuild = bEditRebuild;
	Job->QueuedSeconds = QueuedSeconds > 0.0 ? QueuedSeconds : FPlatformTime::Seconds();
	Job->Params = FFactoryTerrainMeshBuilder::MakeDetailParams(
	    Detail, ChunkX * World::WorldGen::ChunkSizeTiles, ChunkY * World::WorldGen::ChunkSizeTiles,
	    World::WorldGen::ChunkSizeTiles, /*StepTiles=*/1, /*ZOffsetCm=*/0.0f);
	Job->Params.SkirtSides = SkirtSidesForChunk(ChunkX, ChunkY);
	Job->Params.SkirtDepthCm = 200.0f;
	Job->Data = MakeShared<FFactoryTerrainMeshData>();
	NearJob = Job;
	UE::Tasks::Launch(
	    UE_SOURCE_LOCATION,
	    [Job]()
	    {
		    const double StartSeconds = FPlatformTime::Seconds();
		    FFactoryTerrainMeshBuilder::BuildGrid(Job->Terrain, Job->Params, *Job->Data);
		    Job->WorkMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
		    Job->bDone.store(1);
	    },
	    UE::Tasks::ETaskPriority::BackgroundNormal);
}

int32 UFactoryTerrainMeshComponent::UploadChunkJob()
{
	if (!NearJob.IsValid() || NearJob->bDone.load() == 0)
	{
		return 0;
	}
	TSharedPtr<FNearBuildJob> Job = NearJob;
	NearJob.Reset();

	const std::int64_t Key = MakeChunkKey(Job->ChunkX, Job->ChunkY);
	const int32 Index = FindChunkIndex(Key);
	const int32 Half = WindowChunksPerSide / 2;
	const bool bStale = Index == INDEX_NONE || FMath::Abs(Job->ChunkX - CenterChunkX) > Half ||
	                    FMath::Abs(Job->ChunkY - CenterChunkY) > Half;
	if (bStale)
	{
		// 窗口已经移走：新建的组件要销毁；原地重建的保留旧几何（不挖洞）。
		if (Job->bSpawned && Index != INDEX_NONE)
		{
			RemoveChunkAt(Index, /*bDestroyComponent=*/true);
		}
		return 0;
	}
	UFactoryTerrainChunkMesh* Mesh = ChunkMeshes[Index];
	if (Mesh == nullptr)
	{
		return 0;
	}
	const double StartSeconds = FPlatformTime::Seconds();
	Mesh->BuildFromData(*Job->Data, Job->bCollision);
	Mesh->SetVisibility(true, true);
	if (TerrainMaterial != nullptr)
	{
		Mesh->SetMaterial(0, TerrainMaterial);
	}
	LastUploadMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
	PeakUploadMs = FMath::Max(PeakUploadMs, LastUploadMs);
	LastWorkerMs = Job->WorkMs;
	PeakWorkerMs = FMath::Max(PeakWorkerMs, Job->WorkMs);
	LastChunkBuildMs = Job->WorkMs;
	PeakChunkBuildMs = FMath::Max(PeakChunkBuildMs, Job->WorkMs);
	if (Job->bEditRebuild)
	{
		const double TotalMs = (FPlatformTime::Seconds() - Job->QueuedSeconds) * 1000.0;
		LastEditRebuildMs = TotalMs;
		PeakEditRebuildMs = FMath::Max(PeakEditRebuildMs, TotalMs);
		UE_LOG(LogFactoryTerrainMesh, Display,
		       TEXT("[C2] rebuild chunk (%d,%d) total=%.2f ms worker=%.2f ms upload=%.2f ms"),
		       Job->ChunkX, Job->ChunkY, TotalMs, Job->WorkMs, LastUploadMs);
	}
	ChunkDetails[Index] = Job->Detail;
	ChunkCollision[Index] = Job->bCollision ? 1 : 0;
	++AsyncChunksBuilt;
	return 1;
}

UFactoryTerrainChunkMesh* UFactoryTerrainMeshComponent::SpawnChunk(
    const World::WorldGen::TerrainGenerator& Terrain, int32 ChunkX, int32 ChunkY, bool bCollision,
    bool bSync)
{
	AActor* Owner = GetOwner();
	UFactoryTerrainChunkMesh* Mesh = nullptr;
	if (FreeChunkMeshes.Num() > 0)
	{
		Mesh = FreeChunkMeshes.Pop(EAllowShrinking::No);
	}
	if (Mesh == nullptr)
	{
		Mesh = NewObject<UFactoryTerrainChunkMesh>(Owner != nullptr ? static_cast<UObject*>(Owner) : this);
		if (Mesh == nullptr)
		{
			return nullptr;
		}
		Mesh->SetupAttachment(this);
		Mesh->SetMobility(EComponentMobility::Movable);
		Mesh->RegisterComponent();
	}
	Mesh->SetVisibility(false, true);

	const int32 Detail = WantedDetailForChunk(ChunkX, ChunkY);
	ChunkMeshes.Add(Mesh);
	ChunkKeys.Add(MakeChunkKey(ChunkX, ChunkY));
	ChunkDetails.Add(Detail);
	ChunkCollision.Add(bCollision ? 1 : 0);

	if (bSync)
	{
		const int32 StartTileX = ChunkX * World::WorldGen::ChunkSizeTiles;
		const int32 StartTileY = ChunkY * World::WorldGen::ChunkSizeTiles;
		FFactoryTerrainMeshBuilder::FBuildParams Params = FFactoryTerrainMeshBuilder::MakeDetailParams(
		    Detail, StartTileX, StartTileY, World::WorldGen::ChunkSizeTiles, /*StepTiles=*/1,
		    /*ZOffsetCm=*/0.0f);
		Params.SkirtSides = SkirtSidesForChunk(ChunkX, ChunkY);
		Params.SkirtDepthCm = 200.0f;
		Mesh->BuildParams(Terrain, Params, bCollision);
		if (TerrainMaterial != nullptr)
		{
			Mesh->SetMaterial(0, TerrainMaterial);
		}
		Mesh->SetVisibility(true, true);
		LastChunkBuildMs = Mesh->GetLastBuildMs();
		PeakChunkBuildMs = FMath::Max(PeakChunkBuildMs, LastChunkBuildMs);
	}
	else
	{
		// S45 v3：worker 生成顶点数据，GT 下一帧 upload（见 UploadChunkJob）。
		Mesh->SetVisibility(false, true);
		StartChunkJob(Terrain, Mesh, ChunkX, ChunkY, Detail, bCollision, /*bSpawned=*/true);
	}
	return Mesh;
}

void UFactoryTerrainMeshComponent::RebuildChunkAt(int32 Index,
                                                  const World::WorldGen::TerrainGenerator& Terrain,
                                                  int32 ChunkX, int32 ChunkY, bool bCollision,
                                                  bool bSync, bool bEditRebuild,
                                                  double QueuedSeconds)
{
	if (!ChunkMeshes.IsValidIndex(Index) || ChunkMeshes[Index] == nullptr)
	{
		return;
	}
	// 原地重建同一个 UProceduralMeshComponent（不销毁组件）：玩家跨区块时不会出现脚下空洞。
	const int32 Detail = WantedDetailForChunk(ChunkX, ChunkY);
	if (!bSync)
	{
		// S45 v3：worker 生成，旧几何保持可见到新数据 upload（不会先挖洞）。
		StartChunkJob(Terrain, ChunkMeshes[Index], ChunkX, ChunkY, Detail, bCollision,
		              /*bSpawned=*/false, bEditRebuild, QueuedSeconds);
		return;
	}
	FFactoryTerrainMeshBuilder::FBuildParams Params = FFactoryTerrainMeshBuilder::MakeDetailParams(
	    Detail, ChunkX * World::WorldGen::ChunkSizeTiles, ChunkY * World::WorldGen::ChunkSizeTiles,
	    World::WorldGen::ChunkSizeTiles, /*StepTiles=*/1, /*ZOffsetCm=*/0.0f);
	Params.SkirtSides = SkirtSidesForChunk(ChunkX, ChunkY);
	Params.SkirtDepthCm = 200.0f;
	ChunkMeshes[Index]->BuildParams(Terrain, Params, bCollision);
	ChunkDetails[Index] = Detail;
	ChunkCollision[Index] = bCollision ? 1 : 0;

	LastChunkBuildMs = ChunkMeshes[Index]->GetLastBuildMs();
	PeakChunkBuildMs = FMath::Max(PeakChunkBuildMs, LastChunkBuildMs);
}

void UFactoryTerrainMeshComponent::RemoveChunkAt(int32 Index, bool bDestroyComponent)
{
	if (!ChunkMeshes.IsValidIndex(Index))
	{
		return;
	}
	if (bDestroyComponent && ChunkMeshes[Index] != nullptr)
	{
		// S45 v3：不销毁组件，放回池里（清空 section + 隐藏），下次 SpawnChunk 复用。
		// 每跨 64 m 创建/销毁 5 个 PMC 会产生大量 UObject/渲染资源垃圾，实测对应 200–300 ms 的
		// GC 尖峰；复用后这条路径只剩「重建 section」。
		UFactoryTerrainChunkMesh* Pooled = ChunkMeshes[Index];
		Pooled->ClearAllMeshSections();
		Pooled->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Pooled->SetVisibility(false, true);
		Pooled->SetMaterial(0, nullptr);
		FreeChunkMeshes.Add(Pooled);
	}
	ChunkMeshes.RemoveAt(Index);
	ChunkKeys.RemoveAt(Index);
	ChunkDetails.RemoveAt(Index);
	ChunkCollision.RemoveAt(Index);
}

void UFactoryTerrainMeshComponent::ClearChunks()
{
	for (int32 Index = ChunkMeshes.Num() - 1; Index >= 0; --Index)
	{
		RemoveChunkAt(Index, /*bDestroyComponent=*/true);
	}
	ChunkMeshes.Reset();
	ChunkKeys.Reset();
	ChunkDetails.Reset();
	ChunkCollision.Reset();
	PendingChunks.Reset();
	NearJob.Reset();
	for (UFactoryTerrainChunkMesh* Pooled : FreeChunkMeshes)
	{
		if (Pooled != nullptr)
		{
			Pooled->DestroyComponent();
		}
	}
	FreeChunkMeshes.Reset();
	WindowChunksPerSide = 0;
}

int32 UFactoryTerrainMeshComponent::StreamWindow(const World::WorldGen::TerrainGenerator& Terrain,
                                                 int32 CenterTileX, int32 CenterTileY,
                                                 int32 ChunksPerSide, bool bImmediate)
{
	const double StartSeconds = FPlatformTime::Seconds();
	const World::WorldGen::ChunkCoord Center =
	    World::WorldGen::WorldTileToChunk(CenterTileX, CenterTileY);
	int32 Side = FMath::Clamp(ChunksPerSide, 1, 9);
	if (Side % 2 == 0)
	{
		++Side; // 窗口保持奇数，玩家所在区块在正中
	}
	CenterChunkX = Center.X;
	CenterChunkY = Center.Y;
	WindowChunksPerSide = Side;
	CenterChunkDetail = WantedDetailForChunk(Center.X, Center.Y);
	const int32 Half = Side / 2;

	TSet<std::int64_t> Wanted;
	Wanted.Reserve(Side * Side);
	for (int32 OffsetY = -Half; OffsetY <= Half; ++OffsetY)
	{
		for (int32 OffsetX = -Half; OffsetX <= Half; ++OffsetX)
		{
			Wanted.Add(MakeChunkKey(Center.X + OffsetX, Center.Y + OffsetY));
		}
	}

	// 窗口外区块：销毁组件并从列表移除（不重建已加载的区块 → 移动时零整窗重建）。
	for (int32 Index = ChunkMeshes.Num() - 1; Index >= 0; --Index)
	{
		if (!Wanted.Contains(ChunkKeys[Index]))
		{
			RemoveChunkAt(Index, /*bDestroyComponent=*/true);
		}
	}

	// 缺的区块 + 细节/碰撞不符的区块（S24：玩家换区块时旧中心降回 1 m、新中心升到 0.5 m）
	// 一起排队，按到中心的切比雪夫距离排序（先建脚下，再建远处），保证玩家不会站在空洞上。
	PendingChunks.Reset();
	for (int32 OffsetY = -Half; OffsetY <= Half; ++OffsetY)
	{
		for (int32 OffsetX = -Half; OffsetX <= Half; ++OffsetX)
		{
			const int32 ChunkX = Center.X + OffsetX;
			const int32 ChunkY = Center.Y + OffsetY;
			const int32 Index = FindChunkIndex(MakeChunkKey(ChunkX, ChunkY));
			const bool bCollisionWanted = IsNearCenter(ChunkX, ChunkY);
			if (Index == INDEX_NONE || ChunkDetails[Index] != WantedDetailForChunk(ChunkX, ChunkY) ||
			    ChunkCollision[Index] != (bCollisionWanted ? 1 : 0))
			{
				PendingChunks.Add(FIntPoint(ChunkX, ChunkY));
			}
		}
	}
	PendingChunks.Sort([Center](const FIntPoint& A, const FIntPoint& B)
	                   {
		                   const int32 DistA = FMath::Max(FMath::Abs(A.X - Center.X), FMath::Abs(A.Y - Center.Y));
		                   const int32 DistB = FMath::Max(FMath::Abs(B.X - Center.X), FMath::Abs(B.Y - Center.Y));
		                   if (DistA != DistB)
		                   {
			                   return DistA < DistB;
		                   }
		                   return A.Y != B.Y ? A.Y < B.Y : A.X < B.X;
	                   });

	const int32 Built = bImmediate ? PumpPending(Terrain, TNumericLimits<double>::Max(), /*bSync=*/true) : 0;
	LastStreamBuiltChunks = Built;
	LastStreamMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
	UE_LOG(LogFactoryTerrainMesh, Display,
	       TEXT("[S24] terrain window: centerChunk=(%d,%d) side=%d chunks=%d tris=%d pending=%d "
	            "collision=%d detail=center%d/ring1 stream=%.2fms immediate=%d"),
	       CenterChunkX, CenterChunkY, WindowChunksPerSide, GetChunkCount(), GetTriangleCount(),
	       PendingChunks.Num(), GetCollisionChunkCount(), CenterChunkDetail, LastStreamMs,
	       bImmediate ? 1 : 0);
	return Built;
}

int32 UFactoryTerrainMeshComponent::PumpPending(const World::WorldGen::TerrainGenerator& Terrain,
                                                double BudgetMs, bool bSync)
{
	if (PendingChunks.Num() == 0 && !NearJob.IsValid())
	{
		return 0;
	}
	if (!bSync)
	{
		// ---- S45 v3 异步路径：worker 生成 + GT 分帧 upload ----
		const double StartSeconds = FPlatformTime::Seconds();
		int32 Built = 0;
		// 1) 已完成的 job → upload（一帧最多 1 块，upload 本身 3–8 ms）
		if (NearJob.IsValid() && NearJob->bDone.load() != 0)
		{
			Built += UploadChunkJob();
		}
		// 2) 没有在飞的 job → 从 pending 里启动一个（与上一块的 upload 同帧，形成流水）。
		if (!NearJob.IsValid() && PendingChunks.Num() > 0)
		{
			const FIntPoint Coord = PendingChunks[0];
			PendingChunks.RemoveAt(0, EAllowShrinking::No);
			const int32 Half = WindowChunksPerSide / 2;
			if (FMath::Abs(Coord.X - CenterChunkX) <= Half &&
			    FMath::Abs(Coord.Y - CenterChunkY) <= Half)
			{
				const bool bCollisionWanted =
				    IsNearCenter(Coord.X, Coord.Y) && GetTerrainNearCollisionEnabled() != 0;
				const int32 Index = FindChunkIndex(MakeChunkKey(Coord.X, Coord.Y));
				if (Index != INDEX_NONE)
				{
					if (ChunkDetails[Index] != WantedDetailForChunk(Coord.X, Coord.Y) ||
					    ChunkCollision[Index] != (bCollisionWanted ? 1 : 0))
					{
						RebuildChunkAt(Index, Terrain, Coord.X, Coord.Y, bCollisionWanted,
						               /*bSync=*/false);
					}
				}
				else
				{
					SpawnChunk(Terrain, Coord.X, Coord.Y, bCollisionWanted, /*bSync=*/false);
				}
			}
		}
		if (Built > 0)
		{
			LastStreamBuiltChunks = Built;
			LastStreamMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
		}
		return Built;
	}
	const double StartSeconds = FPlatformTime::Seconds();
	const int32 Half = WindowChunksPerSide / 2;
	int32 Built = 0;
	while (PendingChunks.Num() > 0)
	{
		if (Built > 0 && (FPlatformTime::Seconds() - StartSeconds) * 1000.0 >= BudgetMs)
		{
			break;
		}
		const FIntPoint Coord = PendingChunks[0];
		PendingChunks.RemoveAt(0, EAllowShrinking::No);
		if (FMath::Abs(Coord.X - CenterChunkX) > Half || FMath::Abs(Coord.Y - CenterChunkY) > Half)
		{
			continue; // 窗口已经又移动了
		}
		const bool bCollisionWanted = IsNearCenter(Coord.X, Coord.Y);
		const int32 Index = FindChunkIndex(MakeChunkKey(Coord.X, Coord.Y));
		if (Index != INDEX_NONE)
		{
			if (ChunkDetails[Index] == WantedDetailForChunk(Coord.X, Coord.Y) &&
			    ChunkCollision[Index] == (bCollisionWanted ? 1 : 0))
			{
				continue; // 已经是最新细节/碰撞
			}
			RebuildChunkAt(Index, Terrain, Coord.X, Coord.Y, bCollisionWanted, /*bSync=*/true);
			++Built;
			continue;
		}
		SpawnChunk(Terrain, Coord.X, Coord.Y, bCollisionWanted, /*bSync=*/true);
		++Built;
	}
	if (Built > 0)
	{
		LastStreamBuiltChunks = Built;
		LastStreamMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
	}
	return Built;
}

// ---------------------------------------------------------------------------
// C2：地形编辑脏块重建
// ---------------------------------------------------------------------------
int32 UFactoryTerrainMeshComponent::MarkEditedChunksDirty(int32 X0, int32 Y0, int32 X1, int32 Y1)
{
	if (X1 < X0)
	{
		Swap(X0, X1);
	}
	if (Y1 < Y0)
	{
		Swap(Y0, Y1);
	}
	// BuildGrid 的控制点越界半径 = 2 + 高斯半径（sigma 以米给，近景 Step=1 m）。
	const float SigmaMeters = EffectiveSmoothingSigmaMeters();
	const int32 Halo = FMath::Clamp(2 + FMath::Max(1, FMath::CeilToInt(2.2f * SigmaMeters)), 2, 8);
	const int32 TileX0 = X0 - Halo;
	const int32 TileY0 = Y0 - Halo;
	const int32 TileX1 = X1 + Halo;
	const int32 TileY1 = Y1 + Halo;

	const int32 ChunkX0 = FMath::FloorToInt(static_cast<float>(TileX0) / 64.0f);
	const int32 ChunkY0 = FMath::FloorToInt(static_cast<float>(TileY0) / 64.0f);
	const int32 ChunkX1 = FMath::FloorToInt(static_cast<float>(TileX1) / 64.0f);
	const int32 ChunkY1 = FMath::FloorToInt(static_cast<float>(TileY1) / 64.0f);

	const double Now = FPlatformTime::Seconds();
	int32 Queued = 0;
	for (int32 ChunkY = ChunkY0; ChunkY <= ChunkY1; ++ChunkY)
	{
		for (int32 ChunkX = ChunkX0; ChunkX <= ChunkX1; ++ChunkX)
		{
			if (FindChunkIndex(MakeChunkKey(ChunkX, ChunkY)) == INDEX_NONE)
			{
				continue; // 不在当前窗口里：下次流送进来时会用最新覆盖层建
			}
			const FIntPoint Coord(ChunkX, ChunkY);
			if (EditDirtyChunks.Contains(Coord))
			{
				continue;
			}
			EditDirtyChunks.Add(Coord);
			if (EditDirtyChunks.Num() == 1)
			{
				EditQueueSeconds = Now;
			}
			++Queued;
		}
	}
	if (Queued > 0)
	{
		UE_LOG(LogFactoryTerrainMesh, Display,
		       TEXT("[C2] edit dirty chunks queued=%d rect=[%d..%d, %d..%d] queue=%d"),
		       Queued, X0, X1, Y0, Y1, EditDirtyChunks.Num());
	}
	return Queued;
}

int32 UFactoryTerrainMeshComponent::SyncEditedChunks(const World::WorldGen::TerrainGenerator& Terrain,
                                                     double BudgetMs)
{
	// 1) 只比版本号：窗口内每块一次 map 查找（5×5 = 25 次），不扫格子。
	const int32 Half = FMath::Max(0, WindowChunksPerSide / 2);
	const World::WorldGen::TerrainEditStore& Edits = Terrain.GetTerrainEdits();
	int32 Changed = 0;
	for (int32 ChunkY = CenterChunkY - Half; ChunkY <= CenterChunkY + Half; ++ChunkY)
	{
		for (int32 ChunkX = CenterChunkX - Half; ChunkX <= CenterChunkX + Half; ++ChunkX)
		{
			const std::int64_t Key = MakeChunkKey(ChunkX, ChunkY);
			const std::uint64_t Version =
			    Edits.GetEditedChunkVersion(World::WorldGen::ChunkCoord{ChunkX, ChunkY});
			const std::uint64_t* Cached = ChunkEditVersions.Find(Key);
			if (Cached != nullptr && *Cached == Version)
			{
				continue;
			}
			const bool bFirstSeen = Cached == nullptr;
			ChunkEditVersions.Add(Key, Version);
			if (bFirstSeen && Version == 0)
			{
				continue; // 第一次见到、没有编辑：不用重建
			}
			// C2：只按这一块**真正被改过的那几格**排重建（不是整块 64×64）——否则
			// MarkEditedChunksDirty 的 4 格外扩会把相邻区块也拖进来，一台 3×3 机器
			// 会变成 9 块重建。被清空的块没有格子，退回整块。
			const World::WorldGen::FChunkTerrainEdits* ChunkEdits =
			    Edits.GetChunkEdits(World::WorldGen::ChunkCoord{ChunkX, ChunkY});
			if (ChunkEdits != nullptr && !ChunkEdits->IsEmpty())
			{
				int32 MinX = MAX_int32;
				int32 MinY = MAX_int32;
				int32 MaxX = MIN_int32;
				int32 MaxY = MIN_int32;
				for (const std::pair<const std::uint16_t, std::int16_t>& Tile : ChunkEdits->Tiles)
				{
					// 桶内下标是「Y 优先」的局部线性下标（见 TerrainEditStore.h）。
					const int32 LocalX = static_cast<int32>(Tile.first) % 64;
					const int32 LocalY = static_cast<int32>(Tile.first) / 64;
					MinX = FMath::Min(MinX, ChunkX * 64 + LocalX);
					MaxX = FMath::Max(MaxX, ChunkX * 64 + LocalX);
					MinY = FMath::Min(MinY, ChunkY * 64 + LocalY);
					MaxY = FMath::Max(MaxY, ChunkY * 64 + LocalY);
				}
				MarkEditedChunksDirty(MinX, MinY, MaxX, MaxY);
			}
			else
			{
				MarkEditedChunksDirty(ChunkX * 64, ChunkY * 64, (ChunkX + 1) * 64, (ChunkY + 1) * 64);
			}
			++Changed;
		}
	}
	(void)BudgetMs;
	// 2) 没有 worker 任务在飞就启动一块（异步路径：worker 生成，下一帧 PumpPending upload）。
	if (NearJob.IsValid() || EditDirtyChunks.Num() == 0)
	{
		return 0;
	}
	const FIntPoint Coord = EditDirtyChunks[0];
	EditDirtyChunks.RemoveAt(0, EAllowShrinking::No);
	const int32 Index = FindChunkIndex(MakeChunkKey(Coord.X, Coord.Y));
	if (Index == INDEX_NONE)
	{
		return 0;
	}
	const bool bCollisionWanted = IsNearCenter(Coord.X, Coord.Y) && GetTerrainNearCollisionEnabled() != 0;
	RebuildChunkAt(Index, Terrain, Coord.X, Coord.Y, bCollisionWanted, /*bSync=*/false,
	               /*bEditRebuild=*/true, EditQueueSeconds);
	++EditRebuildCount;
	return 1;
}

int32 UFactoryTerrainMeshComponent::GetTriangleCount() const
{
	int32 Count = 0;
	for (const UFactoryTerrainChunkMesh* Mesh : ChunkMeshes)
	{
		if (Mesh != nullptr)
		{
			Count += Mesh->GetTriangleCount();
		}
	}
	return Count;
}

void UFactoryTerrainMeshComponent::InvalidateEditVersions()
{
	// 只有「上一次窗口里真的有编辑」才需要整窗重排：没有编辑时重置缓存就够了，
	// 读档后 SyncEditedChunks 会把新存档里版本号 >0 的块按版本差挑出来。
	bool bHadEdits = false;
	for (const TPair<std::int64_t, std::uint64_t>& Pair : ChunkEditVersions)
	{
		if (Pair.Value != 0)
		{
			bHadEdits = true;
			break;
		}
	}
	ChunkEditVersions.Reset();
	EditDirtyChunks.Reset();
	if (!bHadEdits)
	{
		return;
	}
	for (int32 Index = 0; Index < ChunkKeys.Num(); ++Index)
	{
		const std::int64_t Key = ChunkKeys[Index];
		EditDirtyChunks.Add(FIntPoint(static_cast<int32>(static_cast<std::uint32_t>(Key >> 32)),
		                              static_cast<int32>(static_cast<std::uint32_t>(Key))));
	}
	if (EditDirtyChunks.Num() > 0)
	{
		EditQueueSeconds = FPlatformTime::Seconds();
		UE_LOG(LogFactoryTerrainMesh, Display,
		       TEXT("[C2] edit version cache invalidated; %d resident chunk(s) queued"),
		       EditDirtyChunks.Num());
	}
}

FString UFactoryTerrainMeshComponent::DescribeCollision()
{
	FString Detail;
	int32 WithCollision = 0;
	for (int32 Index = 0; Index < ChunkMeshes.Num(); ++Index)
	{
		UFactoryTerrainChunkMesh* Mesh = ChunkMeshes[Index];
		const std::int64_t Key = ChunkKeys[Index];
		const int32 ChunkX = static_cast<int32>(static_cast<std::uint32_t>(Key >> 32));
		const int32 ChunkY = static_cast<int32>(static_cast<std::uint32_t>(Key));
		const bool bCollision = Mesh != nullptr && Mesh->GetCollisionEnabled() != ECollisionEnabled::NoCollision;
		const bool bBody = Mesh != nullptr && Mesh->GetBodySetup() != nullptr;
		WithCollision += bCollision ? 1 : 0;
		if (Mesh != nullptr && bCollision)
		{
			// 只打印有碰撞的块（远处关掉碰撞的块不刷屏）。
			Detail += FString::Printf(TEXT("(%d,%d)d%d c=%d body=%d tris=%d "), ChunkX, ChunkY,
			                          FMath::Max(FMath::Abs(ChunkX - CenterChunkX),
			                                     FMath::Abs(ChunkY - CenterChunkY)),
			                          bCollision ? 1 : 0, bBody ? 1 : 0, Mesh->GetTriangleCount());
		}
	}
	return FString::Printf(TEXT("collision=%d/%d radius=%d center=(%d,%d) [%s]"), WithCollision,
	                       ChunkMeshes.Num(), CollisionRadiusChunks, CenterChunkX, CenterChunkY, *Detail);
}

int32 UFactoryTerrainMeshComponent::GetCollisionChunkCount() const
{
	int32 Count = 0;
	for (const UFactoryTerrainChunkMesh* Mesh : ChunkMeshes)
	{
		if (Mesh != nullptr && Mesh->GetCollisionEnabled() != ECollisionEnabled::NoCollision)
		{
			++Count;
		}
	}
	return Count;
}

FString UFactoryTerrainMeshComponent::Describe() const
{
	const TCHAR* DetailName = CenterChunkDetail == 0
	                              ? TEXT("legacy1m")
	                              : (CenterChunkDetail == 2 ? TEXT("center0.5m+ring1m")
	                                                        : TEXT("ring1m"));
	const float EffectiveSigma =
	    CenterChunkDetail == 0 ? LegacySmoothingSigmaMeters : EffectiveSmoothingSigmaMeters();
	return FString::Printf(
	    TEXT("mesh chunks=%d(%dx%d) tris=%d quads=%d collision=%d pending=%d centerChunk=(%d,%d) "
	         "detail=%s smooth=sigma%.1fm/%.2f chunk_build=%.2fms peak=%.2fms "
	         "async_built=%d worker_last=%.2fms worker_peak=%.2fms upload_last=%.2fms "
	         "upload_peak=%.2fms pool=%d"),
	    GetChunkCount(), WindowChunksPerSide, WindowChunksPerSide, GetTriangleCount(), GetQuadCount(),
	    GetCollisionChunkCount(), PendingChunks.Num(), CenterChunkX, CenterChunkY, DetailName,
	    EffectiveSigma, SmoothingStrength, LastChunkBuildMs, PeakChunkBuildMs, AsyncChunksBuilt,
	    LastWorkerMs, PeakWorkerMs, LastUploadMs, PeakUploadMs, FreeChunkMeshes.Num());
}
// ---------------------------------------------------------------------------
// S45：中景 / 远场 LOD 场实现
//
// 目标：把「玩家周围只有 3×3 个 64 m 区块、外面一块 8 km 平板」变成
//   近景 5×5（320 m，1 m/0.5 m）→ 中景环（步长 2/4/8/16/32 m，到 5 km）→ 远场 LOD
//   （步长 32 m，到 8 km）→ 地平线裙环（128 m，到 16 km）
// 且所有层都不重叠、边界用裙边封缝（见 FBuildParams::SkirtSides）。
//
// 关键取舍（报告 §「参数与理由」有实测）：
//   - 中景环**跟随玩家**（内洞 = 近景窗口，逐米精确对齐），每次跨 64 m 区块重建一次，
//     按 Pump 预算摊到多帧（默认 ≤2.5 ms/帧，与近景区块流送共用预算）。
//   - 远场 LOD 场**锚定**在 A 上（A = 玩家位置按 1024 m 取整），只在玩家离开 A 超过
//     rebase 距离时整场重锚。8 km / 32 m 的远场约 20 万 quad，逐米重建会直接击穿 60 fps；
//     锚定后它的边界是固定的，中景环把外边界裁到 A ± FarHole，两者逐米重合。
//   - 中景环外圈步长封顶 32 m：保证与远场 32 m s 的边界顶点在同一步长栅格上（同相位的
//     32 m 采样在两端逐位相同，这条边不需要靠裙边兜）。其余环间边界步长不同，靠裙边。
// ---------------------------------------------------------------------------

namespace
{
/** 与世界地块网格对齐（P 是区块中心，所以 ±r 都落在 32 m 的整数倍上）。 */
int32 LodRoundToMultiple(int32 Value, int32 Multiple)
{
	const int32 SafeMultiple = FMath::Max(1, Multiple);
	return FMath::RoundToInt(static_cast<float>(Value) / static_cast<float>(SafeMultiple)) * SafeMultiple;
}

/** 中景环：步长从 2 m 起随半径翻倍，封顶 32 m（与远场 farstep 对齐）。 */
int32 RingStepForIndex(int32 RingIndex)
{
	return FMath::Min(2 << FMath::Clamp(RingIndex, 0, 5), 32);
}

/** 裙边下垂深度：步长越大、相邻层的高度差越大，所以按步长给（cm）。 */
float SkirtDepthForStep(int32 StepTiles)
{
	return 100.0f + 50.0f * static_cast<float>(FMath::Max(1, StepTiles));
}

/** 环形/远端矩形的一条边（P 为中心的方形环的四块之一）。 */
struct FRingRect
{
	int32 MinX = 0;
	int32 MinY = 0;
	int32 SizeX = 0;
	int32 SizeY = 0;
	bool bValid = false;
};

FRingRect MakeRect(int32 MinX, int32 MinY, int32 MaxX, int32 MaxY)
{
	FRingRect Rect;
	Rect.MinX = MinX;
	Rect.MinY = MinY;
	Rect.SizeX = MaxX - MinX;
	Rect.SizeY = MaxY - MinY;
	Rect.bValid = Rect.SizeX > 0 && Rect.SizeY > 0;
	return Rect;
}

FRingRect ClipRect(const FRingRect& Rect, int32 ClipMinX, int32 ClipMinY, int32 ClipMaxX, int32 ClipMaxY)
{
	if (!Rect.bValid)
	{
		return Rect;
	}
	return MakeRect(FMath::Max(Rect.MinX, ClipMinX), FMath::Max(Rect.MinY, ClipMinY),
	                FMath::Min(Rect.MinX + Rect.SizeX, ClipMaxX), FMath::Min(Rect.MinY + Rect.SizeY, ClipMaxY));
}

/** 中心 P 的方形环 {r_in < max(|dx|,|dy|) <= r_out} 的四块（N/S 满宽，W/E 只取中段）。 */
FRingRect MakeRingSide(int32 Side, int32 CenterX, int32 CenterY, int32 InnerRadius, int32 OuterRadius)
{
	switch (Side)
	{
	case 0: // North
		return MakeRect(CenterX - OuterRadius, CenterY + InnerRadius, CenterX + OuterRadius,
		                CenterY + OuterRadius);
	case 1: // South
		return MakeRect(CenterX - OuterRadius, CenterY - OuterRadius, CenterX + OuterRadius,
		                CenterY - InnerRadius);
	case 2: // West
		return MakeRect(CenterX - OuterRadius, CenterY - InnerRadius, CenterX - InnerRadius,
		                CenterY + InnerRadius);
	default: // East
		return MakeRect(CenterX + InnerRadius, CenterY - InnerRadius, CenterX + OuterRadius,
		                CenterY + InnerRadius);
	}
}
} // namespace

UFactoryTerrainLodComponent::UFactoryTerrainLodComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetMobility(EComponentMobility::Movable);
}

void UFactoryTerrainLodComponent::SetTerrainMaterial(UMaterialInterface* Material)
{
	TerrainMaterial = Material;
	for (FSlot& Slot : Slots)
	{
		if (Slot.Mesh != nullptr)
		{
			Slot.Mesh->SetMaterial(0, Material);
		}
	}
}

bool UFactoryTerrainLodComponent::IsEnabled() const
{
	return GetTerrainLodFieldEnabled() != 0;
}

float UFactoryTerrainLodComponent::SkirtDepthCmForStep(int32 StepTiles) const
{
	return SkirtDepthForStep(StepTiles);
}

int32 UFactoryTerrainLodComponent::FindSlotIndex(int32 Id) const
{
	for (int32 Index = 0; Index < Slots.Num(); ++Index)
	{
		if (Slots[Index].Id == Id)
		{
			return Index;
		}
	}
	return INDEX_NONE;
}

UFactoryTerrainChunkMesh* UFactoryTerrainLodComponent::GetOrCreateSlotMesh(FSlot& Slot)
{
	if (Slot.Mesh != nullptr)
	{
		return Slot.Mesh;
	}
	AActor* Owner = GetOwner();
	UFactoryTerrainChunkMesh* Mesh =
	    NewObject<UFactoryTerrainChunkMesh>(Owner != nullptr ? static_cast<UObject*>(Owner) : this);
	if (Mesh == nullptr)
	{
		return nullptr;
	}
	Mesh->SetupAttachment(this);
	Mesh->SetMobility(EComponentMobility::Movable);
	Mesh->RegisterComponent();
	Mesh->SetVisibility(false, true);
	Slot.Mesh = Mesh;
	SlotMeshRefs.Add(Mesh);
	return Mesh;
}

void UFactoryTerrainLodComponent::DestroySlotMesh(FSlot& Slot)
{
	if (Slot.Mesh != nullptr)
	{
		Slot.Mesh->ClearAllMeshSections();
		Slot.Mesh->SetVisibility(false, true);
	}
	Slot.bBuilt = false;
	Slot.BuiltSizeTiles = 0;
}

int32 UFactoryTerrainLodComponent::MarkEditedSlotsDirty(int32 X0, int32 Y0, int32 X1, int32 Y1)
{
	if (X1 < X0)
	{
		Swap(X0, X1);
	}
	if (Y1 < Y0)
	{
		Swap(Y0, Y1);
	}
	int32 Queued = 0;
	for (int32 SlotIndex = 0; SlotIndex < Slots.Num(); ++SlotIndex)
	{
		FSlot& Slot = Slots[SlotIndex];
		if (!Slot.bBuilt || Slot.Mesh == nullptr)
		{
			continue;
		}
		const int32 SizeY = Slot.SizeTilesY > 0 ? Slot.SizeTilesY : Slot.SizeTiles;
		const bool bOverlaps = Slot.StartX <= X1 && (Slot.StartX + Slot.SizeTiles) > X0 &&
		                       Slot.StartY <= Y1 && (Slot.StartY + SizeY) > Y0;
		if (!bOverlaps)
		{
			continue;
		}
		if (!Slot.bDirty)
		{
			Slot.bDirty = true;
			PendingSlots.Add(SlotIndex);
			++Queued;
			++EditRebuildCount;
			UE_LOG(LogFactoryTerrainMesh, Display,
			       TEXT("[C2] edit dirty lod slot id=%d kind=%d rect=[%d..%d, %d..%d] step=%d"),
			       Slot.Id, Slot.Kind, Slot.StartX, Slot.StartX + Slot.SizeTiles, Slot.StartY,
			       Slot.StartY + SizeY, Slot.StepTiles);
		}
	}
	return Queued;
}

int32 UFactoryTerrainLodComponent::BuildSlot(const World::WorldGen::TerrainGenerator& Terrain, FSlot& Slot)
{
	UFactoryTerrainChunkMesh* Mesh = GetOrCreateSlotMesh(Slot);
	if (Mesh == nullptr)
	{
		return 0;
	}
	FFactoryTerrainMeshBuilder::FBuildParams Params;
	Params.StartTileX = Slot.StartX;
	Params.StartTileY = Slot.StartY;
	Params.SizeTiles = Slot.SizeTiles;
	Params.SizeTilesY = Slot.SizeTilesY;
	Params.StepTiles = Slot.StepTiles;
	Params.Subdiv = 1;
	Params.bCatmullRom = true;
	Params.SmoothingSigmaMeters = EffectiveSmoothingSigmaMeters();
	Params.SkirtSides = Slot.SkirtSides;
	Params.SkirtDepthCm = SkirtDepthCmForStep(Slot.StepTiles);
	Mesh->BuildParams(Terrain, Params, /*bCollision=*/false);
	if (TerrainMaterial != nullptr)
	{
		Mesh->SetMaterial(0, TerrainMaterial);
	}
	Mesh->SetVisibility(true, true);

	Slot.BuiltStartX = Slot.StartX;
	Slot.BuiltStartY = Slot.StartY;
	Slot.BuiltSizeTiles = Slot.SizeTiles;
	Slot.BuiltSizeTilesY = Slot.SizeTilesY;
	Slot.BuiltStepTiles = Slot.StepTiles;
	Slot.bBuilt = true;
	Slot.bDirty = false;

	const double SlotMs = Mesh->GetLastBuildMs();
	PeakBuildMs = FMath::Max(PeakBuildMs, SlotMs);
	LastBuiltSlotIndex = Slot.Id;
	return 1;
}

int32 UFactoryTerrainLodComponent::ComputeTargetLayout(int32 CenterTileX, int32 CenterTileY,
                                                       int32 NearChunksPerSide, bool bIncludeFar)
{
	const int32 Window = FMath::Max(3, NearChunksPerSide | 1);
	NearHalfExtentTiles = (Window * 64) / 2; // 5 → 160 m（窗口 5×5 个 64 m 区块的半宽）
	FarHoleTiles = FMath::Max(256, GetTerrainLodFarHoleTiles());
	RangeTiles = FMath::Max(FarHoleTiles + 1024, GetTerrainLodRangeTiles());
	FarStepTiles = GetTerrainLodFarStepTiles();
	RebaseTiles = GetTerrainLodRebaseTiles();
	HorizonOuterTiles = 16384;
	HorizonStepTiles = 128;

	// 环半径：几何阶梯（每环外半径 ≈1.6×，步长每环翻倍，封顶 32 m），直到覆盖
	// 「锚点最远偏移 + 远场内洞」。比值取 1.6 而不是 2：步长翻倍时环面积的增幅更小，
	// 每环 quad 数从 7.7 万降到 1–4 万（见报告 §参数选择），跟随重建才能压进 2.5 ms/帧预算。
	const int32 MaxCover = FarHoleTiles + RebaseTiles;
	RingRadii.Reset();
	RingRadii.Add(NearHalfExtentTiles);
	{
		int32 Radius = NearHalfExtentTiles;
		while (Radius < MaxCover && RingRadii.Num() < 10)
		{
			Radius = RoundToMultiple(FMath::CeilToInt(static_cast<float>(Radius) * 1.6f), 32);
			RingRadii.Add(Radius);
		}
	}
	RingCount = FMath::Max(0, RingRadii.Num() - 1);

	PendingSlots.Reset();
	int32 Queued = 0;
	// S45：单个槽块必须能在 Pump 预算（≤2.5 ms/帧）内建完，否则跨区块时会掉一帧 ~40 ms。
	// 48×48 格 ≈ 2400 顶点 ≈ 4–5 ms（加上近景区块本身的 12 ms 仍在 16.7 ms 预算内）。
	// 只切中景环（Kind==0）：远场/地平线只在重锚时整场换一次，切成几百片反而把 draw call
	// 和 RT 实例数抬上去（实测 454 片时 GPU +4 ms，远不如 36 整块）。
	constexpr int32 MaxCellsPerPiece = 48;
	auto ApplySlot = [this, &Queued](int32 BaseId, int32 Kind, int32 RingIndex, int32 Side, int32 Piece,
	                                 const FRingRect& Rect, int32 StepTiles)
	{
		const int32 Step = FMath::Max(1, StepTiles);
		const int32 CellsX = Rect.bValid ? Rect.SizeX / Step : 0;
		const int32 CellsY = Rect.bValid ? Rect.SizeY / Step : 0;
		const int32 PieceBudget = Kind == 0 ? MaxCellsPerPiece : FMath::Max(CellsX, CellsY) + 1;
		const int32 PiecesX = FMath::Max(1, FMath::DivideAndRoundUp(CellsX, PieceBudget));
		const int32 PiecesY = FMath::Max(1, FMath::DivideAndRoundUp(CellsY, PieceBudget));
		const int32 PieceCount = FMath::Max(1, PiecesX * PiecesY);
		for (int32 PieceIndex = 0; PieceIndex < PieceCount; ++PieceIndex)
		{
			const int32 PieceY = PieceIndex / PiecesX;
			const int32 PieceX = PieceIndex % PiecesX;
			// 只在矩形有效时切出子矩形；无效时仍然遍历一次，把旧片标记为「不想要」。
			FRingRect SubRect;
			if (Rect.bValid)
			{
				const int32 CellX0 = (CellsX * PieceX) / PiecesX;
				const int32 CellX1 = (CellsX * (PieceX + 1)) / PiecesX;
				const int32 CellY0 = (CellsY * PieceY) / PiecesY;
				const int32 CellY1 = (CellsY * (PieceY + 1)) / PiecesY;
				SubRect = MakeRect(Rect.MinX + CellX0 * Step, Rect.MinY + CellY0 * Step,
				                   Rect.MinX + CellX1 * Step, Rect.MinY + CellY1 * Step);
			}
			const int32 Id = BaseId * 64 + PieceIndex;
			int32 SlotIndex = FindSlotIndex(Id);
			if (SlotIndex == INDEX_NONE)
			{
				if (!SubRect.bValid)
				{
					continue;
				}
				FSlot NewSlot;
				NewSlot.Id = Id;
				SlotIndex = Slots.Add(NewSlot);
			}
			FSlot& Slot = Slots[SlotIndex];
			Slot.Kind = Kind;
			Slot.RingIndex = RingIndex;
			Slot.Side = Side;
			Slot.Piece = Piece;
			Slot.bWanted = SubRect.bValid;
			if (!SubRect.bValid)
			{
				continue;
			}
			Slot.StartX = SubRect.MinX;
			Slot.StartY = SubRect.MinY;
			Slot.SizeTiles = SubRect.SizeX;
			Slot.SizeTilesY = SubRect.SizeY;
			Slot.StepTiles = Step;
			Slot.SkirtSides = static_cast<int32>(ETerrainSkirtSide::All);
			const bool bChanged = !Slot.bBuilt || Slot.BuiltStartX != Slot.StartX ||
			                      Slot.BuiltStartY != Slot.StartY ||
			                      Slot.BuiltSizeTiles != Slot.SizeTiles ||
			                      Slot.BuiltSizeTilesY != Slot.SizeTilesY ||
			                      Slot.BuiltStepTiles != Slot.StepTiles;
			if (bChanged)
			{
				Slot.bDirty = true;
				if (!PendingSlots.Contains(SlotIndex))
				{
					PendingSlots.Add(SlotIndex);
				}
				++Queued;
			}
			else
			{
				Slot.bDirty = false;
			}
		}
	};

	// 先全部标记为「本帧不要」，ApplySlot 再逐个点亮；收尾时把没点亮的建好的片清掉。
	for (FSlot& Slot : Slots)
	{
		Slot.bWanted = false;
	}

	const int32 AnchorMinX = AnchorX - FarHoleTiles;
	const int32 AnchorMinY = AnchorY - FarHoleTiles;
	const int32 AnchorMaxX = AnchorX + FarHoleTiles;
	const int32 AnchorMaxY = AnchorY + FarHoleTiles;

	// ---- 中景环（跟随玩家；外圈裁到锚定方框）----
	constexpr int32 RingIdBase = 0;
	for (int32 RingIndex = 0; RingIndex < RingCount; ++RingIndex)
	{
		const int32 InnerRadius = RingRadii[RingIndex];
		const int32 OuterRadius = RingRadii[RingIndex + 1];
		const int32 StepTiles = RingStepForIndex(RingIndex);
		for (int32 Side = 0; Side < 4; ++Side)
		{
			const FRingRect Full = MakeRingSide(Side, CenterTileX, CenterTileY, InnerRadius, OuterRadius);
			const FRingRect Clipped = ClipRect(Full, AnchorMinX, AnchorMinY, AnchorMaxX, AnchorMaxY);
			ApplySlot(RingIdBase + RingIndex * 4 + Side, /*Kind=*/0, RingIndex, Side, 0, Clipped, StepTiles);
		}
	}

	// ---- 远场 LOD（锚定在 A；O 之外到 A ± Range，步长 FarStep）----
	// S45 v2：重锚时远场由后台任务（StartFarJob）生成，这里只在「首次建场」时同步建，
	// 之后远场/地平线槽块由 PumpFarJob/ SwapFarField 管理，不再参与每帧布局。
	constexpr int32 FarIdBase = 100;
	const int32 FarStep = FarStepTiles;
	if (bIncludeFar)
	{
		const int32 OuterMinX = AnchorX - RangeTiles;
		const int32 OuterMaxX = AnchorX + RangeTiles;
		const int32 OuterMinY = AnchorY - RangeTiles;
		const int32 OuterMaxY = AnchorY + RangeTiles;
		// N/S 各切两段，守住 PMC 单 section 顶点上限（8 km 宽 32 m 步长 = 257 行列）。
		const int32 MidX = AnchorX;
		ApplySlot(FarIdBase + 0, /*Kind=*/1, 0, 0, 0,
		          MakeRect(OuterMinX, AnchorMaxY, MidX, OuterMaxY), FarStep);
		ApplySlot(FarIdBase + 1, /*Kind=*/1, 0, 0, 1,
		          MakeRect(MidX, AnchorMaxY, OuterMaxX, OuterMaxY), FarStep);
		ApplySlot(FarIdBase + 2, /*Kind=*/1, 0, 1, 0,
		          MakeRect(OuterMinX, OuterMinY, MidX, AnchorMinY), FarStep);
		ApplySlot(FarIdBase + 3, /*Kind=*/1, 0, 1, 1,
		          MakeRect(MidX, OuterMinY, OuterMaxX, AnchorMinY), FarStep);
		ApplySlot(FarIdBase + 4, /*Kind=*/1, 0, 2, 0,
		          MakeRect(OuterMinX, AnchorMinY, AnchorMinX, AnchorMaxY), FarStep);
		ApplySlot(FarIdBase + 5, /*Kind=*/1, 0, 3, 0,
		          MakeRect(AnchorMaxX, AnchorMinY, OuterMaxX, AnchorMaxY), FarStep);
	}

	// ---- 地平线裙环（可选）：Range 之外到 16 km，128 m 步长，只兜航空视角 ----
	constexpr int32 HorizonIdBase = 200;
	if (bIncludeFar && GetTerrainLodHorizonEnabled() != 0)
	{
		const int32 HorizonStep = HorizonStepTiles;
		const int32 HMinX = AnchorX - HorizonOuterTiles;
		const int32 HMaxX = AnchorX + HorizonOuterTiles;
		const int32 HMinY = AnchorY - HorizonOuterTiles;
		const int32 HMaxY = AnchorY + HorizonOuterTiles;
		const int32 MidX = AnchorX;
		ApplySlot(HorizonIdBase + 0, /*Kind=*/2, 0, 0, 0,
		          MakeRect(HMinX, AnchorY + RangeTiles, MidX, HMaxY), HorizonStep);
		ApplySlot(HorizonIdBase + 1, /*Kind=*/2, 0, 0, 1,
		          MakeRect(MidX, AnchorY + RangeTiles, HMaxX, HMaxY), HorizonStep);
		ApplySlot(HorizonIdBase + 2, /*Kind=*/2, 0, 1, 0,
		          MakeRect(HMinX, HMinY, MidX, AnchorY - RangeTiles), HorizonStep);
		ApplySlot(HorizonIdBase + 3, /*Kind=*/2, 0, 1, 1,
		          MakeRect(MidX, HMinY, HMaxX, AnchorY - RangeTiles), HorizonStep);
		ApplySlot(HorizonIdBase + 4, /*Kind=*/2, 0, 2, 0,
		          MakeRect(HMinX, AnchorY - RangeTiles, AnchorX - RangeTiles, AnchorY + RangeTiles),
		          HorizonStep);
		ApplySlot(HorizonIdBase + 5, /*Kind=*/2, 0, 3, 0,
		          MakeRect(AnchorX + RangeTiles, AnchorY - RangeTiles, HMaxX, AnchorY + RangeTiles),
		          HorizonStep);
	}

	// 收尾：本帧没有点亮的中景环槽块（窗口/LOD 阶梯变化后多余出来的片）直接清掉。
	// 远场/地平线槽块（Kind!=0）由重锚代际管理，不在这里扫。
	for (FSlot& Slot : Slots)
	{
		if (Slot.Kind == 0 && !Slot.bWanted && Slot.bBuilt)
		{
			DestroySlotMesh(Slot);
		}
	}
	return Queued;
}

void UFactoryTerrainLodComponent::MarkPlanChanged()
{
	for (FSlot& Slot : Slots)
	{
		if (Slot.bBuilt)
		{
			Slot.bDirty = true;
		}
	}
}

int32 UFactoryTerrainLodComponent::Stream(const World::WorldGen::TerrainGenerator& Terrain,
                                         int32 CenterTileX, int32 CenterTileY, int32 NearChunksPerSide,
                                         bool bImmediate)
{
	LastStreamQueued = 0;
	if (!IsEnabled())
	{
		Clear();
		return 0;
	}
	const double StartSeconds = FPlatformTime::Seconds();
	LastCenterTileX = CenterTileX;
	LastCenterTileY = CenterTileY;
	LastNearChunksPerSide = NearChunksPerSide;

	// 首次建场：同步建（此时还没有可见地形，早一点有地平线比省一帧重要）。
	const bool bFirstBuild = !bAnchorValid;
	if (bFirstBuild)
	{
		AnchorX = RoundToMultiple(CenterTileX, 1024);
		AnchorY = RoundToMultiple(CenterTileY, 1024);
		bAnchorValid = true;
		NewAnchorX = AnchorX;
		NewAnchorY = AnchorY;
		ActiveFarGeneration = 0;
		++RebaseCount;
	}

	// 后台远场数据已全部 upload、且中景环已按新锚点重排完成 → 一帧内切换可见性。
	if (bFarSwapPending && PendingSlots.Num() == 0 && !FarJob.IsValid())
	{
		SwapFarField();
	}

	// 玩家离锚点超过 rebase 距离：启动后台重锚（旧远场继续可见，不产生帧尖峰）。
	if (!bFirstBuild && !FarJob.IsValid() && !bFarSwapPending &&
	    FMath::Max(FMath::Abs(CenterTileX - AnchorX), FMath::Abs(CenterTileY - AnchorY)) > RebaseTiles)
	{
		StartFarJob(Terrain, CenterTileX, CenterTileY);
	}

	// 中景环始终按「当前可见远场所对应的锚点」裁剪；远场槽块只在首次建场时同步建。
	const bool bIncludeFar = bFirstBuild;
	LastStreamQueued = ComputeTargetLayout(CenterTileX, CenterTileY, NearChunksPerSide, bIncludeFar);
	LastStreamMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;

	const int32 Built = Pump(Terrain, bImmediate ? TNumericLimits<double>::Max() : 0.0);
	if (bFirstBuild)
	{
		LastRebaseBuilds = Built;
		UE_LOG(LogFactoryTerrainMesh, Display,
		       TEXT("[S45] LOD first build A=(%d,%d) hole=%dm range=%dm step=%dm slots=%d rebuild=%.2fms"),
		       AnchorX, AnchorY, FarHoleTiles, RangeTiles, FarStepTiles, Built,
		       (FPlatformTime::Seconds() - StartSeconds) * 1000.0);
	}
	return Built;
}

void UFactoryTerrainLodComponent::LaunchFarBuild(int32 Index)
{
	if (!FarJob.IsValid() || !FarJob->Targets.IsValidIndex(Index))
	{
		return;
	}
	FarJob->BuildingIndex = Index;
	FarJob->BuildingDone.store(0);
	TSharedPtr<FFactoryTerrainFarJob> Job = FarJob;
	UE::Tasks::Launch(
	    UE_SOURCE_LOCATION,
	    [Job, Index]()
	    {
		    const FFactoryTerrainFarJob::FTarget& Target = Job->Targets[Index];
		    FFactoryTerrainMeshBuilder::FBuildParams Params;
		    Params.StartTileX = Target.StartX;
		    Params.StartTileY = Target.StartY;
		    Params.SizeTiles = Target.SizeX;
		    Params.SizeTilesY = Target.SizeY;
		    Params.StepTiles = Target.Step;
		    Params.Subdiv = 1;
		    Params.bCatmullRom = true;
		    Params.SmoothingSigmaMeters = EffectiveSmoothingSigmaMeters();
		    Params.SkirtSides = static_cast<int32>(ETerrainSkirtSide::All);
		    Params.SkirtDepthCm = 100.0f + 50.0f * static_cast<float>(FMath::Max(1, Target.Step));
		    TSharedPtr<FFactoryTerrainMeshData> Data = MakeShared<FFactoryTerrainMeshData>();
		    FFactoryTerrainMeshBuilder::BuildGrid(Job->Terrain, Params, *Data);
		    Job->Data[Index] = Data;
		    Job->BuildingDone.store(1);
	    },
	    UE::Tasks::ETaskPriority::BackgroundLow);
}

void UFactoryTerrainLodComponent::StartFarJob(const World::WorldGen::TerrainGenerator& Terrain,
                                              int32 CenterTileX, int32 CenterTileY)
{
	NewAnchorX = RoundToMultiple(CenterTileX, 1024);
	NewAnchorY = RoundToMultiple(CenterTileY, 1024);
	// S45 v4：远场只保留两代（0/1 交替），组件池化复用——不再每代 create/destroy 12 块大网格。
	PendingFarGeneration = 1 - ActiveFarGeneration;
	++RebaseCount;

	TSharedRef<FFactoryTerrainFarJob> Job = MakeShared<FFactoryTerrainFarJob>();
	Job->Terrain = Terrain;
	Job->Generation = PendingFarGeneration;
	Job->AnchorX = NewAnchorX;
	Job->AnchorY = NewAnchorY;
	const int32 Hole = FarHoleTiles;
	const int32 Range = RangeTiles;
	const int32 FarStep = FarStepTiles;
	const int32 HTo = HorizonOuterTiles;
	const int32 HStep = HorizonStepTiles;
	const int32 Ax = NewAnchorX;
	const int32 Ay = NewAnchorY;
	auto AddFar = [&Job, FarStep](int32 Id, int32 MinX, int32 MinY, int32 MaxX, int32 MaxY)
	{
		FFactoryTerrainFarJob::FTarget Target;
		Target.Id = Id;
		Target.StartX = MinX;
		Target.StartY = MinY;
		Target.SizeX = MaxX - MinX;
		Target.SizeY = MaxY - MinY;
		Target.Step = FarStep;
		if (Target.SizeX > 0 && Target.SizeY > 0)
		{
			Job->Targets.Add(Target);
		}
	};
	// 远场：O 之外到 A±Range（N/S 各切两段守住 60k 顶点上限）。
	AddFar(100, Ax - Range, Ay + Hole, Ax, Ay + Range);
	AddFar(101, Ax, Ay + Hole, Ax + Range, Ay + Range);
	AddFar(102, Ax - Range, Ay - Range, Ax, Ay - Hole);
	AddFar(103, Ax, Ay - Range, Ax + Range, Ay - Hole);
	AddFar(104, Ax - Range, Ay - Hole, Ax - Hole, Ay + Hole);
	AddFar(105, Ax + Hole, Ay - Hole, Ax + Range, Ay + Hole);
	if (GetTerrainLodHorizonEnabled() != 0)
	{
		auto AddHorizon = [&Job, HStep](int32 Id, int32 MinX, int32 MinY, int32 MaxX, int32 MaxY)
		{
			FFactoryTerrainFarJob::FTarget Target;
			Target.Id = Id;
			Target.StartX = MinX;
			Target.StartY = MinY;
			Target.SizeX = MaxX - MinX;
			Target.SizeY = MaxY - MinY;
			Target.Step = HStep;
			if (Target.SizeX > 0 && Target.SizeY > 0)
			{
				Job->Targets.Add(Target);
			}
		};
		AddHorizon(200, Ax - HTo, Ay + Range, Ax, Ay + HTo);
		AddHorizon(201, Ax, Ay + Range, Ax + HTo, Ay + HTo);
		AddHorizon(202, Ax - HTo, Ay - HTo, Ax, Ay - Range);
		AddHorizon(203, Ax, Ay - HTo, Ax + HTo, Ay - Range);
		AddHorizon(204, Ax - HTo, Ay - Range, Ax - Range, Ay + Range);
		AddHorizon(205, Ax + Range, Ay - Range, Ax + HTo, Ay + Range);
	}
	Job->Data.SetNum(Job->Targets.Num());
	FarJob = Job;
	FarJobUploaded = 0;
	UE_LOG(LogFactoryTerrainMesh, Display,
	       TEXT("[S45] LOD rebase started: A=(%d,%d)->(%d,%d) gen=%d targets=%d (per-slot async, "
	            "1 in flight)"),
	       AnchorX, AnchorY, NewAnchorX, NewAnchorY, Job->Generation, Job->Targets.Num());
	LaunchFarBuild(0);
}

int32 UFactoryTerrainLodComponent::PumpFarJob(double BudgetMs)
{
	if (!FarJob.IsValid())
	{
		return 0;
	}
	int32 Uploaded = 0;
	const double StartSeconds = FPlatformTime::Seconds();
	// 1) 在飞的那一块已完成 → upload 成 section（复用两代槽位的组件，不 create/destroy）。
	if (FarJob->BuildingIndex != INDEX_NONE && FarJob->BuildingDone.load() != 0)
	{
		const int32 Index = FarJob->BuildingIndex;
		const FFactoryTerrainFarJob::FTarget& Target = FarJob->Targets[Index];
		const TSharedPtr<FFactoryTerrainMeshData>& Data = FarJob->Data[Index];
		// 与 ComputeTargetLayout 的槽位 ID 公式一致：Id = BaseId*64 + PieceIndex（远场不分片，Piece=0）
		const int32 Id = (FarJob->Generation * 1000 + Target.Id) * 64;
		int32 SlotIndex = FindSlotIndex(Id);
		if (SlotIndex == INDEX_NONE)
		{
			FSlot NewSlot;
			NewSlot.Id = Id;
			Slots.Add(NewSlot);
			SlotIndex = Slots.Num() - 1;
		}
		FSlot& Slot = Slots[SlotIndex];
		Slot.Kind = Target.Id >= 200 ? 2 : 1;
		Slot.FarGeneration = FarJob->Generation;
		Slot.StartX = Target.StartX;
		Slot.StartY = Target.StartY;
		Slot.SizeTiles = Target.SizeX;
		Slot.SizeTilesY = Target.SizeY;
		Slot.StepTiles = Target.Step;
		Slot.SkirtSides = static_cast<int32>(ETerrainSkirtSide::All);
		Slot.bWanted = true;
		UFactoryTerrainChunkMesh* Mesh = GetOrCreateSlotMesh(Slot);
		if (Mesh != nullptr && Data.IsValid())
		{
			const double UploadStart = FPlatformTime::Seconds();
			Mesh->BuildFromData(*Data, /*bCollision=*/false);
			if (TerrainMaterial != nullptr)
			{
				Mesh->SetMaterial(0, TerrainMaterial);
			}
			Mesh->SetVisibility(false, true); // 旧远场还在可见，等 SwapFarField 再切
			LastUploadMs = (FPlatformTime::Seconds() - UploadStart) * 1000.0;
			PeakUploadMs = FMath::Max(PeakUploadMs, LastUploadMs);
			Slot.bBuilt = true;
			Slot.bDirty = false;
			Slot.BuiltStartX = Slot.StartX;
			Slot.BuiltStartY = Slot.StartY;
			Slot.BuiltSizeTiles = Slot.SizeTiles;
			Slot.BuiltSizeTilesY = Slot.SizeTilesY;
			Slot.BuiltStepTiles = Slot.StepTiles;
		}
		FarJob->Data[Index].Reset();
		FarJob->BuildingIndex = INDEX_NONE;
		FarJob->BuildingDone.store(0);
		++FarJob->UploadedCount;
		++FarJobUploaded;
		Uploaded = 1;
	}
	// 2) 停一块、跑一块：所有块都 upload 完 → 切锚点 + 中景环 re-clip；否则启动下一块。
	if (FarJob->UploadedCount >= FarJob->Targets.Num())
	{
		AnchorX = NewAnchorX;
		AnchorY = NewAnchorY;
		bFarSwapPending = true;
		FarJob.Reset();
		FarJobUploaded = 0;
		LastStreamQueued = ComputeTargetLayout(LastCenterTileX, LastCenterTileY,
		                                       LastNearChunksPerSide, /*bIncludeFar=*/false);
		UE_LOG(LogFactoryTerrainMesh, Display,
		       TEXT("[S45] LOD rebase uploaded: A=(%d,%d) ring retrim queued=%d (old far still visible "
		            "until retrim finishes)"),
		       AnchorX, AnchorY, LastStreamQueued);
	}
	else if (FarJob->BuildingIndex == INDEX_NONE && FarJob->NextToBuild < FarJob->Targets.Num())
	{
		const int32 Next = FarJob->NextToBuild++;
		LaunchFarBuild(Next);
	}
	return Uploaded;
}

void UFactoryTerrainLodComponent::SwapFarField()
{
	if (!bFarSwapPending)
	{
		return;
	}
	int32 Shown = 0;
	int32 Hidden = 0;
	for (FSlot& Slot : Slots)
	{
		if (Slot.Kind == 0)
		{
			continue;
		}
		if (Slot.FarGeneration == ActiveFarGeneration)
		{
			// 旧代隐藏但**保留组件**：下次重锚（两代交替）直接复用，不再 create/destroy。
			if (Slot.Mesh != nullptr)
			{
				Slot.Mesh->SetVisibility(false, true);
				++Hidden;
			}
			continue;
		}
		if (Slot.Mesh != nullptr)
		{
			Slot.Mesh->SetVisibility(true, true);
			++Shown;
		}
	}
	ActiveFarGeneration = PendingFarGeneration;
	PendingFarGeneration = -1;
	bFarSwapPending = false;
	++RebaseJobCount;
	UE_LOG(LogFactoryTerrainMesh, Display,
	       TEXT("[S45] LOD rebase swapped: A=(%d,%d) farGen=%d shown=%d oldHidden=%d (pooled)"),
	       AnchorX, AnchorY, ActiveFarGeneration, Shown, Hidden);
}

const TCHAR* UFactoryTerrainLodComponent::RebasePhaseText() const
{
	if (FarJob.IsValid())
	{
		return FarJob->BuildingIndex != INDEX_NONE ? TEXT("building-async") : TEXT("uploading");
	}
	if (bFarSwapPending)
	{
		return TEXT("ring-retrim");
	}
	return TEXT("idle");
}

int32 UFactoryTerrainLodComponent::Pump(const World::WorldGen::TerrainGenerator& Terrain, double BudgetMs)
{
	const double StartSeconds = FPlatformTime::Seconds();
	// 1) 远场后台数据 upload（每帧 1–2 块，占本帧预算）。
	PumpFarJob(FMath::Min(BudgetMs, 4.0));
	// 2) 中景环 pending（正常跨区块流送 + 重锚后的 re-clip）。
	int32 Built = 0;
	while (PendingSlots.Num() > 0)
	{
		if (Built > 0 && (FPlatformTime::Seconds() - StartSeconds) * 1000.0 >= BudgetMs)
		{
			break;
		}
		const int32 SlotIndex = PendingSlots[0];
		PendingSlots.RemoveAt(0, EAllowShrinking::No);
		if (!Slots.IsValidIndex(SlotIndex) || !Slots[SlotIndex].bDirty)
		{
			continue;
		}
		Built += BuildSlot(Terrain, Slots[SlotIndex]);
	}
	// 3) re-clip 完成、没有后台任务 → 一帧内切换远场可见性。
	if (bFarSwapPending && PendingSlots.Num() == 0 && !FarJob.IsValid())
	{
		SwapFarField();
	}
	if (Built > 0)
	{
		LastPumpMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
		PeakPumpMs = FMath::Max(PeakPumpMs, LastPumpMs);
	}
	return Built;
}

void UFactoryTerrainLodComponent::Clear()
{
	for (FSlot& Slot : Slots)
	{
		if (Slot.Mesh != nullptr)
		{
			Slot.Mesh->DestroyComponent();
			Slot.Mesh = nullptr;
		}
		Slot.bBuilt = false;
		Slot.bDirty = false;
		Slot.bWanted = false;
	}
	Slots.Reset();
	SlotMeshRefs.Reset();
	PendingSlots.Reset();
	FarJob.Reset();
	FarJobUploaded = 0;
	ActiveFarGeneration = 0;
	PendingFarGeneration = -1;
	bFarSwapPending = false;
	bAnchorValid = false;
	AnchorX = 0;
	AnchorY = 0;
}

int32 UFactoryTerrainLodComponent::GetBuiltSlotCount() const
{
	int32 Count = 0;
	for (const FSlot& Slot : Slots)
	{
		if (Slot.bBuilt)
		{
			++Count;
		}
	}
	return Count;
}

int32 UFactoryTerrainLodComponent::GetTriangleCount() const
{
	int32 Count = 0;
	for (const FSlot& Slot : Slots)
	{
		if (Slot.Mesh != nullptr)
		{
			Count += Slot.Mesh->GetTriangleCount();
		}
	}
	return Count;
}

int32 UFactoryTerrainLodComponent::GetBuiltTrianglesByRing(int32 RingIndex) const
{
	int32 Count = 0;
	for (const FSlot& Slot : Slots)
	{
		if (Slot.Kind == 0 && Slot.RingIndex == RingIndex && Slot.Mesh != nullptr)
		{
			Count += Slot.Mesh->GetTriangleCount();
		}
	}
	return Count;
}

FString UFactoryTerrainLodComponent::Describe() const
{
	int32 BuiltRings = 0;
	int32 BuiltFar = 0;
	int32 BuiltHorizon = 0;
	for (const FSlot& Slot : Slots)
	{
		if (!Slot.bBuilt)
		{
			continue;
		}
		if (Slot.Kind == 0)
		{
			++BuiltRings;
		}
		else if (Slot.Kind == 1)
		{
			++BuiltFar;
		}
		else
		{
			++BuiltHorizon;
		}
	}
	return FString::Printf(
	    TEXT("lod slots=%d built=%d (ring=%d far=%d horizon=%d) pending=%d tris=%d nearHalf=%dm "
	         "rings=%d A=(%d,%d) hole=%dm range=%dm farstep=%dm rebases=%d rebase_builds=%d "
	         "queued=%d stream=%.2fms build_peak=%.2fms pump_last=%.2fms pump_peak=%.2fms "
	         "rebase_phase=%s far_gen=%d upload_peak=%.2fms"),
	    Slots.Num(), GetBuiltSlotCount(), BuiltRings, BuiltFar, BuiltHorizon, PendingSlots.Num(),
	    GetTriangleCount(), NearHalfExtentTiles, RingCount, AnchorX, AnchorY, FarHoleTiles, RangeTiles,
	    FarStepTiles, RebaseCount, LastRebaseBuilds, LastStreamQueued, LastStreamMs, PeakBuildMs,
	    LastPumpMs, PeakPumpMs, RebasePhaseText(), ActiveFarGeneration, PeakUploadMs);
}

// ---------------------------------------------------------------------------
// S45：LOD 边界自检 + 帧时间/距离截图调试命令
// ---------------------------------------------------------------------------

namespace
{
/** 一小块测试网格：只需要边界上的几个顶点，所以 4×4 个格子即可。 */
bool BuildTestPatch(const World::WorldGen::TerrainGenerator& Terrain, int32 StartTileX, int32 StartTileY,
                    int32 StepTiles, FFactoryTerrainMeshData& Out)
{
	FFactoryTerrainMeshBuilder::FBuildParams Params;
	Params.StartTileX = StartTileX;
	Params.StartTileY = StartTileY;
	Params.SizeTiles = 4 * FMath::Max(1, StepTiles);
	Params.StepTiles = FMath::Max(1, StepTiles);
	Params.Subdiv = 1;
	Params.bCatmullRom = true;
	Params.SmoothingSigmaMeters = EffectiveSmoothingSigmaMeters();
	FFactoryTerrainMeshBuilder::BuildGrid(Terrain, Params, Out);
	return Out.Vertices.Num() > 0;
}
} // namespace

FString UFactoryTerrainLodComponent::VerifySeams(const World::WorldGen::TerrainGenerator& Terrain,
                                                int32 CenterTileX, int32 CenterTileY) const
{
	// 沿「东边界」竖直方向做 5 个公共点的对比：细块东边界列 vs 粗块西边界列。
	// 注意：两块都用各自步长的 BuildGrid，且起点是步长整数倍（相位对齐）——这正是真实
	// LOD 环的构造方式，所以这里测出的高度差就是实际网格边界上的高度差。
	struct FBoundary
	{
		const TCHAR* Label = TEXT("");
		int32 Radius = 0;
		int32 PivotX = 0;
		int32 PivotY = 0;
		int32 FineStep = 1;
		int32 CoarseStep = 2;
	};
	FBoundary Boundaries[12];
	int32 BoundaryCount = 0;
	auto AddBoundary = [&Boundaries, &BoundaryCount](const TCHAR* Label, int32 Radius, int32 PivotX,
	                                                 int32 PivotY, int32 FineStep, int32 CoarseStep)
	{
		if (BoundaryCount >= UE_ARRAY_COUNT(Boundaries))
		{
			return;
		}
		FBoundary& Entry = Boundaries[BoundaryCount++];
		Entry.Label = Label;
		Entry.Radius = Radius;
		Entry.PivotX = PivotX;
		Entry.PivotY = PivotY;
		Entry.FineStep = FineStep;
		Entry.CoarseStep = CoarseStep;
	};

	const int32 WindowHalf = NearHalfExtentTiles;
	AddBoundary(TEXT("near(1m)/ring0(2m)"), WindowHalf, CenterTileX, CenterTileY, 1,
	            RingStepForIndex(0));
	for (int32 RingIndex = 0; RingIndex + 1 < RingCount; ++RingIndex)
	{
		AddBoundary(TEXT("ring/ring"), RingRadii[RingIndex + 1], CenterTileX, CenterTileY,
		            RingStepForIndex(RingIndex), RingStepForIndex(RingIndex + 1));
	}
	AddBoundary(TEXT("ring/far"), FarHoleTiles, AnchorX, AnchorY, RingStepForIndex(RingCount - 1),
	            FarStepTiles);
	AddBoundary(TEXT("far/horizon"), RangeTiles, AnchorX, AnchorY, FarStepTiles, HorizonStepTiles);

	FString Report;
	int32 Failures = 0;
	for (int32 BoundaryIndex = 0; BoundaryIndex < BoundaryCount; ++BoundaryIndex)
	{
		const FBoundary& Entry = Boundaries[BoundaryIndex];
		const int32 FineSize = 4 * Entry.FineStep;
		FFactoryTerrainMeshData Fine;
		FFactoryTerrainMeshData Coarse;
		// 细块东边界 / 粗块西边界都落在 x = PivotX + Radius。
		const bool bFineOk = BuildTestPatch(Terrain, Entry.PivotX + Entry.Radius - FineSize,
		                                    Entry.PivotY - 32, Entry.FineStep, Fine);
		const bool bCoarseOk = BuildTestPatch(Terrain, Entry.PivotX + Entry.Radius,
		                                      Entry.PivotY - 32, Entry.CoarseStep, Coarse);
		if (!bFineOk || !bCoarseOk)
		{
			Report += FString::Printf(TEXT("%s=SKIP "), Entry.Label);
			++Failures;
			continue;
		}
		const int32 FineSide = 4 * 1 + 1;   // VertsPerSide = Size/Step+1 = 5
		const int32 CoarseSide = 5;
		const int32 Quotient = Entry.CoarseStep / FMath::Max(1, Entry.FineStep);
		float MaxZDifference = 0.0f;
		float MaxChordGap = 0.0f;
		const int32 Rows = 0;
		(void)Rows;
		// 公共点：粗块西边界第 Row 个顶点 ↔ 细块东边界第 Row*Quotient 个顶点。
		for (int32 Row = 0; Row < CoarseSide; ++Row)
		{
			const int32 FineRow = Row * Quotient;
			if (FineRow >= FineSide)
			{
				break;
			}
			const FVector& A = Coarse.Vertices[Row * CoarseSide + 0];
			const FVector& B = Fine.Vertices[FineRow * FineSide + (FineSide - 1)];
			MaxZDifference = FMath::Max(MaxZDifference, FMath::Abs(A.Z - B.Z));
			// 相邻公共点之间的细块中间顶点相对粗块弦线的竖直偏离（裙边要盖住的量）。
			if (Row + 1 < CoarseSide)
			{
				const FVector& C = Coarse.Vertices[(Row + 1) * CoarseSide + 0];
				for (int32 Mid = 1; Mid < Quotient; ++Mid)
				{
					const int32 FineMidRow = FineRow + Mid;
					if (FineMidRow >= FineSide)
					{
						break;
					}
					const FVector& M = Fine.Vertices[FineMidRow * FineSide + (FineSide - 1)];
					const float T = static_cast<float>(Mid) / static_cast<float>(Quotient);
					const float ChordZ = FMath::Lerp(A.Z, C.Z, T);
					MaxChordGap = FMath::Max(MaxChordGap, FMath::Abs(M.Z - ChordZ));
				}
			}
		}
		const float Skirt = SkirtDepthForStep(Entry.CoarseStep);
		const bool bPass = MaxZDifference <= Skirt;
		if (!bPass)
		{
			++Failures;
		}
		Report += FString::Printf(TEXT("%s@%dm step%d->%d max_z=%.1fcm chord=%.1fcm skirt=%.0fcm %s | "),
		                          Entry.Label, Entry.Radius, Entry.FineStep, Entry.CoarseStep,
		                          MaxZDifference, MaxChordGap, Skirt, bPass ? TEXT("OK") : TEXT("FAIL"));
	}
	Report += FString::Printf(TEXT("RESULT=%s"), Failures == 0 ? TEXT("PASS") : TEXT("FAIL"));
	return Report;
}

// ---------------------------------------------------------------------------
// S45：帧时间 / GPU 时间采样（读数口径与 S33 的 world.perf 相同：stat unit 平滑值）
// ---------------------------------------------------------------------------
namespace
{
/**
 * S45：测量/走位前先退出启动画面/暂停菜单（否则世界是 paused 状态，Timer 与 WorldView::Tick
 * 都不推进，测出来的是菜单帧时间）。
 */
void S45EnsurePlaying(UWorld* World)
{
	if (World == nullptr)
	{
		return;
	}
	if (AFactoryPlayerController* PC = Cast<AFactoryPlayerController>(World->GetFirstPlayerController()))
	{
		PC->CloseMenu();
		PC->SyncInputMode();
	}
}

struct FTerrainPerfState
{
	TArray<float> FramesMs;
	float Elapsed = 0.0f;
	float Warmup = 1.0f;
	float Measure = 3.0f;
	bool bAutoQuit = false;
	bool bLogged = false;
};

void HandleTerrainPerf(const TArray<FString>& Args, UWorld* World)
{
	if (World == nullptr)
	{
		return;
	}
	S45EnsurePlaying(World);
	// stat unit 的数值只有在该 stat 打开时才更新（S33 的 world.perf 同样打开它）。
	if (GEngine != nullptr)
	{
		GEngine->Exec(World, TEXT("stat unit"));
	}
	TSharedRef<FTerrainPerfState> State = MakeShared<FTerrainPerfState>();
	State->Warmup = Args.Num() > 0 ? FMath::Max(0.0f, FCString::Atof(*Args[0])) : 1.0f;
	State->Measure = Args.Num() > 1 ? FMath::Max(0.5f, FCString::Atof(*Args[1])) : 3.0f;
	State->bAutoQuit = Args.Num() > 2 ? FCString::Atoi(*Args[2]) != 0 : false;
	TWeakObjectPtr<UWorld> WeakWorld(World);

	FTSTicker::GetCoreTicker().AddTicker(
	    FTickerDelegate::CreateLambda(
	        [State, WeakWorld](float DeltaSeconds) -> bool
	        {
		        State->Elapsed += DeltaSeconds;
		        if (State->Elapsed < State->Warmup)
		        {
			        return true;
		        }
		        State->FramesMs.Add(DeltaSeconds * 1000.0f);
		        if (State->Elapsed < State->Warmup + State->Measure)
		        {
			        return true;
		        }
		        if (State->bLogged)
		        {
			        return false;
		        }
		        State->bLogged = true;

		        TArray<float> Sorted = State->FramesMs;
		        Sorted.Sort();
		        const int32 Count = Sorted.Num();
		        auto Percentile = [&Sorted, Count](float P) -> float
		        {
			        if (Count <= 0)
			        {
				        return 0.0f;
			        }
			        const int32 Index = FMath::Clamp(FMath::FloorToInt(P * static_cast<float>(Count - 1)),
			                                         0, Count - 1);
			        return Sorted[Index];
		        };
		        float Sum = 0.0f;
		        int32 Over16 = 0;
		        int32 Over33 = 0;
		        for (const float Value : Sorted)
		        {
			        Sum += Value;
			        Over16 += Value > 16.67f ? 1 : 0;
			        Over33 += Value > 33.33f ? 1 : 0;
		        }
		        const float Average = Count > 0 ? Sum / static_cast<float>(Count) : 0.0f;

		        float StatFrameMs = 0.0f;
		        float StatGameMs = 0.0f;
		        float StatDrawMs = 0.0f;
		        float StatRhiMs = 0.0f;
		        float StatGpuMs = 0.0f;
		        int32 ViewportWidth = 0;
		        int32 ViewportHeight = 0;
		        if (UWorld* OwnerWorld = WeakWorld.Get())
		        {
			        if (UGameViewportClient* ViewportClient = OwnerWorld->GetGameViewport())
			        {
				        if (ViewportClient->Viewport != nullptr)
				        {
					        const FIntPoint Size = ViewportClient->Viewport->GetSizeXY();
					        ViewportWidth = Size.X;
					        ViewportHeight = Size.Y;
				        }
				        if (const FStatUnitData* StatUnit = ViewportClient->GetStatUnitData())
				        {
					        StatFrameMs = StatUnit->FrameTime;
					        StatGameMs = StatUnit->GameThreadTime;
					        StatDrawMs = StatUnit->RenderThreadTime;
					        StatRhiMs = StatUnit->RHITTime;
					        StatGpuMs = StatUnit->GPUFrameTime[0];
				        }
			        }
		        }
		        UE_LOG(LogFactoryTerrainMesh, Display,
		               TEXT("[S45][PERF] viewport=%dx%d frames=%d fps=%.2f avg=%.2f p50=%.2f p95=%.2f "
		                    "max=%.2f over16=%d over33=%d | statunit frame=%.2f game=%.2f draw=%.2f "
		                    "rhi=%.2f gpu=%.2f"),
		               ViewportWidth, ViewportHeight, Count, Average > 0.0f ? 1000.0f / Average : 0.0f,
		               Average, Percentile(0.5f), Percentile(0.95f), Count > 0 ? Sorted.Last() : 0.0f,
		               Over16, Over33, StatFrameMs, StatGameMs, StatDrawMs, StatRhiMs, StatGpuMs);
		        if (UWorld* OwnerWorld = WeakWorld.Get())
		        {
			        for (TActorIterator<AFactoryWorldView> It(OwnerWorld); It; ++It)
			        {
				        It->LogTerrainStats();
				        break;
			        }
		        }
		        if (State->bAutoQuit)
		        {
			        GLog->Flush();
			        FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.terrain.perf"));
		        }
		        return false;
	        }),
	    0.0f);
}

// ---------------------------------------------------------------------------
// S45：距离截图（1/10/100 km）——把玩家瞬移到目标地块上方、立即重建地形（含 LOD 场）、
// 延时截 1920×1080 PNG，再可选自动退出。参数与 world.s24shot 对齐，便于同机位 A/B。
// ---------------------------------------------------------------------------
void HandleTerrainLodShot(const TArray<FString>& Args, UWorld* World)
{
	if (World == nullptr || Args.Num() < 3)
	{
		UE_LOG(LogFactoryTerrainMesh, Warning,
		       TEXT("[S45] world.terrain.lodshot <tileX> <tileY> <Name> [DeltaZ=40] [Pitch=-12] "
		            "[Yaw=35] [Delay=10] [AutoQuit=1] [TilesPerSide=320]"));
		return;
	}
	AFactoryWorldView* View = nullptr;
	for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
	{
		View = *It;
		break;
	}
	USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
	if (View == nullptr || Sim == nullptr || !Sim->IsRuntimeReady())
	{
		// ExecCmds 可能早于 GameMode 初始化：0.5 s 后重试（同 world.s24shot）。
		static int32 RetryCount = 0;
		if (RetryCount < 20)
		{
			++RetryCount;
			const TArray<FString> RetryArgs = Args;
			FTimerHandle RetryTimer;
			World->GetTimerManager().SetTimer(
			    RetryTimer,
			    FTimerDelegate::CreateLambda([RetryArgs, World]() { HandleTerrainLodShot(RetryArgs, World); }),
			    0.5f, false);
			return;
		}
		UE_LOG(LogFactoryTerrainMesh, Warning, TEXT("[S45] world.terrain.lodshot: not ready"));
		return;
	}

	const int32 TileX = FCString::Atoi(*Args[0]);
	const int32 TileY = FCString::Atoi(*Args[1]);
	const FString Name = Args[2];
	const float DeltaZ = Args.Num() > 3 ? FCString::Atof(*Args[3]) : 40.0f;
	const float Pitch = Args.Num() > 4 ? FCString::Atof(*Args[4]) : -12.0f;
	const float Yaw = Args.Num() > 5 ? FCString::Atof(*Args[5]) : 35.0f;
	const float Delay = Args.Num() > 6 ? FMath::Max(1.0f, FCString::Atof(*Args[6])) : 10.0f;
	const bool bAutoQuit = Args.Num() > 7 ? FCString::Atoi(*Args[7]) != 0 : true;
	const int32 TilesPerSide = Args.Num() > 8 ? FCString::Atoi(*Args[8]) : 320;

	// 截图机位：地面高度 + DeltaZ 米，飞行模式（同 world.s24shot，避免角色掉下去）。
	const float TileSize = 100.0f;
	const int32 GroundHeightCm = Sim->GetRuntime().GroundHeightCm(TileX, TileY);
	const FVector CameraLocation(TileX * TileSize + TileSize * 0.5f, TileY * TileSize + TileSize * 0.5f,
	                             static_cast<float>(GroundHeightCm) + DeltaZ * 100.0f);
	const FRotator CameraRotation(Pitch, Yaw, 0.0f);

	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (Pawn != nullptr)
	{
		if (ACharacter* ShotCharacter = Cast<ACharacter>(Pawn))
		{
			if (UCharacterMovementComponent* Movement = ShotCharacter->GetCharacterMovement())
			{
				Movement->StopMovementImmediately();
				Movement->SetMovementMode(MOVE_Flying);
				Movement->GravityScale = 0.0f;
				Movement->Velocity = FVector::ZeroVector;
			}
		}
		Pawn->SetActorLocation(CameraLocation, /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);
		Pawn->SetActorRotation(CameraRotation);
	}
	if (PC != nullptr)
	{
		PC->SetControlRotation(CameraRotation);
	}
	// 启动画面/暂停菜单会把世界暂停（pause menu paused=1），那样 SetTimer 的截图/退出回调
	// 永远不会触发（world.s24shot 也一样先关菜单）。这里走同一条路径。
	if (AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(PC))
	{
		FactoryPC->CloseMenu();
		FactoryPC->SyncInputMode();
	}

	View->TerrainTilesPerSide = FMath::Max(View->TerrainTilesPerSide, TilesPerSide);
	View->SetTerrainCenter(TileX, TileY);
	View->LogTerrainStats();
	for (TActorIterator<AFactorySceneLighting> It(World); It; ++It)
	{
		It->SetupScene(CameraLocation, 4000.0f);
		It->RefreshReflectionCaptures(/*bFastRender=*/true);
		break;
	}

	const FString Directory =
	    FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S45"));
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, Name + TEXT(".png"));
	UE_LOG(LogFactoryTerrainMesh, Display,
	       TEXT("[S45] world.terrain.lodshot: name=%s tile=(%d,%d) ground=%.1fm cam=(%.0f,%.0f,%.0f) "
	            "pitch=%.1f yaw=%.1f delay=%.1f path=%s"),
	       *Name, TileX, TileY, static_cast<float>(GroundHeightCm) / 100.0f, CameraLocation.X,
	       CameraLocation.Y, CameraLocation.Z, Pitch, Yaw, Delay, *Path);

	FTimerHandle ShotTimer;
	World->GetTimerManager().SetTimer(
	    ShotTimer,
	    FTimerDelegate::CreateLambda(
	        [Path]()
	        {
		        FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/false,
		                                              /*bAddFilenameSuffix=*/false);
		        UE_LOG(LogFactoryTerrainMesh, Display, TEXT("[S45] screenshot requested %s"), *Path);
	        }),
	    Delay, false);
	if (bAutoQuit)
	{
		FTimerHandle QuitTimer;
		World->GetTimerManager().SetTimer(
		    QuitTimer,
		    FTimerDelegate::CreateLambda(
		        []()
		        {
			        UE_LOG(LogFactoryTerrainMesh, Display, TEXT("[S45] lodshot auto quit"));
			        GLog->Flush();
			        FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.terrain.lodshot"));
		        }),
		    Delay + 3.0f, false);
	}
}
} // namespace

namespace
{
/**
 * world.terrain.walk <TileX> <TileY> [Count] [IntervalSeconds]
 *
 * 把玩家按地块逐步（默认每次 +64 m = 一个区块）挪过去，**不** 调用 SetTerrainCenter：
 * 走的是正常游玩路径（WorldView::Tick 发现跨区块 → UpdateTerrainStreaming(false) → Pump
 * 按 2.5 ms/帧摊开）。配合 world.terrain.perf 可测「跨区块流送不卡顿」的帧时间峰值。
 */
void HandleTerrainWalk(const TArray<FString>& Args, UWorld* World)
{
	if (World == nullptr || Args.Num() < 2)
	{
		UE_LOG(LogFactoryTerrainMesh, Warning,
		       TEXT("[S45] world.terrain.walk <TileX> <TileY> [HeightAboveGroundCm=400] [DelaySeconds=0]"));
		return;
	}
	const int32 TileX = FCString::Atoi(*Args[0]);
	const int32 TileY = FCString::Atoi(*Args[1]);
	const float Height = Args.Num() > 2 ? FCString::Atof(*Args[2]) : 400.0f;
	const float Delay = Args.Num() > 3 ? FMath::Max(0.0f, FCString::Atof(*Args[3])) : 0.0f;
	TWeakObjectPtr<UWorld> WeakWorld(World);
	auto DoWalk = [WeakWorld, TileX, TileY, Height]()
	{
		UWorld* OwnerWorld = WeakWorld.Get();
		if (OwnerWorld == nullptr)
		{
			return;
		}
		APlayerController* PC = OwnerWorld->GetFirstPlayerController();
		APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
		USimSubsystem* Sim = OwnerWorld->GetSubsystem<USimSubsystem>();
		if (Pawn == nullptr || Sim == nullptr || !Sim->IsRuntimeReady())
		{
			UE_LOG(LogFactoryTerrainMesh, Warning, TEXT("[S45] world.terrain.walk: no pawn/sim"));
			return;
		}
		S45EnsurePlaying(OwnerWorld);
		if (ACharacter* WalkCharacter = Cast<ACharacter>(Pawn))
		{
			if (UCharacterMovementComponent* Movement = WalkCharacter->GetCharacterMovement())
			{
				Movement->SetMovementMode(MOVE_Flying);
				Movement->GravityScale = 0.0f;
				Movement->Velocity = FVector::ZeroVector;
			}
		}
		const float Ground = static_cast<float>(Sim->GetRuntime().GroundHeightCm(TileX, TileY));
		Pawn->SetActorLocation(FVector(TileX * 100.0f + 50.0f, TileY * 100.0f + 50.0f, Ground + Height),
		                       /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);
		UE_LOG(LogFactoryTerrainMesh, Display,
		       TEXT("[S45] world.terrain.walk: pawn -> tile=(%d,%d) (normal streaming path; "
		            "WorldView::Tick moves the window + pumps at <=2.5 ms/frame)"),
		       TileX, TileY);
	};
	if (Delay <= 0.0f)
	{
		DoWalk();
		return;
	}
	// 延迟走位用 core ticker（世界暂停时也计时），方便「先让游戏真正开局，再测跨区块流送」。
	TSharedRef<float> Elapsed = MakeShared<float>(0.0f);
	FTSTicker::GetCoreTicker().AddTicker(
	    FTickerDelegate::CreateLambda(
	        [Elapsed, Delay, DoWalk](float DeltaSeconds) -> bool
	        {
		        *Elapsed += DeltaSeconds;
		        if (*Elapsed < Delay)
		        {
			        return true;
		        }
		        UE_LOG(LogFactoryTerrainMesh, Display, TEXT("[S45] world.terrain.walk: delayed %.2fs walk"),
		               Delay);
		        DoWalk();
		        return false;
	        }),
	    0.0f);
	UE_LOG(LogFactoryTerrainMesh, Display, TEXT("[S45] world.terrain.walk scheduled in %.1fs"), Delay);
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GTerrainWalkCommand(
    TEXT("world.terrain.walk"),
    TEXT("S45: move the pawn tile-by-tile through the normal streaming path (for Pump frame-time "
         "evidence). Usage: world.terrain.walk <TileX> <TileY> [Count=8] [IntervalSeconds=1.0]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleTerrainWalk));

static FAutoConsoleCommandWithWorldAndArgs GTerrainPerfCommand(
    TEXT("world.terrain.perf"),
    TEXT("S45: sample frame times + stat unit GPU ms. Usage: world.terrain.perf [WarmupSec=1] "
         "[MeasureSec=3] [AutoQuit=0]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleTerrainPerf));

static FAutoConsoleCommandWithWorldAndArgs GTerrainLodShotCommand(
    TEXT("world.terrain.lodshot"),
    TEXT("S45: teleport + terrain rebuild + 1920x1080 PNG (distance evidence). Usage: "
         "world.terrain.lodshot <tileX> <tileY> <Name> [DeltaZ=40] [Pitch=-12] [Yaw=35] [Delay=10] "
         "[AutoQuit=1] [TilesPerSide=320]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleTerrainLodShot));
namespace
{
/** S45：一次碰撞探针（近景碰撞状态 + selfcheck 同款射线 + 3×3 区块中心射线）。 */
void S45LogCollisionProbe(UWorld* World, const TCHAR* Tag)
{
	AFactoryWorldView* View = nullptr;
	for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
	{
		View = *It;
		break;
	}
	USimSubsystem* Sim = World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
	APlayerController* PC = World != nullptr ? World->GetFirstPlayerController() : nullptr;
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (View == nullptr || Sim == nullptr || Pawn == nullptr || !Sim->IsRuntimeReady())
	{
		UE_LOG(LogFactoryTerrainMesh, Warning, TEXT("[S45][COLL] %s: world view/sim/pawn not ready"), Tag);
		return;
	}
	UFactoryTerrainMeshComponent* Near = View->GetTerrainMeshComponent();
	UE_LOG(LogFactoryTerrainMesh, Display, TEXT("[S45][COLL] %s near: %s"), Tag,
	       Near != nullptr ? *Near->DescribeCollision() : TEXT("no near component"));

	const FVector Location = Pawn->GetActorLocation();
	const int32 TileX = FMath::FloorToInt(Location.X / 100.0f);
	const int32 TileY = FMath::FloorToInt(Location.Y / 100.0f);
	float FeetZ = Location.Z;
	if (const ACharacter* Character = Cast<ACharacter>(Pawn))
	{
		const UCapsuleComponent* Capsule = Character->GetCapsuleComponent();
		FeetZ -= Capsule != nullptr ? Capsule->GetScaledCapsuleHalfHeight() : 96.0f;
	}

	// 1) world.selfcheck 第 7 项同款射线
	{
		FCollisionQueryParams Params(SCENE_QUERY_STAT(S45CollisionProbe), false, Pawn);
		const FVector Start = Location + FVector(0.0f, 0.0f, 100.0f);
		FHitResult Hit;
		const bool bHit = World->LineTraceSingleByChannel(Hit, Start, Start - FVector(0.0f, 0.0f, 3000.0f),
		                                                 ECC_Visibility, Params);
		UE_LOG(LogFactoryTerrainMesh, Display,
		       TEXT("[S45][COLL] %s pawn tile=(%d,%d) feet=%.1f selfcheckRay hit=%d hitZ=%.1f "
		            "feet-hit=%.1f actor=%s"),
		       Tag, TileX, TileY, FeetZ, bHit ? 1 : 0, bHit ? Hit.ImpactPoint.Z : 0.0f,
		       bHit ? FeetZ - Hit.ImpactPoint.Z : -99999.0f,
		       bHit && Hit.GetActor() != nullptr ? *Hit.GetActor()->GetName() : TEXT("none"));
	}

	// 2) 玩家所在区块 3×3 的区块中心射线
	const World::WorldGen::ChunkCoord PlayerChunk = World::WorldGen::WorldTileToChunk(TileX, TileY);
	int32 Hits = 0;
	for (int32 OffsetY = -1; OffsetY <= 1; ++OffsetY)
	{
		for (int32 OffsetX = -1; OffsetX <= 1; ++OffsetX)
		{
			const int32 ChunkX = PlayerChunk.X + OffsetX;
			const int32 ChunkY = PlayerChunk.Y + OffsetY;
			const int32 CenterTileX = ChunkX * World::WorldGen::ChunkSizeTiles +
			                          World::WorldGen::ChunkSizeTiles / 2;
			const int32 CenterTileY = ChunkY * World::WorldGen::ChunkSizeTiles +
			                          World::WorldGen::ChunkSizeTiles / 2;
			const float Ground =
			    static_cast<float>(Sim->GetRuntime().GroundHeightCm(CenterTileX, CenterTileY));
			FCollisionQueryParams Params(SCENE_QUERY_STAT(S45ChunkProbe), false, Pawn);
			const FVector Start(CenterTileX * 100.0f + 50.0f, CenterTileY * 100.0f + 50.0f,
			                    Ground + 500.0f);
			FHitResult Hit;
			const bool bHit = World->LineTraceSingleByChannel(
			    Hit, Start, Start - FVector(0.0f, 0.0f, 1500.0f), ECC_Visibility, Params);
			Hits += bHit ? 1 : 0;
			UE_LOG(LogFactoryTerrainMesh, Display,
			       TEXT("[S45][COLL] %s chunk=(%d,%d) centerTile=(%d,%d) simGround=%.1f hit=%d "
			            "hitZ=%.1f simGround-hit=%.1f"),
			       Tag, ChunkX, ChunkY, CenterTileX, CenterTileY, Ground, bHit ? 1 : 0,
			       bHit ? Hit.ImpactPoint.Z : 0.0f, bHit ? Ground - Hit.ImpactPoint.Z : -99999.0f);
		}
	}
	UE_LOG(LogFactoryTerrainMesh, Display, TEXT("[S45][COLL] %s 3x3 = %d/9 chunk centers have a "
	                                            "collision surface"),
	       Tag, Hits);
}

/** world.terrain.collisiontest [DelaySeconds=0] [AutoQuit=0] */
void HandleTerrainCollisionTest(const TArray<FString>& Args, UWorld* World)
{
	if (World == nullptr)
	{
		return;
	}
	const float Delay = Args.Num() > 0 ? FMath::Max(0.0f, FCString::Atof(*Args[0])) : 0.0f;
	const bool bAutoQuit = Args.Num() > 1 ? FCString::Atoi(*Args[1]) != 0 : false;
	S45EnsurePlaying(World);
	TWeakObjectPtr<UWorld> WeakWorld(World);
	auto ProbeAndMaybeQuit = [WeakWorld, bAutoQuit]()
	{
		UWorld* OwnerWorld = WeakWorld.Get();
		if (OwnerWorld == nullptr)
		{
			return;
		}
		S45LogCollisionProbe(OwnerWorld, TEXT("probe"));
		if (bAutoQuit)
		{
			GLog->Flush();
			FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.terrain.collisiontest"));
		}
	};
	if (Delay <= 0.0f)
	{
		ProbeAndMaybeQuit();
		return;
	}
	TSharedRef<float> Elapsed = MakeShared<float>(0.0f);
	FTSTicker::GetCoreTicker().AddTicker(
	    FTickerDelegate::CreateLambda(
	        [Elapsed, Delay, ProbeAndMaybeQuit](float DeltaSeconds) -> bool
	        {
		        *Elapsed += DeltaSeconds;
		        if (*Elapsed < Delay)
		        {
			        return true;
		        }
		        ProbeAndMaybeQuit();
		        return false;
	        }),
	    0.0f);
	UE_LOG(LogFactoryTerrainMesh, Display, TEXT("[S45][COLL] collisiontest scheduled in %.1fs"), Delay);
}

struct FWalkMeasureState
{
	float Timer = 0.0f;
	int32 Step = 0;
	/** 第一次 tick 只把玩家重新放到起点（此时地形窗口已跟到起点），不计数。 */
	bool bWarmedUp = false;
	float MaxAbsError = 0.0f;
	int32 Hits = 0;
	int32 Misses = 0;
	int32 MinCollisionChunks = 999;
	int32 MaxCollisionChunks = 0;
	int32 StartTileX = 0;
	int32 StartTileY = 0;
	int32 StepMeters = 10;
	int32 Steps = 20;
	bool bAutoQuit = true;
};

/**
 * 把玩家放到 (TileX, TileY)：先向**碰撞面**打一条射线，脚底落在命中面 +3 cm（贴着地形，落地后
 * feet-hit ≈ 0）；如果该处还没有碰撞（流送未到），退回「sim 高度 +30 cm」并靠重力落地。
 */
void S45PlaceWalker(UWorld* World, int32 TileX, int32 TileY)
{
	APlayerController* PC = World != nullptr ? World->GetFirstPlayerController() : nullptr;
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	USimSubsystem* Sim = World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
	if (Pawn == nullptr || Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}
	const float SimGround = static_cast<float>(Sim->GetRuntime().GroundHeightCm(TileX, TileY));
	float Ground = SimGround + 30.0f;
	{
		FCollisionQueryParams Params(SCENE_QUERY_STAT(S45PlaceWalker), false, Pawn);
		const FVector Start(TileX * 100.0f + 50.0f, TileY * 100.0f + 50.0f, SimGround + 3000.0f);
		FHitResult Hit;
		if (World->LineTraceSingleByChannel(Hit, Start, Start - FVector(0.0f, 0.0f, 6000.0f),
		                                    ECC_Visibility, Params))
		{
			Ground = Hit.ImpactPoint.Z + 3.0f;
		}
	}
	if (ACharacter* WalkCharacter = Cast<ACharacter>(Pawn))
	{
		if (UCharacterMovementComponent* Movement = WalkCharacter->GetCharacterMovement())
		{
			Movement->SetMovementMode(MOVE_Walking);
			Movement->GravityScale = 1.0f;
			Movement->Velocity = FVector::ZeroVector;
		}
	}
	const float HalfHeight = [&Pawn]()
	{
		if (const ACharacter* Character = Cast<ACharacter>(Pawn))
		{
			if (const UCapsuleComponent* Capsule = Character->GetCapsuleComponent())
			{
				return Capsule->GetScaledCapsuleHalfHeight();
			}
		}
		return 96.0f;
	}();
	Pawn->SetActorLocation(
	    FVector(TileX * 100.0f + 50.0f, TileY * 100.0f + 50.0f, Ground + HalfHeight),
	    /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);
}

/**
 * world.terrain.walkmeasure <StartTileX> <StartTileY> [StepMeters=10] [Steps=20] [AutoQuit=1]
 *
 * 出生点 / +1 km / +10 km 各走 200 m：每 0.35 s 一步（+X 方向），落地后测
 * feetZ（胶囊底）- hitZ（ECC_Visibility 向下射线命中地形碰撞面）与该帧 collisionChunks。
 */
void HandleTerrainWalkMeasure(const TArray<FString>& Args, UWorld* World)
{
	if (World == nullptr || Args.Num() < 2)
	{
		UE_LOG(LogFactoryTerrainMesh, Warning,
		       TEXT("[S45][WALK] world.terrain.walkmeasure <StartTileX> <StartTileY> "
		            "[StepMeters=10] [Steps=20] [AutoQuit=1]"));
		return;
	}
	S45EnsurePlaying(World);
	TSharedRef<FWalkMeasureState> State = MakeShared<FWalkMeasureState>();
	State->StartTileX = FCString::Atoi(*Args[0]);
	State->StartTileY = FCString::Atoi(*Args[1]);
	State->StepMeters = Args.Num() > 2 ? FMath::Max(1, FCString::Atoi(*Args[2])) : 10;
	State->Steps = Args.Num() > 3 ? FMath::Max(1, FCString::Atoi(*Args[3])) : 20;
	State->bAutoQuit = Args.Num() > 4 ? FCString::Atoi(*Args[4]) != 0 : true;
	S45PlaceWalker(World, State->StartTileX, State->StartTileY);
	UE_LOG(LogFactoryTerrainMesh, Display,
	       TEXT("[S45][WALK] begin startTile=(%d,%d) stepMeters=%d steps=%d total=%dm (walking mode)"),
	       State->StartTileX, State->StartTileY, State->StepMeters, State->Steps,
	       State->Steps * State->StepMeters);

	TWeakObjectPtr<UWorld> WeakWorld(World);
	constexpr float StepInterval = 0.6f;
	FTSTicker::GetCoreTicker().AddTicker(
	    FTickerDelegate::CreateLambda(
	        [WeakWorld, State](float DeltaSeconds) -> bool
	        {
		        UWorld* OwnerWorld = WeakWorld.Get();
		        if (OwnerWorld == nullptr)
		        {
			        return false;
		        }
		        State->Timer += DeltaSeconds;
		        if (State->Timer < StepInterval)
		        {
			        return true;
		        }
		        State->Timer -= StepInterval;
		        if (!State->bWarmedUp)
		        {
			        // 起点预热：等第一帧流送把窗口带到起点后再放一次，保证第 1 步就是「贴地」测量。
			        State->bWarmedUp = true;
			        S45PlaceWalker(OwnerWorld, State->StartTileX, State->StartTileY);
			        return true;
		        }

		        APawn* Pawn = OwnerWorld->GetFirstPlayerController() != nullptr
		                          ? OwnerWorld->GetFirstPlayerController()->GetPawn()
		                          : nullptr;
		        USimSubsystem* Sim = OwnerWorld->GetSubsystem<USimSubsystem>();
		        AFactoryWorldView* View = nullptr;
		        for (TActorIterator<AFactoryWorldView> It(OwnerWorld); It; ++It)
		        {
			        View = *It;
			        break;
		        }
		        if (Pawn == nullptr || Sim == nullptr || View == nullptr || !Sim->IsRuntimeReady())
		        {
			        return false;
		        }
		        const int32 TileX = State->StartTileX + State->Step * State->StepMeters;
		        const int32 TileY = State->StartTileY;
		        const FVector Location = Pawn->GetActorLocation();
		        float FeetZ = Location.Z;
		        if (const ACharacter* Character = Cast<ACharacter>(Pawn))
		        {
			        const UCapsuleComponent* Capsule = Character->GetCapsuleComponent();
			        FeetZ -= Capsule != nullptr ? Capsule->GetScaledCapsuleHalfHeight() : 96.0f;
		        }
		        FCollisionQueryParams Params(SCENE_QUERY_STAT(S45WalkMeasure), false, Pawn);
		        const FVector Start(Location.X, Location.Y, FeetZ + 200.0f);
		        FHitResult Hit;
		        const bool bHit = OwnerWorld->LineTraceSingleByChannel(
		            Hit, Start, Start - FVector(0.0f, 0.0f, 600.0f), ECC_Visibility, Params);
		        UFactoryTerrainMeshComponent* Near = View->GetTerrainMeshComponent();
		        const int32 CollisionChunks = Near != nullptr ? Near->GetCollisionChunkCount() : 0;
		        const bool bOnTile = FMath::Abs(Location.X - (TileX * 100.0f + 50.0f)) < 150.0f;
		        const float Error = bHit ? FeetZ - Hit.ImpactPoint.Z : -99999.0f;
		        State->Hits += bHit ? 1 : 0;
		        State->Misses += bHit ? 0 : 1;
		        State->MinCollisionChunks = FMath::Min(State->MinCollisionChunks, CollisionChunks);
		        State->MaxCollisionChunks = FMath::Max(State->MaxCollisionChunks, CollisionChunks);
		        State->MaxAbsError =
		            bHit ? FMath::Max(State->MaxAbsError, FMath::Abs(Error)) : 99999.0f;
		        UE_LOG(LogFactoryTerrainMesh, Display,
		               TEXT("[S45][WALK] step=%d/%d tile=(%d,%d) pos=(%.0f,%.0f) feet=%.1f hit=%d "
		                    "hitZ=%.1f feet-hit=%.1f cm collisionChunks=%d chunks=%d simGround=%.1f "
		                    "onTile=%d"),
		               State->Step + 1, State->Steps, TileX, TileY, Location.X, Location.Y, FeetZ,
		               bHit ? 1 : 0, bHit ? Hit.ImpactPoint.Z : 0.0f, Error, CollisionChunks,
		               Near != nullptr ? Near->GetChunkCount() : 0,
		               static_cast<float>(Sim->GetRuntime().GroundHeightCm(TileX, TileY)),
		               bOnTile ? 1 : 0);
		        ++State->Step;
		        if (State->Step >= State->Steps)
		        {
			        UE_LOG(LogFactoryTerrainMesh, Display,
			               TEXT("[S45][WALK] SUMMARY startTile=(%d,%d) steps=%d stepMeters=%d total=%dm "
			                    "hits=%d misses=%d max|feet-hit|=%.1f cm collisionChunks=min%d/max%d"),
			               State->StartTileX, State->StartTileY, State->Steps, State->StepMeters,
			               State->Steps * State->StepMeters, State->Hits, State->Misses,
			               State->MaxAbsError, State->MinCollisionChunks, State->MaxCollisionChunks);
			        if (State->bAutoQuit)
			        {
				        GLog->Flush();
				        FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.terrain.walkmeasure"));
			        }
			        return false;
		        }
		        S45PlaceWalker(OwnerWorld, State->StartTileX + State->Step * State->StepMeters,
		                       State->StartTileY);
		        return true;
	        }),
	    0.0f);
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GTerrainCollisionTestCommand(
    TEXT("world.terrain.collisiontest"),
    TEXT("S45: collision probe (near chunk collision state + selfcheck ray + 3x3 chunk ray). "
         "Usage: world.terrain.collisiontest [DelaySeconds=0] [AutoQuit=0]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleTerrainCollisionTest));

static FAutoConsoleCommandWithWorldAndArgs GTerrainWalkMeasureCommand(
    TEXT("world.terrain.walkmeasure"),
    TEXT("S45: walk 200 m in steps and log feet-hit error + collision chunk count. Usage: "
         "world.terrain.walkmeasure <StartTileX> <StartTileY> [StepMeters=10] [Steps=20] "
         "[AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleTerrainWalkMeasure));
namespace
{
struct FRebaseTestState
{
	float Elapsed = 0.0f;
	float DistanceCm = 0.0f;
	float SpeedCmPerSec = 2000.0f;
	float TargetDistanceCm = 5000.0f;
	TArray<float> FramesMs;
	int32 Over16 = 0;
	int32 Over33 = 0;
	int32 MaxFrameIndex = -1;
	float MaxFrameMs = 0.0f;
	int32 RebaseWindows = 0;
	int32 LastFarGeneration = -1;
	float WindowMaxMs = 0.0f;
	int32 WindowOver16 = 0;
	int32 WindowFrames = 0;
	float WindowStartDistance = 0.0f;
	float OverallStartSeconds = 0.0f;
	float LastProgressLog = 0.0f;
	bool bAutoQuit = true;
	bool bDone = false;
	/** 前 N 秒是冷启动（首帧建场/PSO），不计入接受统计；期间玩家原地不动。 */
	float WarmupSeconds = 8.0f;
	bool bWarmupDone = false;
	/** 最差 6 帧（帧时间 ms + 当时已走距离 m），报告用。 */
	TArray<TPair<float, float>> WorstFrames;
};

/**
 * world.terrain.rebasetest <SpeedCmPerSec=2000> <DistanceMeters=5000> [AutoQuit=1]
 *
 * 让玩家以恒定速度沿 +X **连续行走**（每帧 SetActorLocation，不是瞬移：走的是正常跨区块流送
 * 路径），持续采样帧时间；每发生一次远场重锚（ActiveFarGeneration 变化）输出一个窗口的
 * 最大帧 / >16.7ms 帧数。结束输出全局 max / p95 / >16.7 / >33。
 * 用 `world.terrain.lod.rebase <m>` 可以把重锚间隔调小，在短时间内覆盖 10 次重锚的帧时间。
 */
void HandleTerrainRebaseTest(const TArray<FString>& Args, UWorld* World)
{
	if (World == nullptr)
	{
		return;
	}
	S45EnsurePlaying(World);
	TSharedRef<FRebaseTestState> State = MakeShared<FRebaseTestState>();
	State->SpeedCmPerSec = Args.Num() > 0 ? FMath::Max(200.0f, FCString::Atof(*Args[0])) : 2000.0f;
	State->TargetDistanceCm =
	    (Args.Num() > 1 ? FMath::Max(100.0f, FCString::Atof(*Args[1])) : 5000.0f) * 100.0f;
	State->bAutoQuit = Args.Num() > 2 ? FCString::Atoi(*Args[2]) != 0 : true;
	State->OverallStartSeconds = FPlatformTime::Seconds();

	// 起跑：把玩家放到当前所在地块的 sim 高度上方 2 m，切飞行/无重力，之后每帧平移。
	{
		APlayerController* PC = World->GetFirstPlayerController();
		APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
		USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
		if (Pawn == nullptr || Sim == nullptr || !Sim->IsRuntimeReady())
		{
			UE_LOG(LogFactoryTerrainMesh, Warning, TEXT("[S45][REBASE] not ready"));
			return;
		}
		if (ACharacter* Character = Cast<ACharacter>(Pawn))
		{
			if (UCharacterMovementComponent* Movement = Character->GetCharacterMovement())
			{
				Movement->SetMovementMode(MOVE_Flying);
				Movement->GravityScale = 0.0f;
				Movement->Velocity = FVector::ZeroVector;
			}
		}
		const FVector StartLocation = Pawn->GetActorLocation();
		const int32 TileX = FMath::FloorToInt(StartLocation.X / 100.0f);
		const int32 TileY = FMath::FloorToInt(StartLocation.Y / 100.0f);
		const float Ground = static_cast<float>(Sim->GetRuntime().GroundHeightCm(TileX, TileY));
		Pawn->SetActorLocation(FVector(StartLocation.X, StartLocation.Y, Ground + 200.0f),
		                       /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);
	}
	UE_LOG(LogFactoryTerrainMesh, Display,
	       TEXT("[S45][REBASE] begin speed=%.0fcm/s distance=%.0fm autoQuit=%d"),
	       State->SpeedCmPerSec, State->TargetDistanceCm / 100.0f, State->bAutoQuit ? 1 : 0);

	TWeakObjectPtr<UWorld> WeakWorld(World);
	FTSTicker::GetCoreTicker().AddTicker(
	    FTickerDelegate::CreateLambda(
	        [WeakWorld, State](float DeltaSeconds) -> bool
	        {
		        UWorld* OwnerWorld = WeakWorld.Get();
		        if (OwnerWorld == nullptr || State->bDone)
		        {
			        return false;
		        }
		        State->Elapsed += DeltaSeconds;
		        const float FrameMs = DeltaSeconds * 1000.0f;
		        if (!State->bWarmupDone)
		        {
			        if (State->Elapsed < State->WarmupSeconds)
			        {
				        return true; // 冷启动：不计帧、不移动（避免首帧建场污染统计）
			        }
			        State->bWarmupDone = true;
			        State->Elapsed = 0.0f;
			        UE_LOG(LogFactoryTerrainMesh, Display,
			               TEXT("[S45][REBASE] warmup %.1fs done, start walking"), State->WarmupSeconds);
			        return true;
		        }
		        // 帧时间采样。
		        State->FramesMs.Add(FrameMs);
		        if (FrameMs > 16.67f)
		        {
			        ++State->Over16;
		        }
		        if (FrameMs > 33.33f)
		        {
			        ++State->Over33;
		        }
		        if (FrameMs > State->MaxFrameMs)
		        {
			        State->MaxFrameMs = FrameMs;
			        State->MaxFrameIndex = State->FramesMs.Num() - 1;
		        }
		        if (FrameMs > 16.67f)
		        {
			        State->WorstFrames.Emplace(FrameMs, State->DistanceCm / 100.0f);
			        State->WorstFrames.Sort([](const TPair<float, float>& A, const TPair<float, float>& B)
			                                { return A.Key > B.Key; });
			        if (State->WorstFrames.Num() > 6)
			        {
				        State->WorstFrames.SetNum(6);
			        }
		        }
		        State->WindowMaxMs = FMath::Max(State->WindowMaxMs, FrameMs);
		        State->WindowOver16 += FrameMs > 16.67f ? 1 : 0;
		        ++State->WindowFrames;

		        // 推进玩家（连续行走，不是瞬移）。
		        APlayerController* PC = OwnerWorld->GetFirstPlayerController();
		        APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
		        USimSubsystem* Sim = OwnerWorld->GetSubsystem<USimSubsystem>();
		        AFactoryWorldView* View = nullptr;
		        for (TActorIterator<AFactoryWorldView> It(OwnerWorld); It; ++It)
		        {
			        View = *It;
			        break;
		        }
		        if (Pawn == nullptr || Sim == nullptr || View == nullptr || !Sim->IsRuntimeReady())
		        {
			        return false;
		        }
		        const float StepCm = State->SpeedCmPerSec * FMath::Min(DeltaSeconds, 0.1f);
		        const FVector Location = Pawn->GetActorLocation();
		        const int32 TileX = FMath::FloorToInt((Location.X + StepCm) / 100.0f);
		        const int32 TileY = FMath::FloorToInt(Location.Y / 100.0f);
		        const float Ground = static_cast<float>(Sim->GetRuntime().GroundHeightCm(TileX, TileY));
		        Pawn->SetActorLocation(FVector(Location.X + StepCm, Location.Y, Ground + 200.0f),
		                               /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);
		        State->DistanceCm += StepCm;

		        // 重锚窗口跟踪（远场代际变化 = 一次重锚完成）。
		        UFactoryTerrainLodComponent* Lod = View->GetTerrainLodComponent();
		        const int32 FarGen = Lod != nullptr ? Lod->GetActiveFarGeneration() : -1;
		        if (State->LastFarGeneration < 0)
		        {
			        State->LastFarGeneration = FarGen;
		        }
		        else if (FarGen != State->LastFarGeneration)
		        {
			        UE_LOG(LogFactoryTerrainMesh, Display,
			               TEXT("[S45][REBASE] window %d: farGen=%d swapAtDistance=%.0fm frames=%d "
			                    "max=%.2fms over16=%d"),
			               State->RebaseWindows + 1, FarGen, State->DistanceCm / 100.0f,
			               State->WindowFrames, State->WindowMaxMs, State->WindowOver16);
			        State->LastFarGeneration = FarGen;
			        ++State->RebaseWindows;
			        State->WindowMaxMs = 0.0f;
			        State->WindowOver16 = 0;
			        State->WindowFrames = 0;
			        State->WindowStartDistance = State->DistanceCm;
		        }
		        if (State->Elapsed - State->LastProgressLog >= 10.0f)
		        {
			        State->LastProgressLog = State->Elapsed;
			        UE_LOG(LogFactoryTerrainMesh, Display,
			               TEXT("[S45][REBASE] progress distance=%.0fm/%.0fm elapsed=%.1fs "
			                    "max=%.2fms rebasePhase=%s farGen=%d"),
			               State->DistanceCm / 100.0f, State->TargetDistanceCm / 100.0f, State->Elapsed,
			               State->MaxFrameMs,
			               Lod != nullptr ? Lod->GetRebasePhaseText() : TEXT("none"), FarGen);
		        }

		        if (State->DistanceCm >= State->TargetDistanceCm)
		        {
			        State->bDone = true;
			        TArray<float> Sorted = State->FramesMs;
			        Sorted.Sort();
			        const int32 Count = Sorted.Num();
			        auto Percentile = [&Sorted, Count](float P) -> float
			        {
				        if (Count <= 0)
				        {
					        return 0.0f;
				        }
				        const int32 Index =
				            FMath::Clamp(FMath::FloorToInt(P * static_cast<float>(Count - 1)), 0, Count - 1);
				        return Sorted[Index];
			        };
			        float Sum = 0.0f;
			        for (const float Value : Sorted)
			        {
				        Sum += Value;
			        }
			        UE_LOG(LogFactoryTerrainMesh, Display,
			               TEXT("[S45][REBASE] SUMMARY speed=%.0fcm/s distance=%.0fm frames=%d fps=%.2f "
			                    "avg=%.2f p95=%.2f max=%.2f over16=%d over33=%d rebases=%d "
			                    "rebasePhase=%s elapsed=%.1fs"),
			               State->SpeedCmPerSec, State->DistanceCm / 100.0f, Count,
			               Sum > 0.0f ? 1000.0f * static_cast<float>(Count) / Sum : 0.0f,
			               Sum / static_cast<float>(FMath::Max(1, Count)), Percentile(0.95f),
			               State->MaxFrameMs, State->Over16, State->Over33, State->RebaseWindows,
			               View->GetTerrainLodComponent() != nullptr
			                   ? View->GetTerrainLodComponent()->GetRebasePhaseText()
			                   : TEXT("none"),
			               State->Elapsed);
			        {
				        FString Worst;
				        for (const TPair<float, float>& Entry : State->WorstFrames)
				        {
					        Worst += FString::Printf(TEXT("%.1fms@%.0fm "), Entry.Key, Entry.Value);
				        }
				        UE_LOG(LogFactoryTerrainMesh, Display, TEXT("[S45][REBASE] worst_frames: %s"),
				               Worst.IsEmpty() ? TEXT("none") : *Worst);
			        }
			        if (View->GetTerrainLodComponent() != nullptr)
			        {
				        UE_LOG(LogFactoryTerrainMesh, Display, TEXT("[S45][REBASE] lod: %s"),
				               *View->GetTerrainLodComponent()->Describe());
			        }
			        UE_LOG(LogFactoryTerrainMesh, Display, TEXT("[S45][REBASE] near: %s"),
			               View->GetTerrainMeshComponent() != nullptr
			                   ? *View->GetTerrainMeshComponent()->Describe()
			                   : TEXT("none"));
			        if (State->bAutoQuit)
			        {
				        GLog->Flush();
				        FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.terrain.rebasetest"));
			        }
			        return false;
		        }
		        return true;
	        }),
	    0.0f);
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GTerrainRebaseTestCommand(
    TEXT("world.terrain.rebasetest"),
    TEXT("S45: walk continuously at a fixed speed and log per-rebase frame-time windows. Usage: "
         "world.terrain.rebasetest <SpeedCmPerSec=2000> <DistanceMeters=5000> [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleTerrainRebaseTest));

// ---------------------------------------------------------------------------
// E2c：台地立面诊断 + 地形观感验收截图
// ---------------------------------------------------------------------------
namespace
{
/** riserprobe 的「等 world.newgame 就绪」重试计数（ExecCmds 早于 GameMode 初始化）。 */
int32 GE2cRiserProbeRetries = 0;

/** 一条台地立面：世界坐标 + 跳变方向 + 跳变高度（cm）。 */
struct FE2cRiser
{
	int32 X = 0;
	int32 Y = 0;
	int32 StepCm = 0;
	bool bAlongX = true;
	/** 立面在 +X/+Y 方向是「往上」还是「往下」（相机要站在低的一侧朝高的一侧看）。 */
	bool bRises = true;
};

/**
 * E2c：在 1 m 高度场里找「台地立面」。
 *
 * v5 的台地 = 逐位常量的踏面 + 1 格内 4–6 m 跳变，所以判据不是「坡度大」而是：
 *   1) 相邻 1 m 格的高差在 [MinStepCm, MaxStepCm]（默认 300–700，S49 的立面区间）；
 *   2) **两侧各 3 m 是平的**（±35 cm 以内）—— 山顶/山坡不会两头都平，只有台地会。
 * 满足条件的候选按跳变高度降序、距离升序挑一条。
 */
bool E2cFindTerraceRiser(const World::WorldGen::TerrainGenerator& Terrain, int32 CenterX, int32 CenterY,
                         int32 RadiusTiles, int32 CoarseStep, FE2cRiser& Out)
{
	auto IsFlat = [&Terrain](int32 StartX, int32 StartY, int32 DirX, int32 DirY, int32 Count,
	                         int32 ReferenceHeight) -> bool
	{
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const int32 Height = static_cast<int32>(
			    Terrain.SampleHeightCm(StartX + DirX * Index, StartY + DirY * Index));
			if (FMath::Abs(Height - ReferenceHeight) > 35)
			{
				return false;
			}
		}
		return true;
	};

	FE2cRiser Best;
	int32 BestScore = -1;
	std::int64_t DistanceBest = MAX_int64;
	for (int32 Y = CenterY - RadiusTiles; Y <= CenterY + RadiusTiles; Y += CoarseStep)
	{
		for (int32 X = CenterX - RadiusTiles; X <= CenterX + RadiusTiles; X += CoarseStep)
		{
			const int32 Height = static_cast<int32>(Terrain.SampleHeightCm(X, Y));
			const int32 HeightX = static_cast<int32>(Terrain.SampleHeightCm(X + 1, Y));
			const int32 HeightY = static_cast<int32>(Terrain.SampleHeightCm(X, Y + 1));
			for (int32 Axis = 0; Axis < 2; ++Axis)
			{
				const bool bAlongX = Axis == 0;
				const int32 StepCm = FMath::Abs((bAlongX ? HeightX : HeightY) - Height);
				if (StepCm < 300 || StepCm > 700)
				{
					continue;
				}
				// 低侧在「跳变之前」还是之后，用符号判断；两侧各 3 m 必须平。
				const bool bRises = (bAlongX ? HeightX : HeightY) > Height;
				const int32 LowX = bAlongX ? (bRises ? X - 2 : X + 2) : X;
				const int32 LowY = bAlongX ? Y : (bRises ? Y - 2 : Y + 2);
				const int32 HighX = bAlongX ? (bRises ? X + 2 : X - 2) : X;
				const int32 HighY = bAlongX ? Y : (bRises ? Y + 2 : Y - 2);
				const int32 LowHeight = static_cast<int32>(Terrain.SampleHeightCm(LowX, LowY));
				const int32 HighHeight = static_cast<int32>(Terrain.SampleHeightCm(HighX, HighY));
				const int32 LowDirX = bAlongX ? (bRises ? -1 : 1) : 0;
				const int32 LowDirY = bAlongX ? 0 : (bRises ? -1 : 1);
				if (!IsFlat(LowX, LowY, LowDirX, LowDirY, 3, LowHeight))
				{
					continue;
				}
				if (!IsFlat(HighX, HighY, -LowDirX, -LowDirY, 3, HighHeight))
				{
					continue;
				}
				const std::int64_t Distance =
				    static_cast<std::int64_t>(X - CenterX) * (X - CenterX) +
				    static_cast<std::int64_t>(Y - CenterY) * (Y - CenterY);
				// 先比跳变高度（越接近 5 m 越好），再比距离
				const int32 Score = StepCm - FMath::Abs(StepCm - 500) / 3;
				if (Score > BestScore || (Score == BestScore && Distance < DistanceBest))
				{
					BestScore = Score;
					DistanceBest = Distance;
					Best.X = X;
					Best.Y = Y;
					Best.StepCm = StepCm;
					Best.bAlongX = bAlongX;
					Best.bRises = bRises;
				}
			}
		}
	}
	Out = Best;
	return BestScore >= 0;
}

/**
 * world.terrain.riserprobe [RadiusTiles=512] [CoarseStep=4] [TopN=3]
 *
 * S49 的 v5 把台地做成「踏面逐位常量 + 1 格内 4–6 m 立面」。这条命令在玩家周围扫 1 m
 * 高度场，找出这种立面并打印：
 *   - 坐标 / 方向 / 两侧踏面高度（世界数据的真实跳变）；
 *   - 当前渲染网格（sigma + 立面限幅）在立面处 **0.5 m 采样**的剖面；
 *   - 过冲量（超出两侧踏面范围的 cm）与 10%–90% 过渡宽度（m）。
 * 过冲 ≈ 0 且过渡宽度 ≈ 1–2 格 = 「硬边 + 微倒角」；过冲十几 cm + 过渡 3 m+ = 圆包。
 */
void HandleTerrainRiserProbe(const TArray<FString>& Args, UWorld* World)
{
	if (World == nullptr)
	{
		return;
	}
	USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
	APlayerController* PC = World->GetFirstPlayerController();
	if (Sim == nullptr || !Sim->IsRuntimeReady() || PC == nullptr)
	{
		// ExecCmds 可能在 world.newgame 之前就跑：0.5 s 后重试（同 world.s24shot）。
		if (GE2cRiserProbeRetries < 40)
		{
			++GE2cRiserProbeRetries;
			const TArray<FString> RetryArgs = Args;
			FTimerHandle RetryTimer;
			World->GetTimerManager().SetTimer(
			    RetryTimer,
			    FTimerDelegate::CreateLambda(
			        [RetryArgs, World]()
			        {
				        if (World != nullptr)
				        {
					        HandleTerrainRiserProbe(RetryArgs, World);
				        }
			        }),
			    0.5f, false);
			return;
		}
		UE_LOG(LogFactoryTerrainMesh, Warning, TEXT("[E2c] riserprobe: simulation not ready"));
		return;
	}
	GE2cRiserProbeRetries = 0;

	const int32 RadiusTiles = Args.Num() > 0 ? FMath::Clamp(FCString::Atoi(*Args[0]), 32, 4096) : 512;
	const int32 CoarseStep = Args.Num() > 1 ? FMath::Clamp(FCString::Atoi(*Args[1]), 1, 32) : 4;
	const int32 TopN = Args.Num() > 2 ? FMath::Clamp(FCString::Atoi(*Args[2]), 1, 8) : 3;

	FVector CameraLocation(0.0f);
	FRotator CameraRotation(0.0f);
	PC->GetPlayerViewPoint(CameraLocation, CameraRotation);
	const int32 CenterTileX = FMath::FloorToInt(CameraLocation.X / 100.0f);
	const int32 CenterTileY = FMath::FloorToInt(CameraLocation.Y / 100.0f);

	const World::WorldGen::TerrainGenerator& Terrain = Sim->GetRuntime().GetTerrain();
	const double StartSeconds = FPlatformTime::Seconds();

	struct FRiser
	{
		int32 X = 0;
		int32 Y = 0;
		int32 StepCm = 0;
		bool bAlongX = true; // true = 跳变发生在 +X 方向
	};
	TArray<FRiser> Risers;
	std::int64_t Samples = 0;
	for (int32 Y = CenterTileY - RadiusTiles; Y <= CenterTileY + RadiusTiles; Y += CoarseStep)
	{
		for (int32 X = CenterTileX - RadiusTiles; X <= CenterTileX + RadiusTiles; X += CoarseStep)
		{
			const int32 Height = static_cast<int32>(Terrain.SampleHeightCm(X, Y));
			const int32 HeightX = static_cast<int32>(Terrain.SampleHeightCm(X + 1, Y));
			const int32 HeightY = static_cast<int32>(Terrain.SampleHeightCm(X, Y + 1));
			Samples += 3;
			const int32 StepX = FMath::Abs(HeightX - Height);
			const int32 StepY = FMath::Abs(HeightY - Height);
			const int32 Step = FMath::Max(StepX, StepY);
			if (Step >= 200)
			{
				FRiser Riser;
				Riser.X = X;
				Riser.Y = Y;
				Riser.StepCm = Step;
				Riser.bAlongX = StepX >= StepY;
				Risers.Add(Riser);
			}
		}
	}
	// 排序：先要「台地立面」那条带（S49：4–6 m/格），带内越大越靠前、同档取离玩家近的；
	// 带外（山体 10 m+ 悬崖、2–3 m 小坎）垫后，仍然按高度差排。
	auto Score = [](const FRiser& Riser, int32 CenterX, int32 CenterY) -> float
	{
		const bool bTerraceBand = Riser.StepCm >= 300 && Riser.StepCm <= 900;
		const float Distance = FMath::Sqrt(static_cast<float>((Riser.X - CenterX) * (Riser.X - CenterX) +
		                                                     (Riser.Y - CenterY) * (Riser.Y - CenterY)));
		return (bTerraceBand ? 100000.0f : 0.0f) + static_cast<float>(Riser.StepCm) - Distance * 0.02f;
	};
	Risers.Sort([CenterTileX, CenterTileY, &Score](const FRiser& A, const FRiser& B)
	            { return Score(A, CenterTileX, CenterTileY) > Score(B, CenterTileX, CenterTileY); });
	const double ScanMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
	UE_LOG(LogFactoryTerrainMesh, Display,
	       TEXT("[E2c][RISER] probe center=(%d,%d) radius=%dm coarse=%dm samples=%lld risers>=2m=%d "
	            "scan=%.0fms sigma=%.2fm clamp=%d"),
	       CenterTileX, CenterTileY, RadiusTiles, CoarseStep, Samples, Risers.Num(), ScanMs,
	       EffectiveSmoothingSigmaMeters(), IsTerrainRiserClampEnabled() ? 1 : 0);
	if (Risers.Num() == 0)
	{
		UE_LOG(LogFactoryTerrainMesh, Display,
		       TEXT("[E2c][RISER] none found in radius; widen RadiusTiles or lower CoarseStep"));
		return;
	}

	for (int32 Index = 0; Index < FMath::Min(TopN, Risers.Num()); ++Index)
	{
		const FRiser& Riser = Risers[Index];
		const int32 LowY = Riser.bAlongX ? Riser.Y : Riser.Y;
		const int32 HeightBefore = static_cast<int32>(Terrain.SampleHeightCm(
		    Riser.bAlongX ? Riser.X : Riser.X, Riser.bAlongX ? Riser.Y : Riser.Y));
		const int32 HeightAfter = static_cast<int32>(Terrain.SampleHeightCm(
		    Riser.bAlongX ? Riser.X + 1 : Riser.X, Riser.bAlongX ? Riser.Y : Riser.Y + 1));
		UE_LOG(LogFactoryTerrainMesh, Display,
		       TEXT("[E2c][RISER] #%d at tile=(%d,%d) dir=%s step=%dcm plateau %dcm -> %dcm"),
		       Index + 1, Riser.X, Riser.Y, Riser.bAlongX ? TEXT("+X") : TEXT("+Y"), Riser.StepCm,
		       HeightBefore, HeightAfter);
		(void)LowY;
	}

	// 立面剖面优先取「两头都平」的真台地立面；找不到才退回最大的跳变。
	FE2cRiser Terrace;
	const bool bFoundTerrace =
	    E2cFindTerraceRiser(Terrain, CenterTileX, CenterTileY, RadiusTiles, CoarseStep, Terrace);
	FRiser Fallback = Risers[0];
	if (bFoundTerrace)
	{
		UE_LOG(LogFactoryTerrainMesh, Display,
		       TEXT("[E2c][RISER] terrace (flat on both sides) at tile=(%d,%d) dir=%s step=%dcm "
		            "distance=%.0fm"),
		       Terrace.X, Terrace.Y, Terrace.bAlongX ? TEXT("+X") : TEXT("+Y"), Terrace.StepCm,
		       FMath::Sqrt(static_cast<float>((Terrace.X - CenterTileX) * (Terrace.X - CenterTileX) +
		                                      (Terrace.Y - CenterTileY) * (Terrace.Y - CenterTileY))));
		Fallback.X = Terrace.X;
		Fallback.Y = Terrace.Y;
		Fallback.StepCm = Terrace.StepCm;
		Fallback.bAlongX = Terrace.bAlongX;
	}
	else
	{
		UE_LOG(LogFactoryTerrainMesh, Display,
		       TEXT("[E2c][RISER] no flat-plateau terrace in radius; profiling the biggest step instead"));
	}
	const FRiser& Best = Fallback;
	const int32 HalfSpan = 8;
	FFactoryTerrainMeshBuilder::FBuildParams Params = FFactoryTerrainMeshBuilder::MakeDetailParams(
	    /*Detail=*/2, Best.bAlongX ? Best.X - HalfSpan : Best.X - HalfSpan,
	    Best.bAlongX ? Best.Y - HalfSpan : Best.Y - HalfSpan, HalfSpan * 2, /*StepTiles=*/1,
	    /*ZOffsetCm=*/0.0f);
	FFactoryTerrainMeshData Data;
	FFactoryTerrainMeshBuilder::BuildGrid(Terrain, Params, Data);
	if (Data.Vertices.Num() == 0)
	{
		UE_LOG(LogFactoryTerrainMesh, Warning, TEXT("[E2c][RISER] profile build produced no vertices"));
		return;
	}
	// 剖面：沿跳变方向穿过立面，取最靠近中线的那一行顶点（0.5 m 间距）。
	const int32 VertsPerSide = HalfSpan * 2 * 2 + 1;
	const int32 MidIndex = HalfSpan * 2; // 中线顶点（0.5 m 格）
	TArray<float> ProfileCm;
	TArray<float> ProfileMeters;
	for (int32 Offset = -8; Offset <= 16; ++Offset) // 0.5 m 步长，窗口 -4 m .. +4 m
	{
		int32 VertexX = 0;
		int32 VertexY = 0;
		if (Best.bAlongX)
		{
			VertexX = MidIndex + Offset;
			VertexY = MidIndex;
		}
		else
		{
			VertexX = MidIndex;
			VertexY = MidIndex + Offset;
		}
		if (VertexX < 0 || VertexY < 0 || VertexX >= VertsPerSide || VertexY >= VertsPerSide)
		{
			continue;
		}
		const int32 VertexIndex = VertexY * VertsPerSide + VertexX;
		if (!Data.Vertices.IsValidIndex(VertexIndex))
		{
			continue;
		}
		ProfileCm.Add(static_cast<float>(Data.Vertices[VertexIndex].Z));
		ProfileMeters.Add(static_cast<float>(Offset) * 0.5f);
	}
	if (ProfileCm.Num() >= 8)
	{
		// 两端「踏面」用各 3 个采样（1.5 m）取平均，中间段用来量过冲/过渡宽度。
		const int32 EdgeCount = 3;
		float LeftEdge = 0.0f;
		float RightEdge = 0.0f;
		for (int32 Index = 0; Index < EdgeCount; ++Index)
		{
			LeftEdge += ProfileCm[Index];
			RightEdge += ProfileCm[ProfileCm.Num() - 1 - Index];
		}
		LeftEdge /= static_cast<float>(EdgeCount);
		RightEdge /= static_cast<float>(EdgeCount);
		const float UpperPlateau = FMath::Max(LeftEdge, RightEdge);
		const float LowerPlateau = FMath::Min(LeftEdge, RightEdge);
		float MinValue = TNumericLimits<float>::Max();
		float MaxValue = -TNumericLimits<float>::Max();
		float MaxSlope = 0.0f;
		FString ProfileText;
		for (int32 Index = 0; Index < ProfileCm.Num(); ++Index)
		{
			if (Index >= EdgeCount && Index < ProfileCm.Num() - EdgeCount)
			{
				MinValue = FMath::Min(MinValue, ProfileCm[Index]);
				MaxValue = FMath::Max(MaxValue, ProfileCm[Index]);
			}
			if (Index > 0)
			{
				MaxSlope = FMath::Max(MaxSlope, FMath::Abs(ProfileCm[Index] - ProfileCm[Index - 1]) / 50.0f);
			}
			ProfileText += FString::Printf(TEXT("%.0f "), ProfileCm[Index]);
		}
		// 10%–90% 过渡宽度（m）：跨立面的高度从低台 +10% 爬到 +90% 的距离。
		const float SpanCm = UpperPlateau - LowerPlateau;
		const float Sign = RightEdge >= LeftEdge ? 1.0f : -1.0f;
		float WidthStart = 0.0f;
		float WidthEnd = 0.0f;
		bool bFoundStart = false;
		for (int32 Index = 0; Index < ProfileCm.Num(); ++Index)
		{
			const float Normalized =
			    SpanCm > 1.0f ? Sign * (ProfileCm[Index] - LeftEdge) / SpanCm : 0.0f;
			if (!bFoundStart && Normalized >= 0.1f)
			{
				WidthStart = ProfileMeters[Index];
				bFoundStart = true;
			}
			if (bFoundStart && Normalized >= 0.9f)
			{
				WidthEnd = ProfileMeters[Index];
				break;
			}
		}
		const float LowPlateau = LowerPlateau;
		const float HighPlateau = UpperPlateau;
		UE_LOG(LogFactoryTerrainMesh, Display,
		       TEXT("[E2c][RISER] profile tiles=%d..%d %s profile(cm, 0.5m step)=%s"),
		       Best.bAlongX ? Best.X - HalfSpan : Best.X, Best.bAlongX ? Best.Y : Best.Y,
		       Best.bAlongX ? TEXT("+X") : TEXT("+Y"), *ProfileText);
		UE_LOG(LogFactoryTerrainMesh, Display,
		       TEXT("[E2c][RISER] treads: low=%.0fcm high=%.0fcm | overshoot=%.1fcm undershoot=%.1fcm | "
		            "10-90%% width=%.1fm | max_slope=%.2f (%.1f deg) | clamp=%d sigma=%.2fm"),
		       LowPlateau, HighPlateau, FMath::Max(0.0f, MaxValue - HighPlateau),
		       FMath::Max(0.0f, LowPlateau - MinValue),
		       WidthEnd > WidthStart ? WidthEnd - WidthStart : 0.0f, MaxSlope,
		       FMath::RadiansToDegrees(FMath::Atan(MaxSlope)), IsTerrainRiserClampEnabled() ? 1 : 0,
		       EffectiveSmoothingSigmaMeters());
	}
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GTerrainRiserProbeCommand(
    TEXT("world.terrain.riserprobe"),
    TEXT("E2c: scan the 1 m height field around the player for terrace risers (>=2 m per cell) and "
         "print the rendered 0.5 m profile (overshoot / 10-90% width / max slope). Usage: "
         "world.terrain.riserprobe [RadiusTiles=512] [CoarseStep=4] [TopN=3]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleTerrainRiserProbe));

// ---------------------------------------------------------------------------
// E2c 验收截图：同一机位拍「before（sigma 2.0 + 干净的 MI_GroundTerrain）」与
// 「after（sigma 1.0/0.8 + 立面限幅 + MI_GroundTerrain_S50）」，再补 4 m / 30 m / 200 m
// 三档与台地立面近景。全部写 build/e2c/*.png，一条命令一次进程跑完（光照/机位/帧序一致）。
//
//   world.terrain.e2cshot <before|after> <tileX> <tileY> [riserX] [riserY] [riserYaw]
//                         [sigma] [deltaZ] [pitch] [yaw] [AutoQuit]
// ---------------------------------------------------------------------------
namespace
{
const TCHAR* const E2cCleanGroundMi =
    TEXT("/Game/Art/Materials/MI_GroundTerrain.MI_GroundTerrain");
const TCHAR* const E2cS50GroundMi =
    TEXT("/Game/Environment/Materials/Instances/MI_GroundTerrain_S50.MI_GroundTerrain_S50");
const TCHAR* const E2cS50GroundMiAlias =
    TEXT("/Game/Environment/Materials/Instances/MI_GroundTerrain_E2a.MI_GroundTerrain_E2a");

struct FE2cShotStage
{
	FString Name;
	int32 TileX = 0;
	int32 TileY = 0;
	float DeltaZ = 30.0f;
	float Pitch = -25.0f;
	float Yaw = 35.0f;
	float Fov = 90.0f;
};

struct FE2cShotState
{
	bool bBefore = true;
	float Sigma = 0.0f;
	TArray<FE2cShotStage> Stages;
	int32 Index = 0;
	int32 Retry = 0;
	double NextAt = 0.0;
	bool bApplied = false;
	bool bQuitScheduled = false;
	bool bAutoQuit = true;
	TWeakObjectPtr<UWorld> World;
	FString Directory;
};

TSharedPtr<FE2cShotState> GE2cShot;

void E2cSetCVar(const TCHAR* Name, float Value)
{
	if (IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name))
	{
		Variable->Set(Value, ECVF_SetByConsole);
	}
}

void E2cStagePlayer(UWorld* World, const FVector& Location, const FRotator& Rotation, float Fov)
{
	APlayerController* PC = World != nullptr ? World->GetFirstPlayerController() : nullptr;
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (Pawn != nullptr)
	{
		if (ACharacter* Character = Cast<ACharacter>(Pawn))
		{
			if (UCharacterMovementComponent* Movement = Character->GetCharacterMovement())
			{
				Movement->StopMovementImmediately();
				Movement->SetMovementMode(MOVE_Flying);
				Movement->GravityScale = 0.0f;
				Movement->Velocity = FVector::ZeroVector;
			}
		}
		Pawn->SetActorLocation(Location, /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);
		Pawn->SetActorRotation(Rotation);
	}
	if (AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(PC))
	{
		FactoryPC->CloseMenu();
		FactoryPC->SyncInputMode();
	}
	if (PC != nullptr)
	{
		PC->SetControlRotation(Rotation);
		if (PC->PlayerCameraManager != nullptr && Fov > 1.0f)
		{
			PC->PlayerCameraManager->SetFOV(Fov);
		}
	}
}

/** 应用一套「外观状态」：sigma / 立面限幅 / 立面 LOD / 地形材质，然后原地重建近景窗口。 */
bool E2cApplyLook(UWorld* World, bool bBefore, float Sigma)
{
	E2cSetCVar(TEXT("world.terrain.sigma"), bBefore ? 2.0f : (Sigma > 0.0f ? Sigma : 0.0f));
	E2cSetCVar(TEXT("world.terrain.riserclamp"), bBefore ? 0.0f : 1.0f);
	E2cSetCVar(TEXT("world.terrain.riserlod"), bBefore ? 0.0f : 1.0f);

	AFactoryWorldView* View = nullptr;
	for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
	{
		View = *It;
		break;
	}
	if (View == nullptr)
	{
		UE_LOG(LogFactoryTerrainMesh, Warning, TEXT("[E2c] shot: no AFactoryWorldView"));
		return false;
	}

	UMaterialInterface* Material = nullptr;
	if (bBefore)
	{
		Material = LoadObject<UMaterialInterface>(nullptr, E2cCleanGroundMi);
	}
	else
	{
		Material = LoadObject<UMaterialInterface>(nullptr, E2cS50GroundMi);
		if (Material == nullptr)
		{
			Material = LoadObject<UMaterialInterface>(nullptr, E2cS50GroundMiAlias);
			UE_LOG(LogFactoryTerrainMesh, Warning,
			       TEXT("[E2c] shot: %s missing, using %s"), E2cS50GroundMi, E2cS50GroundMiAlias);
		}
	}
	if (Material == nullptr)
	{
		UE_LOG(LogFactoryTerrainMesh, Warning, TEXT("[E2c] shot: terrain material missing"));
		return false;
	}
	View->SetTerrainMeshMaterial(Material);
	// 原地重建近景窗口（sigma / 限幅 / LOD 都只在 BuildGrid 里读，必须重建才生效）。
	View->SetTerrainRenderMode(View->GetTerrainRenderMode());
	View->LogTerrainStats();

	// 回读：近景区块 / LOD 槽块上**实际**挂着什么材质（WorldGrid = 材质为空）。
	int32 ChunkCount = 0;
	int32 ChunkWithMaterial = 0;
	FString FirstMaterial = TEXT("none");
	for (UActorComponent* Component : View->GetComponents())
	{
		if (UFactoryTerrainChunkMesh* Chunk = Cast<UFactoryTerrainChunkMesh>(Component))
		{
			++ChunkCount;
			UMaterialInterface* Applied = Chunk->GetMaterial(0);
			if (Applied != nullptr)
			{
				++ChunkWithMaterial;
				if (FirstMaterial == TEXT("none"))
				{
					FirstMaterial = Applied->GetPathName();
				}
			}
		}
	}
	UMaterialInterface* ComponentMaterial =
	    View->GetTerrainMeshComponent() != nullptr ? View->GetTerrainMeshComponent()->GetTerrainMaterial()
	                                               : nullptr;
	UE_LOG(LogFactoryTerrainMesh, Display,
	       TEXT("[E2c] shot: readback chunks=%d with_material=%d first=%s component_material=%s"),
	       ChunkCount, ChunkWithMaterial, *FirstMaterial,
	       ComponentMaterial != nullptr ? *ComponentMaterial->GetPathName() : TEXT("null"));
	UE_LOG(LogFactoryTerrainMesh, Display,
	       TEXT("[E2c] shot: look=%s material=%s sigma=%.2fm clamp=%d riserlod=%d"),
	       bBefore ? TEXT("before") : TEXT("after"), *Material->GetPathName(),
	       bBefore ? 2.0f : (Sigma > 0.0f ? Sigma : EffectiveSmoothingSigmaMeters()),
	       bBefore ? 0 : 1, bBefore ? 0 : 1);
	return true;
}

void E2cRequestShot(const FString& Directory, const FString& Name)
{
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::ConvertRelativePathToFull(Directory / (Name + TEXT(".png")));
	FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/false, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogFactoryTerrainMesh, Display, TEXT("[E2c] shot requested %s"), *Path);
}

bool TickE2cShot(float DeltaTime)
{
	TSharedPtr<FE2cShotState> State = GE2cShot;
	if (!State.IsValid())
	{
		return false;
	}
	UWorld* World = State->World.Get();
	if (World == nullptr)
	{
		GE2cShot.Reset();
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < State->NextAt)
	{
		return true;
	}

	if (!State->bApplied)
	{
		USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
		AFactoryWorldView* View = nullptr;
		for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
		{
			View = *It;
			break;
		}
		if (Sim == nullptr || View == nullptr || !Sim->IsRuntimeReady())
		{
			if (State->Retry++ < 20)
			{
				State->NextAt = Now + 0.5;
				return true;
			}
			UE_LOG(LogFactoryTerrainMesh, Warning, TEXT("[E2c] shot: simulation not ready, giving up"));
			GE2cShot.Reset();
			return false;
		}
		if (!E2cApplyLook(World, State->bBefore, State->Sigma))
		{
			State->NextAt = Now + 0.5;
			if (State->Retry++ > 20)
			{
				GE2cShot.Reset();
				return false;
			}
			return true;
		}
		State->bApplied = true;
		State->Retry = 0;
		// 重建后给两帧 + 1.5 s 让流送/裙边/反射球站稳，再开始拍。
		State->NextAt = Now + 2.0;
		return true;
	}

	if (State->Index >= State->Stages.Num())
	{
		if (State->bQuitScheduled)
		{
			return true;
		}
		State->bQuitScheduled = true;
		UE_LOG(LogFactoryTerrainMesh, Display, TEXT("[E2c] shot: sequence done (%d images)"),
		       State->Stages.Num());
		if (State->bAutoQuit)
		{
			FTimerHandle QuitTimer;
			World->GetTimerManager().SetTimer(
			    QuitTimer,
			    FTimerDelegate::CreateLambda(
			        []()
			        {
				        GLog->Flush();
				        FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.terrain.e2cshot"));
			        }),
			    3.0f, false);
		}
		GE2cShot.Reset();
		return false;
	}

	const FE2cShotStage& Stage = State->Stages[State->Index];
	USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
	const int32 GroundHeightCm =
	    Sim != nullptr && Sim->IsRuntimeReady() ? Sim->GetRuntime().GroundHeightCm(Stage.TileX, Stage.TileY) : 0;
	const FVector CameraLocation(Stage.TileX * 100.0f + 50.0f, Stage.TileY * 100.0f + 50.0f,
	                             static_cast<float>(GroundHeightCm) + Stage.DeltaZ * 100.0f);
	const FRotator CameraRotation(Stage.Pitch, Stage.Yaw, 0.0f);
	E2cStagePlayer(World, CameraLocation, CameraRotation, Stage.Fov);

	// 机位换了以后地形窗口要跟上（与 world.s24shot / lodshot 同一条通路）。
	if (AFactoryWorldView* View = [] (UWorld* InWorld) -> AFactoryWorldView*
	    {
		    for (TActorIterator<AFactoryWorldView> It(InWorld); It; ++It)
		    {
			    return *It;
		    }
		    return nullptr;
	    }(World))
	{
		View->SetTerrainCenter(Stage.TileX, Stage.TileY);
		for (TActorIterator<AFactorySceneLighting> It(World); It; ++It)
		{
			It->SetupScene(CameraLocation, 4000.0f);
			break;
		}
	}
	E2cRequestShot(State->Directory, Stage.Name);
	UE_LOG(LogFactoryTerrainMesh, Display,
	       TEXT("[E2c] stage %d/%d name=%s tile=(%d,%d) ground=%.1fm cam=(%.0f,%.0f,%.0f) "
	            "pitch=%.1f yaw=%.1f fov=%.1f deltaZ=%.1f"),
	       State->Index + 1, State->Stages.Num(), *Stage.Name, Stage.TileX, Stage.TileY,
	       static_cast<float>(GroundHeightCm) / 100.0f, CameraLocation.X, CameraLocation.Y,
	       CameraLocation.Z, Stage.Pitch, Stage.Yaw, Stage.Fov, Stage.DeltaZ);
	++State->Index;
	State->NextAt = Now + 1.0;
	return true;
}

void HandleTerrainE2cShot(const TArray<FString>& Args, UWorld* World)
{
	if (World == nullptr || Args.Num() < 3)
	{
		UE_LOG(LogFactoryTerrainMesh, Warning,
		       TEXT("[E2c] world.terrain.e2cshot <before|after> <tileX> <tileY> [riserX] [riserY] "
		            "[riserYaw] [sigma] [deltaZ] [pitch] [yaw] [AutoQuit]"));
		return;
	}
	const FString Mode = Args[0].ToLower();
	const bool bBefore = Mode == TEXT("before");
	const int32 TileX = FCString::Atoi(*Args[1]);
	const int32 TileY = FCString::Atoi(*Args[2]);
	const int32 RiserX = Args.Num() > 3 ? FCString::Atoi(*Args[3]) : TileX;
	const int32 RiserY = Args.Num() > 4 ? FCString::Atoi(*Args[4]) : TileY;
	const float RiserYaw = Args.Num() > 5 ? FCString::Atof(*Args[5]) : 35.0f;
	const float Sigma = Args.Num() > 6 ? FCString::Atof(*Args[6]) : 0.0f;
	const float DeltaZ = Args.Num() > 7 ? FCString::Atof(*Args[7]) : 30.0f;
	const float Pitch = Args.Num() > 8 ? FCString::Atof(*Args[8]) : -25.0f;
	const float Yaw = Args.Num() > 9 ? FCString::Atof(*Args[9]) : 35.0f;
	const bool bAutoQuit = Args.Num() > 10 ? FCString::Atoi(*Args[10]) != 0 : true;

	TSharedRef<FE2cShotState> State = MakeShared<FE2cShotState>();
	State->bBefore = bBefore;
	State->Sigma = Sigma;
	State->bAutoQuit = bAutoQuit;
	State->World = World;
	State->Directory = FPaths::ConvertRelativePathToFull(
	    FPaths::ProjectDir() / TEXT("build/e2c"));
	State->NextAt = FPlatformTime::Seconds() + 0.5;

	FE2cShotStage Main;
	Main.TileX = TileX;
	Main.TileY = TileY;
	Main.DeltaZ = DeltaZ;
	Main.Pitch = Pitch;
	Main.Yaw = Yaw;

	if (bBefore)
	{
		Main.Name = TEXT("terrain_before");
		State->Stages.Add(Main);
	}
	else
	{
		Main.Name = TEXT("terrain_after");
		State->Stages.Add(Main);

		FE2cShotStage Stage = Main;
		Stage.Name = TEXT("terrain_4m");
		Stage.DeltaZ = 4.0f;
		Stage.Pitch = -8.0f;
		State->Stages.Add(Stage);

		Stage = Main;
		Stage.Name = TEXT("terrain_30m");
		Stage.DeltaZ = 30.0f;
		Stage.Pitch = -25.0f;
		State->Stages.Add(Stage);

		Stage = Main;
		Stage.Name = TEXT("terrain_wide");
		Stage.DeltaZ = 200.0f;
		Stage.Pitch = -60.0f;
		State->Stages.Add(Stage);

		// 台地近景：riser 传 0 时自动在主机位附近找一条「两头都平」的台地立面，
		// 相机站在低侧 4 m 处、朝立面看（3 m 高、俯 6°、80° FOV）。
		Stage.Name = TEXT("terrace_closeup");
		Stage.DeltaZ = 3.0f;
		Stage.Pitch = -6.0f;
		Stage.Yaw = RiserYaw;
		Stage.Fov = 80.0f;
		if (RiserX == 0 && RiserY == 0)
		{
			USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
			if (Sim != nullptr && Sim->IsRuntimeReady())
			{
				FE2cRiser Terrace;
				if (E2cFindTerraceRiser(Sim->GetRuntime().GetTerrain(), TileX, TileY, 1024, 4, Terrace))
				{
					// 低侧后退 7 格（7 m），朝高侧看：立面在画面中间偏上，能读到「硬边 + 倒角」。
					const bool bRises = Terrace.bRises;
					const int32 Offset = 16 * (bRises ? -1 : 1);
					Stage.TileX = Terrace.bAlongX ? Terrace.X + Offset : Terrace.X;
					Stage.TileY = Terrace.bAlongX ? Terrace.Y : Terrace.Y + Offset;
					Stage.Yaw = Terrace.bAlongX ? (bRises ? 0.0f : 180.0f)
					                            : (bRises ? 90.0f : 270.0f);
					Stage.DeltaZ = 9.0f;
					Stage.Pitch = -12.0f;
					UE_LOG(LogFactoryTerrainMesh, Display,
					       TEXT("[E2c] shot: terrace auto-pick tile=(%d,%d) dir=%s step=%dcm -> "
					            "camera tile=(%d,%d) yaw=%.0f"),
					       Terrace.X, Terrace.Y, Terrace.bAlongX ? TEXT("+X") : TEXT("+Y"),
					       Terrace.StepCm, Stage.TileX, Stage.TileY, Stage.Yaw);
				}
				else
				{
					Stage.TileX = TileX;
					Stage.TileY = TileY;
					UE_LOG(LogFactoryTerrainMesh, Warning,
					       TEXT("[E2c] shot: no terrace riser found near (%d,%d)"), TileX, TileY);
				}
			}
		}
		else
		{
			Stage.TileX = RiserX;
			Stage.TileY = RiserY;
		}
		State->Stages.Add(Stage);
	}

	GE2cShot = State;
	FTSTicker::GetCoreTicker().AddTicker(
	    FTickerDelegate::CreateLambda([](float Delta)
	                                 { return TickE2cShot(Delta); }),
	    0.0f);
	UE_LOG(LogFactoryTerrainMesh, Display,
	       TEXT("[E2c] e2cshot mode=%s tile=(%d,%d) riser=(%d,%d) yaw=%.1f sigma=%.2f dir=%s"),
	       *Mode, TileX, TileY, RiserX, RiserY, RiserYaw, Sigma, *State->Directory);
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GTerrainE2cShotCommand(
    TEXT("world.terrain.e2cshot"),
    TEXT("E2c: terrain look acceptance shots. 'before' = sigma 2.0 + clean MI_GroundTerrain, "
         "'after' = sigma (cvar/default) + riser clamp + MI_GroundTerrain_S50 (+4m/30m/200m/terrace "
         "closeup). Usage: world.terrain.e2cshot <before|after> <tileX> <tileY> [riserX] [riserY] "
         "[riserYaw] [sigma] [deltaZ] [pitch] [yaw] [AutoQuit]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleTerrainE2cShot));
