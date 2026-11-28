// Copyright (c) 2026 Phil Burns. MIT License (see LICENSE).

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "GameplayTagContainer.h"
#include "Combat/CombatantTypes.h"
#include "World/MarsAssets.h"
#include "CombatantCharacter.generated.h"

class UMarsHealthComponent;
class UMarsShowSubsystem;
class UStaticMeshComponent;
class UMaterialInstanceDynamic;
class UPointLightComponent;
class UAudioComponent;
class AMarsProjectile;

/**
 * Base for the Martian, X-Bot and Venusian.
 *
 * - Body: built at runtime from engine basic shapes (BuildBody) so it runs with zero art.
 *   Swap-in hook: give a Blueprint subclass a SkeletalMesh + AnimBP on the inherited Mesh
 *   component and untick bUsePrimitiveBody.
 * - Brain: a small C++ state machine (Entering -> Greeting -> Ready -> Fighting -> Dead/Victorious),
 *   mirrored as a gameplay tag (CurrentStateTag) so a StateTree can take over later.
 *   Greeting now means "holding for a conversation line", not a one-shot hello.
 * - Data: everything tunable is in FCombatantProfile (or a UCombatantDefinition data asset).
 */
UCLASS(Abstract)
class MARSHELLOWORLD_API ACombatantCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	ACombatantCharacter();

	virtual void Tick(float DeltaSeconds) override;

	// --- Director API (called by AMarsGameMode / UMarsConversationDirector) --------------------
	void LaunchEntrance(const FVector& InArrivalPoint, const FVector& InArenaCenter, int32 InSeed);
	/** Play a table line with a HUD subtitle. Optional hold in the Greeting state until it ends.
	 *  Returns the hold time in seconds (audio duration + a short tail) so the director can time the next cue
	 *  even if this actor is destroyed mid-line. */
	float SpeakLine(FName LineId, ACombatantCharacter* AddressTo, bool bHoldForConversation, bool bFlourish);
	virtual void StartFighting();
	virtual void StartFightingAt(ACombatantCharacter* InitialTarget, bool bPinTarget, bool bReadyToFire = false);
	void ClearTargetPin();
	virtual void Celebrate();
	/** Safety net: teleport to the arrival point if something blocked the entrance. */
	void ForceArrive();

	/** Applies damage from another combatant (or the world when Source is null). */
	virtual void ReceiveMarsDamage(float Amount, ACombatantCharacter* Source, FGameplayTag DamageType, const FVector& HitLocation, const FVector& KnockbackVelocity, bool bHitReact = true);

	// --- Queries --------------------------------------------------------------------------------
	UFUNCTION(BlueprintPure, Category = "Combatant")
	bool IsAlive() const;

	/** The playable Earth astronaut. Immortal, player-controlled, excluded from NPC win/identity logic. */
	UFUNCTION(BlueprintPure, Category = "Combatant")
	virtual bool IsPlayerAstronaut() const { return false; }

	UFUNCTION(BlueprintPure, Category = "Combatant")
	ECombatantState GetCombatState() const { return CombatState; }

	UFUNCTION(BlueprintPure, Category = "Combatant")
	FGameplayTag GetCurrentStateTag() const { return CurrentStateTag; }

	const FCombatantProfile& GetProfile() const { return Profile; }
	UMarsHealthComponent* GetHealth() const { return Health; }

	/** Point projectiles aim at (middle of the body). */
	FVector GetAimPoint() const;

	/** Where the HUD draws the health bar. */
	FVector GetHeadPoint() const;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Landed(const FHitResult& Hit) override;

	/** Subclasses add their primitive body parts here (use AddPart). */
	virtual void BuildBody() {}

	/** Procedural animation every frame (bob, limb swing, thruster flicker...). */
	virtual void AnimateBody(float DeltaSeconds) {}

	/** Little character moment while saying hello. */
	virtual void OnGreetingFlourish() {}

	/** Called when an attack fires (for muzzle flashes etc.). */
	virtual void OnAttackFired(const FCombatantAttack& Attack) {}

	UStaticMeshComponent* AddPart(FName Name, EMarsShape Shape, const FVector& Location, const FRotator& Rotation, const FVector& Scale,
		const FLinearColor& Color, float Glow = 0.f, USceneComponent* Parent = nullptr, UMaterialInterface* MaterialOverride = nullptr);

	UStaticMeshComponent* GetPart(FName Name) const;

	/** Where projectiles come out (component-space offset from the actor, rotated with it). */
	virtual FVector GetMuzzleLocation() const;

	float GetAge() const { return Age; }

	/** Velocity kick that respects flying: LaunchCharacter would drop a hovering Venusian into Falling. */
	void KickVelocity(const FVector& DeltaVelocity, bool bOverrideXY, bool bOverrideZ);
	/** Add to current velocity without changing movement mode (no LaunchCharacter / Falling). */
	void AddMoveVelocity(const FVector& DeltaVelocity);
	float GetMoveSpeedFraction() const;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Combatant")
	FCombatantProfile Profile;

	/** Optional designer override; replaces Profile at BeginPlay when set. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Combatant")
	TObjectPtr<UCombatantDefinition> DefinitionOverride;

	/** Turn off when you give this character a real skeletal mesh. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Combatant")
	bool bUsePrimitiveBody = true;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Combatant")
	TObjectPtr<USceneComponent> BodyRoot;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Combatant")
	TObjectPtr<UMarsHealthComponent> Health;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Combatant")
	TObjectPtr<UPointLightComponent> AuraLight;

	UPROPERTY(Transient)
	TMap<FName, TObjectPtr<UStaticMeshComponent>> Parts;

	UPROPERTY(Transient)
	TObjectPtr<ACombatantCharacter> Target;

	UPROPERTY(Transient)
	TObjectPtr<ACombatantCharacter> LastAttacker;

	/** Who this combatant is addressing during a conversation line (face them). */
	TWeakObjectPtr<ACombatantCharacter> AddressTarget;

	/** When true, ChooseTarget will not drop Target until it dies or ClearTargetPin is called. */
	bool bTargetPinned = false;

	FRandomStream Stream;

	UMarsShowSubsystem* GetShow() const;

	/** Lunge at Victim / SwatOrb and resolve the hit (immediately when WindUp is 0). The AI uses it via ExecuteAttack; the player astronaut calls it directly. */
	void ExecuteMelee(const FCombatantAttack& Attack, ACombatantCharacter* Victim, AMarsProjectile* SwatOrb = nullptr);
	/** Hostile destructible orb in melee reach. If bInFrontOnly, it must also sit in a ~60 deg cone ahead (player-aimed swing). */
	AMarsProjectile* FindOrbInMeleeReach(const FCombatantAttack& Attack, bool bInFrontOnly) const;

private:
	void SetCombatState(ECombatantState NewState);

	void TickEntering(float DeltaSeconds);
	void TickFighting(float DeltaSeconds);
	void TickHover(float DeltaSeconds);
	void ArriveNow();

	void ChooseTarget();
	void PollThreat();
	void DecayThreat();
	void RecordThreat(ACombatantCharacter* Source, float Amount);
	bool HasRecentThreat() const;
	float GetThreatOf(ACombatantCharacter* Who) const;
	float ScoreThreatTarget(ACombatantCharacter* Who) const;
	bool TryChooseThreatTarget();
	bool TryAttack();
	bool TryAttackPriorityOrb(AMarsProjectile* Orb);
	bool TryClawSwatOrb();
	int32 FindSwatAttackIndex() const;
	AMarsProjectile* FindSwattableOrb(const FCombatantAttack& Attack) const;
	bool CanInterceptSwat(const AMarsProjectile* P, const FCombatantAttack& Attack) const;
	float GetSwatHitReach(const FCombatantAttack& Attack) const;
	void MaybeLogSwatSkip();
	bool CanSwatNearbyOrbNow() const;
	AMarsProjectile* FindPriorityEnemyOrb() const;
	bool IsEnemyDestructibleOrb(const AMarsProjectile* P) const;
	bool IsProjectileThreatening(const AMarsProjectile* P, float& OutTClosest, FVector& OutMiss) const;
	bool IsProjectileOnHitCourse(const AMarsProjectile* P, float& OutTClosest, FVector& OutMiss, float HorizonSeconds) const;
	bool WouldDodgeClear(const AMarsProjectile* P, float TClosest, const FVector& Miss) const;
	bool CanAttemptDodgeNow() const;
	void ExecuteAttack(const FCombatantAttack& Attack);
	void ExecuteProjectile(const FCombatantAttack& Attack, ACombatantCharacter* Victim);
	void FireProjectileShot(const FCombatantAttack& Attack, ACombatantCharacter* Victim, bool bSpread, bool bLogAim);
	void FireProjectileShotAt(const FCombatantAttack& Attack, const FVector& AimPoint, const FVector& TargetVelocity, bool bSpread, bool bLogAim, const FString& TargetName, ACombatantCharacter* HomingTarget = nullptr);
	void ExecutePulse(const FCombatantAttack& Attack);
	void ApplyPulseKnockback(const FVector& Velocity);
	void StartFireRecoil(const FVector& AwayDir, float Distance);
	void PollFireRecoil();

	const FCombatantAttack* FindBeamAttack() const;
	UFUNCTION()
	void PollBeam();
	void StopBeam();
	void EnsureBeamVisuals();
	void SetBeamSegment(UStaticMeshComponent* Mesh, UMaterialInstanceDynamic* MID, const FVector& Start, const FVector& End, float Radius, float Opacity, float Glow);
	bool TraceBeam(const FVector& Start, const FVector& End, FHitResult& OutHit) const;
	float ConsumeBeamDamage(AActor* BeamTarget, float TickAmount);

	void FlashHit();
	void Die(ACombatantCharacter* Killer);

	ECombatantState CombatState = ECombatantState::Entering;
	FGameplayTag CurrentStateTag;

	FVector ArrivalPoint = FVector::ZeroVector;
	FVector ArenaCenter = FVector::ZeroVector;
	bool bLandingFromFlight = false;

	TArray<float> AttackCooldowns;
	/** Minimum gap between starting attacks; ExecuteAttack may raise this to cover WindUp or a burst. */
	static constexpr float MinGlobalAttackLockout = 0.1f;
	static constexpr float MeleeLungeSpeed = 900.f;
	float LastSwatSkipLogTime = -100.f;

	// Orb swat in progress (timer-polled, no Tick): the punch/slam lands the moment the orb enters reach, instead of only
	// at the end of the wind-up (a fast orb hits its owner and is destroyed long before a fixed-delay resolve).
	FCombatantAttack MeleeSwatAttack;
	TWeakObjectPtr<AMarsProjectile> MeleeSwatOrb;
	TWeakObjectPtr<ACombatantCharacter> MeleeSwatVictim;
	FTimerHandle MeleeSwatTimer;
	float MeleeSwatStart = 0.f;
	float MeleeSwatEnd = 0.f;
	float MeleeBusyUntil = 0.f;   // a melee swing is in flight (swats may interrupt a burst/beam lockout, not another swing)
	int32 BurstSerial = 0;        // bumped by a swat so the pending shots of an interrupted burst are dropped
	void PollMeleeSwat();
	bool ApplySwatHit(AMarsProjectile* P, const FCombatantAttack& Attack);
	float GlobalAttackLockout = 0.f;
	float RetargetTimer = 0.f;
	/** Recent damage taken, keyed by the instigator combatant (projectiles/beams already resolve to the owner). */
	TMap<TWeakObjectPtr<ACombatantCharacter>, float> RecentThreat;
	FTimerHandle ThreatTimer;
	float ThreatSwitchLockout = 0.f;
	static constexpr float ThreatPollInterval = 0.2f;
	static constexpr float ThreatHalfLife = 3.5f;
	static constexpr float ThreatActiveMin = 1.f;
	static constexpr float ThreatDistRef = 1500.f;
	static constexpr float ThreatDistMin = 300.f;
	static constexpr float ThreatWeightMin = 0.3f;
	static constexpr float ThreatWeightMax = 3.f;
	static constexpr float ThreatHysteresisPct = 0.2f;
	static constexpr float ThreatHysteresisAbs = 1.f;
	static constexpr float ThreatMinSwitchInterval = 1.f;
	float StrafeTimer = 0.f;
	float StrafeSign = 1.f;
	float ChargeTimer = 0.f;
	float HopTimer = 0.f;
	/** > 0 while hopping back before an explosive shot: no steering or hops so the backstep isn't fought. */
	float BackstepTimer = 0.f;
	/** > 0 after a SonicPulse hit: no steering so walk braking / air control don't eat the shove. */
	float PulseShoveTimer = 0.f;
	/** > 0 on the caster during a pulse wind-up: hold still so we don't back out of the blast radius. */
	float PulseHoldTimer = 0.f;

	/**
	 * Delayed explosive shot after the jump-back. State lives in members and the timer is bound to a member function:
	 * a looping lambda that cleared its own timer freed its captures (this, the attack) while still running -> crash.
	 */
	void PollExplosiveShot();
	FTimerHandle ExplosiveShotTimer;
	TWeakObjectPtr<ACombatantCharacter> ExplosiveShotVictim;
	TWeakObjectPtr<AMarsProjectile> ExplosiveShotOrb;
	FCombatantAttack ExplosiveShotAttack;
	FVector ExplosiveShotStart = FVector::ZeroVector;
	float ExplosiveShotElapsed = 0.f;
	float HitFlashTimer = 0.f;
	float Age = 0.f;

	/** 0.1 s timer: dodge incoming shots when possible, and record an undodgeable incoming orb to shoot. */
	void PollDodge();
	void StartDash(const FVector& Direction);
	void PollDash();
	FTimerHandle DodgeTimer;
	FTimerHandle DashTimer;
	FTimerHandle FireRecoilTimer;
	TArray<TWeakObjectPtr<AActor>> DodgeSeen; // each projectile gets one dodge roll
	float NextDodgeTime = 0.f;
	FVector DashVelocity = FVector::ZeroVector;
	float DashEndTime = 0.f;
	bool bDashing = false;
	FVector FireRecoilVelocity = FVector::ZeroVector;
	FVector FireRecoilTarget = FVector::ZeroVector;
	FVector FireRecoilSavedVelocity = FVector::ZeroVector;
	float FireRecoilEndTime = 0.f;
	bool bFireRecoiling = false;

	/** Incoming enemy destructible orb that we can't dodge, set by PollDodge for the next ranged attack. */
	TWeakObjectPtr<AMarsProjectile> UndodgeableThreatOrb;

	/** Continuous hitscan beam (X-Bot EyeLaser). Visuals + 0.05 s damage/trace timer; not gated by the global attack lockout. */
	static constexpr int32 BeamFadeSlices = 3;
	static constexpr float BeamPollInterval = 0.05f;
	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> BeamCore;
	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> BeamGlow;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> BeamFade;
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> BeamCoreMID;
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> BeamGlowMID;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> BeamFadeMIDs;
	UPROPERTY(Transient)
	TObjectPtr<UPointLightComponent> BeamLight;
	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> BeamAudio;
	FTimerHandle BeamTimer;
	float DiscreteAttackUntil = 0.f;
	float BeamHitReactTimer = 0.f;
	/** World time until which a hit-stunned beam stays off. Each new damaging hit sets this to now + 1 s. */
	float BeamStunUntil = 0.f;
	bool bBeamOn = false;
	/** Fractional beam DPS leftover so 1 DPS * 0.05 s ticks are not rounded to a "0" on the damage numbers. */
	TMap<TWeakObjectPtr<AActor>, float> BeamDamageRemainder;

	/** When set, the next ranged attack aims at this enemy destructible projectile (lead included). */
	TWeakObjectPtr<AMarsProjectile> PriorityOrbTarget;

	/** Original colours so the white hit-flash can be undone. */
	TArray<TPair<TWeakObjectPtr<UMaterialInstanceDynamic>, FLinearColor>> BodyColors;
};
