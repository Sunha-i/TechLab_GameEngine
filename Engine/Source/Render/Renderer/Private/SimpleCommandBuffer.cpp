#include "pch.h"
#include "Render/Renderer/Public/SimpleCommandBuffer.h"
#include "Component/Mesh/Public/StaticMeshComponent.h"
#include "Component/Public/PrimitiveComponent.h"
#include "Render/Renderer/Public/Renderer.h"
#include <algorithm>
#include <chrono>

USimpleCommandBuffer::USimpleCommandBuffer()
{
    // 일반적인 프레임당 예상 명령 수만큼 메모리 예약
    Commands.reserve(500);
}

USimpleCommandBuffer::~USimpleCommandBuffer()
{
    Commands.clear();
}

void USimpleCommandBuffer::Initialize(ID3D11DeviceContext* InDeviceContext)
{
    DeviceContext = InDeviceContext;
}

void USimpleCommandBuffer::BeginFrame()
{
    Commands.clear();
    LastRasterizerState = nullptr;
    
    // 통계 초기화
    Stats.CommandCount = 0;
    Stats.StateChanges = 0;
    Stats.ExecutionTimeMs = 0.0f;
    Stats.DrawCalls = 0;
    
    // 비활성화 상태에서도 주기적으로 상태 리포트
    //if (!bEnabled)
    //{
    //    static int frameCount = 0;
    //    frameCount++;
    //    if (frameCount % 60 == 0)
    //    {
    //        UE_LOG("현재 상태: CommandBuffer DISABLED - 직접 렌더링 모드 (Frame %d)", frameCount);
    //    }
    //}
}

void USimpleCommandBuffer::AddStaticMeshCommand(UStaticMeshComponent* InMeshComp, ID3D11RasterizerState* InRasterizerState)
{
    // CommandBuffer가 비활성화되어 있으면 즉시 렌더링
    if (!bEnabled)
    {
        if (InMeshComp && InRasterizerState)
        {
            URenderer& renderer = URenderer::GetInstance();
            renderer.RenderStaticMesh(InMeshComp, InRasterizerState);
        }
        return;
    }

    if (!InMeshComp || !InRasterizerState)
        return;

    FRenderCommand cmd;
    cmd.Type = FRenderCommand::EType::StaticMesh;
    cmd.StaticMesh.MeshComponent = InMeshComp;
    cmd.StaticMesh.RasterizerState = InRasterizerState;
    
    Commands.push_back(cmd);
}

void USimpleCommandBuffer::AddPrimitiveCommand(UPrimitiveComponent* InPrimitive, ID3D11RasterizerState* InRasterizerState)
{
    // CommandBuffer가 비활성화되어 있으면 즉시 렌더링
    if (!bEnabled)
    {
        if (InPrimitive && InRasterizerState)
        {
            URenderer& renderer = URenderer::GetInstance();
            renderer.RenderPrimitiveDefault(InPrimitive, InRasterizerState);
        }
        return;
    }

    if (!InPrimitive || !InRasterizerState)
        return;

    FRenderCommand cmd;
    cmd.Type = FRenderCommand::EType::Primitive;
    cmd.Primitive.Primitive = InPrimitive;
    cmd.Primitive.RasterizerState = InRasterizerState;
    
    Commands.push_back(cmd);
}

void USimpleCommandBuffer::ExecuteCommands()
{
    // CommandBuffer가 비활성화되어 있으면 아무것도 하지 않음
    if (!bEnabled || Commands.empty() || !DeviceContext)
        return;

    Stats.CommandCount = static_cast<uint32>(Commands.size());
    Stats.StateChanges = 0;
    Stats.DrawCalls = 0;

    // 성능 측정은 30프레임마다 수행 (테스트를 위해 빈도 증가)
    static int frameCount = 0;
    frameCount++;
    bool bMeasurePerformance = (frameCount % 60 == 0);
    
    auto startTime = std::chrono::steady_clock::time_point();
    if (bMeasurePerformance)
    {
        startTime = std::chrono::steady_clock::now();
    }

    // 명령 최적화 (상태 변경 최소화)
    OptimizeCommands();

    // 명령 실행
    for (const auto& command : Commands)
    {
        switch (command.Type)
        {
        case FRenderCommand::EType::StaticMesh:
            ExecuteStaticMeshCommand(command);
            break;
        case FRenderCommand::EType::Primitive:
            ExecutePrimitiveCommand(command);
            break;
        }
    }

    // 성능 측정 종료
    if (bMeasurePerformance)
    {
        auto endTime = std::chrono::steady_clock::now();
        auto duration = std::chrono::duration_cast<std::chrono::microseconds>(endTime - startTime);
        Stats.ExecutionTimeMs = duration.count() / 1000.0f;
    }
}

void USimpleCommandBuffer::OptimizeCommands()
{
    // 명령 수가 적으면 정렬 오버헤드가 더 클 수 있으므로 건너뛰기
    if (Commands.size() <= 3)
        return;

    // RasterizerState에 따라 명령 정렬하여 상태 변경 최소화
    std::stable_sort(Commands.begin(), Commands.end(), 
        [](const FRenderCommand& a, const FRenderCommand& b)
        {
            ID3D11RasterizerState* stateA = nullptr;
            ID3D11RasterizerState* stateB = nullptr;
            
            if (a.Type == FRenderCommand::EType::StaticMesh)
                stateA = a.StaticMesh.RasterizerState;
            else if (a.Type == FRenderCommand::EType::Primitive)
                stateA = a.Primitive.RasterizerState;
                
            if (b.Type == FRenderCommand::EType::StaticMesh)
                stateB = b.StaticMesh.RasterizerState;
            else if (b.Type == FRenderCommand::EType::Primitive)
                stateB = b.Primitive.RasterizerState;
                
            return stateA < stateB;
        });
}

void USimpleCommandBuffer::ExecuteStaticMeshCommand(const FRenderCommand& Command)
{
    if (!Command.StaticMesh.MeshComponent || !Command.StaticMesh.RasterizerState)
        return;

    // RasterizerState 변경이 필요한 경우에만 설정 (성능 향상의 핵심!)
    if (LastRasterizerState != Command.StaticMesh.RasterizerState)
    {
        DeviceContext->RSSetState(Command.StaticMesh.RasterizerState);
        LastRasterizerState = Command.StaticMesh.RasterizerState;
        Stats.StateChanges++;
    }

    // 기존 Renderer의 RenderStaticMesh 함수 호출
    URenderer& renderer = URenderer::GetInstance();
    renderer.RenderStaticMesh(Command.StaticMesh.MeshComponent, Command.StaticMesh.RasterizerState);
    
    Stats.DrawCalls++;
}

void USimpleCommandBuffer::ExecutePrimitiveCommand(const FRenderCommand& Command)
{
    if (!Command.Primitive.Primitive || !Command.Primitive.RasterizerState)
        return;

    // RasterizerState 변경이 필요한 경우에만 설정 (성능 향상의 핵심!)
    if (LastRasterizerState != Command.Primitive.RasterizerState)
    {
        DeviceContext->RSSetState(Command.Primitive.RasterizerState);
        LastRasterizerState = Command.Primitive.RasterizerState;
        Stats.StateChanges++;
    }

    // 기존 Renderer의 RenderPrimitiveDefault 함수 호출
    URenderer& renderer = URenderer::GetInstance();
    renderer.RenderPrimitiveDefault(Command.Primitive.Primitive, Command.Primitive.RasterizerState);
    
    Stats.DrawCalls++;
}
