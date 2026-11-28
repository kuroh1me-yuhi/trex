// world - S21 preflight self check (world.selfcheck / -run=SelfCheck).
//
// Why this exists: S18 shipped a build whose logs were green and where the
// player could not move (UE 5.8 BaseInput.ini has no axis mappings). Automated
// checks had only verified "possessed" and "input mode". This module verifies
// the things a player actually needs, with evidence, before a package is built:
//
//   1 input mappings   2 possessed pawn on terrain   3 game/menu input mode
//   4 camera eye height + real mouse rotation delta  5 crosshair + 8 m ray
//   6 HUD 4 blocks     7 render pipeline (sun/sky/atmosphere/post/HDRI)
//   8 terrain mesh + collision   9 save -> load -> tick determinism
//  10 starter factory powered + pipe flow + item_instances=0
//
// The checks are read-only apart from: injecting one mouse pulse for #4,
// temporarily moving/restoring the pawn for #5, opening/closing the pause menu
// for #3, and writing/removing Saved/SaveGames/SelfCheck.aur1 for #9.
#pragma once

#include "CoreMinimal.h"

class UWorld;

namespace World::Game
{

struct FSelfCheckItem
{
	int32 Index = 0;
	FString Name;
	bool bPass = false;
	FString Evidence;
};

struct FSelfCheckReport
{
	TArray<FSelfCheckItem> Items;
	int32 PassCount = 0;
	int32 Total = 0;
	bool bPass = false;
	/** Multi-line "check n: reason" list; empty when bPass. */
	FString FailList;
	/** "SELFCHECK: PASS (10/10)" or "SELFCHECK: FAIL (8/10)". */
	FString Summary;
};

/**
 * Runs the 10 checks synchronously against World.
 *
 * Works in a live game world (packaged exe / editor -game) and in a manually
 * ticked transient game world (the -run=SelfCheck commandlet). No RHI needed.
 */
FSelfCheckReport RunWorldSelfCheck(UWorld* World);

/** Prints [S21][SELFCHECK] lines for every item + the summary. */
void LogWorldSelfCheck(const FSelfCheckReport& Report);

} // namespace World::Game
