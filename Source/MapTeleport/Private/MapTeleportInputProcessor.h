#pragma once

#if !UE_SERVER

#include "CoreMinimal.h"
#include "Framework/Application/IInputProcessor.h"

class UMapTeleportSubsystem;

class FMapTeleportInputProcessor : public IInputProcessor
{
public:
	explicit FMapTeleportInputProcessor(UMapTeleportSubsystem* InSubsystem);

	virtual void Tick(const float DeltaTime, FSlateApplication& SlateApp, TSharedRef<ICursor> Cursor) override {}
	virtual bool HandleMouseButtonDownEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override;

private:
	TWeakObjectPtr<UMapTeleportSubsystem> SubsystemPtr;
};

#endif
