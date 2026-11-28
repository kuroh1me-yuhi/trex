// FactoryGame - player, building, interaction, combat and camera (primary game module).
using System.IO;
using UnrealBuildTool;

public class FactoryGame : ModuleRules
{
	public FactoryGame(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		// Many FactoryS*Commands.cpp files define same-named local helpers (Check /
		// TakeScreenshot / PrintStatus / InjectKey ...) in anonymous namespaces. Unity
		// blobs are regrouped whenever a source file is added, which randomly puts two
		// such files in one blob and breaks the build with C2084/C2371 (S40b hit this).
		// Compiling per translation unit makes that class of collision impossible.
		bUseUnity = false;

		// Source root, so the engine-independent core headers resolve as
		// "FactorySim/Core/..." and "FactorySave/Core/..." exactly like the CMake
		// test build (same pattern as FactorySave.Build.cs). Public, because
		// FactoryTools/FactoryUI include the S5 adapter headers.
		PublicIncludePaths.Add(Path.Combine(ModuleDirectory, ".."));

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"UMG",
			"Slate",
			"SlateCore",
			"WorldCore",
			"FactorySim",
			"FactorySave",
			"FactoryUI",
			"FactoryAudio",
			// S12.5: UProceduralMeshComponent for the smooth terrain mesh.
			"ProceduralMeshComponent",
			// S33: RHI globals (GDynamicRHI / GRHIGlobals / GMaxRHIFeatureLevel) used by
			// FactoryGI's D3D12/SM6/DXR capability checks.
			"RHI",
		});
	}
}
