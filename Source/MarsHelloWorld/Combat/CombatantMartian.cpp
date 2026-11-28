// Copyright (c) 2026 Phil Burns. MIT License (see LICENSE).

#include "Combat/CombatantMartian.h"
#include "Audio/MarsSfx.h"
#include "Core/MarsGameplayTags.h"
#include "Components/StaticMeshComponent.h"
#include "GameFramework/CharacterMovementComponent.h"

#define LOCTEXT_NAMESPACE "MarsCombatants"

// The locals: a lanky little green Martian with a big brain, three eyes and antennae.
// Runs in, bounding in the low gravity. Close-range brawler with an acid spit.
ACombatantMartian::ACombatantMartian()
{
	Profile.DisplayName = LOCTEXT("MartianName", "Martian");
	Profile.GreetingLine = LOCTEXT("MartianHello", "Hello world, I'm looking for Kevin.");
	Profile.Species = MarsTags::Species_Martian;
	Profile.UIColor = FLinearColor(0.35f, 1.f, 0.3f);
	Profile.MaxHealth = 640.f;
	Profile.EntryStyle = EEntryStyle::Run;
	Profile.MoveSpeed = 700.f;
	Profile.PreferredRange = 1500.f; // was 520: stands off in AcidSpit range (280-4700)
	Profile.Aggression = 0.3f;       // was 0.8: less melee charging
	Profile.DodgeChance = 0.6f;      // dashes 60% of incoming enemy shots
	Profile.DodgeCooldown = 0.25f;   // at most one dodge every quarter second
	Profile.DodgeDashDistance = 500.f; // 5 m dash over 0.22 s (~2273 cm/s), no hop
	Profile.DodgeDashDuration = 0.22f;
	Profile.bPrioritizeEnemyProjectiles = true; // only shoot an incoming orb that can't be dodged
	Profile.VoiceAsset = FSoftObjectPath(TEXT("/Game/Audio/VO_Martian_ArrivalHello_Cue.VO_Martian_ArrivalHello_Cue"));
	Profile.RawVoiceFile = TEXT("VO_Martian_ArrivalHello.wav");

	FCombatantAttack Claw;
	Claw.Name = TEXT("ClawSlam");
	Claw.Kind = EAttackKind::Melee;
	Claw.DamageType = MarsTags::Damage_Melee;
	Claw.Damage = 42.f;
	Claw.MaxRange = 200.f; // close-in only; hit reach is 280 cm (MaxRange + bonus)
	Claw.Cooldown = 0.1f; // exact 0.1 s, no jitter; with no wind-up, cooldown + 0.1 s global lockout set the pace
	Claw.Weight = 2.f;
	Claw.WindUp = 0.f; // hit resolves immediately
	Claw.Knockback = 750.f;
	Claw.bSwatsProjectiles = true; // claw-swat orbs whose surface is within MaxRange, ahead of dodge/shoot
	Claw.bSwatsOnlyThreatening = true; // defensive: only orbs on a hit course, not every nearby orb
	Claw.SwatSpeed = 2000.f; // was ~3.9 m (750 cm/s * 0.5 s); now 8 m while homing is off, same as RocketPunch
	Claw.SwatHomingSuspend = 0.4f;
	Profile.Attacks.Add(Claw);

	FCombatantAttack Spit;
	Spit.Name = TEXT("AcidSpit");
	Spit.Kind = EAttackKind::Projectile;
	Spit.DamageType = MarsTags::Damage_Acid;
	Spit.Damage = 25.f;
	Spit.MinRange = 280.f;
	Spit.MaxRange = 4700.f;
	Spit.Cooldown = 0.5f; // authored 0.5 s sets the pace (no extra jump-back lockout); mid-air follow-ups fire immediately
	// Rocket-style: launched straight (no lob) at 800 cm/s, accelerates at 3600 cm/s^2 to 3500 over 0.75 s.
	// Still has Mars gravity (not massless); aim-up accounts for drop and the acceleration. Explodes on first hit, no bounce.
	Spit.ProjectileSpeed = 800.f;
	Spit.ProjectileMaxSpeed = 3500.f;
	Spit.ProjectileAcceleration = 3600.f;
	Spit.MaxGroundBounces = 0;
	Spit.bMassless = false;
	Spit.ProjectileRadius = 22.f;
	Spit.Knockback = 250.f;
	Spit.Color = FLinearColor(0.55f, 1.f, 0.1f);
	Spit.bExplodes = true; // bursts into a fireball on any hit: 25 at the centre, 35% at the 600 cm edge
	Spit.ExplosionRadius = 600.f;
	Spit.ExplosionImpulse = 2250.f;
	Spit.FireRecoilDistance = 100.f; // ~1 m back on each fire, horizontal, away from aim
	Profile.Attacks.Add(Spit);

	// Decoupled from AcidSpit (used to copy it, including bounce/speed).
	FCombatantAttack Volley;
	Volley.Name = TEXT("AcidVolley");
	Volley.Kind = EAttackKind::Projectile;
	Volley.DamageType = MarsTags::Damage_Acid;
	Volley.Damage = 10.f;
	Volley.MinRange = 280.f;
	Volley.MaxRange = 4700.f;
	Volley.Cooldown = 4.5f;
	Volley.Weight = 1.f; // even odds with Spit once its 4.5 s cooldown is up
	Volley.ProjectileSpeed = 1800.f;
	Volley.bMassless = false; // falls under Mars gravity
	Volley.ProjectileCount = 5;
	Volley.ProjectileSpreadConeDeg = 15.f; // random direction in a 15 deg cone (7.5 deg half-angle)
	Volley.MaxGroundBounces = 3; // skips along the ground up to 3 times, explodes on the 4th ground hit or any character
	Volley.ProjectileRadius = 14.f;
	Volley.Knockback = 250.f;
	Volley.Color = FLinearColor(0.55f, 1.f, 0.1f);
	Volley.bExplodes = true;
	Volley.ExplosionRadius = 450.f;   // five smaller fireballs
	Volley.ExplosionImpulse = 1500.f;
	Volley.FireRecoilDistance = 100.f; // once per volley, not per pellet
	Profile.Attacks.Add(Volley);
}

void ACombatantMartian::BuildBody()
{
	const FLinearColor Skin(0.18f, 0.62f, 0.16f);
	const FLinearColor DarkSkin(0.08f, 0.32f, 0.07f);
	const FLinearColor EyeGlow(1.f, 0.9f, 0.2f);
	UMaterialInterface* BodyMat = MarsAssets::GetMartianMaterial();

	AddPart(TEXT("LegL"), EMarsShape::Cylinder, FVector(0.f, -17.f, 34.f), FRotator::ZeroRotator, FVector(0.15f, 0.15f, 0.68f), DarkSkin, 0.f, nullptr, BodyMat);
	AddPart(TEXT("LegR"), EMarsShape::Cylinder, FVector(0.f, 17.f, 34.f), FRotator::ZeroRotator, FVector(0.15f, 0.15f, 0.68f), DarkSkin, 0.f, nullptr, BodyMat);
	AddPart(TEXT("Torso"), EMarsShape::Sphere, FVector(0.f, 0.f, 92.f), FRotator::ZeroRotator, FVector(0.5f, 0.46f, 0.66f), Skin, 0.f, nullptr, BodyMat);
	AddPart(TEXT("Head"), EMarsShape::Sphere, FVector(4.f, 0.f, 160.f), FRotator::ZeroRotator, FVector(0.72f, 0.68f, 0.58f), Skin, 0.f, nullptr, BodyMat);
	AddPart(TEXT("EyeL"), EMarsShape::Sphere, FVector(34.f, -14.f, 164.f), FRotator::ZeroRotator, FVector(0.12f), EyeGlow, 4.f);
	AddPart(TEXT("EyeR"), EMarsShape::Sphere, FVector(34.f, 14.f, 164.f), FRotator::ZeroRotator, FVector(0.12f), EyeGlow, 4.f);
	AddPart(TEXT("EyeM"), EMarsShape::Sphere, FVector(36.f, 0.f, 178.f), FRotator::ZeroRotator, FVector(0.1f), EyeGlow, 4.f);
	AddPart(TEXT("AntennaL"), EMarsShape::Cylinder, FVector(0.f, -14.f, 202.f), FRotator(0.f, 0.f, -18.f), FVector(0.025f, 0.025f, 0.38f), DarkSkin, 0.f, nullptr, BodyMat);
	AddPart(TEXT("AntennaR"), EMarsShape::Cylinder, FVector(0.f, 14.f, 202.f), FRotator(0.f, 0.f, 18.f), FVector(0.025f, 0.025f, 0.38f), DarkSkin, 0.f, nullptr, BodyMat);
	AddPart(TEXT("AntennaTipL"), EMarsShape::Sphere, FVector(0.f, -21.f, 222.f), FRotator::ZeroRotator, FVector(0.07f), FLinearColor(1.f, 0.3f, 0.6f), 6.f);
	AddPart(TEXT("AntennaTipR"), EMarsShape::Sphere, FVector(0.f, 21.f, 222.f), FRotator::ZeroRotator, FVector(0.07f), FLinearColor(1.f, 0.3f, 0.6f), 6.f);
	AddPart(TEXT("ArmL"), EMarsShape::Cylinder, FVector(0.f, -36.f, 100.f), FRotator(0.f, 0.f, 15.f), FVector(0.1f, 0.1f, 0.6f), Skin, 0.f, nullptr, BodyMat);
	AddPart(TEXT("ArmR"), EMarsShape::Cylinder, FVector(0.f, 36.f, 100.f), FRotator(0.f, 0.f, -15.f), FVector(0.1f, 0.1f, 0.6f), Skin, 0.f, nullptr, BodyMat);
	AddPart(TEXT("ClawL"), EMarsShape::Cone, FVector(6.f, -44.f, 66.f), FRotator(180.f, 0.f, 0.f), FVector(0.14f, 0.14f, 0.2f), DarkSkin, 0.f, nullptr, BodyMat);
	AddPart(TEXT("ClawR"), EMarsShape::Cone, FVector(6.f, 44.f, 66.f), FRotator(180.f, 0.f, 0.f), FVector(0.14f, 0.14f, 0.2f), DarkSkin, 0.f, nullptr, BodyMat);
}

void ACombatantMartian::AnimateBody(float DeltaSeconds)
{
	const float T = GetAge();
	const float Speed = GetMoveSpeedFraction();
	const bool bAir = GetCharacterMovement()->IsFalling();

	const float Swing = bAir ? 25.f : 38.f * Speed * FMath::Sin(T * 13.f);
	if (UStaticMeshComponent* L = GetPart(TEXT("LegL"))) { L->SetRelativeRotation(FRotator(Swing, 0.f, 0.f)); }
	if (UStaticMeshComponent* R = GetPart(TEXT("LegR"))) { R->SetRelativeRotation(FRotator(bAir ? -25.f : -Swing, 0.f, 0.f)); }

	// Arms: counter-swing when running, raised when attacking or greeting.
	const bool bPose = (T - AttackPoseTime) < 0.35f;
	const bool bWave = (T - FlourishTime) < 1.8f;
	const float ArmL = bPose ? -80.f : (bWave ? 0.f : -Swing * 0.8f);
	const float ArmR = bPose ? -80.f : (bWave ? 0.f : Swing * 0.8f);
	const float WaveRoll = bWave ? 140.f + 25.f * FMath::Sin(T * 12.f) : -15.f;
	if (UStaticMeshComponent* A = GetPart(TEXT("ArmL"))) { A->SetRelativeRotation(FRotator(ArmL, 0.f, 15.f)); }
	if (UStaticMeshComponent* A = GetPart(TEXT("ArmR"))) { A->SetRelativeRotation(FRotator(ArmR, 0.f, WaveRoll)); }

	// Antennae wobble; body bob.
	const float Wobble = 10.f * FMath::Sin(T * 7.f);
	if (UStaticMeshComponent* A = GetPart(TEXT("AntennaL"))) { A->SetRelativeRotation(FRotator(Wobble, 0.f, -18.f)); }
	if (UStaticMeshComponent* A = GetPart(TEXT("AntennaR"))) { A->SetRelativeRotation(FRotator(-Wobble, 0.f, 18.f)); }
	BodyRoot->SetRelativeLocation(FVector(0.f, 0.f, -95.f + 4.f * Speed * FMath::Abs(FMath::Sin(T * 13.f))));
}

void ACombatantMartian::OnGreetingFlourish()
{
	FlourishTime = GetAge();
	Jump(); // a happy low-gravity hop while waving
}

void ACombatantMartian::OnAttackFired(const FCombatantAttack& Attack)
{
	AttackPoseTime = GetAge();
	if (Attack.Kind != EAttackKind::Melee)
	{
		MarsSfx::PlayFireSound(this, MarsSfx::MartianShloop, GetMuzzleLocation());
	}
}

FVector ACombatantMartian::GetMuzzleLocation() const
{
	return GetActorLocation() + GetActorForwardVector() * 45.f + FVector(0.f, 0.f, 55.f);
}

#undef LOCTEXT_NAMESPACE
