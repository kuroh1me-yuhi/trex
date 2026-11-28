// world - S10.1 视觉基调：场景光照 / 大气 / 雾 / 反射 / 后处理。
//
// 为什么是「运行时 Actor」而不是改地图：
//   Content/Maps/*.umap 不入库（启动图 L_Boot 由 Tools/maps/make_boot_map.py 生成），
//   所以美术基调不能存进地图。本 Actor 在 BeginPlay 里自己搭一套完整光照，
//   并把地图/WorldView 自带的重复光源全部关掉 —— 每张地图（L_Boot / 模板 / 未来的展示关）
//   跑起来都是同一套观感。
//
// 约束（game/11 §9 + S10.1 任务，S33 起更新）：
//   - S33 之前：只用「可移动方向光 + 天空光 + 高度雾 + 反射球」，不开 Lumen/Nanite/虚拟阴影/光追；
//   - S33 起：默认 Lumen + 硬件光追（RTGI），但保留运行时三档切换（关 / Lumen / RTGI）与
//     不可用自动回退，见文件末尾的 namespace FactoryGI；「关」档仍回到 S10.1/S30 的 HDRI
//     直光 + CSM + SSR 观感。
//   - 阴影走 CSM（2 级）或虚拟阴影（Lumen/RTGI 档），反射走 SkyLight 实时捕获 + 3 个运行时
//     反射球（r.ReflectionCapture.Runtime=1），RTGI/Lumen 档由 Lumen 接管；
//   - 新增 GPU 预算 ≤ 1.0 ms @1080p 是 S10.1 的旧约束；S33 的三档预算见 S33 报告。
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "FactorySceneLighting.generated.h"

class UDirectionalLightComponent;
class UExponentialHeightFogComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UPostProcessComponent;
class UPrimitiveComponent;
class USceneComponent;
class USkyAtmosphereComponent;
class USkyLightComponent;
class USphereReflectionCaptureComponent;
class UStaticMeshComponent;
class UTexture;
class UTextureCube;
class UVolumetricCloudComponent;
class UWorld;

/**
 * 环境渲染档位（W0 · Flat 平面化档 / W4 常驻）。
 *   Flat      = 发布唯一档位（默认）：大色块 / 硬轮廓 / 少噪点，保留 Lumen + 体积云 + 体积雾骨架；
 *   Realistic = 开发对照档，只有 `world.Look.DevPresetSwitch 1` 时才允许切过去。
 * W4：`LookPreset` 的类默认值改为 Flat，BeginPlay 里无条件 Apply 一次（LUT/PP_Flat/_Flat 变体
 * 全部自动生效）；`world.look preset realistic` 保留为隐藏的开发入口，帮助文本与 UI 不再列出。
 */
UENUM(BlueprintType)
enum class EFactoryLookPreset : uint8
{
	Realistic	UMETA(DisplayName = "Realistic"),
	Flat		UMETA(DisplayName = "Flat")
};

UCLASS()
class FACTORYGAME_API AFactorySceneLighting : public AActor
{
	GENERATED_BODY()

public:
	AFactorySceneLighting();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	/**
	 * 按「场景焦点」布置整体光照：把雾/反射球放到工厂附近，远景地面板跟随玩家。
	 * Focus = 机器包围盒中心（没有机器时用玩家位置），SpanCm = 工厂最大边长。
	 */
	void SetupScene(const FVector& Focus, float SpanCm);

	/** 重新渲染运行时反射球（结构变化后调用；bFastRender = 一帧内画完 6 个面）。 */
	void RefreshReflectionCaptures(bool bFastRender);

	/** 地面/远景地面的材质（WorldView 的地形桶也用它）。 */
	void SetGroundMaterial(UMaterialInterface* Material);

	/** 在跑的几个反射球数量（自测/日志用）。 */
	int32 GetActiveReflectionCaptureCount() const;

	/** S33：三档光照截图的共用机位（把玩家相机摆到工厂焦点斜前方）。FovDegrees<=0 保持相机原 FOV。 */
	bool FrameCameraOnScene(float DistanceScale = 1.05f, float HeightScale = 0.34f,
	                        float FovDegrees = 0.0f);

	/**
	 * Phase 2 昼夜验收：只计算机位，不动玩家 Pawn。
	 * 返回 false = 世界无效；位置已按当前机器包围盒/跨度算好（可用于 ACameraActor 截图）。
	 */
	bool GetSceneCameraTransform(FVector& OutLocation, FRotator& OutRotation,
	                             float DistanceScale = 1.05f, float HeightScale = 0.34f,
	                             float YawOffsetDegrees = 0.0f);

	/** S33：当前场景焦点 / 跨度（SetupScene 算出来的机器包围盒）。 */
	FVector GetSceneFocus() const { return SceneFocus; }
	float GetSceneSpanCm() const { return SceneSpanCm; }

	// ---- S21：预检/写实光照查询（只读，world.selfcheck 用）----

	UDirectionalLightComponent* GetSunLightComponent() const { return SunLight; }
	USkyLightComponent* GetSkyLightComponent() const { return SkyLight; }
	USkyAtmosphereComponent* GetSkyAtmosphereComponent() const { return SkyAtmosphere; }
	UPostProcessComponent* GetPostProcessComponent() const { return PostProcess; }
	UExponentialHeightFogComponent* GetHeightFogComponent() const { return HeightFog; }
	/** S30：背光补光（冷色、无阴影），把黄昏/夜间的背面地形从纯黑抬起来。 */
	UDirectionalLightComponent* GetFillLightComponent() const { return FillLight; }

	/**
	 * S21：HDRI 天空贴图（若配置）。配置后 SkyLight 用 SLS_SpecifiedCubemap +
	 * 这张 cubemap（远景写实天空），SkyAtmosphere 仍保留作为大气/雾的天空贡献；
	 * 未配置时退回 SLS_CapturedScene 实时捕获（S10.1 行为）。
	 */
	void SetHdriCubemap(UTextureCube* Cubemap);
	UTextureCube* GetHdriCubemap() const { return HdriCubemap; }
	bool IsHdriConfigured() const { return !HdriAssetPath.IsEmpty(); }
	bool IsHdriLoaded() const { return HdriCubemap != nullptr; }
	FString GetHdriDescription() const;

	/** 尝试加载配置的 HDRI（导入后的 UTextureCube）；失败只告警并退回实时捕获。 */
	bool LoadConfiguredHdri();

	/** 一行状态：光照/反射/雾/后处理是否生效（日志与报告用）。 */
	FString DescribeLighting() const;

	/** 被本 Actor 关掉的重复光源 actor 数（地图模板 + WorldView 自带）。 */
	int32 GetDisabledDuplicateLightCount() const { return DisabledDuplicateLights; }

	/** 运行时反射球是否真的被渲染器接受（bRuntimeCapture + r.ReflectionCapture.Runtime=1）。 */
	bool IsReflectionCaptureRuntimeEnabled() const { return bReflectionRuntimeAllowed; }

	/** 色调参数改完统一重刷（world.look 调参入口）。 */
	void ReapplyLook();

	// ---- W0：Flat 平面化档（world.look preset flat|realistic）----
	// Day 2 只落地「可切换 + 可回退 + 有日志」；LUT / 后处理 / 材质变体在 Day 3 起接。

	/** 切换环境渲染档位。首次进 Flat 时保存写实档数值，切回时原样恢复。 */
	void SetLookPreset(EFactoryLookPreset InPreset);

	EFactoryLookPreset GetLookPreset() const { return LookPreset; }

	/** 档位名（命令与日志用）："realistic" / "flat"。 */
	const TCHAR* GetLookPresetName() const;

	/** 一行档位状态（world.look 打印用）。 */
	FString DescribeLookPreset() const;

	// ---- Phase 2 昼夜交替 ----

	/** 按游戏内小时（0–24）驱动太阳角度/色温/强度、天空光、雾、补光与曝光。 */
	void ApplyTimeOfDay(float Hours);

	/** 开关昼夜驱动；关掉时恢复 S30 定稿的静态黄昏观感。 */
	void SetDayNightCycle(bool bEnabled);
	bool IsDayNightCycleEnabled() const { return bDayNightCycle; }

	/** 一行昼夜状态：时刻/高度角/夜晚权重/当前太阳/雾/曝光（日志与 world.time 用）。 */
	FString DescribeTimeOfDay() const;

	// ---- E3 大气写实化：体积云 / 体积雾 / 按时段的 HDRI 天空 / 调色 LUT ----
	//
	// 云：UVolumetricCloudComponent + /Game/Environment/Atmosphere/MI_Cloud_E3（引擎的
	//     m_SimpleVolumetricCloud 的体积材质实例，S48 三张 mask 接在它的 pattern/mask/height
	//     槽上）。覆盖率/密度/层底高/层厚/风偏都是本类的字段，world.atmos 可实时改。
	// 雾：高度雾开 bEnableVolumetricFog（r.VolumetricFog=1）+ 高度衰减曲线，远景有空气透视。
	// 天空：12 张 S48 全天时段 HDRI 按「太阳高度角 + 上/下午」选一张（同一时刻只有一个
	//     cubemap 生效），既做 SkyLight 光源，也贴在 bIsSky 的天球上做可见背景。
	// LUT：S48 的 16^3 条带（Tools/art/e3_lut_strip.py 换算成 UE 的 256x16 布局），
	//     ColorGradingLUT + ColorGradingIntensity。
	void ApplyAtmosphereExtensions();

	void SetCloudEnabled(bool bEnabled);
	bool IsCloudEnabled() const { return bCloudEnabled; }
	void SetCloudCoverage(float Coverage);
	void SetCloudAltitudeKm(float BottomKm, float LayerHeightKm);
	void SetCloudWindOffset(float X, float Y);
	void SetVolumetricFogEnabled(bool bEnabled);
	void SetLutEnabled(bool bEnabled);
	/** 换一套 LUT（TealOrange / Neutral）并重载贴图。 */
	void SetLutPreset(const FString& Preset);
	void SetSkyAuto(bool bAuto);
	void ForceSky(const FString& Slug);
	FString GetCurrentSkyName() const { return CurrentSkyName; }
	int32 GetSkySwitchCount() const { return SkySwitchCount; }
	FString DescribeAtmosphere() const;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Atmosphere")
	bool bCloudEnabled = true;

	/** 0 = 无云，1 = 全覆盖；对应材质参数 Cloud_GlobalCoverage。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Atmosphere")
	float CloudCoverage = 0.30f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Atmosphere")
	float CloudGlobalDensity = 0.015f;   // turn 49: half of the previous look

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Atmosphere")
	float CloudBottomAltitudeKm = 2.0f;   // turn 49: cloud base 2000 m

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Atmosphere")
	float CloudLayerHeightKm = 2.0f;      // turn 49: 2000..4000 m

	/** 云的风偏移（km，XY），world.atmos wind 可推进；同时也是材质 Layout_WindControls 的相位。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Atmosphere")
	FVector2D CloudWindOffset = FVector2D::ZeroVector;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Atmosphere")
	bool bVolumetricFogEnabled = false;   // R7（2026-11-28）：默认关体积雾。它就是参考机位地平线那条灰蓝暗带（row 270/280/290 = 88/74/76，天空 164）；关掉后同机位 170/158/140、剖面单调，见 build/lead/reports/r7_horizon.md。world.atmos fog 1 仍可运行时打开。

	/** 体积雾消光倍数（1 = 高度雾密度换算后的基准）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Atmosphere")
	float VolumetricFogExtinction = 1.20f;   // turn 55: 1.0 veiled the whole frame in grey (sat -17%); 0.55 exposed the horizon seam (row jump .018), so 1.20 with a night-aware albedo
	// turn 55: 体积雾反照率按昼夜插值 —— 白天是空气（亮），夜里必须暗下去，
	// 否则月光把整片体积雾点亮，夜间地面亮度顶到 0.43，noon/night 地面差只剩 0.19。
	float VolumetricFogAlbedoNightR = 0.070f;
	float VolumetricFogAlbedoNightG = 0.095f;
	float VolumetricFogAlbedoNightB = 0.180f;
	// turn 55: 上一帧推下去的体积雾参数（值没变就不 push，免得每帧让 volume fog 历史失效）
	float LastVolumetricFogAlbedoR = -1.0f;
	float LastVolumetricFogAlbedoG = -1.0f;
	float LastVolumetricFogAlbedoB = -1.0f;
	float LastVolumetricFogExtinction = -1.0f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Atmosphere")
	float VolumetricFogDistanceKm = 60.0f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Atmosphere")
	bool bLutEnabled = true;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Atmosphere")
	float LutIntensity = 0.85f;

	/** TealOrange（默认）或 Neutral（恒等 LUT，用来做 A/B）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Atmosphere")
	FString LutPreset = TEXT("TealOrange");

	/** true = 天空 HDRI 按太阳高度角自动切换；false = 固定在 ForceSky 选的那张。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Atmosphere")
	bool bElevationSky = true;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Atmosphere")
	float SkyDomeIntensity = 0.15f;

	/** 天球绕 Z 旋转（度），用来把 HDRI 里的太阳对齐方向光。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Atmosphere")
	float SkyDomeYaw = 0.0f;

	/**
	 * E3：HDRI 天球默认关闭。实测（build/e3/diag_dome015.png 与 diag_dome05.png 亮度完全一致）
	 * bIsSky 天球在当前 5.8 渲染路径下没有把 cubemap 合成进画面（天空仍是 SkyAtmosphere 的
	 * 梯度），天球只在 world.atmos dome 1 时用于排查。HDRI 仍在「昼夜系统」里：它是 SkyLight
	 * 的光源 + 反射来源，按太阳高度角每时段换一张。
	 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Atmosphere")
	bool bShowSkyDome = false;

	// ---- S10.1 观感参数（world.look <key> <value> 可实时改，报告里记录最终值）----
	// S30：整体提亮（用户反馈「场景有点暗」）。旧值 sun=10 / temp=3800 / HDRI sky=0.55 /
	// exposure=9.0；新值让黄昏的可读地形、阴影面和远景都不再发黑，同时保留暖色黄昏基调。
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float SunPitch = -13.0f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float SunYaw = -38.0f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float SunIntensity = 12.1f;   // turn 28: +5% light

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	FLinearColor SunColor = FLinearColor(1.0f, 0.93f, 0.82f);

	/** S21：方向光改用色温（物理一致，和 HDRI 天空同一色系）；关掉时退回 SunColor。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	bool bUseSunTemperature = true;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float SunTemperature = 4650.0f;

	// ---- S30：冷色补光（把背光面/夜间的纯黑阴影抬到可辨认地形）----
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	bool bUseFillLight = true;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float FillLightIntensity = 2.4f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float FillLightPitch = -22.0f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float FillLightYaw = 148.0f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	FLinearColor FillLightColor = FLinearColor(0.56f, 0.68f, 0.96f);

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float SkyLightIntensity = 2.8f;

	/**
	 * S21: SkyLight intensity when the HDRI cubemap is the source. The S10.1 value
	 * above was tuned for a realtime capture of the dark twilight atmosphere; a
	 * physically bright HDR sky needs much less to avoid washing the scene out.
	 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float HdriSkyIntensity = 0.72f;

	/** S21：HDRI cubemap 绕 Z 旋转（对齐 HDRI 里的太阳与方向光方向）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float HdriCubemapAngle = 0.0f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float FogDensity = 0.014f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	FLinearColor FogInscatteringColor = FLinearColor(0.075f, 0.095f, 0.130f);

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	FLinearColor FogDirectionalColor = FLinearColor(1.0f, 0.58f, 0.30f);

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float ExposureBias = 10.2f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float BloomIntensity = 1.05f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float AOIntensity = 0.90f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float ColorContrast = 1.00f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float ColorSaturation = 1.10f;

	// ---- W0：Flat 平面化档 ----
	// Day 2 的落地范围：档位开关 + 写实档数值快照 + 切回恢复。
	// Flat 档的观感差异先由下面 5 个参数承担；LUT（Day 3）与 PP_Flat（Day 4）接上后
	// 只需在 SetLookPreset() 里追加两行，不用再动这里的结构。

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	EFactoryLookPreset LookPreset = EFactoryLookPreset::Flat;

	/**
	 * W5 吉卜力：Flat 档饱和度。旧值是 0.82（「降饱和」的平面化路线），吉卜力要的是
	 * 「比写实略高一点的柔和饱和」，所以反过来了 - 写实 1.10 → Flat 1.06。
	 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look|Flat")
	float FlatColorSaturation = 1.18f;

	/** W5 吉卜力：Flat 档对比度 0.98（比写实低，画面更柔；旧的 1.14 是硬色块路线）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look|Flat")
	float FlatColorContrast = 1.05f;

	/** Flat 档 Bloom（压低，减少"糊一片"）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look|Flat")
	float FlatBloomIntensity = 0.70f;

	/** Flat 档 AO（减弱，让块面更干净）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look|Flat")
	float FlatAOIntensity = 0.85f;

	/** Flat 档雾密度倍数（以写实档雾密度为 1.0）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look|Flat")
	float FlatFogDensityScale = 0.60f;

	// ---- W5：吉卜力风格化（甲方「颜色太杂了，要风格化渲染」→「吉卜力风」）----
	// 四条可测量的硬指标都落在这四个值 + 上面的 Flat 档数值上：
	//   1) 暖光 + 冷影的色温差 >= 800 K  → SunTemperature 4650 K vs GhibliSkyLightTint
	//   2) 阴影不压成纯黑（p1 >= 0.04）  → GhibliShadowLift（ColorOffset，蓝紫抬黑）
	//   3) 高光偏奶油、不过曝（p99 <= 0.96）→ GhibliHighlightGain
	//   4) 阴影边缘柔和（不要硬边）      → GhibliSunSourceAngleDeg

	/** 太阳张角（度）：1.4 = 写实硬边，3.2 = 吉卜力的柔半影。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look|Ghibli")
	float GhibliSunSourceAngleDeg = 5.0f;   // turn 28: softer shadow edges

	/** 天光色（冷蓝）：把阴影面推成蓝紫，和 4650 K 的暖白太阳形成冷暖对比。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look|Ghibli")
	FLinearColor GhibliSkyLightTint = FLinearColor(0.80f, 0.88f, 1.0f);

	/** 暗部加色（ColorOffset）：抬黑 + 蓝紫倾向，保证画面没有纯黑。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look|Ghibli")
	FLinearColor GhibliShadowLift = FLinearColor(-0.004f, -0.001f, 0.020f);   // turn 55 v2: cold blue shadows, not neutral grey

	/** 高光增益（ColorGain）：奶油白（暖），#F4E3C1 的方向。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look|Ghibli")
	FLinearColor GhibliHighlightGain = FLinearColor(1.02f, 1.00f, 0.975f);   // turn 55 v2: warm highlights

	/** CSM 覆盖距离（cm）：E3 从 100 m 拉到 150 m，3 级级联（保留远处阴影）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float ShadowDistanceCm = 15000.0f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	int32 ShadowCascades = 3;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|Look")
	float ShadowResolutionScale = 1.0f;

	// ---- Phase 2：昼夜交替 ----
	// 默认开。关掉后用上面 S30 的静态黄昏值（world.daynight 0）。
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	bool bDayNightCycle = true;

	/** 白天的雾密度 / 颜色（黄昏在原值附近，夜间更深更蓝）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	float DayFogDensity = 0.008f;   // R7: 0.050 -> 0.008 (main session): 0.050 washed out distant hills; 0.008 keeps ridge detail, horizon band still gone.
	                                //   turn 66 把 0.0012 判成「300-500 m 吃满雾」是在**旧**代码下量的：
	                                //   当时雾层 Z 取自随机出生点（高于相机），PreComputeFogOriginFactor 把
	                                //   密度放大了几个数量级，所以 0.0012 就糊死了。R7 把雾层钉在相机脚下
	                                //   之后 0.0012 只剩 +6 灰阶（build/lead/hz_d15a1），0.00035 等于没有雾
	                                //   （hz_fix1 300 行 71.7 vs 无雾 69.2）—— 于是地平线没有空气透视，只剩
	                                //   「亮天 + 暗地」的硬边，就是用户说的暗带。
	                                //   0.050 实测（build/lead/hz_d50）：260-330 行 195/185/174/150/135/116/93
	                                //   单调过渡、无局部凹陷，近景 400 行 75（旧包装构建同机位是 68.6）。
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	float NightFogDensity = 0.016f;   // R7: 与 DayFogDensity 同比 ×2 (0.008 * 2)

	// turn 55: #A9C6D8 - the air-perspective blue-green of the Zelda spec. Also feeds the dome's
	// HorizonFadeColor, so the sky's horizon band and the fogged ridges are the same colour.
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	FLinearColor DayFogColor = FLinearColor(0.395f, 0.564f, 0.681f);

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	FLinearColor NightFogColor = FLinearColor(0.008f, 0.012f, 0.030f);

	/** 日落/日出时雾的暖色偏移（在 Day/Night 之间再往暖色插值）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	FLinearColor TwilightFogColor = FLinearColor(0.15f, 0.118f, 0.105f);

	// ---- E2d：黄金/暮光调色 ----
	// E3 的 timeofday_golden.png 整帧线性亮度 0.02、天空饱和度 0.85、地面偏红棕：人工曝光
	// 不跟随（5° 的太阳只有正午 8.7 % 的照度），再叠加 twilight 雾色与色温就成了「滤镜片」。
	// 四个旋钮把「亮度」和「颜色」分开调，默认值是按 Tools/art/_e3_color_stats.py 的实测
	// 收敛的（见 game/阶段/E2d 植被着色与调色 完成报告.md）：
	//   TwilightExposureEV  峰值额外曝光（EV），权重 Twilight = exp(-(elev/9)^2)
	//   TwilightSaturation  峰值饱和度倍率（1 = 原样）
	//   TwilightContrast    峰值对比度倍率
	//   TwilightFogWeight   雾色向 TwilightFogColor 混合的权重（E3 = 0.85）
	//   TwilightDirWeight   方向性雾散射色的 twilight 权重（E3 = 1.0）
	//   SunTempSaturation   色温→光源色时的饱和度（1 = 纯色温；0.75 = 去饱和 25 %）
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	float TwilightExposureEV = 1.3f;   // turn 55: 1.6 EV blew the golden frame to 0.90 luma

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	float TwilightSaturation = 0.95f;  // turn 55: 0.70 made golden hour grey (measured sat 0.15)

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	float TwilightContrast = 1.02f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	float TwilightFogWeight = 0.35f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	float TwilightDirWeight = 0.5f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	float SunTempSaturation = 0.85f;

	/**
	 * E2d 第二版：黄金时段天空主色实测 39°（目标 20-35°），偏黄。色温/雾已经调到位，剩下的
	 * 黄味来自整帧暖色占比，用一个很轻的 twilight 色增益把绿通道压 7 %、红通道抬 2 %，
	 * 天空从「黄橙」回到「橙」，地面只跟着暖一点点。
	 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	FLinearColor TwilightColorGain = FLinearColor(1.02f, 0.93f, 0.99f, 1.0f);

	/**
	 * 太阳落到地平线以下后的曝光补偿（EV，负值 = 压暗）。黄昏由天空光主导，E3 的夜间补偿
	 * (NightExposureBoostEV≈1.27 EV) 已经把画面抬起来，实测黄昏地面中位 0.42（目标 ≤0.30）。
	 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	float DuskExposureEV = -0.6f;

	/** 夜间天空光衰减到基准的倍数（0.06 = 只剩一点冷色环境光）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	float NightSkyLightScale = 0.05f;

	/** 夜间「月光」：复用无阴影的 FillLight，避免再加一盏方向光。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	float MoonLightIntensity = 0.30f;   // turn 55: 0.55 + the exposure boost made night as bright as noon

	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	FLinearColor MoonLightColor = FLinearColor(0.42f, 0.55f, 0.90f);

	/** 深夜曝光补偿（EV）：手动曝光在夜里太黑，抬一点保留地形轮廓。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|DayNight")
	float NightExposureBoostEV = 0.4f;  // turn 55: 1.5 EV cancelled the whole night

protected:
	/** 关掉地图模板 / AFactoryWorldView 自带的重复光源，避免双份太阳与双份天空光。 */
	void DisableDuplicateSceneLighting();

	void ApplySunSettings();
	void ApplyFillLightSettings();
	void ApplyAtmosphereSettings();
	void ApplySkyLightSettings();
	void ApplyFogSettings();
	void ApplyPostProcessSettings();

	/** W7：把 world.look.* CVar 写进状态量（云覆盖/密度/层高；Flat 的饱和/对比/泛光/雾/色温/高光增益）。 */
	void ApplyLookCVarState();
	/** W7：任一 world.look.* CVar 相对上一次快照变化（或首次）时返回 true；Tick 据此全量重刷。 */
	bool LookCVarsChanged();
	void PlaceReflectionCaptures(const FVector& Focus, float SpanCm);

	/** 远景地面板：48×48 格地形外面是空的，用一块大平板补到地平线，避免「地形边缘一圈虚空」。 */
	void UpdateFarGround(const FVector& Focus);

	// ---- W0：Flat 档的写实档数值快照（首次进 Flat 时存一次，切回 Realistic 时恢复）----
	// 存的是"进入 Flat 之前"的值，所以来回切换不会把 Flat 的数值写进基线。
	float PresetSavedColorSaturation = 1.12f;
	float PresetSavedColorContrast = 1.08f;
	float PresetSavedBloomIntensity = 0.9f;
	float PresetSavedAOIntensity = 0.95f;
	float PresetSavedFogDensity = 0.014f;
	bool bPresetBaselineCaptured = false;

	/** 进入 Flat 前的调色 LUT 预设名（切回 Realistic 时还原，缺省 TealOrange）。 */
	FString PresetSavedLutPreset = TEXT("TealOrange");
	/** turn 9：LookCVarsChanged 比对的 CVar 个数（加 cvar 时同步 cpp 里的 Now 数组）。 */
	static constexpr int32 LookCVarCount = 33;   // turn 53: + world.look.sky.mode / sky.clouddome
	/** W7：world.look.* 上一次快照（LookCVarsChanged 比对用）。 */
	float LookCVarSnapshot[LookCVarCount] = {};
	bool bLookCVarSnapshotValid = false;

	/** Flat 档的全屏后处理（/Game/Environment/PostProcess/PP_Flat）；资产不存在时保持空。 */
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> FlatPostProcessMID;

	/** PP_Flat 缺失只告警一次。 */
	bool bFlatPostProcessWarned = false;

	// ---- W0：Flat 档的材质变体切换（母材质 FlatAmount=1 的 _Flat 实例）----
	//
	// 母材质（M_GroundTerrain_S50 / M_VegCard_Master / M_Water_Ocean / M_Prop_Master）各加了一个
	// FlatAmount 标量；=0 时材质输出与改动前逐像素相同，所以写实档不需要任何回滚动作。
	// Flat 档靠「换指针」实现：第一次切档扫一遍世界的材质槽，把「原材质 ↔ _Flat 兄弟」记进
	// FlatMaterialSwaps，之后来回切只是对这些槽 SetMaterial —— 不建 MID、不重新编译 shader。
	struct FFlatMaterialSwap
	{
		TWeakObjectPtr<UPrimitiveComponent> Component;
		int32 Slot = 0;
		TWeakObjectPtr<UMaterialInterface> Base;
		TWeakObjectPtr<UMaterialInterface> Flat;
	};

	/**
	 * 扫描世界材质槽，建立「原材质 ↔ _Flat 实例」对应表。
	 * bMerge=false：清空重建（切到 Flat 的第一趟）；bMerge=true：保留已记录的槽、
	 * 只补新出现的组件 —— 补扫时那些槽上挂的已经是 _Flat 实例，按命名规则扫不出来，
	 * 一旦清空就把「换回去」的信息丢了。
	 */
	void RefreshFlatMaterialSwaps(bool bMerge = false);

	/** 按档位把这批材质槽换成 Flat / Base（用缓存指针，不重建材质）。 */
	void ApplyFlatMaterialSwaps(bool bFlat);

	/** 只按已扫到的表换指针（不再扫描）。 */
	void ApplyFlatSwapsNow(bool bFlat);

	/**
	 * 进 Flat 后的补扫。开局切档时地形/植被/道具还没 spawn 完，第一次只能扫到个位数槽，
	 * 所以之后 1.5 s 一拍再扫 4 拍（最后一拍换完就停）。
	 */
	void ScheduleFlatSwapRetry();
	void TickFlatSwapRetry();

	FTimerHandle FlatSwapRetryHandle;
	int32 FlatSwapRetryCount = 0;

	/** 找某个材质的 _Flat 配套实例：`<同包>/<同名>_Flat`，或四个母材质的教程命名。 */
	UMaterialInterface* FindFlatMaterialVariant(UMaterialInterface* Base);

	/** 远景平板当前该用的地面材质（Flat 档自动用 _Flat 实例）。 */
	UMaterialInterface* ResolveGroundMaterial();

	TArray<FFlatMaterialSwap> FlatMaterialSwaps;

	/** 原材质包路径 → _Flat 实例（找不到也记空，避免反复 LoadObject）。 */
	UPROPERTY(Transient)
	TMap<FString, TObjectPtr<UMaterialInterface>> FlatMaterialVariantCache;

	/** 切档扫描只做一次：世界里的材质槽在开局后就稳定了。 */
	bool bFlatMaterialSwapsCollected = false;

	UPROPERTY(VisibleAnywhere, Category = "World|Lighting")
	TObjectPtr<USceneComponent> SceneRoot;

	UPROPERTY(VisibleAnywhere, Category = "World|Lighting")
	TObjectPtr<UDirectionalLightComponent> SunLight;

	/** S30：冷色补光（背光面/夜间地形可读性）。 */
	UPROPERTY(VisibleAnywhere, Category = "World|Lighting")
	TObjectPtr<UDirectionalLightComponent> FillLight;

	UPROPERTY(VisibleAnywhere, Category = "World|Lighting")
	TObjectPtr<USkyAtmosphereComponent> SkyAtmosphere;

	UPROPERTY(VisibleAnywhere, Category = "World|Lighting")
	TObjectPtr<USkyLightComponent> SkyLight;

	UPROPERTY(VisibleAnywhere, Category = "World|Lighting")
	TObjectPtr<UExponentialHeightFogComponent> HeightFog;

	UPROPERTY(VisibleAnywhere, Category = "World|Lighting")
	TObjectPtr<UPostProcessComponent> PostProcess;

	UPROPERTY(VisibleAnywhere, Category = "World|Lighting")
	TArray<TObjectPtr<USphereReflectionCaptureComponent>> ReflectionCaptures;

	UPROPERTY(VisibleAnywhere, Category = "World|Lighting")
	TObjectPtr<UStaticMeshComponent> FarGround;

	/** E3：体积云层（UVolumetricCloudComponent + MI_Cloud_E3）。 */
	UPROPERTY(VisibleAnywhere, Category = "World|Lighting|Atmosphere")
	TObjectPtr<UVolumetricCloudComponent> VolumetricCloud;

	/** E3：HDRI 天球（引擎球体 + bIsSky 的 unlit 材质，采样当前时段的 cubemap）。 */
	UPROPERTY(VisibleAnywhere, Category = "World|Lighting|Atmosphere")
	TObjectPtr<UStaticMeshComponent> SkyDome;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> SkyDomeMaterial;
	/** turn 5: gradient sky dome MID (visible sky when no HDRI is active). */
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> SkyGradientMaterial = nullptr;
	/** turn 41: painted cumulus sky dome (M_SkyCumulus) - the clouds that actually show. */
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> CloudDomeMaterial = nullptr;
	/**
	 * turn 55 (P0 package fix): HARD reference to the painted-dome master material.
	 * A plain LoadObject() path string is invisible to the cooker, so the packaged build lost
	 * M_SkyCumulus and the dome fell back to nothing (grey SkyAtmosphere only). Loading it through
	 * a UPROPERTY that the CDO already points at makes the cooker pull the material (and the
	 * cloud/star textures it references) into the package. The runtime MID is always created
	 * from this base and is never saved into the level.
	 *
	 * NOT transient on purpose: CPF_Transient properties are dropped when the CDO is saved, and
	 * the cooker builds its dependency graph from the saved CDO. Keeping it serialized is what
	 * makes the reference a real cook dependency.
	 */
	UPROPERTY()
	TObjectPtr<UMaterialInterface> CloudDomeBaseMaterial = nullptr;

	/**
	 * turn 55 (P0 package fix): cooker-only references. These assets are still loaded by path at
	 * runtime, but a hard-coded path string is invisible to the cooker, so the packaged build was
	 * missing the flat post-process material and its LUT. Nothing reads this array at runtime; it
	 * exists so the CDO serializes the references and the cook pulls them in.
	 */
	UPROPERTY()
	TArray<TObjectPtr<UObject>> SkyCookOnlyAssets;
	/** turn 18: World_Edge haze volumes spawned once. */
	bool bWorldEdgeSpawned = false;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> CloudMaterial;

	UPROPERTY(Transient)
	TObjectPtr<UTexture> LutTexture;

	/** 当前生效的天空 HDRI 短名（predawn/noon/...；空 = 还没切过）。 */
	FString CurrentSkyName;
	int32 SkySwitchCount = 0;
	bool bAtmosphereWarned = false;

	void UpdateSkyForTimeOfDay(float Elevation, float Hours);
	void ApplySkyDomeParameters();

	// ---- turn 53: painted cumulus sky dome (world.look.sky.mode) ----
	// The dome lifecycle used to be split over the constructor, the GoodSky blueprint branch and
	// the tail of ApplySkyDomeParameters - three places could leave it hidden. These helpers give
	// the painted path one owner: it re-asserts everything it needs on every apply.
	/** Re-assert scale / bounds / main pass / scene-capture visibility; returns the radius in metres. */
	float ApplyPaintedDomeRenderState();
	/** One-shot audit of the dome material (unlit / two_sided / blend) + single-sided warning. */
	void AuditPaintedDomeMaterial(UMaterialInterface* Base, const TCHAR* Path);
	/** Emit one [E3][SKY] line when the resolved dome state changes. */
	void LogPaintedDomeState(int32 SkyMode, float RadiusM);

	/** turn 53: last resolved [E3][SKY] state key (no duplicate lines in the run log). */
	int32 LastSkyDomeLogKey = -1;
	/** turn 55 (P0 package): one-shot entry diagnostic for the painted sky dome. */
	bool bSkyDomeEntryLogged = false;
	/** turn 53: two_sided as audited on the dome base material (logged in [E3][SKY]). */
	bool bCloudDomeTwoSided = false;
	/**
	 * turn 55: horizon haze band, now in *dome elevation* (0 = horizon, 1 = zenith) because the
	 * rebuilt M_SkyCumulus derives elevation from WorldPosition.z / DomeRadiusCm instead of the
	 * equirect V of the old painted plate (old UV values were 0.46 / 0.52).
	 */
	float PaintedDomeFadeStart = -0.020f;  // dome elevation: haze only owns the last half degree
	float PaintedDomeFadeEnd = 0.005f;     // ~+0.3 deg: the gradient itself owns the horizon from here
	bool LoadLutPreset(const FString& Preset);

	/** S45：远景平板是否已因「地形 LOD 场接管地平线」被隐藏（日志只打一次）。 */
	bool bFarGroundSuppressed = false;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> GroundMaterial;

	/**
	 * S21：HDRI 天空 cubemap 资产路径（导入后的 UTextureCube）。为空 = 不用 HDRI，
	 * 退回 S10.1 的 SkyLight 实时捕获；产物在 Content/Art/Lighting/HDRI 下，
	 * 与 S20.1 资源库的 Content/Realistic 分开（见 game/19 R-19-4）。
	 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Lighting|HDRI")
	FString HdriAssetPath;

	/** 实际加载成功的 HDRI cubemap（SkyLight SLS_SpecifiedCubemap 的输入）。 */
	UPROPERTY(Transient)
	TObjectPtr<UTextureCube> HdriCubemap;

	FVector SceneFocus = FVector::ZeroVector;
	float SceneSpanCm = 2000.0f;
	/**
	 * R7：雾层随视点高度的衰减倍数（1 = 全密度，0.18 = 1.5 km 以上最淡）。
	 * 由 AFactorySceneLighting::Tick 每帧算好；密度/不透明度的唯一写入点在 UpdateLighting 里。
	 */
	float FogAltitudeFade = 1.0f;
	bool bSetupDone = false;
	bool bReflectionRuntimeAllowed = false;
	int32 DisabledDuplicateLights = 0;
	int32 ReflectionRefreshes = 0;
	/** 前几秒多刷几次反射球：场景是程序化搭的，第一次捕获时机器可能还没生成。 */
	float AutoRefreshCountdown = 0.0f;
	int32 AutoRefreshesLeft = 0;
	/** S10.7：首次捕获完成后打一条稳态日志（含 unbuilt 计数），用于验收不再出现重建警告。 */
	bool bReflectionStatusLogged = false;

	/** 昼夜：上一帧套用的时刻（-1 = 还没套过；world.look / world.daynight 后会强制重套）。 */
	float LastAppliedHours = -1.0f;
	float LastAppliedNightFactor = 0.0f;
	/** turn 55：本帧太阳高度角（度）。天穹是不受光的 unlit 材质，靠它把「低太阳 = 暗天空」推给材质。 */
	float LastAppliedSunElevationDeg = 0.0f;
	float LastSunIntensity = 0.0f;
	float LastSkyIntensity = 0.0f;
	float LastFogDensity = 0.0f;
	/** E2d：本帧套用的 twilight 权重与它带来的额外曝光（DescribeTimeOfDay / 日志用）。 */
	float LastAppliedTwilight = 0.0f;
	float LastAppliedTwilightExposure = 0.0f;
	FString LastPhaseName;
};

/**
 * S33：光照档位（全局光照 + 反射 + 阴影）的运行时切换。
 *
 * 三档：
 *   Off   = S30 定稿的 HDRI 直光 + CSM 阴影 + SSR（旧观感，无 Lumen / 无 VSM / 无光追）；
 *   Lumen = Lumen GI + Lumen 反射（软件光追 / mesh SDF）+ 虚拟阴影；
 *   RTGI  = Lumen GI + Lumen 反射（硬件光追 DXR）+ 虚拟阴影。
 *
 * UE 5.8 的键名与可切换性（核对自引擎源码）：
 *   r.DynamicGlobalIlluminationMethod / r.ReflectionMethod  ECVF_RenderThreadSafe → 可即时切；
 *   r.Lumen.HardwareRayTracing / r.Shadow.Virtual.Enable     可即时切（带 proxy/RT 状态重建）；
 *   r.RayTracing（=项目设置「Support Hardware Ray Tracing」）ECVF_ReadOnly →
 *   只能在 DefaultEngine.ini / 进程启动时设置，运行中不可改（所以三档切换不依赖它）。
 *   5.8 没有 r.RayTracing.Enable 这个键（任务书中给的旧写法，实际以 r.RayTracing 为准）。
 *   注意：这几个 cvar 启动时由 ConsoleManager 以 ECVF_SetByProjectSetting 写入，
 *   运行时切换必须用 ECVF_SetByCode（优先级更高），否则会被静默拒绝。
 *
 * 回退：请求 RTGI 但 GPU/驱动/RHI/项目设置任一不满足 → 自动回退 Lumen（软件光追）；
 * Lumen 也不可用 → 回退 Off。回退会写 Warning 日志并在 HUD 弹 toast。
 */
namespace FactoryGI
{
	enum ETier : int32
	{
		Off = 0,
		Lumen = 1,
		RTGI = 2,
		TierCount = 3,
	};

	FACTORYGAME_API FString TierName(int32 Tier);
	FACTORYGAME_API FString TierDescription(int32 Tier);

	/** 硬件光追是否真的可用（D3D12 + SM6 + RHI 支持 DXR + r.RayTracing=1）。 */
	FACTORYGAME_API bool IsHardwareRayTracingAvailable();
	/** Lumen 软件光追是否可用（SM5+ 且项目开启 mesh distance fields）。 */
	FACTORYGAME_API bool IsLumenAvailable();
	/** 一行能力摘要（RHI/特性等级/显卡/RHI-RT/项目 RT/DF），日志与 selfcheck 用。 */
	FACTORYGAME_API FString GetAvailabilityLine();
	/** 硬件光追不可用的最短原因（空 = 可用）。 */
	FACTORYGAME_API FString GetHardwareRayTracingBlocker();

	/** 当前生效档位 / 请求档位（回退时不同）。-1 = 还没应用过。 */
	FACTORYGAME_API int32 GetActiveTier();
	FACTORYGAME_API int32 GetRequestedTier();
	FACTORYGAME_API bool IsFallbackActive();
	FACTORYGAME_API const FString& GetFallbackReason();

	/** 一行 cvar 现状（r.DynamicGlobalIlluminationMethod / r.ReflectionMethod / ...）。 */
	FACTORYGAME_API FString GetCVarLine();

	/**
	 * 应用档位：请求 → 实际（不可用自动回退），写 cvar、打日志、可选 HUD toast。
	 * 返回实际生效档位。World 可为 null（无 HUD 通知，例如 commandlet / 无 Pawn）。
	 */
	FACTORYGAME_API int32 ApplyTier(int32 RequestedTier, UWorld* World, bool bNotify,
	                               FString* OutDetail = nullptr);
} // namespace FactoryGI
