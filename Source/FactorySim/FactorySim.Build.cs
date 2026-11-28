// FactorySim - fixed-step factory simulation (machines, belts, inserters, power grid).
// The engine-independent part lives under Core/ and must not include UE headers.
using UnrealBuildTool;

public class FactorySim : ModuleRules
{
	public FactorySim(ReadOnlyTargetRules Target) : base(Target)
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
