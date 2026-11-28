// Copyright (c) 2026 Phil Burns. MIT License (see LICENSE).

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Combat/CombatantTypes.h"
#include "MarsProjectile.generated.h"

class USphereComponent;
class UProjectileMovementComponent;
class UPointLightComponent;
class UStaticMeshComponent;
class UMaterialInstanceDynamic;
class ACombatantCharacter;

/** Acid blobs, laser bolts and plasma orbs: one class, configured by FCombatantAttack. */
UCLASS()
class MARSHELLOWORLD_API AMarsProjectile : public AActor
{
	GENERATED_BODY()

public:
	AMarsProjectile();

	/** Call between SpawnActorDeferred and FinishSpawning. */
	void InitProjectile(ACombatantCharacter* InShooter, const FCombatantAttack& InAttack, const FVector& InVelocity, ACombatantCharacter* HomingTarget);

	ACombatantCharacter* GetShooter() const { return Shooter; }

	/** True if this shot is a homing projectile locked onto Who (root or owner). */
	bool IsHomingOn(const AActor* Who) const;

	/** True while a ProjectileHealth shot still has HP and is in flight (not spent or fading). */
	bool CanBeDamaged() const { return Attack.ProjectileHealth > 0.f && ProjectileHP > 0.f && !bSpent && !bFading; }

	/** Apply damage from a shot, explosion, melee, etc. Pops and destroys the shot at 0 HP unless bDestroyIfKilled is false (swats knock the orb away and fade it instead). */
	void ReceiveProjectileDamage(float Amount, ACombatantCharacter* Source, const FGameplayTag& DamageType, const FVector& HitLocation, bool bHitReact = true, bool bDestroyIfKilled = true);

	/** Radial shove from a SonicPulse. Hitscan beams are not projectiles and are unaffected. */
	void ApplyPulseShove(const FVector& Velocity);

	/** Current collision radius (cm), including growth. */
	float GetCollisionRadius() const;

	/** Knock the shot away and briefly suspend homing (melee swat). */
	void ApplySwat(const FVector& Velocity, float SuspendHomingSeconds);

	/** After a swat: remaining life becomes min(remaining - CutSeconds, MaxRemaining), floored at FadeDuration, then fade over the last FadeDuration seconds. Homing stays off so it doesn't curl back. */
	void ShortenLifeAfterSwat(float CutSeconds, float MaxRemaining, float FadeDuration);

	/** Seconds until the shot is destroyed (includes any pending fade). */
	float GetRemainingLifetime() const;

	/** Remaining hit points on a destructible shot. */
	float GetProjectileHP() const { return ProjectileHP; }

	bool BlocksProjectiles() const { return Attack.bBlocksProjectiles && !bFading; }
	bool ReflectsOffBlockers() const { return Attack.bReflectsOffBlockers && !bFading; }

protected:
	virtual void BeginPlay() override;
	/** Exploding projectiles go off where they are when their lifetime runs out instead of just vanishing. */
	virtual void LifeSpanExpired() override;

	UFUNCTION()
	void OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult);

	UFUNCTION()
	void OnHit(UPrimitiveComponent* HitComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit);

	UPROPERTY(VisibleAnywhere, Category = "Mars")
	TObjectPtr<USphereComponent> Collision;

	UPROPERTY(VisibleAnywhere, Category = "Mars")
	TObjectPtr<UProjectileMovementComponent> Movement;

	UPROPERTY(VisibleAnywhere, Category = "Mars")
	TObjectPtr<UPointLightComponent> Glow;

private:
	void Impact(const FVector& Where, ACombatantCharacter* Victim);
	void Explode(const FVector& Where);
	UFUNCTION()
	void UpdateRadiusGrowth();
	UFUNCTION()
	void UpdateAcceleration();
	UFUNCTION()
	void UpdateHomingSteer();
	UFUNCTION()
	void ResumeHoming();
	void ApplyMinGroundClearance();
	bool FindMinCenterZ(float X, float Y, float HintZ, float& OutMinCenterZ) const;
	UFUNCTION()
	void StartFadeOut();
	float GetActiveFadeDuration() const;
	UFUNCTION()
	void UpdateFadeOut();
	void BounceOffBlockingProjectile(AMarsProjectile* Other, const FHitResult& Hit);
	void SeparateBlockingProjectiles(AMarsProjectile* Other, const FVector& Normal);
	void ReflectOffBlocker(AMarsProjectile* Blocker, const FHitResult& Hit);
	void PopDestroyed();
	void KeepMovingAfterHit();
	UFUNCTION()
	void OnMovementStopped(const FHitResult& ImpactResult);

	UPROPERTY(Transient)
	TObjectPtr<ACombatantCharacter> Shooter;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> Visual;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> FadeMaterial;

	FCombatantAttack Attack;
	FTimerHandle RadiusGrowthTimer;
	FTimerHandle AccelTimer;
	FTimerHandle HomingSteerTimer;
	FTimerHandle HomingResumeTimer;
	bool bHomingSuspended = false;
	FTimerHandle FadeStartTimer;
	FTimerHandle FadeTimer;
	FVector LaunchDir = FVector::ZeroVector;
	float AccelElapsed = 0.f;
	FVector FadeStartScale = FVector::OneVector;
	float BaseGlowRadius = 350.f;
	float FadeStartGlowRadius = 350.f;
	float FadeStartLightIntensity = 5000.f;
	float FadeStartTime = 0.f;
	float ActiveFadeDuration = 0.f; // 0 = use Attack.FadeOutDuration
	float ProjectileHP = 0.f;
	FVector ResumeVelocity = FVector::ZeroVector;
	bool bResumeAfterStop = false;
	bool bSpent = false;
	bool bFading = false;
	int32 BouncesLeft = 0;
	uint64 OrbBounceFrame = 0;
};
