#if !UE_SERVER

#include "MapTeleportInputProcessor.h"

#include "Input/Events.h"
#include "InputCoreTypes.h"
#include "MapTeleportSubsystem.h"

FMapTeleportInputProcessor::FMapTeleportInputProcessor(UMapTeleportSubsystem* InSubsystem)
	: SubsystemPtr(InSubsystem)
{
}

bool FMapTeleportInputProcessor::HandleMouseButtonDownEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent)
{
	UMapTeleportSubsystem* Subsystem = SubsystemPtr.Get();
	if (!Subsystem || !Subsystem->IsMapOpen())
	{
		return false;
	}

	if (MouseEvent.GetEffectingButton() != EKeys::LeftMouseButton
		|| !MouseEvent.IsShiftDown()
		|| MouseEvent.IsControlDown()
		|| MouseEvent.IsAltDown())
	{
		return false;
	}

	return Subsystem->TryHandleMapClick(MouseEvent.GetScreenSpacePosition());
}

#endif
