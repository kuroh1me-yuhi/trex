// world - R7 打包体积优化入口: -run=WorldTextureBudget
//
// 用途：给「压缩后仍然巨胖」的几组贴图设置 MaxTextureSize（cook 时按该值降采样），
// 让 Development 包从 6.6 GB 降到 ~4 GB 级别，不改材质、不改代码、不动光照。
//
// 背景数字（World-Windows.utoc 逐文件统计）：
//   /Game/Environment/Textures/Atmosphere/Sky/T_Sky_E3_*   12 张 ≈ 1.36 GB（每张 140 MB 级）
//   /Game/Environment/HDRI/T_HDRI_*_2K                      5 张 ≈ 0.65 GB
//   /Game/Art/Lighting/HDRI/T_Sky_Dusk                      1 张 ≈ 0.14 GB
//   /Game/Realistic/Materials/HD/Textures/T_HD_*            ≈ 1.20 GB（8K 法线/颜色各 64 MB 级）
//
// 用法：
//   D:\ue\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe E:\gameset\World.uproject ^
//     -run=WorldTextureBudget -dryrun -unattended -nosplash -nullrhi -log -abslog=build\r7tex-dry.log
//   ... -skycap=1024 -cap=2048 -apply     # 真写回资产（-apply 才保存）
//
// 退出码：0 = 成功（dryrun 也算），1 = 有资产加载/保存失败。
#pragma once

#include "CoreMinimal.h"

#if WITH_EDITOR

#include "Commandlets/Commandlet.h"

#include "WorldTextureBudgetCommandlet.generated.h"

UCLASS()
class UWorldTextureBudgetCommandlet : public UCommandlet
{
	GENERATED_UCLASS_BODY()

public:
	virtual int32 Main(const FString& Params) override;
};

#endif // WITH_EDITOR
