// FactoryAudio - S31 runtime audio subsystem implementation.
#include "FactoryAudio.h"

#include "Components/AudioComponent.h"
#include "AudioDevice.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundClass.h"
#include "Sound/SoundMix.h"
#include "Sound/SoundSubmix.h"
#include "Sound/SoundWave.h"
#include "Stats/Stats.h"
#include "SubmixEffects/AudioMixerSubmixEffectDynamicsProcessor.h"

DEFINE_LOG_CATEGORY_STATIC(LogFactoryAudio, Log, All);

namespace
{
constexpr float MachineRadiusCm = 4000.0f;
constexpr float AmbientFadeSeconds = 1.5f;
constexpr float LayerFadeSeconds = 0.45f;
constexpr float PipeFadeSeconds = 0.8f;
constexpr float AmbientVolume = 0.55f;
constexpr float MachineLayerVolume[3] = {0.55f, 0.42f, 0.32f};
constexpr float MachineTierGain[4] = {0.0f, 0.80f, 0.92f, 1.0f};
constexpr float MachineUpdateDistanceCm = 300.0f;
constexpr float PipeUpdateDistanceCm = 250.0f;

USoundClass* MakeClass(UObject* Outer, const TCHAR* Name, USoundClass* Parent)
{
	USoundClass* Class = NewObject<USoundClass>(Outer, Name);
	if (Class != nullptr)
	{
		Class->Properties.Volume = 1.0f;
		Class->ParentClass = Parent;
		if (Parent != nullptr)
		{
			Parent->ChildClasses.Add(Class);
		}
	}
	return Class;
}

USubmixEffectDynamicsProcessorPreset* MakeDynamics(
    UObject* Outer, const TCHAR* Name, ESubmixEffectDynamicsProcessorType Type, float ThresholdDb,
    float Ratio, float AttackMsec, float ReleaseMsec, float KneeDb, float LookAheadMsec)
{
	USubmixEffectDynamicsProcessorPreset* Preset =
	    NewObject<USubmixEffectDynamicsProcessorPreset>(Outer, Name);
	if (Preset == nullptr)
	{
		return nullptr;
	}
	FSubmixEffectDynamicsProcessorSettings Settings;
	Settings.DynamicsProcessorType = Type;
	Settings.PeakMode = ESubmixEffectDynamicsPeakMode::Peak;
	Settings.LinkMode = ESubmixEffectDynamicsChannelLinkMode::Average;
	Settings.ThresholdDb = ThresholdDb;
	Settings.Ratio = Ratio;
	Settings.AttackTimeMsec = AttackMsec;
	Settings.ReleaseTimeMsec = ReleaseMsec;
	Settings.KneeBandwidthDb = KneeDb;
	Settings.LookAheadMsec = LookAheadMsec;
	Settings.bAnalogMode = false;
	Settings.bBypass = false;
	Preset->SetSettings(Settings);
	return Preset;
}

/** Start a looping component (if stopped) or retarget its gain while it plays. */
void StartOrFade(UAudioComponent* Component, float Gain, float Seconds)
{
	if (Component == nullptr)
	{
		return;
	}
	const float Target = FMath::Max(Gain, 0.0f);
	if (!Component->IsPlaying())
	{
		Component->FadeIn(Seconds, Target);
	}
	else
	{
		Component->AdjustVolume(Seconds, Target);
	}
}
} // namespace

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------
UFactoryAudioSubsystem::UFactoryAudioSubsystem()
{
	AmbientComponents.SetNum(2);
	MachineComponents.SetNum(3);
	CurrentAmbientKey = TEXT("none");
}

bool UFactoryAudioSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UFactoryAudioSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	UE_LOG(LogFactoryAudio, Display, TEXT("AUDIO: subsystem initialized (S31)"));
}

void UFactoryAudioSubsystem::Deinitialize()
{
	for (UAudioComponent* Component : AmbientComponents)
	{
		if (Component != nullptr)
		{
			Component->Stop();
		}
	}
	for (UAudioComponent* Component : MachineComponents)
	{
		if (Component != nullptr)
		{
			Component->Stop();
		}
	}
	if (PipeComponent != nullptr)
	{
		PipeComponent->Stop();
	}
	bRuntimeReady = false;
	Super::Deinitialize();
}

TStatId UFactoryAudioSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UFactoryAudioSubsystem, STATGROUP_Tickables);
}

UFactoryAudioSubsystem* UFactoryAudioSubsystem::Get(const UObject* WorldContextObject)
{
	if (WorldContextObject == nullptr)
	{
		return nullptr;
	}
	const UWorld* World = GEngine != nullptr
	                          ? GEngine->GetWorldFromContextObject(WorldContextObject,
	                                                               EGetWorldErrorMode::ReturnNull)
	                          : nullptr;
	return World != nullptr ? World->GetSubsystem<UFactoryAudioSubsystem>() : nullptr;
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
void UFactoryAudioSubsystem::SubmitFrame(const FFactoryAudioFrame& InFrame)
{
	Frame = InFrame;
	bHasFrame = true;
	EnsureRuntime();
}

void UFactoryAudioSubsystem::PlayUi(EFactoryUiSound Sound)
{
	EnsureRuntime();
	USoundWave* Wave = FindUiWave(Sound);
	const TCHAR* Key = TEXT("click");
	float Pitch = 1.0f;
	switch (Sound)
	{
	case EFactoryUiSound::Click:
		Key = TEXT("click");
		break;
	case EFactoryUiSound::Build:
		Key = TEXT("build");
		break;
	case EFactoryUiSound::Research:
		Key = TEXT("research");
		break;
	case EFactoryUiSound::Error:
		Key = TEXT("error");
		Pitch = 0.92f;
		break;
	}
	++UiPlayCount;
	if (Wave == nullptr || !bAudioDevice)
	{
		UE_LOG(LogFactoryAudio, Display, TEXT("AUDIO: ui=%s (no audio asset/device, event counted)"), Key);
		return;
	}
	UAudioComponent* Component = UGameplayStatics::SpawnSound2D(
	    this, Wave, 1.0f, Pitch, 0.0f, nullptr, /*bPersistAcrossLevelTransition=*/false,
	    /*bAutoDestroy=*/true);
	if (Component == nullptr)
	{
		bAudioDevice = false;
		UE_LOG(LogFactoryAudio, Display, TEXT("AUDIO: ui=%s (audio device unavailable)"), Key);
		return;
	}
	UE_LOG(LogFactoryAudio, Display, TEXT("AUDIO: ui=%s asset=%s"), Key, *Wave->GetName());
}

// ---------------------------------------------------------------------------
// Runtime construction
// ---------------------------------------------------------------------------
void UFactoryAudioSubsystem::EnsureRuntime()
{
	if (bRuntimeReady)
	{
		return;
	}
	bRuntimeReady = true;
	BuildMix();
	LoadWaves();
	UE_LOG(LogFactoryAudio, Display,
	       TEXT("AUDIO: runtime ready waves=%d/11 classes=4 submixes=4 mix=%s"),
	       (AmbientForest ? 1 : 0) + (AmbientPlains ? 1 : 0) + (AmbientDesert ? 1 : 0) +
	           (MachineLow ? 1 : 0) + (MachineMid ? 1 : 0) + (MachineHigh ? 1 : 0) +
	           (UiClick ? 1 : 0) + (UiBuild ? 1 : 0) + (UiResearch ? 1 : 0) + (UiError ? 1 : 0) +
	           (PipeFlowWave ? 1 : 0),
	       SoundMix != nullptr ? TEXT("S31_SoundMix") : TEXT("none"));
}

void UFactoryAudioSubsystem::BuildMix()
{
	// --- Sound classes: 1 root + 3 category children (S22's four volumes map here).
	ClassMaster = MakeClass(this, TEXT("S31_Class_Master"), nullptr);
	ClassAmbient = MakeClass(this, TEXT("S31_Class_Ambient"), ClassMaster);
	ClassMachine = MakeClass(this, TEXT("S31_Class_Machine"), ClassMaster);
	ClassUI = MakeClass(this, TEXT("S31_Class_UI"), ClassMaster);

	// Runtime-created UObjects are not in the audio device's sound class cache:
	// without registration every source logs "Unable to find sound class
	// properties" and the S22 sound mix overrides do nothing. Register them
	// explicitly (RegisterSoundClass dispatches to the audio thread).
	// -nosound has no audio device manager at all: FAudioDevice::GetMainAudioDevice()
	// dereferences it, so guard both the engine and the device manager.
	if (GEngine != nullptr && GEngine->GetAudioDeviceManager() != nullptr)
	{
		FAudioDeviceHandle AudioDevice = GEngine->GetMainAudioDevice();
		if (AudioDevice.IsValid())
		{
			AudioDevice->RegisterSoundClass(ClassMaster);
			AudioDevice->RegisterSoundClass(ClassAmbient);
			AudioDevice->RegisterSoundClass(ClassMachine);
			AudioDevice->RegisterSoundClass(ClassUI);
		}
	}

	// --- Submixes: category compressors feed one master limiter.
	SubmixMaster = NewObject<USoundSubmix>(this, TEXT("S31_Submix_Master"));
	SubmixAmbient = NewObject<USoundSubmix>(this, TEXT("S31_Submix_Ambient"));
	SubmixMachine = NewObject<USoundSubmix>(this, TEXT("S31_Submix_Machine"));
	SubmixUI = NewObject<USoundSubmix>(this, TEXT("S31_Submix_UI"));

	if (SubmixMaster != nullptr)
	{
		if (USubmixEffectDynamicsProcessorPreset* Limiter = MakeDynamics(
		        this, TEXT("S31_MasterLimiter"), ESubmixEffectDynamicsProcessorType::Limiter,
		        /*Threshold=*/-1.0f, /*Ratio=*/20.0f, /*Attack=*/1.0f, /*Release=*/80.0f,
		        /*Knee=*/0.0f, /*LookAhead=*/5.0f))
		{
			SubmixMaster->SubmixEffectChain.Add(Limiter);
		}
	}
	if (SubmixAmbient != nullptr)
	{
		if (USubmixEffectDynamicsProcessorPreset* Comp = MakeDynamics(
		        this, TEXT("S31_AmbientCompressor"),
		        ESubmixEffectDynamicsProcessorType::Compressor, /*Threshold=*/-18.0f,
		        /*Ratio=*/3.0f, /*Attack=*/15.0f, /*Release=*/250.0f, /*Knee=*/6.0f,
		        /*LookAhead=*/3.0f))
		{
			SubmixAmbient->SubmixEffectChain.Add(Comp);
		}
		SubmixAmbient->SetParentSubmix(SubmixMaster, /*bModifyAssets=*/false);
	}
	if (SubmixMachine != nullptr)
	{
		if (USubmixEffectDynamicsProcessorPreset* Comp = MakeDynamics(
		        this, TEXT("S31_MachineCompressor"),
		        ESubmixEffectDynamicsProcessorType::Compressor, /*Threshold=*/-16.0f,
		        /*Ratio=*/4.0f, /*Attack=*/10.0f, /*Release=*/120.0f, /*Knee=*/4.0f,
		        /*LookAhead=*/3.0f))
		{
			SubmixMachine->SubmixEffectChain.Add(Comp);
		}
		if (USubmixEffectDynamicsProcessorPreset* Limiter = MakeDynamics(
		        this, TEXT("S31_MachineLimiter"), ESubmixEffectDynamicsProcessorType::Limiter,
		        /*Threshold=*/-2.0f, /*Ratio=*/20.0f, /*Attack=*/1.0f, /*Release=*/60.0f,
		        /*Knee=*/0.0f, /*LookAhead=*/5.0f))
		{
			SubmixMachine->SubmixEffectChain.Add(Limiter);
		}
		SubmixMachine->SetParentSubmix(SubmixMaster, /*bModifyAssets=*/false);
	}
	if (SubmixUI != nullptr)
	{
		if (USubmixEffectDynamicsProcessorPreset* Limiter = MakeDynamics(
		        this, TEXT("S31_UILimiter"), ESubmixEffectDynamicsProcessorType::Limiter,
		        /*Threshold=*/-1.0f, /*Ratio=*/20.0f, /*Attack=*/1.0f, /*Release=*/40.0f,
		        /*Knee=*/0.0f, /*LookAhead=*/2.0f))
		{
			SubmixUI->SubmixEffectChain.Add(Limiter);
		}
		SubmixUI->SetParentSubmix(SubmixMaster, /*bModifyAssets=*/false);
	}

	SoundMix = NewObject<USoundMix>(this, TEXT("S31_SoundMix"));

	// --- 3D attenuation: engine does the distance decay, the subsystem decides layers.
	MachineAttenuation = NewObject<USoundAttenuation>(this, TEXT("S31_Attenuation_Machine"));
	if (MachineAttenuation != nullptr)
	{
		FSoundAttenuationSettings& Settings = MachineAttenuation->Attenuation;
		Settings.bAttenuate = true;
		Settings.bSpatialize = true;
		Settings.bApplyNormalizationToStereoSounds = true;
		Settings.AttenuationShape = EAttenuationShape::Sphere;
		Settings.AttenuationShapeExtents = FVector(250.0f, 0.0f, 0.0f);
		Settings.FalloffDistance = MachineRadiusCm + 1500.0f;
		Settings.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
		Settings.dBAttenuationAtMax = -60.0f;
	}
	PipeAttenuation = NewObject<USoundAttenuation>(this, TEXT("S31_Attenuation_Pipe"));
	if (PipeAttenuation != nullptr)
	{
		FSoundAttenuationSettings& Settings = PipeAttenuation->Attenuation;
		Settings.bAttenuate = true;
		Settings.bSpatialize = true;
		Settings.bApplyNormalizationToStereoSounds = true;
		Settings.AttenuationShape = EAttenuationShape::Sphere;
		Settings.AttenuationShapeExtents = FVector(150.0f, 0.0f, 0.0f);
		Settings.FalloffDistance = 3000.0f;
		Settings.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
		Settings.dBAttenuationAtMax = -60.0f;
	}

	UE_LOG(LogFactoryAudio, Display,
	       TEXT("AUDIO: submix ready master=limiter(-1.0dB 20:1 80ms) ambient=comp(-18dB 3:1) "
	            "machine=comp(-16dB 4:1)+limiter(-2dB) ui=limiter(-1dB)"));
}

void UFactoryAudioSubsystem::LoadWaves()
{
	if (bWavesLoaded)
	{
		return;
	}
	bWavesLoaded = true;

	auto LoadWave = [this](const TCHAR* Path, EFactoryAudioCategory Category,
	                       bool bLoop) -> USoundWave*
	{
		USoundWave* Wave = LoadObject<USoundWave>(nullptr, Path);
		if (Wave == nullptr)
		{
			UE_LOG(LogFactoryAudio, Error, TEXT("AUDIO: missing wave asset %s"), Path);
			return nullptr;
		}
		Wave->SoundClassObject = FindClass(Category);
		Wave->SoundSubmixObject = FindSubmix(Category);
		Wave->bLooping = bLoop ? 1 : 0;
		return Wave;
	};

	AmbientForest = LoadWave(TEXT("/Game/Audio/Ambience/S_Ambient_Forest.S_Ambient_Forest"),
	                         EFactoryAudioCategory::Ambient, true);
	AmbientPlains = LoadWave(TEXT("/Game/Audio/Ambience/S_Ambient_Plains.S_Ambient_Plains"),
	                         EFactoryAudioCategory::Ambient, true);
	AmbientDesert = LoadWave(TEXT("/Game/Audio/Ambience/S_Ambient_Desert.S_Ambient_Desert"),
	                         EFactoryAudioCategory::Ambient, true);
	MachineLow = LoadWave(TEXT("/Game/Audio/Machines/S_Machine_Low.S_Machine_Low"),
	                      EFactoryAudioCategory::Machine, true);
	MachineMid = LoadWave(TEXT("/Game/Audio/Machines/S_Machine_Mid.S_Machine_Mid"),
	                      EFactoryAudioCategory::Machine, true);
	MachineHigh = LoadWave(TEXT("/Game/Audio/Machines/S_Machine_High.S_Machine_High"),
	                       EFactoryAudioCategory::Machine, true);
	UiClick = LoadWave(TEXT("/Game/Audio/UI/S_UI_Click.S_UI_Click"), EFactoryAudioCategory::UI, false);
	UiBuild = LoadWave(TEXT("/Game/Audio/UI/S_UI_Build.S_UI_Build"), EFactoryAudioCategory::UI, false);
	UiResearch = LoadWave(TEXT("/Game/Audio/UI/S_UI_Research.S_UI_Research"),
	                      EFactoryAudioCategory::UI, false);
	UiError = LoadWave(TEXT("/Game/Audio/UI/S_UI_Error.S_UI_Error"), EFactoryAudioCategory::UI, false);
	PipeFlowWave = LoadWave(TEXT("/Game/Audio/Pipes/S_Pipe_Flow.S_Pipe_Flow"),
	                        EFactoryAudioCategory::Machine, true);
}

USoundClass* UFactoryAudioSubsystem::FindClass(EFactoryAudioCategory Category) const
{
	switch (Category)
	{
	case EFactoryAudioCategory::Master:
		return ClassMaster;
	case EFactoryAudioCategory::Ambient:
		return ClassAmbient;
	case EFactoryAudioCategory::Machine:
		return ClassMachine;
	case EFactoryAudioCategory::UI:
		return ClassUI;
	}
	return nullptr;
}

USoundSubmix* UFactoryAudioSubsystem::FindSubmix(EFactoryAudioCategory Category) const
{
	switch (Category)
	{
	case EFactoryAudioCategory::Master:
		return SubmixMaster;
	case EFactoryAudioCategory::Ambient:
		return SubmixAmbient;
	case EFactoryAudioCategory::Machine:
		return SubmixMachine;
	case EFactoryAudioCategory::UI:
		return SubmixUI;
	}
	return nullptr;
}

// ---------------------------------------------------------------------------
// Per-frame mix / playback state
// ---------------------------------------------------------------------------
void UFactoryAudioSubsystem::ApplyGainsFromFrame()
{
	const bool bChanged = Frame.MasterVolume != AppliedMaster ||
	                      Frame.AmbientVolume != AppliedAmbient ||
	                      Frame.MachineVolume != AppliedMachine || Frame.UIVolume != AppliedUI;
	if (!bChanged)
	{
		return;
	}
	AppliedMaster = Frame.MasterVolume;
	AppliedAmbient = Frame.AmbientVolume;
	AppliedMachine = Frame.MachineVolume;
	AppliedUI = Frame.UIVolume;

	const float MasterGain = FMath::Clamp(Frame.MasterVolume / 100.0f, 0.0f, 1.0f);
	const float AmbientGain = FMath::Clamp(Frame.AmbientVolume / 100.0f, 0.0f, 1.0f);
	const float MachineGain = FMath::Clamp(Frame.MachineVolume / 100.0f, 0.0f, 1.0f);
	const float UIGain = FMath::Clamp(Frame.UIVolume / 100.0f, 0.0f, 1.0f);

	if (SoundMix != nullptr)
	{
		auto Apply = [this](USoundClass* Class, float Gain)
		{
			if (Class != nullptr)
			{
				UGameplayStatics::SetSoundMixClassOverride(this, SoundMix, Class, Gain, 1.0f, 0.08f,
				                                         /*bApplyToChildren=*/true);
			}
		};
		Apply(ClassMaster, MasterGain);
		Apply(ClassAmbient, AmbientGain);
		Apply(ClassMachine, MachineGain);
		Apply(ClassUI, UIGain);
		if (!bMixPushed)
		{
			UGameplayStatics::PushSoundMixModifier(this, SoundMix);
			bMixPushed = true;
		}
	}
	UE_LOG(LogFactoryAudio, Display,
	       TEXT("AUDIO: mix applied master=%.2f ambient=%.2f machine=%.2f ui=%.2f (S22 settings, "
	            "realtime)"),
	       MasterGain, AmbientGain, MachineGain, UIGain);
}

FString UFactoryAudioSubsystem::AmbientKeyForBiome(const FString& BiomeKey)
{
	if (BiomeKey == TEXT("forest"))
	{
		return TEXT("forest");
	}
	if (BiomeKey == TEXT("desert") || BiomeKey == TEXT("volcano") || BiomeKey == TEXT("alpine"))
	{
		return TEXT("desert");
	}
	// 湖泊/海洋等水体沿用平原的安静环境音（无专门水面音源）。
	return TEXT("plains");
}

USoundWave* UFactoryAudioSubsystem::FindAmbientWave(const FString& BiomeKey) const
{
	if (BiomeKey == TEXT("forest"))
	{
		return AmbientForest;
	}
	if (BiomeKey == TEXT("desert"))
	{
		return AmbientDesert;
	}
	return AmbientPlains;
}

USoundWave* UFactoryAudioSubsystem::FindUiWave(EFactoryUiSound Sound) const
{
	switch (Sound)
	{
	case EFactoryUiSound::Click:
		return UiClick;
	case EFactoryUiSound::Build:
		return UiBuild;
	case EFactoryUiSound::Research:
		return UiResearch;
	case EFactoryUiSound::Error:
		return UiError;
	}
	return nullptr;
}

void UFactoryAudioSubsystem::UpdateAmbient()
{
	const FString SourceBiome = bTestBiomeValid ? TestBiome : Frame.Biome;
	FString Target = AmbientKeyForBiome(SourceBiome);
	if (FindAmbientWave(Target) == nullptr)
	{
		Target = TEXT("plains");
	}
	if (Target == CurrentAmbientKey)
	{
		return;
	}

	USoundWave* Wave = FindAmbientWave(Target);
	if (Wave == nullptr)
	{
		return;
	}

	// Crossfade: the previous slot fades out while the other slot fades in.
	const int32 NextSlot = 1 - CurrentAmbientSlot;
	if (AmbientComponents.IsValidIndex(CurrentAmbientSlot) &&
	    AmbientComponents[CurrentAmbientSlot] != nullptr)
	{
		AmbientComponents[CurrentAmbientSlot]->FadeOut(AmbientFadeSeconds, 0.0f);
	}
	if (AmbientComponents.IsValidIndex(NextSlot) && AmbientComponents[NextSlot] != nullptr)
	{
		AmbientComponents[NextSlot]->Stop();
	}

	UAudioComponent* Component = UGameplayStatics::SpawnSound2D(
	    this, Wave, 1.0f, 1.0f, 0.0f, nullptr, /*bPersistAcrossLevelTransition=*/false,
	    /*bAutoDestroy=*/false);
	if (Component != nullptr)
	{
		Component->FadeIn(AmbientFadeSeconds, AmbientVolume);
	}
	else
	{
		bAudioDevice = false;
	}
	if (AmbientComponents.IsValidIndex(NextSlot))
	{
		AmbientComponents[NextSlot] = Component;
	}
	CurrentAmbientSlot = NextSlot;
	CurrentAmbientKey = Target;
	LastAmbientSwitchSeconds = GetWorld() != nullptr ? GetWorld()->GetTimeSeconds() : 0.0f;

	UE_LOG(LogFactoryAudio, Display,
	       TEXT("AUDIO: ambient=%s biome=%s layers=%d fade=%.1fs (device=%d)"), *CurrentAmbientKey,
	       *SourceBiome, GetActiveMachineLayers(), AmbientFadeSeconds, bAudioDevice ? 1 : 0);
}

void UFactoryAudioSubsystem::UpdateMachines()
{
	const int32 Nearby = bTestMachineCountValid ? TestMachineCount : Frame.NearbyMachines;
	const int32 Layers = ResolveMachineLayers(Nearby);
	const FVector Location = Frame.NearestMachineLocation;

	if (Layers != CurrentMachineTier)
	{
		const float TierGain = MachineTierGain[Layers];
		USoundWave* Waves[3] = {MachineLow, MachineMid, MachineHigh};
		for (int32 Index = 0; Index < 3; ++Index)
		{
			UAudioComponent* Component = MachineComponents[Index];
			if (Index < Layers)
			{
				const float Gain = MachineLayerVolume[Index] * TierGain;
				if (Component == nullptr)
				{
					Component = UGameplayStatics::SpawnSoundAtLocation(
					    this, Waves[Index], Location, FRotator::ZeroRotator, 1.0f, 1.0f, 0.0f,
					    MachineAttenuation, nullptr, /*bAutoDestroy=*/false);
					MachineComponents[Index] = Component;
					if (Component == nullptr)
					{
						bAudioDevice = false;
					}
				}
				StartOrFade(Component, Gain, LayerFadeSeconds);
			}
			else if (Component != nullptr)
			{
				Component->FadeOut(LayerFadeSeconds, 0.0f);
			}
		}
		LastMachineLocation = Location;
		CurrentMachineTier = Layers;

		UE_LOG(LogFactoryAudio, Display,
		       TEXT("AUDIO: machines nearby=%d tier=%s layers=%d gain=%.2f nearest=%.0fcm "
		            "volume=%d%%"),
		       Nearby, *MachineTierLabel(Nearby), Layers, TierGain, Frame.NearestMachineDistanceCm,
		       Frame.MachineVolume);
	}
	else if (Layers > 0 && FVector::DistSquared(Location, LastMachineLocation) >
	                           FMath::Square(MachineUpdateDistanceCm))
	{
		for (int32 Index = 0; Index < Layers; ++Index)
		{
			if (MachineComponents[Index] != nullptr)
			{
				MachineComponents[Index]->SetWorldLocation(Location);
			}
		}
		LastMachineLocation = Location;
	}
}

void UFactoryAudioSubsystem::UpdatePipe()
{
	const float Flow = FMath::Clamp(bTestFlowValid ? TestFlow : Frame.PipeFlow01, 0.0f, 1.0f);
	const float Gain = Flow <= 0.01f ? 0.0f : 0.08f + 0.62f * Flow;
	const bool bChanged = FMath::Abs(Gain - CurrentPipeGain) > 0.03f;
	if (!bChanged && !(Gain > 0.0f && PipeComponent == nullptr))
	{
		return;
	}
	CurrentPipeGain = Gain;

	if (Gain > 0.0f)
	{
		if (PipeComponent == nullptr && PipeFlowWave != nullptr)
		{
			PipeComponent = UGameplayStatics::SpawnSoundAtLocation(
			    this, PipeFlowWave, Frame.NearestPipeLocation, FRotator::ZeroRotator, 1.0f, 1.0f,
			    0.0f, PipeAttenuation, nullptr, /*bAutoDestroy=*/false);
			if (PipeComponent == nullptr)
			{
				bAudioDevice = false;
			}
			LastPipeLocation = Frame.NearestPipeLocation;
		}
		if (PipeComponent != nullptr)
		{
			if (bTestFlowValid == false &&
			    FVector::DistSquared(Frame.NearestPipeLocation, LastPipeLocation) >
			        FMath::Square(PipeUpdateDistanceCm))
			{
				PipeComponent->SetWorldLocation(Frame.NearestPipeLocation);
				LastPipeLocation = Frame.NearestPipeLocation;
			}
			StartOrFade(PipeComponent, Gain, PipeFadeSeconds);
		}
	}
	else if (PipeComponent != nullptr)
	{
		PipeComponent->FadeOut(PipeFadeSeconds, 0.0f);
	}

	UE_LOG(LogFactoryAudio, Display,
	       TEXT("AUDIO: pipe flow=%.2f gain=%.2f nearest=%.0fcm volume=%d%%"), Flow, Gain,
	       Frame.NearestPipeDistanceCm, Frame.MachineVolume);
}

// ---------------------------------------------------------------------------
// Tick / status
// ---------------------------------------------------------------------------
void UFactoryAudioSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	EnsureRuntime();
	if (!bHasFrame)
	{
		return;
	}

	ApplyGainsFromFrame();
	UpdateAmbient();
	UpdateMachines();
	UpdatePipe();

	SecondsSinceStatusLog += DeltaTime;
	if (SecondsSinceStatusLog >= 2.0f)
	{
		SecondsSinceStatusLog = 0.0f;
		LogStatus(TEXT("periodic"));
	}
}

void UFactoryAudioSubsystem::LogStatus(const TCHAR* Reason)
{
	UE_LOG(LogFactoryAudio, Display, TEXT("%s (%s)"), *DescribeState(), Reason);
}

FString UFactoryAudioSubsystem::DescribeState() const
{
	const int32 Nearby = bTestMachineCountValid ? TestMachineCount : Frame.NearbyMachines;
	return FString::Printf(
	    TEXT("AUDIO: ambient=%s layers=%d master=%.2f nearby=%d tier=%s pipe=%.2f biome=%s "
	         "device=%d ui=%d"),
	    CurrentAmbientKey.IsEmpty() ? TEXT("none") : *CurrentAmbientKey, GetActiveMachineLayers(),
	    Frame.MasterVolume / 100.0f, Nearby, *MachineTierLabel(Nearby), CurrentPipeGain,
	    *Frame.Biome, bAudioDevice ? 1 : 0, UiPlayCount);
}

int32 UFactoryAudioSubsystem::GetActiveMachineLayers() const
{
	return FMath::Max(CurrentMachineTier, 0);
}

int32 UFactoryAudioSubsystem::ResolveMachineLayers(int32 NearbyMachines)
{
	if (NearbyMachines <= 0)
	{
		return 0;
	}
	if (NearbyMachines <= 5)
	{
		return 1;
	}
	if (NearbyMachines <= 20)
	{
		return 2;
	}
	return 3;
}

FString UFactoryAudioSubsystem::MachineTierLabel(int32 NearbyMachines)
{
	if (NearbyMachines <= 0)
	{
		return TEXT("none");
	}
	if (NearbyMachines <= 5)
	{
		return TEXT("1-5");
	}
	if (NearbyMachines <= 20)
	{
		return TEXT("6-20");
	}
	return TEXT("20+");
}

void UFactoryAudioSubsystem::SetTestBiomeOverride(const FString& Biome)
{
	bTestBiomeValid = true;
	TestBiome = Biome;
}

void UFactoryAudioSubsystem::ClearTestBiomeOverride()
{
	bTestBiomeValid = false;
}

void UFactoryAudioSubsystem::SetTestMachineCountOverride(int32 NearbyMachines)
{
	bTestMachineCountValid = true;
	TestMachineCount = FMath::Max(0, NearbyMachines);
}

void UFactoryAudioSubsystem::ClearTestMachineCountOverride()
{
	bTestMachineCountValid = false;
}

void UFactoryAudioSubsystem::SetTestFlowOverride(float Flow01)
{
	bTestFlowValid = true;
	TestFlow = FMath::Clamp(Flow01, 0.0f, 1.0f);
}

void UFactoryAudioSubsystem::ClearTestFlowOverride()
{
	bTestFlowValid = false;
}

// ---------------------------------------------------------------------------
// Facade (FactoryGame includes only this header)
// ---------------------------------------------------------------------------
namespace FactoryAudio
{
void SubmitFrame(UWorld* World, const FFactoryAudioFrame& InFrame)
{
	if (UFactoryAudioSubsystem* Subsystem = UFactoryAudioSubsystem::Get(World))
	{
		Subsystem->SubmitFrame(InFrame);
	}
}

void PlayUi(UWorld* World, EFactoryUiSound Sound)
{
	if (UFactoryAudioSubsystem* Subsystem = UFactoryAudioSubsystem::Get(World))
	{
		Subsystem->PlayUi(Sound);
	}
}

FString DescribeState(UWorld* World)
{
	if (UFactoryAudioSubsystem* Subsystem = UFactoryAudioSubsystem::Get(World))
	{
		return Subsystem->DescribeState();
	}
	return TEXT("AUDIO: unavailable");
}

bool IsReady(UWorld* World)
{
	UFactoryAudioSubsystem* Subsystem = UFactoryAudioSubsystem::Get(World);
	return Subsystem != nullptr && Subsystem->IsRuntimeReady();
}
} // namespace FactoryAudio

