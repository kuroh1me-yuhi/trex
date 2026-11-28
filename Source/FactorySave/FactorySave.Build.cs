// FactorySave - binary save format (AUR1), CRC, RLE, backups and version migration.
//
// S4 core lives under Core/ and is engine-independent; S5 only needs to include
// "FactorySave/Core/SaveFormat.h" (Reader/Writer/Migration) from the game module.
using System.IO;
using UnrealBuildTool;

public class FactorySave : ModuleRules
{
	public FactorySave(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		// Core/*.cpp keep file-local helpers in anonymous namespaces; compile them
		// as separate translation units instead of relying on a unity blob.
		bUseUnity = false;

		// Source root, so headers resolve as "FactorySave/Core/..." and
		// "FactorySim/Core/..." exactly like the CMake test build.
		PublicIncludePaths.Add(Path.Combine(ModuleDirectory, ".."));

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			// Core/SaveFormat.h includes FactorySim/Core/Sim/SimWorld.h.
			"FactorySim",
		});

		// BackupRotation.cpp includes <windows.h> with small includes.
		PrivateDefinitions.Add("NOMINMAX=1");
		PrivateDefinitions.Add("WIN32_LEAN_AND_MEAN=1");

		// NOTE for S5: the MSVC toolchain must compile this module as UTF-8
		// (/utf-8 or a BOM), because FactorySim/Core/Generated/DataTables.h
		// contains Chinese comments/names.
	}
}
