// FactoryTools - editor-only tooling: data validation, recipe import, benchmark levels.
using UnrealBuildTool;

public class FactoryTools : ModuleRules
{
	public FactoryTools(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"FactorySim",
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"UnrealEd",
			"Slate",
			"SlateCore",
		});
	}
}
