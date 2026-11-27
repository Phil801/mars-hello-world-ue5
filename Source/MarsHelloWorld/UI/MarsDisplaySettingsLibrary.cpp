// Copyright (c) 2026 Phil Burns. MIT License (see LICENSE).

#include "UI/MarsDisplaySettingsLibrary.h"
#include "Components/ComboBoxString.h"
#include "Components/PanelWidget.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Widgets/SWindow.h"
#include "Framework/Application/SlateApplication.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/GameUserSettings.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Containers/Ticker.h"
#include "UObject/UnrealType.h"
#include "Blueprint/UserWidget.h"
#include "Kismet/GameplayStatics.h"

namespace MarsDisplaySettingsPrivate
{
	APostProcessVolume* FindMarsPostProcess(UWorld* World)
	{
		if (!World)
		{
			return nullptr;
		}
		for (TActorIterator<APostProcessVolume> It(World); It; ++It)
		{
			APostProcessVolume* Volume = *It;
			if (!Volume)
			{
				continue;
			}
			// Actor names are PostProcessVolume_N in shipping (label is editor-only). Match the authored label, name, or tag.
			const bool bTagged = Volume->ActorHasTag(FName(TEXT("Mars_PostProcess")));
			const FString Name = Volume->GetName();
			const FString Label = Volume->GetActorNameOrLabel();
			if (bTagged || Name.Contains(TEXT("Mars_PostProcess")) || Label.Contains(TEXT("Mars_PostProcess")))
			{
				return Volume;
			}
		}
		return nullptr;
	}

	UWorld* WorldFromContext(const UObject* WorldContextObject)
	{
		return GEngine ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::LogAndReturnNull) : nullptr;
	}

	FString FormatResolution(const FIntPoint& Point)
	{
		return FString::Printf(TEXT("%d x %d"), Point.X, Point.Y);
	}

	bool ParseResolution(const FString& Label, FIntPoint& OutPoint)
	{
		FString Left;
		FString Right;
		if (!Label.Split(TEXT(" x "), &Left, &Right, ESearchCase::CaseSensitive, ESearchDir::FromStart))
		{
			return false;
		}
		OutPoint.X = FCString::Atoi(*Left);
		OutPoint.Y = FCString::Atoi(*Right);
		return OutPoint.X > 0 && OutPoint.Y > 0;
	}

	// The monitor GameUserSettings is targeting (falls back to the primary monitor). Null if metrics are unavailable.
	const FMonitorInfo* FindTargetMonitor(const FDisplayMetrics& Metrics, UGameUserSettings* Settings)
	{
		const int32 Index = Settings ? Settings->GetClosestMonitorIndex() : INDEX_NONE;
		if (Metrics.MonitorInfo.IsValidIndex(Index))
		{
			return &Metrics.MonitorInfo[Index];
		}
		for (const FMonitorInfo& Monitor : Metrics.MonitorInfo)
		{
			if (Monitor.bIsPrimary)
			{
				return &Monitor;
			}
		}
		return Metrics.MonitorInfo.Num() > 0 ? &Metrics.MonitorInfo[0] : nullptr;
	}

	// Resolution Borderless should use. GetDesktopResolution() reads the monitor's *current* mode, which exclusive
	// Fullscreen changes (so Fullscreen -> Borderless would "stay" at the low fullscreen resolution). When leaving
	// Fullscreen use the monitor's native mode instead, which never changes.
	FIntPoint ResolveDesktopResolution(UGameUserSettings* Settings, bool bLeavingFullscreen)
	{
		FIntPoint Desktop = Settings->GetDesktopResolution();
		if (bLeavingFullscreen && FSlateApplication::IsInitialized())
		{
			FDisplayMetrics Metrics;
			FSlateApplication::Get().GetCachedDisplayMetrics(Metrics);
			if (const FMonitorInfo* Monitor = FindTargetMonitor(Metrics, Settings))
			{
				FIntPoint Native(Monitor->NativeWidth, Monitor->NativeHeight);
				const int32 RectW = Monitor->DisplayRect.Right - Monitor->DisplayRect.Left;
				const int32 RectH = Monitor->DisplayRect.Bottom - Monitor->DisplayRect.Top;
				if (Native.X > 0 && Native.Y > 0)
				{
					// Rotated monitors report native in landscape.
					if ((RectW > RectH) != (Native.X > Native.Y))
					{
						Swap(Native.X, Native.Y);
					}
					Desktop = Native;
				}
			}
		}
		return Desktop;
	}

	// Space a decorated window's client area may use (work area minus title bar / borders).
	// bTrustWorkArea: the OS work area is only reliable while the game window is a normal window. Coming from
	// Fullscreen/Borderless it reports the game window's own rect, so use the desktop minus a taskbar allowance.
	FIntPoint GetWindowedClientLimit(UGameUserSettings* Settings, const FIntPoint& Desktop, bool bTrustWorkArea)
	{
		FIntPoint Work = FIntPoint(Desktop.X, Desktop.Y - 48);
		if (bTrustWorkArea && FSlateApplication::IsInitialized())
		{
			// Live OS work area of the monitor the game window is on (cached display metrics lag after Fullscreen).
			const TSharedPtr<SWindow> Window = (GEngine && GEngine->GameViewport) ? GEngine->GameViewport->GetWindow() : TSharedPtr<SWindow>();
			bool bGotWorkArea = false;
			if (Window.IsValid())
			{
				const FSlateRect WorkArea = FSlateApplication::Get().GetWorkArea(FSlateRect::FromPointAndExtent(Window->GetPositionInScreen(), Window->GetSizeInScreen()));
				if (WorkArea.GetSize().X > 0.f && WorkArea.GetSize().Y > 0.f)
				{
					Work = FIntPoint(FMath::RoundToInt(WorkArea.GetSize().X), FMath::RoundToInt(WorkArea.GetSize().Y));
					bGotWorkArea = true;
				}
			}
			if (!bGotWorkArea)
			{
				FDisplayMetrics Metrics;
				FSlateApplication::Get().GetCachedDisplayMetrics(Metrics);
				if (const FMonitorInfo* Monitor = FindTargetMonitor(Metrics, Settings))
				{
					Work.X = Monitor->WorkArea.Right - Monitor->WorkArea.Left;
					Work.Y = Monitor->WorkArea.Bottom - Monitor->WorkArea.Top;
				}
			}
		}
		// Windows frame: ~16 px of side borders, ~49 px of title bar + bottom border.
		return FIntPoint(Work.X - 16, Work.Y - 49);
	}
	bool FitsWindowed(UGameUserSettings* Settings, const FIntPoint& Resolution, const FIntPoint& Desktop, bool bTrustWorkArea)
	{
		const FIntPoint Limit = GetWindowedClientLimit(Settings, Desktop, bTrustWorkArea);
		return Resolution.X <= Limit.X && Resolution.Y <= Limit.Y;
	}

	TSharedPtr<SWindow> GetGameWindow()
	{
		return (GEngine && GEngine->GameViewport) ? GEngine->GameViewport->GetWindow() : TSharedPtr<SWindow>();
	}

	bool IsGameWindowMaximized()
	{
		const TSharedPtr<SWindow> Window = GetGameWindow();
		return Window.IsValid() && Window->IsWindowMaximized();
	}

	// Un-maximize before any size/mode change so the new size is applied to a normal window.
	void RestoreGameWindow()
	{
		const TSharedPtr<SWindow> Window = GetGameWindow();
		if (Window.IsValid() && Window->IsWindowMaximized())
		{
			Window->Restore();
		}
	}

	// Settles the window after a mode/resolution change, one frame later (core ticker; the menu pauses the world)
	// so nothing overwrites it. A native-sized framed window would push its title bar off-screen (looks borderless),
	// so that case is maximized. Anything else must not be left maximized by a stale Windows restore state.
	void SettleGameWindowNextTick(bool bMaximize)
	{
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([bMaximize](float) -> bool
		{
			const TSharedPtr<SWindow> Window = GetGameWindow();
			if (!Window.IsValid() || Window->GetWindowMode() != EWindowMode::Windowed)
			{
				return false;
			}
			if (bMaximize)
			{
				if (!Window->IsWindowMaximized())
				{
					Window->Maximize();
				}
			}
			else if (Window->IsWindowMaximized())
			{
				Window->Restore();
				if (UGameUserSettings* Settings = UGameUserSettings::GetGameUserSettings())
				{
					Settings->ApplySettings(false); // re-request the chosen windowed size
				}
			}
			return false; // one-shot
		}));
	}
	const TCHAR* const DisplayStateSlot = TEXT("MarsDisplayState");

	// Remember the intended display state so the next launch restores it exactly.
	void SaveDisplayState(EWindowMode::Type Mode, const FIntPoint& Resolution, bool bMaximized)
	{
		UMarsDisplaySave* Save = Cast<UMarsDisplaySave>(UGameplayStatics::CreateSaveGameObject(UMarsDisplaySave::StaticClass()));
		if (!Save)
		{
			return;
		}
		Save->WindowMode = (int32)Mode;
		Save->Resolution = Resolution;
		Save->bMaximized = bMaximized && Mode == EWindowMode::Windowed;
		UGameplayStatics::SaveGameToSlot(Save, DisplayStateSlot, 0);
	}
	void AddResolutionOption(UComboBoxString* Combo, const FIntPoint& Point)
	{
		const FString Label = FormatResolution(Point);
		if (Combo->FindOptionIndex(Label) == INDEX_NONE)
		{
			Combo->AddOption(Label);
		}
	}

	void SetComboSelectedOptionSilent(UComboBoxString* Combo, const FString& Option)
	{
		if (!Combo)
		{
			return;
		}
		if (Combo->FindOptionIndex(Option) == INDEX_NONE)
		{
			Combo->AddOption(Option);
		}

		// Prefer the row's bReady flag so OnSelectionChanged does not apply settings again.
		if (UUserWidget* Owner = Combo->GetTypedOuter<UUserWidget>())
		{
			if (FBoolProperty* ReadyProp = FindFProperty<FBoolProperty>(Owner->GetClass(), TEXT("bReady")))
			{
				const bool bWasReady = ReadyProp->GetPropertyValue_InContainer(Owner);
				ReadyProp->SetPropertyValue_InContainer(Owner, false);
				Combo->SetSelectedOption(Option);
				ReadyProp->SetPropertyValue_InContainer(Owner, bWasReady);
				return;
			}
		}

		decltype(Combo->OnSelectionChanged) SavedEvent;
		Swap(Combo->OnSelectionChanged, SavedEvent);
		Combo->SetSelectedOption(Option);
		Swap(Combo->OnSelectionChanged, SavedEvent);
	}

	// ComboBoxString restores its clicked option after OnSelectionChanged returns,
	// so a SetSelectedOption made during that handler is overwritten. Defer to the next frame.
	// Uses the core ticker (one-shot), not the world TimerManager: the settings menu pauses the game
	// and a paused world does not tick its timers, so a SetTimerForNextTick would never fire.
	void SetComboSelectedOptionSilentNextTick(UComboBoxString* Combo, const FString& Option)
	{
		if (!Combo)
		{
			return;
		}

		TWeakObjectPtr<UComboBoxString> WeakCombo(Combo);
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakCombo, Option](float) -> bool
		{
			if (UComboBoxString* ComboPtr = WeakCombo.Get())
			{
				SetComboSelectedOptionSilent(ComboPtr, Option);
			}
			return false; // one-shot
		}));
	}

	FString GetRowSettingKey(UUserWidget* Row)
	{
		if (!Row)
		{
			return FString();
		}

		static const FName Names[] = { TEXT("SettingKey"), TEXT("settingKey") };
		for (const FName Name : Names)
		{
			if (const FStrProperty* KeyProp = FindFProperty<FStrProperty>(Row->GetClass(), Name))
			{
				return KeyProp->GetPropertyValue_InContainer(Row);
			}
		}
		return FString();
	}

	UComboBoxString* GetRowValueCombo(UUserWidget* Row)
	{
		if (!Row)
		{
			return nullptr;
		}

		static const FName Names[] = { TEXT("ValueCombo"), TEXT("valueCombo") };
		for (const FName Name : Names)
		{
			if (const FObjectProperty* ComboProp = FindFProperty<FObjectProperty>(Row->GetClass(), Name))
			{
				if (UComboBoxString* Combo = Cast<UComboBoxString>(ComboProp->GetObjectPropertyValue_InContainer(Row)))
				{
					return Combo;
				}
			}
			if (UComboBoxString* Combo = Cast<UComboBoxString>(Row->GetWidgetFromName(Name)))
			{
				return Combo;
			}
		}
		return nullptr;
	}

	UComboBoxString* FindSettingCombo(UComboBoxString* ContextCombo, const FString& SettingKey, const FName RowWidgetName)
	{
		if (!ContextCombo)
		{
			return nullptr;
		}

		if (UUserWidget* Row = ContextCombo->GetTypedOuter<UUserWidget>())
		{
			if (GetRowSettingKey(Row) == SettingKey)
			{
				if (UComboBoxString* Combo = GetRowValueCombo(Row))
				{
					return Combo;
				}
			}

			if (UPanelWidget* Panel = Cast<UPanelWidget>(Row->GetParent()))
			{
				for (int32 Index = 0; Index < Panel->GetChildrenCount(); ++Index)
				{
					UUserWidget* Sibling = Cast<UUserWidget>(Panel->GetChildAt(Index));
					if (!Sibling || Sibling == Row)
					{
						continue;
					}
					if (GetRowSettingKey(Sibling) != SettingKey)
					{
						continue;
					}
					if (UComboBoxString* Combo = GetRowValueCombo(Sibling))
					{
						return Combo;
					}
				}
			}
		}

		for (UObject* Outer = ContextCombo; Outer; Outer = Outer->GetOuter())
		{
			UUserWidget* Widget = Cast<UUserWidget>(Outer);
			if (!Widget)
			{
				continue;
			}
			if (UUserWidget* FoundRow = Cast<UUserWidget>(Widget->GetWidgetFromName(RowWidgetName)))
			{
				if (UComboBoxString* Combo = GetRowValueCombo(FoundRow))
				{
					return Combo;
				}
			}
		}

		return nullptr;
	}

}

void UMarsDisplaySettingsLibrary::ApplyExposureBias(const UObject* WorldContextObject, float Brightness)
{
	APostProcessVolume* Volume = MarsDisplaySettingsPrivate::FindMarsPostProcess(MarsDisplaySettingsPrivate::WorldFromContext(WorldContextObject));
	if (!Volume)
	{
		return;
	}
	// Slider UI is -3..3 (0 = authored look), applied 1:1 as AutoExposureBias (EV).
	Volume->Settings.bOverride_AutoExposureBias = true;
	Volume->Settings.AutoExposureBias = Brightness;
}

void UMarsDisplaySettingsLibrary::ApplyColorGamma(const UObject* WorldContextObject, float Gamma)
{
	APostProcessVolume* Volume = MarsDisplaySettingsPrivate::FindMarsPostProcess(MarsDisplaySettingsPrivate::WorldFromContext(WorldContextObject));
	if (!Volume)
	{
		return;
	}
	// Slider UI is -1..1 (0 = 1.0 neutral / authored look). ColorGamma global RGB+Y = 2^slider
	// so -1 => 0.5 (darker midtones) and +1 => 2.0 (brighter midtones).
	const float Value = FMath::Pow(2.0f, Gamma);
	Volume->Settings.bOverride_ColorGamma = true;
	Volume->Settings.ColorGamma = FVector4(Value, Value, Value, Value);
}

void UMarsDisplaySettingsLibrary::PopulateResolutionOptions(UComboBoxString* Combo)
{
	if (!Combo)
	{
		return;
	}
	UGameUserSettings* Settings = UGameUserSettings::GetGameUserSettings();
	if (!Settings)
	{
		return;
	}

	Combo->ClearOptions();

	TArray<FIntPoint> Resolutions;
	UKismetSystemLibrary::GetSupportedFullscreenResolutions(Resolutions);
	for (const FIntPoint& Point : Resolutions)
	{
		MarsDisplaySettingsPrivate::AddResolutionOption(Combo, Point);
	}

	const FIntPoint Desktop = Settings->GetDesktopResolution();
	// A maximized window reports its client size (e.g. 2560x1407); the chosen resolution is native.
	const bool bMaximized = Settings->GetFullscreenMode() == EWindowMode::Windowed && MarsDisplaySettingsPrivate::IsGameWindowMaximized();
	const FIntPoint Current = bMaximized ? Desktop : Settings->GetScreenResolution();
	MarsDisplaySettingsPrivate::AddResolutionOption(Combo, Current);
	MarsDisplaySettingsPrivate::AddResolutionOption(Combo, Desktop);

	const FString CurrentLabel = MarsDisplaySettingsPrivate::FormatResolution(Current);
	if (Combo->FindOptionIndex(CurrentLabel) != INDEX_NONE)
	{
		Combo->SetSelectedOption(CurrentLabel);
	}
	else
	{
		const FString DesktopLabel = MarsDisplaySettingsPrivate::FormatResolution(Desktop);
		if (Combo->FindOptionIndex(DesktopLabel) != INDEX_NONE)
		{
			Combo->SetSelectedOption(DesktopLabel);
		}
	}
}

void UMarsDisplaySettingsLibrary::ApplyResolutionOption(const FString& Label, UComboBoxString* ResolutionCombo)
{
	UGameUserSettings* Settings = UGameUserSettings::GetGameUserSettings();
	FIntPoint Resolution;
	if (!Settings || !MarsDisplaySettingsPrivate::ParseResolution(Label, Resolution))
	{
		return;
	}

	const FIntPoint Desktop = Settings->GetDesktopResolution();
	const bool bBorderless = Settings->GetFullscreenMode() == EWindowMode::WindowedFullscreen;
	const bool bWasWindowed = Settings->GetFullscreenMode() == EWindowMode::Windowed;
	const bool bSmallerThanDesktop = Desktop.X > 0 && Desktop.Y > 0
		&& (Resolution.X < Desktop.X || Resolution.Y < Desktop.Y);
	if (bBorderless && bSmallerThanDesktop)
	{
		Settings->SetFullscreenMode(EWindowMode::Windowed);
	}

	// In Window mode a resolution that does not fit the work area (native) maximizes the window;
	// anything smaller restores it and is sized normally.
	const bool bWindowed = Settings->GetFullscreenMode() == EWindowMode::Windowed;
	const bool bMaximize = bWindowed && !MarsDisplaySettingsPrivate::FitsWindowed(Settings, Resolution, Desktop, bWasWindowed);
	MarsDisplaySettingsPrivate::RestoreGameWindow();

	Settings->SetScreenResolution(Resolution);
	Settings->ApplySettings(false);
	Settings->SaveSettings();

	if (Settings->GetFullscreenMode() == EWindowMode::Windowed)
	{
		MarsDisplaySettingsPrivate::SettleGameWindowNextTick(bMaximize);
	}
	// A maximized window is remembered at the (native) resolution it was chosen at, not its client size.
	MarsDisplaySettingsPrivate::SaveDisplayState(Settings->GetFullscreenMode(), bMaximize ? Resolution : Settings->GetScreenResolution(), bMaximize);

	if (bBorderless && bSmallerThanDesktop)
	{
		MarsDisplaySettingsPrivate::SetComboSelectedOptionSilentNextTick(
			MarsDisplaySettingsPrivate::FindSettingCombo(ResolutionCombo, TEXT("WindowMode"), TEXT("WindowModeRow")),
			TEXT("Window"));
	}
}

void UMarsDisplaySettingsLibrary::PopulateWindowModeOptions(UComboBoxString* Combo)
{
	if (!Combo)
	{
		return;
	}
	Combo->ClearOptions();
	Combo->AddOption(TEXT("Window"));
	Combo->AddOption(TEXT("Fullscreen"));
	Combo->AddOption(TEXT("Borderless Window"));

	UGameUserSettings* Settings = UGameUserSettings::GetGameUserSettings();
	if (!Settings)
	{
		return;
	}
	switch (Settings->GetFullscreenMode())
	{
	case EWindowMode::Fullscreen:
		Combo->SetSelectedOption(TEXT("Fullscreen"));
		break;
	case EWindowMode::WindowedFullscreen:
		Combo->SetSelectedOption(TEXT("Borderless Window"));
		break;
	default:
		Combo->SetSelectedOption(TEXT("Window"));
		break;
	}
}

void UMarsDisplaySettingsLibrary::ApplyWindowModeOption(const FString& Label, UComboBoxString* WindowModeCombo)
{
	UGameUserSettings* Settings = UGameUserSettings::GetGameUserSettings();
	if (!Settings)
	{
		return;
	}

	const bool bWasFullscreen = Settings->GetFullscreenMode() == EWindowMode::Fullscreen;
	const bool bWasWindowed = Settings->GetFullscreenMode() == EWindowMode::Windowed;
	const bool bWasMaximized = MarsDisplaySettingsPrivate::IsGameWindowMaximized();
	const FIntPoint Desktop = MarsDisplaySettingsPrivate::ResolveDesktopResolution(Settings, bWasFullscreen);
	// A maximized window's client size is not the resolution it was chosen at; that was native.
	const FIntPoint CurrentResolution = bWasMaximized ? Desktop : Settings->GetScreenResolution();

	TOptional<FIntPoint> NewResolution;
	bool bMaximize = false;

	// Start every mode change from a normal (un-maximized) window.
	MarsDisplaySettingsPrivate::RestoreGameWindow();

	if (Label == TEXT("Window"))
	{
		Settings->SetFullscreenMode(EWindowMode::Windowed);
		Settings->SetScreenResolution(CurrentResolution);
		// Native-sized (does not fit with the title bar and borders): keep the resolution, maximize the framed window.
		bMaximize = !MarsDisplaySettingsPrivate::FitsWindowed(Settings, CurrentResolution, Desktop, bWasWindowed);
	}
	else if (Label == TEXT("Fullscreen"))
	{
		Settings->SetFullscreenMode(EWindowMode::Fullscreen);
		// Fullscreen apply can jump to native/desktop; keep the current resolution and leave the dropdown as-is.
		Settings->SetScreenResolution(CurrentResolution);
	}
	else if (Label == TEXT("Borderless Window"))
	{
		Settings->SetFullscreenMode(EWindowMode::WindowedFullscreen);
		if (Desktop.X > 0 && Desktop.Y > 0)
		{
			Settings->SetScreenResolution(Desktop);
			NewResolution = Desktop;
		}
	}
	else
	{
		return;
	}

	Settings->ApplySettings(false);
	Settings->SaveSettings();

	if (Settings->GetFullscreenMode() == EWindowMode::Windowed)
	{
		MarsDisplaySettingsPrivate::SettleGameWindowNextTick(bMaximize);
	}
	MarsDisplaySettingsPrivate::SaveDisplayState(Settings->GetFullscreenMode(), bMaximize ? CurrentResolution : Settings->GetScreenResolution(), bMaximize);

	if (NewResolution.IsSet())
	{
		MarsDisplaySettingsPrivate::SetComboSelectedOptionSilentNextTick(
			MarsDisplaySettingsPrivate::FindSettingCombo(WindowModeCombo, TEXT("Resolution"), TEXT("ResolutionRow")),
			MarsDisplaySettingsPrivate::FormatResolution(NewResolution.GetValue()));
	}
}
void UMarsDisplaySettingsLibrary::ApplyVSyncEnabled(bool bEnabled)
{
	UGameUserSettings* Settings = UGameUserSettings::GetGameUserSettings();
	if (!Settings)
	{
		return;
	}
	Settings->SetVSyncEnabled(bEnabled);
	Settings->ApplySettings(false);
	Settings->SaveSettings();
}

bool UMarsDisplaySettingsLibrary::IsVSyncEnabled()
{
	UGameUserSettings* Settings = UGameUserSettings::GetGameUserSettings();
	return Settings && Settings->IsVSyncEnabled();
}

void UMarsDisplaySettingsLibrary::RestoreSavedDisplayState()
{
	if (!UGameplayStatics::DoesSaveGameExist(MarsDisplaySettingsPrivate::DisplayStateSlot, 0))
	{
		return;
	}
	const UMarsDisplaySave* Save = Cast<UMarsDisplaySave>(UGameplayStatics::LoadGameFromSlot(MarsDisplaySettingsPrivate::DisplayStateSlot, 0));
	UGameUserSettings* Settings = UGameUserSettings::GetGameUserSettings();
	if (!Save || !Settings || Save->Resolution.X <= 0 || Save->Resolution.Y <= 0)
	{
		return;
	}

	const EWindowMode::Type Mode = EWindowMode::ConvertIntToWindowMode(Save->WindowMode);
	Settings->SetFullscreenMode(Mode);
	Settings->SetScreenResolution(Save->Resolution);
	Settings->ApplySettings(false);
	Settings->SaveSettings();

	if (Mode == EWindowMode::Windowed)
	{
		MarsDisplaySettingsPrivate::SettleGameWindowNextTick(Save->bMaximized);
	}
}

void UMarsDisplayStateSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	if (GIsEditor || IsRunningDedicatedServer() || IsRunningCommandlet())
	{
		return; // never touch the editor's own window
	}

	// Poll (0.1 s) until the game window exists, then restore once.
	PollHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateWeakLambda(this, [this](float) -> bool
	{
		const bool bHaveWindow = MarsDisplaySettingsPrivate::GetGameWindow().IsValid();
		if (!bHaveWindow && ++PollCount < 300)
		{
			return true;
		}
		if (bHaveWindow)
		{
			UMarsDisplaySettingsLibrary::RestoreSavedDisplayState();
		}
		return false;
	}), 0.1f);
}

void UMarsDisplayStateSubsystem::Deinitialize()
{
	FTSTicker::GetCoreTicker().RemoveTicker(PollHandle);
	Super::Deinitialize();
}

