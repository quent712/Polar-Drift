#include "ican_car_game.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Button.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Framework/Application/IInputProcessor.h"
#include "Framework/Application/SlateApplication.h"
#include "Layout/WidgetPath.h"
#include "Modules/ModuleManager.h"
#include "Widgets/SViewport.h"

namespace
{
	struct FMenuFocusRule
	{
		const TCHAR* WidgetClass;
		const TCHAR* InitialControl;
		const TCHAR* BackButton;
	};

	// Child screens take precedence when their parent remains in the viewport.
	const FMenuFocusRule MenuFocusRules[] = {
		{TEXT("W_ControlsScreen_C"), TEXT("ButtonBack"), TEXT("ButtonBack")},
		{TEXT("W_GameSettings_C"), TEXT("ResolutionNext"), TEXT("ButtonBack")},
		{TEXT("W_CreateServerMenu_C"), TEXT("ButtonCreate"), TEXT("ButtonBack")},
		{TEXT("W_ServerListMenu_C"), TEXT("ButtonRefresh"), TEXT("ButtonBack")},
		{TEXT("W_LocalMenu_C"), TEXT("ButtonSolo"), TEXT("ButtonBack")},
		{TEXT("W_IngameMenu_C"), TEXT("ButtonResume"), TEXT("ButtonResume")},
		{TEXT("W_RankingsList_C"), TEXT("ButtonEnd"), nullptr},
		{TEXT("W_Lobby_C"), TEXT("ButtonStart"), nullptr},
		{TEXT("W_MainMenu_C"), TEXT("ButtonLocal"), nullptr},
	};

	bool GetVisiblePath(FSlateApplication& Slate, const TSharedPtr<SWidget>& Widget, FWidgetPath& Path)
	{
		if (!Widget || !Slate.GeneratePathToWidgetUnchecked(Widget.ToSharedRef(), Path))
		{
			return false;
		}

		for (int32 Index = 0; Index < Path.Widgets.Num(); ++Index)
		{
			if (!Path.Widgets[Index].Widget->IsEnabled())
			{
				return false;
			}
		}
		return true;
	}

	class FPolarMenuInput : public IInputProcessor
	{
	public:
		void Tick(float DeltaTime, FSlateApplication& Slate, TSharedRef<ICursor> Cursor) override {}

		bool HandleKeyDownEvent(FSlateApplication& Slate, const FKeyEvent& Event) override
		{
			const bool bNavigate = Slate.GetNavigationDirectionFromKey(Event) != EUINavigation::Invalid;
			const EUINavigationAction Action = Slate.GetNavigationActionFromKey(Event);
			if (!bNavigate && Action == EUINavigationAction::Invalid)
			{
				return false;
			}
			return RouteMenuInput(Slate, Event.GetUserIndex(), bNavigate, Action, Event.IsRepeat());
		}

		bool HandleAnalogInputEvent(FSlateApplication& Slate, const FAnalogInputEvent& Event) override
		{
			const FKey Key = Event.GetKey();
			if ((Key != EKeys::Gamepad_LeftX && Key != EKeys::Gamepad_LeftY) || FMath::Abs(Event.GetAnalogValue()) < 0.5f)
			{
				return false;
			}
			return RouteMenuInput(Slate, Event.GetUserIndex(), true, EUINavigationAction::Invalid, false);
		}

	private:
		bool RouteMenuInput(FSlateApplication& Slate, uint32 UserIndex, bool bNavigate, EUINavigationAction Action, bool bRepeat)
		{
			UGameViewportClient* Viewport = GEngine ? GEngine->GameViewport : nullptr;
			if (!Viewport || !Viewport->GetWorld() || Slate.AnyMenusVisible())
			{
				return false;
			}

			const TSharedPtr<SViewport> ViewportWidget = Viewport->GetGameViewportWidget();
			if (!ViewportWidget || Viewport->GetWindow() != Slate.GetActiveTopLevelWindow())
			{
				return false;
			}

			const TSharedPtr<SWidget> Focus = Slate.GetUserFocusedWidget(UserIndex);
			FWidgetPath FocusPath;
			const bool bHasFocusPath = GetVisiblePath(Slate, Focus, FocusPath);
			if (bHasFocusPath && !FocusPath.ContainsWidget(ViewportWidget.Get()))
			{
				return false;
			}

			TArray<UUserWidget*> TopLevelWidgets;
			UWidgetBlueprintLibrary::GetAllWidgetsOfClass(Viewport, TopLevelWidgets, UUserWidget::StaticClass());
			for (const FMenuFocusRule& Rule : MenuFocusRules)
			{
				for (UUserWidget* Menu : TopLevelWidgets)
				{
					FWidgetPath MenuPath;
					if (Menu->GetClass()->GetFName() == FName(Rule.WidgetClass) && Menu->WidgetTree
						&& GetVisiblePath(Slate, Menu->GetCachedWidget(), MenuPath)
						&& MenuPath.ContainsWidget(ViewportWidget.Get()))
					{
						const bool bFocusInMenu = bHasFocusPath && FocusPath.ContainsWidget(Menu->GetCachedWidget().Get());
						return HandleMenu(Slate, UserIndex, *Menu, Rule, bFocusInMenu, bNavigate, Action, bRepeat);
					}
				}
			}
			return false;
		}

		bool HandleMenu(FSlateApplication& Slate, uint32 UserIndex, UUserWidget& Menu, const FMenuFocusRule& Rule,
			bool bFocusInMenu, bool bNavigate, EUINavigationAction Action, bool bRepeat)
		{
			if (Action == EUINavigationAction::Back)
			{
				UButton* Back = Rule.BackButton ? Cast<UButton>(Menu.WidgetTree->FindWidget(FName(Rule.BackButton))) : nullptr;
				FWidgetPath BackPath;
				if (Back && GetVisiblePath(Slate, Back->GetCachedWidget(), BackPath))
				{
					if (!bRepeat)
					{
						Back->OnClicked.Broadcast();
					}
					return true;
				}
				return false;
			}

			TSharedPtr<SWidget> FirstControl;
			TSharedPtr<SWidget> PreferredControl;
			Menu.WidgetTree->ForEachWidgetAndDescendants([&](UWidget* Control)
			{
				const TSharedPtr<SWidget> Widget = Control->GetCachedWidget();
				FWidgetPath ControlPath;
				if (!GetVisiblePath(Slate, Widget, ControlPath))
				{
					return;
				}

				if (Widget->SupportsKeyboardFocus())
				{
					if (!FirstControl)
					{
						FirstControl = Widget;
					}
					if (Control->GetFName() == FName(Rule.InitialControl))
					{
						PreferredControl = Widget;
					}
				}
			});

			const TSharedPtr<SWidget> Focus = Slate.GetUserFocusedWidget(UserIndex);
			if (bFocusInMenu && Focus && Focus.Get() != Menu.GetCachedWidget().Get() && Focus->SupportsKeyboardFocus())
			{
				return false;
			}

			const TSharedPtr<SWidget> Target = PreferredControl ? PreferredControl : FirstControl;
			// A directional input wakes up focus. Accept can then use Slate's native button handling.
			const bool bRestored = Target && Slate.SetUserFocus(UserIndex, Target, EFocusCause::Navigation);
			return bRestored && bNavigate;
		}
	};

	class FPolarDriftModule : public FDefaultGameModuleImpl
	{
	public:
		void StartupModule() override
		{
			if (FSlateApplication::IsInitialized())
			{
				MenuInput = MakeShared<FPolarMenuInput>();
				FSlateApplication::Get().RegisterInputPreProcessor(MenuInput);
			}
		}

		void ShutdownModule() override
		{
			if (MenuInput && FSlateApplication::IsInitialized())
			{
				FSlateApplication::Get().UnregisterInputPreProcessor(MenuInput);
			}
			MenuInput.Reset();
		}

	private:
		TSharedPtr<FPolarMenuInput> MenuInput;
	};
}

IMPLEMENT_PRIMARY_GAME_MODULE(FPolarDriftModule, ican_car_game, "ican_car_game");
