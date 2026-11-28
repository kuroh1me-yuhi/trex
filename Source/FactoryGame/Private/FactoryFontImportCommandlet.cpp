// world - S10.2 字体资产导入命令行工具（见头文件注释）。
#include "FactoryFontImportCommandlet.h"

#include "Engine/Font.h"
#include "Engine/FontFace.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldFontImport, Log, All);

UFactoryFontImportCommandlet::UFactoryFontImportCommandlet()
{
	IsClient = false;
	IsServer = false;
	IsEditor = true;
	LogToConsole = true;
}

#if WITH_EDITOR

namespace
{
constexpr const TCHAR* FontPackageDir = TEXT("/Game/UI/Fonts");
constexpr const TCHAR* FontAssetName = TEXT("NotoSansSC-Regular");
constexpr const TCHAR* FontObjectName = TEXT("NotoSansSC-Regular_Font");
constexpr const TCHAR* FontFaceObjectName = TEXT("NotoSansSC-Regular");
constexpr const TCHAR* FontFacePackageName = TEXT("/Game/UI/Fonts/NotoSansSC-Regular");

/** 保存一个顶层资产包；Content 下的物理路径由长包名换算。 */
bool SaveAssetPackage(UPackage* Package, UObject* Asset, const FString& PackageName)
{
	const FString Filename =
	    FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), /*Tree=*/true);

	FSavePackageArgs Args;
	Args.TopLevelFlags = RF_Public | RF_Standalone;
	Args.SaveFlags = SAVE_NoError;
	Args.Error = GWarn;
	const bool bSaved = UPackage::SavePackage(Package, Asset, *Filename, Args);
	UE_LOG(LogWorldFontImport, Display, TEXT("[S10.2] save %s -> %s : %s"), *PackageName, *Filename,
	       bSaved ? TEXT("OK") : TEXT("FAILED"));
	return bSaved;
}
} // namespace

int32 UFactoryFontImportCommandlet::Main(const FString& Params)
{
	const FString FontFile = FPaths::ProjectContentDir() / TEXT("UI/Fonts/NotoSansSC-Regular.otf");
	TArray<uint8> FontData;
	if (!FFileHelper::LoadFileToArray(FontData, *FontFile))
	{
		UE_LOG(LogWorldFontImport, Error, TEXT("[S10.2] cannot read %s"), *FontFile);
		return 1;
	}
	if (FontData.Num() <= 0)
	{
		UE_LOG(LogWorldFontImport, Error, TEXT("[S10.2] empty font file %s"), *FontFile);
		return 1;
	}
	UE_LOG(LogWorldFontImport, Display, TEXT("[S10.2] source %s (%d bytes)"), *FontFile, FontData.Num());

	const FString FacePackageName = FontFacePackageName;
	UPackage* FacePackage = CreatePackage(*FacePackageName);
	if (FacePackage == nullptr)
	{
		UE_LOG(LogWorldFontImport, Error, TEXT("[S10.2] cannot create package %s"), *FacePackageName);
		return 1;
	}

	UFontFace* FontFace = NewObject<UFontFace>(FacePackage, UFontFace::StaticClass(),
	                                            FName(FontFaceObjectName),
	                                            RF_Public | RF_Standalone | RF_Transactional);
	if (FontFace == nullptr)
	{
		UE_LOG(LogWorldFontImport, Error, TEXT("[S10.2] cannot create UFontFace"));
		return 1;
	}
	FontFace->InitializeFromBulkData(FontFile, EFontHinting::Default, FontData.GetData(), FontData.Num());
	// Inline：字形数据随资产走，打包/换机时不再依赖 Content 下的 .otf。
	FontFace->LoadingPolicy = EFontLoadingPolicy::Inline;
	FacePackage->MarkPackageDirty();

	const FString FontPackageName = FString(FontPackageDir) + TEXT("/") + FontAssetName + TEXT("_Font");
	UPackage* FontPackage = CreatePackage(*FontPackageName);
	if (FontPackage == nullptr)
	{
		UE_LOG(LogWorldFontImport, Error, TEXT("[S10.2] cannot create package %s"), *FontPackageName);
		return 1;
	}
	UFont* Font = NewObject<UFont>(FontPackage, UFont::StaticClass(), FName(FontObjectName),
	                               RF_Public | RF_Standalone | RF_Transactional);
	if (Font == nullptr)
	{
		UE_LOG(LogWorldFontImport, Error, TEXT("[S10.2] cannot create UFont"));
		return 1;
	}
	Font->FontCacheType = EFontCacheType::Runtime;

	FCompositeFont& Composite = Font->GetMutableInternalCompositeFont();
	FTypefaceEntry& Entry = Composite.DefaultTypeface.Fonts.AddDefaulted_GetRef();
	Entry.Name = FName(TEXT("Default"));
	Entry.Font = FFontData(FontFace);
	FontPackage->MarkPackageDirty();

	const bool bFaceSaved = SaveAssetPackage(FacePackage, FontFace, FacePackageName);
	const bool bFontSaved = SaveAssetPackage(FontPackage, Font, FontPackageName);

	UE_LOG(LogWorldFontImport, Display,
	       TEXT("[S10.2] RESULT %s face=%s font=%s typefaces=%d inline=%d"),
	       (bFaceSaved && bFontSaved) ? TEXT("PASS") : TEXT("FAIL"), *FacePackageName, *FontPackageName,
	       Composite.DefaultTypeface.Fonts.Num(),
	       FontFace->LoadingPolicy == EFontLoadingPolicy::Inline ? 1 : 0);
	return (bFaceSaved && bFontSaved) ? 0 : 1;
}

#else

int32 UFactoryFontImportCommandlet::Main(const FString& Params)
{
	UE_LOG(LogWorldFontImport, Error, TEXT("[S10.2] font import requires an editor build"));
	return 1;
}

#endif // WITH_EDITOR
