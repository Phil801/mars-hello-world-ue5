// Copyright (c) 2026 Phil Burns. MIT License (see LICENSE).

#pragma once

#include "CoreMinimal.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundBase.h"

/**
 * Weapon fire sounds. Each combatant passes its own Sound Cue path from OnAttackFired; the cues live in
 * /Game/Audio/SFX (SoundClass SC_Effects, attenuation ATT_Default, a Random node over the takes made by
 * Tools/sfx/generate_sfx.py). Header-only on purpose so adding it needed no new module code.
 */
namespace MarsSfx
{
	inline const TCHAR* XBotLaser = TEXT("/Game/Audio/SFX/SFX_XBot_Laser_Cue.SFX_XBot_Laser_Cue");
	inline const TCHAR* VenusianPop = TEXT("/Game/Audio/SFX/SFX_Venusian_Pop_Cue.SFX_Venusian_Pop_Cue");
	inline const TCHAR* MartianShloop = TEXT("/Game/Audio/SFX/SFX_Martian_Shloop_Cue.SFX_Martian_Shloop_Cue");
	inline const TCHAR* AstronautRifle = TEXT("/Game/Audio/SFX/SFX_Astronaut_Rifle_Cue.SFX_Astronaut_Rifle_Cue");
	inline const TCHAR* AstronautRifleButt = TEXT("/Game/Audio/SFX/SFX_Astronaut_RifleButt_Cue.SFX_Astronaut_RifleButt_Cue");
	inline const TCHAR* MartianFireball = TEXT("/Game/Audio/SFX/SFX_Martian_Fireball_Cue.SFX_Martian_Fireball_Cue");
	inline const TCHAR* VenusianThunder = TEXT("/Game/Audio/SFX/SFX_Venusian_Thunder_Cue.SFX_Venusian_Thunder_Cue");
	/** Venusian bark at the start of the sonic pulse wind-up (made by Tools/voice/generate_voices.py, Venusian_GetAwayYou). */
	inline const TCHAR* VenusianGetAwayYouVoice = TEXT("/Game/Audio/VO_Venusian_GetAwayYou_Cue.VO_Venusian_GetAwayYou_Cue");

	/** Plays a shot at the muzzle, spatialized, with a slight random pitch so rapid fire doesn't sound looped. */
	inline void PlayFireSound(AActor* Shooter, const TCHAR* CuePath, const FVector& Muzzle)
	{
		if (!Shooter)
		{
			return;
		}
		// LoadObject returns the already-loaded cue after the first shot (same pattern as the music cues).
		if (USoundBase* Sound = LoadObject<USoundBase>(nullptr, CuePath))
		{
			UGameplayStatics::PlaySoundAtLocation(Shooter, Sound, Muzzle, FRotator::ZeroRotator, 1.f, FMath::FRandRange(0.94f, 1.06f));
		}
	}
}
