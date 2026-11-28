// FactoryUI - HUD, inventory, tech tree, map and machine panels (UMG).
using UnrealBuildTool;

public class FactoryUI : ModuleRules
{
	public FactoryUI(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"UMG",
			"Slate",
			"SlateCore",
			"FactorySim",
		});
	}
}
