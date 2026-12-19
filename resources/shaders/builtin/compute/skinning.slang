module skinning;

import "../defines";

namespace Physbuzz {

struct PushConstants {
    uint jointMatricesOffset;
    uint jointMatricesCount;

    uint64_t vertexRestBufferAddress;
    uint64_t vertexSkinBufferAddress;

    uint64_t vertexAnimatedBufferAddress;
};

struct Vertex {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float3 tangent : TANGENT;
    float2 texCoord0 : TEXCOORD0;
}

struct VertexSkin {
    int4 joints;
    float4 weights;
}

[[vk::push_constant]]
PushConstants pc;

[[vk::binding(0, 0)]]
StructuredBuffer<float4x4> jointMatrices;

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 tid: SV_DispatchThreadID) {
    uint vertexId = tid.x;

    Vertex *restBuffer = (Vertex *)(pc.vertexRestBufferAddress);
    VertexSkin *skinBuffer = (VertexSkin *)(pc.vertexSkinBufferAddress);

    Vertex rest = restBuffer[vertexId];
    VertexSkin bone = skinBuffer[vertexId];

    float4 position = float4(0.0f);
    float3 normal = float3(0.0f);
    float3 tangent = float3(0.0f);
    float totalWeight = 0.0f;

    for (int j = 0; j < 4; j++) {
        int joint = bone.joints[j];
        float weight = bone.weights[j];

        if (joint < 0 || joint >= pc.jointMatricesCount) {
            continue;
        }

        if (weight <= 0.0f) {
            continue;
        }

        float4x4 jointMatrix = jointMatrices[pc.jointMatricesOffset + joint];
        float3x3 jointMatrixLinear = float3x3(jointMatrix);

        position += mul(float4(rest.position, 1.0f), jointMatrix) * weight;
        normal += mul(rest.normal, jointMatrixLinear) * weight;
        tangent += mul(rest.tangent, jointMatrixLinear) * weight;
        totalWeight += weight;
    }

    Vertex animated = rest;

    if (totalWeight > 0.0f) {
        animated.position = position.xyz / totalWeight;
        animated.normal = normal / totalWeight;
        animated.tangent = tangent / totalWeight;
    }

    Vertex *animatedBuffer = (Vertex *)(pc.vertexAnimatedBufferAddress);

    animatedBuffer[vertexId] = animated;
}

}
