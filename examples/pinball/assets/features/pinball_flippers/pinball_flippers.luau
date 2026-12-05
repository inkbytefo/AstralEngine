local M = {}
local flip_seq = 0
local U32_MOD = 4294967296

function M.on_init()
    world.define_component("FlipperControl", {
        side = "left",
        rest_angle = -0.40,
        active_angle = 0.50,
        pressed = false,
        flips = 0,
    })
end

function M.on_fixed_update(_dt)
    for _, e in ipairs(world.entities_with("FlipperControl")) do
        local fc = world.get(e, "FlipperControl")
        if fc then
            local action = (fc.side == "left") and "left_flipper" or "right_flipper"
            local down = input.is_down(action)
            local target = down and fc.active_angle or fc.rest_angle
            physics.set_hinge_target(e, target)

            if down and not fc.pressed then
                flip_seq = (flip_seq + 1) % U32_MOD
                local next_flips = fc.flips + 1
                world.set(e, "FlipperControl", {
                    pressed = true,
                    flips = next_flips,
                })
                local pos = vec3(0.0, 0.35, 0.45)
                local lt = world.get(e, "LocalTransform")
                if lt and lt.value and lt.value.position then
                    local p = lt.value.position
                    pos = vec3(p.x, p.y, p.z)
                end
                local pitch = (fc.side == "left") and 0.96 or 1.08
                audio.play("flipper_click", pos, true, -3.5, pitch)
                world.emit_event("FlipperActivated", e, {
                    side = fc.side,
                    flips = next_flips,
                    seq = flip_seq,
                })
            elseif not down and fc.pressed then
                world.set(e, "FlipperControl", { pressed = false })
            end
        end
    end
end

return M
