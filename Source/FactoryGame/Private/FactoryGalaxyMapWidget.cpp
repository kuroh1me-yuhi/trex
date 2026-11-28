// world - SG1 随机星系地图 HUD 实现（纯 Slate 自绘，2D）。见 FactoryGalaxyMapWidget.h。
//
// 版式（1920×1080 为基准，随窗口等比缩放）：
//   顶栏   标题牌 + 种子/算法/校验和 + 操作提示
//   左 60% 星图圆盘：星空底图、星云圈、格子、航线、家→所选路线，每个星系一张圆形照片
//   右 30% 详情面板：横幅照片 + 恒星 / 反照 / 行星（带行星小图）/ 小行星带 / 星云 / 航线
//   底部   恒星类型图例
//
// 照片不是贴图资源：`FactoryGalaxyPortrait` 按系统数据实时烘焙 RF_Transient 纹理，
// 所以任何种子生成出的星图都有各自的图，且不依赖 Content 里的大图（打包安全）。
#include "FactoryGalaxyMapWidget.h"

#include "FactoryGalaxyPortrait.h"
#include "FactoryUITheme.h"

#include <cstddef>
#include <cstdint>
#include <string>

#include "FactorySim/Core/Generated/DataTables.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Engine/Texture2D.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"

namespace
{

using World::Space::GalaxyBelt;
using World::Space::GalaxyDeposit;
using World::Space::GalaxyLane;
using World::Space::GalaxyMap;
using World::Space::GalaxyNebula;
using World::Space::GalaxyNebulaKind;
using World::Space::GalaxyPlanet;
using World::Space::GalaxyPlanetKind;
using World::Space::GalaxyRoute;
using World::Space::GalaxyStarClass;
using World::Space::GalaxySystem;

const FLinearColor ColBg(0.003f, 0.005f, 0.008f, 0.985f);
const FLinearColor ColPanel(0.008f, 0.012f, 0.018f, 0.94f);
// S51h：图形化的荧光绿标题/页眉色，与主菜单、标题牌同一套色。
const FLinearColor ColLime(0.78f, 1.00f, 0.16f, 1.0f);
const FLinearColor ColGrid(0.10f, 0.26f, 0.34f, 0.28f);
const FLinearColor ColLane(0.20f, 0.46f, 0.58f, 0.42f);
const FLinearColor ColRoute(1.00f, 0.72f, 0.22f, 1.0f);
const FLinearColor ColAccent(0.10f, 0.80f, 0.95f, 1.0f);
const FLinearColor ColDim(0.58f, 0.66f, 0.76f, 1.0f);
const FLinearColor ColText(0.84f, 0.90f, 0.95f, 1.0f);
const FLinearColor ColHome(1.00f, 0.84f, 0.35f, 1.0f);
const FLinearColor ColSelect(1.00f, 1.00f, 1.00f, 1.0f);
const FLinearColor ColHair(0.16f, 0.26f, 0.32f, 0.85f);

/// 版式：左星图圆盘 + 右详情面板。所有尺寸都从本地像素推出来，避免写死 1080。
struct FGalaxyLayout
{
	float MapX = 0.0f;
	float MapY = 0.0f;
	float MapW = 0.0f;
	float MapH = 0.0f;
	float MapSize = 0.0f;
	float CenterX = 0.0f;
	float CenterY = 0.0f;
	float Scale = 1.0f;
	float PanelX = 0.0f;
	float PanelY = 0.0f;
	float PanelW = 0.0f;
	float PanelH = 0.0f;
	float LegendY = 0.0f;
	float RadiusPx = 0.0f;
};

FGalaxyLayout MakeLayout(const FVector2D& LocalSize, int32 RadiusUnits)
{
	const float W = static_cast<float>(LocalSize.X);
	const float H = static_cast<float>(LocalSize.Y);
	constexpr float Margin = 24.0f;
	constexpr float HeaderH = 104.0f;
	constexpr float LegendH = 46.0f;

	FGalaxyLayout L;
	L.PanelW = FMath::Clamp(W * 0.30f, 420.0f, 640.0f);
	L.PanelX = W - Margin - L.PanelW;
	L.MapX = Margin;
	L.MapY = HeaderH;
	L.MapW = FMath::Max(320.0f, L.PanelX - 2.0f * Margin);
	L.MapH = FMath::Max(280.0f, H - HeaderH - LegendH);
	L.MapSize = FMath::Min(L.MapW, L.MapH);
	L.CenterX = L.MapX + L.MapW * 0.5f;
	L.CenterY = L.MapY + L.MapH * 0.5f;
	// 圆盘半径映射到地图短边的 94%，给「家 / 所选」名字条留边。
	const float Radius = static_cast<float>(FMath::Max(1, RadiusUnits));
	L.Scale = L.MapSize * 0.47f / Radius;
	L.RadiusPx = L.MapSize * 0.47f;
	L.PanelY = L.MapY;
	L.PanelH = L.MapH;
	L.LegendY = L.MapY + L.MapH + 8.0f;
	return L;
}

/// 估算文本宽度：CJK 与箭头/破折号（>= U+2000）按 1.10 em（中文字体实际步进略大于 1 em），
/// 其余按 AsciiFactor em。0.56 对 ASCII 略偏窄，折行/截断另有更保守的 CharStep。
float MeasureTextWidth(const FString& Text, float FontSize, float AsciiFactor = 0.56f)
{
	float Width = 0.0f;
	for (int32 Index = 0; Index < Text.Len(); ++Index)
	{
		const TCHAR Char = Text[Index];
		Width += (Char >= 0x2000) ? FontSize * 1.10f : FontSize * AsciiFactor;
	}
	return Width;
}

/// 单字符步进（折行/截断用；ASCII 取 0.68 em、宽字符 1.10 em 的保守值）。
float CharStep(TCHAR Char, float FontSize)
{
	return (Char >= 0x2000) ? FontSize * 1.08f : FontSize * 0.68f;
}

/// 超宽就截断并补省略号（详情面板一行放不下时用）。
FString TruncateToWidth(const FString& Text, float FontSize, float MaxWidth)
{
	if (MeasureTextWidth(Text, FontSize) <= MaxWidth)
	{
		return Text;
	}
	FString Out;
	float Width = 0.0f;
	const float Limit = FMath::Max(0.0f, MaxWidth - FontSize * 1.3f);
	for (int32 Index = 0; Index < Text.Len(); ++Index)
	{
		const TCHAR Char = Text[Index];
		const float Step = CharStep(Char, FontSize);
		if (Width + Step > Limit)
		{
			break;
		}
		Out.AppendChar(Char);
		Width += Step;
	}
	Out += TEXT("…");
	return Out;
}

/// 按宽度折行（最多 MaxLines 行，最后一行超宽时补省略号）。
TArray<FString> WrapText(const FString& Text, float FontSize, float MaxWidth, int32 MaxLines)
{
	TArray<FString> Lines;
	FString Current;
	float Width = 0.0f;
	bool bCut = false;
	for (int32 Index = 0; Index < Text.Len(); ++Index)
	{
		const TCHAR Char = Text[Index];
		const float Step = CharStep(Char, FontSize);
		if (Width + Step > MaxWidth && !Current.IsEmpty())
		{
			Lines.Add(Current);
			Current.Reset();
			Width = 0.0f;
			if (Lines.Num() >= MaxLines - 1)
			{
				// 行数用完了：剩下的整段塞进最后一行，稍后截断。
				Current = Text.Mid(Index);
				bCut = true;
				break;
			}
		}
		Current.AppendChar(Char);
		Width += Step;
	}
	if (!Current.IsEmpty())
	{
		Lines.Add(Current);
	}
	if (bCut && Lines.Num() > 0)
	{
		Lines.Last() = TruncateToWidth(Lines.Last(), FontSize, MaxWidth);
	}
	return Lines;
}

/// 太暗的色（黑洞）直接画在深底上看不见，往文字色提亮到能读的亮度。
FLinearColor ReadableOnDark(const FLinearColor& Color, float MinLuma = 0.42f)
{
	const float Luma = Color.R * 0.30f + Color.G * 0.59f + Color.B * 0.11f;
	if (Luma >= MinLuma)
	{
		return Color;
	}
	const float Blend = FMath::Clamp((MinLuma - Luma) / FMath::Max(MinLuma, KINDA_SMALL_NUMBER), 0.0f, 0.85f);
	return FLinearColor(FMath::Lerp(Color.R, 0.84f, Blend), FMath::Lerp(Color.G, 0.90f, Blend),
						FMath::Lerp(Color.B, 0.95f, Blend), Color.A);
}

FLinearColor StarColor(GalaxyStarClass Star)
{
	switch (Star)
	{
	case GalaxyStarClass::RedDwarf:
		return FLinearColor(1.00f, 0.42f, 0.30f, 1.0f);
	case GalaxyStarClass::Orange:
		return FLinearColor(1.00f, 0.66f, 0.30f, 1.0f);
	case GalaxyStarClass::Yellow:
		return FLinearColor(1.00f, 0.95f, 0.50f, 1.0f);
	case GalaxyStarClass::White:
		return FLinearColor(0.92f, 0.96f, 1.00f, 1.0f);
	case GalaxyStarClass::Blue:
		return FLinearColor(0.45f, 0.70f, 1.00f, 1.0f);
	case GalaxyStarClass::BrownDwarf:
		return FLinearColor(0.62f, 0.38f, 0.26f, 1.0f);
	case GalaxyStarClass::WhiteDwarf:
		return FLinearColor(0.80f, 0.94f, 1.00f, 1.0f);
	case GalaxyStarClass::NeutronStar:
		return FLinearColor(0.78f, 0.56f, 1.00f, 1.0f);
	case GalaxyStarClass::BlackHole:
		return FLinearColor(0.02f, 0.02f, 0.03f, 1.0f);
	}
	return ColText;
}

FString StarLabel(GalaxyStarClass Star)
{
	switch (Star)
	{
	case GalaxyStarClass::RedDwarf:
		return TEXT("红矮星");
	case GalaxyStarClass::Orange:
		return TEXT("橙星");
	case GalaxyStarClass::Yellow:
		return TEXT("黄星");
	case GalaxyStarClass::White:
		return TEXT("白星");
	case GalaxyStarClass::Blue:
		return TEXT("蓝星");
	case GalaxyStarClass::BrownDwarf:
		return TEXT("棕矮星");
	case GalaxyStarClass::WhiteDwarf:
		return TEXT("白矮星");
	case GalaxyStarClass::NeutronStar:
		return TEXT("中子星");
	case GalaxyStarClass::BlackHole:
		return TEXT("黑洞");
	}
	return TEXT("未知");
}

/// 遗迹与次恒星的一句话说明（详情面板用）；普通恒星返回空。
FString StarNote(GalaxyStarClass Star)
{
	switch (Star)
	{
	case GalaxyStarClass::BrownDwarf:
		return TEXT("亚恒星：几乎不发光，只有冰 / 气态行星");
	case GalaxyStarClass::WhiteDwarf:
		return TEXT("白矮星：暗而热，周围有金属碎屑带");
	case GalaxyStarClass::NeutronStar:
		return TEXT("中子星：脉冲星，无可见光，至多 1 颗小行星");
	case GalaxyStarClass::BlackHole:
		return TEXT("黑洞：无行星，只有吸积盘（稀有矿 / 反物质）");
	default:
		break;
	}
	return FString();
}

FString PlanetKindLabel(GalaxyPlanetKind Kind)
{
	switch (Kind)
	{
	case GalaxyPlanetKind::Rocky:
		return TEXT("岩质");
	case GalaxyPlanetKind::Lava:
		return TEXT("熔岩");
	case GalaxyPlanetKind::Ice:
		return TEXT("冰");
	case GalaxyPlanetKind::GasGiant:
		return TEXT("气态");
	}
	return TEXT("未知");
}

FString NebulaKindLabel(GalaxyNebulaKind Kind)
{
	switch (Kind)
	{
	case GalaxyNebulaKind::Emission:
		return TEXT("发射星云");
	case GalaxyNebulaKind::Planetary:
		return TEXT("行星状星云");
	case GalaxyNebulaKind::SupernovaRemnant:
		return TEXT("超新星遗迹");
	case GalaxyNebulaKind::Dark:
		return TEXT("暗星云");
	}
	return TEXT("未知");
}

FLinearColor NebulaColor(GalaxyNebulaKind Kind)
{
	switch (Kind)
	{
	case GalaxyNebulaKind::Emission:
		return FLinearColor(1.00f, 0.38f, 0.50f, 1.0f);
	case GalaxyNebulaKind::Planetary:
		return FLinearColor(0.40f, 0.95f, 0.82f, 1.0f);
	case GalaxyNebulaKind::SupernovaRemnant:
		return FLinearColor(0.98f, 0.76f, 0.36f, 1.0f);
	case GalaxyNebulaKind::Dark:
		return FLinearColor(0.42f, 0.44f, 0.52f, 1.0f);
	}
	return ColDim;
}

/// 挂靠在某个系统上的星云（没有则 nullptr）。
const GalaxyNebula* NebulaHostedBy(const GalaxyMap& Galaxy, std::uint16_t SystemId)
{
	for (const GalaxyNebula& Nebula : Galaxy.Nebulae)
	{
		if (Nebula.HostId == SystemId)
		{
			return &Nebula;
		}
	}
	return nullptr;
}

FString SystemName(const GalaxyMap& Galaxy, int32 Index)
{
	if (Index < 0 || Index >= static_cast<int32>(Galaxy.Systems.size()))
	{
		return FString();
	}
	return FString(UTF8_TO_TCHAR(Galaxy.Systems[Index].Name.c_str()));
}

FString NebulaName(const GalaxyNebula& Nebula)
{
	return FString(UTF8_TO_TCHAR(Nebula.Name.c_str()));
}

/// 矿床 item key → 中文名（数据表里查不到就退回原始 key，别让面板出现空白）。
FString ItemLabel(const char* Key)
{
	if (Key == nullptr || Key[0] == '\0')
	{
		return FString(TEXT("?"));
	}
	const World::Data::ItemDef* Def = World::Data::FindItemDef(std::string(Key));
	if (Def == nullptr || Def->Name.empty())
	{
		return FString(UTF8_TO_TCHAR(Key));
	}
	return FString(UTF8_TO_TCHAR(std::string(Def->Name).c_str()));
}

/// 矿体列表文本：「铁矿 富3、铜矿 富2」；没有矿返回「无矿」。
FString DepositsText(std::uint8_t Count, const GalaxyDeposit* Deposits)
{
	FString Text;
	for (int32 Index = 0; Index < static_cast<int32>(Count) && Index < World::Space::GalaxyMaxDepositsPerBody; ++Index)
	{
		if (!Text.IsEmpty())
		{
			Text += TEXT("、");
		}
		Text += FString::Printf(TEXT("%s 富%d"), *ItemLabel(Deposits[Index].ItemKey),
								static_cast<int32>(Deposits[Index].Richness));
	}
	if (Text.IsEmpty())
	{
		return FString(TEXT("无矿"));
	}
	return Text;
}

/// 邻接航线列表文本：「#1, #3」。
FString NeighbourText(const GalaxyMap& Galaxy, std::uint16_t Id)
{
	FString Text;
	for (const GalaxyLane& Lane : Galaxy.Lanes)
	{
		int32 Other = -1;
		if (Lane.A == Id)
		{
			Other = static_cast<int32>(Lane.B);
		}
		else if (Lane.B == Id)
		{
			Other = static_cast<int32>(Lane.A);
		}
		if (Other < 0)
		{
			continue;
		}
		if (!Text.IsEmpty())
		{
			Text += TEXT(", ");
		}
		Text += FString::Printf(TEXT("#%d"), Other);
	}
	if (Text.IsEmpty())
	{
		return FString(TEXT("无"));
	}
	return Text;
}

/// 路线摘要：「3 跳 · 2750 tick（约 275 秒）」。
FString RouteSummary(const GalaxyRoute& Route)
{
	if (!Route.bFound)
	{
		return FString(TEXT("无航线"));
	}
	if (Route.Path.size() <= 1)
	{
		return FString(TEXT("0 跳（所选即家星系）"));
	}
	return FString::Printf(TEXT("%d 跳 · %d tick · 约 %d 秒"),
						   static_cast<int32>(Route.Path.size()) - 1, Route.TravelTicks,
						   Route.TravelTicks / 10);
}

/// 把刚烘好的纹理包成 Image 画刷（ImageSize 用像素尺寸，绘制时由几何拉伸）。
FSlateBrush MakeImageBrush(UTexture2D* Texture)
{
	FSlateBrush Brush;
	Brush.DrawAs = ESlateBrushDrawType::Image;
	Brush.TintColor = FSlateColor(FLinearColor::White);
	if (Texture != nullptr)
	{
		Brush.ImageSize = FVector2D(static_cast<float>(Texture->GetSizeX()),
									static_cast<float>(Texture->GetSizeY()));
		Brush.SetResourceObject(Texture);
	}
	return Brush;
}

constexpr int32 StarClassCount = 9;
constexpr int32 NebulaKindCount = 4;

} // namespace

void UFactoryGalaxyMapWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	SetVisibility(ESlateVisibility::Collapsed);
	if (WidgetTree == nullptr)
	{
		return;
	}
	if (WidgetTree->RootWidget == nullptr)
	{
		UCanvasPanel* Root = WidgetTree->ConstructWidget<UCanvasPanel>(
			UCanvasPanel::StaticClass(), TEXT("GalaxyRoot"));
		if (Root != nullptr)
		{
			WidgetTree->RootWidget = Root;
			// 全屏背板：不透明底色，并接住鼠标点击（气泡到本 widget）。
			UBorder* Backdrop =
				WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("GalaxyBackdrop"));
			if (Backdrop != nullptr)
			{
				Backdrop->SetBrushColor(ColBg);
				Backdrop->SetVisibility(ESlateVisibility::Visible);
				if (UCanvasPanelSlot* PanelSlot = Root->AddChildToCanvas(Backdrop))
				{
					PanelSlot->SetAnchors(FAnchors(0.0f, 0.0f, 1.0f, 1.0f));
					PanelSlot->SetOffsets(FMargin(0.0f));
					PanelSlot->SetZOrder(0);
				}
			}
		}
	}
}

void UFactoryGalaxyMapWidget::SetGalaxyVisible(bool bVisible)
{
	bOpen = bVisible;
	SetVisibility(bVisible ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	if (bVisible)
	{
		InvalidateLayoutAndVolatility();
	}
}

void UFactoryGalaxyMapWidget::SetMap(const GalaxyMap& InMap)
{
	Map = InMap;
	const uint64 NewChecksum = Map.Checksum();
	const bool bMapChanged = (NewChecksum != MapChecksum) || (PhotoSystemCount != GetSystemCount());
	MapChecksum = NewChecksum;

	SelectedSystem = (static_cast<std::size_t>(Map.HomeId) < Map.Systems.size())
						 ? static_cast<int32>(Map.HomeId)
						 : INDEX_NONE;
	HoveredSystem = INDEX_NONE;
	ForcedHoverSystem = INDEX_NONE;
	SelectionArtSystem = INDEX_NONE;

	RebuildRoute();
	RebuildStatus();

	if (bMapChanged || SystemTextures.Num() != GetSystemCount())
	{
		RebuildSystemPhotos();
		RebuildBackdrop();
	}
	if (SelectedSystem != INDEX_NONE)
	{
		RebuildSelectionArt();
	}
	InvalidateLayoutAndVolatility();
}

void UFactoryGalaxyMapWidget::SelectSystem(int32 SystemId)
{
	const int32 NewSelection = (SystemId >= 0 && SystemId < GetSystemCount()) ? SystemId : INDEX_NONE;
	SelectedSystem = NewSelection;
	RebuildRoute();
	RebuildStatus();
	RebuildSelectionArt();
	InvalidateLayoutAndVolatility();
}

void UFactoryGalaxyMapWidget::SetHoveredSystem(int32 SystemId)
{
	const int32 NewHover = (SystemId >= 0 && SystemId < GetSystemCount()) ? SystemId : INDEX_NONE;
	if (HoveredSystem == NewHover)
	{
		return;
	}
	HoveredSystem = NewHover;
	// 悬浮态只影响绘制，不重建纹理；重排一次即可让 NativePaint 重跑。
	InvalidateLayoutAndVolatility();
}

void UFactoryGalaxyMapWidget::SetForcedHover(int32 SystemId)
{
	const int32 NewHover = (SystemId >= 0 && SystemId < GetSystemCount()) ? SystemId : INDEX_NONE;
	if (ForcedHoverSystem == NewHover)
	{
		return;
	}
	ForcedHoverSystem = NewHover;
	InvalidateLayoutAndVolatility();
}

void UFactoryGalaxyMapWidget::RebuildRoute()
{
	Route = GalaxyRoute();
	if (SelectedSystem < 0 || Map.Systems.empty())
	{
		return;
	}
	if (static_cast<std::size_t>(Map.HomeId) >= Map.Systems.size())
	{
		return;
	}
	Route = World::Space::FindGalaxyRoute(Map, Map.HomeId, static_cast<std::uint16_t>(SelectedSystem));
}

void UFactoryGalaxyMapWidget::RebuildStatus()
{
	if (Map.Systems.empty())
	{
		StatusLine = TEXT("星图：没有星系");
		return;
	}
	if (SelectedSystem < 0)
	{
		StatusLine = FString::Printf(TEXT("星图 %d 个星系 · 未选中"), GetSystemCount());
		return;
	}
	StatusLine = FString::Printf(TEXT("星系 #%03d %s · 家→所选 %s"), SelectedSystem,
								 *SystemName(Map, SelectedSystem), *RouteSummary(Route));
}

void UFactoryGalaxyMapWidget::RebuildBackdrop()
{
	const uint32 Seed = static_cast<uint32>(Map.Seed) * 2654435761u ^
						static_cast<uint32>(MapChecksum & 0xFFFFFFFFull);
	BackdropTexture = World::GalaxyArt::BakeStarfield(1280, 720, Seed);
	BackdropBrush = MakeImageBrush(BackdropTexture);
}

void UFactoryGalaxyMapWidget::RebuildSystemPhotos()
{
	SystemTextures.Reset();
	SystemBrushes.Reset();
	SystemTextures.Reserve(GetSystemCount());
	SystemBrushes.Reserve(GetSystemCount());
	for (int32 Index = 0; Index < GetSystemCount(); ++Index)
	{
		const GalaxySystem& Sys = Map.Systems[Index];
		const GalaxyNebula* Hosted = NebulaHostedBy(Map, Sys.Id);
		const uint32 Salt = static_cast<uint32>(Map.Seed) * 2246822519u ^
							static_cast<uint32>(Sys.Id) * 3266489917u;
		UTexture2D* Texture = World::GalaxyArt::BakeSystemShot(
			Sys, Hosted, World::GalaxyArt::EGalaxyShot::Cameo, 96, 96, Salt);
		SystemTextures.Add(Texture);
		SystemBrushes.Add(MakeImageBrush(Texture));
	}
	PhotoChecksum = MapChecksum;
	PhotoSystemCount = GetSystemCount();
}

void UFactoryGalaxyMapWidget::RebuildSelectionArt()
{
	if (SelectionArtSystem == SelectedSystem && !PlanetTextures.IsEmpty())
	{
		return;
	}
	HeroTexture = nullptr;
	HeroBrush = FSlateBrush();
	PlanetTextures.Reset();
	PlanetBrushes.Reset();
	SelectionArtSystem = INDEX_NONE;

	if (SelectedSystem < 0 || SelectedSystem >= GetSystemCount())
	{
		return;
	}

	const GalaxySystem& Sys = Map.Systems[SelectedSystem];
	const GalaxyNebula* Hosted = NebulaHostedBy(Map, Sys.Id);
	const uint32 Salt = static_cast<uint32>(Map.Seed) * 2654435761u ^
						static_cast<uint32>(Sys.Id) * 40503u;
	HeroTexture = World::GalaxyArt::BakeSystemShot(Sys, Hosted, World::GalaxyArt::EGalaxyShot::Hero,
												   576, 240, Salt);
	HeroBrush = MakeImageBrush(HeroTexture);

	for (int32 PlanetIndex = 0; PlanetIndex < static_cast<int32>(Sys.PlanetCount); ++PlanetIndex)
	{
		UTexture2D* Texture = World::GalaxyArt::BakePlanetChip(
			Sys.Planets[PlanetIndex], 72, Salt ^ (static_cast<uint32>(PlanetIndex) * 0x9E3779B9u));
		PlanetTextures.Add(Texture);
		PlanetBrushes.Add(MakeImageBrush(Texture));
	}
	SelectionArtSystem = SelectedSystem;
}

void UFactoryGalaxyMapWidget::ComputeSpots(const FVector2D& LocalSize) const
{
	CachedLocalSize = LocalSize;
	Spots.Reset();
	const int32 Count = GetSystemCount();
	if (Count <= 0)
	{
		return;
	}

	const FGalaxyLayout L = MakeLayout(LocalSize, Map.RadiusUnits);
	Spots.Reserve(Count);
	for (const GalaxySystem& Sys : Map.Systems)
	{
		FGalaxyMapSpot Spot;
		Spot.Position = FVector2D(L.CenterX + static_cast<float>(Sys.X) * L.Scale,
								  L.CenterY - static_cast<float>(Sys.Y) * L.Scale);
		Spot.Radius = 14.0f;
		Spots.Add(Spot);
	}

	// 照片半径 = 最近邻间距的 42%（同一张星图里互不重叠，64 星系时自动变小）。
	for (int32 A = 0; A < Count; ++A)
	{
		float Nearest = TNumericLimits<float>::Max();
		for (int32 B = 0; B < Count; ++B)
		{
			if (A == B)
			{
				continue;
			}
			Nearest = FMath::Min(Nearest, static_cast<float>(
											 FVector2D::Distance(Spots[A].Position, Spots[B].Position)));
		}
		if (Nearest < TNumericLimits<float>::Max())
		{
			Spots[A].Radius = FMath::Clamp(Nearest * 0.42f, 13.0f, 34.0f);
		}
	}
}

int32 UFactoryGalaxyMapWidget::HitTestSystem(const FVector2D& LocalPosition) const
{
	int32 Best = INDEX_NONE;
	float BestDistance = TNumericLimits<float>::Max();
	for (int32 Index = 0; Index < Spots.Num(); ++Index)
	{
		const float Distance = static_cast<float>(FVector2D::Distance(LocalPosition, Spots[Index].Position));
		if (Distance <= Spots[Index].Radius + 6.0f && Distance < BestDistance)
		{
			BestDistance = Distance;
			Best = Index;
		}
	}
	return Best;
}

int32 UFactoryGalaxyMapWidget::ProbeHitTest(int32 SystemIndex) const
{
	if (!Spots.IsValidIndex(SystemIndex))
	{
		return INDEX_NONE;
	}
	return HitTestSystem(Spots[SystemIndex].Position);
}

FReply UFactoryGalaxyMapWidget::NativeOnMouseButtonDown(const FGeometry& InGeometry,
													   const FPointerEvent& InMouseEvent)
{
	if (!bOpen || InMouseEvent.GetEffectingButton() != EKeys::LeftMouseButton)
	{
		return FReply::Unhandled();
	}
	ComputeSpots(InGeometry.GetLocalSize());
	const int32 Hit = HitTestSystem(InGeometry.AbsoluteToLocal(InMouseEvent.GetScreenSpacePosition()));
	if (Hit != INDEX_NONE)
	{
		SelectSystem(Hit);
		SetHoveredSystem(Hit);
		return FReply::Handled();
	}
	return FReply::Unhandled();
}

FReply UFactoryGalaxyMapWidget::NativeOnMouseMove(const FGeometry& InGeometry,
												 const FPointerEvent& InMouseEvent)
{
	if (!bOpen)
	{
		return FReply::Unhandled();
	}
	ComputeSpots(InGeometry.GetLocalSize());
	const int32 Hit = HitTestSystem(InGeometry.AbsoluteToLocal(InMouseEvent.GetScreenSpacePosition()));
	SetHoveredSystem(Hit);
	return FReply::Unhandled();
}

void UFactoryGalaxyMapWidget::NativeOnMouseLeave(const FPointerEvent& InMouseEvent)
{
	(void)InMouseEvent;
	SetHoveredSystem(INDEX_NONE);
}

int32 UFactoryGalaxyMapWidget::NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry,
										   const FSlateRect& MyCullingRect,
										   FSlateWindowElementList& OutDrawElements, int32 LayerId,
										   const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const
{
	(void)Args;
	(void)MyCullingRect;
	(void)InWidgetStyle;
	(void)bParentEnabled;
	if (!bOpen)
	{
		return LayerId;
	}

	const FVector2D LocalSize = AllottedGeometry.GetLocalSize();
	ComputeSpots(LocalSize);
	const FGalaxyLayout L = MakeLayout(LocalSize, Map.RadiusUnits);
	const FSlateBrush* WhiteBrush = FCoreStyle::Get().GetBrush("WhiteBrush");

	auto MakeGeometry = [&AllottedGeometry](const FVector2D& Position, const FVector2D& Size)
	{ return AllottedGeometry.ToPaintGeometry(Size, FSlateLayoutTransform(Position)); };

	auto DrawBox = [&](const FVector2D& Position, const FVector2D& Size, const FLinearColor& Color,
					   int32 ExtraLayer = 0)
	{
		FSlateDrawElement::MakeBox(OutDrawElements, LayerId + ExtraLayer, MakeGeometry(Position, Size),
								   WhiteBrush, ESlateDrawEffect::None, Color);
	};

	auto DrawImage = [&](const FSlateBrush* Brush, const FVector2D& Position, const FVector2D& Size,
						 const FLinearColor& Color, int32 ExtraLayer = 0)
	{
		if (Brush == nullptr || Brush->GetResourceObject() == nullptr)
		{
			return;
		}
		FSlateDrawElement::MakeBox(OutDrawElements, LayerId + ExtraLayer, MakeGeometry(Position, Size),
								   Brush, ESlateDrawEffect::None, Color);
	};

	auto DrawLine = [&](const FVector2D& From, const FVector2D& To, const FLinearColor& Color,
						float Thickness, int32 ExtraLayer = 0)
	{
		TArray<FVector2D> Points;
		Points.Add(From);
		Points.Add(To);
		FSlateDrawElement::MakeLines(OutDrawElements, LayerId + ExtraLayer,
									 AllottedGeometry.ToPaintGeometry(), Points, ESlateDrawEffect::None,
									 Color, true, Thickness);
	};

	auto DrawCircle = [&](const FVector2D& Center, float Radius, const FLinearColor& Color,
						  float Thickness, int32 ExtraLayer = 0)
	{
		TArray<FVector2D> Points;
		constexpr int32 Segments = 40;
		Points.Reserve(Segments + 1);
		for (int32 Index = 0; Index <= Segments; ++Index)
		{
			const float Angle = (2.0f * PI * static_cast<float>(Index)) / static_cast<float>(Segments);
			Points.Add(Center + FVector2D(FMath::Cos(Angle), FMath::Sin(Angle)) * Radius);
		}
		FSlateDrawElement::MakeLines(OutDrawElements, LayerId + ExtraLayer,
									 AllottedGeometry.ToPaintGeometry(), Points, ESlateDrawEffect::None,
									 Color, true, Thickness);
	};

	auto DrawText = [&](const FString& Text, const FVector2D& Position, float FontSize,
						const FLinearColor& Color, int32 ExtraLayer = 0, bool bHeavy = false)
	{
		const FSlateFontInfo Font =
			bHeavy ? FactoryUI::MakeHeavyFont(static_cast<int32>(FontSize))
				   : FactoryUI::MakeFont(static_cast<int32>(FontSize));
		const FVector2D Size(FMath::Max(24.0f, Text.Len() * FontSize * 1.06f + FontSize),
							 FontSize * 1.95f);
		FSlateDrawElement::MakeText(OutDrawElements, LayerId + ExtraLayer,
									AllottedGeometry.ToPaintGeometry(Size, FSlateLayoutTransform(Position)),
									Text, Font, ESlateDrawEffect::None, Color);
	};

	auto DrawTextRight = [&](const FString& Text, float RightX, float Y, float FontSize,
							 const FLinearColor& Color, int32 ExtraLayer = 0, bool bHeavy = false)
	{
		DrawText(Text, FVector2D(RightX - MeasureTextWidth(Text, FontSize), Y), FontSize, Color,
				 ExtraLayer, bHeavy);
	};

	auto DrawTitlePlate = [&](const FString& Text, const FVector2D& Position, float FontSize,
							  int32 ExtraLayer)
	{
		const float TextWidth = MeasureTextWidth(Text, FontSize) + FontSize * 0.55f;
		const float PadX = FontSize * 0.42f;
		DrawBox(FVector2D(Position.X - PadX, Position.Y - FontSize * 0.18f),
				FVector2D(TextWidth + PadX * 2.0f, FontSize * 1.7f + 4.0f), FactoryUI::ColorTitlePlate,
				ExtraLayer);
		DrawText(Text, FVector2D(Position.X, Position.Y - FontSize * 0.26f), FontSize,
				 FactoryUI::ColorTitleInk, ExtraLayer + 1, FontSize >= 26.0f);
	};

	// ---- 0) 星空底图 -----------------------------------------------------
	DrawImage(&BackdropBrush, FVector2D::ZeroVector, LocalSize, FLinearColor::White, 0);
	DrawBox(FVector2D::ZeroVector, LocalSize, FLinearColor(0.004f, 0.008f, 0.014f, 0.55f), 1);

	// ---- 1) 顶栏 ---------------------------------------------------------
	{
		const FString TitleText = TEXT("星图  G A L A X Y   M A P");
		constexpr float TitleFont = 27.0f;
		const float TitleRight = 24.0f + MeasureTextWidth(TitleText, TitleFont) +
								 TitleFont * 0.55f + TitleFont * 0.42f;
		DrawTitlePlate(TitleText, FVector2D(24.0f, 16.0f), TitleFont, 2);

		const float TextX = TitleRight + 26.0f;
		DrawText(FString::Printf(TEXT("seed %u · 算法 v%u · %d 星系 · %d 航线 · %d 星云 · 校验和 %016llx"),
								 Map.Seed, Map.AlgorithmVersion, GetSystemCount(), GetLaneCount(),
								 static_cast<int32>(Map.Nebulae.size()),
								 static_cast<unsigned long long>(MapChecksum)),
				 FVector2D(TextX, 17.0f), 15.0f, ColDim, 4);
		DrawText(TEXT("悬浮看名称 · 左键看详情 · 金环 = 家星系 · 金线 = 家到所选航线 · world.galaxy close 关闭"),
				 FVector2D(TextX, 48.0f), 13.0f, FLinearColor(0.62f, 0.72f, 0.80f, 1.0f), 4);
	}

	if (GetSystemCount() <= 0)
	{
		DrawText(TEXT("星图为空：用 world.galaxy gen <seed> <count> 生成一张新星图"),
				 FVector2D(24.0f, 140.0f), 18.0f, ColDim, 4);
		return LayerId + 4;
	}

	// ---- 2) 星图区底色 / 星云 / 网格 -------------------------------------
	DrawBox(FVector2D(L.MapX, L.MapY), FVector2D(L.MapW, L.MapH), FLinearColor(0.006f, 0.010f, 0.016f, 0.42f), 2);
	DrawBox(FVector2D(L.MapX, L.MapY), FVector2D(L.MapW, 2.0f), FLinearColor(0.78f, 1.0f, 0.16f, 0.55f), 3);

	for (const GalaxyNebula& Nebula : Map.Nebulae)
	{
		const FVector2D Center(L.CenterX + static_cast<float>(Nebula.X) * L.Scale,
							   L.CenterY - static_cast<float>(Nebula.Y) * L.Scale);
		const float Radius = FMath::Max(20.0f, static_cast<float>(Nebula.RadiusUnits) * L.Scale);
		const FLinearColor Tint = NebulaColor(Nebula.Kind);
		for (int32 Ring = 0; Ring < 4; ++Ring)
		{
			const float RingRadius = Radius * (0.40f + 0.20f * static_cast<float>(Ring));
			DrawCircle(Center, RingRadius,
					   FLinearColor(Tint.R, Tint.G, Tint.B, 0.22f - 0.045f * static_cast<float>(Ring)),
					   1.0f, 3);
		}
	}

	DrawCircle(FVector2D(L.CenterX, L.CenterY), L.RadiusPx, ColGrid, 1.0f, 3);
	DrawCircle(FVector2D(L.CenterX, L.CenterY), L.RadiusPx * 0.5f, ColGrid, 1.0f, 3);
	DrawLine(FVector2D(L.CenterX - L.RadiusPx, L.CenterY), FVector2D(L.CenterX + L.RadiusPx, L.CenterY),
			 ColGrid, 1.0f, 3);
	DrawLine(FVector2D(L.CenterX, L.CenterY - L.RadiusPx), FVector2D(L.CenterX, L.CenterY + L.RadiusPx),
			 ColGrid, 1.0f, 3);

	// ---- 3) 航线 + 家→所选路线 -------------------------------------------
	for (const GalaxyLane& Lane : Map.Lanes)
	{
		if (static_cast<int32>(Lane.A) >= Spots.Num() || static_cast<int32>(Lane.B) >= Spots.Num())
		{
			continue;
		}
		DrawLine(Spots[Lane.A].Position, Spots[Lane.B].Position, ColLane, 1.2f, 4);
	}

	if (Route.bFound && Route.Path.size() > 1)
	{
		for (std::size_t Index = 0; Index + 1 < Route.Path.size(); ++Index)
		{
			const int32 From = static_cast<int32>(Route.Path[Index]);
			const int32 To = static_cast<int32>(Route.Path[Index + 1]);
			if (From >= Spots.Num() || To >= Spots.Num())
			{
				continue;
			}
			DrawLine(Spots[From].Position, Spots[To].Position, ColRoute, 2.6f, 5);
		}
	}

	// ---- 4) 星系照片 -----------------------------------------------------
	const int32 Hovered = EffectiveHover();
	for (int32 Index = 0; Index < Spots.Num(); ++Index)
	{
		const bool bHovered = (Index == Hovered);
		const float Radius = Spots[Index].Radius * (bHovered ? 1.10f : 1.0f);
		const FVector2D Center = Spots[Index].Position;
		const FSlateBrush* Brush = SystemBrushes.IsValidIndex(Index) ? &SystemBrushes[Index] : nullptr;
		DrawImage(Brush, Center - FVector2D(Radius, Radius), FVector2D(Radius * 2.0f, Radius * 2.0f),
				  FLinearColor::White, 6);
		// 相框：外圈压暗让照片从星空里浮出来，内圈用恒星色提示类型。
		DrawCircle(Center, Radius + 0.6f, FLinearColor(0.0f, 0.0f, 0.0f, 0.50f), 1.0f, 7);
		const FLinearColor Frame = StarColor(Map.Systems[Index].Star);
		DrawCircle(Center, Radius - 0.4f,
				   FLinearColor(Frame.R * 0.62f + 0.06f, Frame.G * 0.62f + 0.08f,
								Frame.B * 0.62f + 0.10f, 0.62f),
				   1.2f, 7);
	}

	// ---- 5) 家 / 所选 / 悬浮 的环与名字 ----------------------------------
	// 名字统一做成小块铭牌：照片底色复杂，纯文字压在星空上读不清。
	auto DrawSpotLabel = [&](const FString& Text, const FVector2D& Center, float Radius,
							 const FLinearColor& Color, int32 Layer)
	{
		constexpr float LabelFont = 13.0f;
		const float PlateW = MeasureTextWidth(Text, LabelFont) + 14.0f;
		constexpr float PlateH = 20.0f;
		float X = Center.X + Radius + 6.0f;
		if (X + PlateW > L.PanelX - 8.0f)
		{
			X = Center.X - Radius - 6.0f - PlateW;
		}
		X = FMath::Max(L.MapX + 4.0f, X);
		const float Y = Center.Y - PlateH * 0.5f;
		DrawBox(FVector2D(X, Y), FVector2D(PlateW, PlateH), FLinearColor(0.010f, 0.030f, 0.048f, 0.88f), Layer);
		DrawBox(FVector2D(X, Y), FVector2D(2.0f, PlateH), Color, Layer);
		DrawText(Text, FVector2D(X + 8.0f, Y + 1.0f), LabelFont, Color, Layer + 1);
	};

	for (int32 Index = 0; Index < Spots.Num(); ++Index)
	{
		const GalaxySystem& Sys = Map.Systems[Index];
		const FVector2D Center = Spots[Index].Position;
		const float Radius = Spots[Index].Radius;
		if (Sys.bHome)
		{
			DrawCircle(Center, Radius + 4.0f, ColHome, 1.6f, 8);
			DrawSpotLabel(SystemName(Map, Index), Center, Radius + 4.0f, ColHome, 10);
		}
		if (Index == SelectedSystem)
		{
			DrawCircle(Center, Radius + 6.0f, ColSelect, 2.2f, 9);
			const float Tick = 5.0f;
			const float Reach = Radius + 9.0f;
			DrawLine(Center + FVector2D(-Reach, -Reach), Center + FVector2D(-Reach + Tick, -Reach), ColSelect, 2.0f, 9);
			DrawLine(Center + FVector2D(-Reach, -Reach), Center + FVector2D(-Reach, -Reach + Tick), ColSelect, 2.0f, 9);
			DrawLine(Center + FVector2D(Reach, -Reach), Center + FVector2D(Reach - Tick, -Reach), ColSelect, 2.0f, 9);
			DrawLine(Center + FVector2D(Reach, -Reach), Center + FVector2D(Reach, -Reach + Tick), ColSelect, 2.0f, 9);
			DrawLine(Center + FVector2D(-Reach, Reach), Center + FVector2D(-Reach + Tick, Reach), ColSelect, 2.0f, 9);
			DrawLine(Center + FVector2D(-Reach, Reach), Center + FVector2D(-Reach, Reach - Tick), ColSelect, 2.0f, 9);
			DrawLine(Center + FVector2D(Reach, Reach), Center + FVector2D(Reach - Tick, Reach), ColSelect, 2.0f, 9);
			DrawLine(Center + FVector2D(Reach, Reach), Center + FVector2D(Reach, Reach - Tick), ColSelect, 2.0f, 9);
			if (!Sys.bHome)
			{
				DrawSpotLabel(SystemName(Map, Index), Center, Radius + 6.0f, ColSelect, 11);
			}
		}
		if (Index == Hovered && Index != SelectedSystem)
		{
			DrawCircle(Center, Radius + 3.0f, ColLime, 2.0f, 9);
		}
	}

	// ---- 6) 悬浮名牌 -----------------------------------------------------
	if (Hovered >= 0 && Hovered < Spots.Num())
	{
		const GalaxySystem& Sys = Map.Systems[Hovered];
		const FString Name = SystemName(Map, Hovered);
		const FString Meta = FString::Printf(TEXT("%s%s · %d 行星 · %d 带 · 输出 %d%%"),
											 Sys.bHome ? TEXT("家星系 · ") : TEXT(""),
											 *StarLabel(Sys.Star), static_cast<int32>(Sys.PlanetCount),
											 static_cast<int32>(Sys.BeltCount),
											 World::Space::GalaxyStarOutputPercent(Sys.Star));
		constexpr float NameSize = 16.0f;
		constexpr float MetaSize = 11.0f;
		const float PlateW = FMath::Max(MeasureTextWidth(Name, NameSize),
										MeasureTextWidth(Meta, MetaSize)) + 24.0f;
		constexpr float PlateH = 46.0f;
		const FVector2D Center = Spots[Hovered].Position;
		// 默认贴在照片右侧、垂直居中；右边放不下就翻到左侧，尽量不压住别的照片。
		constexpr float Gap = 10.0f;
		float PlateX = Center.X + Spots[Hovered].Radius + Gap;
		if (PlateX + PlateW > L.PanelX - 8.0f)
		{
			PlateX = Center.X - Spots[Hovered].Radius - Gap - PlateW;
		}
		PlateX = FMath::Clamp(PlateX, L.MapX + 4.0f, L.PanelX - PlateW - 8.0f);
		const float PlateY = FMath::Clamp(Center.Y - PlateH * 0.5f, L.MapY + 4.0f,
										  L.MapY + L.MapH - PlateH - 4.0f);
		DrawBox(FVector2D(PlateX, PlateY), FVector2D(PlateW, PlateH), FLinearColor(0.010f, 0.030f, 0.050f, 0.95f), 12);
		DrawBox(FVector2D(PlateX, PlateY), FVector2D(PlateW, 2.0f), Sys.bHome ? ColHome : ColLime, 13);
		DrawBox(FVector2D(PlateX, PlateY), FVector2D(2.0f, PlateH), Sys.bHome ? ColHome : ColLime, 13);
		DrawText(Name, FVector2D(PlateX + 12.0f, PlateY + 6.0f), NameSize, ColText, 13, true);
		DrawText(Meta, FVector2D(PlateX + 12.0f, PlateY + 27.0f), MetaSize, ColDim, 13);
	}

	// ---- 7) 图例 ---------------------------------------------------------
	{
		float LegendX = L.MapX;
		for (int32 ClassIndex = 0; ClassIndex < StarClassCount; ++ClassIndex)
		{
			const GalaxyStarClass Star = static_cast<GalaxyStarClass>(ClassIndex);
			DrawCircle(FVector2D(LegendX + 5.0f, L.LegendY + 8.0f), 4.0f, ReadableOnDark(StarColor(Star), 0.55f),
					   2.0f, 8);
			const FString Label = StarLabel(Star);
			DrawText(Label, FVector2D(LegendX + 15.0f, L.LegendY), 13.0f, ColDim, 8);
			LegendX += 15.0f + MeasureTextWidth(Label, 13.0f) + 20.0f;
		}
		float NebulaX = FMath::Max(LegendX + 16.0f, L.MapX + L.MapW - 470.0f);
		for (int32 KindIndex = 0; KindIndex < NebulaKindCount; ++KindIndex)
		{
			const GalaxyNebulaKind Kind = static_cast<GalaxyNebulaKind>(KindIndex);
			DrawCircle(FVector2D(NebulaX + 5.0f, L.LegendY + 8.0f), 4.0f, NebulaColor(Kind), 2.0f, 8);
			const FString Label = NebulaKindLabel(Kind);
			DrawText(Label, FVector2D(NebulaX + 15.0f, L.LegendY), 13.0f, ColDim, 8);
			NebulaX += 15.0f + MeasureTextWidth(Label, 13.0f) + 24.0f;
			if (NebulaX > L.MapX + L.MapW)
			{
				break;
			}
		}
	}

	// ---- 8) 右侧详情面板 -------------------------------------------------
	const float Pad = 18.0f;
	const float InnerX = L.PanelX + Pad;
	const float InnerW = L.PanelW - Pad * 2.0f;
	DrawBox(FVector2D(L.PanelX, L.PanelY), FVector2D(L.PanelW, L.PanelH), ColPanel, 2);
	DrawBox(FVector2D(L.PanelX, L.PanelY), FVector2D(L.PanelW, 2.0f), FLinearColor(0.78f, 1.0f, 0.16f, 0.85f), 3);

	if (SelectedSystem < 0 || SelectedSystem >= GetSystemCount())
	{
		DrawTitlePlate(TEXT("星系详情   S Y S T E M"), FVector2D(InnerX, L.PanelY + Pad), 20.0f, 4);
		DrawText(TEXT("左键点击星图上的星系照片查看详情"), FVector2D(InnerX, L.PanelY + 78.0f), 15.0f, ColDim, 4);
		DrawText(TEXT("家 → 所选   未选中"), FVector2D(InnerX, L.PanelY + L.PanelH - 64.0f), 17.0f, ColDim, 4);
		return LayerId + 12;
	}

	const GalaxySystem& Sys = Map.Systems[SelectedSystem];
	const GalaxyNebula* Hosted = NebulaHostedBy(Map, Sys.Id);
	float Y = L.PanelY + Pad;

	// 横幅照片 + 名字条
	const float HeroW = InnerW;
	const float HeroH = HeroW / 2.4f;
	DrawImage(&HeroBrush, FVector2D(InnerX, Y), FVector2D(HeroW, HeroH), FLinearColor::White, 4);
	DrawBox(FVector2D(InnerX, Y + HeroH - 48.0f), FVector2D(HeroW, 48.0f), FLinearColor(0.0f, 0.0f, 0.0f, 0.55f), 5);
	DrawText(SystemName(Map, SelectedSystem), FVector2D(InnerX + 14.0f, Y + HeroH - 44.0f), 26.0f, ColText, 6, true);
	if (Sys.bHome)
	{
		// 小字号的粗体靠描边加厚，13 px 会糊成黑块，这里用常规字重；
		// DrawText 的字形在 FontSize*1.95 的框里垂直居中，所以基线要比视觉位置高约 0.48 em。
		const FString Badge = TEXT("家星系");
		const float BadgeFont = 14.0f;
		const float BadgeW = MeasureTextWidth(Badge, BadgeFont) + 20.0f;
		const float BadgeX = InnerX + HeroW - BadgeW - 10.0f;
		const float BadgeY = Y + 8.0f;
		DrawBox(FVector2D(BadgeX, BadgeY), FVector2D(BadgeW, 28.0f), ColLime, 6);
		DrawText(Badge, FVector2D(BadgeX + 9.0f, BadgeY + 1.0f), BadgeFont, FactoryUI::ColorTitleInk, 7);
	}
	Y += HeroH + 8.0f;

	DrawText(FString::Printf(TEXT("#%03d · %s · 输出 %d%% · 坐标 (%d, %d)"), SelectedSystem,
							 *StarLabel(Sys.Star), World::Space::GalaxyStarOutputPercent(Sys.Star), Sys.X, Sys.Y),
			 FVector2D(InnerX, Y), 13.0f, ColDim, 5);
	Y += 22.0f;
	DrawBox(FVector2D(InnerX, Y), FVector2D(InnerW, 1.0f), ColHair, 5);
	Y += 9.0f;

	auto DrawInfoRow = [&](const TCHAR* Label, const FString& Value, const FLinearColor& ValueColor)
	{
		DrawText(Label, FVector2D(InnerX, Y + 1.0f), 13.0f, ColDim, 5);
		DrawText(TruncateToWidth(Value, 14.0f, InnerW - 66.0f), FVector2D(InnerX + 64.0f, Y), 14.0f,
				 ValueColor, 5);
		Y += 23.0f;
	};

	DrawInfoRow(TEXT("恒星"), FString::Printf(TEXT("%s · 输出 %d%%"), *StarLabel(Sys.Star),
											  World::Space::GalaxyStarOutputPercent(Sys.Star)),
				ReadableOnDark(StarColor(Sys.Star)));
	const FString Note = StarNote(Sys.Star);
	if (!Note.IsEmpty())
	{
		DrawInfoRow(TEXT("特性"), Note, ColAccent);
	}
	DrawInfoRow(TEXT("航线"), FString::Printf(TEXT("%d 条 · %s"), static_cast<int32>(Map.Lanes.size()),
											  *NeighbourText(Map, Sys.Id)),
				ColText);
	if (Hosted != nullptr)
	{
		DrawInfoRow(TEXT("星云"), FString::Printf(TEXT("%s · %s · 密度%d · %s"), *NebulaName(*Hosted),
												  *NebulaKindLabel(Hosted->Kind),
												  static_cast<int32>(Hosted->Density),
												  *DepositsText(1, &Hosted->Deposit)),
					NebulaColor(Hosted->Kind));
	}

	// 天体清单（行星一行一颗，带行星小图）
	Y += 3.0f;
	DrawText(FString::Printf(TEXT("天体   %d 颗行星 · %d 条带"), static_cast<int32>(Sys.PlanetCount),
							 static_cast<int32>(Sys.BeltCount)),
			 FVector2D(InnerX, Y), 15.0f, ColLime, 5, true);
	Y += 26.0f;

	const float BottomLimit = L.PanelY + L.PanelH - 108.0f;
	const float RouteY = L.PanelY + L.PanelH - 96.0f;
	for (int32 PlanetIndex = 0; PlanetIndex < static_cast<int32>(Sys.PlanetCount); ++PlanetIndex)
	{
		if (Y + 40.0f > BottomLimit)
		{
			DrawText(TEXT("…（其余行星未列出）"), FVector2D(InnerX + 4.0f, Y), 12.0f, ColDim, 5);
			Y += 20.0f;
			break;
		}
		const GalaxyPlanet& Planet = Sys.Planets[PlanetIndex];
		constexpr float Chip = 34.0f;
		if (PlanetBrushes.IsValidIndex(PlanetIndex))
		{
			DrawImage(&PlanetBrushes[PlanetIndex], FVector2D(InnerX, Y), FVector2D(Chip, Chip),
					  FLinearColor::White, 5);
		}
		DrawText(FString::Printf(TEXT("p%d  %s · 尺寸%d"), PlanetIndex, *PlanetKindLabel(Planet.Kind),
								 static_cast<int32>(Planet.SizeTier)),
				 FVector2D(InnerX + Chip + 12.0f, Y + 1.0f), 15.0f, ColText, 6);
		DrawTextRight(TruncateToWidth(DepositsText(Planet.DepositCount, Planet.Deposits.data()), 12.0f,
									  InnerW - Chip - 126.0f),
					  InnerX + InnerW, Y + 4.0f, 12.0f, ColDim, 6);
		Y += 40.0f;
	}

	for (int32 BeltIndex = 0; BeltIndex < static_cast<int32>(Sys.BeltCount); ++BeltIndex)
	{
		if (Y + 24.0f > BottomLimit)
		{
			break;
		}
		const GalaxyBelt& Belt = Sys.Belts[BeltIndex];
		DrawText(FString::Printf(TEXT("带@%d"), static_cast<int32>(Belt.Rank)),
				 FVector2D(InnerX + 4.0f, Y), 14.0f, FLinearColor(0.86f, 0.72f, 0.42f, 1.0f), 5);
		DrawText(TruncateToWidth(DepositsText(Belt.DepositCount, Belt.Deposits.data()), 13.0f, InnerW - 70.0f),
				 FVector2D(InnerX + 64.0f, Y), 13.0f, ColDim, 5);
		Y += 23.0f;
	}

	if (Sys.PlanetCount == 0 && Sys.BeltCount == 0)
	{
		DrawText(TEXT("（该星系没有可开采天体）"), FVector2D(InnerX + 4.0f, Y), 13.0f,
				 FLinearColor(0.52f, 0.56f, 0.62f, 1.0f), 5);
		Y += 22.0f;
	}

	// 资源汇总：行星 + 条带上的矿床按种类聚合，出门前一眼看清这个星系值不值得跑
	{
		TMap<FString, int32> RichnessByKey;
		TMap<FString, int32> SlotsByKey;
		auto Accumulate = [&RichnessByKey, &SlotsByKey](std::uint8_t DepositCount,
														const GalaxyDeposit* Deposits)
		{
			for (int32 Slot = 0; Slot < static_cast<int32>(DepositCount); ++Slot)
			{
				const GalaxyDeposit& Deposit = Deposits[Slot];
				if (Deposit.Richness == 0 || Deposit.ItemKey == nullptr || Deposit.ItemKey[0] == '\0')
				{
					continue;
				}
				const FString Key = ItemLabel(Deposit.ItemKey);
				SlotsByKey.FindOrAdd(Key) += 1;
				RichnessByKey.FindOrAdd(Key) += static_cast<int32>(Deposit.Richness);
			}
		};
		for (int32 PlanetIndex = 0; PlanetIndex < static_cast<int32>(Sys.PlanetCount); ++PlanetIndex)
		{
			Accumulate(Sys.Planets[PlanetIndex].DepositCount, Sys.Planets[PlanetIndex].Deposits.data());
		}
		for (int32 BeltIndex = 0; BeltIndex < static_cast<int32>(Sys.BeltCount); ++BeltIndex)
		{
			Accumulate(Sys.Belts[BeltIndex].DepositCount, Sys.Belts[BeltIndex].Deposits.data());
		}

		TArray<TPair<FString, int32>> Rows;
		int32 TotalRichness = 0;
		for (const TPair<FString, int32>& Pair : RichnessByKey)
		{
			Rows.Add(Pair);
			TotalRichness += Pair.Value;
		}
		Rows.Sort([](const TPair<FString, int32>& A, const TPair<FString, int32>& B)
				  { return A.Value > B.Value; });

		if (Rows.Num() > 0)
		{
			Y += 8.0f;
			DrawText(FString::Printf(TEXT("资源   %d 种 · 富饶度合计 %d"), Rows.Num(), TotalRichness),
					 FVector2D(InnerX, Y), 15.0f, ColLime, 5, true);
			Y += 24.0f;
			for (const TPair<FString, int32>& Row : Rows)
			{
				if (Y + 21.0f > RouteY - 30.0f)
				{
					DrawText(TEXT("…（其余矿种未列出）"), FVector2D(InnerX + 4.0f, Y), 12.0f, ColDim, 5);
					break;
				}
				const int32 Slots = SlotsByKey.FindRef(Row.Key);
				DrawBox(FVector2D(InnerX + 2.0f, Y + 6.0f), FVector2D(6.0f, 6.0f),
						FLinearColor(0.78f, 0.62f, 0.24f, 1.0f), 5);
				DrawText(Row.Key, FVector2D(InnerX + 16.0f, Y), 13.0f, ColText, 5);
				DrawTextRight(FString::Printf(TEXT("%d 处 · 富 %d"), Slots, Row.Value), InnerX + InnerW, Y,
							  12.0f, ColDim, 5);
				Y += 21.0f;
			}
		}
	}

	// 家 → 所选：跳数 / 航程 / 路径（钉在面板底部）
	DrawBox(FVector2D(L.PanelX + 1.0f, RouteY - 14.0f), FVector2D(L.PanelW - 2.0f, 1.0f), ColHair, 5);
	DrawText(TEXT("家 → 所选"), FVector2D(InnerX, RouteY), 12.0f, ColDim, 5);
	DrawText(RouteSummary(Route), FVector2D(InnerX, RouteY + 15.0f), 18.0f,
			 Route.bFound ? ColRoute : ColDim, 6, true);
	if (Route.Path.size() > 1)
	{
		FString PathText;
		for (std::size_t Index = 0; Index < Route.Path.size(); ++Index)
		{
			if (Index > 0)
			{
				PathText += TEXT(" → ");
			}
			PathText += SystemName(Map, static_cast<int32>(Route.Path[Index]));
		}
		// 分两行画，避免长航线的终端名字被面板边缘切掉。
		const TArray<FString> PathLines = WrapText(PathText, 12.0f, InnerW, 2);
		for (int32 LineIndex = 0; LineIndex < PathLines.Num(); ++LineIndex)
		{
			DrawText(PathLines[LineIndex], FVector2D(InnerX, RouteY + 40.0f + LineIndex * 14.0f), 12.0f, ColDim, 5);
		}
	}
	DrawText(TEXT("悬浮看名称 · 左键选中 · world.galaxy close 关闭"),
			 FVector2D(InnerX, L.PanelY + L.PanelH - 26.0f), 11.0f,
			 FLinearColor(0.45f, 0.52f, 0.60f, 1.0f), 5);

	return LayerId + 12;
}
