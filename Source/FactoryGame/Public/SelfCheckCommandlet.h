// world - S21 headless self check entry: -run=SelfCheck
//
// Usage (no GUI, no RHI needed):
//   D:\ue\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe E:\gameset\World.uproject ^
//     -run=SelfCheck -unattended -nullrhi -nosplash -log -abslog=build\s21-selfcheck.log
//
// Exit code: 0 = SELFCHECK: PASS (10/10), 1 = any failure (the failure list is
// printed with [S21][SELFCHECK] lines). This runs the same 10 checks as the
// in-game console command world.selfcheck, against a transient game world with
// a real PlayerController + possessed AFactoryCharacter (no Slate viewport).
#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"

#include "SelfCheckCommandlet.generated.h"

UCLASS()
class USelfCheckCommandlet : public UCommandlet
{
	GENERATED_UCLASS_BODY()

public:
	virtual int32 Main(const FString& Params) override;
};
