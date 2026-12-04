#include "MapTeleportFogCheck.h"

#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "FGMapFunctionLibrary.h"
#include "FGMapManager.h"
#include "FGMinimapCaptureActor.h"
#include "MapTeleportModule.h"

namespace
{
	constexpr uint8 FogExploredThreshold = 64;

	bool ResolveGridLayout(const AFGMapManager* MapManager, int32& OutWidth, int32& OutHeight, int32& OutBytesPerPixel)
	{
		const TArray<uint8>& Raw = MapManager->GetFogOfWarRawData();
		const int32 NumBytes = Raw.Num();
		if (NumBytes <= 0)
		{
			return false;
		}

		if (const UTexture2D* Tex = MapManager->GetFogOfWarTexture())
		{
			const int32 TexW = Tex->GetSizeX();
			const int32 TexH = Tex->GetSizeY();
			const int64 PixelCount = static_cast<int64>(TexW) * static_cast<int64>(TexH);
			if (PixelCount > 0 && NumBytes % PixelCount == 0)
			{
				const int32 Bpp = static_cast<int32>(NumBytes / PixelCount);
				if (Bpp == 1 || Bpp == 4)
				{
					OutWidth = TexW;
					OutHeight = TexH;
					OutBytesPerPixel = Bpp;
					return true;
				}
			}
		}

		// Dedicated servers may not allocate mFogOfWarTexture; infer square grid from raw buffer size.
		if (NumBytes % 4 == 0)
		{
			const int32 Side = FMath::RoundToInt(FMath::Sqrt(static_cast<double>(NumBytes / 4)));
			if (Side > 0 && Side * Side * 4 == NumBytes)
			{
				OutWidth = Side;
				OutHeight = Side;
				OutBytesPerPixel = 4;
				return true;
			}
		}

		const int32 Side1 = FMath::RoundToInt(FMath::Sqrt(static_cast<double>(NumBytes)));
		if (Side1 > 0 && Side1 * Side1 == NumBytes)
		{
			OutWidth = Side1;
			OutHeight = Side1;
			OutBytesPerPixel = 1;
			return true;
		}

		return false;
	}

	int32 DetectRevealChannel(
		const TArray<uint8>& Raw,
		int32 Width,
		int32 Height,
		int32 BytesPerPixel,
		const FVector2D* KnownExploredNorm,
		bool& OutAllRevealed)
	{
		OutAllRevealed = false;
		if (BytesPerPixel == 1)
		{
			return 0;
		}

		const int32 TotalPixels = Width * Height;
		uint8 MinCh[4] = { 255, 255, 255, 255 };
		uint8 MaxCh[4] = { 0, 0, 0, 0 };

		const int32 Step = FMath::Max(1, TotalPixels / 16384);
		for (int32 PixelIdx = 0; PixelIdx < TotalPixels; PixelIdx += Step)
		{
			const int32 Offset = PixelIdx * 4;
			for (int32 c = 0; c < 4; ++c)
			{
				const uint8 Val = Raw[Offset + c];
				if (Val < MinCh[c]) MinCh[c] = Val;
				if (Val > MaxCh[c]) MaxCh[c] = Val;
			}
		}

		uint8 PlayerBytes[4] = { 0, 0, 0, 0 };
		bool bHavePlayerSample = false;
		if (KnownExploredNorm)
		{
			const int32 Px = FMath::Clamp(FMath::FloorToInt(KnownExploredNorm->X * Width), 0, Width - 1);
			const int32 Py = FMath::Clamp(FMath::FloorToInt(KnownExploredNorm->Y * Height), 0, Height - 1);
			const int32 Offset = (Py * Width + Px) * 4;
			if (Offset + 3 < Raw.Num())
			{
				for (int32 c = 0; c < 4; ++c)
				{
					PlayerBytes[c] = Raw[Offset + c];
				}
				bHavePlayerSample = true;
			}
		}

		// Prefer R (2), then B (0), G (1), A (3) among channels that vary between hidden (0) and revealed (255).
		static constexpr int32 ChannelPriority[4] = { 2, 0, 1, 3 };

		if (bHavePlayerSample)
		{
			for (int32 c : ChannelPriority)
			{
				if (MinCh[c] < 32 && MaxCh[c] >= 128 && PlayerBytes[c] >= FogExploredThreshold)
				{
					return c;
				}
			}
		}

		for (int32 c : ChannelPriority)
		{
			if (MinCh[c] < 32 && MaxCh[c] >= 128)
			{
				return c;
			}
		}

		// Entire map revealed (e.g. ReplaceFogOfWarData(0xFF) or fully explored save).
		for (int32 c = 0; c < 3; ++c)
		{
			if (MinCh[c] >= FogExploredThreshold)
			{
				OutAllRevealed = true;
				return c;
			}
		}

		return 2;
	}
}

bool FMapTeleportFogCheck::IsNormalizedLocationExplored(
	UWorld* World,
	const FVector2D& NormalizedPos,
	const FVector* KnownExploredWorldPos)
{
	if (!World || NormalizedPos.ContainsNaN()
		|| NormalizedPos.X < 0.0 || NormalizedPos.X > 1.0
		|| NormalizedPos.Y < 0.0 || NormalizedPos.Y > 1.0)
	{
		return false;
	}

	AFGMapManager* MapManager = AFGMapManager::Get(World);
	if (!MapManager)
	{
		return false;
	}

	int32 Width = 0;
	int32 Height = 0;
	int32 BytesPerPixel = 0;
	if (!ResolveGridLayout(MapManager, Width, Height, BytesPerPixel))
	{
		UE_LOG(LogMapTeleport, Warning, TEXT("Unable to resolve Fog of War layout (raw size %d)"),
			MapManager->GetFogOfWarRawData().Num());
		return false;
	}

	FVector2D KnownNorm = FVector2D::ZeroVector;
	const FVector2D* KnownNormPtr = nullptr;
	if (KnownExploredWorldPos)
	{
		if (AFGMinimapCaptureActor* Capture = UFGMapFunctionLibrary::GetMinimapCaptureActor(World))
		{
			KnownNorm = UFGMapFunctionLibrary::GetNormalizedPosition(Capture, *KnownExploredWorldPos);
			if (!KnownNorm.ContainsNaN()
				&& KnownNorm.X >= 0.0 && KnownNorm.X <= 1.0
				&& KnownNorm.Y >= 0.0 && KnownNorm.Y <= 1.0)
			{
				KnownNormPtr = &KnownNorm;
			}
		}
	}

	const TArray<uint8>& Raw = MapManager->GetFogOfWarRawData();
	bool bAllRevealed = false;
	const int32 Channel = DetectRevealChannel(Raw, Width, Height, BytesPerPixel, KnownNormPtr, bAllRevealed);
	if (bAllRevealed)
	{
		return true;
	}

	const int32 Px = FMath::Clamp(FMath::FloorToInt(NormalizedPos.X * Width), 0, Width - 1);
	const int32 Py = FMath::Clamp(FMath::FloorToInt(NormalizedPos.Y * Height), 0, Height - 1);
	const int32 Offset = (Py * Width + Px) * BytesPerPixel + Channel;
	if (!Raw.IsValidIndex(Offset))
	{
		return false;
	}

	const uint8 Value = Raw[Offset];

	static bool bLoggedLayout = false;
	if (!bLoggedLayout)
	{
		bLoggedLayout = true;
		UE_LOG(LogMapTeleport, Log, TEXT("FogOfWar layout: %dx%d (%d bpp), reveal channel %d, sample at (%d,%d) = %u"),
			Width, Height, BytesPerPixel, Channel, Px, Py, Value);
	}

	return Value >= FogExploredThreshold;
}
