local M = {}
local last_score_seq = -1
local last_launch_count = -1
local U32_MOD = 4294967296
local U32_HALF = 2147483648

local function is_newer_u32(val, last)
    if last < 0 then
        return true
    end
    local diff = (val - last) % U32_MOD
    return diff > 0 and diff < U32_HALF
end

function M.on_init()
    world.define_component("PinballScore", {
        total = 0,
        bumper_hits = 0,
        rollover_hits = 0,
        combo = 0,
        balls_launched = 0,
        packaged_vfs = false,
        packaged_shaders = false,
        cooked_shader_loads = 0,
    })
end

function M.on_update(_dt)
    local add_points = 0
    local add_bumpers = 0
    local add_rollovers = 0
    local max_sseq = last_score_seq

    for _, ev in ipairs(world.read_events("ScoreAwarded")) do
        local seq = ev.payload and ev.payload.seq
        if type(seq) == "number" and is_newer_u32(seq, last_score_seq) then
            if is_newer_u32(seq, max_sseq) then
                max_sseq = seq
            end
            local pts = ev.payload.points
            add_points = add_points + (type(pts) == "number" and pts or 100)
            if ev.payload.kind == "bumper" then
                add_bumpers = add_bumpers + 1
            elseif ev.payload.kind == "rollover" then
                add_rollovers = add_rollovers + 1
            end
        end
    end
    last_score_seq = max_sseq

    local add_launches = 0
    local max_lc = last_launch_count
    for _, ev in ipairs(world.read_events("BallLaunched")) do
        local lc = ev.payload and ev.payload.launch_count
        if type(lc) == "number" and is_newer_u32(lc, last_launch_count) then
            if is_newer_u32(lc, max_lc) then
                max_lc = lc
            end
            add_launches = add_launches + 1
        end
    end
    last_launch_count = max_lc

    if add_points > 0 or add_launches > 0 then
        for _, e in ipairs(world.entities_with("PinballScore")) do
            local sc = world.get(e, "PinballScore")
            if sc then
                local next_combo = sc.combo + add_bumpers + add_rollovers
                local bonus = (add_bumpers + add_rollovers > 0 and next_combo > 1) and 50 or 0
                world.set(e, "PinballScore", {
                    total = sc.total + add_points + bonus,
                    bumper_hits = sc.bumper_hits + add_bumpers,
                    rollover_hits = sc.rollover_hits + add_rollovers,
                    combo = next_combo,
                    balls_launched = sc.balls_launched + add_launches,
                })
                if add_points > 0 then
                    local pitch = math.min(1.6, 1.0 + next_combo * 0.06)
                    audio.play("score_chime", vec3(0.0, 0.75, -0.3), false, -4.0, pitch)
                end
            end
        end
    end
end

return M
