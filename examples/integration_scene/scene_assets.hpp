#pragma once

#include "astral/app/app.hpp"
#include "astral/core/result.hpp"
#include "astral/physics/types.hpp"
#include "astral/render/render_scene.hpp"
#include "astral/world/entity.hpp"

namespace astral::integration {

struct IntegrationSceneHandles {
    world::Entity ball_entity{};
    world::Entity wall_entity{};
    world::Entity bumper_entity{};
    world::Entity paddle_entity{};
    world::Entity slider_entity{};
    world::Entity score_entity{};
    render::LightProxyHandle bumper_light{};
    physics::ConstraintHandle hinge{};
    physics::ConstraintHandle slider{};
};

[[nodiscard]] core::Result<IntegrationSceneHandles>
populate_integration_scene(app::EngineServices& services, render::RenderScene& scene);

} // namespace astral::integration
