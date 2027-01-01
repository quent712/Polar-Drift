#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "CPP_BoostStrip.generated.h"

class UBoxComponent;

UCLASS()
class ICAN_CAR_GAME_API ACPP_BoostStrip : public AActor
{
    GENERATED_BODY()

public:
    ACPP_BoostStrip();
    virtual void Tick(float DeltaSeconds) override;

private:
    UPROPERTY(VisibleAnywhere, Category = "Boost Strip")
    TObjectPtr<UBoxComponent> Trigger;
};
