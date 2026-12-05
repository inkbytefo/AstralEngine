local M = {}
local last_contact_tick = -1
local last_sensor_tick = -1
local hit_seq = 0
local SIN_TILT = 0.12533323
local U32_MOD = 4294967296
local U32_HALF = 2147483648

local function is_newer_u32(val, last)
    if last < 0 then
        return true
    end
    local diff = (val - last) % U32_MOD
    return diff > 0 and diff < U32_HALF
end

local function find_chrome_ball()
    for _, e in ipairs(world.entities_with("Name")) do
        local n = world.get(e, "Name")
        if n and n.value == "ChromeBall" then
            return e
        end
    end
    return nil
end

local function event_has_entity(ev, entity)
    if not entity then
        return false
    end
    if ev.entity and ev.entity.index == entity.index then
        return true
    end
    return ev.payload and ev.payload.other_index == entity.index
end

local function apply_bumper_kick(ball, bumper)
    local blt = world.get(ball, "LocalTransform")
    local mlt = world.get(bumper, "LocalTransform")
    if not (blt and blt.value and mlt and mlt.value) then
        return
    end
    local bp = blt.value.position
    local mp = mlt.value.position
    local dx = bp.x - mp.x
    local dz = bp.z - mp.z
    local len = math.sqrt(dx * dx + dz * dz)
    if len < 0.001 then
        dx = 0.0
        dz = 1.0
        len = 1.0
    end
    local nx = dx / len
    local nz = dz / len
    local ny = -nz * SIN_TILT
    local nlen = math.sqrt(nx * nx + ny * ny + nz * nz)
    local kick = 0.145
    physics.apply_impulse(ball, vec3(nx / nlen * kick, ny / nlen * kick, nz / nlen * kick))
end

function M.on_init()
    world.define_component("BumperState", {
        channel = 0,
        points = 500,
        pitch = 1.0,
        flash = 0.0,
        hits = 0,
    })
    world.define_component("RolloverState", {
        channel = 3,
        points = 250,
        lit = false,
        hits = 0,
    })
end

function M.on_update(dt)
    local ball = find_chrome_ball()
    local bumpers = world.entities_with("BumperState")
    local rollovers = world.entities_with("RolloverState")

    local max_ct = last_contact_tick
    for _, ev in ipairs(world.read_events("PhysicsContact")) do
        local t = ev.payload and ev.payload.tick
        if type(t) == "number" and is_newer_u32(t, last_contact_tick) then
            if is_newer_u32(t, max_ct) then
                max_ct = t
            end
            if event_has_entity(ev, ball) then
                for _, b in ipairs(bumpers) do
                    if event_has_entity(ev, b) then
                        local bs = world.get(b, "BumperState")
                        if bs then
                            hit_seq = (hit_seq + 1) % U32_MOD
                            apply_bumper_kick(ball, b)
                            local pos = vec3(0.0, 0.4, -0.25)
                            local lt = world.get(b, "LocalTransform")
                            if lt and lt.value and lt.value.position then
                                local p = lt.value.position
                                pos = vec3(p.x, p.y, p.z)
                            end
                            audio.play("bumper_ping", pos, true, -1.0, bs.pitch)
                            world.set(b, "BumperState", {
                                flash = 1.0,
                                hits = bs.hits + 1,
                            })
                            world.emit_event("ScoreAwarded", b, {
                                points = bs.points,
                                kind = "bumper",
                                seq = hit_seq,
                            })
                            world.emit_event("LightFlash", b, {
                                channel = bs.channel,
                                strength = 1.0,
                                seq = hit_seq,
                            })
                        end
                    end
                end
            end
        end
    end
    last_contact_tick = max_ct

    local max_st = last_sensor_tick
    for _, ev in ipairs(world.read_events("PhysicsSensorEnter")) do
        local t = ev.payload and ev.payload.tick
        if type(t) == "number" and is_newer_u32(t, last_sensor_tick) then
            if is_newer_u32(t, max_st) then
                max_st = t
            end
            if event_has_entity(ev, ball) then
                for _, r in ipairs(rollovers) do
                    if event_has_entity(ev, r) then
                        local rs = world.get(r, "RolloverState")
                        if rs then
                            hit_seq = (hit_seq + 1) % U32_MOD
                            local pos = vec3(0.0, 0.4, -0.5)
                            local lt = world.get(r, "LocalTransform")
                            if lt and lt.value and lt.value.position then
                                local p = lt.value.position
                                pos = vec3(p.x, p.y, p.z)
                            end
                            audio.play("score_chime", pos, true, -2.5, 1.25)
                            world.set(r, "RolloverState", {
                                lit = true,
                                hits = rs.hits + 1,
                            })
                            world.emit_event("ScoreAwarded", r, {
                                points = rs.points,
                                kind = "rollover",
                                seq = hit_seq,
                            })
                            world.emit_event("LightFlash", r, {
                                channel = rs.channel,
                                strength = 1.0,
                                seq = hit_seq,
                            })
                        end
                    end
                end
            end
        end
    end
    last_sensor_tick = max_st

    for _, b in ipairs(bumpers) do
        local bs = world.get(b, "BumperState")
        if bs and bs.flash > 0.0 then
            world.set(b, "BumperState", { flash = math.max(0.0, bs.flash - dt * 2.4) })
        end
    end
end

return M
