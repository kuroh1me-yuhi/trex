// world - S31 audio glue: sample the simulation world for the audio subsystem.
//
// FactoryGame owns the data (player/terrain/sim world) and FactoryAudio owns the
// playback; this bridge builds a plain FFactoryAudioFrame so FactoryAudio does not
// need to depend on FactoryGame (which would create a module cycle).
#pragma once

#include "CoreMinimal.h"

namespace WorldAudio
{
/** Sample player position/biome/nearby machines/pipe flow and submit one frame. */
FACTORYGAME_API void Tick(UWorld* World);

/** Test viewpoint (world.audiotest): sample from a fixed location instead of the pawn. */
FACTORYGAME_API void SetTestView(const FVector& Location, int32 TileX, int32 TileY);
FACTORYGAME_API void ClearTestView();
FACTORYGAME_API bool HasTestView();

/** Current listener (test view if set, otherwise the local pawn). */
FACTORYGAME_API FVector GetListenerLocation(UWorld* World);

/** Last sampled nearby-machine count (for logs/tests). */
FACTORYGAME_API int32 GetLastNearbyMachines();
} // namespace WorldAudio
