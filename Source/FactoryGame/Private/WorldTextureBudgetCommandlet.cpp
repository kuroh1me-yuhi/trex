// world - R7 打包体积优化入口 (-run=WorldTextureBudget)。实现见 WorldTextureBudgetCommandlet.h 的说明。
#include "WorldTextureBudgetCommandlet.h"

#include "Engine/Texture.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureCube.h"
#include "HAL/FileManager.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

#if WITH_EDITOR
// UTexture::Source / MaxTextureSize 是 WITH_EDITORONLY_DATA，World 游戏目标里不存在，
// 因此命令集实现只在编辑器目标下编译（命令集本身也只在编辑器里跑）。
#define R7TEX_BODY 1
#else
#define R7TEX_BODY 0
#endif

#if R7TEX_BODY

DEFINE_LOG_CATEGORY_STATIC(LogWorldTextureBudget, Display, All);

namespace
{
/** 一组资产目录 + 它的像素上限策略。 */
struct FBudgetRule
{
	const TCHAR* PackagePath = nullptr;
	int32 Cap = 2048;
	bool bSkyFamily = false;
};

const FBudgetRule GBudgetRules[] = {
    {TEXT("/Game/Environment/Textures/Atmosphere/Sky"), 1024, true},
    {TEXT("/Game/Environment/HDRI"), 1024, true},
    {TEXT("/Game/Art/Lighting/HDRI"), 1024, true},
    {TEXT("/Game/Realistic/Materials/HD/Textures"), 2048, false},
};

int32 GChangedCount = 0;
int32 GFailCount = 0;
int64 GEstimateBeforePx = 0;
int64 GEstimateAfterPx = 0;

void ApplyToOneTexture(const FString& PackagePath, int32 Cap, bool bApply)
{
	const FString ObjectPath =
	    FString::Printf(TEXT("%s.%s"), *PackagePath, *FPaths::GetBaseFilename(PackagePath));
	UTexture* Texture = LoadObject<UTexture>(nullptr, *ObjectPath);
	if (Texture == nullptr)
	{
		UE_LOG(LogWorldTextureBudget, Warning, TEXT("[R7TEX] FAIL load %s"), *PackagePath);
		++GFailCount;
		return;
	}

	const int32 SrcX = Texture->Source.GetSizeX();
	const int32 SrcY = Texture->Source.GetSizeY();
	const int32 OldMax = Texture->MaxTextureSize;

	// 立方体贴图 6 面（Source.GetNumSlices() 对 cube 返回 6，GetSizeZ 对 cube 是 1）。
	const int32 Slices = FMath::Max(1, Texture->Source.GetNumSlices());
	const int64 EffX = SrcX > 0 ? FMath::Min<int64>(SrcX, Cap) : 0;
	const int64 EffY = SrcY > 0 ? FMath::Min<int64>(SrcY, Cap) : 0;
	const int64 BeforePx = static_cast<int64>(SrcX) * SrcY * Slices;
	const int64 AfterPx = EffX * EffY * Slices;
	GEstimateBeforePx += BeforePx;
	GEstimateAfterPx += AfterPx;

	const FString FileName =
	    FPackageName::LongPackageNameToFilename(PackagePath, FPackageName::GetAssetPackageExtension());
	const int64 FileBytes = IFileManager::Get().FileSize(*FileName);

	UE_LOG(LogWorldTextureBudget, Display,
	       TEXT("[R7TEX] %-72s src=%dx%d slices=%d oldMax=%d -> %d file=%.1fMB px=%.1fM -> %.1fM"),
	       *PackagePath, SrcX, SrcY, Slices, OldMax, SrcX > Cap ? Cap : SrcX,
	       FileBytes / 1048576.0, BeforePx / 1048576.0, AfterPx / 1048576.0);

	if (!bApply || (OldMax == Cap && SrcX <= Cap))
	{
		return;
	}

	Texture->Modify();
	Texture->MaxTextureSize = Cap;
	UPackage* Package = Texture->GetOutermost();
	Package->Modify();
	Package->MarkPackageDirty();

	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.SaveFlags = SAVE_NoError;

	if (UPackage::SavePackage(Package, Texture, *FileName, SaveArgs))
	{
		++GChangedCount;
		UE_LOG(LogWorldTextureBudget, Display, TEXT("[R7TEX] saved %s max=%d"), *PackagePath, Cap);
	}
	else
	{
		++GFailCount;
		UE_LOG(LogWorldTextureBudget, Error, TEXT("[R7TEX] SAVE FAIL %s"), *PackagePath);
	}
}

void CollectAssets(const FString& ContentDir, const FString& PackageRoot, TArray<FString>& Out)
{
	TArray<FString> Files;
	FString Dir = PackageRoot;
	Dir.RemoveFromStart(TEXT("/Game/"));
	const FString FullDir = FPaths::ProjectContentDir() / Dir;
	IFileManager::Get().FindFilesRecursive(Files, *FullDir, TEXT("*.uasset"),
	                                       /*Files=*/true, /*Dirs=*/false);
	for (const FString& File : Files)
	{
		FString PackageName;
		if (FPackageName::TryConvertFilenameToLongPackageName(File, PackageName))
		{
			Out.Add(PackageName);
		}
	}
	UE_LOG(LogWorldTextureBudget, Display, TEXT("[R7TEX] scan %s -> %d files"), *FullDir, Files.Num());
}
} // namespace

UWorldTextureBudgetCommandlet::UWorldTextureBudgetCommandlet(const FObjectInitializer& ObjectInitializer)
    : Super(ObjectInitializer)
{
}

int32 UWorldTextureBudgetCommandlet::Main(const FString& Params)
{
	const bool bApply = FParse::Param(*Params, TEXT("apply"));
	int32 SkyCapArg = 1024;
	int32 WorldCapArg = 2048;
	FParse::Value(*Params, TEXT("skycap="), SkyCapArg);
	FParse::Value(*Params, TEXT("cap="), WorldCapArg);
	const int32 SkyCap = FMath::Clamp(SkyCapArg, 128, 4096);
	const int32 WorldCap = FMath::Clamp(WorldCapArg, 128, 8192);

	const FString ContentDir = FPaths::ProjectContentDir();
	UE_LOG(LogWorldTextureBudget, Display,
	       TEXT("[R7TEX] mode=%s skycap=%d cap=%d content=%s"),
	       bApply ? TEXT("APPLY") : TEXT("DRYRUN"), SkyCap, WorldCap, *ContentDir);

	for (FBudgetRule Rule : GBudgetRules)
	{
		const int32 Cap = Rule.bSkyFamily ? SkyCap : WorldCap;

		TArray<FString> Assets;
		CollectAssets(ContentDir, Rule.PackagePath, Assets);
		Assets.Sort();

		UE_LOG(LogWorldTextureBudget, Display, TEXT("[R7TEX] rule %s cap=%d assets=%d"),
		       Rule.PackagePath, Cap, Assets.Num());

		for (const FString& Asset : Assets)
		{
			ApplyToOneTexture(Asset, Cap, bApply);
		}
	}

	UE_LOG(LogWorldTextureBudget, Display,
	       TEXT("[R7TEX] TOTAL changed=%d failed=%d px %.1fM -> %.1fM (x%.2f)"),
	       GChangedCount, GFailCount, GEstimateBeforePx / 1048576.0,
	       GEstimateAfterPx / 1048576.0,
	       GEstimateAfterPx > 0
	           ? static_cast<double>(GEstimateBeforePx) / static_cast<double>(GEstimateAfterPx)
	           : 0.0);

	return GFailCount == 0 ? 0 : 1;
}

#endif // R7TEX_BODY
