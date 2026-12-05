local M = {}
local last_flash_seq = -1
local last_flip_seq = -1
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
    world.define_component("TableLightState", {
        channel = 0,
        intensity = 0.0,
        decay_rate = 2.0,
    })
end

function M.on_update(dt)
    local spikes = {}
    local max_fseq = last_flash_seq
    for _, ev in ipairs(world.read_events("LightFlash")) do
        local seq = ev.payload and ev.payload.seq
        if type(seq) == "number" and is_newer_u32(seq, last_flash_seq) then
            if is_newer_u32(seq, max_fseq) then
                max_fseq = seq
            end
            local ch = ev.payload.channel
            local str = ev.payload.strength
            if type(ch) == "number" then
                spikes[ch] = math.max(spikes[ch] or 0.0, type(str) == "number" and str or 1.0)
            end
        end
    end
    last_flash_seq = max_fseq

    local flip_pulse = 0.0
    local max_flseq = last_flip_seq
    for _, ev in ipairs(world.read_events("FlipperActivated")) do
        local seq = ev.payload and ev.payload.seq
        if type(seq) == "number" and is_newer_u32(seq, last_flip_seq) then
            if is_newer_u32(seq, max_flseq) then
                max_flseq = seq
            end
            flip_pulse = 0.35
        end
    end
    last_flip_seq = max_flseq

    for _, e in ipairs(world.entities_with("TableLightState")) do
        local st = world.get(e, "TableLightState")
        if st then
            local next_val = math.max(0.0, st.intensity - dt * st.decay_rate)
            local spike = spikes[st.channel]
            if spike and spike > next_val then
                next_val = math.min(1.0, spike)
            end
            if flip_pulse > next_val then
                next_val = flip_pulse
            end
            world.set(e, "TableLightState", { intensity = next_val })
        end
    end
end

return M
