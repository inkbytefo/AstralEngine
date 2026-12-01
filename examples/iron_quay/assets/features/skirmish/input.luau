--!strict
local UP = vector.create(0, 1, 0)
local MATCH = { "quay::Match" }
local TUNING = { "quay::Tuning" }

astral.system({
    name = "quay_input",
    phase = "Update",
    query = { "quay::Player" },
    update = function(ctx, _, p: C_quay__Player)
        local match_row = astral.query(MATCH)[1]
        local tuning_row = astral.query(TUNING)[1]
        if not match_row or not tuning_row then return end
        local match: C_quay__Match, cfg: C_quay__Tuning = match_row[2], tuning_row[2]
        if match.finished then
            match.reset = match.reset or astral.input.pressed("restart")
            return
        end
        if p.health <= 0 then return end

        local look = astral.input.axis("look")
        local move = astral.input.axis("move")
        p.aim = astral.input.down("aim")
        p.sprint = not p.aim and not astral.input.down("fire") and move.y > 0 and astral.input.down("sprint")
        local sensitivity = cfg.mouse_scale * (p.aim and 0.65 or 1)
        p.yaw = (p.yaw - look.x * sensitivity + astral.input.value("turn") * 1.8 * ctx.delta) % (2 * math.pi)
        p.pitch = math.clamp(p.pitch - look.y * sensitivity + astral.input.value("tilt") * 1.4 * ctx.delta, -1.42, 1.42)
        local direction = vector.create(move.x, 0, -move.y)
        if vector.magnitude(direction) > 1 then direction = vector.normalize(direction) end
        local speed = if p.aim then cfg.aim_speed elseif p.sprint then cfg.sprint_speed else cfg.walk_speed
        p.move = astral.quat.rotate(astral.quat.axis_angle(UP, p.yaw), direction) * speed
        p.jump = p.jump or astral.input.pressed("jump")
        p.reload_request = p.reload_request or astral.input.pressed("reload")
        p.fire = astral.input.down("fire")
    end,
})
