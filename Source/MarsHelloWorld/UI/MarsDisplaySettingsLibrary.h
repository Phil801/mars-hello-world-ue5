// Copyright (c) 2026 Phil Burns. MIT License (see LICENSE).

#pragma once

#include "Containers/Ticker.h"
#include "GameFramework/SaveGame.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "MarsDisplaySettingsLibrary.generated.h"

class UComboBoxString;

/** Last chosen window mode / resolution / maximized state, restored on every launch (slot MarsDisplayState). */
UCLASS()
class MARSHELLOWORLD_API UMarsDisplaySave : public USaveGame
{
	GENERATED_BODY()

public:
	/** EWindowMode::Type as int: 0 Fullscreen, 1 WindowedFullscreen (Borderless), 2 Windowed. */
	UPROPERTY()
	int32 WindowMode = 2;

	/** Intended resolution. For a maximized window this is the native resolution it was chosen at, not its client size. */
	UPROPERTY()
	FIntPoint Resolution = FIntPoint::ZeroValue;

	UPROPERTY()
	bool bMaximized = false;
};

/** Waits for the game window after launch, then re-applies the saved display state once. */
UCLASS()
class MARSHELLOWORLD_API UMarsDisplayStateSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

private:
	FTSTicker::FDelegateHandle PollHandle;
	int32 PollCount = 0;
};

/** Display-settings helpers used by BP_MarsGameInstance and the Display settings UI. */
UCLASS()
class MARSHELLOWORLD_API UMarsDisplaySettingsLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** Sets Auto Exposure Bias on the level's existing Mars_PostProcess volume. No-op if that volume isn't in the world. */
	UFUNCTION(BlueprintCallable, Category = "Mars|Display", meta = (WorldContext = "WorldContextObject"))
	static void ApplyExposureBias(const UObject* WorldContextObject, float Brightness);

	/** Sets Color Grading Global ColorGamma on Mars_PostProcess. Slider -1..1 maps to 2^slider (0 = 1.0 neutral). */
	UFUNCTION(BlueprintCallable, Category = "Mars|Display", meta = (WorldContext = "WorldContextObject"))
	static void ApplyColorGamma(const UObject* WorldContextObject, float Gamma);

	/** Fills a combo with supported (plus current and desktop) resolutions as "W x H" and selects the current one without applying. */
	UFUNCTION(BlueprintCallable, Category = "Mars|Display")
	static void PopulateResolutionOptions(UComboBoxString* Combo);

	UFUNCTION(BlueprintCallable, Category = "Mars|Display")
	static void ApplyResolutionOption(const FString& Label, UComboBoxString* ResolutionCombo);

	/** Fills Window / Fullscreen / Borderless Window and selects the current GameUserSettings mode without applying. */
	UFUNCTION(BlueprintCallable, Category = "Mars|Display")
	static void PopulateWindowModeOptions(UComboBoxString* Combo);

	UFUNCTION(BlueprintCallable, Category = "Mars|Display")
	static void ApplyWindowModeOption(const FString& Label, UComboBoxString* WindowModeCombo);

	UFUNCTION(BlueprintCallable, Category = "Mars|Display")
	static void ApplyVSyncEnabled(bool bEnabled);

	UFUNCTION(BlueprintPure, Category = "Mars|Display")
	static bool IsVSyncEnabled();

	/** Applies the saved window mode / resolution / maximized state (no-op if nothing is saved). Needs the game window to exist. */
	static void RestoreSavedDisplayState();
};


