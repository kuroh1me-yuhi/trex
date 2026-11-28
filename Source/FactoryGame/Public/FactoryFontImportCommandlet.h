// world - S10.2 字体资产导入命令let（无 Slate 依赖）。
//
// 为什么不用编辑器自带的 FontFileImportFactory：
//   它在 PostEditChangeProperty 里无条件调用 FSlateApplication::Get()，而
//   `-run=pythonscript` 的无 Slate 环境会在导入 FontFace 时直接断言崩溃；
//   `-game` 下虽然 Slate 存在，但字体导入又会访问未初始化的字体缓存而 AV。
//   因此这里直接构造 UFontFace + UFont 并保存包，等价于编辑器导入的结果：
//     Content/UI/Fonts/NotoSansSC-Regular.uasset      (UFontFace, inline OTF)
//     Content/UI/Fonts/NotoSansSC-Regular_Font.uasset (UFont, runtime composite)
//
// 用法：
//   UnrealEditor-Cmd.exe World.uproject -run=FactoryFontImport -unattended -nosplash -nullrhi
//
// 幂等：重复执行会覆盖同样的两个包。字体源文件缺失时返回 1 并打日志。
#pragma once

#include "CoreMinimal.h"

#include "Commandlets/Commandlet.h"

#include "FactoryFontImportCommandlet.generated.h"

UCLASS()
class FACTORYGAME_API UFactoryFontImportCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	UFactoryFontImportCommandlet();

	virtual int32 Main(const FString& Params) override;
};
