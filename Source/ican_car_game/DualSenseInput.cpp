#include "DualSenseInput.h"

#if PLATFORM_WINDOWS
#include "IInputDeviceModule.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Framework/Application/SlateApplication.h"
#include "GenericPlatform/GenericPlatformInputDeviceMapper.h"
#include "Layout/WidgetPath.h"
#include "Widgets/SViewport.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/PlatformApplicationMisc.h"
#include "Windows/WindowsHWrapper.h"

namespace
{
	struct FDualSenseState
	{
		float Axes[6] = {};
		uint16 Buttons = 0;
	};

	const FName* const AxisKeys[] = {
		&FGamepadKeyNames::LeftAnalogX, &FGamepadKeyNames::LeftAnalogY,
		&FGamepadKeyNames::RightAnalogX, &FGamepadKeyNames::RightAnalogY,
		&FGamepadKeyNames::LeftTriggerAnalog, &FGamepadKeyNames::RightTriggerAnalog
	};

	const FName* const ButtonKeys[] = {
		&FGamepadKeyNames::FaceButtonLeft, &FGamepadKeyNames::FaceButtonBottom,
		&FGamepadKeyNames::FaceButtonRight, &FGamepadKeyNames::FaceButtonTop,
		&FGamepadKeyNames::LeftShoulder, &FGamepadKeyNames::RightShoulder,
		&FGamepadKeyNames::LeftTriggerThreshold, &FGamepadKeyNames::RightTriggerThreshold,
		&FGamepadKeyNames::SpecialLeft, &FGamepadKeyNames::SpecialRight,
		&FGamepadKeyNames::LeftThumb, &FGamepadKeyNames::RightThumb,
		&FGamepadKeyNames::DPadUp, &FGamepadKeyNames::DPadRight,
		&FGamepadKeyNames::DPadDown, &FGamepadKeyNames::DPadLeft
	};

	constexpr float StickAxis(uint8 Value)
	{
		return Value >= 120 && Value <= 136 ? 0.0f : (Value < 128 ? (Value - 128) / 128.0f : (Value - 128) / 127.0f);
	}

	// DualSense reports: USB 0x01, Bluetooth compact 0x01, Bluetooth full 0x31.
	constexpr bool ReadReport(const uint8* Data, uint32 Size, bool bBluetooth, FDualSenseState& Result)
	{
		if (Size == 0 || (Data[0] != 0x01 && Data[0] != 0x31))
		{
			return false;
		}

		const bool bCompact = Data[0] == 0x01 && (bBluetooth || Size == 10);
		const uint32 PayloadOffset = Data[0] == 0x31 ? 2 : 1;
		const uint32 ButtonOffset = bCompact ? 4 : 7;
		const uint32 TriggerOffset = bCompact ? 7 : 4;
		if (Size < PayloadOffset + (bCompact ? 9 : 10))
		{
			return false;
		}

		const uint8* Payload = Data + PayloadOffset;
		Result.Axes[0] = StickAxis(Payload[0]);
		Result.Axes[1] = -StickAxis(Payload[1]);
		Result.Axes[2] = StickAxis(Payload[2]);
		Result.Axes[3] = -StickAxis(Payload[3]);
		Result.Axes[4] = Payload[TriggerOffset] / 255.0f;
		Result.Axes[5] = Payload[TriggerOffset + 1] / 255.0f;

		const uint8 FaceAndHat = Payload[ButtonOffset];
		const uint8 ShouldersAndMenu = Payload[ButtonOffset + 1];
		const uint8 Hat = FaceAndHat & 0x0F;
		constexpr uint16 HatButtons[] = {
			0x1000, 0x3000, 0x2000, 0x6000, 0x4000, 0xC000, 0x8000, 0x9000
		};
		Result.Buttons = (FaceAndHat >> 4) | (ShouldersAndMenu << 4) | (Hat < 8 ? HatButtons[Hat] : 0);
		return true;
	}

	constexpr bool VerifyReportFormats()
	{
		uint8 Usb[64] = {0x01, 255, 0, 128, 128, 0, 255, 0, 0x21, 0x20};
		uint8 Bluetooth[78] = {0x31, 0, 255, 0, 128, 128, 0, 255, 0, 0x21, 0x20};
		uint8 Compact[78] = {0x01, 255, 0, 128, 128, 0x21, 0x20, 0, 0, 255};
		const uint8 IdleBluetooth[78] = {0x01, 0x80, 0x7F, 0x80, 0x7F, 0x08, 0x00, 0x30};
		FDualSenseState State;
		const auto Verify = [&State](const uint8* Data, uint32 Size, bool bBluetooth) constexpr
		{
			return ReadReport(Data, Size, bBluetooth, State)
				&& State.Axes[0] == 1.0f && State.Axes[1] == 1.0f && State.Axes[5] == 1.0f
				&& State.Buttons == 0x3202;
		};
		if (!ReadReport(IdleBluetooth, sizeof(IdleBluetooth), true, State) || State.Buttons != 0)
		{
			return false;
		}
		for (float Axis : State.Axes)
		{
			if (Axis != 0.0f) return false;
		}
		return Verify(Usb, sizeof(Usb), false) && Verify(Bluetooth, sizeof(Bluetooth), true)
			&& Verify(Compact, 10, true) && Verify(Compact, sizeof(Compact), true) && !ReadReport(Usb, 6, false, State);
	}

	static_assert(VerifyReportFormats(), "DualSense report layouts must map to the same Unreal controls");

	struct FDualSensePad
	{
		~FDualSensePad()
		{
			if (bReadPending)
			{
				CancelIoEx(File, &Operation);
				DWORD Unused = 0;
				GetOverlappedResult(File, &Operation, &Unused, 1);
			}
			if (Operation.hEvent)
			{
				CloseHandle(Operation.hEvent);
			}
			if (File != INVALID_HANDLE_VALUE)
			{
				CloseHandle(File);
			}
		}

		FString Path;
		HANDLE File = INVALID_HANDLE_VALUE;
		OVERLAPPED Operation = {};
		uint8 Buffer[128] = {};
		FDualSenseState State;
		int32 InputPriority = 0;
		bool bReadPending = false;
		bool bBluetooth = false;
		bool bHasReport = false;
	};

	class FDualSenseInput final : public IInputDevice
	{
	public:
		explicit FDualSenseInput(const TSharedRef<FGenericApplicationMessageHandler>& InHandler)
			: Handler(InHandler)
		{
			if (FParse::Param(FCommandLine::Get(), TEXT("DualSenseDiagnostics")))
			{
				IFileManager::Get().MakeDirectory(*FPaths::ProjectLogDir(), true);
				DiagnosticPath = FPaths::ProjectLogDir() / TEXT("DualSense.log");
				FFileHelper::SaveStringToFile(TEXT("DualSense reader started\n"), *DiagnosticPath);
			}
		}

	private:
		void WriteDiagnostic(const FString& Text) const
		{
			if (!DiagnosticPath.IsEmpty())
			{
				FFileHelper::SaveStringToFile(Text + LINE_TERMINATOR, *DiagnosticPath,
					FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), FILEWRITE_Append);
			}
		}

		void FindPads()
		{
			UINT Count = 0;
			if (GetRawInputDeviceList(nullptr, &Count, sizeof(RAWINPUTDEVICELIST)) == UINT(-1) || Count == 0)
			{
				return;
			}

			TArray<RAWINPUTDEVICELIST> Devices;
			Devices.SetNumUninitialized(Count);
			const UINT Found = GetRawInputDeviceList(Devices.GetData(), &Count, sizeof(RAWINPUTDEVICELIST));
			if (Found == UINT(-1))
			{
				return;
			}

			for (UINT Index = 0; Index < Found; ++Index)
			{
				const RAWINPUTDEVICELIST& Entry = Devices[Index];
				if (Entry.dwType != RIM_TYPEHID)
				{
					continue;
				}

				WCHAR Path[1024] = {};
				UINT PathLength = UE_ARRAY_COUNT(Path);
				if (GetRawInputDeviceInfoW(Entry.hDevice, RIDI_DEVICENAME, Path, &PathLength) == UINT(-1))
				{
					continue;
				}

				const bool bBluetooth = FCString::Strifind(Path, TEXT("VID&0002054C")) != nullptr;
				const bool bUsb = FCString::Strifind(Path, TEXT("VID_054C")) != nullptr;
				const bool bDualSense = FCString::Strifind(Path, TEXT("PID&0CE6")) || FCString::Strifind(Path, TEXT("PID_0CE6"))
					|| FCString::Strifind(Path, TEXT("PID&0DF2")) || FCString::Strifind(Path, TEXT("PID_0DF2"));
				if ((!bBluetooth && !bUsb) || !bDualSense || Pads.ContainsByPredicate([Path](const auto& Pad)
					{ return Pad->Path.Equals(Path, ESearchCase::IgnoreCase); }))
				{
					continue;
				}

				auto Pad = MakeUnique<FDualSensePad>();
				Pad->File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
					OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
				if (Pad->File == INVALID_HANDLE_VALUE)
				{
					continue;
				}

				Pad->Operation.hEvent = CreateEventW(nullptr, 1, 0, nullptr);
				if (!Pad->Operation.hEvent)
				{
					continue;
				}

				Pad->Path = Path;
				Pad->bBluetooth = bBluetooth;
				WriteDiagnostic(bBluetooth ? TEXT("Opened DualSense over Bluetooth") : TEXT("Opened DualSense over USB"));
				Pads.Add(MoveTemp(Pad));
			}
		}

		bool PollPad(FDualSensePad& Pad)
		{
			for (int32 Index = 0; Index < 16; ++Index)
			{
				DWORD Bytes = 0;
				if (Pad.bReadPending)
				{
					if (!GetOverlappedResult(Pad.File, &Pad.Operation, &Bytes, 0))
					{
						return GetLastError() == ERROR_IO_INCOMPLETE;
					}
					Pad.bReadPending = false;
				}
				else
				{
					ResetEvent(Pad.Operation.hEvent);
					if (!ReadFile(Pad.File, Pad.Buffer, sizeof(Pad.Buffer), &Bytes, &Pad.Operation))
					{
						Pad.bReadPending = GetLastError() == ERROR_IO_PENDING;
						return Pad.bReadPending;
					}
				}

				if (Bytes == 0)
				{
					return false;
				}
				const FDualSenseState Previous = Pad.State;
				if (!ReadReport(Pad.Buffer, Bytes, Pad.bBluetooth, Pad.State))
				{
					continue;
				}

				if (!Pad.bHasReport)
				{
					Pad.bHasReport = true;
					WriteDiagnostic(FString::Printf(TEXT("Decoded %s HID report 0x%02X (%lu bytes)"),
						Pad.bBluetooth ? TEXT("Bluetooth") : TEXT("USB"), Pad.Buffer[0], Bytes));
				}

				if ((Pad.State.Buttons & ~Previous.Buttons) != 0)
				{
					Pad.InputPriority = 3;
				}
				else if ((Pad.State.Axes[4] > 0.1f && Previous.Axes[4] <= 0.1f)
					|| (Pad.State.Axes[5] > 0.1f && Previous.Axes[5] <= 0.1f))
				{
					Pad.InputPriority = FMath::Max(Pad.InputPriority, 2);
				}
				else if (!HasInput(Previous) && HasInput(Pad.State))
				{
					Pad.InputPriority = FMath::Max(Pad.InputPriority, 1);
				}
			}
			return true;
		}

		static bool HasInput(const FDualSenseState& State)
		{
			if (State.Buttons)
			{
				return true;
			}
			for (float Axis : State.Axes)
			{
				if (FMath::Abs(Axis) > 0.1f)
				{
					return true;
				}
			}
			return false;
		}

	public:
		void Tick(float DeltaTime) override
		{
			const double Now = FPlatformTime::Seconds();
			if (Now >= NextDiscovery)
			{
				NextDiscovery = Now + 1.0;
				FindPads();
			}

			for (int32 Index = Pads.Num() - 1; Index >= 0; --Index)
			{
				Pads[Index]->InputPriority = 0;
				if (!PollPad(*Pads[Index]))
				{
					if (ActivePad == Pads[Index].Get())
					{
						ActivePad = nullptr;
					}
					Pads.RemoveAtSwap(Index);
				}
			}

			int32 Priority = ActivePad ? ActivePad->InputPriority : 0;
			for (const auto& Pad : Pads)
			{
				if (Pad->InputPriority > Priority)
				{
					Priority = Pad->InputPriority;
					ActivePad = Pad.Get();
				}
			}
		}

		void SetMessageHandler(const TSharedRef<FGenericApplicationMessageHandler>& InHandler) override
		{
			Handler = InHandler;
		}

		bool IsGamepadAttached() const override
		{
			return Pads.ContainsByPredicate([](const auto& Pad) { return Pad->bHasReport; });
		}

		bool Exec(UWorld*, const TCHAR*, FOutputDevice&) override { return false; }
		void SetChannelValue(int32, FForceFeedbackChannelType, float) override {}
		void SetChannelValues(int32, const FForceFeedbackValues&) override {}
		bool SupportsForceFeedback(int32) override { return false; }

		void SendControllerEvents() override
		{
			if (!FSlateApplication::IsInitialized())
			{
				return;
			}

			const double Now = FPlatformTime::Seconds();

			UGameViewportClient* Viewport = GEngine ? GEngine->GameViewport : nullptr;
			FSlateApplication& Slate = FSlateApplication::Get();
			const TSharedPtr<SWindow> GameWindow = Viewport ? Viewport->GetWindow() : nullptr;
			const TSharedPtr<FGenericWindow> NativeWindow = GameWindow ? GameWindow->GetNativeWindow() : nullptr;
			const HWND GameHandle = NativeWindow ? static_cast<HWND>(NativeWindow->GetOSWindowHandle()) : nullptr;
			bool bGameFocused = Viewport && FPlatformApplicationMisc::IsThisApplicationForeground();
			if (bGameFocused && GIsEditor)
			{
				bGameFocused = GameHandle && GetForegroundWindow() == GameHandle;
				const TSharedPtr<SWidget> Focus = Slate.GetUserFocusedWidget(0);
				FWidgetPath Path;
				if (Focus && Slate.GeneratePathToWidgetUnchecked(Focus.ToSharedRef(), Path))
				{
					bGameFocused = bGameFocused && (Path.ContainsWidget(Viewport->GetGameViewportWidget().Get()) || Slate.AnyMenusVisible());
				}
			}
			const FDualSenseState State = bGameFocused && ActivePad ? ActivePad->State : FDualSenseState{};
			if (!IsGamepadAttached() && !HasInput(Sent))
			{
				return;
			}

			auto& Mapper = IPlatformInputDeviceMapper::Get();
			FPlatformUserId User = Mapper.GetPrimaryPlatformUser();
			FInputDeviceId Device = INPUTDEVICEID_NONE;
			Mapper.RemapControllerIdToPlatformUserAndDevice(0, User, Device);
			if (!Device.IsValid())
			{
				return;
			}

						if (!DiagnosticPath.IsEmpty() && !bLoggedKeyNames)
			{
				bLoggedKeyNames = true;
				WriteDiagnostic(FString::Printf(TEXT("Resolved controller keys: %s, %s"),
					*ButtonKeys[1]->ToString(), *AxisKeys[5]->ToString()));
			}
			const int32 SlateUser = Slate.GetUserIndexForInputDevice(Device).Get(0);
			if (bGameFocused && HasInput(State) && !Slate.GetUserFocusedWidget(SlateUser))
			{
				Slate.SetUserFocusToGameViewport(SlateUser, EFocusCause::Navigation);
			}

			for (int32 Index = 0; Index < UE_ARRAY_COUNT(AxisKeys); ++Index)
			{
				if (State.Axes[Index] != Sent.Axes[Index] || FMath::Abs(State.Axes[Index]) > 0.1f)
				{
					const bool bHandled = Handler->OnControllerAnalog(*AxisKeys[Index], User, Device, State.Axes[Index]);
					if (!DiagnosticPath.IsEmpty() && FMath::Abs(State.Axes[Index]) > 0.1f && FMath::Abs(Sent.Axes[Index]) <= 0.1f)
					{
						WriteDiagnostic(FString::Printf(TEXT("%s %s axis for player %d (handled: %d)"),
							ActivePad->bBluetooth ? TEXT("Bluetooth") : TEXT("USB"), *AxisKeys[Index]->ToString(), SlateUser, bHandled));
					}
				}
			}
			for (int32 Index = 0; Index < UE_ARRAY_COUNT(ButtonKeys); ++Index)
			{
				const uint16 Bit = 1u << Index;
				const bool bHeld = (State.Buttons & Bit) != 0;
				const bool bWasHeld = (Sent.Buttons & Bit) != 0;
				if (bHeld && (!bWasHeld || (Index >= 12 && Now >= RepeatAt[Index])))
				{
					const bool bHandled = Handler->OnControllerButtonPressed(*ButtonKeys[Index], User, Device, bWasHeld);
					if (!DiagnosticPath.IsEmpty() && !bWasHeld)
					{
						WriteDiagnostic(FString::Printf(TEXT("%s %s pressed for player %d (handled: %d)"),
							ActivePad->bBluetooth ? TEXT("Bluetooth") : TEXT("USB"), *ButtonKeys[Index]->ToString(), SlateUser, bHandled));
					}
					RepeatAt[Index] = Now + (bWasHeld ? 0.1 : 0.25);
				}
				else if (!bHeld && bWasHeld)
				{
					Handler->OnControllerButtonReleased(*ButtonKeys[Index], User, Device, false);
				}
			}
			Sent = State;
		}

	private:
		TSharedRef<FGenericApplicationMessageHandler> Handler;
		FString DiagnosticPath;
		TArray<TUniquePtr<FDualSensePad>> Pads;
		FDualSensePad* ActivePad = nullptr;
		double NextDiscovery = 0.0;
		FDualSenseState Sent;
		double RepeatAt[UE_ARRAY_COUNT(ButtonKeys)] = {};
		bool bLoggedKeyNames = false;
	};

	class FDualSenseDeviceModule final : public IInputDeviceModule
	{
		TSharedPtr<IInputDevice> CreateInputDevice(const TSharedRef<FGenericApplicationMessageHandler>& InHandler) override
		{
			return MakeShared<FDualSenseInput>(InHandler);
		}
	};

	TUniquePtr<FDualSenseDeviceModule> DualSenseModule;
}

void StartDualSenseInput()
{
	if (!FParse::Param(FCommandLine::Get(), TEXT("NoNativeDualSense")))
	{
		DualSenseModule = MakeUnique<FDualSenseDeviceModule>();
		DualSenseModule->StartupModule();
	}
}

void StopDualSenseInput()
{
	if (DualSenseModule)
	{
		IModularFeatures::Get().UnregisterModularFeature(IInputDeviceModule::GetModularFeatureName(), DualSenseModule.Get());
		DualSenseModule.Reset();
	}
}
#endif
