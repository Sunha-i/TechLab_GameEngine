#pragma once
#include "DeviceResources.h"
#include "Global/Types.h"
#include <vector>

class UStaticMeshComponent;
class UPrimitiveComponent;

/**
 * @brief 간단하고 안전한 Command Buffer 시스템
 * - 성능 향상에 집중
 * - 안정적이고 오류 없는 구현
 */
class USimpleCommandBuffer
{
public:
    USimpleCommandBuffer();
    ~USimpleCommandBuffer();

    /**
     * @brief 초기화
     */
    void Initialize(ID3D11DeviceContext* InDeviceContext);

    /**
     * @brief 새 프레임 시작
     */
    void BeginFrame();

    /**
     * @brief StaticMesh 렌더링 명령 추가
     */
    void AddStaticMeshCommand(UStaticMeshComponent* InMeshComp, ID3D11RasterizerState* InRasterizerState);

    /**
     * @brief Primitive 렌더링 명령 추가
     */
    void AddPrimitiveCommand(UPrimitiveComponent* InPrimitive, ID3D11RasterizerState* InRasterizerState);

    /**
     * @brief 모든 명령 실행 (배치 처리)
     */
    void ExecuteCommands();

    /**
     * @brief 명령 수 반환
     */
    uint32 GetCommandCount() const { return static_cast<uint32>(Commands.size()); }

    /**
     * @brief CommandBuffer 활성화/비활성화
     */
    void SetEnabled(bool bInEnabled) { bEnabled = bInEnabled; }
    bool IsEnabled() const { return bEnabled; }

    /**
     * @brief 성능 통계 구조체
     */
    struct FPerformanceStats
    {
        uint32 CommandCount = 0;
        uint32 StateChanges = 0;
        float ExecutionTimeMs = 0.0f;
        uint32 DrawCalls = 0;
    };

    const FPerformanceStats& GetStats() const { return Stats; }

private:
    /**
     * @brief 렌더링 명령 구조체
     */
    struct FRenderCommand
    {
        enum class EType
        {
            StaticMesh,
            Primitive
        };

        EType Type;
        union
        {
            struct
            {
                UStaticMeshComponent* MeshComponent;
                ID3D11RasterizerState* RasterizerState;
            } StaticMesh;

            struct
            {
                UPrimitiveComponent* Primitive;
                ID3D11RasterizerState* RasterizerState;
            } Primitive;
        };

        FRenderCommand() { memset(this, 0, sizeof(FRenderCommand)); }
    };

    /**
     * @brief 명령 최적화 (상태 변경 최소화를 위한 정렬)
     */
    void OptimizeCommands();

    /**
     * @brief 개별 명령 실행
     */
    void ExecuteStaticMeshCommand(const FRenderCommand& Command);
    void ExecutePrimitiveCommand(const FRenderCommand& Command);

private:
    ID3D11DeviceContext* DeviceContext = nullptr;
    std::vector<FRenderCommand> Commands;
    FPerformanceStats Stats;

    // 상태 추적을 위한 변수들
    ID3D11RasterizerState* LastRasterizerState = nullptr;
    
    // CommandBuffer 활성화 플래그 (기본값: false - 성능 문제로 인해)
    bool bEnabled = false;
};