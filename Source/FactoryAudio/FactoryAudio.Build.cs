// FactoryAudio - ambience, machine and UI audio (S31: SoundWave + SoundClass/Submix).
using UnrealBuildTool;

public class FactoryAudio : ModuleRules
{
	public FactoryAudio(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
		});

		// S31: sub mix compressor/limiter presets (USubmixEffectDynamicsProcessorPreset)
		// live in the AudioMixer module; the runtime link is the engine mixer itself.
		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"AudioMixer",
		});
	}
}
