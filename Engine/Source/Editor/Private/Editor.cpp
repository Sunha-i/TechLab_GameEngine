#include "pch.h"
#include "Editor/Public/Editor.h"
#include "Editor/Public/Camera.h"
#include "Editor/Public/Viewport.h"
#include "Render/Renderer/Public/Renderer.h"
#include "Render/UI/Widget/Public/FPSWidget.h"
#include "Render/UI/Widget/Public/SceneHierarchyWidget.h"
#include "Render/UI/Widget/Public/SplitterDebugWidget.h"
#include "Render/UI/Widget/Public/CameraControlWidget.h"
#include "Render/UI/Widget/Public/ViewportMenuBarWidget.h"
#include "Manager/Level/Public/LevelManager.h"
#include "Manager/UI/Public/UIManager.h"
#include "Manager/Input/Public/InputManager.h"
#include "Manager/Config/Public/ConfigManager.h"
#include "Manager/Time/Public/TimeManager.h"
#include "Component/Public/PrimitiveComponent.h"
#include "Component/Public/BillBoardComponent.h"
#include "Level/Public/Level.h"
#include "Global/Quaternion.h"
#include "Utility/Public/ScopeCycleCounter.h"
#include "Utility/Public/BVH.h"

UEditor::UEditor()
{
	const TArray<float>& SplitterRatio = UConfigManager::GetInstance().GetSplitterRatio();

	// ConfigManager에서 불러온 비율을 먼저 Saved 비율로 저장 (멀티모드 복원용)
	SavedRootRatio = SplitterRatio[0];
	SavedLeftRatio = SplitterRatio[1];
	SavedRightRatio = SplitterRatio[2];

	// 스플리터에도 적용
	RootSplitter.SetRatio(SplitterRatio[0]);
	LeftSplitter.SetRatio(SplitterRatio[1]);
	RightSplitter.SetRatio(SplitterRatio[2]);

	auto& UIManager = UUIManager::GetInstance();

	if (auto* FPSWidget = reinterpret_cast<UFPSWidget*>(UIManager.FindWidget("FPS Widget")))
	{
		FPSWidget->SetBatchLine(&BatchLines);
	}

	// Splitter UI에게 Splitter 정보를 전달합니다.
	if (auto* SplitterWidget = reinterpret_cast<USplitterDebugWidget*>(UIManager.FindWidget("Splitter Widget")))
	{
		SplitterWidget->SetSplitters(&RootSplitter, &LeftSplitter, &RightSplitter);
	}

	if (auto* ViewportWidget = reinterpret_cast<UViewportMenuBarWidget*>(UIManager.FindWidget("ViewportMenuBar Widget")))
	{
		ViewportWidget->SetEdtior(this);
	}

	InitializeLayout();
	// 초기 상태를 싱글 뷰포트 모드로 설정 (첫 번째 뷰포트 표시)
	// TODO: ConfigManager에서 초기 뷰포트 모드 설정을 읽어오도록 개선 필요
	// 저장된 멀티모드 비율은 유지하면서 싱글모드로 시작
	SetSingleViewportLayout(0);
}

UEditor::~UEditor()
{
	UConfigManager::GetInstance().SetSplitterRatio(RootSplitter.GetRatio(), LeftSplitter.GetRatio(), RightSplitter.GetRatio());
	SafeDelete(DraggedSplitter);
	SafeDelete(InteractionViewport);
}

void UEditor::Update()
{
	URenderer& Renderer = URenderer::GetInstance();
	FViewport* Viewport = Renderer.GetViewportClient();

	// 1. 마우스 위치를 기반으로 활성 뷰포트를 결정합니다.
	Viewport->UpdateActiveViewportClient(UInputManager::GetInstance().GetMousePosition());

	// 2. 활성 뷰포트의 카메라의 제어만 업데이트합니다.
	if (UCamera* ActiveCamera = Viewport->GetActiveCamera())
	{
		// ✨ 만약 이동량이 있고, 직교 카메라라면 ViewportClient에 알립니다.
		const FVector MovementDelta = ActiveCamera->UpdateInput();
		if (MovementDelta.LengthSquared() > 0.f && ActiveCamera->GetCameraType() == ECameraType::ECT_Orthographic)
		{
			Viewport->UpdateOrthoFocusPointByDelta(MovementDelta);
		}
	}

	if (AActor* SelectedActor = ULevelManager::GetInstance().GetCurrentLevel()->GetSelectedActor())
	{
		for (const auto& Component : SelectedActor->GetOwnedComponents())
		{
			if (auto PrimitiveComponent = Cast<UPrimitiveComponent>(Component))
			{
				FVector WorldMin, WorldMax;
				PrimitiveComponent->GetWorldAABB(WorldMin, WorldMax);

				uint64 ShowFlags = ULevelManager::GetInstance().GetCurrentLevel()->GetShowFlags();

				if ((ShowFlags & EEngineShowFlags::SF_Primitives) && (ShowFlags & EEngineShowFlags::SF_Bounds))
				{
					BatchLines.UpdateBoundingBoxVertices(FAABB(WorldMin, WorldMax));
				}
				else
				{
					BatchLines.UpdateBoundingBoxVertices({ { 0.0f,0.0f,0.0f }, { 0.0f, 0.0f, 0.0f } });
				}
			}
		}
	}
	else
	{
		BatchLines.DisableRenderBoundingBox();
	}

	BatchLines.UpdateVertexBuffer();

	EnsureBVHUpToDate(ULevelManager::GetInstance().GetCurrentLevel());

	ProcessMouseInput(ULevelManager::GetInstance().GetCurrentLevel());

	UpdateLayout();
}

void UEditor::RenderEditor(UCamera* InCamera)
{
	BatchLines.Render();
	Axis.Render();

	// Render Gizmo & Billboard
	if (InCamera)
	{
		AActor* SelectedActor = ULevelManager::GetInstance().GetCurrentLevel()->GetSelectedActor();
		if (!SelectedActor) return;

		Gizmo.RenderGizmo(SelectedActor, InCamera);

		for (const auto& Comp : SelectedActor->GetOwnedComponents())
        {
			if (UBillBoardComponent* BillboardComp = Cast<UBillBoardComponent>(Comp.Get()))
			{
				URenderer::GetInstance().RenderBillboard(BillboardComp, InCamera);
				break;	// Assume one billboard per actor
			}
        }
	}
}

void UEditor::SetSingleViewportLayout(int InActiveIndex)
{
	if (ViewportLayoutState == EViewportLayoutState::Animating) return;

	if (ViewportLayoutState == EViewportLayoutState::Multi)
	{
		SavedRootRatio = RootSplitter.GetRatio();
		SavedLeftRatio = LeftSplitter.GetRatio();
		SavedRightRatio = RightSplitter.GetRatio();
	}

	// 싱글 모드로 전환 시 드래그 상태 정리
	DraggedSplitter = nullptr;

	// 뷰포트 가시성 제어 - 지정된 뷰포트만 표시
	if (FViewport* ViewportClient = URenderer::GetInstance().GetViewportClient())
	{
		ViewportClient->SetSingleViewportMode(InActiveIndex);
	}

	// 스플리터 숨기기 (싱글 모드에서는 크기 조절 불필요)
	if (auto* SplitterWidget = reinterpret_cast<USplitterDebugWidget*>(UUIManager::GetInstance().FindWidget("Splitter Widget")))
	{
		SplitterWidget->SetVisible(false);
	}

	SourceRootRatio = RootSplitter.GetRatio();
	SourceLeftRatio = LeftSplitter.GetRatio();
	SourceRightRatio = RightSplitter.GetRatio();

	TargetRootRatio = SourceRootRatio;
	TargetLeftRatio = SourceLeftRatio;
	TargetRightRatio = SourceRightRatio;

	switch (InActiveIndex)
	{
	case 0: // 좌상단
		TargetRootRatio = 1.0f;
		TargetLeftRatio = 1.0f;
		break;
	case 1: // 좌하단
		TargetRootRatio = 1.0f;
		TargetLeftRatio = 0.0f;
		break;
	case 2: // 우상단
		TargetRootRatio = 0.0f;
		TargetRightRatio = 1.0f;
		break;
	case 3: // 우하단
		TargetRootRatio = 0.0f;
		TargetRightRatio = 0.0f;
		break;
	default:
		RestoreMultiViewportLayout();
		return;
	}

	ViewportLayoutState = EViewportLayoutState::Animating;
	TargetViewportLayoutState = EViewportLayoutState::Single;
	AnimationStartTime = UTimeManager::GetInstance().GetGameTime();
}

/**
 * @brief 저장된 비율을 사용하여 4분할 뷰포트 레이아웃으로 복원합니다.
 */
void UEditor::RestoreMultiViewportLayout()
{
	if (ViewportLayoutState == EViewportLayoutState::Animating) return;

	// 뷰포트 가시성 제어 - 모든 뷰포트 표시
	if (FViewport* ViewportClient = URenderer::GetInstance().GetViewportClient())
	{
		ViewportClient->SetMultiViewportMode();
	}

	// 스플리터 다시 표시 (멀티 모드에서는 크기 조절 필요)
	if (auto* SplitterWidget = reinterpret_cast<USplitterDebugWidget*>(UUIManager::GetInstance().FindWidget("Splitter Widget")))
	{
		SplitterWidget->SetVisible(true);
	}

	SourceRootRatio = RootSplitter.GetRatio();
	SourceLeftRatio = LeftSplitter.GetRatio();
	SourceRightRatio = RightSplitter.GetRatio();

	TargetRootRatio = SavedRootRatio;
	TargetLeftRatio = SavedLeftRatio;
	TargetRightRatio = SavedRightRatio;

	ViewportLayoutState = EViewportLayoutState::Animating;
	TargetViewportLayoutState = EViewportLayoutState::Multi;
	AnimationStartTime = UTimeManager::GetInstance().GetGameTime();
}

void UEditor::InitializeLayout()
{
	// 1. 루트 스플리터의 자식으로 2개의 수평 스플리터를 '주소'로 연결합니다.
	RootSplitter.SetChildren(&LeftSplitter, &RightSplitter);

	// 2. 각 수평 스플리터의 자식으로 뷰포트 윈도우들을 '주소'로 연결합니다.
	LeftSplitter.SetChildren(&ViewportWindows[0], &ViewportWindows[1]);
	RightSplitter.SetChildren(&ViewportWindows[2], &ViewportWindows[3]);

	// 3. 초기 레이아웃 계산
	const D3D11_VIEWPORT& ViewportInfo = URenderer::GetInstance().GetDeviceResources()->GetViewportInfo();
	FRect FullScreenRect = { ViewportInfo.TopLeftX, ViewportInfo.TopLeftY, ViewportInfo.Width, ViewportInfo.Height };
	RootSplitter.Resize(FullScreenRect);
}

void UEditor::UpdateLayout()
{
	URenderer& Renderer = URenderer::GetInstance();
	UInputManager& Input = UInputManager::GetInstance();
	const FPoint MousePosition = { Input.GetMousePosition().X, Input.GetMousePosition().Y };
	bool bIsHoveredOnSplitter = false;

	// 뷰포트를 전환 중이라면 애니메이션을 적용합니다.
	if (ViewportLayoutState == EViewportLayoutState::Animating)
	{
		float ElapsedTime = UTimeManager::GetInstance().GetGameTime() - AnimationStartTime;
		float Alpha = clamp(ElapsedTime / AnimationDuration, 0.0f, 1.0f);

		float NewRootRatio = Lerp(SourceRootRatio, TargetRootRatio, Alpha);
		float NewLeftRatio = Lerp(SourceLeftRatio, TargetLeftRatio, Alpha);
		float NewRightRatio = Lerp(SourceRightRatio, TargetRightRatio, Alpha);

		RootSplitter.SetRatio(NewRootRatio);
		LeftSplitter.SetRatio(NewLeftRatio);
		RightSplitter.SetRatio(NewRightRatio);

		if (Alpha >= 1.0f)
		{
			ViewportLayoutState = TargetViewportLayoutState;
		}
	}

	// 싱글 뷰포트 모드가 아닐 때만 스플리터 상호작용 허용
	if (ViewportLayoutState != EViewportLayoutState::Single)
	{
		// 1. 드래그 상태가 아니라면 커서의 상태를 감지합니다.
		if (DraggedSplitter == nullptr)
		{
			if (LeftSplitter.IsHovered(MousePosition) || RightSplitter.IsHovered(MousePosition))
			{
				bIsHoveredOnSplitter = true;
			}
			else if (RootSplitter.IsHovered(MousePosition))
			{
				bIsHoveredOnSplitter = true;
			}
		}

		// 2. 스플리터 위에 커서가 있으며 클릭을 한다면, 드래그 상태로 활성화합니다.
		if (UInputManager::GetInstance().IsKeyPressed(EKeyInput::MouseLeft) && bIsHoveredOnSplitter)
		{
			// 호버 상태에 따라 드래그할 스플리터를 결정합니다.
			if (LeftSplitter.IsHovered(MousePosition)) { DraggedSplitter = &LeftSplitter; }				// 좌상, 좌하
			else if (RightSplitter.IsHovered(MousePosition)) { DraggedSplitter = &RightSplitter; }		// 우상, 우하
			else if (RootSplitter.IsHovered(MousePosition)) { DraggedSplitter = &RootSplitter; }
		}
	}

	// 3. 드래그 상태라면 스플리터 기능을 이행합니다.
	if (DraggedSplitter)
	{
		const ImGuiViewport* Viewport = ImGui::GetMainViewport();
		FRect WorkableRect = { Viewport->WorkPos.x, Viewport->WorkPos.y, Viewport->WorkSize.x, Viewport->WorkSize.y };

		FRect ParentRect;

		if (DraggedSplitter == &RootSplitter)
		{
			ParentRect = WorkableRect;
		}
		else
		{
			if (DraggedSplitter == &LeftSplitter)
			{
				ParentRect.Left = WorkableRect.Left;
				ParentRect.Top = WorkableRect.Top;
				ParentRect.Width = WorkableRect.Width * RootSplitter.GetRatio();
				ParentRect.Height = WorkableRect.Height;
			}
			else if (DraggedSplitter == &RightSplitter)
			{
				ParentRect.Left = WorkableRect.Left + WorkableRect.Width * RootSplitter.GetRatio();
				ParentRect.Top = WorkableRect.Top;
				ParentRect.Width = WorkableRect.Width * (1.0f - RootSplitter.GetRatio());
				ParentRect.Height = WorkableRect.Height;
			}
		}

		// 마우스 위치를 부모 영역에 대한 비율(0.0 ~ 1.0)로 변환합니다.
		float NewRatio = 0.5f;
		if (dynamic_cast<SSplitterV*>(DraggedSplitter)) // 수직 스플리터
		{
			if (ParentRect.Width > 0)
			{
				NewRatio = (MousePosition.X - ParentRect.Left) / ParentRect.Width;
			}
		}
		else // 수평 스플리터
		{
			if (ParentRect.Height > 0)
			{
				NewRatio = (MousePosition.Y - ParentRect.Top) / ParentRect.Height;
			}
		}

		// 계산된 비율을 스플리터에 적용합니다.
		DraggedSplitter->SetRatio(NewRatio);
	}

	// 4. 매 프레임 현재 비율에 맞게 전체 레이아웃 크기를 다시 계산하고, 그 결과를 실제 FViewport에 반영합니다.
	const ImGuiViewport* Viewport = ImGui::GetMainViewport(); // 사용자에게만 보이는 영역의 정보를 가져옵니다. 
	FRect WorkableRect = { Viewport->WorkPos.x, Viewport->WorkPos.y, Viewport->WorkSize.x, Viewport->WorkSize.y };
	RootSplitter.Resize(WorkableRect);

	if (FViewport* ViewportClient = URenderer::GetInstance().GetViewportClient())
	{
		auto& Viewports = ViewportClient->GetViewports();

		// 싱글 뷰포트 모드일 때는 활성 뷰포트만 전체 화면으로 설정
		if (ViewportLayoutState == EViewportLayoutState::Single && ViewportClient->IsSingleViewportMode())
		{
			for (int i = 0; i < 4; ++i)
			{
				if (i < Viewports.size())
				{
					if (Viewports[i].bIsVisible)
					{
						// 활성 뷰포트는 전체 화면
						Viewports[i].SetViewportInfo({ WorkableRect.Left, WorkableRect.Top, WorkableRect.Width, WorkableRect.Height, 0.0f, 1.0f });
					}
					else
					{
						// 비활성 뷰포트는 크기 0으로 설정
						Viewports[i].SetViewportInfo({ 0, 0, 0, 0, 0.0f, 1.0f });
					}
				}
			}
		}
		else
		{
			// 멀티 뷰포트 모드일 때는 기존 스플리터 영역 사용
			for (int i = 0; i < 4; ++i)
			{
				if (i < Viewports.size())
				{
					const FRect& Rect = ViewportWindows[i].Rect;
					Viewports[i].SetViewportInfo({ Rect.Left, Rect.Top, Rect.Width, Rect.Height, 0.0f, 1.0f });
				}
			}
		}
	}

	// 마우스 클릭 해제를 하면 드래그 비활성화
	if (UInputManager::GetInstance().IsKeyReleased(EKeyInput::MouseLeft)) { DraggedSplitter = nullptr; }
}

void UEditor::MarkActorPrimitivesDirty(AActor* InActor)
{
	if (!InActor)
	{
		return;
	}

	for (auto& C : InActor->GetOwnedComponents())
	{
		if (auto P = Cast<UPrimitiveComponent>(C))
		{
			PendingDirtyPrims.push_back(P);
		}
	}
}

void UEditor::ProcessMouseInput(ULevel* InLevel)
{
	// 선택된 뷰포트의 정보들을 가져옵니다.
	FViewport* ViewportClient = URenderer::GetInstance().GetViewportClient();
	FViewportClient* CurrentViewport = nullptr;
	UCamera* CurrentCamera = nullptr;

	// 이미 선택된 뷰포트 영역이 존재한다면 선택된 뷰포트 처리를 진행합니다.
	if (InteractionViewport) { CurrentViewport = InteractionViewport; }
	// 선택된 뷰포트 영역이 존재하지 않는다면 현재 마우스 위치의 뷰포트를 선택합니다.
	else { CurrentViewport = ViewportClient->GetActiveViewportClient(); }

	// 처리할 영역이 존재하지 않으면 진행을 중단합니다.
	if (CurrentViewport == nullptr) { return; }

	CurrentCamera = &CurrentViewport->Camera;

	TObjectPtr<AActor> ActorPicked = InLevel->GetSelectedActor();

	if (ActorPicked)
	{
		// 피킹 전 현재 카메라에 맞는 기즈모 스케일 업데이트
		Gizmo.UpdateScale(CurrentCamera);
	}

	const UInputManager& InputManager = UInputManager::GetInstance();
	const FVector& MousePos = InputManager.GetMousePosition();
	const D3D11_VIEWPORT& ViewportInfo = CurrentViewport->GetViewportInfo();

	const float NdcX = ((MousePos.X - ViewportInfo.TopLeftX) / ViewportInfo.Width) * 2.0f - 1.0f;
	const float NdcY = -(((MousePos.Y - ViewportInfo.TopLeftY) / ViewportInfo.Height) * 2.0f - 1.0f);

	FRay WorldRay = CurrentCamera->ConvertToWorldRay(NdcX, NdcY);

	static EGizmoDirection PreviousGizmoDirection = EGizmoDirection::None;
	FVector CollisionPoint;
	float ActorDistance = -1;

	if (InputManager.IsKeyPressed(EKeyInput::Tab))
	{
		Gizmo.IsWorldMode() ? Gizmo.SetLocal() : Gizmo.SetWorld();
	}
	if (InputManager.IsKeyPressed(EKeyInput::Space))
	{
		Gizmo.ChangeGizmoMode();
	}
	if (InputManager.IsKeyReleased(EKeyInput::MouseLeft))
	{
		if (Gizmo.IsDragging() && Gizmo.GetSelectedActor())
		{
			// 드래그 끝나면 선택 액터의 프리미티브를 더티 큐에 등록
			MarkActorPrimitivesDirty(Gizmo.GetSelectedActor());
		}

		Gizmo.EndDrag();
		// 드래그가 끝나면 선택된 뷰포트를 비활성화 합니다.
		InteractionViewport = nullptr;
	}

	if (Gizmo.IsDragging() && Gizmo.GetSelectedActor())
	{
		switch (Gizmo.GetGizmoMode())
		{
		case EGizmoMode::Translate:
		{
			FVector GizmoDragLocation = GetGizmoDragLocation(CurrentCamera, WorldRay);
			Gizmo.SetLocation(GizmoDragLocation);
			break;
		}
		case EGizmoMode::Rotate:
		{
			FVector GizmoDragRotation = GetGizmoDragRotation(CurrentCamera, WorldRay);
			Gizmo.SetActorRotation(GizmoDragRotation);
			break;
		}
		case EGizmoMode::Scale:
		{
			FVector GizmoDragScale = GetGizmoDragScale(CurrentCamera, WorldRay);
			Gizmo.SetActorScale(GizmoDragScale);
		}
		}
	}
	else
	{
		if (InLevel->GetSelectedActor() && Gizmo.HasActor())
		{
			ObjectPicker.PickGizmo(CurrentCamera, WorldRay, Gizmo, CollisionPoint);
		}
		else
		{
			Gizmo.SetGizmoDirection(EGizmoDirection::None);
		}

		if (!ImGui::GetIO().WantCaptureMouse && InputManager.IsKeyPressed(EKeyInput::MouseLeft))
		{
			// 퍼포먼스 측정용 카운터 시작
			FScopeCycleCounter PickCounter(GetPickingStatId());

			if (ULevelManager::GetInstance().GetCurrentLevel()->GetShowFlags() & EEngineShowFlags::SF_Primitives)
			{
				// BVH 사용 피킹
				UPrimitiveComponent* HitPrim = PickPrimitiveUsingBVH(CurrentCamera, WorldRay, InLevel, &ActorDistance);
				ActorPicked = HitPrim ? HitPrim->GetOwner() : nullptr;
			}

			// 퍼포먼스 측정 종료 및 시간, 카운트 누적 -> RAII 객체 소멸 시점에 자동으로 처리
		}

		if (Gizmo.GetGizmoDirection() == EGizmoDirection::None)
		{
			InLevel->SetSelectedActor(ActorPicked);
			if (PreviousGizmoDirection != EGizmoDirection::None)
			{
				Gizmo.OnMouseRelease(PreviousGizmoDirection);
			}
		}
		else
		{
			PreviousGizmoDirection = Gizmo.GetGizmoDirection();
			if (InputManager.IsKeyPressed(EKeyInput::MouseLeft))
			{
				Gizmo.OnMouseDragStart(CollisionPoint);
				// 드래그가 활성화하면 뷰포트를 고정합니다.
				InteractionViewport = CurrentViewport;
			}
			else
			{
				Gizmo.OnMouseHovering();
			}
		}
	}
}

TArray<UPrimitiveComponent*> UEditor::FindCandidatePrimitives(ULevel* InLevel)
{
	TArray<UPrimitiveComponent*> Candidate;
	for (AActor* Actor : InLevel->GetLevelActors())
	{
		for (auto& ActorComponent : Actor->GetOwnedComponents())
		{
			if (TObjectPtr<UPrimitiveComponent> Primitive = Cast<UPrimitiveComponent>(ActorComponent))
			{
				Candidate.push_back(Primitive);
			}
		}
	}
	return Candidate;
}

void UEditor::EnsureBVHUpToDate(ULevel* InLevel)
{
	if (!InLevel)
	{
		return;
	}

	const TArray<TObjectPtr<UPrimitiveComponent>>& LevelPrims = InLevel->GetLevelPrimitiveComponents();

	// 1) 프리미티브 개수가 변했으면 즉시 재빌드
	if (SceneBVHLastCount != LevelPrims.size())
	{
		TArray<UPrimitiveComponent*> RawPrims;
		RawPrims.reserve(LevelPrims.size());
		for (auto& Prim : LevelPrims)
		{
			RawPrims.push_back(Prim);
		}

		SceneBVH.Build(RawPrims);
		SceneBVHLastCount = LevelPrims.size();

		PendingDirtyPrims.clear();
		SceneBVHRefitTick = 0;
		return;
	}

	// 2) 더티가 있으면 부분 리핏
	if (!PendingDirtyPrims.empty())
	{
		SceneBVH.RefitDirtyByPrims(PendingDirtyPrims);
		PendingDirtyPrims.clear();
		SceneBVHRefitTick = 0;
		return;
	}

	// 3) 주기적 전체 리핏(품질 유지용)
	if ((++SceneBVHRefitTick % 60) == 0)
	{
		SceneBVH.Refit();
	}
}

UPrimitiveComponent* UEditor::PickPrimitiveUsingBVH(UCamera* InCamera, const FRay& WorldRay, ULevel* InLevel, float* OutDistance)
{
	// 안전장치: 혹시라도 선행 갱신이 안 됐다면 여기서 한 번 더 맞춤
	EnsureBVHUpToDate(InLevel);

	TArray<UPrimitiveComponent*> Candidate;
	SceneBVH.QueryRay(WorldRay, Candidate);

	if (Candidate.empty())
	{
		if (OutDistance) *OutDistance = -1.0f;
		return nullptr;
	}

	// 1) 후보 AABB의 TMin(레이 진입 거리) 계산
	auto RayAabbTmin = [&](const FAABB& B)->float
		{
			float TMin = 0.f, TMax = std::numeric_limits<float>::max();

			const float O[3] = { WorldRay.Origin.X, WorldRay.Origin.Y, WorldRay.Origin.Z };
			const float D[3] = { WorldRay.Direction.X, WorldRay.Direction.Y, WorldRay.Direction.Z };
			const float BMin[3] = { B.Min.X, B.Min.Y, B.Min.Z };
			const float BMax[3] = { B.Max.X, B.Max.Y, B.Max.Z };

			for (int I = 0; I < 3; ++I)
			{
				const float InvD = (fabsf(D[I]) > 1e-8f) ? 1.0f / D[I] : std::numeric_limits<float>::infinity();
				float T0 = (BMin[I] - O[I]) * InvD;
				float T1 = (BMax[I] - O[I]) * InvD;
				if (T0 > T1)
				{
					std::swap(T0, T1);
				}

				TMin = std::max(TMin, T0);
				TMax = std::min(TMax, T1);

				if (TMax < TMin)
				{
					return std::numeric_limits<float>::infinity();
				}
			}
			return TMin;
		};

	TArray<float> CandidateTmins;
	CandidateTmins.resize(Candidate.size());
	for (int64 I = 0; I < static_cast<int64>(Candidate.size()); ++I)
	{
		FVector Mn, Mx;
		Candidate[I]->GetWorldAABB(Mn, Mx);
		CandidateTmins[I] = RayAabbTmin(FAABB(Mn, Mx));
	}

	// 2) TMin 오름차순 정렬(인덱스 기반)
	TArray<int64> Order;
	Order.resize(Candidate.size());
	for (int64 I = 0; I < static_cast<int64>(Candidate.size()); ++I)
	{
		Order[I] = I;
	}

	std::sort(Order.begin(), Order.end(),
		[&](int64 a, int64 b) { return CandidateTmins[a] < CandidateTmins[b]; });

	// 3) 가까운 후보부터 좁은단계 검사 + 조기 종료
	float BestDist = std::numeric_limits<float>::infinity();
	UPrimitiveComponent* BestPrim = nullptr;

	for (int64 Idx : Order)
	{
		// 다음 후보가 현재 bestDist보다 멀리서 시작하면 더 볼 필요 없음
		if (CandidateTmins[Idx] > BestDist)
		{
			break;
		}

		// Single-candidate 호출로 좁은단계 수행
		TArray<UPrimitiveComponent*> Single;
		Single.push_back(Candidate[Idx]);

		float Dis = BestDist; // 내부에서 더 멀면 무시되도록 현재 best로 초기화
		if (UPrimitiveComponent* Hit = ObjectPicker.PickPrimitive(InCamera, WorldRay, Single, &Dis))
		{
			if (Dis < BestDist)
			{
				BestDist = Dis;
				BestPrim = Hit;
			}
		}
	}

	if (OutDistance)
	{
		*OutDistance = (BestPrim ? BestDist : -1.0f);
	}

	return BestPrim;
}

FVector UEditor::GetGizmoDragLocation(UCamera* InActiveCamera, FRay& WorldRay)
{
	FVector MouseWorld;
	FVector PlaneOrigin{ Gizmo.GetGizmoLocation() };
	FVector GizmoAxis = Gizmo.GetGizmoAxis();

	if (!Gizmo.IsWorldMode())
	{
		FVector4 GizmoAxis4{ GizmoAxis.X, GizmoAxis.Y, GizmoAxis.Z, 0.0f };
		FVector RadRotation = FVector::GetDegreeToRadian(Gizmo.GetActorRotation());
		GizmoAxis = GizmoAxis4 * FMatrix::RotationMatrix(RadRotation);
	}

	if (ObjectPicker.IsRayCollideWithPlane(WorldRay, PlaneOrigin, InActiveCamera->CalculatePlaneNormal(GizmoAxis).Cross(GizmoAxis), MouseWorld))
	{
		FVector MouseDistance = MouseWorld - Gizmo.GetDragStartMouseLocation();
		return Gizmo.GetDragStartActorLocation() + GizmoAxis * MouseDistance.Dot(GizmoAxis);
	}
	return Gizmo.GetGizmoLocation();
}

FVector UEditor::GetGizmoDragRotation(UCamera* InActiveCamera, FRay& WorldRay)
{
	FVector MouseWorld;
	FVector PlaneOrigin{ Gizmo.GetGizmoLocation() };
	FVector GizmoAxis = Gizmo.GetGizmoAxis();

	if (!Gizmo.IsWorldMode())
	{
		FVector4 GizmoAxis4{ GizmoAxis.X, GizmoAxis.Y, GizmoAxis.Z, 0.0f };
		FVector RadRotation = FVector::GetDegreeToRadian(Gizmo.GetActorRotation());
		GizmoAxis = GizmoAxis4 * FMatrix::RotationMatrix(RadRotation);
	}

	if (ObjectPicker.IsRayCollideWithPlane(WorldRay, PlaneOrigin, GizmoAxis, MouseWorld))
	{
		FVector PlaneOriginToMouse = MouseWorld - PlaneOrigin;
		FVector PlaneOriginToMouseStart = Gizmo.GetDragStartMouseLocation() - PlaneOrigin;
		PlaneOriginToMouse.Normalize();
		PlaneOriginToMouseStart.Normalize();
		float DotResult = (PlaneOriginToMouseStart).Dot(PlaneOriginToMouse);
		float Angle = acosf(std::max(-1.0f, std::min(1.0f, DotResult)));
		if ((PlaneOriginToMouse.Cross(PlaneOriginToMouseStart)).Dot(GizmoAxis) < 0)
		{
			Angle = -Angle;
		}

		FQuaternion StartRotQuat = FQuaternion::FromEuler(Gizmo.GetDragStartActorRotation());
		FQuaternion DeltaRotQuat = FQuaternion::FromAxisAngle(Gizmo.GetGizmoAxis(), Angle);
		if (Gizmo.IsWorldMode())
		{
			return (DeltaRotQuat * StartRotQuat).ToEuler();
		}
		else
		{
			return (StartRotQuat * DeltaRotQuat).ToEuler();
		}
	}
	return Gizmo.GetActorRotation();
}

FVector UEditor::GetGizmoDragScale(UCamera* InActiveCamera, FRay& WorldRay)
{
	FVector MouseWorld;
	FVector PlaneOrigin = Gizmo.GetGizmoLocation();
	FVector CardinalAxis = Gizmo.GetGizmoAxis();

	FVector4 GizmoAxis4{ CardinalAxis.X, CardinalAxis.Y, CardinalAxis.Z, 0.0f };
	FVector RadRotation = FVector::GetDegreeToRadian(Gizmo.GetActorRotation());
	FVector GizmoAxis = Gizmo.GetGizmoAxis();
	GizmoAxis = GizmoAxis4 * FMatrix::RotationMatrix(RadRotation);


	FVector PlaneNormal = InActiveCamera->CalculatePlaneNormal(GizmoAxis).Cross(GizmoAxis);
	if (ObjectPicker.IsRayCollideWithPlane(WorldRay, PlaneOrigin, PlaneNormal, MouseWorld))
	{
		FVector PlaneOriginToMouse = MouseWorld - PlaneOrigin;
		FVector PlaneOriginToMouseStart = Gizmo.GetDragStartMouseLocation() - PlaneOrigin;
		float DragStartAxisDistance = PlaneOriginToMouseStart.Dot(GizmoAxis);
		float DragAxisDistance = PlaneOriginToMouse.Dot(GizmoAxis);
		float ScaleFactor = 1.0f;
		if (abs(DragStartAxisDistance) > 0.1f)
		{
			ScaleFactor = DragAxisDistance / DragStartAxisDistance;
		}

		FVector DragStartScale = Gizmo.GetDragStartActorScale();
		if (ScaleFactor > MinScale)
		{
			if (Gizmo.GetSelectedActor()->IsUniformScale())
			{
				float UniformValue = DragStartScale.Dot(CardinalAxis);
				return FVector(1.0f, 1.0f, 1.0f) * UniformValue * ScaleFactor;
			}
			else
			{
				return DragStartScale + CardinalAxis * (ScaleFactor - 1.0f) * DragStartScale.Dot(CardinalAxis);
			}
		}
		return Gizmo.GetActorScale();
	}
	return Gizmo.GetActorScale();
}
