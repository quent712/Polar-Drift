#include "CPP_BoostStrip.h"

#include "Components/BoxComponent.h"
#include "CPP_Vehicle.h"
#include "EngineUtils.h"

ACPP_BoostStrip::ACPP_BoostStrip()
{
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.TickGroup = TG_PostPhysics;

    Trigger = CreateDefaultSubobject<UBoxComponent>(TEXT("Trigger"));
    SetRootComponent(Trigger);
    Trigger->InitBoxExtent(FVector(450.0, 340.0, 160.0));
    Trigger->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

void ACPP_BoostStrip::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    if (!HasAuthority() || GetNetMode() == NM_Client)
    {
        return;
    }

    const FTransform StripTransform = Trigger->GetComponentTransform();
    const FVector Extent = Trigger->GetUnscaledBoxExtent();
    for (TActorIterator<ACPP_Vehicle> Vehicle(GetWorld()); Vehicle; ++Vehicle)
    {
        const FVector Center = StripTransform.InverseTransformPosition(Vehicle->GetActorLocation());
        if (FMath::Abs(Center.X) <= Extent.X && FMath::Abs(Center.Y) <= Extent.Y &&
            FMath::Abs(Center.Z) <= Extent.Z)
        {
            Vehicle->ApplyTrackBoost(GetActorForwardVector());
        }
    }
}
