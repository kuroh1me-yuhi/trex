// world - SG1 随机星系：UE 接线（每个 World 一份的状态子系统）。
//
// 命令（实现见 Private/FactoryGalaxyCommands.cpp）：
//   world.galaxy [gen <seed> [count] | map | close | log [n] | route <from> <to> | check | shot [name] [AutoQuit=1]]
//
// 设计约束：
//   - 生成、航线、校验和全部在 Core（World::Space::GenerateGalaxy 等，纯整数、确定性）；
//     本子系统只保存「当前星图」与打开中的星图 HUD 指针，不做任何几何计算；
//   - 不改 SimSubsystem、不改存档：存档格式不变，读档若需要星图只需 seed + 参数（Core 已支持重放）；
//   - 与 S23 太空层分开：星图是独立的 UWorldSubsystem，不占用 UFactorySpaceSubsystem 的状态。
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"

#include "FactoryGame/Core/Space/SpaceGalaxy.h"

#include "FactoryGalaxyCommands.generated.h"

class UFactoryGalaxyMapWidget;

UCLASS()
class FACTORYGAME_API UFactoryGalaxySubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	/// 按参数生成并记为当前星图（同参数同结果）。
	void GenerateCurrent(const World::Space::GalaxyConfig& InConfig);
	/// 还没有星图时，用默认参数（seed 1，24 星系）生成一张。
	void EnsureCurrent();

	bool HasMap() const { return bHasMap; }
	const World::Space::GalaxyMap& GetMap() const { return Map; }
	const World::Space::GalaxyConfig& GetConfig() const { return Config; }

	/// 星图 HUD（第一次打开时创建，之后复用；UPROPERTY 保证不被 GC）。
	UPROPERTY()
	TObjectPtr<UFactoryGalaxyMapWidget> MapWidget;

private:
	World::Space::GalaxyConfig Config;
	World::Space::GalaxyMap Map;
	bool bHasMap = false;
};
