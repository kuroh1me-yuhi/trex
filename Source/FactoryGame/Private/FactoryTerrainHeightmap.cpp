// world - Landscape migration: export the authoritative terrain height field as a 16-bit PNG.
//
// The procedural world (World::WorldGen::TerrainGenerator) stays the only source of truth for
// gameplay (collision-free queries, ore fields, machine placement all call GroundHeightCm). To put
// a real ULandscape under the game we therefore *bake the same function* into a heightmap:
//
//   world.terrain.exportheightmap <AbsPath> [Vertices=2017] [SpacingMeters=4.0]
//                                 [OriginXMeters] [OriginYMeters]
//
// - Height source: TerrainGenerator::SampleHeightCm(TileX, TileY), which is bit-for-bit the
//   function behind FSimRuntime::GroundHeightCm used by the game (see SimRuntime.cpp:202).
//   A tile centre (TileX, TileY) sits at world (TileX*100+50, TileY*100+50) cm, so the map is
//   bilinear between tile centres: no stair steps, and the landscape follows the game surface.
// - Output: <base>.png (16-bit grayscale, no external deps: hand-written PNG container with a
//   zlib stream from FCompression(NAME_Zlib)), plus <base>.raw (16-bit LE fallback for the
//   editor import), plus <base>.json / <base>.txt sidecars with every number needed to place the
//   landscape (origin, spacing, min/max cm, actor location/scale).
// - Height -> uint16 mapping (identical in the python importer):
//     value = round(65535 * (h - MinCm) / (MaxCm - MinCm))
//   and because a ULandscape maps uint16 v to world Z = ActorZ + ScaleZ * (v - 32768) / 128
//   (LANDSCAPE_ZSCALE = 1/128, midpoint 32768 == Z 0, see
//   Engine/Source/Runtime/Landscape/Public/LandscapeDataAccess.h:13), the json carries
//     scaleZ  = 128 * (MaxCm - MinCm) / 65535
//     locZ_cm = MinCm + 32768 * (MaxCm - MinCm) / 65535
//   which reproduces h exactly: worldZ(v) == h.
// - Row order: row 0 of the image is the *lowest* world Y (landscape Y = 0). The 5.8 heightmap
//   import path reads rows straight through with bFlipYAxis = false
//   (LandscapeTiledImage.h ReadRegion: SrcY = bFlipYAxis ? ... : TileCoord.Y), so import with
//   "Flip Y Axis" UNCHECKED.
// - 2017 x 2017 vertices = 2016 quads = 32 components x 63 quads/section x 1 section/component.
//   That is the standard UE "large map" tiling (the engine's own landscape tests create
//   QPS=63 / SPC=1 landscapes, see LandscapeEditor/Private/Tests/LandscapeCoreWorkflowTests.cpp).
#include "CoreMinimal.h"

#include "SimSubsystem.h"

#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/Compression.h"
#include "Misc/Crc.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

#include "FactorySim/Core/World/TerrainGenerator.h"

DEFINE_LOG_CATEGORY_STATIC(LogFactoryLandscape, Log, All);

namespace
{

using World::WorldGen::TerrainGenerator;

/** Defaults: 8 km x 8 km at 4 m spacing (2017 x 2017 vertices). */
constexpr int32 HeightmapDefaultVertices = 2017;
constexpr double HeightmapDefaultSpacingMeters = 4.0;

/** Landscape tiling that yields exactly 2017 vertices per side: 32 comps * 63 quads = 2016. */
constexpr int32 HeightmapLandscapeComponents = 32;
constexpr int32 HeightmapLandscapeQuadsPerSection = 63;
constexpr int32 HeightmapLandscapeSectionsPerComponent = 1;

/** cm per world tile (TerrainGenerator tiles are 100 cm). */
constexpr double HeightmapTileCm = 100.0;

const TCHAR* const HeightmapCommandName = TEXT("world.terrain.exportheightmap");

// ---------------------------------------------------------------------------------------------
// height sampling
// ---------------------------------------------------------------------------------------------

/**
 * Bilinear height (cm) at an arbitrary world position in cm.
 *
 * SampleHeightCm(TileX, TileY) is the height of the tile *centre*, i.e. world
 * (TileX*100+50, TileY*100+50) cm - the same convention the cube preview uses
 * (FactoryWorldView::RebuildTerrainCubes adds instances at TileX*100+50). Shifting by half a tile
 * before the floor() therefore puts the sample points exactly on the tile centres.
 */
double SampleHeightCmBilinear(const TerrainGenerator& Terrain, double WorldXcm, double WorldYcm)
{
	const double TileFx = WorldXcm / HeightmapTileCm - 0.5;
	const double TileFy = WorldYcm / HeightmapTileCm - 0.5;

	const double FloorX = FMath::FloorToDouble(TileFx);
	const double FloorY = FMath::FloorToDouble(TileFy);
	const double Fx = TileFx - FloorX;
	const double Fy = TileFy - FloorY;

	const int64 TileX0 = static_cast<int64>(FloorX);
	const int64 TileY0 = static_cast<int64>(FloorY);

	const double H00 = static_cast<double>(Terrain.SampleHeightCm(TileX0, TileY0));
	const double H10 = static_cast<double>(Terrain.SampleHeightCm(TileX0 + 1, TileY0));
	const double H01 = static_cast<double>(Terrain.SampleHeightCm(TileX0, TileY0 + 1));
	const double H11 = static_cast<double>(Terrain.SampleHeightCm(TileX0 + 1, TileY0 + 1));

	const double South = H00 + (H10 - H00) * Fx;
	const double North = H01 + (H11 - H01) * Fx;
	return South + (North - South) * Fy;
}

// ---------------------------------------------------------------------------------------------
// PNG writer (16-bit grayscale). Hand-rolled on purpose: no extra engine module / plugin, and the
// only dependency is Core's zlib (FCompression NAME_Zlib -> compress2(), an RFC1950 zlib stream,
// which is exactly what an IDAT chunk holds).
// ---------------------------------------------------------------------------------------------

void AppendUInt32BigEndian(TArray<uint8>& Out, uint32 Value)
{
	Out.Add(static_cast<uint8>((Value >> 24) & 0xFF));
	Out.Add(static_cast<uint8>((Value >> 16) & 0xFF));
	Out.Add(static_cast<uint8>((Value >> 8) & 0xFF));
	Out.Add(static_cast<uint8>(Value & 0xFF));
}

/** One PNG chunk: length, 4-byte type, payload, CRC32 over (type + payload). */
void AppendPngChunk(TArray<uint8>& Out, const ANSICHAR (&Type)[5], const uint8* Payload, int32 PayloadSize)
{
	AppendUInt32BigEndian(Out, static_cast<uint32>(PayloadSize));
	const int32 CrcStart = Out.Num();
	for (int32 Index = 0; Index < 4; ++Index)
	{
		Out.Add(static_cast<uint8>(Type[Index]));
	}
	if (PayloadSize > 0 && Payload != nullptr)
	{
		Out.Append(Payload, PayloadSize);
	}
	const uint32 Crc = FCrc::MemCrc32(Out.GetData() + CrcStart, 4 + PayloadSize, 0);
	AppendUInt32BigEndian(Out, Crc);
}

/**
 * Encode Size x Size 16-bit grayscale samples (row 0 = lowest world Y) into a PNG.
 * Returns false when zlib is unavailable (caller then keeps the .raw fallback).
 */
bool EncodeHeightmapPng(const TArray<uint16>& Values, int32 Size, TArray<uint8>& OutPng)
{
	if (Size <= 0 || Values.Num() != static_cast<int64>(Size) * Size)
	{
		return false;
	}

	// Raw scanlines: 1 filter byte (0 = None) + Size * 2 bytes, most significant byte first.
	const int64 RowBytes = 1 + static_cast<int64>(Size) * 2;
	TArray<uint8> Raw;
	Raw.SetNumUninitialized(static_cast<int32>(RowBytes * Size));
	int32 Cursor = 0;
	for (int32 Row = 0; Row < Size; ++Row)
	{
		Raw[Cursor++] = 0; // filter: None
		const uint16* RowValues = Values.GetData() + static_cast<int64>(Row) * Size;
		for (int32 Col = 0; Col < Size; ++Col)
		{
			const uint16 Value = RowValues[Col];
			Raw[Cursor++] = static_cast<uint8>((Value >> 8) & 0xFF);
			Raw[Cursor++] = static_cast<uint8>(Value & 0xFF);
		}
	}

	int64 Bound = 0;
	if (!FCompression::CompressMemoryBound(NAME_Zlib, Bound, Raw.Num()) || Bound <= 0)
	{
		return false;
	}
	TArray<uint8> Compressed;
	Compressed.SetNumUninitialized(static_cast<int32>(Bound));
	int64 CompressedSize = Bound;
	if (!FCompression::CompressMemory(NAME_Zlib, Compressed.GetData(), CompressedSize, Raw.GetData(),
	                                  static_cast<int64>(Raw.Num())) ||
	    CompressedSize <= 0)
	{
		return false;
	}
	Compressed.SetNum(static_cast<int32>(CompressedSize));

	OutPng.Reset(Compressed.Num() + 64);
	// PNG signature.
	static const uint8 Signature[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
	OutPng.Append(Signature, 8);

	// IHDR: width, height, bit depth 16, colour type 0 (grayscale), no interlace.
	uint8 Header[13];
	Header[0] = static_cast<uint8>((static_cast<uint32>(Size) >> 24) & 0xFF);
	Header[1] = static_cast<uint8>((static_cast<uint32>(Size) >> 16) & 0xFF);
	Header[2] = static_cast<uint8>((static_cast<uint32>(Size) >> 8) & 0xFF);
	Header[3] = static_cast<uint8>(static_cast<uint32>(Size) & 0xFF);
	Header[4] = Header[0];
	Header[5] = Header[1];
	Header[6] = Header[2];
	Header[7] = Header[3];
	Header[8] = 16; // bit depth
	Header[9] = 0;  // colour type: grayscale
	Header[10] = 0; // compression: deflate
	Header[11] = 0; // filter: adaptive
	Header[12] = 0; // interlace: none
	AppendPngChunk(OutPng, "IHDR", Header, 13);
	AppendPngChunk(OutPng, "IDAT", Compressed.GetData(), Compressed.Num());
	AppendPngChunk(OutPng, "IEND", nullptr, 0);
	return true;
}

// ---------------------------------------------------------------------------------------------
// sidecars
// ---------------------------------------------------------------------------------------------

struct FHeightmapExportInfo
{
	int32 Vertices = HeightmapDefaultVertices;
	double SpacingMeters = HeightmapDefaultSpacingMeters;
	double OriginXMeters = 0.0;
	double OriginYMeters = 0.0;
	double SampleMinCm = 0.0;
	double SampleMaxCm = 0.0;
	double MinCm = 0.0;
	double MaxCm = 0.0;
	double SeaLevelCm = 0.0;
	double LandscapeScaleZ = 1.0;
	double LandscapeLocationZCm = 0.0;
	uint32 Seed = 0;
	uint32 WorldGenVersion = 0;
	FString Path;
};

double HeightmapRangeCm(const FHeightmapExportInfo& Info)
{
	return FMath::Max(1.0, Info.MaxCm - Info.MinCm);
}

/** json + txt sidecar. Every number the importer needs lives here, so the python side never guesses. */
void WriteHeightmapSidecars(const FHeightmapExportInfo& Info, const FString& BasePath)
{
	const FString JsonPath = BasePath + TEXT(".json");
	const FString TextPath = BasePath + TEXT(".txt");

	const FString BaseName = FPaths::GetCleanFilename(BasePath);
	FString Json;
	Json += TEXT("{\n");
	Json += TEXT("  \"source\": \"world.terrain.exportheightmap\",\n");
	Json += FString::Printf(TEXT("  \"seed\": %u,\n"), Info.Seed);
	Json += FString::Printf(TEXT("  \"worldGenVersion\": %u,\n"), Info.WorldGenVersion);
	Json += FString::Printf(TEXT("  \"verticesX\": %d,\n"), Info.Vertices);
	Json += FString::Printf(TEXT("  \"verticesY\": %d,\n"), Info.Vertices);
	Json += FString::Printf(TEXT("  \"spacingCm\": %.6f,\n"), Info.SpacingMeters * 100.0);
	Json += FString::Printf(TEXT("  \"spacingMeters\": %.6f,\n"), Info.SpacingMeters);
	Json += FString::Printf(TEXT("  \"originXCm\": %.6f,\n"), Info.OriginXMeters * 100.0);
	Json += FString::Printf(TEXT("  \"originYCm\": %.6f,\n"), Info.OriginYMeters * 100.0);
	Json += FString::Printf(TEXT("  \"originXMeters\": %.6f,\n"), Info.OriginXMeters);
	Json += FString::Printf(TEXT("  \"originYMeters\": %.6f,\n"), Info.OriginYMeters);
	Json += FString::Printf(TEXT("  \"seaLevelCm\": %.4f,\n"), Info.SeaLevelCm);
	Json += FString::Printf(TEXT("  \"sampleMinCm\": %.4f,\n"), Info.SampleMinCm);
	Json += FString::Printf(TEXT("  \"sampleMaxCm\": %.4f,\n"), Info.SampleMaxCm);
	Json += FString::Printf(TEXT("  \"minCm\": %.6f,\n"), Info.MinCm);
	Json += FString::Printf(TEXT("  \"maxCm\": %.6f,\n"), Info.MaxCm);
	Json += TEXT("  \"heightMapping\": \"v = round(65535 * (h - minCm) / (maxCm - minCm))\",\n");
	Json += TEXT("  \"rowOrder\": \"row 0 = lowest world Y (landscape Y=0); import with bFlipYAxis=false\",\n");
	Json += FString::Printf(TEXT("  \"pngFile\": \"%s.png\",\n"), *BaseName);
	Json += FString::Printf(TEXT("  \"rawFile\": \"%s.raw\",\n"), *BaseName);
	Json += TEXT("  \"rawFormat\": \"uint16 little-endian, row major, row 0 = lowest world Y\",\n");
	Json += TEXT("  \"landscape\": {\n");
	Json += FString::Printf(TEXT("    \"locationXCm\": %.6f,\n"), Info.OriginXMeters * 100.0);
	Json += FString::Printf(TEXT("    \"locationYCm\": %.6f,\n"), Info.OriginYMeters * 100.0);
	Json += FString::Printf(TEXT("    \"locationZCm\": %.6f,\n"), Info.LandscapeLocationZCm);
	Json += FString::Printf(TEXT("    \"scaleX\": %.6f,\n"), Info.SpacingMeters * 100.0);
	Json += FString::Printf(TEXT("    \"scaleY\": %.6f,\n"), Info.SpacingMeters * 100.0);
	Json += FString::Printf(TEXT("    \"scaleZ\": %.6f,\n"), Info.LandscapeScaleZ);
	Json += FString::Printf(TEXT("    \"componentCountX\": %d,\n"), HeightmapLandscapeComponents);
	Json += FString::Printf(TEXT("    \"componentCountY\": %d,\n"), HeightmapLandscapeComponents);
	Json += FString::Printf(TEXT("    \"quadsPerSection\": %d,\n"), HeightmapLandscapeQuadsPerSection);
	Json += FString::Printf(TEXT("    \"sectionsPerComponent\": %d,\n"), HeightmapLandscapeSectionsPerComponent);
	Json += FString::Printf(TEXT("    \"totalQuadsPerSide\": %d\n"),
	                        HeightmapLandscapeComponents * HeightmapLandscapeQuadsPerSection *
	                            HeightmapLandscapeSectionsPerComponent);
	Json += TEXT("  }\n");
	Json += TEXT("}\n");

	if (!FFileHelper::SaveStringToFile(Json, *JsonPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		UE_LOG(LogFactoryLandscape, Warning, TEXT("[LMAP] could not write json sidecar: %s"), *JsonPath);
	}

	FString Text;
	Text += FString::Printf(TEXT("heightmap %s.png\n"), *BaseName);
	Text += FString::Printf(TEXT("vertices      %d x %d\n"), Info.Vertices, Info.Vertices);
	Text += FString::Printf(TEXT("spacing       %.3f m (%.1f cm)\n"), Info.SpacingMeters,
	                        Info.SpacingMeters * 100.0);
	Text += FString::Printf(TEXT("origin        (%.1f, %.1f) m centred on the world origin\n"),
	                        Info.OriginXMeters, Info.OriginYMeters);
	Text += FString::Printf(TEXT("height range  minCm=%.1f maxCm=%.1f (seaLevel=%.1f)\n"), Info.MinCm,
	                        Info.MaxCm, Info.SeaLevelCm);
	Text += FString::Printf(TEXT("landscape     loc=(%.1f, %.1f, %.1f) scale=(%.1f, %.1f, %.6f)\n"),
	                        Info.OriginXMeters * 100.0, Info.OriginYMeters * 100.0,
	                        Info.LandscapeLocationZCm, Info.SpacingMeters * 100.0,
	                        Info.SpacingMeters * 100.0, Info.LandscapeScaleZ);
	Text += FString::Printf(TEXT("tiling        %dx%d components, %d quads/section, %d sections\n"),
	                        HeightmapLandscapeComponents, HeightmapLandscapeComponents,
	                        HeightmapLandscapeQuadsPerSection, HeightmapLandscapeSectionsPerComponent);
	Text += TEXT("raw fallback  uint16 little-endian, row major, row 0 = lowest world Y\n");
	Text += TEXT("import notes  Landscape mode -> New Landscape -> Import from File; keep Flip Y Axis off\n");

	if (!FFileHelper::SaveStringToFile(Text, *TextPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		UE_LOG(LogFactoryLandscape, Warning, TEXT("[LMAP] could not write txt sidecar: %s"), *TextPath);
	}
}

// ---------------------------------------------------------------------------------------------
// console command
// ---------------------------------------------------------------------------------------------

void HandleTerrainExportHeightmap(const TArray<FString>& Args, UWorld* World)
{
	if (World == nullptr)
	{
		UE_LOG(LogFactoryLandscape, Warning, TEXT("[LMAP] exportheightmap: no world"));
		return;
	}
	USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		UE_LOG(LogFactoryLandscape, Warning,
		       TEXT("[LMAP] exportheightmap: sim runtime not ready (run this in PIE / a running game)"));
		return;
	}
	if (Args.Num() < 1 || Args[0].IsEmpty())
	{
		UE_LOG(LogFactoryLandscape, Warning,
		       TEXT("[LMAP] usage: %s <AbsPath> [Vertices=%d] [SpacingMeters=%.1f] "
		            "[OriginXMeters=<centred>] [OriginYMeters=<centred>]"),
		       HeightmapCommandName, HeightmapDefaultVertices, HeightmapDefaultSpacingMeters);
		return;
	}

	FHeightmapExportInfo Info;
	FString Path = Args[0];
	Path.TrimStartAndEndInline();
	if (FPaths::IsRelative(Path))
	{
		Path = FPaths::ConvertRelativePathToFull(Path);
	}
	if (!Path.EndsWith(TEXT(".png"), ESearchCase::IgnoreCase))
	{
		Path += TEXT(".png");
	}
	Info.Path = Path;
	const FString BasePath = FPaths::GetPath(Path) + TEXT("/") + FPaths::GetBaseFilename(Path);

	// 4097 vertices is the practical ceiling: 4097^2 floats + uint16 values + the PNG buffers are
	// already ~200 MB. The default 2017 x 2017 needs ~40 MB.
	Info.Vertices = Args.Num() > 1 ? FMath::Clamp(FCString::Atoi(*Args[1]), 2, 4097) : HeightmapDefaultVertices;
	Info.SpacingMeters =
	    Args.Num() > 2 ? FMath::Clamp(FCString::Atof(*Args[2]), 0.25, 128.0) : HeightmapDefaultSpacingMeters;
	const double CenterOffsetMeters = -(Info.Vertices - 1) * Info.SpacingMeters * 0.5;
	Info.OriginXMeters = Args.Num() > 3 ? FCString::Atof(*Args[3]) : CenterOffsetMeters;
	Info.OriginYMeters = Args.Num() > 4 ? FCString::Atof(*Args[4]) : CenterOffsetMeters;

	const TerrainGenerator& Terrain = Sim->GetRuntime().GetTerrain();
	Info.Seed = Terrain.GetSeed();
	Info.WorldGenVersion = static_cast<uint32>(World::WorldGen::WorldGenVersion);
	Info.SeaLevelCm = static_cast<double>(Terrain.GetSettings().SeaLevelCm);

	// The v6 (ErodedV6) generator builds erosion macro tiles lazily. In game that is non-blocking
	// so background work never stalls the frame; an offline bake needs the real heights, so turn
	// blocking on for the duration of the export and restore the previous mode afterwards.
	const bool bPreviousErosionBlocking = TerrainGenerator::IsErosionBlocking();
	TerrainGenerator::SetErosionBlocking(true);

	UE_LOG(LogFactoryLandscape, Display,
	       TEXT("[LMAP] exportheightmap start path=%s verts=%d spacing=%.3fm origin=(%.1f, %.1f)m "
	            "seed=%u worldGenVersion=%u"),
	       *Path, Info.Vertices, Info.SpacingMeters, Info.OriginXMeters, Info.OriginYMeters, Info.Seed,
	       Info.WorldGenVersion);

	const int64 SampleCount = static_cast<int64>(Info.Vertices) * Info.Vertices;
	TArray<float> Heights;
	Heights.SetNumUninitialized(static_cast<int32>(SampleCount));

	double SampleMinCm = TNumericLimits<double>::Max();
	double SampleMaxCm = -TNumericLimits<double>::Max();
	const double StartSeconds = FPlatformTime::Seconds();

	for (int32 Row = 0; Row < Info.Vertices; ++Row)
	{
		const double WorldYcm = (Info.OriginYMeters + Row * Info.SpacingMeters) * 100.0;
		const int64 RowOffset = static_cast<int64>(Row) * Info.Vertices;
		for (int32 Col = 0; Col < Info.Vertices; ++Col)
		{
			const double WorldXcm = (Info.OriginXMeters + Col * Info.SpacingMeters) * 100.0;
			const double HeightCm = SampleHeightCmBilinear(Terrain, WorldXcm, WorldYcm);
			Heights[static_cast<int32>(RowOffset + Col)] = static_cast<float>(HeightCm);
			SampleMinCm = FMath::Min(SampleMinCm, HeightCm);
			SampleMaxCm = FMath::Max(SampleMaxCm, HeightCm);
		}
		if ((Row % 256) == 0 || Row + 1 == Info.Vertices)
		{
			UE_LOG(LogFactoryLandscape, Display,
			       TEXT("[LMAP] sampled row %d/%d (%.1fs, %lld samples)"),
			       Row + 1, Info.Vertices, FPlatformTime::Seconds() - StartSeconds,
			       static_cast<long long>(RowOffset + Info.Vertices));
		}
	}

	if (SampleCount == 0 || SampleMinCm > SampleMaxCm)
	{
		TerrainGenerator::SetErosionBlocking(bPreviousErosionBlocking);
		UE_LOG(LogFactoryLandscape, Warning, TEXT("[LMAP] exportheightmap: no samples"));
		return;
	}

	// Keep the sea plane inside the representable range (water must not clip out of the map).
	Info.SampleMinCm = SampleMinCm;
	Info.SampleMaxCm = SampleMaxCm;
	Info.MinCm = FMath::Min(SampleMinCm, Info.SeaLevelCm);
	Info.MaxCm = FMath::Max(SampleMaxCm, Info.SeaLevelCm + 1.0);
	const double RangeCm = HeightmapRangeCm(Info);

	// Landscape placement: scaleZ / locationZ reproduce worldZ == h exactly (see file header).
	Info.LandscapeScaleZ = 128.0 * RangeCm / 65535.0;
	Info.LandscapeLocationZCm = Info.MinCm + 32768.0 * RangeCm / 65535.0;

	TArray<uint16> Values;
	Values.SetNumUninitialized(static_cast<int32>(SampleCount));
	for (int32 Index = 0; Index < static_cast<int32>(SampleCount); ++Index)
	{
		const double Normalized = (static_cast<double>(Heights[Index]) - Info.MinCm) / RangeCm;
		const int32 Quantized = FMath::RoundToInt(FMath::Clamp(Normalized, 0.0, 1.0) * 65535.0);
		Values[Index] = static_cast<uint16>(FMath::Clamp(Quantized, 0, 65535));
	}

	// Directory + outputs.
	const FString Directory = FPaths::GetPath(Path);
	if (!Directory.IsEmpty())
	{
		IFileManager::Get().MakeDirectory(*Directory, /*Tree=*/true);
	}

	// 16-bit little-endian raw fallback (readable by the python importer / external tools).
	TArray<uint8> RawBytes;
	RawBytes.SetNumUninitialized(static_cast<int32>(SampleCount) * 2);
	for (int32 Index = 0; Index < static_cast<int32>(SampleCount); ++Index)
	{
		RawBytes[Index * 2 + 0] = static_cast<uint8>(Values[Index] & 0xFF);
		RawBytes[Index * 2 + 1] = static_cast<uint8>((Values[Index] >> 8) & 0xFF);
	}
	const FString RawPath = BasePath + TEXT(".raw");
	const bool bRawSaved = FFileHelper::SaveArrayToFile(RawBytes, *RawPath);

	TArray<uint8> PngBytes;
	const bool bPngEncoded = EncodeHeightmapPng(Values, Info.Vertices, PngBytes);
	bool bPngSaved = false;
	if (bPngEncoded)
	{
		bPngSaved = FFileHelper::SaveArrayToFile(PngBytes, *Path);
	}
	if (!bPngSaved)
	{
		UE_LOG(LogFactoryLandscape, Error,
		       TEXT("[LMAP] PNG write failed (zlib or disk); %s exists=%d - import the .raw instead"),
		       *RawPath, bRawSaved ? 1 : 0);
	}

	WriteHeightmapSidecars(Info, BasePath);
	TerrainGenerator::SetErosionBlocking(bPreviousErosionBlocking);

	UE_LOG(LogFactoryLandscape, Display,
	       TEXT("[LMAP] exportheightmap path=%s verts=%d spacing=%.3f minCm=%.1f maxCm=%.1f"),
	       *Path, Info.Vertices, Info.SpacingMeters, Info.MinCm, Info.MaxCm);
	UE_LOG(LogFactoryLandscape, Display,
	       TEXT("[LMAP] png=%d(%lld B) raw=%d json/txt sidecars written; landscape loc=(%.1f, %.1f, "
	            "%.1f) scale=(%.1f, %.1f, %.6f); total %.1fs"),
	       bPngSaved ? 1 : 0, static_cast<long long>(PngBytes.Num()), bRawSaved ? 1 : 0,
	       Info.OriginXMeters * 100.0, Info.OriginYMeters * 100.0, Info.LandscapeLocationZCm,
	       Info.SpacingMeters * 100.0, Info.SpacingMeters * 100.0, Info.LandscapeScaleZ,
	       FPlatformTime::Seconds() - StartSeconds);
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GTerrainExportHeightmapCommand(
    HeightmapCommandName,
    TEXT("Landscape migration: bake the authoritative terrain height field to a 16-bit PNG (+ .raw/"
         ".json sidecars). Usage: world.terrain.exportheightmap <AbsPath> [Vertices=2017, max 4097] "
         "[SpacingMeters=4.0] [OriginXMeters=<centred>] [OriginYMeters=<centred>]. The v6 generator "
         "builds erosion macro tiles synchronously during the bake, so the first run takes tens of "
         "seconds."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleTerrainExportHeightmap));
