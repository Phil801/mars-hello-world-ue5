// Copyright (c) 2026 Phil Burns. MIT License (see LICENSE).

#include "Combat/MarsHitFlash.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"

AMarsHitFlash::AMarsHitFlash()
{
	PrimaryActorTick.bCanEverTick = true;
	SetCanBeDamaged(false);

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;

	Light = CreateDefaultSubobject<UPointLightComponent>(TEXT("Light"));
	Light->SetupAttachment(Root);
	Light->IntensityUnits = ELightUnits::Unitless;
	Light->Intensity = 0.f;
	Light->AttenuationRadius = 600.f;
	Light->CastShadows = false;
}

AMarsHitFlash* AMarsHitFlash::Spawn(UWorld* World, const FVector& Location, const FLinearColor& Color, float InMaxScale, float InLifetime, EMarsShape Shape)
{
	if (!World)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AMarsHitFlash* Flash = World->SpawnActor<AMarsHitFlash>(AMarsHitFlash::StaticClass(), Location, FRotator::ZeroRotator, Params);
	if (Flash)
	{
		Flash->Setup(Color, InMaxScale, InLifetime, Shape);
	}
	return Flash;
}

void AMarsHitFlash::Setup(const FLinearColor& InColor, float InMaxScale, float InLifetime, EMarsShape InShape)
{
	MaxScale = FMath::Max(0.05f, InMaxScale);
	Lifetime = FMath::Max(0.05f, InLifetime);
	bFlat = (InShape == EMarsShape::Cylinder);

	Visual = MarsAssets::AddShape(this, Root, TEXT("Visual"), InShape, FVector::ZeroVector, FRotator::ZeroRotator,
		FVector(0.01f), InColor, /*Glow*/ 12.f);
	if (Visual)
	{
		Visual->SetCastShadow(false);
	}
	Light->SetLightColor(InColor);
	Light->AttenuationRadius = 300.f + 150.f * MaxScale;
	PeakLight = 8000.f + 6000.f * MaxScale;
	SetLifeSpan(Lifetime + 0.15f); // backstop; expanding spheres destroy themselves at the end of their fade
}

AMarsHitFlash* AMarsHitFlash::SpawnExpanding(UWorld* World, const FVector& Location, const FLinearColor& Color, float InStartScale, float InEndScale, float InLifetime, bool bFlatDisc)
{
	if (!World)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AMarsHitFlash* Flash = World->SpawnActor<AMarsHitFlash>(AMarsHitFlash::StaticClass(), Location, FRotator::ZeroRotator, Params);
	if (!Flash)
	{
		return nullptr;
	}
	Flash->Setup(Color, InEndScale, InLifetime, bFlatDisc ? EMarsShape::Cylinder : EMarsShape::Sphere); // Setup sets bFlat for the disc
	Flash->SetActorTickEnabled(false); // animated by the timer below, not Tick
	Flash->bExpanding = true;
	Flash->StartScale = FMath::Clamp(InStartScale, 0.01f, Flash->MaxScale);
	Flash->SpawnTime = World->GetTimeSeconds();
	if (Flash->Visual)
	{
		// Translucent glow material with an Opacity parameter; without it the sphere still grows but can't fade.
		static const FSoftObjectPath FadePath(TEXT("/Game/Materials/M_MarsFade.M_MarsFade"));
		if (UMaterialInterface* Parent = Cast<UMaterialInterface>(FadePath.TryLoad()))
		{
			Flash->FadeMaterial = UMaterialInstanceDynamic::Create(Parent, Flash->Visual);
			Flash->FadeMaterial->SetVectorParameterValue(TEXT("Color"), Color);
			Flash->FadeMaterial->SetScalarParameterValue(TEXT("Glow"), 4.f); // M_MarsFade multiplies emission by Opacity too
			Flash->FadeMaterial->SetScalarParameterValue(TEXT("Opacity"), 1.f);
			Flash->Visual->SetMaterial(0, Flash->FadeMaterial);
		}
		else
		{
			static bool bWarned = false;
			if (!bWarned)
			{
				bWarned = true;
				UE_LOG(LogTemp, Warning, TEXT("MarsHitFlash: /Game/Materials/M_MarsFade missing; explosion spheres can't fade"));
			}
		}
		Flash->Visual->SetRelativeScale3D(Flash->bFlat ? FVector(Flash->StartScale, Flash->StartScale, 0.04f) : FVector(Flash->StartScale));
	}
	Flash->Light->SetIntensity(Flash->PeakLight);
	World->GetTimerManager().SetTimer(Flash->ExpandTimer, Flash, &AMarsHitFlash::UpdateExpanding, 0.033f, true);
	return Flash;
}

void AMarsHitFlash::UpdateExpanding()
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	const float T = FMath::Clamp((World->GetTimeSeconds() - SpawnTime) / Lifetime, 0.f, 1.f);
	// Keeps growing the whole time (fast at first, still moving at the end) while the opacity falls smoothly to 0.
	const float Grow = 1.f - FMath::Square(1.f - T) * 0.85f - 0.15f * (1.f - T);
	const float S = FMath::Lerp(StartScale, MaxScale, FMath::Clamp(Grow, 0.f, 1.f));
	// Ease-out fade: (1-T)^2 is ~6% by 75% of the life, so the sphere is nearly gone well before it reaches full size.
	// M_MarsFade also scales emission by Opacity, so brightness falls ~(1-T)^4; the light follows the same curve.
	const float Opacity = FMath::Square(1.f - T);
	if (Visual)
	{
		Visual->SetRelativeScale3D(bFlat ? FVector(S, S, 0.04f) : FVector(S));
	}
	if (FadeMaterial)
	{
		FadeMaterial->SetScalarParameterValue(TEXT("Opacity"), Opacity);
	}
	Light->SetIntensity(PeakLight * Opacity * Opacity);
	if (T >= 1.f)
	{
		GetWorldTimerManager().ClearTimer(ExpandTimer); // member-function timer: safe to clear from inside
		Destroy();
	}
}

void AMarsHitFlash::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (bExpanding)
	{
		return;
	}
	Elapsed += DeltaSeconds;
	const float T = FMath::Clamp(Elapsed / Lifetime, 0.f, 1.f);

	// Fast pop to full size in the first 25%, then shrink away.
	const float Grow = T < 0.25f ? FMath::InterpEaseOut(0.f, 1.f, T / 0.25f, 2.f) : 1.f - FMath::InterpEaseIn(0.f, 1.f, (T - 0.25f) / 0.75f, 2.f);
	const float S = FMath::Max(0.01f, Grow * MaxScale);
	if (Visual)
	{
		Visual->SetRelativeScale3D(bFlat ? FVector(S, S, 0.04f) : FVector(S));
	}
	Light->SetIntensity(PeakLight * (1.f - T) * (1.f - T));
}
