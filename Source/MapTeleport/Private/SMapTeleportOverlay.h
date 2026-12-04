#pragma once

#if !UE_SERVER

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

class SBorder;
class STextBlock;

class SMapTeleportOverlay : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SMapTeleportOverlay) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void SetBannerState(const FText& InText, const FLinearColor& InAccentColor, bool bInVisible);

private:
	TSharedPtr<SWidget> BannerContainer;
	TSharedPtr<SBorder> AccentStrip;
	TSharedPtr<STextBlock> BannerText;
};

#endif
