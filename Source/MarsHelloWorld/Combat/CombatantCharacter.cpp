// Copyright (c) 2026 Phil Burns. MIT License (see LICENSE).

#include "Combat/CombatantCharacter.h"
#include "Combat/MarsHealthComponent.h"
#include "Combat/MarsProjectile.h"
#include "Combat/MarsHitFlash.h"
#include "Core/MarsGameplayTags.h"
#include "Core/MarsShowSubsystem.h"
#include "Audio/MarsVoiceLibrary.h"
#include "Dialogue/MarsDialogueTable.h"
#include "MarsHelloWorld.h"
#include "AIController.h"
#include "Components/CapsuleComponent.h"
#include "Audio/MarsSfx.h"
#include "Components/AudioComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "TimerManager.h"
#include "Math/RotationMatrix.h"
#include "EngineUtils.h"

ACombatantCharacter::ACombatantCharacter()
{
	PrimaryActorTick.bCanEverTick = true;

	GetCapsuleComponent()->InitCapsuleSize(45.f, 95.f);

	// The AI controller is only a possession shell: CharacterMovement needs a controller to
	// consume AddMovementInput. Decisions are made in TickFighting below.
	AIControllerClass = AAIController::StaticClass();
	AutoPossessAI = EAutoPossessAI::PlacedInWorldOrSpawned;

	bUseControllerRotationYaw = false;
	bUseControllerRotationPitch = false;
	bUseControllerRotationRoll = false;

	UCharacterMovementComponent* Move = GetCharacterMovement();
	Move->bOrientRotationToMovement = true;
	Move->RotationRate = FRotator(0.f, 540.f, 0.f);
	Move->JumpZVelocity = 300.f;           // ~1.2 m apex, ~1.6 s airtime in Mars gravity (620 gave 5 m lunar-style hops)
	Move->AirControl = 0.55f;
	Move->BrakingDecelerationWalking = 1600.f;
	Move->BrakingDecelerationFlying = 1400.f;
	Move->GravityScale = 1.f;              // world gravity is already Mars (-371)
	Move->bRunPhysicsWithNoController = true;

	// Hook for real art: the inherited skeletal Mesh is unused by default.
	GetMesh()->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	BodyRoot = CreateDefaultSubobject<USceneComponent>(TEXT("BodyRoot"));
	BodyRoot->SetupAttachment(GetCapsuleComponent());
	BodyRoot->SetRelativeLocation(FVector(0.f, 0.f, -95.f)); // feet at capsule bottom

	AuraLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("AuraLight"));
	AuraLight->SetupAttachment(BodyRoot);
	AuraLight->SetRelativeLocation(FVector(0.f, 0.f, 120.f));
	AuraLight->IntensityUnits = ELightUnits::Unitless;
	AuraLight->Intensity = 0.f;
	AuraLight->AttenuationRadius = 400.f;
	AuraLight->CastShadows = false;

	Health = CreateDefaultSubobject<UMarsHealthComponent>(TEXT("Health"));
}

void ACombatantCharacter::BeginPlay()
{
	Super::BeginPlay();

	if (DefinitionOverride)
	{
		Profile = DefinitionOverride->Profile;
	}

	Health->InitHealth(Profile.MaxHealth);
	AttackCooldowns.Init(0.f, Profile.Attacks.Num());

	GetCharacterMovement()->MaxWalkSpeed = Profile.MoveSpeed;
	GetCharacterMovement()->MaxFlySpeed = Profile.FlySpeed;

	if (bUsePrimitiveBody)
	{
		BuildBody();
		GetMesh()->SetVisibility(false);
	}

	AuraLight->SetLightColor(Profile.UIColor);

	if (!IsPlayerControlled() && (Profile.DodgeChance > 0.f || Profile.bPrioritizeEnemyProjectiles))
	{
		GetWorldTimerManager().SetTimer(DodgeTimer, this, &ACombatantCharacter::PollDodge, 0.1f, true);
	}
	if (!IsPlayerControlled())
	{
		GetWorldTimerManager().SetTimer(ThreatTimer, this, &ACombatantCharacter::PollThreat, ThreatPollInterval, true);
	}

	if (UMarsShowSubsystem* Show = GetShow())
	{
		Show->RegisterCombatant(this);
	}
	SetCombatState(ECombatantState::Entering);
}

UMarsShowSubsystem* ACombatantCharacter::GetShow() const
{
	const UWorld* World = GetWorld();
	return World ? World->GetSubsystem<UMarsShowSubsystem>() : nullptr;
}

bool ACombatantCharacter::IsAlive() const
{
	return Health && Health->IsAlive() && CombatState != ECombatantState::Dead;
}

FVector ACombatantCharacter::GetAimPoint() const
{
	return GetActorLocation() + FVector(0.f, 0.f, 10.f);
}

FVector ACombatantCharacter::GetHeadPoint() const
{
	return GetActorLocation() + FVector(0.f, 0.f, 150.f);
}

FVector ACombatantCharacter::GetMuzzleLocation() const
{
	return GetActorLocation() + GetActorForwardVector() * 70.f + FVector(0.f, 0.f, 40.f);
}

float ACombatantCharacter::GetMoveSpeedFraction() const
{
	const float Max = GetCharacterMovement()->IsFlying() ? Profile.FlySpeed : Profile.MoveSpeed;
	return Max > 0.f ? FMath::Clamp(static_cast<float>(GetVelocity().Size2D()) / Max, 0.f, 1.f) : 0.f;
}

void ACombatantCharacter::KickVelocity(const FVector& DeltaVelocity, bool bOverrideXY, bool bOverrideZ)
{
	UCharacterMovementComponent* Move = GetCharacterMovement();
	if (Move->IsFlying())
	{
		FVector V = Move->Velocity;
		V.X = bOverrideXY ? DeltaVelocity.X : V.X + DeltaVelocity.X;
		V.Y = bOverrideXY ? DeltaVelocity.Y : V.Y + DeltaVelocity.Y;
		V.Z = bOverrideZ ? DeltaVelocity.Z * 0.5f : V.Z + DeltaVelocity.Z * 0.5f;
		Move->Velocity = V;
	}
	else
	{
		LaunchCharacter(DeltaVelocity, bOverrideXY, bOverrideZ);
	}
}

void ACombatantCharacter::AddMoveVelocity(const FVector& DeltaVelocity)
{
	if (DeltaVelocity.IsNearlyZero())
	{
		return;
	}
	if (UCharacterMovementComponent* Move = GetCharacterMovement())
	{
		// Additive only: do not LaunchCharacter (that forces Falling and would also override if used with XY/Z override).
		Move->Velocity += DeltaVelocity;
	}
}

UStaticMeshComponent* ACombatantCharacter::AddPart(FName Name, EMarsShape Shape, const FVector& Location, const FRotator& Rotation,
	const FVector& Scale, const FLinearColor& Color, float Glow, USceneComponent* Parent, UMaterialInterface* MaterialOverride)
{
	UStaticMeshComponent* Part = MarsAssets::AddShape(this, Parent ? Parent : BodyRoot.Get(), Name, Shape, Location, Rotation, Scale, Color, Glow, MaterialOverride);
	if (Part)
	{
		Parts.Add(Name, Part);
		if (UMaterialInstanceDynamic* MID = Cast<UMaterialInstanceDynamic>(Part->GetMaterial(0)))
		{
			// Prefer the MID's actual Color (authored instance or just-set param) so hit flash can restore it.
			FLinearColor RestColor = MID->K2_GetVectorParameterValue(TEXT("Color"));
			if (RestColor.A == 0.f && RestColor.R == 0.f && RestColor.G == 0.f && RestColor.B == 0.f)
			{
				RestColor = Color;
			}
			BodyColors.Emplace(MID, RestColor);
		}
	}
	return Part;
}

UStaticMeshComponent* ACombatantCharacter::GetPart(FName Name) const
{
	const TObjectPtr<UStaticMeshComponent>* Found = Parts.Find(Name);
	return Found ? Found->Get() : nullptr;
}

// ------------------------------------------------------------------------------------------------
// State machine
// ------------------------------------------------------------------------------------------------

void ACombatantCharacter::SetCombatState(ECombatantState NewState)
{
	CombatState = NewState;
	switch (NewState)
	{
	case ECombatantState::Entering:   CurrentStateTag = MarsTags::State_Entering; break;
	case ECombatantState::Greeting:   CurrentStateTag = MarsTags::State_Greeting; break;
	case ECombatantState::Ready:      CurrentStateTag = MarsTags::State_Ready; break;
	case ECombatantState::Fighting:   CurrentStateTag = MarsTags::State_Fighting; break;
	case ECombatantState::Dead:       CurrentStateTag = MarsTags::State_Dead; break;
	case ECombatantState::Victorious: CurrentStateTag = MarsTags::State_Victorious; break;
	}
	UE_LOG(LogMars, Verbose, TEXT("%s -> %s"), *GetName(), *CurrentStateTag.ToString());
}

void ACombatantCharacter::LaunchEntrance(const FVector& InArrivalPoint, const FVector& InArenaCenter, int32 InSeed)
{
	ArrivalPoint = InArrivalPoint;
	ArenaCenter = InArenaCenter;
	Stream.Initialize(InSeed);
	SetCombatState(ECombatantState::Entering);

	if (Profile.EntryStyle == EEntryStyle::Run)
	{
		GetCharacterMovement()->SetMovementMode(MOVE_Walking);
	}
	else
	{
		GetCharacterMovement()->SetMovementMode(MOVE_Flying);
	}
}

void ACombatantCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	Age += DeltaSeconds;

	// Undo the white hit flash.
	if (HitFlashTimer > 0.f)
	{
		HitFlashTimer -= DeltaSeconds;
		if (HitFlashTimer <= 0.f)
		{
			for (const TPair<TWeakObjectPtr<UMaterialInstanceDynamic>, FLinearColor>& Pair : BodyColors)
			{
				if (UMaterialInstanceDynamic* MID = Pair.Key.Get())
				{
					MID->SetVectorParameterValue(TEXT("Color"), Pair.Value);
				}
			}
		}
	}

	switch (CombatState)
	{
	case ECombatantState::Entering:
		TickEntering(DeltaSeconds);
		break;
	case ECombatantState::Fighting:
		TickFighting(DeltaSeconds);
		break;
	case ECombatantState::Greeting:
	case ECombatantState::Ready:
		TickHover(DeltaSeconds);
		if (CombatState == ECombatantState::Ready || CombatState == ECombatantState::Greeting)
		{
			const ACombatantCharacter* FaceWho = AddressTarget.Get();
			const FVector Goal = (FaceWho && FaceWho != this) ? FaceWho->GetActorLocation() : ArenaCenter;
			const FVector To = (Goal - GetActorLocation()).GetSafeNormal2D();
			if (!To.IsNearlyZero())
			{
				SetActorRotation(FMath::RInterpTo(GetActorRotation(), To.Rotation(), DeltaSeconds, 4.f));
			}
		}
		break;
	case ECombatantState::Victorious:
		TickHover(DeltaSeconds);
		HopTimer -= DeltaSeconds;
		if (HopTimer <= 0.f && GetCharacterMovement()->IsMovingOnGround())
		{
			Jump();
			HopTimer = 1.6f;
		}
		AddActorWorldRotation(FRotator(0.f, 90.f * DeltaSeconds, 0.f));
		break;
	default:
		break;
	}

	if (CombatState != ECombatantState::Dead && bUsePrimitiveBody)
	{
		AnimateBody(DeltaSeconds);
	}
}

void ACombatantCharacter::TickEntering(float DeltaSeconds)
{
	const FVector Loc = GetActorLocation();
	UCharacterMovementComponent* Move = GetCharacterMovement();
	const UMarsShowSubsystem* Show = GetShow();
	const float GroundZ = Show ? Show->GetGroundZ(ArrivalPoint.X, ArrivalPoint.Y, ArrivalPoint.Z) : ArrivalPoint.Z;

	switch (Profile.EntryStyle)
	{
	case EEntryStyle::Run:
	{
		const FVector To = ArrivalPoint - Loc;
		if (To.Size2D() < 90.f)
		{
			ArriveNow();
			return;
		}
		AddMovementInput(To.GetSafeNormal2D(), 1.f);
		// Low gravity: the Martian bounds across the plain.
		HopTimer -= DeltaSeconds;
		if (HopTimer <= 0.f && Move->IsMovingOnGround() && To.Size2D() > 900.f)
		{
			Jump();
			HopTimer = Stream.FRandRange(1.1f, 1.8f);
		}
		break;
	}
	case EEntryStyle::Fly:
	{
		if (bLandingFromFlight)
		{
			if (Move->IsMovingOnGround())
			{
				ArriveNow();
			}
			return;
		}
		const FVector Goal(ArrivalPoint.X, ArrivalPoint.Y, GroundZ + 450.f);
		const FVector To = Goal - Loc;
		if (To.Size() < 220.f)
		{
			// Cut thrusters and drop the last few metres in Mars gravity.
			bLandingFromFlight = true;
			Move->SetMovementMode(MOVE_Falling);
			return;
		}
		AddMovementInput(To.GetSafeNormal(), 1.f);
		break;
	}
	case EEntryStyle::Hover:
	{
		const FVector Goal(ArrivalPoint.X, ArrivalPoint.Y, GroundZ + Profile.HoverHeight + 95.f);
		const FVector To = Goal - Loc;
		if (To.Size() < 120.f)
		{
			ArriveNow();
			return;
		}
		// Ease in: slow down near the goal so it glides to a stop.
		AddMovementInput(To.GetSafeNormal(), FMath::Clamp(static_cast<float>(To.Size()) / 900.f, 0.25f, 1.f));
		break;
	}
	}
}

void ACombatantCharacter::Landed(const FHitResult& Hit)
{
	Super::Landed(Hit);
	if (BackstepTimer > 0.f)
	{
		BackstepTimer = 0.f; // jump-back is over once we touch down: steering and hops resume
		UE_LOG(LogMars, Log, TEXT("%s: jump-back landed"), *GetName());
	}
	if (Profile.EntryStyle == EEntryStyle::Hover && IsAlive())
	{
		GetCharacterMovement()->SetMovementMode(MOVE_Flying); // Venusians never stay on the ground
		return;
	}
	if (bLandingFromFlight && CombatState == ECombatantState::Entering)
	{
		if (UMarsShowSubsystem* Show = GetShow())
		{
			Show->AddCameraShake(0.25f);
		}
		AMarsHitFlash::Spawn(GetWorld(), GetActorLocation() - FVector(0.f, 0.f, 90.f), FLinearColor(0.6f, 0.3f, 0.15f), 2.5f, 0.6f, EMarsShape::Cylinder);
	}
}

void ACombatantCharacter::ArriveNow()
{
	GetCharacterMovement()->StopMovementImmediately();
	SetCombatState(ECombatantState::Ready);
	if (UMarsShowSubsystem* Show = GetShow())
	{
		Show->NotifyArrived(this);
	}
}

void ACombatantCharacter::ForceArrive()
{
	const UMarsShowSubsystem* Show = GetShow();
	const float GroundZ = Show ? Show->GetGroundZ(ArrivalPoint.X, ArrivalPoint.Y, ArrivalPoint.Z) : ArrivalPoint.Z;
	SetActorLocation(FVector(ArrivalPoint.X, ArrivalPoint.Y, GroundZ + 100.f + Profile.HoverHeight), false, nullptr, ETeleportType::TeleportPhysics);
	GetCharacterMovement()->SetMovementMode(Profile.EntryStyle == EEntryStyle::Hover ? MOVE_Flying : MOVE_Falling);
	ArriveNow();
}

void ACombatantCharacter::TickHover(float DeltaSeconds)
{
	if (Profile.EntryStyle != EEntryStyle::Hover || !GetCharacterMovement()->IsFlying())
	{
		return;
	}
	// Hold altitude with a gentle bob.
	const UMarsShowSubsystem* Show = GetShow();
	const FVector Loc = GetActorLocation();
	const float GroundZ = Show ? Show->GetGroundZ(Loc.X, Loc.Y, Loc.Z - Profile.HoverHeight) : Loc.Z - Profile.HoverHeight;
	const float DesiredZ = GroundZ + Profile.HoverHeight + 95.f + 25.f * FMath::Sin(Age * 1.7f);
	const float Error = DesiredZ - Loc.Z;
	AddMovementInput(FVector::UpVector, FMath::Clamp(Error / 150.f, -1.f, 1.f));
}

// ------------------------------------------------------------------------------------------------
// Dialogue
// ------------------------------------------------------------------------------------------------

float ACombatantCharacter::SpeakLine(FName LineId, ACombatantCharacter* AddressTo, bool bHoldForConversation, bool bFlourish)
{
	AddressTarget = AddressTo;
	if (AddressTo && AddressTo != this)
	{
		const FVector To = (AddressTo->GetActorLocation() - GetActorLocation()).GetSafeNormal2D();
		if (!To.IsNearlyZero())
		{
			SetActorRotation(To.Rotation());
		}
	}

	const bool bHold = bHoldForConversation && IsAlive()
		&& CombatState != ECombatantState::Fighting
		&& CombatState != ECombatantState::Dead
		&& CombatState != ECombatantState::Victorious;

	if (bHold)
	{
		SetCombatState(ECombatantState::Greeting);
		if (AuraLight && !IsPlayerControlled()) // no aura light on the player
		{
			AuraLight->SetIntensity(6000.f);
		}
	}
	if (bFlourish)
	{
		OnGreetingFlourish();
	}

	float Duration = 2.0f;
	FText Spoken = Profile.GreetingLine;
	USoundBase* Voice = nullptr;
	if (const FMarsDialogueLine* Line = MarsDialogue::FindLine(MarsDialogue::SpeakerFromSpecies(Profile.Species), LineId))
	{
		Spoken = Line->Text;
		Voice = MarsVoice::ResolveLine(this, *Line, Duration);
	}
	else
	{
		// Legacy single-file fallback (Profile.RawVoiceFile / VoiceAsset).
		Voice = MarsVoice::ResolveVoice(this, Profile, Duration);
	}

	MarsShowLog(FString::Printf(TEXT("Line %s: %s says \"%s\"%s"), *LineId.ToString(), *Profile.DisplayName.ToString(), *Spoken.ToString(),
		Voice ? TEXT("") : TEXT(" (no audio)")));
	if (Voice)
	{
		UGameplayStatics::SpawnSound2D(this, Voice);
	}

	if (UMarsShowSubsystem* Show = GetShow())
	{
		Show->ShowCaption(Profile.DisplayName, Spoken, Profile.UIColor, Duration + 0.6f);
		Show->AddFloatingText(GetHeadPoint() + FVector(0.f, 0.f, 40.f), Spoken.ToString(), Profile.UIColor, 1.4f, Duration + 0.6f);
		if (Voice)
		{
			Show->NotifyVoiceStarted(Duration);
		}
	}

	const float HoldTime = Duration + 0.35f;
	if (bHold)
	{
		FTimerHandle Handle;
		GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this]()
		{
			if (CombatState == ECombatantState::Greeting)
			{
				if (AuraLight)
				{
					AuraLight->SetIntensity(0.f);
				}
				SetCombatState(ECombatantState::Ready);
			}
		}), HoldTime, false);
	}
	return HoldTime;
}

// ------------------------------------------------------------------------------------------------
// Fighting
// ------------------------------------------------------------------------------------------------

void ACombatantCharacter::StartFighting()
{
	StartFightingAt(nullptr, false, false);
}

void ACombatantCharacter::StartFightingAt(ACombatantCharacter* InitialTarget, bool bPinTarget, bool bReadyToFire)
{
	if (!IsAlive())
	{
		return;
	}
	RecentThreat.Reset();
	ThreatSwitchLockout = 0.f;
	SetCombatState(ECombatantState::Fighting);
	GetCharacterMovement()->bOrientRotationToMovement = false; // we face our target manually
	if (AuraLight)
	{
		AuraLight->SetIntensity(0.f);
	}
	for (int32 i = 0; i < AttackCooldowns.Num(); ++i)
	{
		AttackCooldowns[i] = bReadyToFire ? 0.f : Stream.FRandRange(0.2f, 1.2f);
	}
	if (bReadyToFire)
	{
		GlobalAttackLockout = 0.f;
	}
	if (InitialTarget && InitialTarget->IsAlive() && InitialTarget != this)
	{
		Target = InitialTarget;
		bTargetPinned = bPinTarget;
		RetargetTimer = bPinTarget ? 1000.f : Stream.FRandRange(2.5f, 4.5f);
	}
	else
	{
		bTargetPinned = false;
		Target = nullptr;
		RetargetTimer = 0.f;
	}
	StrafeSign = Stream.FRand() < 0.5f ? -1.f : 1.f;

	if (FindBeamAttack())
	{
		GetWorldTimerManager().SetTimer(BeamTimer, this, &ACombatantCharacter::PollBeam, BeamPollInterval, true);
	}
}

void ACombatantCharacter::ClearTargetPin()
{
	bTargetPinned = false;
	RetargetTimer = 0.f;
}

void ACombatantCharacter::ChooseTarget()
{
	if (bTargetPinned && Target && Target->IsAlive())
	{
		return;
	}
	bTargetPinned = false;

	if (TryChooseThreatTarget())
	{
		return;
	}

	const UMarsShowSubsystem* Show = GetShow();
	if (!Show)
	{
		return;
	}
	ACombatantCharacter* Best = nullptr;
	float BestScore = TNumericLimits<float>::Max();
	for (ACombatantCharacter* Other : Show->GetCombatants(true))
	{
		if (Other == this)
		{
			continue;
		}
		float Score = static_cast<float>(FVector::Dist(Other->GetActorLocation(), GetActorLocation()));
		if (Other == LastAttacker)
		{
			Score -= 700.f; // grudges
		}
		if (Other == Target)
		{
			Score -= 250.f; // some focus
		}
		Score += Stream.FRandRange(0.f, 500.f);
		if (Score < BestScore)
		{
			BestScore = Score;
			Best = Other;
		}
	}
	Target = Best;
	RetargetTimer = Stream.FRandRange(2.5f, 4.5f);
}

void ACombatantCharacter::PollThreat()
{
	DecayThreat();
	ThreatSwitchLockout = FMath::Max(0.f, ThreatSwitchLockout - ThreatPollInterval);
	if (IsPlayerAstronaut() || !IsAlive() || CombatState != ECombatantState::Fighting)
	{
		return;
	}
	// Only drive retargets from this timer when someone has recent damage; otherwise TickFighting
	// keeps the existing 2.5-4.5 s ChooseTarget cadence.
	if (HasRecentThreat())
	{
		ChooseTarget();
	}
}

void ACombatantCharacter::DecayThreat()
{
	const float Factor = FMath::Pow(0.5f, ThreatPollInterval / ThreatHalfLife);
	for (auto It = RecentThreat.CreateIterator(); It; ++It)
	{
		const ACombatantCharacter* Who = It.Key().Get();
		if (!Who || !Who->IsAlive() || Who == this)
		{
			It.RemoveCurrent();
			continue;
		}
		It.Value() *= Factor;
		if (It.Value() < ThreatActiveMin * 0.25f)
		{
			It.RemoveCurrent();
		}
	}
}

void ACombatantCharacter::RecordThreat(ACombatantCharacter* Source, float Amount)
{
	if (!Source || Source == this || Amount <= 0.f)
	{
		return;
	}
	float& Threat = RecentThreat.FindOrAdd(Source);
	Threat += Amount;
}

bool ACombatantCharacter::HasRecentThreat() const
{
	for (const TPair<TWeakObjectPtr<ACombatantCharacter>, float>& Pair : RecentThreat)
	{
		const ACombatantCharacter* Who = Pair.Key.Get();
		if (Who && Who->IsAlive() && Who != this && Pair.Value >= ThreatActiveMin)
		{
			return true;
		}
	}
	return false;
}

float ACombatantCharacter::GetThreatOf(ACombatantCharacter* Who) const
{
	if (!Who)
	{
		return 0.f;
	}
	if (const float* Threat = RecentThreat.Find(Who))
	{
		return *Threat;
	}
	return 0.f;
}

float ACombatantCharacter::ScoreThreatTarget(ACombatantCharacter* Who) const
{
	if (!Who)
	{
		return 0.f;
	}
	const float Dist = FMath::Max(ThreatDistMin, static_cast<float>(FVector::Dist2D(Who->GetActorLocation(), GetActorLocation())));
	const float Proximity = ThreatDistRef / Dist;
	const float Weight = FMath::Clamp(Proximity, ThreatWeightMin, ThreatWeightMax);
	return GetThreatOf(Who) * Weight + Proximity;
}

bool ACombatantCharacter::TryChooseThreatTarget()
{
	if (!HasRecentThreat())
	{
		return false;
	}
	const UMarsShowSubsystem* Show = GetShow();
	if (!Show)
	{
		return false;
	}

	ACombatantCharacter* Best = nullptr;
	float BestScore = -TNumericLimits<float>::Max();
	for (ACombatantCharacter* Other : Show->GetCombatants(true))
	{
		if (Other == this || !Other->IsAlive())
		{
			continue;
		}
		const float Score = ScoreThreatTarget(Other);
		if (Score > BestScore)
		{
			BestScore = Score;
			Best = Other;
		}
	}
	if (!Best)
	{
		return false;
	}

	if (Target == Best)
	{
		RetargetTimer = FMath::Max(RetargetTimer, ThreatPollInterval);
		return true;
	}

	const bool bImmediate = !Target || !Target->IsAlive();
	if (!bImmediate)
	{
		if (ThreatSwitchLockout > 0.f)
		{
			RetargetTimer = FMath::Max(RetargetTimer, ThreatSwitchLockout);
			return true;
		}
		const float CurrentScore = ScoreThreatTarget(Target);
		const float Margin = FMath::Max(CurrentScore * ThreatHysteresisPct, ThreatHysteresisAbs);
		if (BestScore <= CurrentScore + Margin)
		{
			RetargetTimer = FMath::Max(RetargetTimer, ThreatPollInterval);
			return true;
		}
	}

	UE_LOG(LogMars, Log, TEXT("%s: threat retarget %s -> %s (score %.1f, threat %.1f)"),
		*GetName(),
		Target ? *Target->GetName() : TEXT("none"),
		*Best->GetName(),
		BestScore,
		GetThreatOf(Best));
	Target = Best;
	ThreatSwitchLockout = ThreatMinSwitchInterval;
	RetargetTimer = ThreatMinSwitchInterval;
	return true;
}

void ACombatantCharacter::TickFighting(float DeltaSeconds)
{
	// The playable astronaut aims and fires from player input; skip the AI brain.
	if (IsPlayerAstronaut())
	{
		return;
	}

	for (float& Cd : AttackCooldowns)
	{
		Cd -= DeltaSeconds;
	}
	GlobalAttackLockout -= DeltaSeconds;
	RetargetTimer -= DeltaSeconds;
	StrafeTimer -= DeltaSeconds;
	ChargeTimer -= DeltaSeconds;
	HopTimer -= DeltaSeconds;
	BackstepTimer = FMath::Min(BackstepTimer - DeltaSeconds, 2.f); // never longer than one jump, whatever set it
	PulseShoveTimer -= DeltaSeconds;
	PulseHoldTimer -= DeltaSeconds;

	if (!Target || !Target->IsAlive() || RetargetTimer <= 0.f)
	{
		ChooseTarget();
	}
	if (!Target)
	{
		return;
	}

	const FVector MyLoc = GetActorLocation();
	const FVector ToTarget = Target->GetActorLocation() - MyLoc;
	const float Dist = static_cast<float>(ToTarget.Size2D());
	const FVector Dir = ToTarget.GetSafeNormal2D();

	AMarsProjectile* FaceOrb = nullptr;
	if (Profile.bPrioritizeEnemyProjectiles)
	{
		if (AMarsProjectile* Orb = FindPriorityEnemyOrb())
		{
			const float OrbDist = static_cast<float>(FVector::Dist(Orb->GetActorLocation(), MyLoc));
			for (const FCombatantAttack& A : Profile.Attacks)
			{
				if ((A.Kind == EAttackKind::Projectile || A.Kind == EAttackKind::Beam) && OrbDist >= A.MinRange && OrbDist <= A.MaxRange)
				{
					FaceOrb = Orb;
					break;
				}
			}
		}
	}

	// Decide whether to charge in for melee.
	if (!Profile.bHoldStandoff && ChargeTimer <= 0.f && Stream.FRand() < Profile.Aggression * DeltaSeconds)
	{
		ChargeTimer = Stream.FRandRange(1.5f, 2.5f);
	}
	float DesiredRange = Profile.PreferredRange;
	if (ChargeTimer > 0.f)
	{
		for (const FCombatantAttack& A : Profile.Attacks)
		{
			if (A.Kind == EAttackKind::Melee)
			{
				DesiredRange = A.MaxRange * 0.6f;
				break;
			}
		}
	}

	if (StrafeTimer <= 0.f)
	{
		StrafeSign = Stream.FRand() < 0.5f ? -1.f : 1.f;
		StrafeTimer = Stream.FRandRange(1.2f, 2.8f);
	}

	const FVector Right = FVector::CrossProduct(FVector::UpVector, Dir);
	const float Radial = FMath::Clamp((Dist - DesiredRange) / 300.f, -1.f, 1.f);
	FVector Move = Dir * Radial + Right * StrafeSign * 0.7f;

	// No arena leash: combatants can roam anywhere. While a knockback is still carrying us up and away, don't steer:
	// air control (0.55) would otherwise cancel the shove in well under a second and it reads as a little hop.
	const UCharacterMovementComponent* CMC = GetCharacterMovement();
	const bool bKnockedBack = CMC->IsFalling() && CMC->Velocity.Z > 0.f && CMC->Velocity.Size2D() > CMC->MaxWalkSpeed * 1.2f;
	if (!bKnockedBack && BackstepTimer <= 0.f && PulseShoveTimer <= 0.f && PulseHoldTimer <= 0.f && !bFireRecoiling)
	{
		AddMovementInput(Move.GetSafeNormal(), 1.f);
	}

	// Occasional low-gravity hop (dodges projectiles, looks great).
	if (Profile.EntryStyle != EEntryStyle::Hover && HopTimer <= 0.f && BackstepTimer <= 0.f && PulseShoveTimer <= 0.f && GetCharacterMovement()->IsMovingOnGround() && Stream.FRand() < 0.35f * DeltaSeconds * 4.f)
	{
		Jump();
		HopTimer = Stream.FRandRange(1.5f, 3.5f);
	}

	TickHover(DeltaSeconds);

	// Face the priority orb when a ranged attack can reach it, otherwise the character target.
	const FVector Face = FaceOrb ? (FaceOrb->GetActorLocation() - MyLoc).GetSafeNormal2D() : Dir;
	if (!Face.IsNearlyZero())
	{
		SetActorRotation(FMath::RInterpTo(GetActorRotation(), Face.Rotation(), DeltaSeconds, 8.f));
	}

	TryAttack();
}

bool ACombatantCharacter::TryAttack()
{
	if (!Target)
	{
		return false;
	}
	if (GlobalAttackLockout > 0.f)
	{
		// A burst/other lockout must not stop a defensive swat of an orb that is about to hit us (but a swing in flight does).
		if (CanSwatNearbyOrbNow())
		{
			PriorityOrbTarget.Reset();
			if (TryClawSwatOrb())
			{
				return true;
			}
		}
		return false;
	}

	PriorityOrbTarget.Reset();
	if (TryClawSwatOrb())
	{
		return true;
	}
	MaybeLogSwatSkip();
	if (Profile.bPrioritizeEnemyProjectiles)
	{
		if (AMarsProjectile* Orb = FindPriorityEnemyOrb())
		{
			if (TryAttackPriorityOrb(Orb))
			{
				return true;
			}
		}
	}

	const float Dist = static_cast<float>(FVector::Dist(Target->GetActorLocation(), GetActorLocation()));

	// Past the longest continuous beam (X-Bot EyeLaser at 50 m), prefer ready attacks that can still reach (LaserBurst).
	float LongestBeamRange = -1.f;
	for (const FCombatantAttack& A : Profile.Attacks)
	{
		if (A.Kind == EAttackKind::Beam)
		{
			LongestBeamRange = FMath::Max(LongestBeamRange, A.MaxRange);
		}
	}

	float TotalWeight = 0.f;
	TArray<int32, TInlineAllocator<8>> Ready;
	TArray<float, TInlineAllocator<8>> ReadyWeight;
	for (int32 i = 0; i < Profile.Attacks.Num(); ++i)
	{
		const FCombatantAttack& A = Profile.Attacks[i];
		// Beams are continuous (PollBeam) and must not compete with Burst/Punch or trigger the global lockout.
		if (A.Kind != EAttackKind::Beam && AttackCooldowns[i] <= 0.f && Dist >= A.MinRange && Dist <= A.MaxRange)
		{
			float W = A.Weight;
			if (LongestBeamRange >= 0.f && Dist > LongestBeamRange && A.MaxRange > LongestBeamRange)
			{
				W = FMath::Max(W, 1.f) * 100.f;
			}
			Ready.Add(i);
			ReadyWeight.Add(W);
			TotalWeight += W;
		}
	}
	if (Ready.Num() == 0 || TotalWeight <= 0.f)
	{
		return false;
	}

	float Pick = Stream.FRandRange(0.f, TotalWeight);
	int32 Chosen = Ready.Last();
	for (int32 r = 0; r < Ready.Num(); ++r)
	{
		Pick -= ReadyWeight[r];
		if (Pick <= 0.f)
		{
			Chosen = Ready[r];
			break;
		}
	}

	const FCombatantAttack& Attack = Profile.Attacks[Chosen];
	AttackCooldowns[Chosen] = Attack.Cooldown; // exact authored value, no jitter
	GlobalAttackLockout = MinGlobalAttackLockout;
	ExecuteAttack(Attack);
	return true;
}

AMarsProjectile* ACombatantCharacter::FindPriorityEnemyOrb() const
{
	// Only the orb PollDodge marked as an incoming threat we can't dodge (not every orb within 50 m).
	AMarsProjectile* P = UndodgeableThreatOrb.Get();
	if (!P || !IsEnemyDestructibleOrb(P))
	{
		return nullptr;
	}
	return P;
}

bool ACombatantCharacter::IsEnemyDestructibleOrb(const AMarsProjectile* P) const
{
	if (!P || !P->CanBeDamaged())
	{
		return false;
	}
	const ACombatantCharacter* S = P->GetShooter();
	return S != this && !(S && S->GetProfile().Species == Profile.Species);
}

int32 ACombatantCharacter::FindSwatAttackIndex() const
{
	for (int32 i = 0; i < Profile.Attacks.Num(); ++i)
	{
		const FCombatantAttack& A = Profile.Attacks[i];
		if (A.Kind == EAttackKind::Melee && A.bSwatsProjectiles && AttackCooldowns.IsValidIndex(i) && AttackCooldowns[i] <= 0.f)
		{
			return i;
		}
	}
	return INDEX_NONE;
}

AMarsProjectile* ACombatantCharacter::FindOrbInMeleeReach(const FCombatantAttack& Attack, bool bInFrontOnly) const
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return nullptr;
	}
	const float Reach = GetSwatHitReach(Attack);
	const FVector Here = GetActorLocation();
	const FVector Fwd = GetActorForwardVector().GetSafeNormal2D();
	AMarsProjectile* Best = nullptr;
	float BestSurface = Reach;
	for (TActorIterator<AMarsProjectile> It(World); It; ++It)
	{
		AMarsProjectile* P = *It;
		if (!IsEnemyDestructibleOrb(P))
		{
			continue;
		}
		const FVector Delta = P->GetActorLocation() - Here;
		if (bInFrontOnly && FVector::DotProduct(Delta.GetSafeNormal2D(), Fwd) < 0.5f)
		{
			continue;
		}
		const float Surface = static_cast<float>(Delta.Size()) - P->GetCollisionRadius();
		if (Surface <= BestSurface)
		{
			BestSurface = Surface;
			Best = P;
		}
	}
	return Best;
}

AMarsProjectile* ACombatantCharacter::FindSwattableOrb(const FCombatantAttack& Attack) const
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return nullptr;
	}
	AMarsProjectile* Best = nullptr;
	// Range is decided by CanInterceptSwat (predicted position after wind-up + lunge). The old cut-off at MaxRange meant the swat
	// only started when the orb was already ~at reach, i.e. too late for a 1000-2000 cm/s orb (it hit its owner during the wind-up).
	float BestSurface = 1.0e9f;
	for (TActorIterator<AMarsProjectile> It(World); It; ++It)
	{
		AMarsProjectile* P = *It;
		if (!IsEnemyDestructibleOrb(P))
		{
			continue;
		}
		if (Attack.bSwatsOnlyThreatening)
		{
			float TClosest = 0.f;
			FVector Miss = FVector::ZeroVector;
			// 2 s horizon so a slow-approaching orb still counts (the 0.7 s shoot/dodge test can miss those).
			if (!IsProjectileThreatening(P, TClosest, Miss) && !IsProjectileOnHitCourse(P, TClosest, Miss, 2.0f))
			{
				continue; // drifting nearby, not on a hit course
			}
		}
		if (!CanInterceptSwat(P, Attack))
		{
			continue;
		}
		const float Surface = static_cast<float>(FVector::Dist(P->GetActorLocation(), GetActorLocation())) - P->GetCollisionRadius();
		if (Surface <= BestSurface)
		{
			BestSurface = Surface;
			Best = P;
		}
	}
	return Best;
}

float ACombatantCharacter::GetSwatHitReach(const FCombatantAttack& Attack) const
{
	return Attack.MaxRange + FMath::Min(Attack.MaxRange * 0.4f, 100.f);
}

bool ACombatantCharacter::CanInterceptSwat(const AMarsProjectile* P, const FCombatantAttack& Attack) const
{
	if (!P)
	{
		return false;
	}
	const float Radius = P->GetCollisionRadius();
	const FVector Me = GetActorLocation();
	const FVector Orb = P->GetActorLocation();
	const float Reach = GetSwatHitReach(Attack);
	const float SurfaceNow = static_cast<float>(FVector::Dist(Orb, Me)) - Radius;
	if (SurfaceNow <= Reach)
	{
		return true;
	}
	// Lunge to meet it: after WindUp we have closed MeleeLungeSpeed * WindUp, and the orb has flown at current velocity.
	const float WindUp = FMath::Max(0.f, Attack.WindUp);
	const FVector OrbFuture = Orb + P->GetVelocity() * WindUp;
	const FVector Dir = (OrbFuture - Me).GetSafeNormal2D();
	const FVector MeFuture = Me + Dir * (MeleeLungeSpeed * WindUp);
	const float SurfaceThen = static_cast<float>(FVector::Dist(OrbFuture, MeFuture)) - Radius;
	return SurfaceThen <= Reach;
}

void ACombatantCharacter::MaybeLogSwatSkip()
{
	UWorld* World = GetWorld();
	if (!World || World->GetTimeSeconds() < LastSwatSkipLogTime + 0.5f)
	{
		return;
	}
	int32 Idx = INDEX_NONE;
	for (int32 i = 0; i < Profile.Attacks.Num(); ++i)
	{
		if (Profile.Attacks[i].Kind == EAttackKind::Melee && Profile.Attacks[i].bSwatsProjectiles)
		{
			Idx = i;
			break;
		}
	}
	if (Idx < 0)
	{
		return;
	}
	const FCombatantAttack& Attack = Profile.Attacks[Idx];
	AMarsProjectile* Best = nullptr;
	float BestSurface = 2500.f;
	for (TActorIterator<AMarsProjectile> It(World); It; ++It)
	{
		AMarsProjectile* P = *It;
		if (!IsEnemyDestructibleOrb(P))
		{
			continue;
		}
		const float Surface = static_cast<float>(FVector::Dist(P->GetActorLocation(), GetActorLocation())) - P->GetCollisionRadius();
		if (Surface <= BestSurface)
		{
			BestSurface = Surface;
			Best = P;
		}
	}
	if (!Best)
	{
		return;
	}
	LastSwatSkipLogTime = World->GetTimeSeconds();
	float TClosest = 0.f;
	FVector Miss = FVector::ZeroVector;
	const bool bThreat = IsProjectileThreatening(Best, TClosest, Miss) || IsProjectileOnHitCourse(Best, TClosest, Miss, 2.0f);
	const bool bIntercept = CanInterceptSwat(Best, Attack);
	const float WindUp = FMath::Max(0.f, Attack.WindUp);
	const FVector PredOrb = Best->GetActorLocation() + Best->GetVelocity() * WindUp;
	const FVector PredMe = GetActorLocation() + (Best->GetActorLocation() - GetActorLocation()).GetSafeNormal2D() * (MeleeLungeSpeed * WindUp);
	const float PredSurface = static_cast<float>(FVector::Dist(PredOrb, PredMe)) - Best->GetCollisionRadius();
	const TCHAR* Why = TEXT("ready (should fire this tick)");
	if (GetWorld() && GetWorld()->GetTimeSeconds() < MeleeBusyUntil)
	{
		Why = TEXT("swing in progress");
	}
	else if (AttackCooldowns.IsValidIndex(Idx) && AttackCooldowns[Idx] > 0.f)
	{
		Why = TEXT("cooldown");
	}
	else if (!bThreat)
	{
		Why = TEXT("not threatening");
	}
	else if (!bIntercept)
	{
		Why = TEXT("out of intercept range");
	}
	UE_LOG(LogTemp, Log, TEXT("%s: swat skip %s: %s (orb %s, surface %.0f, reach %.0f, pred %.0f, speed %.0f, threat %d, lockout %.2f, cd %.2f)"),
		*GetName(), *Attack.Name.ToString(), Why, *Best->GetName(), BestSurface, GetSwatHitReach(Attack), PredSurface,
		static_cast<float>(Best->GetVelocity().Size()), bThreat ? 1 : 0, GlobalAttackLockout,
		AttackCooldowns.IsValidIndex(Idx) ? AttackCooldowns[Idx] : 0.f);
}

bool ACombatantCharacter::CanSwatNearbyOrbNow() const
{
	if (!IsAlive() || !GetWorld() || GetWorld()->GetTimeSeconds() < MeleeBusyUntil)
	{
		return false;
	}
	const int32 Idx = FindSwatAttackIndex();
	if (Idx < 0)
	{
		return false;
	}
	return FindSwattableOrb(Profile.Attacks[Idx]) != nullptr;
}

bool ACombatantCharacter::TryClawSwatOrb()
{
	const int32 Idx = FindSwatAttackIndex();
	if (Idx < 0)
	{
		return false;
	}
	const FCombatantAttack& Attack = Profile.Attacks[Idx];
	AMarsProjectile* Orb = FindSwattableOrb(Attack);
	if (!Orb)
	{
		return false;
	}
	PriorityOrbTarget = Orb;
	AttackCooldowns[Idx] = Attack.Cooldown; // exact authored value, no jitter
	GlobalAttackLockout = MinGlobalAttackLockout;
	const float Surface = static_cast<float>(FVector::Dist(Orb->GetActorLocation(), GetActorLocation())) - Orb->GetCollisionRadius();
	UE_LOG(LogTemp, Log, TEXT("%s: swat attempt %s at %s (surface %.0f cm, reach %.0f)"),
		*GetName(), *Attack.Name.ToString(), *Orb->GetName(), Surface, GetSwatHitReach(Attack));
	ExecuteAttack(Attack);
	return true;
}

bool ACombatantCharacter::CanAttemptDodgeNow() const
{
	if (Profile.DodgeChance <= 0.f || bDashing || BackstepTimer > 0.f)
	{
		return false;
	}
	const UWorld* World = GetWorld();
	if (!World || World->GetTimeSeconds() < NextDodgeTime)
	{
		return false;
	}
	const UCharacterMovementComponent* CMC = GetCharacterMovement();
	return CMC && (CMC->IsMovingOnGround() || CMC->IsFlying());
}

bool ACombatantCharacter::IsProjectileOnHitCourse(const AMarsProjectile* P, float& OutTClosest, FVector& OutMiss, float HorizonSeconds) const
{
	OutTClosest = 0.f;
	OutMiss = FVector::ZeroVector;
	if (!P)
	{
		return false;
	}
	const FVector Me = GetActorLocation();
	const FVector Delta = Me - P->GetActorLocation();
	const FVector V = P->GetVelocity();
	const float Speed2 = static_cast<float>(V.SizeSquared());
	constexpr float ThreatRadius = 160.f;
	if (Speed2 < 2500.f)
	{
		return false;
	}
	const float TClosest = static_cast<float>(FVector::DotProduct(Delta, V)) / Speed2;
	if (TClosest > 0.f && TClosest <= HorizonSeconds)
	{
		const FVector Miss = Me - (P->GetActorLocation() + V * TClosest);
		if (Miss.Size() <= ThreatRadius)
		{
			OutTClosest = TClosest;
			OutMiss = Miss;
			return true;
		}
	}
	return false;
}

bool ACombatantCharacter::IsProjectileThreatening(const AMarsProjectile* P, float& OutTClosest, FVector& OutMiss) const
{
	if (IsProjectileOnHitCourse(P, OutTClosest, OutMiss, 0.7f))
	{
		return true;
	}
	if (!P)
	{
		return false;
	}
	const FVector Me = GetActorLocation();
	const FVector Delta = Me - P->GetActorLocation();
	const FVector V = P->GetVelocity();
	const float Speed2 = static_cast<float>(V.SizeSquared());

	// Homing on us and closing, within the priority scan range.
	if (P->IsHomingOn(this) && FVector::DotProduct(V, Delta) > 0.f)
	{
		const float Dist = static_cast<float>(Delta.Size());
		if (Dist <= Profile.EnemyProjectilePriorityRange)
		{
			const float Speed = FMath::Sqrt(FMath::Max(Speed2, 1.f));
			OutTClosest = Dist / Speed;
			OutMiss = FVector::ZeroVector;
			return true;
		}
	}
	return false;
}

bool ACombatantCharacter::WouldDodgeClear(const AMarsProjectile* P, float TClosest, const FVector& Miss) const
{
	if (!P || Profile.DodgeChance <= 0.f)
	{
		return false;
	}
	const FVector Me = GetActorLocation();
	const FVector V = P->GetVelocity();
	const FVector Closest = P->GetActorLocation() + V * TClosest;
	constexpr float ThreatRadius = 160.f;
	FVector Side = FVector::CrossProduct(V.GetSafeNormal(), FVector::UpVector).GetSafeNormal2D();
	if (Side.IsNearlyZero())
	{
		Side = GetActorRightVector();
	}
	const float SideDot = static_cast<float>(FVector::DotProduct(Side, Miss));
	if (!Miss.IsNearlyZero() && SideDot < 0.f)
	{
		Side = -Side;
	}
	const float DashCm = Profile.DodgeDashDistance > 0.f ? Profile.DodgeDashDistance : FMath::Max(200.f, Profile.DodgeSpeed * 0.2f);
	auto Score = [Me, Closest, DashCm](const FVector& D)
	{
		return D.IsNearlyZero() ? 0.f : static_cast<float>((Me + D * DashCm - Closest).Size2D());
	};
	float Best = Score(Side);
	Best = FMath::Max(Best, Score(-Side));
	if (Profile.DodgeDashDistance > 0.f)
	{
		Best = FMath::Max(Best, Score((-V).GetSafeNormal2D()));
	}
	return Best > ThreatRadius;
}

bool ACombatantCharacter::TryAttackPriorityOrb(AMarsProjectile* Orb)
{
	if (!Orb || !Orb->CanBeDamaged())
	{
		return false;
	}
	const float Dist = static_cast<float>(FVector::Dist(Orb->GetActorLocation(), GetActorLocation()));
	float TotalWeight = 0.f;
	TArray<int32, TInlineAllocator<8>> Ready;
	for (int32 i = 0; i < Profile.Attacks.Num(); ++i)
	{
		const FCombatantAttack& A = Profile.Attacks[i];
		if (A.Kind == EAttackKind::Projectile && AttackCooldowns[i] <= 0.f && Dist >= A.MinRange && Dist <= A.MaxRange)
		{
			Ready.Add(i);
			TotalWeight += A.Weight;
		}
	}
	if (Ready.Num() == 0 || TotalWeight <= 0.f)
	{
		return false;
	}

	float Pick = Stream.FRandRange(0.f, TotalWeight);
	int32 Chosen = Ready.Last();
	for (int32 Index : Ready)
	{
		Pick -= Profile.Attacks[Index].Weight;
		if (Pick <= 0.f)
		{
			Chosen = Index;
			break;
		}
	}

	PriorityOrbTarget = Orb;
	const FCombatantAttack& Attack = Profile.Attacks[Chosen];
	AttackCooldowns[Chosen] = Attack.Cooldown; // exact authored value, no jitter
	GlobalAttackLockout = MinGlobalAttackLockout;
	ExecuteAttack(Attack);
	return true;
}

void ACombatantCharacter::ExecuteAttack(const FCombatantAttack& Attack)
{
	AMarsProjectile* Orb = PriorityOrbTarget.Get();
	if (Orb && !Orb->CanBeDamaged())
	{
		Orb = nullptr;
		PriorityOrbTarget.Reset();
	}
	if (Attack.Kind == EAttackKind::Projectile && Attack.bExplodes && BackstepTimer <= 0.f && (Orb || Target))
	{
		// Explosive shots (the Martian's fireballs, which hurt the shooter too): a real low-gravity jump straight back
		// from the target, then fire from the air. 240 cm/s up peaks ~0.8 m and lasts ~1.3 s in Mars gravity; 260 cm/s
		// back covers 2 m in ~0.8 s, so the shot (released by a 0.1 s timer at 2 m or 0.8 s) still goes off mid-air.
		// Follow-up shots while still in the air (BackstepTimer > 0) skip this and fire immediately so aiming stays live;
		// the weapon cooldown sets the pace, not a jump-back attack lockout.
		if (UMarsShowSubsystem* Show = GetShow())
		{
			Show->NotifyFirstShot();
		}
		const FVector From = Orb ? Orb->GetActorLocation() : Target->GetActorLocation();
		const FVector Away = (GetActorLocation() - From).GetSafeNormal2D();
		KickVelocity(Away * 260.f + FVector(0.f, 0.f, 240.f), true, true);
		BackstepTimer = 1.4f; // whole airtime (~1.3 s): no steering or hops fighting the jump; Landed clears it

		ExplosiveShotVictim = Target;
		ExplosiveShotOrb = Orb;
		ExplosiveShotAttack = Attack; // by value: never a reference into Profile.Attacks
		ExplosiveShotStart = GetActorLocation();
		ExplosiveShotElapsed = 0.f;
		GetWorldTimerManager().SetTimer(ExplosiveShotTimer, this, &ACombatantCharacter::PollExplosiveShot, 0.1f, true);
		UE_LOG(LogMars, Log, TEXT("%s: jump-back before %s at %s"), *GetName(), *Attack.Name.ToString(),
			Orb ? *Orb->GetName() : *Target->GetName());
		return;
	}

	OnAttackFired(Attack);
	if (UMarsShowSubsystem* Show = GetShow())
	{
		Show->NotifyFirstShot();
	}
	if (UWorld* World = GetWorld())
	{
		const float Now = World->GetTimeSeconds();
		if (Attack.Kind == EAttackKind::Melee)
		{
			DiscreteAttackUntil = Now + FMath::Max(0.2f, Attack.WindUp) + 0.25f; // beam pause; not the attack-rate gate
			MeleeBusyUntil = Now + Attack.WindUp; // 0 when there is no wind-up (cooldown + MinGlobalAttackLockout 0.1 s set the pace)
			GlobalAttackLockout = FMath::Max(GlobalAttackLockout, Attack.WindUp); // don't start another attack mid-swing
		}
		else if (Attack.Kind == EAttackKind::Projectile)
		{
			const int32 Count = FMath::Max(1, Attack.ProjectileCount);
			DiscreteAttackUntil = Now + 0.12f * static_cast<float>(Count - 1) + 0.1f;
			GlobalAttackLockout = FMath::Max(GlobalAttackLockout, 0.12f * static_cast<float>(Count - 1)); // don't stack mid-burst
		}
		else if (Attack.Kind == EAttackKind::Pulse)
		{
			DiscreteAttackUntil = Now + FMath::Max(0.2f, Attack.WindUp) + 0.15f;
			GlobalAttackLockout = FMath::Max(GlobalAttackLockout, Attack.WindUp); // don't start another attack during the charge
		}
	}
	switch (Attack.Kind)
	{
	case EAttackKind::Melee:      ExecuteMelee(Attack, Target); break;
	case EAttackKind::Projectile: ExecuteProjectile(Attack, Target); break;
	case EAttackKind::Pulse:      ExecutePulse(Attack); break;
	case EAttackKind::Beam:      break; // continuous: PollBeam, not a one-shot
	}
}

bool ACombatantCharacter::ApplySwatHit(AMarsProjectile* P, const FCombatantAttack& Attack)
{
	if (!P || !P->CanBeDamaged())
	{
		return false;
	}
	const float Surface = static_cast<float>(FVector::Dist(P->GetActorLocation(), GetActorLocation())) - P->GetCollisionRadius();
	FVector Away = (P->GetActorLocation() - GetActorLocation()).GetSafeNormal2D();
	if (IsPlayerControlled())
	{
		const FVector Facing = GetActorForwardVector().GetSafeNormal2D();
		if (!Facing.IsNearlyZero())
		{
			Away = Facing; // player aims the swing: push along facing, not just radially away
		}
	}
	const float Speed = (Attack.SwatSpeed > 0.f) ? Attack.SwatSpeed : Attack.Knockback;
	const float Suspend = (Attack.SwatHomingSuspend > 0.f) ? Attack.SwatHomingSuspend : 0.5f;
	if (Speed > 0.f)
	{
		// Knock it away BEFORE damage: ClawSlam (42) often finishes an orb already hit by AcidSpit (25),
		// and popping at 0 HP used to skip the swat so the "SWAT" text showed with no knockback.
		P->ApplySwat(Away * Speed + FVector(0.f, 0.f, Speed * 0.1f), Suspend);
	}
	// Don't pop if this blow kills it — the orb flies on the swat velocity and fades (below).
	P->ReceiveProjectileDamage(Attack.Damage, this, Attack.DamageType, P->GetActorLocation(), true, false);
	P->ShortenLifeAfterSwat(2.5f, 2.5f, 0.5f);
	const FVector At = P->GetActorLocation();
	AMarsHitFlash::Spawn(GetWorld(), At, GetProfile().UIColor, 1.8f, 0.35f, EMarsShape::Sphere);
	MarsSfx::PlayFireSound(this, MarsSfx::AstronautRifleButt, At);
	if (UMarsShowSubsystem* Show = GetShow())
	{
		Show->AddFloatingText(At + FVector(0.f, 0.f, 40.f), TEXT("SWAT"), GetProfile().UIColor, 1.8f, 1.2f);
	}
	UE_LOG(LogTemp, Log, TEXT("%s: swat HIT %s on %s (surface %.0f cm, dmg %.0f, push %.0f cm/s, suspend %.2f s, hp left %.0f)"),
		*GetName(), *Attack.Name.ToString(), *P->GetName(), Surface, Attack.Damage, Speed, Suspend, P->GetProjectileHP());
	return true;
}

void ACombatantCharacter::PollMeleeSwat()
{
	UWorld* World = GetWorld();
	const float Now = World ? World->GetTimeSeconds() : 0.f;
	AMarsProjectile* O = MeleeSwatOrb.Get();
	auto Finish = [this]()
	{
		GetWorldTimerManager().ClearTimer(MeleeSwatTimer);
		MeleeSwatOrb.Reset();
		MeleeSwatVictim.Reset();
	};
	if (!World || !IsValid(this) || !IsAlive())
	{
		Finish();
		return;
	}
	if (!O || !O->CanBeDamaged())
	{
		UE_LOG(LogTemp, Log, TEXT("%s: swat %s ended: orb gone before contact (%.2f s after start)"),
			*GetName(), *MeleeSwatAttack.Name.ToString(), Now - MeleeSwatStart);
		if (ACombatantCharacter* V = MeleeSwatVictim.Get())
		{
			const float ReachGone = GetSwatHitReach(MeleeSwatAttack);
			if (V->IsAlive() && static_cast<float>(FVector::Dist(V->GetActorLocation(), GetActorLocation())) <= ReachGone)
			{
				const FVector Push = (V->GetActorLocation() - GetActorLocation()).GetSafeNormal2D() * MeleeSwatAttack.Knockback
					+ FVector(0.f, 0.f, MeleeSwatAttack.Knockback * 0.25f);
				const FVector HitAt = (GetActorLocation() + V->GetActorLocation()) * 0.5f + FVector(0.f, 0.f, 30.f);
				V->ReceiveMarsDamage(MeleeSwatAttack.Damage, this, MeleeSwatAttack.DamageType, HitAt, Push);
			}
		}
		Finish();
		return;
	}
	const float Reach = GetSwatHitReach(MeleeSwatAttack);
	const float Surface = static_cast<float>(FVector::Dist(O->GetActorLocation(), GetActorLocation())) - O->GetCollisionRadius();

	auto TryHitVictim = [this, Reach]()
	{
		if (ACombatantCharacter* V = MeleeSwatVictim.Get())
		{
			if (V->IsAlive() && static_cast<float>(FVector::Dist(V->GetActorLocation(), GetActorLocation())) <= Reach)
			{
				const FVector Push = (V->GetActorLocation() - GetActorLocation()).GetSafeNormal2D() * MeleeSwatAttack.Knockback
					+ FVector(0.f, 0.f, MeleeSwatAttack.Knockback * 0.25f);
				const FVector HitAt = (GetActorLocation() + V->GetActorLocation()) * 0.5f + FVector(0.f, 0.f, 30.f);
				V->ReceiveMarsDamage(MeleeSwatAttack.Damage, this, MeleeSwatAttack.DamageType, HitAt, Push);
			}
		}
	};

	if (Surface <= Reach)
	{
		ApplySwatHit(O, MeleeSwatAttack);
		// Anything else hostile already inside reach gets knocked away in the same swing.
		TArray<AMarsProjectile*> Others;
		for (TActorIterator<AMarsProjectile> It(World); It; ++It)
		{
			if (*It && *It != O && IsEnemyDestructibleOrb(*It))
			{
				const float S2 = static_cast<float>(FVector::Dist(It->GetActorLocation(), GetActorLocation())) - It->GetCollisionRadius();
				if (S2 <= Reach)
				{
					Others.Add(*It);
				}
			}
		}
		for (AMarsProjectile* Other : Others)
		{
			ApplySwatHit(Other, MeleeSwatAttack);
		}
		TryHitVictim();
		Finish();
		return;
	}
	if (Now >= MeleeSwatEnd)
	{
		UE_LOG(LogTemp, Log, TEXT("%s: swat MISS %s (orb %s never entered reach: surface %.0f cm, reach %.0f, speed %.0f)"),
			*GetName(), *MeleeSwatAttack.Name.ToString(), *O->GetName(), Surface, Reach, static_cast<float>(O->GetVelocity().Size()));
		TryHitVictim();
		Finish();
	}
}

void ACombatantCharacter::ExecuteMelee(const FCombatantAttack& Attack, ACombatantCharacter* Victim, AMarsProjectile* SwatOrb)
{
	if (!SwatOrb)
	{
		SwatOrb = PriorityOrbTarget.Get();
	}
	if (SwatOrb && !SwatOrb->CanBeDamaged())
	{
		SwatOrb = nullptr;
	}
	PriorityOrbTarget = SwatOrb;
	if (!Victim && !SwatOrb)
	{
		return;
	}

	// Lunge at the orb if this is a swat, otherwise at the character. The hit resolves immediately when WindUp is 0.
	const FVector AimLoc = SwatOrb ? SwatOrb->GetActorLocation() : Victim->GetActorLocation();
	const FVector Dir = (AimLoc - GetActorLocation()).GetSafeNormal2D();
	KickVelocity(Dir * MeleeLungeSpeed + FVector(0.f, 0.f, 80.f), true, false);

	if (SwatOrb && Attack.bSwatsProjectiles)
	{
		// Defensive swat: drop any queued burst shots, then poll (timer, no Tick) and land the hit as soon as the orb is in reach.
		++BurstSerial;
		const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
		MeleeSwatAttack = Attack;
		MeleeSwatOrb = SwatOrb;
		MeleeSwatVictim = Victim;
		MeleeSwatStart = Now;
		MeleeSwatEnd = Now + FMath::Max(0.05f, Attack.WindUp) + 0.25f;
		GetWorldTimerManager().SetTimer(MeleeSwatTimer, this, &ACombatantCharacter::PollMeleeSwat, 0.02f, true);
		if (Attack.WindUp <= 0.f)
		{
			PollMeleeSwat(); // WindUp 0: resolve this frame if the orb is already in reach (timer is a 0.02 s fallback)
		}
		return;
	}

	TWeakObjectPtr<ACombatantCharacter> WeakVictim(Victim);
	TWeakObjectPtr<AMarsProjectile> WeakOrb(SwatOrb);
	const FCombatantAttack AttackCopy = Attack;
	FTimerHandle Handle;
	auto ResolveMelee = FTimerDelegate::CreateWeakLambda(this, [this, WeakVictim, WeakOrb, AttackCopy]()
	{
		if (!IsAlive())
		{
			return;
		}
		const float Reach = GetSwatHitReach(AttackCopy); // ClawSlam 200->280, RocketPunch 300->400
		AMarsProjectile* O = WeakOrb.Get();
		ACombatantCharacter* V = WeakVictim.Get();
		bool bHitSomething = false;

		auto TryHitOrb = [this, &AttackCopy, Reach, &bHitSomething](AMarsProjectile* P)
		{
			if (!P || !P->CanBeDamaged())
			{
				return;
			}
			const float Surface = static_cast<float>(FVector::Dist(P->GetActorLocation(), GetActorLocation())) - P->GetCollisionRadius();
			if (Surface > Reach)
			{
				return;
			}
			if (AttackCopy.bSwatsProjectiles)
			{
				ApplySwatHit(P, AttackCopy);
			}
			else
			{
				P->ReceiveProjectileDamage(AttackCopy.Damage, this, AttackCopy.DamageType, P->GetActorLocation());
			}
			bHitSomething = true;
		};

		TryHitOrb(O);
		if (UWorld* World = GetWorld())
		{
			for (TActorIterator<AMarsProjectile> It(World); It; ++It)
			{
				if (*It && *It != O)
				{
					TryHitOrb(*It);
				}
			}
		}
		if (AttackCopy.bSwatsProjectiles && O && !bHitSomething)
		{
			const float Left = O->CanBeDamaged()
				? (static_cast<float>(FVector::Dist(O->GetActorLocation(), GetActorLocation())) - O->GetCollisionRadius())
				: -1.f;
			UE_LOG(LogTemp, Log, TEXT("%s: swat MISS %s (orb %s, surface %.0f cm, reach %.0f)"),
				*GetName(), *AttackCopy.Name.ToString(), *O->GetName(), Left, Reach);
		}

		if (V && V->IsAlive())
		{
			const float D = static_cast<float>(FVector::Dist(V->GetActorLocation(), GetActorLocation()));
			if (D <= Reach)
			{
				const FVector Push = (V->GetActorLocation() - GetActorLocation()).GetSafeNormal2D() * AttackCopy.Knockback + FVector(0.f, 0.f, AttackCopy.Knockback * 0.25f);
				const FVector HitAt = (GetActorLocation() + V->GetActorLocation()) * 0.5f + FVector(0.f, 0.f, 30.f);
				V->ReceiveMarsDamage(AttackCopy.Damage, this, AttackCopy.DamageType, HitAt, Push);
				bHitSomething = true;
			}
		}

		if (!bHitSomething)
		{
			if (UMarsShowSubsystem* Show = GetShow())
			{
				const FVector MissAt = (O ? O->GetActorLocation() : (V ? V->GetHeadPoint() : GetActorLocation()));
				Show->AddFloatingText(MissAt, TEXT("miss"), FLinearColor(0.8f, 0.8f, 0.8f), 0.9f, 0.8f);
			}
		}
	});
	if (Attack.WindUp <= 0.f)
	{
		ResolveMelee.Execute();
	}
	else
	{
		GetWorldTimerManager().SetTimer(Handle, ResolveMelee, Attack.WindUp, false);
	}
}

void ACombatantCharacter::PollExplosiveShot()
{
	ExplosiveShotElapsed += 0.1f;
	AMarsProjectile* Orb = ExplosiveShotOrb.Get();
	if (Orb && !Orb->CanBeDamaged())
	{
		Orb = nullptr;
		ExplosiveShotOrb.Reset();
	}
	ACombatantCharacter* V = ExplosiveShotVictim.Get();
	if (!IsValid(this) || !IsAlive() || CombatState != ECombatantState::Fighting || (!Orb && (!IsValid(V) || !V->IsAlive())))
	{
		GetWorldTimerManager().ClearTimer(ExplosiveShotTimer); // died, fight over, or the target is gone: no shot
		ExplosiveShotVictim.Reset();
		ExplosiveShotOrb.Reset();
		UE_LOG(LogMars, Log, TEXT("%s: jump-back shot cancelled"), *GetName());
		return;
	}
	if (FVector::Dist2D(GetActorLocation(), ExplosiveShotStart) < 200.f && ExplosiveShotElapsed < 0.8f)
	{
		return; // still jumping back
	}
	GetWorldTimerManager().ClearTimer(ExplosiveShotTimer); // safe: member-function delegate, nothing captured
	ExplosiveShotVictim.Reset();
	PriorityOrbTarget = Orb;
	ExplosiveShotOrb.Reset();
	const FCombatantAttack Attack = ExplosiveShotAttack;
	UE_LOG(LogMars, Log, TEXT("%s: jump-back fired %s after %.1fs (%.0f cm back)"), *GetName(), *Attack.Name.ToString(), ExplosiveShotElapsed,
		FVector::Dist2D(GetActorLocation(), ExplosiveShotStart));
	OnAttackFired(Attack);
	ExecuteProjectile(Attack, V); // aims from where we are now, at the orb (if set) or the character
}

void ACombatantCharacter::PollDodge()
{
	DodgeSeen.RemoveAll([](const TWeakObjectPtr<AActor>& P) { return !P.IsValid(); });
	UndodgeableThreatOrb.Reset();
	UWorld* World = GetWorld();
	if (!World || CombatState != ECombatantState::Fighting || !IsAlive() || IsPlayerControlled())
	{
		return;
	}

	const float Now = World->GetTimeSeconds();
	const bool bHoldForSwat = CanSwatNearbyOrbNow();
	const bool bCanAttempt = !bHoldForSwat && CanAttemptDodgeNow();
	AMarsProjectile* BestShoot = nullptr;
	float BestShootT = TNumericLimits<float>::Max();

	for (TActorIterator<AMarsProjectile> It(World); It; ++It)
	{
		AMarsProjectile* P = *It;
		if (!P || P->GetShooter() == this)
		{
			continue;
		}
		float TClosest = 0.f;
		FVector Miss = FVector::ZeroVector;
		if (!IsProjectileThreatening(P, TClosest, Miss))
		{
			continue;
		}

		if (IsEnemyDestructibleOrb(P))
		{
			if (bHoldForSwat)
			{
				const int32 SwatIdx = FindSwatAttackIndex();
				if (SwatIdx >= 0 && CanInterceptSwat(P, Profile.Attacks[SwatIdx]))
				{
					continue; // we can lunge-swat this orb; don't dodge or shoot it
				}
			}
			const bool bWouldClear = WouldDodgeClear(P, TClosest, Miss);
			const bool bAlreadySeen = DodgeSeen.Contains(P);
			if (bCanAttempt && bWouldClear && !bAlreadySeen)
			{
				DodgeSeen.Add(P);
				if (Stream.FRand() < Profile.DodgeChance)
				{
					const FVector V = P->GetVelocity();
					FVector Side = FVector::CrossProduct(V.GetSafeNormal(), FVector::UpVector).GetSafeNormal2D();
					if (Side.IsNearlyZero())
					{
						Side = GetActorRightVector();
					}
					const float SideDot = static_cast<float>(FVector::DotProduct(Side, Miss));
					if (FMath::Abs(SideDot) < 20.f ? Stream.FRand() < 0.5f : SideDot < 0.f)
					{
						Side = -Side;
					}
					if (Profile.DodgeDashDistance > 0.f)
					{
						const FVector Me = GetActorLocation();
						const FVector Back = (-V).GetSafeNormal2D();
						const FVector Closest = P->GetActorLocation() + V * TClosest;
						const float DashCm = Profile.DodgeDashDistance;
						auto Score = [Me, Closest, DashCm](const FVector& D)
						{
							return D.IsNearlyZero() ? 0.f : static_cast<float>((Me + D * DashCm - Closest).Size2D());
						};
						FVector DashDir = Side;
						float Best = Score(Side);
						const float Left = Score(-Side);
						if (Left > Best)
						{
							DashDir = -Side;
							Best = Left;
						}
						if (Score(Back) > Best)
						{
							DashDir = Back;
						}
						StartDash(DashDir);
					}
					else
					{
						KickVelocity(Side * Profile.DodgeSpeed + FVector(0.f, 0.f, Profile.DodgeHop), true, false);
					}
					NextDodgeTime = Now + Profile.DodgeCooldown;
					UE_LOG(LogMars, Log, TEXT("%s: dodged %s from %s (%.2fs out)"), *GetName(), *P->GetName(),
						P->GetShooter() ? *P->GetShooter()->GetName() : TEXT("?"), TClosest);
					UndodgeableThreatOrb.Reset();
					return;
				}
				// Dodge roll failed: shoot this orb.
			}
			// Can't dodge (no ability, cooldown, mid-dash, airborne, backstep, wouldn't clear, or roll failed / already used).
			if (TClosest < BestShootT)
			{
				BestShootT = TClosest;
				BestShoot = P;
			}
			continue;
		}

		// Ordinary shots: original one-roll sidestep/dash, only when a dodge can actually be attempted.
		if (!bCanAttempt || DodgeSeen.Contains(P))
		{
			continue;
		}
		DodgeSeen.Add(P);
		if (Stream.FRand() >= Profile.DodgeChance)
		{
			continue;
		}
		const FVector V = P->GetVelocity();
		FVector Side = FVector::CrossProduct(V.GetSafeNormal(), FVector::UpVector).GetSafeNormal2D();
		if (Side.IsNearlyZero())
		{
			Side = GetActorRightVector();
		}
		const float SideDot = static_cast<float>(FVector::DotProduct(Side, Miss));
		if (FMath::Abs(SideDot) < 20.f ? Stream.FRand() < 0.5f : SideDot < 0.f)
		{
			Side = -Side;
		}
		if (Profile.DodgeDashDistance > 0.f)
		{
			const FVector Me = GetActorLocation();
			const FVector Back = (-V).GetSafeNormal2D();
			const FVector Closest = P->GetActorLocation() + V * TClosest;
			const float DashCm = Profile.DodgeDashDistance;
			auto Score = [Me, Closest, DashCm](const FVector& D)
			{
				return D.IsNearlyZero() ? 0.f : static_cast<float>((Me + D * DashCm - Closest).Size2D());
			};
			FVector DashDir = Side;
			float Best = Score(Side);
			const float Left = Score(-Side);
			if (Left > Best)
			{
				DashDir = -Side;
				Best = Left;
			}
			if (Score(Back) > Best)
			{
				DashDir = Back;
			}
			StartDash(DashDir);
		}
		else
		{
			KickVelocity(Side * Profile.DodgeSpeed + FVector(0.f, 0.f, Profile.DodgeHop), true, false);
		}
		NextDodgeTime = Now + Profile.DodgeCooldown;
		UE_LOG(LogMars, Log, TEXT("%s: dodged %s from %s (%.2fs out)"), *GetName(), *P->GetName(),
			P->GetShooter() ? *P->GetShooter()->GetName() : TEXT("?"), TClosest);
		return;
	}

	UndodgeableThreatOrb = BestShoot;
}

void ACombatantCharacter::StartDash(const FVector& Direction)
{
	const FVector Dir = Direction.GetSafeNormal2D();
	const float Duration = FMath::Max(0.05f, Profile.DodgeDashDuration);
	const float Dist = FMath::Max(1.f, Profile.DodgeDashDistance);
	if (Dir.IsNearlyZero())
	{
		return;
	}
	bDashing = true;
	DashVelocity = Dir * (Dist / Duration);
	DashEndTime = (GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f) + Duration;
	BackstepTimer = FMath::Max(BackstepTimer, Duration); // don't steer against the dash
	PollDash();
	GetWorldTimerManager().SetTimer(DashTimer, this, &ACombatantCharacter::PollDash, 0.05f, true);
}

void ACombatantCharacter::PollDash()
{
	UCharacterMovementComponent* CMC = GetCharacterMovement();
	const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : DashEndTime;
	if (!bDashing || !IsAlive() || !CMC || Now >= DashEndTime)
	{
		bDashing = false;
		GetWorldTimerManager().ClearTimer(DashTimer);
		return;
	}
	// Hold the dash speed on XY only so friction doesn't eat the 3 m, and leave Z alone to stay grounded.
	FVector V = CMC->Velocity;
	V.X = DashVelocity.X;
	V.Y = DashVelocity.Y;
	CMC->Velocity = V;
}

void ACombatantCharacter::StartFireRecoil(const FVector& AwayDir, float Distance)
{
	const FVector Dir = AwayDir.GetSafeNormal2D();
	if (Dir.IsNearlyZero() || Distance <= 0.f)
	{
		return;
	}
	UCharacterMovementComponent* CMC = GetCharacterMovement();
	if (!CMC)
	{
		return;
	}
	const float Duration = 0.15f;
	// A later shot mid-recoil starts a fresh 1 m from here, but keeps the pre-recoil XY so the jump-back arc can resume.
	if (!bFireRecoiling)
	{
		FireRecoilSavedVelocity = CMC->Velocity;
	}
	FireRecoilVelocity = Dir * (Distance / Duration);
	const FVector Loc = GetActorLocation();
	FireRecoilTarget = FVector(Loc.X, Loc.Y, 0.f) + Dir * Distance;
	FireRecoilEndTime = (GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f) + Duration;
	bFireRecoiling = true;
	PollFireRecoil();
	GetWorldTimerManager().SetTimer(FireRecoilTimer, this, &ACombatantCharacter::PollFireRecoil, 0.05f, true);
}

void ACombatantCharacter::PollFireRecoil()
{
	UCharacterMovementComponent* CMC = GetCharacterMovement();
	const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : FireRecoilEndTime;
	const FVector Loc = GetActorLocation();
	const FVector ToGo = FireRecoilTarget - FVector(Loc.X, Loc.Y, 0.f);
	const bool bArrived = ToGo.Size2D() < 5.f;
	if (!bFireRecoiling || !IsAlive() || !CMC || Now >= FireRecoilEndTime || bArrived)
	{
		bFireRecoiling = false;
		GetWorldTimerManager().ClearTimer(FireRecoilTimer);
		// Mid-air: restore the pre-recoil XY so leftover recoil speed does not keep carrying us past the 1 m.
		// On the ground, leave the last override and let friction/braking stop us.
		if (CMC && CMC->IsFalling())
		{
			FVector V = CMC->Velocity;
			V.X = FireRecoilSavedVelocity.X;
			V.Y = FireRecoilSavedVelocity.Y;
			CMC->Velocity = V;
		}
		return;
	}
	// Override XY toward the remaining distance so ground friction cannot eat the 1 m; leave Z for the jump arc.
	const float Speed = FireRecoilVelocity.Size2D();
	const FVector Dir = ToGo.GetSafeNormal2D();
	FVector V = CMC->Velocity;
	V.X = Dir.X * Speed;
	V.Y = Dir.Y * Speed;
	CMC->Velocity = V;
}

void ACombatantCharacter::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	// Pending pulse / melee / jump-back timers must not outlive us.
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearAllTimersForObject(this);
	}
	Super::EndPlay(EndPlayReason);
}

const FCombatantAttack* ACombatantCharacter::FindBeamAttack() const
{
	for (const FCombatantAttack& A : Profile.Attacks)
	{
		if (A.Kind == EAttackKind::Beam)
		{
			return &A;
		}
	}
	return nullptr;
}

void ACombatantCharacter::EnsureBeamVisuals()
{
	if (BeamCore)
	{
		return;
	}
	UMaterialInterface* FadeParent = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_MarsFade.M_MarsFade"));
	if (!FadeParent)
	{
		FadeParent = MarsAssets::GetEmissiveMaterial();
	}

	auto MakeSeg = [this, FadeParent](FName Name, TObjectPtr<UMaterialInstanceDynamic>& OutMID) -> UStaticMeshComponent*
	{
		UStaticMeshComponent* Mesh = NewObject<UStaticMeshComponent>(this, Name);
		Mesh->SetMobility(EComponentMobility::Movable);
		Mesh->SetupAttachment(GetRootComponent());
		Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Mesh->SetCastShadow(false);
		Mesh->SetCanEverAffectNavigation(false);
		Mesh->SetStaticMesh(MarsAssets::GetShape(EMarsShape::Cylinder));
		Mesh->RegisterComponent();
		OutMID = MarsAssets::MakeColoredMaterial(Mesh, FadeParent, FLinearColor::Red, 16.f);
		if (OutMID)
		{
			OutMID->SetScalarParameterValue(TEXT("Opacity"), 1.f);
			Mesh->SetMaterial(0, OutMID);
		}
		Mesh->SetVisibility(false);
		return Mesh;
	};

	BeamCore = MakeSeg(TEXT("BeamCore"), BeamCoreMID);
	BeamGlow = MakeSeg(TEXT("BeamGlow"), BeamGlowMID);
	BeamFade.SetNum(BeamFadeSlices);
	BeamFadeMIDs.SetNum(BeamFadeSlices);
	for (int32 i = 0; i < BeamFadeSlices; ++i)
	{
		BeamFade[i] = MakeSeg(*FString::Printf(TEXT("BeamFade%d"), i), BeamFadeMIDs[i]);
	}

	BeamLight = NewObject<UPointLightComponent>(this, TEXT("BeamLight"));
	BeamLight->SetupAttachment(GetRootComponent());
	BeamLight->SetIntensity(0.f);
	BeamLight->SetAttenuationRadius(400.f);
	BeamLight->SetCastShadows(false);
	BeamLight->RegisterComponent();
}

void ACombatantCharacter::SetBeamSegment(UStaticMeshComponent* Segment, UMaterialInstanceDynamic* MID, const FVector& Start, const FVector& End, float Radius, float Opacity, float Glow)
{
	if (!Segment)
	{
		return;
	}
	const FVector Delta = End - Start;
	const float Length = static_cast<float>(Delta.Size());
	if (Length < 1.f || Opacity <= 0.01f)
	{
		Segment->SetVisibility(false);
		return;
	}
	const FVector Dir = Delta / Length;
	Segment->SetWorldLocation(Start + Dir * (Length * 0.5f));
	Segment->SetWorldRotation(FRotationMatrix::MakeFromZ(Dir).Rotator());
	// Engine cylinder is 100 cm tall (Z) and 50 cm radius.
	Segment->SetWorldScale3D(FVector((Radius * 2.f) / 100.f, (Radius * 2.f) / 100.f, Length / 100.f));
	if (MID)
	{
		MID->SetScalarParameterValue(TEXT("Opacity"), Opacity);
		MID->SetScalarParameterValue(TEXT("Glow"), Glow * Opacity);
	}
	Segment->SetVisibility(true);
}

bool ACombatantCharacter::TraceBeam(const FVector& Start, const FVector& End, FHitResult& OutHit) const
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_WorldStatic);
	Objects.AddObjectTypesToQuery(ECC_WorldDynamic);
	Objects.AddObjectTypesToQuery(ECC_Pawn);
	Objects.AddObjectTypesToQuery(ECC_PhysicsBody);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(MarsEyeBeam), false, this);
	TArray<FHitResult> Hits;
	if (!World->LineTraceMultiByObjectType(Hits, Start, End, Objects, Params))
	{
		return false;
	}
	for (const FHitResult& Hit : Hits)
	{
		AActor* A = Hit.GetActor();
		if (!A || A == this)
		{
			continue;
		}
		if (const AMarsProjectile* Shot = Cast<AMarsProjectile>(A))
		{
			// Stop at a blocking / destructible orb; pass through ordinary shots.
			if (Shot->BlocksProjectiles() || Shot->CanBeDamaged())
			{
				OutHit = Hit;
				return true;
			}
			continue;
		}
		OutHit = Hit;
		return true;
	}
	return false;
}

void ACombatantCharacter::StopBeam()
{
	bBeamOn = false;
	if (BeamCore)
	{
		BeamCore->SetVisibility(false);
	}
	if (BeamGlow)
	{
		BeamGlow->SetVisibility(false);
	}
	for (UStaticMeshComponent* Seg : BeamFade)
	{
		if (Seg)
		{
			Seg->SetVisibility(false);
		}
	}
	if (BeamLight)
	{
		BeamLight->SetIntensity(0.f);
	}
	if (BeamAudio)
	{
		BeamAudio->Stop();
	}
}

void ACombatantCharacter::PollBeam()
{
	const FCombatantAttack* Attack = FindBeamAttack();
	if (!Attack || !IsAlive() || CombatState != ECombatantState::Fighting)
	{
		StopBeam();
		return;
	}

	BeamHitReactTimer = FMath::Max(0.f, BeamHitReactTimer - BeamPollInterval);

	// Pause during Burst / Punch / Pulse, or during the 1 s hit-stun (not the global attack lockout).
	if (UWorld* WorldNow = GetWorld())
	{
		const float Now = WorldNow->GetTimeSeconds();
		if (Now < DiscreteAttackUntil || Now < BeamStunUntil)
		{
			StopBeam();
			return;
		}
	}

	FVector AimPoint = FVector::ZeroVector;
	AActor* AimActor = nullptr;

	// A ready swat (RocketPunch / ClawSlam) takes priority over shooting the orb with the beam.
	if (AMarsProjectile* Orb = FindPriorityEnemyOrb())
	{
		if (!CanSwatNearbyOrbNow() && Orb->CanBeDamaged())
		{
			const float OrbDist = static_cast<float>(FVector::Dist(Orb->GetActorLocation(), GetActorLocation()));
			if (OrbDist >= Attack->MinRange && OrbDist <= Attack->MaxRange)
			{
				AimPoint = Orb->GetActorLocation();
				AimActor = Orb;
			}
		}
	}
	if (!AimActor && Target && Target->IsAlive())
	{
		const float Dist = static_cast<float>(FVector::Dist(Target->GetActorLocation(), GetActorLocation()));
		if (Dist >= Attack->MinRange && Dist <= Attack->MaxRange)
		{
			AimPoint = Target->GetAimPoint();
			AimActor = Target;
		}
	}
	if (!AimActor)
	{
		StopBeam();
		return;
	}

	const FVector Start = GetMuzzleLocation();
	const FVector ToAim = AimPoint - Start;
	if (ToAim.IsNearlyZero())
	{
		StopBeam();
		return;
	}
	const FVector Dir = ToAim.GetSafeNormal();
	const FVector MaxEnd = Start + Dir * Attack->MaxRange;

	FHitResult Hit;
	const bool bHit = TraceBeam(Start, MaxEnd, Hit);
	FVector BeamEnd = bHit ? Hit.ImpactPoint : MaxEnd;

	// Line of sight: a blocker that isn't the aim target means the beam stays off.
	if (bHit)
	{
		AActor* HitActor = Hit.GetActor();
		const bool bHitAim = HitActor == AimActor
			|| (AimActor && HitActor && (HitActor->IsAttachedTo(AimActor) || HitActor->GetOwner() == AimActor || AimActor->GetOwner() == HitActor));
		if (!bHitAim)
		{
			// Still allow a hit on the target's capsule / parts (already covered by owner/attach) or a combatant that is the target.
			if (Cast<ACombatantCharacter>(HitActor) != AimActor && Cast<AMarsProjectile>(HitActor) != AimActor)
			{
				StopBeam();
				return;
			}
		}
	}

	EnsureBeamVisuals();

	const bool bWasOn = bBeamOn;
	bBeamOn = true;
	if (!bWasOn)
	{
		if (UMarsShowSubsystem* Show = GetShow())
		{
			Show->NotifyFirstShot();
		}
	}

	const FLinearColor Color = Attack->Color;
	if (BeamCoreMID)
	{
		BeamCoreMID->SetVectorParameterValue(TEXT("Color"), Color);
	}
	if (BeamGlowMID)
	{
		BeamGlowMID->SetVectorParameterValue(TEXT("Color"), Color);
	}
	for (UMaterialInstanceDynamic* MID : BeamFadeMIDs)
	{
		if (MID)
		{
			MID->SetVectorParameterValue(TEXT("Color"), Color);
		}
	}

	const float Length = static_cast<float>(FVector::Dist(Start, BeamEnd));
	const float FadeStart = (Attack->BeamFadeStartDistance > 0.f) ? Attack->BeamFadeStartDistance : Attack->MaxRange;
	const float SolidEndDist = FMath::Min(Length, FadeStart);
	SetBeamSegment(BeamCore, BeamCoreMID, Start, Start + Dir * SolidEndDist, 5.f, 1.f, 22.f);
	SetBeamSegment(BeamGlow, BeamGlowMID, Start, Start + Dir * SolidEndDist, 12.f, 0.35f, 10.f);

	const float FadeSpan = FMath::Max(1.f, Attack->MaxRange - FadeStart);
	for (int32 i = 0; i < BeamFadeSlices; ++i)
	{
		UStaticMeshComponent* Seg = BeamFade.IsValidIndex(i) ? BeamFade[i].Get() : nullptr;
		UMaterialInstanceDynamic* MID = BeamFadeMIDs.IsValidIndex(i) ? BeamFadeMIDs[i].Get() : nullptr;
		const float Slice0 = FadeStart + FadeSpan * (static_cast<float>(i) / BeamFadeSlices);
		const float Slice1 = FadeStart + FadeSpan * (static_cast<float>(i + 1) / BeamFadeSlices);
		if (Length <= Slice0)
		{
			SetBeamSegment(Seg, MID, Start, Start, 5.f, 0.f, 0.f);
			continue;
		}
		const float A = Slice0;
		const float B = FMath::Min(Length, Slice1);
		const float Mid = (A + B) * 0.5f;
		const float Opacity = FMath::Clamp(1.f - (Mid - FadeStart) / FadeSpan, 0.f, 1.f);
		SetBeamSegment(Seg, MID, Start + Dir * A, Start + Dir * B, 5.f, Opacity, 22.f);
	}

	if (BeamLight)
	{
		BeamLight->SetLightColor(Color);
		BeamLight->SetWorldLocation(Start + Dir * FMath::Min(120.f, SolidEndDist * 0.25f));
		BeamLight->SetIntensity(8000.f);
	}

	// Sound on beam start; retrigger the (non-looping) cue while it stays on, never per poll.
	if (Attack->DamageType.MatchesTagExact(MarsTags::Damage_Laser))
	{
		if (USoundBase* Sound = LoadObject<USoundBase>(nullptr, MarsSfx::XBotLaser))
		{
			if (!BeamAudio)
			{
				BeamAudio = UGameplayStatics::SpawnSoundAttached(Sound, GetRootComponent(), NAME_None,
					GetMuzzleLocation() - GetActorLocation(), FRotator::ZeroRotator,
					EAttachLocation::KeepRelativeOffset, true, 1.f, FMath::FRandRange(0.94f, 1.06f));
				if (BeamAudio)
				{
					BeamAudio->bAutoDestroy = false;
				}
			}
			else if (!BeamAudio->IsPlaying())
			{
				BeamAudio->SetPitchMultiplier(FMath::FRandRange(0.94f, 1.06f));
				BeamAudio->Play();
			}
		}
	}

	if (!bHit)
	{
		return;
	}

	const float HitDist = static_cast<float>(FVector::Dist(Start, BeamEnd));
	const float RangeAlpha = FMath::Clamp(HitDist / FMath::Max(1.f, Attack->MaxRange), 0.f, 1.f);
	const float NearDps = Attack->Damage;
	const float FarDps = (Attack->DamageAtMaxRange > 0.f) ? Attack->DamageAtMaxRange : Attack->Damage;
	const float Dps = FMath::Max(FarDps, FMath::Lerp(NearDps, FarDps, RangeAlpha)); // never below 1 DPS; beam fade is visual only
	const float Amount = Dps * BeamPollInterval;
	const float KnockScale = (NearDps > KINDA_SMALL_NUMBER) ? (Dps / NearDps) : (1.f - RangeAlpha);
	const FVector Push = Dir * (Attack->Knockback * BeamPollInterval * KnockScale);
	const bool bReact = BeamHitReactTimer <= 0.f;

	if (ACombatantCharacter* Victim = Cast<ACombatantCharacter>(Hit.GetActor()))
	{
		if (Victim != this && Victim->IsAlive())
		{
			// 0.05 s ticks at 1 DPS are 0.05 damage; ReportDamage rounded those to a floating "0".
			const float Whole = ConsumeBeamDamage(Victim, Amount);
			if (Whole >= 1.f)
			{
				// Knockback is applied additively below: KickVelocity(..., true, true) would replace the
				// victim's velocity with this tiny per-tick push (~0.5 cm/s) and LaunchCharacter would
				// force Falling, which reads as a heavy slow / stagger.
				Victim->ReceiveMarsDamage(Whole, this, Attack->DamageType, BeamEnd, FVector::ZeroVector, bReact);
				if (bReact)
				{
					BeamHitReactTimer = 0.25f;
				}
			}
			Victim->AddMoveVelocity(Push);
		}
	}
	else if (AMarsProjectile* Shot = Cast<AMarsProjectile>(Hit.GetActor()))
	{
		if (Shot->CanBeDamaged())
		{
			const float Whole = ConsumeBeamDamage(Shot, Amount);
			if (Whole >= 1.f)
			{
				Shot->ReceiveProjectileDamage(Whole, this, Attack->DamageType, BeamEnd, bReact);
				if (bReact)
				{
					BeamHitReactTimer = 0.25f;
				}
			}
		}
	}
}

float ACombatantCharacter::ConsumeBeamDamage(AActor* BeamTarget, float TickAmount)
{
	if (!BeamTarget || TickAmount <= 0.f)
	{
		return 0.f;
	}
	for (auto It = BeamDamageRemainder.CreateIterator(); It; ++It)
	{
		if (!It.Key().IsValid())
		{
			It.RemoveCurrent();
		}
	}
	float& Pend = BeamDamageRemainder.FindOrAdd(BeamTarget);
	Pend += TickAmount;
	const float Whole = FMath::FloorToFloat(Pend);
	if (Whole >= 1.f)
	{
		Pend -= Whole;
		return Whole;
	}
	return 0.f;
}

void ACombatantCharacter::ExecuteProjectile(const FCombatantAttack& Attack, ACombatantCharacter* Victim)
{
	AMarsProjectile* Orb = PriorityOrbTarget.Get();
	if (Orb && !Orb->CanBeDamaged())
	{
		Orb = nullptr;
		PriorityOrbTarget.Reset();
	}
	if (Orb)
	{
		const int32 Count = FMath::Max(1, Attack.ProjectileCount);
		if (Count > 1)
		{
			GlobalAttackLockout = FMath::Max(GlobalAttackLockout, 0.12f * static_cast<float>(Count - 1));
		}
		StartFireRecoil((GetActorLocation() - Orb->GetActorLocation()).GetSafeNormal2D(), Attack.FireRecoilDistance);
		FireProjectileShotAt(Attack, Orb->GetActorLocation(), Orb->GetVelocity(), Count > 1, true, Orb->GetName());
		if (Count > 1)
		{
			UE_LOG(LogMars, Log, TEXT("%s: burst %s, %d shots at %s"), *GetName(), *Attack.Name.ToString(), Count, *Orb->GetName());
			TWeakObjectPtr<AMarsProjectile> WeakOrb(Orb);
			const FCombatantAttack AttackCopy = Attack;
			for (int32 i = 1; i < Count; ++i)
			{
				FTimerHandle Handle;
				GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, WeakOrb, AttackCopy, Serial = BurstSerial]()
				{
					AMarsProjectile* O = WeakOrb.Get();
					if (Serial != BurstSerial || !IsAlive() || CombatState != ECombatantState::Fighting || !O || !O->CanBeDamaged())
					{
						return;
					}
					OnAttackFired(AttackCopy);
					FireProjectileShotAt(AttackCopy, O->GetActorLocation(), O->GetVelocity(), true, false, O->GetName());
				}), 0.12f * i, false);
			}
		}
		return;
	}
	if (!GetWorld() || !Victim)
	{
		return;
	}
	const int32 Count = FMath::Max(1, Attack.ProjectileCount);
	if (Count > 1)
	{
		GlobalAttackLockout = FMath::Max(GlobalAttackLockout, 0.12f * static_cast<float>(Count - 1));
	}
	StartFireRecoil((GetActorLocation() - Victim->GetAimPoint()).GetSafeNormal2D(), Attack.FireRecoilDistance);
	FireProjectileShot(Attack, Victim, Count > 1, true);
	if (Count > 1)
	{
		// Bursts: the remaining shots follow 0.12 s apart (re-aimed each time) so they read as a burst instead of one
		// overlapping bolt, and so they can't spawn inside each other at the muzzle.
		UE_LOG(LogMars, Log, TEXT("%s: burst %s, %d shots at %s"), *GetName(), *Attack.Name.ToString(), Count, *Victim->GetName());
		TWeakObjectPtr<ACombatantCharacter> WeakVictim(Victim);
		const FCombatantAttack AttackCopy = Attack;
		for (int32 i = 1; i < Count; ++i)
		{
			FTimerHandle Handle;
			GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, WeakVictim, AttackCopy, Serial = BurstSerial]()
			{
				ACombatantCharacter* V = WeakVictim.Get();
				if (Serial != BurstSerial || !IsAlive() || CombatState != ECombatantState::Fighting || !V || !V->IsAlive())
				{
					return;
				}
				OnAttackFired(AttackCopy); // sound/pose per shot
				FireProjectileShot(AttackCopy, V, true, false);
			}), 0.12f * i, false);
		}
	}
}

namespace
{
	float TimeToTravel(const FCombatantAttack& A, float Distance)
	{
		Distance = FMath::Max(0.f, Distance);
		const float V0 = FMath::Max(1.f, A.ProjectileSpeed);
		const float Accel = A.ProjectileAcceleration;
		const float VMax = A.ProjectileMaxSpeed;
		if (Accel <= 0.f || VMax <= V0)
		{
			return Distance / V0;
		}
		const float TAccel = (VMax - V0) / Accel;
		const float SAccel = V0 * TAccel + 0.5f * Accel * TAccel * TAccel;
		if (Distance <= SAccel)
		{
			return (-V0 + FMath::Sqrt(V0 * V0 + 2.f * Accel * Distance)) / Accel;
		}
		return TAccel + (Distance - SAccel) / FMath::Max(1.f, VMax);
	}

	FVector RandomDirectionInCone(const FVector& Dir, float HalfAngleDeg, FRandomStream& Stream)
	{
		const FVector Axis = Dir.GetSafeNormal();
		if (Axis.IsNearlyZero() || HalfAngleDeg <= KINDA_SMALL_NUMBER)
		{
			return Axis;
		}
		const float CosMin = FMath::Cos(FMath::DegreesToRadians(HalfAngleDeg));
		const float CosAng = Stream.FRandRange(CosMin, 1.f);
		const float SinAng = FMath::Sqrt(FMath::Max(0.f, 1.f - CosAng * CosAng));
		const float Phi = Stream.FRandRange(0.f, 2.f * PI);
		FVector U, V;
		Axis.FindBestAxisVectors(U, V);
		return (Axis * CosAng + (U * FMath::Cos(Phi) + V * FMath::Sin(Phi)) * SinAng).GetSafeNormal();
	}
}

void ACombatantCharacter::FireProjectileShot(const FCombatantAttack& Attack, ACombatantCharacter* Victim, bool bSpread, bool bLogAim)
{
	if (!Victim)
	{
		return;
	}
	FireProjectileShotAt(Attack, Victim->GetAimPoint(), Victim->GetVelocity(), bSpread, bLogAim, Victim->GetName(), Victim);
}

void ACombatantCharacter::FireProjectileShotAt(const FCombatantAttack& Attack, const FVector& AimPoint, const FVector& TargetVelocity, bool bSpread, bool bLogAim, const FString& TargetName, ACombatantCharacter* HomingTarget)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	{
		const FVector Start = GetMuzzleLocation();
		const float Dist = static_cast<float>(FVector::Dist(Start, AimPoint));
		// Homing shots steer themselves, so no lead (a slow homing orb would otherwise "lead" by tens of metres).
		// Accelerating shots use time-to-distance at their thrust profile (average speed is implicit).
		const bool bCanLead = Attack.ProjectileSpeed > 0.f && Attack.HomingAcceleration <= 0.f;
		float LeadTime = 0.f;
		if (bCanLead)
		{
			LeadTime = TimeToTravel(Attack, Dist);
		}
		FVector Aim = AimPoint + TargetVelocity * LeadTime * 0.7f;
		// Legacy point jitter, unless this attack uses a cone (AcidVolley).
		if (Attack.ProjectileSpreadConeDeg <= 0.f)
		{
			Aim += FVector(Stream.FRandRange(-60.f, 60.f), Stream.FRandRange(-60.f, 60.f), Stream.FRandRange(-20.f, 40.f)) * (bSpread ? 1.f : 0.4f);
		}

		FVector Velocity;
		if (Attack.LaunchElevationDeg > 0.f)
		{
			// Fixed lob: fixed speed and elevation along the heading to the (led, spread) aim point. No arc solver.
			const FVector Heading = (Aim - Start).GetSafeNormal2D();
			const float Elev = FMath::DegreesToRadians(Attack.LaunchElevationDeg);
			Velocity = (Heading * FMath::Cos(Elev) + FVector::UpVector * FMath::Sin(Elev)) * Attack.ProjectileSpeed;
		}
		else if (Attack.ProjectileAcceleration > 0.f && !Attack.bMassless)
		{
			// Rocket with gravity: thrust along a fixed launch direction, gravity drops the shot.
			// Iterate flight time so aim-up and lead both use the accelerating travel distance.
			const FVector Gravity(0.f, 0.f, World->GetGravityZ());
			float T = LeadTime;
			FVector Compensated = Aim;
			for (int32 i = 0; i < 4; ++i)
			{
				Aim = AimPoint + TargetVelocity * T * 0.7f;
				Compensated = Aim - 0.5f * Gravity * T * T;
				T = TimeToTravel(Attack, static_cast<float>(FVector::Dist(Start, Compensated)));
			}
			LeadTime = T;
			Aim = AimPoint + TargetVelocity * T * 0.7f;
			Compensated = Aim - 0.5f * Gravity * T * T;
			const FVector Dir = (Compensated - Start).GetSafeNormal();
			Velocity = (Dir.IsNearlyZero() ? (AimPoint - Start).GetSafeNormal() : Dir) * Attack.ProjectileSpeed;
		}
		else
		{
			// Direct fire. Massless shots fly straight at the aim point. Shots with mass fall under world (Mars) gravity, so
			// solve the ballistic launch angle for this muzzle speed (low-angle solution, exact at any line-of-sight angle):
			// tan(theta) = (v^2 - sqrt(v^4 - g(g x^2 + 2 y v^2))) / (g x). Same rule for every weapon; out of reach => straight.
			Velocity = (Aim - Start).GetSafeNormal() * Attack.ProjectileSpeed;
			const float G = -World->GetGravityZ();
			const FVector Delta = Aim - Start;
			const float X = static_cast<float>(Delta.Size2D());
			if (!Attack.bMassless && Attack.ProjectileSpeed > 0.f && G > KINDA_SMALL_NUMBER && X > 1.f)
			{
				const float V = Attack.ProjectileSpeed;
				const float Y = static_cast<float>(Delta.Z);
				const float Disc = V * V * V * V - G * (G * X * X + 2.f * Y * V * V);
				if (Disc >= 0.f)
				{
					const float Theta = FMath::Atan((V * V - FMath::Sqrt(Disc)) / (G * X));
					const FVector Heading = FVector(Delta.X, Delta.Y, 0.f) / X;
					Velocity = (Heading * FMath::Cos(Theta) + FVector::UpVector * FMath::Sin(Theta)) * V;
				}
			}
		}

		if (Attack.ProjectileSpreadConeDeg > 0.f)
		{
			const float Speed = static_cast<float>(Velocity.Size());
			Velocity = RandomDirectionInCone(Velocity.GetSafeNormal(), Attack.ProjectileSpreadConeDeg * 0.5f, Stream) * Speed;
		}

		if (bLogAim)
		{
			// Aim diagnostic: angle between the launch direction and the straight line from muzzle to the target's aim point.
			const FVector ToVictim = (AimPoint - Start).GetSafeNormal();
			const float AimErrDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(Velocity.GetSafeNormal(), ToVictim), -1.f, 1.f)));
			// Off-line includes target lead (and spread) as well as the gravity aim-up, so the lead offset is logged too.
			UE_LOG(LogMars, Log, TEXT("%s: %s at %s, %.0f cm, launch pitch %.1f deg (line-of-sight %.1f), off-line %.1f deg, lead %.0f cm"), *GetName(), *Attack.Name.ToString(),
				*TargetName, Dist, Velocity.Rotation().Pitch, ToVictim.Rotation().Pitch, AimErrDeg, static_cast<float>((TargetVelocity * LeadTime * 0.7f).Size()));
		}
		const FTransform SpawnTM(Velocity.Rotation(), Start);
		AMarsProjectile* P = World->SpawnActorDeferred<AMarsProjectile>(AMarsProjectile::StaticClass(), SpawnTM, this, this,
			ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (P)
		{
			P->InitProjectile(this, Attack, Velocity, Attack.HomingAcceleration > 0.f ? HomingTarget : nullptr);
			UGameplayStatics::FinishSpawningActor(P, SpawnTM);
		}
	}
}

void ACombatantCharacter::ExecutePulse(const FCombatantAttack& Attack)
{
	// Charge up for Attack.WindUp, then release. The cooldown already started when the attack was chosen.
	// The weak lambda never runs if this combatant is destroyed; dying or the fight ending during the
	// wind-up cancels the release, and targets/ranges are re-read at release time.
	// Close in on the target while charging: without this the AI keeps its PreferredRange (800 for the Venusian,
	// well outside the pulse Radius) and backs off during the wind-up, so the blast went off with nobody in range.
	// Standoff fighters (bHoldStandoff) hold their distance instead.
	PulseHoldTimer = FMath::Max(PulseHoldTimer, Attack.WindUp);
	if (!Profile.bHoldStandoff)
	{
		ChargeTimer = FMath::Max(ChargeTimer, Attack.WindUp + 0.25f);
	}
	const FCombatantAttack AttackCopy = Attack;
	FTimerHandle Handle;
	GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, AttackCopy]()
	{
		if (!IsAlive() || CombatState != ECombatantState::Fighting)
		{
			return;
		}
		const FVector Center = GetActorLocation();
		AMarsHitFlash::Spawn(GetWorld(), Center - FVector(0.f, 0.f, 60.f), AttackCopy.Color, AttackCopy.Radius / 50.f, 0.45f, EMarsShape::Cylinder);
		AMarsHitFlash::Spawn(GetWorld(), Center, AttackCopy.Color, AttackCopy.Radius / 110.f, 0.3f, EMarsShape::Sphere);

		if (const UMarsShowSubsystem* Show = GetShow())
		{
			for (ACombatantCharacter* Other : Show->GetCombatants(true))
			{
				if (Other == this)
				{
					continue;
				}
				const FVector Delta = Other->GetActorLocation() - Center;
				const float D = static_cast<float>(Delta.Size());
				if (D <= AttackCopy.Radius)
				{
					const float Falloff = FMath::Lerp(1.f, 0.5f, D / FMath::Max(1.f, AttackCopy.Radius));
					const float PushSpeed = AttackCopy.Knockback * Falloff;
					const FVector Push = Delta.GetSafeNormal2D() * PushSpeed + FVector(0.f, 0.f, FMath::Max(400.f, AttackCopy.Knockback * 0.35f));
					Other->ReceiveMarsDamage(AttackCopy.Damage * Falloff, this, AttackCopy.DamageType, Other->GetAimPoint(), FVector::ZeroVector);
					if (Other->IsAlive())
					{
						Other->ApplyPulseKnockback(Push);
					}
				}
			}
		}
		if (UWorld* World = GetWorld())
		{
			for (TActorIterator<AMarsProjectile> It(World); It; ++It)
			{
				if (!(*It))
				{
					continue;
				}
				const float D = static_cast<float>(FVector::Dist(It->GetActorLocation(), Center));
				if (D <= AttackCopy.Radius)
				{
					const float Falloff = FMath::Lerp(1.f, 0.5f, D / FMath::Max(1.f, AttackCopy.Radius));
					if (It->CanBeDamaged())
					{
						It->ReceiveProjectileDamage(AttackCopy.Damage * Falloff, this, AttackCopy.DamageType, It->GetActorLocation());
					}
					const FVector Away = (It->GetActorLocation() - Center).GetSafeNormal2D();
						It->ApplyPulseShove(Away * (AttackCopy.Knockback * Falloff) + FVector(0.f, 0.f, 300.f));
				}
			}
		}
	}), FMath::Max(0.05f, Attack.WindUp), false);
}

void ACombatantCharacter::ApplyPulseKnockback(const FVector& Velocity)
{
	// Pulse-only path (melee / beam / projectile knockback still go through KickVelocity in ReceiveMarsDamage).
	// 950 cm/s looked like a little hop because: default GroundFriction (8) and BrakingDecelerationWalking
	// (1600) eat a ground shove in well under a second; TickFighting resumes steering as soon as Velocity.Z
	// drops to 0; and AirControl (0.55) then cancels the rest. Override velocity, lift off the ground, and
	// hold off steering for a second so the enemy is actually thrown several meters away.
	FVector V = Velocity;
	V.Z = FMath::Max(V.Z, 400.f);
	KickVelocity(V, true, true);
	PulseShoveTimer = FMath::Max(PulseShoveTimer, 1.0f);
}

// ------------------------------------------------------------------------------------------------
// Damage and death
// ------------------------------------------------------------------------------------------------

void ACombatantCharacter::ReceiveMarsDamage(float Amount, ACombatantCharacter* Source, FGameplayTag DamageType, const FVector& HitLocation, const FVector& KnockbackVelocity, bool bHitReact)
{
	// The player can hurt combatants from the start of the game (intro included); everyone else only after "FIGHT!".
	const bool bFromPlayer = Source && Source != this && Source->IsPlayerControlled();
	const bool bPreFight = CombatState == ECombatantState::Entering || CombatState == ECombatantState::Greeting || CombatState == ECombatantState::Ready;
	if (!IsAlive() || !(CombatState == ECombatantState::Fighting || (bFromPlayer && bPreFight)))
	{
		return; // no damage before "FIGHT!" (except from the player) or after the end
	}
	UMarsShowSubsystem* Show = GetShow();
	const float Scaled = Amount * (Show ? Show->GetDamageMultiplier() : 1.f);
	const float Applied = -Health->ApplyDelta(-Scaled);
	if (Source && Source != this)
	{
		LastAttacker = Source;
		RecordThreat(Source, Applied);
	}

	// Any damage > 0 immediately drops a continuous beam and blocks it for 1 s (timer; each hit resets the window).
	if (Applied > 0.f && FindBeamAttack())
	{
		StopBeam();
		if (UWorld* World = GetWorld())
		{
			BeamStunUntil = World->GetTimeSeconds() + 1.0f;
		}
	}

	const FLinearColor HitColor = Source ? Source->GetProfile().UIColor : FLinearColor::White;
	if (bHitReact)
	{
		AMarsHitFlash::Spawn(GetWorld(), HitLocation, HitColor, FMath::Clamp(Applied / 25.f, 0.6f, 2.2f), 0.3f, EMarsShape::Sphere);
		FlashHit();
	}
	if (!KnockbackVelocity.IsNearlyZero())
	{
		KickVelocity(KnockbackVelocity, true, true);
	}
	if (Show)
	{
		Show->ReportDamage(this, Applied, GetHeadPoint(), HitColor);
	}

	if (!Health->IsAlive())
	{
		Die(Source);
	}
}

void ACombatantCharacter::FlashHit()
{
	for (const TPair<TWeakObjectPtr<UMaterialInstanceDynamic>, FLinearColor>& Pair : BodyColors)
	{
		if (UMaterialInstanceDynamic* MID = Pair.Key.Get())
		{
			MID->SetVectorParameterValue(TEXT("Color"), FLinearColor(1.f, 1.f, 1.f));
		}
	}
	HitFlashTimer = 0.08f;
}

void ACombatantCharacter::Die(ACombatantCharacter* Killer)
{
	RecentThreat.Reset();
	StopBeam();
	GetWorldTimerManager().ClearTimer(BeamTimer);
	SetCombatState(ECombatantState::Dead);
	AuraLight->SetIntensity(0.f);

	UCharacterMovementComponent* Move = GetCharacterMovement();
	Move->StopMovementImmediately();
	Move->DisableMovement();
	GetCapsuleComponent()->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	// "Ragdoll" for a primitive body: every part becomes its own physics body and tumbles in Mars gravity.
	const FVector Center = GetActorLocation();
	for (const TPair<FName, TObjectPtr<UStaticMeshComponent>>& Pair : Parts)
	{
		UStaticMeshComponent* Part = Pair.Value.Get();
		if (!Part)
		{
			continue;
		}
		Part->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
		Part->SetCollisionProfileName(UCollisionProfile::PhysicsActor_ProfileName);
		Part->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		Part->SetSimulatePhysics(true);
		const FVector Out = (Part->GetComponentLocation() - Center).GetSafeNormal() * Stream.FRandRange(150.f, 420.f) + FVector(0.f, 0.f, Stream.FRandRange(150.f, 450.f));
		Part->AddImpulse(Out, NAME_None, /*bVelChange*/ true);
		Part->AddAngularImpulseInDegrees(FVector(Stream.FRandRange(-360.f, 360.f), Stream.FRandRange(-360.f, 360.f), Stream.FRandRange(-360.f, 360.f)), NAME_None, true);
	}

	AMarsHitFlash::Spawn(GetWorld(), Center, Profile.UIColor, 4.f, 0.6f, EMarsShape::Sphere);
	if (UMarsShowSubsystem* Show = GetShow())
	{
		Show->NotifyDeath(this, Killer);
	}
}

void ACombatantCharacter::Celebrate()
{
	StopBeam();
	GetWorldTimerManager().ClearTimer(BeamTimer);
	SetCombatState(ECombatantState::Victorious);
	GetCharacterMovement()->bOrientRotationToMovement = false;
	if (!IsPlayerControlled()) // no aura light on the player
	{
		AuraLight->SetIntensity(9000.f);
	}
	HopTimer = 0.4f;
	// Victory is silent: the last "I killed Kevin!" is the closing line.
}
