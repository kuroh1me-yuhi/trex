// world - Editor target. Same runtime modules as the Game target plus the editor-only
// FactoryTools module.
using UnrealBuildTool;

public class WorldEditorTarget : TargetRules
{
	public WorldEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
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
			"FactoryTools",
		});
	}
}
