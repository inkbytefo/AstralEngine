--!strict
local CAR = { "sprint::Car" }
local RACE = { "sprint::Race", "sprint::Driver" }
local CONFIG = { "sprint::Tuning" }

local function reset(car: C_sprint__Car)
    car.station, car.lane = car.spawn_station, car.spawn_lane
    car.speed = if car.role == "Traffic" then car.cruise else 0
    car.target_lane, car.lateral_speed, car.lane_lock = car.spawn_lane, 0, 0
    car.impact, car.nitro, car.boosting, car.drifting = 0, 1, false, false
end

local function move_traffic(c: C_sprint__Car, cfg: C_sprint__Tuning, dt: number)
    -- Each lane has its own constant cruise speed and staggered spacing.
    local span = cfg.distance + 2 * cfg.traffic_margin
    c.station = (c.station + c.speed * c.direction * dt + cfg.traffic_margin) % span - cfg.traffic_margin
end

type Fleet = {C_sprint__Car}

local function inspect_lane(c: C_sprint__Car, lane: number, cars: Fleet, cfg: C_sprint__Tuning): (number, number, boolean)
    local gap, leader_speed, clear = cfg.rival_lookahead, c.cruise, true
    for _, other in cars do
        local distance = other.station - c.station
        -- Rival cars travel forward. A passenger car committed to an overtaking move occupies both lanes.
        if other ~= c and other.direction > 0 and distance < cfg.rival_lookahead
            and (math.abs(other.lane - lane) < cfg.car_half_width * 2
                 or (other.role == "Rival" and math.abs(other.target_lane - lane) < cfg.car_half_width * 2))
        then
            if distance > 0 and distance < gap then
                gap, leader_speed = distance, other.speed
            end
            if math.abs(distance) < cfg.rival_headway + cfg.car_length then clear = false end
        end
    end
    return gap, leader_speed, clear
end

local function drive_rival(c: C_sprint__Car, cars: Fleet, cfg: C_sprint__Tuning, dt: number): number
    if c.station >= cfg.distance + cfg.traffic_margin * 0.75 then return 0 end
    c.lane_lock = math.max(0, c.lane_lock - dt)
    local inner, outer = cfg.road_half_width * 0.25, cfg.road_half_width * 0.75
    local alternate = if c.target_lane > cfg.road_half_width * 0.5 then inner else outer
    local gap, leader_speed = inspect_lane(c, c.target_lane, cars, cfg)
    if c.lane_lock == 0 and gap < cfg.rival_lookahead * 0.84 and leader_speed < c.cruise - 1 then
        local alt_gap, alt_speed, clear = inspect_lane(c, alternate, cars, cfg)
        if clear and alt_gap > gap + cfg.rival_headway and alt_speed >= leader_speed then
            c.target_lane = alternate
            c.lane_lock = cfg.lane_lock_time
        end
    end

    -- During a pass, keep braking for a leader until the car clears the occupied lane.
    if math.abs(c.lane - c.target_lane) > cfg.car_half_width * 2 then
        local current_lane = if c.target_lane == inner then outer else inner
        gap, leader_speed = inspect_lane(c, current_lane, cars, cfg)
    else
        gap, leader_speed = inspect_lane(c, c.target_lane, cars, cfg)
    end
    local safe_speed = math.clamp(leader_speed + 0.9 * (gap - cfg.rival_headway), 0, c.cruise)
    local delta_speed = math.clamp(safe_speed - c.speed, -cfg.brake_rate * dt, cfg.acceleration * 0.77 * dt)
    c.speed += delta_speed
    local previous_lane = c.lane
    local lane_step = (c.target_lane - previous_lane) * math.min(1, dt * 4.2)
    c.lane += lane_step
    c.lateral_speed = lane_step / dt
    local advance = math.min(c.speed * dt, math.max(0, gap - cfg.car_length))
    c.station += advance
    return advance
end

local function impact(p: C_sprint__Car, r: C_sprint__Race, cfg: C_sprint__Tuning): boolean
    if p.impact > 0 then return false end
    p.impact = cfg.impact_time
    p.speed *= cfg.impact_speed_factor
    p.boosting = false
    r.impacts += 1
    return true
end

local function drive_player(p: C_sprint__Car, driver: C_sprint__Driver, r: C_sprint__Race,
                            cars: Fleet, cfg: C_sprint__Tuning, dt: number)
    p.impact = math.max(0, p.impact - dt)
    p.drifting = driver.drift and p.speed >= cfg.boost_min_speed
    p.boosting = driver.boost and driver.throttle > 0 and driver.brake == 0 and p.nitro > 0
        and p.speed >= cfg.boost_min_speed and not p.drifting and p.impact == 0
    local cap = if p.boosting then cfg.boost_speed else cfg.top_speed
    local power = if p.boosting then 1.5 else 1.0
    local drag = if p.drifting then cfg.drift_brake else cfg.coast_rate * (1 - driver.throttle)
    local acceleration = cfg.acceleration * power * driver.throttle - cfg.brake_rate * driver.brake - drag
    local proposed = p.speed + acceleration * dt
    local capped_speed = math.max(cap, p.speed - cfg.coast_rate * 2 * dt)
    p.speed = math.clamp(proposed, 0, capped_speed)
    if p.boosting then
        p.nitro = math.max(0, p.nitro - cfg.boost_drain * dt)
    elseif not driver.boost then
        p.nitro = math.min(1, p.nitro + cfg.boost_recovery * dt)
    end

    local steer_drag = if p.drifting then cfg.drift_drag else cfg.steer_drag
    local grip = math.clamp(p.speed / cfg.boost_min_speed, 0, 1)
    p.lateral_speed = (p.lateral_speed + driver.steering * cfg.steer_acceleration * grip * dt) * math.exp(-steer_drag * dt)
    local limit = cfg.road_half_width - cfg.car_half_width
    local lane = p.lane + p.lateral_speed * dt
    if math.abs(lane) > limit then
        impact(p, r, cfg)
        p.lateral_speed = 0
    end
    p.lane = math.clamp(lane, -limit, limit)

    local station = p.station + p.speed * dt
    for _, other in cars do
        if other ~= p and math.abs(station - other.station) < cfg.car_length
            and math.abs(p.lane - other.lane) < 2 * cfg.car_half_width
        then
            local hit = impact(p, r, cfg)
            station = math.min(station, p.station + p.speed * dt)
            if other.direction > 0 and other.station > p.station then
                station = math.clamp(other.station - cfg.car_length, p.station, station)
                p.speed = math.min(p.speed, other.speed)
            elseif hit then
                local separation = 2 * cfg.car_half_width + 0.03
                local side = if p.lane >= other.lane then 1 else -1
                if math.abs(other.lane + side * separation) > limit then side = -side end
                p.lane = math.clamp(other.lane + side * separation, -limit, limit)
                p.lateral_speed = side * 2.5
            end
        end
    end
    p.station = station
end

astral.system({
    name = "sprint_simulation",
    phase = "FixedUpdate",
    run = function(ctx)
        local race_row = astral.query(RACE)[1]
        local config_row = astral.query(CONFIG)[1]
        if not race_row or not config_row then return end
        local r: C_sprint__Race, driver: C_sprint__Driver = race_row[2], race_row[3]
        local cfg: C_sprint__Tuning = config_row[2]
        local dt = ctx.fixed_delta
        local cars: Fleet = {}
        local player: C_sprint__Car? = nil
        for _, row in astral.query(CAR) do
            local c: C_sprint__Car = row[2]
            table.insert(cars, c)
            if c.role == "Player" then player = c end
        end
        if not player then return end

        if r.restart then
            for _, c in cars do reset(c) end
            r.countdown, r.elapsed, r.position, r.impacts = cfg.countdown, 0, r.entrants, 0
            r.finished, r.restart = false, false
        end
        for _, c in cars do
            if c.role == "Traffic" then move_traffic(c, cfg, dt) end
        end
        if r.finished then return end
        if r.countdown > 0 then
            r.countdown = math.max(0, r.countdown - dt)
            return
        end

        local previous_station = player.station
        local rival_advance: {number} = {}
        for index, c in cars do
            if c.role == "Rival" then rival_advance[index] = drive_rival(c, cars, cfg, dt) end
        end
        drive_player(player, driver, r, cars, cfg, dt)
        local finished = player.station >= cfg.distance
        local fraction = if finished then math.clamp(
            (cfg.distance - previous_station) / math.max(player.station - previous_station, 0.001), 0, 1
        ) else 1
        r.elapsed += dt * fraction
        r.position = 1
        for index, c in cars do
            local advance = rival_advance[index]
            if advance then
                local rival_station = c.station - advance * (1 - fraction)
                if (finished and rival_station >= cfg.distance) or (not finished and rival_station > player.station) then
                    r.position += 1
                end
            end
        end
        if finished then
            player.station = cfg.distance
            player.speed, player.lateral_speed, player.boosting, player.drifting = 0, 0, false, false
            r.finished = true
        end
    end,
})
