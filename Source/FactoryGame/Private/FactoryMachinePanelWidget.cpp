#include "FactoryMachinePanelWidget.h"

#include "FactoryGame/Core/S7/BuildSystem.h"
#include "FactoryGame/Core/S8/Combat.h"
#include "FactorySim/Core/Sim/PipeNetwork.h"
#include "FactoryHUDWidget.h"
#include "FactoryUIEffects.h"
#include "FactoryUITheme.h"
#include "SimSubsystem.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/ProgressBar.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Input/Reply.h"
#include "InputCoreTypes.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"

#include <algorithm>
#include <string>
#include <vector>

DEFINE_LOG_CATEGORY_STATIC(LogWorldMachinePanel, Log, All);

namespace
{
constexpr int32 MaxRecipeRows = 6;
constexpr float PanelTextWrap = 830.0f;

FString IoText(const World::Data::RecipeIo* Io, int32 Count)
{
	FString Text;
	for (int32 Index = 0; Index < Count; ++Index)
	{
		if (Io[Index].ItemId == World::Data::InvalidId || Io[Index].Count == 0)
		{
			continue;
		}
		if (!Text.IsEmpty())
		{
			Text += TEXT("、");
		}
		Text += FString::Printf(TEXT("%s×%u"), *FactoryUI::ItemName(Io[Index].ItemId),
		                         static_cast<unsigned>(Io[Index].Count));
	}
	return Text;
}

void AddWrapped(UVerticalBox* Box, UTextBlock* Text, float Bottom = 2.0f)
{
	if (Box == nullptr || Text == nullptr)
	{
		return;
	}
	Text->SetAutoWrapText(true);
	Text->SetWrapTextAt(PanelTextWrap);
	if (UVerticalBoxSlot* PanelSlot = Box->AddChildToVerticalBox(Text))
	{
		PanelSlot->SetPadding(FMargin(0.0f, 0.0f, 0.0f, Bottom));
	}
}

void AddDivider(UVerticalBox* Box, UWidgetTree* Tree, const TCHAR* Name)
{
	if (Box == nullptr || Tree == nullptr)
	{
		return;
	}
	USizeBox* Size = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), FName(Name));
	if (Size == nullptr)
	{
		return;
	}
	Size->SetHeightOverride(1.0f);
	UBorder* Line = Tree->ConstructWidget<UBorder>(UBorder::StaticClass(),
	                                               FName(*FString::Printf(TEXT("%sLine"), Name)));
	if (Line != nullptr)
	{
		Line->SetBrushColor(FLinearColor(0.10f, 0.26f, 0.32f, 0.75f));
		Line->SetVisibility(ESlateVisibility::HitTestInvisible);
		Size->AddChild(Line);
	}
	if (UVerticalBoxSlot* PanelSlot = Box->AddChildToVerticalBox(Size))
	{
		PanelSlot->SetPadding(FMargin(0.0f, 4.0f));
	}
}
} // namespace

void UFactoryMachinePanelWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	BuildLayout();
}

void UFactoryMachinePanelWidget::NativeConstruct()
{
	Super::NativeConstruct();
	BuildLayout();
	if (bPanelOpen)
	{
		RefreshFromSimulation();
	}
}

void UFactoryMachinePanelWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	// S51 打开特效：boot-in / 标题故障 / 像素揭开计时（辅助内部自己判 Off 档）。
	TickOpenFx(InDeltaTime);
	if (!bPanelOpen)
	{
		return;
	}
	RefreshAccumulator += InDeltaTime;
	if (RefreshAccumulator >= 0.2f)
	{
		RefreshAccumulator = 0.0f;
		RefreshFromSimulation();
	}
}

void UFactoryMachinePanelWidget::BuildLayout()
{
	if (bLayoutBuilt || WidgetTree == nullptr)
	{
		return;
	}
	if (WidgetTree->RootWidget != nullptr)
	{
		bLayoutBuilt = true;
		return;
	}

	RootBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("MachineRoot"));
	if (RootBorder == nullptr)
	{
		return;
	}
	RootBorder->SetBrushColor(FactoryUI::ColorBgSolid);
	RootBorder->SetPadding(FMargin(20.0f, 14.0f));
	WidgetTree->RootWidget = RootBorder;

	UVerticalBox* Box = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(),
	                                                             TEXT("MachineBox"));
	if (Box == nullptr)
	{
		return;
	}
	RootBorder->SetContent(Box);

	// S51b：标题牌 —— 高饱和亮绿底 + 近黑重字（机器名会变宽，牌随文本自动撑开）。
	TitleText = FactoryUI::MakeText(WidgetTree, TEXT("MachineTitle"), 26, FactoryUI::ColorTitleInk);
	if (TitleText != nullptr)
	{
		TitleText->SetFont(FactoryUI::MakeHeavyFont(26));
		TitleText->SetShadowOffset(FVector2D::ZeroVector);
		TitleText->SetShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
	}
	StatusText = FactoryUI::MakeText(WidgetTree, TEXT("MachineStatus"), 18, FactoryUI::ColorText);
	HintText = FactoryUI::MakeText(WidgetTree, TEXT("MachineHint"), 13, FactoryUI::ColorDim);
	PowerText = FactoryUI::MakeText(WidgetTree, TEXT("MachinePower"), 14, FactoryUI::ColorText);
	ProgressText = FactoryUI::MakeText(WidgetTree, TEXT("MachineProgress"), 13, FactoryUI::ColorDim);

	if (TitleText != nullptr)
	{
		UBorder* TitlePlate = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(),
		                                                         TEXT("MachineTitlePlate"));
		if (TitlePlate != nullptr)
		{
			TitlePlate->SetBrushColor(FactoryUI::ColorTitlePlate);
			TitlePlate->SetPadding(FMargin(10.0f, 1.0f, 10.0f, 3.0f));
			TitlePlate->SetHorizontalAlignment(HAlign_Left);
			TitlePlate->SetVerticalAlignment(VAlign_Center);
			TitlePlate->SetVisibility(ESlateVisibility::HitTestInvisible);
			TitlePlate->SetContent(TitleText);
			if (UVerticalBoxSlot* PanelSlot = Box->AddChildToVerticalBox(TitlePlate))
			{
				PanelSlot->SetPadding(FMargin(0.0f, 0.0f, 0.0f, 2.0f));
			}
		}
	}
	AddDivider(Box, WidgetTree, TEXT("MachineTopDivider"));
	AddWrapped(Box, StatusText, 2.0f);
	AddWrapped(Box, HintText, 6.0f);
	AddWrapped(Box, PowerText, 2.0f);
	AddWrapped(Box, ProgressText, 2.0f);

	ProgressBar = WidgetTree->ConstructWidget<UProgressBar>(UProgressBar::StaticClass(),
	                                                        TEXT("MachineProgressBar"));
	if (ProgressBar != nullptr)
	{
		ProgressBar->SetFillColorAndOpacity(FactoryUI::ColorAccent);
		ProgressBar->SetPercent(0.0f);
		USizeBox* BarSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(),
		                                                         TEXT("MachineProgressSize"));
		if (BarSize != nullptr)
		{
			BarSize->SetHeightOverride(8.0f);
			BarSize->AddChild(ProgressBar);
			if (UVerticalBoxSlot* PanelSlot = Box->AddChildToVerticalBox(BarSize))
			{
				PanelSlot->SetPadding(FMargin(0.0f, 0.0f, 0.0f, 6.0f));
			}
		}
	}

	RecipeHeaderText = FactoryUI::MakeText(WidgetTree, TEXT("MachineRecipeHeader"), 16, FactoryUI::ColorAccent);
	AddWrapped(Box, RecipeHeaderText, 2.0f);

	RecipeBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(),
	                                                       TEXT("MachineRecipeBox"));
	if (RecipeBox != nullptr)
	{
		Box->AddChildToVerticalBox(RecipeBox);
	}

	AddDivider(Box, WidgetTree, TEXT("MachineBufferDivider"));
	InputText = FactoryUI::MakeText(WidgetTree, TEXT("MachineInput"), 13, FactoryUI::ColorText);
	OutputText = FactoryUI::MakeText(WidgetTree, TEXT("MachineOutput"), 13, FactoryUI::ColorText);
	AddWrapped(Box, InputText, 1.0f);
	AddWrapped(Box, OutputText, 4.0f);
	FooterText = FactoryUI::MakeText(WidgetTree, TEXT("MachineFooter"), 12, FactoryUI::ColorFaint);
	AddWrapped(Box, FooterText, 0.0f);

	// S51：绑定打开特效用的根控件与标题（只动渲染属性，不改布局）。
	BindOpenFx();

	bLayoutBuilt = true;
	LastTitleLine = TEXT("机器面板");
	LastStatusLine = TEXT("状态：--");
	LastPowerLine = TEXT("供电：--");
	UE_LOG(LogWorldMachinePanel, Display, TEXT("[S10.2] machine panel built"));
}

void UFactoryMachinePanelWidget::BuildRecipeRow(int32 RowIndex)
{
	if (WidgetTree == nullptr || RecipeBox == nullptr)
	{
		return;
	}
	USizeBox* RowSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(),
	                                                          *FString::Printf(TEXT("RecipeRow%d"),
	                                                                          RowIndex));
	if (RowSize == nullptr)
	{
		return;
	}
	RowSize->SetHeightOverride(46.0f);
	RowSize->SetVisibility(ESlateVisibility::Collapsed);

	UBorder* RowBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(),
	                                                          *FString::Printf(TEXT("RecipeBorder%d"),
	                                                                          RowIndex));
	if (RowBorder == nullptr)
	{
		return;
	}
	RowBorder->SetBrushColor(FactoryUI::ColorCard);
	RowBorder->SetPadding(FMargin(10.0f, 3.0f));
	RowBorder->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
	RowSize->AddChild(RowBorder);

	UTextBlock* RowText = FactoryUI::MakeText(WidgetTree, *FString::Printf(TEXT("RecipeText%d"), RowIndex),
	                                   14, FactoryUI::ColorText);
	if (RowText != nullptr)
	{
		RowText->SetAutoWrapText(true);
		RowText->SetWrapTextAt(PanelTextWrap - 24.0f);
		RowBorder->SetContent(RowText);
	}

	if (UVerticalBoxSlot* PanelSlot = RecipeBox->AddChildToVerticalBox(RowSize))
	{
		PanelSlot->SetPadding(FMargin(0.0f, 1.0f));
	}
	RecipeRowBoxes.Add(RowSize);
	RecipeRowBorders.Add(RowBorder);
	RecipeRowTexts.Add(RowText);
}

void UFactoryMachinePanelWidget::EnsureRecipeRowCount(int32 Count)
{
	const int32 Desired = FMath::Clamp(Count, 0, MaxRecipeRows);
	while (RecipeRowBorders.Num() < Desired)
	{
		BuildRecipeRow(RecipeRowBorders.Num());
	}
	for (int32 Index = 0; Index < RecipeRowBoxes.Num(); ++Index)
	{
		if (RecipeRowBoxes[Index] != nullptr)
		{
			RecipeRowBoxes[Index]->SetVisibility(Index < Desired ? ESlateVisibility::Visible
			                                                     : ESlateVisibility::Collapsed);
		}
	}
	RecipeIds.SetNum(Desired);
	RecipeUnlocked.SetNum(Desired);
}

void UFactoryMachinePanelWidget::RefreshRecipeRows(const World::Sim::Machine& Machine,
                                                   const World::Sim::SimWorld& World)
{
	struct FRow
	{
		std::uint16_t RecipeId = World::Data::InvalidId;
		bool bUnlocked = false;
		bool bCurrent = false;
	};
	std::vector<FRow> Rows;
	int32 UnlockedTotal = 0;
	int32 FittingTotal = 0;
	CurrentRecipeId = Machine.RecipeId;

	if (Machine.IsCrafter())
	{
		for (const World::Data::RecipeDef& Recipe : World::Data::Recipes)
		{
			if (!Machine.RecipeFits(Recipe))
			{
				continue;
			}
			++FittingTotal;
			const bool bUnlocked = World::Game::IsRecipeUnlocked(World, Recipe.Id);
			UnlockedTotal += bUnlocked ? 1 : 0;
			if (bUnlocked)
			{
				Rows.push_back(FRow{Recipe.Id, bUnlocked, Recipe.Id == Machine.RecipeId});
			}
		}
	}
	std::sort(Rows.begin(), Rows.end(), [](const FRow& A, const FRow& B)
	{
		if (A.bCurrent != B.bCurrent)
		{
			return A.bCurrent;
		}
		if (A.bUnlocked != B.bUnlocked)
		{
			return A.bUnlocked;
		}
		return A.RecipeId < B.RecipeId;
	});

	const int32 RowCount = FMath::Min(static_cast<int32>(Rows.size()), MaxRecipeRows);
	EnsureRecipeRowCount(RowCount);
	for (int32 Index = 0; Index < RowCount; ++Index)
	{
		const World::Data::RecipeDef* Recipe = World::Sim::LookupRecipe(Rows[Index].RecipeId);
		if (Recipe == nullptr || !RecipeRowTexts.IsValidIndex(Index) || RecipeRowTexts[Index] == nullptr)
		{
			continue;
		}
		FString Prefix;
		if (Rows[Index].bCurrent)
		{
			Prefix = TEXT("▶ ");
		}
		else if (!Rows[Index].bUnlocked)
		{
			Prefix = TEXT("锁定 · ");
		}
		const FString Inputs = IoText(Recipe->Inputs.data(), Recipe->InputCount);
		const FString Outputs = IoText(Recipe->Outputs.data(), Recipe->OutputCount);
		FString Text = FString::Printf(TEXT("%s%s   %s → %s   %.1f 秒"), *Prefix,
		                               *FactoryUI::RecipeName(Recipe->Id),
		                               Inputs.IsEmpty() ? TEXT("—") : *Inputs,
		                               Outputs.IsEmpty() ? TEXT("—") : *Outputs,
		                               static_cast<double>(Recipe->TimeTicks) * 0.1);
		if (!Rows[Index].bUnlocked)
		{
			const std::uint16_t TechId = FactoryUI::FindTechUnlockingRecipe(Recipe->Id);
			if (TechId != World::Data::InvalidId)
			{
				Text += FString::Printf(TEXT("　（研究：%s）"), *FactoryUI::TechName(TechId));
			}
		}
		RecipeRowTexts[Index]->SetText(FText::FromString(Text));
		RecipeIds[Index] = Rows[Index].RecipeId;
		RecipeUnlocked[Index] = Rows[Index].bUnlocked;
	}
	for (int32 Index = RowCount; Index < RecipeRowTexts.Num(); ++Index)
	{
		if (RecipeRowTexts[Index] != nullptr)
		{
			RecipeRowTexts[Index]->SetText(FText::GetEmpty());
		}
	}

	if (RecipeHeaderText != nullptr)
	{
		if (!Machine.IsCrafter())
		{
			if (Machine.IsMiner())
			{
				// R7：矿种要等「取样分析」后确认（首件产出 / 背包里已有该矿），
				// 在此之前面板只显示「未知矿石」。
				const FString OreLabel =
				    IsMinerOreIdentified(Machine) ? FactoryUI::ItemName(Machine.OutputItemId)
				                                  : FactoryUI::OreUnknownName();
				RecipeHeaderText->SetText(FText::FromString(
				    FString::Printf(TEXT("采矿：%s（不需要配方）"), *OreLabel)));
			}
			else
			{
				RecipeHeaderText->SetText(FText::FromString(TEXT("这台机器不使用配方")));
			}
		}
		else if (FittingTotal == 0)
		{
			RecipeHeaderText->SetText(FText::FromString(TEXT("没有适配的配方")));
		}
		else
		{
			FString Header = FString::Printf(TEXT("配方（点击切换）· 已解锁 %d 条"), UnlockedTotal);
			if (static_cast<int32>(Rows.size()) > RowCount)
			{
				Header += FString::Printf(TEXT(" · 还有 %d 条未显示"),
				                          static_cast<int32>(Rows.size()) - RowCount);
			}
			RecipeHeaderText->SetText(FText::FromString(Header));
		}
	}

	LastRecipeLine = Machine.RecipeId != World::Data::InvalidId
	                     ? FString::Printf(TEXT("当前配方：%s"), *FactoryUI::RecipeName(Machine.RecipeId))
	                     : TEXT("当前配方：无");
	UpdateRecipeRowStyles();
}

bool UFactoryMachinePanelWidget::IsMinerOreIdentified(const World::Sim::Machine& Machine) const
{
	// R7「取样分析」判定：采矿机已经产出一件矿石，或玩家背包里已有该矿 → 矿种算已知。
	// 两条都属于「玩家已经拿到实物」，而不是靠扫描免费得知。
	if (Machine.OutputCount > 0)
	{
		return true;
	}
	UObject* Context = GetOwningPlayer() != nullptr ? static_cast<UObject*>(GetOwningPlayer())
	                                                : const_cast<UFactoryMachinePanelWidget*>(this);
	const USimSubsystem* Sim = USimSubsystem::Get(Context);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return false;
	}
	return Sim->GetInventory().CountOf(Machine.OutputItemId) > 0;
}

void UFactoryMachinePanelWidget::RefreshFromSimulation()
{
	if (!bLayoutBuilt)
	{
		BuildLayout();
	}
	UObject* Context = GetOwningPlayer() != nullptr ? static_cast<UObject*>(GetOwningPlayer()) : this;
	USimSubsystem* Sim = USimSubsystem::Get(Context);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}
	const World::Sim::SimWorld& World = Sim->GetRuntime().GetWorld();
	if (bPipeMode)
	{
		RefreshPipePanel(World);
		return;
	}
	const World::Sim::Machine* Machine = World.FindMachine(MachineId);
	if (Machine == nullptr)
	{
		ClosePanel();
		return;
	}

	LastTitleLine = FString::Printf(TEXT("%s   @(%d,%d)   %d×%d"), *FactoryUI::MachineName(Machine->DefId),
	                                Machine->X, Machine->Y, Machine->EffectiveWidth(),
	                                Machine->EffectiveHeight());
	LastStatusLine = FString::Printf(TEXT("状态：%s"), *FactoryUI::MachineStatusText(Machine->Status));
	// 不耗电的机器（传送带/电线杆/储罐/箱子/墙/分流合流/管道等）没有电力概念，
	// 隐藏供电行，避免显示无意义的「供电 0% · 需求 0 kW」。
	const bool bUsesPower = Machine->ConsumeKw > 0 || Machine->IsGenerator();
	LastPowerLine.Empty();
	if (bUsesPower)
	{
		LastPowerLine = FString::Printf(TEXT("供电 %u%% · 需求 %d kW"), Machine->SupplyPercent,
		                                Machine->ConsumeKw);
		if (Machine->IsGenerator())
		{
			LastPowerLine = FString::Printf(TEXT("发电 %d kW · 燃料：%s（剩余 %d tick）"),
			                                Machine->ProduceKw,
			                                Machine->bFuelActive ? TEXT("燃烧中") : TEXT("待加燃料"),
			                                Machine->FuelTicks);
		}
		if (Machine->Kind == World::Data::MachineKind::Turret)
		{
			LastPowerLine += FString::Printf(TEXT(" · 已开火 %d 次"),
			                                 Sim->GetCombat().GetShotsFor(Machine->Id));
		}
		if (Machine->IsLab())
		{
			LastPowerLine += FString::Printf(TEXT(" · 每个周期 +%d 研究点"), Machine->LabPointsPerCycle);
		}
	}

	const int32 Percent = Machine->Duration > 0
	                          ? FMath::Clamp(Machine->Progress * 100 / Machine->Duration, 0, 100)
	                          : (Machine->Status == World::Sim::MachineStatus::Running ? 100 : 0);
	FString Progress = FString::Printf(TEXT("进度 %d%%"), Percent);
	if (Machine->IsGenerator())
	{
		Progress = Machine->FuelTicks > 0 ? TEXT("燃料燃烧中") : TEXT("没有燃料");
	}
	else if (Machine->IsChest())
	{
		Progress = FString::Printf(TEXT("存储 %u 格"), static_cast<unsigned>(Machine->StorageCount));
	}

	if (TitleText != nullptr)
	{
		TitleText->SetText(FText::FromString(LastTitleLine));
	}
	if (StatusText != nullptr)
	{
		StatusText->SetText(FText::FromString(LastStatusLine));
		StatusText->SetColorAndOpacity(FSlateColor(FactoryUI::MachineStatusColor(Machine->Status)));
	}
	if (HintText != nullptr)
	{
		HintText->SetText(FText::FromString(FactoryUI::MachineStatusHint(*Machine)));
	}
	if (PowerText != nullptr)
	{
		// 不耗电机器折叠供电行；管道模式由 RefreshPipePanel 负责显示流量，不在此处隐藏。
		PowerText->SetVisibility(bUsesPower ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
		PowerText->SetText(FText::FromString(LastPowerLine));
		PowerText->SetColorAndOpacity(FSlateColor(
		    Machine->SupplyPercent > 0 || Machine->IsGenerator() ? FactoryUI::ColorText : FactoryUI::ColorRed));
	}
	if (ProgressText != nullptr)
	{
		ProgressText->SetText(FText::FromString(Progress));
	}
	if (ProgressBar != nullptr)
	{
		ProgressBar->SetPercent(static_cast<float>(Percent) / 100.0f);
		ProgressBar->SetFillColorAndOpacity(FactoryUI::MachineStatusColor(Machine->Status));
	}

	RefreshRecipeRows(*Machine, World);
	// 从管道面板切回机器时恢复配方区（管道面板会把它折叠）。
	if (RecipeHeaderText != nullptr)
	{
		RecipeHeaderText->SetVisibility(ESlateVisibility::Visible);
	}
	if (RecipeBox != nullptr)
	{
		RecipeBox->SetVisibility(ESlateVisibility::Visible);
	}

	FString InputLine;
	if (Machine->IsChest())
	{
		InputLine = TEXT("输入：箱子不接受缓冲输入，用机械臂/手动存取");
	}
	else if (Machine->IsMiner())
	{
		// R7：未取样分析前不报矿种（避免矿机面板成为「一扫就知道」的旁路）。
		InputLine = IsMinerOreIdentified(*Machine)
		                ? FString::Printf(TEXT("矿种：%s"), *FactoryUI::ItemName(Machine->OutputItemId))
		                : FString::Printf(TEXT("矿种：%s（首件产出后确认）"),
		                                  *FactoryUI::OreUnknownName());
	}
	else
	{
		InputLine = FString::Printf(TEXT("输入：%s"),
		                            *FactoryUI::FormatItemStacks(Machine->Input.data(), Machine->InputCount));
	}

	FString OutputLine;
	if (Machine->IsChest())
	{
		FString Stored;
		const int32 ShowCount = FMath::Min(static_cast<int32>(Machine->StorageCount), 6);
		for (int32 Index = 0; Index < ShowCount; ++Index)
		{
			if (Machine->Storage[Index].ItemId == World::Data::InvalidId || Machine->Storage[Index].Count == 0)
			{
				continue;
			}
			if (!Stored.IsEmpty())
			{
				Stored += TEXT("、");
			}
			Stored += FString::Printf(TEXT("%s ×%u"), *FactoryUI::ItemName(Machine->Storage[Index].ItemId),
			                          static_cast<unsigned>(Machine->Storage[Index].Count));
		}
		OutputLine = FString::Printf(TEXT("存储：%u 格%s%s"), static_cast<unsigned>(Machine->StorageCount),
		                             Stored.IsEmpty() ? TEXT("") : TEXT(" · "), *Stored);
	}
	else
	{
		OutputLine = FString::Printf(TEXT("输出：%s"),
		                             *FactoryUI::FormatItemStacks(Machine->Output.data(), Machine->OutputCount));
	}
	LastBufferLine = InputLine + TEXT("    ") + OutputLine;

	if (InputText != nullptr)
	{
		InputText->SetText(FText::FromString(InputLine));
	}
	if (OutputText != nullptr)
	{
		OutputText->SetText(FText::FromString(OutputLine));
	}
	if (FooterText != nullptr)
	{
		FooterText->SetText(FText::FromString(
		    TEXT("点击配方行切换 · 暂停菜单可查看键位帮助")));
	}
}

FString UFactoryMachinePanelWidget::GetRecipeRowText(int32 RowIndex) const
{
	if (!RecipeRowTexts.IsValidIndex(RowIndex) || RecipeRowTexts[RowIndex] == nullptr)
	{
		return FString();
	}
	return RecipeRowTexts[RowIndex]->GetText().ToString();
}

FVector2D UFactoryMachinePanelWidget::GetRecipeRowCenter(int32 RowIndex) const
{
	if (!RecipeRowBorders.IsValidIndex(RowIndex) || RecipeRowBorders[RowIndex] == nullptr)
	{
		return FVector2D::ZeroVector;
	}
	UBorder* Row = RecipeRowBorders[RowIndex];
	Row->ForceLayoutPrepass();
	const FGeometry& Geometry = Row->GetCachedGeometry();
	return Geometry.LocalToAbsolute(Geometry.GetLocalSize() * 0.5f);
}

bool UFactoryMachinePanelWidget::HandleClickAtScreenPosition(const FVector2D& ScreenPosition)
{
	if (!bPanelOpen)
	{
		return false;
	}
	for (int32 Index = 0; Index < RecipeRowBorders.Num(); ++Index)
	{
		UBorder* Row = RecipeRowBorders[Index];
		if (Row == nullptr || Row->GetVisibility() == ESlateVisibility::Collapsed ||
		    Row->GetVisibility() == ESlateVisibility::Hidden)
		{
			continue;
		}
		Row->ForceLayoutPrepass();
		if (Row->GetCachedGeometry().IsUnderLocation(ScreenPosition))
		{
			return SelectRecipeRow(Index);
		}
	}
	return false;
}

bool UFactoryMachinePanelWidget::SelectRecipeRow(int32 RowIndex)
{
	if (!RecipeIds.IsValidIndex(RowIndex) || !RecipeUnlocked.IsValidIndex(RowIndex))
	{
		return false;
	}
	const std::uint16_t RecipeId = RecipeIds[RowIndex];
	if (!RecipeUnlocked[RowIndex])
	{
		const std::uint16_t TechId = FactoryUI::FindTechUnlockingRecipe(RecipeId);
		SetActionText(FString::Printf(TEXT("配方未解锁：需要研究「%s」"),
		                              TechId != World::Data::InvalidId ? *FactoryUI::TechName(TechId)
		                                                              : TEXT("对应科技")));
		return true;
	}
	if (RecipeId == CurrentRecipeId)
	{
		SetActionText(FString::Printf(TEXT("「%s」已经是当前配方"), *FactoryUI::RecipeName(RecipeId)));
		return true;
	}

	UObject* Context = GetOwningPlayer() != nullptr ? static_cast<UObject*>(GetOwningPlayer()) : this;
	USimSubsystem* Sim = USimSubsystem::Get(Context);
	if (Sim == nullptr || !Sim->IsRuntimeReady() || Sim->GetBuildSystem() == nullptr)
	{
		SetActionText(TEXT("切换配方失败：模拟未就绪"));
		return true;
	}
	const World::Sim::SimWorld& World = Sim->GetRuntime().GetWorld();
	const World::Sim::Machine* Machine = World.FindMachine(MachineId);
	if (Machine == nullptr)
	{
		SetActionText(TEXT("切换配方失败：机器已不存在"));
		ClosePanel();
		return true;
	}
	std::string Error;
	if (!Sim->GetBuildSystem()->SetRecipeAt(Machine->X, Machine->Y, RecipeId, &Error))
	{
		SetActionText(FString::Printf(TEXT("切换配方失败：%s"), UTF8_TO_TCHAR(Error.c_str())));
		return true;
	}
	SetActionText(FString::Printf(TEXT("配方已切换：%s"), *FactoryUI::RecipeName(RecipeId)));
	UE_LOG(LogWorldMachinePanel, Display, TEXT("[S10.2] recipe selected via panel: machine=%u recipe=%u"),
	       MachineId, static_cast<unsigned>(RecipeId));
	RefreshFromSimulation();
	return true;
}

void UFactoryMachinePanelWidget::SetActionText(const FString& Text)
{
	LastActionText = Text;
	if (OwnerHud != nullptr)
	{
		OwnerHud->ShowToast(Text, 4.0f);
	}
	UE_LOG(LogWorldMachinePanel, Display, TEXT("[S10.2] machine action: %s"), *Text);
}

void UFactoryMachinePanelWidget::UpdateRecipeRowStyles()
{
	for (int32 Index = 0; Index < RecipeRowBorders.Num(); ++Index)
	{
		UBorder* Border = RecipeRowBorders[Index];
		UTextBlock* Text = RecipeRowTexts[Index];
		if (Border == nullptr)
		{
			continue;
		}
		const bool bCurrent = RecipeIds.IsValidIndex(Index) && RecipeIds[Index] == CurrentRecipeId;
		const bool bUnlocked = RecipeUnlocked.IsValidIndex(Index) && RecipeUnlocked[Index];
		const bool bHovered = Index == HoveredRow;
		FLinearColor Fill = bUnlocked ? FLinearColor(0.010f, 0.016f, 0.022f, 0.94f)
		                              : FLinearColor(0.008f, 0.010f, 0.013f, 0.92f);
		if (bCurrent)
		{
			Fill = FLinearColor(0.085f, 0.120f, 0.012f, 0.97f);
		}
		if (bHovered)
		{
			Fill = FLinearColor(FMath::Min(1.0f, Fill.R + 0.03f), FMath::Min(1.0f, Fill.G + 0.05f),
			                    FMath::Min(1.0f, Fill.B + 0.06f), Fill.A);
		}
		Border->SetBrushColor(Fill);
		if (Text != nullptr)
		{
			Text->SetColorAndOpacity(FSlateColor(bCurrent ? FactoryUI::ColorAccent
			                                             : (bUnlocked ? FactoryUI::ColorText : FactoryUI::ColorFaint)));
		}
	}
}

void UFactoryMachinePanelWidget::RefreshPipePanel(const World::Sim::SimWorld& World)
{
	const World::Sim::PipeNode* Pipe = World.FindPipeAt(PipeTileX, PipeTileY);
	if (Pipe == nullptr)
	{
		ClosePanel();
		return;
	}
	const World::Data::MachineDef* Def = World::Sim::LookupMachine(Pipe->DefId);
	const FString PipeName =
	    Def != nullptr ? FactoryUI::MachineName(Pipe->DefId) : TEXT("机器接口");
	const TCHAR* KindText = UTF8_TO_TCHAR(World::Sim::PipeNodeKindKey(Pipe->Kind));

	// 面板只对机器接口（MachinePort）开放：标题明确标出这是机器与管道交换物品的位置。
	LastTitleLine = FString::Printf(TEXT("机器接口 · %s   @(%d,%d)"), *PipeName, Pipe->X, Pipe->Y);
	LastStatusLine = FString::Printf(
	    TEXT("流量 %u 件/秒（%u 件/tick）· 压力 ×%u · 缓冲 %u/%u 件"),
	    static_cast<unsigned>(Pipe->FlowPerSecond), static_cast<unsigned>(Pipe->FlowPerTick),
	    static_cast<unsigned>(Pipe->Pressure), static_cast<unsigned>(Pipe->Count),
	    static_cast<unsigned>(Pipe->Capacity));
	LastPowerLine = FString::Printf(TEXT("节点类型：%s · %s · 每 tick 最多推进 %u 件"), KindText,
	                                Pipe->Pressure > 1 ? TEXT("泵网络加压") : TEXT("无泵"),
	                                static_cast<unsigned>(Pipe->FlowPerTick));

	const World::Data::ItemDef* Buffered =
	    Pipe->Count > 0 ? World::Sim::LookupItem(Pipe->ItemId) : nullptr;
	const FString BufferText =
	    Buffered != nullptr
	        ? FString::Printf(TEXT("%s ×%u"), *FactoryUI::ItemName(Pipe->ItemId),
	                          static_cast<unsigned>(Pipe->Count))
	        : FString(TEXT("空"));
	const int32 Percent = Pipe->Capacity > 0
	                          ? FMath::Clamp(static_cast<int32>(Pipe->Count) * 100 /
	                                             static_cast<int32>(Pipe->Capacity),
	                                         0, 100)
	                          : 0;

	static constexpr std::int32_t DirX[4] = {0, 1, 0, -1};
	static constexpr std::int32_t DirY[4] = {1, 0, -1, 0};
	const int32 Direction = static_cast<int32>(Pipe->Rotation & 3u);
	FString Downstream = TEXT("无（端点）");
	if (const World::Sim::PipeNode* Next =
	        World.FindPipeAt(Pipe->X + DirX[Direction], Pipe->Y + DirY[Direction]))
	{
		Downstream = FString::Printf(TEXT("管道 → (%d,%d) 缓冲 %u"), Next->X, Next->Y,
		                             static_cast<unsigned>(Next->Count));
	}
	else if (const World::Sim::Machine* Machine =
	             World.FindMachineAt(Pipe->X + DirX[Direction], Pipe->Y + DirY[Direction]))
	{
		Downstream = FString::Printf(TEXT("机器接口 → %s (entity %u)"),
		                             *FactoryUI::MachineName(Machine->DefId), Machine->Id);
	}

	int32 UpstreamCount = 0;
	std::uint32_t UpstreamItems = 0;
	for (int32 Dir = 0; Dir < 4; ++Dir)
	{
		const World::Sim::PipeNode* Neighbor =
		    World.FindPipeAt(Pipe->X + DirX[Dir], Pipe->Y + DirY[Dir]);
		if (Neighbor != nullptr && (Neighbor->Rotation & 3u) == ((Dir + 2) & 3))
		{
			++UpstreamCount;
			UpstreamItems += Neighbor->Count;
		}
	}

	if (TitleText != nullptr)
	{
		TitleText->SetText(FText::FromString(LastTitleLine));
	}
	if (StatusText != nullptr)
	{
		StatusText->SetText(FText::FromString(LastStatusLine));
		StatusText->SetColorAndOpacity(
		    FSlateColor(Pipe->Count > 0 ? FactoryUI::ColorAccent : FactoryUI::ColorDim));
	}
	if (HintText != nullptr)
	{
		HintText->SetText(FText::FromString(
		    TEXT("机器接口：管道与机器装卸物品的位置，在此查看送料流量/缓冲；普通管段不弹面板。")));
	}
	if (PowerText != nullptr)
	{
		PowerText->SetText(FText::FromString(LastPowerLine));
		PowerText->SetColorAndOpacity(FSlateColor(FactoryUI::ColorText));
	}
	if (ProgressText != nullptr)
	{
		ProgressText->SetText(FText::FromString(
		    FString::Printf(TEXT("节点缓冲：%s（%d%%）"), *BufferText, Percent)));
	}
	if (ProgressBar != nullptr)
	{
		ProgressBar->SetPercent(static_cast<float>(Percent) / 100.0f);
		ProgressBar->SetFillColorAndOpacity(FactoryUI::ColorAccent);
	}
	if (RecipeHeaderText != nullptr)
	{
		RecipeHeaderText->SetVisibility(ESlateVisibility::Collapsed);
	}
	if (RecipeBox != nullptr)
	{
		RecipeBox->SetVisibility(ESlateVisibility::Collapsed);
	}
	if (InputText != nullptr)
	{
		InputText->SetText(FText::FromString(FString::Printf(
		    TEXT("上游：%d 路管道，共 %u 件在接近"), UpstreamCount,
		    static_cast<unsigned>(UpstreamItems))));
	}
	if (OutputText != nullptr)
	{
		OutputText->SetText(FText::FromString(FString::Printf(TEXT("下游：%s"), *Downstream)));
	}
	if (FooterText != nullptr)
	{
		FooterText->SetText(FText::FromString(
		    TEXT("world.pipes 查看整网统计 · 暂停菜单可查看键位帮助")));
	}
	RefreshAccumulator = 0.0f;
}

bool UFactoryMachinePanelWidget::OpenForMachine(std::uint32_t EntityId)
{
	UObject* Context = GetOwningPlayer() != nullptr ? static_cast<UObject*>(GetOwningPlayer()) : this;
	USimSubsystem* Sim = USimSubsystem::Get(Context);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return false;
	}
	if (Sim->GetRuntime().GetWorld().FindMachine(EntityId) == nullptr)
	{
		return false;
	}
	MachineId = EntityId;
	bPipeMode = false;
	SetPanelVisible(true);
	RefreshFromSimulation();
	// S51：先刷新标题再播打开特效（否则故障会抓到空标题）。
	PlayOpenFx();
	UE_LOG(LogWorldMachinePanel, Display, TEXT("[S10.2] machine panel opened: entity=%u title=%s"),
	       EntityId, *LastTitleLine);
	return true;
}

bool UFactoryMachinePanelWidget::OpenForTile(std::int32_t X, std::int32_t Y)
{
	UObject* Context = GetOwningPlayer() != nullptr ? static_cast<UObject*>(GetOwningPlayer()) : this;
	USimSubsystem* Sim = USimSubsystem::Get(Context);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return false;
	}
	const World::Sim::Machine* Machine = Sim->GetRuntime().GetWorld().FindMachineAt(X, Y);
	if (Machine != nullptr)
	{
		return OpenForMachine(Machine->Id);
	}
	// 管道面板只在「机器接口」端点（MachinePort）显示：那是管道与机器交换物品的位置，
	// 需要能看到送料流量。普通管段/接头/泵不再弹流量/缓冲/压力面板，回退为普通地块交互。
	const World::Sim::PipeNode* Pipe = Sim->GetRuntime().GetWorld().FindPipeAt(X, Y);
	if (Pipe != nullptr && Pipe->Kind == World::Sim::PipeNodeKind::MachinePort)
	{
		bPipeMode = true;
		PipeTileX = X;
		PipeTileY = Y;
		MachineId = 0xFFFFFFFFu;
		SetPanelVisible(true);
		RefreshFromSimulation();
		// S51：管道（机器接口）模式走同一个打开入口，同样播打开特效。
		PlayOpenFx();
		UE_LOG(LogWorldMachinePanel, Display,
		       TEXT("[S13.3] machine port panel opened: tile=(%d,%d) title=%s flow=%s"), X, Y,
		       *LastTitleLine, *LastStatusLine);
		return true;
	}
	return false;
}

void UFactoryMachinePanelWidget::ClosePanel()
{
	// S51：关闭立即收尾（下次打开从终态开始，不从半透明开始）。
	StopOpenFx();
	SetPanelVisible(false);
}

void UFactoryMachinePanelWidget::SetPanelVisible(bool bVisible)
{
	bPanelOpen = bVisible;
	SetVisibility(bVisible ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	if (bVisible)
	{
		ForceLayoutPrepass();
	}
	else
	{
		HoveredRow = -1;
	}
}

FReply UFactoryMachinePanelWidget::NativeOnMouseButtonDown(const FGeometry& InGeometry,
                                                           const FPointerEvent& InMouseEvent)
{
	if (InMouseEvent.GetEffectingButton() == EKeys::LeftMouseButton)
	{
		const FVector2D ScreenPos = InMouseEvent.GetScreenSpacePosition();
		// 清单第 6 项：点在配方行之外（面板空白处）开始拖动；点在配方行上仍是选配方。
		if (!HandleClickAtScreenPosition(ScreenPos))
		{
			if (UCanvasPanelSlot* PanelSlot = Cast<UCanvasPanelSlot>(Slot))
			{
				bDraggingPanel = true;
				DragStartMouse = ScreenPos;
				DragStartSlotPos = PanelSlot->GetPosition();
			}
		}
	}
	return FReply::Handled();
}

FReply UFactoryMachinePanelWidget::NativeOnMouseMove(const FGeometry& InGeometry,
                                                     const FPointerEvent& InMouseEvent)
{
	if (bDraggingPanel)
	{
		if (UCanvasPanelSlot* PanelSlot = Cast<UCanvasPanelSlot>(Slot))
		{
			const FVector2D Delta = InMouseEvent.GetScreenSpacePosition() - DragStartMouse;
			PanelSlot->SetPosition(DragStartSlotPos + Delta);
		}
		return FReply::Handled();
	}
	int32 NewHovered = -1;
	const FVector2D Position = InMouseEvent.GetScreenSpacePosition();
	for (int32 Index = 0; Index < RecipeRowBorders.Num(); ++Index)
	{
		UBorder* Row = RecipeRowBorders[Index];
		if (Row == nullptr || Row->GetVisibility() == ESlateVisibility::Collapsed ||
		    Row->GetVisibility() == ESlateVisibility::Hidden)
		{
			continue;
		}
		Row->ForceLayoutPrepass();
		if (Row->GetCachedGeometry().IsUnderLocation(Position))
		{
			NewHovered = Index;
			break;
		}
	}
	if (NewHovered != HoveredRow)
	{
		HoveredRow = NewHovered;
		UpdateRecipeRowStyles();
	}
	return FReply::Handled();
}

FReply UFactoryMachinePanelWidget::NativeOnMouseButtonUp(const FGeometry& InGeometry,
                                                         const FPointerEvent& InMouseEvent)
{
	if (bDraggingPanel)
	{
		bDraggingPanel = false;
		return FReply::Handled();
	}
	return Super::NativeOnMouseButtonUp(InGeometry, InMouseEvent);
}

// ---------------------------------------------------------------------------
// S51 面板打开特效：boot-in / 标题故障
//   只动渲染属性或 Slate 自绘，不改任何控件的大小、槽位与 SetVisibility 逻辑。
// ---------------------------------------------------------------------------
void UFactoryMachinePanelWidget::BindOpenFx()
{
	// boot-in 绑 WidgetTree 根外框 RootBorder（HUD 把它固定在中央 940×700）。
	BootIn.Bind(RootBorder, 0.32f, 10.0f);
	BootIn.FinishNow();
	// 标题故障绑标题文本；Source 在每次打开时重抓（标题随机器变）。
	TitleGlitch.Bind(TitleText);
	TitleGlitch.SetIdleGlitch(8.f, 0.22f);
}

void UFactoryMachinePanelWidget::PlayOpenFx()
{
	if (FactoryUI::Fx::GetLevel() == FactoryUI::EUIFxLevel::Off)
	{
		// Off 档：全部静默（boot-in 直接落到终态、不故障、不画像素揭开）。
		BootIn.FinishNow();
		TitleGlitch.Reset();
		return;
	}
	BootIn.Play();
	// 打开瞬间重抓一次标题源：RefreshFromSimulation 刚写入本台机器的标题。
	TitleGlitch.Bind(TitleText);
	TitleGlitch.Trigger(0.7f, 0.35f);
	PixelRevealElapsed = 0.f;
}

void UFactoryMachinePanelWidget::TickOpenFx(float InDeltaTime)
{
	// 两个辅助内部已判断 Off 档；像素揭开在 NativePaint 里再判一次。
	BootIn.Tick(InDeltaTime);
	TitleGlitch.Tick(InDeltaTime);
	if (PixelRevealElapsed >= 0.f)
	{
		PixelRevealElapsed += InDeltaTime;
		if (PixelRevealElapsed >= 0.42f)
		{
			PixelRevealElapsed = -1.f;
		}
	}
}

void UFactoryMachinePanelWidget::StopOpenFx()
{
	// 关闭瞬间收尾：下次打开一定从「全不透明 + 无位移」开始。
	BootIn.FinishNow();
	TitleGlitch.Reset();
}

int32 UFactoryMachinePanelWidget::NativePaint(const FPaintArgs& Args,
                                              const FGeometry& AllottedGeometry,
                                              const FSlateRect& MyCullingRect,
                                              FSlateWindowElementList& OutDrawElements,
                                              int32 LayerId, const FWidgetStyle& InWidgetStyle,
                                              bool bParentEnabled) const
{
	// 先让 Super 画完 WidgetTree 根控件；本面板的自绘内容因此叠在面板底色之上。
	const int32 BaseLayer = Super::NativePaint(Args, AllottedGeometry, MyCullingRect, OutDrawElements,
	                                           LayerId, InWidgetStyle, bParentEnabled);

	// S51：面板像素揭开（标题扫描线已移除）。
	FactoryUI::Fx::PaintPanelPixelReveal(OutDrawElements, BaseLayer + 1, AllottedGeometry, PixelRevealElapsed, 0.42f);
	return BaseLayer;
}
