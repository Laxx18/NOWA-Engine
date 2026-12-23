module("Savepoint", package.seeall);
-- Scene: Level5

require("init");

-- The save point only swings with the music here. Saving is done with 'Use' in front of it (Click2Point), see performAction
-- "save" in PrehistoricLax.lua. Walking or jumping in does not save anymore: the save is written at once, and the game
-- hung for a moment exactly while the player was moving.
local savepoint = nil;

-- The bubble swings with the level music: the CustomVolumeComponent of this game object is fed with the spectrum analysis
-- of the level music of the GameState (getLevelMusic(), see LEVEL_MUSIC in init.lua). The bass drives the inside (pulse),
-- the midrange and snare let the border of the bubble swing (ripple). Optional: without a CustomVolumeComponent nothing happens.
local customVolume = nil;
-- The file of the music, for which the spectrum analysis has been enabled. Another file (other music) enables it again.
local musicFileName = nil;
-- The spectrum levels have no fixed range, so the bass is measured against its own recent peak (auto gain).
local bassPeak = 0;
local BASS_PEAK_DECAY = 0.5;      -- per second, how fast the remembered peak falls (lets quiet parts swing too)
local BASS_PEAK_MIN = 0.0001;     -- below that it counts as silence
local BASS_CURVE = 2.0;           -- > 1 emphasizes the peaks, so the bubble beats instead of humming
local BEAT_KICK = 1.0;            -- pulse on a detected kick drum beat
-- The midrange (voices, melody, snare) moves the border of the bubble, measured against its own peak like the bass.
local midPeak = 0;
local MID_PEAK_DECAY = 0.5;       -- per second
local MID_PEAK_MIN = 0.0001;      -- below that it counts as silence
local MID_CURVE = 1.5;            -- > 1 emphasizes the peaks
local BEAT_RIPPLE = 1.0;          -- ripple on a detected snare drum beat

local function updateMusicPulse(dt)
    if (nil == customVolume) then
        do return end;
    end

    -- getLevelMusic only exists in the game (GameState), not in the editor.
    if (nil == getLevelMusic) then
        do return end;
    end

    -- Attention: the music is got again each frame and never kept, because the GameState destroys it, when another music starts.
    local musicSound = getLevelMusic();
    if (nil == musicSound) then
        musicFileName = nil;
        do return end;
    end

    local fileName = musicSound:getFileName();
    if (fileName ~= musicFileName) then
        musicFileName = fileName;
        bassPeak = 0;
        midPeak = 0;
        -- Processing size 1024, 20 bands, Hanning window, linear, a little smoothing. Needs a streamed sound.
        -- The enums are bound inside the class AudioProcessor, so in Lua they are AudioProcessor.LINEAR, AudioProcessor.LOW_BASS etc.
        musicSound:enableSpectrumAnalysis(true, 1024, 20, MathWindows.HANNING, AudioProcessor.LINEAR, 0.3);
    end

    local bass = musicSound:getSpectrumAreaIntensity(AudioProcessor.LOW_BASS) + musicSound:getSpectrumAreaIntensity(AudioProcessor.DEEP_BASS);

    bassPeak = math.max(bassPeak - BASS_PEAK_DECAY * bassPeak * dt, bass);
    if (bassPeak > BASS_PEAK_MIN) then
        -- kick only raises the pulse, the 'Pulse Release' of the component lets it fall back in between
        customVolume:kick((bass / bassPeak) ^ BASS_CURVE);
    end

    if (true == musicSound:isSpectrumArea(AudioProcessor.KICK_DRUM)) then
        customVolume:kick(BEAT_KICK);
    end

    local mid = musicSound:getSpectrumAreaIntensity(AudioProcessor.LOWER_MIDRANGE) + musicSound:getSpectrumAreaIntensity(AudioProcessor.MIDDLE_MIDRANGE)
              + musicSound:getSpectrumAreaIntensity(AudioProcessor.UPPER_MIDRANGE);

    midPeak = math.max(midPeak - MID_PEAK_DECAY * midPeak * dt, mid);
    if (midPeak > MID_PEAK_MIN) then
        -- kickRipple only raises the ripple, the 'Pulse Release' of the component lets it fall back in between
        customVolume:kickRipple((mid / midPeak) ^ MID_CURVE);
    end

    if (true == musicSound:isSpectrumArea(AudioProcessor.SNARE_DRUM)) then
        customVolume:kickRipple(BEAT_RIPPLE);
    end
end

Savepoint = {}

Savepoint["connect"] = function(gameObject)
    savepoint = AppStateManager:getGameObjectController():castGameObject(gameObject);

    customVolume = savepoint:getCustomVolumeComponent();
    musicFileName = nil;
    bassPeak = 0;
    midPeak = 0;
end

Savepoint["update"] = function(dt)
    updateMusicPulse(dt);
end

Savepoint["disconnect"] = function()
    savepoint = nil;
    customVolume = nil;
    musicFileName = nil;
end
