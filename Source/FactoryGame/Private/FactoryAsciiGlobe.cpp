// world - S45 标题页 ASCII 地球：字符画生成（表现层，不进 Core）。
//
// 数据：一张 10° 粗网格陆地表（行 = 纬度带，列 = 经度带）。每帧按自转角对 Columns×Rows 个
// 字符格逐个取样：屏幕格还原成单位球面点 → 反向自转/倾斜到星球本体 → 换算经纬度查表 →
// 按固定光照的明暗挑字符（陆地 / 海洋 / 冰盖各一组）。字符宽高约 1:2，横向半径取纵向的 2 倍即正圆。
#include "FactoryAsciiGlobe.h"

#include "Math/UnrealMathUtility.h"

namespace FactoryAsciiGlobe
{
namespace
{
// 行 i 覆盖纬度 [70-10i, 80-10i]（i = 0..15）；列 j 覆盖经度 [-180+10j, -170+10j]（j = 0..35）。
// '#' 陆地，'.' 海洋，'*' 南极冰盖。
constexpr int32 MapRows = 16;
constexpr int32 MapCols = 36;
const TCHAR* const WorldMap[MapRows] = {
	TEXT(".....###########...#...##.######...."), // 70–80N 北极群岛 / 格陵兰 / 西伯利亚北岸
	TEXT("#################.##################"), // 60–70N 阿拉斯加 / 加拿大 / 欧亚北部
	TEXT("..###########....##################."), // 50–60N
	TEXT(".....#######.....################..."), // 40–50N 美国北部 / 欧亚中部
	TEXT(".....#######.....##.#############..."), // 30–40N 美国南部 / 地中海 / 中东
	TEXT(".....######.....################...."), // 20–30N 墨西哥 / 撒哈拉 / 阿拉伯 / 印度 / 华南
	TEXT(".......####.....###############....."), // 10–20N 中美 / 萨赫勒 / 印度 / 东南亚
	TEXT(".........####...########.######....."), // 0–10N  南美北部 / 非洲赤道 / 东南亚
	TEXT("..........#####..######....########."), // 0–10S  南美 / 非洲中部 / 印尼 / 巴布亚
	TEXT("..........#####...######.....#####.."), // 10–20S 南美 / 非洲南部 / 马达加斯加 / 澳洲
	TEXT("..........###.....#####......#####.."), // 20–30S
	TEXT("..........###.....###........#####.#"), // 30–40S 南非 / 澳洲南部 / 新西兰北岛
	TEXT("..........##....................#.##"), // 40–50S 巴塔哥尼亚 / 塔斯马尼亚 / 新西兰南岛
	TEXT("..........##........................"), // 50–60S 火地岛
	TEXT("************************************"), // 60–70S 南极
	TEXT("************************************"), // 70–80S 南极
};

constexpr float RadiusX = 27.0f; // 横向半径（字符列）
constexpr float RadiusY = 13.5f; // 纵向半径（字符行）；RadiusX = 2 × RadiusY → 正圆
constexpr float CellDeg = 10.0f; // 地图一格 = 10°
constexpr float AxialTiltDeg = 20.0f;
// 固定光源（左上前方），已归一化。
constexpr float LightX = -0.4506f;
constexpr float LightY = 0.3505f;
constexpr float LightZ = 0.8211f;

/** 明暗 → 字符：夜面留空，越亮字符越密；陆地、冰盖、海洋各用一组。 */
TCHAR ShadeCell(TCHAR Cell, float Intensity)
{
	if (Intensity < 0.22f)
	{
		return TEXT(' ');
	}
	switch (Cell)
	{
	case TEXT('#'):
		return Intensity < 0.45f ? TEXT('+') : (Intensity < 0.70f ? TEXT('%') : TEXT('#'));
	case TEXT('*'):
		return Intensity < 0.55f ? TEXT('+') : TEXT('*');
	default:
		return Intensity < 0.45f ? TEXT('.') : (Intensity < 0.70f ? TEXT(':') : TEXT('-'));
	}
}
} // namespace

FString RenderFrame(float AngleRad)
{
	const float CenterX = 0.5f * static_cast<float>(Columns - 1);
	const float CenterY = 0.5f * static_cast<float>(Rows - 1);
	const float SpinCos = FMath::Cos(AngleRad);
	const float SpinSin = FMath::Sin(AngleRad);
	const float TiltRad = FMath::DegreesToRadians(AxialTiltDeg);
	const float TiltCos = FMath::Cos(TiltRad);
	const float TiltSin = FMath::Sin(TiltRad);

	FString Frame;
	Frame.Reserve(Rows * (Columns + 1));
	for (int32 Row = 0; Row < Rows; ++Row)
	{
		for (int32 Col = 0; Col < Columns; ++Col)
		{
			// 屏幕格 → 单位球面上的可见点（+X 向右、+Y 向上、+Z 指向观察者）。
			const float X = (static_cast<float>(Col) - CenterX) / RadiusX;
			const float Y = -(static_cast<float>(Row) - CenterY) / RadiusY;
			const float Depth2 = X * X + Y * Y;
			if (Depth2 > 1.0f)
			{
				Frame.AppendChar(TEXT(' '));
				continue;
			}
			const float Z = FMath::Sqrt(1.0f - Depth2);

			// 反向自转（绕 Y）再反向倾斜（绕 Z）→ 星球本体坐标 G。
			const float X1 = X * SpinCos - Z * SpinSin;
			const float Z1 = X * SpinSin + Z * SpinCos;
			const float GX = X1 * TiltCos + Y * TiltSin;
			const float GY = -X1 * TiltSin + Y * TiltCos;
			const float GZ = Z1;

			const float LatDeg = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(GY, -1.0f, 1.0f)));
			const float LonDeg = FMath::RadiansToDegrees(FMath::Atan2(GX, GZ));
			TCHAR Cell = TEXT('.');
			if (LatDeg < 80.0f)
			{
				const int32 MapRow = FMath::Clamp(FMath::FloorToInt((80.0f - LatDeg) / CellDeg), 0, MapRows - 1);
				const int32 MapCol = FMath::Clamp(FMath::FloorToInt((LonDeg + 180.0f) / CellDeg), 0, MapCols - 1);
				Cell = WorldMap[MapRow][MapCol];
			}

			const float Lit = FMath::Max(0.0f, X * LightX + Y * LightY + Z * LightZ);
			Frame.AppendChar(ShadeCell(Cell, 0.10f + 0.90f * Lit));
		}
		if (Row + 1 < Rows)
		{
			Frame.AppendChar(TEXT('\n'));
		}
	}
	return Frame;
}
} // namespace FactoryAsciiGlobe
