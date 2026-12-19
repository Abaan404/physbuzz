#pragma once

#include "../../ecs/system.hpp"
#include "../../graphics/animation.hpp"
#include "../../graphics/rendergraph.hpp"
#include "../../misc/clock.hpp"
#include "../../render/defines.hpp"

namespace Physbuzz {

class DynamicBuffer;

struct AnimationComponent {
    Resource<Animation> animation;
    Resource<DynamicBuffer> animatedMesh;
};

class Animator : public System<AnimationComponent, RenderComponent> {
  public:
    inline static RenderNodeID Output = "builtin/animator";

    struct Info {
    };

    struct Resources {
        struct PushConstants {
            std::uint32_t jointMatricesOffset;
            std::uint32_t jointMatricesCount;

            std::uint64_t restBufferAddress;
            std::uint64_t skinBufferAddress;

            std::uint64_t animatedBufferAddress;
        };

        Resource<DynamicBuffer> jointMatrices;

        Resource<DescriptorLayout> layout;
        Resource<ComputePipeline> pipeline;
    };

    Animator(Scene *scene, const Info &info);

    bool build();
    bool destroy();

    void tick();

    const RenderGraph &getGraph() const;
    const Resources &getResources() const;
    const Info &getInfo() const;

  private:
    Info m_Info;
    Resources m_Resources;

    RenderGraph m_Graph = {{}};

    std::vector<Resources::PushConstants> m_PushConstants;
    std::vector<glm::mat4> m_JointMatricesBuffer;

    Clock m_Clock;

    bool buildResources();
};

} // namespace Physbuzz
