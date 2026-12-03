local M = {}
local last_contact_tick = -1

function M.on_init()
    world.define_component("HitFlash", { intensity = 0.0, hits = 0 })
    world.define_component("PaddleTag", { flipped = false })
end

function M.on_update(dt)
    local max_tick = last_contact_tick
    local new_hits = 0
    for _, ev in ipairs(world.read_events("PhysicsContact")) do
        local t = ev.payload and ev.payload.tick
        if type(t) == "number" and t > last_contact_tick then
            if t > max_tick then
                max_tick = t
            end
            new_hits = new_hits + 1
            audio.play("bumper_ping", vec3(0, 0.35, -1.0), true, -1.0, 1.05)
            world.emit_event("TargetHit", ev.entity, { points = 250, tick = t })
        end
    end
    last_contact_tick = max_tick

    for _, e in ipairs(world.entities_with("HitFlash")) do
        local cur = world.get(e, "HitFlash")
        if cur then
            local next_intensity = math.max(0.0, cur.intensity - dt * 1.4)
            if new_hits > 0 then
                next_intensity = 1.0
            end
            world.set(e, "HitFlash", {
                intensity = next_intensity,
                hits = cur.hits + new_hits,
            })
        end
    end

    local flipping = input.is_down("flip_paddle")
    for _, p in ipairs(world.entities_with("PaddleTag")) do
        physics.set_hinge_target(p, flipping and 0.65 or -0.35)
        local tag = world.get(p, "PaddleTag")
        if tag and flipping and not tag.flipped then
            audio.play("flipper_click", vec3(-1.0, 0.2, 0.55), true, -4.0, 1.0)
            world.set(p, "PaddleTag", { flipped = true })
        elseif tag and not flipping and tag.flipped then
            world.set(p, "PaddleTag", { flipped = false })
        end
    end
end

return M
