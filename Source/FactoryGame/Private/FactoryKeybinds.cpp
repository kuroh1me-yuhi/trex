// world - S27 共用键位表实现（唯一数据源）。
#include "FactoryKeybinds.h"

namespace FactoryKeys
{
namespace
{
TArray<FKeyGroup> BuildGroups()
{
	TArray<FKeyGroup> Groups;

	{
		FKeyGroup Group;
		Group.Title = TEXT("移动");
		Group.Hint = TEXT("MOVE");
		Group.Rows = {
		    {TEXT("W A S D"), TEXT("前进 / 左移 / 后退 / 右移")},
		    {TEXT("空格"), TEXT("跳跃")},
		    {TEXT("鼠标"), TEXT("视角")},
		    {TEXT("C"), TEXT("第一 / 第三人称")},
		};
		Groups.Add(Group);
	}
	{
		FKeyGroup Group;
		Group.Title = TEXT("建造");
		Group.Hint = TEXT("BUILD");
		Group.Rows = {
		    {TEXT("V"), TEXT("俯视建造视角")},
		    {TEXT("1–0"), TEXT("选择建造物")},
		    {TEXT("[ ]"), TEXT("上一个 / 下一个建造物")},
		    {TEXT("滚轮"), TEXT("上一个 / 下一个建造分类")},
		    {TEXT("R"), TEXT("旋转朝向")},
		    {TEXT("X"), TEXT("拆除模式")},
		    {TEXT("左键"), TEXT("放置 / 拆除 / 点界面")},
		};
		Groups.Add(Group);
	}
	{
		FKeyGroup Group;
		Group.Title = TEXT("交互");
		Group.Hint = TEXT("INTERACT");
		Group.Rows = {
		    {TEXT("右键"), TEXT("互动 / 拾起掉落物 / 给机器送料")},
		    {TEXT("Q"), TEXT("丢弃选中物（生成可捡回掉落物）")},
		    {TEXT("F"), TEXT("循环机器配方")},
		};
		Groups.Add(Group);
	}
	{
		FKeyGroup Group;
		Group.Title = TEXT("界面");
		Group.Hint = TEXT("UI");
		Group.Rows = {
		    {TEXT("E / Tab / I"), TEXT("物品栏")},
		    {TEXT("N"), TEXT("科技树")},
		    {TEXT("G"), TEXT("机器面板")},
		    {TEXT("T"), TEXT("开始下一项研究")},
		    {TEXT("H"), TEXT("键位帮助（本页）")},
		    {TEXT("U"), TEXT("收起 / 展开目标")},
		    {TEXT("Esc"), TEXT("暂停 / 关闭面板")},
		};
		Groups.Add(Group);
	}
	{
		FKeyGroup Group;
		Group.Title = TEXT("存档");
		Group.Hint = TEXT("SAVE");
		Group.Rows = {
		    {TEXT("K"), TEXT("快速存档")},
		    {TEXT("L"), TEXT("快速读取")},
		};
		Groups.Add(Group);
	}
	return Groups;
}
} // namespace

const TArray<FKeyGroup>& GetGroups()
{
	static const TArray<FKeyGroup> Groups = BuildGroups();
	return Groups;
}

int32 GetTotalRowCount()
{
	int32 Count = 0;
	for (const FKeyGroup& Group : GetGroups())
	{
		Count += Group.Rows.Num();
	}
	return Count;
}

FString FormatSummary()
{
	FString Text;
	for (const FKeyGroup& Group : GetGroups())
	{
		if (!Text.IsEmpty())
		{
			Text += TEXT(" ");
		}
		Text += FString::Printf(TEXT("%s:%d"), *Group.Title, Group.Rows.Num());
	}
	return Text;
}

FString FormatFlatLine()
{
	FString Text;
	for (const FKeyGroup& Group : GetGroups())
	{
		if (!Text.IsEmpty())
		{
			Text += TEXT(" · ");
		}
		Text += FString::Printf(TEXT("%s："), *Group.Title);
		bool bFirst = true;
		for (const FKeyRow& Row : Group.Rows)
		{
			if (!bFirst)
			{
				Text += TEXT(" / ");
			}
			bFirst = false;
			Text += FString::Printf(TEXT("%s %s"), *Row.Key, *Row.Action);
		}
	}
	return Text;
}

bool ContainsKey(const FString& Key)
{
	for (const FKeyGroup& Group : GetGroups())
	{
		for (const FKeyRow& Row : Group.Rows)
		{
			if (Row.Key.Equals(Key, ESearchCase::IgnoreCase))
			{
				return true;
			}
		}
	}
	return false;
}

} // namespace FactoryKeys
