// world - S10.2 中文 UI 主题实现。
#include "FactoryUITheme.h"

#include "FactoryGame/Core/S8/TechSlice.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/TextBlock.h"
#include "Engine/Font.h"
#include "Engine/Texture2D.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldUITheme, Log, All);

namespace FactoryUI
{
namespace
{

FString Utf8(const std::string_view& Text)
{
	return Text.empty() ? FString() : UTF8_TO_TCHAR(std::string(Text).c_str());
}

FString TechKeyToChinese(const FString& Key)
{
	const std::uint16_t TechId = World::Data::FindTechId(std::string(TCHAR_TO_UTF8(*Key)));
	return TechId == World::Data::InvalidId ? Key : TechName(TechId);
}

FString ResearchErrorText(const FString& Detail)
{
	if (Detail.Contains(TEXT("another tech is already being researched")))
	{
		return TEXT("已有另一项研究在进行中");
	}
	if (Detail.Contains(TEXT("prerequisites not researched")))
	{
		return TEXT("前置科技尚未完成");
	}
	if (Detail.Contains(TEXT("is already researched")))
	{
		return TEXT("这项科技已经解锁");
	}
	if (Detail.Contains(TEXT("no P1 tech is currently available")))
	{
		return TEXT("当前没有可研究的科技");
	}
	if (Detail.Contains(TEXT("outside the P1 tech slice")))
	{
		return TEXT("这项科技不在 P1 切片内");
	}
	return Detail;
}

} // namespace

UFont* GetChineseFont()
{
	static TWeakObjectPtr<UFont> CachedFont;
	static bool bWarned = false;
	if (CachedFont.IsValid())
	{
		return CachedFont.Get();
	}
	if (bWarned)
	{
		return nullptr;
	}

	UFont* Font = LoadObject<UFont>(
	    nullptr, TEXT("/Game/UI/Fonts/NotoSansSC-Regular_Font.NotoSansSC-Regular_Font"));
	if (Font == nullptr)
	{
		bWarned = true;
		UE_LOG(LogWorldUITheme, Warning,
		       TEXT("[S10.2] 中文字体资产缺失（/Game/UI/Fonts/NotoSansSC-Regular_Font）；"
		            "中文会缺字。请用 -run=FactoryFontImport 重新导入。"));
		return nullptr;
	}
	CachedFont = Font;
	UE_LOG(LogWorldUITheme, Display,
	       TEXT("[S10.2] 中文字体已载入：Noto Sans SC（%s，runtime composite font）"),
	       *Font->GetName());
	return Font;
}

FSlateFontInfo MakeFont(int32 Size)
{
	UFont* Font = GetChineseFont();
	if (Font != nullptr)
	{
		FSlateFontInfo Info(Font, static_cast<float>(Size));
		Info.Size = Size;
		return Info;
	}
	FSlateFontInfo Fallback;
	Fallback.Size = Size;
	return Fallback;
}

UTextBlock* MakeText(UWidgetTree* Tree, const TCHAR* Name, int32 FontSize, const FLinearColor& Color)
{
	if (Tree == nullptr)
	{
		return nullptr;
	}
	UTextBlock* Text = Tree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), FName(Name));
	if (Text == nullptr)
	{
		return nullptr;
	}
	Text->SetFont(MakeFont(FontSize));
	Text->SetColorAndOpacity(FSlateColor(Color));
	Text->SetText(FText::FromString(TEXT("--")));
	Text->SetShadowOffset(FVector2D(1.0f, 1.0f));
	Text->SetShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.75f));
	return Text;
}

FSlateFontInfo MakeHeavyFont(int32 Size)
{
	FSlateFontInfo Info = MakeFont(Size);
	// Regular 字重靠同色描边加厚；描边宽度随字号缩放，避免小字糊成块。
	const int32 Outline = FMath::Clamp(FMath::RoundToInt(Size / 34.0f), 1, 5);
	Info.OutlineSettings.OutlineSize = Outline;
	Info.OutlineSettings.OutlineColor = ColorTitleInk;
	return Info;
}

UBorder* MakeTitlePlate(UWidgetTree* Tree, const FString& Text, int32 FontSize,
                        const FLinearColor& PlateColor)
{
	if (Tree == nullptr)
	{
		return nullptr;
	}
	static int32 TitlePlateCounter = 0;
	const int32 Index = ++TitlePlateCounter;
	UBorder* Plate = Tree->ConstructWidget<UBorder>(
	    UBorder::StaticClass(), *FString::Printf(TEXT("TitlePlate_%d"), Index));
	if (Plate == nullptr)
	{
		return nullptr;
	}
	UTextBlock* Label = MakeText(Tree, *FString::Printf(TEXT("TitlePlateLabel_%d"), Index), FontSize,
	                             ColorTitleInk);
	if (Label == nullptr)
	{
		return nullptr;
	}
	Label->SetText(FText::FromString(Text));
	Label->SetFont(MakeHeavyFont(FontSize));
	Label->SetColorAndOpacity(FSlateColor(ColorTitleInk));
	Label->SetJustification(ETextJustify::Left);
	// 标题牌不要投影：黑色重字压在高饱和底上，投影只会糊边。
	Label->SetShadowOffset(FVector2D::ZeroVector);
	Label->SetShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
	Plate->SetBrushColor(PlateColor);
	Plate->SetPadding(FMargin(FontSize * 0.42f, FontSize * 0.02f, FontSize * 0.42f, FontSize * 0.10f));
	Plate->SetHorizontalAlignment(HAlign_Left);
	Plate->SetVerticalAlignment(VAlign_Center);
	Plate->SetContent(Label);
	Plate->SetVisibility(ESlateVisibility::HitTestInvisible);
	return Plate;
}

UBorder* WrapCanvasTitle(UWidgetTree* Tree, UCanvasPanel* Canvas, UTextBlock* Text,
                         const FVector2D& Position, const FVector2D& Size, int32 ZOrder)
{
	if (Tree == nullptr || Canvas == nullptr || Text == nullptr)
	{
		return nullptr;
	}
	// 同一个 WidgetTree 里会给多个页面各包一层牌，名字必须唯一；
	// 之前固定叫 WrappedTitlePlate，同名 UObject 会互相顶替，导致暂停页显示读档页的标题。
	static int32 WrappedTitlePlateSerial = 0;
	UBorder* Plate = Tree->ConstructWidget<UBorder>(
	    UBorder::StaticClass(), *FString::Printf(TEXT("WrappedTitlePlate_%d"), ++WrappedTitlePlateSerial));
	if (Plate == nullptr || !Canvas->RemoveChild(Text))
	{
		return nullptr;
	}
	Text->SetColorAndOpacity(FSlateColor(ColorTitleInk));
	Text->SetJustification(ETextJustify::Center);
	Text->SetShadowOffset(FVector2D::ZeroVector);
	Text->SetShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
	Plate->SetBrushColor(ColorTitlePlate);
	// S51h2：CJK 字形在固定高度牌里整体偏低（下缘会越出亮绿底、被近黑字吃掉），底部留 0.5em 把字上提 0.25em。
	Plate->SetPadding(FMargin(0.0f, 0.0f, 0.0f, static_cast<float>(Text->GetFont().Size) * 0.50f));
	Plate->SetHorizontalAlignment(HAlign_Center);
	Plate->SetVerticalAlignment(VAlign_Center);
	Plate->SetVisibility(ESlateVisibility::HitTestInvisible);
	Plate->SetContent(Text);
	if (UCanvasPanelSlot* PlateSlot = Canvas->AddChildToCanvas(Plate))
	{
		PlateSlot->SetAnchors(FAnchors(0.0f, 0.0f));
		PlateSlot->SetPosition(Position);
		PlateSlot->SetSize(Size);
		PlateSlot->SetAutoSize(false);
		PlateSlot->SetZOrder(ZOrder);
	}
	return Plate;
}

FString ItemName(std::uint16_t ItemId)
{
	const World::Data::ItemDef* Def = World::Sim::LookupItem(ItemId);
	return Def != nullptr ? Utf8(Def->Name) : FString::Printf(TEXT("物品 #%u"), ItemId);
}

namespace
{
/** 清单第 4 项（GTNH 矿种）：矿石物品改名后，旧矿石图标资产暂作占位（磁铁矿/褐铁矿→铁矿石图标，
 *  黄铜矿→铜矿石，油砂→原油，独居石/锂辉石/沥青铀矿→稀有矿石）。
 *  用 Tools/art 重新生成 Art/Icons 之后，把这张表删掉即可。 */
const TCHAR* LegacyIconItemKey(const FString& ItemKey)
{
	static const TPair<const TCHAR*, const TCHAR*> Aliases[] = {
	    {TEXT("magnetite_ore"), TEXT("iron_ore")},   {TEXT("limonite_ore"), TEXT("iron_ore")},
	    {TEXT("chalcopyrite_ore"), TEXT("copper_ore")}, {TEXT("oilsands"), TEXT("crude_oil")},
	    {TEXT("monazite_ore"), TEXT("rare_ore")},    {TEXT("spodumene_ore"), TEXT("rare_ore")},
	    {TEXT("pitchblende_ore"), TEXT("rare_ore")},
	};
	for (const TPair<const TCHAR*, const TCHAR*>& Alias : Aliases)
	{
		if (ItemKey.Equals(Alias.Key))
		{
			return Alias.Value;
		}
	}
	return nullptr;
}
} // namespace

UTexture2D* GetItemIcon(std::uint16_t ItemId)
{
	// S25 的物品栏图标加载逻辑搬到这里（S35 起管内纸箱也要用）：键来自 Data 的 Key，
	// 不是 UI 拼的字符串，所以 UI / 世界两边拿到的永远是同一张纹理。
	const World::Data::ItemDef* Def = World::Sim::LookupItem(ItemId);
	if (Def == nullptr)
	{
		return nullptr;
	}
	static TMap<FString, TWeakObjectPtr<UTexture2D>> Cache;
	static TSet<FString> Misses;
	const FString ItemKey = Utf8(Def->Key);
	if (ItemKey.IsEmpty())
	{
		return nullptr;
	}
	if (const TWeakObjectPtr<UTexture2D>* Found = Cache.Find(ItemKey))
	{
		return Found->Get();
	}
	if (Misses.Contains(ItemKey))
	{
		return nullptr;
	}

	TArray<FString> Candidates;
	Candidates.Add(ItemKey);
	if (const TCHAR* LegacyKey = LegacyIconItemKey(ItemKey))
	{
		Candidates.Add(LegacyKey);
	}
	if (ItemKey.EndsWith(TEXT("_2")))
	{
		Candidates.Add(ItemKey.LeftChop(2));
	}
	for (const FString& Candidate : Candidates)
	{
		const FString Path =
		    FString::Printf(TEXT("/Game/Art/Icons/T_Icon_%s.T_Icon_%s"), *Candidate, *Candidate);
		if (UTexture2D* Texture = LoadObject<UTexture2D>(nullptr, *Path))
		{
			Cache.Add(ItemKey, Texture);
			return Texture;
		}
	}
	Misses.Add(ItemKey);
	return nullptr;
}

FString RecipeName(std::uint16_t RecipeId)
{
	const World::Data::RecipeDef* Def = World::Sim::LookupRecipe(RecipeId);
	return Def != nullptr ? Utf8(Def->Name) : FString::Printf(TEXT("配方 #%u"), RecipeId);
}

FString MachineName(std::uint16_t DefId)
{
	const World::Data::MachineDef* Def = World::Sim::LookupMachine(DefId);
	return Def != nullptr ? Utf8(Def->Name) : FString::Printf(TEXT("机器 #%u"), DefId);
}

FString TechName(std::uint16_t TechId)
{
	const World::Data::TechDef* Def = World::Sim::LookupTech(TechId);
	return Def != nullptr ? Utf8(Def->Name) : FString::Printf(TEXT("科技 #%u"), TechId);
}

FString TechKeyName(const FString& Key)
{
	return TechKeyToChinese(Key);
}

FString TechRouteName(int32 RouteIndex)
{
	switch (RouteIndex)
	{
	case 0:
		return TEXT("电力");
	case 1:
		return TEXT("物流");
	case 2:
		return TEXT("材料");
	default:
		return TEXT("其他");
	}
}

FLinearColor TechRouteColor(int32 RouteIndex)
{
	switch (RouteIndex)
	{
	case 0:
		return ColorPower;
	case 1:
		return ColorLogistics;
	case 2:
		return ColorMaterials;
	default:
		return ColorAccent;
	}
}

FString TechUnlocks(std::uint16_t TechId)
{
	const World::Data::TechDef* Def = World::Sim::LookupTech(TechId);
	if (Def == nullptr || Def->UnlockCount == 0)
	{
		return FString();
	}
	FString Text;
	for (std::uint8_t Index = 0; Index < Def->UnlockCount; ++Index)
	{
		const World::Data::RecipeDef* Recipe = World::Sim::LookupRecipe(Def->Unlocks[Index]);
		if (Recipe == nullptr)
		{
			continue;
		}
		if (!Text.IsEmpty())
		{
			Text += TEXT("、");
		}
		Text += Utf8(Recipe->Name);
	}
	return Text;
}

FString TechPrerequisites(std::uint16_t TechId)
{
	const World::Data::TechDef* Def = World::Sim::LookupTech(TechId);
	if (Def == nullptr || Def->PrerequisiteCount == 0)
	{
		return FString();
	}
	FString Text;
	for (std::uint8_t Index = 0; Index < Def->PrerequisiteCount; ++Index)
	{
		if (!Text.IsEmpty())
		{
			Text += TEXT("、");
		}
		Text += TechName(Def->Prerequisites[Index]);
	}
	return Text;
}

std::uint16_t FindTechUnlockingRecipe(std::uint16_t RecipeId)
{
	if (RecipeId == World::Data::InvalidId)
	{
		return World::Data::InvalidId;
	}
	for (const World::Data::TechDef& Tech : World::Data::Techs)
	{
		for (std::uint8_t Index = 0; Index < Tech.UnlockCount; ++Index)
		{
			if (Tech.Unlocks[Index] == RecipeId)
			{
				return Tech.Id;
			}
		}
	}
	return World::Data::InvalidId;
}

FString MachineStatusText(World::Sim::MachineStatus Status)
{
	switch (Status)
	{
	case World::Sim::MachineStatus::Running:
		return TEXT("运行中");
	case World::Sim::MachineStatus::NoRecipe:
		return TEXT("未选择配方");
	case World::Sim::MachineStatus::NoPower:
		return TEXT("未供电");
	case World::Sim::MachineStatus::MissingInput:
		return TEXT("缺少原料");
	case World::Sim::MachineStatus::OutputFull:
		return TEXT("输出已满");
	case World::Sim::MachineStatus::NoFuel:
		return TEXT("缺少燃料");
	case World::Sim::MachineStatus::Blocked:
		return TEXT("物流被堵");
	case World::Sim::MachineStatus::Disabled:
		return TEXT("配方不匹配");
	case World::Sim::MachineStatus::Idle:
	default:
		return TEXT("待机");
	}
}

FString MachineStatusHint(const World::Sim::Machine& Machine)
{
	using World::Sim::MachineStatus;
	switch (Machine.Status)
	{
	case MachineStatus::Running:
		return TEXT("正在生产");
	case MachineStatus::NoPower:
		return TEXT("检查发电机是否有燃料、供电塔是否覆盖这台机器");
	case MachineStatus::MissingInput:
		if (Machine.IsMiner())
		{
			return TEXT("矿脉耗尽：把采矿机挪到新矿脉，或接走输出腾出空间");
		}
		if (Machine.IsLab())
		{
			return TEXT("研究所缺研究包：把研究包送进研究所");
		}
		return TEXT("原料不足：把快捷栏物品送进机器，或接机械臂");
	case MachineStatus::OutputFull:
		return TEXT("输出满了：接机械臂/传送带把产物取走");
	case MachineStatus::NoRecipe:
		if (Machine.IsCrafter())
		{
			return TEXT("在下方选择配方（或循环可用配方）");
		}
		return TEXT("这台机器不需要配方");
	case MachineStatus::NoFuel:
		return TEXT("发电机没燃料：送入煤或固体燃料");
	case MachineStatus::Blocked:
		return TEXT("机械臂取不到或放不下：检查相邻格子的物品/空间");
	case MachineStatus::Disabled:
		return TEXT("配方与机器类型不匹配：换一个配方");
	case MachineStatus::Idle:
	default:
		if (Machine.IsChest())
		{
			return TEXT("箱子：用机械臂或手动送料存取");
		}
		if (Machine.IsPowerPole())
		{
			return TEXT("供电塔：为半径内的机器供电，无需电线");
		}
		if (Machine.IsGenerator())
		{
			return TEXT("发电机待机：送入燃料");
		}
		return TEXT("这类机器无需持续工作");
	}
}

FLinearColor MachineStatusColor(World::Sim::MachineStatus Status)
{
	using World::Sim::MachineStatus;
	switch (Status)
	{
	case MachineStatus::Running:
		return ColorGreen;
	case MachineStatus::NoPower:
	case MachineStatus::NoFuel:
	case MachineStatus::Disabled:
		return ColorRed;
	case MachineStatus::MissingInput:
	case MachineStatus::OutputFull:
	case MachineStatus::Blocked:
		return ColorAmber;
	case MachineStatus::Idle:
	case MachineStatus::NoRecipe:
	default:
		return ColorDim;
	}
}

FString TranslateBuildReason(const FString& Reason)
{
	if (Reason.IsEmpty())
	{
		return FString();
	}
	if (Reason == TEXT("READY"))
	{
		return TEXT("可放置");
	}
	if (Reason == TEXT("NO BUILD SELECTED"))
	{
		return TEXT("未选择建造物");
	}
	if (Reason == TEXT("OUT OF BOUNDS"))
	{
		return TEXT("超出世界边界");
	}
	if (Reason == TEXT("TILE OCCUPIED"))
	{
		return TEXT("地块被占用");
	}
	if (Reason == TEXT("CANNOT BUILD ON OCEAN"))
	{
		return TEXT("不能建在海洋上");
	}
	if (Reason == TEXT("MINER NEEDS ORE"))
	{
		return TEXT("采矿机必须放在矿脉上");
	}
	if (Reason == TEXT("NOT ENOUGH RESOURCES"))
	{
		return TEXT("材料不足");
	}
	if (Reason == TEXT("INVALID BUILD"))
	{
		return TEXT("无效的建造物");
	}
	if (Reason == TEXT("NOTHING TO DEMOLISH"))
	{
		return TEXT("这里没有可拆除的东西");
	}
	if (Reason == TEXT("TECH LOCKED"))
	{
		return TEXT("科技未解锁");
	}
	if (Reason.StartsWith(TEXT("LOCKED: RESEARCH ")))
	{
		const FString Key = Reason.RightChop(17).TrimStartAndEnd();
		return FString::Printf(TEXT("未解锁：需要研究「%s」"), *TechKeyToChinese(Key));
	}
	return Reason;
}

FString TranslateItemList(const FString& Text)
{
	if (Text.IsEmpty())
	{
		return FString();
	}
	TArray<FString> Parts;
	Text.ParseIntoArray(Parts, TEXT(", "), true);
	if (Parts.Num() == 0)
	{
		Parts.Add(Text);
	}
	FString Out;
	for (const FString& Part : Parts)
	{
		FString Key = Part;
		int32 Count = 0;
		int32 SpaceIndex = INDEX_NONE;
		if (Part.FindChar(TEXT(' '), SpaceIndex))
		{
			Key = Part.Left(SpaceIndex);
			Count = FCString::Atoi(*Part.Mid(SpaceIndex + 1).TrimStartAndEnd());
		}
		const std::uint16_t ItemId = World::Data::FindItemId(std::string(TCHAR_TO_UTF8(*Key)));
		if (!Out.IsEmpty())
		{
			Out += TEXT("、");
		}
		if (ItemId == World::Data::InvalidId)
		{
			Out += Part;
		}
		else if (Count > 0)
		{
			Out += FString::Printf(TEXT("%s×%d"), *ItemName(ItemId), Count);
		}
		else
		{
			Out += ItemName(ItemId);
		}
	}
	return Out;
}

FString LocalizePowerWarning(const FString& Warning)
{
	if (Warning.IsEmpty())
	{
		return FString();
	}
	if (Warning == TEXT("NO POWER GRID"))
	{
		return TEXT("没有供电：先造发电机，再建供电塔覆盖机器");
	}
	if (Warning == TEXT("NO SUPPLY TOWER: BUILD A POWER TOWER"))
	{
		return TEXT("没有供电塔：先造一座供电塔覆盖机器");
	}
	if (Warning == TEXT("NO GENERATION: FILL GENERATORS WITH FUEL"))
	{
		return TEXT("没有发电：给发电机加燃料（送煤）");
	}
	if (Warning.StartsWith(TEXT("NO POWER: ")))
	{
		const int32 Machines = FCString::Atoi(*Warning.RightChop(10));
		return FString::Printf(TEXT("%d 台机器不在供电塔范围内"), Machines);
	}
	if (Warning.StartsWith(TEXT("LOW POWER: SUPPLY ")))
	{
		const int32 Percent = FCString::Atoi(*Warning.RightChop(18));
		return FString::Printf(TEXT("供电不足（最低 %d%%）"), Percent);
	}
	return Warning;
}

FString LocalizeToast(const FString& Text)
{
	if (Text.IsEmpty())
	{
		return FString();
	}
	if (Text.StartsWith(TEXT("QUICK SAVED")))
	{
		return TEXT("已快速存档（Quick.aur1）");
	}
	if (Text.StartsWith(TEXT("QUICK SAVE FAILED")))
	{
		return TEXT("快速存档失败");
	}
	if (Text.StartsWith(TEXT("QUICK LOADED")))
	{
		return TEXT("已读取快速存档（Quick.aur1）");
	}
	if (Text.StartsWith(TEXT("QUICK LOAD FAILED")))
	{
		if (Text.Contains(TEXT("no Quick.aur1")))
		{
			return TEXT("读档失败：没有 Quick.aur1");
		}
		return TEXT("读档失败");
	}
	if (Text.StartsWith(TEXT("research started: ")))
	{
		const FString Key = Text.RightChop(18).TrimStartAndEnd();
		return FString::Printf(TEXT("开始研究「%s」"), *TechKeyToChinese(Key));
	}
	if (Text.StartsWith(TEXT("RESEARCH: ")))
	{
		return FString::Printf(TEXT("无法研究：%s"), *ResearchErrorText(Text.RightChop(10)));
	}
	if (Text.StartsWith(TEXT("WAVE INCOMING: ")))
	{
		const int32 Enemies = FCString::Atoi(*Text.RightChop(15));
		return FString::Printf(TEXT("敌袭：%d 个敌人，炮塔已上线"), Enemies);
	}
	if (Text.StartsWith(TEXT("SHIELD DOWN")))
	{
		return TEXT("护盾破裂，正在读取快速存档");
	}
	if (Text.StartsWith(TEXT("P1 SESSION")))
	{
		return TEXT("新开局：生产 → 研究 → 防御");
	}
	if (Text.Contains(TEXT("READY - V build cam")))
	{
		// S27：不再把「按 V / N / G」的长句塞进 HUD；键位只在 H 帮助与设置-控制页。
		return TEXT("场景就绪");
	}
	if (Text.StartsWith(TEXT("DEAD")) || Text.Contains(TEXT("PLAYER DOWN")))
	{
		return TEXT("你被击倒了，请读取最近的存档");
	}
	return Text;
}

FString FormatNextTechLine(const World::Sim::SimWorld& World)
{
	// S27：HUD「目标」只占一行小字 —— 不再输出第二行「解锁：…」，
	// 研究/下一解锁全部压成「研究中 · X 3/10」/「下一解锁 · X（10 点）」。
	const World::Sim::TechState& Tech = World.GetTech();
	if (Tech.CurrentTech != World::Data::InvalidId)
	{
		const World::Data::TechDef* Def = World::Sim::LookupTech(Tech.CurrentTech);
		if (Def != nullptr)
		{
			return FString::Printf(TEXT("研究中 · %s %u/%u"), *Utf8(Def->Name), Tech.Points,
			                       static_cast<unsigned>(Def->Cost));
		}
	}
	const std::uint16_t Next = World::Game::NextAvailableTech(World);
	if (Next == World::Data::InvalidId)
	{
		return TEXT("科技树已全部解锁");
	}
	const World::Data::TechDef* Def = World::Sim::LookupTech(Next);
	return FString::Printf(TEXT("下一解锁 · %s（%u 点）"),
	                       Def != nullptr ? *Utf8(Def->Name) : TEXT("?"),
	                       Def != nullptr ? static_cast<unsigned>(Def->Cost) : 0u);
}

FString PadNumber(int32 Value, int32 Width)
{
	FString Text = FString::FromInt(Value);
	if (Width <= Text.Len())
	{
		return Text;
	}
	const int32 PadCount = Width - Text.Len();
	FString Padding;
	Padding.Reserve(PadCount);
	for (int32 Index = 0; Index < PadCount; ++Index)
	{
		Padding.AppendChar(TEXT(' '));
	}
	return Padding + Text;
}

FString PadPercent(int32 Percent, int32 Width)
{
	return FString::Printf(TEXT("%s%%"), *PadNumber(FMath::Clamp(Percent, 0, 999), FMath::Max(1, Width - 1)));
}

FString StripParenthetical(const FString& Text)
{
	FString Out;
	Out.Reserve(Text.Len());
	int32 Depth = 0;
	for (const TCHAR Ch : Text)
	{
		if (Ch == TEXT('（') || Ch == TEXT('('))
		{
			++Depth;
			continue;
		}
		if (Ch == TEXT('）') || Ch == TEXT(')'))
		{
			if (Depth > 0)
			{
				--Depth;
			}
			continue;
		}
		if (Depth == 0)
		{
			Out.AppendChar(Ch);
		}
	}
	Out.TrimStartAndEndInline();
	return Out;
}

FString FormatTechProgressLine(const World::Sim::SimWorld& World)
{
	// S11：分母是科技表全量（科技树展示全部节点），P1 切片进度另见 HUD 的 TECH 行。
	return FString::Printf(TEXT("研究点 %u · 已解锁 %d/%d（P1 切片 %d/%d）"),
	                       World.GetTech().Points,
	                       World::Game::CountResearchedTechs(World),
	                       static_cast<int32>(World::Data::Techs.size()),
	                       World::Game::CountResearchedP1Techs(World),
	                       World::Game::P1TechCount);
}

FString FormatItemStacks(const World::Sim::ItemStack* Stacks, int32 Count, bool bEmptyAsDash)
{
	if (Stacks == nullptr || Count <= 0)
	{
		return bEmptyAsDash ? TEXT("（空）") : FString();
	}
	FString Text;
	for (int32 Index = 0; Index < Count; ++Index)
	{
		if (Stacks[Index].ItemId == World::Data::InvalidId || Stacks[Index].Count == 0)
		{
			continue;
		}
		if (!Text.IsEmpty())
		{
			Text += TEXT("、");
		}
		Text += FString::Printf(TEXT("%s ×%u"), *ItemName(Stacks[Index].ItemId),
		                        static_cast<unsigned>(Stacks[Index].Count));
	}
	return Text.IsEmpty() ? (bEmptyAsDash ? TEXT("（空）") : FString()) : Text;
}

} // namespace FactoryUI
