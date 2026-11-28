// world - Game target. Skeleton only: nothing here has been compiled against UE yet
// (see game/12 分阶段执行计划.md, S5 is the first engine stage).
using UnrealBuildTool;

public class WorldTarget : TargetRules
{
	public WorldTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;

		ExtraModuleNames.AddRange(new string[]
		{
			"WorldCore",
			"FactorySim",
			"FactorySave",
			"FactoryUI",
			"FactoryAudio",
			"FactoryGame",
		});
	}
}
