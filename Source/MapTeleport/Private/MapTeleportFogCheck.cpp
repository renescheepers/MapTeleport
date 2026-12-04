#include "MapTeleportFogCheck.h"

#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "FGMapCompassSettings.h"
#include "FGMapFunctionLibrary.h"
#include "FGMapManager.h"
#include "FGMinimapCaptureActor.h"
#include "FGWorldHeightData.h"
#include "MapTeleportModule.h"

#if !UE_SERVER
#include "Engine/Canvas.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "TextureResource.h"
#include "UnrealClient.h"
#endif

namespace
{
	constexpr double DefaultLowestWorldZ = -52520.949219;
	constexpr double DefaultHighestWorldZ = 47090.789062;
	constexpr uint8 FogNonZeroThreshold = 1;

	void GetWorldHeightRange(double& OutLowestZ, double& OutHighestZ)
	{
		OutLowestZ = DefaultLowestWorldZ;
		OutHighestZ = DefaultHighestWorldZ;

		if (const UFGMapCompassSettings* Settings = UFGMapCompassSettings::Get())
		{
			if (FMath::IsFinite(Settings->mLowestWorldLocation)
				&& FMath::IsFinite(Settings->mHighestWorldLocation)
				&& Settings->mHighestWorldLocation > Settings->mLowestWorldLocation + 1000.0f)
			{
				OutLowestZ = static_cast<double>(Settings->mLowestWorldLocation);
				OutHighestZ = static_cast<double>(Settings->mHighestWorldLocation);
			}
		}
	}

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

		// Satisfactory stores Fog of War revealed elevation in R (byte 2 of BGRA8).
		static constexpr int32 ChannelPriority[4] = { 2, 0, 1, 3 };

		if (bHavePlayerSample)
		{
			for (int32 c : ChannelPriority)
			{
				if (MinCh[c] < 32 && MaxCh[c] >= 64 && PlayerBytes[c] >= FogNonZeroThreshold)
				{
					return c;
				}
			}
		}

		for (int32 c : ChannelPriority)
		{
			if (MinCh[c] < 32 && MaxCh[c] >= 64)
			{
				return c;
			}
		}

		// Entire map revealed (e.g. ReplaceFogOfWarData(0xFF) or fully explored save).
		for (int32 c = 0; c < 3; ++c)
		{
			if (MinCh[c] >= 250)
			{
				OutAllRevealed = true;
				return c;
			}
		}

		return 2;
	}

#if !UE_SERVER
	constexpr int32 HeightCacheRes = 512;
	TArray<uint8> GCachedHeightMap;
	bool bGHeightMapAttempted = false;

	bool EnsureHeightMapCache(UWorld* World)
	{
		if (GCachedHeightMap.Num() == HeightCacheRes * HeightCacheRes)
		{
			return true;
		}

		if (IsRunningDedicatedServer() || !World || bGHeightMapAttempted)
		{
			return false;
		}

		UTexture2D* HeightTex = LoadObject<UTexture2D>(
			nullptr,
			TEXT("/Game/FactoryGame/Interface/UI/Assets/MapTest/HeightData_Test.HeightData_Test"));
		if (!HeightTex)
		{
			bGHeightMapAttempted = true;
			UE_LOG(LogMapTeleport, Warning, TEXT("Failed to load HeightData_Test texture for Fog of War height check"));
			return false;
		}

		HeightTex->WaitForStreaming();
		if (!HeightTex->GetResource())
		{
			return false;
		}

		UTextureRenderTarget2D* RT = NewObject<UTextureRenderTarget2D>(GetTransientPackage());
		if (!RT)
		{
			return false;
		}

		RT->RenderTargetFormat = RTF_RGBA8;
		RT->bAutoGenerateMips = false;
		RT->SRGB = false;
		RT->ClearColor = FLinearColor::Black;
		RT->InitCustomFormat(HeightCacheRes, HeightCacheRes, PF_B8G8R8A8, true);
		RT->UpdateResourceImmediate(true);

		UCanvas* Canvas = nullptr;
		FVector2D CanvasSize = FVector2D::ZeroVector;
		FDrawToRenderTargetContext Context;
		UKismetRenderingLibrary::BeginDrawCanvasToRenderTarget(World, RT, Canvas, CanvasSize, Context);
		if (Canvas)
		{
			Canvas->K2_DrawTexture(
				HeightTex,
				FVector2D::ZeroVector,
				CanvasSize,
				FVector2D::ZeroVector,
				FVector2D::UnitVector,
				FLinearColor::White,
				BLEND_Opaque);
		}
		UKismetRenderingLibrary::EndDrawCanvasToRenderTarget(World, Context);

		FTextureRenderTargetResource* RTRes = RT->GameThread_GetRenderTargetResource();
		if (!RTRes)
		{
			return false;
		}

		TArray<FColor> Pixels;
		FReadSurfaceDataFlags ReadFlags(RCM_UNorm);
		ReadFlags.SetLinearToGamma(false);
		if (!RTRes->ReadPixels(Pixels, ReadFlags) || Pixels.Num() != HeightCacheRes * HeightCacheRes)
		{
			UE_LOG(LogMapTeleport, Warning, TEXT("ReadPixels on HeightData_Test failed (got %d pixels)"), Pixels.Num());
			return false;
		}

		uint8 MinVal = 255;
		uint8 MaxVal = 0;
		for (const FColor& Px : Pixels)
		{
			if (Px.R < MinVal) MinVal = Px.R;
			if (Px.R > MaxVal) MaxVal = Px.R;
		}

		if (MaxVal == 0)
		{
			// Texture mip may not have finished uploading yet; allow retry on next query.
			return false;
		}

		GCachedHeightMap.SetNumUninitialized(HeightCacheRes * HeightCacheRes);
		for (int32 i = 0; i < Pixels.Num(); ++i)
		{
			GCachedHeightMap[i] = Pixels[i].R;
		}
		bGHeightMapAttempted = true;

		const FColor CenterPx = Pixels[(HeightCacheRes / 2) * HeightCacheRes + (HeightCacheRes / 2)];
		UE_LOG(LogMapTeleport, Log,
			TEXT("Cached HeightData_Test (%dx%d, tex %dx%d, SRGB=%d): min=%u max=%u centerRGBA=(%u,%u,%u,%u)"),
			HeightCacheRes, HeightCacheRes,
			HeightTex->GetSizeX(), HeightTex->GetSizeY(),
			HeightTex->SRGB ? 1 : 0,
			MinVal, MaxVal,
			CenterPx.R, CenterPx.G, CenterPx.B, CenterPx.A);

		return true;
	}
#endif
}

uint8 FMapTeleportFogCheck::WorldZToFogByte(double WorldZ)
{
	double LowestZ = DefaultLowestWorldZ;
	double HighestZ = DefaultHighestWorldZ;
	GetWorldHeightRange(LowestZ, HighestZ);

	const double Alpha = FMath::Clamp((WorldZ - LowestZ) / (HighestZ - LowestZ), 0.0, 1.0);
	return static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(Alpha * 255.0), 1, 255));
}

bool FMapTeleportFogCheck::SampleFogOfWarByte(
	UWorld* World,
	const FVector2D& NormalizedPos,
	uint8& OutFogByte,
	const FVector* KnownExploredWorldPos)
{
	OutFogByte = 0;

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
		OutFogByte = 255;
		return true;
	}

	const int32 Px = FMath::Clamp(FMath::FloorToInt(NormalizedPos.X * Width), 0, Width - 1);
	const int32 Py = FMath::Clamp(FMath::FloorToInt(NormalizedPos.Y * Height), 0, Height - 1);
	const int32 Offset = (Py * Width + Px) * BytesPerPixel + Channel;
	if (!Raw.IsValidIndex(Offset))
	{
		return false;
	}

	OutFogByte = Raw[Offset];

	static bool bLoggedLayout = false;
	if (!bLoggedLayout)
	{
		bLoggedLayout = true;
		UE_LOG(LogMapTeleport, Log, TEXT("FogOfWar layout: %dx%d (%d bpp), reveal channel %d, sample at (%d,%d) = %u"),
			Width, Height, BytesPerPixel, Channel, Px, Py, OutFogByte);
	}

	return true;
}

bool FMapTeleportFogCheck::SampleMapHeightByte(
	UWorld* World,
	const FVector2D& NormalizedPos,
	uint8& OutHeightByte)
{
	OutHeightByte = 0;

	if (!World || NormalizedPos.ContainsNaN()
		|| NormalizedPos.X < 0.0 || NormalizedPos.X > 1.0
		|| NormalizedPos.Y < 0.0 || NormalizedPos.Y > 1.0)
	{
		return false;
	}

#if !UE_SERVER
	if (EnsureHeightMapCache(World))
	{
		const int32 Px = FMath::Clamp(FMath::FloorToInt(NormalizedPos.X * HeightCacheRes), 0, HeightCacheRes - 1);
		const int32 Py = FMath::Clamp(FMath::FloorToInt(NormalizedPos.Y * HeightCacheRes), 0, HeightCacheRes - 1);
		OutHeightByte = GCachedHeightMap[Py * HeightCacheRes + Px];
		return true;
	}
#endif

	if (const UFGMapCompassSettings* Settings = UFGMapCompassSettings::Get())
	{
		if (UFGWorldHeightData* HeightData = Settings->GetWorldHeightData())
		{
			const float GroundZ = HeightData->GetZValueFromNormalizedPosition(NormalizedPos);
			if (FMath::IsFinite(GroundZ) && GroundZ > -60000.0f && GroundZ < 260000.0f)
			{
				OutHeightByte = WorldZToFogByte(static_cast<double>(GroundZ));
				return true;
			}
		}
	}

	return false;
}

bool FMapTeleportFogCheck::EstimateGroundZ(
	UWorld* World,
	const FVector2D& NormalizedPos,
	double& OutGroundZ)
{
	uint8 HeightByte = 0;
	if (!SampleMapHeightByte(World, NormalizedPos, HeightByte))
	{
		return false;
	}

	double LowestZ = DefaultLowestWorldZ;
	double HighestZ = DefaultHighestWorldZ;
	GetWorldHeightRange(LowestZ, HighestZ);

	OutGroundZ = LowestZ + (static_cast<double>(HeightByte) / 255.0) * (HighestZ - LowestZ);
	return FMath::IsFinite(OutGroundZ);
}

bool FMapTeleportFogCheck::IsNormalizedLocationExplored(
	UWorld* World,
	const FVector2D& NormalizedPos,
	const FVector* KnownExploredWorldPos,
	bool* OutUsedHeightCheck)
{
	if (OutUsedHeightCheck)
	{
		*OutUsedHeightCheck = false;
	}

	uint8 FogByte = 0;
	if (!SampleFogOfWarByte(World, NormalizedPos, FogByte, KnownExploredWorldPos))
	{
		return false;
	}

	if (FogByte < FogNonZeroThreshold)
	{
		return false;
	}

	if (FogByte == 255)
	{
		if (OutUsedHeightCheck)
		{
			*OutUsedHeightCheck = true;
		}
		return true;
	}

	uint8 HeightByte = 0;
	if (SampleMapHeightByte(World, NormalizedPos, HeightByte))
	{
		if (OutUsedHeightCheck)
		{
			*OutUsedHeightCheck = true;
		}
		const bool bVisible = (FogByte >= HeightByte);
		UE_LOG(LogMapTeleport, Log, TEXT("FogOfWar height check at (%.4f, %.4f): fog=%u height=%u -> %s"),
			NormalizedPos.X, NormalizedPos.Y, FogByte, HeightByte, bVisible ? TEXT("EXPLORED") : TEXT("BLACK"));
		return bVisible;
	}

	// Headless dedicated server fallback (no GPU access to HeightData_Test):
	// accept non-zero fog here; TickServerJobs validates OriginalFogByte against actual FeetLoc.Z before landing.
	return FogByte >= FogNonZeroThreshold;
}
