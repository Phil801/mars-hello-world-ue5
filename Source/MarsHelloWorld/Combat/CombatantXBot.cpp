// Copyright (c) 2026 Phil Burns. MIT License (see LICENSE).

#include "Combat/CombatantXBot.h"
#include "Audio/MarsSfx.h"
#include "Core/MarsGameplayTags.h"
#include "Components/StaticMeshComponent.h"
#include "GameFramework/CharacterMovementComponent.h"

#define LOCTEXT_NAMESPACE "MarsCombatants"

// X-Bot: a chrome combat robot that rockets in on boot thrusters, lands, and fights at range
// with eye lasers, closing in for a rocket punch. (Original design built from engine shapes;
// not Adobe Mixamo's "X Bot" mannequin.)
ACombatantXBot::ACombatantXBot()
{
	Profile.DisplayName = LOCTEXT("XBotName", "X-Bot");
	Profile.GreetingLine = LOCTEXT("XBotHello", "Hello, world. I'm looking for Kevin.");
	Profile.Species = MarsTags::Species_XBot;
	Profile.UIColor = FLinearColor(0.3f, 0.85f, 1.f);
	Profile.MaxHealth = 600.f;
	Profile.EntryStyle = EEntryStyle::Fly;
	Profile.MoveSpeed = 560.f;
	Profile.FlySpeed = 1900.f;
	Profile.PreferredRange = 900.f;
	Profile.Aggression = 0.45f;
	Profile.bPrioritizeEnemyProjectiles = true; // no dodge: shoot only orbs that are coming at it
	Profile.VoiceAsset = FSoftObjectPath(TEXT("/Game/Audio/VO_XBot_ArrivalHello_Cue.VO_XBot_ArrivalHello_Cue"));
	Profile.RawVoiceFile = TEXT("VO_XBot_ArrivalHello.wav");

	FCombatantAttack Laser;
	Laser.Name = TEXT("EyeLaser");
	Laser.Kind = EAttackKind::Beam; // continuous hitscan, not a projectile
	Laser.DamageType = MarsTags::Damage_Laser;
	Laser.Damage = 5.f; // DPS at the muzzle
	Laser.DamageAtMaxRange = 1.f; // DPS at 50 m (linear falloff)
	Laser.MinRange = 100.f; // fires from 1 m
	Laser.MaxRange = 5000.f; // 50 m
	Laser.BeamFadeStartDistance = 4500.f; // fade out over the last 5 m
	Laser.Cooldown = 0.f; // always on when a target is in range; not picked by TryAttack
	Laser.Weight = 0.f;
	Laser.Knockback = 10.f; // push per second, scaled by dt and range
	Laser.Color = FLinearColor(1.f, 0.f, 0.f, 1.f); // #FF0000
	Profile.Attacks.Add(Laser);

	// Decoupled from EyeLaser (used to copy it, including fields the beam no longer uses).
	FCombatantAttack Burst;
	Burst.Name = TEXT("LaserBurst");
	Burst.Kind = EAttackKind::Projectile;
	Burst.DamageType = MarsTags::Damage_Laser;
	Burst.Damage = 8.f;
	Burst.MinRange = 200.f;
	Burst.MaxRange = 20000.f; // 200 m; preferred when the EyeLaser (50 m) is out of range
	Burst.Cooldown = 5.0f; // exactly 5 s, no jitter
	Burst.Weight = 5.f;
	Burst.ProjectileSpeed = 5000.f;
	Burst.ProjectileLifetime = 5.f; // 200 m at 5000 cm/s needs at least 4 s
	Burst.bMassless = true;
	Burst.ProjectileRadius = 10.f;
	Burst.Knockback = 50.f;
	Burst.bReflectsOffBlockers = true;
	Burst.Color = FLinearColor(0.f, 1.f, 0.f, 1.f); // #00FF00FF
	Burst.ProjectileCount = 5;
	Profile.Attacks.Add(Burst);

	FCombatantAttack Punch;
	Punch.Name = TEXT("RocketPunch");
	Punch.Kind = EAttackKind::Melee;
	Punch.DamageType = MarsTags::Damage_Melee;
	Punch.Damage = 38.f;
	Punch.MaxRange = 300.f; // 3 m; hit reach is 400 cm (MaxRange + bonus)
	Punch.Cooldown = 2.2f; // exact 2.2 s, no jitter
	Punch.WindUp = 0.f; // hit resolves immediately; cooldown governs the rate
	Punch.Knockback = 1100.f;
	Punch.bSwatsProjectiles = true;
	Punch.bSwatsOnlyThreatening = true; // only orbs on a hit course, not every orb in 3 m
	Punch.SwatSpeed = 2000.f; // 2000 cm/s * 0.4 s = 8 m while homing is off
	Punch.SwatHomingSuspend = 0.4f;
	Profile.Attacks.Add(Punch);
}

void ACombatantXBot::BuildBody()
{
	const FLinearColor Chrome(0.62f, 0.64f, 0.68f);
	const FLinearColor Gunmetal(0.12f, 0.13f, 0.15f);
	const FLinearColor Cyan(0.2f, 0.9f, 1.f);
	const FLinearColor Flame(1.f, 0.45f, 0.08f);
	UMaterialInterface* BodyMat = MarsAssets::GetRobotMaterial();

	AddPart(TEXT("FootL"), EMarsShape::Cube, FVector(6.f, -18.f, 6.f), FRotator::ZeroRotator, FVector(0.3f, 0.16f, 0.12f), Gunmetal, 0.f, nullptr, BodyMat);
	AddPart(TEXT("FootR"), EMarsShape::Cube, FVector(6.f, 18.f, 6.f), FRotator::ZeroRotator, FVector(0.3f, 0.16f, 0.12f), Gunmetal, 0.f, nullptr, BodyMat);
	AddPart(TEXT("LegL"), EMarsShape::Cylinder, FVector(0.f, -18.f, 40.f), FRotator::ZeroRotator, FVector(0.14f, 0.14f, 0.6f), Chrome, 0.f, nullptr, BodyMat);
	AddPart(TEXT("LegR"), EMarsShape::Cylinder, FVector(0.f, 18.f, 40.f), FRotator::ZeroRotator, FVector(0.14f, 0.14f, 0.6f), Chrome, 0.f, nullptr, BodyMat);
	AddPart(TEXT("Torso"), EMarsShape::Cube, FVector(0.f, 0.f, 102.f), FRotator::ZeroRotator, FVector(0.42f, 0.58f, 0.56f), Chrome, 0.f, nullptr, BodyMat);
	AddPart(TEXT("Core"), EMarsShape::Cube, FVector(21.f, 0.f, 108.f), FRotator::ZeroRotator, FVector(0.03f, 0.2f, 0.2f), Cyan, 6.f);
	AddPart(TEXT("Head"), EMarsShape::Cube, FVector(0.f, 0.f, 158.f), FRotator::ZeroRotator, FVector(0.34f, 0.36f, 0.3f), Gunmetal, 0.f, nullptr, BodyMat);
	AddPart(TEXT("Visor"), EMarsShape::Cube, FVector(17.f, 0.f, 161.f), FRotator::ZeroRotator, FVector(0.02f, 0.3f, 0.07f), Cyan, 8.f);
	AddPart(TEXT("Antenna"), EMarsShape::Cylinder, FVector(0.f, 10.f, 186.f), FRotator::ZeroRotator, FVector(0.02f, 0.02f, 0.28f), Chrome, 0.f, nullptr, BodyMat);
	AddPart(TEXT("ArmL"), EMarsShape::Cylinder, FVector(0.f, -38.f, 104.f), FRotator::ZeroRotator, FVector(0.12f, 0.12f, 0.55f), Chrome, 0.f, nullptr, BodyMat);
	AddPart(TEXT("ArmR"), EMarsShape::Cylinder, FVector(0.f, 38.f, 104.f), FRotator::ZeroRotator, FVector(0.12f, 0.12f, 0.55f), Chrome, 0.f, nullptr, BodyMat);
	AddPart(TEXT("FistL"), EMarsShape::Cube, FVector(0.f, -38.f, 72.f), FRotator::ZeroRotator, FVector(0.16f), Gunmetal, 0.f, nullptr, BodyMat);
	AddPart(TEXT("FistR"), EMarsShape::Cube, FVector(0.f, 38.f, 72.f), FRotator::ZeroRotator, FVector(0.16f), Gunmetal, 0.f, nullptr, BodyMat);
	AddPart(TEXT("Jetpack"), EMarsShape::Cube, FVector(-28.f, 0.f, 108.f), FRotator::ZeroRotator, FVector(0.16f, 0.4f, 0.4f), Gunmetal, 0.f, nullptr, BodyMat);
	AddPart(TEXT("FlameL"), EMarsShape::Cone, FVector(-28.f, -12.f, 72.f), FRotator(180.f, 0.f, 0.f), FVector(0.12f, 0.12f, 0.35f), Flame, 15.f);
	AddPart(TEXT("FlameR"), EMarsShape::Cone, FVector(-28.f, 12.f, 72.f), FRotator(180.f, 0.f, 0.f), FVector(0.12f, 0.12f, 0.35f), Flame, 15.f);
}

void ACombatantXBot::AnimateBody(float DeltaSeconds)
{
	const float T = GetAge();
	const float Speed = GetMoveSpeedFraction();
	UCharacterMovementComponent* Move = GetCharacterMovement();
	const bool bThrust = Move->IsFlying() || Move->IsFalling();

	// Thruster flames flicker when airborne, vanish on the ground.
	const float Flicker = bThrust ? 0.3f + 0.12f * FMath::Sin(T * 61.f) + 0.08f * FMath::Sin(T * 23.f) : 0.0f;
	for (const TCHAR* Name : { TEXT("FlameL"), TEXT("FlameR") })
	{
		if (UStaticMeshComponent* F = GetPart(Name))
		{
			F->SetVisibility(bThrust);
			F->SetRelativeScale3D(FVector(0.12f, 0.12f, FMath::Max(0.01f, Flicker * (Move->IsFlying() ? 1.6f : 1.f))));
		}
	}

	// Stiff robotic walk.
	const float Step = 22.f * Speed * FMath::Sign(FMath::Sin(T * 9.f));
	if (UStaticMeshComponent* L = GetPart(TEXT("LegL"))) { L->SetRelativeRotation(FRotator(bThrust ? 0.f : Step, 0.f, 0.f)); }
	if (UStaticMeshComponent* R = GetPart(TEXT("LegR"))) { R->SetRelativeRotation(FRotator(bThrust ? 0.f : -Step, 0.f, 0.f)); }

	const bool bPunch = (T - AttackPoseTime) < 0.3f;
	if (UStaticMeshComponent* A = GetPart(TEXT("ArmR"))) { A->SetRelativeRotation(FRotator(bPunch ? -90.f : 0.f, 0.f, 0.f)); }
	if (UStaticMeshComponent* Fst = GetPart(TEXT("FistR"))) { Fst->SetRelativeLocation(bPunch ? FVector(45.f, 38.f, 104.f) : FVector(0.f, 38.f, 72.f)); }

	// Greeting: a full robotic head spin.
	const float Since = T - FlourishTime;
	const float HeadYaw = Since < 1.2f ? 360.f * FMath::Clamp(Since / 1.2f, 0.f, 1.f) : 0.f;
	if (UStaticMeshComponent* H = GetPart(TEXT("Head"))) { H->SetRelativeRotation(FRotator(0.f, HeadYaw, 0.f)); }
	if (UStaticMeshComponent* V = GetPart(TEXT("Visor")))
	{
		const FVector Off = FRotator(0.f, HeadYaw, 0.f).RotateVector(FVector(17.f, 0.f, 0.f));
		V->SetRelativeLocation(FVector(Off.X, Off.Y, 161.f));
		V->SetRelativeRotation(FRotator(0.f, HeadYaw, 0.f));
	}
}

void ACombatantXBot::OnGreetingFlourish()
{
	FlourishTime = GetAge();
}

void ACombatantXBot::OnAttackFired(const FCombatantAttack& Attack)
{
	if (Attack.Kind == EAttackKind::Melee)
	{
		AttackPoseTime = GetAge();
	}
	else
	{
		MarsSfx::PlayFireSound(this, MarsSfx::XBotLaser, GetMuzzleLocation());
	}
}

FVector ACombatantXBot::GetMuzzleLocation() const
{
	// Lasers come out of the visor.
	return GetActorLocation() + GetActorForwardVector() * 40.f + FVector(0.f, 0.f, 66.f);
}

#undef LOCTEXT_NAMESPACE
