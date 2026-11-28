// Copyright (c) 2026 Phil Burns. MIT License (see LICENSE).

#pragma once

#include "CoreMinimal.h"
#include "GameplayTagContainer.h"
#include "Engine/DataAsset.h"
#include "CombatantTypes.generated.h"

/** Life-cycle of a combatant. A plain C++ state machine: Entering -> Greeting -> Ready -> Fighting -> Dead | Victorious. */
UENUM(BlueprintType)
enum class ECombatantState : uint8
{
	Entering,
	Greeting,
	Ready,
	Fighting,
	Dead,
	Victorious
};

/** How a combatant arrives in the arena. */
UENUM(BlueprintType)
enum class EEntryStyle : uint8
{
	Run,   // sprints and bounds across the ground (Martian)
	Fly,   // thrusters in from the sky, then lands (X-Bot)
	Hover  // glides in and keeps floating (Venusian)
};

UENUM(BlueprintType)
enum class EAttackKind : uint8
{
	Melee,
	Projectile,
	Pulse,
	Beam
};

/** One attack. Data only, so new moves need no new code. */
USTRUCT(BlueprintType)
struct FCombatantAttack
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack")
	FName Name = NAME_None;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack")
	EAttackKind Kind = EAttackKind::Melee;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack")
	FGameplayTag DamageType;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack")
	float Damage = 20.f;

	/** Continuous beam: Damage is DPS at the muzzle; this is DPS at MaxRange (linear). 0 = no falloff. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack")
	float DamageAtMaxRange = 0.f;

	/** Attack is only chosen when the target is between MinRange and MaxRange (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack")
	float MinRange = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack")
	float MaxRange = 250.f;

	/** Beam visual: opacity ramps to 0 from this distance (cm) to MaxRange. 0 = no fade. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack")
	float BeamFadeStartDistance = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack")
	float Cooldown = 1.5f;

	/** Relative chance when several attacks are ready. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack")
	float Weight = 1.f;

	/** Melee: delay between lunge and impact. Pulse: charge-up time. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack")
	float WindUp = 0.2f;

	/** Melee: if true, this attack is used on a nearby enemy destructible orb (surface in MaxRange) before dodge/shoot. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack")
	bool bSwatsProjectiles = false;

	/** If true, only swat orbs on a hit course (IsProjectileThreatening: ~160 cm miss in the next 0.7 s, or closing on us). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack", meta = (EditCondition = "bSwatsProjectiles"))
	bool bSwatsOnlyThreatening = true; // default on: swats are defensive, only orbs on a hit course

	/** Outward swat speed (cm/s) applied to the orb. 0 = use Knockback. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack", meta = (EditCondition = "bSwatsProjectiles"))
	float SwatSpeed = 0.f;

	/** Seconds to suspend orb homing after a swat. 0 = default 0.5 s. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack", meta = (EditCondition = "bSwatsProjectiles"))
	float SwatHomingSuspend = 0.f;

	/** Melee/Pulse knockback speed (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack")
	float Knockback = 700.f;

	/** Pulse radius (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Attack")
	float Radius = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	float ProjectileSpeed = 2500.f;

	/** Every projectile falls under the world's (Mars) gravity, unscaled: no per-weapon gravity.
	 *  0 = launched straight at the (led) aim point. >0 = fixed lob: launched at ProjectileSpeed, this many degrees
	 *  above the horizontal heading to the aim point (no arc solver, so it only lands on target at one distance). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	float LaunchElevationDeg = 0.f;

	/** Physical property, not a scale: massless projectiles (lasers) ignore gravity and fly dead straight. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	bool bMassless = false;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	float HomingAcceleration = 0.f;

	/** Homing: rotate velocity toward the target at this many degrees/s (0.05 s timer, no Tick). 0 = off.
	 *  Tightens curl-back after an overshoot without changing speed; HomingAcceleration still ramps speed. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	float HomingTurnRateDeg = 0.f;

	/** Minimum height (cm) of the shot's bottom (center minus current radius) above the ground. 0 = no floor. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	float MinGroundClearance = 0.f;

	/** Speed cap (cm/s) for the shot, e.g. so homing can't accelerate it forever. 0 = uncapped. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	float ProjectileMaxSpeed = 0.f;

	/** Along-launch-direction acceleration (cm/s^2). 0 = constant ProjectileSpeed. Reaches ProjectileMaxSpeed in (Max-Start)/Accel seconds. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	float ProjectileAcceleration = 0.f;

	/** Seconds before the shot expires (exploding shots go off when it runs out). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	float ProjectileLifetime = 6.f;

	/** After ProjectileLifetime, fade scale/glow/opacity over this many seconds, then destroy. 0 = expire immediately.
	 *  During the fade the shot deals no damage and does not block. Ignored if bExplodes. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	float FadeOutDuration = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	float ProjectileRadius = 18.f;

	/** If > ProjectileRadius and RadiusGrowStartDistance > 0, the shot grows from ProjectileRadius
	 *  (when that far from its homing target, or farther) to this radius (cm) at contact. 0 = no growth. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	float ProjectileMaxRadius = 0.f;

	/** Distance (cm) from the homing target at which radius growth begins. 0 = no growth. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	float RadiusGrowStartDistance = 0.f;

	/** If set, other combatants' projectiles are stopped on contact with this shot (as if they hit a wall).
	 *  This shot itself survives. Two blocking shots bounce off each other instead of being destroyed. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	bool bBlocksProjectiles = false;

	/** If set, this shot is mirrored off a bBlocksProjectiles shot instead of being destroyed. Keeps its speed
	 *  and can then hit anyone (including its original shooter). Other shot types are still blocked. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	bool bReflectsOffBlockers = false;

	/** Starting health for a destructible shot (e.g. PlasmaOrb). 0 = indestructible (default). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	float ProjectileHealth = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	int32 ProjectileCount = 1;

	/** Full cone angle (degrees) for multi-shot spread around the aim direction. 0 = no cone (legacy point jitter). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	float ProjectileSpreadConeDeg = 0.f;

	/** Times a shot bounces off ground/rocks before it explodes (or is spent) on the next non-character hit.
	 *  Hitting a combatant always triggers the impact immediately. 0 = no bouncing. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	int32 MaxGroundBounces = 0;

	/** Projectile bursts into a fireball on any hit (and when its lifetime runs out): area damage and a radial shove. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	bool bExplodes = false;

	/** Fireball radius (cm). Damage falls off from 100% at the centre to 35% at the edge. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile", meta = (EditCondition = "bExplodes"))
	float ExplosionRadius = 400.f;

	/** Outward shove speed at the centre (cm/s), halved at the edge; upward is 45% of it. Physics bodies get it as a velocity change. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile", meta = (EditCondition = "bExplodes"))
	float ExplosionImpulse = 1500.f;

	/** Horizontal kickback (cm) applied once when this attack fires, away from aim. A burst counts as one fire, not per pellet. 0 = none. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Projectile")
	float FireRecoilDistance = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Look")
	FLinearColor Color = FLinearColor::White;
};

/** Everything that makes a combatant who it is. Filled in C++ by each subclass, overridable by a data asset. */
USTRUCT(BlueprintType)
struct FCombatantProfile
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Identity")
	FText DisplayName;

	/** Legacy default line (the conversation director uses MarsDialogue table ids instead). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Identity")
	FText GreetingLine;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Identity")
	FGameplayTag Species;

	/** Colour used for subtitles, health bar and kill feed. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Identity")
	FLinearColor UIColor = FLinearColor::White;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stats")
	float MaxHealth = 600.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Movement")
	EEntryStyle EntryStyle = EEntryStyle::Run;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Movement")
	float MoveSpeed = 600.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Movement")
	float FlySpeed = 1400.f;

	/** Hover style only: height above the ground to float at. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Movement")
	float HoverHeight = 0.f;

	/** Distance the AI likes to keep from its target when not going for a melee hit. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI")
	float PreferredRange = 700.f;

	/** 0..1: how likely it is to charge in for melee when melee is ready. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI")
	float Aggression = 0.5f;

	/** Keeps its distance: never charges in for melee or closes in during a pulse wind-up; steers back out to
	 *  PreferredRange when a target gets close. Melee/pulse only go off when a target comes to it. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI")
	bool bHoldStandoff = false;

	/** Chance (0..1) to dodge each incoming enemy projectile that would pass within ~1.6 m in the next 0.7 s.
	 *  Polled on a 0.1 s timer. 0 = never dodges (default). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI|Dodge")
	float DodgeChance = 0.f;

	/** Minimum seconds between dodges. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI|Dodge")
	float DodgeCooldown = 1.5f;

	/** Sideways launch speed of a dodge (cm/s) and its upward hop (cm/s). Used when DodgeDashDistance is 0. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI|Dodge")
	float DodgeSpeed = 900.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI|Dodge")
	float DodgeHop = 150.f;

	/** If > 0, dodge is a grounded dash of this many centimetres over DodgeDashDuration (no hop) instead of a kick. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI|Dodge")
	float DodgeDashDistance = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI|Dodge")
	float DodgeDashDuration = 0.22f;

	/** If set, ranged AI shoots an enemy destructible projectile only when it's coming at them (path inside
	 *  the dodge threat window, or homing on them and closing) and they can't dodge it. Polled on the 0.1 s
	 *  dodge timer. If DodgeChance is 0, any incoming threat is shot. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI")
	bool bPrioritizeEnemyProjectiles = false;

	/** Max distance (cm) for a closing homing orb to count as incoming (50 m default). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI")
	float EnemyProjectilePriorityRange = 5000.f;

	/** SoundCue /Game/Audio/<name>_Cue (wraps the imported SoundWave). Preferred when present. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Voice")
	FSoftObjectPath VoiceAsset;

	/** Fallback: WAV file under <Project>/RawAudio played through a procedural sound wave. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Voice")
	FString RawVoiceFile;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Combat")
	TArray<FCombatantAttack> Attacks;
};

/**
 * Optional data asset: create one in the editor (Miscellaneous > Data Asset > CombatantDefinition),
 * assign it to a combatant Blueprint's DefinitionOverride and tune without touching C++.
 */
UCLASS(BlueprintType)
class MARSHELLOWORLD_API UCombatantDefinition : public UPrimaryDataAsset
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Combatant")
	FCombatantProfile Profile;
};
