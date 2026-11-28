// Copyright (c) 2026 Phil Burns. MIT License (see LICENSE).

#include "Combat/MarsProjectile.h"
#include "Combat/CombatantCharacter.h"
#include "Combat/MarsHitFlash.h"
#include "World/MarsAssets.h"
#include "Core/MarsGameplayTags.h"
#include "Components/SphereComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "Audio/MarsSfx.h"
#include "Core/MarsShowSubsystem.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/OverlapResult.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "Kismet/GameplayStatics.h"
#include "EngineUtils.h"
#include "Materials/MaterialInstanceDynamic.h"

AMarsProjectile::AMarsProjectile()
{
	PrimaryActorTick.bCanEverTick = false;
	InitialLifeSpan = 6.f;

	Collision = CreateDefaultSubobject<USphereComponent>(TEXT("Collision"));
	Collision->InitSphereRadius(18.f);
	Collision->SetCollisionObjectType(ECC_WorldDynamic);
	Collision->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Collision->SetCollisionResponseToAllChannels(ECR_Block);
	Collision->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
	Collision->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	Collision->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	Collision->SetGenerateOverlapEvents(true);
	Collision->SetNotifyRigidBodyCollision(true);
	RootComponent = Collision;

	Movement = CreateDefaultSubobject<UProjectileMovementComponent>(TEXT("Movement"));
	Movement->UpdatedComponent = Collision;
	Movement->InitialSpeed = 0.f; // velocity is supplied by InitProjectile
	Movement->MaxSpeed = 0.f;     // no clamp
	Movement->bRotationFollowsVelocity = true;
	Movement->ProjectileGravityScale = 1.f; // world (Mars) gravity for every projectile, no per-weapon scaling

	Glow = CreateDefaultSubobject<UPointLightComponent>(TEXT("Glow"));
	Glow->SetupAttachment(Collision);
	Glow->IntensityUnits = ELightUnits::Unitless;
	Glow->Intensity = 5000.f;
	Glow->AttenuationRadius = 350.f;
	Glow->CastShadows = false;
}

void AMarsProjectile::InitProjectile(ACombatantCharacter* InShooter, const FCombatantAttack& InAttack, const FVector& InVelocity, ACombatantCharacter* HomingTarget)
{
	Shooter = InShooter;
	Attack = InAttack;
	ProjectileHP = Attack.ProjectileHealth;

	Collision->SetSphereRadius(Attack.ProjectileRadius);
	if (Shooter)
	{
		Collision->IgnoreActorWhenMoving(Shooter, true);
	}
	// Shots from the same shooter (burst/volley siblings) pass through each other instead of colliding at the muzzle.
	// Blocking shots are an exception: they bounce off each other, including two orbs from the same shooter.
	if (Shooter && GetWorld())
	{
		for (TActorIterator<AMarsProjectile> It(GetWorld()); It; ++It)
		{
			if (*It != this && It->Shooter == Shooter)
			{
				if (Attack.bBlocksProjectiles && It->BlocksProjectiles())
				{
					continue;
				}
				Collision->IgnoreActorWhenMoving(*It, true);
				It->Collision->IgnoreActorWhenMoving(this, true);
			}
		}
	}

	// InVelocity is world-space. The default (local space) would rotate it again by the spawn rotation when the component initializes.
	Movement->bInitialVelocityInLocalSpace = false;
	Movement->Velocity = InVelocity;
	LaunchDir = InVelocity.GetSafeNormal();
	Movement->ProjectileGravityScale = Attack.bMassless ? 0.f : 1.f; // massless (lasers) fly straight; everything else has Mars gravity
	// Accelerating rockets cap thrust themselves; don't let MaxSpeed clamp gravity into the trajectory.
	Movement->MaxSpeed = (Attack.ProjectileAcceleration > 0.f) ? 0.f : FMath::Max(0.f, Attack.ProjectileMaxSpeed);
	// Fade-out shots disable the default lifespan and start a timer in BeginPlay; exploding shots still expire normally.
	if (Attack.FadeOutDuration > 0.f && !Attack.bExplodes)
	{
		InitialLifeSpan = 0.f;
	}
	else
	{
		InitialLifeSpan = FMath::Max(0.1f, Attack.ProjectileLifetime); // applied at BeginPlay (we're called before FinishSpawning)
	}
	BouncesLeft = FMath::Max(0, Attack.MaxGroundBounces);
	Movement->bShouldBounce = false;
	if (BouncesLeft > 0)
	{
		// Bouncy shots: reflect off ground/rocks keeping 55% of the normal speed (restitution) and losing 20% along the
		// surface (friction); gravity stays on. Characters are overlaps, never blocking hits, so they can't be bounced off.
		Movement->bShouldBounce = true;
		Movement->Bounciness = 0.55f;
		Movement->Friction = 0.2f;
		Movement->BounceVelocityStopSimulatingThreshold = 60.f; // if it ends up rolling to a stop, the lifespan detonates it
	}
	if (HomingTarget && (Attack.HomingAcceleration > 0.f || Attack.HomingTurnRateDeg > 0.f))
	{
		Movement->HomingTargetComponent = HomingTarget->GetRootComponent();
		if (Attack.HomingAcceleration > 0.f)
		{
			Movement->bIsHomingProjectile = true;
			Movement->HomingAccelerationMagnitude = Attack.HomingAcceleration;
		}
	}

	Glow->SetLightColor(Attack.Color);
	BaseGlowRadius = Glow->AttenuationRadius;

	// Lasers are long thin bolts; everything else is a glowing ball.
	const bool bBolt = Attack.DamageType.MatchesTagExact(MarsTags::Damage_Laser)
		|| Attack.DamageType.MatchesTagExact(MarsTags::Damage_Rifle);
	const float D = Attack.ProjectileRadius / 50.f; // basic sphere is 100 cm across
	Visual = MarsAssets::AddShape(this, Collision, TEXT("Visual"), bBolt ? EMarsShape::Cylinder : EMarsShape::Sphere, FVector::ZeroVector,
		bBolt ? FRotator(90.f, 0.f, 0.f) : FRotator::ZeroRotator,
		bBolt ? FVector(D * 0.5f, D * 0.5f, D * 4.f) : FVector(D),
		Attack.Color, /*Glow*/ 10.f);
}

bool AMarsProjectile::IsHomingOn(const AActor* Who) const
{
	if (!Who || !Movement || !Movement->bIsHomingProjectile)
	{
		return false;
	}
	const USceneComponent* Target = Movement->HomingTargetComponent.Get();
	return Target && (Target == Who->GetRootComponent() || Target->GetOwner() == Who);
}

void AMarsProjectile::BeginPlay()
{
	Super::BeginPlay();
	Collision->OnComponentBeginOverlap.AddDynamic(this, &AMarsProjectile::OnOverlap);
	Collision->OnComponentHit.AddDynamic(this, &AMarsProjectile::OnHit);
	// Blocking/homing shots (PlasmaOrbs) must not be stopped by ProjectileMovement after a hit from another shot.
	if (Attack.bBlocksProjectiles || Attack.HomingAcceleration > 0.f || Attack.HomingTurnRateDeg > 0.f)
	{
		Movement->OnProjectileStop.AddDynamic(this, &AMarsProjectile::OnMovementStopped);
	}

	// Grow the collision and mesh on a timer (not Tick) when the attack opts in.
	if (Attack.ProjectileMaxRadius > Attack.ProjectileRadius && Attack.RadiusGrowStartDistance > 0.f)
	{
		UpdateRadiusGrowth();
		GetWorldTimerManager().SetTimer(RadiusGrowthTimer, this, &AMarsProjectile::UpdateRadiusGrowth, 0.1f, true);
	}

	if (Attack.FadeOutDuration > 0.f && !Attack.bExplodes)
	{
		const float Live = FMath::Max(0.1f, Attack.ProjectileLifetime);
		GetWorldTimerManager().SetTimer(FadeStartTimer, this, &AMarsProjectile::StartFadeOut, Live, false);
		SetLifeSpan(Live + Attack.FadeOutDuration + 0.2f); // backstop if the fade timer is interrupted
	}

	// Rocket-style acceleration along the launch direction (gravity is applied by ProjectileMovement). 0.05 s timer, no Tick.
	if (Attack.ProjectileAcceleration > 0.f && Attack.ProjectileMaxSpeed > Attack.ProjectileSpeed && !LaunchDir.IsNearlyZero())
	{
		AccelElapsed = 0.f;
		GetWorldTimerManager().SetTimer(AccelTimer, this, &AMarsProjectile::UpdateAcceleration, 0.05f, true);
	}

	// Tight curl-back after an overshoot: rotate velocity toward the target, preserving speed (0.05 s, no Tick).
	if (Movement && (Attack.MinGroundClearance > 0.f || (Attack.HomingTurnRateDeg > 0.f && Movement->HomingTargetComponent.IsValid())))
	{
		GetWorldTimerManager().SetTimer(HomingSteerTimer, this, &AMarsProjectile::UpdateHomingSteer, 0.05f, true);
	}
}

void AMarsProjectile::UpdateAcceleration()
{
	if (bSpent || bFading || !Movement)
	{
		GetWorldTimerManager().ClearTimer(AccelTimer);
		return;
	}
	const float Accel = Attack.ProjectileAcceleration;
	const float VMax = Attack.ProjectileMaxSpeed;
	const float TAccel = (VMax - Attack.ProjectileSpeed) / FMath::Max(1.f, Accel);
	const float Dt = 0.05f;
	AccelElapsed += Dt;
	Movement->Velocity += LaunchDir * Accel * Dt;
	const float Along = static_cast<float>(FVector::DotProduct(Movement->Velocity, LaunchDir));
	if (Along > VMax)
	{
		Movement->Velocity += LaunchDir * (VMax - Along);
	}
	if (AccelElapsed >= TAccel)
	{
		GetWorldTimerManager().ClearTimer(AccelTimer);
	}
}

void AMarsProjectile::UpdateHomingSteer()
{
	if (bSpent || bFading || !Movement || (Attack.HomingTurnRateDeg <= 0.f && Attack.MinGroundClearance <= 0.f))
	{
		GetWorldTimerManager().ClearTimer(HomingSteerTimer);
		return;
	}

	if (Attack.HomingTurnRateDeg > 0.f && !bHomingSuspended)
	{
		if (const USceneComponent* Target = Movement->HomingTargetComponent.Get())
		{
			const FVector Vel = Movement->Velocity;
			const float Speed = static_cast<float>(Vel.Size());
			if (Speed >= 1.f)
			{
				FVector Aim = Target->GetComponentLocation();
				// Don't home into a ground-level target: aim no lower than the clearance floor under the target.
				float AimFloorZ = 0.f;
				if (Attack.MinGroundClearance > 0.f && FindMinCenterZ(static_cast<float>(Aim.X), static_cast<float>(Aim.Y), static_cast<float>(Aim.Z), AimFloorZ))
				{
					Aim.Z = FMath::Max(Aim.Z, AimFloorZ);
				}
				const FVector ToTarget = (Aim - GetActorLocation()).GetSafeNormal();
				if (!ToTarget.IsNearlyZero())
				{
					const float Dt = 0.05f;
					const FVector NewDir = FMath::VInterpNormalRotationTo(Vel / Speed, ToTarget, Dt, Attack.HomingTurnRateDeg);
					Movement->Velocity = NewDir * Speed; // preserve speed; HomingAcceleration still ramps it
				}
			}
		}
	}

	if (Attack.MinGroundClearance > 0.f)
	{
		ApplyMinGroundClearance();
	}
}

bool AMarsProjectile::FindMinCenterZ(float X, float Y, float HintZ, float& OutMinCenterZ) const
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}
	const float Radius = Collision ? Collision->GetScaledSphereRadius() : Attack.ProjectileRadius;
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(OrbGroundClearance), false, this);
	if (Shooter)
	{
		Params.AddIgnoredActor(Shooter);
	}
	const FVector Start(X, Y, HintZ + Radius + 200.f);
	const FVector End(X, Y, HintZ - 10000.f);
	float GroundZ = HintZ;
	if (World->LineTraceSingleByObjectType(Hit, Start, End, FCollisionObjectQueryParams(ECC_WorldStatic), Params))
	{
		GroundZ = static_cast<float>(Hit.ImpactPoint.Z);
	}
	else if (const UMarsShowSubsystem* Show = World->GetSubsystem<UMarsShowSubsystem>())
	{
		GroundZ = Show->GetGroundZ(X, Y, HintZ);
	}
	else
	{
		return false;
	}
	// Bottom of the current sphere (center - radius) stays at least MinGroundClearance above the ground.
	OutMinCenterZ = GroundZ + Attack.MinGroundClearance + Radius;
	return true;
}

void AMarsProjectile::ApplyMinGroundClearance()
{
	if (!Movement || Attack.MinGroundClearance <= 0.f)
	{
		return;
	}
	const FVector Loc = GetActorLocation();
	float MinCenterZ = 0.f;
	if (!FindMinCenterZ(static_cast<float>(Loc.X), static_cast<float>(Loc.Y), static_cast<float>(Loc.Z), MinCenterZ))
	{
		return;
	}
	// Kill a dive before the next 0.05 s tick can carry the orb through the floor.
	const float Headroom = static_cast<float>(Loc.Z) - MinCenterZ;
	if (Movement->Velocity.Z < 0.f)
	{
		const float MaxDown = -FMath::Max(0.f, Headroom) / 0.1f;
		Movement->Velocity.Z = FMath::Max(Movement->Velocity.Z, MaxDown);
	}
	if (Loc.Z < MinCenterZ)
	{
		SetActorLocation(FVector(Loc.X, Loc.Y, MinCenterZ));
		if (Movement->Velocity.Z < 0.f)
		{
			Movement->Velocity.Z = 0.f;
		}
	}
}

void AMarsProjectile::ApplyPulseShove(const FVector& Velocity)
{
	if (!Movement || bSpent || bFading || Velocity.IsNearlyZero())
	{
		return;
	}
	if (Collision)
	{
		Movement->SetUpdatedComponent(Collision);
	}
	Movement->Velocity = Velocity;
	KeepMovingAfterHit();
}

float AMarsProjectile::GetCollisionRadius() const
{
	return Collision ? Collision->GetScaledSphereRadius() : Attack.ProjectileRadius;
}

void AMarsProjectile::ApplySwat(const FVector& Velocity, float SuspendHomingSeconds)
{
	if (!Movement || bSpent || bFading || Velocity.IsNearlyZero())
	{
		return;
	}
	if (Collision)
	{
		Movement->SetUpdatedComponent(Collision);
	}
	Movement->Velocity = Velocity;
	const float Need = static_cast<float>(Velocity.Size());
	if (Movement->MaxSpeed > 0.f && Movement->MaxSpeed < Need)
	{
		Movement->MaxSpeed = Need; // don't clamp a 2000+ cm/s swat to the orb's cruise cap
	}
	KeepMovingAfterHit();

	if (SuspendHomingSeconds > 0.f && (Attack.HomingAcceleration > 0.f || Attack.HomingTurnRateDeg > 0.f))
	{
		bHomingSuspended = true;
		Movement->bIsHomingProjectile = false;
		GetWorldTimerManager().SetTimer(HomingResumeTimer, this, &AMarsProjectile::ResumeHoming, SuspendHomingSeconds, false);
	}
}

void AMarsProjectile::ResumeHoming()
{
	bHomingSuspended = false;
	if (bSpent || bFading || !Movement)
	{
		return;
	}
	Movement->MaxSpeed = (Attack.ProjectileAcceleration > 0.f) ? 0.f : FMath::Max(0.f, Attack.ProjectileMaxSpeed);
	if (Attack.HomingAcceleration > 0.f && Movement->HomingTargetComponent.IsValid())
	{
		Movement->bIsHomingProjectile = true;
		Movement->HomingAccelerationMagnitude = Attack.HomingAcceleration;
	}
}

void AMarsProjectile::UpdateRadiusGrowth()
{
	if (bSpent || bFading || !Collision)
	{
		return;
	}
	if (Attack.ProjectileMaxRadius <= Attack.ProjectileRadius || Attack.RadiusGrowStartDistance <= 0.f)
	{
		return;
	}

	USceneComponent* Target = Movement ? Movement->HomingTargetComponent.Get() : nullptr;
	if (!Target)
	{
		return; // no homing target: keep the current radius
	}

	const float Dist = static_cast<float>(FVector::Dist(GetActorLocation(), Target->GetComponentLocation()));
	const float Alpha = 1.f - FMath::Clamp(Dist / Attack.RadiusGrowStartDistance, 0.f, 1.f);
	const float NewRadius = FMath::Lerp(Attack.ProjectileRadius, Attack.ProjectileMaxRadius, Alpha);
	Collision->SetSphereRadius(NewRadius);
	if (Visual)
	{
		Visual->SetRelativeScale3D(FVector(NewRadius / 50.f)); // basic sphere is 100 cm across
	}
	if (Glow)
	{
		Glow->SetAttenuationRadius(BaseGlowRadius * (NewRadius / FMath::Max(1.f, Attack.ProjectileRadius)));
	}
}

void AMarsProjectile::OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult)
{
	if (bSpent || bFading)
	{
		return;
	}
	ACombatantCharacter* Victim = Cast<ACombatantCharacter>(OtherActor);
	if (!Victim || Victim == Shooter || !Victim->IsAlive())
	{
		return;
	}
	Impact(bFromSweep ? FVector(SweepResult.ImpactPoint) : GetActorLocation(), Victim);
}

void AMarsProjectile::OnHit(UPrimitiveComponent* HitComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit)
{
	if (bSpent || bFading || OtherActor == Shooter)
	{
		return;
	}
	// bBlocksProjectiles: this shot is a solid obstacle to everyone else's shots (the owner is already
	// ignored at spawn). Incoming shots impact as if they hit a wall. Lasers that can damage a
	// destructible blocker (PlasmaOrb) die on contact after dealing their damage; they only reflect
	// off an indestructible blocker. Two blocking shots bounce (elastic-ish), then keep homing.
	if (AMarsProjectile* OtherShot = Cast<AMarsProjectile>(OtherActor))
	{
		if (OtherShot->bFading || OtherShot->bSpent)
		{
			return;
		}
		if (Attack.bBlocksProjectiles && OtherShot->BlocksProjectiles())
		{
			BounceOffBlockingProjectile(OtherShot, Hit);
			return;
		}
		if (Attack.bReflectsOffBlockers && OtherShot->BlocksProjectiles())
		{
			if (OtherShot->CanBeDamaged())
			{
				OtherShot->ReceiveProjectileDamage(Attack.Damage, Shooter, Attack.DamageType, Hit.ImpactPoint);
				Impact(Hit.ImpactPoint, nullptr); // destroy the laser; do not reflect or stick
				return;
			}
			ReflectOffBlocker(OtherShot, Hit);
			KeepMovingAfterHit();
			return;
		}
		if (Attack.bBlocksProjectiles && !OtherShot->BlocksProjectiles())
		{
			KeepMovingAfterHit(); // we are the orb: survive the hit and keep homing
			return;
		}
		// Non-laser shot hitting a blocking orb: the orb takes this shot's damage (exploding shots
		// apply theirs in Explode, same as a direct hit on a combatant) and this shot is spent.
		if (!Attack.bExplodes)
		{
			OtherShot->ReceiveProjectileDamage(Attack.Damage, Shooter, Attack.DamageType, Hit.ImpactPoint);
		}
		Impact(Hit.ImpactPoint, nullptr);
		return;
	}
	ACombatantCharacter* HitCombatant = Cast<ACombatantCharacter>(OtherActor);
	if (!HitCombatant && !Cast<APawn>(OtherActor) && BouncesLeft > 0)
	{
		--BouncesLeft; // ground/rock: let the movement component bounce it; the next ground hit after the last bounce detonates
		AMarsHitFlash::Spawn(GetWorld(), Hit.ImpactPoint, Attack.Color, 0.5f, 0.2f, EMarsShape::Sphere);
		return;
	}
	Impact(Hit.ImpactPoint, HitCombatant);
}

void AMarsProjectile::BounceOffBlockingProjectile(AMarsProjectile* Other, const FHitResult& Hit)
{
	if (!Other || !Movement || !Other->Movement || bFading || Other->bFading)
	{
		return;
	}

	// Only apply the bounce once per frame (both OnHit calls land here). Then stash resume
	// velocity on both so ProjectileMovement's StopSimulating doesn't kill the bounce or homing.
	if (OrbBounceFrame == GFrameCounter || Other->OrbBounceFrame == GFrameCounter)
	{
		KeepMovingAfterHit();
		Other->KeepMovingAfterHit();
		return;
	}
	OrbBounceFrame = Other->OrbBounceFrame = GFrameCounter;

	FVector Normal = GetActorLocation() - Other->GetActorLocation();
	if (!Normal.Normalize())
	{
		Normal = Hit.ImpactNormal;
		if (!Normal.Normalize())
		{
			Normal = Movement->Velocity.GetSafeNormal();
		}
		if (Normal.IsNearlyZero())
		{
			Normal = FVector::UpVector;
		}
	}

	const FVector VelA = Movement->Velocity;
	const FVector VelB = Other->Movement->Velocity;
	// Already moving apart: don't bounce again, just un-stick if they still overlap.
	if (FVector::DotProduct(VelA - VelB, Normal) > 0.f)
	{
		SeparateBlockingProjectiles(Other, Normal);
		return;
	}

	// Equal-mass elastic-ish: swap most of the normal speed, keep a little energy loss so they don't buzz.
	const float Restitution = 0.85f;
	const float An = FVector::DotProduct(VelA, Normal);
	const float Bn = FVector::DotProduct(VelB, Normal);
	const float An2 = (An * (1.f - Restitution) + Bn * (1.f + Restitution)) * 0.5f;
	const float Bn2 = (Bn * (1.f - Restitution) + An * (1.f + Restitution)) * 0.5f;
	Movement->Velocity = VelA + Normal * (An2 - An);
	Other->Movement->Velocity = VelB + Normal * (Bn2 - Bn);

	// Guarantee they start separating even if both were nearly stopped along the normal.
	const float MinSep = 200.f;
	const float Rel = FVector::DotProduct(Movement->Velocity - Other->Movement->Velocity, Normal);
	if (Rel < MinSep)
	{
		const float Boost = 0.5f * (MinSep - Rel);
		Movement->Velocity += Normal * Boost;
		Other->Movement->Velocity -= Normal * Boost;
	}

	SeparateBlockingProjectiles(Other, Normal);
	KeepMovingAfterHit();
	Other->KeepMovingAfterHit();

	// Brief ignore so the next movement sweep doesn't re-hit while they clear each other. Homing stays on.
	Collision->IgnoreActorWhenMoving(Other, true);
	Other->Collision->IgnoreActorWhenMoving(this, true);
	TWeakObjectPtr<AMarsProjectile> WeakThis(this);
	TWeakObjectPtr<AMarsProjectile> WeakOther(Other);
	FTimerHandle IgnoreHandle;
	GetWorldTimerManager().SetTimer(IgnoreHandle, FTimerDelegate::CreateWeakLambda(this, [WeakThis, WeakOther]()
	{
		AMarsProjectile* A = WeakThis.Get();
		AMarsProjectile* B = WeakOther.Get();
		if (A && B && A->Collision && B->Collision && !A->bFading && !B->bFading)
		{
			A->Collision->IgnoreActorWhenMoving(B, false);
			B->Collision->IgnoreActorWhenMoving(A, false);
		}
	}), 0.1f, false);
}

void AMarsProjectile::SeparateBlockingProjectiles(AMarsProjectile* Other, const FVector& Normal)
{
	if (!Other || !Collision || !Other->Collision)
	{
		return;
	}
	const float Need = Collision->GetUnscaledSphereRadius() + Other->Collision->GetUnscaledSphereRadius() + 4.f;
	const float Dist = static_cast<float>(FVector::Dist(GetActorLocation(), Other->GetActorLocation()));
	if (Dist >= Need)
	{
		return;
	}
	const float Push = 0.5f * (Need - FMath::Max(Dist, 1.f));
	SetActorLocation(GetActorLocation() + Normal * Push, false, nullptr, ETeleportType::TeleportPhysics);
	Other->SetActorLocation(Other->GetActorLocation() - Normal * Push, false, nullptr, ETeleportType::TeleportPhysics);
}

void AMarsProjectile::ReflectOffBlocker(AMarsProjectile* Blocker, const FHitResult& Hit)
{
	if (!Blocker || !Movement || !Collision || bSpent || bFading || Blocker->bFading)
	{
		return;
	}

	// Mirror about the orb surface: prefer the geometric sphere normal (center -> shot).
	FVector Normal = GetActorLocation() - Blocker->GetActorLocation();
	if (!Normal.Normalize())
	{
		Normal = Hit.ImpactNormal;
		if (!Normal.Normalize())
		{
			Normal = -Movement->Velocity.GetSafeNormal();
		}
	}
	if (FVector::DotProduct(Movement->Velocity, Normal) > 0.f)
	{
		Normal = -Normal;
	}

	const float Speed = static_cast<float>(Movement->Velocity.Size());
	FVector Reflected = Movement->Velocity - 2.f * FVector::DotProduct(Movement->Velocity, Normal) * Normal;
	if (Reflected.Normalize())
	{
		Movement->Velocity = Reflected * Speed;
	}
	else if (Speed > 0.f)
	{
		Movement->Velocity = Normal * Speed;
	}

	// Drop the original shooter so the bounced shot can hit anyone, including the Venusian and the X-Bot who fired it.
	if (Shooter)
	{
		Collision->IgnoreActorWhenMoving(Shooter, false);
	}
	Shooter = nullptr;
	SetOwner(nullptr);
	SetInstigator(nullptr);

	// Nudge out so the next sweep isn't still inside the orb.
	if (Blocker->Collision)
	{
		const float Need = Blocker->Collision->GetUnscaledSphereRadius() + Collision->GetUnscaledSphereRadius() + 4.f;
		const float Dist = static_cast<float>(FVector::Dist(GetActorLocation(), Blocker->GetActorLocation()));
		if (Dist < Need)
		{
			SetActorLocation(GetActorLocation() + Normal * (Need - Dist), false, nullptr, ETeleportType::TeleportPhysics);
		}
	}

	// Brief ignore so we don't immediately re-hit this same orb.
	Collision->IgnoreActorWhenMoving(Blocker, true);
	if (Blocker->Collision)
	{
		Blocker->Collision->IgnoreActorWhenMoving(this, true);
	}
	TWeakObjectPtr<AMarsProjectile> WeakThis(this);
	TWeakObjectPtr<AMarsProjectile> WeakBlocker(Blocker);
	FTimerHandle IgnoreHandle;
	GetWorldTimerManager().SetTimer(IgnoreHandle, FTimerDelegate::CreateWeakLambda(this, [WeakThis, WeakBlocker]()
	{
		AMarsProjectile* A = WeakThis.Get();
		AMarsProjectile* B = WeakBlocker.Get();
		if (A && B && A->Collision && B->Collision && !A->bFading && !B->bFading && !A->bSpent)
		{
			A->Collision->IgnoreActorWhenMoving(B, false);
			B->Collision->IgnoreActorWhenMoving(A, false);
		}
	}), 0.1f, false);
}

void AMarsProjectile::KeepMovingAfterHit()
{
	if (!Movement || bSpent || bFading)
	{
		return;
	}
	ResumeVelocity = Movement->Velocity;
	bResumeAfterStop = true;
}

void AMarsProjectile::OnMovementStopped(const FHitResult& ImpactResult)
{
	// ProjectileMovement stops on any blocking hit (UpdatedComponent = null, velocity zeroed).
	// That was leaving lasers stuck to the orb and cancelling the orb's homing. Resume only when
	// we explicitly asked to keep moving (survived a shot, or bounced off another orb).
	if (bSpent || bFading || !bResumeAfterStop || !Movement || !Collision)
	{
		return;
	}
	bResumeAfterStop = false;
	const FVector V = ResumeVelocity;
	TWeakObjectPtr<AMarsProjectile> WeakThis(this);
	GetWorldTimerManager().SetTimerForNextTick(FTimerDelegate::CreateWeakLambda(this, [WeakThis, V]()
	{
		AMarsProjectile* P = WeakThis.Get();
		if (!P || P->bSpent || P->bFading || !P->Movement || !P->Collision)
		{
			return;
		}
		P->Movement->SetUpdatedComponent(P->Collision);
		P->Movement->Velocity = V;
		if (!P->bHomingSuspended && P->Attack.HomingAcceleration > 0.f && P->Movement->HomingTargetComponent.IsValid())
		{
			P->Movement->bIsHomingProjectile = true;
			P->Movement->HomingAccelerationMagnitude = P->Attack.HomingAcceleration;
		}
	}));
}

float AMarsProjectile::GetActiveFadeDuration() const
{
	return FMath::Max(0.05f, ActiveFadeDuration > 0.f ? ActiveFadeDuration : Attack.FadeOutDuration);
}

float AMarsProjectile::GetRemainingLifetime() const
{
	const UWorld* World = GetWorld();
	if (!World || bSpent)
	{
		return 0.f;
	}
	const float Now = World->GetTimeSeconds();
	if (bFading)
	{
		return FMath::Max(0.f, GetActiveFadeDuration() - (Now - FadeStartTime));
	}
	const float Fade = (Attack.FadeOutDuration > 0.f || ActiveFadeDuration > 0.f) ? GetActiveFadeDuration() : 0.f;
	const FTimerManager& TM = World->GetTimerManager();
	if (TM.IsTimerActive(FadeStartTimer))
	{
		return TM.GetTimerRemaining(FadeStartTimer) + Fade;
	}
	return Fade;
}

void AMarsProjectile::ShortenLifeAfterSwat(float CutSeconds, float MaxRemaining, float FadeDuration)
{
	if (bSpent)
	{
		return;
	}
	const float Fade = FMath::Max(0.05f, FadeDuration);
	const float Remaining = GetRemainingLifetime();
	const float NewRemaining = FMath::Max(Fade, FMath::Min(Remaining - CutSeconds, MaxRemaining));
	ActiveFadeDuration = Fade;

	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	World->GetTimerManager().ClearTimer(FadeStartTimer);
	World->GetTimerManager().ClearTimer(HomingResumeTimer);
	// Stay on the swat velocity: don't curl back toward the swatter before the fade.
	bHomingSuspended = true;
	if (Movement)
	{
		Movement->bIsHomingProjectile = false;
	}

	SetLifeSpan(NewRemaining + 0.2f);
	UE_LOG(LogTemp, Log, TEXT("%s: swat life %.2f s -> %.2f s (fade last %.2f s)"),
		*GetName(), Remaining, NewRemaining, Fade);

	if (bFading)
	{
		return;
	}
	if (NewRemaining <= Fade + 0.01f)
	{
		StartFadeOut();
	}
	else
	{
		World->GetTimerManager().SetTimer(FadeStartTimer, this, &AMarsProjectile::StartFadeOut, NewRemaining - Fade, false);
	}
}

void AMarsProjectile::StartFadeOut()
{
	if (bSpent || bFading)
	{
		return;
	}
	bFading = true;

	GetWorldTimerManager().ClearTimer(RadiusGrowthTimer);
	GetWorldTimerManager().ClearTimer(FadeStartTimer);
	GetWorldTimerManager().ClearTimer(HomingSteerTimer);
	GetWorldTimerManager().ClearTimer(HomingResumeTimer);

	// Dissipating: no more hits, no more blocking, no more homing. Keep the current velocity so it drifts.
	if (Collision)
	{
		Collision->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	if (Movement)
	{
		Movement->bIsHomingProjectile = false;
	}

	FadeStartTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	FadeStartScale = Visual ? Visual->GetRelativeScale3D() : FVector::OneVector;
	FadeStartGlowRadius = Glow ? Glow->AttenuationRadius : BaseGlowRadius;
	FadeStartLightIntensity = Glow ? Glow->Intensity : 5000.f;

	// M_MarsEmissive is opaque (no Opacity); swap to the translucent fade material used by hit flashes.
	if (Visual)
	{
		static const FSoftObjectPath FadePath(TEXT("/Game/Materials/M_MarsFade.M_MarsFade"));
		if (UMaterialInterface* Parent = Cast<UMaterialInterface>(FadePath.TryLoad()))
		{
			FadeMaterial = UMaterialInstanceDynamic::Create(Parent, Visual);
			if (FadeMaterial)
			{
				FadeMaterial->SetVectorParameterValue(TEXT("Color"), Attack.Color);
				FadeMaterial->SetScalarParameterValue(TEXT("Glow"), 10.f);
				FadeMaterial->SetScalarParameterValue(TEXT("Opacity"), 1.f);
				Visual->SetMaterial(0, FadeMaterial);
			}
		}
	}

	UpdateFadeOut();
	GetWorldTimerManager().SetTimer(FadeTimer, this, &AMarsProjectile::UpdateFadeOut, 0.05f, true);
}

void AMarsProjectile::UpdateFadeOut()
{
	if (bSpent || !bFading)
	{
		return;
	}
	const float Duration = GetActiveFadeDuration();
	const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : FadeStartTime + Duration;
	const float T = FMath::Clamp((Now - FadeStartTime) / Duration, 0.f, 1.f);
	const float Remain = 1.f - T;
	const float Opacity = FMath::Square(Remain);

	if (Visual)
	{
		Visual->SetRelativeScale3D(FadeStartScale * Remain);
	}
	if (FadeMaterial)
	{
		FadeMaterial->SetScalarParameterValue(TEXT("Opacity"), Opacity);
		FadeMaterial->SetScalarParameterValue(TEXT("Glow"), 10.f * Opacity);
	}
	else if (Visual)
	{
		if (UMaterialInstanceDynamic* MID = Cast<UMaterialInstanceDynamic>(Visual->GetMaterial(0)))
		{
			MID->SetScalarParameterValue(TEXT("Glow"), 10.f * Opacity);
		}
	}
	if (Glow)
	{
		Glow->SetAttenuationRadius(FadeStartGlowRadius * Remain);
		Glow->SetIntensity(FadeStartLightIntensity * Opacity);
	}

	if (T >= 1.f)
	{
		GetWorldTimerManager().ClearTimer(FadeTimer);
		Destroy();
	}
}

void AMarsProjectile::Impact(const FVector& Where, ACombatantCharacter* Victim)
{
	if (bSpent)
	{
		return;
	}
	bSpent = true;

	if (Attack.bExplodes)
	{
		Explode(Where); // the direct-hit victim is at the centre of the blast, so it takes the full Attack.Damage
		Destroy();
		return;
	}
	if (Victim && Victim->IsAlive())
	{
		const FVector Push = Movement->Velocity.GetSafeNormal2D() * Attack.Knockback + FVector(0.f, 0.f, Attack.Knockback * 0.3f);
		Victim->ReceiveMarsDamage(Attack.Damage, Shooter, Attack.DamageType, Where, Push);
	}
	else
	{
		// Splash on the ground / rocks.
		AMarsHitFlash::Spawn(GetWorld(), Where, Attack.Color, 0.9f, 0.35f, EMarsShape::Sphere);
	}
	Destroy();
}

void AMarsProjectile::LifeSpanExpired()
{
	if (Attack.bExplodes && !bSpent)
	{
		bSpent = true;
		Explode(GetActorLocation());
	}
	Super::LifeSpanExpired();
}

void AMarsProjectile::ReceiveProjectileDamage(float Amount, ACombatantCharacter* Source, const FGameplayTag& DamageType, const FVector& HitLocation, bool bHitReact, bool bDestroyIfKilled)
{
	if (!CanBeDamaged() || Amount <= 0.f)
	{
		return;
	}
	ProjectileHP -= Amount;
	if (bHitReact)
	{
		AMarsHitFlash::Spawn(GetWorld(), HitLocation, Attack.Color, 0.45f, 0.2f, EMarsShape::Sphere);
	}
	if (ProjectileHP <= 0.f && bDestroyIfKilled)
	{
		PopDestroyed();
	}
}

void AMarsProjectile::PopDestroyed()
{
	if (bSpent)
	{
		return;
	}
	bSpent = true;
	const FVector Where = GetActorLocation();
	// Small burst, reused flash + the orb's own pop cue.
	AMarsHitFlash::SpawnExpanding(GetWorld(), Where, Attack.Color, 0.35f, 1.2f, 0.35f);
	MarsSfx::PlayFireSound(this, MarsSfx::VenusianPop, Where);
	Destroy();
}

void AMarsProjectile::Explode(const FVector& Where)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	const float Radius = FMath::Max(50.f, Attack.ExplosionRadius);
	const float Impulse = Attack.ExplosionImpulse;

	// Fireball: a white-yellow core, an orange ball and a later, bigger red-orange bloom (AMarsHitFlash spheres pop out
	// and shrink, each with its own light flash), plus a flat scorch flash on the ground. Sizes are in 100 cm spheres.
	const float R = Radius / 100.f;
	// The spheres keep expanding and fade out as they go, reaching opacity 0 exactly as they reach their final size, which never
	// exceeds the blast radius (100 cm basic sphere: scale 2R = Attack.ExplosionRadius).
	AMarsHitFlash::SpawnExpanding(World, Where, FLinearColor(1.f, 0.95f, 0.6f), R * 0.3f, R * 1.0f, 0.45f);
	AMarsHitFlash::SpawnExpanding(World, Where, FLinearColor(1.f, 0.5f, 0.08f), R * 0.4f, R * 2.0f, 0.9f); // main ball: exactly the blast radius
	// Ground flash: was an opaque disc that popped out to 1.6R and shrank (the visible "pop"); now it spreads to the blast
	// radius and fades with the spheres.
	AMarsHitFlash::SpawnExpanding(World, Where - FVector(0.f, 0.f, 20.f), FLinearColor(0.9f, 0.3f, 0.05f), R * 0.4f, R * 2.0f, 0.7f, /*bFlatDisc*/ true);
	TWeakObjectPtr<UWorld> WeakWorld(World);
	FTimerHandle Bloom;
	World->GetTimerManager().SetTimer(Bloom, FTimerDelegate::CreateLambda([WeakWorld, Where, R]()
	{
		if (UWorld* W = WeakWorld.Get())
		{
			AMarsHitFlash::SpawnExpanding(W, Where + FVector(0.f, 0.f, R * 25.f), FLinearColor(1.f, 0.32f, 0.04f), R * 0.4f, R * 1.5f, 1.0f); // raised R/4, so its top edge ends at the blast radius
		}
	}), 0.07f, false);

	MarsSfx::PlayFireSound(this, MarsSfx::MartianFireball, Where);

	UMarsShowSubsystem* Show = World->GetSubsystem<UMarsShowSubsystem>();
	if (Show)
	{
		// Shake by distance from the camera: full within 5 m, gone by 40 m.
		if (const APlayerCameraManager* Cam = UGameplayStatics::GetPlayerCameraManager(this, 0))
		{
			const float D = static_cast<float>(FVector::Dist(Cam->GetCameraLocation(), Where));
			Show->AddCameraShake(0.45f * (1.f - FMath::Clamp((D - 500.f) / 3500.f, 0.f, 1.f)));
		}

		// Every combatant in range takes falloff damage and gets thrown outward and up: the player, and the shooter too.
		for (ACombatantCharacter* Other : Show->GetCombatants(true))
		{
			if (!Other)
			{
				continue;
			}
			const FVector Delta = Other->GetActorLocation() - Where;
			const float Dist = static_cast<float>(Delta.Size());
			if (Dist > Radius)
			{
				continue;
			}
			const float Alpha = Dist / Radius;
			const FVector Out = Delta.GetSafeNormal2D().IsNearlyZero() ? Movement->Velocity.GetSafeNormal2D() : Delta.GetSafeNormal2D();
			const float Shove = Impulse * FMath::Lerp(1.f, 0.5f, Alpha);
			const FVector Push = Out * Shove + FVector(0.f, 0.f, Shove * 0.2f); // was 0.45: 1000+ cm/s up launched people ~14 m
			Other->ReceiveMarsDamage(Attack.Damage * FMath::Lerp(1.f, 0.35f, Alpha), Shooter, Attack.DamageType, Other->GetAimPoint(), Push);
		}
	}

	// Destructible shots (PlasmaOrbs) in the blast take the same falloff damage.
	for (TActorIterator<AMarsProjectile> It(World); It; ++It)
	{
		if (*It == this || !It->CanBeDamaged())
		{
			continue;
		}
		const float Dist = static_cast<float>(FVector::Dist(It->GetActorLocation(), Where));
		if (Dist > Radius)
		{
			continue;
		}
		const float Alpha = Dist / Radius;
		It->ReceiveProjectileDamage(Attack.Damage * FMath::Lerp(1.f, 0.35f, Alpha), Shooter, Attack.DamageType, It->GetActorLocation());
	}

	// Anything simulating physics (dead combatants' tumbling parts, debris) gets the same shove as a velocity change.
	TArray<FOverlapResult> Overlaps;
	FCollisionQueryParams Query(SCENE_QUERY_STAT(MarsFireball), false, this);
	if (World->OverlapMultiByObjectType(Overlaps, Where, FQuat::Identity, FCollisionObjectQueryParams(FCollisionObjectQueryParams::AllDynamicObjects),
		FCollisionShape::MakeSphere(Radius), Query))
	{
		TSet<UPrimitiveComponent*> Pushed;
		for (const FOverlapResult& O : Overlaps)
		{
			UPrimitiveComponent* Comp = O.GetComponent();
			if (Comp && Comp->IsSimulatingPhysics() && !Pushed.Contains(Comp))
			{
				Pushed.Add(Comp);
				Comp->AddRadialImpulse(Where, Radius, Impulse, ERadialImpulseFalloff::RIF_Linear, /*bVelChange*/ true);
			}
		}
	}
}