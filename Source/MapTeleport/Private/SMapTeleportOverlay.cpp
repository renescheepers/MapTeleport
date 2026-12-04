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
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Top)
		.Padding(FMargin(0.0f, 18.0f, 0.0f, 0.0f))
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
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(FMargin(12.0f, 7.0f, 14.0f, 7.0f))
					[
						SAssignNew(BannerText, STextBlock)
						.Visibility(EVisibility::SelfHitTestInvisible)
						.Text(FText::FromString(TEXT("Ctrl + Click an explored area on the map to teleport")))
						.ColorAndOpacity(ColorTextPrimary)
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

#endif
