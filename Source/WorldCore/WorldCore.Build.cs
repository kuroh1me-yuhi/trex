// WorldCore - chunk coordinates, seeds, terrain generation and ore distribution.
using UnrealBuildTool;

public class WorldCore : ModuleRules
{
	public WorldCore(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
		});
	}
}
