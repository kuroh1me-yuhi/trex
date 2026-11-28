// world - 设置数据与持久化。
//
// 历史：
//   S10.4 窗口模式 / 分辨率 / 画质档 / 主音量；
//   S19  视角速度（0.2–3.0×）与视角平滑（0–10）；
//   S22  按 Minecraft 的「选项」逻辑重做设置页：一个总页面、行式列表、滑块 /
//        开关 / 循环按钮，改动先应用到运行时（未保存），「完成」或 Esc 才落盘。
//
// 持久化：
//   - 窗口模式 + 分辨率 + VSync 同时走 UGameUserSettings（Saved/Config/<Platform>/
//     GameUserSettings.ini，与引擎自带键兼容）；
//   - 其余全部写 GGameUserSettingsIni 的 [/Script/FactoryGame.FactorySettings] 段，
//     重启后由 LoadAndApply 读回。
//
// S22 保存语义（Minecraft 式，不要改成「每改一项立刻写盘」）：
//   - OpenSettings 时：LoadSavedAndApply() 从磁盘读回已保存值并应用到运行时，
//     同时记录 baseline（已保存值）与 factory defaults（恢复默认的基准）；
//   - 拖动/切换控件：Preview(Edit) —— 只改运行时 + 内存，不写 ini，标记「未保存」；
//   - 完成 / Esc：Commit() —— 写 ini + UGameUserSettings，然后返回上一级；
//   - 恢复默认：只把当前分类改成 factory defaults，Preview，不保存；
//   - 重新打开：再次 LoadSavedAndApply()，所以显示的是已保存值而不是上次临时值。
//
// 画质档映射（低/中/高）：
//   r.ScreenPercentage / r.ShadowQuality / r.PostProcessAAQuality / r.BloomQuality。
// 光照（S33）：关 / Lumen / RTGI（硬件光追）三档，映射到
//   r.DynamicGlobalIlluminationMethod / r.ReflectionMethod / r.Lumen.HardwareRayTracing /
//   r.Shadow.Virtual.Enable（见 FactorySceneLighting.h 的 namespace FactoryGI）。
// 亮度：0–100 → r.TonemapperGamma（50 = 引擎默认；越低越暗、越高越亮）。
// 垂直同步：UGameUserSettings::SetVSyncEnabled + r.VSync。
// 主音量/环境音/机器音/UI 音：0–100 → 引擎 Sound Class 覆盖（Master/Music/SFX/Voice）。
//   S22 时工程还没有音频资产；四个值都持久化并接到对应 Sound Class，接上声音即生效。
//
// 旧键兼容：S18 的 MouseSensitivity（25–200 百分比整数）仍会被读取，缺 LookSpeed 时
// 用它迁移成 0.25–2.0 的倍率；写入时继续镜像一份（截断到 25–200）给旧工具看。
#pragma once

#include "CoreMinimal.h"

struct FACTORYGAME_API FFactorySettingsData
{
	/** 0 = 窗口，1 = 全屏。 */
	int32 WindowMode = 0;
	/** 0 = 1280×720，1 = 1600×900，2 = 1920×1080。 */
	int32 ResolutionIndex = 1;
	/** 0 = 低，1 = 中，2 = 高。 */
	int32 Quality = 2;
	/** 0–100。 */
	int32 MasterVolume = 80;
	/** S22：环境音 0–100（Music Sound Class）。 */
	int32 AmbientVolume = 100;
	/** S22：机器音 0–100（SFX Sound Class）。 */
	int32 MachineVolume = 100;
	/** S22：UI 音 0–100（Voice Sound Class）。 */
	int32 UIVolume = 100;
	/** S22：亮度 0–100，50 = 引擎默认。 */
	int32 Brightness = 50;
	/**
	 * S30：曝光补偿 0–100，50 = 默认 10.0 EV；映射到 AFactorySceneLighting::ExposureBias
	 * （7.0–13.0 EV）。与亮度（r.TonemapperGamma）一起覆盖「整体亮度 / 高光曝光」两档。
	 */
	int32 Exposure = 50;
	/**
	 * S33：光照档位 0 = 关（S30 HDRI 直光 + CSM + SSR）/ 1 = Lumen（软件光追）/
	 * 2 = RTGI（硬件光追 DXR）。持久化的是「请求」档位；GPU/驱动不支持硬件光追时
	 * 运行时自动回退 Lumen，请求值不变（换机器仍会尝试 RTGI）。
	 */
	int32 GIMode = 2;
	/** S22：垂直同步 0 = 关，1 = 开（默认关：保持 S19 30/60/120 fps 验收与性能门）。 */
	int32 VSync = 0;
	/** S22：反转 Y 0 = 关，1 = 开。 */
	int32 InvertY = 0;
	/** S22：语言 0 = 中文（简体），1 = English（占位，尚未翻译）。 */
	int32 Language = 0;
	/** S19：视角速度倍率（0.2–3.0，1.0 = 引擎基准 0.07°/count）。 */
	float LookSpeed = 1.0f;
	/** S19：视角平滑等级（0 = 关，1–10 越大越平滑，默认 4）。 */
	int32 LookSmoothing = 4;
	/** S18 旧键（仅迁移/镜像用）：鼠标灵敏度百分比 25–200。 */
	int32 MouseSensitivity = 100;
};

namespace FactorySettings
{
	/** S19 视角速度范围/步进/默认值（设置面板滑条与验收共用）。 */
	constexpr float LookSpeedMin = 0.2f;
	constexpr float LookSpeedMax = 3.0f;
	constexpr float LookSpeedStep = 0.1f;
	constexpr float LookSpeedDefault = 1.0f;

	/** S19 视角平滑范围/默认值；每级 6 ms 时间常数（0 = 关）。 */
	constexpr int32 LookSmoothingMin = 0;
	constexpr int32 LookSmoothingMax = 10;
	constexpr int32 LookSmoothingDefault = 4;
	constexpr float LookSmoothingMsPerLevel = 6.0f;

	/**
	 * S19：引擎鼠标轴基准灵敏度（度/计数），与 Config/DefaultInput.ini 的 AxisConfig 一致。
	 * 视角速度是它的倍率；AFactoryPlayerController::ApplyLookSettings 每次都会把它写回
	 * PlayerInput，保证 S18 遗留的绝对值灵敏度不会残留。
	 */
	constexpr float EngineMouseAxisSensitivity = 0.07f;

	/** 当前进程里的一份设置（首次访问时从 ini/UGameUserSettings 读）。 */
	FACTORYGAME_API const FFactorySettingsData& Get();

	/** S22：factory defaults（「恢复默认」的基准，不是打开设置时的当前值）。 */
	FACTORYGAME_API FFactorySettingsData Defaults();

	/**
	 * S22：把 Data 设为当前运行时值并立即应用（不写 ini）。
	 * 拖动滑条 / 切换档位 / 恢复默认都走这里，供「未保存」预览使用。
	 */
	FACTORYGAME_API void Preview(const FFactorySettingsData& Data, UObject* WorldContextObject);

	/** S22：把当前值写入 GameUserSettings.ini（完成 / Esc）。 */
	FACTORYGAME_API void Commit(UObject* WorldContextObject = nullptr);

	/** S22：重新从磁盘读回并应用；打开设置页时调用，丢弃未保存的临时值。 */
	FACTORYGAME_API void LoadSavedAndApply(UObject* WorldContextObject);

	/** 旧接口：设置并立刻应用 + 保存（窗口/分辨率/画质/音量）。 */
	FACTORYGAME_API void SetWindowMode(int32 InWindowMode);
	FACTORYGAME_API void SetFullscreen(bool bFullscreen);
	FACTORYGAME_API void SetResolutionIndex(int32 InIndex);
	FACTORYGAME_API void SetQuality(int32 InQuality);
	FACTORYGAME_API void SetMasterVolume(int32 InVolume);

	/** S19：视角速度倍率（0.2–3.0，按 0.1 量化）。旧接口：立刻应用 + 保存。 */
	FACTORYGAME_API void SetLookSpeed(float InSpeed, UObject* WorldContextObject = nullptr);
	/** S19：视角平滑等级（0–10）。旧接口：立刻应用 + 保存。 */
	FACTORYGAME_API void SetLookSmoothing(int32 InLevel, UObject* WorldContextObject = nullptr);
	/** S19：把当前视角速度/平滑套到本机 AFactoryPlayerController。 */
	FACTORYGAME_API void ApplyLook(UObject* WorldContextObject);

	/** S18 旧接口：百分比等价于 LookSpeed = 百分比/100（已废弃，内部转调 SetLookSpeed）。 */
	FACTORYGAME_API void SetMouseSensitivity(int32 InPercent, UObject* WorldContextObject = nullptr);

	/** 启动时把当前设置套到引擎/UGameUserSettings。 */
	FACTORYGAME_API void Apply(UObject* WorldContextObject);

	/** 保存到 Saved/Config/<Platform>/GameUserSettings.ini。 */
	FACTORYGAME_API void Save();

	/** 重新从 ini 读取（测试用），不应用。 */
	FACTORYGAME_API FFactorySettingsData ReloadFromDisk();

	FACTORYGAME_API FString WindowModeLabel(int32 InWindowMode);
	FACTORYGAME_API FString ResolutionLabel(int32 InIndex);
	FACTORYGAME_API FString QualityLabel(int32 InQuality);
	/** 旧接口：百分比文案（S18）。 */
	FACTORYGAME_API FString MouseSensitivityLabel(int32 InPercent);
	/** S19："1.0×" / "2.3×"。 */
	FACTORYGAME_API FString LookSpeedLabel(float InSpeed);
	/** S19："关" / "4 / 10"。 */
	FACTORYGAME_API FString LookSmoothingLabel(int32 InLevel);
	/** S22：0–100 的音量/亮度文案。 */
	FACTORYGAME_API FString PercentLabel(int32 InValue);
	/** S30：曝光 0–100 → EV 文本（"10.0 EV"）。 */
	FACTORYGAME_API FString ExposureLabel(int32 InValue);
	/** S30：0–100 → 曝光补偿 EV（50 = 10.0 EV，范围 7.0–13.0）。 */
	FACTORYGAME_API float ExposureEV(int32 InValue);
	/** S33："关" / "Lumen" / "RTGI（HWRT）"。 */
	FACTORYGAME_API FString GIModeLabel(int32 InMode);
	/** S22：开/关。 */
	FACTORYGAME_API FString OnOffLabel(int32 InValue);
	/** S22："中文（简体）" / "English（占位）"。 */
	FACTORYGAME_API FString LanguageLabel(int32 InLanguage);
	/** S19 摘要行（滑条数值也在里面）。 */
	FACTORYGAME_API FString LookSummaryLine();
	/** S10.4 旧摘要行（保留格式，菜单/旧测试仍打印）。 */
	FACTORYGAME_API FString SummaryLine();
	/** S22：包含全部字段的一行（日志/验收命令用）。 */
	FACTORYGAME_API FString FullSummaryLine();
	FACTORYGAME_API FString FormatFullLine(const FFactorySettingsData& Data);

	/**
	 * turn 52：当前 world.perf.preset（0 = 画质，1 = 平衡，2 = 性能）。
	 * 三档映射 GI / 反射 / 阴影 / 体积云 / 屏幕比例上限 / 纹理池 / 植被流送预算，
	 * 见 FactorySettings.cpp 的 PerfPresets 与 Tools/perf/README.md。
	 */
	FACTORYGAME_API int32 PerfPreset();
	/** 当前预设的一行现状（[PERF] preset=... 的内容，日志/验收命令用）。 */
	FACTORYGAME_API FString PerfSummaryLine();

	FACTORYGAME_API FIntPoint ResolutionSize(int32 InIndex);

	/** S19：把任意值量化到 0.1 步进并夹到 0.2/3.0（滑条与命令共用）。 */
	FACTORYGAME_API float QuantizeLookSpeed(float InSpeed);
} // namespace FactorySettings
