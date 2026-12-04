#if !UE_SERVER

#include "SMapTeleportOverlay.h"

#include "Styling/CoreStyle.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
	const FLinearColor ColorPanelBorder = FLinearColor::FromSRGBColor(FColor(83, 83, 83, 255));
	const FLinearColor ColorPanelBg = FLinearColor::FromSRGBColor(FColor(40, 40, 40, 240));
	const FLinearColor ColorAccentOrange = FLinearColor::FromSRGBColor(FColor(229, 147, 68, 255));
	const FLinearColor ColorTextPrimary = FLinearColor::FromSRGBColor(FColor(235, 235, 235, 255));
	constexpr float DefaultTopOffset = 22.0f;
}

void SMapTeleportOverlay::Construct(const FArguments& InArgs)
{
	SetVisibility(EVisibility::SelfHitTestInvisible);
	const FSlateBrush* WhiteBrush = FCoreStyle::Get().GetBrush("WhiteBrush");

	ChildSlot
	[
		SNew(SOverlay)
		.Visibility(EVisibility::SelfHitTestInvisible)
		+ SOverlay::Slot()
		.HAlign(HAlign_Fill)
		.VAlign(VAlign_Top)
		.Padding(TAttribute<FMargin>::CreateSP(this, &SMapTeleportOverlay::GetSlotPadding))
		[
			SAssignNew(BandBox, SBox)
			.Visibility(EVisibility::SelfHitTestInvisible)
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			.HeightOverride(TAttribute<FOptionalSize>::CreateSP(this, &SMapTeleportOverlay::GetBandHeight))
			[
				SAssignNew(WidthBox, SBox)
				.Visibility(EVisibility::SelfHitTestInvisible)
				.MaxDesiredWidth(TAttribute<FOptionalSize>::CreateSP(this, &SMapTeleportOverlay::GetMaxBannerWidth))
				[
					SAssignNew(BannerContainer, SBorder)
					.Visibility(EVisibility::SelfHitTestInvisible)
					.BorderImage(WhiteBrush)
					.BorderBackgroundColor(ColorPanelBorder)
					.Padding(FMargin(1.0f))
					[
						SNew(SBorder)
						.Visibility(EVisibility::SelfHitTestInvisible)
						.BorderImage(WhiteBrush)
						.BorderBackgroundColor(ColorPanelBg)
						.Padding(FMargin(0.0f))
						[
							SNew(SHorizontalBox)
							.Visibility(EVisibility::SelfHitTestInvisible)
							+ SHorizontalBox::Slot()
							.AutoWidth()
							[
								SAssignNew(AccentStrip, SBorder)
								.Visibility(EVisibility::SelfHitTestInvisible)
								.BorderImage(WhiteBrush)
								.BorderBackgroundColor(ColorAccentOrange)
								.Padding(FMargin(2.5f, 0.0f))
							]
							+ SHorizontalBox::Slot()
							.FillWidth(1.0f)
							.VAlign(VAlign_Center)
							.Padding(FMargin(10.0f, 5.0f, 12.0f, 5.0f))
							[
								SAssignNew(BannerText, STextBlock)
								.Visibility(EVisibility::SelfHitTestInvisible)
								.Text(FText::FromString(TEXT("Ctrl + Click map to teleport")))
								.ColorAndOpacity(ColorTextPrimary)
								.AutoWrapText(true)
							]
						]
					]
				]
			]
		]
	];
}

void SMapTeleportOverlay::SetBannerState(const FText& InText, const FLinearColor& InAccentColor, bool bInVisible)
{
	if (BannerContainer.IsValid())
	{
		BannerContainer->SetVisibility(bInVisible ? EVisibility::SelfHitTestInvisible : EVisibility::Collapsed);
	}
	if (AccentStrip.IsValid())
	{
		AccentStrip->SetBorderBackgroundColor(InAccentColor);
	}
	if (BannerText.IsValid())
	{
		BannerText->SetText(InText);
	}
}

void SMapTeleportOverlay::SetFooterPlacement(float InLeftOffset, float InTopOffset, float InFooterHeight, float InMaxWidth)
{
	bFooterMode = true;
	LeftOffset = FMath::Max(0.0f, InLeftOffset);
	TopOffset = FMath::Max(0.0f, InTopOffset);
	BandHeight = FMath::Max(0.0f, InFooterHeight);
	MaxBannerWidth = FMath::Max(160.0f, InMaxWidth);

	if (BandBox.IsValid())
	{
		BandBox->SetHAlign(HAlign_Left);
	}
}

void SMapTeleportOverlay::ResetToTopCenterPlacement()
{
	bFooterMode = false;
	LeftOffset = 0.0f;
	TopOffset = DefaultTopOffset;
	BandHeight = 0.0f;
	MaxBannerWidth = 0.0f;

	if (BandBox.IsValid())
	{
		BandBox->SetHAlign(HAlign_Center);
	}
}

FMargin SMapTeleportOverlay::GetSlotPadding() const
{
	return bFooterMode
		? FMargin(LeftOffset, TopOffset, 0.0f, 0.0f)
		: FMargin(0.0f, TopOffset, 0.0f, 0.0f);
}

FOptionalSize SMapTeleportOverlay::GetBandHeight() const
{
	return BandHeight > 0.0f ? FOptionalSize(BandHeight) : FOptionalSize();
}

FOptionalSize SMapTeleportOverlay::GetMaxBannerWidth() const
{
	return MaxBannerWidth > 0.0f ? FOptionalSize(MaxBannerWidth) : FOptionalSize();
}

#endif
