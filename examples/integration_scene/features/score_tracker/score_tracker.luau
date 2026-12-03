local M = {}
local last_hit_tick = -1

function M.on_init()
    world.define_component("ScoreState", { total = 0, hits = 0 })
end

function M.on_update(_dt)
    local max_tick = last_hit_tick
    local points_to_add = 0
    local hits_to_add = 0
    for _, ev in ipairs(world.read_events("TargetHit")) do
        local t = ev.payload and ev.payload.tick
        if type(t) == "number" and t > last_hit_tick then
            if t > max_tick then
                max_tick = t
            end
            local pts = ev.payload.points
            points_to_add = points_to_add + (type(pts) == "number" and pts or 250)
            hits_to_add = hits_to_add + 1
            audio.play("score_chime", vec3(0, 0.8, 0), false, -3.0, 1.0)
        end
    end
    last_hit_tick = max_tick

    if hits_to_add > 0 then
        for _, e in ipairs(world.entities_with("ScoreState")) do
            local cur = world.get(e, "ScoreState")
            if cur then
                world.set(e, "ScoreState", {
                    total = cur.total + points_to_add,
                    hits = cur.hits + hits_to_add,
                })
            end
        end
    end
end

return M
