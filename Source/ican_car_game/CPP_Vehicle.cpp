#include "CPP_Vehicle.h"
#include "CPP_Magnet.h"
#include "Net/UnrealNetwork.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "HAL/IConsoleManager.h"
#include "UObject/UnrealType.h"

namespace
{
	TAutoConsoleVariable<int32> AIDifficulty(
		TEXT("polar.AIDifficulty"),
		1,
		TEXT("Bot polarity difficulty: 0 = Easy, 1 = Normal, 2 = Hard."));
}

// Sets default values
ACPP_Vehicle::ACPP_Vehicle()
{
	// Set Pawn replication
	SetReplicates(true);
	SetReplicateMovement(true);

 	// Set this Pawn to call Tick() every frame
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;

	// Create Mesh, Materials for Magnetic Polarity and set Root Component with default Scale and Material
	Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Mesh"));
	SetRootComponent(Mesh);
	static ConstructorHelpers::FObjectFinder<UMaterialInstance>
		MaterialPositiveFallbackFile(TEXT("/Game/Materials/NEW_EMISSIVE/EMISSIVE_ROUGE")),
		MaterialNegativeFallbackFile(TEXT("/Game/Materials/NEW_EMISSIVE/EMISSIVE_BLEU"));
	MaterialPositiveFallback = MaterialPositiveFallbackFile.Object;
	MaterialNegativeFallback = MaterialNegativeFallbackFile.Object;
	Mesh->SetIsReplicated(true);

	// Create Collision Sphere and set radius
	CollisionSphere = CreateDefaultSubobject<USphereComponent>(TEXT("CollisionSphere"));
	CollisionSphere->SetupAttachment(Mesh);
	CollisionSphere->InitSphereRadius(ColliderRadius);

	// Create Spring Arm and attach it to Root Component
	SpringArm = CreateDefaultSubobject<USpringArmComponent>(TEXT("SpringArm"));
	SpringArm->SetupAttachment(Mesh);
	SpringArm->TargetArmLength = CameraInitialZoom;
	SpringArm->bInheritPitch = false;
	SpringArm->bInheritRoll = false;
	SpringArm->bDoCollisionTest = false;

	// Create Camera and attach it to Spring Arm
	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(SpringArm);
	Camera->PostProcessBlendWeight = FMath::Clamp(CameraPostProcessBlend, 0, 1);

	// Create and setup Hover Components
	HoverFrontLeft = CreateDefaultSubobject<UCPP_HoverComponent>(TEXT("HoverFrontLeft"));
	HoverFrontLeft->SetupAttachment(Mesh);
	HoverFrontRight = CreateDefaultSubobject<UCPP_HoverComponent>(TEXT("HoverFrontRight"));
	HoverFrontRight->SetupAttachment(Mesh);
	HoverBackLeft = CreateDefaultSubobject<UCPP_HoverComponent>(TEXT("HoverBackLeft"));
	HoverBackLeft->SetupAttachment(Mesh);
	HoverBackRight = CreateDefaultSubobject<UCPP_HoverComponent>(TEXT("HoverBackRight"));
	HoverBackRight->SetupAttachment(Mesh);

	// Create and setup Steer locations
	SteerLeftLocation = CreateDefaultSubobject<USceneComponent>(TEXT("SteerLeftLocation"));
	SteerLeftLocation->SetupAttachment(Mesh);
	SteerRightLocation = CreateDefaultSubobject<USceneComponent>(TEXT("SteerRightLocation"));
	SteerRightLocation->SetupAttachment(Mesh);

	// Create Curves and set default
	CurveAcceleration = CreateDefaultSubobject<UCurveFloat>(TEXT("CurveAcceleration"));
	CurveBoostMultiplier = CreateDefaultSubobject<UCurveFloat>(TEXT("CurveBoostMultiplier"));
	CurveBoostDuration = CreateDefaultSubobject<UCurveFloat>(TEXT("CurveBoostDuration"));
	CurveVehicleAttraction = CreateDefaultSubobject<UCurveFloat>(TEXT("CurveVehicleAttraction"));
	CurveVehicleRepulsion = CreateDefaultSubobject<UCurveFloat>(TEXT("CurveVehicleRepulsion"));
	CurveFieldOfView = CreateDefaultSubobject<UCurveFloat>(TEXT("CurveFieldOfView"));
	CurveBlur = CreateDefaultSubobject<UCurveFloat>(TEXT("CurveBlur"));
	static ConstructorHelpers::FObjectFinder<UCurveFloat>
		CurveAccelerationFile(TEXT("/Game/Utils/AccelerationCurve")),
		CurveBoostMultiplierFile(TEXT("/Game/Utils/BoostMultiplierCurve")),
		CurveBoostDurationFile(TEXT("/Game/Utils/BoostDurationCurve")),
		CurveVehicleAttractionFile(TEXT("/Game/Utils/VehicleAttractionCurve")),
		CurveVehicleRepulsionFile(TEXT("/Game/Utils/VehicleRepulsionCurve")),
		CurveFieldOfViewFile(TEXT("/Game/Utils/FieldOfViewCurve")),
		CurveBlurFile(TEXT("/Game/Utils/BlurCurve"));
	CurveAcceleration = CurveAccelerationFile.Object;
	CurveBoostMultiplier = CurveBoostMultiplierFile.Object;
	CurveBoostDuration = CurveBoostDurationFile.Object;
	CurveVehicleAttraction = CurveVehicleAttractionFile.Object;
	CurveVehicleRepulsion = CurveVehicleRepulsionFile.Object;
	CurveFieldOfView = CurveFieldOfViewFile.Object;
	CurveBlur = CurveBlurFile.Object;

	// Add tag for Magnet overlaps
	this->Tags.Add(FName("HoverVehicle"));
}

// Replicate Pawn properties
void ACPP_Vehicle::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(ACPP_Vehicle, Mesh);
	DOREPLIFETIME(ACPP_Vehicle, CollisionSphere);
	DOREPLIFETIME(ACPP_Vehicle, MagneticPolarity);
	DOREPLIFETIME(ACPP_Vehicle, bCrashed);
}

// Called when the game starts or when spawned
void ACPP_Vehicle::BeginPlay()
{
	Super::BeginPlay();

	InitialSpawnTransform = GetActorTransform();
	// Debug controller by vehicle
	UE_LOG(LogTemp, Warning, TEXT("Vehicle BeginPlay - Controller: %s"),
		*GetNameSafe(Controller));

	// Set initial attribute values
	InitialAccelerationSpeed = AccelerationSpeed;
	CameraCurrentZoom = CameraInitialZoom;
	CameraCurrentFieldOfView = CameraInitialFieldOfView;
	CameraCurrentBlur = CameraInitialBlur;
	CameraCurrentOffset = 0;

	// Setup Camera properties
	SpringArm->SocketOffset = FVector(0, 0, SpringArmTargetOffset);
	Camera->SetRelativeRotation(FRotator(CameraRotation, 0, 0));
	Camera->SetFieldOfView(CameraInitialFieldOfView);
	Camera->PostProcessSettings.bOverride_SceneFringeIntensity = true;
	Camera->PostProcessSettings.SceneFringeIntensity = CameraInitialBlur;

	// Setup Mesh properties
	UMaterialInterface* MatPos = MaterialPositive != nullptr ? MaterialPositive : MaterialPositiveFallback;
	UMaterialInterface* MatNeg = MaterialNegative != nullptr ? MaterialNegative : MaterialNegativeFallback;
	UMaterialInterface* PolarityMaterial = MagneticPolarity == EMagneticPolarity::POSITIVE ? MatPos : MatNeg;
	Mesh->SetMaterial(2, PolarityMaterial);
	Mesh->SetMaterial(4, PolarityMaterial);
	Mesh->SetSimulatePhysics(true);
	Mesh->SetNotifyRigidBodyCollision(HasAuthority());
	Mesh->SetLinearDamping(LinearDamping);
	Mesh->SetAngularDamping(AngularDamping);

	// Initialize Hover Components
	HoverFrontLeft->Init(Mesh, HoverHeight, HoverForce, GravityForce);
	HoverFrontRight->Init(Mesh, HoverHeight, HoverForce, GravityForce);
	HoverBackLeft->Init(Mesh, HoverHeight, HoverForce, GravityForce);
	HoverBackRight->Init(Mesh, HoverHeight, HoverForce, GravityForce);

	// Bind Collider overlap functions
	CollisionSphere->OnComponentBeginOverlap.AddDynamic(this, &ACPP_Vehicle::OverlapBegin);
	CollisionSphere->OnComponentEndOverlap.AddDynamic(this, &ACPP_Vehicle::OverlapEnd);

	
}

// Called every frame
void ACPP_Vehicle::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	if (bCrashed)
	{
		return;
	}
	if (HasAuthority())
	{
		PreImpactVelocity = Mesh->GetPhysicsLinearVelocity();
	}

	// Smooth out Spring Arm and Camera properties
	SpringArm->TargetArmLength = FMath::FInterpTo(SpringArm->TargetArmLength, CameraCurrentZoom, DeltaTime, CameraInterpolationSpeed);
	SpringArm->SocketOffset.Y = FMath::FInterpTo(SpringArm->SocketOffset.Y, CameraCurrentOffset, DeltaTime, CameraInterpolationSpeed);
	Camera->FieldOfView = FMath::FInterpTo(Camera->FieldOfView, CameraCurrentFieldOfView, DeltaTime, CameraInterpolationSpeed);
	Camera->PostProcessSettings.SceneFringeIntensity = FMath::FInterpTo(Camera->PostProcessSettings.SceneFringeIntensity, CameraCurrentBlur, DeltaTime, CameraInterpolationSpeed);

	// Smooth out Center Of Mass Location
	UpdateCenterOfMass();
	Mesh->SetCenterOfMass(FVector(0, 0, FMath::FInterpTo(Mesh->GetCenterOfMass().Z, -CenterOfMassHeight, DeltaTime, 100)));

	// Clamp Mesh rotation
	FRotator CurrentRotation = Mesh->GetComponentRotation();
	CurrentRotation.Roll = FMath::Clamp(CurrentRotation.Roll, -MaxRotation, MaxRotation);
	CurrentRotation.Pitch = FMath::Clamp(CurrentRotation.Pitch, -MaxRotation, MaxRotation);
	Mesh->SetWorldRotation(CurrentRotation);

	// Apply magnetic force on players in range
	if (bActivateVehicleMagnetism && MagnetInRange == nullptr)
	{
		constexpr float VehicleMagnetismScale = 0.5f;
		for (ACPP_Vehicle* VehicleInRange : PlayersInRange)
		{
			if (VehicleInRange == nullptr || VehicleInRange->bCrashed)
				continue;

			// Don't interact with a player currently influenced by a track magnet
			if (VehicleInRange->MagnetInRange != nullptr)
				continue;

			UStaticMeshComponent* VehicleInRangeMesh = VehicleInRange->GetMesh();
			FVector VehicleInRangeLocation = VehicleInRange->GetActorLocation();
			FVector Location = GetActorLocation();

			bool bIsSamePolarity =
				VehicleInRange->GetMagneticPolarity() == MagneticPolarity;

			float LocationsDistance =
				FVector::Dist(VehicleInRangeLocation, Location);

			float CurveTime = LocationsDistance / ColliderRadius;

			UCurveFloat* Curve =
				bIsSamePolarity ? CurveVehicleRepulsion : CurveVehicleAttraction;

			float CurveFloatValue = Curve->GetFloatValue(CurveTime);

			FVector Force =
				(VehicleInRangeLocation - Location)
				* (bIsSamePolarity ? VehicleMagneticPower : -VehicleMagneticPower)
				* VehicleMagnetismScale
				* CurveFloatValue;

			VehicleInRangeMesh->AddForce(Force, NAME_None, true);
		}
	}
}

void ACPP_Vehicle::NotifyHit(UPrimitiveComponent* MyComp, AActor* Other, UPrimitiveComponent* OtherComp,
	bool bSelfMoved, FVector HitLocation, FVector HitNormal, FVector NormalImpulse, const FHitResult& Hit)
{
	if (!HasAuthority() || bCrashed || MyComp != Mesh || !IsValid(OtherComp))
	{
		return;
	}

	constexpr float CmPerSecondToKmh = 0.036f;
	const float IncomingSpeedKmh = FVector::DotProduct(PreImpactVelocity, -HitNormal) * CmPerSecondToKmh;
	float ImpactSpeedKmh = IncomingSpeedKmh;
	bool bOwnsImpactSound = true;
	if (ACPP_Vehicle* OtherVehicle = Cast<ACPP_Vehicle>(Other))
	{
		if (OtherVehicle == this || OtherVehicle->bCrashed || OtherComp != OtherVehicle->Mesh)
		{
			return;
		}

		const float OtherIncomingSpeedKmh = FVector::DotProduct(OtherVehicle->PreImpactVelocity, HitNormal) * CmPerSecondToKmh;
		ImpactSpeedKmh += OtherIncomingSpeedKmh;

		// A contact can notify both cars. Only one should play the attached FMOD event.
		bOwnsImpactSound = FMath::IsNearlyEqual(IncomingSpeedKmh, OtherIncomingSpeedKmh)
			? GetUniqueID() < OtherVehicle->GetUniqueID()
			: IncomingSpeedKmh > OtherIncomingSpeedKmh;

		constexpr float MinAttackerAdvantageKmh = 15.0f;
		if (IncomingSpeedKmh > 0.0f && ImpactSpeedKmh >= VehicleCrashSpeedKmh
			&& IncomingSpeedKmh - OtherIncomingSpeedKmh >= MinAttackerAdvantageKmh)
		{
			UE_LOG(LogTemp, Verbose, TEXT("%s rammed %s at %.0f km/h"), *GetName(), *OtherVehicle->GetName(), ImpactSpeedKmh);
			OtherVehicle->CrashVehicle();
		}
	}
	else
	{
		const bool bTrackSurface = OtherComp->GetCollisionObjectType() == ECC_WorldStatic
			|| OtherComp->Mobility == EComponentMobility::Static;
		constexpr float MaxWallNormalUpDot = 0.55f;
		if (!bTrackSurface || FMath::Abs(FVector::DotProduct(HitNormal, GetActorUpVector())) >= MaxWallNormalUpDot)
		{
			return;
		}

		if (ImpactSpeedKmh >= WallCrashSpeedKmh)
		{
			UE_LOG(LogTemp, Verbose, TEXT("%s hit a wall at %.0f km/h"), *GetName(), ImpactSpeedKmh);
			CrashVehicle();
		}
	}

	constexpr float MinSoundImpactKmh = 22.0f;
	constexpr float ImpactSoundCooldown = 0.35f;
	const float Time = GetWorld()->GetTimeSeconds();
	constexpr float ContactQuietTime = 0.5f;
	for (auto Contact = RecentImpactContacts.CreateIterator(); Contact; ++Contact)
	{
		if (!Contact.Key().IsValid() || Time - Contact.Value() >= ContactQuietTime)
		{
			Contact.RemoveCurrent();
		}
	}

	const TWeakObjectPtr<UObject> ContactObject = Other ? static_cast<UObject*>(Other) : OtherComp;
	if (float* LastContact = RecentImpactContacts.Find(ContactObject))
	{
		*LastContact = Time;
		return;
	}

	if (bOwnsImpactSound && ImpactSpeedKmh >= MinSoundImpactKmh && Time >= NextImpactSoundTime)
	{
		RecentImpactContacts.Add(ContactObject, Time);
		NextImpactSoundTime = Time + ImpactSoundCooldown;
		UE_LOG(LogTemp, VeryVerbose, TEXT("%s impact audio at %.0f km/h"), *GetName(), ImpactSpeedKmh);
		Super::NotifyHit(MyComp, Other, OtherComp, bSelfMoved, HitLocation, HitNormal, NormalImpulse, Hit);
	}
}

void ACPP_Vehicle::CrashVehicle()
{
	if (bCrashed)
	{
		return;
	}

	bCrashed = true;
	PreImpactVelocity = FVector::ZeroVector;
	ForceNetUpdate();

	// Apply collision changes outside the physics hit dispatch.
	GetWorldTimerManager().SetTimerForNextTick(this, &ACPP_Vehicle::OnRep_Crashed);
	GetWorldTimerManager().SetTimer(CrashRespawnTimer, this, &ACPP_Vehicle::RespawnAfterCrash, 0.8f, false);
	UE_LOG(LogTemp, Verbose, TEXT("%s crashed"), *GetName());
}

void ACPP_Vehicle::OnRep_Crashed()
{
	SetActorHiddenInGame(bCrashed);
	SetActorEnableCollision(!bCrashed);
}

FTransform ACPP_Vehicle::GetCrashRespawnTransform() const
{
	// BP_Checkpoint already records lastCheckpoint on the vehicle and provides RespawnArrow.
	static const FName LastCheckpointName(TEXT("lastCheckpoint"));
	static const FName RespawnArrowName(TEXT("RespawnArrow"));
	const FObjectPropertyBase* LastCheckpointProperty =
		FindFProperty<FObjectPropertyBase>(GetClass(), LastCheckpointName);
	const UObject* Checkpoint = LastCheckpointProperty
		? LastCheckpointProperty->GetObjectPropertyValue_InContainer(this)
		: nullptr;

	if (IsValid(Checkpoint))
	{
		const FObjectPropertyBase* RespawnArrowProperty =
			FindFProperty<FObjectPropertyBase>(Checkpoint->GetClass(), RespawnArrowName);
		if (RespawnArrowProperty)
		{
			const USceneComponent* RespawnArrow =
				Cast<USceneComponent>(RespawnArrowProperty->GetObjectPropertyValue_InContainer(Checkpoint));
			if (IsValid(RespawnArrow))
			{
				return RespawnArrow->GetComponentTransform();
			}
		}
	}

	return InitialSpawnTransform;
}

void ACPP_Vehicle::RespawnAfterCrash()
{
	TrackBoostUntil = 0.0;
	const FTransform Destination = GetCrashRespawnTransform();
	SetActorLocationAndRotation(Destination.GetLocation(), Destination.GetRotation(), false, nullptr, ETeleportType::TeleportPhysics);
	Mesh->SetPhysicsLinearVelocity(FVector::ZeroVector);
	Mesh->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
	OnBoostTimerEnd();
	GetWorldTimerManager().ClearTimer(BoostTimerHandle);
	bCrashed = false;
	OnRep_Crashed();
	ForceNetUpdate();
	UE_LOG(LogTemp, Verbose, TEXT("%s respawned at %s"), *GetName(), *Destination.GetLocation().ToString());
}

void ACPP_Vehicle::PossessedBy(AController* NewController)
{
	Super::PossessedBy(NewController);

	// Add Input Mapping Context
	if (APlayerController* PlayerController = Cast<APlayerController>(Controller))
	{
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PlayerController->GetLocalPlayer()))
		{
			Subsystem->AddMappingContext(DefaultMappingContext, 0);
		}
	}

	UE_LOG(LogTemp, Warning, TEXT("Vehicle %s PossessedBy -> %s"),
		*GetName(),
		*GetNameSafe(NewController));
}

// Setup Enhanced Input when the Pawn is ready for local player input
void ACPP_Vehicle::PawnClientRestart()
{
	Super::PawnClientRestart();

	APlayerController* PlayerController = Cast<APlayerController>(Controller);

	UE_LOG(LogTemp, Warning, TEXT(
		"PawnClientRestart %s - Controller: %s - LocalPlayer: %s"),
		*GetName(),
		*GetNameSafe(PlayerController),
		PlayerController ? *GetNameSafe(PlayerController->GetLocalPlayer()) : TEXT("None")
	);

	if (!PlayerController)
		return;

	ULocalPlayer* LocalPlayer = PlayerController->GetLocalPlayer();
	if (!LocalPlayer)
		return;

	if (UEnhancedInputLocalPlayerSubsystem* Subsystem =
		ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(LocalPlayer))
	{
		Subsystem->AddMappingContext(DefaultMappingContext, 0);

		UE_LOG(LogTemp, Warning, TEXT("Mapping Context ADDED for %s"), *GetName());
	}
}

// Called to bind functionality to input
void ACPP_Vehicle::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);

	// Set up Input Action bindings
	if (UEnhancedInputComponent* EnhancedInputComponent = CastChecked<UEnhancedInputComponent>(PlayerInputComponent))
	{
		// Bind Accelerate Input Action handler methods
		if (ActionAccelerate)
		{
			EnhancedInputComponent->BindAction(ActionAccelerate, ETriggerEvent::Triggered, this, &ACPP_Vehicle::Accelerate);
			EnhancedInputComponent->BindAction(ActionAccelerate, ETriggerEvent::Started, this, &ACPP_Vehicle::StartAccelerate);
			EnhancedInputComponent->BindAction(ActionAccelerate, ETriggerEvent::Completed, this, &ACPP_Vehicle::StopAccelerate);
		}

		// Bind Brake Input Action handler methods
		if (ActionBrake)
		{
			EnhancedInputComponent->BindAction(ActionBrake, ETriggerEvent::Started, this, &ACPP_Vehicle::StartBrake);
			EnhancedInputComponent->BindAction(ActionBrake, ETriggerEvent::Completed, this, &ACPP_Vehicle::StopBrake);
		}

		// Bind Steer Input Action handler methods
		if (ActionSteer)
		{
			EnhancedInputComponent->BindAction(ActionSteer, ETriggerEvent::Triggered, this, &ACPP_Vehicle::Steer);
			EnhancedInputComponent->BindAction(ActionSteer, ETriggerEvent::Canceled, this, &ACPP_Vehicle::StopSteer);
			EnhancedInputComponent->BindAction(ActionSteer, ETriggerEvent::Completed, this, &ACPP_Vehicle::StopSteer);
		}

		// Bind Toggle Polarity Input Action handler method
		if (ActionTogglePolarity)
			EnhancedInputComponent->BindAction(ActionTogglePolarity, ETriggerEvent::Started, this, &ACPP_Vehicle::TogglePolarity);
	}
}

// Collision Sphere overlap functions
void ACPP_Vehicle::OverlapBegin(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult)
{
	if (!OtherActor->ActorHasTag(FName("HoverVehicle"))) return;

	ACPP_Vehicle* Player = Cast<ACPP_Vehicle>(OtherActor);
	PlayersInRange.Add(Player);
}

void ACPP_Vehicle::OverlapEnd(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex)
{
	if (!OtherActor->ActorHasTag(FName("HoverVehicle"))) return;

	ACPP_Vehicle* Player = Cast<ACPP_Vehicle>(OtherActor);
	PlayersInRange.Remove(Player);
}

// Called during the Deceleration Timeline's update event
void ACPP_Vehicle::TimelineDecelerationUpdate(float Alpha)
{
	FVector Forward = Mesh->GetForwardVector();

	HandleAccelerate(
		Alpha,
		Forward
	);
}

void ACPP_Vehicle::UpdateCenterOfMass()
{
	FVector WorldLocation = Mesh->GetComponentLocation();
	FVector UpVector = Mesh->GetUpVector();

	FHitResult Hit;
	FVector LineTraceEndLocation = (UpVector * -HoverHeight * 100) + WorldLocation;
	UWorld* World = GetWorld();

	bool bHit = World->LineTraceSingleByChannel(Hit, WorldLocation, LineTraceEndLocation, ECC_Visibility);

	if (Hit.Distance <= HoverHeight)
	{
		CenterOfMassHeight = 100;
	}
	else
	{
		CenterOfMassHeight = 0;
	}
}

float ACPP_Vehicle::GetDistanceToMagnet()
{
	if (MagnetInRange == nullptr) return 0;

	FVector Location = GetActorLocation();
	FVector MagnetLocation = MagnetInRange->GetActorLocation();
	FVector VectorProjectionPlaneNormal = FVector(0, 0, 1);
	float LocationsDistance = FVector::Dist(FVector::VectorPlaneProject(Location, VectorProjectionPlaneNormal), FVector::VectorPlaneProject(MagnetLocation, VectorProjectionPlaneNormal));

	return LocationsDistance / MagnetInRange->ColliderRadius;
}

// Get Camera properties
float ACPP_Vehicle::GetCameraCurrentZoom()
{
	return CameraCurrentZoom;
}

float ACPP_Vehicle::GetInitialAccelerationSpeed()
{
	return InitialAccelerationSpeed;
}

// Get Magnetism properties
bool ACPP_Vehicle::GetCanSwitchPolarity()
{
	return bCanSwitchPolarity;
}

EMagneticPolarity ACPP_Vehicle::GetMagneticPolarity()
{
	return MagneticPolarity;
}

// Set Camera properties
void ACPP_Vehicle::SetCameraCurrentZoom(float Zoom)
{
	CameraCurrentZoom = Zoom;
}

void ACPP_Vehicle::SetCameraCurrentOffset(float Pitch)
{
	CameraCurrentOffset = Pitch;
}

// Set Magnetism properties
void ACPP_Vehicle::SetCanSwitchPolarity(bool bCanSwitch)
{
	bCanSwitchPolarity = bCanSwitch;
}

void ACPP_Vehicle::SetMagneticPolarity(EMagneticPolarity Polarity)
{
	MagneticPolarity = Polarity;
}

void ACPP_Vehicle::SetMagnetInRange(ACPP_Magnet* Magnet)
{
	MagnetInRange = Magnet;
}

void ACPP_Vehicle::UpdateAIPolarity()
{
	if (!IsValid(MagnetInRange))
	{
		AIPolarityMagnet.Reset();
		return;
	}

	static constexpr float SwitchChances[] = {0.25f, 0.50f, 0.75f};
	static constexpr float ReactionDelays[] = {0.65f, 0.40f, 0.25f};

	const float Now = GetWorld()->GetTimeSeconds();
	if (AIPolarityMagnet.Get() != MagnetInRange)
	{
		const int32 Difficulty = FMath::Clamp(AIDifficulty.GetValueOnGameThread(), 0, 2);
		AIPolarityMagnet = MagnetInRange;
		AIPolarityDecisionTime = Now + ReactionDelays[Difficulty];
		bAIWillUseMagnet = FMath::FRand() < SwitchChances[Difficulty];
	}

	if (!bAIWillUseMagnet || Now < AIPolarityDecisionTime || !bCanSwitchPolarity || !bIsInputActive
		|| MagneticPolarity == MagnetInRange->GetMagneticPolarity())
	{
		return;
	}

	// Repel only after passing the magnet so it pushes the bot forward.
	const FVector ToMagnet = MagnetInRange->GetActorLocation() - GetActorLocation();
	if (FVector::DotProduct(ToMagnet, Mesh->GetForwardVector()) >= 0.0f)
	{
		return;
	}

	bAIWillUseMagnet = false;
	TogglePolarity();
	UE_LOG(LogTemp, Verbose, TEXT("%s switched polarity at %s"), *GetName(), *MagnetInRange->GetName());
}

void ACPP_Vehicle::AIAccelerate(float Value)
{
	if (bCrashed) return;

	if (HasAuthority() && Controller && !IsPlayerControlled() && Value > 0.0f)
	{
		UpdateAIPolarity();
	}


	FVector ForwardVector = Mesh->GetForwardVector();

	HandleAccelerate(Value, ForwardVector);
}

void ACPP_Vehicle::AISteer(float Value)
{
	if (FMath::Abs(Value) < 0.1f)
	{
		StopSteer();
		return;
	}

	FVector RightVector = Mesh->GetRightVector();
	FVector LeftLocation = SteerLeftLocation->GetComponentLocation();
	FVector RightLocation = SteerRightLocation->GetComponentLocation();

	FVector Force =
		RightVector * SteeringRotationForce * (Value > 0 ? 1 : -1);

	FVector Location =
		Value > 0 ? RightLocation : LeftLocation;

	HandleSteer(Value, Force, Location);
}

// Accelerate Input Action handlers
void ACPP_Vehicle::Accelerate(const struct FInputActionInstance& Instance)
{
	if (bCrashed || !bIsInputActive) return;

	const float AccelerationValue = CurveAcceleration->GetFloatValue(Instance.GetElapsedTime()) * Instance.GetValue().Get<float>();
	FVector ForwardVector = Mesh->GetForwardVector();

	HandleAccelerate(AccelerationValue, ForwardVector);
}

void ACPP_Vehicle::ApplyTrackBoost(const FVector& Direction)
{
	if (!HasAuthority() || bCrashed || !bIsInputActive || !Mesh->IsSimulatingPhysics())
	{
		return;
	}

	const double Now = GetWorld()->GetTimeSeconds();
	const FVector TravelDirection = Direction.GetSafeNormal2D();
	const FVector Velocity = Mesh->GetPhysicsLinearVelocity();
	const double SpeedAlongStrip = FVector::DotProduct(Velocity, TravelDirection);
	if (Now < TrackBoostUntil || SpeedAlongStrip < 500.0 ||
		FVector::DotProduct(Velocity.GetSafeNormal2D(), TravelDirection) < 0.65)
	{
		return;
	}

	TrackBoostUntil = Now + 1.15;
	const double TargetSpeed = FMath::Min(SpeedAlongStrip + 1250.0, MaxDriveSpeed * 1.16);
	if (TargetSpeed > SpeedAlongStrip)
	{
		Mesh->AddImpulse(TravelDirection * (TargetSpeed - SpeedAlongStrip), NAME_None, true);
	}
}


void ACPP_Vehicle::HandleAccelerate_Implementation(float Acceleration, FVector Forward)
{
	if (bCrashed) return;

	FVector Velocity = Mesh->GetPhysicsLinearVelocity();

	float ForwardSpeed = FVector::DotProduct(Velocity, Forward);

	const float DriveSpeedLimit = GetWorld()->GetTimeSeconds() < TrackBoostUntil ? MaxDriveSpeed * 1.16f : MaxDriveSpeed;
	if (ForwardSpeed >= DriveSpeedLimit)
	{
		FVector SideVelocity = Velocity - (Forward * ForwardSpeed);

		FVector ClampedVelocity =
			SideVelocity + (Forward * DriveSpeedLimit);

		Mesh->SetPhysicsLinearVelocity(ClampedVelocity);

		return;
	}

	Mesh->AddForce(
		Forward * AccelerationSpeed * Acceleration,
		NAME_None,
		true
	);
}

void ACPP_Vehicle::StartAccelerate()
{
	if (bCrashed || !bIsInputActive) return;

	StopDeceleration();

	CameraCurrentZoom = MaxCameraZoom;
}

void ACPP_Vehicle::StopAccelerate(const struct FInputActionInstance& Instance)
{
	if (bCrashed || !bIsInputActive) return;

	const float AccelerationDuration = Instance.GetTriggeredTime();
	float DecelerationTimelinePlayRate = 1 / FMath::Clamp(AccelerationDuration, 0, MaxDecelerationDuration);

	CameraCurrentZoom = CameraInitialZoom;

	StartDeceleration(DecelerationTimelinePlayRate);
}

// Brake Input Action handlers
void ACPP_Vehicle::StartBrake()
{
	if (bCrashed || !bIsInputActive) return;

	AccelerationSpeed = 0;
	CameraCurrentZoom = CameraInitialZoom;
	CameraCurrentOffset = 0;
	
	StopDeceleration();
}

void ACPP_Vehicle::StopBrake()
{
	AccelerationSpeed = InitialAccelerationSpeed;
}

// Steer Input Action handlers
void ACPP_Vehicle::Steer(const struct FInputActionValue& Value)
{
	if (bCrashed || !bIsInputActive) return;

	const float SteerValue = Value.Get<float>();

	if (SteerValue < 0.1 && SteerValue > -0.1)
	{
		StopSteer();
		return;
	}

	CameraCurrentOffset = SteerValue > 0 ? MaxCameraOffset : -MaxCameraOffset;

	FVector RightVector = Mesh->GetRightVector();
	FVector LeftLocation = SteerLeftLocation->GetComponentLocation();
	FVector RightLocation = SteerRightLocation->GetComponentLocation();
	FVector Force = RightVector * SteeringRotationForce * (SteerValue > 0 ? 1 : -1);
	FVector Location = SteerValue > 0 ? RightLocation : LeftLocation;

	HandleSteer(SteerValue, Force, Location);
}

void ACPP_Vehicle::HandleSteer_Implementation(float Steer, FVector Force, FVector Location)
{
	if (bCrashed) return;

	Mesh->AddTorqueInDegrees(FVector(0, 0, Steer * SteeringSpeed), NAME_None, true);
	Mesh->AddForceAtLocation(Force, Location);
}

void ACPP_Vehicle::StopSteer()
{
	CameraCurrentOffset = 0;
}

// Toggle Polarity Input Action handler
void ACPP_Vehicle::TogglePolarity()
{
	if (bCrashed || !bCanSwitchPolarity || !bIsInputActive) return;

	EMagneticPolarity NewPolarity = MagneticPolarity == EMagneticPolarity::POSITIVE ? EMagneticPolarity::NEGATIVE : EMagneticPolarity::POSITIVE;
	UMaterialInterface* MatPos = MaterialPositive != nullptr ? MaterialPositive : MaterialPositiveFallback;
	UMaterialInterface* MatNeg = MaterialNegative != nullptr ? MaterialNegative : MaterialNegativeFallback;
	UMaterialInterface* NewMaterial = NewPolarity == EMagneticPolarity::POSITIVE ? MatPos : MatNeg;

	HandleTogglePolarity(NewPolarity, NewMaterial);
	OnPolarityToggle();

	bCanSwitchPolarity = false;
	GetWorld()->GetTimerManager().SetTimer(PolarityTimerHandle, this, &ACPP_Vehicle::OnPolarityTimerEnd, 1, false, PolarityDelay);

	if (MagnetInRange == nullptr) return;
	if (MagnetInRange->GetMagneticPolarity() == NewPolarity)
	{
		float BoostDistance = GetDistanceToMagnet();
		float BoostMultiplier = CurveBoostMultiplier->GetFloatValue(BoostDistance);
		float BoostDuration = CurveBoostDuration->GetFloatValue(BoostDistance);
		float FieldOfViewMultiplier = CurveFieldOfView->GetFloatValue(BoostDistance);
		float AddedBlur = CurveBlur->GetFloatValue(BoostDistance);
		float NewAccelerationSpeed = AccelerationSpeed * BoostMultiplier;
		float NewCameraZoom = CameraCurrentZoom * BoostMultiplier;
		float NewFieldOfView = CameraCurrentFieldOfView * FieldOfViewMultiplier;
		float NewBlur = CameraCurrentBlur + AddedBlur;

		AccelerationSpeed = NewAccelerationSpeed > MaxBoostAccelerationSpeed ? MaxBoostAccelerationSpeed : NewAccelerationSpeed;
		CameraCurrentZoom = NewCameraZoom > MaxBoostCameraZoom ? MaxBoostCameraZoom : NewCameraZoom;
		CameraCurrentFieldOfView = NewFieldOfView > MaxCameraFieldOfView ? MaxCameraFieldOfView : NewFieldOfView;
		CameraCurrentBlur = NewBlur > MaxCameraBlur ? MaxCameraBlur : NewBlur;

		OnBoost();
		GetWorld()->GetTimerManager().SetTimer(BoostTimerHandle, this, &ACPP_Vehicle::OnBoostTimerEnd, 1, false, BoostDuration);
	}
	else
	{
		AccelerationSpeed = InitialAccelerationSpeed;
	}
}

void ACPP_Vehicle::HandleTogglePolarity_Implementation(EMagneticPolarity NewPolarity, UMaterialInterface* NewMaterial)
{
	MagneticPolarity = NewPolarity;
	Mesh->SetMaterial(2, NewMaterial);
	Mesh->SetMaterial(4, NewMaterial);

	HandleTogglePolarityServer(NewPolarity, NewMaterial);
}

void ACPP_Vehicle::HandleTogglePolarityServer_Implementation(EMagneticPolarity NewPolarity, UMaterialInterface* NewMaterial)
{
	MagneticPolarity = NewPolarity;
	Mesh->SetMaterial(2, NewMaterial);
	Mesh->SetMaterial(4, NewMaterial);
}

void ACPP_Vehicle::OnPolarityTimerEnd()
{
	bCanSwitchPolarity = true;
}

// Reset Acceleration Speed and Spring Arm Length when boost ends
void ACPP_Vehicle::OnBoostTimerEnd()
{
	AccelerationSpeed = InitialAccelerationSpeed;
	CameraCurrentZoom = MaxCameraZoom;
	CameraCurrentFieldOfView = CameraInitialFieldOfView;
	CameraCurrentBlur = CameraInitialBlur;

	OnBoostEnd();
}
