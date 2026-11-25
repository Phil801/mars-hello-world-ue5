// Copyright (c) 2026 Phil Burns. MIT License (see LICENSE).

#include "Audio/MarsMusicActor.h"
#include "Core/MarsShowSettings.h"
#include "MarsHelloWorld.h"
#include "Components/AudioComponent.h"
#include "Components/SceneComponent.h"
#include "Sound/SoundBase.h"

namespace
{
	USoundBase* LoadMusicCue(const TCHAR* CuePath)
	{
		USoundBase* Sound = LoadObject<USoundBase>(nullptr, CuePath);
		if (!Sound)
		{
			UE_LOG(LogMars, Warning, TEXT("Music cue missing: %s"), CuePath);
		}
		return Sound;
	}
}

AMarsMusicActor::AMarsMusicActor()
{
	PrimaryActorTick.bCanEverTick = false; // fades run on a 0.1 s ticker (see BeginPlay)
	SetHidden(true);

	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
	SetRootComponent(SceneRoot);

	auto MakeComp = [this](TObjectPtr<UAudioComponent>& Comp, const TCHAR* Name)
	{
		Comp = CreateDefaultSubobject<UAudioComponent>(Name);
		Comp->SetupAttachment(SceneRoot);
		Comp->bAutoActivate = false;
		Comp->bIsUISound = true;
		Comp->SetUISound(true);
		Comp->bAllowSpatialization = false;
	};
	MakeComp(AmbientComp, TEXT("Ambient"));
	MakeComp(BattleComp, TEXT("Battle"));
	MakeComp(StingComp, TEXT("Sting"));
}

void AMarsMusicActor::BeginPlay()
{
	Super::BeginPlay();
	if (const UMarsShowSettings* Settings = GetDefault<UMarsShowSettings>())
	{
		MasterVolume = Settings->MusicMasterVolume;
		AmbientLevel = Settings->MusicAmbientVolume;
		BattleLevel = Settings->MusicBattleVolume;
		StingLevel = Settings->MusicStingVolume;
		CrossfadeSeconds = FMath::Max(0.15f, Settings->MusicCrossfadeSeconds);
	}
	// Core ticker rather than the world timer manager: win/death dialogs pause the game and the loops must still fade out.
	FadeTickerHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &AMarsMusicActor::UpdateFades), FadeInterval);
}

void AMarsMusicActor::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (FadeTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(FadeTickerHandle);
		FadeTickerHandle.Reset();
	}
	StopLoops();
	Super::EndPlay(EndPlayReason);
}

void AMarsMusicActor::StartAmbient()
{
	// Play the ambient loop cue directly (looping is set on the cue's Wave Player).
	USoundBase* Sound = LoadMusicCue(TEXT("/Game/Audio/Music/A_Music_AmbientMainLoop_Cue.A_Music_AmbientMainLoop_Cue"));
	if (AmbientComp && Sound)
	{
		AmbientComp->SetSound(Sound);
		AmbientComp->SetVolumeMultiplier(0.f);
		AmbientComp->Play();
	}
	AmbientTarget = AmbientLevel;
	BattleTarget = 0.f;
	bBattleStarted = false;
	bVictoryPlayed = false;
	bGameOver = false;
	ApplyVolumes();
	MarsShowLog(TEXT("Music: ambient Mars loop"));
}

void AMarsMusicActor::NotifyFirstShot()
{
	if (bBattleStarted || bVictoryPlayed || bGameOver)
	{
		return;
	}
	bBattleStarted = true;

	if (!BattleComp->IsPlaying())
	{
		// Looping is set on the cue's Wave Player.
		USoundBase* Sound = LoadMusicCue(TEXT("/Game/Audio/Music/MUS_Battle_Cue.MUS_Battle_Cue"));
		if (BattleComp && Sound)
		{
			BattleComp->SetSound(Sound);
			BattleComp->SetVolumeMultiplier(0.f);
			BattleComp->Play();
		}
	}
	AmbientTarget = 0.f;
	BattleTarget = BattleLevel;
	MarsShowLog(TEXT("Music: battle loop (first shot)"));
}

void AMarsMusicActor::PlayVictory()
{
	if (bVictoryPlayed)
	{
		return;
	}
	bVictoryPlayed = true;
	AmbientTarget = 0.f;
	BattleTarget = 0.f;

	USoundBase* Sound = LoadMusicCue(TEXT("/Game/Audio/Music/MUS_VictorySting_Cue.MUS_VictorySting_Cue"));
	if (StingComp && Sound)
	{
		StingComp->SetSound(Sound);
		StingComp->SetVolumeMultiplier(MasterVolume * StingLevel);
		StingComp->Play();
	}
	MarsShowLog(TEXT("Music: victory sting"));
}

void AMarsMusicActor::StopForGameOver()
{
	if (bGameOver || bVictoryPlayed)
	{
		return;
	}
	bGameOver = true;
	AmbientTarget = 0.f;
	BattleTarget = 0.f;
	MarsShowLog(TEXT("Music: game over, loops fading out"));
}

void AMarsMusicActor::NotifyVoice(float DurationSeconds)
{
	const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	DuckUntil = FMath::Max(DuckUntil, Now + FMath::Max(0.2f, DurationSeconds));
}

bool AMarsMusicActor::UpdateFades(float /*UnusedDeltaTime*/)
{
	const float DeltaSeconds = FadeInterval;
	const float FadeRate = 1.f / FMath::Max(0.05f, CrossfadeSeconds);
	AmbientVol = FMath::FInterpConstantTo(AmbientVol, AmbientTarget, DeltaSeconds, FadeRate * FMath::Max(AmbientLevel, 0.01f));
	BattleVol = FMath::FInterpConstantTo(BattleVol, BattleTarget, DeltaSeconds, FadeRate * FMath::Max(BattleLevel, 0.01f));

	const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	const float DuckTarget = (DuckUntil > 0.f && Now < DuckUntil) ? DuckLevel : 1.f;
	DuckCurrent = FMath::FInterpTo(DuckCurrent, DuckTarget, DeltaSeconds, 8.f);

	if ((bVictoryPlayed || bGameOver) && AmbientVol < 0.01f && BattleVol < 0.01f)
	{
		// Loops have faded out; stop them so they don't keep playing under the sting.
		if (AmbientComp && AmbientComp->IsPlaying() && AmbientTarget <= 0.f)
		{
			AmbientComp->Stop();
		}
		if (BattleComp && BattleComp->IsPlaying() && BattleTarget <= 0.f)
		{
			BattleComp->Stop();
		}
	}

	ApplyVolumes();
	return true; // keep ticking
}

void AMarsMusicActor::ApplyVolumes()
{
	if (AmbientComp)
	{
		AmbientComp->SetVolumeMultiplier(MasterVolume * AmbientVol * DuckCurrent);
	}
	if (BattleComp)
	{
		BattleComp->SetVolumeMultiplier(MasterVolume * BattleVol * DuckCurrent);
	}
}

void AMarsMusicActor::StopLoops()
{
	if (AmbientComp) { AmbientComp->Stop(); }
	if (BattleComp) { BattleComp->Stop(); }
	if (StingComp) { StingComp->Stop(); }
}
