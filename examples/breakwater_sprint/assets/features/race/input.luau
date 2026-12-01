--!strict
astral.system({
    name = "sprint_input",
    phase = "Update",
    query = { "sprint::Driver", "sprint::Race" },
    update = function(_, _, driver: C_sprint__Driver, race: C_sprint__Race)
        driver.steering = astral.input.value("steer")
        driver.throttle = math.max(0, astral.input.value("gas"))
        driver.brake = math.max(0, astral.input.value("brake"))
        driver.drift = astral.input.down("drift")
        driver.boost = astral.input.down("boost")
        race.restart = race.restart or astral.input.pressed("restart")
    end,
})
