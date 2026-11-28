// Copyright (c) 2026 Phil Burns. MIT License (see LICENSE).

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Containers/Ticker.h"
#include "MarsMusicActor.generated.h"

class UAudioComponent;
class USoundBase;

/**
 * Sound Cue soundtrack (/Game/Audio/Music):
 *  - ambient loop (Tronic-Trouble) during arrivals and the Kevin search
 *  - 132 BPM battle loop, crossfaded in on the first shot
 *  - short victory sting
 * Loops are seamless files from Tools/music/generate_music.py. Music ducks under voice lines.
 * A level restart (Respawn) destroys this actor and the next BeginShow starts ambient again.
 */
UCLASS()
class MARSHELLOWORLD_API AMarsMusicActor : public AActor
{
	GENERATED_BODY()

public:
	AMarsMusicActor();


	void StartAmbient();
	void NotifyFirstShot();
	void PlayVictory();
	/** Player died: fade out the ambient and battle loops and keep them off until the next StartAmbient. */
	void StopForGameOver();
	void NotifyVoice(float DurationSeconds);

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	UPROPERTY(VisibleAnywhere, Category = "Music")
	TObjectPtr<USceneComponent> SceneRoot;

	UPROPERTY(VisibleAnywhere, Category = "Music")
	TObjectPtr<UAudioComponent> AmbientComp;

	UPROPERTY(VisibleAnywhere, Category = "Music")
	TObjectPtr<UAudioComponent> BattleComp;

	UPROPERTY(VisibleAnywhere, Category = "Music")
	TObjectPtr<UAudioComponent> StingComp;

private:

	/** Fixed-interval fade/duck step (replaces Tick). Runs on the core ticker so it keeps going while the game is paused. */
	bool UpdateFades(float /*UnusedDeltaTime*/);
	void ApplyVolumes();

	static constexpr float FadeInterval = 0.1f;
	FTSTicker::FDelegateHandle FadeTickerHandle;
	void StopLoops();


	float AmbientTarget = 0.f;
	float BattleTarget = 0.f;
	float AmbientVol = 0.f;
	float BattleVol = 0.f;
	float DuckCurrent = 1.f;
	float DuckUntil = -1.f;
	float CrossfadeSeconds = 1.25f;
	float AmbientLevel = 0.42f;
	float BattleLevel = 0.55f;
	float StingLevel = 0.72f;
	float DuckLevel = 0.28f;
	float MasterVolume = 0.85f;
	bool bBattleStarted = false;
	bool bVictoryPlayed = false;
	bool bGameOver = false;
};
