// world - SG1 星系图鉴：程序化「星系照片」烘焙实现。见 FactoryGalaxyPortrait.h。
#include "FactoryGalaxyPortrait.h"

#include "Engine/Texture2D.h"

namespace
{

using World::Space::GalaxyNebulaKind;
using World::Space::GalaxyPlanet;
using World::Space::GalaxyPlanetKind;
using World::Space::GalaxyStarClass;

constexpr float kPi = 3.14159265358979f;

// ---------------------------------------------------------------------------
// 基础数学：饱和 / 平滑阶梯 / 整数哈希 / 值噪声
// ---------------------------------------------------------------------------

FORCEINLINE float Sat(float X)
{
	return X < 0.0f ? 0.0f : (X > 1.0f ? 1.0f : X);
}

FORCEINLINE float SmoothStep01(float Edge0, float Edge1, float X)
{
	const float T = Sat((X - Edge0) / FMath::Max(Edge1 - Edge0, 1e-5f));
	return T * T * (3.0f - 2.0f * T);
}

FORCEINLINE uint32 MixHash(uint32 X)
{
	X ^= X >> 16;
	X *= 0x7feb352du;
	X ^= X >> 15;
	X *= 0x846ca68bu;
	X ^= X >> 16;
	return X;
}

FORCEINLINE float Hash01i(int32 X, int32 Y, uint32 Seed)
{
	const uint32 H = MixHash(static_cast<uint32>(X) * 0x9E3779B1u ^
	                         static_cast<uint32>(Y) * 0x85EBCA77u ^ (Seed * 0xC2B2AE3Du));
	return static_cast<float>(H >> 8) * (1.0f / 16777216.0f);
}

FORCEINLINE float Hash01u(uint32 N, uint32 Seed)
{
	return static_cast<float>(MixHash(N * 0x27D4EB2Du + Seed * 0x165667B1u) >> 8) *
	       (1.0f / 16777216.0f);
}

FORCEINLINE float Fade5(float T)
{
	return T * T * T * (T * (T * 6.0f - 15.0f) + 10.0f);
}

float ValueNoise(float X, float Y, uint32 Seed)
{
	const float FX = FMath::FloorToFloat(X);
	const float FY = FMath::FloorToFloat(Y);
	const int32 IX = static_cast<int32>(FX);
	const int32 IY = static_cast<int32>(FY);
	const float TX = Fade5(X - FX);
	const float TY = Fade5(Y - FY);
	const float V00 = Hash01i(IX, IY, Seed);
	const float V10 = Hash01i(IX + 1, IY, Seed);
	const float V01 = Hash01i(IX, IY + 1, Seed);
	const float V11 = Hash01i(IX + 1, IY + 1, Seed);
	const float A = V00 + (V10 - V00) * TX;
	const float B = V01 + (V11 - V01) * TX;
	return A + (B - A) * TY;
}

float Fbm(float X, float Y, int32 Octaves, uint32 Seed)
{
	float Sum = 0.0f;
	float Amp = 0.5f;
	float Norm = 0.0f;
	for (int32 I = 0; I < Octaves; ++I)
	{
		Sum += Amp * ValueNoise(X, Y, Seed + static_cast<uint32>(I) * 131u);
		Norm += Amp;
		X = X * 2.07f + 11.3f;
		Y = Y * 2.07f - 7.1f;
		Amp *= 0.5f;
	}
	return Sum / FMath::Max(Norm, 1e-5f);
}

/// 脊状噪声：1-|2n-1|，多层取最大，用于熔岩裂缝 / 冰裂缝 / 尘埃带。
float Ridged(float X, float Y, int32 Octaves, uint32 Seed)
{
	float Acc = 0.0f;
	float Amp = 1.0f;
	for (int32 I = 0; I < Octaves; ++I)
	{
		const float N = 1.0f - FMath::Abs(2.0f * ValueNoise(X, Y, Seed + static_cast<uint32>(I) * 977u) - 1.0f);
		Acc = FMath::Max(Acc, N * Amp);
		X = X * 2.11f + 3.7f;
		Y = Y * 2.11f + 1.9f;
		Amp *= 0.62f;
	}
	return Acc;
}

// ---------------------------------------------------------------------------
// 调色板：恒星按光谱型，行星按类型，星云按种类
// ---------------------------------------------------------------------------

struct FStarLook
{
	FLinearColor Tint;
	FLinearColor Core;
	float Glow = 1.0f;
	float Disc = 0.55f;
};

FStarLook LookUpStar(GalaxyStarClass Star)
{
	switch (Star)
	{
	case GalaxyStarClass::RedDwarf:
		return {FLinearColor(1.00f, 0.34f, 0.20f, 1.0f), FLinearColor(1.00f, 0.70f, 0.48f, 1.0f), 0.55f, 0.44f};
	case GalaxyStarClass::Orange:
		return {FLinearColor(1.00f, 0.62f, 0.26f, 1.0f), FLinearColor(1.00f, 0.86f, 0.62f, 1.0f), 0.85f, 0.50f};
	case GalaxyStarClass::Yellow:
		return {FLinearColor(1.00f, 0.90f, 0.60f, 1.0f), FLinearColor(1.00f, 0.98f, 0.90f, 1.0f), 1.00f, 0.56f};
	case GalaxyStarClass::White:
		return {FLinearColor(0.96f, 0.97f, 1.00f, 1.0f), FLinearColor(1.00f, 1.00f, 1.00f, 1.0f), 1.10f, 0.58f};
	case GalaxyStarClass::Blue:
		return {FLinearColor(0.56f, 0.74f, 1.00f, 1.0f), FLinearColor(0.86f, 0.94f, 1.00f, 1.0f), 1.20f, 0.60f};
	case GalaxyStarClass::BrownDwarf:
		return {FLinearColor(0.60f, 0.30f, 0.19f, 1.0f), FLinearColor(0.88f, 0.52f, 0.32f, 1.0f), 0.22f, 0.46f};
	case GalaxyStarClass::WhiteDwarf:
		return {FLinearColor(0.84f, 0.94f, 1.00f, 1.0f), FLinearColor(1.00f, 1.00f, 1.00f, 1.0f), 1.30f, 0.20f};
	case GalaxyStarClass::NeutronStar:
		return {FLinearColor(0.78f, 0.90f, 1.00f, 1.0f), FLinearColor(1.00f, 1.00f, 1.00f, 1.0f), 1.50f, 0.09f};
	case GalaxyStarClass::BlackHole:
		return {FLinearColor(1.00f, 0.56f, 0.20f, 1.0f), FLinearColor(1.00f, 0.92f, 0.70f, 1.0f), 0.0f, 0.26f};
	}
	return {FLinearColor(1.0f, 1.0f, 1.0f, 1.0f), FLinearColor(1.0f, 1.0f, 1.0f, 1.0f), 1.0f, 0.5f};
}

FLinearColor NebulaTint(GalaxyNebulaKind Kind)
{
	switch (Kind)
	{
	case GalaxyNebulaKind::Emission:
		return FLinearColor(1.00f, 0.32f, 0.46f, 1.0f);
	case GalaxyNebulaKind::Planetary:
		return FLinearColor(0.36f, 0.95f, 0.82f, 1.0f);
	case GalaxyNebulaKind::SupernovaRemnant:
		return FLinearColor(1.00f, 0.74f, 0.32f, 1.0f);
	case GalaxyNebulaKind::Dark:
		return FLinearColor(0.42f, 0.44f, 0.58f, 1.0f);
	}
	return FLinearColor(0.6f, 0.6f, 0.7f, 1.0f);
}

FLinearColor AtmoColor(GalaxyPlanetKind Kind)
{
	switch (Kind)
	{
	case GalaxyPlanetKind::Rocky:
		return FLinearColor(0.45f, 0.62f, 0.85f, 1.0f);
	case GalaxyPlanetKind::Lava:
		return FLinearColor(1.00f, 0.42f, 0.16f, 1.0f);
	case GalaxyPlanetKind::Ice:
		return FLinearColor(0.66f, 0.86f, 1.00f, 1.0f);
	case GalaxyPlanetKind::GasGiant:
		return FLinearColor(0.58f, 0.74f, 0.92f, 1.0f);
	}
	return FLinearColor(0.60f, 0.70f, 0.80f, 1.0f);
}

float AtmoStrength(GalaxyPlanetKind Kind)
{
	switch (Kind)
	{
	case GalaxyPlanetKind::Rocky:
		return 0.40f;
	case GalaxyPlanetKind::Lava:
		return 0.55f;
	case GalaxyPlanetKind::Ice:
		return 0.60f;
	case GalaxyPlanetKind::GasGiant:
		return 0.85f;
	}
	return 0.40f;
}

void GasGiantPalette(uint32 Seed, FLinearColor& OutA, FLinearColor& OutB, FLinearColor& OutStorm)
{
	const float Roll = Hash01u(Seed, 0x51ED270Bu);
	if (Roll < 0.25f)
	{
		OutA = FLinearColor(0.80f, 0.64f, 0.42f, 1.0f);
		OutB = FLinearColor(0.40f, 0.29f, 0.21f, 1.0f);
		OutStorm = FLinearColor(0.90f, 0.46f, 0.32f, 1.0f);
	}
	else if (Roll < 0.50f)
	{
		OutA = FLinearColor(0.64f, 0.76f, 0.82f, 1.0f);
		OutB = FLinearColor(0.24f, 0.36f, 0.48f, 1.0f);
		OutStorm = FLinearColor(0.92f, 0.94f, 0.98f, 1.0f);
	}
	else if (Roll < 0.75f)
	{
		OutA = FLinearColor(0.84f, 0.68f, 0.58f, 1.0f);
		OutB = FLinearColor(0.50f, 0.33f, 0.34f, 1.0f);
		OutStorm = FLinearColor(0.96f, 0.82f, 0.64f, 1.0f);
	}
	else
	{
		OutA = FLinearColor(0.68f, 0.62f, 0.84f, 1.0f);
		OutB = FLinearColor(0.30f, 0.26f, 0.46f, 1.0f);
		OutStorm = FLinearColor(0.94f, 0.88f, 1.00f, 1.0f);
	}
}

// ---------------------------------------------------------------------------
// 画布
// ---------------------------------------------------------------------------

struct FGalaxyImage
{
	int32 W = 0;
	int32 H = 0;
	TArray<FLinearColor> Pixels;

	void Reset(int32 InW, int32 InH)
	{
		W = InW;
		H = InH;
		Pixels.SetNumUninitialized(W * H);
		for (FLinearColor& P : Pixels)
		{
			P = FLinearColor(0.0f, 0.0f, 0.0f, 0.0f);
		}
	}

	FORCEINLINE bool InBounds(int32 X, int32 Y) const
	{
		return X >= 0 && Y >= 0 && X < W && Y < H;
	}

	FORCEINLINE FLinearColor& At(int32 X, int32 Y) { return Pixels[Y * W + X]; }

	/// 加色（发光 / 星点）；不动 alpha。
	void Add(int32 X, int32 Y, const FLinearColor& C, float Amount = 1.0f)
	{
		if (!InBounds(X, Y) || Amount <= 0.0f)
		{
			return;
		}
		FLinearColor& D = At(X, Y);
		D.R += C.R * Amount;
		D.G += C.G * Amount;
		D.B += C.B * Amount;
	}

	/// 覆盖混合（有 alpha 的物体）；不动 alpha。
	void Blend(int32 X, int32 Y, const FLinearColor& C, float Alpha)
	{
		if (!InBounds(X, Y) || Alpha <= 0.0f)
		{
			return;
		}
		const float A = Sat(Alpha);
		FLinearColor& D = At(X, Y);
		D.R = D.R * (1.0f - A) + C.R * A;
		D.G = D.G * (1.0f - A) + C.G * A;
		D.B = D.B * (1.0f - A) + C.B * A;
	}
};

UTexture2D* MakeTexture(const FGalaxyImage& Image, const TCHAR* DebugName)
{
	if (Image.W <= 0 || Image.H <= 0 || Image.Pixels.Num() != Image.W * Image.H)
	{
		return nullptr;
	}
	TArray<FColor> Bytes;
	Bytes.SetNumUninitialized(Image.Pixels.Num());
	for (int32 I = 0; I < Image.Pixels.Num(); ++I)
	{
		Bytes[I] = Image.Pixels[I].ToFColor(/*bSRGB=*/false);
	}
	const TConstArrayView64<uint8> Data(reinterpret_cast<const uint8*>(Bytes.GetData()),
	                                    static_cast<int64>(Bytes.Num()) * static_cast<int64>(sizeof(FColor)));
	UTexture2D* Texture =
		UTexture2D::CreateTransient(Image.W, Image.H, PF_B8G8R8A8, FName(DebugName), Data);
	if (Texture == nullptr)
	{
		return nullptr;
	}
	Texture->Filter = TF_Bilinear;
	Texture->AddressX = TA_Clamp;
	Texture->AddressY = TA_Clamp;
	Texture->NeverStream = true;
	Texture->LODGroup = TEXTUREGROUP_UI;
	// CreateTransient(带数据) 已在内部 UpdateResource 一次；上面改的采样设置要再过一遍才生效。
	Texture->UpdateResource();
	return Texture;
}

// ---------------------------------------------------------------------------
// 星野 / 星云
// ---------------------------------------------------------------------------

FLinearColor StarPointTint(float Roll)
{
	if (Roll < 0.16f)
	{
		return FLinearColor(1.00f, 0.80f, 0.62f, 1.0f);
	}
	if (Roll < 0.56f)
	{
		return FLinearColor(0.92f, 0.95f, 1.00f, 1.0f);
	}
	if (Roll < 0.86f)
	{
		return FLinearColor(0.72f, 0.84f, 1.00f, 1.0f);
	}
	return FLinearColor(0.98f, 0.72f, 0.60f, 1.0f);
}

/// 星点：按格子撒点 + 高斯核，最亮的加十字星芒。
void SplatStars(FGalaxyImage& Image, uint32 Seed, float Cell, float Density, float Brightness)
{
	const int32 GXCount = FMath::CeilToInt(static_cast<float>(Image.W) / Cell) + 1;
	const int32 GYCount = FMath::CeilToInt(static_cast<float>(Image.H) / Cell) + 1;
	for (int32 GY = 0; GY < GYCount; ++GY)
	{
		for (int32 GX = 0; GX < GXCount; ++GX)
		{
			const float Roll = Hash01i(GX, GY, Seed);
			if (Roll > Density)
			{
				continue;
			}
			const float PX = (static_cast<float>(GX) + Hash01i(GX, GY, Seed + 1u)) * Cell;
			const float PY = (static_cast<float>(GY) + Hash01i(GX, GY, Seed + 2u)) * Cell;
			const float Rank = Sat(Roll / FMath::Max(Density, 1e-3f));
			const float Bright = Brightness * (0.30f + 2.6f * Rank * Rank);
			const float Sigma = 0.55f + 0.75f * Hash01i(GX, GY, Seed + 3u);
			const FLinearColor Tint = StarPointTint(Hash01i(GX, GY, Seed + 4u));
			const int32 IX = FMath::RoundToInt(PX);
			const int32 IY = FMath::RoundToInt(PY);
			const int32 R = FMath::Max(1, FMath::CeilToInt(Sigma * 2.4f));
			for (int32 OY = -R; OY <= R; ++OY)
			{
				for (int32 OX = -R; OX <= R; ++OX)
				{
					const float DX = static_cast<float>(OX);
					const float DY = static_cast<float>(OY);
					const float Fall = FMath::Exp(-(DX * DX + DY * DY) / (Sigma * Sigma));
					if (Fall < 0.02f)
					{
						continue;
					}
					Image.Add(IX + OX, IY + OY, Tint, Bright * Fall);
				}
			}
			if (Bright > Brightness * 2.2f)
			{
				const float G = Bright * 0.22f;
				for (int32 K = 1; K <= 5; ++K)
				{
					const float Fall = G * (1.0f - static_cast<float>(K) / 6.0f);
					Image.Add(IX + K, IY, Tint, Fall);
					Image.Add(IX - K, IY, Tint, Fall);
					Image.Add(IX, IY + K, Tint, Fall);
					Image.Add(IX, IY - K, Tint, Fall);
				}
			}
		}
	}
}

/// 银道雾：一条对角的低频 fbm 亮带。
void DrawMilkyWay(FGalaxyImage& Image, uint32 Seed, float Angle, float WidthFactor, float Strength)
{
	const float CosA = FMath::Cos(Angle);
	const float SinA = FMath::Sin(Angle);
	const float HalfW = static_cast<float>(Image.H) * WidthFactor;
	const float InvHalfW2 = 1.0f / FMath::Max(HalfW * HalfW, 1.0f);
	for (int32 Y = 0; Y < Image.H; ++Y)
	{
		for (int32 X = 0; X < Image.W; ++X)
		{
			const float PX = static_cast<float>(X) + 0.5f - static_cast<float>(Image.W) * 0.5f;
			const float PY = static_cast<float>(Y) + 0.5f - static_cast<float>(Image.H) * 0.5f;
			const float Across = -PX * SinA + PY * CosA;
			const float Band = FMath::Exp(-(Across * Across) * InvHalfW2);
			if (Band < 0.03f)
			{
				continue;
			}
			const float N = Fbm(PX * 0.0045f, PY * 0.0045f, 4, Seed + 5u);
			const float Dust = SmoothStep01(0.34f, 0.72f, N);
			Image.Add(X, Y, FLinearColor(0.24f, 0.28f, 0.44f, 1.0f),
			          Band * Strength * (0.14f + 0.5f * Dust));
		}
	}
}

/// 星云雾：低频 fbm 加色，越靠圆/画面中心越浓。
void DrawNebulaHaze(FGalaxyImage& Image, float CX, float CY, float Radius, GalaxyNebulaKind Kind,
                    float Density, uint32 Seed)
{
	const FLinearColor Tint = NebulaTint(Kind);
	const float Inv = 1.0f / FMath::Max(Radius, 1.0f);
	const float DensityScale = 0.55f + 0.35f * static_cast<float>(Density);
	const int32 X0 = FMath::Max(0, FMath::FloorToInt(CX - Radius));
	const int32 X1 = FMath::Min(Image.W - 1, FMath::CeilToInt(CX + Radius));
	const int32 Y0 = FMath::Max(0, FMath::FloorToInt(CY - Radius));
	const int32 Y1 = FMath::Min(Image.H - 1, FMath::CeilToInt(CY + Radius));
	for (int32 Y = Y0; Y <= Y1; ++Y)
	{
		for (int32 X = X0; X <= X1; ++X)
		{
			const float DX = (static_cast<float>(X) + 0.5f - CX) * Inv;
			const float DY = (static_cast<float>(Y) + 0.5f - CY) * Inv;
			const float D2 = DX * DX + DY * DY;
			if (D2 > 1.0f)
			{
				continue;
			}
			const float N = Fbm(DX * 2.4f + 3.0f, DY * 2.4f - 1.0f, 4, Seed + 77u);
			const float Mask = Sat(N * 1.55f - 0.40f) * FMath::Exp(-FMath::Sqrt(D2) * 0.9f);
			Image.Add(X, Y, Tint, Mask * DensityScale * 0.55f);
		}
	}
}

// ---------------------------------------------------------------------------
// 恒星与遗迹
// ---------------------------------------------------------------------------

void DrawStarGlow(FGalaxyImage& Image, float CX, float CY, float R, const FStarLook& Look,
                  uint32 Seed, float GlowScale, float Strength)
{
	if (GlowScale <= 0.0f)
	{
		return;
	}
	const float Outer = R * GlowScale;
	const int32 X0 = FMath::Max(0, FMath::FloorToInt(CX - Outer));
	const int32 X1 = FMath::Min(Image.W - 1, FMath::CeilToInt(CX + Outer));
	const int32 Y0 = FMath::Max(0, FMath::FloorToInt(CY - Outer));
	const int32 Y1 = FMath::Min(Image.H - 1, FMath::CeilToInt(CY + Outer));
	for (int32 Y = Y0; Y <= Y1; ++Y)
	{
		for (int32 X = X0; X <= X1; ++X)
		{
			const float DX = static_cast<float>(X) + 0.5f - CX;
			const float DY = static_cast<float>(Y) + 0.5f - CY;
			const float Dist = FMath::Sqrt(DX * DX + DY * DY);
			if (Dist > Outer || Dist < 1e-4f)
			{
				continue;
			}
			const float RN = Dist / R;
			const float I = FMath::Exp(-FMath::Max(RN - 1.0f, 0.0f) * 1.55f);
			if (I < 0.004f)
			{
				continue;
			}
			const float Angle = FMath::Atan2(DY, DX);
			const float Streak = 0.58f + 0.62f * Fbm(Angle * 1.9f, RN * 1.1f, 3, Seed + 17u);
			Image.Add(X, Y, Look.Tint, I * Streak * 0.50f * Strength);
			Image.Add(X, Y, Look.Tint, I * I * 0.55f * Strength);
		}
	}
}

void DrawStarDisc(FGalaxyImage& Image, float CX, float CY, float R, const FStarLook& Look,
                  GalaxyStarClass Star, uint32 Seed)
{
	const int32 X0 = FMath::Max(0, FMath::FloorToInt(CX - R - 1.0f));
	const int32 X1 = FMath::Min(Image.W - 1, FMath::CeilToInt(CX + R + 1.0f));
	const int32 Y0 = FMath::Max(0, FMath::FloorToInt(CY - R - 1.0f));
	const int32 Y1 = FMath::Min(Image.H - 1, FMath::CeilToInt(CY + R + 1.0f));
	for (int32 Y = Y0; Y <= Y1; ++Y)
	{
		for (int32 X = X0; X <= X1; ++X)
		{
			const float DX = (static_cast<float>(X) + 0.5f - CX) / R;
			const float DY = (static_cast<float>(Y) + 0.5f - CY) / R;
			const float D2 = DX * DX + DY * DY;
			if (D2 > 1.0f)
			{
				continue;
			}
			const float D = FMath::Sqrt(D2);
			const float Limb = 1.0f - 0.42f * D2;
			float Gran = 0.86f + 0.30f * Fbm(DX * 7.5f, DY * 7.5f, 3, Seed + 5u);
			if (Star == GalaxyStarClass::BrownDwarf)
			{
				const float Bands = 0.5f + 0.5f * FMath::Sin(DY * 9.0f + 1.6f * Fbm(DX * 2.0f, DY * 2.0f, 2, Seed));
				Gran *= 0.70f + 0.5f * Bands;
			}
			FLinearColor Col = Look.Tint * (Limb * Gran);
			const float Hot = FMath::Pow(Sat(1.0f - D), 2.2f);
			Col.R += Look.Core.R * Hot * 0.40f;
			Col.G += Look.Core.G * Hot * 0.40f;
			Col.B += Look.Core.B * Hot * 0.40f;
			const float Cov = Sat((1.0f - D) * R * 1.5f + 0.5f);
			Image.Blend(X, Y, Col, Cov);
		}
	}
}

/// 逆光剪影行星（凌星）：近黑圆盘 + 朝恒星一侧的亮缘 + 薄大气。
void DrawSilhouettePlanet(FGalaxyImage& Image, float CX, float CY, float R,
                          const FLinearColor& RimColor, float LightX, float LightY)
{
	const FLinearColor Body(0.008f, 0.010f, 0.014f, 1.0f);
	const int32 X0 = FMath::Max(0, FMath::FloorToInt(CX - R * 1.16f));
	const int32 X1 = FMath::Min(Image.W - 1, FMath::CeilToInt(CX + R * 1.16f));
	const int32 Y0 = FMath::Max(0, FMath::FloorToInt(CY - R * 1.16f));
	const int32 Y1 = FMath::Min(Image.H - 1, FMath::CeilToInt(CY + R * 1.16f));
	for (int32 Y = Y0; Y <= Y1; ++Y)
	{
		for (int32 X = X0; X <= X1; ++X)
		{
			const float DX = (static_cast<float>(X) + 0.5f - CX) / R;
			const float DY = (static_cast<float>(Y) + 0.5f - CY) / R;
			const float D2 = DX * DX + DY * DY;
			if (D2 > 1.16f)
			{
				continue;
			}
			const float D = FMath::Sqrt(FMath::Max(D2, 1e-6f));
			if (D2 > 1.0f)
			{
				// 行星大气外缘
				const float Fall = FMath::Exp(-(D - 1.0f) * 26.0f);
				const float Towards = Sat((DX / D) * LightX + (DY / D) * LightY);
				Image.Add(X, Y, RimColor, Fall * 0.45f * (0.25f + 0.75f * Towards));
				continue;
			}
			const float Towards = Sat((DX / D) * LightX + (DY / D) * LightY);
			const float Rim = FMath::Pow(1.0f - D2, 3.0f) * (0.18f + 1.1f * Towards * Towards);
			FLinearColor Col = Body;
			Col.R += RimColor.R * Rim;
			Col.G += RimColor.G * Rim;
			Col.B += RimColor.B * Rim;
			const float Cov = Sat((1.0f - D) * R * 1.6f + 0.5f);
			Image.Blend(X, Y, Col, Cov);
		}
	}
}

/// 椭圆亮环（碎屑带 / 吸积盘 / 磁层环）。
void DrawEllipseBand(FGalaxyImage& Image, float CX, float CY, float A, float B, float Tilt,
                     const FLinearColor& Inner, const FLinearColor& Outer, uint32 Seed,
                     float InnerEdge, float OuterEdge, float Strength, bool bOnlyFar)
{
	const float CosT = FMath::Cos(Tilt);
	const float SinT = FMath::Sin(Tilt);
	const float MaxR = FMath::Max(A, B);
	const int32 X0 = FMath::Max(0, FMath::FloorToInt(CX - MaxR - 2.0f));
	const int32 X1 = FMath::Min(Image.W - 1, FMath::CeilToInt(CX + MaxR + 2.0f));
	const int32 Y0 = FMath::Max(0, FMath::FloorToInt(CY - MaxR - 2.0f));
	const int32 Y1 = FMath::Min(Image.H - 1, FMath::CeilToInt(CY + MaxR + 2.0f));
	for (int32 Y = Y0; Y <= Y1; ++Y)
	{
		for (int32 X = X0; X <= X1; ++X)
		{
			const float PX = static_cast<float>(X) + 0.5f - CX;
			const float PY = static_cast<float>(Y) + 0.5f - CY;
			const float U = PX * CosT + PY * SinT;
			const float V = -PX * SinT + PY * CosT;
			if (bOnlyFar && V > 0.0f)
			{
				continue;
			}
			const float E = FMath::Sqrt((U * U) / (A * A) + (V * V) / (B * B));
			if (E < InnerEdge - 0.12f || E > OuterEdge + 0.12f)
			{
				continue;
			}
			const float Band = SmoothStep01(InnerEdge - 0.08f, InnerEdge + 0.02f, E) *
			                   (1.0f - SmoothStep01(OuterEdge - 0.06f, OuterEdge + 0.10f, E));
			if (Band <= 0.0f)
			{
				continue;
			}
			const float Across = Sat((E - InnerEdge) / FMath::Max(OuterEdge - InnerEdge, 1e-3f));
			const float Grain = 0.45f + 0.85f * Fbm(FMath::Atan2(V, U) * 4.0f, E * 11.0f, 3, Seed + 3u);
			const FLinearColor Col = Inner + (Outer - Inner) * Across;
			Image.Add(X, Y, Col, Band * Grain * Strength);
		}
	}
}

void DrawBlackHole(FGalaxyImage& Image, float CX, float CY, float RC, uint32 Seed)
{
	const FStarLook Look = LookUpStar(GalaxyStarClass::BlackHole);
	const float Rs = RC * 0.30f;
	const float A = Rs * 2.25f;
	const float B = FMath::Max(Rs * 0.62f, 2.0f);
	const float Tilt = -0.16f + 0.32f * Hash01u(Seed, 11u);

	// 吸积盘：远侧（会在黑洞后面）与近侧都画，黑盘最后盖住中间。
	DrawEllipseBand(Image, CX, CY, A, B, Tilt, FLinearColor(1.00f, 0.86f, 0.58f, 1.0f),
	                FLinearColor(1.00f, 0.34f, 0.08f, 1.0f), Seed, 0.62f, 1.30f, 0.85f, false);

	// 引力透镜：视界上下各一道亮弧。
	DrawEllipseBand(Image, CX, CY, Rs * 1.35f, Rs * 0.55f, Tilt + 1.5707963f,
	                FLinearColor(1.00f, 0.82f, 0.50f, 1.0f), FLinearColor(0.90f, 0.36f, 0.10f, 1.0f),
	                Seed + 9u, 0.86f, 1.06f, 0.55f, false);

	// 光子环：细亮圆环。
	const int32 Segments = 96;
	for (int32 I = 0; I < Segments; ++I)
	{
		const float A0 = 2.0f * kPi * static_cast<float>(I) / static_cast<float>(Segments);
		const float A1 = 2.0f * kPi * static_cast<float>(I + 1) / static_cast<float>(Segments);
		const float R0 = Rs * 1.045f;
		for (int32 K = 0; K < 4; ++K)
		{
			const float T = static_cast<float>(K) / 4.0f;
			const float Angle = A0 + (A1 - A0) * T;
			const float PX = CX + FMath::Cos(Angle) * R0;
			const float PY = CY + FMath::Sin(Angle) * R0;
			Image.Add(FMath::RoundToInt(PX), FMath::RoundToInt(PY), FLinearColor(1.0f, 0.92f, 0.72f, 1.0f), 0.55f);
			Image.Add(FMath::RoundToInt(PX) + 1, FMath::RoundToInt(PY), FLinearColor(1.0f, 0.78f, 0.50f, 1.0f), 0.25f);
		}
	}

	// 视界：纯黑圆盘（alpha 由 FinishCameo 统一给）。
	const int32 X0 = FMath::Max(0, FMath::FloorToInt(CX - Rs - 1.0f));
	const int32 X1 = FMath::Min(Image.W - 1, FMath::CeilToInt(CX + Rs + 1.0f));
	const int32 Y0 = FMath::Max(0, FMath::FloorToInt(CY - Rs - 1.0f));
	const int32 Y1 = FMath::Min(Image.H - 1, FMath::CeilToInt(CY + Rs + 1.0f));
	for (int32 Y = Y0; Y <= Y1; ++Y)
	{
		for (int32 X = X0; X <= X1; ++X)
		{
			const float DX = (static_cast<float>(X) + 0.5f - CX) / Rs;
			const float DY = (static_cast<float>(Y) + 0.5f - CY) / Rs;
			const float D = FMath::Sqrt(DX * DX + DY * DY);
			if (D > 1.0f)
			{
				continue;
			}
			const float Cov = Sat((1.0f - D) * Rs * 1.5f + 0.5f);
			Image.Blend(X, Y, FLinearColor(0.003f, 0.004f, 0.006f, 1.0f), Cov);
			// 视界内侧一点点冷光，避免纯黑洞
			Image.Add(X, Y, FLinearColor(0.30f, 0.42f, 0.60f, 1.0f), (1.0f - D) * 0.02f);
		}
	}
	(void)Look;
}

void DrawNeutronStar(FGalaxyImage& Image, float CX, float CY, float RC, uint32 Seed)
{
	const FStarLook Look = LookUpStar(GalaxyStarClass::NeutronStar);
	const float Core = RC * 0.085f;
	const float Axis = 0.35f + 0.9f * Hash01u(Seed, 23u);
	const float CosA = FMath::Cos(Axis);
	const float SinA = FMath::Sin(Axis);

	// 脉冲双束
	for (int32 Y = 0; Y < Image.H; ++Y)
	{
		for (int32 X = 0; X < Image.W; ++X)
		{
			const float PX = static_cast<float>(X) + 0.5f - CX;
			const float PY = static_cast<float>(Y) + 0.5f - CY;
			const float Along = PX * CosA + PY * SinA;
			const float Perp = -PX * SinA + PY * CosA;
			const float HalfWidth = 0.030f * RC + 0.17f * FMath::Abs(Along);
			const float Beam = FMath::Exp(-(Perp * Perp) / (HalfWidth * HalfWidth + 1e-3f)) *
			                   FMath::Exp(-FMath::Abs(Along) / (RC * 1.35f));
			if (Beam > 0.004f)
			{
				Image.Add(X, Y, Look.Tint, Beam * 0.42f);
			}
		}
	}

	// 磁层环
	DrawEllipseBand(Image, CX, CY, RC * 0.66f, RC * 0.20f, 0.42f,
	                Look.Tint, FLinearColor(0.55f, 0.70f, 1.00f, 1.0f), Seed + 4u, 0.94f, 1.06f,
	                0.45f, false);

	DrawStarGlow(Image, CX, CY, Core, Look, Seed, 9.0f, 1.25f);
	DrawStarDisc(Image, CX, CY, Core, Look, GalaxyStarClass::NeutronStar, Seed);
}

void DrawDebrisRing(FGalaxyImage& Image, float CX, float CY, float RC, uint32 Seed, float Tilt)
{
	DrawEllipseBand(Image, CX, CY, RC * 0.72f, RC * 0.16f, Tilt,
	                FLinearColor(0.86f, 0.92f, 1.00f, 1.0f), FLinearColor(0.48f, 0.60f, 0.78f, 1.0f),
	                Seed + 6u, 0.88f, 1.04f, 0.55f, false);
}

// ---------------------------------------------------------------------------
// 行星表面
// ---------------------------------------------------------------------------

struct FSurfaceSample
{
	FLinearColor Albedo = FLinearColor(0.5f, 0.5f, 0.5f, 1.0f);
	FLinearColor Emissive = FLinearColor(0.0f, 0.0f, 0.0f, 1.0f);
	float Specular = 0.05f;
};

FSurfaceSample SamplePlanetSurface(GalaxyPlanetKind Kind, float NX, float NY, uint32 Seed)
{
	FSurfaceSample S;
	const float Continents = Fbm(NX * 2.3f + 4.1f, NY * 2.3f - 2.7f, 4, Seed);
	const float Detail = Fbm(NX * 8.5f, NY * 8.5f, 3, Seed + 31u);

	switch (Kind)
	{
	case GalaxyPlanetKind::Rocky:
	{
		if (Hash01u(Seed, 0x7777u) < 0.34f)
		{
			// 海洋世界
			const float SeaMask = SmoothStep01(0.455f, 0.505f, Continents);
			const FLinearColor Ocean(0.040f, 0.110f, 0.235f, 1.0f);
			const FLinearColor Shelf(0.070f, 0.200f, 0.330f, 1.0f);
			const FLinearColor Land(0.230f, 0.330f, 0.150f, 1.0f);
			const FLinearColor Dry(0.520f, 0.455f, 0.300f, 1.0f);
			S.Albedo = Ocean + (Shelf - Ocean) * (1.0f - SeaMask);
			const FLinearColor Ground = (Continents > 0.60f) ? Dry : Land;
			S.Albedo = S.Albedo + (Ground - S.Albedo) * SeaMask;
			S.Albedo = S.Albedo * (0.90f + 0.20f * Detail);
			const float Cloud = SmoothStep01(0.52f, 0.70f, Fbm(NX * 3.1f + 9.0f, NY * 3.1f - 4.0f, 4, Seed + 101u));
			S.Albedo = S.Albedo + (FLinearColor(0.92f, 0.94f, 0.96f, 1.0f) - S.Albedo) * (Cloud * 0.70f);
			const float Cap = SmoothStep01(0.80f, 0.93f, FMath::Abs(NY));
			S.Albedo = S.Albedo + (FLinearColor(0.90f, 0.94f, 0.97f, 1.0f) - S.Albedo) * Cap;
			S.Specular = 0.55f * SeaMask;
		}
		else
		{
			// 干岩世界：高原 / 盆地 / 极冠
			const FLinearColor RockA(0.560f, 0.445f, 0.315f, 1.0f);
			const FLinearColor RockB(0.285f, 0.230f, 0.190f, 1.0f);
			const float M = SmoothStep01(0.38f, 0.64f, Continents);
			S.Albedo.R = RockB.R + (RockA.R - RockB.R) * M;
			S.Albedo.G = RockB.G + (RockA.G - RockB.G) * M;
			S.Albedo.B = RockB.B + (RockA.B - RockB.B) * M;
			S.Albedo = S.Albedo * (0.86f + 0.26f * Detail);
			const float Cap = SmoothStep01(0.84f, 0.95f, FMath::Abs(NY)) * 0.85f;
			S.Albedo = S.Albedo + (FLinearColor(0.88f, 0.91f, 0.94f, 1.0f) - S.Albedo) * Cap;
			S.Specular = 0.05f;
		}
		break;
	}
	case GalaxyPlanetKind::Lava:
	{
		const FLinearColor CrustA(0.150f, 0.100f, 0.090f, 1.0f);
		const FLinearColor CrustB(0.070f, 0.050f, 0.050f, 1.0f);
		const float M = SmoothStep01(0.30f, 0.70f, Continents);
		S.Albedo.R = CrustB.R + (CrustA.R - CrustB.R) * M;
		S.Albedo.G = CrustB.G + (CrustA.G - CrustB.G) * M;
		S.Albedo.B = CrustB.B + (CrustA.B - CrustB.B) * M;
		const float Cracks = Ridged(NX * 4.2f + 7.0f, NY * 4.2f - 3.0f, 4, Seed + 13u);
		const float Hot = SmoothStep01(0.60f, 0.95f, Cracks);
		S.Emissive = FLinearColor(1.00f, 0.36f, 0.07f, 1.0f) * (Hot * 1.30f);
		const float Lake = SmoothStep01(0.60f, 0.74f, Continents) * Hot;
		S.Emissive.R += 1.00f * Lake * 1.10f;
		S.Emissive.G += 0.62f * Lake * 1.10f;
		S.Emissive.B += 0.20f * Lake * 1.10f;
		S.Specular = 0.08f;
		break;
	}
	case GalaxyPlanetKind::Ice:
	{
		const FLinearColor IceA(0.780f, 0.870f, 0.950f, 1.0f);
		const FLinearColor IceB(0.500f, 0.650f, 0.800f, 1.0f);
		const float M = SmoothStep01(0.35f, 0.65f, Continents);
		S.Albedo.R = IceB.R + (IceA.R - IceB.R) * M;
		S.Albedo.G = IceB.G + (IceA.G - IceB.G) * M;
		S.Albedo.B = IceB.B + (IceA.B - IceB.B) * M;
		S.Albedo = S.Albedo * (0.92f + 0.16f * Detail);
		const float Cracks = Ridged(NX * 3.4f, NY * 3.4f, 4, Seed + 29u);
		const float CrackMask = SmoothStep01(0.70f, 0.95f, Cracks) * 0.55f;
		S.Albedo = S.Albedo + (FLinearColor(0.28f, 0.40f, 0.56f, 1.0f) - S.Albedo) * CrackMask;
		const float Cap = SmoothStep01(0.84f, 0.97f, FMath::Abs(NY));
		S.Albedo = S.Albedo + (FLinearColor(0.98f, 0.99f, 1.0f, 1.0f) - S.Albedo) * Cap;
		S.Specular = 0.85f;
		break;
	}
	case GalaxyPlanetKind::GasGiant:
	{
		FLinearColor PA;
		FLinearColor PB;
		FLinearColor Storm;
		GasGiantPalette(Seed, PA, PB, Storm);
		const float Warp = Fbm(NX * 1.7f, NY * 1.7f, 3, Seed) - 0.5f;
		const float Lat = NY + Warp * 0.14f;
		const float Bands = 5.0f + 4.0f * Hash01u(Seed, 3u);
		const float Band = 0.5f + 0.5f * FMath::Sin(Lat * kPi * Bands + Warp * 2.2f);
		S.Albedo.R = PB.R + (PA.R - PB.R) * Band;
		S.Albedo.G = PB.G + (PA.G - PB.G) * Band;
		S.Albedo.B = PB.B + (PA.B - PB.B) * Band;
		S.Albedo = S.Albedo * (0.90f + 0.20f * Detail);
		const float StormX = (Hash01u(Seed, 5u) - 0.5f) * 0.85f;
		const float StormY = (Hash01u(Seed, 6u) - 0.5f) * 0.45f;
		const float SX = (NX - StormX) / 0.24f;
		const float SY = (NY - StormY) / 0.10f;
		const float SE = FMath::Sqrt(SX * SX + SY * SY);
		if (SE < 1.0f)
		{
			const float Mask = (1.0f - SE) * (1.0f - SE) * 0.85f;
			S.Albedo = S.Albedo + (Storm - S.Albedo) * Mask;
		}
		S.Specular = 0.22f;
		break;
	}
	}
	return S;
}

void DrawPlanet(FGalaxyImage& Image, float CX, float CY, float R, const GalaxyPlanet& Planet,
                const FLinearColor& StarTintCol, float LightX, float LightY, uint32 Seed)
{
	const float LX = LightX - CX;
	const float LY = LightY - CY;
	const float LDist = FMath::Sqrt(LX * LX + LY * LY);
	const FVector3f L = (LDist > 1.0f)
		? FVector3f(LX / LDist, -LY / LDist, 0.55f).GetSafeNormal()
		: FVector3f(0.0f, 0.0f, 1.0f);
	const FVector3f H = (L + FVector3f(0.0f, 0.0f, 1.0f)).GetSafeNormal();
	const FLinearColor Atmo = AtmoColor(Planet.Kind);
	const float AtmoK = AtmoStrength(Planet.Kind);

	const int32 X0 = FMath::Max(0, FMath::FloorToInt(CX - R * 1.10f));
	const int32 X1 = FMath::Min(Image.W - 1, FMath::CeilToInt(CX + R * 1.10f));
	const int32 Y0 = FMath::Max(0, FMath::FloorToInt(CY - R * 1.10f));
	const int32 Y1 = FMath::Min(Image.H - 1, FMath::CeilToInt(CY + R * 1.10f));
	for (int32 Y = Y0; Y <= Y1; ++Y)
	{
		for (int32 X = X0; X <= X1; ++X)
		{
			const float DX = (static_cast<float>(X) + 0.5f - CX) / R;
			const float DY = (static_cast<float>(Y) + 0.5f - CY) / R;
			const float D2 = DX * DX + DY * DY;
			if (D2 > 1.10f)
			{
				continue;
			}
			const float D = FMath::Sqrt(FMath::Max(D2, 1e-6f));
			if (D2 > 1.0f)
			{
				// 大气外缘：只在被照亮的一侧
				const float Fall = FMath::Exp(-(D - 1.0f) * 24.0f);
				const float Lit = Sat((DX / D) * L.X + (-DY / D) * L.Y);
				Image.Add(X, Y, Atmo * StarTintCol, Fall * 0.40f * AtmoK * (0.15f + 0.85f * Lit));
				continue;
			}
			const float NZ = FMath::Sqrt(FMath::Max(0.0f, 1.0f - D2));
			const FVector3f N(DX, -DY, NZ);
			const FSurfaceSample S = SamplePlanetSurface(Planet.Kind, DX, -DY, Seed);
			const float NL = FMath::Clamp(N | L, -1.0f, 1.0f);
			const float Day = SmoothStep01(-0.10f, 0.30f, NL);
			const float Diffuse = 0.055f + 0.945f * Day;
			FLinearColor Col = S.Albedo * Diffuse * StarTintCol;
			const float Rim = FMath::Pow(1.0f - NZ, 3.0f) * SmoothStep01(-0.25f, 0.55f, NL);
			Col.R += Atmo.R * StarTintCol.R * Rim * 0.55f * AtmoK;
			Col.G += Atmo.G * StarTintCol.G * Rim * 0.55f * AtmoK;
			Col.B += Atmo.B * StarTintCol.B * Rim * 0.55f * AtmoK;
			const float Spec = FMath::Pow(FMath::Max(0.0f, N | H), 26.0f) * S.Specular * Day;
			Col.R += Spec * 0.55f;
			Col.G += Spec * 0.55f;
			Col.B += Spec * 0.55f;
			Col.R += S.Emissive.R;
			Col.G += S.Emissive.G;
			Col.B += S.Emissive.B;
			const float Cov = Sat((1.0f - D) * R * 1.6f + 0.5f);
			Image.Blend(X, Y, Col, Cov);
		}
	}
}

/// 气态行星环：bFront=true 画近侧（盖在行星上），false 画远侧（行星盖住它）。
void DrawPlanetRing(FGalaxyImage& Image, float CX, float CY, float R, float Tilt, bool bFront,
                    const FLinearColor& Tint, uint32 Seed)
{
	const float A = R * 2.10f;
	const float B = FMath::Max(R * 0.54f, 2.0f);
	const float CosT = FMath::Cos(Tilt);
	const float SinT = FMath::Sin(Tilt);
	const int32 X0 = FMath::Max(0, FMath::FloorToInt(CX - A - 2.0f));
	const int32 X1 = FMath::Min(Image.W - 1, FMath::CeilToInt(CX + A + 2.0f));
	const int32 Y0 = FMath::Max(0, FMath::FloorToInt(CY - A - 2.0f));
	const int32 Y1 = FMath::Min(Image.H - 1, FMath::CeilToInt(CY + A + 2.0f));
	for (int32 Y = Y0; Y <= Y1; ++Y)
	{
		for (int32 X = X0; X <= X1; ++X)
		{
			const float PX = static_cast<float>(X) + 0.5f - CX;
			const float PY = static_cast<float>(Y) + 0.5f - CY;
			const float U = PX * CosT + PY * SinT;
			const float V = -PX * SinT + PY * CosT;
			if (bFront != (V > 0.0f))
			{
				continue;
			}
			const float E = FMath::Sqrt((U * U) / (A * A) + (V * V) / (B * B));
			if (E < 0.80f || E > 1.06f)
			{
				continue;
			}
			float Alpha = SmoothStep01(0.80f, 0.86f, E) * (1.0f - SmoothStep01(0.97f, 1.06f, E));
			const float Grain = 0.50f + 0.80f * Fbm(FMath::Atan2(V, U) * 3.6f, E * 12.0f, 3, Seed + 3u);
			Alpha *= Grain * 0.62f;
			// 行星投在环上的影子（远侧靠近行星处压暗）
			if (V < 0.0f && FMath::Abs(U) < R * 0.92f)
			{
				Alpha *= 0.18f;
			}
			Image.Blend(X, Y, Tint, Alpha);
		}
	}
}

// ---------------------------------------------------------------------------
// 选主行星
// ---------------------------------------------------------------------------

const GalaxyPlanet* PickHeroPlanet(const World::Space::GalaxySystem& System)
{
	const GalaxyPlanet* Best = nullptr;
	int32 BestScore = -1;
	const int32 Count = FMath::Min(static_cast<int32>(System.PlanetCount),
	                               World::Space::GalaxyMaxPlanetsPerSystem);
	for (int32 I = 0; I < Count; ++I)
	{
		const GalaxyPlanet& Planet = System.Planets[static_cast<std::size_t>(I)];
		int32 Score = static_cast<int32>(Planet.SizeTier) * 10 + static_cast<int32>(Planet.Rank);
		if (Planet.Kind == GalaxyPlanetKind::GasGiant)
		{
			Score += 100;
		}
		if (Score > BestScore)
		{
			BestScore = Score;
			Best = &Planet;
		}
	}
	return Best;
}

// ---------------------------------------------------------------------------
// Cameo（星图上的圆形照片）
// ---------------------------------------------------------------------------

void FinishCameo(FGalaxyImage& Image, float CX, float CY, float RC)
{
	const int32 X0 = FMath::Max(0, FMath::FloorToInt(CX - RC - 2.0f));
	const int32 X1 = FMath::Min(Image.W - 1, FMath::CeilToInt(CX + RC + 2.0f));
	const int32 Y0 = FMath::Max(0, FMath::FloorToInt(CY - RC - 2.0f));
	const int32 Y1 = FMath::Min(Image.H - 1, FMath::CeilToInt(CY + RC + 2.0f));
	for (int32 Y = Y0; Y <= Y1; ++Y)
	{
		for (int32 X = X0; X <= X1; ++X)
		{
			const float DX = (static_cast<float>(X) + 0.5f - CX) / RC;
			const float DY = (static_cast<float>(Y) + 0.5f - CY) / RC;
			const float D = FMath::Sqrt(DX * DX + DY * DY);
			FLinearColor& P = Image.At(X, Y);
			const float Cov = Sat((1.0f - D) * RC + 0.5f);
			if (Cov <= 0.0f)
			{
				P = FLinearColor(0.0f, 0.0f, 0.0f, 0.0f);
				continue;
			}
			// 照片内阴影：靠近圆形边缘压暗一点，像嵌在金属框里
			const float Shade = 1.0f - 0.30f * FMath::Pow(Sat(D), 4.0f);
			P.R *= Shade;
			P.G *= Shade;
			P.B *= Shade;
			P.A = Cov;
		}
	}
}

void RenderCameo(FGalaxyImage& Image, const World::Space::GalaxySystem& System,
                 const World::Space::GalaxyNebula* HostedNebula, uint32 Salt)
{
	const float CX = static_cast<float>(Image.W) * 0.5f;
	const float CY = static_cast<float>(Image.H) * 0.5f;
	const float RC = FMath::Min(static_cast<float>(Image.W), static_cast<float>(Image.H)) * 0.5f;
	const FStarLook Look = LookUpStar(System.Star);
	const uint32 Seed = Salt * 0x9E3779B1u + static_cast<uint32>(System.Id) * 0x85EBCA77u + 0x1234u;

	// 1) 深空底 + 星点 + 星云薄雾（只填圆内，圆外最后统一清透明）
	const int32 X0 = FMath::Max(0, FMath::FloorToInt(CX - RC - 2.0f));
	const int32 X1 = FMath::Min(Image.W - 1, FMath::CeilToInt(CX + RC + 2.0f));
	const int32 Y0 = FMath::Max(0, FMath::FloorToInt(CY - RC - 2.0f));
	const int32 Y1 = FMath::Min(Image.H - 1, FMath::CeilToInt(CY + RC + 2.0f));
	for (int32 Y = Y0; Y <= Y1; ++Y)
	{
		for (int32 X = X0; X <= X1; ++X)
		{
			const float DX = (static_cast<float>(X) + 0.5f - CX) / RC;
			const float DY = (static_cast<float>(Y) + 0.5f - CY) / RC;
			const float D = FMath::Sqrt(DX * DX + DY * DY);
			if (D > 1.02f)
			{
				continue;
			}
			FLinearColor Bg(0.016f, 0.022f, 0.038f, 1.0f);
			const FLinearColor Far(0.004f, 0.006f, 0.012f, 1.0f);
			Bg.R = Far.R + (Bg.R - Far.R) * (1.0f - Sat(D));
			Bg.G = Far.G + (Bg.G - Far.G) * (1.0f - Sat(D));
			Bg.B = Far.B + (Bg.B - Far.B) * (1.0f - Sat(D));
			Image.Blend(X, Y, Bg, 1.0f);
		}
	}
	SplatStars(Image, Seed + 1u, 7.0f, 0.55f, 0.85f);
	if (HostedNebula != nullptr)
	{
		DrawNebulaHaze(Image, CX, CY, RC, HostedNebula->Kind, HostedNebula->Density, Seed + 2u);
	}

	// 2) 主天体
	const int32 PlanetCount = FMath::Min(static_cast<int32>(System.PlanetCount),
	                                     World::Space::GalaxyMaxPlanetsPerSystem);
	if (System.Star == GalaxyStarClass::BlackHole)
	{
		DrawBlackHole(Image, CX, CY, RC, Seed);
	}
	else if (System.Star == GalaxyStarClass::NeutronStar)
	{
		DrawNeutronStar(Image, CX, CY, RC, Seed);
	}
	else
	{
		const float StarR = RC * Look.Disc;
		DrawStarGlow(Image, CX, CY, StarR, Look, Seed, 2.4f, Look.Glow);
		DrawStarDisc(Image, CX, CY, StarR, Look, System.Star, Seed);
		if (System.Star == GalaxyStarClass::WhiteDwarf)
		{
			DrawDebrisRing(Image, CX, CY, RC, Seed, -0.28f + 0.56f * Hash01u(Seed, 31u));
		}
		else if (System.Star == GalaxyStarClass::BrownDwarf)
		{
			// 棕矮星几乎没有光：只留一点行星剪影
		}

		// 3) 凌星行星（逆光剪影）：最多两颗，按行星尺寸取大的
		const GalaxyPlanet* TransitA = nullptr;
		const GalaxyPlanet* TransitB = nullptr;
		int32 BestA = -1;
		int32 BestB = -1;
		for (int32 I = 0; I < PlanetCount; ++I)
		{
			const GalaxyPlanet& Planet = System.Planets[static_cast<std::size_t>(I)];
			const int32 Score = static_cast<int32>(Planet.SizeTier) * 10 +
			                    (Planet.Kind == GalaxyPlanetKind::GasGiant ? 6 : 0) +
			                    static_cast<int32>(Planet.Rank);
			if (Score > BestA)
			{
				BestB = BestA;
				TransitB = TransitA;
				BestA = Score;
				TransitA = &Planet;
			}
			else if (Score > BestB)
			{
				BestB = Score;
				TransitB = &Planet;
			}
		}
		if (TransitA != nullptr)
		{
			const float Angle = 2.0f * kPi * Hash01u(Seed, 41u);
			const float Dist = RC * (0.74f + 0.16f * Hash01u(Seed, 42u));
			const float PR = RC * (TransitA->Kind == GalaxyPlanetKind::GasGiant ? 0.155f : 0.105f) *
			                 (0.80f + 0.22f * static_cast<float>(TransitA->SizeTier));
			const float PX = CX + FMath::Cos(Angle) * Dist;
			const float PY = CY + FMath::Sin(Angle) * Dist;
			const float ToStarX = (CX - PX);
			const float ToStarY = (CY - PY);
			const float L = FMath::Sqrt(ToStarX * ToStarX + ToStarY * ToStarY);
			DrawSilhouettePlanet(Image, PX, PY, PR, Look.Tint, L > 1e-3f ? ToStarX / L : 1.0f,
			                     L > 1e-3f ? ToStarY / L : 0.0f);
		}
		if (TransitB != nullptr && PlanetCount >= 3)
		{
			const float Angle = 2.0f * kPi * Hash01u(Seed, 43u);
			const float Dist = RC * (0.82f + 0.12f * Hash01u(Seed, 44u));
			const float PR = RC * 0.070f * (0.8f + 0.2f * static_cast<float>(TransitB->SizeTier));
			const float PX = CX + FMath::Cos(Angle) * Dist;
			const float PY = CY + FMath::Sin(Angle) * Dist;
			const float ToStarX = (CX - PX);
			const float ToStarY = (CY - PY);
			const float L = FMath::Sqrt(ToStarX * ToStarX + ToStarY * ToStarY);
			DrawSilhouettePlanet(Image, PX, PY, PR, Look.Tint, L > 1e-3f ? ToStarX / L : 1.0f,
			                     L > 1e-3f ? ToStarY / L : 0.0f);
		}
	}

	FinishCameo(Image, CX, CY, RC);
}

// ---------------------------------------------------------------------------
// Hero（详情面板抬头图）
// ---------------------------------------------------------------------------

void RenderHero(FGalaxyImage& Image, const World::Space::GalaxySystem& System,
                const World::Space::GalaxyNebula* HostedNebula, uint32 Salt)
{
	const float W = static_cast<float>(Image.W);
	const float H = static_cast<float>(Image.H);
	const FStarLook Look = LookUpStar(System.Star);
	const uint32 Seed = Salt * 0x9E3779B1u + static_cast<uint32>(System.Id) * 0x85EBCA77u + 0x4321u;

	// 1) 深空底
	for (int32 Y = 0; Y < Image.H; ++Y)
	{
		const float T = static_cast<float>(Y) / FMath::Max(H - 1.0f, 1.0f);
		const FLinearColor Bg(0.010f + 0.004f * T, 0.014f + 0.006f * T, 0.026f + 0.010f * T, 1.0f);
		for (int32 X = 0; X < Image.W; ++X)
		{
			Image.At(X, Y) = Bg;
		}
	}
	DrawMilkyWay(Image, Seed + 9u, 0.42f, 0.30f, 1.0f);
	SplatStars(Image, Seed + 1u, 6.0f, 0.50f, 0.75f);
	if (HostedNebula != nullptr)
	{
		DrawNebulaHaze(Image, W * 0.40f, H * 0.36f, FMath::Max(W, H) * 0.55f, HostedNebula->Kind,
		               HostedNebula->Density, Seed + 2u);
	}

	// 2) 恒星：左侧，小盘大光晕
	const float StarX = W * 0.18f;
	const float StarY = H * 0.42f;
	const float StarR = H * 0.055f;
	if (System.Star == GalaxyStarClass::BlackHole)
	{
		DrawBlackHole(Image, StarX, StarY, H * 0.16f, Seed);
	}
	else if (System.Star == GalaxyStarClass::NeutronStar)
	{
		DrawNeutronStar(Image, StarX, StarY, H * 0.30f, Seed);
	}
	else
	{
		DrawStarGlow(Image, StarX, StarY, StarR, Look, Seed, 5.0f, Look.Glow * 1.15f);
		DrawStarDisc(Image, StarX, StarY, StarR, Look, System.Star, Seed);
		if (System.Star == GalaxyStarClass::WhiteDwarf)
		{
			DrawDebrisRing(Image, StarX, StarY, H * 0.20f, Seed, -0.30f);
		}
	}

	const int32 PlanetCount = FMath::Min(static_cast<int32>(System.PlanetCount),
	                                     World::Space::GalaxyMaxPlanetsPerSystem);
	const GalaxyPlanet* Hero = PickHeroPlanet(System);

	// 3) 小行星带：恒星与主行星之间的一圈碎屑
	if (System.BeltCount > 0 && Hero != nullptr)
	{
		DrawEllipseBand(Image, StarX, StarY, W * 0.30f, H * 0.115f, 0.10f,
		                FLinearColor(0.62f, 0.58f, 0.50f, 1.0f), FLinearColor(0.30f, 0.28f, 0.26f, 1.0f),
		                Seed + 21u, 0.95f, 1.02f, 0.55f, false);
	}

	// 4) 主行星：右侧大球
	if (Hero != nullptr)
	{
		const float PR = H * (0.185f + 0.028f * static_cast<float>(Hero->SizeTier));
		const float PX = W * 0.655f;
		const float PY = H * 0.575f;
		const FLinearColor RingTint(0.86f, 0.82f, 0.70f, 1.0f);
		const bool bRing = Hero->Kind == GalaxyPlanetKind::GasGiant;
		if (bRing)
		{
			DrawPlanetRing(Image, PX, PY, PR, -0.24f, false, RingTint, Seed + 8u);
		}
		DrawPlanet(Image, PX, PY, PR, *Hero, Look.Tint, StarX, StarY, Seed + 5u);
		if (bRing)
		{
			DrawPlanetRing(Image, PX, PY, PR, -0.24f, true, RingTint, Seed + 8u);
		}

		// 月球 / 第二颗行星：左下方剪影
		if (PlanetCount >= 2)
		{
			const GalaxyPlanet& Second = System.Planets[static_cast<std::size_t>((Hero->Rank == 0) ? 1 : 0)];
			if (Second.Kind != GalaxyPlanetKind::GasGiant)
			{
				const float SR = H * 0.075f * (0.85f + 0.18f * static_cast<float>(Second.SizeTier));
				DrawPlanet(Image, W * 0.30f, H * 0.80f, SR, Second, Look.Tint, StarX, StarY, Seed + 6u);
			}
		}
	}

	// 5) 渐晕 + 顶部/底部压暗（给面板文字留位）
	for (int32 Y = 0; Y < Image.H; ++Y)
	{
		for (int32 X = 0; X < Image.W; ++X)
		{
			const float NX = (static_cast<float>(X) + 0.5f) / W - 0.5f;
			const float NY = (static_cast<float>(Y) + 0.5f) / H - 0.5f;
			const float R = FMath::Sqrt(NX * NX + NY * NY);
			const float Vignette = 1.0f - 0.55f * FMath::Pow(Sat(R * 1.35f), 2.2f);
			FLinearColor& P = Image.At(X, Y);
			P.R *= Vignette;
			P.G *= Vignette;
			P.B *= Vignette;
			P.A = 1.0f;
		}
	}
}

// ---------------------------------------------------------------------------
// 行星小图（详情面板）
// ---------------------------------------------------------------------------

void RenderPlanetChip(FGalaxyImage& Image, const GalaxyPlanet& Planet, uint32 Salt)
{
	const float CX = static_cast<float>(Image.W) * 0.5f;
	const float CY = static_cast<float>(Image.H) * 0.5f;
	const float RC = FMath::Min(static_cast<float>(Image.W), static_cast<float>(Image.H)) * 0.5f;
	const uint32 Seed = Salt * 0x9E3779B1u + static_cast<uint32>(Planet.Rank) * 0x85EBCA77u + 0xABCDu;
	const FLinearColor Tint(1.0f, 0.96f, 0.90f, 1.0f);

	// 背景：深空 + 一点星点
	const int32 X0 = FMath::Max(0, FMath::FloorToInt(CX - RC - 2.0f));
	const int32 X1 = FMath::Min(Image.W - 1, FMath::CeilToInt(CX + RC + 2.0f));
	const int32 Y0 = FMath::Max(0, FMath::FloorToInt(CY - RC - 2.0f));
	const int32 Y1 = FMath::Min(Image.H - 1, FMath::CeilToInt(CY + RC + 2.0f));
	for (int32 Y = Y0; Y <= Y1; ++Y)
	{
		for (int32 X = X0; X <= X1; ++X)
		{
			const float DX = (static_cast<float>(X) + 0.5f - CX) / RC;
			const float DY = (static_cast<float>(Y) + 0.5f - CY) / RC;
			if (DX * DX + DY * DY > 1.02f)
			{
				continue;
			}
			Image.Blend(X, Y, FLinearColor(0.010f, 0.014f, 0.022f, 1.0f), 1.0f);
		}
	}
	SplatStars(Image, Seed + 3u, 5.0f, 0.30f, 0.55f);

	const float PR = RC * 0.80f;
	DrawPlanet(Image, CX, CY, PR, Planet, Tint, CX - RC * 1.6f, CY - RC * 1.2f, Seed + 7u);

	FinishCameo(Image, CX, CY, RC);
}

} // namespace

// ---------------------------------------------------------------------------
// 对外接口
// ---------------------------------------------------------------------------

namespace World::GalaxyArt
{

UTexture2D* BakeSystemShot(const Space::GalaxySystem& System, const Space::GalaxyNebula* HostedNebula,
                           EGalaxyShot Shot, int32 Width, int32 Height, uint32 Salt)
{
	if (Width <= 0 || Height <= 0)
	{
		return nullptr;
	}
	FGalaxyImage Image;
	Image.Reset(Width, Height);
	if (Shot == EGalaxyShot::Cameo)
	{
		RenderCameo(Image, System, HostedNebula, Salt);
	}
	else
	{
		RenderHero(Image, System, HostedNebula, Salt);
	}
	const FString DebugName = FString::Printf(TEXT("GalaxyShot_%03d_%s"), static_cast<int32>(System.Id),
	                                          (Shot == EGalaxyShot::Cameo) ? TEXT("Cameo") : TEXT("Hero"));
	return MakeTexture(Image, *DebugName);
}

UTexture2D* BakePlanetChip(const Space::GalaxyPlanet& Planet, int32 Size, uint32 Salt)
{
	if (Size <= 0)
	{
		return nullptr;
	}
	FGalaxyImage Image;
	Image.Reset(Size, Size);
	RenderPlanetChip(Image, Planet, Salt);
	const FString DebugName =
		FString::Printf(TEXT("GalaxyPlanet_%d_%d"), static_cast<int32>(Planet.Rank),
		                static_cast<int32>(Planet.Kind));
	return MakeTexture(Image, *DebugName);
}

UTexture2D* BakeStarfield(int32 Width, int32 Height, uint32 Seed)
{
	if (Width <= 0 || Height <= 0)
	{
		return nullptr;
	}
	FGalaxyImage Image;
	Image.Reset(Width, Height);
	for (int32 Y = 0; Y < Image.H; ++Y)
	{
		const float T = static_cast<float>(Y) / FMath::Max(static_cast<float>(Height - 1), 1.0f);
		const FLinearColor Bg(0.006f + 0.004f * T, 0.009f + 0.006f * T, 0.016f + 0.012f * T, 1.0f);
		for (int32 X = 0; X < Image.W; ++X)
		{
			Image.At(X, Y) = Bg;
		}
	}
	DrawMilkyWay(Image, Seed, -0.55f, 0.42f, 0.85f);
	SplatStars(Image, Seed + 3u, 6.5f, 0.42f, 0.55f);
	// 渐晕
	for (int32 Y = 0; Y < Image.H; ++Y)
	{
		for (int32 X = 0; X < Image.W; ++X)
		{
			const float NX = (static_cast<float>(X) + 0.5f) / static_cast<float>(Width) - 0.5f;
			const float NY = (static_cast<float>(Y) + 0.5f) / static_cast<float>(Height) - 0.5f;
			const float R = FMath::Sqrt(NX * NX + NY * NY);
			const float Vignette = 1.0f - 0.65f * FMath::Pow(Sat(R * 1.45f), 2.0f);
			FLinearColor& P = Image.At(X, Y);
			P.R *= Vignette;
			P.G *= Vignette;
			P.B *= Vignette;
			P.A = 1.0f;
		}
	}
	const FString DebugName = FString::Printf(TEXT("GalaxyStarfield_%u"), static_cast<unsigned int>(Seed));
	return MakeTexture(Image, *DebugName);
}

} // namespace World::GalaxyArt
