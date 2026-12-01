--!strict
local PLAYER = { "quay::Player", "astral::Transform" }
local BOTS = { "quay::Sentinel", "astral::Transform" }
local TUNING = { "quay::Tuning" }
local MATCH = { "quay::Match" }
local ZERO = vector.create(0, 0, 0)
local UP = vector.create(0, 1, 0)
local RIGHT = vector.create(1, 0, 0)
local FORWARD = vector.create(0, 0, -1)
local OFF_MAP = vector.create(0, -40, 0)
local PULSE_TARGETS: QueryOptions = {layers = {1}} -- Cover and robots; the player capsule is on layer 0.

local function countdown(value: number, dt: number): number
    return math.max(0, value - dt)
end

local function arm(p: C_quay__Player, cfg: C_quay__Tuning)
    p.health, p.ammo, p.reserve = cfg.max_health, cfg.magazine, cfg.reserve
    p.reload, p.cooldown, p.shield = 0, 0, cfg.shield_seconds
    p.kick, p.hit_flash, p.hurt_flash = 0, 0, 0
    p.yaw, p.pitch = 0, 0
    p.move, p.fire, p.jump, p.reload_request, p.aim, p.sprint = ZERO, false, false, false, false, false
    p.reposition = true
end

local function reset_bot(bot: C_quay__Sentinel, t: C_astral__Transform, cfg: C_quay__Tuning)
    t.position = bot.home
    bot.health, bot.respawn, bot.attack, bot.burst, bot.returning = cfg.bot_health, 0, bot.offset, 0, false
end

local function cue(kind: string, from: vector, to: vector)
    astral.send("quay::Cue", {kind = kind, from = from, to = to})
end

local function weapon(p: C_quay__Player, eye: vector, match: C_quay__Match, cfg: C_quay__Tuning, dt: number)
    p.cooldown = countdown(p.cooldown, dt)
    if p.reload > 0 then
        p.reload = countdown(p.reload, dt)
        if p.reload == 0 then
            local transfer = math.min(cfg.magazine - p.ammo, p.reserve)
            p.ammo += transfer
            p.reserve -= transfer
            cue("ready", eye, eye)
        end
    end
    local wants_reload = p.reload_request or (p.fire and p.ammo == 0)
    p.reload_request = false
    if wants_reload and p.reload == 0 and p.ammo < cfg.magazine and p.reserve > 0 then
        p.reload = cfg.reload_seconds
        cue("reload", eye, eye)
    end
    if not p.fire or p.reload > 0 or p.cooldown > 0 or p.ammo == 0 then return end

    p.ammo -= 1
    p.cooldown = cfg.fire_interval
    local rotation = astral.quat.mul(astral.quat.axis_angle(UP, p.yaw),
        astral.quat.axis_angle(RIGHT, p.pitch + p.kick * (p.aim and 0.009 or 0.016)))
    local direction = astral.quat.rotate(rotation, FORWARD)
    p.kick = 1
    local hit = astral.physics.raycast(eye, direction, cfg.shot_range, PULSE_TARGETS)
    local muzzle = eye + astral.quat.rotate(rotation, vector.create(p.aim and 0 or 0.20, -0.16, -0.62))
    cue("fire", muzzle, if hit then hit.position else eye + direction * cfg.shot_range)
    if not hit or not hit.entity:alive() then return end
    local bot = hit.entity:get("quay::Sentinel")
    if not bot or bot.health <= 0 then return end
    local t = hit.entity:get("astral::Transform")
    if not t then return end
    bot.health = math.max(0, bot.health - cfg.shot_damage)
    p.hit_flash = 0.16
    cue("hit", hit.position, hit.position)
    if bot.health == 0 then
        t.position = bot.home + OFF_MAP
        bot.respawn = cfg.respawn_seconds
        match.score += 1
        p.health = math.min(cfg.max_health, p.health + 18)
        p.reserve = math.min(cfg.reserve, p.reserve + 12)
        cue("eliminate", hit.position, hit.position)
        if match.score >= cfg.goal then match.finished = true end
    end
end

local function sentinel(bot_entity: Entity, bot: C_quay__Sentinel, t: C_astral__Transform, player_entity: Entity, p: C_quay__Player,
                       eye: vector, match: C_quay__Match, cfg: C_quay__Tuning, dt: number)
    if bot.health == 0 then
        bot.respawn = countdown(bot.respawn, dt)
        if bot.respawn == 0 then reset_bot(bot, t, cfg) end
        return
    end

    local origin = t.position + vector.create(0, 0.39, 0)
    local target = eye - vector.create(0, 0.26, 0)
    local delta = target - origin
    local range = vector.magnitude(delta)
    if p.health > 0 and range > 0.01 and range <= cfg.bot_range then
        local hit = astral.physics.raycast(origin, delta / range, range + 0.05, {ignore = bot_entity})
        if not hit or hit.entity:id() == player_entity:id() then
            t.rotation = astral.quat.axis_angle(UP, math.atan2(-delta.x, -delta.z))
            if p.shield > 0 then return end
            bot.attack = countdown(bot.attack, dt)
            if bot.attack == 0 then
                bot.attack = cfg.bot_interval
                bot.burst += 1
                local lands = bot.burst % 3 ~= 1
                cue("enemy", origin, if lands then target else target + vector.create(0.7, 0.2, 0))
                if lands then
                    p.health = math.max(0, p.health - cfg.bot_damage)
                    p.hurt_flash = 0.36
                    cue("hurt", eye, eye)
                    if p.health == 0 then
                        match.deaths += 1
                        p.respawn = cfg.respawn_seconds
                        p.reload = 0
                        cue("down", eye, eye)
                    end
                end
            end
            return
        end
    end

    -- Authored patrols remain within their own lane. Losing sight resets the attack wind-up.
    bot.attack = bot.offset
    local waypoint = if bot.returning then bot.home else bot.patrol
    local route = waypoint - t.position
    local distance = vector.magnitude(route)
    local step = cfg.bot_speed * dt
    if distance <= step then
        t.position = waypoint
        bot.returning = not bot.returning
    else
        t.position += route / distance * step
        t.rotation = astral.quat.axis_angle(UP, math.atan2(-route.x, -route.z))
    end
end

astral.system({
    name = "quay_skirmish",
    phase = "FixedUpdate",
    run = function(ctx)
        local match_row = astral.query(MATCH)[1]
        local cfg_row = astral.query(TUNING)[1]
        local player_row = astral.query(PLAYER)[1]
        if not match_row or not cfg_row or not player_row then return end
        local match: C_quay__Match, cfg: C_quay__Tuning = match_row[2], cfg_row[2]
        local e: Entity, p: C_quay__Player, transform: C_astral__Transform = player_row[1], player_row[2], player_row[3]
        local dt = ctx.fixed_delta
        p.kick = countdown(p.kick, dt * 8.5)
        p.hit_flash = countdown(p.hit_flash, dt)
        p.hurt_flash = countdown(p.hurt_flash, dt)

        if match.finished and match.reset then
            match.finished, match.reset = false, false
            match.time_left, match.score, match.deaths = cfg.round_seconds, 0, 0
            arm(p, cfg)
            astral.each(BOTS, function(_, bot, t) reset_bot(bot, t, cfg) end)
        end
        if match.finished or p.reposition then
            astral.physics.move_character(e, ZERO)
            return
        end

        match.time_left = countdown(match.time_left, dt)
        if match.time_left == 0 then
            match.finished = true
            astral.physics.move_character(e, ZERO)
            return
        end

        local eye = transform.position + UP * cfg.eye_height
        if p.health > 0 then
            astral.physics.move_character(e, p.move, p.jump)
            p.jump = false
            p.shield = countdown(p.shield, dt)
            weapon(p, eye, match, cfg, dt)
        else
            astral.physics.move_character(e, ZERO)
            p.respawn = countdown(p.respawn, dt)
            if p.respawn == 0 then arm(p, cfg) end
        end

        if not match.finished then
            astral.each(BOTS, function(bot_entity, bot, t) sentinel(bot_entity, bot, t, e, p, eye, match, cfg, dt) end)
        else
            astral.physics.move_character(e, ZERO)
        end
    end,
})
