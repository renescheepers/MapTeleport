#pragma once

#if !UE_SERVER

#include "CoreMinimal.h"
#include "Layout/Margin.h"
#include "Types/SlateStructs.h"
#include "Widgets/SCompoundWidget.h"

class SBorder;
class SBox;
class STextBlock;

class SMapTeleportOverlay : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SMapTeleportOverlay) {}
		SLATE_EVENT(FSimpleDelegate, OnBackClicked)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void SetBannerState(const FText& InText, const FLinearColor& InAccentColor, bool bInVisible);
	void SetBackButtonVisible(bool bInVisible);
	void SetFooterPlacement(float InLeftOffset, float InTopOffset, float InFooterHeight, float InMaxWidth);
	void ResetToTopCenterPlacement();

private:
	FReply HandleBackButtonClicked();
	FMargin GetSlotPadding() const;
	FOptionalSize GetBandHeight() const;
	FOptionalSize GetMaxBannerWidth() const;

	FSimpleDelegate OnBackClicked;
	TSharedPtr<SBox> BandBox;
	TSharedPtr<SBox> WidthBox;
	TSharedPtr<SWidget> BannerContainer;
	TSharedPtr<SWidget> BackButtonContainer;
	TSharedPtr<SBorder> AccentStrip;
	TSharedPtr<STextBlock> BannerText;

	float LeftOffset = 0.0f;
	float TopOffset = 22.0f;
	float BandHeight = 0.0f;
	float MaxBannerWidth = 0.0f;
	bool bFooterMode = false;
};

#endif
